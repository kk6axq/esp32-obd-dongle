// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Lukas Severinghaus
// ESPHome canbus platform; structured after ESPHome's esp32_can platform
// (Copyright (c) 2019 ESPHome, GPLv3). See firmware/leaf-tcu/NOTICE.md.
#pragma once

#ifdef USE_ESP32

#include "esphome/components/canbus/canbus.h"
#include "esphome/components/socket/socket.h"
#include "esphome/core/component.h"

#include <driver/twai.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>

#include <map>
#include <string>
#include <vector>

namespace esphome {
namespace esp32_twai {

/// A received frame plus the microsecond timestamp taken in the RX task.
struct TimedFrame {
  int64_t ts_us;
  twai_message_t msg;
};

/// Per-ID counters for the rate table.
struct IdStats {
  uint32_t total{0};
  uint32_t interval{0};
  uint8_t dlc{0};
  uint8_t last_data[8]{};
};

/* UDP stream wire format (all little-endian).
 *
 *   Header (8 bytes): magic[4] version(u8) count(u8) seq(u16)
 *     magic "CANB": ESP -> PC, batch of frames seen on the bus (count frames follow)
 *     magic "CANT": PC -> ESP, frames to transmit (count frames follow)
 *     magic "CANH": PC -> ESP, hello / keepalive, no frames; registers the sender
 *                    as stream destination when no static destination is set
 *   Frame record (24 bytes):
 *     ts_us(u64) id_flags(u32) dlc(u8) dir(u8) rsvd(u8[2]) data(u8[8])
 *     id_flags: bits 0..28 CAN id, bit 30 RTR, bit 31 extended id
 *     dir: 0 = received from bus, 1 = transmitted by this device
 */
struct __attribute__((packed)) UdpHeader {
  char magic[4];
  uint8_t version;
  uint8_t count;
  uint16_t seq;
};

struct __attribute__((packed)) UdpFrameRecord {
  uint64_t ts_us;
  uint32_t id_flags;
  uint8_t dlc;
  uint8_t dir;
  uint8_t rsvd[2];
  uint8_t data[8];
};

static const uint8_t UDP_PROTO_VERSION = 1;
static const size_t UDP_MAX_FRAMES_PER_PACKET = 58;  // 8 + 58*24 = 1400 bytes
static const uint32_t UDP_PEER_TIMEOUT_MS = 15000;

class ESP32Twai : public canbus::Canbus {
 public:
  ESP32Twai() = default;

  // ---- configuration (from YAML) ----
  void set_rx(int rx) { this->rx_ = rx; }
  void set_tx(int tx) { this->tx_ = tx; }
  void set_listen_only(bool listen_only) { this->listen_only_ = listen_only; }
  void set_rx_queue_len(uint32_t len) { this->rx_queue_len_ = len; }
  void set_tx_queue_len(uint32_t len) { this->tx_queue_len_ = len; }
  void set_rx_buffer_len(uint32_t len) { this->rx_buffer_len_ = len; }
  void set_tx_enqueue_timeout_ms(uint32_t ms) { this->tx_enqueue_timeout_ticks_ = pdMS_TO_TICKS(ms); }
  void set_udp_port(uint16_t port) { this->udp_port_ = port; }
  void set_udp_destination(const std::string &ip, uint16_t port) {
    this->udp_dest_ip_ = ip;
    this->udp_dest_port_ = port;
  }
  void set_udp_flush_interval_ms(uint32_t ms) { this->udp_flush_interval_ms_ = ms; }
  void set_id_stats_interval_ms(uint32_t ms) { this->id_stats_interval_ms_ = ms; }

  // ---- component lifecycle ----
  void setup() override;
  void loop() override;
  void dump_config() override;

  // ---- runtime control (usable from YAML lambdas) ----
  bool is_listen_only() const { return this->listen_only_; }
  /// Switch between listen-only and normal mode. Re-installs the TWAI driver. Returns true on success.
  bool set_mode_listen_only(bool listen_only);
  /// Initiate bus-off recovery. Returns true if the driver accepted the request.
  bool recover_bus();
  /// Reset all counters (totals, per-ID table).
  void reset_stats();

  // ---- statistics ----
  uint32_t get_rx_total() const { return this->rx_total_; }
  uint32_t get_tx_total() const { return this->tx_total_; }
  uint32_t get_tx_rejected() const { return this->tx_rejected_; }
  /// Frames dropped because the application buffer was full (main loop too slow).
  uint32_t get_rx_dropped() const { return this->rx_dropped_; }
  /// Received frames per second, averaged over the last second.
  float get_rx_rate() const { return this->rx_rate_; }
  uint32_t get_unique_id_count() const { return this->id_stats_.size(); }
  uint32_t get_bus_error_count();
  uint32_t get_rx_missed_count();
  uint32_t get_arb_lost_count();
  uint32_t get_tx_error_counter();
  uint32_t get_rx_error_counter();
  /// "RUNNING", "STOPPED", "BUS_OFF", "RECOVERING" or "NOT_INSTALLED".
  std::string get_bus_state();
  bool has_udp_peer() const { return this->udp_peer_valid_; }
  uint32_t get_udp_packets_sent() const { return this->udp_packets_sent_; }
  uint32_t get_udp_send_errors() const { return this->udp_send_errors_; }
  /// Milliseconds since the last frame was received (UINT32_MAX if none yet).
  uint32_t ms_since_last_rx() const;

 protected:
  bool setup_internal() override;
  canbus::Error send_message(struct canbus::CanFrame *frame) override;
  canbus::Error read_message(struct canbus::CanFrame *frame) override;

  bool install_driver_();
  void uninstall_driver_();
  bool get_status_(twai_status_info_t *status);

  static void rx_task_entry_(void *arg);
  void rx_task_();

  void udp_setup_();
  void udp_append_(int64_t ts_us, const twai_message_t &msg, bool tx);
  void udp_flush_();
  void udp_poll_rx_();
  void udp_handle_packet_(const uint8_t *buf, size_t len, const struct sockaddr *from, socklen_t from_len);

  void record_id_(const twai_message_t &msg);
  void log_id_stats_();

  // config
  int rx_{-1};
  int tx_{-1};
  bool listen_only_{true};
  uint32_t rx_queue_len_{64};
  uint32_t tx_queue_len_{16};
  uint32_t rx_buffer_len_{512};
  TickType_t tx_enqueue_timeout_ticks_{pdMS_TO_TICKS(3)};
  uint16_t udp_port_{20000};
  std::string udp_dest_ip_{};
  uint16_t udp_dest_port_{20001};
  uint32_t udp_flush_interval_ms_{20};
  uint32_t id_stats_interval_ms_{0};

  // driver / task state
  bool driver_installed_{false};
  QueueHandle_t rx_buffer_{nullptr};
  TaskHandle_t rx_task_handle_{nullptr};
  volatile bool rx_pause_{false};
  volatile bool rx_parked_{false};
  volatile uint32_t rx_dropped_{0};

  // stats
  uint32_t rx_total_{0};
  uint32_t tx_total_{0};
  uint32_t tx_rejected_{0};
  uint32_t rx_rate_window_count_{0};
  uint32_t rx_rate_window_start_{0};
  float rx_rate_{0};
  uint32_t last_rx_ms_{0};
  bool have_rx_{false};
  std::map<uint32_t, IdStats> id_stats_{};
  uint32_t last_id_stats_log_{0};
  uint32_t last_tx_warn_{0};

  // udp
  std::unique_ptr<socket::Socket> udp_sock_{nullptr};
  bool udp_setup_done_{false};
  struct sockaddr_storage udp_peer_ {};
  socklen_t udp_peer_len_{0};
  bool udp_peer_valid_{false};
  bool udp_peer_static_{false};
  uint32_t udp_peer_last_seen_{0};
  std::vector<uint8_t> udp_buf_{};
  uint8_t udp_buf_count_{0};
  uint32_t udp_buf_started_ms_{0};
  uint16_t udp_seq_{0};
  uint32_t udp_packets_sent_{0};
  uint32_t udp_send_errors_{0};
  uint8_t udp_rx_buf_[1500]{};
};

}  // namespace esp32_twai
}  // namespace esphome

#endif  // USE_ESP32

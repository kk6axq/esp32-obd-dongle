// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Lukas Severinghaus
// ESPHome canbus platform; structured after ESPHome's esp32_can platform
// (Copyright (c) 2019 ESPHome, GPLv3). See firmware/leaf-tcu/NOTICE.md.
#ifdef USE_ESP32
#include "esp32_twai.h"

#include "esphome/components/network/util.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#include <esp_timer.h>
#include <cinttypes>
#include <cstring>

// Older IDF headers define TWAI_IO_UNUSED as plain (-1), which trips -fpermissive in the
// TWAI_GENERAL_CONFIG_DEFAULT initializer. Same workaround as the stock esp32_can platform.
#undef CAN_IO_UNUSED
#define CAN_IO_UNUSED ((gpio_num_t) -1)

namespace esphome {
namespace esp32_twai {

static const char *const TAG = "esp32_twai";

static bool get_timing(canbus::CanSpeed bitrate, twai_timing_config_t *t_config) {
  switch (bitrate) {
    case canbus::CAN_25KBPS:
      *t_config = (twai_timing_config_t) TWAI_TIMING_CONFIG_25KBITS();
      return true;
    case canbus::CAN_50KBPS:
      *t_config = (twai_timing_config_t) TWAI_TIMING_CONFIG_50KBITS();
      return true;
    case canbus::CAN_100KBPS:
      *t_config = (twai_timing_config_t) TWAI_TIMING_CONFIG_100KBITS();
      return true;
    case canbus::CAN_125KBPS:
      *t_config = (twai_timing_config_t) TWAI_TIMING_CONFIG_125KBITS();
      return true;
    case canbus::CAN_250KBPS:
      *t_config = (twai_timing_config_t) TWAI_TIMING_CONFIG_250KBITS();
      return true;
    case canbus::CAN_500KBPS:
      *t_config = (twai_timing_config_t) TWAI_TIMING_CONFIG_500KBITS();
      return true;
    case canbus::CAN_800KBPS:
      *t_config = (twai_timing_config_t) TWAI_TIMING_CONFIG_800KBITS();
      return true;
    case canbus::CAN_1000KBPS:
      *t_config = (twai_timing_config_t) TWAI_TIMING_CONFIG_1MBITS();
      return true;
    default:
      return false;
  }
}

// ---------------------------------------------------------------------------
// Driver install / uninstall
// ---------------------------------------------------------------------------

bool ESP32Twai::install_driver_() {
  twai_general_config_t g_config = TWAI_GENERAL_CONFIG_DEFAULT(
      (gpio_num_t) this->tx_, (gpio_num_t) this->rx_, this->listen_only_ ? TWAI_MODE_LISTEN_ONLY : TWAI_MODE_NORMAL);
  g_config.rx_queue_len = this->rx_queue_len_;
  g_config.tx_queue_len = this->tx_queue_len_;
  twai_filter_config_t f_config = TWAI_FILTER_CONFIG_ACCEPT_ALL();
  twai_timing_config_t t_config;

  if (!get_timing(this->bit_rate_, &t_config)) {
    ESP_LOGE(TAG, "Unsupported bit rate");
    return false;
  }
  esp_err_t err = twai_driver_install(&g_config, &t_config, &f_config);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "twai_driver_install failed: %s", esp_err_to_name(err));
    return false;
  }
  err = twai_start();
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "twai_start failed: %s", esp_err_to_name(err));
    twai_driver_uninstall();
    return false;
  }
  this->driver_installed_ = true;
  ESP_LOGI(TAG, "TWAI started, mode=%s", this->listen_only_ ? "LISTEN_ONLY" : "NORMAL");
  return true;
}

void ESP32Twai::uninstall_driver_() {
  if (!this->driver_installed_)
    return;
  twai_stop();
  twai_driver_uninstall();
  this->driver_installed_ = false;
}

bool ESP32Twai::setup_internal() {
  this->rx_buffer_ = xQueueCreate(this->rx_buffer_len_, sizeof(TimedFrame));
  if (this->rx_buffer_ == nullptr) {
    ESP_LOGE(TAG, "Failed to allocate RX buffer");
    return false;
  }
  if (!this->install_driver_())
    return false;

  // Receive task: blocks in twai_receive, timestamps, pushes into rx_buffer_.
  // Pinned to the core the main loop does not run on when possible (core 0 on dual-core S3).
  BaseType_t ok = xTaskCreatePinnedToCore(ESP32Twai::rx_task_entry_, "twai_rx", 4096, this, 10,
                                          &this->rx_task_handle_, 0);
  if (ok != pdPASS) {
    ESP_LOGE(TAG, "Failed to create RX task");
    return false;
  }
  return true;
}

void ESP32Twai::setup() {
  canbus::Canbus::setup();
  this->udp_buf_.reserve(sizeof(UdpHeader) + UDP_MAX_FRAMES_PER_PACKET * sizeof(UdpFrameRecord));
  this->rx_rate_window_start_ = millis();
}

// ---------------------------------------------------------------------------
// RX task
// ---------------------------------------------------------------------------

void ESP32Twai::rx_task_entry_(void *arg) { static_cast<ESP32Twai *>(arg)->rx_task_(); }

void ESP32Twai::rx_task_() {
  TimedFrame f;
  for (;;) {
    if (this->rx_pause_) {
      this->rx_parked_ = true;
      vTaskDelay(pdMS_TO_TICKS(5));
      continue;
    }
    this->rx_parked_ = false;
    esp_err_t err = twai_receive(&f.msg, pdMS_TO_TICKS(20));
    if (err == ESP_OK) {
      f.ts_us = esp_timer_get_time();
      if (xQueueSend(this->rx_buffer_, &f, 0) != pdTRUE) {
        this->rx_dropped_ = this->rx_dropped_ + 1;
      }
    } else if (err != ESP_ERR_TIMEOUT) {
      // Driver not running (e.g. being re-installed): back off.
      vTaskDelay(pdMS_TO_TICKS(10));
    }
  }
}

// ---------------------------------------------------------------------------
// canbus::Canbus hooks
// ---------------------------------------------------------------------------

canbus::Error ESP32Twai::read_message(struct canbus::CanFrame *frame) {
  TimedFrame f;
  if (this->rx_buffer_ == nullptr || xQueueReceive(this->rx_buffer_, &f, 0) != pdTRUE) {
    return canbus::ERROR_NOMSG;
  }
  const twai_message_t &m = f.msg;
  frame->can_id = m.identifier;
  frame->use_extended_id = m.extd;
  frame->remote_transmission_request = m.rtr;
  frame->can_data_length_code = m.data_length_code;
  if (!m.rtr) {
    size_t dlc = m.data_length_code < canbus::CAN_MAX_DATA_LENGTH ? m.data_length_code : canbus::CAN_MAX_DATA_LENGTH;
    memcpy(frame->data, m.data, dlc);
  }

  this->rx_total_++;
  this->rx_rate_window_count_++;
  this->last_rx_ms_ = millis();
  this->have_rx_ = true;
  this->record_id_(m);
  this->udp_append_(f.ts_us, m, false);
  return canbus::ERROR_OK;
}

canbus::Error ESP32Twai::send_message(struct canbus::CanFrame *frame) {
  if (frame->can_data_length_code > canbus::CAN_MAX_DATA_LENGTH) {
    return canbus::ERROR_FAILTX;
  }
  if (this->listen_only_ || !this->driver_installed_) {
    this->tx_rejected_++;
    uint32_t now = millis();
    if (now - this->last_tx_warn_ > 5000) {
      this->last_tx_warn_ = now;
      ESP_LOGW(TAG, "TX of id=0x%" PRIx32 " refused: controller is in LISTEN_ONLY mode (%" PRIu32 " refused so far)",
               frame->can_id, this->tx_rejected_);
    }
    return canbus::ERROR_FAILTX;
  }

  twai_message_t message = {};
  message.extd = frame->use_extended_id ? 1 : 0;
  message.rtr = frame->remote_transmission_request ? 1 : 0;
  message.identifier = frame->can_id;
  message.data_length_code = frame->can_data_length_code;
  if (!frame->remote_transmission_request) {
    memcpy(message.data, frame->data, frame->can_data_length_code);
  }

  esp_err_t err = twai_transmit(&message, this->tx_enqueue_timeout_ticks_);
  if (err == ESP_OK) {
    this->tx_total_++;
    this->udp_append_(esp_timer_get_time(), message, true);
    return canbus::ERROR_OK;
  }
  ESP_LOGW(TAG, "twai_transmit id=0x%" PRIx32 " failed: %s", frame->can_id, esp_err_to_name(err));
  return canbus::ERROR_ALLTXBUSY;
}

void ESP32Twai::loop() {
  // Drain the RX buffer and fire on_frame triggers (base class implementation).
  canbus::Canbus::loop();

  uint32_t now = millis();

  // Frames-per-second window.
  if (now - this->rx_rate_window_start_ >= 1000) {
    float secs = (now - this->rx_rate_window_start_) / 1000.0f;
    this->rx_rate_ = this->rx_rate_window_count_ / secs;
    this->rx_rate_window_count_ = 0;
    this->rx_rate_window_start_ = now;
  }

  // UDP: lazily create the socket once the network is up, then service it.
  if (!this->udp_setup_done_ && network::is_connected()) {
    this->udp_setup_();
  }
  if (this->udp_sock_) {
    this->udp_poll_rx_();
    if (this->udp_buf_count_ > 0 && (now - this->udp_buf_started_ms_) >= this->udp_flush_interval_ms_) {
      this->udp_flush_();
    }
    if (this->udp_peer_valid_ && !this->udp_peer_static_ && (now - this->udp_peer_last_seen_) > UDP_PEER_TIMEOUT_MS) {
      ESP_LOGI(TAG, "UDP peer timed out, stream paused until next hello");
      this->udp_peer_valid_ = false;
    }
  }

  // Optional periodic per-ID rate table.
  if (this->id_stats_interval_ms_ > 0 && (now - this->last_id_stats_log_) >= this->id_stats_interval_ms_) {
    this->last_id_stats_log_ = now;
    this->log_id_stats_();
  }
}

void ESP32Twai::dump_config() {
  ESP_LOGCONFIG(TAG, "ESP32 TWAI:");
  ESP_LOGCONFIG(TAG, "  TX pin: GPIO%d", this->tx_);
  ESP_LOGCONFIG(TAG, "  RX pin: GPIO%d", this->rx_);
  ESP_LOGCONFIG(TAG, "  Mode: %s", this->listen_only_ ? "LISTEN_ONLY" : "NORMAL");
  ESP_LOGCONFIG(TAG, "  Driver RX queue: %" PRIu32 ", TX queue: %" PRIu32 ", app RX buffer: %" PRIu32,
                this->rx_queue_len_, this->tx_queue_len_, this->rx_buffer_len_);
  if (this->udp_port_ != 0) {
    ESP_LOGCONFIG(TAG, "  UDP listen port: %u", this->udp_port_);
    if (!this->udp_dest_ip_.empty()) {
      ESP_LOGCONFIG(TAG, "  UDP static destination: %s:%u", this->udp_dest_ip_.c_str(), this->udp_dest_port_);
    } else {
      ESP_LOGCONFIG(TAG, "  UDP destination: learned from hello packets");
    }
    ESP_LOGCONFIG(TAG, "  UDP flush interval: %" PRIu32 " ms", this->udp_flush_interval_ms_);
  } else {
    ESP_LOGCONFIG(TAG, "  UDP streaming: disabled");
  }
  if (this->id_stats_interval_ms_ > 0) {
    ESP_LOGCONFIG(TAG, "  ID rate table every %" PRIu32 " ms", this->id_stats_interval_ms_);
  }
  if (this->is_failed()) {
    ESP_LOGE(TAG, "  Setup FAILED");
  }
}

// ---------------------------------------------------------------------------
// Runtime control
// ---------------------------------------------------------------------------

bool ESP32Twai::set_mode_listen_only(bool listen_only) {
  if (listen_only == this->listen_only_ && this->driver_installed_) {
    return true;
  }
  ESP_LOGI(TAG, "Switching mode to %s", listen_only ? "LISTEN_ONLY" : "NORMAL");

  // Park the RX task so it is not blocked inside twai_receive while we uninstall.
  this->rx_pause_ = true;
  uint32_t start = millis();
  while (!this->rx_parked_ && (millis() - start) < 500) {
    vTaskDelay(pdMS_TO_TICKS(5));
  }
  if (!this->rx_parked_) {
    ESP_LOGE(TAG, "RX task did not park, mode switch aborted");
    this->rx_pause_ = false;
    return false;
  }

  this->uninstall_driver_();
  bool previous = this->listen_only_;
  this->listen_only_ = listen_only;
  bool ok = this->install_driver_();
  if (!ok) {
    ESP_LOGE(TAG, "Re-install in new mode failed, restoring previous mode");
    this->listen_only_ = previous;
    ok = this->install_driver_();
  }
  this->rx_pause_ = false;
  return ok;
}

bool ESP32Twai::recover_bus() {
  if (!this->driver_installed_)
    return false;
  esp_err_t err = twai_initiate_recovery();
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "twai_initiate_recovery: %s", esp_err_to_name(err));
    return false;
  }
  // After recovery the driver lands in STOPPED state; restart it.
  for (int i = 0; i < 100; i++) {
    twai_status_info_t st;
    if (twai_get_status_info(&st) == ESP_OK && st.state == TWAI_STATE_STOPPED) {
      break;
    }
    vTaskDelay(pdMS_TO_TICKS(10));
  }
  err = twai_start();
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "twai_start after recovery: %s", esp_err_to_name(err));
    return false;
  }
  ESP_LOGI(TAG, "Bus recovered and restarted");
  return true;
}

void ESP32Twai::reset_stats() {
  this->rx_total_ = 0;
  this->tx_total_ = 0;
  this->tx_rejected_ = 0;
  this->rx_dropped_ = 0;
  this->id_stats_.clear();
  this->udp_packets_sent_ = 0;
  this->udp_send_errors_ = 0;
}

// ---------------------------------------------------------------------------
// Statistics
// ---------------------------------------------------------------------------

bool ESP32Twai::get_status_(twai_status_info_t *status) {
  if (!this->driver_installed_)
    return false;
  return twai_get_status_info(status) == ESP_OK;
}

uint32_t ESP32Twai::get_bus_error_count() {
  twai_status_info_t st;
  return this->get_status_(&st) ? st.bus_error_count : 0;
}
uint32_t ESP32Twai::get_rx_missed_count() {
  twai_status_info_t st;
  return this->get_status_(&st) ? st.rx_missed_count : 0;
}
uint32_t ESP32Twai::get_arb_lost_count() {
  twai_status_info_t st;
  return this->get_status_(&st) ? st.arb_lost_count : 0;
}
uint32_t ESP32Twai::get_tx_error_counter() {
  twai_status_info_t st;
  return this->get_status_(&st) ? st.tx_error_counter : 0;
}
uint32_t ESP32Twai::get_rx_error_counter() {
  twai_status_info_t st;
  return this->get_status_(&st) ? st.rx_error_counter : 0;
}

std::string ESP32Twai::get_bus_state() {
  twai_status_info_t st;
  if (!this->get_status_(&st))
    return "NOT_INSTALLED";
  switch (st.state) {
    case TWAI_STATE_STOPPED:
      return "STOPPED";
    case TWAI_STATE_RUNNING:
      return "RUNNING";
    case TWAI_STATE_BUS_OFF:
      return "BUS_OFF";
    case TWAI_STATE_RECOVERING:
      return "RECOVERING";
    default:
      return "UNKNOWN";
  }
}

uint32_t ESP32Twai::ms_since_last_rx() const {
  if (!this->have_rx_)
    return UINT32_MAX;
  return millis() - this->last_rx_ms_;
}

void ESP32Twai::record_id_(const twai_message_t &msg) {
  // Cap the table so a noisy bus with random IDs cannot eat RAM.
  auto it = this->id_stats_.find(msg.identifier);
  if (it == this->id_stats_.end()) {
    if (this->id_stats_.size() >= 512)
      return;
    it = this->id_stats_.emplace(msg.identifier, IdStats{}).first;
  }
  IdStats &s = it->second;
  s.total++;
  s.interval++;
  s.dlc = msg.data_length_code;
  if (!msg.rtr)
    memcpy(s.last_data, msg.data, 8);
}

void ESP32Twai::log_id_stats_() {
  float secs = this->id_stats_interval_ms_ / 1000.0f;
  twai_status_info_t st{};
  bool have_st = this->get_status_(&st);
  ESP_LOGI(TAG,
           "---- CAN ID table: %u ids, %.0f frames/s total, rx=%" PRIu32 " tx=%" PRIu32 " dropped=%" PRIu32
           " state=%s TEC=%" PRIu32 " REC=%" PRIu32 " tx_pending=%" PRIu32 " bus_err=%" PRIu32 " ----",
           (unsigned) this->id_stats_.size(), this->rx_rate_, this->rx_total_, this->tx_total_, this->rx_dropped_,
           this->get_bus_state().c_str(), have_st ? st.tx_error_counter : 0, have_st ? st.rx_error_counter : 0,
           have_st ? st.msgs_to_tx : 0, have_st ? st.bus_error_count : 0);
  for (auto &kv : this->id_stats_) {
    IdStats &s = kv.second;
    char data[3 * 8 + 1] = {0};
    for (int i = 0; i < s.dlc && i < 8; i++) {
      snprintf(data + i * 3, 4, "%02X ", s.last_data[i]);
    }
    ESP_LOGI(TAG, "  0x%03" PRIx32 "  %6.1f /s  total %8" PRIu32 "  [%d] %s", kv.first, s.interval / secs, s.total,
             s.dlc, data);
    s.interval = 0;
  }
}

// ---------------------------------------------------------------------------
// UDP streaming
// ---------------------------------------------------------------------------

void ESP32Twai::udp_setup_() {
  this->udp_setup_done_ = true;
  if (this->udp_port_ == 0)
    return;

  this->udp_sock_ = socket::socket_ip(SOCK_DGRAM, 0);
  if (!this->udp_sock_) {
    ESP_LOGW(TAG, "UDP socket creation failed");
    return;
  }
  this->udp_sock_->setblocking(false);

  struct sockaddr_storage bind_addr;
  socklen_t bind_len = socket::set_sockaddr_any((struct sockaddr *) &bind_addr, sizeof(bind_addr), this->udp_port_);
  if (bind_len == 0 || this->udp_sock_->bind((struct sockaddr *) &bind_addr, bind_len) != 0) {
    ESP_LOGW(TAG, "UDP bind to port %u failed", this->udp_port_);
    this->udp_sock_ = nullptr;
    return;
  }

  if (!this->udp_dest_ip_.empty()) {
    this->udp_peer_len_ =
        socket::set_sockaddr((struct sockaddr *) &this->udp_peer_, sizeof(this->udp_peer_), this->udp_dest_ip_,
                             this->udp_dest_port_);
    this->udp_peer_valid_ = this->udp_peer_len_ > 0;
    this->udp_peer_static_ = this->udp_peer_valid_;
  }
  ESP_LOGI(TAG, "UDP stream socket ready on port %u", this->udp_port_);
}

void ESP32Twai::udp_append_(int64_t ts_us, const twai_message_t &msg, bool tx) {
  if (!this->udp_sock_ || !this->udp_peer_valid_)
    return;

  if (this->udp_buf_count_ == 0) {
    this->udp_buf_.resize(sizeof(UdpHeader));
    this->udp_buf_started_ms_ = millis();
  }

  UdpFrameRecord rec = {};
  rec.ts_us = (uint64_t) ts_us;
  rec.id_flags = msg.identifier & 0x1FFFFFFFu;
  if (msg.extd)
    rec.id_flags |= (1u << 31);
  if (msg.rtr)
    rec.id_flags |= (1u << 30);
  rec.dlc = msg.data_length_code;
  rec.dir = tx ? 1 : 0;
  if (!msg.rtr)
    memcpy(rec.data, msg.data, 8);

  const uint8_t *p = reinterpret_cast<const uint8_t *>(&rec);
  this->udp_buf_.insert(this->udp_buf_.end(), p, p + sizeof(rec));
  this->udp_buf_count_++;

  if (this->udp_buf_count_ >= UDP_MAX_FRAMES_PER_PACKET) {
    this->udp_flush_();
  }
}

void ESP32Twai::udp_flush_() {
  if (this->udp_buf_count_ == 0)
    return;
  if (this->udp_sock_ && this->udp_peer_valid_) {
    UdpHeader hdr;
    memcpy(hdr.magic, "CANB", 4);
    hdr.version = UDP_PROTO_VERSION;
    hdr.count = this->udp_buf_count_;
    hdr.seq = this->udp_seq_++;
    memcpy(this->udp_buf_.data(), &hdr, sizeof(hdr));
    ssize_t sent = this->udp_sock_->sendto(this->udp_buf_.data(), this->udp_buf_.size(), 0,
                                           (const struct sockaddr *) &this->udp_peer_, this->udp_peer_len_);
    if (sent < 0) {
      this->udp_send_errors_++;
    } else {
      this->udp_packets_sent_++;
    }
  }
  this->udp_buf_count_ = 0;
  this->udp_buf_.clear();
}

void ESP32Twai::udp_poll_rx_() {
  // Service a bounded number of inbound packets per loop.
  for (int i = 0; i < 8; i++) {
    struct sockaddr_storage from;
    socklen_t from_len = sizeof(from);
    ssize_t n = this->udp_sock_->recvfrom(this->udp_rx_buf_, sizeof(this->udp_rx_buf_), (struct sockaddr *) &from,
                                          &from_len);
    if (n <= 0)
      break;
    this->udp_handle_packet_(this->udp_rx_buf_, (size_t) n, (const struct sockaddr *) &from, from_len);
  }
}

void ESP32Twai::udp_handle_packet_(const uint8_t *buf, size_t len, const struct sockaddr *from, socklen_t from_len) {
  if (len < sizeof(UdpHeader))
    return;
  UdpHeader hdr;
  memcpy(&hdr, buf, sizeof(hdr));
  if (hdr.version != UDP_PROTO_VERSION)
    return;

  bool hello = memcmp(hdr.magic, "CANH", 4) == 0;
  bool transmit = memcmp(hdr.magic, "CANT", 4) == 0;
  if (!hello && !transmit)
    return;

  // Any valid packet (re)registers the sender as the stream peer unless a static destination is configured.
  if (!this->udp_peer_static_) {
    if (!this->udp_peer_valid_ || from_len != this->udp_peer_len_ || memcmp(from, &this->udp_peer_, from_len) != 0) {
      memcpy(&this->udp_peer_, from, from_len);
      this->udp_peer_len_ = from_len;
      this->udp_peer_valid_ = true;
      ESP_LOGI(TAG, "UDP peer registered, streaming frames");
    }
  }
  this->udp_peer_last_seen_ = millis();

  if (!transmit)
    return;

  size_t offset = sizeof(UdpHeader);
  for (uint8_t i = 0; i < hdr.count && offset + sizeof(UdpFrameRecord) <= len; i++, offset += sizeof(UdpFrameRecord)) {
    UdpFrameRecord rec;
    memcpy(&rec, buf + offset, sizeof(rec));
    bool extd = (rec.id_flags >> 31) & 1;
    bool rtr = (rec.id_flags >> 30) & 1;
    uint32_t id = rec.id_flags & 0x1FFFFFFFu;
    uint8_t dlc = rec.dlc > 8 ? 8 : rec.dlc;
    std::vector<uint8_t> data(rec.data, rec.data + dlc);
    // send_data() -> send_message() enforces listen-only.
    this->send_data(id, extd, rtr, data);
  }
}

}  // namespace esp32_twai
}  // namespace esphome

#endif  // USE_ESP32

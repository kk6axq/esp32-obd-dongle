// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Lukas Severinghaus

#include "ble_serial.h"

#include "config.h"

#if OBD_BLE_ENABLE

#include <string.h>

#include "bus.h"
#include "elm327.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

#define ELM_TASK_STACK 6144

static const char *TAG = "ble";

// Bytes received from the app wait here for the interpreter task. An app
// sends one short command at a time; anything beyond this is dropped.
#define RX_BUFFER_SIZE   1024
// Give up on a notification if the stack cannot take it for this long.
#define NOTIFY_RETRY_MS  1000

// "ELM327 BLE" adapter layout: FFF1 notifies (adapter -> app), FFF2 is
// written (app -> adapter). Many apps look for exactly these UUIDs.
static const ble_uuid16_t UUID_FFF0 = BLE_UUID16_INIT(0xFFF0);
static const ble_uuid16_t UUID_FFF1 = BLE_UUID16_INIT(0xFFF1);
static const ble_uuid16_t UUID_FFF2 = BLE_UUID16_INIT(0xFFF2);

// Nordic UART Service, 6E40000x-B5A3-F393-E0A9-E50E24DCCA9E.
// RX (0002) is written by the app, TX (0003) notifies.
#define NUS_UUID(n) BLE_UUID128_INIT(0x9E, 0xCA, 0xDC, 0x24, 0x0E, 0xE5, 0xA9, 0xE0, \
                                     0x93, 0xF3, 0xA3, 0xB5, (n), 0x00, 0x40, 0x6E)
static const ble_uuid128_t UUID_NUS = NUS_UUID(0x01);
static const ble_uuid128_t UUID_NUS_RX = NUS_UUID(0x02);
static const ble_uuid128_t UUID_NUS_TX = NUS_UUID(0x03);

#if OBD_BLE_PASSKEY
#define WRITE_FLAGS  (BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP | \
                      BLE_GATT_CHR_F_WRITE_ENC | BLE_GATT_CHR_F_WRITE_AUTHEN)
#define NOTIFY_FLAGS (BLE_GATT_CHR_F_NOTIFY | BLE_GATT_CHR_F_READ | \
                      BLE_GATT_CHR_F_READ_ENC | BLE_GATT_CHR_F_READ_AUTHEN)
#else
#define WRITE_FLAGS  (BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP)
#define NOTIFY_FLAGS (BLE_GATT_CHR_F_NOTIFY | BLE_GATT_CHR_F_READ)
#endif

static uint16_t s_fff1_handle;
static uint16_t s_nus_tx_handle;
static uint8_t s_own_addr_type;

// Connection state, written by the NimBLE host task and read by the
// interpreter task. `s_session` changes on every connect and disconnect so
// the interpreter can tell that it is talking to someone new.
static volatile uint16_t s_conn = BLE_HS_CONN_HANDLE_NONE;
static volatile bool s_fff1_subscribed;
static volatile bool s_nus_subscribed;
static volatile uint32_t s_session;

static StreamBufferHandle_t s_rx;
static elm_t s_elm;

static void advertise(void);

// --- GATT ---------------------------------------------------------------------

static int on_write(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    if (ctxt->op != BLE_GATT_ACCESS_OP_WRITE_CHR) {
        return BLE_ATT_ERR_UNLIKELY;
    }
    for (struct os_mbuf *om = ctxt->om; om != NULL; om = SLIST_NEXT(om, om_next)) {
        // Zero timeout: this runs on the BLE host task and must not block.
        // If the interpreter is that far behind, the excess is dropped.
        xStreamBufferSend(s_rx, om->om_data, om->om_len, 0);
    }
    return 0;
}

static int on_read(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    // The notify characteristics are readable only because some apps
    // refuse a characteristic that is not. There is nothing to read.
    return ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR ? 0 : BLE_ATT_ERR_UNLIKELY;
}

static const struct ble_gatt_svc_def GATT_SERVICES[] = {
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = &UUID_FFF0.u,
        .characteristics = (struct ble_gatt_chr_def[]){
            { .uuid = &UUID_FFF1.u, .access_cb = on_read, .flags = NOTIFY_FLAGS,
              .val_handle = &s_fff1_handle },
            { .uuid = &UUID_FFF2.u, .access_cb = on_write, .flags = WRITE_FLAGS },
            { 0 },
        },
    },
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = &UUID_NUS.u,
        .characteristics = (struct ble_gatt_chr_def[]){
            { .uuid = &UUID_NUS_RX.u, .access_cb = on_write, .flags = WRITE_FLAGS },
            { .uuid = &UUID_NUS_TX.u, .access_cb = on_read, .flags = NOTIFY_FLAGS,
              .val_handle = &s_nus_tx_handle },
            { 0 },
        },
    },
    { 0 },
};

// --- GAP ----------------------------------------------------------------------

#if OBD_BLE_PASSKEY
static bool link_is_secure(uint16_t conn)
{
    struct ble_gap_conn_desc desc;
    return ble_gap_conn_find(conn, &desc) == 0 && desc.sec_state.encrypted &&
           desc.sec_state.authenticated;
}
#endif

static int on_gap_event(struct ble_gap_event *event, void *arg)
{
    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (event->connect.status != 0) {
            advertise();
            break;
        }
        ESP_LOGI(TAG, "client connected");
        s_fff1_subscribed = false;
        s_nus_subscribed = false;
        s_session++;
        s_conn = event->connect.conn_handle;
#if OBD_BLE_PASSKEY
        ble_gap_security_initiate(event->connect.conn_handle);
#endif
        break;

    case BLE_GAP_EVENT_DISCONNECT:
        ESP_LOGI(TAG, "client disconnected (reason 0x%x)", event->disconnect.reason);
        s_conn = BLE_HS_CONN_HANDLE_NONE;
        s_session++;
        bus_client_gone(BUS_USER_BLE);
        advertise();
        break;

    case BLE_GAP_EVENT_ADV_COMPLETE:
        advertise();
        break;

    case BLE_GAP_EVENT_SUBSCRIBE:
        if (event->subscribe.attr_handle == s_fff1_handle) {
            s_fff1_subscribed = event->subscribe.cur_notify;
        } else if (event->subscribe.attr_handle == s_nus_tx_handle) {
            s_nus_subscribed = event->subscribe.cur_notify;
        }
        break;

#if OBD_BLE_PASSKEY
    case BLE_GAP_EVENT_PASSKEY_ACTION:
        if (event->passkey.params.action == BLE_SM_IOACT_DISP) {
            // "Display" role with a fixed passkey: the user types the
            // configured number on the phone.
            struct ble_sm_io io = { .action = BLE_SM_IOACT_DISP, .passkey = OBD_BLE_PASSKEY };
            ble_sm_inject_io(event->passkey.conn_handle, &io);
        }
        break;

    case BLE_GAP_EVENT_REPEAT_PAIRING: {
        // The phone forgot the bond; drop ours and pair again.
        struct ble_gap_conn_desc desc;
        if (ble_gap_conn_find(event->repeat_pairing.conn_handle, &desc) == 0) {
            ble_store_util_delete_peer(&desc.peer_id_addr);
        }
        return BLE_GAP_REPEAT_PAIRING_RETRY;
    }
#endif

    default:
        break;
    }
    return 0;
}

static void advertise(void)
{
    // Advertising data: flags, the FFF0 service and the name. The 128-bit
    // NUS UUID does not fit next to them and goes in the scan response.
    const char *name = ble_svc_gap_device_name();
    struct ble_hs_adv_fields fields = {
        .flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP,
        .uuids16 = &UUID_FFF0,
        .num_uuids16 = 1,
        .uuids16_is_complete = 1,
        .name = (const uint8_t *)name,
        .name_len = (uint8_t)strlen(name),
        .name_is_complete = 1,
    };
    // 31 bytes total: 3 for flags, 4 for the UUID, 2 for the name header.
    if (fields.name_len > 22) {
        fields.name_len = 22;
        fields.name_is_complete = 0;
    }
    struct ble_hs_adv_fields scan_rsp = {
        .uuids128 = &UUID_NUS,
        .num_uuids128 = 1,
        .uuids128_is_complete = 1,
    };
    int rc = ble_gap_adv_set_fields(&fields);
    if (rc == 0) {
        rc = ble_gap_adv_rsp_set_fields(&scan_rsp);
    }
    if (rc == 0) {
        struct ble_gap_adv_params params = {
            .conn_mode = BLE_GAP_CONN_MODE_UND,
            .disc_mode = BLE_GAP_DISC_MODE_GEN,
        };
        rc = ble_gap_adv_start(s_own_addr_type, NULL, BLE_HS_FOREVER, &params,
                               on_gap_event, NULL);
    }
    if (rc != 0 && rc != BLE_HS_EALREADY) {
        ESP_LOGE(TAG, "advertising failed: %d", rc);
    }
}

static void on_sync(void)
{
    int rc = ble_hs_util_ensure_addr(0);
    if (rc == 0) {
        rc = ble_hs_id_infer_auto(0, &s_own_addr_type);
    }
    if (rc != 0) {
        ESP_LOGE(TAG, "no usable address: %d", rc);
        return;
    }
    advertise();
}

static void on_reset(int reason)
{
    ESP_LOGW(TAG, "host reset, reason %d", reason);
}

static void host_task(void *arg)
{
    nimble_port_run();
    nimble_port_freertos_deinit();
}

// --- ELM327 glue ----------------------------------------------------------------

static void notify(uint16_t conn, uint16_t handle, const char *data, size_t len)
{
    uint16_t mtu = ble_att_mtu(conn);
    size_t chunk = mtu > 3 ? mtu - 3u : 20u;

    while (len > 0 && s_conn == conn) {
        size_t n = len < chunk ? len : chunk;
        int rc = BLE_HS_ENOMEM;
        // The stack runs out of buffers when notifications are produced
        // faster than the radio sends them. Wait for it to catch up.
        for (int waited = 0; waited < NOTIFY_RETRY_MS && s_conn == conn; waited += 5) {
            struct os_mbuf *om = ble_hs_mbuf_from_flat(data, (uint16_t)n);
            rc = om ? ble_gatts_notify_custom(conn, handle, om) : BLE_HS_ENOMEM;
            if (rc != BLE_HS_ENOMEM && rc != BLE_HS_EBUSY) {
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(5));
        }
        if (rc != 0) {
            return;   // disconnected or stuck; drop the rest
        }
        data += n;
        len -= n;
    }
}

static void elm_write(void *ctx, const char *data, size_t len)
{
    uint16_t conn = s_conn;
    if (conn == BLE_HS_CONN_HANDLE_NONE) {
        return;
    }
#if OBD_BLE_PASSKEY
    if (!link_is_secure(conn)) {
        return;
    }
#endif
    if (s_fff1_subscribed) {
        notify(conn, s_fff1_handle, data, len);
    }
    if (s_nus_subscribed) {
        notify(conn, s_nus_tx_handle, data, len);
    }
}

static int elm_poll_input(void *ctx)
{
    if (s_conn == BLE_HS_CONN_HANDLE_NONE) {
        return ELM_INPUT_CLOSED;
    }
    uint8_t byte;
    return xStreamBufferReceive(s_rx, &byte, 1, 0) == 1 ? byte : ELM_INPUT_NONE;
}

static bool elm_bus_acquire(void *ctx)
{
    return bus_acquire(BUS_USER_BLE);
}

static void elm_bus_release(void *ctx)
{
    bus_release(BUS_USER_BLE);
}

static void elm_task(void *arg)
{
    uint32_t session = s_session;
    uint8_t buf[128];

    for (;;) {
        size_t n = xStreamBufferReceive(s_rx, buf, sizeof(buf), pdMS_TO_TICKS(200));
        if (session != s_session) {
            // A different client (or none): forget everything the previous
            // one set up, including input it left behind.
            session = s_session;
            while (xStreamBufferReceive(s_rx, buf, sizeof(buf), 0) > 0) {
            }
            elm_reset(&s_elm);
            continue;
        }
        if (n > 0) {
            elm_feed(&s_elm, buf, n);
        }
    }
}

// --- Start -----------------------------------------------------------------------

#if OBD_BLE_PASSKEY
void ble_store_config_init(void);
#endif

void ble_serial_start(void)
{
    static const elm_io_t io = {
        .write = elm_write,
        .poll_input = elm_poll_input,
        .bus_acquire = elm_bus_acquire,
        .bus_release = elm_bus_release,
        .voltage = OBD_ELM_VOLTAGE,
    };
    s_rx = xStreamBufferCreate(RX_BUFFER_SIZE, 1);
    elm_init(&s_elm, bus_link(), &io);

    esp_err_t err = nimble_port_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "NimBLE init failed: %s", esp_err_to_name(err));
        return;
    }
    ble_hs_cfg.sync_cb = on_sync;
    ble_hs_cfg.reset_cb = on_reset;
#if OBD_BLE_PASSKEY
    ble_hs_cfg.sm_io_cap = BLE_SM_IO_CAP_DISP_ONLY;
    ble_hs_cfg.sm_bonding = 1;
    ble_hs_cfg.sm_mitm = 1;
    ble_hs_cfg.sm_sc = 1;
    ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.store_status_cb = ble_store_util_status_rr;
    ble_store_config_init();
#endif

    ble_svc_gap_init();
    ble_svc_gatt_init();
    int rc = ble_gatts_count_cfg(GATT_SERVICES);
    if (rc == 0) {
        rc = ble_gatts_add_svcs(GATT_SERVICES);
    }
    if (rc != 0) {
        ESP_LOGE(TAG, "GATT registration failed: %d", rc);
        return;
    }
    ble_svc_gap_device_name_set(OBD_BLE_NAME);

    xTaskCreate(elm_task, "elm_ble", ELM_TASK_STACK, NULL, 5, NULL);
    nimble_port_freertos_init(host_task);
    ESP_LOGI(TAG, "advertising as \"%s\"", OBD_BLE_NAME);
}

bool ble_serial_connected(void)
{
    return s_conn != BLE_HS_CONN_HANDLE_NONE;
}

#else // !OBD_BLE_ENABLE

void ble_serial_start(void) {}
bool ble_serial_connected(void) { return false; }

#endif

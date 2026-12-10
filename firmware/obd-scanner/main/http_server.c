// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Lukas Severinghaus
//
// All handlers run on the single HTTP server task, so the state in this
// file needs no locking of its own. The CAN bus is shared with the ELM327
// transports and is taken through bus_acquire() for each request.
//
// Rule for the API: GET never causes traffic on the vehicle bus. Anything
// that transmits is a POST, so link previews and captive-portal probes
// cannot trigger it.

#include "http_server.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ble_serial.h"
#include "bus.h"
#include "cJSON.h"
#include "config.h"
#include "elm327.h"
#include "esp_app_desc.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "obd.h"
#include "tcp_serial.h"
#include "wifi_ap.h"

static const char *TAG = "http";

#define PORTAL_URL          "http://" WIFI_AP_IP_STR "/"
// PIDs per /api/live request; bounds how long one request holds the bus.
#define LIVE_MAX_PIDS       8
// Console: longest command line, reply buffer, and how long a command
// that runs until interrupted (ATMA) is allowed to go on.
#define CONSOLE_MAX_LINE    300
#define CONSOLE_MAX_REPLY   4096
#define CONSOLE_RUN_MS      1500

extern const char index_html_start[] asm("_binary_index_html_start");
extern const char index_html_end[] asm("_binary_index_html_end");

// --- Web scanner state ----------------------------------------------------------

static obd_t s_obd;
static obd_scan_t s_scan;

// What /api/connect learned about the vehicle. Valid while
// s_obd.protocol != OBD_PROTO_NONE.
static struct {
    char       vin[18];
    uint8_t    pids[32];
    obd_info_t names[OBD_MAX_ECUS];
    size_t     name_count;
    obd_info_t cal_ids[OBD_MAX_ECUS];
    size_t     cal_id_count;
} s_vehicle;

static elm_t s_console;
static char s_console_reply[CONSOLE_MAX_REPLY];
static size_t s_console_len;
static int64_t s_console_deadline_us;

// --- Small helpers ---------------------------------------------------------------

static void ecu_text(uint32_t id, char out[9])
{
    snprintf(out, 9, id > 0x7FF ? "%08X" : "%03X", (unsigned)id);
}

static void add_hex_byte(cJSON *obj, const char *key, uint8_t value)
{
    char text[3];
    snprintf(text, sizeof(text), "%02X", value);
    cJSON_AddStringToObject(obj, key, text);
}

static void add_ecu(cJSON *obj, uint32_t id)
{
    char text[9];
    ecu_text(id, text);
    cJSON_AddStringToObject(obj, "ecu", text);
}

static esp_err_t send_json(httpd_req_t *req, const char *status, cJSON *root)
{
    char *text = root ? cJSON_PrintUnformatted(root) : NULL;
    cJSON_Delete(root);
    if (text == NULL) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "out of memory");
    }
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    esp_err_t err = httpd_resp_sendstr(req, text);
    free(text);
    return err;
}

static esp_err_t send_error(httpd_req_t *req, const char *status, const char *code,
                            const char *message)
{
    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "error", code);
    cJSON_AddStringToObject(root, "message", message);
    if (strcmp(code, "busy") == 0) {
        cJSON_AddStringToObject(root, "owner", bus_user_name(bus_active_client()));
    }
    return send_json(req, status, root);
}

static esp_err_t send_busy(httpd_req_t *req)
{
    return send_error(req, "409 Conflict", "busy",
                      "The CAN bus is in use by another client.");
}

static esp_err_t send_obd_error(httpd_req_t *req, obd_status_t st)
{
    switch (st) {
    case OBD_ERR_NOT_CONNECTED:
        return send_error(req, "503 Service Unavailable", "not_connected",
                          "Not connected to a vehicle. Connect first.");
    case OBD_ERR_BUS:
        return send_error(req, "503 Service Unavailable", "bus_error",
                          "The vehicle stopped acknowledging. Is the ignition on?");
    default:
        return send_error(req, "503 Service Unavailable", "no_response",
                          "No answer from the vehicle.");
    }
}

static bool query_value(httpd_req_t *req, const char *key, char *out, size_t out_size)
{
    char query[128];
    return httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK &&
           httpd_query_key_value(query, key, out, out_size) == ESP_OK;
}

static const char *nrc_text(uint8_t nrc)
{
    switch (nrc) {
    case 0x10: return "general reject";
    case 0x11: return "service not supported";
    case 0x12: return "sub-function not supported";
    case 0x21: return "busy, repeat request";
    case 0x22: return "conditions not correct";
    case 0x31: return "request out of range";
    case 0x33: return "security access denied";
    default:   return "refused";
    }
}

// --- JSON builders ---------------------------------------------------------------

static const char *info_for(const obd_info_t *list, size_t count, uint32_t ecu)
{
    for (size_t i = 0; i < count; i++) {
        if (list[i].ecu == ecu && list[i].text[0] != '\0') {
            return list[i].text;
        }
    }
    return NULL;
}

static cJSON *pid_json(const obd_pid_info_t *info)
{
    cJSON *p = cJSON_CreateObject();
    add_hex_byte(p, "pid", info->pid);
    cJSON_AddStringToObject(p, "name", info->name);
    cJSON_AddStringToObject(p, "unit", info->unit);
    cJSON_AddNumberToObject(p, "decimals", info->decimals);
    return p;
}

static cJSON *vehicle_json(void)
{
    if (s_obd.protocol == OBD_PROTO_NONE) {
        return cJSON_CreateNull();
    }
    cJSON *v = cJSON_CreateObject();
    cJSON_AddStringToObject(v, "protocol", obd_protocol_name(s_obd.protocol));
    cJSON_AddNumberToObject(v, "protocol_id", s_obd.protocol);
    if (s_vehicle.vin[0]) {
        cJSON_AddStringToObject(v, "vin", s_vehicle.vin);
    } else {
        cJSON_AddNullToObject(v, "vin");
    }

    cJSON *ecus = cJSON_AddArrayToObject(v, "ecus");
    for (size_t i = 0; i < s_obd.ecu_count; i++) {
        cJSON *e = cJSON_CreateObject();
        char id[9];
        ecu_text(s_obd.ecu_ids[i], id);
        cJSON_AddStringToObject(e, "id", id);
        const char *name = info_for(s_vehicle.names, s_vehicle.name_count, s_obd.ecu_ids[i]);
        const char *cal = info_for(s_vehicle.cal_ids, s_vehicle.cal_id_count, s_obd.ecu_ids[i]);
        if (name) {
            cJSON_AddStringToObject(e, "name", name);
        }
        if (cal) {
            cJSON_AddStringToObject(e, "calibration", cal);
        }
        cJSON_AddItemToArray(ecus, e);
    }

    // Live data the vehicle offers and this firmware can decode.
    cJSON *pids = cJSON_AddArrayToObject(v, "pids");
    size_t n;
    const obd_pid_info_t *table = obd_pid_table(&n);
    for (size_t i = 0; i < n; i++) {
        if (obd_pid_supported(s_vehicle.pids, table[i].pid)) {
            cJSON_AddItemToArray(pids, pid_json(&table[i]));
        }
    }
    return v;
}

static cJSON *status_json(void)
{
    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "firmware", esp_app_get_description()->version);
    cJSON_AddStringToObject(root, "ssid", wifi_ap_ssid());

    cJSON *bus = cJSON_AddObjectToObject(root, "bus");
    cJSON_AddStringToObject(bus, "selected", bus_selection() == 1 ? "alt" : "obd");
    bus_user_t owner = bus_active_client();
    if (owner == BUS_USER_NONE) {
        cJSON_AddNullToObject(bus, "in_use_by");
    } else {
        cJSON_AddStringToObject(bus, "in_use_by", bus_user_name(owner));
    }

    cJSON *clients = cJSON_AddObjectToObject(root, "clients");
    cJSON_AddBoolToObject(clients, "ble", ble_serial_connected());
    cJSON_AddBoolToObject(clients, "tcp", tcp_serial_connected());
    cJSON_AddNumberToObject(clients, "wifi", wifi_ap_station_count());

    cJSON *elm = cJSON_AddObjectToObject(root, "elm327");
    if (OBD_BLE_ENABLE) {
        cJSON_AddStringToObject(elm, "ble_name", OBD_BLE_NAME);
    } else {
        cJSON_AddNullToObject(elm, "ble_name");
    }
    if (OBD_TCP_ENABLE) {
        cJSON_AddNumberToObject(elm, "tcp_port", OBD_TCP_PORT);
    } else {
        cJSON_AddNullToObject(elm, "tcp_port");
    }

    cJSON_AddItemToObject(root, "vehicle", vehicle_json());
    return root;
}

static cJSON *dtc_list_json(const obd_dtc_t *list, size_t count, bool answered)
{
    if (!answered) {
        return cJSON_CreateNull();
    }
    cJSON *arr = cJSON_CreateArray();
    for (size_t i = 0; i < count; i++) {
        cJSON *d = cJSON_CreateObject();
        char code[6];
        dtc_format(list[i].code, code);
        cJSON_AddStringToObject(d, "code", code);
        add_ecu(d, list[i].ecu);
        cJSON_AddItemToArray(arr, d);
    }
    return arr;
}

static cJSON *scan_json(const obd_scan_t *scan)
{
    cJSON *root = cJSON_CreateObject();
    bool mil = false;
    unsigned total = 0;

    cJSON *ecus = cJSON_CreateArray();
    for (size_t i = 0; i < scan->status_count; i++) {
        const obd_monitor_status_t *s = &scan->status[i];
        mil = mil || s->mil;
        total += s->dtc_count;

        cJSON *e = cJSON_CreateObject();
        add_ecu(e, s->ecu);
        cJSON_AddBoolToObject(e, "mil", s->mil);
        cJSON_AddNumberToObject(e, "dtc_count", s->dtc_count);
        cJSON_AddStringToObject(e, "ignition", s->compression_ignition ? "compression" : "spark");
        cJSON *monitors = cJSON_AddArrayToObject(e, "monitors");
        for (unsigned bit = 0; bit < 16; bit++) {
            const char *name = obd_monitor_name(s->compression_ignition, bit);
            if (name == NULL || !(s->available & (1u << bit))) {
                continue;
            }
            cJSON *m = cJSON_CreateObject();
            cJSON_AddStringToObject(m, "name", name);
            cJSON_AddBoolToObject(m, "complete", !(s->incomplete & (1u << bit)));
            cJSON_AddItemToArray(monitors, m);
        }
        cJSON_AddItemToArray(ecus, e);
    }
    cJSON_AddBoolToObject(root, "mil", mil);
    cJSON_AddNumberToObject(root, "dtc_count", total);
    cJSON_AddItemToObject(root, "ecus", ecus);

    cJSON_AddItemToObject(root, "stored",
                          dtc_list_json(scan->stored, scan->stored_count, scan->stored_answered));
    cJSON_AddItemToObject(root, "pending",
                          dtc_list_json(scan->pending, scan->pending_count, scan->pending_answered));
    cJSON_AddItemToObject(root, "permanent",
                          dtc_list_json(scan->permanent, scan->permanent_count,
                                        scan->permanent_answered));

    if (!scan->freeze.present) {
        cJSON_AddNullToObject(root, "freeze_frame");
    } else {
        cJSON *ff = cJSON_AddObjectToObject(root, "freeze_frame");
        char code[6];
        dtc_format(scan->freeze.dtc, code);
        cJSON_AddStringToObject(ff, "dtc", code);
        add_ecu(ff, scan->freeze.ecu);
        cJSON *values = cJSON_AddArrayToObject(ff, "values");
        for (size_t i = 0; i < scan->freeze.value_count; i++) {
            const obd_pid_info_t *info = obd_pid_info(scan->freeze.values[i].pid);
            cJSON *v = pid_json(info);
            cJSON_AddNumberToObject(v, "value", round(scan->freeze.values[i].value * 1000) / 1000);
            cJSON_AddItemToArray(values, v);
        }
    }
    return root;
}

// --- API handlers ----------------------------------------------------------------

static esp_err_t status_get(httpd_req_t *req)
{
    return send_json(req, "200 OK", status_json());
}

static esp_err_t connect_post(httpd_req_t *req)
{
    if (!bus_acquire(BUS_USER_WEB)) {
        return send_busy(req);
    }
    memset(&s_vehicle, 0, sizeof(s_vehicle));
    obd_status_t st = obd_detect(&s_obd);
    if (st == OBD_OK) {
        obd_read_supported_pids(&s_obd, 0x01, s_vehicle.pids);

        // Ask only for the vehicle information items the ECUs list as
        // supported; older vehicles have none of them.
        uint8_t info[32];
        if (obd_read_supported_pids(&s_obd, 0x09, info) == OBD_OK) {
            if (obd_pid_supported(info, 0x02)) {
                obd_read_vin(&s_obd, s_vehicle.vin);
            }
            if (obd_pid_supported(info, 0x04)) {
                obd_read_info(&s_obd, 0x04, s_vehicle.cal_ids, OBD_MAX_ECUS,
                              &s_vehicle.cal_id_count);
            }
            if (obd_pid_supported(info, 0x0A)) {
                obd_read_info(&s_obd, 0x0A, s_vehicle.names, OBD_MAX_ECUS,
                              &s_vehicle.name_count);
            }
        }
    }
    bus_release(BUS_USER_WEB);

    // The protocol is cleared again if the vehicle went away in between.
    if (st != OBD_OK || s_obd.protocol == OBD_PROTO_NONE) {
        return send_error(req, "503 Service Unavailable", "no_response",
                          "No OBD-II answer on this bus. Is the ignition on?");
    }
    return send_json(req, "200 OK", status_json());
}

static esp_err_t scan_post(httpd_req_t *req)
{
    if (!bus_acquire(BUS_USER_WEB)) {
        return send_busy(req);
    }
    obd_status_t st = obd_scan(&s_obd, &s_scan);
    bus_release(BUS_USER_WEB);
    if (st != OBD_OK) {
        return send_obd_error(req, st);
    }
    return send_json(req, "200 OK", scan_json(&s_scan));
}

static esp_err_t live_post(httpd_req_t *req)
{
    char list[4 * LIVE_MAX_PIDS];
    if (!query_value(req, "pids", list, sizeof(list))) {
        return send_error(req, "400 Bad Request", "bad_request",
                          "Expected ?pids=0C,0D,... with at most 8 PIDs.");
    }
    // Parse and validate everything before touching the bus. Only PIDs
    // from the decoder table are accepted.
    const obd_pid_info_t *wanted[LIVE_MAX_PIDS];
    size_t count = 0;
    for (char *tok = strtok(list, ","); tok != NULL; tok = strtok(NULL, ",")) {
        char *end;
        unsigned long pid = strtoul(tok, &end, 16);
        const obd_pid_info_t *info = (*end == '\0' && pid <= 0xFF) ? obd_pid_info((uint8_t)pid)
                                                                   : NULL;
        if (info == NULL || count >= LIVE_MAX_PIDS) {
            return send_error(req, "400 Bad Request", "bad_request",
                              "Unknown PID, or more than 8 PIDs.");
        }
        wanted[count++] = info;
    }

    if (!bus_acquire(BUS_USER_WEB)) {
        return send_busy(req);
    }
    cJSON *root = cJSON_CreateObject();
    cJSON *values = cJSON_AddArrayToObject(root, "values");
    obd_status_t st = OBD_OK;
    for (size_t i = 0; i < count; i++) {
        obd_pid_raw_t raw;
        double value;
        st = obd_read_pid_first(&s_obd, wanted[i]->pid, &raw);
        if (st == OBD_ERR_BUS || st == OBD_ERR_NOT_CONNECTED) {
            break;
        }
        cJSON *v = cJSON_CreateObject();
        add_hex_byte(v, "pid", wanted[i]->pid);
        if (st == OBD_OK && obd_pid_decode(wanted[i], raw.data, raw.len, &value)) {
            cJSON_AddNumberToObject(v, "value", round(value * 1000) / 1000);
            add_ecu(v, raw.ecu);
        } else {
            cJSON_AddNullToObject(v, "value");
        }
        cJSON_AddItemToArray(values, v);
        st = OBD_OK;
    }
    bus_release(BUS_USER_WEB);
    if (st != OBD_OK) {
        cJSON_Delete(root);
        return send_obd_error(req, st);
    }
    return send_json(req, "200 OK", root);
}

static esp_err_t clear_post(httpd_req_t *req)
{
    // The confirmation lives in the request itself so that a stray POST to
    // this URL cannot erase anything.
    char confirm[8];
    if (!query_value(req, "confirm", confirm, sizeof(confirm)) || strcmp(confirm, "yes") != 0) {
        return send_error(req, "400 Bad Request", "bad_request",
                          "Clearing codes requires ?confirm=yes.");
    }
    if (!bus_acquire(BUS_USER_WEB)) {
        return send_busy(req);
    }
    obd_clear_result_t results[OBD_MAX_ECUS];
    size_t count;
    obd_status_t st = obd_clear_dtcs(&s_obd, results, OBD_MAX_ECUS, &count);
    bus_release(BUS_USER_WEB);
    if (st != OBD_OK) {
        return send_obd_error(req, st);
    }

    cJSON *root = cJSON_CreateObject();
    cJSON *arr = cJSON_AddArrayToObject(root, "results");
    bool all_ok = true;
    for (size_t i = 0; i < count; i++) {
        cJSON *r = cJSON_CreateObject();
        add_ecu(r, results[i].ecu);
        cJSON_AddBoolToObject(r, "ok", results[i].ok);
        if (!results[i].ok) {
            all_ok = false;
            add_hex_byte(r, "nrc", results[i].nrc);
            cJSON_AddStringToObject(r, "reason", nrc_text(results[i].nrc));
        }
        cJSON_AddItemToArray(arr, r);
    }
    cJSON_AddBoolToObject(root, "ok", all_ok);
    return send_json(req, "200 OK", root);
}

static esp_err_t settings_post(httpd_req_t *req)
{
    char value[8];
    if (!query_value(req, "bus", value, sizeof(value)) ||
        (strcmp(value, "obd") != 0 && strcmp(value, "alt") != 0)) {
        return send_error(req, "400 Bad Request", "bad_request", "Expected ?bus=obd or ?bus=alt.");
    }
    if (bus_active_client() != BUS_USER_NONE || !bus_select(strcmp(value, "alt") == 0 ? 1 : 0)) {
        return send_busy(req);
    }
    // Whatever was known about the vehicle belonged to the other bus.
    obd_disconnect(&s_obd);
    return send_json(req, "200 OK", status_json());
}

// --- Raw console -----------------------------------------------------------------

static void console_write(void *ctx, const char *data, size_t len)
{
    size_t room = sizeof(s_console_reply) - s_console_len;
    if (len > room) {
        len = room;     // reply buffer full: drop the rest
    }
    memcpy(s_console_reply + s_console_len, data, len);
    s_console_len += len;
}

// HTTP is request/response, so there is nobody to press a key. Commands
// that run until interrupted are ended after a fixed time instead.
static int console_poll_input(void *ctx)
{
    return esp_timer_get_time() >= s_console_deadline_us ? ELM_INPUT_CLOSED : ELM_INPUT_NONE;
}

static bool console_bus_acquire(void *ctx)
{
    return bus_acquire(BUS_USER_WEB);
}

static void console_bus_release(void *ctx)
{
    bus_release(BUS_USER_WEB);
}

static void console_run(const char *line, size_t len)
{
    s_console_len = 0;
    s_console_deadline_us = esp_timer_get_time() + CONSOLE_RUN_MS * 1000LL;
    elm_feed(&s_console, (const uint8_t *)line, len);
    elm_feed(&s_console, (const uint8_t *)"\r", 1);
}

static esp_err_t console_post(httpd_req_t *req)
{
    char line[CONSOLE_MAX_LINE + 1];
    if (req->content_len == 0 || req->content_len > CONSOLE_MAX_LINE) {
        return send_error(req, "400 Bad Request", "bad_request",
                          "Expected one command line of at most 300 characters.");
    }
    size_t got = 0;
    while (got < req->content_len) {
        int n = httpd_req_recv(req, line + got, req->content_len - got);
        if (n <= 0) {
            return ESP_FAIL;
        }
        got += (size_t)n;
    }
    // One line per request: stop at the first line break.
    size_t len = 0;
    while (len < got && line[len] != '\r' && line[len] != '\n') {
        len++;
    }
    console_run(line, len);

    httpd_resp_set_type(req, "text/plain");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, s_console_reply, (ssize_t)s_console_len);
}

// --- Page and captive portal -----------------------------------------------------

static esp_err_t redirect_to_portal(httpd_req_t *req)
{
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", PORTAL_URL);
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, "Redirecting to " PORTAL_URL "\n");
}

static esp_err_t root_get(httpd_req_t *req)
{
    // "/" asked of some other host name is a connectivity probe or a page
    // the phone tried to load before noticing there is no internet.
    char host[64];
    if (httpd_req_get_hdr_value_str(req, "Host", host, sizeof(host)) == ESP_OK &&
        strncmp(host, WIFI_AP_IP_STR, strlen(WIFI_AP_IP_STR)) != 0) {
        return redirect_to_portal(req);
    }
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-cache");
    // Embedded as text, so the last byte is a terminating NUL.
    return httpd_resp_send(req, index_html_start, index_html_end - index_html_start - 1);
}

// Everything else that is fetched with GET. This covers the connectivity
// checks operating systems make after joining a network:
//
//   Android   /generate_204, /gen_204          expects 204
//   Apple     /hotspot-detect.html, /library/test/success.html
//   Windows   /connecttest.txt, /ncsi.txt, /redirect
//   Firefox   /canonical.html, /success.txt
//
// None of them gets the answer it expects; all get a redirect to the
// scanner page, which is what makes the OS show its "sign in to network"
// sheet with that page in it.
static esp_err_t catch_all_get(httpd_req_t *req)
{
    return redirect_to_portal(req);
}

void http_server_start(void)
{
    static const elm_io_t console_io = {
        .write = console_write,
        .poll_input = console_poll_input,
        .bus_acquire = console_bus_acquire,
        .bus_release = console_bus_release,
        .voltage = OBD_ELM_VOLTAGE,
    };
    obd_init(&s_obd, bus_link());
    elm_init(&s_console, bus_link(), &console_io);
    console_run("ATE0", 4);
    console_run("ATL0", 4);

    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.stack_size = 8192;
    config.max_uri_handlers = 12;
    config.max_open_sockets = 7;
    // Phones open several connections for their probes and keep them
    // around; recycle the oldest instead of refusing new ones.
    config.lru_purge_enable = true;
    config.uri_match_fn = httpd_uri_match_wildcard;

    httpd_handle_t server = NULL;
    if (httpd_start(&server, &config) != ESP_OK) {
        ESP_LOGE(TAG, "HTTP server did not start");
        return;
    }
    // Order matters: the wildcard has to be registered last.
    static const httpd_uri_t routes[] = {
        { .uri = "/",             .method = HTTP_GET,  .handler = root_get },
        { .uri = "/api/status",   .method = HTTP_GET,  .handler = status_get },
        { .uri = "/api/connect",  .method = HTTP_POST, .handler = connect_post },
        { .uri = "/api/scan",     .method = HTTP_POST, .handler = scan_post },
        { .uri = "/api/live",     .method = HTTP_POST, .handler = live_post },
        { .uri = "/api/clear",    .method = HTTP_POST, .handler = clear_post },
        { .uri = "/api/settings", .method = HTTP_POST, .handler = settings_post },
        { .uri = "/api/console",  .method = HTTP_POST, .handler = console_post },
        { .uri = "/*",            .method = HTTP_GET,  .handler = catch_all_get },
    };
    for (size_t i = 0; i < sizeof(routes) / sizeof(routes[0]); i++) {
        httpd_register_uri_handler(server, &routes[i]);
    }
    ESP_LOGI(TAG, "web scanner at " PORTAL_URL);
}

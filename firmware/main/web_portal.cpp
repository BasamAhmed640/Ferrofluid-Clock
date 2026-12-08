#include "web_portal.hpp"
#include "clock_core/bm8563_codec.hpp"

#ifdef ESP_PLATFORM
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_ota_ops.h"
#include "esp_sntp.h"
#include "esp_system.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

extern const uint8_t index_html_start[] asm("_binary_index_html_start");
extern const uint8_t index_html_end[]   asm("_binary_index_html_end");

namespace {
constexpr const char* TAG = "web_portal";
ferro::drv::PortalCallbacks* g_cbs = nullptr;
bool g_sta_enabled = false;

// Locate JSON key and return pointer to the start of its value (skipping whitespace after ':').
const char* find_json_value(const char* body, const char* key) {
    if (!body || !key) return nullptr;
    char pat[36];
    std::snprintf(pat, sizeof(pat), "\"%s\"", key);
    const std::size_t pat_len = std::strlen(pat);
    const char* p = body;
    while ((p = std::strstr(p, pat)) != nullptr) {
        const char* after = p + pat_len;
        while (*after == ' ' || *after == '\t' || *after == '\r' || *after == '\n') ++after;
        if (*after == ':') {
            ++after;
            while (*after == ' ' || *after == '\t' || *after == '\r' || *after == '\n') ++after;
            return after;
        }
        p += pat_len;
    }
    return nullptr;
}

// Minimal zero-heap JSON field extractors for trusted local LAN config posts
bool extract_int_field(const char* body, const char* key, int64_t& out) {
    const char* p = find_json_value(body, key);
    if (!p) return false;
    char* end = nullptr;
    long long v = std::strtoll(p, &end, 10);
    if (end == p) return false;
    out = static_cast<int64_t>(v);
    return true;
}

bool extract_int_field(const char* body, const char* key, int& out) {
    int64_t v = 0;
    if (!extract_int_field(body, key, v)) return false;
    out = static_cast<int>(v);
    return true;
}

bool extract_bool_field(const char* body, const char* key, bool& out) {
    const char* p = find_json_value(body, key);
    if (!p) return false;
    if (std::strncmp(p, "true", 4) == 0) { out = true; return true; }
    if (std::strncmp(p, "false", 5) == 0) { out = false; return true; }
    return false;
}

bool extract_str_field(const char* body, const char* key, char* out, std::size_t cap) {
    const char* p = find_json_value(body, key);
    if (!p || *p != '"' || cap == 0) return false;
    ++p;
    std::size_t i = 0;
    while (*p && *p != '"' && i + 1 < cap) {
        if (*p == '\\' && p[1] != '\0') ++p;
        out[i++] = *p++;
    }
    out[i] = '\0';
    return true;
}

esp_err_t read_body(httpd_req_t* req, char* buf, std::size_t cap) {
    if (req->content_len <= 0 || static_cast<std::size_t>(req->content_len) >= cap) {
        return ESP_ERR_INVALID_SIZE;
    }
    int total = 0;
    while (total < req->content_len) {
        int got = httpd_req_recv(req, buf + total, req->content_len - total);
        if (got <= 0) {
            if (got == HTTPD_SOCK_ERR_TIMEOUT) continue;
            return ESP_FAIL;
        }
        total += got;
    }
    buf[total] = '\0';
    return ESP_OK;
}

// Drain unused POST bodies so HTTP/1.1 keep-alive connections stay synchronized.
void drain_body(httpd_req_t* req) {
    if (req->content_len <= 0) return;
    char discard[128];
    int rem = req->content_len;
    while (rem > 0) {
        const int want = (rem > static_cast<int>(sizeof(discard))) ? static_cast<int>(sizeof(discard)) : rem;
        const int got = httpd_req_recv(req, discard, want);
        if (got <= 0) {
            if (got == HTTPD_SOCK_ERR_TIMEOUT) continue;
            break;
        }
        rem -= got;
    }
}

void on_wifi_event(void* /*arg*/, esp_event_base_t base, int32_t id, void* /*data*/) {
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED && g_sta_enabled) {
        ESP_LOGW(TAG, "Wi-Fi STA disconnected; reconnecting...");
        esp_wifi_connect();
    }
}

esp_err_t h_root(httpd_req_t* req) {
    httpd_resp_set_type(req, "text/html");
    const std::size_t len = static_cast<std::size_t>(index_html_end - index_html_start);
    return httpd_resp_send(req, reinterpret_cast<const char*>(index_html_start), static_cast<ssize_t>(len));
}

esp_err_t h_status(httpd_req_t* req) {
    char json[512] = "{}";
    if (g_cbs && g_cbs->get_status_json) g_cbs->get_status_json(json, sizeof(json));
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, json);
}

esp_err_t h_config(httpd_req_t* req) {
    char body[512];
    if (read_body(req, body, sizeof(body)) != ESP_OK || !g_cbs) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Bad JSON");
    }
    auto st = g_cbs->get_settings();
    int v = 0;
    bool b = false;
    if (extract_int_field(body, "hold_pct", v))   st.cfg.hold_duty_pct      = static_cast<uint8_t>(v < 0 ? 0 : (v > 100 ? 100 : v));
    if (extract_int_field(body, "max_pct", v))    st.cfg.max_duty_pct       = static_cast<uint8_t>(v < 0 ? 0 : (v > 100 ? 100 : v));
    if (extract_int_field(body, "overlap_ms", v)) st.cfg.cascade_overlap_ms = static_cast<uint16_t>(v < 20 ? 20 : (v > 500 ? 500 : v));
    if (extract_bool_field(body, "use_24h", b))   st.cfg.use_24h            = b;
    extract_str_field(body, "tz", st.tz_posix, sizeof(st.tz_posix));
    extract_str_field(body, "wifi_ssid", st.wifi_ssid, sizeof(st.wifi_ssid));
    extract_str_field(body, "wifi_pass", st.wifi_pass, sizeof(st.wifi_pass));
    st.cfg.sanitize();
    g_cbs->apply_settings(st);
    return h_status(req);
}

esp_err_t h_test(httpd_req_t* req) {
    char body[256];
    if (read_body(req, body, sizeof(body)) != ESP_OK || !g_cbs) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Bad JSON");
    }
    int ch = 0, duty = 0;
    bool all = false;
    const bool has_all  = extract_bool_field(body, "all", all);
    const bool has_ch   = extract_int_field(body, "ch", ch);
    const bool has_duty = extract_int_field(body, "duty", duty);
    if (!has_duty || (!all && (!has_ch || ch < 0 || ch >= ferro::hw::TOTAL_CHANNELS))) {
        (void)has_all;
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid channel or duty");
    }
    if (duty < 0) duty = 0;
    if (duty > 100) duty = 100;

    ferro::IpcCommand cmd{};
    cmd.type = ferro::IpcCmdType::SetManualBench;
    cmd.manual_duties.fill(0u);
    if (all) {
        cmd.manual_duties.fill(static_cast<uint8_t>(duty));
    } else {
        cmd.manual_duties[static_cast<std::size_t>(ch)] = static_cast<uint8_t>(duty);
    }
    g_cbs->push_ipc(cmd);
    return h_status(req);
}

esp_err_t h_sweep(httpd_req_t* req) {
    drain_body(req);
    if (g_cbs) {
        ferro::IpcCommand cmd{};
        cmd.type = ferro::IpcCmdType::TriggerPoolSweep;
        g_cbs->push_ipc(cmd);
    }
    return h_status(req);
}

esp_err_t h_resume(httpd_req_t* req) {
    drain_body(req);
    if (g_cbs) {
        ferro::IpcCommand cmd{};
        cmd.type = ferro::IpcCmdType::ResumeNormalClock;
        g_cbs->push_ipc(cmd);
    }
    return h_status(req);
}

esp_err_t h_estop(httpd_req_t* req) {
    bool active = true;
    if (req->content_len > 0 && req->content_len < 128) {
        char body[128];
        if (read_body(req, body, sizeof(body)) == ESP_OK) {
            extract_bool_field(body, "active", active);
        }
    } else {
        drain_body(req);
    }
    if (g_cbs && g_cbs->set_estop) g_cbs->set_estop(active);
    return h_status(req);
}

esp_err_t h_clear(httpd_req_t* req) {
    drain_body(req);
    if (g_cbs && g_cbs->clear_faults) g_cbs->clear_faults();
    return h_status(req);
}

esp_err_t h_time(httpd_req_t* req) {
    char body[160];
    if (read_body(req, body, sizeof(body)) != ESP_OK || !g_cbs) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Bad JSON");
    }
    int64_t epoch_s = 0;
    if (!extract_int_field(body, "epoch", epoch_s) || epoch_s < 946684800LL) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid epoch");
    }
    time_t sec = static_cast<time_t>(epoch_s);
    struct tm tm_utc{};
    gmtime_r(&sec, &tm_utc);
    ferro::ClockTime ct{};
    ct.year   = static_cast<uint16_t>(tm_utc.tm_year + 1900);
    ct.month  = static_cast<uint8_t>(tm_utc.tm_mon + 1);
    ct.day    = static_cast<uint8_t>(tm_utc.tm_mday);
    ct.hour   = static_cast<uint8_t>(tm_utc.tm_hour);
    ct.minute = static_cast<uint8_t>(tm_utc.tm_min);
    ct.second = static_cast<uint8_t>(tm_utc.tm_sec);
    ct.valid  = true;
    if (!ferro::is_valid_calendar(ct)) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Date out of RTC range");
    }
    if (g_cbs->on_sntp_utc) g_cbs->on_sntp_utc(ct);
    return h_status(req);
}

esp_err_t h_ota(httpd_req_t* req) {
    if (req->content_len <= 0) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Empty OTA image");
    }
    // Safety first: synchronously force all coils OFF (/OE HIGH) before writing flash partitions
    if (g_cbs && g_cbs->set_estop) g_cbs->set_estop(true);

    const esp_partition_t* update_part = esp_ota_get_next_update_partition(nullptr);
    if (!update_part) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "No OTA partition");
    }
    esp_ota_handle_t ota_h = 0;
    if (esp_ota_begin(update_part, OTA_WITH_SEQUENTIAL_WRITES, &ota_h) != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "OTA begin failed");
    }
    char chunk[1024];
    int remaining = req->content_len;
    int timeouts  = 0;
    while (remaining > 0) {
        int r = httpd_req_recv(req, chunk, remaining > static_cast<int>(sizeof(chunk)) ? sizeof(chunk) : remaining);
        if (r == HTTPD_SOCK_ERR_TIMEOUT) {
            if (++timeouts <= 5) continue;
            esp_ota_abort(ota_h);
            return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "OTA recv timeout");
        }
        if (r <= 0) {
            esp_ota_abort(ota_h);
            return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "OTA recv failed");
        }
        timeouts = 0;
        if (esp_ota_write(ota_h, chunk, static_cast<size_t>(r)) != ESP_OK) {
            esp_ota_abort(ota_h);
            return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "OTA write failed");
        }
        remaining -= r;
    }
    if (esp_ota_end(ota_h) != ESP_OK || esp_ota_set_boot_partition(update_part) != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "OTA finalize failed");
    }
    httpd_resp_sendstr(req, "{\"ota\":\"ok\"}");
    vTaskDelay(pdMS_TO_TICKS(250));  // Let TCP ACK/response flush before rebooting
    esp_restart();
    return ESP_OK;
}

void on_sntp_sync(struct timeval* tv) {
    if (!tv || !g_cbs || !g_cbs->on_sntp_utc) return;
    struct tm tm_utc{};
    gmtime_r(&tv->tv_sec, &tm_utc);
    ferro::ClockTime ct{};
    ct.year   = static_cast<uint16_t>(tm_utc.tm_year + 1900);
    ct.month  = static_cast<uint8_t>(tm_utc.tm_mon + 1);
    ct.day    = static_cast<uint8_t>(tm_utc.tm_mday);
    ct.hour   = static_cast<uint8_t>(tm_utc.tm_hour);
    ct.minute = static_cast<uint8_t>(tm_utc.tm_min);
    ct.second = static_cast<uint8_t>(tm_utc.tm_sec);
    ct.valid  = true;
    g_cbs->on_sntp_utc(ct);
}
}  // namespace
#endif

namespace ferro::drv {

bool WebPortal::start(const PersistedSettings& settings, PortalCallbacks cbs) noexcept {
    cbs_ = cbs;
#ifdef ESP_PLATFORM
    g_cbs = &cbs_;
    esp_netif_init();
    esp_event_loop_create_default();
    esp_netif_create_default_wifi_sta();
    esp_netif_create_default_wifi_ap();

    wifi_init_config_t wcfg = WIFI_INIT_CONFIG_DEFAULT();
    esp_wifi_init(&wcfg);

    const bool has_sta = (settings.wifi_ssid[0] != '\0');
    g_sta_enabled = has_sta;
    if (has_sta) {
        esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, &on_wifi_event, nullptr);
    }
    wifi_config_t ap_cfg{};
    std::strncpy(reinterpret_cast<char*>(ap_cfg.ap.ssid), "FerroClock-Setup", sizeof(ap_cfg.ap.ssid) - 1);
    ap_cfg.ap.max_connection = 4;
    ap_cfg.ap.authmode       = WIFI_AUTH_OPEN;

    if (has_sta) {
        wifi_config_t sta_cfg{};
        std::strncpy(reinterpret_cast<char*>(sta_cfg.sta.ssid), settings.wifi_ssid, sizeof(sta_cfg.sta.ssid) - 1);
        std::strncpy(reinterpret_cast<char*>(sta_cfg.sta.password), settings.wifi_pass, sizeof(sta_cfg.sta.password) - 1);
        esp_wifi_set_mode(WIFI_MODE_APSTA);
        esp_wifi_set_config(WIFI_IF_STA, &sta_cfg);
        esp_wifi_set_config(WIFI_IF_AP, &ap_cfg);
    } else {
        esp_wifi_set_mode(WIFI_MODE_AP);
        esp_wifi_set_config(WIFI_IF_AP, &ap_cfg);
    }
    esp_wifi_start();
    if (has_sta) {
        esp_wifi_connect();
        esp_sntp_setoperatingmode(ESP_SNTP_OPMODE_POLL);
        esp_sntp_setservername(0, "pool.ntp.org");
        sntp_set_time_sync_notification_cb(on_sntp_sync);
        esp_sntp_init();
    }

    httpd_config_t hcfg = HTTPD_DEFAULT_CONFIG();
    hcfg.core_id        = 0;  // Pin HTTP server strictly to Core 0 (PRO) — zero Core 1 DMA jitter!
    hcfg.max_uri_handlers = 12;
    httpd_handle_t srv = nullptr;
    if (httpd_start(&srv, &hcfg) != ESP_OK) {
        ESP_LOGE(TAG, "httpd_start failed");
        return false;
    }
    httpd_ = srv;

    const httpd_uri_t uris[] = {
        {"/",           HTTP_GET,  h_root,   nullptr},
        {"/api/status", HTTP_GET,  h_status, nullptr},
        {"/api/config", HTTP_POST, h_config, nullptr},
        {"/api/test",   HTTP_POST, h_test,   nullptr},
        {"/api/sweep",  HTTP_POST, h_sweep,  nullptr},
        {"/api/resume", HTTP_POST, h_resume, nullptr},
        {"/api/estop",  HTTP_POST, h_estop,  nullptr},
        {"/api/clear",  HTTP_POST, h_clear,  nullptr},
        {"/api/time",   HTTP_POST, h_time,   nullptr},
        {"/api/ota",    HTTP_POST, h_ota,    nullptr},
    };
    for (const auto& u : uris) httpd_register_uri_handler(srv, &u);
    ESP_LOGI(TAG, "WebPortal active on Core 0 (STA=%d)", has_sta ? 1 : 0);
#else
    (void)settings;
#endif
    return true;
}

void WebPortal::stop() noexcept {
#ifdef ESP_PLATFORM
    if (httpd_) {
        httpd_stop(static_cast<httpd_handle_t>(httpd_));
        httpd_ = nullptr;
    }
#endif
}

}  // namespace ferro::drv

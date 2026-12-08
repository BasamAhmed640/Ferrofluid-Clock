#include "config_nvs.hpp"

#ifdef ESP_PLATFORM
#include <cstring>
#include "esp_log.h"
#include "nvs.h"
#include "nvs_flash.h"

namespace {
constexpr const char* TAG = "config_nvs";
constexpr const char* kNs = "ferro_cfg";
}
#endif

namespace ferro::drv {

bool nvs_init() noexcept {
#ifdef ESP_PLATFORM
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        err = nvs_flash_init();
    }
    return err == ESP_OK;
#else
    return true;
#endif
}

bool nvs_load_settings(PersistedSettings& out) noexcept {
    out.cfg.sanitize();
#ifdef ESP_PLATFORM
    nvs_handle_t h{};
    if (nvs_open(kNs, NVS_READONLY, &h) != ESP_OK) {
        ESP_LOGI(TAG, "No saved NVS config; using defaults");
        return false;
    }
    size_t sz = sizeof(ClockConfig);
    if (nvs_get_blob(h, "cfg", &out.cfg, &sz) == ESP_OK && sz == sizeof(ClockConfig)) {
        out.cfg.sanitize();
    }
    sz = sizeof(out.tz_posix);
    nvs_get_str(h, "tz", out.tz_posix, &sz);
    sz = sizeof(out.wifi_ssid);
    nvs_get_str(h, "ssid", out.wifi_ssid, &sz);
    sz = sizeof(out.wifi_pass);
    nvs_get_str(h, "pass", out.wifi_pass, &sz);
    nvs_close(h);
    return true;
#else
    return true;
#endif
}

bool nvs_save_settings(const PersistedSettings& in) noexcept {
#ifdef ESP_PLATFORM
    nvs_handle_t h{};
    if (nvs_open(kNs, NVS_READWRITE, &h) != ESP_OK) {
        return false;
    }
    ClockConfig clean = in.cfg;
    clean.sanitize();
    bool ok = (nvs_set_blob(h, "cfg", &clean, sizeof(clean)) == ESP_OK) &&
              (nvs_set_str(h, "tz", in.tz_posix) == ESP_OK) &&
              (nvs_set_str(h, "ssid", in.wifi_ssid) == ESP_OK) &&
              (nvs_set_str(h, "pass", in.wifi_pass) == ESP_OK) &&
              (nvs_commit(h) == ESP_OK);
    nvs_close(h);
    return ok;
#else
    (void)in;
    return true;
#endif
}

}  // namespace ferro::drv

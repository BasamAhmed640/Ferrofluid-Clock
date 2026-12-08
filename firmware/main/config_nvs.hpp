#pragma once
/**
 * @file config_nvs.hpp
 * @brief NVS flash persistence for ClockConfig, POSIX TZ string, and Wi-Fi credentials.
 */

#include <cstddef>
#include "clock_core/types.hpp"

namespace ferro::drv {

struct PersistedSettings {
    ClockConfig cfg{};
    char tz_posix[64]  = "EST5EDT,M3.2.0,M11.1.0";
    char wifi_ssid[33] = "";
    char wifi_pass[65] = "";
};

bool nvs_init() noexcept;
bool nvs_load_settings(PersistedSettings& out) noexcept;
bool nvs_save_settings(const PersistedSettings& in) noexcept;

}  // namespace ferro::drv

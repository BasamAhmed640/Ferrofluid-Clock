#pragma once
/**
 * @file web_portal.hpp
 * @brief Core 0 Wi-Fi STA/SoftAP portal, SNTP time sync, JSON REST API, and OTA uploader.
 */

#include <functional>
#include "clock_core/types.hpp"
#include "clock_core/safety.hpp"
#include "config_nvs.hpp"

namespace ferro::drv {

struct PortalCallbacks {
    std::function<void(char* out, std::size_t cap)> get_status_json;
    std::function<void(const IpcCommand&)>          push_ipc;
    std::function<void(const PersistedSettings&)>   apply_settings;
    std::function<void(bool)>                       set_estop;
    std::function<void()>                           clear_faults;
    std::function<void(const ClockTime&)>           on_sntp_utc;
    std::function<PersistedSettings()>              get_settings;
};

class WebPortal {
public:
    bool start(const PersistedSettings& settings, PortalCallbacks cbs) noexcept;
    void stop() noexcept;

private:
    PortalCallbacks cbs_{};
    void*           httpd_ = nullptr;
};

}  // namespace ferro::drv

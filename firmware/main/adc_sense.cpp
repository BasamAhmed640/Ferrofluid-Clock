#include "adc_sense.hpp"
#include "clock_core/hw_pins.hpp"

#ifdef ESP_PLATFORM
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_log.h"

namespace {
constexpr const char* TAG = "adc_sense";
// GPIO34 maps to ADC1_CHANNEL_6 on ESP32 (usable while Wi-Fi is active!)
constexpr adc_channel_t kSenseChan = ADC_CHANNEL_6;
}
#endif

namespace ferro::drv {

AdcRailSense::~AdcRailSense() {
#ifdef ESP_PLATFORM
    if (cali_handle_) {
        adc_cali_delete_scheme_line_fitting(static_cast<adc_cali_handle_t>(cali_handle_));
        cali_handle_ = nullptr;
    }
    if (unit_handle_) {
        adc_oneshot_del_unit(static_cast<adc_oneshot_unit_handle_t>(unit_handle_));
        unit_handle_ = nullptr;
    }
#endif
}

bool AdcRailSense::init() noexcept {
#ifdef ESP_PLATFORM
    adc_oneshot_unit_handle_t unit = nullptr;
    adc_oneshot_unit_init_cfg_t init_cfg{};
    init_cfg.unit_id = ADC_UNIT_1;
    if (adc_oneshot_new_unit(&init_cfg, &unit) != ESP_OK) {
        ESP_LOGE(TAG, "adc_oneshot_new_unit failed");
        return false;
    }
    unit_handle_ = unit;

    adc_oneshot_chan_cfg_t ch_cfg{};
    ch_cfg.bitwidth = ADC_BITWIDTH_12;
    ch_cfg.atten    = ADC_ATTEN_DB_12;  // Full ~0..3.1 V range (covers 24.4 V TVS clamp -> 2.22 V)
    if (adc_oneshot_config_channel(unit, kSenseChan, &ch_cfg) != ESP_OK) {
        ESP_LOGE(TAG, "adc_oneshot_config_channel failed");
        return false;
    }

    adc_cali_handle_t cali = nullptr;
    adc_cali_line_fitting_config_t cali_cfg{};
    cali_cfg.unit_id  = ADC_UNIT_1;
    cali_cfg.atten    = ADC_ATTEN_DB_12;
    cali_cfg.bitwidth = ADC_BITWIDTH_12;
    // Used only when the chip has no eFuse Vref/two-point data; without it scheme creation fails and the
    // raw/4095*3300 fallback reads a 12.0 V rail as ~10.4 V at 12 dB, which trips UVLO forever.
    cali_cfg.default_vref = 1100;
    if (adc_cali_create_scheme_line_fitting(&cali_cfg, &cali) == ESP_OK) {
        cali_handle_ = cali;
        calibrated_  = true;
    } else {
        ESP_LOGW(TAG, "ADC eFuse calibration unavailable; using nominal fallback");
    }
#endif
    return true;
}

bool AdcRailSense::read_mv(float& out_mv) noexcept {
#ifdef ESP_PLATFORM
    if (!unit_handle_) return false;
    auto unit = static_cast<adc_oneshot_unit_handle_t>(unit_handle_);
    // Average 4 quick reads to reduce ADC thermal noise
    int sum_raw = 0;
    for (int i = 0; i < 4; ++i) {
        int raw = 0;
        if (adc_oneshot_read(unit, kSenseChan, &raw) != ESP_OK) return false;
        sum_raw += raw;
    }
    const int avg_raw = sum_raw / 4;
    if (calibrated_ && cali_handle_) {
        int mv = 0;
        if (adc_cali_raw_to_voltage(static_cast<adc_cali_handle_t>(cali_handle_), avg_raw, &mv) == ESP_OK) {
            out_mv = static_cast<float>(mv);
            return true;
        }
    }
    out_mv = (static_cast<float>(avg_raw) / 4095.0f) * 3300.0f;
    return true;
#else
    out_mv = 1090.9f;  // 12.0 V nominal on host stub
    return true;
#endif
}

}  // namespace ferro::drv

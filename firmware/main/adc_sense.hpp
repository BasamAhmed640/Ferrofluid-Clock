#pragma once
/**
 * @file adc_sense.hpp
 * @brief Calibrated ESP-IDF v5 ADC1 driver for GPIO34 (+12 V rail sense via 100k/10k divider).
 */

namespace ferro::drv {

class AdcRailSense {
public:
    AdcRailSense() noexcept = default;
    ~AdcRailSense();

    bool init() noexcept;
    // Returns calibrated sense pin voltage in millivolts (expected ~1091 mV @ 12.0 V rail)
    bool read_mv(float& out_mv) noexcept;

private:
#ifdef ESP_PLATFORM
    void* unit_handle_ = nullptr;
    void* cali_handle_ = nullptr;
#endif
    bool  calibrated_  = false;
};

}  // namespace ferro::drv

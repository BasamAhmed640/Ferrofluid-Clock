#pragma once
/**
 * @file safety.hpp
 * @brief 4-layer firmware safety supervisor: +12 V UVLO/OVP, heartbeats, current envelope, /OE gate.
 */

#include <array>
#include <cstdint>
#include "clock_core/types.hpp"

namespace ferro {

struct SafetyStatus {
    float    rail_v             = 0.0f;
    float    est_current_a      = 0.0f;
    uint32_t faults             = FAULT_NOT_ARMED;
    bool     oe_enabled_low     = false;  // true ONLY when safe to drive GPIO16 /OE LOW
    uint32_t uvlo_trip_count    = 0;
    uint32_t ovp_trip_count     = 0;
};

class SafetySupervisor {
public:
    SafetySupervisor() noexcept = default;

    // Convert GPIO34 ADC1 millivolts to +12 V rail voltage via 100k/10k divider (gain = 11.0x)
    static float adc_mv_to_rail_v(float adc_mv) noexcept {
        return (adc_mv * 0.001f) * hw::SENSE_DIV_GAIN;
    }

    // Step 1 of boot-safe sequence: call ONLY after 0x00000000 has been shifted & latched into 74HC595Ds
    void mark_zero_frame_latched() noexcept;

    // Feed a new ADC1 sample (called at 20 Hz from Core 0) with monotonic timestamp in ms
    void update_rail_adc_mv(float adc_mv, uint32_t now_ms) noexcept;

    // Feed heartbeats from Core 0 and Core 1 (both checked against WATCHDOG_TIMEOUT_MS = 2000 ms)
    void kick_core0(uint32_t now_ms) noexcept;
    void kick_core1(uint32_t now_ms) noexcept;

    // Update estimated rail current from Core 1 active duties
    void update_est_current_a(float amps) noexcept;

    // Evaluate all safety rules at timestamp now_ms and return whether GPIO16 /OE may be driven LOW
    bool evaluate(uint32_t now_ms) noexcept;

    // Emergency stop latch (from Web UI or UART CLI)
    void set_estop(bool active) noexcept;

    // Clear latched non-persistent faults if physical conditions have recovered
    bool try_clear_faults(uint32_t now_ms) noexcept;

    SafetyStatus status() const noexcept;
    bool is_oe_allowed() const noexcept { return (faults_ == FAULT_NONE) && zero_latched_ && rail_initialized_; }
    uint32_t faults() const noexcept { return faults_; }
    float rail_v() const noexcept { return filtered_rail_v_; }

private:
    static constexpr uint8_t kDebounceCount = 3;  // 3 samples @ 20 Hz = 150 ms debounce
    static constexpr float   kSevereOvpV    = 15.0f;  // Immediate 0-debounce trip (e.g., 19 V laptop brick)
    static constexpr float   kSevereUvloV   = 9.0f;   // Immediate 0-debounce trip (unplugged / dead brick)

    bool     zero_latched_      = false;
    bool     rail_initialized_  = false;
    float    filtered_rail_v_   = 0.0f;
    float    est_current_a_     = 0.0f;
    uint32_t faults_            = FAULT_NOT_ARMED;

    std::array<float, 5> median_buf_{};
    uint8_t  median_count_      = 0;
    uint8_t  median_idx_        = 0;

    uint8_t  uvlo_consec_       = 0;
    uint8_t  ovp_consec_        = 0;
    uint8_t  ok_consec_         = 0;

    bool     core0_seen_        = false;
    bool     core1_seen_        = false;
    uint32_t last_core0_ms_     = 0;
    uint32_t last_core1_ms_     = 0;

    uint32_t uvlo_trips_        = 0;
    uint32_t ovp_trips_         = 0;
};

}  // namespace ferro

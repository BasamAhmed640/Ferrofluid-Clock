#include "clock_core/safety.hpp"

#include <cmath>

namespace ferro {

void SafetySupervisor::mark_zero_frame_latched() noexcept {
    zero_latched_ = true;
    faults_ &= ~FAULT_NOT_ARMED;
}

void SafetySupervisor::update_rail_adc_mv(float adc_mv, uint32_t now_ms) noexcept {
    (void)now_ms;
    if (!std::isfinite(adc_mv)) {
        return;  // Reject NaN/Inf ADC readings without poisoning median filter
    }
    const float v = adc_mv_to_rail_v(adc_mv);

    // Immediate zero-debounce cutoff on severe overvoltage or unplugged/shorted rail
    if (v >= kSevereOvpV) {
        filtered_rail_v_ = v;
        rail_initialized_ = true;
        if ((faults_ & FAULT_RAIL_OVP) == 0u) ++ovp_trips_;
        faults_ |= FAULT_RAIL_OVP;
        ovp_consec_ = kDebounceCount;
        ok_consec_  = 0;
        return;
    }
    if (v <= kSevereUvloV) {
        filtered_rail_v_ = v;
        rail_initialized_ = true;
        if ((faults_ & FAULT_RAIL_UVLO) == 0u) ++uvlo_trips_;
        faults_ |= FAULT_RAIL_UVLO;
        uvlo_consec_ = kDebounceCount;
        ok_consec_   = 0;
        return;
    }

    // Median-of-5 filter rejects single-sample ADC/PWM switching glitches
    median_buf_[median_idx_] = v;
    median_idx_ = static_cast<uint8_t>((median_idx_ + 1u) % median_buf_.size());
    if (median_count_ < median_buf_.size()) {
        ++median_count_;
    }

    std::array<float, 5> sorted{};
    for (uint8_t i = 0; i < median_count_; ++i) sorted[i] = median_buf_[i];
    // Inline insertion sort (<= 5 elements): deterministic O(1) and avoids std::sort bloat
    for (uint8_t i = 1; i < median_count_; ++i) {
        const float key = sorted[i];
        uint8_t j = i;
        while (j > 0 && sorted[j - 1u] > key) {
            sorted[j] = sorted[j - 1u];
            --j;
        }
        sorted[j] = key;
    }
    filtered_rail_v_  = sorted[median_count_ / 2u];
    rail_initialized_ = true;

    // Debounced UVLO / OVP check with hysteresis
    if (filtered_rail_v_ < hw::RAIL_UVLO_TRIP_V) {
        ok_consec_ = 0;
        ovp_consec_ = 0;
        if (uvlo_consec_ < kDebounceCount) ++uvlo_consec_;
        if (uvlo_consec_ >= kDebounceCount) {
            if ((faults_ & FAULT_RAIL_UVLO) == 0u) ++uvlo_trips_;
            faults_ |= FAULT_RAIL_UVLO;
        }
    } else if (filtered_rail_v_ > hw::RAIL_OVP_TRIP_V) {
        ok_consec_ = 0;
        uvlo_consec_ = 0;
        if (ovp_consec_ < kDebounceCount) ++ovp_consec_;
        if (ovp_consec_ >= kDebounceCount) {
            if ((faults_ & FAULT_RAIL_OVP) == 0u) ++ovp_trips_;
            faults_ |= FAULT_RAIL_OVP;
        }
    } else {
        uvlo_consec_ = 0;
        ovp_consec_  = 0;
        // Hysteresis recovery window [10.8 V .. 13.5 V]
        if (filtered_rail_v_ >= hw::RAIL_UVLO_RECOVER_V && filtered_rail_v_ <= hw::RAIL_OVP_RECOVER_V) {
            if (ok_consec_ < kDebounceCount) ++ok_consec_;
            if (ok_consec_ >= kDebounceCount) {
                faults_ &= ~(FAULT_RAIL_UVLO | FAULT_RAIL_OVP);
            }
        } else {
            ok_consec_ = 0;  // Must be consecutive samples inside recovery window
        }
    }
}

void SafetySupervisor::kick_core0(uint32_t now_ms) noexcept {
    core0_seen_    = true;
    last_core0_ms_ = now_ms;
    faults_ &= ~FAULT_CORE0_STALL;
}

void SafetySupervisor::kick_core1(uint32_t now_ms) noexcept {
    core1_seen_    = true;
    last_core1_ms_ = now_ms;
    faults_ &= ~FAULT_CORE1_STALL;
}

void SafetySupervisor::update_est_current_a(float amps) noexcept {
    if (!std::isfinite(amps) || amps < 0.0f) {
        faults_ |= FAULT_OVERCURRENT;
        return;
    }
    est_current_a_ = amps;
    if (amps > hw::RAIL_MAX_CURRENT_A) {
        faults_ |= FAULT_OVERCURRENT;
    } else {
        faults_ &= ~FAULT_OVERCURRENT;
    }
}

bool SafetySupervisor::evaluate(uint32_t now_ms) noexcept {
    if (!zero_latched_) {
        faults_ |= FAULT_NOT_ARMED;
    }
    // Unsigned wrap-safe elapsed time check against 2 s hardware watchdog timeout
    if (core0_seen_ && (static_cast<uint32_t>(now_ms - last_core0_ms_) > hw::WATCHDOG_TIMEOUT_MS)) {
        faults_ |= FAULT_CORE0_STALL;
    }
    if (core1_seen_ && (static_cast<uint32_t>(now_ms - last_core1_ms_) > hw::WATCHDOG_TIMEOUT_MS)) {
        faults_ |= FAULT_CORE1_STALL;
    }
    return is_oe_allowed();
}

void SafetySupervisor::set_estop(bool active) noexcept {
    if (active) {
        faults_ |= FAULT_ESTOP;
    } else {
        faults_ &= ~FAULT_ESTOP;
    }
}

bool SafetySupervisor::try_clear_faults(uint32_t now_ms) noexcept {
    faults_ &= ~FAULT_ESTOP;
    if (rail_initialized_ &&
        filtered_rail_v_ >= hw::RAIL_UVLO_RECOVER_V &&
        filtered_rail_v_ <= hw::RAIL_OVP_RECOVER_V) {
        faults_ &= ~(FAULT_RAIL_UVLO | FAULT_RAIL_OVP);
    }
    if (est_current_a_ <= hw::RAIL_MAX_CURRENT_A) {
        faults_ &= ~FAULT_OVERCURRENT;
    }
    return evaluate(now_ms);
}

SafetyStatus SafetySupervisor::status() const noexcept {
    SafetyStatus s{};
    s.rail_v          = filtered_rail_v_;
    s.est_current_a   = est_current_a_;
    s.faults          = faults_;
    s.oe_enabled_low  = is_oe_allowed();
    s.uvlo_trip_count = uvlo_trips_;
    s.ovp_trip_count  = ovp_trips_;
    return s;
}

}  // namespace ferro

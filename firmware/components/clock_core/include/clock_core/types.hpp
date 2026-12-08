#pragma once
/**
 * @file types.hpp
 * @brief Shared POD types, segment masks, fault flags, and validated configuration.
 */

#include <array>
#include <cstdint>
#include "clock_core/hw_pins.hpp"

namespace ferro {

enum class DigitId : uint8_t {
    HourTens = 0,  // H10 (Sheet 5, Ch 0..7)
    HourOnes = 1,  // H1  (Sheet 6, Ch 8..15)
    MinTens  = 2,  // M10 (Sheet 7, Ch 16..23)
    MinOnes  = 3,  // M1  (Sheet 8, Ch 24..31)
};

// Bit positions within each 74HC595D bank (QA=bit0 .. QH=bit7)
// Matches modules/coil_driver_bank.zen: Pins 3..9 = Seg A..G, Pin 10 = Lift/Park
namespace seg {
inline constexpr uint8_t A    = 1u << 0;  // QA (CH0, Top horizontal)
inline constexpr uint8_t B    = 1u << 1;  // QB (CH1, Upper-right vertical)
inline constexpr uint8_t C    = 1u << 2;  // QC (CH2, Lower-right vertical)
inline constexpr uint8_t D    = 1u << 3;  // QD (CH3, Bottom horizontal)
inline constexpr uint8_t E    = 1u << 4;  // QE (CH4, Lower-left vertical)
inline constexpr uint8_t F    = 1u << 5;  // QF (CH5, Upper-left vertical)
inline constexpr uint8_t G    = 1u << 6;  // QG (CH6, Middle horizontal)
inline constexpr uint8_t LIFT = 1u << 7;  // QH (CH7, Bottom P20/15 Lift/Park coil)
inline constexpr uint8_t ALL_SEGS = A | B | C | D | E | F | G;
}  // namespace seg

using DutyArray = std::array<uint8_t, hw::TOTAL_CHANNELS>;  // 0..100% per channel

struct ClockTime {
    uint16_t year   = 2026;
    uint8_t  month  = 1;     // 1..12
    uint8_t  day    = 1;     // 1..31
    uint8_t  hour   = 12;    // 0..23
    uint8_t  minute = 0;     // 0..59
    uint8_t  second = 0;     // 0..59
    bool     valid  = false; // false if BM8563 VL bit set or unset
};

struct DisplayDigits {
    // 0..9 for numeric digit, 0xFF for blank (e.g., HourTens for 1:00..9:59 in 12h mode)
    std::array<uint8_t, hw::NUM_DIGITS> value = {0xFF, 1, 2, 0};

    bool operator==(const DisplayDigits& o) const { return value == o.value; }
    bool operator!=(const DisplayDigits& o) const { return value != o.value; }
};

inline constexpr uint8_t DIGIT_BLANK = 0xFF;

// Fault bitmask controlled by SafetySupervisor
enum FaultBit : uint32_t {
    FAULT_NONE          = 0u,
    FAULT_NOT_ARMED     = 1u << 0,  // Boot-safe: zero frame not yet latched
    FAULT_RAIL_UVLO     = 1u << 1,  // +12 V < 10.5 V
    FAULT_RAIL_OVP      = 1u << 2,  // +12 V > 13.8 V
    FAULT_CORE0_STALL   = 1u << 3,  // Core 0 heartbeat missed > 2 s
    FAULT_CORE1_STALL   = 1u << 4,  // Core 1 heartbeat missed > 2 s
    FAULT_OVERCURRENT   = 1u << 5,  // Estimated rail current > 8.0 A jack limit
    FAULT_ESTOP         = 1u << 6,  // Manual emergency stop from UI/CLI
};

enum class OperatingMode : uint8_t {
    NormalClock = 0,  // Time-driven 4-stage ferrofluid choreography
    PoolSweep   = 1,  // Full drain + lift rebalance sweep (03:00 nightly or manual)
    ManualBench = 2,  // Direct per-channel duty control (bench qualification / 100% test)
};

struct ClockConfig {
    uint8_t  hold_duty_pct      = 30;    // Typical 30% hold (9% heat), 0..100% in 5% steps
    uint8_t  peak_duty_pct      = 100;   // Pull-in snap duty (default 100%)
    uint8_t  max_duty_pct       = 100;   // Firmware safety cap (up to 100% on 8 A PCB)
    uint16_t drain_step_ms      = 50;    // Top-down release step (40..60 ms typ)
    uint16_t lift_pulse_ms      = 250;   // Bottom P20/15 lift coil pre-pulse (200..300 ms)
    uint16_t cascade_overlap_ms = 110;   // Donor/receiver overlap (80..150 ms)
    uint16_t snap_ms            = 220;   // Final 100% crisp bar alignment (150..300 ms)
    bool     use_24h            = false; // Default 12-hour HH:MM desk clock
    bool     nightly_sweep_en   = true;  // 03:00 pool rebalance sweep
    uint8_t  nightly_sweep_hour = 3;     // 0..23 local hour
    std::array<uint8_t, hw::TOTAL_CHANNELS> seg_hold_override{}; // 0 = use global hold_duty_pct, else 5..100

    static uint8_t quantize_duty(uint8_t pct, uint8_t max_pct = 100) {
        if (max_pct > 100) max_pct = 100;
        if (pct > 100) pct = 100;
        // Round to nearest 5% step
        uint8_t q = static_cast<uint8_t>(((pct + 2u) / hw::PWM_DUTY_STEP_PCT) * hw::PWM_DUTY_STEP_PCT);
        // The cap is a hard safety ceiling: floor it to a 5% step so rounding can NEVER exceed it
        // (e.g. max_pct = 73 -> ceiling 70, never 75).
        const uint8_t cap_q = static_cast<uint8_t>((max_pct / hw::PWM_DUTY_STEP_PCT) * hw::PWM_DUTY_STEP_PCT);
        if (q > cap_q) q = cap_q;
        return q;
    }

    void sanitize() {
        if (max_duty_pct > 100) max_duty_pct = 100;
        // Safety ceiling is floored (never rounded UP) to a 5% step
        max_duty_pct       = static_cast<uint8_t>((max_duty_pct / hw::PWM_DUTY_STEP_PCT) * hw::PWM_DUTY_STEP_PCT);
        hold_duty_pct      = quantize_duty(hold_duty_pct, max_duty_pct);
        peak_duty_pct      = quantize_duty(peak_duty_pct, max_duty_pct);
        if (drain_step_ms < 20) drain_step_ms = 20;
        if (drain_step_ms > 200) drain_step_ms = 200;
        if (lift_pulse_ms < 50) lift_pulse_ms = 50;
        if (lift_pulse_ms > 1000) lift_pulse_ms = 1000;
        if (cascade_overlap_ms < 20) cascade_overlap_ms = 20;
        if (cascade_overlap_ms > 500) cascade_overlap_ms = 500;
        if (snap_ms < 50) snap_ms = 50;
        if (snap_ms > 1000) snap_ms = 1000;
        if (nightly_sweep_hour > 23) nightly_sweep_hour = 3;
        for (auto& ov : seg_hold_override) {
            if (ov != 0) {
                ov = quantize_duty(ov, max_duty_pct);
            }
        }
    }

    uint8_t effective_hold(uint8_t ch) const {
        if (ch >= hw::TOTAL_CHANNELS) return 0;
        uint8_t v = (seg_hold_override[ch] != 0) ? seg_hold_override[ch] : hold_duty_pct;
        return quantize_duty(v, max_duty_pct);
    }
};

// Lock-free IPC command sent from Core 0 (Timekeeper/Web/CLI) -> Core 1 (FSM/DMA)
enum class IpcCmdType : uint8_t {
    SetTargetDigits = 0,
    TriggerPoolSweep,
    SetConfig,
    SetManualBench,
    ResumeNormalClock,
    ForceAllOff,
};

struct IpcCommand {
    IpcCmdType    type = IpcCmdType::SetTargetDigits;
    DisplayDigits digits{};
    ClockConfig   config{};
    DutyArray     manual_duties{};
};

// Snapshot published from Core 1 -> Core 0 for telemetry & Web UI
struct DriveTelemetry {
    OperatingMode mode              = OperatingMode::NormalClock;
    DisplayDigits current_digits{};
    DisplayDigits target_digits{};
    DutyArray     active_duties{};
    float         est_rail_amps     = 0.0f;
    float         est_coil_watts    = 0.0f;
    uint32_t      transitions_count = 0;
    uint32_t      dma_swaps         = 0;
    bool          transition_busy   = false;
};

}  // namespace ferro

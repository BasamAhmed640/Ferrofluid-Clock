#pragma once
/**
 * @file digit_fsm.hpp
 * @brief 4-stage ferrofluid vertical-lift choreography FSM (1 kHz deterministic tick on Core 1).
 *
 * Stages per digit transition (matching Slide 4 & Slide 9):
 *   1. IdleHold      — Active segments held at configured hold duty; lift coil OFF.
 *   2. ReleaseDrain  — Drops outgoing bars strictly top-down (A -> B/F -> G -> C/E -> D)
 *                      so ferrofluid coalesces cleanly into the hidden bottom pool.
 *   3. LiftCascade   — Pulses bottom P20/15 lift coil @ 100%, then walks bolus bottom-up
 *                      (Lift -> D -> C/E -> G -> B/F -> A) with configurable donor/receiver overlap.
 *   4. SnapHold      — Holds all target segments @ peak duty (100%) to align crisp bars onto
 *                      1018 steel pole shoes, then steps down to hold duty with lift OFF.
 *
 * Current guardrail: 1-digit peak token passes H10 -> H1 -> M10 -> M1 sequentially so normal
 * clock transitions draw ~1.65 A peak instead of 5+ A.
 */

#include <array>
#include <cstdint>
#include "clock_core/types.hpp"

namespace ferro {

enum class DigitStage : uint8_t {
    IdleHold = 0,
    ReleaseDrain,
    LiftCascade,
    SnapHold,
};

class DigitChoreographyFsm {
public:
    explicit DigitChoreographyFsm(const ClockConfig& cfg = ClockConfig{}) noexcept;

    void set_config(const ClockConfig& cfg) noexcept;
    const ClockConfig& config() const noexcept { return cfg_; }

    // Request a new HH:MM digit target (transitions queued sequentially via 1-digit peak token)
    void set_target_digits(const DisplayDigits& target) noexcept;

    // Trigger full drain + re-form pool rebalance sweep across all 4 digits (e.g. nightly 03:00)
    void trigger_pool_sweep() noexcept;

    // Enter direct manual bench mode (0..100% per channel, including all 32 coils @ 100%)
    void set_manual_bench(const DutyArray& duties) noexcept;

    // Return from manual bench mode to normal clock choreography
    void resume_normal_clock() noexcept;

    // Emergency / fault all-off (zeros all outputs immediately)
    void force_all_off() noexcept;

    // Report whether the coil outputs are really energized (safety /OE gate), once per tick.
    // While they are cut (E-STOP, UVLO/OVP, 12 V not yet present) the fluid falls into the pool and any
    // transition the FSM steps through never physically happens, so when they come back every digit is
    // re-formed with a pool sweep. Not applied in ManualBench, whose duties are absolute.
    void set_outputs_enabled(bool enabled) noexcept;

    // Advance deterministic 1 kHz state machine by dt_ms (normally 1 ms per call)
    void tick_ms(uint32_t dt_ms = 1) noexcept;

    // Current per-channel duties [0..100%] ready for compose_staggered_pwm()
    const DutyArray& active_duties() const noexcept { return duties_; }

    OperatingMode mode() const noexcept { return mode_; }
    DigitStage active_stage() const noexcept { return stage_; }
    int8_t active_digit() const noexcept { return active_digit_; }
    bool is_transitioning() const noexcept { return active_digit_ >= 0; }
    const DisplayDigits& current_digits() const noexcept { return current_; }
    const DisplayDigits& target_digits() const noexcept { return target_; }
    uint32_t transitions_completed() const noexcept { return transitions_completed_; }

    DriveTelemetry snapshot(float rail_v = hw::RAIL_NOMINAL_V, uint32_t dma_swaps = 0) const noexcept;

private:
    void start_next_pending_digit() noexcept;
    void begin_digit_transition(uint8_t d) noexcept;
    void compute_duties() noexcept;
    void apply_digit_hold(uint8_t d, uint8_t digit_val) noexcept;
    void apply_transition_digit(uint8_t d) noexcept;
    uint8_t target_mask_for_digit(uint8_t d, uint8_t digit_val) const noexcept;

    ClockConfig   cfg_{};
    OperatingMode mode_ = OperatingMode::NormalClock;

    DisplayDigits current_{};
    DisplayDigits target_{};
    std::array<bool, hw::NUM_DIGITS> dirty_{false, false, false, false};

    int8_t     active_digit_ = -1;  // -1 = all digits in IdleHold, 0..3 = digit holding peak token
    DigitStage stage_        = DigitStage::IdleHold;
    uint32_t   stage_ms_     = 0;
    uint8_t    from_mask_    = 0;
    uint8_t    to_mask_      = 0;
    uint8_t    transition_value_ = DIGIT_BLANK;  // Digit value physically being formed by the active transition

    void finish_active_transition(uint8_t d) noexcept;
    void leave_manual_bench_state() noexcept;

    DutyArray  manual_duties_{};
    DutyArray  duties_{};
    uint32_t   transitions_completed_ = 0;
    bool       outputs_enabled_ = false;  // Coils start de-energized (/OE held HIGH at boot)
};

}  // namespace ferro

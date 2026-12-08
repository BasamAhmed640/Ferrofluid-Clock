/**
 * @file test_digit_fsm.cpp
 * @brief Thorough verification of the 4-stage ferrofluid choreography FSM & 1-digit peak token.
 */

#include "test_framework.hpp"
#include "clock_core/digit_fsm.hpp"
#include "clock_core/pwm_composer.hpp"

#include <array>
#include <cstdint>

using namespace ferro;

TEST_CASE(boot_starts_all_coils_off) {
    DigitChoreographyFsm fsm{};
    for (uint8_t ch = 0; ch < hw::TOTAL_CHANNELS; ++ch) {
        EXPECT_EQ(fsm.active_duties()[ch], 0u);
    }
    EXPECT_FALSE(fsm.is_transitioning());
}

TEST_CASE(top_down_release_drain_ordering) {
    ClockConfig cfg{};
    cfg.hold_duty_pct = 30u;
    cfg.drain_step_ms = 50u;
    DigitChoreographyFsm fsm(cfg);

    // First settle Minute Ones on digit '8' (all 7 segments lit)
    DisplayDigits d8{{DIGIT_BLANK, DIGIT_BLANK, DIGIT_BLANK, 8}};
    fsm.set_target_digits(d8);
    for (int ms = 0; ms < 2000; ++ms) fsm.tick_ms(1);
    EXPECT_FALSE(fsm.is_transitioning());
    EXPECT_EQ(fsm.current_digits().value[3], 8u);

    // Now transition Minute Ones: 8 -> BLANK and record exact ms each segment turns OFF
    DisplayDigits dblank{{DIGIT_BLANK, DIGIT_BLANK, DIGIT_BLANK, DIGIT_BLANK}};
    fsm.set_target_digits(dblank);
    EXPECT_EQ(fsm.active_stage(), DigitStage::ReleaseDrain);

    std::array<int, 7> off_ms{-1, -1, -1, -1, -1, -1, -1};
    const uint8_t base = 3u * 8u;
    for (int ms = 0; ms < 400; ++ms) {
        const auto& du = fsm.active_duties();
        for (uint8_t bit = 0; bit < 7u; ++bit) {
            if (off_ms[bit] < 0 && du[base + bit] == 0u) {
                off_ms[bit] = ms;
            }
        }
        fsm.tick_ms(1);
    }

    // Verify strict top-down release order: A -> B/F -> G -> C/E -> D
    EXPECT_TRUE(off_ms[0] >= 0);                       // A dropped first
    EXPECT_TRUE(off_ms[0] < off_ms[1]);                // A before B
    EXPECT_EQ(off_ms[1], off_ms[5]);                   // B and F drop together
    EXPECT_TRUE(off_ms[1] < off_ms[6]);                // B/F before G
    EXPECT_TRUE(off_ms[6] < off_ms[2]);                // G before C
    EXPECT_EQ(off_ms[2], off_ms[4]);                   // C and E drop together
    EXPECT_TRUE(off_ms[2] < off_ms[3]);                // C/E before D (bottom bar drops last!)
    EXPECT_FALSE(fsm.is_transitioning());
}

TEST_CASE(bottom_up_lift_cascade_with_donor_receiver_overlap) {
    ClockConfig cfg{};
    cfg.hold_duty_pct      = 30u;
    cfg.peak_duty_pct      = 100u;
    cfg.lift_pulse_ms      = 200u;
    cfg.cascade_overlap_ms = 100u;
    cfg.snap_ms            = 150u;
    DigitChoreographyFsm fsm(cfg);

    // Transition MinOnes from BLANK -> '8' (requires full bottom-up cascade Lift -> D -> C/E -> G -> B/F -> A)
    DisplayDigits d8{{DIGIT_BLANK, DIGIT_BLANK, DIGIT_BLANK, 8}};
    fsm.set_target_digits(d8);
    EXPECT_EQ(fsm.active_stage(), DigitStage::LiftCascade);

    const uint8_t base = 3u * 8u;
    bool saw_lift_prepulse   = false;
    bool saw_lift_d_overlap  = false;
    bool saw_d_ce_overlap    = false;
    bool saw_ce_g_overlap    = false;
    bool saw_g_bf_overlap    = false;
    bool saw_bf_a_overlap    = false;
    bool saw_snap_hold       = false;

    for (int ms = 0; ms < 1200; ++ms) {
        const auto& du = fsm.active_duties();
        if (du[base + 7] == 100u && du[base + 3] == 0u) saw_lift_prepulse = true;
        if (du[base + 7] == 100u && du[base + 3] == 100u) saw_lift_d_overlap = true;
        if (du[base + 3] == 100u && du[base + 2] == 100u && du[base + 4] == 100u) saw_d_ce_overlap = true;
        if (du[base + 2] == 100u && du[base + 6] == 100u) saw_ce_g_overlap = true;
        if (du[base + 6] == 100u && du[base + 1] == 100u && du[base + 5] == 100u) saw_g_bf_overlap = true;
        if (du[base + 1] == 100u && du[base + 0] == 100u) saw_bf_a_overlap = true;
        if (fsm.active_stage() == DigitStage::SnapHold && du[base + 0] == 100u && du[base + 7] == 0u) {
            saw_snap_hold = true;
        }
        fsm.tick_ms(1);
    }

    EXPECT_TRUE(saw_lift_prepulse);
    EXPECT_TRUE(saw_lift_d_overlap);
    EXPECT_TRUE(saw_d_ce_overlap);
    EXPECT_TRUE(saw_ce_g_overlap);
    EXPECT_TRUE(saw_g_bf_overlap);
    EXPECT_TRUE(saw_bf_a_overlap);
    EXPECT_TRUE(saw_snap_hold);

    // Settled in IdleHold: all 7 segments @ 30%, Lift OFF
    EXPECT_FALSE(fsm.is_transitioning());
    for (uint8_t bit = 0; bit < 7u; ++bit) {
        EXPECT_EQ(fsm.active_duties()[base + bit], 30u);
    }
    EXPECT_EQ(fsm.active_duties()[base + 7u], 0u);
}

TEST_CASE(four_digit_rollover_1259_to_100_respects_1_digit_peak_token) {
    ClockConfig cfg{};
    cfg.hold_duty_pct = 30u;
    DigitChoreographyFsm fsm(cfg);

    // Settle on 12:59
    const auto d1259 = format_display_digits(12, 59, false);
    fsm.set_target_digits(d1259);
    for (int ms = 0; ms < 6000; ++ms) fsm.tick_ms(1);
    EXPECT_FALSE(fsm.is_transitioning());
    EXPECT_TRUE(fsm.current_digits() == d1259);

    // Now roll over 12:59 -> 1:00 (ALL 4 digits change!)
    const auto d0100 = format_display_digits(13, 0, false);
    fsm.set_target_digits(d0100);

    float max_rail_a = 0.0f;
    int   total_ms   = 0;
    while (fsm.is_transitioning() && total_ms < 8000) {
        const auto& du = fsm.active_duties();
        // Verify at most ONE digit has any channel > hold_duty_pct (1-digit peak token!)
        int digits_in_peak = 0;
        for (uint8_t d = 0; d < hw::NUM_DIGITS; ++d) {
            bool any_peak = false;
            for (uint8_t b = 0; b < hw::CHANNELS_PER_DIGIT; ++b) {
                if (du[static_cast<std::size_t>(d * 8 + b)] > cfg.hold_duty_pct) any_peak = true;
            }
            if (any_peak) ++digits_in_peak;
        }
        EXPECT_TRUE(digits_in_peak <= 1);

        const float amps = estimate_rail_current_a(du, 12.0f);
        if (amps > max_rail_a) max_rail_a = amps;

        fsm.tick_ms(1);
        ++total_ms;
    }

    EXPECT_FALSE(fsm.is_transitioning());
    EXPECT_TRUE(fsm.current_digits() == d0100);
    // Rollover completes in ~2.5..5.5 seconds and stays well under 2.0 A peak!
    EXPECT_TRUE(total_ms > 2000 && total_ms < 6000);
    EXPECT_TRUE(max_rail_a < 2.0f);

    // Verify Hour Tens (now blank) has all 8 channels OFF
    for (uint8_t b = 0; b < 8u; ++b) {
        EXPECT_EQ(fsm.active_duties()[b], 0u);
    }
}

TEST_CASE(per_segment_hold_override_and_manual_100pct_all_coils) {
    ClockConfig cfg{};
    cfg.hold_duty_pct        = 30u;
    cfg.seg_hold_override[8] = 40u;  // HourOnes Seg A trimmed higher for crown bar
    DigitChoreographyFsm fsm(cfg);

    const auto d0800 = format_display_digits(8, 0, false);
    fsm.set_target_digits(d0800);
    for (int ms = 0; ms < 5000; ++ms) fsm.tick_ms(1);
    EXPECT_FALSE(fsm.is_transitioning());
    EXPECT_EQ(fsm.active_duties()[8], 40u);  // H1 Seg A = 40%
    EXPECT_EQ(fsm.active_duties()[9], 30u);  // H1 Seg B = 30%

    // Enter ManualBench with ALL 32 coils @ 100% continuous
    DutyArray all100{};
    all100.fill(100u);
    fsm.set_manual_bench(all100);
    fsm.tick_ms(100);
    EXPECT_EQ(static_cast<int>(fsm.mode()), static_cast<int>(OperatingMode::ManualBench));
    for (uint8_t ch = 0; ch < hw::TOTAL_CHANNELS; ++ch) {
        EXPECT_EQ(fsm.active_duties()[ch], 100u);
    }

    // Resume normal clock -> re-forms digits cleanly
    fsm.resume_normal_clock();
    EXPECT_EQ(static_cast<int>(fsm.mode()), static_cast<int>(OperatingMode::NormalClock));
    for (int ms = 0; ms < 5000; ++ms) fsm.tick_ms(1);
    EXPECT_FALSE(fsm.is_transitioning());
    EXPECT_EQ(fsm.active_duties()[8], 40u);
    EXPECT_EQ(fsm.active_duties()[15], 0u);  // Lift OFF
}

TEST_CASE(nightly_pool_sweep_completes_and_returns_to_normal) {
    ClockConfig cfg{};
    DigitChoreographyFsm fsm(cfg);
    fsm.set_target_digits(format_display_digits(3, 0, false));
    for (int ms = 0; ms < 5000; ++ms) fsm.tick_ms(1);
    const uint32_t before = fsm.transitions_completed();

    fsm.trigger_pool_sweep();
    EXPECT_EQ(static_cast<int>(fsm.mode()), static_cast<int>(OperatingMode::PoolSweep));
    for (int ms = 0; ms < 7000; ++ms) fsm.tick_ms(1);

    EXPECT_FALSE(fsm.is_transitioning());
    EXPECT_EQ(static_cast<int>(fsm.mode()), static_cast<int>(OperatingMode::NormalClock));
    EXPECT_EQ(fsm.transitions_completed(), before + 4u);
}

TEST_CASE(hour_tens_12h_3coil_cascade_and_drain_no_dead_gap) {
    ClockConfig cfg{};
    cfg.use_24h            = false;
    cfg.hold_duty_pct      = 30u;
    cfg.peak_duty_pct      = 100u;
    cfg.drain_step_ms      = 50u;
    cfg.lift_pulse_ms      = 100u;
    cfg.cascade_overlap_ms = 100u;
    cfg.snap_ms            = 100u;

    DigitChoreographyFsm fsm(cfg);

    // 1) Transition HourTens BLANK -> '1' (only B, C, Lift populated on 12h H10)
    DisplayDigits one_only{{1, DIGIT_BLANK, DIGIT_BLANK, DIGIT_BLANK}};
    fsm.set_target_digits(one_only);

    bool saw_lift_c_overlap = false;
    bool saw_c_b_overlap    = false;

    for (int ms = 0; ms < 600; ++ms) {
        const auto& d = fsm.active_duties();
        // Unpopulated 12h HourTens coils (A=0, D=3, E=4, F=5, G=6) must NEVER energize
        EXPECT_EQ(d[0], 0u);
        EXPECT_EQ(d[3], 0u);
        EXPECT_EQ(d[4], 0u);
        EXPECT_EQ(d[5], 0u);
        EXPECT_EQ(d[6], 0u);

        // During LiftCascade, at least one populated coil must ALWAYS stay energized (zero dead gap!)
        if (fsm.active_stage() == DigitStage::LiftCascade) {
            EXPECT_TRUE(d[7] > 0u || d[2] > 0u || d[1] > 0u);
        }
        if (d[7] == 100u && d[2] == 100u) saw_lift_c_overlap = true;  // Lift -> C tether
        if (d[2] == 100u && d[1] == 100u) saw_c_b_overlap    = true;  // C -> B tether
        fsm.tick_ms(1);
    }

    EXPECT_TRUE(saw_lift_c_overlap);
    EXPECT_TRUE(saw_c_b_overlap);
    EXPECT_FALSE(fsm.is_transitioning());
    EXPECT_EQ(fsm.active_duties()[1], 30u);  // Seg B holding
    EXPECT_EQ(fsm.active_duties()[2], 30u);  // Seg C holding
    EXPECT_EQ(fsm.active_duties()[7], 0u);   // Lift OFF

    // 2) Transition HourTens '1' -> BLANK: Seg B (upper) must drop BEFORE Seg C (lower)
    DisplayDigits all_blank{{DIGIT_BLANK, DIGIT_BLANK, DIGIT_BLANK, DIGIT_BLANK}};
    fsm.set_target_digits(all_blank);
    fsm.tick_ms(10);  // Inside first 50 ms drain step: B dropped, C still holding
    EXPECT_EQ(fsm.active_duties()[1], 0u);
    EXPECT_EQ(fsm.active_duties()[2], 30u);

    fsm.tick_ms(60);  // Inside second drain step: both B and C dropped
    EXPECT_EQ(fsm.active_duties()[1], 0u);
    EXPECT_EQ(fsm.active_duties()[2], 0u);

    fsm.tick_ms(100);
    EXPECT_FALSE(fsm.is_transitioning());
}

TEST_CASE(outputs_restored_after_cut_reforms_every_digit_but_not_bench) {
    const DisplayDigits t1234 = format_display_digits(12, 34, false);
    DigitChoreographyFsm fsm{};
    fsm.set_outputs_enabled(true);
    fsm.set_target_digits(t1234);
    for (int ms = 0; ms < 8000; ++ms) fsm.tick_ms(1);
    EXPECT_FALSE(fsm.is_transitioning());

    // Core 1 re-asserts the gate state every tick: a steady "enabled" must not re-trigger anything
    fsm.set_outputs_enabled(true);
    EXPECT_FALSE(fsm.is_transitioning());

    // /OE cut (E-STOP, UVLO/OVP...) then restored: the fluid is in the pool and hold duty alone can't
    // lift it, so all 4 digits must be drained and re-lifted even though the time did not change.
    fsm.set_outputs_enabled(false);
    for (int ms = 0; ms < 2000; ++ms) fsm.tick_ms(1);
    fsm.set_outputs_enabled(true);
    EXPECT_EQ(static_cast<int>(fsm.mode()), static_cast<int>(OperatingMode::PoolSweep));
    std::array<bool, hw::NUM_DIGITS> lifted{};
    for (int ms = 0; ms < 10000; ++ms) {
        fsm.set_outputs_enabled(true);
        fsm.tick_ms(1);
        for (uint8_t d = 0; d < hw::NUM_DIGITS; ++d) {
            if (fsm.active_duties()[d * 8u + 7u] > 0u) lifted[d] = true;
        }
    }
    for (bool l : lifted) EXPECT_TRUE(l);
    EXPECT_FALSE(fsm.is_transitioning());
    EXPECT_EQ(static_cast<int>(fsm.mode()), static_cast<int>(OperatingMode::NormalClock));
    EXPECT_TRUE(fsm.current_digits() == t1234);

    // Bench duties are absolute: an /OE blip during a bench test must leave them untouched
    DutyArray bench{};
    bench[5] = 50u;
    fsm.set_manual_bench(bench);
    fsm.set_outputs_enabled(false);
    fsm.set_outputs_enabled(true);
    fsm.tick_ms(1);
    EXPECT_EQ(static_cast<int>(fsm.mode()), static_cast<int>(OperatingMode::ManualBench));
    EXPECT_EQ(fsm.active_duties()[5], 50u);
}

int main() {
    return ftest::run_all("4-Stage Ferrofluid Digit Choreography FSM");
}

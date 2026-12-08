/**
 * @file test_adversarial.cpp
 * @brief Vicious adversarial & boundary verification suite across clock_core.
 */

#include "test_framework.hpp"
#include "clock_core/bm8563_codec.hpp"
#include "clock_core/digit_fsm.hpp"
#include "clock_core/pwm_composer.hpp"
#include "clock_core/safety.hpp"
#include "clock_core/spsc_queue.hpp"
#include "clock_core/uart_protocol.hpp"

#include <array>
#include <cstdint>
#include <cstring>
#include <limits>
#include <thread>

using namespace ferro;

namespace {

uint32_t simulate_i2s_step(uint32_t& shift_reg, uint16_t left_word, uint16_t right_word) {
    for (int b = 15; b >= 0; --b) {
        shift_reg = (shift_reg << 1u) | (((left_word >> b) & 1u) ? 1u : 0u);
    }
    const uint32_t latched = shift_reg;
    for (int b = 15; b >= 0; --b) {
        shift_reg = (shift_reg << 1u) | (((right_word >> b) & 1u) ? 1u : 0u);
    }
    return latched;
}

}  // namespace

TEST_CASE(max_duty_ceiling_floors_and_never_exceeds_cap) {
    EXPECT_EQ(ClockConfig::quantize_duty(99, 73), 70u);
    EXPECT_EQ(ClockConfig::quantize_duty(73, 73), 70u);
    EXPECT_EQ(ClockConfig::quantize_duty(74, 74), 70u);
    EXPECT_EQ(ClockConfig::quantize_duty(75, 75), 75u);
    EXPECT_EQ(ClockConfig::quantize_duty(255, 255), 100u);
    EXPECT_EQ(ClockConfig::quantize_duty(2, 100), 0u);
    EXPECT_EQ(ClockConfig::quantize_duty(3, 100), 5u);

    ClockConfig cfg{};
    cfg.max_duty_pct         = 73;
    cfg.hold_duty_pct        = 95;
    cfg.peak_duty_pct        = 100;
    cfg.seg_hold_override[8] = 88;
    cfg.sanitize();

    EXPECT_EQ(cfg.max_duty_pct, 70u);
    EXPECT_EQ(cfg.hold_duty_pct, 70u);
    EXPECT_EQ(cfg.peak_duty_pct, 70u);
    EXPECT_EQ(cfg.seg_hold_override[8], 70u);
    EXPECT_EQ(cfg.effective_hold(8), 70u);
    EXPECT_EQ(cfg.effective_hold(99), 0u);
}

TEST_CASE(fsm_mid_transition_retarget_and_dt_invariance) {
    ClockConfig cfg{};
    cfg.hold_duty_pct      = 30u;
    cfg.peak_duty_pct      = 100u;
    cfg.drain_step_ms      = 50u;
    cfg.lift_pulse_ms      = 200u;
    cfg.cascade_overlap_ms = 100u;
    cfg.snap_ms            = 150u;

    DigitChoreographyFsm fsm(cfg);

    // Start BLANK -> 8 on MinOnes
    fsm.set_target_digits({{DIGIT_BLANK, DIGIT_BLANK, DIGIT_BLANK, 8}});
    fsm.tick_ms(150);  // Mid-LiftCascade!
    EXPECT_TRUE(fsm.is_transitioning());
    EXPECT_EQ(fsm.active_stage(), DigitStage::LiftCascade);

    // Mid-cascade retarget to '3' -> must finish forming '8', THEN drain & form '3'
    fsm.set_target_digits({{DIGIT_BLANK, DIGIT_BLANK, DIGIT_BLANK, 3}});
    for (int ms = 0; ms < 4000; ++ms) {
        fsm.tick_ms(1);
    }
    EXPECT_FALSE(fsm.is_transitioning());
    EXPECT_EQ(fsm.current_digits().value[3], 3u);
    EXPECT_EQ(fsm.transitions_completed(), 2u);

    // Verify segment mask of settled '3' (A, B, C, D, G @ 30%, E/F/Lift @ 0%)
    const uint8_t m3 = digit_to_segment_mask(3);
    for (uint8_t bit = 0; bit < 7u; ++bit) {
        const uint8_t want = ((m3 & (1u << bit)) != 0u) ? 30u : 0u;
        EXPECT_EQ(fsm.active_duties()[24u + bit], want);
    }
    EXPECT_EQ(fsm.active_duties()[31], 0u);

    // Verify large dt_ms step invariance against 1 ms steps on full 4-digit rollover
    DigitChoreographyFsm fsm_1ms(cfg);
    DigitChoreographyFsm fsm_big(cfg);
    const DisplayDigits t_start = format_display_digits(12, 59, false);
    const DisplayDigits t_end   = format_display_digits(13, 0, false);

    fsm_1ms.set_target_digits(t_start);
    fsm_big.set_target_digits(t_start);
    for (int i = 0; i < 6000; ++i) fsm_1ms.tick_ms(1);
    fsm_big.tick_ms(6000);
    EXPECT_TRUE(fsm_1ms.current_digits() == fsm_big.current_digits());
    EXPECT_EQ(fsm_1ms.transitions_completed(), fsm_big.transitions_completed());

    fsm_1ms.set_target_digits(t_end);
    fsm_big.set_target_digits(t_end);
    for (int i = 0; i < 1234; ++i) fsm_1ms.tick_ms(1);
    fsm_big.tick_ms(333);
    fsm_big.tick_ms(501);
    fsm_big.tick_ms(400);
    EXPECT_TRUE(fsm_1ms.current_digits() == fsm_big.current_digits());
    EXPECT_EQ(static_cast<int>(fsm_1ms.active_stage()), static_cast<int>(fsm_big.active_stage()));
    EXPECT_EQ(fsm_1ms.active_digit(), fsm_big.active_digit());
    for (uint8_t ch = 0; ch < hw::TOTAL_CHANNELS; ++ch) {
        EXPECT_EQ(fsm_1ms.active_duties()[ch], fsm_big.active_duties()[ch]);
    }
}

TEST_CASE(fsm_manual_bench_to_pool_sweep_and_reverted_target) {
    DigitChoreographyFsm fsm{};
    DutyArray bench{};
    bench.fill(100u);
    fsm.set_manual_bench(bench);
    fsm.set_target_digits(format_display_digits(10, 42, false));

    // Trigger PoolSweep straight from ManualBench -> must clear manual duties & re-form 10:42
    fsm.trigger_pool_sweep();
    EXPECT_EQ(static_cast<int>(fsm.mode()), static_cast<int>(OperatingMode::PoolSweep));
    for (int i = 0; i < 8000; ++i) fsm.tick_ms(1);
    EXPECT_FALSE(fsm.is_transitioning());
    EXPECT_EQ(static_cast<int>(fsm.mode()), static_cast<int>(OperatingMode::NormalClock));
    EXPECT_EQ(fsm.current_digits().value[0], 1u);
    EXPECT_EQ(fsm.current_digits().value[1], 0u);
    EXPECT_EQ(fsm.current_digits().value[2], 4u);
    EXPECT_EQ(fsm.current_digits().value[3], 2u);

    // Revert pending digit target before peak token reaches MinOnes
    fsm.set_target_digits(format_display_digits(11, 45, false));  // H1 (0->1) and M1 (2->5) dirty
    fsm.tick_ms(50);                                              // H1 currently active
    fsm.set_target_digits(format_display_digits(11, 42, false));  // M1 reverted back to 2!
    const uint32_t before = fsm.transitions_completed();
    for (int i = 0; i < 3000; ++i) fsm.tick_ms(1);
    EXPECT_FALSE(fsm.is_transitioning());
    EXPECT_EQ(fsm.transitions_completed(), before + 1u);          // Only H1 transitioned, M1 skipped!
    EXPECT_EQ(fsm.current_digits().value[3], 2u);

    // Emergency force_all_off
    fsm.force_all_off();
    for (uint8_t ch = 0; ch < hw::TOTAL_CHANNELS; ++ch) {
        EXPECT_EQ(fsm.active_duties()[ch], 0u);
    }
}

TEST_CASE(safety_nan_deadband_bounce_and_exact_watchdog_boundary) {
    SafetySupervisor sup{};
    sup.mark_zero_frame_latched();
    sup.kick_core0(0);
    sup.kick_core1(0);

    // Fill healthy 12.0 V
    for (uint32_t t = 0; t < 250; t += 50) sup.update_rail_adc_mv(1091.0f, t);
    EXPECT_TRUE(sup.evaluate(250));

    // Inject NaN / +Inf / -Inf ADC samples -> must not corrupt median filter or cause spurious NaN rail_v
    sup.update_rail_adc_mv(std::numeric_limits<float>::quiet_NaN(), 300);
    sup.update_rail_adc_mv(std::numeric_limits<float>::infinity(), 350);
    sup.update_rail_adc_mv(-std::numeric_limits<float>::infinity(), 400);
    EXPECT_TRUE(sup.evaluate(400));
    EXPECT_NEAR(sup.rail_v(), 12.0f, 0.05f);

    // Trip UVLO via sustained 10.2 V (927 mV)
    for (int i = 0; i < 6; ++i) sup.update_rail_adc_mv(927.0f, static_cast<uint32_t>(450 + i * 50));
    EXPECT_FALSE(sup.evaluate(750));
    EXPECT_TRUE((sup.faults() & FAULT_RAIL_UVLO) != 0u);

    // Recovery bounce test: interleave 10.6 V (964 mV) and 12.0 V (1091 mV) around the median-of-5 boundary
    // so filtered_rail_v_ hits: 12.0 V (ok=1), 12.0 V (ok=2), 10.6 V (deadband -> MUST reset ok=0!), 12.0 V (ok=1 < 3 -> STILL TRIPPED!).
    for (int i = 0; i < 5; ++i) sup.update_rail_adc_mv(964.0f, static_cast<uint32_t>(800 + i * 50));  // fill [964,964,964,964,964]
    sup.update_rail_adc_mv(1091.0f, 1050);  // [1091, 964, 964, 964, 964] -> med 964
    sup.update_rail_adc_mv(964.0f,  1100);  // [1091, 964, 964, 964, 964] -> med 964
    sup.update_rail_adc_mv(1091.0f, 1150);  // [1091, 964, 1091, 964, 964] -> med 964
    sup.update_rail_adc_mv(1091.0f, 1200);  // [1091, 964, 1091, 1091, 964] -> med 1091 (ok_consec=1)
    sup.update_rail_adc_mv(964.0f,  1250);  // [1091, 964, 1091, 1091, 964] -> med 1091 (ok_consec=2)
    EXPECT_FALSE(sup.evaluate(1250));
    sup.update_rail_adc_mv(964.0f,  1300);  // [964, 964, 1091, 1091, 964] -> med 964 (deadband -> ok_consec=0!)
    EXPECT_FALSE(sup.evaluate(1300));
    sup.update_rail_adc_mv(1091.0f, 1350);  // [964, 1091, 1091, 1091, 964] -> med 1091 (ok_consec=1 < 3!)
    EXPECT_FALSE(sup.evaluate(1350));
    EXPECT_TRUE((sup.faults() & FAULT_RAIL_UVLO) != 0u);
    sup.update_rail_adc_mv(1091.0f, 1400);  // ok_consec=2
    EXPECT_FALSE(sup.evaluate(1400));
    sup.update_rail_adc_mv(1091.0f, 1450);  // ok_consec=3 -> clears!
    EXPECT_TRUE(sup.evaluate(1450));

    // Watchdog exact boundary: 2000 ms is OK, 2001 ms stalls
    const uint32_t base = 0xFFFFFF00u;
    sup.kick_core0(base);
    sup.kick_core1(base);
    for (int i = 0; i < 6; ++i) sup.update_rail_adc_mv(1091.0f, base);
    EXPECT_TRUE(sup.evaluate(base + 2000u));
    sup.kick_core0(base + 2001u);
    EXPECT_FALSE(sup.evaluate(base + 2001u));
    EXPECT_TRUE((sup.faults() & FAULT_CORE1_STALL) != 0u);

    // Non-finite current trips overcurrent
    sup.kick_core1(base + 2010u);
    sup.update_est_current_a(std::numeric_limits<float>::quiet_NaN());
    EXPECT_FALSE(sup.evaluate(base + 2010u));
    EXPECT_TRUE((sup.faults() & FAULT_OVERCURRENT) != 0u);
    sup.update_est_current_a(1.0f);
    EXPECT_TRUE(sup.evaluate(base + 2020u));
}

TEST_CASE(bm8563_calendar_exhaustive_epoch_and_leap_boundaries) {
    // Reject out-of-range years and invalid end-of-month dates
    std::array<uint8_t, 7> raw{};
    EXPECT_FALSE(bm8563_encode_time({1999, 12, 31, 23, 59, 59, true}, raw));
    EXPECT_FALSE(bm8563_encode_time({2100, 1, 1, 0, 0, 0, true}, raw));
    EXPECT_FALSE(bm8563_encode_time({2026, 4, 31, 12, 0, 0, true}, raw));
    EXPECT_FALSE(bm8563_encode_time({2026, 2, 29, 12, 0, 0, true}, raw));
    EXPECT_TRUE(bm8563_encode_time({2096, 2, 29, 23, 59, 59, true}, raw));
    EXPECT_TRUE(bm8563_decode_time(raw).valid);

    // Walk every single day of a 4-year cycle (2024..2027 = 1461 days including Feb 29, 2024)
    // and assert utc_to_unix_epoch advances by exact 86400 s per day and round-trips through BM8563 BCD!
    int64_t prev_epoch = -1;
    int days_checked   = 0;
    for (uint16_t y = 2024; y <= 2027; ++y) {
        for (uint8_t m = 1; m <= 12; ++m) {
            const uint8_t dim = days_in_month(y, m);
            for (uint8_t d = 1; d <= dim; ++d) {
                const ClockTime t{y, m, d, 12, 34, 56, true};
                EXPECT_TRUE(bm8563_encode_time(t, raw));
                const ClockTime dec = bm8563_decode_time(raw);
                EXPECT_TRUE(dec.valid);
                EXPECT_EQ(dec.year, y);
                EXPECT_EQ(dec.month, m);
                EXPECT_EQ(dec.day, d);
                const int64_t ep = utc_to_unix_epoch(dec);
                if (prev_epoch >= 0) {
                    EXPECT_EQ(ep - prev_epoch, 86400LL);
                }
                prev_epoch = ep;
                ++days_checked;
            }
        }
    }
    EXPECT_EQ(days_checked, 1461);

    // Nightly sweep year rollover (day 365 -> day 0)
    ClockConfig cfg{};
    uint16_t last_day = 365;
    EXPECT_TRUE(should_trigger_nightly_sweep(cfg, 3, 0, 0, last_day));
    EXPECT_FALSE(should_trigger_nightly_sweep(cfg, 3, 0, 0, last_day));
}

TEST_CASE(uart_cli_trailing_tokens_overflow_and_json_truncation) {
    ClockConfig cfg{};
    cfg.max_duty_pct = 100u;

    // Trailing garbage rejected on ALL commands
    EXPECT_EQ(static_cast<int>(parse_cli_line("STATUS extra", cfg).action),     static_cast<int>(CliAction::InvalidSyntax));
    EXPECT_EQ(static_cast<int>(parse_cli_line("HELP extra", cfg).action),       static_cast<int>(CliAction::InvalidSyntax));
    EXPECT_EQ(static_cast<int>(parse_cli_line("SWEEP extra", cfg).action),      static_cast<int>(CliAction::InvalidSyntax));
    EXPECT_EQ(static_cast<int>(parse_cli_line("RESUME extra", cfg).action),     static_cast<int>(CliAction::InvalidSyntax));
    EXPECT_EQ(static_cast<int>(parse_cli_line("ESTOP extra", cfg).action),      static_cast<int>(CliAction::InvalidSyntax));
    EXPECT_EQ(static_cast<int>(parse_cli_line("CLEAR extra", cfg).action),      static_cast<int>(CliAction::InvalidSyntax));
    EXPECT_EQ(static_cast<int>(parse_cli_line("TEST 8 50 extra", cfg).action),  static_cast<int>(CliAction::InvalidSyntax));
    EXPECT_EQ(static_cast<int>(parse_cli_line("ALL 30 extra", cfg).action),     static_cast<int>(CliAction::InvalidSyntax));
    EXPECT_EQ(static_cast<int>(parse_cli_line("HOLD 30 extra", cfg).action),    static_cast<int>(CliAction::InvalidSyntax));
    EXPECT_EQ(static_cast<int>(parse_cli_line("MAXDUTY 80 extra", cfg).action), static_cast<int>(CliAction::InvalidSyntax));
    EXPECT_EQ(static_cast<int>(parse_cli_line("SET 12:30 extra", cfg).action),  static_cast<int>(CliAction::InvalidSyntax));

    // Malformed minutes & oversized token rejected
    EXPECT_EQ(static_cast<int>(parse_cli_line("SET 12:3", cfg).action), static_cast<int>(CliAction::InvalidSyntax));
    EXPECT_EQ(static_cast<int>(parse_cli_line("TEST 8 0000000000000000000000000000000000", cfg).action),
              static_cast<int>(CliAction::InvalidSyntax));

    // Single-digit hour with 2-digit minute accepted
    auto r_905 = parse_cli_line("SET 9:05", cfg);
    EXPECT_EQ(static_cast<int>(r_905.action), static_cast<int>(CliAction::PushIpc));
    EXPECT_EQ(r_905.ipc_cmd.digits.value[0], DIGIT_BLANK);
    EXPECT_EQ(r_905.ipc_cmd.digits.value[1], 9u);
    EXPECT_EQ(r_905.ipc_cmd.digits.value[2], 0u);
    EXPECT_EQ(r_905.ipc_cmd.digits.value[3], 5u);

    // JSON truncation safety
    DriveTelemetry drv{};
    SafetyStatus saf{};
    ClockTime utc{};
    EXPECT_EQ(format_status_json(nullptr, 100, drv, saf, cfg, utc), 0u);
    char tiny[16]{};
    EXPECT_EQ(format_status_json(tiny, 0, drv, saf, cfg, utc), 0u);
    const std::size_t w = format_status_json(tiny, sizeof(tiny), drv, saf, cfg, utc);
    EXPECT_EQ(w, sizeof(tiny) - 1u);
    EXPECT_EQ(tiny[sizeof(tiny) - 1u], '\0');
}

TEST_CASE(pwm_dma_mixed_32ch_fuzz_and_ipc_stress) {
    // Mixed duties across all 32 channels (every 5% step 0..100%) capped at max_duty=83 (floors to 80%)
    DutyArray mixed{};
    for (uint8_t ch = 0; ch < hw::TOTAL_CHANNELS; ++ch) {
        mixed[ch] = static_cast<uint8_t>((ch * 7u) % 101u);
    }
    const auto frames = compose_staggered_pwm(mixed, 83u, true);
    const auto dma    = pack_i2s_dma_ring(frames);

    // Run 3 periods through virtual shift register hardware
    uint32_t sr = 0;
    PwmFrameRing observed{};
    for (int p = 0; p < 3; ++p) {
        for (uint8_t f = 0; f < hw::PWM_SLOTS; ++f) {
            const uint32_t lat = simulate_i2s_step(sr, dma[2u * f], dma[2u * f + 1u]);
            if (p == 2) observed[f] = lat;
        }
    }

    for (uint8_t ch = 0; ch < hw::TOTAL_CHANNELS; ++ch) {
        const uint8_t dig = static_cast<uint8_t>(ch / hw::CHANNELS_PER_DIGIT);
        const uint8_t bit = static_cast<uint8_t>(ch % hw::CHANNELS_PER_DIGIT);
        const uint8_t expected_slots = static_cast<uint8_t>(ClockConfig::quantize_duty(mixed[ch], 83u) / 5u);
        uint8_t got_slots = 0;
        for (uint8_t f = 0; f < hw::PWM_SLOTS; ++f) {
            EXPECT_EQ(observed[f], frames[f]);
            const uint8_t mask = unpack_digit_mask(observed[f], static_cast<DigitId>(dig));
            if ((mask & (1u << bit)) != 0u) ++got_slots;
        }
        EXPECT_EQ(got_slots, expected_slots);
    }

    // 100,000-command SPSC payload integrity stress
    SpscQueue<IpcCommand, 64> q{};
    constexpr uint32_t kN = 100000u;
    std::thread prod([&]() {
        for (uint32_t i = 0; i < kN; ++i) {
            IpcCommand c{};
            c.type = IpcCmdType::SetManualBench;
            c.manual_duties[0] = static_cast<uint8_t>(i & 0xFFu);
            c.manual_duties[31] = static_cast<uint8_t>((i >> 8u) & 0xFFu);
            while (!q.push(c)) {}
        }
    });
    uint32_t got = 0;
    bool ok = true;
    while (got < kN) {
        IpcCommand rx{};
        if (q.pop(rx)) {
            if (rx.manual_duties[0] != static_cast<uint8_t>(got & 0xFFu) ||
                rx.manual_duties[31] != static_cast<uint8_t>((got >> 8u) & 0xFFu)) {
                ok = false;
            }
            ++got;
        }
    }
    prod.join();
    EXPECT_TRUE(ok);
    EXPECT_TRUE(q.empty());
}

int main() {
    return ftest::run_all("Adversarial Boundary, Concurrency & Hardware-Fuzz Suite");
}

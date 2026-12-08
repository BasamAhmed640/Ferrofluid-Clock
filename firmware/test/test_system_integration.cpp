/**
 * @file test_system_integration.cpp
 * @brief Closed-loop end-to-end integration test linking RTC -> IPC -> FSM -> PWM/DMA -> Safety.
 */

#include "test_framework.hpp"
#include "clock_core/bm8563_codec.hpp"
#include "clock_core/digit_fsm.hpp"
#include "clock_core/pwm_composer.hpp"
#include "clock_core/safety.hpp"
#include "clock_core/spsc_queue.hpp"
#include "clock_core/uart_protocol.hpp"

using namespace ferro;

TEST_CASE(full_lifecycle_boot_rollover_fault_injection_and_recovery) {
    ClockConfig cfg{};
    cfg.hold_duty_pct = 30u;
    cfg.max_duty_pct  = 100u;

    SpscQueue<IpcCommand, 16> ipc{};
    DigitChoreographyFsm      fsm(cfg);
    SafetySupervisor          safety{};

    uint32_t t_ms = 0;

    // 1. Boot phase: /OE MUST stay disabled before zero-frame latch
    safety.kick_core0(t_ms);
    safety.kick_core1(t_ms);
    safety.update_rail_adc_mv(1091.0f, t_ms);  // 12.0 V
    EXPECT_FALSE(safety.evaluate(t_ms));

    // Latch 0x00000000 -> arm safety -> /OE turns ON
    safety.mark_zero_frame_latched();
    EXPECT_TRUE(safety.evaluate(t_ms));

    // 2. Decode RTC time 12:59 from raw BM8563 registers and push over IPC
    std::array<uint8_t, 7> rtc_regs{};
    EXPECT_TRUE(bm8563_encode_time({2026, 12, 1, 12, 59, 0, true}, rtc_regs));
    const ClockTime decoded = bm8563_decode_time(rtc_regs);
    EXPECT_TRUE(decoded.valid);

    IpcCommand cmd{};
    cmd.type   = IpcCmdType::SetTargetDigits;
    cmd.digits = format_display_digits(decoded.hour, decoded.minute, cfg.use_24h);
    EXPECT_TRUE(ipc.push(cmd));

    // Run Core 1 + Core 0 closed loop until 12:59 settles
    auto step_system = [&](uint32_t ms_count, float adc_mv) {
        for (uint32_t i = 0; i < ms_count; ++i) {
            IpcCommand rx{};
            while (ipc.pop(rx)) {
                if (rx.type == IpcCmdType::SetTargetDigits)  fsm.set_target_digits(rx.digits);
                if (rx.type == IpcCmdType::SetManualBench)   fsm.set_manual_bench(rx.manual_duties);
                if (rx.type == IpcCmdType::TriggerPoolSweep) fsm.trigger_pool_sweep();
                if (rx.type == IpcCmdType::ResumeNormalClock) fsm.resume_normal_clock();
            }
            fsm.tick_ms(1);
            ++t_ms;
            if ((t_ms % 50u) == 0u) {
                safety.kick_core0(t_ms);
                safety.kick_core1(t_ms);
                safety.update_rail_adc_mv(adc_mv, t_ms);
                safety.update_est_current_a(estimate_rail_current_a(fsm.active_duties(), safety.rail_v()));
                safety.evaluate(t_ms);
            }
        }
    };

    step_system(5000, 1091.0f);
    EXPECT_FALSE(fsm.is_transitioning());
    EXPECT_TRUE(safety.is_oe_allowed());

    // Verify steady-state DMA frames are non-zero & rail current is ~0.35..0.50 A
    auto frames_ok = compose_staggered_pwm(fsm.active_duties(), cfg.max_duty_pct, safety.is_oe_allowed());
    bool any_nonzero = false;
    for (auto w : frames_ok) if (w != 0u) any_nonzero = true;
    EXPECT_TRUE(any_nonzero);
    EXPECT_TRUE(estimate_rail_current_a(fsm.active_duties(), 12.0f) < 0.6f);

    // 3. Fault Injection: someone plugs in a 19 V laptop brick! (19 V / 11 = 1727 mV)
    step_system(100, 1727.0f);
    EXPECT_FALSE(safety.is_oe_allowed());
    EXPECT_TRUE((safety.faults() & FAULT_RAIL_OVP) != 0u);

    // Verify PWM composer immediately outputs 100% ZEROS when safety inhibits /OE!
    auto frames_fault = compose_staggered_pwm(fsm.active_duties(), cfg.max_duty_pct, safety.is_oe_allowed());
    for (auto w : frames_fault) EXPECT_EQ(w, 0u);

    // 4. Restore 12.0 V brick -> single 50 ms sample must NOT prematurely clear fault (debounce!)
    step_system(50, 1091.0f);
    EXPECT_FALSE(safety.is_oe_allowed());
    EXPECT_TRUE((safety.faults() & FAULT_RAIL_OVP) != 0u);

    // After sustained valid 12.0 V readings (>= 3 consecutive), /OE auto-recovers cleanly
    step_system(350, 1091.0f);
    EXPECT_TRUE(safety.is_oe_allowed());
    EXPECT_EQ(safety.faults(), FAULT_NONE);

    // 5. CLI bench command "ALL 100" -> all 32 coils @ 100% continuous stays safely under 8 A jack limit!
    const auto cli = parse_cli_line("ALL 100", cfg);
    EXPECT_EQ(static_cast<int>(cli.action), static_cast<int>(CliAction::PushIpc));
    EXPECT_TRUE(ipc.push(cli.ipc_cmd));
    step_system(200, 1091.0f);
    EXPECT_TRUE(safety.is_oe_allowed());
    EXPECT_EQ(safety.faults(), FAULT_NONE);
    EXPECT_TRUE(estimate_rail_current_a(fsm.active_duties(), 12.0f) < hw::RAIL_MAX_CURRENT_A);
}

TEST_CASE(display_reforms_after_safety_cuts_and_restores_oe) {
    // Mirrors the Core 1 loop: the FSM is told every tick whether the safety layer lets /OE go LOW.
    ClockConfig cfg{};
    DigitChoreographyFsm fsm(cfg);
    SafetySupervisor safety{};
    safety.mark_zero_frame_latched();
    uint32_t t_ms = 0;
    float adc_mv = 1091.0f;  // 12.0 V

    std::array<uint32_t, hw::NUM_DIGITS> lift_ms_with_oe{};
    auto run = [&](uint32_t ms) {
        for (uint32_t i = 0; i < ms; ++i) {
            if ((t_ms % 50u) == 0u) {
                safety.kick_core0(t_ms);
                safety.kick_core1(t_ms);
                safety.update_rail_adc_mv(adc_mv, t_ms);
                safety.evaluate(t_ms);
            }
            fsm.set_outputs_enabled(safety.is_oe_allowed());
            fsm.tick_ms(1);
            for (uint8_t d = 0; d < hw::NUM_DIGITS; ++d) {
                if (safety.is_oe_allowed() && fsm.active_duties()[d * 8u + 7u] > 0u) ++lift_ms_with_oe[d];
            }
            ++t_ms;
        }
    };

    // 12 V brick plugged in late: digits requested while the rail is still dead (UVLO)
    adc_mv = 0.0f;
    fsm.set_target_digits(format_display_digits(9, 41, false));
    run(8000);
    EXPECT_FALSE(safety.is_oe_allowed());
    adc_mv = 1091.0f;
    run(8000);
    EXPECT_TRUE(safety.is_oe_allowed());
    // H10 is blank at 9:41, so only H1/M10/M1 have fluid to lift - and they must, with /OE actually LOW
    EXPECT_TRUE(lift_ms_with_oe[1] > 0u && lift_ms_with_oe[2] > 0u && lift_ms_with_oe[3] > 0u);
    EXPECT_FALSE(fsm.is_transitioning());

    // Mid-display OVP fault (wrong brick) for 1 s, then recovery: every digit is re-lifted at 9:41
    lift_ms_with_oe.fill(0u);
    adc_mv = 1727.0f;  // 19 V
    run(1000);
    EXPECT_FALSE(safety.is_oe_allowed());
    adc_mv = 1091.0f;
    run(8000);
    EXPECT_TRUE(safety.is_oe_allowed());
    EXPECT_TRUE(lift_ms_with_oe[1] > 0u && lift_ms_with_oe[2] > 0u && lift_ms_with_oe[3] > 0u);
    EXPECT_FALSE(fsm.is_transitioning());
    EXPECT_TRUE(fsm.current_digits() == format_display_digits(9, 41, false));
}

int main() {
    return ftest::run_all("End-to-End Closed-Loop System Integration");
}

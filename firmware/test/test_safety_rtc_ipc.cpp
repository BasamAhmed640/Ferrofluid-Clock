/**
 * @file test_safety_rtc_ipc.cpp
 * @brief Unit tests for SafetySupervisor, BM8563 codec, lock-free SpscQueue, and UART CLI/JSON.
 */

#include "test_framework.hpp"
#include "clock_core/bm8563_codec.hpp"
#include "clock_core/pwm_composer.hpp"
#include "clock_core/safety.hpp"
#include "clock_core/spsc_queue.hpp"
#include "clock_core/uart_protocol.hpp"

#include <cstring>
#include <thread>

using namespace ferro;

TEST_CASE(safety_boot_interlock_and_divider_conversion) {
    // 100k/10k divider = 11.0x gain: 1090.91 mV -> 12.00 V; 2218.18 mV -> 24.40 V TVS clamp
    EXPECT_NEAR(SafetySupervisor::adc_mv_to_rail_v(1090.91f), 12.0f, 0.01f);
    EXPECT_NEAR(SafetySupervisor::adc_mv_to_rail_v(2218.18f), 24.4f, 0.01f);

    SafetySupervisor sup{};
    // Even with healthy 12.0 V, /OE MUST remain disabled until zero frame is latched!
    sup.kick_core0(100);
    sup.kick_core1(100);
    sup.update_rail_adc_mv(1090.9f, 100);
    EXPECT_FALSE(sup.evaluate(100));
    EXPECT_TRUE((sup.faults() & FAULT_NOT_ARMED) != 0u);

    // Arm after 0x00000000 latched -> /OE enabled!
    sup.mark_zero_frame_latched();
    EXPECT_TRUE(sup.evaluate(100));
    EXPECT_EQ(sup.faults(), FAULT_NONE);
}

TEST_CASE(safety_uvlo_ovp_debounce_glitch_rejection_and_hysteresis) {
    SafetySupervisor sup{};
    sup.mark_zero_frame_latched();
    sup.kick_core0(0);
    sup.kick_core1(0);

    // Fill median-of-5 buffer with steady 12.0 V (1091 mV)
    for (uint32_t t = 0; t < 250; t += 50) {
        sup.update_rail_adc_mv(1091.0f, t);
    }
    EXPECT_TRUE(sup.evaluate(250));

    // Single-sample noise spike to 14.0 V (1273 mV) must NOT false-trip (rejected by median filter!)
    sup.update_rail_adc_mv(1273.0f, 300);
    EXPECT_TRUE(sup.evaluate(300));
    EXPECT_EQ(sup.faults(), FAULT_NONE);

    // Sustained UVLO (10.2 V = 927 mV) trips cleanly after median + debounce
    for (int i = 0; i < 6; ++i) {
        sup.update_rail_adc_mv(927.0f, static_cast<uint32_t>(350 + i * 50));
    }
    EXPECT_FALSE(sup.evaluate(650));
    EXPECT_TRUE((sup.faults() & FAULT_RAIL_UVLO) != 0u);

    // 10.6 V (964 mV) is inside hysteresis deadband (< 10.8 V recover) -> MUST stay tripped!
    for (int i = 0; i < 6; ++i) {
        sup.update_rail_adc_mv(964.0f, static_cast<uint32_t>(700 + i * 50));
    }
    EXPECT_FALSE(sup.evaluate(1000));

    // 12.0 V restores cleanly after debounce
    for (int i = 0; i < 6; ++i) {
        sup.update_rail_adc_mv(1091.0f, static_cast<uint32_t>(1050 + i * 50));
    }
    EXPECT_TRUE(sup.evaluate(1350));
    EXPECT_EQ(sup.faults(), FAULT_NONE);

    // Severe wrong-brick OVP (19.0 V laptop brick = 1727 mV) -> IMMEDIATE 0-debounce trip!
    sup.update_rail_adc_mv(1727.0f, 1400);
    EXPECT_FALSE(sup.evaluate(1400));
    EXPECT_TRUE((sup.faults() & FAULT_RAIL_OVP) != 0u);
}

TEST_CASE(safety_watchdog_stall_wraparound_overcurrent_and_estop) {
    SafetySupervisor sup{};
    sup.mark_zero_frame_latched();
    // Start near uint32_t wraparound boundary to prove unsigned subtraction is wrap-safe!
    const uint32_t t0 = 0xFFFFF800u;
    sup.kick_core0(t0);
    sup.kick_core1(t0);
    sup.update_rail_adc_mv(1091.0f, t0);
    EXPECT_TRUE(sup.evaluate(t0 + 1000u));

    // Advance 2500 ms across 32-bit wrap -> Core 1 stalled!
    sup.kick_core0(t0 + 2500u);
    EXPECT_FALSE(sup.evaluate(t0 + 2500u));
    EXPECT_TRUE((sup.faults() & FAULT_CORE1_STALL) != 0u);

    // Core 1 recovers
    sup.kick_core1(t0 + 2550u);
    EXPECT_TRUE(sup.evaluate(t0 + 2550u));

    // Overcurrent above PJ-063BH 8.0 A rating trips FAULT_OVERCURRENT
    sup.update_est_current_a(8.4f);
    EXPECT_FALSE(sup.evaluate(t0 + 2600u));
    EXPECT_TRUE((sup.faults() & FAULT_OVERCURRENT) != 0u);
    sup.update_est_current_a(5.5f);
    EXPECT_TRUE(sup.evaluate(t0 + 2650u));

    // E-STOP latches until explicitly cleared
    sup.set_estop(true);
    EXPECT_FALSE(sup.evaluate(t0 + 2700u));
    EXPECT_TRUE(sup.try_clear_faults(t0 + 2750u));
}

TEST_CASE(bm8563_bcd_calendar_vl_and_unix_epoch) {
    EXPECT_EQ(bin_to_bcd(0), 0x00u);
    EXPECT_EQ(bin_to_bcd(59), 0x59u);
    EXPECT_EQ(bcd_to_bin(0x23), 23u);
    EXPECT_TRUE(is_leap_year(2000));
    EXPECT_TRUE(is_leap_year(2024));
    EXPECT_FALSE(is_leap_year(2026));
    EXPECT_FALSE(is_leap_year(2100));

    // Round-trip encode -> decode
    ClockTime orig{2026, 12, 1, 18, 0, 0, true};
    std::array<uint8_t, 7> raw{};
    EXPECT_TRUE(bm8563_encode_time(orig, raw));
    EXPECT_EQ(raw[0] & bm8563::VL_BIT, 0u);  // VL cleared on write

    const ClockTime dec = bm8563_decode_time(raw);
    EXPECT_TRUE(dec.valid);
    EXPECT_EQ(dec.year, 2026u); EXPECT_EQ(dec.month, 12u); EXPECT_EQ(dec.day, 1u);
    EXPECT_EQ(dec.hour, 18u);   EXPECT_EQ(dec.minute, 0u); EXPECT_EQ(dec.second, 0u);

    // Dead CR2032 coin cell (VL bit = 1) must mark time invalid!
    raw[0] |= bm8563::VL_BIT;
    EXPECT_FALSE(bm8563_decode_time(raw).valid);

    // Invalid calendar (Feb 29, 2026 — non-leap year) rejected!
    ClockTime bad_feb{2026, 2, 29, 12, 0, 0, true};
    EXPECT_FALSE(bm8563_encode_time(bad_feb, raw));
    ClockTime good_feb{2028, 2, 29, 12, 0, 0, true};
    EXPECT_TRUE(bm8563_encode_time(good_feb, raw));

    // Known exact Unix epoch checks (zero TZ mutation!)
    EXPECT_EQ(utc_to_unix_epoch({2000, 1, 1, 0, 0, 0, true}), 946684800LL);
    EXPECT_EQ(utc_to_unix_epoch({2026, 12, 1, 18, 0, 0, true}), 1796148000LL);

    // Nightly 03:00 pool sweep fires strictly once per day
    ClockConfig cfg{};
    uint16_t last_day = 0xFFFF;
    EXPECT_FALSE(should_trigger_nightly_sweep(cfg, 2, 59, 100, last_day));
    EXPECT_TRUE(should_trigger_nightly_sweep(cfg, 3, 0, 100, last_day));
    EXPECT_FALSE(should_trigger_nightly_sweep(cfg, 3, 0, 100, last_day));  // Already ran today
    EXPECT_TRUE(should_trigger_nightly_sweep(cfg, 3, 0, 101, last_day));   // Fires next day
}

TEST_CASE(spsc_queue_boundaries_and_multithreaded_stress) {
    SpscQueue<uint32_t, 8> q{};
    EXPECT_TRUE(q.empty());
    for (uint32_t i = 0; i < 7u; ++i) EXPECT_TRUE(q.push(i));
    EXPECT_FALSE(q.push(99u));  // CapacityPow2 - 1 = 7 max items
    EXPECT_EQ(q.size(), 7u);

    uint32_t out = 0;
    for (uint32_t i = 0; i < 7u; ++i) {
        EXPECT_TRUE(q.pop(out));
        EXPECT_EQ(out, i);
    }
    EXPECT_FALSE(q.pop(out));

    // Real 2-thread concurrent stress test (simulates Core 0 producer -> Core 1 consumer)
    SpscQueue<uint32_t, 64> cq{};
    constexpr uint32_t kTotal = 50000u;
    std::thread producer([&]() {
        for (uint32_t i = 1; i <= kTotal; ++i) {
            while (!cq.push(i)) { /* spin */ }
        }
    });
    uint32_t expected = 1u;
    bool order_ok = true;
    while (expected <= kTotal) {
        uint32_t val = 0;
        if (cq.pop(val)) {
            if (val != expected) order_ok = false;
            ++expected;
        }
    }
    producer.join();
    EXPECT_TRUE(order_ok);
    EXPECT_TRUE(cq.empty());
}

TEST_CASE(uart_cli_parser_and_json_telemetry) {
    ClockConfig cfg{};
    cfg.max_duty_pct = 100u;

    auto r1 = parse_cli_line("test 8 47", cfg);
    EXPECT_EQ(static_cast<int>(r1.action), static_cast<int>(CliAction::PushIpc));
    EXPECT_EQ(r1.ipc_cmd.manual_duties[8], 45u);  // Quantized to 5% step
    EXPECT_EQ(r1.ipc_cmd.manual_duties[0], 0u);

    auto r2 = parse_cli_line("ALL 100", cfg);
    EXPECT_EQ(static_cast<int>(r2.action), static_cast<int>(CliAction::PushIpc));
    EXPECT_EQ(r2.ipc_cmd.manual_duties[31], 100u);

    auto r3 = parse_cli_line("set 13:05", cfg);
    EXPECT_EQ(static_cast<int>(r3.action), static_cast<int>(CliAction::PushIpc));
    EXPECT_EQ(r3.ipc_cmd.digits.value[0], DIGIT_BLANK);
    EXPECT_EQ(r3.ipc_cmd.digits.value[1], 1u);
    EXPECT_EQ(r3.ipc_cmd.digits.value[3], 5u);

    // Reject out-of-bounds channels, >100% duty, bad times, garbage
    EXPECT_EQ(static_cast<int>(parse_cli_line("TEST 32 50", cfg).action), static_cast<int>(CliAction::InvalidSyntax));
    EXPECT_EQ(static_cast<int>(parse_cli_line("TEST 0 105", cfg).action), static_cast<int>(CliAction::InvalidSyntax));
    EXPECT_EQ(static_cast<int>(parse_cli_line("SET 25:00", cfg).action),  static_cast<int>(CliAction::InvalidSyntax));
    EXPECT_EQ(static_cast<int>(parse_cli_line("FOOBAR", cfg).action),     static_cast<int>(CliAction::InvalidSyntax));

    // Verify JSON telemetry formatting
    DriveTelemetry drv{};
    drv.current_digits = format_display_digits(10, 8, false);
    drv.est_rail_amps  = 0.35f;
    drv.est_coil_watts = 2.6f;
    SafetyStatus saf{};
    saf.rail_v         = 12.04f;
    saf.oe_enabled_low = true;
    saf.faults         = FAULT_NONE;
    ClockTime utc{2026, 12, 1, 18, 30, 0, true};

    char json[512];
    const std::size_t n = format_status_json(json, sizeof(json), drv, saf, cfg, utc);
    EXPECT_TRUE(n > 50u && n < sizeof(json));
    EXPECT_TRUE(std::strstr(json, "\"rail_v\":12.04") != nullptr);
    EXPECT_TRUE(std::strstr(json, "\"digits\":[1,0,0,8]") != nullptr);
    EXPECT_TRUE(std::strstr(json, "\"oe_enabled\":true") != nullptr);
    EXPECT_TRUE(std::strstr(json, "\"utc\":\"2026-12-01T18:30:00Z\"") != nullptr);
}

int main() {
    return ftest::run_all("Safety Supervisor, BM8563 RTC Codec, IPC Queue & CLI/JSON");
}

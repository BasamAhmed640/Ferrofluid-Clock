/**
 * @file test_pwm_and_shift_register.cpp
 * @brief Cycle-accurate 4x 74HC595D + I2S DMA hardware simulator & electrical load tests.
 */

#include "test_framework.hpp"
#include "clock_core/pwm_composer.hpp"

#include <array>
#include <cstdint>

using namespace ferro;

namespace {

// Cycle-accurate hardware model of 4x cascaded Toshiba 74HC595D shift registers
// matching Ferrofluid_CLOCK.zen: ESP32 GPIO19 -> H10 -> H1 -> M10 -> M1
struct Virtual74HC595Chain {
    uint32_t shift_reg = 0;   // [31:24]=M1, [23:16]=M10, [15:8]=H1, [7:0]=H10
    uint32_t latch_reg = 0;
    bool     oe_low    = false;

    void clock_bit(bool ser_bit) {
        // Each rising edge on SRCLK shifts H10.QA -> H10.QB ... -> H10.QH' -> H1.SER -> ... -> M1.QH
        shift_reg = (shift_reg << 1u) | (ser_bit ? 1u : 0u);
    }

    void clock_u16_msb_first(uint16_t word) {
        for (int b = 15; b >= 0; --b) {
            clock_bit(((word >> b) & 1u) != 0u);
        }
    }

    void pulse_rclk_rising() { latch_reg = shift_reg; }

    // Effective physical coil gate output on digit d (0=H10..3=M1), channel bit (0=QA..7=QH)
    bool coil_on(uint8_t digit, uint8_t bit) const {
        if (!oe_low) return false;  // /OE HIGH -> Hi-Z -> 100k pull-downs hold AO3400A OFF
        const uint8_t byte = static_cast<uint8_t>((latch_reg >> (digit * 8u)) & 0xFFu);
        return ((byte >> bit) & 1u) != 0u;
    }
};

// Simulate 2 full 20 kHz periods of I2S 16-bit stereo MSB-aligned streaming into 4x 74HC595Ds
// and return the latched 32-bit state for each of the 20 slots in period 2 (steady-state).
PwmFrameRing simulate_i2s_dma_hardware(const I2sDmaRing& dma, bool oe_low) {
    Virtual74HC595Chain hw_chain{};
    hw_chain.oe_low = oe_low;
    PwmFrameRing captured{};

    // Run 2 periods: period 0 primes the pipeline (previous R), period 1 captures steady-state latches
    for (int period = 0; period < 2; ++period) {
        for (uint8_t f = 0; f < hw::PWM_SLOTS; ++f) {
            const uint16_t left_word  = dma[static_cast<std::size_t>(2u * f + 0u)];
            const uint16_t right_word = dma[static_cast<std::size_t>(2u * f + 1u)];
            // WS LOW: transmit L (16 BCLKs)
            hw_chain.clock_u16_msb_first(left_word);
            // WS RISES (0 -> 1): clocks RCLK on all 4x 74HC595Ds simultaneously!
            hw_chain.pulse_rclk_rising();
            if (period == 1) {
                captured[f] = hw_chain.oe_low ? hw_chain.latch_reg : 0u;
            }
            // WS HIGH: transmit R (16 BCLKs) — preloads upper 16 bits for next slot
            hw_chain.clock_u16_msb_first(right_word);
        }
    }
    return captured;
}

}  // namespace

TEST_CASE(seven_segment_font_and_time_formatting) {
    EXPECT_EQ(digit_to_segment_mask(0), static_cast<uint8_t>(seg::A | seg::B | seg::C | seg::D | seg::E | seg::F));
    EXPECT_EQ(digit_to_segment_mask(1), static_cast<uint8_t>(seg::B | seg::C));
    EXPECT_EQ(digit_to_segment_mask(8), seg::ALL_SEGS);
    EXPECT_EQ(digit_to_segment_mask(DIGIT_BLANK), 0u);
    EXPECT_EQ(digit_to_segment_mask(99), 0u);

    // 12-hour formatting edge cases
    auto d_mid = format_display_digits(0, 0, false);
    EXPECT_EQ(d_mid.value[0], 1u); EXPECT_EQ(d_mid.value[1], 2u);
    EXPECT_EQ(d_mid.value[2], 0u); EXPECT_EQ(d_mid.value[3], 0u);

    auto d_1pm = format_display_digits(13, 5, false);
    EXPECT_EQ(d_1pm.value[0], DIGIT_BLANK); EXPECT_EQ(d_1pm.value[1], 1u);
    EXPECT_EQ(d_1pm.value[2], 0u);          EXPECT_EQ(d_1pm.value[3], 5u);

    auto d_1159 = format_display_digits(23, 59, false);
    EXPECT_EQ(d_1159.value[0], 1u); EXPECT_EQ(d_1159.value[1], 1u);
    EXPECT_EQ(d_1159.value[2], 5u); EXPECT_EQ(d_1159.value[3], 9u);

    // 24-hour formatting
    auto d_24 = format_display_digits(0, 45, true);
    EXPECT_EQ(d_24.value[0], 0u); EXPECT_EQ(d_24.value[1], 0u);
    EXPECT_EQ(d_24.value[2], 4u); EXPECT_EQ(d_24.value[3], 5u);
}

TEST_CASE(cycle_accurate_32_channel_daisy_chain_mapping) {
    // Test EVERY SINGLE ONE of the 32 channels individually through the virtual I2S + 4x 74HC595D chain!
    for (uint8_t target_ch = 0; target_ch < hw::TOTAL_CHANNELS; ++target_ch) {
        DutyArray duties{};
        duties[target_ch] = 100u;  // 100% DC on exactly one physical channel

        const auto frames   = compose_staggered_pwm(duties, 100u, true);
        const auto dma_ring = pack_i2s_dma_ring(frames);
        const auto latched  = simulate_i2s_dma_hardware(dma_ring, true);

        const uint8_t exp_dig = static_cast<uint8_t>(target_ch / hw::CHANNELS_PER_DIGIT);
        const uint8_t exp_bit = static_cast<uint8_t>(target_ch % hw::CHANNELS_PER_DIGIT);

        for (uint8_t f = 0; f < hw::PWM_SLOTS; ++f) {
            EXPECT_EQ(latched[f], frames[f]);
            for (uint8_t d = 0; d < hw::NUM_DIGITS; ++d) {
                const uint8_t mask = unpack_digit_mask(latched[f], static_cast<DigitId>(d));
                const uint8_t want = (d == exp_dig) ? static_cast<uint8_t>(1u << exp_bit) : uint8_t{0u};
                EXPECT_EQ(mask, want);
            }
        }
    }
}

TEST_CASE(staggered_20khz_phase_offset_and_duty_accuracy) {
    // At 25% duty (5 slots), 4 digits staggered by 5 slots (12.5 us) MUST have ZERO overlap!
    DutyArray d25{};
    d25[0]  = 25u;  // H10 CH0 -> slots 0..4
    d25[8]  = 25u;  // H1  CH0 -> slots 5..9
    d25[16] = 25u;  // M10 CH0 -> slots 10..14
    d25[24] = 25u;  // M1  CH0 -> slots 15..19

    const auto frames = compose_staggered_pwm(d25, 100u, true);
    const auto dma    = pack_i2s_dma_ring(frames);
    const auto hw_out = simulate_i2s_dma_hardware(dma, true);

    std::array<uint8_t, 4> on_counts{};
    for (uint8_t slot = 0; slot < hw::PWM_SLOTS; ++slot) {
        int active_digits_now = 0;
        for (uint8_t dig = 0; dig < hw::NUM_DIGITS; ++dig) {
            const bool on = (unpack_digit_mask(hw_out[slot], static_cast<DigitId>(dig)) & 1u) != 0u;
            if (on) {
                ++active_digits_now;
                ++on_counts[dig];
            }
        }
        // Strictly 1 digit ON at any instant at 25% duty!
        EXPECT_EQ(active_digits_now, 1);
    }
    for (uint8_t dig = 0; dig < hw::NUM_DIGITS; ++dig) {
        EXPECT_EQ(on_counts[dig], 5u);  // Exactly 5/20 = 25%
    }

    // Verify 30% duty (6/20 slots) wraps cleanly for M1 (slots 15..19 + slot 0)
    DutyArray d30{};
    d30[24] = 30u;  // M1 CH0
    const auto f30 = compose_staggered_pwm(d30, 100u, true);
    int m1_count = 0;
    for (uint8_t slot = 0; slot < hw::PWM_SLOTS; ++slot) {
        const bool on = (unpack_digit_mask(f30[slot], DigitId::MinOnes) & 1u) != 0u;
        const bool exp = (slot >= 15u || slot == 0u);
        EXPECT_EQ(on, exp);
        if (on) ++m1_count;
    }
    EXPECT_EQ(m1_count, 6);
}

TEST_CASE(oe_inhibit_and_max_duty_cap) {
    DutyArray all100{};
    all100.fill(100u);

    // When oe_allowed == false, every frame must be 0x00000000
    const auto f_off = compose_staggered_pwm(all100, 100u, false);
    for (uint8_t s = 0; s < hw::PWM_SLOTS; ++s) {
        EXPECT_EQ(f_off[s], 0u);
    }

    // When max_duty_pct == 50, 100% requests clamp to 10/20 slots (50%)
    const auto f_cap = compose_staggered_pwm(all100, 50u, true);
    int ch0_on = 0;
    for (uint8_t s = 0; s < hw::PWM_SLOTS; ++s) {
        if ((unpack_digit_mask(f_cap[s], DigitId::HourTens) & 1u) != 0u) ++ch0_on;
    }
    EXPECT_EQ(ch0_on, 10);
}

TEST_CASE(power_and_current_estimates_match_hardware_budget) {
    // 1. Typical display: 15 segment coils @ 30% hold -> ~0.18 W/coil = 2.70 W coils, ~0.375 A on +12V
    DutyArray typ{};
    for (uint8_t i = 0; i < 15; ++i) {
        // Place on segment channels (skip bit 7 lift)
        const uint8_t d = static_cast<uint8_t>(i / 7);
        const uint8_t b = static_cast<uint8_t>(i % 7);
        typ[static_cast<std::size_t>(d * 8 + b)] = 30u;
    }
    EXPECT_NEAR(estimate_coil_power_w(typ, 12.0f), 2.70f, 0.05f);
    EXPECT_NEAR(estimate_rail_current_a(typ, 12.0f), 0.375f, 0.02f);

    // 2. All 27 active hybrid coils (23x 72 Ohm + 4x 66 Ohm) @ 100% continuous -> ~4.71 A (< 8 A PJ-063BH!)
    DutyArray hybrid27{};
    // H10: B, C, Lift
    hybrid27[1] = 100u; hybrid27[2] = 100u; hybrid27[7] = 100u;
    // H1, M10, M1: all 7 segs + lift
    for (uint8_t d = 1; d < 4; ++d) {
        for (uint8_t b = 0; b < 8; ++b) hybrid27[static_cast<std::size_t>(d * 8 + b)] = 100u;
    }
    const float i27 = estimate_rail_current_a(hybrid27, 12.0f);
    EXPECT_NEAR(i27, 4.71f, 0.05f);
    EXPECT_TRUE(i27 < hw::RAIL_MAX_CURRENT_A);

    // 3. All 32 channels @ 100% continuous (28x 72 Ohm + 4x 66 Ohm) -> ~5.54 A (< 8 A PJ-063BH!)
    DutyArray all32{};
    all32.fill(100u);
    const float i32 = estimate_rail_current_a(all32, 12.0f);
    EXPECT_NEAR(i32, 5.54f, 0.05f);
    EXPECT_TRUE(i32 < hw::RAIL_MAX_CURRENT_A);
}

int main() {
    return ftest::run_all("PWM Composer, 4x 74HC595D Hardware Sim & Power Budget");
}

#include "clock_core/pwm_composer.hpp"

namespace ferro {

namespace {
// Standard 7-segment bitmasks (bit0=A .. bit6=G)
constexpr std::array<uint8_t, 10> kDigitMasks = {
    static_cast<uint8_t>(seg::A | seg::B | seg::C | seg::D | seg::E | seg::F),           // 0
    static_cast<uint8_t>(seg::B | seg::C),                                               // 1
    static_cast<uint8_t>(seg::A | seg::B | seg::G | seg::E | seg::D),                    // 2
    static_cast<uint8_t>(seg::A | seg::B | seg::G | seg::C | seg::D),                    // 3
    static_cast<uint8_t>(seg::F | seg::G | seg::B | seg::C),                             // 4
    static_cast<uint8_t>(seg::A | seg::F | seg::G | seg::C | seg::D),                    // 5
    static_cast<uint8_t>(seg::A | seg::F | seg::E | seg::D | seg::C | seg::G),           // 6
    static_cast<uint8_t>(seg::A | seg::B | seg::C),                                      // 7
    static_cast<uint8_t>(seg::A | seg::B | seg::C | seg::D | seg::E | seg::F | seg::G),  // 8
    static_cast<uint8_t>(seg::A | seg::B | seg::C | seg::D | seg::F | seg::G),           // 9
};
}  // namespace

uint8_t digit_to_segment_mask(uint8_t digit) noexcept {
    if (digit <= 9u) {
        return kDigitMasks[digit];
    }
    return 0u;
}

DisplayDigits format_display_digits(uint8_t hour_24, uint8_t minute, bool use_24h) noexcept {
    if (hour_24 > 23u) hour_24 %= 24u;
    if (minute > 59u)  minute  %= 60u;

    DisplayDigits out{};
    if (use_24h) {
        out.value[0] = static_cast<uint8_t>(hour_24 / 10u);
        out.value[1] = static_cast<uint8_t>(hour_24 % 10u);
    } else {
        uint8_t h12 = static_cast<uint8_t>(hour_24 % 12u);
        if (h12 == 0u) h12 = 12u;
        out.value[0] = (h12 >= 10u) ? static_cast<uint8_t>(h12 / 10u) : DIGIT_BLANK;
        out.value[1] = static_cast<uint8_t>(h12 % 10u);
    }
    out.value[2] = static_cast<uint8_t>(minute / 10u);
    out.value[3] = static_cast<uint8_t>(minute % 10u);
    return out;
}

uint32_t pack_shift_word(uint8_t h10_mask, uint8_t h1_mask, uint8_t m10_mask, uint8_t m1_mask) noexcept {
    // Daisy chain: ESP32 -> H10 -> H1 -> M10 -> M1.
    // Shifted MSB-first: M1 goes first [31:24], M10 [23:16], H1 [15:8], H10 last [7:0].
    return (static_cast<uint32_t>(m1_mask)  << 24u) |
           (static_cast<uint32_t>(m10_mask) << 16u) |
           (static_cast<uint32_t>(h1_mask)  <<  8u) |
           (static_cast<uint32_t>(h10_mask) <<  0u);
}

uint8_t unpack_digit_mask(uint32_t shift_word, DigitId digit) noexcept {
    switch (digit) {
        case DigitId::HourTens: return static_cast<uint8_t>((shift_word >>  0u) & 0xFFu);
        case DigitId::HourOnes: return static_cast<uint8_t>((shift_word >>  8u) & 0xFFu);
        case DigitId::MinTens:  return static_cast<uint8_t>((shift_word >> 16u) & 0xFFu);
        case DigitId::MinOnes:  return static_cast<uint8_t>((shift_word >> 24u) & 0xFFu);
    }
    return 0u;
}

PwmFrameRing compose_staggered_pwm(const DutyArray& duties, uint8_t max_duty_pct, bool oe_allowed) noexcept {
    PwmFrameRing frames{};
    if (!oe_allowed) {
        return frames;  // Fail-safe all-zero frames when /OE is inhibited
    }

    if (max_duty_pct > 100u) max_duty_pct = 100u;

    // Precompute quantized slot counts [0..20] for each of the 32 channels
    std::array<uint8_t, hw::TOTAL_CHANNELS> on_slots{};
    for (uint8_t ch = 0; ch < hw::TOTAL_CHANNELS; ++ch) {
        uint8_t d = ClockConfig::quantize_duty(duties[ch], max_duty_pct);
        on_slots[ch] = static_cast<uint8_t>(d / hw::PWM_DUTY_STEP_PCT);
    }

    // Build all 20 slots with 5-slot (12.5 us) phase stagger between digits
    for (uint8_t slot = 0; slot < hw::PWM_SLOTS; ++slot) {
        std::array<uint8_t, hw::NUM_DIGITS> digit_bytes{};
        for (uint8_t dig = 0; dig < hw::NUM_DIGITS; ++dig) {
            const uint8_t phase_offset = static_cast<uint8_t>((dig * hw::DIGIT_STAGGER_SLOTS) % hw::PWM_SLOTS);
            const uint8_t local_slot   = static_cast<uint8_t>((slot + hw::PWM_SLOTS - phase_offset) % hw::PWM_SLOTS);
            uint8_t mask = 0u;
            for (uint8_t bit = 0; bit < hw::CHANNELS_PER_DIGIT; ++bit) {
                const uint8_t ch = static_cast<uint8_t>(dig * hw::CHANNELS_PER_DIGIT + bit);
                if (local_slot < on_slots[ch]) {
                    mask = static_cast<uint8_t>(mask | static_cast<uint8_t>(1u << bit));
                }
            }
            digit_bytes[dig] = mask;
        }
        frames[slot] = pack_shift_word(digit_bytes[0], digit_bytes[1], digit_bytes[2], digit_bytes[3]);
    }
    return frames;
}

I2sDmaRing pack_i2s_dma_ring(const PwmFrameRing& frames) noexcept {
    // In I2S 16-bit stereo MSB-aligned mode (WS LOW during L, WS RISES between L and R, HIGH during R):
    // At the rising edge of WS (which clocks 74HC595D RCLK) inside slot f, the 32 bits residing in the
    // cascaded shift registers are: [previous R (16 bits, upper half) | current L (16 bits, lower half)].
    // Therefore:
    //   slot f, L (index 2*f + 0) = lower 16 bits of frames[f]            (H1 | H10)
    //   slot f, R (index 2*f + 1) = upper 16 bits of frames[(f + 1) % 20] (M1 | M10 for next latch)
    I2sDmaRing dma{};
    for (uint8_t f = 0; f < hw::PWM_SLOTS; ++f) {
        const uint8_t next_f = static_cast<uint8_t>((f + 1u) % hw::PWM_SLOTS);
        dma[static_cast<std::size_t>(2u * f + 0u)] = static_cast<uint16_t>(frames[f] & 0xFFFFu);
        dma[static_cast<std::size_t>(2u * f + 1u)] = static_cast<uint16_t>((frames[next_f] >> 16u) & 0xFFFFu);
    }
    return dma;
}

float estimate_coil_power_w(const DutyArray& duties, float rail_v) noexcept {
    if (rail_v <= 0.0f) return 0.0f;
    float total_w = 0.0f;
    for (uint8_t ch = 0; ch < hw::TOTAL_CHANNELS; ++ch) {
        const uint8_t bit = static_cast<uint8_t>(ch % hw::CHANNELS_PER_DIGIT);
        const float r_ohm = (bit == 7u) ? hw::LIFT_COIL_NOM_OHM : hw::SEG_COIL_NOM_OHM;
        const float d     = static_cast<float>(duties[ch] > 100u ? 100u : duties[ch]) * 0.01f;
        // 20 kHz inductive CCM: P_coil = D^2 * V^2 / R
        total_w += (d * d) * (rail_v * rail_v) / r_ohm;
    }
    return total_w;
}

float estimate_rail_current_a(const DutyArray& duties, float rail_v) noexcept {
    if (rail_v <= 0.1f) return 0.0f;
    const float coil_w = estimate_coil_power_w(duties, rail_v);
    return (coil_w / rail_v) + hw::LOGIC_RAIL_CURRENT_A;
}

}  // namespace ferro

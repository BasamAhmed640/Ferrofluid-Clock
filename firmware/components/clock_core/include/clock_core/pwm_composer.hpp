#pragma once
/**
 * @file pwm_composer.hpp
 * @brief 7-segment font masks, 20 kHz staggered PWM frame composition, and zero-skew I2S DMA packing.
 *
 * Hardware Daisy-Chain Order (verified against Ferrofluid_CLOCK.zen & coil_driver_bank.zen):
 *   ESP32 GPIO19 (SR_DATA) -> H10 (Digit 0) -> H1 (Digit 1) -> M10 (Digit 2) -> M1 (Digit 3)
 *
 * When shifting 32 bits MSB-first into H10.SER:
 *   - Bits [31:24] (shifted FIRST) land in M1  (Digit 3, Minute Ones)
 *   - Bits [23:16]                 land in M10 (Digit 2, Minute Tens)
 *   - Bits [15:8]                  land in H1  (Digit 1, Hour Ones)
 *   - Bits [7:0]   (shifted LAST)  land in H10 (Digit 0, Hour Tens)
 * Within each byte: bit 7 = QH (Lift/Park), bit 6 = QG (Seg G) .. bit 0 = QA (Seg A).
 */

#include <array>
#include <cstdint>
#include "clock_core/types.hpp"

namespace ferro {

// Lookup 7-segment bitmask (seg::A..seg::G) for 0..9, or 0 for DIGIT_BLANK / invalid.
uint8_t digit_to_segment_mask(uint8_t digit) noexcept;

// Convert local 24h hour (0..23) + minute (0..59) into 4 DisplayDigits (12h or 24h mode).
DisplayDigits format_display_digits(uint8_t hour_24, uint8_t minute, bool use_24h) noexcept;

// Pack 4 per-digit 8-bit masks (digit 0=H10 .. digit 3=M1) into a 32-bit MSB-first shift word.
// Bit 31 is shifted out first -> lands at M1.QH; bit 0 is shifted out last -> lands at H10.QA.
uint32_t pack_shift_word(uint8_t h10_mask, uint8_t h1_mask, uint8_t m10_mask, uint8_t m1_mask) noexcept;

// Inverse helper (used by telemetry & verification tests)
uint8_t unpack_digit_mask(uint32_t shift_word, DigitId digit) noexcept;

// 20-slot PWM frame ring (20 x 32-bit shift words = 1 full 50 us / 20 kHz period)
using PwmFrameRing = std::array<uint32_t, hw::PWM_SLOTS>;

// I2S 16-bit stereo MSB-aligned DMA buffer:
// 20 slots x 2 x 16-bit half-words = 40 x uint16_t = 80 bytes per 20 kHz period.
// Accounts for WS (RCLK) rising edge occurring between L (first 16 bits) and R (second 16 bits)
// so all 32 bits of frame[f] latch simultaneously with zero half-frame skew!
using I2sDmaRing = std::array<uint16_t, hw::PWM_SLOTS * 2>;

// Compose 20 staggered PWM frames with 12.5 us (5-slot) phase offset per digit.
// If oe_allowed == false, outputs all zeros (fail-safe OFF).
PwmFrameRing compose_staggered_pwm(const DutyArray& duties, uint8_t max_duty_pct, bool oe_allowed = true) noexcept;

// Pack a 20-slot logical shift-word ring into zero-skew I2S 16-bit stereo MSB-aligned DMA words.
// Sequence transmitted per slot f: L = lower 16 bits of frame[f], [WS RISING EDGE -> RCLK LATCHES frame[f]!],
// R = upper 16 bits of frame[(f + 1) % 20] (pre-loading the next frame's upper half).
I2sDmaRing pack_i2s_dma_ring(const PwmFrameRing& frames) noexcept;

// Electrical load estimates using inductive 20 kHz CCM physics (I_supply ~ D^2 * V/R).
float estimate_rail_current_a(const DutyArray& duties, float rail_v = hw::RAIL_NOMINAL_V) noexcept;
float estimate_coil_power_w(const DutyArray& duties, float rail_v = hw::RAIL_NOMINAL_V) noexcept;

}  // namespace ferro

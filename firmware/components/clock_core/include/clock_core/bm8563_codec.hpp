#pragma once
/**
 * @file bm8563_codec.hpp
 * @brief Pure BM8563ESA / PCF8563 I2C register & BCD codec + calendar & sweep scheduling helpers.
 *
 * Register map (BM8563ESA datasheet, I2C addr 0x51):
 *   0x00 Control_status_1  (bit5 = STOP)
 *   0x01 Control_status_2  (bit4 = TI_TP, bit3 = AF, bit2 = TF, bit1 = AIE, bit0 = TIE)
 *   0x02 VL_seconds        (bit7 = VL voltage-low integrity flag, bits 6..0 = BCD sec 00..59)
 *   0x03 Minutes           (bits 6..0 = BCD min 00..59)
 *   0x04 Hours             (bits 5..0 = BCD hr 00..23)
 *   0x05 Days              (bits 5..0 = BCD day 01..31)
 *   0x06 Weekdays          (bits 2..0 = 0..6)
 *   0x07 Century_months    (bit7 = C century, bits 4..0 = BCD month 01..12)
 *   0x08 Years             (bits 7..0 = BCD year 00..99 -> 2000..2099)
 *   0x0D CLKOUT_control    (bit7 = FE; 0 = CLKOUT disabled since CLKO is NC on Sheet 4)
 *   0x0E Timer_control     (bit7 = TE, bits 1..0 = TD: 10 = 1 Hz, 11 = 1/60 Hz)
 *   0x0F Timer             (countdown value)
 */

#include <array>
#include <cstdint>
#include "clock_core/types.hpp"

namespace ferro {

namespace bm8563 {
inline constexpr uint8_t REG_CTRL1      = 0x00;
inline constexpr uint8_t REG_CTRL2      = 0x01;
inline constexpr uint8_t REG_VL_SECONDS = 0x02;
inline constexpr uint8_t REG_CLKOUT     = 0x0D;
inline constexpr uint8_t REG_TIMER_CTRL = 0x0E;
inline constexpr uint8_t REG_TIMER_VAL  = 0x0F;

inline constexpr uint8_t CTRL2_TIE      = 1u << 0;  // Timer interrupt enable -> pulls ~{INT} LOW
inline constexpr uint8_t CTRL2_TF       = 1u << 2;  // Timer flag (write 0 to clear)
inline constexpr uint8_t VL_BIT         = 1u << 7;  // 1 = clock integrity NOT guaranteed (dead battery)
inline constexpr uint8_t TIMER_EN_1HZ   = 0x82;     // TE=1, TD=10 (1 Hz clock)
inline constexpr uint8_t TIMER_EN_1_60  = 0x83;     // TE=1, TD=11 (1/60 Hz = 1 minute tick!)
}  // namespace bm8563

uint8_t bin_to_bcd(uint8_t val) noexcept;
uint8_t bcd_to_bin(uint8_t bcd) noexcept;
bool    is_leap_year(uint16_t year) noexcept;
uint8_t days_in_month(uint16_t year, uint8_t month) noexcept;
bool    is_valid_calendar(const ClockTime& t) noexcept;

// Decode 7 raw bytes read starting at REG_VL_SECONDS (0x02..0x08)
ClockTime bm8563_decode_time(const std::array<uint8_t, 7>& regs) noexcept;

// Encode ClockTime (year 2000..2099) into 7 bytes for REG_VL_SECONDS..REG_YEARS (clears VL bit)
bool bm8563_encode_time(const ClockTime& t, std::array<uint8_t, 7>& out_regs) noexcept;

// Thread-safe, zero-TZ-mutation UTC calendar -> Unix epoch seconds (valid 2000..2099)
int64_t utc_to_unix_epoch(const ClockTime& utc) noexcept;

// Check whether nightly pool rebalance sweep should fire on this local minute (once per day)
bool should_trigger_nightly_sweep(const ClockConfig& cfg,
                                  uint8_t local_hour,
                                  uint8_t local_minute,
                                  uint16_t local_day_of_year,
                                  uint16_t& last_sweep_day) noexcept;

}  // namespace ferro

#include "clock_core/bm8563_codec.hpp"

namespace ferro {

uint8_t bin_to_bcd(uint8_t val) noexcept {
    if (val > 99u) val = 99u;
    return static_cast<uint8_t>(((val / 10u) << 4u) | (val % 10u));
}

uint8_t bcd_to_bin(uint8_t bcd) noexcept {
    const uint8_t hi = static_cast<uint8_t>((bcd >> 4u) & 0x0Fu);
    const uint8_t lo = static_cast<uint8_t>(bcd & 0x0Fu);
    return static_cast<uint8_t>(hi * 10u + lo);
}

bool is_leap_year(uint16_t year) noexcept {
    return ((year % 4u == 0u) && (year % 100u != 0u)) || (year % 400u == 0u);
}

uint8_t days_in_month(uint16_t year, uint8_t month) noexcept {
    static constexpr std::array<uint8_t, 12> kDays = {
        31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31
    };
    if (month < 1u || month > 12u) return 0u;
    if (month == 2u && is_leap_year(year)) return 29u;
    return kDays[month - 1u];
}

bool is_valid_calendar(const ClockTime& t) noexcept {
    if (t.year < 2000u || t.year > 2099u) return false;
    if (t.month < 1u || t.month > 12u) return false;
    const uint8_t dim = days_in_month(t.year, t.month);
    if (t.day < 1u || t.day > dim) return false;
    if (t.hour > 23u || t.minute > 59u || t.second > 59u) return false;
    return true;
}

ClockTime bm8563_decode_time(const std::array<uint8_t, 7>& regs) noexcept {
    ClockTime t{};
    const bool vl_set = (regs[0] & bm8563::VL_BIT) != 0u;
    t.second = bcd_to_bin(static_cast<uint8_t>(regs[0] & 0x7Fu));
    t.minute = bcd_to_bin(static_cast<uint8_t>(regs[1] & 0x7Fu));
    t.hour   = bcd_to_bin(static_cast<uint8_t>(regs[2] & 0x3Fu));
    t.day    = bcd_to_bin(static_cast<uint8_t>(regs[3] & 0x3Fu));
    // regs[4] = weekday (0..6)
    t.month  = bcd_to_bin(static_cast<uint8_t>(regs[5] & 0x1Fu));
    t.year   = static_cast<uint16_t>(2000u + bcd_to_bin(regs[6]));
    t.valid  = (!vl_set) && is_valid_calendar(t);
    return t;
}

bool bm8563_encode_time(const ClockTime& t, std::array<uint8_t, 7>& out_regs) noexcept {
    if (!is_valid_calendar(t)) {
        return false;
    }
    // Sakamoto's algorithm for weekday (0 = Sunday .. 6 = Saturday)
    static constexpr std::array<uint8_t, 12> kOff = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    uint16_t y = t.year;
    if (t.month < 3u) --y;
    const uint8_t wday = static_cast<uint8_t>((y + y / 4u - y / 100u + y / 400u + kOff[t.month - 1u] + t.day) % 7u);

    out_regs[0] = static_cast<uint8_t>(bin_to_bcd(t.second) & 0x7Fu);  // Clear VL bit = clock valid
    out_regs[1] = bin_to_bcd(t.minute);
    out_regs[2] = bin_to_bcd(t.hour);
    out_regs[3] = bin_to_bcd(t.day);
    out_regs[4] = wday;
    out_regs[5] = bin_to_bcd(t.month);  // Century bit = 0 for 2000..2099
    out_regs[6] = bin_to_bcd(static_cast<uint8_t>(t.year - 2000u));
    return true;
}

int64_t utc_to_unix_epoch(const ClockTime& utc) noexcept {
    if (!is_valid_calendar(utc)) return -1;
    // Howard Hinnant civil-from-days formula (exact, zero global TZ mutation)
    int64_t y = static_cast<int64_t>(utc.year) - (utc.month <= 2u ? 1 : 0);
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const uint64_t yoe = static_cast<uint64_t>(y - era * 400);                               // [0, 399]
    const uint64_t doy = (153u * static_cast<uint64_t>(utc.month + (utc.month > 2u ? -3 : 9)) + 2u) / 5u
                         + static_cast<uint64_t>(utc.day) - 1u;                              // [0, 365]
    const uint64_t doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;                           // [0, 146096]
    const int64_t days = era * 146097 + static_cast<int64_t>(doe) - 719468;                  // days since 1970-01-01
    return days * 86400LL +
           static_cast<int64_t>(utc.hour)   * 3600LL +
           static_cast<int64_t>(utc.minute) * 60LL +
           static_cast<int64_t>(utc.second);
}

bool should_trigger_nightly_sweep(const ClockConfig& cfg,
                                  uint8_t local_hour,
                                  uint8_t local_minute,
                                  uint16_t local_day_of_year,
                                  uint16_t& last_sweep_day) noexcept {
    if (!cfg.nightly_sweep_en) return false;
    if (local_hour == cfg.nightly_sweep_hour && local_minute == 0u && local_day_of_year != last_sweep_day) {
        last_sweep_day = local_day_of_year;
        return true;
    }
    return false;
}

}  // namespace ferro

#include "clock_core/uart_protocol.hpp"
#include "clock_core/pwm_composer.hpp"

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace ferro {

namespace {
bool eq_nocase(const char* a, const char* b) noexcept {
    while (*a && *b) {
        if (std::toupper(static_cast<unsigned char>(*a)) !=
            std::toupper(static_cast<unsigned char>(*b))) {
            return false;
        }
        ++a;
        ++b;
    }
    return *a == '\0' && *b == '\0';
}

bool parse_u32_strict(const char* s, uint32_t& out) noexcept {
    if (!s || *s == '\0') return false;
    uint32_t v = 0;
    while (*s) {
        if (*s < '0' || *s > '9') return false;
        if (v > 429496728u) return false;
        v = v * 10u + static_cast<uint32_t>(*s - '0');
        ++s;
    }
    out = v;
    return true;
}

// Split up to 4 whitespace-separated tokens into fixed stack buffers; sets overflow if truncated.
int tokenize(const char* line, char tok[4][32], bool& overflow) noexcept {
    overflow = false;
    if (!line) return 0;
    int count = 0;
    const char* p = line;
    while (*p && count < 4) {
        while (*p && std::isspace(static_cast<unsigned char>(*p))) ++p;
        if (!*p) break;
        std::size_t len = 0;
        while (*p && !std::isspace(static_cast<unsigned char>(*p))) {
            if (len < 31u) {
                tok[count][len++] = *p;
            } else {
                overflow = true;
            }
            ++p;
        }
        tok[count][len] = '\0';
        ++count;
    }
    return count;
}
}  // namespace

CliResult parse_cli_line(const char* line, const ClockConfig& current_cfg) noexcept {
    CliResult r{};
    char tok[4][32] = {};
    bool overflow = false;
    const int n = tokenize(line, tok, overflow);
    if (n == 0) {
        r.action = CliAction::None;
        return r;
    }
    if (overflow) {
        r.action  = CliAction::InvalidSyntax;
        r.message = "Token too long";
        return r;
    }

    if (eq_nocase(tok[0], "HELP") || eq_nocase(tok[0], "?")) {
        if (n != 1) {
            r.action  = CliAction::InvalidSyntax;
            r.message = "Usage: HELP";
            return r;
        }
        r.action  = CliAction::PrintHelp;
        r.message = "Commands: STATUS | TEST <ch> <duty> | ALL <duty> | HOLD <duty> | MAXDUTY <duty> | SET <HH:MM> | SWEEP | RESUME | ESTOP | CLEAR";
        return r;
    }

    if (eq_nocase(tok[0], "STATUS")) {
        if (n != 1) {
            r.action  = CliAction::InvalidSyntax;
            r.message = "Usage: STATUS";
            return r;
        }
        r.action = CliAction::PrintStatus;
        return r;
    }

    if (eq_nocase(tok[0], "SWEEP")) {
        if (n != 1) {
            r.action  = CliAction::InvalidSyntax;
            r.message = "Usage: SWEEP";
            return r;
        }
        r.action       = CliAction::PushIpc;
        r.ipc_cmd.type = IpcCmdType::TriggerPoolSweep;
        r.message      = "Pool rebalance sweep triggered";
        return r;
    }

    if (eq_nocase(tok[0], "RESUME")) {
        if (n != 1) {
            r.action  = CliAction::InvalidSyntax;
            r.message = "Usage: RESUME";
            return r;
        }
        r.action       = CliAction::PushIpc;
        r.ipc_cmd.type = IpcCmdType::ResumeNormalClock;
        r.message      = "Resumed normal clock mode";
        return r;
    }

    if (eq_nocase(tok[0], "OFF") || eq_nocase(tok[0], "ESTOP")) {
        if (n != 1) {
            r.action  = CliAction::InvalidSyntax;
            r.message = "Usage: ESTOP";
            return r;
        }
        r.action    = CliAction::SetEstop;
        r.estop_val = true;
        r.message   = "E-STOP latched (/OE HIGH)";
        return r;
    }

    if (eq_nocase(tok[0], "CLEAR")) {
        if (n != 1) {
            r.action  = CliAction::InvalidSyntax;
            r.message = "Usage: CLEAR";
            return r;
        }
        r.action  = CliAction::ClearFaults;
        r.message = "Clearing faults if rail healthy";
        return r;
    }

    if (eq_nocase(tok[0], "TEST")) {
        uint32_t ch = 0, duty = 0;
        if (n != 3 || !parse_u32_strict(tok[1], ch) || !parse_u32_strict(tok[2], duty) ||
            ch >= hw::TOTAL_CHANNELS || duty > 100u) {
            r.action  = CliAction::InvalidSyntax;
            r.message = "Usage: TEST <ch 0..31> <duty 0..100>";
            return r;
        }
        r.action       = CliAction::PushIpc;
        r.ipc_cmd.type = IpcCmdType::SetManualBench;
        r.ipc_cmd.manual_duties.fill(0u);
        r.ipc_cmd.manual_duties[ch] = ClockConfig::quantize_duty(static_cast<uint8_t>(duty), current_cfg.max_duty_pct);
        r.message = "Manual single-channel bench test active";
        return r;
    }

    if (eq_nocase(tok[0], "ALL")) {
        uint32_t duty = 0;
        if (n != 2 || !parse_u32_strict(tok[1], duty) || duty > 100u) {
            r.action  = CliAction::InvalidSyntax;
            r.message = "Usage: ALL <duty 0..100>";
            return r;
        }
        r.action       = CliAction::PushIpc;
        r.ipc_cmd.type = IpcCmdType::SetManualBench;
        const uint8_t q = ClockConfig::quantize_duty(static_cast<uint8_t>(duty), current_cfg.max_duty_pct);
        r.ipc_cmd.manual_duties.fill(q);
        r.message = "Manual all-32-channel duty active";
        return r;
    }

    if (eq_nocase(tok[0], "HOLD")) {
        uint32_t duty = 0;
        if (n != 2 || !parse_u32_strict(tok[1], duty) || duty > 100u) {
            r.action  = CliAction::InvalidSyntax;
            r.message = "Usage: HOLD <duty 0..100>";
            return r;
        }
        r.action   = CliAction::SetHoldDuty;
        r.param_u8 = ClockConfig::quantize_duty(static_cast<uint8_t>(duty), current_cfg.max_duty_pct);
        r.message  = "Updated hold duty";
        return r;
    }

    if (eq_nocase(tok[0], "MAXDUTY")) {
        uint32_t duty = 0;
        if (n != 2 || !parse_u32_strict(tok[1], duty) || duty > 100u) {
            r.action  = CliAction::InvalidSyntax;
            r.message = "Usage: MAXDUTY <duty 0..100>";
            return r;
        }
        r.action   = CliAction::SetMaxDuty;
        r.param_u8 = ClockConfig::quantize_duty(static_cast<uint8_t>(duty), 100u);
        r.message  = "Updated max duty cap";
        return r;
    }

    if (eq_nocase(tok[0], "SET")) {
        if (n != 2) {
            r.action  = CliAction::InvalidSyntax;
            r.message = "Usage: SET <HH:MM>";
            return r;
        }
        const char* colon = std::strchr(tok[1], ':');
        if (!colon) {
            r.action  = CliAction::InvalidSyntax;
            r.message = "Usage: SET <HH:MM>";
            return r;
        }
        char hbuf[8] = {}, mbuf[8] = {};
        const std::size_t hlen = static_cast<std::size_t>(colon - tok[1]);
        const std::size_t mlen = std::strlen(colon + 1);
        if (hlen == 0 || hlen > 2u || mlen != 2u) {
            r.action  = CliAction::InvalidSyntax;
            r.message = "Usage: SET <HH:MM>";
            return r;
        }
        std::memcpy(hbuf, tok[1], hlen);
        std::strncpy(mbuf, colon + 1, sizeof(mbuf) - 1u);
        uint32_t hh = 0, mm = 0;
        if (!parse_u32_strict(hbuf, hh) || !parse_u32_strict(mbuf, mm) || hh > 23u || mm > 59u) {
            r.action  = CliAction::InvalidSyntax;
            r.message = "Invalid HH:MM (00:00..23:59)";
            return r;
        }
        r.action         = CliAction::PushIpc;
        r.ipc_cmd.type   = IpcCmdType::SetTargetDigits;
        r.ipc_cmd.digits = format_display_digits(static_cast<uint8_t>(hh), static_cast<uint8_t>(mm), current_cfg.use_24h);
        r.message        = "Target digits updated";
        return r;
    }

    r.action  = CliAction::InvalidSyntax;
    r.message = "Unknown command (type HELP)";
    return r;
}

std::size_t format_status_json(char* out,
                               std::size_t cap,
                               const DriveTelemetry& drive,
                               const SafetyStatus& safety,
                               const ClockConfig& cfg,
                               const ClockTime& utc) noexcept {
    if (!out || cap == 0) return 0;
    const char* mode_str = (drive.mode == OperatingMode::NormalClock) ? "clock"
                         : (drive.mode == OperatingMode::PoolSweep)   ? "sweep"
                                                                      : "bench";
    auto dchar = [](uint8_t v) -> int { return (v <= 9u) ? static_cast<int>(v) : -1; };

    int written = std::snprintf(
        out, cap,
        "{\"mode\":\"%s\",\"oe_enabled\":%s,\"faults\":%u,\"rail_v\":%.2f,"
        "\"est_amps\":%.2f,\"est_watts\":%.1f,\"hold_pct\":%u,\"max_pct\":%u,"
        "\"overlap_ms\":%u,\"use_24h\":%s,\"busy\":%s,\"transitions\":%u,"
        "\"digits\":[%d,%d,%d,%d],\"utc\":\"%04u-%02u-%02uT%02u:%02u:%02uZ\",\"rtc_valid\":%s}",
        mode_str,
        safety.oe_enabled_low ? "true" : "false",
        static_cast<unsigned>(safety.faults),
        static_cast<double>(safety.rail_v),
        static_cast<double>(drive.est_rail_amps),
        static_cast<double>(drive.est_coil_watts),
        static_cast<unsigned>(cfg.hold_duty_pct),
        static_cast<unsigned>(cfg.max_duty_pct),
        static_cast<unsigned>(cfg.cascade_overlap_ms),
        cfg.use_24h ? "true" : "false",
        drive.transition_busy ? "true" : "false",
        static_cast<unsigned>(drive.transitions_count),
        dchar(drive.current_digits.value[0]),
        dchar(drive.current_digits.value[1]),
        dchar(drive.current_digits.value[2]),
        dchar(drive.current_digits.value[3]),
        static_cast<unsigned>(utc.year),
        static_cast<unsigned>(utc.month),
        static_cast<unsigned>(utc.day),
        static_cast<unsigned>(utc.hour),
        static_cast<unsigned>(utc.minute),
        static_cast<unsigned>(utc.second),
        utc.valid ? "true" : "false");

    if (written < 0) {
        out[0] = '\0';
        return 0;
    }
    const std::size_t len = static_cast<std::size_t>(written);
    return (len < cap) ? len : (cap - 1u);
}

}  // namespace ferro

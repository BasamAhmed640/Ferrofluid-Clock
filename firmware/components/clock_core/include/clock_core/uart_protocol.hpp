#pragma once
/**
 * @file uart_protocol.hpp
 * @brief Zero-heap command parser & JSON telemetry serializer shared by J7 UART CLI and Web API.
 */

#include <cstddef>
#include <cstdint>
#include "clock_core/types.hpp"
#include "clock_core/safety.hpp"

namespace ferro {

enum class CliAction : uint8_t {
    None = 0,
    PrintStatus,
    PrintHelp,
    PushIpc,
    SetEstop,
    ClearFaults,
    SetHoldDuty,
    SetMaxDuty,
    InvalidSyntax,
};

struct CliResult {
    CliAction  action    = CliAction::None;
    IpcCommand ipc_cmd{};
    uint8_t    param_u8  = 0;
    bool       estop_val = false;
    const char* message  = "";
};

// Parse a single line from UART0 (J7 / USB) into a validated CliResult.
// Supported commands (case-insensitive):
//   HELP
//   STATUS
//   TEST <ch 0..31> <duty 0..100>     (energizes single channel in ManualBench mode)
//   ALL <duty 0..100>                 (energizes all 32 channels @ duty in ManualBench mode)
//   HOLD <duty 0..100>                (updates global hold duty %)
//   MAXDUTY <duty 0..100>             (updates firmware max duty cap %)
//   SET <HH:MM>                       (displays HH:MM in NormalClock mode)
//   SWEEP                             (triggers 4-digit drain/lift pool rebalance sweep)
//   RESUME                            (returns from ManualBench to NormalClock)
//   OFF / ESTOP                       (latches emergency stop -> /OE HIGH)
//   CLEAR                             (attempts to clear latched faults if rail is healthy)
CliResult parse_cli_line(const char* line, const ClockConfig& current_cfg) noexcept;

// Format compact JSON telemetry snapshot into caller buffer (null-terminated, returns chars written).
std::size_t format_status_json(char* out,
                               std::size_t cap,
                               const DriveTelemetry& drive,
                               const SafetyStatus& safety,
                               const ClockConfig& cfg,
                               const ClockTime& utc) noexcept;

}  // namespace ferro

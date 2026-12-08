#pragma once
/**
 * @file hw_pins.hpp
 * @brief Frozen ESP-WROOM-32 DevKit V1 (30-pin) hardware pin map & electrical constants.
 *
 * Verified 1-to-1 against:
 *   - modules/mcu_rtc.zen         (Sheet 4: ESP32 + BM8563ESA + J7 UART 1x4)
 *   - modules/power_input.zen     (Sheet 2: PJ-063BH 8A + AOD403 + 100k/10k sense)
 *   - modules/coil_driver_bank.zen (Sheets 5-8: 4x 74HC595D -> 32x AO3400A + SS14)
 */

#include <cstdint>

namespace ferro::hw {

// ---------------------------------------------------------------------------
// 32-Channel Shift-Register Bus (4x Toshiba 74HC595D, 100% non-strapping pins)
// Daisy chain: ESP32 GPIO19 -> H10 (Digit 0) -> H1 (Digit 1) -> M10 (Digit 2) -> M1 (Digit 3)
// ---------------------------------------------------------------------------
inline constexpr int PIN_SR_DATA  = 19;  // SER   (I2S DOUT -> 33R R71 -> H10 Pin 14)
inline constexpr int PIN_SR_CLK   = 18;  // SRCLK (I2S BCLK -> 33R R70 -> all 4x Pin 11, 12.8 MHz)
inline constexpr int PIN_SR_LATCH = 17;  // RCLK  (I2S WS   -> 33R R72 -> all 4x Pin 12, 400 kHz rising edge)
inline constexpr int PIN_SR_OE_N  = 16;  // ~{OE} (Active LOW; external 10k pull-up to +3V3 for boot-safe OFF)

// ---------------------------------------------------------------------------
// Backup Real-Time Clock (BM8563ESA SOIC-8, I2C addr 0x51, CR2032 + BAT54C)
// ---------------------------------------------------------------------------
inline constexpr int PIN_I2C_SDA   = 21;  // 4.7k pull-up to +3V3
inline constexpr int PIN_I2C_SCL   = 22;  // 4.7k pull-up to +3V3
inline constexpr int PIN_RTC_INT_N = 23;  // Open-drain active LOW minute-tick IRQ (10k pull-up)
inline constexpr uint8_t BM8563_I2C_ADDR = 0x51;
inline constexpr uint32_t I2C_FREQ_HZ    = 100000;

// ---------------------------------------------------------------------------
// +12 V Coil Rail Sense (ADC1_CH6 — safe while Wi-Fi is active!)
// Divider (modules/power_input.zen): R5 = 100 kOhm 1% (top), R6 = 10 kOhm 1% (bottom), C10 = 100 nF
// Ratio = 10k / (100k + 10k) = 1/11 -> 12.0 V reads 1.091 V; 24.4 V TVS clamp reads 2.218 V
// ---------------------------------------------------------------------------
inline constexpr int PIN_V12_SENSE      = 34;  // Input-only ADC1_CHANNEL_6
inline constexpr float SENSE_R_TOP_OHM  = 100000.0f;
inline constexpr float SENSE_R_BOT_OHM  = 10000.0f;
inline constexpr float SENSE_DIV_GAIN   = (SENSE_R_TOP_OHM + SENSE_R_BOT_OHM) / SENSE_R_BOT_OHM;  // 11.0f

// ---------------------------------------------------------------------------
// Reserved / Do-Not-Use Pins (documented for audit clarity)
//   - GPIO26: Reserved optional high-side coil-rail kill switch (NC on Rev 1.0)
//   - GPIO0, 2, 5, 12, 15: ESP32 strapping pins (intentionally NC)
//   - GPIO6-11: Internal SPI flash (NEVER use)
//   - GPIO1 (TX0), GPIO3 (RX0): UART0 console / J_PROG keyed 1x4 telemetry header (CAX 2510-4A)
// ---------------------------------------------------------------------------
inline constexpr int PIN_COIL_KILL_OPT = 26;

// ---------------------------------------------------------------------------
// Coil Rail & PWM Electrical Constants
// ---------------------------------------------------------------------------
inline constexpr uint8_t  NUM_DIGITS          = 4;
inline constexpr uint8_t  CHANNELS_PER_DIGIT  = 8;
inline constexpr uint8_t  TOTAL_CHANNELS      = NUM_DIGITS * CHANNELS_PER_DIGIT;  // 32

inline constexpr uint32_t PWM_FREQ_HZ         = 20000;   // 20 kHz (above audible, 50 us period)
inline constexpr uint8_t  PWM_SLOTS           = 20;      // 5% duty steps (2.5 us / slot)
inline constexpr uint8_t  PWM_DUTY_STEP_PCT   = 5;       // 100 / 20 = 5%
inline constexpr uint8_t  DIGIT_STAGGER_SLOTS = 5;       // 5 slots = 12.5 us phase offset per digit
inline constexpr uint32_t SR_BCLK_HZ          = PWM_FREQ_HZ * PWM_SLOTS * TOTAL_CHANNELS;  // 12,800,000 Hz
inline constexpr uint32_t SR_WS_HZ            = PWM_FREQ_HZ * PWM_SLOTS;                   //    400,000 Hz

// Hardware safety bounds (PJ-063BH 8 A jack, AOD403 -70 A PMOS, SMBJ15A 24.4 V clamp)
inline constexpr float RAIL_NOMINAL_V         = 12.0f;
inline constexpr float RAIL_UVLO_TRIP_V       = 10.5f;   // Cut /OE HIGH below 10.5 V
inline constexpr float RAIL_UVLO_RECOVER_V    = 10.8f;   // Hysteresis recovery
inline constexpr float RAIL_OVP_TRIP_V        = 13.8f;   // Cut /OE HIGH above 13.8 V (wrong brick guard)
inline constexpr float RAIL_OVP_RECOVER_V     = 13.5f;   // Hysteresis recovery
inline constexpr float RAIL_MAX_CURRENT_A     = 8.0f;    // Same Sky PJ-063BH continuous rating
inline constexpr float SEG_COIL_NOM_OHM       = 72.0f;   // P16/16 / DIY 32 AWG segment coil
inline constexpr float LIFT_COIL_NOM_OHM      = 66.0f;   // P20/15 bottom lift/park coil
inline constexpr float LOGIC_RAIL_CURRENT_A   = 0.15f;   // LMR51430 3.33 V buck reflected on +12 V
inline constexpr uint32_t WATCHDOG_TIMEOUT_MS = 2000;    // 2 s hardware TWDT

}  // namespace ferro::hw

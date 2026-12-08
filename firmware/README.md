# Ferrofluid 7-Segment Desk Clock — ESP32 Firmware (ESP-IDF v5 / C++17)

Production dual-core C++17 firmware for the **Ferrofluid 7-Segment Desk Clock**, verified 1-to-1 against the finalized 8-sheet Zener/KiCad hardware (`Ferrofluid_CLOCK.zen`).

---

## Architecture Overview

| Core | Priority | Responsibilities |
|---|---|---|
| **Core 1 (`APP`)** | `20` (Real-Time) | Lock-free `SpscQueue` consumer → `1 kHz` 4-stage `DigitChoreographyFsm` → `20 kHz` 4-digit staggered PWM composer → continuous `1.000 ms` (`20 × 50 µs`) I²S0 TX DMA stream (`12.8 MHz BCLK`, `400 kHz WS`) |
| **Core 0 (`PRO`)** | `4..10` | `20 Hz` `SafetySupervisor` (`GPIO34` ADC1 UVLO/OVP + `2 s` TWDT + synchronous `/OE` hard cutoff), `BM8563ESA` RTC timekeeper (`GPIO21/22/23` + POSIX TZ/DST + `03:00` pool sweep), `UART0` (`115200` CLI / JSON telemetry), and `esp_http_server` Web UI / Wi-Fi / SNTP / OTA portal |

### Hardware Pin Mapping (Frozen vs. `modules/mcu_rtc.zen` & `modules/power_input.zen`)

| Signal | ESP32 GPIO | Hardware Connection |
|---|---|---|
| `SR_DATA` | `GPIO19` | I²S0 DOUT → `H10` (`Digit 0`) Pin 14 `SER` → `H1` → `M10` → `M1` |
| `SR_CLK` | `GPIO18` | I²S0 BCLK (`12.8 MHz`) → `4× 74HC595D` Pin 11 `SRCLK` |
| `SR_LATCH` | `GPIO17` | I²S0 WS (`400 kHz` rising edge) → `4× 74HC595D` Pin 12 `RCLK` |
| `SR_OE_N` | `GPIO16` | Active-LOW `/OE` (external `10 kΩ` pull-up `R_OE_PU` to `+3V3` keeps all 32 coils OFF at boot/reset) |
| `I2C_SDA` / `I2C_SCL` | `GPIO21` / `GPIO22` | `BM8563ESA` RTC (`0x51`), external `4.7 kΩ` pull-ups (`R_I2C_SDA`, `R_I2C_SCL`) |
| `RTC_INT_N` | `GPIO23` | Open-drain active-LOW periodic timer IRQ, external `10 kΩ` pull-up (`R_RTC_INT`) |
| `V12_SENSE` | `GPIO34` (`ADC1_CH6`) | `R5 (100 kΩ) / R6 (10 kΩ) + C10 (100 nF)` divider (`11×` gain; `1.091 V @ 12.0 V`, safe with Wi-Fi active) |

### Shift-Register Daisy-Chain Bit Order

Shifted MSB-first (`bit 31 → bit 0`) over `GPIO19`:
- `bits [31:24]` → `M1` (`Digit 3`, farthest IC)
- `bits [23:16]` → `M10` (`Digit 2`)
- `bits [15:8]`  → `H1` (`Digit 1`)
- `bits [7:0]`   → `H10` (`Digit 0`, closest IC)

Within each 8-bit bank: `bit 0 = QA (Seg A, Pin 3)` … `bit 6 = QG (Seg G, Pin 9)`, `bit 7 = QH (Lift/Park, Pin 10)`.

To achieve **zero-skew 32-bit latching** with 16-bit stereo MSB-aligned I²S (`WS` rising edge between `L` and `R` halves), `pack_i2s_dma_ring()` places `frames[f] & 0xFFFF` in `L` and `frames[(f + 1) % 20] >> 16` in `R`. Every rising edge of `WS` (`GPIO17`) latches all 32 bits of `frames[f]` simultaneously.

---

## Directory Structure

```text
firmware/
├── CMakeLists.txt              # Top-level ESP-IDF v5 project
├── platformio.ini              # PlatformIO ESP-IDF & native test environments
├── partitions.csv              # 4 MB dual-OTA + rollback + NVS partition table
├── sdkconfig.defaults          # 240 MHz, 1 kHz tick, 2 s TWDT panic, OTA rollback
├── components/clock_core/      # Portable, zero-ESP-dependency C++17 logic library
│   ├── include/clock_core/
│   │   ├── hw_pins.hpp         # Frozen GPIO map & electrical constants
│   │   ├── types.hpp           # Shared POD types, ClockConfig, IPC structs
│   │   ├── spsc_queue.hpp      # Lock-free C++17 atomic SPSC ring buffer
│   │   ├── pwm_composer.hpp    # 7-seg font, 20 kHz staggered PWM, I2S DMA packer
│   │   ├── digit_fsm.hpp       # 4-stage ferrofluid choreography FSM
│   │   ├── safety.hpp          # Boot interlock, UVLO/OVP median filter, 2 s WDT
│   │   ├── bm8563_codec.hpp    # BCD/calendar/leap-year/VL codec & UTC epoch
│   │   └── uart_protocol.hpp   # Zero-heap UART CLI parser & JSON telemetry
│   └── src/                    # Implementations for all 5 clock_core modules
├── main/                       # ESP-IDF v5 hardware drivers & FreeRTOS tasks
│   ├── app_main.cpp            # Boot-safe init + Core 0 / Core 1 task orchestrator
│   ├── coil_dma.{hpp,cpp}      # I2S0 12.8 MHz continuous DMA + GPIO16 /OE gate
│   ├── bm8563_driver.{hpp,cpp} # i2c_master + GPIO23 IRAM ISR
│   ├── adc_sense.{hpp,cpp}     # adc_oneshot + adc_cali line fitting (GPIO34)
│   ├── config_nvs.{hpp,cpp}    # NVS flash persistence
│   └── web_portal.{hpp,cpp}    # Core 0 Wi-Fi AP/STA, SNTP, HTTP REST & safe OTA
├── web/index.html              # Embedded single-file live dashboard & bench UI
└── test/                       # Executable C++17 host unit & integration suite
    ├── run_tests.ps1           # Strict -Wall -Wextra -Wpedantic -Werror -Wconversion runner
    ├── test_framework.hpp
    ├── test_pwm_and_shift_register.cpp
    ├── test_digit_fsm.cpp
    ├── test_safety_rtc_ipc.cpp
    └── test_system_integration.cpp
```

---

## Running the Automated Test Suite (Host C++17)

Requires `g++` (MSYS2 UCRT64 / MinGW64 / GCC / Clang). Compiles all 5 ESP32 driver wrappers in host-stub mode plus all 4 unit & closed-loop integration suites with `-std=c++17 -O2 -Wall -Wextra -Wpedantic -Werror -Wconversion`:

```powershell
powershell -ExecutionPolicy Bypass -File firmware\test\run_tests.ps1
```

Or with PlatformIO native environment:

```bash
cd firmware && pio test -e native
```

---

## Building & Flashing to ESP32

> **Flashing Safety:** Always **remove jumper `JP1`** (`3V3 Isol` on Sheet 3) before connecting USB to the ESP32 DevKit while `12 V` is attached, so the onboard USB regulator and `LMR51430` buck never contend.

### ESP-IDF v5.x (Recommended)
```bash
cd firmware
idf.py set-target esp32
idf.py build flash monitor
```

### PlatformIO
```bash
cd firmware
pio run -e esp32dev -t upload
pio device monitor -b 115200
```

### Bench Calibration Helper (PC)
```bash
python tools/bench_tune.py --port COM4 status
python tools/bench_tune.py --port COM4 ramp --ch 7 --start 20 --end 100 --step 10 --dwell 1.5
python tools/bench_tune.py --port COM4 soak --duty 100 --seconds 60
```

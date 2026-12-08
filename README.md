# Ferrofluid 7-Segment Desk Clock

A desk clock whose four `HH:MM` (12-hour) digits are formed in black ferrofluid pulled into place by 12 V electromagnet coils behind a sealed hydrophilic glass cartridge, housed in a handmade wooden shell with a white front bezel and static metal colon studs.

**Interactive Design Overview & BOM:** [basamahmed640.github.io/Ferrofluid-Clock](https://basamahmed640.github.io/Ferrofluid-Clock/)

---

## Project Files

| File | Description |
|---|---|
| [`Ferrofluid_CLOCK.zen`](Ferrofluid_CLOCK.zen) | Top-level Zener (`pcb`) hardware entrypoint — 4-layer board, **8 schematic sheets**, **187 PCB components** (`modules/power_input.zen`, `modules/power_buck_3v3.zen`, `modules/mcu_rtc.zen`, `modules/coil_driver_bank.zen` ×4) |
| [`Ferrofluid_CLOCK/Ferrofluid_CLOCK.kicad_sch`](Ferrofluid_CLOCK/Ferrofluid_CLOCK.kicad_sch) | Complete 8-sheet KiCad 10 hierarchical schematic (`02_power_input`, `03_power_buck_3v3`, `04_mcu_rtc`, `05_driver_h10`, `06_driver_h1`, `07_driver_m10`, `08_driver_m1`) synced with [`Ferrofluid_CLOCK.kicad_pcb`](Ferrofluid_CLOCK/Ferrofluid_CLOCK.kicad_pcb) |
| [`Ferrofluid_CLOCK/manufacturing/`](Ferrofluid_CLOCK/manufacturing) | JLCPCB fabrication set for the current board: gerbers + drill (`Ferrofluid_CLOCK_gerbers.zip`, folder `gerbers/`), full and SMD-only BOM / CPL CSVs |
| [`Ferrofluid_Clock_BOM.xlsx`](Ferrofluid_Clock_BOM.xlsx) | 5-tab Bill of Materials workbook (`BOM (Parts List)` with LCSC links & alternates, `Summary & Power` with live formulas, `GPIO & Architecture`, `Electromagnet Selection`) |
| [`ferrofluid-clock-firmware.svg`](ferrofluid-clock-firmware.svg) | Dual-core ESP32 firmware architecture (Core 0 time/net/safety, IPC queue, Core 1 4-stage FSM & 20 kHz DMA, `/OE` interlocks) |
| [`ferrofluid-clock-power.svg`](ferrofluid-clock-power.svg) | 12 V / 8 A barrel-jack power stage (`PJ-063BH`), `AOD403` PMOS rev-pol protection & `LMR51430` 3.33 V buck diagram |
| [`ferrofluid-clock-drive.svg`](ferrofluid-clock-drive.svg) | 1-of-32 low-side coil driver (`74HC595D` + `AO3400A` + `SS14`) & 20 kHz peak-and-hold PWM diagram |
| [`ferrofluid-clock-enclosure-front.svg`](ferrofluid-clock-enclosure-front.svg) | Mechanical enclosure — front view (`12:45` layout, hidden bottom pool & lift coils) |
| [`ferrofluid-clock-enclosure-section.svg`](ferrofluid-clock-enclosure-section.svg) | Mechanical enclosure — side cross-section (removable cartridge, steel backplate, driver PCB, convection vents) |
| [`ferrofluid-clock-cell-prep.svg`](ferrofluid-clock-cell-prep.svg) | Cell vessel wall-interface physics (hydrophilic aqueous barrier film vs. untreated/hydrophobic glass staining) |
| [`firmware/`](firmware/README.md) | Complete dual-core ESP-IDF v5 / C++17 firmware (`clock_core` library, ESP32 I²S DMA / BM8563 / ADC1 / NVS / Wi-Fi Web UI / OTA drivers, and host C++17 unit & integration test suite) |
| [`tools/bench_tune.py`](tools/bench_tune.py) | PC `pyserial` coil hold-duty ramp & thermal soak helper over USB / `J_PROG` UART0 |

---

## Architecture Snapshot

- **12 V / 8 A Barrel-Jack Power Input (Sheet 2):** Shielded **Same Sky `PJ-063BH`** (`C3095900`, `5.5 × 2.5 mm`, **8 A / 24 V DC** continuous; external 12 V PSU brick provides OCP — no board fuse) → **`AOD403`** high-side P-MOSFET (`C28969`, TO-252, `-30 V / -70 A / 6.5 mΩ` typ, `V_GS ±25 V`) + `BZT52C15` (15 V Zener, `C2104`) + `10 kΩ` → `SMBJ15A` TVS (`24.4 V` clamp) + **`2× 470 µF` Rubycon ZLH (`940 µF` total, `C338188`)** + `2× 22 µF` 1206
  - **+12 V coil rail:** Rated **8 A continuous (`96 W`)**, supporting all 27 hybrid coils (`4.71 A` nom / `5.62 A` worst-case cold) and all 32 channels @ 100% continuous (`5.48–6.55 A` nom / `7.77 A` extreme worst-case cold) with rear airflow, or `~3.6 W` typical wall draw at 30% hold (`~$9/yr`).
  - **+3.33 V logic rail (Sheet 3):** TI `LMR51430XDDCR` (`C5185863`, 3 A, 500 kHz, `5.6 µH` shielded `SWPA6045` inductor) feeding the ESP32 DevKit **`3V3` pin directly** via `JP1` (bypassing the onboard linear AMS1117; open `JP1` during USB flashing).
  - **+12 V rail sense:** `100 kΩ / 10 kΩ` divider + `100 nF` → `GPIO34` (ADC1, `~1.09 V @ 12 V`, usable with Wi-Fi active).
- **Control & Backup RTC (Sheet 4):** Socketed AITRIP `ESP-WROOM-32` DevKit V1 (30-pin) + `BM8563ESA` I²C RTC (`C269877`) + Epson `Q13FC13500004` `32.768 kHz` crystal (`C32346`) + `CR2032` holder (`C70377`) + `BAT54C` dual-Schottky power OR-ing (`C37704`).
  - **Frozen GPIO Map:** `GPIO19` (`SR_DATA`), `GPIO18` (`SR_CLK`), `GPIO17` (`SR_LATCH`) — each through a `33 Ω` source-series resistor (`R71`/`R70`/`R72`) at the pin — `GPIO16` (`SR_OE_N`, `10 kΩ` boot-safe pull-up), `GPIO21/22` (`I²C SDA/SCL`), `GPIO23` (`RTC_INT_N`), `GPIO34` (`V12_SENSE`), plus **keyed `1×4` UART/debug header** (`CAX 2510-4A`, `C2847671`, zero NC pins: `EN, TX0, RX0, GND`), `2×6` GPIO, and `1×4` I²C headers.
- **32-Channel Coil Drivers & Harnesses (Sheets 5–8):** `4×` daisy-chained **Toshiba `74HC595D`** (`C431479`, SOIC-16, 1 per digit: `H10 → H1 → M10 → M1`) → `32×` `[33 Ω + 100 kΩ + AO3400A SOT-23 + SS14 SMA flyback]` → `4×` **Ningbo Kangnex `WJ15EDGVC-3.81-10P`** (`C31932`, 10-pos pluggable terminal blocks: Pins 1–2 `+12 V`, Pins 3–9 Seg A–G, Pin 10 Lift/Park).
- **Hand-Solderable DFM:** Zero QFN/DFN or exposed bottom thermal pads anywhere on the board (`≥ 0805`, `1206`, SOT-23/23-6, SOD-123, SMA/SMB, SOIC-8/16, TO-252, and TH only).
- **PCB Layout (Rev B):** `100 × 100 mm`, 4 layers — F.Cu signals + GND pour, **In1 solid GND**, **In2 solid +12 V**, B.Cu signals + GND pour, with GND stitching vias along the edge and on a 4 mm grid. `4×` M3 mounting holes, one per corner at `3.3 mm` from each edge.
  - **Driver banks:** four identical banks (`H10`/`H1` along the top edge, `M10`/`M1` rotated along the bottom), each running terminal → `SS14` → `AO3400A` → gate resistors → `74HC595D`; terminals are silk-labelled `12V`, `A–G`, `L`. `SR_CLK/LATCH/OE_N/DATA` and the `595` chain run in one bus down the board centre.
  - **Shift-register bus signal integrity:** `SR_CLK` runs at `12.8 MHz` (20 kHz PWM × 20 slots × 32 bits) to four `595`s, so it is treated as a transmission line: `33 Ω` source-series resistors `R70` (CLK), `R71` (DATA) and `R72` (LATCH) sit in a row right above the ESP32 pins, the bus runs on F.Cu over the solid In1 `GND` plane (0.25 mm ≈ 60 Ω) with as few layer changes as possible (`SR_CLK` stays on F.Cu end to end with no vias, reaching `U3` pin 11 from under the package), each bank's control lanes stay on F.Cu, and the firmware lowers the three pins' drive strength (`GPIO_DRIVE_CAP_1`) for slower, monotonic edges. The `M1` bank's `+3V3` drops from `JP1` straight down on B.Cu so it never crosses the bus. The other bus nets still change layers near `U4`, where B.Cu references the +12 V plane, so `C20` (`100 nF`, +12 V to GND) sits among those vias to give their return current a short path between the planes. Trace corners are 45° throughout; the only square bends left are hidden under pads or a via.
  - **ESP32 DevKit** sits in the middle band with its antenna over the left edge and a copper keepout on all 4 layers under it. A dedicated `0.8 mm` `+3V3` trunk runs `JP1` → `C5` (entry cap, just outside the socket courtyard) → the module's `3V3` pin; branches to the `595`s, pull-ups and RTC are `0.3–0.4 mm`. Its USB end faces into the board, so the cable passes over the `CR2032` holder — keep that strip free of tall parts.
  - **RTC:** the `32.768 kHz` crystal, its load caps and the `BM8563` oscillator pins sit in a top-layer guard area that only the oscillator nets and the `GND` pour may enter; the `INT`/`SCL`/`SDA` pull-ups form one row under the IC on a straight `+3V3` rail.
  - **Trace widths:** `V12_RAW` 3 mm plus solid pours on both outer layers; `+12 V` terminal bars 1.5 mm with 1.0 mm plane stubs; coil channels 0.6–0.8 mm; buck `SW` 0.8 mm (kept short), buck output 1.0 mm; `+3V3` trunk 0.8 mm; logic 0.25 mm. Outer `GND` pours are stitched to the planes, and pour islands get a via instead of being removed.
  - **Power:** `J8` on the right edge with its plug face flush to the board edge, the `AOD403` tab heat-spread into `V12_RAW` copper on both outer layers through thermal vias, and the `LMR51430` buck and its input/output caps grouped in the right-hand strip.

---

## Build & Verify

### Hardware (Zener)
```bash
pcb build Ferrofluid_CLOCK.zen
pcb bom Ferrofluid_CLOCK.zen
pcb layout --no-open --check Ferrofluid_CLOCK.zen       # netlist in sync + KiCad DRC
pcb dfm Ferrofluid_CLOCK/Ferrofluid_CLOCK.kicad_pcb       # fab DFM rules
```

### Firmware Host Tests (C++17, zero warnings)
```powershell
powershell -ExecutionPolicy Bypass -File firmware\test\run_tests.ps1
```

### Firmware Target Build (ESP-IDF v5 / PlatformIO)
```bash
cd firmware && idf.py set-target esp32 && idf.py build flash monitor
```

---

## Visual Diagrams

### Dual-Core ESP32 Firmware Architecture
![Firmware architecture](ferrofluid-clock-firmware.svg)

### Power Stage & Protection
![Power architecture](ferrofluid-clock-power.svg)

### Per-Channel Coil Driver & Peak-and-Hold PWM
![Coil drive](ferrofluid-clock-drive.svg)

### Mechanical Enclosure (Front & Cross-Section)
![Enclosure front](ferrofluid-clock-enclosure-front.svg)
![Enclosure section](ferrofluid-clock-enclosure-section.svg)

### Cell Vessel Preparation (Anti-Staining Wall Physics)
![Cell vessel prep](ferrofluid-clock-cell-prep.svg)

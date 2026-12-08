/**
 * @file app_main.cpp
 * @brief Ferrofluid 7-Segment Desk Clock — Dual-Core ESP32 Firmware Entrypoint.
 *
 * Architecture (matches Slide 4 — Firmware Architecture):
 *   - Boot-Safe Sequence:
 *       1. GPIO16 (/OE) driven HIGH immediately (reinforcing 10k pull-up R_OE_PU -> all 32 coils OFF).
 *       2. I2S DMA initialized & pre-loaded with 0x00000000 -> multiple RCLK edges latch all zeros.
 *       3. ADC1 (GPIO34) validates +12 V rail inside [10.5 V .. 13.8 V] before enabling /OE LOW.
 *   - Core 1 (APP, Priority 20 — Real-Time, Zero Wi-Fi Jitter):
 *       Drains lock-free IPC queue -> runs 1 kHz 4-stage DigitChoreographyFsm ->
 *       composes 20x32-bit staggered PWM frames -> streams 1.000 ms (20 x 50 us) chunks via I2S DMA
 *       so hardware DMA back-pressure paces the 1 kHz loop with zero FIFO underrun.
 *   - Core 0 (PRO, Priority 5..10 — Connectivity, Time & Safety Supervisor):
 *       - Safety Supervisor @ 20 Hz: GPIO34 ADC1 rail UVLO/OVP + 2 s TWDT + /OE hard cutoff.
 *       - Timekeeper: BM8563ESA UTC + POSIX TZ/DST + GPIO23 minute IRQ + 03:00 pool sweep.
 *       - Web UI / Wi-Fi / SNTP / OTA portal + J_PROG/USB UART0 bench calibration CLI.
 */

#ifdef ESP_PLATFORM
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <sys/time.h>

#include "driver/uart.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "clock_core/bm8563_codec.hpp"
#include "clock_core/digit_fsm.hpp"
#include "clock_core/hw_pins.hpp"
#include "clock_core/pwm_composer.hpp"
#include "clock_core/safety.hpp"
#include "clock_core/spsc_queue.hpp"
#include "clock_core/types.hpp"
#include "clock_core/uart_protocol.hpp"

#include "adc_sense.hpp"
#include "bm8563_driver.hpp"
#include "coil_dma.hpp"
#include "config_nvs.hpp"
#include "web_portal.hpp"

namespace {

constexpr const char* TAG = "ferro_app";

uint32_t now_ms() noexcept {
    return static_cast<uint32_t>(esp_timer_get_time() / 1000LL);
}

struct SharedAppState {
    ferro::drv::CoilDmaDriver     dma;
    ferro::drv::Bm8563Driver      rtc;
    ferro::drv::AdcRailSense      adc;
    ferro::drv::WebPortal         portal;
    ferro::drv::PersistedSettings settings;

    ferro::SpscQueue<ferro::IpcCommand, 16> ipc_queue;
    ferro::SafetySupervisor                 safety;

    std::atomic<bool> oe_allowed{false};
    std::atomic<bool> tz_dirty{false};
    std::atomic<bool> sntp_pending{false};
    SemaphoreHandle_t state_mtx    = nullptr;
    SemaphoreHandle_t ipc_prod_mtx = nullptr;  // Serializes Core 0 producers; Core 1 consumer stays 100% lock-free!
    TaskHandle_t      time_task_h  = nullptr;

    ferro::DriveTelemetry last_drive{};
    ferro::ClockTime      last_utc{};
    ferro::ClockTime      pending_utc{};
    uint16_t              last_sweep_day = 0xFFFF;
    bool                  rtc_present    = false;
};

SharedAppState g_app;

bool push_ipc_from_core0(const ferro::IpcCommand& cmd) noexcept {
    bool ok = false;
    if (xSemaphoreTake(g_app.ipc_prod_mtx, pdMS_TO_TICKS(10)) == pdTRUE) {
        ok = g_app.ipc_queue.push(cmd);
        xSemaphoreGive(g_app.ipc_prod_mtx);
    }
    return ok;
}

// ---------------------------------------------------------------------------
// Core 1 (APP) — Deterministic 1 kHz Digit FSM + 20 kHz Double-Buffered DMA
// ---------------------------------------------------------------------------
void core1_drive_task(void* /*arg*/) {
    esp_task_wdt_add(nullptr);

    ferro::ClockConfig init_cfg{};
    if (xSemaphoreTake(g_app.state_mtx, pdMS_TO_TICKS(50)) == pdTRUE) {
        init_cfg = g_app.settings.cfg;
        xSemaphoreGive(g_app.state_mtx);
    }
    ferro::DigitChoreographyFsm fsm(init_cfg);
    uint32_t tick_cnt = 0;

    while (true) {
        // 1. Drain lock-free IPC commands from Core 0
        ferro::IpcCommand cmd{};
        while (g_app.ipc_queue.pop(cmd)) {
            switch (cmd.type) {
                case ferro::IpcCmdType::SetTargetDigits:   fsm.set_target_digits(cmd.digits);      break;
                case ferro::IpcCmdType::TriggerPoolSweep:  fsm.trigger_pool_sweep();               break;
                case ferro::IpcCmdType::SetConfig:         fsm.set_config(cmd.config);             break;
                case ferro::IpcCmdType::SetManualBench:    fsm.set_manual_bench(cmd.manual_duties); break;
                case ferro::IpcCmdType::ResumeNormalClock: fsm.resume_normal_clock();              break;
                case ferro::IpcCmdType::ForceAllOff:       fsm.force_all_off();                    break;
            }
        }

        // 2. Step 1 kHz choreography state machine (re-forms all digits when the /OE gate comes back)
        const bool oe_ok = g_app.oe_allowed.load(std::memory_order_acquire);
        fsm.set_outputs_enabled(oe_ok);
        fsm.tick_ms(1);

        // 3. Compose 20x32-bit staggered PWM ring (forces zeros if safety /OE inhibited)
        const auto frames = ferro::compose_staggered_pwm(
            fsm.active_duties(), fsm.config().max_duty_pct, oe_ok);

        g_app.dma.submit_frames(frames);
        // Push exactly 1.000 ms (20 x 50 us) to I2S TX DMA; hardware back-pressure paces loop @ 1 kHz
        if (!g_app.dma.service_dma()) {
            vTaskDelay(pdMS_TO_TICKS(1));
        }

        // 4. Publish telemetry snapshot & kick Core 1 heartbeat every 50 ms
        if ((++tick_cnt % 50u) == 0u) {
            const uint32_t t_ms = now_ms();
            if (xSemaphoreTake(g_app.state_mtx, 0) == pdTRUE) {
                g_app.safety.kick_core1(t_ms);
                g_app.last_drive = fsm.snapshot(g_app.safety.rail_v(), g_app.dma.swap_count());
                g_app.safety.update_est_current_a(g_app.last_drive.est_rail_amps);
                xSemaphoreGive(g_app.state_mtx);
            }
            esp_task_wdt_reset();
        }
    }
}

// ---------------------------------------------------------------------------
// Core 0 (PRO) — 20 Hz Safety Supervisor (GPIO34 UVLO/OVP + 2 s TWDT + /OE Gate)
// ---------------------------------------------------------------------------
void core0_safety_task(void* /*arg*/) {
    esp_task_wdt_add(nullptr);
    TickType_t last_wake = xTaskGetTickCount();

    while (true) {
        float mv = 0.0f;
        const bool adc_ok = g_app.adc.read_mv(mv);
        const uint32_t t_ms = now_ms();

        bool allow_oe = false;
        if (xSemaphoreTake(g_app.state_mtx, pdMS_TO_TICKS(10)) == pdTRUE) {
            g_app.safety.kick_core0(t_ms);
            if (adc_ok) {
                g_app.safety.update_rail_adc_mv(mv, t_ms);
            }
            allow_oe = g_app.safety.evaluate(t_ms);
            xSemaphoreGive(g_app.state_mtx);
        }

        g_app.oe_allowed.store(allow_oe, std::memory_order_release);
        g_app.dma.set_oe_enabled(allow_oe);

        esp_task_wdt_reset();
        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(50));  // 20 Hz
    }
}

// ---------------------------------------------------------------------------
// Core 0 (PRO) — Timekeeper (BM8563 UTC + POSIX TZ/DST + GPIO23 IRQ + 03:00 Sweep)
// ---------------------------------------------------------------------------
void core0_timekeeper_task(void* /*arg*/) {
    char active_tz[sizeof(ferro::drv::PersistedSettings::tz_posix)] = "EST5EDT,M3.2.0,M11.1.0";
    if (xSemaphoreTake(g_app.state_mtx, pdMS_TO_TICKS(50)) == pdTRUE) {
        std::strncpy(active_tz, g_app.settings.tz_posix, sizeof(active_tz) - 1);
        active_tz[sizeof(active_tz) - 1] = '\0';
        xSemaphoreGive(g_app.state_mtx);
    }
    setenv("TZ", active_tz, 1);
    tzset();

    ferro::DisplayDigits last_sent{};
    bool first_run = true;

    while (true) {
        // Wait for GPIO23 minute-tick IRQ, SNTP/UI wakeup, or 1 s fallback poll
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000));
        if (g_app.rtc_present) {
            g_app.rtc.clear_irq_flag();
        }

        // Apply pending TZ update exclusively on timekeeper thread (avoids setenv/localtime_r race)
        if (g_app.tz_dirty.exchange(false, std::memory_order_acq_rel)) {
            if (xSemaphoreTake(g_app.state_mtx, pdMS_TO_TICKS(10)) == pdTRUE) {
                std::strncpy(active_tz, g_app.settings.tz_posix, sizeof(active_tz) - 1);
                active_tz[sizeof(active_tz) - 1] = '\0';
                xSemaphoreGive(g_app.state_mtx);
            }
            setenv("TZ", active_tz, 1);
            tzset();
            first_run = true;
        }

        // Write pending SNTP / browser time sync to BM8563 off the lwIP/HTTP path
        if (g_app.sntp_pending.exchange(false, std::memory_order_acq_rel)) {
            ferro::ClockTime sync_utc{};
            bool have_sync = false;
            if (xSemaphoreTake(g_app.state_mtx, pdMS_TO_TICKS(10)) == pdTRUE) {
                sync_utc  = g_app.pending_utc;
                have_sync = sync_utc.valid;
                xSemaphoreGive(g_app.state_mtx);
            }
            if (have_sync) {
                if (g_app.rtc_present) {
                    g_app.rtc.write_utc(sync_utc);
                }
                const int64_t ep = ferro::utc_to_unix_epoch(sync_utc);
                if (ep >= 0) {
                    struct timeval tv{};
                    tv.tv_sec = static_cast<time_t>(ep);
                    settimeofday(&tv, nullptr);
                }
                ESP_LOGI(TAG, "Synced time (%04u-%02u-%02u %02u:%02u:%02u UTC)",
                         sync_utc.year, sync_utc.month, sync_utc.day,
                         sync_utc.hour, sync_utc.minute, sync_utc.second);
            }
        }

        ferro::ClockTime utc{};
        bool utc_ready = g_app.rtc_present && g_app.rtc.read_utc(utc) && utc.valid;
        int64_t epoch_s = utc_ready ? ferro::utc_to_unix_epoch(utc) : -1;
        if (epoch_s < 0) {
            // Fallback to ESP32 system clock if RTC is missing or VL=1 while SNTP/UI synced time
            const time_t sys_now = std::time(nullptr);
            if (sys_now >= 946684800LL) {
                struct tm tm_utc{};
                gmtime_r(&sys_now, &tm_utc);
                utc.year   = static_cast<uint16_t>(tm_utc.tm_year + 1900);
                utc.month  = static_cast<uint8_t>(tm_utc.tm_mon + 1);
                utc.day    = static_cast<uint8_t>(tm_utc.tm_mday);
                utc.hour   = static_cast<uint8_t>(tm_utc.tm_hour);
                utc.minute = static_cast<uint8_t>(tm_utc.tm_min);
                utc.second = static_cast<uint8_t>(tm_utc.tm_sec);
                utc.valid  = true;
                epoch_s    = static_cast<int64_t>(sys_now);
            }
        }

        if (epoch_s >= 0 && utc.valid) {
            ferro::ClockConfig cfg_copy{};
            if (xSemaphoreTake(g_app.state_mtx, pdMS_TO_TICKS(10)) == pdTRUE) {
                g_app.last_utc = utc;
                cfg_copy       = g_app.settings.cfg;
                xSemaphoreGive(g_app.state_mtx);
            }
            const time_t epoch = static_cast<time_t>(epoch_s);
            struct tm loc{};
            localtime_r(&epoch, &loc);
            const auto digits = ferro::format_display_digits(
                static_cast<uint8_t>(loc.tm_hour),
                static_cast<uint8_t>(loc.tm_min),
                cfg_copy.use_24h);

            if (first_run || digits != last_sent) {
                ferro::IpcCommand cmd{};
                cmd.type   = ferro::IpcCmdType::SetTargetDigits;
                cmd.digits = digits;
                push_ipc_from_core0(cmd);
                last_sent = digits;
                first_run = false;
            }

            if (ferro::should_trigger_nightly_sweep(
                    cfg_copy,
                    static_cast<uint8_t>(loc.tm_hour),
                    static_cast<uint8_t>(loc.tm_min),
                    static_cast<uint16_t>(loc.tm_yday),
                    g_app.last_sweep_day)) {
                ferro::IpcCommand sw{};
                sw.type = ferro::IpcCmdType::TriggerPoolSweep;
                push_ipc_from_core0(sw);
                ESP_LOGI(TAG, "Triggered nightly 03:00 pool rebalance sweep");
            }
        }
    }
}

// ---------------------------------------------------------------------------
// Core 0 (PRO) — UART0 Telemetry & Bench CLI (J7 1x4 Keyed Header / USB)
// ---------------------------------------------------------------------------
void core0_uart_cli_task(void* /*arg*/) {
    uart_config_t ucfg{};
    ucfg.baud_rate  = 115200;
    ucfg.data_bits  = UART_DATA_8_BITS;
    ucfg.parity     = UART_PARITY_DISABLE;
    ucfg.stop_bits  = UART_STOP_BITS_1;
    ucfg.flow_ctrl  = UART_HW_FLOWCTRL_DISABLE;
    uart_driver_install(UART_NUM_0, 512, 0, 0, nullptr, 0);
    uart_param_config(UART_NUM_0, &ucfg);

    char line[128];
    std::size_t pos = 0;

    while (true) {
        uint8_t ch = 0;
        if (uart_read_bytes(UART_NUM_0, &ch, 1, pdMS_TO_TICKS(100)) != 1) {
            continue;
        }
        if (ch == '\r' || ch == '\n') {
            line[pos] = '\0';
            pos = 0;
            ferro::ClockConfig cfg_snap{};
            if (xSemaphoreTake(g_app.state_mtx, pdMS_TO_TICKS(20)) == pdTRUE) {
                cfg_snap = g_app.settings.cfg;
                xSemaphoreGive(g_app.state_mtx);
            }
            const auto res = ferro::parse_cli_line(line, cfg_snap);
            switch (res.action) {
                case ferro::CliAction::None: break;
                case ferro::CliAction::PrintHelp:
                case ferro::CliAction::InvalidSyntax:
                    std::printf("%s\n", res.message);
                    break;
                case ferro::CliAction::PrintStatus: {
                    char json[512];
                    if (xSemaphoreTake(g_app.state_mtx, pdMS_TO_TICKS(20)) == pdTRUE) {
                        ferro::format_status_json(json, sizeof(json),
                            g_app.last_drive, g_app.safety.status(),
                            g_app.settings.cfg, g_app.last_utc);
                        xSemaphoreGive(g_app.state_mtx);
                        std::printf("%s\n", json);
                    }
                    break;
                }
                case ferro::CliAction::PushIpc:
                    push_ipc_from_core0(res.ipc_cmd);
                    std::printf("OK: %s\n", res.message);
                    break;
                case ferro::CliAction::SetEstop:
                    if (res.estop_val) {
                        // Immediate synchronous hardware /OE cutoff (sub-microsecond latency)
                        g_app.oe_allowed.store(false, std::memory_order_release);
                        g_app.dma.set_oe_enabled(false);
                    }
                    if (xSemaphoreTake(g_app.state_mtx, pdMS_TO_TICKS(20)) == pdTRUE) {
                        g_app.safety.set_estop(res.estop_val);
                        xSemaphoreGive(g_app.state_mtx);
                    }
                    std::printf("OK: %s\n", res.message);
                    break;
                case ferro::CliAction::ClearFaults:
                    if (xSemaphoreTake(g_app.state_mtx, pdMS_TO_TICKS(20)) == pdTRUE) {
                        g_app.safety.try_clear_faults(now_ms());
                        xSemaphoreGive(g_app.state_mtx);
                    }
                    std::printf("OK: %s\n", res.message);
                    break;
                case ferro::CliAction::SetHoldDuty:
                case ferro::CliAction::SetMaxDuty: {
                    ferro::drv::PersistedSettings updated{};
                    bool got_mtx = false;
                    if (xSemaphoreTake(g_app.state_mtx, pdMS_TO_TICKS(20)) == pdTRUE) {
                        if (res.action == ferro::CliAction::SetHoldDuty) g_app.settings.cfg.hold_duty_pct = res.param_u8;
                        else g_app.settings.cfg.max_duty_pct = res.param_u8;
                        g_app.settings.cfg.sanitize();
                        updated = g_app.settings;
                        got_mtx = true;
                        xSemaphoreGive(g_app.state_mtx);
                    }
                    if (got_mtx) {
                        ferro::drv::nvs_save_settings(updated);
                        ferro::IpcCommand c{};
                        c.type   = ferro::IpcCmdType::SetConfig;
                        c.config = updated.cfg;
                        push_ipc_from_core0(c);
                        const uint8_t actual = (res.action == ferro::CliAction::SetHoldDuty)
                            ? updated.cfg.hold_duty_pct : updated.cfg.max_duty_pct;
                        std::printf("OK: %s (%u%%)\n", res.message, static_cast<unsigned>(actual));
                    } else {
                        std::printf("ERR: state busy\n");
                    }
                    break;
                }
            }
        } else if (pos + 1 < sizeof(line)) {
            line[pos++] = static_cast<char>(ch);
        }
    }
}

}  // namespace

extern "C" void app_main(void) {
    // 1. FIRST INSTRUCTION: enforce hardware boot-safe /OE HIGH (all 32 coils OFF)
    g_app.dma.init_oe_safe_high();
    g_app.state_mtx    = xSemaphoreCreateMutex();
    g_app.ipc_prod_mtx = xSemaphoreCreateMutex();

    // 2. Load NVS settings
    ferro::drv::nvs_init();
    ferro::drv::nvs_load_settings(g_app.settings);

    // 3. Initialize I2S DMA with all-zero frames and latch 0x00000000 across all 4x 74HC595Ds
    if (g_app.dma.init_dma()) {
        g_app.safety.mark_zero_frame_latched();
    } else {
        ESP_LOGE(TAG, "DMA init failed — keeping /OE HIGH permanently");
    }

    // 4. Initialize +12 V sense ADC1 (GPIO34) and BM8563 backup RTC (GPIO21/22/23)
    g_app.adc.init();
    g_app.rtc_present = g_app.rtc.init();

    // 5. Launch Core 1 real-time drive & Core 0 safety/time/CLI tasks
    xTaskCreatePinnedToCore(core1_drive_task,      "coil_drive", 6144, nullptr, 20, nullptr,           1);
    xTaskCreatePinnedToCore(core0_safety_task,     "safety_sup", 3072, nullptr, 10, nullptr,           0);
    xTaskCreatePinnedToCore(core0_timekeeper_task, "timekeeper", 4096, nullptr,  6, &g_app.time_task_h, 0);
    xTaskCreatePinnedToCore(core0_uart_cli_task,   "uart_cli",   4096, nullptr,  4, nullptr,           0);
    if (g_app.rtc_present) {
        g_app.rtc.enable_minute_irq(g_app.time_task_h);
    }

    // 6. Start Core 0 Wi-Fi / Web UI / SNTP / OTA portal
    ferro::drv::PortalCallbacks cbs{};
    cbs.get_status_json = [](char* out, std::size_t cap) {
        if (xSemaphoreTake(g_app.state_mtx, pdMS_TO_TICKS(20)) == pdTRUE) {
            ferro::format_status_json(out, cap, g_app.last_drive, g_app.safety.status(),
                                      g_app.settings.cfg, g_app.last_utc);
            xSemaphoreGive(g_app.state_mtx);
        }
    };
    cbs.push_ipc = [](const ferro::IpcCommand& c) { push_ipc_from_core0(c); };
    cbs.get_settings = []() {
        ferro::drv::PersistedSettings copy{};
        if (xSemaphoreTake(g_app.state_mtx, pdMS_TO_TICKS(20)) == pdTRUE) {
            copy = g_app.settings;
            xSemaphoreGive(g_app.state_mtx);
        }
        return copy;
    };
    cbs.apply_settings = [](const ferro::drv::PersistedSettings& st) {
        if (xSemaphoreTake(g_app.state_mtx, pdMS_TO_TICKS(20)) == pdTRUE) {
            g_app.settings = st;
            xSemaphoreGive(g_app.state_mtx);
            ferro::drv::nvs_save_settings(st);
            g_app.tz_dirty.store(true, std::memory_order_release);
            if (g_app.time_task_h) xTaskNotifyGive(g_app.time_task_h);
            ferro::IpcCommand c{};
            c.type   = ferro::IpcCmdType::SetConfig;
            c.config = st.cfg;
            push_ipc_from_core0(c);
        }
    };
    cbs.set_estop = [](bool active) {
        if (active) {
            // Immediate synchronous hardware /OE cutoff (required before OTA flash write & on UI E-STOP)
            g_app.oe_allowed.store(false, std::memory_order_release);
            g_app.dma.set_oe_enabled(false);
        }
        if (xSemaphoreTake(g_app.state_mtx, pdMS_TO_TICKS(20)) == pdTRUE) {
            g_app.safety.set_estop(active);
            xSemaphoreGive(g_app.state_mtx);
        }
    };
    cbs.clear_faults = []() {
        if (xSemaphoreTake(g_app.state_mtx, pdMS_TO_TICKS(20)) == pdTRUE) {
            g_app.safety.try_clear_faults(now_ms());
            xSemaphoreGive(g_app.state_mtx);
        }
    };
    cbs.on_sntp_utc = [](const ferro::ClockTime& utc) {
        if (xSemaphoreTake(g_app.state_mtx, pdMS_TO_TICKS(20)) == pdTRUE) {
            g_app.pending_utc = utc;
            xSemaphoreGive(g_app.state_mtx);
            g_app.sntp_pending.store(true, std::memory_order_release);
            if (g_app.time_task_h) xTaskNotifyGive(g_app.time_task_h);
        }
    };
    g_app.portal.start(g_app.settings, cbs);

    // 7. Confirm OTA image valid once subsystems start cleanly (prevents unintended rollback)
    esp_ota_mark_app_valid_cancel_rollback();
    ESP_LOGI(TAG, "Ferrofluid Clock firmware online (Core 0=Net/Safety/Time, Core 1=20kHz DMA)");
}
#endif

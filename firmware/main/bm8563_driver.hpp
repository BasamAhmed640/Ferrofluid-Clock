#pragma once
/**
 * @file bm8563_driver.hpp
 * @brief ESP-IDF v5 I2C driver for BM8563ESA backup RTC + GPIO23 minute-tick IRQ.
 */

#include <cstdint>
#include "clock_core/bm8563_codec.hpp"

#ifdef ESP_PLATFORM
#include "driver/i2c_master.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#endif

namespace ferro::drv {

class Bm8563Driver {
public:
    Bm8563Driver() noexcept = default;
    ~Bm8563Driver();

    bool init() noexcept;
    bool read_utc(ClockTime& out) noexcept;
    bool write_utc(const ClockTime& utc) noexcept;

    // Configure BM8563 1/60 Hz countdown timer -> pulls GPIO23 ~{INT} LOW once per minute
    bool enable_minute_irq(void* notify_task_handle) noexcept;
    bool clear_irq_flag() noexcept;

private:
    bool write_regs(uint8_t start_reg, const uint8_t* data, std::size_t len) noexcept;
    bool read_regs(uint8_t start_reg, uint8_t* out, std::size_t len) noexcept;

#ifdef ESP_PLATFORM
    static void IRAM_ATTR irq_isr_handler(void* arg);
    i2c_master_bus_handle_t bus_    = nullptr;
    i2c_master_dev_handle_t dev_    = nullptr;
    TaskHandle_t            task_   = nullptr;
    SemaphoreHandle_t       io_mtx_ = nullptr;
#endif
};

}  // namespace ferro::drv

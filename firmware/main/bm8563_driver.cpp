#include "bm8563_driver.hpp"
#include "clock_core/hw_pins.hpp"

#ifdef ESP_PLATFORM
#include <array>
#include <cstring>
#include "driver/gpio.h"
#include "esp_log.h"

namespace {
constexpr const char* TAG = "bm8563";
}
#endif

namespace ferro::drv {

Bm8563Driver::~Bm8563Driver() {
#ifdef ESP_PLATFORM
    gpio_isr_handler_remove(static_cast<gpio_num_t>(hw::PIN_RTC_INT_N));
    if (dev_) i2c_master_bus_rm_device(dev_);
    if (bus_) i2c_del_master_bus(bus_);
    if (io_mtx_) {
        vSemaphoreDelete(io_mtx_);
        io_mtx_ = nullptr;
    }
#endif
}

bool Bm8563Driver::init() noexcept {
#ifdef ESP_PLATFORM
    if (!io_mtx_) {
        io_mtx_ = xSemaphoreCreateMutex();
        if (!io_mtx_) return false;
    }
    i2c_master_bus_config_t bus_cfg{};
    bus_cfg.i2c_port                     = I2C_NUM_0;
    bus_cfg.sda_io_num                   = static_cast<gpio_num_t>(hw::PIN_I2C_SDA);
    bus_cfg.scl_io_num                   = static_cast<gpio_num_t>(hw::PIN_I2C_SCL);
    bus_cfg.clk_source                   = I2C_CLK_SRC_DEFAULT;
    bus_cfg.glitch_ignore_cnt            = 7;
    bus_cfg.flags.enable_internal_pullup = false;  // External 4.7k pull-ups R_I2C_SDA / R_I2C_SCL (Sheet 4)

    if (i2c_new_master_bus(&bus_cfg, &bus_) != ESP_OK) {
        ESP_LOGE(TAG, "i2c_new_master_bus failed");
        return false;
    }

    i2c_device_config_t dev_cfg{};
    dev_cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    dev_cfg.device_address  = hw::BM8563_I2C_ADDR;
    dev_cfg.scl_speed_hz    = hw::I2C_FREQ_HZ;
    if (i2c_master_bus_add_device(bus_, &dev_cfg, &dev_) != ESP_OK) {
        ESP_LOGE(TAG, "i2c_master_bus_add_device failed");
        return false;
    }

    // Normal run mode (CTRL1=0), disable CLKOUT (CLKO is NC on Sheet 4)
    const uint8_t ctrl1  = 0x00;
    const uint8_t clkout = 0x00;
    if (!write_regs(bm8563::REG_CTRL1, &ctrl1, 1) || !write_regs(bm8563::REG_CLKOUT, &clkout, 1)) {
        ESP_LOGW(TAG, "BM8563 not responding on I2C addr 0x%02X", hw::BM8563_I2C_ADDR);
        return false;
    }
    ESP_LOGI(TAG, "BM8563ESA initialized on SDA=%d SCL=%d", hw::PIN_I2C_SDA, hw::PIN_I2C_SCL);
#endif
    return true;
}

bool Bm8563Driver::read_utc(ClockTime& out) noexcept {
    std::array<uint8_t, 7> raw{};
    if (!read_regs(bm8563::REG_VL_SECONDS, raw.data(), raw.size())) {
        out.valid = false;
        return false;
    }
    out = bm8563_decode_time(raw);
    return true;
}

bool Bm8563Driver::write_utc(const ClockTime& utc) noexcept {
    std::array<uint8_t, 7> raw{};
    if (!bm8563_encode_time(utc, raw)) {
        return false;
    }
    return write_regs(bm8563::REG_VL_SECONDS, raw.data(), raw.size());
}

#ifdef ESP_PLATFORM
void IRAM_ATTR Bm8563Driver::irq_isr_handler(void* arg) {
    auto* self = static_cast<Bm8563Driver*>(arg);
    if (self && self->task_) {
        BaseType_t woken = pdFALSE;
        vTaskNotifyGiveFromISR(self->task_, &woken);
        if (woken) portYIELD_FROM_ISR();
    }
}
#endif

bool Bm8563Driver::enable_minute_irq(void* notify_task_handle) noexcept {
#ifdef ESP_PLATFORM
    task_ = static_cast<TaskHandle_t>(notify_task_handle);
    gpio_config_t io{};
    io.pin_bit_mask = (1ULL << hw::PIN_RTC_INT_N);
    io.mode         = GPIO_MODE_INPUT;
    io.pull_up_en   = GPIO_PULLUP_DISABLE;  // External 10k pull-up R_RTC_INT (Sheet 4)
    io.pull_down_en = GPIO_PULLDOWN_DISABLE;
    io.intr_type    = GPIO_INTR_NEGEDGE;
    gpio_config(&io);
    gpio_install_isr_service(0);  // Safe if already installed (returns ESP_ERR_INVALID_STATE)
    gpio_isr_handler_add(static_cast<gpio_num_t>(hw::PIN_RTC_INT_N), irq_isr_handler, this);

    // 1/60 Hz periodic timer IRQ (paired with 1 s fallback poll in timekeeper for exact :00 rollover)
    const uint8_t timer_val  = 1u;
    const uint8_t timer_ctrl = bm8563::TIMER_EN_1_60;
    const uint8_t ctrl2      = bm8563::CTRL2_TIE;  // Clear TF, enable TIE
    return write_regs(bm8563::REG_TIMER_VAL, &timer_val, 1) &&
           write_regs(bm8563::REG_TIMER_CTRL, &timer_ctrl, 1) &&
           write_regs(bm8563::REG_CTRL2, &ctrl2, 1);
#else
    (void)notify_task_handle;
    return true;
#endif
}

bool Bm8563Driver::clear_irq_flag() noexcept {
    const uint8_t ctrl2 = bm8563::CTRL2_TIE;  // Write 0 to TF while keeping TIE enabled
    return write_regs(bm8563::REG_CTRL2, &ctrl2, 1);
}

bool Bm8563Driver::write_regs(uint8_t start_reg, const uint8_t* data, std::size_t len) noexcept {
#ifdef ESP_PLATFORM
    if (!dev_ || !data || len == 0 || len > 16) return false;
    uint8_t buf[17];
    buf[0] = start_reg;
    std::memcpy(&buf[1], data, len);
    if (io_mtx_ && xSemaphoreTake(io_mtx_, pdMS_TO_TICKS(100)) != pdTRUE) return false;
    const esp_err_t err = i2c_master_transmit(dev_, buf, len + 1u, 100);
    if (io_mtx_) xSemaphoreGive(io_mtx_);
    return err == ESP_OK;
#else
    (void)start_reg; (void)data; (void)len;
    return true;
#endif
}

bool Bm8563Driver::read_regs(uint8_t start_reg, uint8_t* out, std::size_t len) noexcept {
#ifdef ESP_PLATFORM
    if (!dev_ || !out || len == 0) return false;
    if (io_mtx_ && xSemaphoreTake(io_mtx_, pdMS_TO_TICKS(100)) != pdTRUE) return false;
    const esp_err_t err = i2c_master_transmit_receive(dev_, &start_reg, 1, out, len, 100);
    if (io_mtx_) xSemaphoreGive(io_mtx_);
    return err == ESP_OK;
#else
    (void)start_reg; (void)out; (void)len;
    return false;
#endif
}

}  // namespace ferro::drv

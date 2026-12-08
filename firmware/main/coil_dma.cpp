#include "coil_dma.hpp"
#include "clock_core/hw_pins.hpp"

#ifdef ESP_PLATFORM
#include <array>
#include <cstring>
#include "driver/gpio.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace {
constexpr const char* TAG = "coil_dma";
}
#endif

namespace ferro::drv {

CoilDmaDriver::~CoilDmaDriver() {
    set_oe_enabled(false);
#ifdef ESP_PLATFORM
    if (tx_chan_) {
        i2s_channel_disable(tx_chan_);
        i2s_del_channel(tx_chan_);
        tx_chan_ = nullptr;
    }
#endif
}

void CoilDmaDriver::init_oe_safe_high() noexcept {
    oe_enabled_.store(false, std::memory_order_release);
#ifdef ESP_PLATFORM
    gpio_config_t io{};
    io.pin_bit_mask = (1ULL << hw::PIN_SR_OE_N);
    io.mode         = GPIO_MODE_OUTPUT;
    io.pull_up_en   = GPIO_PULLUP_ENABLE;  // Reinforces external 10k pull-up R_OE_PU (Sheet 4)
    io.pull_down_en = GPIO_PULLDOWN_DISABLE;
    io.intr_type    = GPIO_INTR_DISABLE;
    gpio_config(&io);
    gpio_set_level(static_cast<gpio_num_t>(hw::PIN_SR_OE_N), 1);  // /OE HIGH = Hi-Z = ALL COILS OFF
#endif
}

bool CoilDmaDriver::init_dma() noexcept {
    // Ensure both ring buffers start 100% zeroed
    rings_[0].fill(0u);
    rings_[1].fill(0u);
    active_idx_.store(0u, std::memory_order_release);

#ifdef ESP_PLATFORM
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    chan_cfg.dma_desc_num      = 6;
    chan_cfg.dma_frame_num     = hw::PWM_SLOTS * kPeriodsPerChunk;
    chan_cfg.auto_clear        = true;  // Auto-zero TX DMA if underrun ever occurs (fail-safe OFF!)

    if (i2s_new_channel(&chan_cfg, &tx_chan_, nullptr) != ESP_OK) {
        ESP_LOGE(TAG, "i2s_new_channel failed");
        return false;
    }

    // 16-bit stereo MSB-aligned: WS = 400 kHz (1 rising edge per 32 BCLKs), BCLK = 12.8 MHz.
    // MCLK MUST use 128x (51.2 MHz) rather than the default 256x (102.4 MHz) because ESP-IDF
    // enforces sclk (160 MHz) > mclk * 1.99; 51.2 MHz gives exact 160 / 3.125 and bclk_div = 4.
    i2s_std_config_t std_cfg{};
    std_cfg.clk_cfg               = I2S_STD_CLK_DEFAULT_CONFIG(hw::SR_WS_HZ);
    std_cfg.clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_128;
    std_cfg.slot_cfg              = I2S_STD_MSB_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO);
    std_cfg.slot_cfg.ws_pol       = false;  // WS LOW during L (lower 16b), RISES -> latches 32 bits, HIGH during R
    std_cfg.gpio_cfg.mclk         = I2S_GPIO_UNUSED;
    std_cfg.gpio_cfg.bclk         = static_cast<gpio_num_t>(hw::PIN_SR_CLK);
    std_cfg.gpio_cfg.ws           = static_cast<gpio_num_t>(hw::PIN_SR_LATCH);
    std_cfg.gpio_cfg.dout         = static_cast<gpio_num_t>(hw::PIN_SR_DATA);
    std_cfg.gpio_cfg.din          = I2S_GPIO_UNUSED;
    std_cfg.gpio_cfg.invert_flags = {false, false, false};

    if (i2s_channel_init_std_mode(tx_chan_, &std_cfg) != ESP_OK) {
        ESP_LOGE(TAG, "i2s_channel_init_std_mode failed");
        i2s_del_channel(tx_chan_);
        tx_chan_ = nullptr;
        return false;
    }

    // Soften the bus edges. SRCLK (12.8 MHz), RCLK and SER run ~125 mm to four 74HC595Ds through
    // the 33R source terminations (R70-R72); ~10 mA drive instead of the 20 mA default keeps every
    // load's edge monotonic (no double-clocking) while staying far inside the 39 ns clock half-period.
    constexpr int kBusPins[] = {hw::PIN_SR_CLK, hw::PIN_SR_LATCH, hw::PIN_SR_DATA};
    for (const int pin : kBusPins) {
        gpio_set_drive_capability(static_cast<gpio_num_t>(pin), GPIO_DRIVE_CAP_1);
    }

    // Pre-load all-zero shift frames BEFORE enabling channel so 74HC595Ds latch 0x00000000
    size_t written = 0;
    chunk_.fill(0u);
    if (i2s_channel_preload_data(tx_chan_, chunk_.data(), chunk_.size() * sizeof(uint16_t), &written) != ESP_OK) {
        ESP_LOGE(TAG, "i2s_channel_preload_data failed");
        i2s_del_channel(tx_chan_);
        tx_chan_ = nullptr;
        return false;
    }

    if (i2s_channel_enable(tx_chan_) != ESP_OK) {
        ESP_LOGE(TAG, "i2s_channel_enable failed");
        i2s_del_channel(tx_chan_);
        tx_chan_ = nullptr;
        return false;
    }

    // Flush one extra zero chunk so multiple RCLK edges guarantee 0x00000000 in all 4 latches
    i2s_channel_write(tx_chan_, chunk_.data(), chunk_.size() * sizeof(uint16_t), &written, pdMS_TO_TICKS(10));
    ESP_LOGI(TAG, "I2S DMA initialized: BCLK=%lu Hz, WS=%lu Hz (zero frame latched)",
             static_cast<unsigned long>(hw::SR_BCLK_HZ),
             static_cast<unsigned long>(hw::SR_WS_HZ));
#endif
    initialized_ = true;
    return true;
}

void CoilDmaDriver::submit_frames(const PwmFrameRing& frames) noexcept {
    const uint8_t cur  = active_idx_.load(std::memory_order_relaxed);
    const uint8_t next = static_cast<uint8_t>(cur ^ 1u);
    rings_[next]       = pack_i2s_dma_ring(frames);
    active_idx_.store(next, std::memory_order_release);
    swap_count_.fetch_add(1u, std::memory_order_relaxed);
}

bool CoilDmaDriver::service_dma() noexcept {
    if (!initialized_) return false;
#ifdef ESP_PLATFORM
    const uint8_t idx = active_idx_.load(std::memory_order_acquire);
    const I2sDmaRing& src = rings_[idx];

    for (uint32_t k = 0; k < kPeriodsPerChunk; ++k) {
        std::memcpy(&chunk_[k * src.size()], src.data(), src.size() * sizeof(uint16_t));
    }
    size_t bytes_written = 0;
    const esp_err_t err = i2s_channel_write(
        tx_chan_, chunk_.data(), chunk_.size() * sizeof(uint16_t), &bytes_written, pdMS_TO_TICKS(10));
    return (err == ESP_OK && bytes_written == chunk_.size() * sizeof(uint16_t));
#else
    return true;
#endif
}

void CoilDmaDriver::set_oe_enabled(bool enable) noexcept {
    oe_enabled_.store(enable, std::memory_order_release);
#ifdef ESP_PLATFORM
    // Active LOW: level 0 enables outputs, level 1 puts all 4x 74HC595D in Hi-Z (100k pull-downs hold FETs OFF)
    gpio_set_level(static_cast<gpio_num_t>(hw::PIN_SR_OE_N), enable ? 0 : 1);
#endif
}

}  // namespace ferro::drv

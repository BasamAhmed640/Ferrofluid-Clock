#pragma once
/**
 * @file coil_dma.hpp
 * @brief ESP32 I2S-based continuous 12.8 MHz / 20 kHz shift-register DMA driver & boot-safe /OE gate.
 *
 * Pinout (hw_pins.hpp):
 *   GPIO19 = SR_DATA  (I2S DOUT -> 33R R71 -> H10 Pin 14 SER)
 *   GPIO18 = SR_CLK   (I2S BCLK -> 33R R70 -> 4x 74HC595D Pin 11 SRCLK @ 12.8 MHz)
 *   GPIO17 = SR_LATCH (I2S WS   -> 33R R72 -> 4x 74HC595D Pin 12 RCLK  @ 400 kHz rising edge)
 *   The three bus pins run at reduced (~10 mA) drive strength; see init_dma().
 *   GPIO16 = SR_OE_N  (Active LOW, external 10k pull-up -> held HIGH until zero frame latched)
 */

#include <atomic>
#include <cstdint>
#include "clock_core/pwm_composer.hpp"

#ifdef ESP_PLATFORM
#include "driver/i2s_std.h"
#include "esp_err.h"
#endif

namespace ferro::drv {

class CoilDmaDriver {
public:
    CoilDmaDriver() noexcept = default;
    ~CoilDmaDriver();

    // Step 1 (call FIRST at boot): drives GPIO16 /OE HIGH before configuring I2S DMA.
    void init_oe_safe_high() noexcept;

    // Step 2: configures I2S0 in 16-bit stereo MSB-aligned mode (WS=400 kHz, BCLK=12.8 MHz)
    // and pre-loads an all-zero frame ring so all 32 outputs latch 0x00000000 cleanly.
    bool init_dma() noexcept;

    // Update the back DMA ring buffer atomically (Core 1 calls at 1 kHz after compose_staggered_pwm).
    void submit_frames(const PwmFrameRing& frames) noexcept;

    // Push 1.000 ms (20 x 50 us PWM periods) to the I2S TX DMA channel.
    // On ESP32, i2s_channel_write blocks smoothly on DMA back-pressure, pacing Core 1
    // at an exact crystal-locked 1 kHz with zero FIFO underrun.
    bool service_dma() noexcept;

    // Gate hardware GPIO16 /OE (true -> drive LOW = coils enabled; false -> drive HIGH = all coils OFF).
    void set_oe_enabled(bool enable) noexcept;

    bool     is_oe_enabled() const noexcept { return oe_enabled_.load(std::memory_order_acquire); }
    uint32_t swap_count() const noexcept { return swap_count_.load(std::memory_order_relaxed); }

private:
    static constexpr uint32_t kPeriodsPerChunk = 20;  // 20 x 50 us = 1.000 ms per DMA write (1600 bytes)
    I2sDmaRing rings_[2]{};
    std::array<uint16_t, hw::PWM_SLOTS * 2 * kPeriodsPerChunk> chunk_{};
    std::atomic<uint8_t>  active_idx_{0};
    std::atomic<bool>     oe_enabled_{false};
    std::atomic<uint32_t> swap_count_{0};
    bool                  initialized_ = false;

#ifdef ESP_PLATFORM
    i2s_chan_handle_t tx_chan_ = nullptr;
#endif
};

}  // namespace ferro::drv

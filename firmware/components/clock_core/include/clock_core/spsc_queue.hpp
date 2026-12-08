#pragma once
/**
 * @file spsc_queue.hpp
 * @brief Lock-free Single-Producer Single-Consumer (SPSC) ring buffer for Core 0 -> Core 1 IPC.
 *
 * Wait-free on both producer (Core 0) and consumer (Core 1), zero heap allocation,
 * strict acquire/release memory ordering so Wi-Fi/Web tasks never stall 20 kHz DMA.
 */

#include <array>
#include <atomic>
#include <cstddef>

namespace ferro {

template <typename T, std::size_t CapacityPow2>
class SpscQueue {
    static_assert(CapacityPow2 >= 2 && (CapacityPow2 & (CapacityPow2 - 1)) == 0,
                  "SpscQueue capacity must be a power of 2 >= 2");

public:
    bool push(const T& item) noexcept {
        const std::size_t head = head_.load(std::memory_order_relaxed);
        const std::size_t next = (head + 1u) & kMask;
        if (next == tail_.load(std::memory_order_acquire)) {
            return false;  // Full
        }
        buf_[head] = item;
        head_.store(next, std::memory_order_release);
        return true;
    }

    bool pop(T& out) noexcept {
        const std::size_t tail = tail_.load(std::memory_order_relaxed);
        if (tail == head_.load(std::memory_order_acquire)) {
            return false;  // Empty
        }
        out = buf_[tail];
        tail_.store((tail + 1u) & kMask, std::memory_order_release);
        return true;
    }

    bool empty() const noexcept {
        return head_.load(std::memory_order_acquire) == tail_.load(std::memory_order_acquire);
    }

    std::size_t size() const noexcept {
        const std::size_t h = head_.load(std::memory_order_acquire);
        const std::size_t t = tail_.load(std::memory_order_acquire);
        return (h - t) & kMask;
    }

    static constexpr std::size_t max_items() noexcept { return CapacityPow2 - 1u; }

    void clear() noexcept {
        tail_.store(head_.load(std::memory_order_acquire), std::memory_order_release);
    }

private:
    static constexpr std::size_t kMask = CapacityPow2 - 1u;
    std::array<T, CapacityPow2> buf_{};
    alignas(64) std::atomic<std::size_t> head_{0};
    alignas(64) std::atomic<std::size_t> tail_{0};
};

}  // namespace ferro

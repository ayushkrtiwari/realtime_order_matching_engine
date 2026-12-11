#pragma once

#include <atomic>
#include <cstddef>
#include <memory>
#include <type_traits>
#include <utility>
#include <vector>

namespace ome {

/// Lock-free Single-Producer Single-Consumer (SPSC) bounded ring buffer.
/// Uses cache-line padding to prevent false sharing and acquire/release atomics.
template <typename T, std::size_t Capacity>
class SpscRingBuffer {
    static_assert(Capacity >= 2 && ((Capacity & (Capacity - 1)) == 0),
                  "SpscRingBuffer Capacity must be a power of two >= 2");
    static_assert(std::is_default_constructible_v<T>,
                  "SpscRingBuffer element type must be default constructible");

public:
    SpscRingBuffer() : buffer_(Capacity) {}

    SpscRingBuffer(const SpscRingBuffer&) = delete;
    SpscRingBuffer& operator=(const SpscRingBuffer&) = delete;

    static constexpr std::size_t capacity() noexcept { return Capacity; }

    /// Attempts to push an item from the single producer thread.
    /// Returns false if the ring buffer is full.
    bool try_push(const T& item) noexcept(std::is_nothrow_copy_assignable_v<T>) {
        const std::size_t w = write_idx_.load(std::memory_order_relaxed);
        if ((w - cached_read_idx_) >= Capacity) {
            cached_read_idx_ = read_idx_.load(std::memory_order_acquire);
            if ((w - cached_read_idx_) >= Capacity) {
                return false;
            }
        }
        buffer_[w & kMask] = item;
        write_idx_.store(w + 1, std::memory_order_release);
        return true;
    }

    /// Attempts to push an item by move from the single producer thread.
    bool try_push(T&& item) noexcept(std::is_nothrow_move_assignable_v<T>) {
        const std::size_t w = write_idx_.load(std::memory_order_relaxed);
        if ((w - cached_read_idx_) >= Capacity) {
            cached_read_idx_ = read_idx_.load(std::memory_order_acquire);
            if ((w - cached_read_idx_) >= Capacity) {
                return false;
            }
        }
        buffer_[w & kMask] = std::move(item);
        write_idx_.store(w + 1, std::memory_order_release);
        return true;
    }

    /// Attempts to pop an item from the single consumer thread.
    /// Returns false if the ring buffer is empty.
    bool try_pop(T& out) noexcept(std::is_nothrow_move_assignable_v<T>) {
        const std::size_t r = read_idx_.load(std::memory_order_relaxed);
        if (r == cached_write_idx_) {
            cached_write_idx_ = write_idx_.load(std::memory_order_acquire);
            if (r == cached_write_idx_) {
                return false;
            }
        }
        out = std::move(buffer_[r & kMask]);
        read_idx_.store(r + 1, std::memory_order_release);
        return true;
    }

    /// Approximate number of elements currently queued.
    [[nodiscard]] std::size_t size_approx() const noexcept {
        const std::size_t w = write_idx_.load(std::memory_order_acquire);
        const std::size_t r = read_idx_.load(std::memory_order_acquire);
        return w - r;
    }

    [[nodiscard]] bool empty() const noexcept {
        return size_approx() == 0;
    }

private:
    static constexpr std::size_t kMask = Capacity - 1;
    static constexpr std::size_t kCacheLineSize = 64;

    // Producer-owned cache line
    alignas(kCacheLineSize) std::atomic<std::size_t> write_idx_{0};
    std::size_t cached_read_idx_{0};

    // Consumer-owned cache line
    alignas(kCacheLineSize) std::atomic<std::size_t> read_idx_{0};
    std::size_t cached_write_idx_{0};

    // Contiguous heap-allocated ring storage (avoids stack overflow on large Capacities)
    alignas(kCacheLineSize) std::vector<T> buffer_;
};

}  // namespace ome

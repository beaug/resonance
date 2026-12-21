#pragma once
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <algorithm>

// Single-producer, single-consumer lock-free ring buffer.
// Capacity must be a power of two.
template <typename T, size_t Capacity>
class SpscRing {
    static_assert((Capacity & (Capacity - 1)) == 0, "Capacity must be a power of two");
    static constexpr size_t Mask = Capacity - 1;
    std::array<T, Capacity> buffer{};
    std::atomic<size_t> head{0};
    std::atomic<size_t> tail{0};
public:
    void clear() {
        head.store(0, std::memory_order_relaxed);
        tail.store(0, std::memory_order_relaxed);
    }

    size_t availableRead() const {
        return head.load(std::memory_order_acquire) - tail.load(std::memory_order_relaxed);
    }

    size_t availableWrite() const {
        return Capacity - (head.load(std::memory_order_relaxed) - tail.load(std::memory_order_acquire));
    }

    bool push(const T &item) {
        const size_t h = head.load(std::memory_order_relaxed);
        const size_t t = tail.load(std::memory_order_acquire);
        if (h - t >= Capacity) return false;
        buffer[h & Mask] = item;
        head.store(h + 1, std::memory_order_release);
        return true;
    }

    bool pop(T &item) {
        const size_t t = tail.load(std::memory_order_relaxed);
        const size_t h = head.load(std::memory_order_acquire);
        if (t == h) return false;
        item = buffer[t & Mask];
        tail.store(t + 1, std::memory_order_release);
        return true;
    }

    size_t pushMany(const T *src, size_t count) {
        const size_t h = head.load(std::memory_order_relaxed);
        const size_t t = tail.load(std::memory_order_acquire);
        const size_t free = Capacity - (h - t);
        const size_t n = std::min(count, free);
        const size_t pos = h & Mask;
        const size_t first = std::min(n, Capacity - pos);
        std::copy_n(src, first, buffer.data() + pos);
        if (n > first) std::copy_n(src + first, n - first, buffer.data());
        head.store(h + n, std::memory_order_release);
        return n;
    }

    size_t popMany(T *dst, size_t count) {
        const size_t t = tail.load(std::memory_order_relaxed);
        const size_t h = head.load(std::memory_order_acquire);
        const size_t avail = h - t;
        const size_t n = std::min(count, avail);
        const size_t pos = t & Mask;
        const size_t first = std::min(n, Capacity - pos);
        std::copy_n(buffer.data() + pos, first, dst);
        if (n > first) std::copy_n(buffer.data(), n - first, dst + first);
        tail.store(t + n, std::memory_order_release);
        return n;
    }

    void discard(size_t count) {
        const size_t t = tail.load(std::memory_order_relaxed);
        const size_t h = head.load(std::memory_order_acquire);
        const size_t n = std::min(count, h - t);
        tail.store(t + n, std::memory_order_release);
    }
};

struct MidiMsg {
    uint8_t size = 0;
    uint8_t data[3]{};
};

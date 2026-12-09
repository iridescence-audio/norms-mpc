// The part of moodycamel::ReaderWriterQueue crone's Tape.h uses: a bounded single-producer single-consumer queue
// with try_enqueue / try_dequeue (Tape serialises producers with its own mutex).
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <atomic>
#include <cstddef>
#include <vector>

namespace moodycamel {
template <class T> class ReaderWriterQueue {
    std::vector<T> slots_;
    size_t mask_;
    std::atomic<size_t> head_{0}, tail_{0};   // head: next to read; tail: next to write

  public:
    explicit ReaderWriterQueue(size_t capacity) {
        size_t n = 2;
        while (n < capacity + 1) n <<= 1;
        slots_.resize(n);
        mask_ = n - 1;
    }
    bool try_enqueue(const T &v) {
        const size_t t = tail_.load(std::memory_order_relaxed);
        if (((t + 1) & mask_) == head_.load(std::memory_order_acquire)) return false;
        slots_[t] = v;
        tail_.store((t + 1) & mask_, std::memory_order_release);
        return true;
    }
    bool try_dequeue(T &out) {
        const size_t h = head_.load(std::memory_order_relaxed);
        if (h == tail_.load(std::memory_order_acquire)) return false;
        out = slots_[h];
        head_.store((h + 1) & mask_, std::memory_order_release);
        return true;
    }
};
} // namespace moodycamel

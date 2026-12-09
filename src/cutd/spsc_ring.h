// cutd: single-producer single-consumer ring of trivially copyable items. Lock-free, allocation-free.
#pragma once
#include <atomic>
#include <cstddef>

template <typename T, size_t N>
class SpscRing {
    static_assert((N & (N - 1)) == 0, "capacity must be a power of two");
    T items_[N];
    std::atomic<size_t> head_{0};   // written by the producer
    std::atomic<size_t> tail_{0};   // written by the consumer
  public:
    bool push(const T &x) {   // producer only; false when full (the item is dropped)
        const size_t h = head_.load(std::memory_order_relaxed);
        if (h - tail_.load(std::memory_order_acquire) >= N) return false;
        items_[h & (N - 1)] = x;
        head_.store(h + 1, std::memory_order_release);
        return true;
    }
    bool pop(T &x) {   // consumer only
        const size_t t = tail_.load(std::memory_order_relaxed);
        if (t == head_.load(std::memory_order_acquire)) return false;
        x = items_[t & (N - 1)];
        tail_.store(t + 1, std::memory_order_release);
        return true;
    }
};

// The JACK ring buffer API crone's Tape.h uses (jack/ringbuffer.h), without JACK: one writer thread, one reader
// thread, lock-free. Like JACK's, the storage is a power of two and holds at most size - 1 bytes.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <atomic>
#include <cstddef>
#include <cstdlib>
#include <cstring>

typedef float jack_default_audio_sample_t;
#ifndef JACK_MAX_FRAMES
#define JACK_MAX_FRAMES (4294967295U)
#endif

struct jack_ringbuffer_t {
    char *buf;
    size_t size, mask;
    std::atomic<size_t> write_ptr, read_ptr;
};

inline jack_ringbuffer_t *jack_ringbuffer_create(size_t sz) {
    size_t size = 1;
    while (size < sz + 1) size <<= 1;
    auto *rb = new jack_ringbuffer_t;
    rb->buf = static_cast<char *>(std::calloc(size, 1));
    rb->size = size;
    rb->mask = size - 1;
    rb->write_ptr = 0;
    rb->read_ptr = 0;
    return rb;
}
inline void jack_ringbuffer_free(jack_ringbuffer_t *rb) {
    if (!rb) return;
    std::free(rb->buf);
    delete rb;
}
inline void jack_ringbuffer_reset(jack_ringbuffer_t *rb) {
    rb->read_ptr.store(0);
    rb->write_ptr.store(0);
}
inline size_t jack_ringbuffer_read_space(const jack_ringbuffer_t *rb) {
    const size_t w = rb->write_ptr.load(std::memory_order_acquire), r = rb->read_ptr.load(std::memory_order_acquire);
    return (w - r) & rb->mask;
}
inline size_t jack_ringbuffer_write_space(const jack_ringbuffer_t *rb) {
    const size_t w = rb->write_ptr.load(std::memory_order_acquire), r = rb->read_ptr.load(std::memory_order_acquire);
    return (r - w - 1) & rb->mask;
}
inline size_t jack_ringbuffer_read(jack_ringbuffer_t *rb, char *dest, size_t cnt) {
    const size_t avail = jack_ringbuffer_read_space(rb);
    if (cnt > avail) cnt = avail;
    const size_t r = rb->read_ptr.load(std::memory_order_relaxed) & rb->mask;
    const size_t first = cnt < rb->size - r ? cnt : rb->size - r;
    std::memcpy(dest, rb->buf + r, first);
    if (cnt > first) std::memcpy(dest + first, rb->buf, cnt - first);
    rb->read_ptr.store((r + cnt) & rb->mask, std::memory_order_release);
    return cnt;
}
inline size_t jack_ringbuffer_write(jack_ringbuffer_t *rb, const char *src, size_t cnt) {
    const size_t avail = jack_ringbuffer_write_space(rb);
    if (cnt > avail) cnt = avail;
    const size_t w = rb->write_ptr.load(std::memory_order_relaxed) & rb->mask;
    const size_t first = cnt < rb->size - w ? cnt : rb->size - w;
    std::memcpy(rb->buf + w, src, first);
    if (cnt > first) std::memcpy(rb->buf, src + first, cnt - first);
    rb->write_ptr.store((w + cnt) & rb->mask, std::memory_order_release);
    return cnt;
}

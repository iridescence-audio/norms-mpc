// cutd: norns' softcut host (crone SoftcutClient, norns 3.x) as a per-instance, JACK-free library.
// Thread rules: post*() from one control thread (or the audio thread itself); render() on the audio thread;
// popPhase() on one consumer thread. Construction and destruction off the audio thread (they allocate/free buffers).
#pragma once
#include <cstdlib>
#include <new>
#include "SoftcutClient.h"

namespace cutd {
using Id = crone::Commands::Id;
using Client = crone::SoftcutClient;

// The client is constructed in zeroed memory, as norns gets it from static storage: softcut-lib leaves some members
// uninitialised and relies on zero (SubHead::wrIdx_ is only set by setPhase(); garbage there makes the first
// recorded sample write outside the buffer). A plain `new` from recycled heap memory crashes on the first record.
inline Client *create(uint32_t sampleRate, size_t bufFrames) {
    void *mem = std::calloc(1, sizeof(Client));
    if (!mem) return nullptr;
    auto *c = new (mem) Client(bufFrames);
    if (!c->buffersOk()) { c->~Client(); std::free(mem); return nullptr; }
    c->setup(sampleRate);
    c->reset();
    return c;
}
inline void destroy(Client *c) {
    if (!c) return;
    c->~Client();
    std::free(c);
}
}

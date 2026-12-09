// alsa_hook: observe (and later redirect) the MPC app's own ALSA audio calls from inside its process.
//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The MPC app (a JUCE program) moves audio with snd_pcm_readi / snd_pcm_writei (and the non-interleaved readn /
// writen are imported too), no mmap. A plugin runs in that process, so it can point the app's import slots for
// those four functions (its GOT entries) at wrappers that measure each call and then call libasound as before.
// Nothing outside the process changes; uninstall() puts the original pointers back. The wrappers only count, time
// and look at the buffers (the probe); the plan is to let a later version substitute input samples (loopback).
//
// Safety: the plugin's code is pinned (RTLD_NODELETE) so a wrapper can never be unloaded while a thread is in it;
// a GOT page's protection is restored to what /proc/self/maps said; the real functions come from dlsym, not from
// the slots (which may still hold lazy-binding stubs).
#pragma once
#include <atomic>
#include <cstdint>
#include <string>

namespace alsahook {

struct DirStats {   // one direction (capture = read*, playback = write*)
    std::atomic<uint64_t> calls{0}, frames{0}, errors{0}, shortReturns{0};
    std::atomic<int64_t> lastReturn{0};
    std::atomic<uint32_t> maxCallUs{0}, minCallUs{0xffffffffu}, maxGapUs{0};
    std::atomic<uint64_t> lastCallNs{0};
    std::atomic<float> peak{0};   // of the samples (S32 or S16 interleaved, from the format the log thread found)
};

struct Stats {
    DirStats read, write;
    std::atomic<uint64_t> readn{0}, writen{0};      // non-interleaved calls (not expected)
    std::atomic<uint32_t> order[64];                 // first 64 calls: 1 read, 2 write (call order per period)
    std::atomic<uint32_t> orderLen{0};
    std::atomic<void *> pcmRead{nullptr}, pcmWrite{nullptr};
    std::atomic<int> readChannels{0}, writeChannels{0}, readBytes{0}, writeBytes{0};   // per sample, 0 = unknown
    // per channel, since the last log line (32-bit streams): largest |x| (1.0 = full scale) and signed extremes
    std::atomic<float> outPeak[8], inPeak[2];
    std::atomic<int32_t> outMin[8], outMax[8];
    // loopback: what Input 1,2 delivers to the app. 0 physical (untouched), 1 Main 1/2, 2 Out 3/4, 3 Out 5/6 (the
    // output channel pairs 0-1, 2-3, 4-5 of the 6-channel stream, as the period just written)
    std::atomic<int> source{0};
    std::atomic<int> delayFrames{0};        // extra delay of the loop (timing correction against MPC's compensation)
    std::atomic<uint64_t> substituted{0};   // reads whose samples came from the output
    std::atomic<uint32_t> guardTrips{0};    // times the feedback guard put the source back to physical
};

const char *sourceName(int source);

Stats &stats();

// The feedback guard: a looped signal at full scale for ~50 ms (17 periods) is taken for runaway feedback (an
// audio track monitoring its own input while it records Main 1/2) and the source goes back to physical.
//
// install the hooks (idempotent; process-wide). Returns the number of GOT slots patched (0: none found) and a
// one-line description in `what`.
int install(std::string &what);
// put the original pointers back where the slots still point at our wrappers
void uninstall();
bool installed();
// the formats of the two streams seen so far (from libasound, on the calling thread; not the audio thread)
std::string describeStreams();

} // namespace alsahook

// sch: SuperCollider's scsynth as a library driven by a host audio callback (ROADMAP S1/S2).
//
// SPDX-License-Identifier: GPL-3.0-or-later   (scsynth is GPL; the driver follows PluginCollider's SCPluginDriver)
//
// One World per instance, no audio device, no network: OSC packets go in with sch_send (World_SendPacket), audio is
// computed by sch_process from the host's callback in whole scsynth blocks (bufLength frames; the host block must
// be a multiple, true for every MPC block size with bufLength 32). scsynth's real-time memory is its own preallocated
// pool (realTimeMemoryKB); synth definitions arrive as packets (/d_recv) so no file access is needed.
//
// Threads: sch_process on the audio thread only. sch_send from any one other thread (it queues to the engine).
// scsynth runs its own non-real-time thread for asynchronous commands (/b_alloc, /d_recv, ...).
#pragma once
#include <cstddef>
#include <cstdint>

struct World;

namespace sch {

struct Options {
    double sampleRate = 44100;
    int bufLength = 32;            // scsynth block (control period)
    int inputs = 2, outputs = 2;   // hardware buses
    int realTimeMemoryKB = 8192;
    int maxNodes = 1024, maxSynthDefs = 1024, maxWireBufs = 64, numBuffers = 1024;
    int verbosity = 0;
    long seed = -1;                // >= 0: the World's random generators start from this (else from the clock)
};

World *create(const Options &o);
void destroy(World *w);
// add SynthDefs (an SCgf file's bytes) at once, without the asynchronous /d_recv round trip. Only while process() is
// not running this World (before its first block): the definitions are then there for the first commands, which
// keeps offline renders deterministic. Returns the number of definitions read.
int loadDefs(World *w, const void *scgf, size_t bytes);
// queue an OSC packet (message or bundle, raw bytes) for the engine
bool send(World *w, const void *packet, size_t bytes);
// render n frames (n % bufLength == 0); inputs/outputs: arrays of Options::inputs / ::outputs channel pointers
void process(World *w, const float *const *in, float *const *out, int n);
// replies scsynth sends (/done, /fail, /n_go, ...) for this World go here; called from scsynth's threads
typedef void (*ReplyFunc)(const char *addr, const void *packet, size_t bytes, void *user);
void setReplyHandler(World *w, ReplyFunc f, void *user);

} // namespace sch

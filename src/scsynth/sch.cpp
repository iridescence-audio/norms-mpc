// SPDX-License-Identifier: GPL-3.0-or-later
//
// scsynth driven by a host callback. The audio driver follows PluginCollider's SCPluginDriver (source/
// SCPluginDriver.cpp, Copyright (c) 2021 Pascal Gauthier, GPL-2.0-or-later, itself derived from SC_CoreAudio by
// James McCartney): per scsynth block, copy the inputs into the input buses, run the scheduled bundles that fall in
// the block at their sample offsets, World_Run, copy the touched output buses out.
#include "sch.h"

#include "SC_CoreAudio.h"
#include "SC_GraphDef.h"
#include "SC_HiddenWorld.h"
#include "SC_Prototypes.h"
#include "SC_Time.hpp"
#include "SC_TimeDLL.hpp"
#include "SC_WorldOptions.h"
#include "SC_ReplyImpl.hpp"

#include <cmath>
#include <cstring>
#include <map>
#include <mutex>
#include <vector>

// random seeds for the World's generators (World_New) and the RandSeed-less UGens: from the clock, as scsynth does,
// or a fixed sequence while create() makes a World with Options::seed >= 0 (reproducible offline renders)
static std::mutex g_seedMutex;
static int64_t g_seed = -1;
int32 server_timeseed() { return g_seed >= 0 ? (int32)(uint32_t)((uint64_t)(g_seed++) * 2654435761u + 12345u) : timeSeed(); }
int64 oscTimeNow() { return OSCTime(getTime()); }
static double hostOscTimeSeconds() { return OSCTime(getTime()) * kOSCtoSecs; }
void initializeScheduler() {}

void sc_SetDenormalFlags();

namespace {
class HostDriver : public SC_AudioDriver {
    SC_TimeDLL mDLL;

  protected:
    bool DriverSetup(int *outNumSamplesPerCallback, double *outSampleRate) override {
        *outSampleRate = mPreferredSampleRate;
        *outNumSamplesPerCallback = mPreferredHardwareBufferFrameSize;
        mDLL.Reset(mPreferredSampleRate, mPreferredHardwareBufferFrameSize, SC_TIME_DLL_BW, hostOscTimeSeconds());
        return true;
    }
    bool DriverStart() override { return true; }
    bool DriverStop() override { return true; }

  public:
    explicit HostDriver(World *w): SC_AudioDriver(w) {}

    void run(const float *const *in, float *const *out, int numSamples) {
        sc_SetDenormalFlags();
        World *world = mWorld;
        mDLL.Update(hostOscTimeSeconds());
        mFromEngine.Free();
        mToEngine.Perform();
        mOscPacketsToEngine.Perform();

        const int bufFrames = world->mBufLength, numBufs = numSamples / bufFrames;
        float *inBuses = world->mAudioBus + world->mNumOutputs * bufFrames;
        float *outBuses = world->mAudioBus;
        int32 *inTouched = world->mAudioBusTouched + world->mNumOutputs;
        int32 *outTouched = world->mAudioBusTouched;

        int64 oscTime = mOSCbuftime = mDLL.PeriodTime() * kSecondsToOSCunits + .5;
        const int64 oscInc = mOSCincrement = (mDLL.Period() / numBufs) * kSecondsToOSCunits + .5;
        mSmoothSampleRate = mDLL.SampleRate();
        const double oscToSamples = mOSCtoSamples = mSmoothSampleRate * kOSCtoSecs;

        for (int i = 0, pos = 0; i < numBufs; ++i, world->mBufCounter++, pos += bufFrames) {
            const int32 bufCounter = world->mBufCounter;
            int32 *tch = inTouched;
            for (int k = 0; k < world->mNumInputs; ++k) {
                std::memcpy(inBuses + k * bufFrames, in[k] + pos, bufFrames * sizeof(float));
                *tch++ = bufCounter;
            }
            int64 schedTime;
            const int64 nextTime = oscTime + oscInc;
            while ((schedTime = mScheduler.NextTime()) <= nextTime) {
                const float diffTime = (float)(schedTime - oscTime) * oscToSamples + 0.5f;
                const float diffTimeFloor = std::floor(diffTime);
                world->mSampleOffset = (int)diffTimeFloor;
                world->mSubsampleOffset = diffTime - diffTimeFloor;
                if (world->mSampleOffset < 0) world->mSampleOffset = 0;
                else if (world->mSampleOffset >= world->mBufLength) world->mSampleOffset = world->mBufLength - 1;
                SC_ScheduledEvent event = mScheduler.Remove();
                event.Perform();
            }
            world->mSampleOffset = 0;
            world->mSubsampleOffset = 0.0f;
            World_Run(world);
            tch = outTouched;
            for (int k = 0; k < world->mNumOutputs; ++k) {
                float *dst = out[k] + pos;
                if (*tch++ == bufCounter) std::memcpy(dst, outBuses + k * bufFrames, bufFrames * sizeof(float));
                else std::memset(dst, 0, bufFrames * sizeof(float));
            }
            oscTime = mOSCbuftime = nextTime;
        }
        mAudioSync.Signal();
    }
};

// per-World reply handler: its address travels with every packet (World_SendPacketWithContext) and comes back in
// ReplyAddress::mReplyData, so several Worlds in one process (several plugin instances) keep their replies apart
struct Replies { sch::ReplyFunc f = nullptr; void *user = nullptr; };
std::mutex g_repliesMutex;
std::map<World *, Replies *> g_replies;

void replyFunc(ReplyAddress *addr, char *msg, int size) {
    auto *r = addr ? static_cast<Replies *>(addr->mReplyData) : nullptr;
    if (r && r->f && size > 0) r->f(msg, msg, (size_t)size, r->user);
}

Replies *repliesOf(World *w) {
    std::lock_guard<std::mutex> g(g_repliesMutex);
    Replies *&r = g_replies[w];
    if (!r) r = new Replies;
    return r;
}
} // namespace

SC_AudioDriver *SC_NewAudioDriver(struct World *inWorld) { return new HostDriver(inWorld); }

// PluginCollider's static plugin loader (SC_Lib_Cintf.cpp) also names DiskIn/DiskOut (they need libsndfile, left out
// for now: NO_LIBSNDFILE) and its own JUCE UI UGens; neither is part of this build
struct InterfaceTable;
void DiskIO_Load(InterfaceTable *) {}
void DiskIO_Unload() {}
void UIUGens_Load(InterfaceTable *) {}
void UIUGens_Unload() {}

namespace sch {

World *create(const Options &o) {
    WorldOptions w;
    w.mPreferredSampleRate = (uint32)o.sampleRate;
    w.mBufLength = o.bufLength;
    w.mPreferredHardwareBufferFrameSize = o.bufLength;
    w.mNumInputBusChannels = o.inputs;
    w.mNumOutputBusChannels = o.outputs;
    w.mRealTimeMemorySize = o.realTimeMemoryKB;
    w.mMaxNodes = o.maxNodes;
    w.mMaxGraphDefs = o.maxSynthDefs;
    w.mMaxWireBufs = o.maxWireBufs;
    w.mNumBuffers = o.numBuffers;
    w.mVerbosity = o.verbosity;
    w.mLoadGraphDefs = 0;          // definitions come as /d_recv packets
    // core UGens are linked in (STATIC_PLUGINS). A plugin path, when given, is exclusive (SC_Lib_Cintf.cpp): an empty
    // one keeps scsynth from loading anything from the system's or the user's SuperCollider extension folders
    w.mUGensPluginPath = "";
    std::lock_guard<std::mutex> g(g_seedMutex);
    g_seed = o.seed >= 0 ? o.seed : -1;
    World *world = World_New(&w);
    g_seed = -1;
    return world;
}

void destroy(World *w) {
    if (!w) return;
    World_Cleanup(w, true);
    std::lock_guard<std::mutex> g(g_repliesMutex);
    auto it = g_replies.find(w);
    if (it != g_replies.end()) { delete it->second; g_replies.erase(it); }
}

int loadDefs(World *w, const void *scgf, size_t bytes) {
    if (!w || bytes < 8) return 0;
    std::vector<char> buf((const char *)scgf, (const char *)scgf + bytes);
    GraphDef *list = GraphDef_Recv(w, buf.data(), nullptr);   // /d_recv's stage 2 (parse) ...
    int n = 0;
    for (GraphDef *d = list; d; d = d->mNext) n++;
    GraphDef_Define(w, list);                                 // ... and stage 3 (install), here in one go
    return n;
}

bool send(World *w, const void *packet, size_t bytes) {
    return w && World_SendPacketWithContext(w, (int)bytes, (char *)packet, replyFunc, repliesOf(w));
}

void process(World *w, const float *const *in, float *const *out, int n) {
    static_cast<HostDriver *>(w->hw->mAudioDriver)->run(in, out, n);
}

void setReplyHandler(World *w, ReplyFunc f, void *user) { Replies *r = repliesOf(w); r->user = user; r->f = f; }

} // namespace sch

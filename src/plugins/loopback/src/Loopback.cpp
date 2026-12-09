// Loopback.cpp - internal resampling on the MPC: Input 1,2 can deliver the MPC's own output (src/loopback).
//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Source physical (default): nothing is hooked, Input 1,2 are the real inputs. Main 1/2, Out 3/4 or Out 5/6: the
// app's audio calls are hooked (alsahook) and every input read delivers the period of that output pair the app has
// just written. An audio track recording Input 1,2 then records it, one period (128 frames, 2.9 ms) behind the beat:
// the app uses the input it reads after writing period n for period n+1 and applies no latency compensation
// (measured on a Live II, 120 BPM click: +131 samples, 8 of them the sample's attack). The feedback guard
// (alsa_hook.h) can put Source back to physical.
//
// Several instances share the hook (reference-counted) and Input 1,2 (applied on change: the latest change wins; an
// instance resets only a source it set). One instance logs: on changes, and a summary every minute while looping.
// Level scales this plugin's own track (it is an insert effect like any other).
#ifndef EDITION_PUBLIC
#define EDITION_PUBLIC 0
#endif
#include "mpc_plugin.h"
#include "alsa_hook.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <mutex>
#include <string>
#include <thread>

namespace {
std::mutex g_hookMutex;
int g_hookUsers = 0;
std::atomic<void *> g_logger{nullptr};

bool acquireHook(std::string &what) {
    std::lock_guard<std::mutex> g(g_hookMutex);
    if (g_hookUsers == 0 && alsahook::install(what) <= 0) return false;
    if (g_hookUsers > 0) what = "shared with another instance";
    g_hookUsers++;
    return true;
}
void releaseHook() {
    std::lock_guard<std::mutex> g(g_hookMutex);
    if (g_hookUsers > 0 && --g_hookUsers == 0) { alsahook::stats().source.store(0); alsahook::uninstall(); }
}
} // namespace

class Loopback : public mpc::Plugin
{
    enum { kLevel, kSource, kStatus };

    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo i;
        i.name = "Loopback";
#if EDITION_PUBLIC   // the public build (build.sh's default); the personal one keeps the uid its projects use
        i.vendor = "iridescence";
        i.uniqueId = MPC_FOURCC('I', 'r', 'L', 'b');
#else
        i.vendor = "monome";
        i.uniqueId = MPC_FOURCC('N', 'r', 'L', 'b');
#endif
        i.version = 1000;
        i.isInstrument = false;
        i.numInputs = 2;
        i.numOutputs = 2;
        i.tailSamples = 0;
        return i;
    }

public:
    Loopback() : mpc::Plugin(makeInfo())
    {
        using namespace mpc;
        addParam(floatParam("level", "Level", 0.0f, 1.0f, 1.0f, "", 2));
        Param src = intParam("source", "Source", 0, 3, 0);   // Input 1,2: physical, Main 1/2, Out 3/4, Out 5/6
        src.automatable = false;
        addParam(src);
        Param st = floatParam("status", "Status", 0.0f, 1.0f, 0.0f, "", 0);
        st.automatable = false;
        addParam(st);
        worker_ = std::thread([this] { loop(); });
    }

    ~Loopback() override
    {
        quit_.store(true);
        if (worker_.joinable()) worker_.join();
        if (mine_) {
            int ours = owned_;
            if (ours > 0) alsahook::stats().source.compare_exchange_strong(ours, 0);
            void *me = this;
            g_logger.compare_exchange_strong(me, nullptr);
            releaseHook();
        }
    }

    bool formatValue(int index, float plain, std::string &out) override
    {
        if (index == kSource) { out = alsahook::sourceName((int)std::lround(plain)); return true; }
        if (index != kStatus) return false;
        std::lock_guard<std::mutex> g(statusMutex_);
        out = status_;
        return true;
    }

    void process(mpc::ProcessContext &ctx) override
    {
        const float g = get(kLevel);
        const int n = ctx.numInputs < ctx.numOutputs ? ctx.numInputs : ctx.numOutputs;
        for (int c = 0; c < n; c++)
            for (int i = 0; i < ctx.numFrames; i++) ctx.outputs[c][i] = ctx.inputs[c][i] * g;
        if (statusDirty_.exchange(false)) requestDisplayUpdate();
    }

private:
    void setStatus(const std::string &s)
    {
        { std::lock_guard<std::mutex> g(statusMutex_); if (status_ == s) return; status_ = s; }
        statusDirty_.store(true);
    }

    void loop()
    {
        using clk = std::chrono::steady_clock;
        auto next = clk::now() + std::chrono::seconds(60);
        bool described = false;
        uint32_t trips = alsahook::stats().guardTrips.load();
        uint64_t lastSub = 0;
        while (!quit_.load()) {
            alsahook::Stats &st = alsahook::stats();
            const int source = (int)std::lround(get(kSource));
            if (st.guardTrips.load() != trips) {   // the guard stopped a feedback loop: the setting follows
                trips = st.guardTrips.load();
                if (owned_ > 0 || lastParam_ > 0) {
                    owned_ = 0;
                    lastParam_ = 0;
                    setNormalised(kSource, 0.0f);
                    std::fprintf(stderr, "loopback: feedback guard: Input 1,2 back to physical\n");
                    setStatus("feedback: back to physical");
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
                    continue;
                }
            }
            const bool want = source > 0;
            if (want && !mine_) {
                std::string what;
                mine_ = acquireHook(what);
                std::fprintf(stderr, "loopback: %s\n", what.c_str());
                if (!mine_) {   // e.g. Loopback Probe still loaded
                    setStatus("off: " + what);
                    lastParam_ = source;   // do not retry every 100 ms; a new Source choice tries again
                }
                described = false;
                if (mine_) lastParam_ = 0;
            } else if (!want && mine_) {
                int ours = owned_;
                if (ours > 0) st.source.compare_exchange_strong(ours, 0);
                owned_ = 0;
                void *me = this;
                g_logger.compare_exchange_strong(me, nullptr);
                releaseHook();
                mine_ = false;
            }
            if (!mine_ && !want) lastParam_ = 0;
            if (mine_ && source != lastParam_) {   // this instance's setting changed: it takes Input 1,2
                if (source > 0) { st.source.store(source); owned_ = source; }
                else if (owned_ > 0) { int ours = owned_; st.source.compare_exchange_strong(ours, 0); owned_ = 0; }
                lastParam_ = source;
                std::fprintf(stderr, "loopback: Input 1,2 = %s\n", alsahook::sourceName(st.source.load()));
            }
            if (owned_ > 0 && st.source.load() != owned_) owned_ = 0;   // another instance took it since
            void *none = nullptr;
            if (mine_) g_logger.compare_exchange_strong(none, this);
            if (mine_ && !described && st.pcmRead.load() && st.pcmWrite.load()) {
                const std::string d = alsahook::describeStreams();
                if (g_logger.load() == this) std::fprintf(stderr, "loopback: streams %s\n", d.c_str());
                described = true;
            }
            // status: what Input 1,2 is now
            const int cur = st.source.load();
            if (!mine_ && !want) setStatus("Input 1,2: physical");
            else if (mine_) setStatus(std::string("Input 1,2: ") + alsahook::sourceName(cur) + (cur > 0 && owned_ == 0 ? " (other)" : ""));
            if (mine_ && g_logger.load() == this && clk::now() >= next) {
                next = clk::now() + std::chrono::seconds(60);
                const uint64_t sub = st.substituted.load();
                std::fprintf(stderr, "loopback: Input 1,2 = %s, delay %d frames, %llu reads looped in the last minute, read errors %llu, guard %u\n",
                             alsahook::sourceName(cur), st.delayFrames.load(), (unsigned long long)(sub - lastSub),
                             (unsigned long long)st.read.errors.load(), st.guardTrips.load());
                lastSub = sub;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }

    std::thread worker_;
    std::atomic<bool> quit_{false}, statusDirty_{false};
    bool mine_ = false;
    int owned_ = 0, lastParam_ = 0;
    std::mutex statusMutex_;
    std::string status_ = "Input 1,2: physical";
};

MPC_PLUGIN_ENTRY(Loopback)

// Norns.cpp - Milestone 3: the norns runtime (original norns Lua + native _norns + cutd softcut) as an MPC effect.
//
// SPDX-License-Identifier: GPL-3.0-or-later   (norns, softcut-lib, Coyote port)
//
// The track's audio is norns' input (ADC); the plugin's output is norns' DAC mix (monitor + softcut + engine).
// Scripts live in the plugin's own norns home, Content/home (norns/lua = the norns tree, dust/code/<script>/...).
//
// Controls (host parameters):
//   Level    P0, final output gain (harmless when the host nudges it)
//   Script   which script runs; the value text is its name; a change loads it (after 0.4 s without movement)
//   K1-K3    norns keys: on = press, off = release (K1 reaches a script only when held >= 0.25 s, as on norns)
//   E1-E3    norns encoders, relative: one Q-Link step (1/128 of the range) = one encoder step
//   Status   read-only text: booting / script name / error; with Screen on, also the pairing code and port
//
// Project state: the loaded script's norns parameters travel in the MPC project as pset text (params:write
// format) behind a header with the script name. The control thread refreshes a cached copy every 0.5 s, so a save
// never waits for Lua; after a project load the text is applied with norns' params:read once that script has run
// its init (the Script parameter, restored by the host, loads it). Buffers are not saved (as on norns).
//
//   MIDI     off by default; a gate. The plugin's own ALSA sequencer client ("norns") is always open: it subscribes,
//            next to MPC's own connections, to every hardware MIDI input (the DIN ports, USB devices; rescanned every
//            2 s) and lists each to norns as a midi device, so scripts always see the ports in their menus (a script
//            builds its device list when it loads). Device 1 is "MPC": MPC connects itself to new sequencer ports
//            (seen on the Live II), so a MIDI track routed to "norns" arrives there, and what a script sends to it
//            goes to MPC. Off: nothing passes, in or out (some scripts send to port 1 by default); switching off
//            sends All Notes Off on the devices that were sent to. On: MIDI flows. The value text shows the ports.
//   MPC Screen  on by default: the plugin's second page, SURFACE, becomes a norns surface on the MPC's own
//            touchscreen (src/overlay; ROADMAP G3/G4): the norns screen, E1-E3 dials, K1-K3 keys and a 16x8 grid,
//            multi-touch. It is drawn on a spare display plane only while the SURFACE page is open. One instance
//            per MPC can own it.
//   Files    TAPE recordings and script data (psets, sessions) are kept in <drive>/MPC Documents/<docs>/{tape,data}
//            (<docs> = norns, or norms in the public build), outside the plugin folder that an update replaces
//            (dust/audio/tape and dust/data link there). Scripts the user adds go in <docs>/code (linkUserScripts).
//            GET MORE (SURFACE > SCRIPTS, public edition): downloads scripts that can't ship with the plugin from their
//            authors' GitHub repositories into <docs>/code, as pinned in Content/getmore/get-more.tsv (commit and
//            SHA-256 of each archive; get-more.sh refuses a mismatch). New scripts are appended to the list.
//   Clock    free by default: norns keeps its own clock (as on a norns). "MPC tempo": norns' clock source becomes
//            "link", fed by the MPC: tempo and bar position follow the MPC, beat-locked waits (clock.sync) line up
//            with its bars; a looping sequence does not make norns' beats jump. "MPC + play": also the MPC's play/stop
//            as norns' transport start/stop (link start/stop sync). Free-running timers (metros, clock.sleep) never
//            follow it. Set on norns' own CLOCK parameters after each script's init, so the norns menu shows it and
//            a script can still choose; saved with the project.
//   Reverb   on by default: norns' own reverb (crone's Zita) as the script and norns' REVERB settings ask, as on a
//            norns. Off: no reverb whatever they ask, and none of its processing (saves ~2.5 % of one core);
//            for a dry signal into the MPC's own effects. Saved with the project.
//   Screen   off by default. On: the companion server (src/companion) shows norns' screen, keys and encoders in a
//            browser on the same network at http://<MPC address>:<port>/ with a 6-digit code (new each time).
//
// Threads: one control thread per instance builds the runtime (Lua boot ~130 ms on the Live II), then runs the norns
// event loop every millisecond on wall-clock time and turns host parameter changes into key/enc events by reading
// the SDK's parameter atomics (no queue shared between threads). process() only calls Runtime::process (no Lua, no
// allocation); until the runtime is ready the input passes through.

#include "mpc_plugin.h"
#include "mpc_resources.h"
#include "alsa_midi.h"
#include "companion.h"
#include "overlay.h"
#include "runtime.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstring>
#include <dirent.h>
#include <mutex>
#include <string>
#include <sys/stat.h>
#include <thread>
#include <set>
#if defined(__linux__)
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif
#include <vector>

// Edition. The public build (EDITION_PUBLIC=1, build.sh's default) is "norms" by iridescence, listed on the
// open-mpc catalogue; the personal build (EDITION=personal) keeps the identity existing projects were saved with.
// Each edition has its own uid, home link, documents folder and MIDI client, so both can sit on one MPC.
#ifndef EDITION_PUBLIC
#define EDITION_PUBLIC 0
#endif
#if EDITION_PUBLIC
static constexpr char kPluginName[] = "norms", kVendor[] = "iridescence", kDocsDir[] = "norms", kSeqClient[] = "norms";
#define NORNS_UID MPC_FOURCC('I', 'r', 'N', 'm')
#else
static constexpr char kPluginName[] = "norns", kVendor[] = "monome", kDocsDir[] = "norns", kSeqClient[] = "norns";
#define NORNS_UID MPC_FOURCC('N', 'r', 'N', 's')
#endif

#if defined(__linux__)
// the norns home as Lua sees it on the MPC (see Norns::cleanHome): no Lua pattern characters, no spaces
#if EDITION_PUBLIC
static constexpr char kNornsCleanHome[] = "/tmp/normshome";
#else
static constexpr char kNornsCleanHome[] = "/tmp/nornshome";
#endif
static constexpr bool patternSafe(const char *p, int i)
{
    return p[i] == 0 ? true
         : (p[i] == '^' || p[i] == '$' || p[i] == '(' || p[i] == ')' || p[i] == '%' || p[i] == '.' || p[i] == '[' ||
            p[i] == ']' || p[i] == '*' || p[i] == '+' || p[i] == '-' || p[i] == '?' || p[i] == ' ') ? false
         : patternSafe(p, i + 1);
}
static_assert(patternSafe(kNornsCleanHome, 0), "the norns home must not contain Lua pattern characters or spaces");
#endif

extern char **environ;

class Norns : public mpc::Plugin
{
public:
    // order = the MPC's Q-Link order outside the plugin page (blocks of four): E1 E2 E3 Mix | K1 K2 K3 Script | ...
    // (saved state is by parameter id, so the order can change between versions)
    enum Params { kE1, kE2, kE3, kMix, kK1, kK2, kK3, kScript, kLevel, kStatus, kScreen, kMidi, kOverlay, kSurfaceTag, kReverb, kClock, kNumParams };
    static constexpr int kMaxScripts = 256;   // the Script parameter is an index; projects find their script by name

    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo i;
        i.name = kPluginName;
        i.vendor = kVendor;
        i.uniqueId = NORNS_UID;
        i.version = 1000;
        i.isInstrument = false;
        i.numInputs = 2;
        i.numOutputs = 2;
        i.tailSamples = 0;
        return i;
    }

    Norns() : mpc::Plugin(makeInfo())
    {
        using namespace mpc;
        realHome_ = home_ = mpc::contentPath("home");
#if defined(__linux__)
        home_ = cleanHome(realHome_);   // norns scripts use their paths in Lua patterns: no spaces, no '-'
#endif
        linkUserScripts(realHome_);
        scanScripts();   // before the Script parameter: its default is Cranes, wherever it sorts
        scripts_.reserve(kMaxScripts);   // appended to while running (GET MORE); never reallocated
        loadMore();
        int def = 0;
        for (size_t i = 0; i < scripts_.size(); i++) if (scripts_[i].name == "cranes") def = (int)i;
        addParam(floatParam("e1", "E1", 0.0f, 1.0f, 0.5f, "", 3));
        addParam(floatParam("e2", "E2", 0.0f, 1.0f, 0.5f, "", 3));
        addParam(floatParam("e3", "E3", 0.0f, 1.0f, 0.5f, "", 3));
        addParam(floatParam("mix", "Mix", 0.0f, 1.0f, 1.0f, "", 2));   // 0 = the input untouched, 1 = norns only
        addParam(boolParam("k1", "K1", false));
        addParam(boolParam("k2", "K2", false));
        addParam(boolParam("k3", "K3", false));
        addParam(intParam("script", "Script", 0, kMaxScripts - 1, def));
        addParam(floatParam("level", "Level", 0.0f, 1.0f, 1.0f, "", 2));
        Param st = floatParam("status", "Status", 0.0f, 1.0f, 0.0f, "", 0);
        st.automatable = false;
        addParam(st);
        Param scr = boolParam("screen", "Screen", false);
        scr.automatable = false;
        addParam(scr);
        Param mid = boolParam("midi", "MIDI", false);
        mid.automatable = false;
        addParam(mid);
        Param ovl = boolParam("mpcscreen", "MPC Screen", true);
        ovl.automatable = false;
        addParam(ovl);
        Param tag = floatParam("surface", "Surface", 0.0f, 1.0f, 0.0f, "", 0);   // on the SURFACE page only (skin_post.py)
        tag.automatable = false;
        addParam(tag);
        Param rev = boolParam("reverb", "Reverb", true);   // after the others: projects keep their parameter indices
        rev.automatable = false;
        addParam(rev);
        Param clk = intParam("clock", "Clock", 0, 2, 0);   // 0 free, 1 MPC tempo, 2 MPC tempo + play/stop
        clk.automatable = false;
        addParam(clk);
        if (numParams() != kNumParams) mpc::log("norns: parameter count mismatch");
        control_ = std::thread([this] { controlLoop(); });
    }

    ~Norns() override
    {
        int me = instanceId_;
        g_surfaceWanted.compare_exchange_strong(me, 0);   // nobody's page is shown any more: the next one may claim it
        quit_.store(true, std::memory_order_release);
        if (control_.joinable()) control_.join();   // the runtime (Lua, disk worker) is destroyed on that thread
        { std::lock_guard<std::mutex> g(moreMutex_); moreQueue_.clear(); }
        moreCv_.notify_all();
        if (const pid_t c = moreChild_.load()) kill(-c, SIGTERM);   // a download in progress: its whole process group
        if (moreWorker_.joinable()) moreWorker_.join();
    }

    // Project state, version 2 (version 1 still loads):
    //   "nornsrt-state 2\n" "script: <name>\n" "pset <bytes>\n"<pset text> "softcut <bytes>\n"<ledger text>
    //   "buffers <rate> <n0> <n1>\n" then n0 + n1 int16 samples (little endian): each buffer from frame 0 to its last
    //   non-silent sample. Built on the host's (UI) thread at save time; the runtime is kept alive meanwhile with the
    //   same handshake as the audio thread (inProcess_ / live_).
    void saveExtraState(std::vector<uint8_t> &out) override
    {
        std::string script, pset;
        {
            std::lock_guard<std::mutex> g(stateMutex_);
            if (statePending_.load(std::memory_order_acquire)) { out.assign(pendingState_.begin(), pendingState_.end()); return; }
            script = cachedScript_; pset = cachedPset_;
        }
        out.clear();
        if (script.empty()) return;
        auto put = [&](const std::string &s) { out.insert(out.end(), s.begin(), s.end()); };
        put(kHeader2); put("script: " + script + "\n");
        put("pset " + std::to_string(pset.size()) + "\n"); put(pset);
        inProcess_.fetch_add(1);   // keeps the runtime alive (retire() waits for 0)
        nornsrt::Runtime *rt = live_.load();
        if (rt && rt->softcut()) {
            const std::string cut = rt->softcutState();
            put("softcut " + std::to_string(cut.size()) + "\n"); put(cut);
            crone::SoftcutClient *c = rt->softcut();
            const size_t frames = c->bufferFrames();
            size_t used[2] = {0, 0};
            for (int b = 0; b < 2; b++) {
                const float *d = c->bufferData(b);
                size_t n = frames;
                while (n > 0 && d[n - 1] == 0.f) n--;
                used[b] = n;
            }
            put("buffers 44100 " + std::to_string(used[0]) + " " + std::to_string(used[1]) + "\n");
            const size_t at = out.size();
            out.resize(at + 2 * (used[0] + used[1]));
            uint8_t *w = out.data() + at;
            for (int b = 0; b < 2; b++) {
                const float *d = c->bufferData(b);
                for (size_t i = 0; i < used[b]; i++) {
                    float x = d[i] * 32767.f;
                    x = x > 32767.f ? 32767.f : x < -32767.f ? -32767.f : x;
                    const int16_t v = (int16_t)std::lrint(x);
                    *w++ = (uint8_t)(v & 0xff); *w++ = (uint8_t)((uint16_t)v >> 8);
                }
            }
        }
        inProcess_.fetch_sub(1);
    }

    void loadExtraState(const uint8_t *data, size_t size) override
    {
        std::string raw((const char *)data, size);
        if (raw.compare(0, kHeader.size(), kHeader) != 0 && raw.compare(0, kHeader2.size(), kHeader2) != 0) return;
        std::lock_guard<std::mutex> g(stateMutex_);
        pendingState_.swap(raw);   // a save before it is applied returns it unchanged
        statePending_.store(true, std::memory_order_release);
    }

    struct SavedState { std::string script, pset, softcut; size_t n[2] = {0, 0}; size_t pcmAt = 0; bool ok = false; };
    static SavedState parseState(const std::string &raw)
    {
        SavedState st;
        auto line = [&](size_t &p, std::string &out) {
            const size_t e = raw.find('\n', p);
            if (e == std::string::npos) return false;
            out = raw.substr(p, e - p); p = e + 1; return true;
        };
        size_t p = 0;
        std::string l;
        if (!line(p, l)) return st;
        const bool v2 = l + "\n" == kHeader2;
        if (!v2 && l + "\n" != kHeader) return st;
        if (!line(p, l) || l.compare(0, 8, "script: ") != 0) return st;
        st.script = l.substr(8);
        if (!v2) { st.pset = raw.substr(p); st.ok = true; return st; }
        auto block = [&](const char *tag, std::string &out) {
            std::string h;
            const size_t save = p;
            if (!line(p, h) || h.compare(0, std::strlen(tag) + 1, std::string(tag) + " ") != 0) { p = save; return false; }
            const size_t len = (size_t)std::strtoull(h.c_str() + std::strlen(tag) + 1, nullptr, 10);
            if (p + len > raw.size()) return false;
            out = raw.substr(p, len); p += len; return true;
        };
        if (!block("pset", st.pset)) return st;
        st.ok = true;
        if (!block("softcut", st.softcut)) return st;
        std::string h;
        unsigned long long rate = 0, n0 = 0, n1 = 0;
        if (line(p, h) && std::sscanf(h.c_str(), "buffers %llu %llu %llu", &rate, &n0, &n1) == 3 && p + 2 * (n0 + n1) <= raw.size()) {
            st.n[0] = (size_t)n0; st.n[1] = (size_t)n1; st.pcmAt = p;
        }
        return st;
    }

    bool formatValue(int index, float plain, std::string &out) override
    {
        if (index == kSurfaceTag) {   // MPC is building this instance's SURFACE page: the surface follows it
            if (g_surfaceWanted.exchange(instanceId_) != instanceId_) surfaceClaimed_.store(true);
            out = "";
            return true;
        }
        if (index == kScript) {
            int i = (int)std::lround(plain);
            std::lock_guard<std::mutex> g(scriptsMutex_);   // the control thread appends (GET MORE)
            out = (i >= 0 && i < (int)scripts_.size()) ? scripts_[(size_t)i].name : std::string("-");
            return true;
        }
        if (index == kClock) {
            const int m = (int)std::lround(plain);
            out = m == 1 ? "MPC tempo" : m == 2 ? "MPC + play" : "free";
            return true;
        }
        if (index == kOverlay) {
            std::lock_guard<std::mutex> g(statusMutex_);
            out = plain < 0.5f ? std::string("off") : overlayInfo_.empty() ? std::string("on") : overlayInfo_;
            return true;
        }
        if (index == kMidi) {
            const int n = midiCount_.load(std::memory_order_relaxed);
            const std::string ports = n < 0 ? std::string("no ALSA") : std::to_string(n) + (n == 1 ? " port" : " ports");
            out = plain < 0.5f ? "off (" + ports + ")" : "on (" + ports + ")";
            return true;
        }
        if (index == kStatus || index == kScreen) {
            std::lock_guard<std::mutex> g(statusMutex_);
            if (index == kScreen) out = screenInfo_.empty() ? std::string(plain >= 0.5f ? "starting" : "off") : screenInfo_;
            else out = screenInfo_.empty() ? status_ : screenInfo_ + " | " + status_;   // code first: the MPC cuts long text
            return true;
        }
        return false;
    }

    // The MPC's transport, read in every audio block (Clock setting): tempo, song position, play state, bar length.
    // The song position becomes a beat line = position + a whole number of bars: when the position jumps while
    // playing (a looping sequence wrapping, a relocation, and on the MPC every tempo change, seen in the device log),
    // the offset takes the jump rounded to whole bars, so a loop of whole bars carries on seamlessly and anything
    // else keeps norns on the MPC's bar grid. Play/stop edges are counted. Published with a sequence lock for the
    // control thread, which maps it onto its own (audio-time) clock.
    struct TransportSnap { double frame = 0, bpm = 120, beat = 0, ppq = 0, barLen = 4; bool valid = false, playing = false; uint32_t starts = 0, stops = 0; };
    void readTransport(const mpc::ProcessContext &ctx)
    {
        const mpc::Transport &tr = ctx.transport;
        const double frame = (double)audioFrames_.load(std::memory_order_relaxed);
        TransportSnap s = tpLocal_;
        s.frame = frame;
        s.valid = tr.tempoValid && tr.bpm > 1;
        if (s.valid) s.bpm = tr.bpm;
        if (tr.timeSigNumerator > 0 && tr.timeSigDenominator > 0) s.barLen = tr.timeSigNumerator * 4.0 / tr.timeSigDenominator;
        const bool playing = s.valid && tr.playing && tr.ppqValid;
        if (playing) {
            if (tpLocal_.playing) {
                const double pred = tpLocal_.ppq + (frame - tpLocal_.frame) / 44100.0 * tpLocal_.bpm / 60.0;
                if (std::fabs(tr.ppqPos - pred) > 0.05) {
                    const double cont = tpWrapOffset_ + (pred - tr.ppqPos);   // the offset that would keep the beat line smooth
                    tpWrapOffset_ = s.barLen * std::round(cont / s.barLen);   // ... to whole bars: stay on the MPC's grid
                    tpJumps_.fetch_add(1, std::memory_order_relaxed);
                }
            } else s.starts++;
            s.ppq = tr.ppqPos;
            s.beat = tr.ppqPos + tpWrapOffset_;
        } else if (tpLocal_.playing) {
            s.stops++;
        }
        if (!playing && tpLocal_.playing) {   // stopped: the beat line continues from where it was
            s.beat = tpLocal_.beat + (frame - tpLocal_.frame) / 44100.0 * tpLocal_.bpm / 60.0;
        }
        s.playing = playing;
        tpLocal_ = s;
        tpSeq_.fetch_add(1, std::memory_order_acq_rel);   // odd: writing
        tpShared_[0].store(s.frame, std::memory_order_relaxed); tpShared_[1].store(s.bpm, std::memory_order_relaxed);
        tpShared_[2].store(s.beat, std::memory_order_relaxed); tpShared_[3].store(s.ppq, std::memory_order_relaxed);
        tpShared_[4].store(s.barLen, std::memory_order_relaxed);
        tpFlags_.store((s.valid ? 1u : 0u) | (s.playing ? 2u : 0u), std::memory_order_relaxed);
        tpStarts_.store(s.starts, std::memory_order_relaxed); tpStops_.store(s.stops, std::memory_order_relaxed);
        tpSeq_.fetch_add(1, std::memory_order_acq_rel);   // even: done
        tpRawPpq_.store(tr.ppqValid ? tr.ppqPos : -1, std::memory_order_relaxed);
        tpRawFlags_.store((tr.playing ? 1u : 0u) | (tr.tempoValid ? 2u : 0u) | (tr.ppqValid ? 4u : 0u) | (tr.recording ? 8u : 0u) | (tr.cycling ? 16u : 0u), std::memory_order_relaxed);
    }
    bool takeTransport(TransportSnap &s) const
    {
        for (int tries = 0; tries < 8; tries++) {
            const uint32_t a = tpSeq_.load(std::memory_order_acquire);
            if (a & 1u) continue;
            s.frame = tpShared_[0].load(std::memory_order_relaxed); s.bpm = tpShared_[1].load(std::memory_order_relaxed);
            s.beat = tpShared_[2].load(std::memory_order_relaxed); s.ppq = tpShared_[3].load(std::memory_order_relaxed);
            s.barLen = tpShared_[4].load(std::memory_order_relaxed);
            const uint32_t f = tpFlags_.load(std::memory_order_relaxed);
            s.valid = (f & 1u) != 0; s.playing = (f & 2u) != 0;
            s.starts = tpStarts_.load(std::memory_order_relaxed); s.stops = tpStops_.load(std::memory_order_relaxed);
            if (tpSeq_.load(std::memory_order_acquire) == a) return true;
        }
        return false;
    }

    void process(mpc::ProcessContext &ctx) override
    {
        const int n = ctx.numFrames;
        // diagnostics (how the host drives us): relaxed counters read by the control thread's log line
        dCalls_.fetch_add(1, std::memory_order_relaxed);
        dFrames_.fetch_add((uint64_t)(n > 0 ? n : 0), std::memory_order_relaxed);
        if (n > dMaxBlock_.load(std::memory_order_relaxed)) dMaxBlock_.store(n, std::memory_order_relaxed);
        if (n < dMinBlock_.load(std::memory_order_relaxed)) dMinBlock_.store(n, std::memory_order_relaxed);
        if (ctx.numInputs < 2 || ctx.numOutputs < 2) { dBadIo_.fetch_add(1, std::memory_order_relaxed); return; }
        if (ctx.inputs[0] == ctx.outputs[0]) dInPlace_.fetch_add(1, std::memory_order_relaxed);
        const bool canMix = n <= kDryFrames;   // the dry copy (in place, the runtime overwrites the input)
        if (canMix)
            for (int c = 0; c < 2; c++) std::memcpy(dry_[c], ctx.inputs[c], sizeof(float) * (size_t)n);
        {
            double e = 0;
            for (int i = 0; i < n; i++) e += (double)ctx.inputs[0][i] * ctx.inputs[0][i] + (double)ctx.inputs[1][i] * ctx.inputs[1][i];
            dInEnergy_.store(dInEnergy_.load(std::memory_order_relaxed) + e, std::memory_order_relaxed);
        }
        readTransport(ctx);
        audioFrames_.fetch_add((uint64_t)n, std::memory_order_relaxed);   // the control clock follows this
        inProcess_.fetch_add(1);   // seq_cst: pairs with live_ below (Dekker)
        nornsrt::Runtime *rt = live_.load();
        if (rt) {
            rt->setReverbAllowed(get(kReverb) >= 0.5f);
            for (int done = 0; done < n; done += 2048) {
                const int m = std::min(2048, n - done);
                rt->process(ctx.inputs[0] + done, ctx.inputs[1] + done, ctx.outputs[0] + done, ctx.outputs[1] + done, m);
            }
        }
        inProcess_.fetch_sub(1);
        if (rt) {
            // norns' converter clips at full scale; so does its output here (a runaway feedback patch, e.g. an overdub
            // looper with no decay, would otherwise hand the MPC 20x full scale). NaN becomes silence.
            for (int c = 0; c < 2; c++)
                for (int i = 0; i < n; i++) {
                    const float x = ctx.outputs[c][i];
                    ctx.outputs[c][i] = x > 1.f ? 1.f : x < -1.f ? -1.f : (x == x ? x : 0.f);
                }
        }
        {
            double e = 0;
            for (int i = 0; i < n; i++) e += (double)ctx.outputs[0][i] * ctx.outputs[0][i] + (double)ctx.outputs[1][i] * ctx.outputs[1][i];
            dRtEnergy_.store(dRtEnergy_.load(std::memory_order_relaxed) + e, std::memory_order_relaxed);
        }
        if (!rt) {   // no runtime yet: pass the input through (out of place too; in place it already is the output)
            for (int c = 0; c < 2; c++)
                if (ctx.outputs[c] != ctx.inputs[c]) std::memcpy(ctx.outputs[c], ctx.inputs[c], sizeof(float) * (size_t)n);
        }
        // Mix (smoothed, ~10 ms) between the dry input and norns, then Level
        const float g = get(kLevel), mixTarget = get(kMix);
        if (canMix) {
            float m = mixNow_;
            for (int i = 0; i < n; i++) {
                m += (mixTarget - m) * 0.0023f;
                ctx.outputs[0][i] = (dry_[0][i] * (1.f - m) + ctx.outputs[0][i] * m) * g;
                ctx.outputs[1][i] = (dry_[1][i] * (1.f - m) + ctx.outputs[1][i] * m) * g;
            }
            mixNow_ = m;
        } else {
            for (int c = 0; c < 2; c++)
                for (int i = 0; i < n; i++) ctx.outputs[c][i] *= g;
        }
        {
            double e = 0;
            for (int i = 0; i < n; i++) e += (double)ctx.outputs[0][i] * ctx.outputs[0][i] + (double)ctx.outputs[1][i] * ctx.outputs[1][i];
            dOutEnergy_.store(dOutEnergy_.load(std::memory_order_relaxed) + e, std::memory_order_relaxed);
        }
        if (statusDirty_.exchange(false, std::memory_order_acq_rel)) requestDisplayUpdate();
    }

private:
    struct Script { std::string name, path; int bufExp = 22; bool core = false; };

    void setScreenInfo(const std::string &s)
    {
        {
            std::lock_guard<std::mutex> g(statusMutex_);
            if (s == screenInfo_) return;
            screenInfo_ = s;
        }
        statusDirty_.store(true, std::memory_order_release);
    }

    void setStatus(const std::string &s)
    {
        {
            std::lock_guard<std::mutex> g(statusMutex_);
            if (s == status_) return;
            status_ = s;
        }
        statusDirty_.store(true, std::memory_order_release);
    }

    // the scripts in dust/code/<dir>: <dir>/<dir>.lua, or (studies) every top-level .lua in the folder
    void scanFolder(const std::string &code, const std::string &dir, std::vector<Script> &found) const
    {
        std::string base = code + "/" + dir, main = base + "/" + dir + ".lua";
        struct stat st;
        if (stat(main.c_str(), &st) == 0) { found.push_back({dir, main}); return; }
        if (DIR *s = opendir(base.c_str())) {
            while (auto *f = readdir(s)) {
                std::string n = f->d_name;
                if (n.size() > 4 && n.compare(n.size() - 4, 4, ".lua") == 0) found.push_back({dir + "/" + n.substr(0, n.size() - 4), base + "/" + n});
            }
            closedir(s);
        }
    }

    // dust/code/<dir>/<dir>.lua, sorted by name (studies: every top-level .lua in the folder)
    void scanScripts()
    {
        std::vector<Script> found;
        const std::string code = home_ + "/dust/code";
        if (DIR *d = opendir(code.c_str())) {
            while (auto *e = readdir(d)) {
                std::string dir = e->d_name;
                if (dir[0] == '.') continue;
                scanFolder(code, dir, found);
            }
            closedir(d);
        }
        sortScripts(found);
        if (found.size() > kMaxScripts) found.resize(kMaxScripts);
        applyScriptLists(found);
        scripts_ = found;
    }

    static void sortScripts(std::vector<Script> &found)
    {
        // case-insensitive, so "HiSwing" sits among the h's (the SURFACE list's A-Z index relies on it)
        auto lower = [](std::string x) { for (auto &c : x) c = (char)std::tolower((unsigned char)c); return x; };
        std::sort(found.begin(), found.end(), [&](const Script &a, const Script &b) {
            const std::string la = lower(a.name), lb = lower(b.name);
            return la != lb ? la < lb : a.name < b.name;
        });
    }

    // buffer sizes and the CORE group, from the lists in the norns home
    void applyScriptLists(std::vector<Script> &found) const
    {
        // buffer sizes: Content/home/nornsrt-buffers.txt, "<name or folder> <log2 frames>", default 22 (95 s)
        if (FILE *f = std::fopen((home_ + "/nornsrt-buffers.txt").c_str(), "r")) {
            char line[256];
            while (std::fgets(line, sizeof line, f)) {
                char name[200]; int e = 0;
                if (line[0] == '#' || std::sscanf(line, "%199s %d", name, &e) != 2 || e < 20 || e > 24) continue;
                for (auto &sc : found)
                    if (sc.name == name || sc.name.compare(0, std::strlen(name) + 1, std::string(name) + "/") == 0) sc.bufExp = e;
            }
            std::fclose(f);
        }
        // CORE group of the SURFACE list: Content/home/nornsrt-core.txt, one script folder per line
        if (FILE *f = std::fopen((home_ + "/nornsrt-core.txt").c_str(), "r")) {
            char line[256];
            while (std::fgets(line, sizeof line, f)) {
                char name[200];
                if (line[0] == '#' || std::sscanf(line, "%199s", name) != 1) continue;
                for (auto &sc : found)
                    if (sc.name == name || sc.name.compare(0, std::strlen(name) + 1, std::string(name) + "/") == 0) sc.core = true;
            }
            std::fclose(f);
        }
    }

    // help for a script: Content/home/nornsrt-help/<name>.txt (curated, '/' in the name as '_'), else the comment
    // block at the top of the script, which is what norns shows as the script's preview
    std::vector<std::string> scriptHelp(int index) const
    {
        std::vector<std::string> lines = scriptHelpText(index);
        // norns has no shift button: scripts mean "hold K1" (on the SURFACE keys, or the K1 switch on the NORNS page)
        for (auto &ln : lines) {
            std::string lo = ln;
            for (auto &c : lo) c = (char)std::tolower((unsigned char)c);
            if (lo.find("shift") != std::string::npos) {
                lines.insert(lines.begin(), {"SHIFT = HOLD K1: hold it a moment, then use the other key or encoder", ""});
                break;
            }
        }
        return lines;
    }

    std::vector<std::string> scriptHelpText(int index) const
    {
        std::vector<std::string> lines;
        if (index < 0 || index >= (int)scripts_.size()) return lines;
        std::string name = scripts_[(size_t)index].name;
        std::replace(name.begin(), name.end(), '/', '_');
        char buf[512];
        if (FILE *f = std::fopen((home_ + "/nornsrt-help/" + name + ".txt").c_str(), "r")) {
            while (std::fgets(buf, sizeof buf, f) && lines.size() < 400) {
                std::string x(buf);
                while (!x.empty() && (x.back() == '\n' || x.back() == '\r')) x.pop_back();
                lines.push_back(x);
            }
            std::fclose(f);
            return lines;
        }
        if (FILE *f = std::fopen(scripts_[(size_t)index].path.c_str(), "r")) {
            bool started = false;
            while (std::fgets(buf, sizeof buf, f) && lines.size() < 200) {
                std::string x(buf);
                while (!x.empty() && (x.back() == '\n' || x.back() == '\r')) x.pop_back();
                if (x.compare(0, 2, "--") != 0) { if (started || !x.empty()) break; continue; }
                started = true;
                x.erase(0, 2);
                if (!x.empty() && x[0] == ' ') x.erase(0, 1);
                lines.push_back(x);
            }
            std::fclose(f);
        }
        return lines;
    }

    // An update replaces the whole plugin folder, so what norns writes for the user lives outside it, on the same
    // drive: <drive>/MPC Documents/norns/tape (TAPE recordings, also reachable from MPC's browser) and .../data
    // (psets, script data). dust/audio/tape and dust/data become links there. Only where the plugin sits in a
    // "VST2 Plugins" folder (the MPC); a folder that already holds files is left as it is.
#if defined(__linux__)
    // The plugin folder is ".../VST2 Plugins/monome - VST - norns/Content/home": spaces and '-'. norns and scripts
    // build Lua patterns and shell commands from _path (e.g. nb's debug.getinfo(1).source:match("@?"..
    // _path.code.."(.*/)"), where '-' is a pattern operator), so norns gets a clean path to the same folder:
    // /tmp/nornshome, a link made at each start (tmpfs). No Lua pattern character may appear in it (0.18.1-0.19.1
    // used /tmp/norns-home, whose '-' still broke nb: hs010, tetra, thorns failed to load on the MPC).
    static std::string cleanHome(const std::string &real)
    {
        const char *link = kNornsCleanHome;
        char buf[4096];
        const ssize_t n = readlink(link, buf, sizeof buf - 1);
        if (n > 0) { buf[n] = 0; if (real == buf) return link; }
        unlink(link);
        if (symlink(real.c_str(), link) == 0) return link;
        mpc::log("norns: could not make /tmp/nornshome; using the plugin folder's path");
        return real;
    }
#endif
    static std::string docsPath(const std::string &home, size_t at, const std::string &sub)
    {
        return home.substr(0, at) + "/MPC Documents/" + kDocsDir + "/" + sub;
    }
    static void makeDirs(const std::string &path)
    {
        for (size_t i = 1; i <= path.size(); i++)
            if (i == path.size() || path[i] == '/') mkdir(path.substr(0, i).c_str(), 0755);
    }
    // Scripts the user installs: <drive>/MPC Documents/<docs>/code/<script>/ (outside the plugin folder, so updates
    // keep them), each linked into dust/code under its own name, where norns' include() and _path.code expect it.
    // A bundled script of the same name wins; links whose folder was deleted are removed. Runs before scanScripts.
    static void linkUserScripts(const std::string &home)
    {
        const size_t at = home.find("/VST2 Plugins/");
        if (at == std::string::npos) return;
        const std::string src = docsPath(home, at, "code"), code = home + "/dust/code";
        makeDirs(src);
        makeDirs(code);
        if (DIR *d = opendir(code.c_str())) {   // stale links into the user folder
            while (auto *e = readdir(d)) {
                const std::string link = code + "/" + e->d_name;
                char buf[4096];
                const ssize_t n = readlink(link.c_str(), buf, sizeof buf - 1);
                if (n <= 0) continue;
                buf[n] = 0;
                struct stat st;
                if (std::string(buf).compare(0, src.size() + 1, src + "/") == 0 && stat(link.c_str(), &st) != 0) unlink(link.c_str());
            }
            closedir(d);
        }
        if (DIR *d = opendir(src.c_str())) {
            while (auto *e = readdir(d)) {
                const std::string name = e->d_name, target = src + "/" + name, link = code + "/" + name;
                struct stat st;
                if (name[0] == '.' || stat(target.c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) continue;
                if (lstat(link.c_str(), &st) == 0) continue;   // bundled, or already linked
                if (symlink(target.c_str(), link.c_str()) != 0) mpc::log(("norns: could not link script " + name).c_str());
            }
            closedir(d);
        }
    }
    static void keepOutside(const std::string &home, const std::string &rel, const std::string &sub)
    {
        const size_t at = home.find("/VST2 Plugins/");
        if (at == std::string::npos) return;
        const std::string target = docsPath(home, at, sub), link = home + "/" + rel;
        makeDirs(target);
        for (size_t i = home.size() + 1; i < link.size(); i++)   // the link's parents (empty folders are not packaged)
            if (link[i] == '/') mkdir(link.substr(0, i).c_str(), 0755);
        struct stat st;
        if (lstat(link.c_str(), &st) == 0) {
            if (S_ISLNK(st.st_mode)) return;
            if (!S_ISDIR(st.st_mode) || rmdir(link.c_str()) != 0) { mpc::log(("norns: kept " + link).c_str()); return; }
        }
        if (symlink(target.c_str(), link.c_str()) != 0) mpc::log(("norns: could not link " + link).c_str());
    }

    // ------------------------------------------------------------------------------------------------ GET MORE
    // Scripts that can't ship with the plugin (no licence), downloaded on request from their authors' repositories
    // by Content/getmore/get-more.sh, as pinned in get-more.tsv (tools/gen-get-more.py). One download at a time per
    // MPC process, on a worker thread; the control thread shows the states and appends what arrives to the list.
    struct More { std::string name; std::vector<std::string> needs; uint8_t state = overlay::Surface::MoreAvailable; };
    struct MoreDone { std::string name; int rc; std::string msg; };

    void loadMore()
    {
        const size_t at = realHome_.find("/VST2 Plugins/");
        if (at == std::string::npos) return;   // only on the MPC: the user's code folder is on the plugin's drive
        const std::string dir = mpc::contentPath("getmore");
        FILE *f = std::fopen((dir + "/get-more.tsv").c_str(), "r");
        if (!f) return;   // the personal edition bundles these scripts
        char line[1024];
        while (std::fgets(line, sizeof line, f)) {
            std::vector<std::string> c(1);
            for (const char *q = line; *q && *q != '\n' && *q != '\r'; q++) { if (*q == '\t') c.emplace_back(); else c.back() += *q; }
            if (c.size() >= 2 && c[0] == "get") {
                bool seen = false;
                for (auto &m : more_) seen |= m.name == c[1];
                if (!seen) more_.push_back({c[1], {}});
            } else if (c.size() >= 3 && c[0] == "needs")
                for (auto &m : more_) if (m.name == c[1]) m.needs.push_back(c[2]);
        }
        std::fclose(f);
        auto lower = [](std::string x) { for (auto &ch : x) ch = (char)std::tolower((unsigned char)ch); return x; };
        std::sort(more_.begin(), more_.end(), [&](const More &a, const More &b) { return lower(a.name) < lower(b.name); });
        moreList_ = dir + "/get-more.tsv";
        moreScript_ = dir + "/get-more.sh";
        moreCode_ = docsPath(realHome_, at, "code");
        moreInstalledFromDisk();
        std::fprintf(stderr, "norms: GET MORE: %zu scripts, into %s\n", more_.size(), moreCode_.c_str());
    }

    void moreInstalledFromDisk()
    {
        for (auto &m : more_) {
            struct stat st;
            const bool there = stat((moreCode_ + "/" + m.name).c_str(), &st) == 0 && S_ISDIR(st.st_mode);
            if (there) m.state = overlay::Surface::MoreInstalled;
            else if (m.state == overlay::Surface::MoreInstalled) m.state = overlay::Surface::MoreAvailable;
        }
    }

    void morePush(overlay::Surface &surface)
    {
        if (!surface.running() || more_.empty()) return;
        std::vector<std::string> names;
        std::vector<uint8_t> states;
        for (auto &m : more_) { names.push_back(m.name); states.push_back(m.state); }
        surface.setMore(names, states, moreStatus_);
    }

    void moreEnqueue(size_t i, int depth = 0)
    {
        More &m = more_[i];
        if (m.state == overlay::Surface::MoreInstalled || m.state == overlay::Surface::MoreBusy || depth > 4) return;
        for (auto &d : m.needs)   // a library it needs comes first
            for (size_t k = 0; k < more_.size(); k++) if (more_[k].name == d) moreEnqueue(k, depth + 1);
        m.state = overlay::Surface::MoreBusy;
        { std::lock_guard<std::mutex> g(moreMutex_); moreQueue_.push_back(m.name); }
        moreCv_.notify_one();
        if (!moreWorker_.joinable()) moreWorker_ = std::thread([this] { moreLoop(); });
    }

    // a tap on GET MORE: n = entry (-1 = GET ALL). An entry that is there is played; otherwise it is downloaded
    void moreTap(int n, overlay::Surface &surface)
    {
        if (n < 0) {
            int queued = 0;
            for (size_t i = 0; i < more_.size(); i++)
                if (more_[i].state == overlay::Surface::MoreAvailable || more_[i].state == overlay::Surface::MoreFailed) { moreEnqueue(i); queued++; }
            moreStatus_ = queued ? "getting " + std::to_string(queued) + " scripts: this takes a few minutes" : "all of them are here";
        } else if (n < (int)more_.size()) {
            More &m = more_[(size_t)n];
            if (m.state == overlay::Surface::MoreInstalled) {
                int idx = -1;
                for (size_t i = 0; i < scripts_.size() && idx < 0; i++)
                    if (scripts_[i].name == m.name || scripts_[i].name.compare(0, m.name.size() + 1, m.name + "/") == 0) idx = (int)i;
                if (idx >= 0) { setNormalised(kScript, (float)idx / (float)(kMaxScripts - 1)); statusDirty_.store(true); }
                else moreStatus_ = m.name + " is a library for other scripts";
            } else if (m.state != overlay::Surface::MoreBusy) {
                moreEnqueue((size_t)n);
                moreStatus_ = "getting " + m.name;
            }
        }
        morePush(surface);
    }

    // results from the worker, and scripts another instance installed: states, status line, the script list
    void moreSync(overlay::Surface &surface)
    {
        if (more_.empty()) return;
        std::vector<MoreDone> done;
        std::string busy;
        size_t left = 0;
        {
            std::lock_guard<std::mutex> g(moreMutex_);
            done.swap(moreDone_);
            busy = moreBusyName_;
            left = moreQueue_.size();
        }
        const int installs = g_installs.load();
        if (done.empty() && busy == moreShownBusy_ && installs == moreSeenInstalls_) return;
        for (auto &d : done) {
            for (auto &m : more_)
                if (m.name == d.name) m.state = d.rc == 0 ? overlay::Surface::MoreInstalled : overlay::Surface::MoreFailed;
            const char *why = d.rc == 2 ? "download failed (network?)" : d.rc == 3 ? "refused: the download did not match"
                            : d.rc == 4 ? "could not write to the drive" : "failed";
            moreStatus_ = d.rc == 0 ? d.name + " is here: tap it to play" : d.name + ": " + why;
            std::fprintf(stderr, "norms: get more %s: %s\n", d.name.c_str(), d.rc == 0 ? "installed" : d.msg.c_str());
        }
        if (installs != moreSeenInstalls_) {
            moreSeenInstalls_ = installs;
            refreshScripts(surface);
            moreInstalledFromDisk();
        }
        if (!busy.empty()) moreStatus_ = "getting " + busy + (left ? " (" + std::to_string(left) + " more)" : "");
        moreShownBusy_ = busy;
        morePush(surface);
    }

    // new folders in the user's code folder: linked into dust/code and appended to the script list (indices of the
    // scripts already listed stay as they are: the Script parameter is an index)
    void refreshScripts(overlay::Surface &surface)
    {
        linkUserScripts(realHome_);
        std::set<std::string> have;
        for (auto &s : scripts_) have.insert(s.name.substr(0, s.name.find('/')));
        std::vector<Script> add;
        const std::string code = home_ + "/dust/code";
        if (DIR *d = opendir(code.c_str())) {
            while (auto *e = readdir(d)) {
                const std::string dir = e->d_name;
                if (dir[0] != '.' && !have.count(dir)) scanFolder(code, dir, add);
            }
            closedir(d);
        }
        if (add.empty()) return;
        sortScripts(add);
        applyScriptLists(add);
        {
            std::lock_guard<std::mutex> g(scriptsMutex_);
            for (auto &s : add) if (scripts_.size() < kMaxScripts) scripts_.push_back(s);
        }
        std::fprintf(stderr, "norms: %zu new script(s) listed\n", add.size());
        if (surface.running()) {
            std::vector<std::string> names;
            std::vector<bool> core;
            for (auto &sc : scripts_) { names.push_back(sc.name); core.push_back(sc.core); }
            surface.setScripts(names, core);
        }
    }

    void moreLoop()   // worker thread
    {
        for (;;) {
            std::string name;
            {
                std::unique_lock<std::mutex> g(moreMutex_);
                moreCv_.wait(g, [&] { return quit_.load() || !moreQueue_.empty(); });
                if (quit_.load()) return;
                name = moreQueue_.front();
                moreQueue_.pop_front();
                moreBusyName_ = name;
            }
            std::string msg;
            int rc;
            {
                std::lock_guard<std::mutex> one(g_fetchMutex);   // one download per MPC process (instances share it)
                rc = quit_.load() ? 9 : runGetMore(name, msg);
            }
            if (rc == 0) g_installs.fetch_add(1);
            std::lock_guard<std::mutex> g(moreMutex_);
            moreDone_.push_back({name, rc, msg});
            moreBusyName_.clear();
        }
    }

    // get-more.sh for one script, in its own process group (so quitting can stop it and its wget), output to a log
    // that goes to the journal afterwards. Returns its exit status (0 = installed).
    int runGetMore(const std::string &name, std::string &msg)
    {
        const std::string log = "/tmp/norms-get-" + std::to_string(instanceId_) + ".log";
        posix_spawn_file_actions_t fa;
        posix_spawn_file_actions_init(&fa);
        posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
        posix_spawn_file_actions_addopen(&fa, 1, log.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
        posix_spawn_file_actions_adddup2(&fa, 1, 2);
        posix_spawnattr_t sa;
        posix_spawnattr_init(&sa);
        sigset_t none, def;
        sigemptyset(&none);
        sigemptyset(&def);
        for (int s : {SIGPIPE, SIGCHLD, SIGTERM, SIGINT, SIGHUP, SIGALRM}) sigaddset(&def, s);
        posix_spawnattr_setsigmask(&sa, &none);
        posix_spawnattr_setsigdefault(&sa, &def);
        posix_spawnattr_setpgroup(&sa, 0);
        posix_spawnattr_setflags(&sa, POSIX_SPAWN_SETPGROUP | POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF);
        const char *argv[] = {"/bin/sh", moreScript_.c_str(), moreList_.c_str(), name.c_str(), moreCode_.c_str(), "/tmp", nullptr};
        pid_t pid = 0;
        const int e = posix_spawn(&pid, "/bin/sh", &fa, &sa, (char *const *)argv, environ);
        posix_spawn_file_actions_destroy(&fa);
        posix_spawnattr_destroy(&sa);
        if (e != 0) { msg = "could not start get-more.sh"; return 9; }
        moreChild_.store(pid);
        int status = 0;
        pid_t w;
        while ((w = waitpid(pid, &status, 0)) < 0 && errno == EINTR) {}
        moreChild_.store(0);
        int rc = w == pid && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
        if (FILE *f = std::fopen(log.c_str(), "r")) {
            char line[512];
            while (std::fgets(line, sizeof line, f)) {
                std::string x(line);
                while (!x.empty() && (x.back() == '\n' || x.back() == '\r')) x.pop_back();
                if (x.empty()) continue;
                std::fprintf(stderr, "norms: get-more %s: %s\n", name.c_str(), x.c_str());
                msg = x;
            }
            std::fclose(f);
        }
        unlink(log.c_str());
        if (rc < 0) {   // the status was taken by someone else (SIGCHLD ignored or reaped by the host): judge by the result
            struct stat st;
            rc = stat((moreCode_ + "/" + name).c_str(), &st) == 0 ? 0 : 9;
        }
        return rc;
    }

    void controlLoop()
    {
        keepOutside(realHome_, "dust/audio/tape", "tape");
        keepOutside(realHome_, "dust/data", "data");
        using clk = std::chrono::steady_clock;
#if defined(__linux__)
        setpriority(PRIO_PROCESS, (id_t)syscall(SYS_gettid), 5);   // control thread below the audio threads
#endif
        setStatus("booting");
        // a runtime per buffer size: scripts that address longer loops (manifest) get a runtime with bigger buffers
        auto makeRuntime = [&](int exp) -> nornsrt::Runtime * {
            nornsrt::Options o;
            o.home = home_;
            o.sampleRate = 44100;
            o.bufFrames = (size_t)1 << exp;   // per buffer; two buffers
            o.log = stderr;                   // MPC's journal
            auto *r = new nornsrt::Runtime(o);
            if (!r->boot()) { setStatus("boot failed: " + r->lastError().substr(0, 40)); delete r; return nullptr; }
            return r;
        };
        auto retire = [&](nornsrt::Runtime *r) {   // audio passes through while there is no runtime
            live_.store(nullptr);
            while (inProcess_.load() != 0) std::this_thread::yield();
            delete r;
        };
        const int first = (int)std::lround(get(kScript));
        int bufExp = first >= 0 && first < (int)scripts_.size() ? scripts_[(size_t)first].bufExp : 22;
        // control clock: audio time (samples processed / rate) while the host calls process(), so metros and clocks
        // stay locked to the audio even when the host renders faster or slower than real time (bounce, export);
        // when the host stops calling process(), wall time carries on from where audio time stopped
        uint64_t lastFrames = audioFrames_.load(std::memory_order_relaxed);
        double clockT = 0;
        auto lastWall = clk::now();
        auto now = [&] {
            const uint64_t f = audioFrames_.load(std::memory_order_relaxed);
            const auto w = clk::now();
            if (f != lastFrames) { clockT += (double)(f - lastFrames) / 44100.0; lastFrames = f; }
            else if (std::chrono::duration<double>(w - lastWall).count() > 0.05) clockT += std::chrono::duration<double>(w - lastWall).count();
            else return clockT;   // audio may just be between two blocks
            lastWall = w;
            return clockT;
        };
        nornsrt::Runtime *rt = makeRuntime(bufExp);
        if (!rt && bufExp != 22) rt = makeRuntime(bufExp = 22);
        if (!rt) {
            while (!quit_.load(std::memory_order_acquire)) std::this_thread::sleep_for(std::chrono::milliseconds(20));
            return;
        }
        live_.store(rt, std::memory_order_release);

        int loaded = -1;
        int clockApplied = -1, clockFor = -1;   // Clock setting last applied, and to which script
        const auto diagStart = clk::now();
        auto diagLast = diagStart;
        double loadedAt = 0, nextCache = 0, pendingSince = -1;
        int wanted = -1;
        double wantedSince = 0;
        float lastKey[3] = {0, 0, 0}, lastEnc[3] = {get(kE1), get(kE2), get(kE3)}, encRest[3] = {0, 0, 0};
        companion::Server server;   // lives on this thread; stopped before the runtime is destroyed
        alsamidi::Seq seq;          // likewise; closing it removes its ports and subscriptions
        struct MidiDev { alsamidi::Port port; int id = 0; bool sent = false; };
        bool midiGateWas = false;
        std::vector<MidiDev> midiDevs;   // ids in the current runtime
        double nextMidiScan = 0;
        std::vector<nornsrt::Runtime::MidiOut> midiOut;
        auto midiAttachAll = [&] {   // (re)register the connected devices with a runtime
            for (auto &d : midiDevs) d.id = rt->addMidi(d.port.name);
        };
        std::vector<companion::Input> inputs;
        uint8_t frame[128 * 64];
        uint32_t offered = 0, offeredGrid = 0;
        overlay::Surface surface;   // on this thread; stopped before the runtime goes
        std::vector<overlay::Event> touchEvents;
        double overlayRetry = 0;
        std::string lastSurfaceError;
        auto setOverlayInfo = [&](const std::string &s) {   // only a change asks MPC to redraw (a redraw rebuilds the page)
            { std::lock_guard<std::mutex> g(statusMutex_); if (overlayInfo_ == s) return; overlayInfo_ = s; }
            statusDirty_.store(true, std::memory_order_release);
        };
        if (scripts_.empty()) setStatus(std::string("no scripts: copy them to MPC Documents/") + kDocsDir + "/code");

        while (!quit_.load(std::memory_order_acquire)) {
            const double t = now();
            // script selection, debounced so a Q-Link sweep does not load every script on the way
            int sel = (int)std::lround(get(kScript));
            if (sel != wanted) { wanted = sel; wantedSince = t; }
            if (wanted != loaded && t - wantedSince > 0.4 && wanted >= 0 && wanted < (int)scripts_.size()) {
                if (scripts_[(size_t)wanted].bufExp != bufExp) {   // new buffer size: a fresh runtime
                    setStatus("buffers for " + scripts_[(size_t)wanted].name);
                    retire(rt);
                    rt = makeRuntime(bufExp = scripts_[(size_t)wanted].bufExp);
                    if (!rt) rt = makeRuntime(bufExp = 22);
                    if (!rt) { while (!quit_.load(std::memory_order_acquire)) std::this_thread::sleep_for(std::chrono::milliseconds(20)); return; }
                    live_.store(rt, std::memory_order_release);
                    if (server.running() || surface.running()) rt->addGrid();
                    midiAttachAll();
                    offered = offeredGrid = 0;
                    std::fprintf(stderr, "norns: runtime rebuilt with 2 x 2^%d frames for %s\n", bufExp, scripts_[(size_t)wanted].name.c_str());
                }
                setStatus("loading " + scripts_[(size_t)wanted].name);
                const long errs = rt->errorCount();
                rt->load(scripts_[(size_t)wanted].path);
                loaded = wanted;
                loadedAt = t;
                if (surface.running()) surface.setHelp(scriptHelp(loaded));
                rt->step(now());
                setStatus(rt->errorCount() > errs ? "error: " + rt->lastError().substr(0, 40) : scripts_[(size_t)loaded].name);
            }
            // diagnostics line in the journal: every 2 s for the first 10 minutes, then every minute
            {
                const auto w = clk::now();
                const double since = std::chrono::duration<double>(w - diagStart).count();
                if (std::chrono::duration<double>(w - diagLast).count() >= (since < 600 ? 2.0 : 60.0)) {
                    const double dt = std::chrono::duration<double>(w - diagLast).count();
                    diagLast = w;
                    const uint64_t calls = dCalls_.exchange(0), frames = dFrames_.exchange(0);
                    const int mx = dMaxBlock_.exchange(0), mn = dMinBlock_.exchange(1 << 30);
                    const uint64_t inPlace = dInPlace_.exchange(0), badIo = dBadIo_.exchange(0);
                    const double ei = dInEnergy_.exchange(0), er = dRtEnergy_.exchange(0), eo = dOutEnergy_.exchange(0);
                    auto rms = [&](double e) { return frames ? std::sqrt(e / (2.0 * (double)frames)) : 0.0; };
                    std::fprintf(stderr, "norns: diag %.1fs calls %llu frames %llu (%.0f/s) block %d-%d inplace %llu badio %llu "
                                         "rms in %.4f runtime %.4f out %.4f level %.2f script %s\n",
                                 dt, (unsigned long long)calls, (unsigned long long)frames, frames / dt, calls ? mn : 0, mx,
                                 (unsigned long long)inPlace, (unsigned long long)badIo, rms(ei), rms(er), rms(eo), get(kLevel),
                                 loaded >= 0 ? scripts_[(size_t)loaded].name.c_str() : "-");
                    TransportSnap tp;
                    if (takeTransport(tp))   // what the MPC reports (ROADMAP H11): raw flags, position, tempo, edges, jumps
                        std::fprintf(stderr, "norns: transport valid %d playing %d bpm %.2f ppq %.3f raw-ppq %.3f flags %u beat %.3f bar %.2f starts %u stops %u jumps %u clock %d\n",
                                     (int)tp.valid, (int)tp.playing, tp.bpm, tp.ppq, tpRawPpq_.load(std::memory_order_relaxed),
                                     tpRawFlags_.load(std::memory_order_relaxed), tp.beat, tp.barLen, tp.starts, tp.stops,
                                     tpJumps_.load(std::memory_order_relaxed), (int)std::lround(get(kClock)));
                }
            }
            // project state: apply a loaded one once its script has run init; otherwise keep the cache fresh
            if (statePending_.load(std::memory_order_acquire)) {
                if (pendingSince < 0) pendingSince = t;
                std::string raw;
                { std::lock_guard<std::mutex> g(stateMutex_); raw = pendingState_; }
                const SavedState st = parseState(raw);
                const std::string name = st.ok ? st.script : "";
                // the Script parameter is an index; the state names the script, so a project still finds its script
                // when the bundled list has changed: select it by name
                int byName = -1;
                for (size_t i = 0; i < scripts_.size(); i++) if (scripts_[i].name == name) byName = (int)i;
                if (byName >= 0 && (int)std::lround(get(kScript)) != byName) {
                    setNormalised(kScript, (float)byName / (float)(kMaxScripts - 1));
                    statusDirty_.store(true, std::memory_order_release);
                }
                if (loaded >= 0 && scripts_[(size_t)loaded].name == name && wanted == loaded && t - loadedAt >= 0.5) {
                    const bool ok = rt->applyParamsState(st.pset);
                    // the recorded audio and the voices' settings, after the script's own parameters
                    size_t restored = 0;
                    if (st.pcmAt && rt->softcut()) {
                        crone::SoftcutClient *c = rt->softcut();
                        const uint8_t *q = (const uint8_t *)raw.data() + st.pcmAt;
                        for (int b = 0; b < 2; b++) {
                            float *d = c->bufferData(b);
                            const size_t n = std::min(st.n[b], c->bufferFrames());
                            for (size_t i = 0; i < n; i++) d[i] = (float)(int16_t)(q[2 * i] | q[2 * i + 1] << 8) / 32767.f;
                            q += 2 * st.n[b];
                            restored += n;
                        }
                    }
                    if (!st.softcut.empty()) rt->restoreSoftcut(st.softcut);
                    std::fprintf(stderr, "norns: project state for %s %s (%.1f s of buffer audio)\n", name.c_str(), ok ? "applied" : "failed",
                                 restored / 44100.0);
                    if (!ok) setStatus("error: project state not applied");
                    statePending_.store(false, std::memory_order_release); pendingSince = -1;
                } else if (t - pendingSince > 15) {   // its script never came (missing, or another was chosen)
                    std::fprintf(stderr, "norns: project state for %s dropped\n", name.c_str());
                    statePending_.store(false, std::memory_order_release); pendingSince = -1;
                }
            } else if (loaded >= 0 && t >= nextCache && t - loadedAt >= 1.0) {
                nextCache = t + 0.5;
                std::string pset = rt->paramsState();
                std::lock_guard<std::mutex> g(stateMutex_);
                cachedScript_ = scripts_[(size_t)loaded].name;
                cachedPset_.swap(pset);
            }
            // keys
            for (int k = 0; k < 3; k++) {
                float v = get(kK1 + k);
                if (v != lastKey[k]) { lastKey[k] = v; rt->key(k + 1, v >= 0.5f ? 1 : 0); }
            }
            // encoders: absolute host value -> relative steps (1/128 of the range per step), remainder kept
            for (int e = 0; e < 3; e++) {
                float v = get(kE1 + e);
                float d = (v - lastEnc[e]) * 128.f + encRest[e];
                lastEnc[e] = v;
                int steps = (int)std::trunc(d);
                encRest[e] = d - steps;
                if (steps != 0) rt->enc(e + 1, steps);
                // endless: once a knob has moved away from the middle, put its parameter back there, so a Q-Link
                // never reaches an end (norns encoders are relative; the position means nothing)
                if (std::fabs(v - 0.5f) > 0.1f) { setNormalised(kE1 + e, 0.5f); lastEnc[e] = 0.5f; statusDirty_.store(true, std::memory_order_release); }
            }
            // companion screen server: started and stopped here (bind/close are quick), never on the audio thread
            const bool wantScreen = get(kScreen) >= 0.5f;
            if (wantScreen && !server.running()) {
                if (server.start(5800, 16)) {
                    rt->addGrid();   // the page's grid appears to scripts as a plugged-in grid (stays until unload)
                    const std::string addr = companion::Server::localAddress();
                    char info[64];
                    std::snprintf(info, sizeof info, "%s :%d", server.code().c_str(), server.port());
                    setScreenInfo(info);
                    std::fprintf(stderr, "norns: screen at http://%s:%d/ code %s\n", addr.empty() ? "<MPC address>" : addr.c_str(), server.port(), server.code().c_str());
                    offered = 0; offeredGrid = 0;
                } else setScreenInfo("screen: " + server.lastError());
            } else if (!wantScreen && server.running()) {
                server.stop();
                setScreenInfo("");
            }
            // MIDI: the plugin's own sequencer client, always open (ports listed to norns), polled on this thread;
            // the MIDI switch gates the traffic
            const bool wantMidi = get(kMidi) >= 0.5f;
            if (!wantMidi && midiGateWas) {   // gate closing: no notes left hanging on what was played
                for (auto &d : midiDevs)
                    if (d.sent)
                        for (int ch = 0; ch < 16; ch++) {
                            const uint8_t off[3] = {(uint8_t)(0xB0 | ch), 123, 0};
                            if (d.port.client < 0) seq.sendSubscribers(off, 3); else seq.send(d.port, off, 3);
                        }
                for (auto &d : midiDevs) d.sent = false;
                statusDirty_.store(true);
            }
            if (wantMidi != midiGateWas) statusDirty_.store(true);
            midiGateWas = wantMidi;
            if (!seq.isOpen() && t >= nextMidiScan) {
                if (!seq.open(kSeqClient)) { midiCount_.store(-1); nextMidiScan = t + 5; std::fprintf(stderr, "norns: midi: %s\n", seq.error().c_str()); }
                else {
                    nextMidiScan = t;
                    midiDevs.push_back({alsamidi::Port{-1, -1, "MPC"}, rt->addMidi("MPC")});   // anything not hardware
                }
            }
            if (seq.isOpen()) {
                if (t >= nextMidiScan) {   // hot-plug: new hardware inputs every 2 s (devices that leave stay listed)
                    nextMidiScan = t + 2;
                    for (auto &p : seq.hardwareInputs()) {
                        bool known = false;
                        for (auto &d : midiDevs) known |= d.port.client == p.client && d.port.port == p.port;
                        if (known || midiDevs.size() >= 8 || !seq.connect(p)) continue;
                        midiDevs.push_back({p, rt->addMidi(p.name)});
                        std::fprintf(stderr, "norns: midi device %d:%d %s\n", p.client, p.port, p.name.c_str());
                    }
                    if ((int)midiDevs.size() != midiCount_.load()) { midiCount_.store((int)midiDevs.size()); statusDirty_.store(true); }
                }
                seq.poll([&](int c, int p, const uint8_t *b, size_t n) {
                    int id = midiDevs.empty() ? 0 : midiDevs[0].id;   // not a hardware input: the MPC device
                    for (auto &d : midiDevs) if (d.port.client == c && d.port.port == p) id = d.id;
                    if (id && wantMidi) rt->midiIn(id, b, n);   // drained either way
                });
            }
            midiOut.clear();
            rt->takeMidiOut(midiOut);   // drained even with MIDI off, so it never grows
            if (seq.isOpen() && wantMidi)
                for (auto &m : midiOut)
                    for (auto &d : midiDevs)
                        if (d.id == m.id) {
                            if (d.port.client < 0) seq.sendSubscribers(m.bytes.data(), m.bytes.size());
                            else seq.send(d.port, m.bytes.data(), m.bytes.size());
                            d.sent = true;
                        }
            // the norns surface on the MPC's own touchscreen (SURFACE page). One surface per MPC: it belongs to the
            // instance whose SURFACE page MPC built last (g_surfaceWanted, set in formatValue); the first instance
            // takes it while nobody has asked
            {
                int none = 0;
                if (get(kOverlay) >= 0.5f) g_surfaceWanted.compare_exchange_strong(none, instanceId_);
            }
            const bool mine = g_surfaceWanted.load() == instanceId_;
            const bool wantOverlay = get(kOverlay) >= 0.5f && mine;
            if (surface.running() && !mine) {   // another instance's page was opened: hand over
                touchEvents.clear();
                surface.releaseHeld(touchEvents);
                for (auto &e : touchEvents) {
                    if (e.kind == overlay::Event::Key) rt->key(e.n, e.v);
                    else if (e.kind == overlay::Event::Grid) rt->gridKey(e.n, e.y, e.v);
                }
                surface.stop();
                setOverlayInfo("other instance");
                std::fprintf(stderr, "norns[%d]: surface handed to instance %d\n", instanceId_, g_surfaceWanted.load());
            }
            if (surfaceClaimed_.exchange(false)) { overlayRetry = 0; std::fprintf(stderr, "norns[%d]: SURFACE page opened\n", instanceId_); }
            if (get(kOverlay) >= 0.5f && !mine && !surface.running()) setOverlayInfo("other instance");
            if (wantOverlay && !surface.running() && t >= overlayRetry) {
                if (surface.start()) {
                    std::vector<std::string> names;
                    std::vector<bool> core;
                    for (auto &sc : scripts_) { names.push_back(sc.name); core.push_back(sc.core); }
                    surface.setScripts(names, core);
                    surface.setHelp(scriptHelp(loaded));
                    morePush(surface);
                    rt->addGrid(); setOverlayInfo(""); lastSurfaceError.clear();
                    std::fprintf(stderr, "norns[%d]: surface ready on the MPC display\n", instanceId_); }
                else {
                    // the previous owner may still be letting go (it does so within a loop): retry soon, quietly
                    overlayRetry = t + 0.05;
                    if (surface.error() != lastSurfaceError) {
                        lastSurfaceError = surface.error();
                        setOverlayInfo(surface.error());
                        std::fprintf(stderr, "norns[%d]: MPC surface: %s\n", instanceId_, surface.error().c_str());
                    }
                }
            } else if (!wantOverlay && surface.running()) { surface.stop(); setOverlayInfo(""); }
            if (surface.running()) {
                const uint32_t pc = rt->screen().frame(frame);
                uint8_t gl[128];
                const uint32_t gc = rt->gridFrame(gl);
                touchEvents.clear();
                surface.setCurrent(loaded);
                surface.setGridMode(rt->gridUsed(), touchEvents);   // grid layout only for scripts that use a grid
                surface.tick(t, frame, pc, gl, gc, touchEvents);
                for (auto &e : touchEvents) {
                    if (e.kind == overlay::Event::Script) {   // the SURFACE script list: same path as turning Script
                        if (e.n >= 0 && e.n < (int)scripts_.size()) { setNormalised(kScript, (float)e.n / (float)(kMaxScripts - 1)); statusDirty_.store(true); }
                    } else if (e.kind == overlay::Event::Fetch) moreTap(e.n, surface);
                    else if (e.kind == overlay::Event::Key) rt->key(e.n, e.v);
                    else if (e.kind == overlay::Event::Enc) rt->enc(e.n, e.v);
                    else rt->gridKey(e.n, e.y, e.v);
                }
            }
            moreSync(surface);   // GET MORE downloads finished (here or in another instance)
            if (server.running()) {
                const uint32_t pc = rt->screen().frame(frame);
                if (pc != offered) { offered = pc; server.offerFrame(frame, pc); }
                inputs.clear();
                server.takeInput(inputs);
                for (auto &e : inputs) {
                    if (e.kind == companion::Input::Key) rt->key(e.n, e.v);
                    else if (e.kind == companion::Input::Enc) rt->enc(e.n, e.v);
                    else rt->gridKey(e.n, e.y, e.v);
                }
                uint8_t gl[128];
                const uint32_t gc = rt->gridFrame(gl);
                if (gc != offeredGrid) { offeredGrid = gc; server.offerGrid(gl, gc); }
            }
            const long errsBefore = rt->errorCount();
            // Clock: the MPC's transport as norns' "link" clock source (Runtime::setHostClock), the plugin's setting
            // applied once each script has run its init and whenever it changes
            {
                TransportSnap tp;
                if (takeTransport(tp)) {
                    nornsrt::Runtime::HostClock h;
                    h.valid = tp.valid; h.playing = tp.playing; h.bpm = tp.bpm; h.ppq = tp.ppq;
                    h.starts = tp.starts; h.stops = tp.stops; h.barLen = tp.barLen;
                    const double ahead = ((double)lastFrames - tp.frame) / 44100.0 * tp.bpm / 60.0;   // to the control clock's now
                    h.beat = tp.beat + (ahead > 0 && ahead < 1 ? ahead : 0);
                    if (tp.playing) h.ppq += (ahead > 0 && ahead < 1 ? ahead : 0);
                    rt->setHostClock(h);
                }
                const int mode = (int)std::lround(get(kClock));
                if (loaded >= 0 && t - loadedAt >= 0.6 && (mode != clockApplied || clockFor != loaded)) {
                    if (mode != 0 || clockApplied > 0) rt->applyClockFollow(mode);   // free: only undo our own choice
                    clockApplied = mode; clockFor = loaded;
                }
            }
            rt->step(t);
            if (rt->errorCount() > errsBefore && loaded >= 0) setStatus("error: " + rt->lastError().substr(0, 40));
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        server.stop();
        surface.stop();
        seq.close();
        retire(rt);   // waits until no process() call still holds the pointer, then destroys Lua, disk worker, buffers
    }

    std::string home_, realHome_;   // the norns home as norns sees it, and the plugin folder it is in
    std::vector<Script> scripts_;   // written in the constructor; appended on the control thread (GET MORE, under scriptsMutex_)
    std::thread control_;
    // GET MORE (control thread unless noted)
    std::vector<More> more_;
    std::string moreList_, moreScript_, moreCode_, moreStatus_ = "tap GET: it comes from its author's GitHub", moreShownBusy_;
    int moreSeenInstalls_ = 0;
    std::mutex moreMutex_;                 // with the worker: queue, results, what it is doing
    std::condition_variable moreCv_;
    std::deque<std::string> moreQueue_;
    std::vector<MoreDone> moreDone_;
    std::string moreBusyName_;
    std::thread moreWorker_;
    std::atomic<pid_t> moreChild_{0};
    inline static std::mutex g_fetchMutex;           // process-wide: one download at a time
    inline static std::atomic<int> g_installs{0};    // process-wide: scripts installed, so every instance rescans
    std::mutex scriptsMutex_;              // scripts_: appended on the control thread, read by formatValue
    std::atomic<bool> quit_{false};
    std::atomic<nornsrt::Runtime *> live_{nullptr};
    std::atomic<int> inProcess_{0};
    std::atomic<uint64_t> audioFrames_{0};
    TransportSnap tpLocal_;           // audio thread only
    double tpWrapOffset_ = 0;         // audio thread only
    std::atomic<uint32_t> tpSeq_{0}, tpFlags_{0}, tpStarts_{0}, tpStops_{0}, tpJumps_{0}, tpRawFlags_{0};
    std::atomic<double> tpShared_[5] = {}, tpRawPpq_{-1};
    std::mutex statusMutex_;
    std::string status_ = "starting";
    std::string screenInfo_;
    std::string overlayInfo_;   // why the MPC display is not shown (empty when fine)
    inline static std::atomic<int> g_surfaceWanted{0}, g_nextInstance{1};   // process-wide: whose surface it is
    const int instanceId_ = g_nextInstance.fetch_add(1);
    std::atomic<bool> surfaceClaimed_{false};
    std::atomic<int> midiCount_{0};
    static constexpr int kDryFrames = 8192;
    float dry_[2][kDryFrames] = {};   // audio thread only
    float mixNow_ = 1.f;
    // diagnostics (audio thread writes, control thread reads and resets)
    std::atomic<uint64_t> dCalls_{0}, dFrames_{0}, dInPlace_{0}, dBadIo_{0};
    std::atomic<int> dMaxBlock_{0}, dMinBlock_{1 << 30};
    std::atomic<double> dInEnergy_{0}, dRtEnergy_{0}, dOutEnergy_{0};   // connected MIDI devices, -1 = no ALSA sequencer
    inline static const std::string kHeader = "nornsrt-state 1\n", kHeader2 = "nornsrt-state 2\n";
    std::mutex stateMutex_;                 // UI thread (save/load) and control thread
    std::string cachedScript_, cachedPset_, pendingState_;
    std::atomic<bool> statePending_{false};   // "<code> :<port>" while the companion server runs
    std::atomic<bool> statusDirty_{false};
};

MPC_PLUGIN_ENTRY(Norns)

// Organelle.cpp - Critter & Guitari Organelle patches (Pure Data) as an MPC effect. Public build: "Pd Patch Host"
// (see Edition below); personal build: the owner's "Organelle".
//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The track's audio is the Organelle's line input; the plugin's output is the patch's output (mother.pd's volume
// and clipper). The runtime (src/organelle/orgrt) runs C&G's mother.pd and the patch's main.pd in a libpd instance.
//
// Design (ORGANELLE.md §1a): one effect whose SURFACE page is the instrument. Ways to play:
//   - the SURFACE page on the MPC's touchscreen (src/orgsurface): the OLED, knob read-outs, encoder < PUSH >, LED,
//     FOOT, PATCHES, INFO, AUX and 24 keys;
//   - Q-Links 1-4 = knobs 1-4 (absolute, as the Organelle's pots);
//   - MIDI: keyboards on the MPC's DIN and USB inputs reach the patch directly (no MIDI track needed), and a MIDI
//     track whose output is this plugin's port ("Organelle A", "Organelle B", ... one per instance) plays it too,
//     for when the notes should be sequenced or recorded in the MPC;
//   - a browser (Screen switch): the OLED, K1 = aux, K2 = encoder push, K3 = footswitch, E1 = encoder, and the
//     grid's bottom two rows as the keys (row 8 keys 1-12, row 7 keys 13-24).
//
// Parameters (the order is the MPC's Q-Link order outside the plugin page; P0 is nudged by the host on prepare):
//   Volume   P0, the Organelle's volume knob (mother.pd squares it)
//   Knob 1-4 the four knobs
//   Patch    which patch runs (index; the value text is its name; loads 0.4 s after it stops moving)
//   Status   read-only text: the patch, or what went wrong
//   Encoder  the Organelle's encoder, endless (one Q-Link step = one click)
//   Push / Aux / Foot   the encoder's button, the aux key, the footswitch (on = pressed)
//   MIDI     on by default: MIDI input reaches the patch (MIDI from the patch is never sent out)
//   MPC Screen  on by default: the SURFACE page
//   Screen   off by default: the browser page (companion server; pairing code in Status)
//
// When the patch has not asked for the encoder (/enablepatchsub), turning it opens the Organelle's patch menu on
// the OLED (the patch list, the current one highlighted); PUSH loads the highlighted patch; the menu goes away after
// 4 s without a turn, as on an Organelle.
//
// Threads: a control thread per instance (runtime, MIDI, surface, browser, menu); process() only runs the runtime.

#include "mpc_plugin.h"
#include "mpc_resources.h"
#include "alsa_midi.h"
#include "companion.h"
#include "orgsurface.h"
#include "orgrt.h"
#include "OledScreen.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstring>
#include <dirent.h>
#include <mutex>
#include <string>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>
#include <vector>
#if defined(__linux__)
#include <sys/resource.h>
#include <sys/syscall.h>
#endif

// Edition. The public build (EDITION_PUBLIC=1, build.sh's default) is "Pd Patch Host" by iridescence, listed on the
// open-mpc catalogue; the personal build (EDITION=personal) keeps the identity existing projects were saved with.
// Each has its own uid, /tmp links, documents folder and MIDI port names, so both can sit on one MPC.
#ifndef EDITION_PUBLIC
#define EDITION_PUBLIC 0
#endif
#if EDITION_PUBLIC
static constexpr char kPluginName[] = "Pd Patch Host", kVendor[] = "iridescence", kDocsDir[] = "Pd Patch Host",
                      kPortPrefix[] = "Pd Patch Host ", kTmpHome[] = "pdhosthome", kTmpPatch[] = "pdhostpatch";
#define ORG_UID MPC_FOURCC('I', 'r', 'P', 'd')
#else
static constexpr char kPluginName[] = "Organelle", kVendor[] = "Critter and Guitari", kDocsDir[] = "Organelle",
                      kPortPrefix[] = "Organelle ", kTmpHome[] = "organellehome", kTmpPatch[] = "orgpatch";
#define ORG_UID MPC_FOURCC('O', 'r', 'g', 'N')
#endif

class Organelle : public mpc::Plugin
{
public:
    enum Params { kVolume, kKnob1, kKnob2, kKnob3, kKnob4, kPatch, kStatus, kEncoder, kPush, kAux, kFoot, kMidi, kOverlay,
                  kScreen, kSurfaceTag, kNumParams };
    static constexpr int kMaxPatches = 1024;

    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo i;
        i.name = kPluginName;
        i.vendor = kVendor;
        i.uniqueId = ORG_UID;
        i.version = 1000;
        i.isInstrument = false;
        i.numInputs = 2;
        i.numOutputs = 2;
        i.tailSamples = 0;
        return i;
    }

    Organelle() : mpc::Plugin(makeInfo())
    {
        using namespace mpc;
        content_ = mpc::contentPath("");
        while (!content_.empty() && content_.back() == '/') content_.pop_back();
        scanPatches();
        int def = 0;
        for (size_t i = 0; i < patches_.size(); i++) if (patches_[i].name == "Synthesizers/Basic Poly") def = (int)i;
        addParam(floatParam("volume", "Volume", 0.0f, 1.0f, 0.8f, "", 2));
        addParam(floatParam("knob1", "Knob 1", 0.0f, 1.0f, 0.5f, "", 2));
        addParam(floatParam("knob2", "Knob 2", 0.0f, 1.0f, 0.5f, "", 2));
        addParam(floatParam("knob3", "Knob 3", 0.0f, 1.0f, 0.5f, "", 2));
        addParam(floatParam("knob4", "Knob 4", 0.0f, 1.0f, 0.5f, "", 2));
        addParam(intParam("patch", "Patch", 0, kMaxPatches - 1, def));
        Param st = floatParam("status", "Status", 0.0f, 1.0f, 0.0f, "", 0);
        st.automatable = false;
        addParam(st);
        addParam(floatParam("encoder", "Encoder", 0.0f, 1.0f, 0.5f, "", 3));
        addParam(boolParam("push", "Push", false));
        addParam(boolParam("aux", "Aux", false));
        addParam(boolParam("foot", "Foot", false));
        Param mid = boolParam("midi", "MIDI", true);
        mid.automatable = false;
        addParam(mid);
        Param ovl = boolParam("mpcscreen", "MPC Screen", true);
        ovl.automatable = false;
        addParam(ovl);
        Param scr = boolParam("screen", "Screen", false);
        scr.automatable = false;
        addParam(scr);
        Param tag = floatParam("surface", "Surface", 0.0f, 1.0f, 0.0f, "", 0);   // on the SURFACE page only
        tag.automatable = false;
        addParam(tag);
        if (numParams() != kNumParams) mpc::log("organelle: parameter count mismatch");
        letter_ = claimLetter(-1);
        control_ = std::thread([this] { controlLoop(); });
    }

    ~Organelle() override
    {
        int me = instanceId_;
        g_surfaceWanted.compare_exchange_strong(me, 0);
        quit_.store(true, std::memory_order_release);
        if (control_.joinable()) control_.join();
        releaseLetter(letter_.load());
    }

    // project state: "organelle-state 1\n" "patch: <name>\n" "port: <letter>\n" (knobs are host parameters)
    void saveExtraState(std::vector<uint8_t> &out) override
    {
        std::string name;
        { std::lock_guard<std::mutex> g(stateMutex_); name = loadedName_; }
        const std::string s = std::string(kHeader) + "patch: " + name + "\nport: " + std::string(1, (char)('A' + letter_.load())) + "\n";
        out.assign(s.begin(), s.end());
    }

    void loadExtraState(const uint8_t *data, size_t size) override
    {
        std::string raw((const char *)data, size);
        if (raw.compare(0, std::strlen(kHeader), kHeader) != 0) return;
        std::lock_guard<std::mutex> g(stateMutex_);
        pendingState_ = raw;
        statePending_.store(true, std::memory_order_release);
    }

    bool formatValue(int index, float plain, std::string &out) override
    {
        if (index == kSurfaceTag) {   // MPC is building this instance's SURFACE page: the surface follows it
            if (g_surfaceWanted.exchange(instanceId_) != instanceId_) surfaceClaimed_.store(true);
            out = "";
            return true;
        }
        if (index == kPatch) {
            const int i = (int)std::lround(plain);
            out = (i >= 0 && i < (int)patches_.size()) ? patches_[(size_t)i].name : std::string("-");
            return true;
        }
        if (index == kMidi) {
            const int n = midiCount_.load(std::memory_order_relaxed);
            const std::string ports = n < 0 ? std::string("no ALSA") : std::to_string(n) + (n == 1 ? " input" : " inputs");
            out = std::string(plain < 0.5f ? "off" : "on") + " (" + ports + ", port " + std::string(1, (char)('A' + letter_.load())) + ")";
            return true;
        }
        if (index == kOverlay) {
            std::lock_guard<std::mutex> g(statusMutex_);
            out = plain < 0.5f ? std::string("off") : overlayInfo_.empty() ? std::string("on") : overlayInfo_;
            return true;
        }
        if (index == kStatus || index == kScreen) {
            std::lock_guard<std::mutex> g(statusMutex_);
            if (index == kScreen) out = screenInfo_.empty() ? std::string(plain >= 0.5f ? "starting" : "off") : screenInfo_;
            else out = screenInfo_.empty() ? status_ : screenInfo_ + " | " + status_;
            return true;
        }
        return false;
    }

    void process(mpc::ProcessContext &ctx) override
    {
        const int n = ctx.numFrames;
        dCalls_.fetch_add(1, std::memory_order_relaxed);
        dFrames_.fetch_add((uint64_t)(n > 0 ? n : 0), std::memory_order_relaxed);
        if (ctx.numInputs < 2 || ctx.numOutputs < 2 || n <= 0) return;
        audioFrames_.fetch_add((uint64_t)n, std::memory_order_relaxed);
        inProcess_.fetch_add(1);   // seq_cst: pairs with live_ at shutdown (Dekker), as the norns plugin
        orgrt::Runtime *rt = live_.load();
        if (rt && rt->running()) {
            const mpc::Transport &tr = ctx.transport;
            orgrt::HostClock c;
            c.valid = tr.tempoValid && tr.bpm > 1;
            c.playing = c.valid && tr.playing && tr.ppqValid;
            c.bpm = c.valid ? tr.bpm : 120;
            c.beat = tr.ppqValid ? tr.ppqPos : 0;
            rt->setHostClock(c);
            rt->process(ctx.inputs[0], ctx.inputs[1], ctx.outputs[0], ctx.outputs[1], n);
            // full scale at most (mother.pd clips too); NaN becomes silence
            for (int ch = 0; ch < 2; ch++)
                for (int i = 0; i < n; i++) {
                    const float x = ctx.outputs[ch][i];
                    ctx.outputs[ch][i] = x > 1.f ? 1.f : x < -1.f ? -1.f : (x == x ? x : 0.f);
                }
        } else {
            for (int ch = 0; ch < 2; ch++)   // no patch running: the input passes through
                if (ctx.outputs[ch] != ctx.inputs[ch]) std::memcpy(ctx.outputs[ch], ctx.inputs[ch], sizeof(float) * (size_t)n);
        }
        inProcess_.fetch_sub(1);
        // parameter moves made on the plugin's side (surface knobs, encoder re-centring, patch by name), reported
        // to the host from here as on the norns plugin
        uint32_t pend = notify_.exchange(0, std::memory_order_acq_rel);
        for (int i = 0; pend; i++, pend >>= 1) if (pend & 1) notifyHostParameterChanged(i);
        if (statusDirty_.exchange(false, std::memory_order_acq_rel)) requestDisplayUpdate();
    }

private:
    struct Patch { std::string name, path; bool core = false, user = false; };

    // ---------------------------------------------------------------------------------------------- patches
    // Content/patches/<Category>/<Patch>/main.pd (the official set) and <drive>/MPC Documents/Organelle/Patches
    // (the owner's: <Patch>/main.pd or <Folder>/<Patch>/main.pd). The owner's come first and in the CHECKED group;
    // official ones are CHECKED when listed in Content/organelle-core.txt (they ran cleanly on the desktop).
    void scanPatches()
    {
        auto isDir = [](const std::string &p) { struct stat st; return stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode); };
        auto isFile = [](const std::string &p) { struct stat st; return stat(p.c_str(), &st) == 0 && S_ISREG(st.st_mode); };
        auto list = [](const std::string &dir) {
            std::vector<std::string> v;
            if (DIR *d = opendir(dir.c_str())) {
                while (auto *e = readdir(d)) if (e->d_name[0] != '.') v.push_back(e->d_name);
                closedir(d);
            }
            auto lower = [](std::string x) { for (auto &c : x) c = (char)std::tolower((unsigned char)c); return x; };
            std::sort(v.begin(), v.end(), [&](const std::string &a, const std::string &b) { return lower(a) < lower(b); });
            return v;
        };
        std::vector<Patch> user, official;
        const std::string up = userDir() + "/Patches";
        for (const auto &a : list(up)) {
            const std::string pa = up + "/" + a;
            if (!isDir(pa)) continue;
            if (isFile(pa + "/main.pd")) { user.push_back({a, pa, true, true}); continue; }
            for (const auto &b : list(pa)) if (isFile(pa + "/" + b + "/main.pd")) user.push_back({a + "/" + b, pa + "/" + b, true, true});
        }
        const std::string op = content_ + "/patches";
        for (const auto &a : list(op))
            for (const auto &b : list(op + "/" + a))
                if (isFile(op + "/" + a + "/" + b + "/main.pd")) official.push_back({a + "/" + b, op + "/" + a + "/" + b});
        if (FILE *f = std::fopen((content_ + "/organelle-core.txt").c_str(), "r")) {
            char line[512];
            while (std::fgets(line, sizeof line, f)) {
                std::string s(line);
                while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
                if (s.empty() || s[0] == '#') continue;
                for (auto &p : official) if (p.name == s) p.core = true;
            }
            std::fclose(f);
        }
        patches_ = user;
        patches_.insert(patches_.end(), official.begin(), official.end());
        if (patches_.size() > kMaxPatches) patches_.resize(kMaxPatches);
    }

    // the Organelle's USB drive: <drive>/MPC Documents/Organelle on the MPC, Content/user elsewhere
    std::string userDir() const
    {
        const size_t at = content_.find("/VST2 Plugins/");
        std::string d = at == std::string::npos ? content_ + "/user" : content_.substr(0, at) + "/MPC Documents/" + kDocsDir;
        std::string cur;
        for (size_t i = 1; i <= d.size(); i++) if (i == d.size() || d[i] == '/') { cur = d.substr(0, i); mkdir(cur.c_str(), 0755); }
        mkdir((d + "/Patches").c_str(), 0755);
        return d;
    }

    // a path without spaces for Pd (patches build paths and lists from it): a link in /tmp, made at each start.
    // The patch itself runs from /tmp/orgpatch<letter> (on an Organelle: /tmp/patch), so its folder name, which
    // often has spaces, never reaches Pd either.
    static std::string link(const std::string &name, const std::string &target)
    {
#if defined(__linux__)
        const std::string l = "/tmp/" + name;
#else
        const std::string l = std::string(getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp") + "/" + name;
#endif
#if defined(__linux__) || defined(__APPLE__)
        char buf[4096];
        const ssize_t n = readlink(l.c_str(), buf, sizeof buf - 1);
        if (n > 0) { buf[n] = 0; if (target == buf) return l; }
        unlink(l.c_str());
        if (symlink(target.c_str(), l.c_str()) == 0) return l;
#endif
        return target;
    }

    std::vector<std::string> patchInfo(int index) const
    {
        std::vector<std::string> lines;
        if (index < 0 || index >= (int)patches_.size()) return lines;
        const Patch &p = patches_[(size_t)index];
        lines.push_back(p.name);
        lines.push_back("");
        for (const char *n : {"info.txt", "README.txt", "README.md", "readme.txt", "Readme.txt", "README"}) {
            if (FILE *f = std::fopen((p.path + "/" + n).c_str(), "r")) {
                char buf[512];
                while (std::fgets(buf, sizeof buf, f) && lines.size() < 300) {
                    std::string x(buf);
                    while (!x.empty() && (x.back() == '\n' || x.back() == '\r')) x.pop_back();
                    lines.push_back(x);
                }
                std::fclose(f);
                return lines;
            }
        }
        lines.push_back("No notes come with this patch. On an Organelle a patch shows what its knobs and keys do on");
        lines.push_back("its own screen: watch the OLED while you turn a knob.");
        lines.push_back("");
        lines.push_back("Knobs 1-4: Q-Links 1-4 (or drag a knob tile). AUX: the key left of the keyboard.");
        lines.push_back("Encoder: < PUSH > (when the patch does not use it, it opens the patch menu).");
        return lines;
    }

    // ---------------------------------------------------------------------------------------------- MIDI port letters
    // each instance's sequencer port is "Organelle <letter>": the lowest free letter, or the one a project saved
    static int claimLetter(int want)
    {
        std::lock_guard<std::mutex> g(g_letterMutex);
        if (want >= 0 && want < 26 && !(g_letters & (1u << want))) { g_letters |= 1u << want; return want; }
        for (int i = 0; i < 26; i++) if (!(g_letters & (1u << i))) { g_letters |= 1u << i; return i; }
        return 25;
    }
    static void releaseLetter(int l) { std::lock_guard<std::mutex> g(g_letterMutex); if (l >= 0 && l < 26) g_letters &= ~(1u << l); }

    void setStatus(const std::string &s)
    {
        { std::lock_guard<std::mutex> g(statusMutex_); if (s == status_) return; status_ = s; }
        statusDirty_.store(true, std::memory_order_release);
    }
    void setScreenInfo(const std::string &s)
    {
        { std::lock_guard<std::mutex> g(statusMutex_); if (s == screenInfo_) return; screenInfo_ = s; }
        statusDirty_.store(true, std::memory_order_release);
    }
    void setOverlayInfo(const std::string &s)
    {
        { std::lock_guard<std::mutex> g(statusMutex_); if (overlayInfo_ == s) return; overlayInfo_ = s; }
        statusDirty_.store(true, std::memory_order_release);
    }
    void moveParam(int i, float norm)   // a change made here, reported to the host from process()
    {
        setNormalised(i, norm);
        notify_.fetch_or(1u << i, std::memory_order_acq_rel);
        statusDirty_.store(true, std::memory_order_release);
    }

    // ---------------------------------------------------------------------------------------------- the patch menu
    // the Organelle's menu, as far as patches go: the list on the OLED, five lines, the highlighted one inverted
    void drawMenu(uint8_t out[128 * 64])
    {
        OledScreen s;
        s.clear();
        const int n = (int)patches_.size();
        const int first = std::max(0, std::min(menuSel_ - 2, n - 5));
        for (int line = 1; line <= 5; line++) {
            const int i = first + line - 1;
            if (i >= n) break;
            std::string name = patches_[(size_t)i].name;
            const size_t sl = name.rfind('/');
            if (sl != std::string::npos) name = name.substr(sl + 1);
            s.setLine(line, name.c_str());
            if (i == menuSel_) s.invertLine(line);
        }
        s.println_8("PATCHES  push = load", 20, 2, 0);
        for (int y = 0; y < 64; y++) for (int x = 0; x < 128; x++) out[y * 128 + x] = s.get_pixel((unsigned)x, (unsigned)y) ? 15 : 0;
    }

    // ---------------------------------------------------------------------------------------------- control thread
    void controlLoop()
    {
        using clk = std::chrono::steady_clock;
#if defined(__linux__)
        setpriority(PRIO_PROCESS, (id_t)syscall(SYS_gettid), 5);
#endif
        setStatus("starting");
        const std::string home = link(kTmpHome, content_);
        orgrt::Options o;
        o.motherDir = home + "/mother";
        o.libDir = home + "/pdlib";
        o.userDir = userDir();
        o.sampleRate = 44100;
        o.log = stderr;
        orgrt::Runtime *rt = new orgrt::Runtime(o);
        live_.store(rt, std::memory_order_release);

        const auto t0 = clk::now();
        auto now = [&] { return std::chrono::duration<double>(clk::now() - t0).count(); };
        int loaded = -1, wanted = -1;
        double wantedSince = 0, menuUntil = -1, diagAt = 0;
        float lastEnc = get(kEncoder), encRest = 0;
        bool lastPush = false, lastAux = false, lastFoot = false;
        companion::Server server;
        alsamidi::Seq seq;
        struct MidiDev { alsamidi::Port port; };
        std::vector<MidiDev> midiDevs;
        double nextMidiScan = 0.5;   // after a project's state (and its port letter) has had a moment to arrive
        std::vector<companion::Input> inputs;
        orgsurface::Surface surface;
        std::vector<orgsurface::Event> touch;
        double overlayRetry = 0;
        std::string lastSurfaceError;
        uint8_t frame[128 * 64], menuFrame[128 * 64];
        uint32_t menuCount = 0, offered = 0, gridOffered = 0;
        bool heldKeys[25] = {};
        auto pushDown = [&](bool down) {   // the encoder's button: the patch's, or the patch menu's
            if (rt->encoderToPatch()) { rt->encoderButton(down); return; }
            if (!down) return;
            if (menuUntil > now()) {
                if (menuSel_ >= 0 && menuSel_ < (int)patches_.size()) moveParam(kPatch, (float)menuSel_ / (float)(kMaxPatches - 1));
                menuUntil = -1;
                wantedSince = now() - 1;   // load at once
            } else { menuSel_ = std::max(0, loaded); menuUntil = now() + 4; menuCount++; }
        };
        auto encTurn = [&](int dir) {
            if (rt->encoderToPatch()) { rt->encoderTurn(dir); return; }
            if (patches_.empty()) return;
            if (menuUntil <= now()) menuSel_ = std::max(0, loaded);
            else menuSel_ = std::max(0, std::min((int)patches_.size() - 1, menuSel_ + dir));
            menuUntil = now() + 4;
            menuCount++;
        };
        auto setKey = [&](int k, bool down) {
            if (k < 0 || k > 24 || heldKeys[k] == down) return;
            heldKeys[k] = down;
            rt->key(k, down);
        };
        if (patches_.empty()) setStatus(std::string("no patches (Content/patches, MPC Documents/") + kDocsDir + "/Patches)");

        while (!quit_.load(std::memory_order_acquire)) {
            const double t = now();
            // project state: the patch by name (the list may have changed), the port letter
            if (statePending_.load(std::memory_order_acquire)) {
                std::string raw;
                { std::lock_guard<std::mutex> g(stateMutex_); raw = pendingState_; }
                statePending_.store(false, std::memory_order_release);
                const size_t p = raw.find("\npatch: "), q = raw.find("\nport: ");
                if (p != std::string::npos) {
                    const std::string name = raw.substr(p + 8, raw.find('\n', p + 8) - (p + 8));
                    for (size_t i = 0; i < patches_.size(); i++)
                        if (patches_[i].name == name && (int)std::lround(get(kPatch)) != (int)i) moveParam(kPatch, (float)i / (float)(kMaxPatches - 1));
                }
                if (q != std::string::npos && q + 7 < raw.size()) {
                    const int want = raw[q + 7] - 'A';
                    if (want != letter_.load() && want >= 0 && want < 26) {
                        const int got = claimLetter(want);
                        if (got == want) {
                            releaseLetter(letter_.exchange(got));
                            if (seq.isOpen()) { seq.close(); midiDevs.clear(); nextMidiScan = t; }
                        } else releaseLetter(got);
                    }
                }
            }
            // patch selection, debounced so a Q-Link sweep does not load every patch on the way
            const int sel = (int)std::lround(get(kPatch));
            if (sel != wanted) { wanted = sel; wantedSince = t; }
            if (wanted != loaded && t - wantedSince > 0.4 && wanted >= 0 && wanted < (int)patches_.size()) {
                const Patch &p = patches_[(size_t)wanted];
                setStatus("loading " + p.name);
                for (int k = 0; k < 25; k++) heldKeys[k] = false;
                const std::string dir = link(std::string(kTmpPatch) + (char)('A' + letter_.load()), p.path);
                const long errs = rt->errorCount();
                const bool ok = rt->load(dir);
                loaded = wanted;
                { std::lock_guard<std::mutex> g(stateMutex_); loadedName_ = p.name; }
                if (surface.running()) surface.setInfo(patchInfo(loaded));
                std::fprintf(stderr, "organelle[%c]: loaded %s (%s, %ld Pd errors)\n", 'A' + letter_.load(), p.name.c_str(),
                             ok ? "ok" : "failed", rt->errorCount() - errs);
                setStatus(!ok ? "error: " + rt->lastError().substr(0, 40) : p.name);
            }
            // the panel from host parameters
            for (int k = 0; k < 4; k++) rt->setKnob(k, get(kKnob1 + k));
            rt->setKnob(4, get(kVolume));
            {
                const float v = get(kEncoder);
                const float d = (v - lastEnc) * 128.f + encRest;
                lastEnc = v;
                const int steps = (int)std::trunc(d);
                encRest = d - (float)steps;
                for (int s = 0; s < std::abs(steps) && s < 32; s++) encTurn(steps > 0 ? 1 : -1);
                if (std::fabs(v - 0.5f) > 0.1f) { moveParam(kEncoder, 0.5f); lastEnc = 0.5f; }   // endless
            }
            { const bool v = get(kPush) >= 0.5f; if (v != lastPush) { lastPush = v; pushDown(v); } }
            { const bool v = get(kAux) >= 0.5f; if (v != lastAux) { lastAux = v; setKey(0, v); } }
            { const bool v = get(kFoot) >= 0.5f; if (v != lastFoot) { lastFoot = v; rt->footswitch(v); } }
            if (rt->takeGoHome()) { menuSel_ = std::max(0, loaded); menuUntil = t + 4; menuCount++; }

            // MIDI: the plugin's own sequencer client, always open; hardware inputs subscribed as they appear
            const bool wantMidi = get(kMidi) >= 0.5f;
            if (!seq.isOpen() && t >= nextMidiScan) {
                const std::string name = std::string(kPortPrefix) + (char)('A' + letter_.load());
                if (!seq.open(name.c_str())) { midiCount_.store(-1); nextMidiScan = t + 5; std::fprintf(stderr, "organelle: midi: %s\n", seq.error().c_str()); }
                else { nextMidiScan = t; statusDirty_.store(true); }
            }
            if (seq.isOpen()) {
                if (t >= nextMidiScan) {
                    nextMidiScan = t + 2;
                    for (auto &p : seq.hardwareInputs()) {
                        bool known = false;
                        for (auto &d : midiDevs) known |= d.port.client == p.client && d.port.port == p.port;
                        if (known || midiDevs.size() >= 8 || !seq.connect(p)) continue;
                        midiDevs.push_back({p});
                        std::fprintf(stderr, "organelle: midi input %d:%d %s\n", p.client, p.port, p.name.c_str());
                    }
                    if ((int)midiDevs.size() != midiCount_.load()) { midiCount_.store((int)midiDevs.size()); statusDirty_.store(true); }
                }
                seq.poll([&](int, int, const uint8_t *b, size_t n) {
                    if (wantMidi && n >= 1 && n <= 3) rt->midiIn(b, n);   // sysex dropped; every source to the patch
                });
            }
            {
                std::vector<orgrt::Runtime::MidiOut> drop;
                rt->takeMidiOut(drop);   // the patch's MIDI out is not sent anywhere (mother echoes knobs as CCs)
            }

            // the SURFACE page: the instance whose page MPC built last owns it
            {
                int none = 0;
                if (get(kOverlay) >= 0.5f) g_surfaceWanted.compare_exchange_strong(none, instanceId_);
            }
            const bool mine = g_surfaceWanted.load() == instanceId_;
            const bool wantOverlay = get(kOverlay) >= 0.5f && mine;
            if (surface.running() && !mine) {
                touch.clear();
                surface.releaseHeld(touch);
                for (auto &e : touch) if (e.kind == orgsurface::Event::Key) setKey(e.n, false);
                surface.stop();
                setOverlayInfo("other instance");
            }
            if (surfaceClaimed_.exchange(false)) overlayRetry = 0;
            if (get(kOverlay) >= 0.5f && !mine && !surface.running()) setOverlayInfo("other instance");
            if (wantOverlay && !surface.running() && t >= overlayRetry) {
                if (surface.start()) {
                    std::vector<std::string> names; std::vector<bool> core;
                    for (auto &p : patches_) { names.push_back(p.name); core.push_back(p.core); }
                    surface.setPatches(names, core);
                    surface.setInfo(patchInfo(loaded));
                    setOverlayInfo(""); lastSurfaceError.clear();
                    std::fprintf(stderr, "organelle[%c]: surface ready on the MPC display\n", 'A' + letter_.load());
                } else {
                    overlayRetry = t + 0.05;
                    if (surface.error() != lastSurfaceError) {
                        lastSurfaceError = surface.error();
                        setOverlayInfo(surface.error());
                        std::fprintf(stderr, "organelle: MPC surface: %s\n", surface.error().c_str());
                    }
                }
            } else if (!wantOverlay && surface.running()) { surface.stop(); setOverlayInfo(""); }

            rt->step(t);
            const bool menu = menuUntil > t;
            uint32_t fc;
            if (menu) { drawMenu(menuFrame); std::memcpy(frame, menuFrame, sizeof frame); fc = 0x80000000u | (menuCount & 0x7fffffffu); }
            else fc = rt->frame(frame);
            static_assert(sizeof frame == 128 * 64, "frame");
            if (surface.running()) {
                const float knobs[4] = {get(kKnob1), get(kKnob2), get(kKnob3), get(kKnob4)};
                touch.clear();
                surface.setCurrent(loaded);
                surface.tick(t, frame, fc, knobs, rt->led(), touch);
                for (auto &e : touch) {
                    switch (e.kind) {
                    case orgsurface::Event::Key: setKey(e.n, e.v != 0); break;
                    case orgsurface::Event::Enc: encTurn(e.v); break;
                    case orgsurface::Event::Push: pushDown(e.v != 0); break;
                    case orgsurface::Event::Foot: rt->footswitch(e.v != 0); break;
                    case orgsurface::Event::Knob: moveParam(kKnob1 + e.n, e.f); break;
                    case orgsurface::Event::Patch:
                        if (e.n >= 0 && e.n < (int)patches_.size()) { moveParam(kPatch, (float)e.n / (float)(kMaxPatches - 1)); wantedSince = t - 1; }
                        break;
                    }
                }
            }
            // the browser page
            const bool wantScreen = get(kScreen) >= 0.5f;
            if (wantScreen && !server.running()) {
                if (server.start(5810, 16)) {
                    char info[64];
                    std::snprintf(info, sizeof info, "%s :%d", server.code().c_str(), server.port());
                    setScreenInfo(info);
                    std::fprintf(stderr, "organelle: screen at http://%s:%d/ code %s\n", companion::Server::localAddress().c_str(), server.port(), server.code().c_str());
                    offered = gridOffered = 0;
                } else setScreenInfo("screen: " + server.lastError());
            } else if (!wantScreen && server.running()) { server.stop(); setScreenInfo(""); }
            if (server.running()) {
                if (fc != offered) { offered = fc; server.offerFrame(frame, fc); }
                inputs.clear();
                server.takeInput(inputs);
                for (auto &e : inputs) {
                    if (e.kind == companion::Input::Key) {
                        if (e.n == 1) setKey(0, e.v != 0);
                        else if (e.n == 2) pushDown(e.v != 0);
                        else rt->footswitch(e.v != 0);
                    } else if (e.kind == companion::Input::Enc) { if (e.n == 1) for (int s = 0; s < std::abs(e.v) && s < 32; s++) encTurn(e.v > 0 ? 1 : -1); }
                    else if (e.kind == companion::Input::Grid && e.n >= 1 && e.n <= 12 && (e.y == 7 || e.y == 8))
                        setKey(e.n + (e.y == 7 ? 12 : 0), e.v != 0);
                }
                uint8_t gl[128] = {};
                uint32_t gsum = 0;
                for (int k = 1; k <= 24; k++) {
                    const int row = k <= 12 ? 7 : 6, col = (k - 1) % 12;
                    gl[row * 16 + col] = heldKeys[k] ? 15 : 4;
                    gsum = gsum * 3 + (heldKeys[k] ? 1 : 0);
                }
                gl[7 * 16 + 15] = (uint8_t)(rt->led() ? 15 : 0);
                if (gsum + 1 + (uint32_t)rt->led() * 7919u != gridOffered) { gridOffered = gsum + 1 + (uint32_t)rt->led() * 7919u; server.offerGrid(gl, gridOffered); }
            }
            if (rt->errorCount() > 0 && loaded >= 0 && t > diagAt) {
                diagAt = t + 2;
                const std::string e = rt->lastError();
                if (!e.empty() && e != lastErrShown_) { lastErrShown_ = e; std::fprintf(stderr, "organelle: last Pd error: %s\n", e.c_str()); }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        server.stop();
        surface.stop();
        seq.close();
        live_.store(nullptr);
        while (inProcess_.load() != 0) std::this_thread::yield();   // no process() call holds the runtime any more
        delete rt;
    }

    std::string content_;
    std::vector<Patch> patches_;   // written in the constructor only
    std::thread control_;
    std::atomic<bool> quit_{false};
    std::atomic<orgrt::Runtime *> live_{nullptr};
    std::atomic<uint64_t> audioFrames_{0}, dCalls_{0}, dFrames_{0};
    std::atomic<uint32_t> notify_{0};
    std::atomic<bool> statusDirty_{false}, surfaceClaimed_{false}, statePending_{false};
    std::atomic<int> midiCount_{0}, letter_{0}, inProcess_{0};
    std::mutex statusMutex_, stateMutex_;
    std::string status_ = "starting", screenInfo_, overlayInfo_, loadedName_, pendingState_, lastErrShown_;
    int menuSel_ = 0;
    inline static std::atomic<int> g_surfaceWanted{0}, g_nextInstance{1};
    inline static std::mutex g_letterMutex;
    inline static uint32_t g_letters = 0;
    const int instanceId_ = g_nextInstance.fetch_add(1);
    static constexpr const char *kHeader = "organelle-state 1\n";
};

MPC_PLUGIN_ENTRY(Organelle)

// SPDX-License-Identifier: GPL-3.0-or-later
// Compile with -DPDINSTANCE -DPDTHREADS (as libpd: src/pdlib/build.sh), or m_pd.h's structures will not match.
#include "orgrt.h"
#include "OledScreen.h"

#include "m_pd.h"
#include "z_libpd.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <mutex>
#include <dirent.h>
#include <strings.h>
#include <sys/stat.h>
#include <thread>

extern "C" {
void orgext_setup(void);
void orgext_set_tick_clock(int valid, int playing, double bpm, double beat);
extern int (*pdorg_pathmap)(const char *in, char *out, int size);
}

namespace orgrt {

namespace {
std::mutex g_pd;   // creating and freeing Pd instances touches Pd's global instance list

// --------------------------------------------------------------------------------------------- SPSC rings
template <typename T, size_t N> struct Ring {   // fixed records; one producer, one consumer
    T items[N];
    std::atomic<size_t> head{0}, tail{0};
    bool push(const T &v) {
        const size_t h = head.load(std::memory_order_relaxed), t = tail.load(std::memory_order_acquire);
        if (h - t >= N) return false;
        items[h % N] = v;
        head.store(h + 1, std::memory_order_release);
        return true;
    }
    bool pop(T &v) {
        const size_t t = tail.load(std::memory_order_relaxed), h = head.load(std::memory_order_acquire);
        if (t == h) return false;
        v = items[t % N];
        tail.store(t + 1, std::memory_order_release);
        return true;
    }
};

struct ByteRing {   // variable records [u32 len][bytes]; one producer, one consumer; no allocation after creation
    static constexpr size_t kSize = 1 << 19;
    uint8_t *buf = (uint8_t *)std::calloc(kSize, 1);
    std::atomic<size_t> head{0}, tail{0};   // monotonically increasing byte counts
    std::atomic<uint32_t> dropped{0};
    ~ByteRing() { std::free(buf); }
    bool write(const uint8_t *p, uint32_t n) {
        const size_t h = head.load(std::memory_order_relaxed), t = tail.load(std::memory_order_acquire);
        size_t at = h % kSize, need = 4 + (size_t)n, skip = 0;
        if (kSize - at < need) skip = kSize - at;   // records never wrap: pad to the start
        if (h + skip + need - t > kSize) { dropped.fetch_add(1, std::memory_order_relaxed); return false; }
        if (skip >= 4) { const uint32_t pad = 0xFFFFFFFFu; std::memcpy(buf + at, &pad, 4); }
        if (skip) at = 0;
        std::memcpy(buf + at, &n, 4);
        std::memcpy(buf + at + 4, p, n);
        head.store(h + skip + need, std::memory_order_release);
        return true;
    }
    // f(bytes, n) for each record
    template <typename F> void read(F &&f) {
        size_t t = tail.load(std::memory_order_relaxed);
        const size_t h = head.load(std::memory_order_acquire);
        while (t < h) {
            size_t at = t % kSize;
            if (kSize - at < 4) { t += kSize - at; continue; }
            uint32_t n;
            std::memcpy(&n, buf + at, 4);
            if (n == 0xFFFFFFFFu) { t += kSize - at; continue; }
            f(buf + at + 4, n);
            t += 4 + n;
        }
        tail.store(t, std::memory_order_release);
    }
};
} // namespace

struct Runtime::Command {
    enum Kind : uint8_t { Osc, Midi } kind = Osc;
    char addr[24] = {};
    uint8_t argc = 0;
    float args[6] = {};
    uint8_t midi[3] = {};
    uint8_t midiN = 0;
};

// a [pd~] of the patch (externals/pdtilde.c): its sub-patch runs in a second instance, created and freed on the
// control thread, processed by the audio thread after each tick of the parent. state: 0 idle, 1 start wanted
// (owner -> control), 2 running (control -> audio), 3 stop wanted (owner -> control frees).
struct Runtime::Sub {
    Instance *parent = nullptr, *inst = nullptr;
    int nin = 2, nout = 2;
    std::atomic<int> state{0};
    std::atomic<bool> objectGone{false};
    std::string dir, file;                      // written by the owner before state 1
    float in[16 * 64] = {}, out[16 * 64] = {};  // planar, 64 frames per channel (owner thread)
    std::vector<std::string> toSub, fromSub;    // messages, owner thread (the sub's creation adds to fromSub first)
};

struct Runtime::Instance {
    Runtime *rt = nullptr;
    t_pdinstance *pd = nullptr;
    void *mother = nullptr, *patch = nullptr, *bind = nullptr;
    std::string patchDir;
    Ring<Command, 2048> in;   // control -> audio
    ByteRing out;             // owner thread -> control: [kind][...]
    Sub *subs[8] = {};        // this instance's [pd~]s (appended by the owner, read by control and audio)
    std::atomic<int> nsubs{0};
    Sub *self = nullptr;      // set in a [pd~]'s own instance
};

// --------------------------------------------------------------------------------------------- C hooks
namespace {
Runtime::Instance *current() { return (Runtime::Instance *)libpd_get_instancedata(); }

void putAtoms(std::vector<uint8_t> &b, int argc, const t_atom *argv) {
    const uint16_t n = (uint16_t)std::min(argc, 4000);
    b.push_back((uint8_t)(n & 0xff)); b.push_back((uint8_t)(n >> 8));
    for (int i = 0; i < n; i++) {
        if (argv[i].a_type == A_FLOAT) {
            b.push_back('f');
            const float f = argv[i].a_w.w_float;
            const uint8_t *p = (const uint8_t *)&f;
            b.insert(b.end(), p, p + 4);
        } else if (argv[i].a_type == A_SYMBOL) {
            b.push_back('s');
            const char *s = argv[i].a_w.w_symbol->s_name;
            b.insert(b.end(), s, s + std::strlen(s) + 1);
        } else {
            b.push_back('s'); b.push_back('?'); b.push_back(0);
        }
    }
}

// records: 'M' recv\0 sel\0 atoms | 'P' text\0 | 'N' a b c n
thread_local std::vector<uint8_t> t_rec;   // per thread scratch; reserved once, so no allocation after the first use
void emit(Runtime::Instance *in) {
    if (in) in->out.write(t_rec.data(), (uint32_t)t_rec.size());
}
void beginRec(char kind) { if (t_rec.capacity() < 32768) t_rec.reserve(32768); t_rec.clear(); t_rec.push_back((uint8_t)kind); }

void hookMessage(const char *recv, const char *msg, int argc, t_atom *argv) {
    Runtime::Instance *in = current();
    beginRec('M');
    t_rec.insert(t_rec.end(), recv, recv + std::strlen(recv) + 1);
    t_rec.insert(t_rec.end(), msg, msg + std::strlen(msg) + 1);
    putAtoms(t_rec, argc, argv);
    emit(in);
}
void hookList(const char *recv, int argc, t_atom *argv) { hookMessage(recv, "list", argc, argv); }
void hookPrint(const char *s) {
    Runtime::Instance *in = current();
    beginRec('P');
    t_rec.insert(t_rec.end(), s, s + std::strlen(s) + 1);
    emit(in);
}
void midi3(uint8_t a, uint8_t b, uint8_t c, uint8_t n) {
    Runtime::Instance *in = current();
    beginRec('N');
    t_rec.push_back(a); t_rec.push_back(b); t_rec.push_back(c); t_rec.push_back(n);
    emit(in);
}
void hookNoteOn(int ch, int pitch, int vel) { midi3((uint8_t)(0x90 | (ch & 15)), (uint8_t)(pitch & 127), (uint8_t)(vel & 127), 3); }
void hookCC(int ch, int cc, int v) { midi3((uint8_t)(0xB0 | (ch & 15)), (uint8_t)(cc & 127), (uint8_t)(v & 127), 3); }
void hookPgm(int ch, int v) { midi3((uint8_t)(0xC0 | (ch & 15)), (uint8_t)(v & 127), 0, 2); }
void hookBend(int ch, int v) { v += 8192; midi3((uint8_t)(0xE0 | (ch & 15)), (uint8_t)(v & 127), (uint8_t)((v >> 7) & 127), 3); }
void hookAT(int ch, int v) { midi3((uint8_t)(0xD0 | (ch & 15)), (uint8_t)(v & 127), 0, 2); }
void hookPolyAT(int ch, int p, int v) { midi3((uint8_t)(0xA0 | (ch & 15)), (uint8_t)(p & 127), (uint8_t)(v & 127), 3); }

int pathHook(const char *in, char *out, int size) {
    Runtime::Instance *i = current();
    return i && i->rt && i->rt->mapPath(i, in, out, size) ? 1 : 0;
}

void globalInit() {
    static std::once_flag once;
    std::call_once(once, [] {
        libpd_init();         // the main instance; classes are global
        orgext_setup();       // built-in externals, before any other instance exists
        pdorg_pathmap = pathHook;
    });
}
} // namespace

// --------------------------------------------------------------------------------------------- Runtime
Runtime::Runtime(const Options &o) : opt_(o) {
    globalInit();
    if (!opt_.userDir.empty()) { mkdir(opt_.userDir.c_str(), 0755); mkdir((opt_.userDir + "/state").c_str(), 0755); }
    for (auto &s : oled_) { s.reset(new OledScreen()); s->clear(); s->showInfoBar = false; }
    oled_[2]->showInfoBar = true;   // the patch screen has the VU info bar (mother: PATCH showInfoBar = true)
}

Runtime::~Runtime() { unload(); }

std::string Runtime::lastError() const { std::lock_guard<std::mutex> g(errMutex_); return lastError_; }

bool Runtime::load(const std::string &patchDir) {
    auto *in = new Instance();
    in->rt = this;
    in->patchDir = patchDir;
    {
        std::lock_guard<std::mutex> g(g_pd);
        in->pd = libpd_new_instance();
    }
    libpd_set_instance(in->pd);
    libpd_set_instancedata(in, nullptr);
    installHooks();
    libpd_init_audio(2, 2, opt_.sampleRate);
    libpd_add_to_search_path(opt_.motherDir.c_str());
    if (!opt_.libDir.empty()) libpd_add_to_search_path(opt_.libDir.c_str());
    in->bind = libpd_bind("oscOut");
    owned_ = in;   // until published, panel calls go straight into this instance
    // a fresh screen per patch, as after a patch restart on an Organelle
    for (auto &s : oled_) s->clear();
    current_ = 2; patchSub_ = auxSub_ = false; led_ = 0;
    in->mother = libpd_openfile("mother.pd", opt_.motherDir.c_str());
    in->patch = libpd_openfile("main.pd", patchDir.c_str());
    bool ok = in->mother && in->patch;
    if (!ok) {
        std::lock_guard<std::mutex> g(errMutex_);
        lastError_ = !in->mother ? "mother.pd not found" : "main.pd not opened";
        errors_++;
    }
    // what the Organelle's mother program does once a patch runs (patchLoaded, patch_loaded.sh)
    libpd_start_message(1); libpd_add_float(1); libpd_finish_message("pd", "dsp");
    auto osc = [&](const char *a, std::initializer_list<float> v) {
        Command c; std::snprintf(c.addr, sizeof c.addr, "%s", a);
        for (float f : v) if (c.argc < 6) c.args[c.argc++] = f;
        deliver(in, c);
    };
    osc("/midiInCh", {0}); osc("/midiOutCh", {1}); osc("/midiInGate", {1}); osc("/midiOutGate", {1});
    osc("/knobs", {(float)knobs_[0], (float)knobs_[1], (float)knobs_[2], (float)knobs_[3], (float)knobs_[4], (float)knobs_[5]});
    serviceSubs(in);   // [pd~] sub-patches the patch started while loading
    libpd_set_instance(in->pd);
    drain(in);   // the patch's loadbang output (screen lines, LED)
    // publish
    Instance *old = live_.exchange(in, std::memory_order_acq_rel);
    owned_ = nullptr;
    patchDir_ = patchDir;
    retire(old);
    render();
    if (!ok) { unload(); return false; }
    return true;
}

void Runtime::unload() {
    Instance *old = live_.exchange(nullptr, std::memory_order_acq_rel);
    retire(old);
    patchDir_.clear();
}

void Runtime::retire(Instance *in) {
    if (!in) return;
    while (inProcess_.load() != 0) std::this_thread::yield();   // the audio thread has let go
    drain(in);
    libpd_set_instance(in->pd);
    if (in->bind) libpd_unbind(in->bind);
    if (in->patch) libpd_closefile(in->patch);
    if (in->mother) libpd_closefile(in->mother);
    for (int k = 0; k < in->nsubs.load(); k++) {   // the [pd~]s are gone with the patch: their instances too
        Sub *s = in->subs[k];
        if (s->inst) freeSub(s);
        delete s;
    }
    {
        std::lock_guard<std::mutex> g(g_pd);
        libpd_free_instance(in->pd);
    }
    delete in;
}

void Runtime::installHooks() {   // on the current instance
    libpd_set_printhook(&orgrt::hookPrint);
    libpd_set_messagehook(&orgrt::hookMessage);
    libpd_set_listhook(&orgrt::hookList);
    libpd_set_noteonhook(&orgrt::hookNoteOn);
    libpd_set_controlchangehook(&orgrt::hookCC);
    libpd_set_programchangehook(&orgrt::hookPgm);
    libpd_set_pitchbendhook(&orgrt::hookBend);
    libpd_set_aftertouchhook(&orgrt::hookAT);
    libpd_set_polyaftertouchhook(&orgrt::hookPolyAT);
}

// control thread: start the [pd~]s that asked, free the ones that stopped
void Runtime::serviceSubs(Instance *in) {
    if (!in) return;
    for (int k = 0; k < in->nsubs.load(std::memory_order_acquire); k++) {
        Sub *s = in->subs[k];
        const int st = s->state.load(std::memory_order_acquire);
        if (st == 3 && s->inst) { freeSub(s); s->state.store(0, std::memory_order_release); continue; }
        if (st != 1 || s->objectGone.load()) continue;
        auto *si = new Instance();
        si->rt = this; si->patchDir = in->patchDir; si->self = s;
        {
            std::lock_guard<std::mutex> g(g_pd);
            si->pd = libpd_new_instance();
        }
        libpd_set_instance(si->pd);
        libpd_set_instancedata(si, nullptr);
        installHooks();
        libpd_init_audio(s->nin, s->nout, opt_.sampleRate);
        libpd_add_to_search_path(opt_.motherDir.c_str());
        if (!opt_.libDir.empty()) libpd_add_to_search_path(opt_.libDir.c_str());
        si->patch = libpd_openfile(s->file.c_str(), s->dir.c_str());
        if (!si->patch && opt_.log) std::fprintf(opt_.log, "organelle: pd~: %s not opened\n", s->file.c_str());
        libpd_start_message(1); libpd_add_float(1); libpd_finish_message("pd", "dsp");
        drain(si);
        s->inst = si;
        if (opt_.log) std::fprintf(opt_.log, "organelle: pd~ started %s (%d in, %d out)\n", s->file.c_str(), s->nin, s->nout);
        s->state.store(2, std::memory_order_release);
    }
}

void Runtime::freeSub(Sub *s) {   // control thread, the audio thread no longer processes it
    Instance *si = s->inst;
    s->inst = nullptr;
    if (!si) return;
    drain(si);
    libpd_set_instance(si->pd);
    if (si->patch) libpd_closefile(si->patch);
    {
        std::lock_guard<std::mutex> g(g_pd);
        libpd_free_instance(si->pd);
    }
    delete si;
}

// --------------------------------------------------------------------------------------------- panel
void Runtime::send(const Command &c) {
    if (owned_) { deliver(owned_, c); return; }
    Instance *in = live_.load(std::memory_order_acquire);
    if (in && !in->in.push(c)) errors_++;
}

void Runtime::deliver(Instance *in, const Command &c) {
    libpd_set_instance(in->pd);
    if (c.kind == Command::Osc) {
        libpd_start_message(c.argc + 1);
        libpd_add_symbol(c.addr);
        for (int i = 0; i < c.argc; i++) libpd_add_float(c.args[i]);
        libpd_finish_list("oscIn");
        return;
    }
    const uint8_t st = c.midi[0], ch = st & 15;
    switch (st & 0xF0) {
    case 0x80: libpd_noteon(ch, c.midi[1], 0); break;
    case 0x90: libpd_noteon(ch, c.midi[1], c.midi[2]); break;
    case 0xA0: libpd_polyaftertouch(ch, c.midi[1], c.midi[2]); break;
    case 0xB0: libpd_controlchange(ch, c.midi[1], c.midi[2]); break;
    case 0xC0: libpd_programchange(ch, c.midi[1]); break;
    case 0xD0: libpd_aftertouch(ch, c.midi[1]); break;
    case 0xE0: libpd_pitchbend(ch, (c.midi[1] | c.midi[2] << 7) - 8192); break;
    case 0xF0: if (st >= 0xF8) libpd_sysrealtime(0, st); break;
    }
}

void Runtime::setKnob(int k, float v) {
    if (k < 0 || k > 5) return;
    const int iv = (int)std::lround(std::min(1.f, std::max(0.f, v)) * 1023.f);
    if (iv == knobs_[k]) return;
    knobs_[k] = iv;
    Command c; std::snprintf(c.addr, sizeof c.addr, "/knobs");
    c.argc = 6;
    for (int i = 0; i < 6; i++) c.args[i] = (float)knobs_[i];
    send(c);
}

void Runtime::key(int k, bool down) {
    if (k < 0 || k > 24) return;
    Command c; std::snprintf(c.addr, sizeof c.addr, "/key");
    c.argc = 2; c.args[0] = (float)k; c.args[1] = down ? 100.f : 0.f;
    send(c);
}

void Runtime::encoderTurn(int dir) {
    Command c; std::snprintf(c.addr, sizeof c.addr, "/encoder/turn");
    c.argc = 1; c.args[0] = dir > 0 ? 1.f : 0.f;
    send(c);
}

void Runtime::encoderButton(bool down) {
    Command c; std::snprintf(c.addr, sizeof c.addr, "/encoder/button");
    c.argc = 1; c.args[0] = down ? 1.f : 0.f;
    send(c);
}

void Runtime::footswitch(bool down) {
    // the Organelle's footswitch input reads 1 when open (released) and 0 when pressed with the standard pedal;
    // mother.pd's footSwitchPolarity setting sorts out other pedals
    Command c; std::snprintf(c.addr, sizeof c.addr, "/fs");
    c.argc = 1; c.args[0] = down ? 0.f : 1.f;
    send(c);
}

void Runtime::midiIn(const uint8_t *b, size_t n) {
    if (!n) return;
    Command c; c.kind = Command::Midi;
    c.midiN = (uint8_t)std::min<size_t>(n, 3);
    std::memcpy(c.midi, b, c.midiN);
    send(c);
}

bool Runtime::encoderToPatch() const { return current_ == 0 ? auxSub_ : patchSub_; }

// --------------------------------------------------------------------------------------------- audio
void Runtime::setHostClock(const HostClock &c) { clock_ = c; }

void Runtime::process(const float *inL, const float *inR, float *outL, float *outR, int n) {
    inProcess_.fetch_add(1);   // seq_cst, pairs with live_ in retire (Dekker)
    Instance *in = live_.load();
    if (!in) {
        inProcess_.fetch_sub(1);
        for (int i = 0; i < n; i++) { outL[i] = 0; outR[i] = 0; }
        return;
    }
    libpd_set_instance(in->pd);
    float ib[128], ob[128];
    for (int i = 0; i < n; i++) {
        const float l = inL[i], r = inR[i];   // read before writing: the host processes in place
        outL[i] = fout_[0][fpos_];
        outR[i] = fout_[1][fpos_];
        fin_[0][fpos_] = l; fin_[1][fpos_] = r;
        if (++fpos_ == 64) {
            fpos_ = 0;
            Command c;
            while (in->in.pop(c)) deliver(in, c);
            const double atFrame = (double)(i - 63);   // the tick's first frame, relative to this block's start
            orgext_set_tick_clock(clock_.valid, clock_.playing, clock_.bpm,
                                  clock_.beat + atFrame * clock_.bpm / 60.0 / opt_.sampleRate);
            for (int k = 0; k < 64; k++) { ib[2 * k] = fin_[0][k]; ib[2 * k + 1] = fin_[1][k]; }
            libpd_process_float(1, ib, ob);
            for (int k = 0; k < 64; k++) { fout_[0][k] = ob[2 * k]; fout_[1][k] = ob[2 * k + 1]; }
            // the patch's [pd~] sub-patches: their block for the parent's next tick
            for (int s = 0, ns = in->nsubs.load(std::memory_order_acquire); s < ns; s++) {
                Sub *sb = in->subs[s];
                if (sb->state.load(std::memory_order_acquire) != 2 || !sb->inst) continue;
                libpd_set_instance(sb->inst->pd);
                for (const auto &text : sb->toSub) {   // messages the parent sent to the [pd~]
                    sys_lock();
                    t_binbuf *b = binbuf_new();
                    binbuf_text(b, text.c_str(), text.size());
                    binbuf_eval(b, nullptr, 0, nullptr);
                    binbuf_free(b);
                    sys_unlock();
                }
                sb->toSub.clear();
                float sib[16 * 64], sob[16 * 64];
                for (int k = 0; k < 64; k++)
                    for (int c = 0; c < sb->nin; c++) sib[k * sb->nin + c] = sb->in[c * 64 + k];
                libpd_process_float(1, sib, sob);
                for (int k = 0; k < 64; k++)
                    for (int c = 0; c < sb->nout; c++) sb->out[c * 64 + k] = sob[k * sb->nout + c];
            }
            libpd_set_instance(in->pd);
        }
    }
    inProcess_.fetch_sub(1);
}

// --------------------------------------------------------------------------------------------- Pd -> host
void Runtime::drain(Instance *in) {
    if (!in) return;
    in->out.read([&](const uint8_t *p, uint32_t n) {
        if (!n) return;
        const uint8_t *e = p + n;
        const char kind = (char)*p++;
        if (kind == 'P') { hookPrint(in, (const char *)p); return; }
        if (kind == 'N') { if (e - p >= 4) hookMidi(in, p[0], p[1], p[2], p[3]); return; }
        if (kind != 'M') return;
        const char *recv = (const char *)p; p += std::strlen(recv) + 1;
        const char *sel = (const char *)p; p += std::strlen(sel) + 1;
        if (e - p < 2) return;
        const int argc = p[0] | p[1] << 8; p += 2;
        // decode into Pd-free vectors and handle
        std::vector<std::string> syms; std::vector<float> nums; std::vector<char> types;
        syms.push_back(sel); nums.push_back(0); types.push_back('s');
        for (int i = 0; i < argc && p < e; i++) {
            const char t = (char)*p++;
            if (t == 'f') { float f; std::memcpy(&f, p, 4); p += 4; syms.emplace_back(); nums.push_back(f); types.push_back('f'); }
            else { const char *s = (const char *)p; p += std::strlen(s) + 1; syms.emplace_back(s); nums.push_back(0); types.push_back('s'); }
        }
        if (std::strcmp(recv, "oscOut") == 0) handleOsc(syms, nums, types);
    });
    const uint32_t d = in->out.dropped.exchange(0);
    if (d && opt_.log) std::fprintf(opt_.log, "organelle: %u messages from Pd dropped (queue full)\n", d);
}

void Runtime::hookMessage(Instance *, const char *, const char *, int, const void *) {}

void Runtime::hookPrint(Instance *, const char *s) {
    printLine_ += s;
    size_t nl;
    while ((nl = printLine_.find('\n')) != std::string::npos) {
        const std::string line = printLine_.substr(0, nl);
        printLine_.erase(0, nl + 1);
        if (line.empty()) continue;
        // at most 50 lines a second reach the log (the MPC's journal lives in RAM): a patch that repeats an error
        // every block must not flood it
        const auto now = std::chrono::steady_clock::now();
        if (now - logWindow_ > std::chrono::seconds(1)) {
            if (logSkipped_ && opt_.log) std::fprintf(opt_.log, "organelle: pd: (%ld more lines not logged)\n", logSkipped_);
            logWindow_ = now; logLines_ = 0; logSkipped_ = 0;
        }
        if (opt_.log && logLines_++ < 50) std::fprintf(opt_.log, "organelle: pd: %s\n", line.c_str());
        else logSkipped_++;
        // knobs.txt: mother.pd looks for saved knob positions in every patch; most have none (as on an Organelle)
        const bool benign = line.find("knobs.txt") != std::string::npos;
        if (!benign && (line.find("error") != std::string::npos || line.find("couldn't create") != std::string::npos)) {
            std::lock_guard<std::mutex> g(errMutex_);
            lastError_ = line;
            errors_++;
        }
    }
}

void Runtime::hookMidi(Instance *, uint8_t a, uint8_t b, uint8_t c, int n) {
    if (midiOut_.size() < 4096) midiOut_.push_back({{a, b, c}, (uint8_t)n});
}

// Organelle patches live on a FAT USB stick, where case does not matter, and some depend on that ([declare -path
// cg-pd-library-local] for a folder CG-Pd-Library-Local). The MPC's drive is case-sensitive: a path that does not
// exist is looked up again, folder by folder, ignoring case. Only missing paths pay for it (mostly while loading).
static std::string resolveCase(const std::string &path) {
    struct stat st;
    if (path.empty() || path[0] != '/' || stat(path.c_str(), &st) == 0) return path;
    std::string cur;
    size_t i = 1;
    while (i <= path.size()) {
        size_t j = path.find('/', i);
        if (j == std::string::npos) j = path.size();
        const std::string comp = path.substr(i, j - i);
        i = j + 1;
        if (comp.empty()) continue;
        std::string next = cur + "/" + comp;
        if (lstat(next.c_str(), &st) != 0 && comp.find_first_of("*?[") == std::string::npos) {
            if (DIR *d = opendir(cur.empty() ? "/" : cur.c_str())) {
                while (dirent *e = readdir(d))
                    if (strcasecmp(e->d_name, comp.c_str()) == 0) { next = cur + "/" + e->d_name; break; }
                closedir(d);
            }
        }
        cur = next;
    }
    return cur;
}

bool Runtime::mapPath(Instance *in, const char *path, char *out, int size) const {
    char mapped[4096];
    const bool m = mapPathExact(in, path, mapped, sizeof mapped);
    const std::string r = resolveCase(m ? mapped : path);
    static const bool debug = getenv("ORG_PATHDEBUG") != nullptr;
    if (debug) std::fprintf(stderr, "organelle: path %s -> %s\n", path, r.c_str());
    if (!m && r == path) return false;
    std::snprintf(out, (size_t)size, "%s", r.c_str());
    return true;
}

bool Runtime::mapPathExact(Instance *in, const char *path, char *out, int size) const {
    struct Map { const char *from; std::string to; };
    const Map maps[] = {
        {"/tmp/patch", in->patchDir},
        {"/usbdrive", opt_.userDir},
        {"/sdcard", opt_.userDir},
        {"/tmp/state", opt_.userDir.empty() ? std::string() : opt_.userDir + "/state"},
        {"/root/version", opt_.motherDir + "/version"},
    };
    if (path[0] != '/' && path[0] && !in->patchDir.empty()) {   // relative: Pd runs in the patch's folder on an Organelle
        std::snprintf(out, (size_t)size, "%s/%s", in->patchDir.c_str(), path);
        return true;
    }
    for (const auto &m : maps) {
        const size_t l = std::strlen(m.from);
        if (m.to.empty() || std::strncmp(path, m.from, l) != 0 || (path[l] != 0 && path[l] != '/')) continue;
        std::snprintf(out, (size_t)size, "%s%s", m.to.c_str(), path + l);
        return true;
    }
    return false;
}

// --------------------------------------------------------------------------------------------- mother's OSC handlers
namespace {
bool isNum(const std::vector<char> &t, size_t i) { return i < t.size() && t[i] == 'f'; }
std::string fmtArgs(const std::vector<std::string> &s, const std::vector<float> &f, const std::vector<char> &t, size_t from) {
    std::string out;
    char b[64];
    for (size_t i = from; i < t.size(); i++) {
        if (t[i] == 's') { out += s[i]; out += ' '; }
        else if (f[i] == std::floor(f[i]) && std::fabs(f[i]) < 1e9) { std::snprintf(b, sizeof b, "%d ", (int)f[i]); out += b; }
        else { std::snprintf(b, sizeof b, "%g ", f[i]); out += b; }
    }
    return out;
}
int screenIndex(int s) { return (unsigned)(s - 1) < 5u ? s - 1 : 2; }   // gScreen: 1 AUX, 2 MENU, 3 PATCH, ...
} // namespace

void Runtime::handleOsc(const std::vector<std::string> &sy, const std::vector<float> &nu, const std::vector<char> &ty) {
    // sy[0] is the selector: "send", "sendtyped", or "list" whose first atom is "send"
    size_t a = 1;
    std::string sel = sy[0];
    if (sel == "list" && ty.size() > 1 && ty[1] == 's') { sel = sy[1]; a = 2; }
    if (sel != "send" && sel != "sendtyped") return;
    if (a >= ty.size() || ty[a] != 's') return;
    const std::string addr = sy[a];
    std::string types;
    size_t d = a + 1;   // first data atom
    if (sel == "sendtyped") { if (d < ty.size() && ty[d] == 's') types = sy[d]; d++; }
    auto I = [&](size_t k) { return (int)nu[d + k]; };
    auto has = [&](size_t count) { for (size_t k = 0; k < count; k++) if (!isNum(ty, d + k)) return false; return true; };

    if (addr.compare(0, 6, "/oled/") == 0) {
        const std::string c = addr.substr(6);
        if (c.compare(0, 5, "line/") == 0 && c.size() == 6) {
            const int line = c[5] - '0';
            if (line >= 1 && line <= 5) { oled_[2]->setLine(line, fmtArgs(sy, nu, ty, d).c_str()); oled_[2]->newScreen = 1; }
            return;
        }
        if (c.compare(0, 9, "aux/line/") == 0 && c.size() == 10) {
            const int line = c[9] - '0';
            if (line >= 1 && line <= 5) { oled_[0]->setLine(line, fmtArgs(sy, nu, ty, d).c_str()); oled_[0]->newScreen = 1; }
            return;
        }
        if (c == "invertline" || c == "aux/invertline") {
            OledScreen &s = *oled_[c == "invertline" ? 2 : 0];
            if (has(1)) s.invertLine(I(0) + 1);   // + 1 for backwards compatibility (as mother)
            s.newScreen = 1;
            return;
        }
        if (c == "aux/clear") { oled_[0]->clear(); oled_[0]->newScreen = 1; return; }
        if (c == "vumeter") {
            if (has(5)) { for (int k = 0; k < 5; k++) vu_[k] = I(k); oled_[current_]->newScreen = 1; }
            return;
        }
        if (c == "setscreen") { if (has(1)) { current_ = screenIndex(I(0)); oled_[current_]->newScreen = 1; } return; }
        if (!has(1)) return;
        OledScreen &s = *oled_[screenIndex(I(0))];
        if (c == "gFlip") { s.newScreen = 1; return; }
        s.newScreen = 0;
        if (c == "gShowInfoBar") { if (has(2)) s.showInfoBar = I(1) != 0; }
        else if (c == "gClear") { if (has(2) && I(1) == 1) s.clear(); }
        else if (c == "gInvert") { if (has(2) && I(1) == 1) s.invert_screen(); }
        else if (c == "gSetPixel") { if (has(4)) s.put_pixel((unsigned)I(3), (unsigned)I(1), (unsigned)I(2)); }
        else if (c == "gFillArea") { if (has(6)) s.fill_area((uint8_t)I(1), (uint8_t)I(2), (uint8_t)I(3), (uint8_t)I(4), (uint8_t)I(5)); }
        else if (c == "gInvertArea") { if (has(5)) s.invert_area((unsigned)I(1), (unsigned)I(2), (unsigned)I(3), (unsigned)I(4)); }
        else if (c == "gCircle") { if (has(5)) s.draw_circle((unsigned)I(1), (unsigned)I(2), (unsigned)I(3), (unsigned)I(4)); }
        else if (c == "gFilledCircle") { if (has(5)) s.draw_filled_circle((unsigned)I(1), (unsigned)I(2), (unsigned)I(3), (unsigned)I(4)); }
        else if (c == "gLine") { if (has(6)) s.draw_line(I(1), I(2), I(3), I(4), (unsigned)I(5)); }
        else if (c == "gBox") { if (has(6)) s.draw_box((uint8_t)I(1), (uint8_t)I(2), (uint8_t)I(3), (uint8_t)I(4), (uint8_t)I(5)); }
        else if (c == "gCharacter") {
            if (has(6)) {
                const int size = I(5);
                if (size == 8) s.put_char_small((unsigned char)I(1), (unsigned)I(2), (unsigned)I(3), (unsigned)I(4));
                else if (size == 16) s.put_char_arial16((unsigned char)I(1), (unsigned)I(2), (unsigned)I(3), (unsigned)I(4));
                else if (size == 24) s.put_char_arial24((unsigned char)I(1), (unsigned)I(2), (unsigned)I(3), (unsigned)I(4));
                else if (size == 32) s.put_char_arial32((unsigned char)I(1), (unsigned)I(2), (unsigned)I(3), (unsigned)I(4));
            }
        } else if (c == "gPrintln") {
            if (has(5)) s.println(fmtArgs(sy, nu, ty, d + 5).c_str(), I(1), I(2), I(3), I(4));
        } else if (c == "gWaveform" || c == "gFrame") {
            // blob data: the atoms after the screen number, one byte each; mother receives the blob with a 4-byte
            // header from packOSC (132 = 4 + 128 for gWaveform, 1028 = 4 + 1024 for gFrame)
            std::vector<uint8_t> blob;
            for (size_t k = d + 1; k < ty.size(); k++) blob.push_back(ty[k] == 'f' ? (uint8_t)(int)nu[k] : 0);
            const size_t want = c == "gWaveform" ? 128 : 1024;
            const uint8_t *data = blob.size() >= want + 4 ? blob.data() + 4 : blob.size() >= want ? blob.data() : nullptr;
            if (!data) return;
            if (c == "gFrame") std::memcpy(s.pix_buf, data, 1024);
            else for (int i = 1; i < 128; i++) s.draw_line(i - 1, data[i - 1], i, data[i], 1);
        }
        return;
    }
    if (addr == "/led") { if (has(1)) led_ = I(0); return; }
    if (addr == "/led/flash") { if (has(1)) ledFlash_ = I(0); return; }
    if (addr == "/enablepatchsub") { patchSub_ = has(1) ? I(0) != 0 : true; return; }
    if (addr == "/enableauxsub") { auxSub_ = has(1) ? I(0) != 0 : true; return; }
    if (addr == "/gohome") { goHome_ = true; return; }
    if (addr == "/patchLoaded" || addr == "/ready" || addr == "/midiConfig" || addr == "/pedalConfig") return;
    if (opt_.log) std::fprintf(opt_.log, "organelle: ignored %s\n", addr.c_str());
}

// --------------------------------------------------------------------------------------------- screen
void Runtime::step(double now) {
    Instance *in = live_.load(std::memory_order_acquire);
    drain(in);
    if (in) {
        serviceSubs(in);
        for (int k = 0; k < in->nsubs.load(std::memory_order_acquire); k++)
            if (in->subs[k]->state.load(std::memory_order_acquire) == 2) drain(in->subs[k]->inst);
    }
    if (now - lastRender_ >= 0.033 || lastRender_ < 0) {   // ~30 frames/s, as OLED_30FPS
        if (ledFlash_ > 0) ledFlash_--;
        lastRender_ = now;
        render();
    }
}

void Runtime::render() {
    OledScreen &s = *oled_[current_];
    if (!s.newScreen) return;
    s.newScreen = 0;
    if (current_ == 2 && s.showInfoBar) s.drawInfoBar(vu_[0], vu_[1], vu_[2], vu_[3], vu_[4]);
    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 128; x++) shown_[y * 128 + x] = s.get_pixel((unsigned)x, (unsigned)y) ? 15 : 0;
    shownCount_++;
}

uint32_t Runtime::frame(uint8_t levels[128 * 64]) const {
    std::memcpy(levels, shown_, sizeof shown_);
    return shownCount_;
}

} // namespace orgrt

// ------------------------------------------------------------------------------------------------- [pd~] bridge
// called by externals/pdtilde.c on the thread that owns the patch's instance (see Runtime::Sub)
using orgrt::Runtime;
extern "C" {
void *orgrt_sub_new(int nin, int nout) {
    auto *in = (Runtime::Instance *)libpd_get_instancedata();
    if (!in || in->self) return nullptr;   // no [pd~] inside a [pd~]
    const int n = in->nsubs.load();
    if (n >= 8) return nullptr;
    auto *s = new Runtime::Sub();
    s->parent = in; s->nin = std::min(nin, 16); s->nout = std::min(nout, 16);
    in->subs[n] = s;
    in->nsubs.store(n + 1, std::memory_order_release);
    return s;
}
void orgrt_sub_start(void *p, const char *dir, const char *file) {
    auto *s = (Runtime::Sub *)p;
    if (!s || s->state.load() != 0) return;
    s->dir = dir; s->file = file;
    s->state.store(1, std::memory_order_release);
}
void orgrt_sub_stop(void *p) {
    auto *s = (Runtime::Sub *)p;
    if (s && s->state.load() == 2) s->state.store(3, std::memory_order_release);
}
void orgrt_sub_free(void *p) {
    auto *s = (Runtime::Sub *)p;
    if (!s) return;
    s->objectGone.store(true);
    int st = 2;
    s->state.compare_exchange_strong(st, 3);
}
void orgrt_sub_send(void *p, const char *text) {
    auto *s = (Runtime::Sub *)p;
    if (s && s->toSub.size() < 256) s->toSub.emplace_back(text);
}
void orgrt_sub_io(void *p, t_sample **in, t_sample **out, int n) {
    auto *s = (Runtime::Sub *)p;
    const bool on = s && n == 64 && s->state.load(std::memory_order_acquire) == 2;
    if (s) for (int c = 0; c < s->nin; c++) if (in[c]) std::memcpy(s->in + c * 64, in[c], sizeof(float) * 64);
    const int nout = s ? s->nout : 0;
    for (int c = 0; c < nout; c++)
        if (on) std::memcpy(out[c], s->out + c * 64, sizeof(float) * 64);
        else std::memset(out[c], 0, sizeof(float) * (size_t)n);
}
int orgrt_sub_take(void *p, char *buf, int size) {
    auto *s = (Runtime::Sub *)p;
    if (!s || s->fromSub.empty()) return 0;
    std::snprintf(buf, (size_t)size, "%s", s->fromSub.front().c_str());
    s->fromSub.erase(s->fromSub.begin());
    return 1;
}
void orgrt_sub_stdout(const char *text) {
    auto *in = (Runtime::Instance *)libpd_get_instancedata();
    if (in && in->self && in->self->fromSub.size() < 256) in->self->fromSub.emplace_back(text);
}
}

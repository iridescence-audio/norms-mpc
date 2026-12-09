// SPDX-License-Identifier: GPL-3.0-or-later
#include "alsa_hook.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <vector>

#if defined(__linux__)
#include <dlfcn.h>
#include <elf.h>
#include <link.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <cstring>
#endif

namespace alsahook {

Stats &stats() {
    static Stats s;
    return s;
}

const char *sourceName(int source) {
    return source == 1 ? "Main 1/2" : source == 2 ? "Out 3/4" : source == 3 ? "Out 5/6" : "physical";
}

#if !defined(__linux__)
int install(std::string &what) { what = "not Linux"; return 0; }
void uninstall() {}
bool installed() { return false; }
std::string describeStreams() { return "not Linux"; }
#else

namespace {

typedef long sframes_t;
typedef unsigned long uframes_t;
typedef sframes_t (*rw_i_t)(void *pcm, void *buf, uframes_t frames);
typedef sframes_t (*rw_n_t)(void *pcm, void **bufs, uframes_t frames);

rw_i_t real_readi = nullptr, real_writei = nullptr;
rw_n_t real_readn = nullptr, real_writen = nullptr;

inline uint64_t nowNs() {
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

void note(DirStats &d, uint32_t kind, sframes_t r, uframes_t frames, uint64_t t0, uint64_t t1) {
    Stats &s = stats();
    d.calls.fetch_add(1, std::memory_order_relaxed);
    if (r > 0) d.frames.fetch_add((uint64_t)r, std::memory_order_relaxed);
    if (r < 0) d.errors.fetch_add(1, std::memory_order_relaxed);
    else if ((uframes_t)r < frames) d.shortReturns.fetch_add(1, std::memory_order_relaxed);
    d.lastReturn.store(r, std::memory_order_relaxed);
    const uint32_t us = (uint32_t)((t1 - t0) / 1000);
    if (us > d.maxCallUs.load(std::memory_order_relaxed)) d.maxCallUs.store(us, std::memory_order_relaxed);
    if (us < d.minCallUs.load(std::memory_order_relaxed)) d.minCallUs.store(us, std::memory_order_relaxed);
    const uint64_t last = d.lastCallNs.exchange(t0, std::memory_order_relaxed);
    if (last) {
        const uint64_t gap = (t0 - last) / 1000;
        if (gap < 10000000 && gap > d.maxGapUs.load(std::memory_order_relaxed)) d.maxGapUs.store((uint32_t)gap, std::memory_order_relaxed);
    }
    const uint32_t i = s.orderLen.load(std::memory_order_relaxed);
    if (i < 64) { s.order[i].store(kind, std::memory_order_relaxed); s.orderLen.store(i + 1, std::memory_order_relaxed); }
}

void peakOf(DirStats &d, const void *buf, sframes_t frames, int ch, int bytes) {
    if (!buf || frames <= 0 || ch <= 0) return;
    const size_t n = (size_t)frames * (size_t)ch;
    float pk = d.peak.load(std::memory_order_relaxed);
    if (bytes == 4) {
        const int32_t *p = (const int32_t *)buf;
        for (size_t i = 0; i < n; i++) { const float v = std::abs((float)p[i]) / 2147483648.f; if (v > pk) pk = v; }
    } else if (bytes == 2) {
        const int16_t *p = (const int16_t *)buf;
        for (size_t i = 0; i < n; i++) { const float v = std::abs((float)p[i]) / 32768.f; if (v > pk) pk = v; }
    } else return;
    d.peak.store(pk, std::memory_order_relaxed);
}

// per-channel levels of an interleaved 32-bit block
void channelLevels(const int32_t *p, sframes_t frames, int ch, std::atomic<float> *peak, std::atomic<int32_t> *mn, std::atomic<int32_t> *mx, int maxCh) {
    if (!p || frames <= 0 || ch <= 0) return;
    const int c = ch < maxCh ? ch : maxCh;
    for (int k = 0; k < c; k++) {
        float pk = peak[k].load(std::memory_order_relaxed);
        int32_t lo = mn ? mn[k].load(std::memory_order_relaxed) : 0, hi = mx ? mx[k].load(std::memory_order_relaxed) : 0;
        for (sframes_t f = 0; f < frames; f++) {
            const int32_t v = p[(size_t)f * (size_t)ch + (size_t)k];
            const float a = std::abs((float)v) / 2147483648.f;
            if (a > pk) pk = a;
            if (v < lo) lo = v;
            if (v > hi) hi = v;
        }
        peak[k].store(pk, std::memory_order_relaxed);
        if (mn) { mn[k].store(lo, std::memory_order_relaxed); mx[k].store(hi, std::memory_order_relaxed); }
    }
}

// the loop: stereo frames of the chosen output pair, written by w_writei, taken by w_readi (both on the app's one
// audio thread: write a period, then read one). Kept to the newest period so the delay stays one period.
constexpr size_t kRing = 4096;
int32_t g_ring[kRing * 2];
std::atomic<size_t> g_ringW{0}, g_ringR{0};
int g_hotPeriods = 0;   // consecutive periods of a full-scale loop (feedback guard)

sframes_t w_readi(void *pcm, void *buf, uframes_t frames) {
    Stats &s = stats();
    s.pcmRead.store(pcm, std::memory_order_relaxed);
    const uint64_t t0 = nowNs();
    const sframes_t r = real_readi(pcm, buf, frames);   // the hardware read always happens: it paces the app
    note(s.read, 1, r, frames, t0, nowNs());
    const int ch = s.readChannels.load(std::memory_order_relaxed), bytes = s.readBytes.load(std::memory_order_relaxed);
    peakOf(s.read, buf, r, ch, bytes);
    if (bytes == 4) channelLevels((const int32_t *)buf, r, ch, s.inPeak, nullptr, nullptr, 2);
    const int src = s.source.load(std::memory_order_relaxed);
    if (src > 0 && r > 0 && ch == 2 && bytes == 4) {
        int32_t *out = (int32_t *)buf;
        // a fixed delay: each read starts (one period + delayFrames) behind the newest frame written, so the loop
        // is the output exactly that much later (frames from before the loop started are silence)
        const size_t w = g_ringW.load(std::memory_order_acquire);
        int dly = s.delayFrames.load(std::memory_order_relaxed);
        if (dly < 0) dly = 0;
        if (dly > (int)(kRing / 2)) dly = (int)(kRing / 2);
        const long long start = (long long)w - (long long)r - (long long)dly;
        float pk = 0;
        for (sframes_t f = 0; f < r; f++) {
            int32_t L = 0, R = 0;
            const long long idx = start + f;
            if (idx >= 0 && (size_t)idx < w) { const size_t at = ((size_t)idx % kRing) * 2; L = g_ring[at]; R = g_ring[at + 1]; }
            out[2 * f] = L; out[2 * f + 1] = R;
            const float a = std::fmax(std::abs((float)L), std::abs((float)R)) / 2147483648.f;
            if (a > pk) pk = a;
        }
        g_ringR.store(w, std::memory_order_release);
        s.substituted.fetch_add(1, std::memory_order_relaxed);
        if (pk >= 0.999f) {
            if (++g_hotPeriods >= 17) { s.source.store(0, std::memory_order_relaxed); s.guardTrips.fetch_add(1, std::memory_order_relaxed); g_hotPeriods = 0; }
        } else g_hotPeriods = 0;
    }
    return r;
}
sframes_t w_writei(void *pcm, void *buf, uframes_t frames) {
    Stats &s = stats();
    s.pcmWrite.store(pcm, std::memory_order_relaxed);
    const int ch = s.writeChannels.load(std::memory_order_relaxed), bytes = s.writeBytes.load(std::memory_order_relaxed);
    peakOf(s.write, buf, (sframes_t)frames, ch, bytes);
    if (bytes == 4) {
        const int32_t *p = (const int32_t *)buf;
        channelLevels(p, (sframes_t)frames, ch, s.outPeak, s.outMin, s.outMax, 8);
        const int src = s.source.load(std::memory_order_relaxed);
        const int c0 = 2 * (src - 1);
        if (src > 0 && c0 + 1 < ch) {   // the chosen pair into the loop
            size_t w = g_ringW.load(std::memory_order_relaxed);
            for (uframes_t f = 0; f < frames; f++, w++) {
                const size_t at = (w % kRing) * 2;
                g_ring[at] = p[(size_t)f * (size_t)ch + (size_t)c0];
                g_ring[at + 1] = p[(size_t)f * (size_t)ch + (size_t)c0 + 1];
            }
            g_ringW.store(w, std::memory_order_release);
        }
    }
    const uint64_t t0 = nowNs();
    const sframes_t r = real_writei(pcm, buf, frames);
    note(s.write, 2, r, frames, t0, nowNs());
    return r;
}
sframes_t w_readn(void *pcm, void **bufs, uframes_t frames) { stats().readn.fetch_add(1, std::memory_order_relaxed); return real_readn(pcm, bufs, frames); }
sframes_t w_writen(void *pcm, void **bufs, uframes_t frames) { stats().writen.fetch_add(1, std::memory_order_relaxed); return real_writen(pcm, bufs, frames); }

struct Patched { void **slot; void *original; void *wrapper; };
std::mutex g_mutex;
std::vector<Patched> g_patched;
bool g_pinned = false;

// protection of the page holding `addr`, from /proc/self/maps (PROT_* bits; -1 if not found)
int protectionOf(uintptr_t addr) {
    FILE *f = std::fopen("/proc/self/maps", "r");
    if (!f) return -1;
    char line[512];
    int prot = -1;
    while (std::fgets(line, sizeof line, f)) {
        unsigned long lo, hi;
        char perms[5] = {0};
        if (std::sscanf(line, "%lx-%lx %4s", &lo, &hi, perms) != 3) continue;
        if (addr >= lo && addr < hi) {
            prot = (perms[0] == 'r' ? PROT_READ : 0) | (perms[1] == 'w' ? PROT_WRITE : 0) | (perms[2] == 'x' ? PROT_EXEC : 0);
            break;
        }
    }
    std::fclose(f);
    return prot;
}

bool writeSlot(void **slot, void *value) {
    const long page = sysconf(_SC_PAGESIZE);
    const uintptr_t base = (uintptr_t)slot & ~(uintptr_t)(page - 1);
    const int prot = protectionOf((uintptr_t)slot);
    if (prot < 0) return false;
    if (!(prot & PROT_WRITE) && mprotect((void *)base, (size_t)page, prot | PROT_WRITE) != 0) return false;
    __atomic_store_n(slot, value, __ATOMIC_SEQ_CST);
    if (!(prot & PROT_WRITE)) mprotect((void *)base, (size_t)page, prot);
    return true;
}

struct Target { const char *name; void *wrapper; };

struct Walk { int index = 0; uintptr_t base = 0; const ElfW(Phdr) *phdr = nullptr; int phnum = 0; };
int firstObject(dl_phdr_info *info, size_t, void *data) {
    Walk *w = static_cast<Walk *>(data);
    if (w->index++ == 0) { w->base = info->dlpi_addr; w->phdr = info->dlpi_phdr; w->phnum = info->dlpi_phnum; return 1; }
    return 0;
}

#if defined(__LP64__)
#define HOOK_R_SYM(i) ELF64_R_SYM(i)
#else
#define HOOK_R_SYM(i) ELF32_R_SYM(i)
#endif

} // namespace

int install(std::string &what) {
    std::lock_guard<std::mutex> g(g_mutex);
    if (!g_patched.empty()) { what = "already installed"; return (int)g_patched.size(); }
    if (!g_pinned) {   // keep this code loaded for the life of the process: a wrapper may be running at any time
        Dl_info di;
        if (dladdr((void *)&install, &di) && di.dli_fname) g_pinned = dlopen(di.dli_fname, RTLD_NOW | RTLD_NODELETE) != nullptr;
        if (!g_pinned) { what = "could not pin the plugin in memory"; return 0; }
    }
    real_readi = (rw_i_t)dlsym(RTLD_DEFAULT, "snd_pcm_readi");
    real_writei = (rw_i_t)dlsym(RTLD_DEFAULT, "snd_pcm_writei");
    real_readn = (rw_n_t)dlsym(RTLD_DEFAULT, "snd_pcm_readn");
    real_writen = (rw_n_t)dlsym(RTLD_DEFAULT, "snd_pcm_writen");
    if (!real_readi || !real_writei) { what = "libasound not loaded in this process"; return 0; }
    const Target targets[] = {{"snd_pcm_readi", (void *)&w_readi}, {"snd_pcm_writei", (void *)&w_writei},
                              {"snd_pcm_readn", (void *)&w_readn}, {"snd_pcm_writen", (void *)&w_writen}};

    Walk w;
    dl_iterate_phdr(firstObject, &w);
    if (!w.phdr) { what = "no main program"; return 0; }
    const ElfW(Dyn) *dyn = nullptr;
    for (int i = 0; i < w.phnum; i++)
        if (w.phdr[i].p_type == PT_DYNAMIC) dyn = (const ElfW(Dyn) *)(w.base + w.phdr[i].p_vaddr);
    if (!dyn) { what = "main program has no dynamic section"; return 0; }
    // glibc relocates these in place for most targets; a value below the load address is still file-relative
    auto addr = [&](uintptr_t v) { return v < w.base ? w.base + v : v; };
    const ElfW(Sym) *symtab = nullptr;
    const char *strtab = nullptr;
    uintptr_t jmprel = 0, rel = 0, rela = 0;
    size_t jmprelSz = 0, relSz = 0, relaSz = 0;
    long pltrel = 0;
    for (const ElfW(Dyn) *d = dyn; d->d_tag != DT_NULL; d++) {
        switch (d->d_tag) {
        case DT_SYMTAB: symtab = (const ElfW(Sym) *)addr(d->d_un.d_ptr); break;
        case DT_STRTAB: strtab = (const char *)addr(d->d_un.d_ptr); break;
        case DT_JMPREL: jmprel = addr(d->d_un.d_ptr); break;
        case DT_PLTRELSZ: jmprelSz = d->d_un.d_val; break;
        case DT_PLTREL: pltrel = (long)d->d_un.d_val; break;
        case DT_REL: rel = addr(d->d_un.d_ptr); break;
        case DT_RELSZ: relSz = d->d_un.d_val; break;
        case DT_RELA: rela = addr(d->d_un.d_ptr); break;
        case DT_RELASZ: relaSz = d->d_un.d_val; break;
        }
    }
    if (!symtab || !strtab) { what = "no symbol table"; return 0; }
    int found = 0, failed = 0, foreign = 0;
    Dl_info mi;   // the main program's mapping (its base as dladdr reports it, also for a fixed-address program)
    void *mainBase = dladdr((const void *)w.phdr, &mi) ? mi.dli_fbase : nullptr;
    auto consider = [&](uintptr_t offset, uintptr_t info) {
        const char *name = strtab + symtab[HOOK_R_SYM(info)].st_name;
        for (const Target &t : targets) {
            if (std::strcmp(name, t.name) != 0) continue;
            void **slot = (void **)(w.base + offset);
            void *old = __atomic_load_n(slot, __ATOMIC_SEQ_CST);
            // an unbound slot points into the main program (lazy binding); a bound one at libasound. Anything else
            // is another hook (a second copy of this code in another plugin): leave everything alone
            Dl_info oi;
            const bool known = dladdr(old, &oi) != 0;
            const bool inMain = known && oi.dli_fbase == mainBase;
            const bool inAsound = known && oi.dli_fname && std::strstr(oi.dli_fname, "libasound");
            if (!inMain && !inAsound && old != nullptr) { foreign++; continue; }
            if (writeSlot(slot, t.wrapper)) { g_patched.push_back({slot, old, t.wrapper}); found++; }
            else failed++;
        }
    };
    auto walkRel = [&](uintptr_t at, size_t bytes) {
        for (const ElfW(Rel) *r = (const ElfW(Rel) *)at; (uintptr_t)(r + 1) <= at + bytes; r++) consider(r->r_offset, r->r_info);
    };
    auto walkRela = [&](uintptr_t at, size_t bytes) {
        for (const ElfW(Rela) *r = (const ElfW(Rela) *)at; (uintptr_t)(r + 1) <= at + bytes; r++) consider(r->r_offset, r->r_info);
    };
    if (jmprel) { if (pltrel == DT_RELA) walkRela(jmprel, jmprelSz); else walkRel(jmprel, jmprelSz); }
    if (rel) walkRel(rel, relSz);     // GLOB_DAT slots (calls through the GOT without a PLT)
    if (rela) walkRela(rela, relaSz);
    char buf[200];
    if (foreign) {   // undo whatever was patched: one hook per process
        for (auto &p : g_patched) writeSlot(p.slot, p.original);
        g_patched.clear();
        what = "another plugin already hooks the audio (remove Loopback Probe or the other copy)";
        return 0;
    }
    std::snprintf(buf, sizeof buf, "%d slot(s) hooked%s (main program at 0x%lx)", found, failed ? ", some could not be written" : "", (unsigned long)w.base);
    what = buf;
    return found;
}

void uninstall() {
    std::lock_guard<std::mutex> g(g_mutex);
    for (auto &p : g_patched)
        if (__atomic_load_n(p.slot, __ATOMIC_SEQ_CST) == p.wrapper) writeSlot(p.slot, p.original);
    g_patched.clear();
}

bool installed() {
    std::lock_guard<std::mutex> g(g_mutex);
    return !g_patched.empty();
}

std::string describeStreams() {
    typedef int (*params_malloc_t)(void **);
    typedef void (*params_free_t)(void *);
    typedef int (*params_current_t)(void *, void *);
    typedef int (*get_uint_t)(const void *, unsigned int *);
    typedef int (*get_rate_t)(const void *, unsigned int *, int *);
    typedef int (*get_period_t)(const void *, unsigned long *, int *);
    typedef int (*get_buffer_t)(const void *, unsigned long *);
    typedef int (*get_format_t)(const void *, int *);
    typedef const char *(*name_t)(void *);
    typedef const char *(*format_name_t)(int);
    typedef int (*width_t)(int);
    auto pm = (params_malloc_t)dlsym(RTLD_DEFAULT, "snd_pcm_hw_params_malloc");
    auto pf = (params_free_t)dlsym(RTLD_DEFAULT, "snd_pcm_hw_params_free");
    auto pc = (params_current_t)dlsym(RTLD_DEFAULT, "snd_pcm_hw_params_current");
    auto gch = (get_uint_t)dlsym(RTLD_DEFAULT, "snd_pcm_hw_params_get_channels");
    auto grate = (get_rate_t)dlsym(RTLD_DEFAULT, "snd_pcm_hw_params_get_rate");
    auto gper = (get_period_t)dlsym(RTLD_DEFAULT, "snd_pcm_hw_params_get_period_size");
    auto gbuf = (get_buffer_t)dlsym(RTLD_DEFAULT, "snd_pcm_hw_params_get_buffer_size");
    auto gfmt = (get_format_t)dlsym(RTLD_DEFAULT, "snd_pcm_hw_params_get_format");
    auto pname = (name_t)dlsym(RTLD_DEFAULT, "snd_pcm_name");
    auto fname = (format_name_t)dlsym(RTLD_DEFAULT, "snd_pcm_format_name");
    auto fwidth = (width_t)dlsym(RTLD_DEFAULT, "snd_pcm_format_physical_width");
    if (!pm || !pf || !pc || !gch || !grate || !gper || !gbuf || !gfmt || !pname || !fname || !fwidth) return "libasound functions missing";
    Stats &s = stats();
    std::string out;
    for (int dir = 0; dir < 2; dir++) {
        void *pcm = dir == 0 ? s.pcmRead.load() : s.pcmWrite.load();
        out += dir == 0 ? "capture: " : " | playback: ";
        if (!pcm) { out += "not seen"; continue; }
        void *hp = nullptr;
        if (pm(&hp) < 0 || !hp) { out += "?"; continue; }
        unsigned int ch = 0, rate = 0;
        unsigned long period = 0, buffer = 0;
        int fmt = -1, d = 0;
        if (pc(pcm, hp) == 0) { gch(hp, &ch); grate(hp, &rate, &d); gper(hp, &period, &d); gbuf(hp, &buffer); gfmt(hp, &fmt); }
        pf(hp);
        char line[200];
        std::snprintf(line, sizeof line, "%s %s %u ch %u Hz period %lu buffer %lu", pname(pcm) ? pname(pcm) : "?",
                      fmt >= 0 ? fname(fmt) : "?", ch, rate, period, buffer);
        out += line;
        const int bytes = fmt >= 0 ? fwidth(fmt) / 8 : 0;
        if (dir == 0) { s.readChannels.store((int)ch); s.readBytes.store(bytes); }
        else { s.writeChannels.store((int)ch); s.writeBytes.store(bytes); }
    }
    return out;
}
#endif

} // namespace alsahook

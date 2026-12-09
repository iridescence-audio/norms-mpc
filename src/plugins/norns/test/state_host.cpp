// Project state through the VST2 chunk calls: A (defaults) -> edit one value -> B -> B's chunk must carry it.
#include <dlfcn.h>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>
#include "mpc_vst2_abi.h"
static VstIntPtr host(AEffect *, VstInt32 op, VstInt32, VstIntPtr, void *, float) { return op == 1 ? 2400 : 0; }
typedef AEffect *(*Main)(audioMasterCallback);
static void run(AEffect *e, double secs) {
    std::vector<float> L(128), R(128); float *io[2] = {L.data(), R.data()};
    auto start = std::chrono::steady_clock::now();
    for (long f = 0; f < (long)(secs * 44100); f += 128) {
        for (int i = 0; i < 128; i++) L[i] = R[i] = 0.f;
        e->processReplacing(e, io, io, 128);
        std::this_thread::sleep_until(start + std::chrono::microseconds((long long)((f + 128) * 1e6 / 44100.0)));
    }
}
static AEffect *open(Main m) {
    AEffect *e = m(host);
    e->dispatcher(e, effOpen, 0, 0, nullptr, 0); e->dispatcher(e, effSetSampleRate, 0, 0, nullptr, 44100);
    e->dispatcher(e, effSetBlockSize, 0, 128, nullptr, 0); e->dispatcher(e, effMainsChanged, 0, 1, nullptr, 0);
    return e;
}
static std::string chunk(AEffect *e) { void *p = nullptr; VstIntPtr n = e->dispatcher(e, effGetChunk, 0, 0, &p, 0); return std::string((char *)p, (size_t)n); }
static std::string extra(const std::string &c) {
    size_t k = c.find("nornsrt-state 2\n");
    if (k == std::string::npos) k = c.find("nornsrt-state 1\n");
    return k == std::string::npos ? "" : c.substr(k);
}
int main(int, char **argv) {
    void *lib = dlopen(argv[1], RTLD_NOW); if (!lib) { printf("%s\n", dlerror()); return 1; }
    Main m = (Main)dlsym(lib, "VSTPluginMain");
    AEffect *a = open(m); run(a, 3.0);
    std::string ca = chunk(a), xa = extra(ca);
    printf("A: chunk %zu bytes, state %zu bytes, first line after header: %s\n", ca.size(), xa.size(), xa.substr(16, xa.find('\n', 16) - 16).c_str());
    a->dispatcher(a, effMainsChanged, 0, 0, nullptr, 0); a->dispatcher(a, effClose, 0, 0, nullptr, 0);
    // edit: rev_pre_delay 60.0 -> 80.0, fix the extra length (u32 just before the state text)
    // v2: the pset block is length-prefixed ("pset <bytes>\n"); edit the value and fix the length
    std::string xb = xa; size_t k = xb.find("\"rev_pre_delay\": "); size_t e2 = xb.find('\n', k);
    const long delta = (long)std::string("\"rev_pre_delay\": 80.0").size() - (long)(e2 - k);
    xb.replace(k, e2 - k, "\"rev_pre_delay\": 80.0");
    size_t ph = xb.find("\npset ");
    if (ph != std::string::npos) {
        size_t pe = xb.find('\n', ph + 1);
        long len = std::atol(xb.c_str() + ph + 6) + delta;
        xb.replace(ph + 6, pe - (ph + 6), std::to_string(len));
    }
    std::string cb = ca.substr(0, ca.size() - xa.size() - 4); uint32_t len = (uint32_t)xb.size(); cb.append((char *)&len, 4); cb += xb;
    AEffect *b = open(m);
    b->dispatcher(b, effSetChunk, 0, (VstIntPtr)cb.size(), (void *)cb.data(), 0);
    b->setParameter(b, 7, 0.f);   // the stored index now points at another script (bundle changed): found by name
    printf("B: chunk set; right after: %s\n", extra(chunk(b)).find("\"rev_pre_delay\": 80.0") != std::string::npos ? "carries 80.0 (pending)" : "MISSING");
    run(b, 5.0);
    std::string xb2 = extra(chunk(b));
    size_t q = xb2.find("\"rev_pre_delay\": ");
    printf("B after 5 s: %s\n", xb2.substr(q, xb2.find('\n', q) - q).c_str());
    char sc[256] = {0}; b->dispatcher(b, effGetParamDisplay, 7, 0, sc, 0);
    printf("B script: %s\n", sc);
    b->dispatcher(b, effMainsChanged, 0, 0, nullptr, 0); b->dispatcher(b, effClose, 0, 0, nullptr, 0);
    printf("closed\n");
}

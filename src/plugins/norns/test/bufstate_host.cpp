// Buffers in the project: instance A records a Cranes loop (K2 record / K2 loop) from a tone; its chunk is loaded
// into a fresh instance B that only gets silence. B must play the loop back (no recording of its own).
#include <dlfcn.h>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>
#include "mpc_vst2_abi.h"
static VstIntPtr host(AEffect *, VstInt32 op, VstInt32, VstIntPtr, void *, float) { return op == 1 ? 2400 : 0; }
typedef AEffect *(*Main)(audioMasterCallback);
static AEffect *open(Main m) {
    AEffect *e = m(host);
    e->dispatcher(e, effOpen, 0, 0, nullptr, 0); e->dispatcher(e, effSetSampleRate, 0, 0, nullptr, 44100);
    e->dispatcher(e, effSetBlockSize, 0, 128, nullptr, 0); e->dispatcher(e, effMainsChanged, 0, 1, nullptr, 0);
    return e;
}
static void close(AEffect *e) { e->dispatcher(e, effMainsChanged, 0, 0, nullptr, 0); e->dispatcher(e, effClose, 0, 0, nullptr, 0); }
// run in real time; tone while t < toneUntil; returns the RMS of each second
static std::vector<double> run(AEffect *e, double secs, double toneUntil, const std::vector<std::pair<double, float>> &k2) {
    std::vector<float> L(128), R(128); float *io[2] = {L.data(), R.data()};
    std::vector<double> rms((size_t)secs + 1, 0);
    auto t0 = std::chrono::steady_clock::now(); long f = 0; size_t ki = 0;
    while (f < (long)(secs * 44100)) {
        const double t = f / 44100.0;
        while (ki < k2.size() && k2[ki].first <= t) { e->setParameter(e, 5, k2[ki].second); ki++; }   // K2 = parameter 5
        for (int i = 0; i < 128; i++, f++) {
            const double tt = f / 44100.0;
            L[i] = R[i] = tt < toneUntil ? (float)(0.25 * std::sin(2 * M_PI * 440 * tt) * (0.5 + 0.5 * std::sin(2 * M_PI * 3 * tt))) : 0.f;
        }
        e->processReplacing(e, io, io, 128);
        for (int i = 0; i < 128; i++) rms[(size_t)(t)] += L[i] * L[i];
        std::this_thread::sleep_until(t0 + std::chrono::microseconds((long long)(f * 1e6 / 44100.0)));
    }
    for (auto &x : rms) x = std::sqrt(x / 44100.0);
    return rms;
}
int main(int, char **argv) {
    void *lib = dlopen(argv[1], RTLD_NOW); if (!lib) { printf("%s\n", dlerror()); return 1; }
    Main m = (Main)dlsym(lib, "VSTPluginMain");
    AEffect *a = open(m);
    run(a, 9.0, 5.0, {{1.5, 1.f}, {1.6, 0.f}, {4.5, 1.f}, {4.6, 0.f}});   // record 1.6..4.6 s, then loop
    void *p = nullptr; VstIntPtr n = a->dispatcher(a, effGetChunk, 0, 0, &p, 0);
    std::string chunk((char *)p, (size_t)n);
    const size_t bh = chunk.find("buffers ");
    printf("A: chunk %.1f MB, %s\n", n / 1048576.0, bh == std::string::npos ? "no buffers" : chunk.substr(bh, chunk.find('\n', bh) - bh).c_str());
    close(a);
    AEffect *b = open(m);
    b->dispatcher(b, effSetChunk, 0, (VstIntPtr)chunk.size(), (void *)chunk.data(), 0);
    auto rms = run(b, 8.0, 0.0, {});   // silence in: anything audible is the restored loop
    double later = 0; for (int s = 4; s < 8; s++) later = std::max(later, rms[(size_t)s]);
    printf("B (silent input) rms per second:"); for (int s = 0; s < 8; s++) printf(" %.3f", rms[(size_t)s]); printf("\n");
    printf("restored loop: %s\n", later > 0.03 ? "PASS" : "FAIL");
    close(b);
}

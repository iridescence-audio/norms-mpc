// Two instances in one process, like two MPC tracks: A runs barcode; B is created while A runs, receives A's chunk
// (as when a track is duplicated) and runs barcode too. Both are processed from one audio thread for N seconds.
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
static AEffect *open(Main m) {
    AEffect *e = m(host);
    e->dispatcher(e, effOpen, 0, 0, nullptr, 0); e->dispatcher(e, effSetSampleRate, 0, 0, nullptr, 44100);
    e->dispatcher(e, effSetBlockSize, 0, 128, nullptr, 0); e->dispatcher(e, effMainsChanged, 0, 1, nullptr, 0);
    return e;
}
static int scriptIndex(AEffect *e, const char *name) {   // Script is parameter 7, 0..255
    for (int i = 0; i < 256; i++) {
        e->setParameter(e, 7, i / 255.f);
        char t[256] = {0}; e->dispatcher(e, effGetParamDisplay, 7, 0, t, 0);
        if (!std::strcmp(t, name)) return i;
    }
    return -1;
}
int main(int argc, char **argv) {
    void *lib = dlopen(argv[1], RTLD_NOW); if (!lib) { printf("%s\n", dlerror()); return 1; }
    const double secs = argc > 2 ? atof(argv[2]) : 25;
    Main m = (Main)dlsym(lib, "VSTPluginMain");
    AEffect *a = open(m);
    const int bc = scriptIndex(a, "barcode");
    a->setParameter(a, 7, bc / 255.f);
    printf("barcode is script %d\n", bc); fflush(stdout);
    std::vector<float> L(128), R(128), L2(128), R2(128); float *io[2] = {L.data(), R.data()}, *io2[2] = {L2.data(), R2.data()};
    AEffect *b = nullptr;
    auto t0 = std::chrono::steady_clock::now(); long f = 0;
    while (f < (long)(secs * 44100)) {
        const double t = f / 44100.0;
        if (!b && t >= 4.0) {   // duplicate the track: chunk of A into a new instance B
            void *p = nullptr; VstIntPtr n = a->dispatcher(a, effGetChunk, 0, 0, &p, 0);
            std::string c((char *)p, (size_t)n);
            b = open(m);
            b->dispatcher(b, effSetChunk, 0, (VstIntPtr)c.size(), (void *)c.data(), 0);
            b->setParameter(b, 7, bc / 255.f);
            printf("B created at %.1f s with a %zu-byte chunk\n", t, c.size()); fflush(stdout);
        }
        if (b && std::fabs(t - 10.0) < 0.0015) { void *p = nullptr; b->dispatcher(b, effGetChunk, 0, 0, &p, 0); a->dispatcher(a, effGetChunk, 0, 0, &p, 0); }
        for (int i = 0; i < 128; i++, f++) { L[i] = R[i] = L2[i] = R2[i] = 0.2f * (float)std::sin(2 * M_PI * 220 * f / 44100.0); }
        a->processReplacing(a, io, io, 128);
        if (b) b->processReplacing(b, io2, io2, 128);
        std::this_thread::sleep_until(t0 + std::chrono::microseconds((long long)(f * 1e6 / 44100.0)));
    }
    char sa[256] = {0}, sb[256] = {0};
    a->dispatcher(a, effGetParamDisplay, 9, 0, sa, 0); if (b) b->dispatcher(b, effGetParamDisplay, 9, 0, sb, 0);
    printf("A status \"%s\", B status \"%s\"\n", sa, sb);
    if (b) { b->dispatcher(b, effMainsChanged, 0, 0, nullptr, 0); b->dispatcher(b, effClose, 0, 0, nullptr, 0); }
    a->dispatcher(a, effMainsChanged, 0, 0, nullptr, 0); a->dispatcher(a, effClose, 0, 0, nullptr, 0);
    printf("twin: survived\n");
}

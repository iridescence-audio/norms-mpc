#include <dlfcn.h>
#include <chrono>
#include <cstdio>
#include <thread>
#include <vector>
#include "mpc_vst2_abi.h"
static VstIntPtr host(AEffect *, VstInt32 op, VstInt32, VstIntPtr, void *, float) { return op == 1 ? 2400 : 0; }
int main(int, char **argv) {
    void *lib = dlopen(argv[1], RTLD_NOW); if (!lib) return 1;
    AEffect *e = ((AEffect * (*)(audioMasterCallback)) dlsym(lib, "VSTPluginMain"))(host);
    e->dispatcher(e, effOpen, 0, 0, nullptr, 0); e->dispatcher(e, effSetSampleRate, 0, 0, nullptr, 44100);
    e->dispatcher(e, effSetBlockSize, 0, 128, nullptr, 0); e->dispatcher(e, effMainsChanged, 0, 1, nullptr, 0);
    std::vector<float> L(128), R(128); float *io[2] = {L.data(), R.data()};
    auto run = [&](double s) { auto t0 = std::chrono::steady_clock::now(); long f = 0;
        while (f < s * 44100) { e->processReplacing(e, io, io, 128); f += 128; std::this_thread::sleep_until(t0 + std::chrono::microseconds((long long)(f * 1e6 / 44100))); } };
    run(2.0);
    float lo = 1, hi = 0;
    for (int i = 0; i < 80; i++) {   // a Q-Link turned 80 steps clockwise, each step from wherever the parameter is now
        float v = e->getParameter(e, 1) + 1.f / 128.f; if (v > 1) v = 1;
        e->setParameter(e, 1, v); run(0.02);
        float now = e->getParameter(e, 1); lo = std::min(lo, now); hi = std::max(hi, now);
    }
    printf("E2 stayed within %.3f .. %.3f over 80 steps (%s)\n", lo, hi, hi < 0.99f ? "endless: PASS" : "hit the end: FAIL");
    e->dispatcher(e, effMainsChanged, 0, 0, nullptr, 0); e->dispatcher(e, effClose, 0, 0, nullptr, 0);
}

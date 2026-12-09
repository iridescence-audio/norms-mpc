// Drive the norns plugin like the MPC would: Cranes, K2 (param 3) press/release to start and stop recording.
#include <dlfcn.h>
#include <cmath>
#include <cstdio>
#include <thread>
#include <chrono>
#include <vector>
#include "mpc_vst2_abi.h"
static VstIntPtr host(AEffect *, VstInt32 op, VstInt32, VstIntPtr, void *, float) { return op == 1 ? 2400 : 0; }
int main(int, char **argv) {
    void *lib = dlopen(argv[1], RTLD_NOW); if (!lib) { printf("%s\n", dlerror()); return 1; }
    AEffect *e = ((AEffect * (*)(audioMasterCallback)) dlsym(lib, "VSTPluginMain"))(host);
    e->dispatcher(e, effOpen, 0, 0, nullptr, 0); e->dispatcher(e, effSetSampleRate, 0, 0, nullptr, 44100);
    e->dispatcher(e, effSetBlockSize, 0, 128, nullptr, 0); e->dispatcher(e, effMainsChanged, 0, 1, nullptr, 0);
    std::vector<float> L(128), R(128); float *io[2] = {L.data(), R.data()}; long f = 0;
    const int K2 = 5;
    double rmsWin[12] = {0};
    auto start = std::chrono::steady_clock::now();
    for (int b = 0; b < 344 * 12; b++) {
        double t = f / 44100.0;
        if (std::fabs(t - 1.5) < 0.0015) e->setParameter(e, K2, 1.f);
        if (std::fabs(t - 1.6) < 0.0015) e->setParameter(e, K2, 0.f);
        if (std::fabs(t - 4.5) < 0.0015) e->setParameter(e, K2, 1.f);
        if (std::fabs(t - 4.6) < 0.0015) e->setParameter(e, K2, 0.f);
        for (int i = 0; i < 128; i++, f++) {
            float s = (f / 44100.0 < 5.0) ? 0.25f * (float)std::sin(2 * M_PI * 440 * f / 44100.0) * (float)(0.5 + 0.5 * std::sin(2 * M_PI * 3 * f / 44100.0)) : 0.f;
            L[i] = R[i] = s;
        }
        e->processReplacing(e, io, io, 128);
        for (int i = 0; i < 128; i++) rmsWin[(int)(t)] += L[i] * L[i];
        if (getenv("PACE")) std::this_thread::sleep_until(start + std::chrono::microseconds((long long)(f * 1e6 / 44100.0)));
    }
    for (int s = 0; s < 12; s++) printf("%2d-%2d s rms %.4f%s\n", s, s + 1, std::sqrt(rmsWin[s] / (344 * 128)), s >= 5 ? "   (input silent)" : "");
    e->dispatcher(e, effMainsChanged, 0, 0, nullptr, 0); e->dispatcher(e, 1, 0, 0, nullptr, 0);
}

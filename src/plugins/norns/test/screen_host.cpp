// Drive the norns plugin in real time with Screen (param 9) on; print Status/Screen texts; then Screen off and close.
#include <dlfcn.h>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <vector>
#include "mpc_vst2_abi.h"
static VstIntPtr host(AEffect *, VstInt32 op, VstInt32, VstIntPtr, void *, float) { return op == 1 ? 2400 : 0; }
int main(int argc, char **argv) {
    void *lib = dlopen(argv[1], RTLD_NOW); if (!lib) { printf("%s\n", dlerror()); return 1; }
    double secs = argc > 2 ? atof(argv[2]) : 10;
    AEffect *e = ((AEffect * (*)(audioMasterCallback)) dlsym(lib, "VSTPluginMain"))(host);
    e->dispatcher(e, effOpen, 0, 0, nullptr, 0); e->dispatcher(e, effSetSampleRate, 0, 0, nullptr, 44100);
    e->dispatcher(e, effSetBlockSize, 0, 128, nullptr, 0); e->dispatcher(e, effMainsChanged, 0, 1, nullptr, 0);
    std::vector<float> L(128), R(128); float *io[2] = {L.data(), R.data()}; long f = 0;
    auto start = std::chrono::steady_clock::now();
    auto texts = [&](const char *when) {
        char st[256] = {0}, sc[256] = {0};
        e->dispatcher(e, effGetParamDisplay, 9, 0, st, 0); e->dispatcher(e, effGetParamDisplay, 10, 0, sc, 0);
        printf("%s: Status \"%s\"  Screen \"%s\"\n", when, st, sc); fflush(stdout);
    };
    bool on = false, off = false;
    for (long b = 0; b < (long)(secs * 44100 / 128); b++) {
        double t = f / 44100.0;
        if (!on && t > 1.0) { e->setParameter(e, 10, 1.f); on = true; }
        if (on && !off && t > secs - 2) { texts("before off"); e->setParameter(e, 10, 0.f); off = true; }
        if (std::fabs(t - 2.0) < 0.0015) texts("at 2 s");
        for (int i = 0; i < 128; i++, f++) L[i] = R[i] = 0.2f * (float)std::sin(2 * M_PI * 220 * f / 44100.0);
        e->processReplacing(e, io, io, 128);
        std::this_thread::sleep_until(start + std::chrono::microseconds((long long)(f * 1e6 / 44100.0)));
    }
    texts("end");
    e->dispatcher(e, effMainsChanged, 0, 0, nullptr, 0); e->dispatcher(e, effClose, 0, 0, nullptr, 0);
    printf("closed\n");
}

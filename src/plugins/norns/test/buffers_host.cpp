// Per-script buffer size: Cranes (2^22) -> oooooo (2^24 in the manifest) through the Script parameter; the plugin
// must rebuild its runtime, keep passing audio, and come up with oooooo. Prints Status over time and peak RSS.
#include <dlfcn.h>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <sys/resource.h>
#include <thread>
#include <vector>
#include "mpc_vst2_abi.h"
static VstIntPtr host(AEffect *, VstInt32 op, VstInt32, VstIntPtr, void *, float) { return op == 1 ? 2400 : 0; }
int main(int, char **argv) {
    void *lib = dlopen(argv[1], RTLD_NOW); if (!lib) { printf("%s\n", dlerror()); return 1; }
    AEffect *e = ((AEffect * (*)(audioMasterCallback)) dlsym(lib, "VSTPluginMain"))(host);
    e->dispatcher(e, effOpen, 0, 0, nullptr, 0); e->dispatcher(e, effSetSampleRate, 0, 0, nullptr, 44100);
    e->dispatcher(e, effSetBlockSize, 0, 128, nullptr, 0); e->dispatcher(e, effMainsChanged, 0, 1, nullptr, 0);
    int oooooo = -1;
    for (int i = 0; i < 256 && oooooo < 0; i++) {   // the list grows; find the script by its value text
        char nm[256] = {0}; e->setParameter(e, 7, i / 255.f); e->dispatcher(e, effGetParamDisplay, 7, 0, nm, 0);
        if (!std::strcmp(nm, "oooooo")) oooooo = i;
    }
    e->setParameter(e, 7, 0.f);
    for (int i = 0; i < 256; i++) { char nm[256] = {0}; e->setParameter(e, 7, i / 255.f); e->dispatcher(e, effGetParamDisplay, 7, 0, nm, 0); if (!std::strcmp(nm, "cranes")) break; }
    std::vector<float> L(128), R(128); float *io[2] = {L.data(), R.data()}; long f = 0;
    auto start = std::chrono::steady_clock::now();
    double silentOut = 0, n = 0;
    for (long b = 0; b < (long)(9 * 44100 / 128); b++) {
        const double t = f / 44100.0;
        if (std::fabs(t - 2.0) < 0.0015) e->setParameter(e, 7, oooooo / 255.f);   // Script = oooooo, found by name
        if (std::fabs(t - 1.5) < 0.0015 || std::fabs(t - 2.6) < 0.0015 || std::fabs(t - 8.5) < 0.0015) {
            char st[256] = {0}; e->dispatcher(e, effGetParamDisplay, 9, 0, st, 0);
            char sc[256] = {0}; e->dispatcher(e, effGetParamDisplay, 7, 0, sc, 0);
            printf("%.1f s: Script \"%s\" Status \"%s\"\n", t, sc, st); fflush(stdout);
        }
        for (int i = 0; i < 128; i++, f++) L[i] = R[i] = 0.2f * (float)std::sin(2 * M_PI * 220 * f / 44100.0);
        e->processReplacing(e, io, io, 128);
        if (t > 2.0 && t < 4.0) { for (int i = 0; i < 128; i++) silentOut += L[i] * L[i]; n += 128; }
        std::this_thread::sleep_until(start + std::chrono::microseconds((long long)(f * 1e6 / 44100.0)));
    }
    rusage ru; getrusage(RUSAGE_SELF, &ru);
    printf("output rms during the switch %.3f (audio kept flowing), peak RSS %.0f MB\n", std::sqrt(silentOut / n), ru.ru_maxrss / 1048576.0);
    e->dispatcher(e, effMainsChanged, 0, 0, nullptr, 0); e->dispatcher(e, effClose, 0, 0, nullptr, 0);
    printf("closed\n");
}

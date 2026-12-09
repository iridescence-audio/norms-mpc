// The MPC's transport as the host gives it (audioMasterGetTime): stopped for 2 s, then playing at 120 BPM in 3/4
// with a 3-bar (9-beat) loop; after 3 s the tempo changes to 100 and, as the MPC does, the position jumps (+0.37
// beats); 4 s later it stops. The plugin's Clock is set to "MPC tempo" (parameter 15 = 0.5). Its log line
// (norns: transport ...) must show one start, one stop, the jumps, and a beat line on the MPC's bar grid.
#include <dlfcn.h>
#include <chrono>
#include <cstdio>
#include <thread>
#include <vector>
#include "mpc_vst2_abi.h"
static VstTimeInfo g_ti{};
static VstIntPtr host(AEffect *, VstInt32 op, VstInt32, VstIntPtr, void *, float) {
    if (op == audioMasterGetTime) return (VstIntPtr)&g_ti;
    return op == 1 ? 2400 : 0;
}
int main(int, char **argv) {
    void *lib = dlopen(argv[1], RTLD_NOW); if (!lib) return 1;
    AEffect *e = ((AEffect * (*)(audioMasterCallback)) dlsym(lib, "VSTPluginMain"))(host);
    e->dispatcher(e, effOpen, 0, 0, nullptr, 0); e->dispatcher(e, effSetSampleRate, 0, 0, nullptr, 44100);
    e->dispatcher(e, effSetBlockSize, 0, 128, nullptr, 0); e->dispatcher(e, effMainsChanged, 0, 1, nullptr, 0);
    e->setParameter(e, 15, 0.5f);   // Clock: MPC tempo
    std::vector<float> L(128), R(128); float *io[2] = {L.data(), R.data()};
    g_ti.tempo = 120; g_ti.sampleRate = 44100; g_ti.timeSigNumerator = 3; g_ti.timeSigDenominator = 4;
    auto run = [&](double s, bool play) {
        auto t0 = std::chrono::steady_clock::now(); long f = 0;
        g_ti.flags = kVstTempoValid | kVstPpqPosValid | kVstTimeSigValid | (play ? kVstTransportPlaying : 0);
        while (f < s * 44100) {
            e->processReplacing(e, io, io, 128); f += 128;
            if (play) { g_ti.ppqPos += 128.0 / 44100.0 * g_ti.tempo / 60.0; if (g_ti.ppqPos >= 9) g_ti.ppqPos -= 9; }
            std::this_thread::sleep_until(t0 + std::chrono::microseconds((long long)(f * 1e6 / 44100)));
        }
    };
    run(2.0, false); run(3.0, true);
    g_ti.tempo = 100; g_ti.ppqPos += 0.37;   // the MPC's position jumps when its tempo changes
    run(4.1, true); run(2.5, false);
    printf("clock param: %.2f\n", e->getParameter(e, 15));
    e->dispatcher(e, effMainsChanged, 0, 0, nullptr, 0); e->dispatcher(e, effClose, 0, 0, nullptr, 0);
}

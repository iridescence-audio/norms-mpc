// On-device test (from /tmp, outside the MPC app): the norns plugin with MIDI off lists the MIDI ports anyway (its
// sequencer client is always open), and the switch only gates. Reads the MIDI parameter's text.
#include <dlfcn.h>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>
#include "mpc_vst2_abi.h"
static VstIntPtr host(AEffect *, VstInt32 op, VstInt32, VstIntPtr, void *, float) { return op == 1 ? 2400 : 0; }
int main(int, char **argv) {
    void *lib = dlopen(argv[1], RTLD_NOW); if (!lib) { std::printf("dlopen %s\n", dlerror()); return 1; }
    AEffect *e = ((AEffect * (*)(audioMasterCallback)) dlsym(lib, "VSTPluginMain"))(host);
    e->dispatcher(e, effOpen, 0, 0, nullptr, 0); e->dispatcher(e, effSetSampleRate, 0, 0, nullptr, 44100);
    e->dispatcher(e, effSetBlockSize, 0, 128, nullptr, 0); e->dispatcher(e, effMainsChanged, 0, 1, nullptr, 0);
    std::vector<float> L(128), R(128); float *io[2] = {L.data(), R.data()};
    auto run = [&](double s) { auto t0 = std::chrono::steady_clock::now(); long f = 0;
        while (f < s * 44100) { e->processReplacing(e, io, io, 128); f += 128; std::this_thread::sleep_until(t0 + std::chrono::microseconds((long long)(f * 1e6 / 44100))); } };
    auto text = [&](int i) { char b[256] = {0}; e->dispatcher(e, effGetParamDisplay, i, 0, b, 0); return std::string(b); };
    run(4.0);
    const std::string off = text(11);
    e->setParameter(e, 11, 1.0f); run(1.0);
    const std::string on = text(11);
    e->setParameter(e, 11, 0.0f); run(0.5);
    std::printf("MIDI off: \"%s\"; on: \"%s\"; off again: \"%s\"\n", off.c_str(), on.c_str(), text(11).c_str());
    const bool ok = off.rfind("off (", 0) == 0 && off.find("ports") != std::string::npos && on.rfind("on (", 0) == 0 && off.find("(0 ") == std::string::npos;
    std::printf("midi gate: %s\n", ok ? "PASS" : "FAIL");
    e->dispatcher(e, effMainsChanged, 0, 0, nullptr, 0); e->dispatcher(e, effClose, 0, 0, nullptr, 0);
    return ok ? 0 : 1;
}

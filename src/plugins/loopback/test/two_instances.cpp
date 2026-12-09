// On-device test (from /tmp): a stand-in host with a fake libasound loads the plugin twice, as MPC does, and runs
// the app's audio loop (write a 6-channel period, read a 2-channel one) itself.
//   A: Source Out 3/4. B: Source physical (as an instance left in an older project).
// Expect: Input 1,2 = Out 3/4 on every read once A has applied it (no flipping); after A goes, physical with the
// hook still held by B; after B goes, physical.
#include <dlfcn.h>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <thread>
#include "mpc_vst2_abi.h"
extern "C" long snd_pcm_readi(void *, void *, unsigned long);
extern "C" long snd_pcm_writei(void *, const void *, unsigned long);
static VstIntPtr host(AEffect *, VstInt32 op, VstInt32, VstIntPtr, void *, float) { return op == 1 ? 2400 : 0; }
static int32_t in[256], out[128 * 6];
static int period = 0;
// one period of the app's loop; returns 1 if the read equals Out 3/4, 0 if it is the physical ramp, -1 otherwise
static int cycle() {
    for (int f = 0; f < 128; f++) for (int c = 0; c < 6; c++) out[f * 6 + c] = (c + 1) * 1000000 + period * 1000 + f;
    period++;
    snd_pcm_writei((void *)2, out, 128);
    snd_pcm_readi((void *)1, in, 128);
    bool loop = true, ramp = true;
    for (int f = 0; f < 128; f++) {
        if (in[2 * f] != out[f * 6 + 2] || in[2 * f + 1] != out[f * 6 + 3]) loop = false;
        if (in[2 * f] != 2 * f * 1000) ramp = false;
    }
    return loop ? 1 : ramp ? 0 : -1;
}
static AEffect *make(void *lib) {
    AEffect *e = ((AEffect * (*)(audioMasterCallback)) dlsym(lib, "VSTPluginMain"))(host);
    e->dispatcher(e, effOpen, 0, 0, nullptr, 0); e->dispatcher(e, effSetSampleRate, 0, 0, nullptr, 44100);
    e->dispatcher(e, effSetBlockSize, 0, 128, nullptr, 0); e->dispatcher(e, effMainsChanged, 0, 1, nullptr, 0);
    return e;
}
static void kill(AEffect *e) { e->dispatcher(e, effMainsChanged, 0, 0, nullptr, 0); e->dispatcher(e, effClose, 0, 0, nullptr, 0); }
// run the loop for `ms`, counting what the reads were
static void run(int ms, int c[3]) {
    c[0] = c[1] = c[2] = 0;
    auto t0 = std::chrono::steady_clock::now();
    while (std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(ms)) {
        const int r = cycle();
        c[r == 1 ? 0 : r == 0 ? 1 : 2]++;
        std::this_thread::sleep_for(std::chrono::microseconds(2900));
    }
}
int main(int, char **argv) {
    for (int i = 0; i < 4; i++) cycle();   // libasound resolved before the plugin loads, as in MPC
    void *lib = dlopen(argv[1], RTLD_NOW);
    if (!lib) { std::printf("dlopen: %s\n", dlerror()); return 1; }
    AEffect *a = make(lib), *b = make(lib);
    // B: Source physical (default)
    a->setParameter(a, 1, 2.0f / 3.0f);     // A: Source Out 3/4
    int c[3];
    run(400, c);                            // let both worker threads (100 ms) settle
    run(1500, c);
    std::printf("both: loop %d physical %d other %d\n", c[0], c[1], c[2]);
    const bool steady = c[0] > 300 && c[1] == 0 && c[2] == 0;
    kill(a);
    run(400, c); run(600, c);
    std::printf("A gone: loop %d physical %d other %d\n", c[0], c[1], c[2]);
    const bool afterA = c[0] == 0 && c[1] > 100 && c[2] == 0;   // B never needed the hook: physical
    kill(b);
    run(300, c);
    std::printf("both gone: loop %d physical %d other %d\n", c[0], c[1], c[2]);
    const bool afterB = c[0] == 0 && c[1] > 50 && c[2] == 0;
    const bool ok = steady && afterA && afterB;
    std::printf("two instances: %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}

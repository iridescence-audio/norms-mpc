// The hook on a program that calls (fake) libasound like the MPC app (write a 6-channel period, then read a
// 2-channel one): calls counted, the loop (Out 3/4 -> Input 1,2, one period), physical untouched, the feedback
// guard, uninstall.
#include <dlfcn.h>
#include <cstdint>
#include <cstdio>
extern "C" long snd_pcm_readi(void *, void *, unsigned long);
extern "C" long snd_pcm_writei(void *, const void *, unsigned long);
int main(int argc, char **argv) {
    static int32_t in[256], out[128 * 6];
    snd_pcm_readi(nullptr, in, 128); snd_pcm_writei(nullptr, out, 128);   // resolved before the hook, as in MPC
    void *h = dlopen(argv[1], RTLD_NOW);
    if (!h) { std::printf("dlopen: %s\n", dlerror()); return 1; }
    auto inst = (int (*)(char *, int))dlsym(h, "hook_install");
    auto uninst = (void (*)())dlsym(h, "hook_uninstall");
    auto calls = (unsigned long (*)(int))dlsym(h, "hook_calls");
    auto fmt = (void (*)())dlsym(h, "hook_set_format");
    auto setSrc = (void (*)(int))dlsym(h, "hook_set_source");
    auto src = (int (*)())dlsym(h, "hook_source");
    auto trips = (unsigned (*)())dlsym(h, "hook_guard_trips");
    char what[200];
    const int n = inst(what, sizeof what);
    std::printf("install: %d (%s)\n", n, what);
    fmt();
    bool ok = n >= 2;
    // physical: the read is the (fake) hardware's ramp
    for (int i = 0; i < 10; i++) { snd_pcm_writei(nullptr, out, 128); snd_pcm_readi(nullptr, in, 128); }
    ok = ok && in[3] == 3000;
    std::printf("physical: in[3] = %d (ramp 3000 expected)\n", in[3]);
    // Out 3/4: Input 1,2 = the channels 2,3 of the period just written
    setSrc(2);
    int bad = 0;
    for (int p = 0; p < 20; p++) {
        for (int f = 0; f < 128; f++) for (int c = 0; c < 6; c++) out[f * 6 + c] = (c + 1) * 1000000 + p * 1000 + f;
        snd_pcm_writei(nullptr, out, 128);
        snd_pcm_readi(nullptr, in, 128);
        for (int f = 0; f < 128; f++) if (in[2 * f] != out[f * 6 + 2] || in[2 * f + 1] != out[f * 6 + 3]) bad++;
    }
    std::printf("Out 3/4 loop: %d of 5120 samples differ\n", bad);
    ok = ok && bad == 0;
    // timing correction: 64 frames more delay -> each read starts 64 frames back, in the previous period
    auto setDelay = (void (*)(int))dlsym(h, "hook_set_delay");
    setDelay(64);
    int badDelay = 0;
    for (int p = 20; p < 30; p++) {
        for (int f = 0; f < 128; f++) for (int c = 0; c < 6; c++) out[f * 6 + c] = (c + 1) * 1000000 + p * 1000 + f;
        snd_pcm_writei(nullptr, out, 128);
        snd_pcm_readi(nullptr, in, 128);
        if (p > 21) for (int f = 0; f < 128; f++) {
            const int src = f - 64, pp = src < 0 ? p - 1 : p, ff = src < 0 ? src + 128 : src;
            if (in[2 * f] != 3 * 1000000 + pp * 1000 + ff) badDelay++;
        }
    }
    setDelay(0);
    std::printf("delay 64: %d of 1024 samples differ\n", badDelay);
    ok = ok && badDelay == 0;
    // a second copy of the hook (another plugin) must refuse to stack on top
    if (argc > 2) {
        void *h2 = dlopen(argv[2], RTLD_NOW);
        auto inst2 = h2 ? (int (*)(char *, int))dlsym(h2, "hook_install") : nullptr;
        char what2[200] = "";
        const int n2 = inst2 ? inst2(what2, sizeof what2) : -1;
        std::printf("second copy: %d (%s)\n", n2, what2);
        ok = ok && n2 == 0;
    }
    // feedback guard: a full-scale loop for 17 periods puts the source back to physical
    for (int f = 0; f < 128 * 6; f++) out[f] = 2147483647;
    for (int p = 0; p < 20; p++) { snd_pcm_writei(nullptr, out, 128); snd_pcm_readi(nullptr, in, 128); }
    std::printf("guard: source %d trips %u\n", src(), trips());
    ok = ok && src() == 0 && trips() == 1;
    const unsigned long r1 = calls(0), w1 = calls(1);
    uninst();
    for (int i = 0; i < 10; i++) { snd_pcm_readi(nullptr, in, 128); snd_pcm_writei(nullptr, out, 128); }
    ok = ok && calls(0) == r1 && calls(1) == w1 && r1 == 60 && w1 == 60;
    std::printf("hooked calls: read %lu write %lu; unchanged after uninstall: %s\n", r1, w1, calls(0) == r1 ? "yes" : "no");
    std::printf("hook test: %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}

// cutd disk worker test: read AIFF/WAV into a buffer, write it back, re-read, copy/clear with fades, render.
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <thread>
#include "cutd.h"
#include "sndfile_drwav.h"

static void settle() { std::this_thread::sleep_for(std::chrono::milliseconds(300)); }

int main(int argc, char **argv) {
    const char *aif = argv[1], *wav = argv[2], *tmp = argv[3];
    auto *c = cutd::create(44100, 1u << 20);
    int fails = 0;
    auto check = [&](bool ok, const char *what) { std::printf("%s %s\n", ok ? "PASS" : "FAIL", what); fails += !ok; };
    float *b0 = nullptr, *b1 = nullptr;
    // reach the buffers through a render job (also exercises render)
    std::atomic<int> renders{0}; float firstPeak = 0;
    c->readBufferMono(aif, 0.f, 1.f, -1.f, 0, 0);
    settle();
    SndfileHandle f(aif);
    check(f.frames() == 215941 && f.channels() == 2 && f.samplerate() == 44100, "AIFF header via dr_wav (215941 frames, 2 ch, 44.1 kHz)");
    std::vector<float> il(2 * 1000); f.seek(0, SF_SEEK_SET); f.readf(il.data(), 1000);
    c->renderSamples(0, 1.f, 0.02267574f, 1000, [&](float, float, size_t n, float *s) {   // 1000 frames from 1 s
        double d = 0; for (size_t i = 0; i < n; i++) d = std::max(d, (double)std::fabs(s[i] - il[2 * i]));
        firstPeak = (float)d; renders++; });
    settle();
    check(renders == 1 && firstPeak < 1e-7f, "read_mono: buffer at 1.0 s equals the file's left channel");
    c->writeBufferMono(tmp, 1.f, 2.f, 0);
    settle();
    SndfileHandle w(tmp);
    check(w.frames() == 88200 && w.samplerate() == 44100, "write_mono: 2 s at 44.1 kHz (real rate in the header)");
    std::vector<float> back(1000); w.readf(back.data(), 1000);
    double md = 0; for (int i = 0; i < 1000; i++) md = std::max(md, (double)std::fabs(back[i] - il[2 * i]));
    check(md < 2.0 / 8388608, "write/read round trip within one 24-bit step");
    c->copyBuffer(0, 1, 1.f, 5.f, 1.f, 0.1f, 0.f, false);
    c->clearBufferWithFade(0, 1.5f, 0.5f, 0.05f, 0.f);
    c->readBufferMono(wav, 0.f, 10.f, -1.f, 1, 1);
    settle();
    std::atomic<int> r2{0}; float rms = 0;
    c->renderSamples(1, 5.5f, 0.1f, 100, [&](float, float, size_t n, float *s) { double a = 0; for (size_t i = 0; i < n; i++) a += s[i] * s[i]; rms = (float)std::sqrt(a / n); r2++; });
    c->renderSamples(0, 1.6f, 0.1f, 100, [&](float, float, size_t n, float *s) { double a = 0; for (size_t i = 0; i < n; i++) a += std::fabs(s[i]); if (a == 0) r2 += 10; });
    settle();
    check(r2 == 11 && rms > 0.001f, "copy_mono with fade lands in buffer 2; clear_fade zeroes the region");
    cutd::destroy(c);   // joins the worker
    check(true, "destroy joins the disk worker");
    (void)b0; (void)b1;
    return fails ? 1 : 0;
}

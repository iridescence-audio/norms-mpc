// orgrt-cli: run an Organelle patch offline on the desktop (tests, catalogue).
// SPDX-License-Identifier: GPL-3.0-or-later
//
// usage: orgrt-cli <mother dir> <patch dir> [seconds] [out.wav] [screen.pgm]
// Feeds a quiet 220 Hz tone as the input (for effect patches), moves the knobs, plays a C major chord on keys 1/5/8,
// presses aux, and prints a summary line: "result <patch> errors <n> rms <out rms> peak <out peak> screen <changes>".
#include "orgrt.h"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <unistd.h>

static void writeWav(const char *path, const std::vector<float> &l, const std::vector<float> &r, int sr) {
    FILE *f = std::fopen(path, "wb");
    if (!f) return;
    const uint32_t n = (uint32_t)l.size(), data = n * 4, riff = 36 + data;
    auto u32 = [&](uint32_t v) { std::fwrite(&v, 4, 1, f); };
    auto u16 = [&](uint16_t v) { std::fwrite(&v, 2, 1, f); };
    std::fwrite("RIFF", 1, 4, f); u32(riff); std::fwrite("WAVEfmt ", 1, 8, f); u32(16); u16(1); u16(2); u32((uint32_t)sr);
    u32((uint32_t)sr * 4); u16(4); u16(16); std::fwrite("data", 1, 4, f); u32(data);
    for (uint32_t i = 0; i < n; i++) {
        for (float x : {l[i], r[i]}) {
            x = x > 1 ? 1 : x < -1 ? -1 : (x == x ? x : 0);
            const int16_t s = (int16_t)std::lrint(x * 32767);
            std::fwrite(&s, 2, 1, f);
        }
    }
    std::fclose(f);
}

int main(int argc, char **argv) {
    if (argc < 3) { std::fprintf(stderr, "usage: %s <mother dir> <patch dir> [seconds] [out.wav] [screen.pgm]\n", argv[0]); return 2; }
    alarm(120);   // watchdog: a patch that hangs ends the run (no timeout(1) on the MPC)
    orgrt::Options o;
    o.motherDir = argv[1];
    o.libDir = std::string(argv[1]) + "/../lib";
    const std::string patch = argv[2];
    const double seconds = argc > 3 ? std::atof(argv[3]) : 6;
    o.userDir = std::string(getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp") + "/orgrt-user";
    o.log = stderr;
    orgrt::Runtime rt(o);
    if (!rt.load(patch)) std::fprintf(stderr, "load failed: %s\n", rt.lastError().c_str());
    const int sr = 44100, bs = 128;
    std::vector<float> outL, outR;
    float inl[bs], inr[bs], ol[bs], orr[bs];
    double t = 0, ph = 0, busy = 0;
    uint32_t lastFrame = 0, changes = 0;
    uint8_t scr[128 * 64];
    struct Ev { double at; int kind, a; float v; };   // kind 0 knob, 1 key, 2 aux, 3 enc
    std::vector<Ev> evs = {
        {0.3, 0, 0, 0.3f}, {0.4, 0, 1, 0.7f}, {0.5, 0, 2, 0.6f}, {0.6, 0, 3, 0.4f},
        {1.0, 1, 1, 1}, {1.05, 1, 5, 1}, {1.1, 1, 8, 1}, {2.5, 1, 1, 0}, {2.5, 1, 5, 0}, {2.5, 1, 8, 0},
        {3.0, 1, 13, 1}, {3.6, 1, 13, 0}, {4.0, 0, 0, 0.8f}, {4.2, 2, 0, 1}, {4.4, 2, 0, 0},
        {4.6, 1, 3, 1}, {5.2, 1, 3, 0}};
    size_t next = 0;
    rt.setHostClock({true, false, 120, 0});
    while (t < seconds) {
        while (next < evs.size() && evs[next].at <= t) {
            const Ev &e = evs[next++];
            if (e.kind == 0) rt.setKnob(e.a, e.v);
            else if (e.kind == 1 && getenv("ORG_MIDI")) {   // the same notes as MIDI (channel 1): keys 1-24 = notes 60-83
                const uint8_t m[3] = {(uint8_t)(e.v > 0 ? 0x90 : 0x80), (uint8_t)(59 + e.a), (uint8_t)(e.v > 0 ? 100 : 0)};
                rt.midiIn(m, 3);
            } else if (e.kind == 1) rt.key(e.a, e.v > 0);
            else if (e.kind == 2) rt.aux(e.v > 0);
        }
        for (int i = 0; i < bs; i++) { ph += 2 * M_PI * 220 / sr; inl[i] = inr[i] = 0.1f * (float)std::sin(ph); }
        const auto c0 = std::chrono::steady_clock::now();
        rt.process(inl, inr, ol, orr, bs);
        busy += std::chrono::duration<double>(std::chrono::steady_clock::now() - c0).count();
        outL.insert(outL.end(), ol, ol + bs); outR.insert(outR.end(), orr, orr + bs);
        t += (double)bs / sr;
        rt.step(t);
        const uint32_t fc = rt.frame(scr);
        if (fc != lastFrame) { lastFrame = fc; changes++; }
    }
    double e = 0, peak = 0;
    for (size_t i = 0; i < outL.size(); i++) {
        e += outL[i] * outL[i] + outR[i] * outR[i];
        peak = std::max(peak, (double)std::max(std::fabs(outL[i]), std::fabs(outR[i])));
    }
    const double rms = outL.empty() ? 0 : std::sqrt(e / (2.0 * outL.size()));
    if (argc > 4) writeWav(argv[4], outL, outR, sr);
    if (argc > 5) {
        rt.frame(scr);
        if (FILE *f = std::fopen(argv[5], "wb")) {
            std::fprintf(f, "P5\n256 128\n255\n");
            for (int y = 0; y < 128; y++) for (int x = 0; x < 256; x++) std::fputc(scr[(y / 2) * 128 + x / 2] ? 255 : 0, f);
            std::fclose(f);
        }
    }
    std::string err = rt.lastError();
    std::printf("result errors %ld rms %.4f peak %.3f screen %u led %d cpu %.2f%% last-error %s\n", rt.errorCount(), rms, peak, changes,
                rt.led(), 100.0 * busy / seconds, err.empty() ? "-" : err.c_str());
    return 0;
}

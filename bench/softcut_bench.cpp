// softcut_bench: times unmodified monome/softcut-lib voices in norns-like scenarios.
//
// Build (host):  bench/build_bench.sh host     Build (armv7, SDK zig): bench/build_bench.sh arm
// Run:           softcut_bench [seconds=30] [block=128]
//
// Scope: the softcut::Softcut<6> DSP only (Voice::processBlockMono). The norns host's per-block
// mixing (SoftcutClient::mixInput/mixOutput, LogRamp level smoothing, pan) is NOT included; it is
// O(voices^2) feedback mixing and is measured separately once the MPC host exists.
//
// The Softcut object is placed in zeroed memory, as norns gets it from static storage: upstream
// leaves some members uninitialised (see shakfu/ssp external/softcut-lib/README.md) and a plain heap
// allocation can produce NaN.
#include "softcut/Softcut.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <vector>

using SC = softcut::Softcut<6>;

static constexpr unsigned BufFrames = 1u << 22; // 95 s at 44.1 kHz (norns uses 1<<24)

struct Rig {
    SC *sc;
    void *mem;
    std::vector<float> buf[2];
    Rig(float sr) {
        mem = std::calloc(1, sizeof(SC));
        sc = new (mem) SC();
        buf[0].assign(BufFrames, 0.f);
        buf[1].assign(BufFrames, 0.f);
        sc->setSampleRate((unsigned)sr);
        for (int v = 0; v < 6; v++)
            sc->setVoiceBuffer(v, buf[v & 1].data(), BufFrames);
    }
    ~Rig() { sc->~SC(); std::free(mem); }
};

struct Scenario {
    const char *name;
    int voices;
    bool play, rec;
    bool modulate; // change rate and cut position at control rate (crossfades + rate ramps)
};

static double run(const Scenario &s, float sr, double seconds, int block, double *checksum) {
    Rig r(sr);
    SC &sc = *r.sc;
    for (int v = 0; v < s.voices; v++) {
        sc.setLoopStart(v, 1.f + v * 10.f);
        sc.setLoopEnd(v, 1.f + v * 10.f + 4.f + v * 0.37f);
        sc.setLoopFlag(v, true);
        sc.setFadeTime(v, 0.01f);
        sc.setRate(v, 1.f + 0.1f * v);
        sc.setRecLevel(v, s.rec ? 1.f : 0.f);
        sc.setPreLevel(v, s.rec ? 0.5f : 1.f);
        sc.setRateSlewTime(v, 0.01f);
        sc.setPostFilterDry(v, 1.f);
        sc.cutToPos(v, 1.f + v * 10.f);
        sc.setPlayFlag(v, s.play);
        sc.setRecFlag(v, s.rec);
    }
    std::vector<float> in(block), out(block);
    unsigned noise = 1;
    const long total = (long)(seconds * sr);
    long done = 0, blocks = 0;
    double acc = 0;
    auto t0 = std::chrono::steady_clock::now();
    while (done < total) {
        for (int i = 0; i < block; i++) {
            noise = noise * 1664525u + 1013904223u;
            in[i] = ((int)(noise >> 9) - (1 << 22)) * (0.25f / (1 << 22));
        }
        if (s.modulate && (blocks % 64) == 0) { // ~5.4 times a second at 128 frames
            for (int v = 0; v < s.voices; v++) {
                float rate = ((blocks / 64 + v) % 3 == 0) ? -1.5f : 0.5f + 0.25f * v;
                sc.setRate(v, rate);
                if ((blocks / 64 + v) % 2 == 0)
                    sc.cutToPos(v, 1.f + v * 10.f + 0.5f);
            }
        }
        for (int v = 0; v < 6; v++) {
            if (v < s.voices) {
                sc.processBlock(v, in.data(), out.data(), block);
                acc += out[block - 1];
            }
        }
        done += block;
        blocks++;
    }
    auto t1 = std::chrono::steady_clock::now();
    *checksum = acc;
    double cpu = std::chrono::duration<double>(t1 - t0).count();
    return cpu / seconds * 100.0; // % of one core in real time
}

int main(int argc, char **argv) {
    double seconds = argc > 1 ? std::atof(argv[1]) : 30.0;
    int block = argc > 2 ? std::atoi(argv[2]) : 128;
    const Scenario scen[] = {
        {"idle: 6 voices enabled, stopped", 6, false, false, false},
        {"play: 1 voice", 1, true, false, false},
        {"play: 6 voices", 6, true, false, false},
        {"play+rec (overdub): 2 voices (cranes-like)", 2, true, true, false},
        {"play+rec (overdub): 6 voices", 6, true, true, false},
        {"play+rec + rate/cut modulation: 6 voices", 6, true, true, true},
    };
    std::printf("softcut_bench: %.0f s per scenario, block %d\n", seconds, block);
    for (float sr : {44100.f, 48000.f}) {
        for (auto &s : scen) {
            double cs = 0;
            double pct = run(s, sr, seconds, block, &cs);
            std::printf("%5.0f Hz  %-46s %7.3f %% of one core  (%.3f %%/voice)  chk %.4g\n", sr, s.name, pct,
                        pct / s.voices, cs);
        }
    }
    return 0;
}

// Coyote onset detector, ported from sc3-plugins source/BatUGens/BatUGens.cpp (Batuhan Bozkurt; GPL-2.0-or-later),
// sc3-plugins 25eacaf. Behaviour kept as scsynth runs it at control rate (Coyote.kr): the coefficients use the
// control rate (sample rate / 64), the tracker walks every audio sample of each 64-frame block, and the output,
// gate and minimum duration advance once per block. Used by the native "SimpleDelay" engine (oooooo).
#pragma once
#include <cmath>
#include <cstdint>

namespace nornsrt {

struct Coyote {
    static constexpr int kBlock = 64;                  // scsynth's default block size (norns)
    static constexpr double log1 = -2.302585092994046;  // SC: log(0.1)
    static constexpr double log001 = -6.907755278982137; // SC: log(0.001)
    // arguments (BatUGens.sc defaults; oooooo sets fastLag, fastMul, thresh, minDur)
    float trackFallTime = 0.2f, slowLagTime = 0.2f, fastLagTime = 0.01f, fastLagMul = 0.5f, threshArg = 0.05f, minDurArg = 0.1f;
    float riseCoef = 0, fallCoef = 0, prevAmp = 0, slowLagCoef = 0, fastLagCoef = 0, slowLagPrev = 0, fastLagPrev = 0;
    double currentAvg = 0, avgLagPrev = 0;
    int64_t currentIndex = 1;
    float avgTrig = 0;
    int eTime = 0, gate = 1;
    double rate = 48000.0 / kBlock;   // the unit's SAMPLERATE at control rate
    float lastTrig = 0;

    static float zapgremlins(float x) { float a = std::fabs(x); return (a > 1e-15f && a < 1e15f) ? x : 0.f; }

    void init(double sampleRate, float firstIn) {   // Coyote_Ctor
        rate = sampleRate / kBlock;
        riseCoef = (float)std::exp(log1 / (0.001 * rate));
        fallCoef = (float)std::exp(log1 / (trackFallTime * rate));
        slowLagCoef = (float)std::exp(log001 / (slowLagTime * rate));
        fastLagCoef = (float)std::exp(log001 / (fastLagTime * rate));
        slowLagPrev = fastLagPrev = 0; avgLagPrev = 0; eTime = 0; gate = 1; currentAvg = 0; currentIndex = 1; avgTrig = 0;
        prevAmp = firstIn;
    }

    // Coyote_next for one 64-frame block; returns the control-rate output (0 or 1)
    float next(const float *in) {
        float prev = prevAmp, trackerOut = 0;
        if (avgTrig) { currentAvg = 0; currentIndex = 1; }
        for (int i = 0; i < kBlock; i++) {
            trackerOut = std::fabs(in[i]);
            if (trackerOut < prev) trackerOut = trackerOut + (prev - trackerOut) * fallCoef;
            else trackerOut = trackerOut + (prev - trackerOut) * riseCoef;
            double divi = (currentAvg - trackerOut) / currentIndex;
            currentAvg = currentAvg - divi;
            currentIndex++;
            prev = trackerOut;
        }
        float slowVal = slowLagPrev = trackerOut + (slowLagCoef * (slowLagPrev - trackerOut));
        float fastVal = fastLagPrev = (trackerOut + (fastLagCoef * (fastLagPrev - trackerOut))) * fastLagMul;
        float avgVal = (float)(avgLagPrev = currentAvg + (fastLagCoef * (avgLagPrev - currentAvg)));
        slowLagPrev = zapgremlins(slowLagPrev);
        fastLagPrev = zapgremlins(fastLagPrev);
        avgLagPrev = zapgremlins((float)avgLagPrev);
        int trig = (int)(avgTrig = (float)(((fastVal > slowVal) || (fastVal > avgVal)) * (trackerOut > threshArg) * gate));
        eTime++;
        if (trig == 1 && gate == 1) { eTime = 0; gate = 0; }
        if (eTime > rate * minDurArg && gate == 0) { gate = 1; eTime = 0; }
        prevAmp = prev;
        return (float)trig;
    }
};

} // namespace nornsrt

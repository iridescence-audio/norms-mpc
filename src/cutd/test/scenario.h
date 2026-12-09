// Shared scripted session for the stock-crone vs cutd equivalence test. The includer defines POST(...) and
// CLIENT_T, then calls run_scenario(). Output: interleaved float32 stereo to stdout-file.
#pragma once
#include <cstdio>
#include <cstdlib>
#include <vector>

template <typename C, typename PostFn>
void run_scenario(C *c, PostFn post, double sr, int block, double seconds, FILE *out) {
    using Id = crone::Commands::Id;
    const int V = 6;
    for (int v = 0; v < V; v++) {
        post(Id::SET_ENABLED_CUT, v, 1.f);
        post(Id::SET_LEVEL_CUT, v, 0.6f);
        post(Id::SET_PAN_CUT, v, -0.8f + 0.32f * v);
        post(Id::SET_LEVEL_IN_CUT, v & 1, v, 1.f);
        post(Id::SET_CUT_BUFFER, v, v & 1);
        post(Id::SET_CUT_LOOP_START, v, 1.f + v * 7.f);
        post(Id::SET_CUT_LOOP_END, v, 3.f + v * 7.f + 0.13f * v);
        post(Id::SET_CUT_LOOP_FLAG, v, 1.f);
        post(Id::SET_CUT_FADE_TIME, v, 0.02f + 0.01f * v);
        post(Id::SET_CUT_RATE, v, 1.f);
        post(Id::SET_CUT_PRE_LEVEL, v, 0.7f);
        post(Id::SET_CUT_REC_LEVEL, v, 1.f);
        post(Id::SET_CUT_POSITION, v, 1.f + v * 7.f);
        post(Id::SET_CUT_PLAY_FLAG, v, 1.f);
        post(Id::SET_CUT_REC_FLAG, v, 1.f);
        post(Id::SET_CUT_LEVEL_SLEW_TIME, v, 0.05f);
        post(Id::SET_CUT_PAN_SLEW_TIME, v, 0.2f);
        post(Id::SET_CUT_RATE_SLEW_TIME, v, 0.1f * v);
        post(Id::SET_CUT_POST_FILTER_DRY, v, 0.5f);
        post(Id::SET_CUT_POST_FILTER_LP, v, 0.5f);
        post(Id::SET_CUT_POST_FILTER_FC, v, 800.f + 1500.f * v);
        post(Id::SET_CUT_PRE_FILTER_FC_MOD, v, 1.f);
    }
    post(Id::SET_LEVEL_CUT_CUT, 0, 1, 0.4f);
    post(Id::SET_LEVEL_CUT_CUT, 2, 3, 0.25f);
    std::vector<float> inL(block), inR(block), oL(block), oR(block), il(2 * block);
    unsigned n = 12345;
    const long total = (long)(seconds * sr);
    long done = 0, b = 0;
    while (done < total) {
        // scripted events, keyed to block numbers so both builds see identical timing
        const double t = done / sr;
        if (b % 200 == 50) { int v = (b / 200) % V; post(Id::SET_CUT_RATE, v, ((b / 200) % 3 == 0) ? -1.5f : 0.5f + 0.25f * v); }
        if (b % 333 == 100) { int v = (b / 333) % V; post(Id::SET_CUT_POSITION, v, 1.5f + v * 7.f); }
        if (b % 777 == 300) { int v = (b / 777) % V; post(Id::SET_CUT_REC_FLAG, v, ((b / 777) & 1) ? 0.f : 1.f); }
        if (b % 911 == 400) { int v = (b / 911) % V; post(Id::SET_CUT_PLAY_FLAG, v, ((b / 911) & 1) ? 0.f : 1.f); }
        if (b % 500 == 250) { int v = (b / 500) % V; post(Id::SET_LEVEL_CUT, v, 0.2f + 0.1f * ((b / 500) % 7)); post(Id::SET_PAN_CUT, v, ((b / 500) & 1) ? 0.9f : -0.9f); }
        if (b % 1200 == 600) { int v = (b / 1200) % V; post(Id::SET_CUT_LOOP_END, v, 2.f + v * 7.f + 0.5f * ((b / 1200) % 3)); }
        if (b == 4000) post(Id::SET_CUT_VOICE_SYNC, 4, 0, 0.25f);
        if (b == 6000) post(Id::SET_CUT_BUFFER, 5, 0);
        if (b == 7000) post(Id::SET_ENABLED_CUT, 3, 0.f);
        if (b == 8000) post(Id::SET_ENABLED_CUT, 3, 1.f);
        (void)t;
        for (int i = 0; i < block; i++) {
            n = n * 1664525u + 1013904223u; inL[i] = ((int)(n >> 9) - (1 << 22)) * (0.3f / (1 << 22));
            n = n * 1664525u + 1013904223u; inR[i] = ((int)(n >> 9) - (1 << 22)) * (0.3f / (1 << 22));
        }
        c->render(inL.data(), inR.data(), oL.data(), oR.data(), block);
        for (int i = 0; i < block; i++) { il[2 * i] = oL[i]; il[2 * i + 1] = oR[i]; }
        std::fwrite(il.data(), sizeof(float), 2 * block, out);
        done += block; b++;
    }
}

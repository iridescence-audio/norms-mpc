// Regression: cutd::create must not depend on clean heap memory (softcut leaves SubHead::wrIdx_ uninitialised;
// norns gets zeroed static storage). Dirty the heap with a freed block of 0xAB bytes the size of a client, create a
// client, record, and survive.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include "cutd.h"
int main() {
    using Id = crone::Commands::Id;
    for (int round = 0; round < 3; round++) {
        void *junk = std::malloc(sizeof(crone::SoftcutClient));
        std::memset(junk, 0xAB, sizeof(crone::SoftcutClient));
        std::free(junk);
        auto *c = cutd::create(44100, 1u << 20);
        for (int v = 0; v < 6; v++) {
            c->commands.post(Id::SET_ENABLED_CUT, v, 1.f);
            c->commands.post(Id::SET_LEVEL_IN_CUT, v & 1, v, 1.f);
            c->commands.post(Id::SET_CUT_REC_LEVEL, v, 1.f);
            c->commands.post(Id::SET_CUT_LOOP_END, v, 2.f);
            c->commands.post(Id::SET_CUT_LOOP_FLAG, v, 1.f);
            c->commands.post(Id::SET_CUT_REC_FLAG, v, 1.f);   // record before any position is set
            c->commands.post(Id::SET_CUT_PLAY_FLAG, v, 1.f);
        }
        std::vector<float> L(128, 0.1f), R(128, -0.1f), oL(128), oR(128);
        for (int b = 0; b < 2000; b++) c->render(L.data(), R.data(), oL.data(), oR.data(), 128);
        cutd::destroy(c);
    }
    std::printf("PASS dirty-heap create + record\n");
    return 0;
}

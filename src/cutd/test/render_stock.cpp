// Stock norns 3.x crone SoftcutClient (unmodified upstream files + poc/crone-host shims).
#include <atomic>
#include <cstdlib>
#include <new>
#include "Commands.h"
#include "SoftcutClient.h"
#include "scenario.h"
std::atomic<long> g_phase_events{0};
int main(int argc, char **argv) {
    double sr = atof(argv[1]); int block = atoi(argv[2]); double secs = atof(argv[3]);
    void *m = std::calloc(1, sizeof(crone::SoftcutClient));
    auto *c = new (m) crone::SoftcutClient();
    c->setup((uint32_t)sr); c->reset();
    auto post = [](auto id, auto... a) { crone::Commands::softcutCommands.post(id, a...); };
    FILE *f = fopen(argv[4], "wb");
    run_scenario(c, post, sr, block, secs, f);
    fclose(f);
    return 0;
}

// cutd (patched crone, per-instance). Buffer size matches stock (2^24) so wrap-around behaviour is identical.
#include "cutd.h"
#include "scenario.h"
int main(int argc, char **argv) {
    double sr = atof(argv[1]); int block = atoi(argv[2]); double secs = atof(argv[3]);
    auto *c = cutd::create((uint32_t)sr, 16777216);
    if (!c) return 1;
    auto post = [c](auto id, auto... a) { c->commands.post(id, a...); };
    FILE *f = fopen(argv[4], "wb");
    run_scenario(c, post, sr, block, secs, f);
    fclose(f);
    cutd::destroy(c);
    return 0;
}

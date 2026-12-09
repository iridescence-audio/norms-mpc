// Screen must survive what a script can pass it: huge, infinite and NaN coordinates, angles and widths, with bounded
// work per call (the control thread has a deadline; the Lua instruction budget does not see time spent in C++).
// Build and run: test/run_screen_tests.sh (ASan + UBSan).
#include "screen.h"
#include <chrono>
#include <cmath>
#include <cstdio>
int main(int, char **argv) {
    nornsrt::Screen s(argv[1]);
    auto t0 = std::chrono::steady_clock::now();
    s.move(-1e12, -1e12); s.line(1e12, 5); s.line(3, 1e15); s.fill();
    s.move(0, 0); s.line(INFINITY, 10); s.line(5, NAN); s.fill();
    s.aa(1); s.rect(-1e300, -1e300, 2e300, 2e300); s.fill();
    s.arc(64, 32, 10, 1e20, -INFINITY); s.stroke();
    s.arc(64, 32, 10, 0, 1e12); s.stroke();
    s.arc(64, 32, 1e9, 0, 6); s.stroke();
    s.arc(64, 32, NAN, 0, 6); s.fill();
    s.lineCap("round"); s.lineJoin("round"); s.lineWidth(1e9); s.move(1, 1); s.line(2, 2); s.line(50, 3); s.stroke();
    s.fontSize(1e6); s.move(0, 30); s.text("big");
    s.publish();
    uint8_t f[128 * 64]; s.frame(f);
    double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    std::printf("screen_hostile_test: %s (%.1f ms)\n", ms < 2000 ? "PASS" : "FAIL (too slow)", ms);
    return ms < 2000 ? 0 : 1;
}

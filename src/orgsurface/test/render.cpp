// Draws the surface into memory and writes a landscape BMP (as the MPC shows it): layout check on the desktop.
// SPDX-License-Identifier: GPL-3.0-or-later
#define ORGSURFACE_TEST
#include "../orgsurface.h"
#include <cstdio>
#include <cstring>
#include <vector>
int main(int argc, char **argv) {
    const char *out = argc > 1 ? argv[1] : "surface.bmp";
    const int panel = argc > 2 ? atoi(argv[2]) : 0;
    std::vector<uint32_t> buf(628 * 1280, 0);
    uint8_t screen[128 * 64] = {};
    for (int x = 0; x < 128; x++) { screen[0 * 128 + x] = 15; screen[63 * 128 + x] = 15; }
    for (int y = 10; y < 20; y++) for (int x = 4; x < 60; x += 2) screen[y * 128 + x] = 15;
    float knobs[4] = {0.62f, 0.3f, 0.86f, 0.5f};
    orgsurface::Surface s;
    if (panel == 1) {
        std::vector<std::string> names; std::vector<bool> core;
        for (int i = 0; i < 40; i++) { names.push_back("Synthesizers/Patch " + std::to_string(i)); core.push_back(i % 3 == 0); }
        s.setPatches(names, core);
    }
    s.renderForTest(buf.data(), 628 * 4, screen, knobs, 3, panel, 10);
    // landscape u (0..1279) x v (0..627): u = 1279 - buffer y, v = buffer x
    const int W = 1280, H = 628;
    FILE *f = std::fopen(out, "wb");
    const uint32_t rowBytes = W * 3, pad = (4 - rowBytes % 4) % 4, size = 54 + (rowBytes + pad) * H;
    uint8_t hdr[54] = {'B', 'M'};
    std::memcpy(hdr + 2, &size, 4); uint32_t off = 54; std::memcpy(hdr + 10, &off, 4); uint32_t ih = 40; std::memcpy(hdr + 14, &ih, 4);
    std::memcpy(hdr + 18, &W, 4); int32_t hh = -H; std::memcpy(hdr + 22, &hh, 4); uint16_t planes = 1, bpp = 24;
    std::memcpy(hdr + 26, &planes, 2); std::memcpy(hdr + 28, &bpp, 2);
    std::fwrite(hdr, 1, 54, f);
    for (int v = 0; v < H; v++) {
        for (int u = 0; u < W; u++) {
            const uint32_t p = buf[(size_t)(1279 - u) * 628 + v];
            const uint8_t bgr[3] = {(uint8_t)(p & 255), (uint8_t)(p >> 8 & 255), (uint8_t)(p >> 16 & 255)};
            std::fwrite(bgr, 1, 3, f);
        }
        for (uint32_t k = 0; k < pad; k++) std::fputc(0, f);
    }
    std::fclose(f);
    return 0;
}

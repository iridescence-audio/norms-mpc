// Draw the SURFACE layout off-device (OVERLAY_TEST) and write it as a PPM in the landscape view (1280 x 628).
//   render_layout screen.pgm out.ppm gridMode(0/1) panel(0 none, 1 scripts, 2 help, 3 get more) heldKey(-1..2) [help.txt]
#include "overlay.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string>
#include <vector>
int main(int argc, char **argv) {
    std::vector<uint8_t> scr(128 * 64, 0), grid(128, 0);
    if (FILE *f = fopen(argv[1], "rb")) { std::vector<uint8_t> d(9000); size_t n = fread(d.data(), 1, d.size(), f); fclose(f);
        size_t h = 0; for (int nl = 0; h < n && nl < 3; h++) if (d[h] == '\n') nl++; if (n - h >= 8192) std::copy(d.begin() + h, d.begin() + h + 8192, scr.begin()); }
    for (int i = 0; i < 128; i++) grid[i] = (i % 16 == 0 || i % 16 == 15) ? 8 : (i / 16 == 1 && i % 16 == 5 ? 15 : (i / 16 == 7 ? 4 : 2));
    overlay::Surface s;
    s.setScripts({"barcode", "cranes", "mlre", "oooooo", "reels", "softcut-studies/1-basics", "softcut-studies/2-multi",
                  "softcut-studies/3-cut", "softcut-studies/4-recdub", "softcut-studies/5-filters", "softcut-studies/6-routing",
                  "softcut-studies/7-files", "softcut-studies/8-copy", "softcut-studies/9-query", "tunnels"});
    if (getenv("NAMES")) { std::vector<std::string> v; std::vector<bool> core; const char *cn[] = {"cranes", "mlre", "oooooo", "barcode", "reels", "tunnels", "softcut-studies"}; if (FILE *nf = fopen(getenv("NAMES"), "r")) { char ln[256]; while (fgets(ln, sizeof ln, nf)) { std::string x(ln); while (!x.empty() && x.back() == '\n') x.pop_back(); v.push_back(x); } fclose(nf); }
        for (auto &n : v) { bool c = false; for (auto *x : cn) { std::string p = std::string(x); if (n == p || n.compare(0, p.size() + 1, p + "/") == 0) c = true; } core.push_back(c); }
        s.setScripts(v, core); if (getenv("CUR")) s.setCurrent(atoi(getenv("CUR"))); }
    if (getenv("MANY")) { std::vector<std::string> v; for (int i = 0; i < 60; i++) v.push_back("script-" + std::to_string(i)); s.setScripts(v); }
    if (!getenv("CUR")) s.setCurrent(2);
    if (getenv("MORE")) {   // GET MORE: the names from get-more.tsv (MORE=<file>), a few in each state
        std::vector<std::string> v; std::vector<uint8_t> st;
        if (FILE *mf = fopen(getenv("MORE"), "r")) { char ln[512]; while (fgets(ln, sizeof ln, mf)) { if (strncmp(ln, "get\t", 4)) continue; std::string x(ln + 4); x = x.substr(0, x.find('\t')); if (v.empty() || v.back() != x) v.push_back(x); } fclose(mf); }
        for (size_t i = 0; i < v.size(); i++) st.push_back(i == 1 ? 1 : i == 2 ? 2 : i == 4 ? 3 : 0);
        s.setMore(v, st, getenv("MORESTATUS") ? getenv("MORESTATUS") : "downloading 2bit (3 left)");
    }
    const int W = 628, H = 1280; std::vector<uint32_t> buf((size_t)W * H, 0);
    if (argc > 6) { std::vector<std::string> lines; if (FILE *hf = fopen(argv[6], "r")) { char ln[512]; while (fgets(ln, sizeof ln, hf)) { std::string x(ln); while (!x.empty() && (x.back() == '\n' || x.back() == '\r')) x.pop_back(); lines.push_back(x); } fclose(hf); } s.setHelp(lines); }
    s.renderForTest(buf.data(), W * 4, scr.data(), grid.data(), atoi(argv[3]) != 0, atoi(argv[4]), atoi(argv[5]));
    FILE *o = fopen(argv[2], "wb"); fprintf(o, "P6\n1280 628\n255\n");
    for (int b = 0; b < 628; b++) for (int a = 0; a < 1280; a++) { uint32_t p = buf[(size_t)(1279 - a) * W + b];
        unsigned char rgb[3] = {(unsigned char)(p >> 16), (unsigned char)(p >> 8), (unsigned char)p}; fwrite(rgb, 1, 3, o); }
    fclose(o);
}

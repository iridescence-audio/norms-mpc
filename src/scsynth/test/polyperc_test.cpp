// S1/S2: scsynth driven by a host loop. Loads the PolyPerc SynthDef (tools/scsyndef) with /d_recv, then plays a note
// every 250 ms with /s_new (what norns' PolyPerc "hz" command does), renders N seconds in 128-frame host blocks,
// reports CPU (render time / audio time) and peak note count, and writes a 16-bit WAV.
//   polyperc_test PolyPerc.scsyndef out.wav [seconds=10] [paced=0]
#include "sch.h"
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

struct Osc {   // minimal OSC message writer
    std::vector<uint8_t> b; std::string tags = ",";
    std::vector<uint8_t> args;
    static void pad(std::vector<uint8_t> &v) { while (v.size() % 4) v.push_back(0); }
    static void str(std::vector<uint8_t> &v, const std::string &s) { v.insert(v.end(), s.begin(), s.end()); v.push_back(0); pad(v); }
    static void be32(std::vector<uint8_t> &v, uint32_t x) { for (int i = 3; i >= 0; i--) v.push_back((uint8_t)(x >> (8 * i))); }
    explicit Osc(const std::string &addr) { str(b, addr); }
    Osc &i(int32_t x) { tags += 'i'; be32(args, (uint32_t)x); return *this; }
    Osc &f(float x) { tags += 'f'; uint32_t u; std::memcpy(&u, &x, 4); be32(args, u); return *this; }
    Osc &s(const std::string &x) { tags += 's'; str(args, x); return *this; }
    Osc &blob(const std::vector<uint8_t> &x) { tags += 'b'; be32(args, (uint32_t)x.size()); args.insert(args.end(), x.begin(), x.end()); pad(args); return *this; }
    std::vector<uint8_t> bytes() const { std::vector<uint8_t> v = b; str(v, tags); v.insert(v.end(), args.begin(), args.end()); return v; }
};

static std::atomic<int> g_done{0};
static void reply(const char *addr, const void *, size_t, void *) {
    if (!std::strcmp(addr, "/done")) g_done++;
    else if (!std::strcmp(addr, "/fail")) std::printf("scsynth: /fail\n");
}

int main(int argc, char **argv) {
    if (argc < 3) return 2;
    const double secs = argc > 3 ? atof(argv[3]) : 10;
    const bool paced = argc > 4 && atoi(argv[4]);
    std::vector<uint8_t> def;
    if (FILE *f = fopen(argv[1], "rb")) { uint8_t buf[4096]; size_t n; while ((n = fread(buf, 1, sizeof buf, f)) > 0) def.insert(def.end(), buf, buf + n); fclose(f); }
    sch::Options o;
    auto t0 = std::chrono::steady_clock::now();
    World *w = sch::create(o);
    if (!w) { std::printf("World_New failed\n"); return 1; }
    sch::setReplyHandler(w, reply, nullptr);
    const double createMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    { auto m = Osc("/d_recv").blob(def).bytes(); sch::send(w, m.data(), m.size()); }
    { auto m = Osc("/notify").i(1).bytes(); sch::send(w, m.data(), m.size()); }
    const int N = 128;
    std::vector<float> inL(N, 0), inR(N, 0), outL(N), outR(N);
    const float *in[2] = {inL.data(), inR.data()}; float *out[2] = {outL.data(), outR.data()};
    // let the definition arrive (asynchronous: the NRT thread, then back on the audio side)
    for (int k = 0; k < 2000 && g_done.load() == 0; k++) { sch::process(w, in, out, N); std::this_thread::sleep_for(std::chrono::milliseconds(1)); }
    std::printf("World_New %.1f ms; SynthDef %s\n", createMs, g_done.load() ? "loaded" : "NOT loaded");
    const long total = (long)(secs * o.sampleRate);
    std::vector<int16_t> wav;
    double cpu = 0, worst = 0; int notes = 0;
    const float scale[] = {220, 246.94f, 277.18f, 329.63f, 369.99f, 440, 493.88f, 554.37f};
    auto start = std::chrono::steady_clock::now();
    for (long f = 0; f < total; f += N) {
        if (f % (long)(o.sampleRate / 4) < N) {   // a note every 250 ms: /s_new PolyPerc -1 0 0 freq x release 1 cutoff 1200
            auto m = Osc("/s_new").s("PolyPerc").i(-1).i(0).i(0).s("freq").f(scale[notes % 8] * (notes % 3 ? 1 : 2))
                         .s("release").f(1.2f).s("cutoff").f(1200).s("amp").f(0.3f).bytes();
            sch::send(w, m.data(), m.size());
            notes++;
        }
        auto a = std::chrono::steady_clock::now();
        sch::process(w, in, out, N);
        const double d = std::chrono::duration<double>(std::chrono::steady_clock::now() - a).count();
        cpu += d; worst = std::max(worst, d);
        for (int i = 0; i < N; i++) { wav.push_back((int16_t)std::lrint(std::fmax(-1, std::fmin(1, outL[i])) * 32767)); wav.push_back((int16_t)std::lrint(std::fmax(-1, std::fmin(1, outR[i])) * 32767)); }
        if (paced) std::this_thread::sleep_until(start + std::chrono::microseconds((long long)((f + N) * 1e6 / o.sampleRate)));
    }
    double e2 = 0; for (auto s : wav) e2 += (double)s * s;
    std::printf("rendered %.1f s, %d notes: CPU %.2f %% of real time, slowest 128-frame block %.3f ms (budget %.2f ms), out rms %.4f\n",
                secs, notes, 100 * cpu / secs, worst * 1e3, N * 1e3 / o.sampleRate, std::sqrt(e2 / wav.size()) / 32767);
    if (FILE *f = fopen(argv[2], "wb")) {
        const uint32_t dataBytes = (uint32_t)(wav.size() * 2), rate = (uint32_t)o.sampleRate;
        auto le32 = [&](uint32_t x) { fwrite(&x, 4, 1, f); }; auto le16 = [&](uint16_t x) { fwrite(&x, 2, 1, f); };
        fwrite("RIFF", 1, 4, f); le32(36 + dataBytes); fwrite("WAVEfmt ", 1, 8, f); le32(16); le16(1); le16(2); le32(rate); le32(rate * 4); le16(4); le16(16);
        fwrite("data", 1, 4, f); le32(dataBytes); fwrite(wav.data(), 2, wav.size(), f); fclose(f);
    }
    sch::destroy(w);
    std::printf("done\n");
}

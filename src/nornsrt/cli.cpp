// nornsrt-cli: run a norns script offline (deterministic, audio time) and render its output.
//   nornsrt-cli --home <norns home> --script <path.lua> [--seconds 10] [--sr 48000] [--block 128]
//               [--in input.wav] [--out out.wav] [--trace trace.jsonl] [--events "t:key:n:z,t:enc:n:d,..."] [--seed n]
//               [--state-in pset.txt] (applied 0.5 s after load) [--state-out pset.txt] (written at the end)
//               [--midi 1] (a MIDI device "nornsrt virtual"; events "t:midi:status:d1:d2"; prints what scripts send)
//               [--grid 1] (virtual grid; events "t:grid:x:y:z") [--serve port|0] (adds the grid too)
//               [--mpc bpm[:loop beats]] (a simulated MPC transport: events "t:mpc:play", "t:mpc:stop",
//               "t:mpc:bpm:N", "t:mpc:loc:beat"; a loop length makes the song position wrap)
//               [--clock-follow 0|1|2] (the plugin's Clock setting, applied 0.6 s after load)
//               [--pace 1] (render in real time, e.g. for TAPE) [--reverb 0] (the plugin's Reverb switch off)
// The home must contain norns/lua (the norns tree) and dust/{code,data,audio}; the script must be inside it.
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "companion.h"
#include "runtime.h"
#include "sndfile_drwav.h"

struct Ev { double t; int kind; int a, b, c; };   // kind 0 key, 1 enc, 2 grid (a=x, b=y, c=z), 3 midi (status, d1, d2), 4 mpc (play/stop/bpm/loc, arg)

int main(int argc, char **argv) {
    nornsrt::Options o;
    std::string script, in, out, tracePath, events, screenOut, framesDir, stateIn, stateOut;
    double seconds = 10, inSeconds = 1e9;
    int block = 128, serve = -1, gridOn = 0, midiOn = 0, midiId = 0;
    bool pace = false;
    bool reverbOn = true;
    bool mpcOn = false, mpcPlaying = false;   // --mpc: simulated host transport
    double mpcBpm = 120, mpcLoop = 0, mpcPpq = 0, mpcBeat = 0;
    uint32_t mpcStarts = 0, mpcStops = 0;
    int clockFollow = -1;   // --reverb 0: the host's Reverb switch off   // --pace 1: render in real time (tape and other disk threads run in real time)
    size_t midiSent = 0;
    std::string midiLog;
    uint32_t lastGrid = 0;
    o.sampleRate = 48000;
    for (int i = 1; i + 1 < argc; i += 2) {
        std::string k = argv[i], v = argv[i + 1];
        if (k == "--home") o.home = v;
        else if (k == "--script") script = v;
        else if (k == "--seconds") seconds = atof(v.c_str());
        else if (k == "--pace") pace = atoi(v.c_str()) != 0;
        else if (k == "--reverb") reverbOn = atoi(v.c_str()) != 0;
        else if (k == "--mpc") { mpcOn = true; std::sscanf(v.c_str(), "%lf:%lf", &mpcBpm, &mpcLoop); }
        else if (k == "--clock-follow") clockFollow = atoi(v.c_str());
        else if (k == "--sr") o.sampleRate = (uint32_t)atoi(v.c_str());
        else if (k == "--block") block = atoi(v.c_str());
        else if (k == "--in") in = v;
        else if (k == "--out") out = v;
        else if (k == "--trace") tracePath = v;
        else if (k == "--events") events = v;
        else if (k == "--in-seconds") inSeconds = atof(v.c_str());
        else if (k == "--screen") screenOut = v;
        else if (k == "--frames") framesDir = v;
        else if (k == "--state-in") stateIn = v;
        else if (k == "--state-out") stateOut = v;
        else if (k == "--midi") midiOn = atoi(v.c_str());
        else if (k == "--grid") gridOn = atoi(v.c_str());
        else if (k == "--serve") serve = atoi(v.c_str());
        else if (k == "--seed") o.randomSeed = atoll(v.c_str());
        else if (k == "--buf-frames") o.bufFrames = (size_t)atol(v.c_str());
    }
    if (o.home.empty() || script.empty()) { std::fprintf(stderr, "usage: see the comment at the top of cli.cpp\n"); return 2; }
    if (!tracePath.empty()) o.trace = std::fopen(tracePath.c_str(), "w");
    std::vector<Ev> evs;
    for (size_t p = 0; p < events.size();) {
        size_t q = events.find(',', p);
        std::string item = events.substr(p, q == std::string::npos ? std::string::npos : q - p);
        double t; char kind[8]; int a, b;
        int c = 0;
        const int got = std::sscanf(item.c_str(), "%lf:%7[a-z]:%d:%d:%d", &t, kind, &a, &b, &c);
        if (got == 5 && std::strcmp(kind, "grid") == 0) evs.push_back({t, 2, a, b, c});
        else if (got == 5 && std::strcmp(kind, "midi") == 0) evs.push_back({t, 3, a, b, c});
        else if (got >= 2 && std::strcmp(kind, "mpc") == 0) {   // play, stop, bpm:N, loc:beat
            const char *w = item.c_str() + item.find("mpc:") + 4;
            int arg = 0;
            const char *colon = std::strchr(w, ':');
            if (colon) arg = std::atoi(colon + 1);
            const int sub = !std::strncmp(w, "play", 4) ? 0 : !std::strncmp(w, "stop", 4) ? 1 : !std::strncmp(w, "bpm", 3) ? 2 : 3;
            evs.push_back({t, 4, sub, arg, 0});
        }
        else if (got >= 4) evs.push_back({t, std::strcmp(kind, "key") == 0 ? 0 : 1, a, b, 0});
        if (q == std::string::npos) break;
        p = q + 1;
    }
    std::vector<float> inBuf;   // interleaved stereo input, looped
    if (!in.empty()) {
        SndfileHandle f(in);
        std::vector<float> raw((size_t)f.frames() * f.channels());
        f.readf(raw.data(), f.frames());
        for (int64_t i = 0; i < f.frames(); i++) {
            inBuf.push_back(raw[(size_t)i * f.channels()]);
            inBuf.push_back(raw[(size_t)i * f.channels() + (f.channels() > 1 ? 1 : 0)]);
        }
    }

    nornsrt::Runtime rt(o);
    rt.setReverbAllowed(reverbOn);
    auto t0 = std::chrono::steady_clock::now();
    if (!rt.boot()) { std::fprintf(stderr, "boot failed: %s\n", rt.lastError().c_str()); return 1; }
    auto waitDisk = [&] { while (rt.softcut()->disk.pending() > 0) std::this_thread::sleep_for(std::chrono::microseconds(200)); };
    if (gridOn || serve >= 0) rt.addGrid();
    if (midiOn) midiId = rt.addMidi("nornsrt virtual");   // events "t:midi:status:d1:d2"   // before the script, as a grid plugged in at boot
    rt.load(script);
    rt.step(0);
    waitDisk();
    double bootMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();

    std::vector<float> L(block), R(block), all;
    const long total = (long)(seconds * o.sampleRate);
    size_t ei = 0, inPos = 0;
    double audioCpu = 0, ctlCpu = 0;
    companion::Server server;
    std::vector<companion::Input> inputs;
    const auto wall0 = std::chrono::steady_clock::now();
    if (serve >= 0) {
        if (!server.start(serve ? serve : 5800, 16, serve == 0)) { std::fprintf(stderr, "serve: %s\n", server.lastError().c_str()); return 1; }
        std::printf("serve: http://%s:%d/?c=%s\n", serve == 0 ? "127.0.0.1" : companion::Server::localAddress().c_str(), server.port(), server.code().c_str());
        std::fflush(stdout);
    }
    uint64_t frameHash = 1469598103934665603ull; uint32_t lastPub = 0, frames = 0;   // FNV-1a over every published frame
    for (long done = 0; done < total; done += block) {
        double t = (double)done / o.sampleRate;
        auto c0 = std::chrono::steady_clock::now();
        while (ei < evs.size() && evs[ei].t <= t) {
            if (evs[ei].kind == 0) rt.key(evs[ei].a, evs[ei].b);
            else if (evs[ei].kind == 1) rt.enc(evs[ei].a, evs[ei].b);
            else if (evs[ei].kind == 2) rt.gridKey(evs[ei].a, evs[ei].b, evs[ei].c);
            else if (evs[ei].kind == 4) {
                const int sub = evs[ei].a, arg = evs[ei].b;
                if (sub == 0 && !mpcPlaying) { mpcPlaying = true; mpcStarts++; }
                else if (sub == 1 && mpcPlaying) { mpcPlaying = false; mpcStops++; }
                else if (sub == 2 && arg > 0) mpcBpm = arg;
                else if (sub == 3) mpcPpq = arg;   // relocate: the continuous beat line carries on
                std::printf("mpc %s %d at %.2f s\n", sub == 0 ? "play" : sub == 1 ? "stop" : sub == 2 ? "bpm" : "loc", arg, t);
            }
            else if (midiId) { const uint8_t m[3] = {(uint8_t)evs[ei].a, (uint8_t)evs[ei].b, (uint8_t)evs[ei].c}; rt.midiIn(midiId, m, 3); }
            ei++;
        }
        if (serve >= 0) {
            inputs.clear();
            server.takeInput(inputs);
            for (auto &e : inputs) {
                if (e.kind == companion::Input::Key) rt.key(e.n, e.v);
                else if (e.kind == companion::Input::Enc) rt.enc(e.n, e.v);
                else rt.gridKey(e.n, e.y, e.v);
            }
            uint8_t gl[128];
            const uint32_t gc = rt.gridFrame(gl);
            if (gc != lastGrid) { lastGrid = gc; server.offerGrid(gl, gc); }
        }
        if (!stateIn.empty() && t >= 0.5) {
            std::string text;
            if (FILE *sf = std::fopen(stateIn.c_str(), "rb")) { char b[4096]; size_t n; while ((n = std::fread(b, 1, sizeof b, sf)) > 0) text.append(b, n); std::fclose(sf); }
            std::printf("state-in: %s\n", rt.applyParamsState(text) ? "applied" : "FAILED");
            stateIn.clear();
        }
        if (mpcOn) {
            nornsrt::Runtime::HostClock h;
            h.valid = true; h.playing = mpcPlaying; h.bpm = mpcBpm; h.ppq = mpcPpq; h.beat = mpcBeat;
            h.starts = mpcStarts; h.stops = mpcStops;
            rt.setHostClock(h);
        }
        if (clockFollow >= 0 && t >= 0.6) { rt.applyClockFollow(clockFollow); clockFollow = -1; }
        rt.step(t);
        if (mpcOn && mpcPlaying) {   // the MPC's song position over this block (it moves only while playing)
            const double d = (double)block / o.sampleRate * mpcBpm / 60.0;
            mpcPpq += d; mpcBeat += d;
            if (mpcLoop > 0 && mpcPpq >= mpcLoop) mpcPpq -= mpcLoop;
        }
        waitDisk();
        {
            std::vector<nornsrt::Runtime::MidiOut> mo;
            rt.takeMidiOut(mo);
            for (auto &m : mo) {
                midiSent++;
                if (midiLog.size() < 400) { char b[16]; for (uint8_t x : m.bytes) { std::snprintf(b, sizeof b, "%02x", x); midiLog += b; } midiLog += ' '; }
            }
        }
        auto c1 = std::chrono::steady_clock::now();
        for (int i = 0; i < block; i++) {
            if (!inBuf.empty() && t < inSeconds) { L[i] = inBuf[inPos]; R[i] = inBuf[inPos + 1]; inPos = (inPos + 2) % inBuf.size(); }
            else { L[i] = R[i] = 0.f; }
        }
        rt.process(L.data(), R.data(), L.data(), R.data(), block);
        if (!framesDir.empty() && (done / block) % (o.sampleRate / block) == 0) {   // one frame per second
            uint8_t fb[128 * 64];
            rt.screen().frame(fb);
            char name[512];
            std::snprintf(name, sizeof name, "%s/frame-%03d.pgm", framesDir.c_str(), (int)(done / o.sampleRate));
            if (FILE *pf = std::fopen(name, "wb")) { std::fprintf(pf, "P5\n128 64\n15\n"); std::fwrite(fb, 1, sizeof fb, pf); std::fclose(pf); }
        }
        auto c2 = std::chrono::steady_clock::now();
        {
            uint8_t fb[128 * 64];
            uint32_t pc = rt.screen().frame(fb);
            if (pc != lastPub) {
                lastPub = pc; frames++;
                for (uint8_t v : fb) { frameHash ^= v; frameHash *= 1099511628211ull; }
                if (serve >= 0) server.offerFrame(fb, pc);
            }
        }
        ctlCpu += std::chrono::duration<double>(c1 - c0).count();
        audioCpu += std::chrono::duration<double>(c2 - c1).count();
        if (serve >= 0 || pace) std::this_thread::sleep_until(wall0 + std::chrono::microseconds((long long)((done + block) * 1e6 / o.sampleRate)));
        if (!out.empty()) for (int i = 0; i < block; i++) { all.push_back(L[i]); all.push_back(R[i]); }
    }
    if (!screenOut.empty()) {
        uint8_t fb[128 * 64];
        rt.screen().frame(fb);
        if (FILE *pf = std::fopen(screenOut.c_str(), "wb")) { std::fprintf(pf, "P5\n128 64\n15\n"); std::fwrite(fb, 1, sizeof fb, pf); std::fclose(pf); }
    }
    if (!out.empty()) {
        drwav_data_format f{};
        f.container = drwav_container_riff; f.format = DR_WAVE_FORMAT_IEEE_FLOAT; f.channels = 2; f.sampleRate = o.sampleRate; f.bitsPerSample = 32;
        drwav w;
        if (drwav_init_file_write(&w, out.c_str(), &f, nullptr)) { drwav_write_pcm_frames(&w, all.size() / 2, all.data()); drwav_uninit(&w); }
    }
    double peak = 0, sum = 0;
    for (float x : all) { peak = std::max(peak, (double)std::fabs(x)); sum += x * x; }
    std::printf("nornsrt-cli: %s | boot+load %.0f ms | %.1f s rendered | audio %.2f %% | control %.2f %% of real time | "
                "lua errors %ld | unimplemented calls %ld | onsets %ld | out peak %.3f rms %.4f\n",
                script.substr(script.rfind('/') + 1).c_str(), bootMs, seconds, 100 * audioCpu / seconds, 100 * ctlCpu / seconds,
                rt.errorCount(), rt.unimplementedCount(), rt.onsetCount(), peak, all.empty() ? 0.0 : std::sqrt(sum / all.size()));
    std::printf("screen: %u frames published, hash %016llx\n", frames, (unsigned long long)frameHash);
    if (!stateOut.empty())
        if (FILE *sf = std::fopen(stateOut.c_str(), "w")) { std::string st = rt.paramsState(); std::fwrite(st.data(), 1, st.size(), sf); std::fclose(sf); }
    std::printf("grid used by the script: %s\n", rt.gridUsed() ? "yes" : "no");
    if (midiOn) std::printf("midi: %zu messages sent: %s\n", midiSent, midiLog.c_str());
    if (rt.hasGrid()) {
        uint8_t gl[128]; const uint32_t gc = rt.gridFrame(gl);
        std::printf("grid: %u refreshes, last:", gc);
        for (int y = 0; y < 8; y++) { std::printf(" "); for (int x = 0; x < 16; x++) std::printf("%x", gl[y * 16 + x]); }
        std::printf("\n");
    }
    if (rt.errorCount()) std::printf("last error: %s\n", rt.lastError().c_str());
    if (o.trace) std::fclose(o.trace);
    return rt.errorCount() ? 1 : 0;
}

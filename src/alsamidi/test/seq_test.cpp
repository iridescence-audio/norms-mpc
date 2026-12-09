// alsamidi on a real ALSA sequencer: two of our own clients exchange messages (checks the event layout on this
// ABI), and the hardware inputs are listed and subscribed to briefly. Changes nothing else; closing removes all.
//   seq_test [subscribe]   (with "subscribe": connect to each hardware input, show /proc, disconnect)
#include "alsa_midi.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <thread>
#include <vector>
// probe: act like MPC towards the plugin's "norns" client: send notes in, read what comes out (its subscribers)
static int probe() {
    int nc = -1;
    std::ifstream f("/proc/asound/seq/clients"); std::string line;
    while (std::getline(f, line)) if (line.find(": \"norns\"") != std::string::npos) nc = std::atoi(line.c_str() + 7);
    if (nc < 0) { std::printf("probe: no \"norns\" client\n"); return 1; }
    alsamidi::Seq t;
    if (!t.open("nornsrt-probe")) { std::printf("probe: %s\n", t.error().c_str()); return 1; }
    t.connect({nc, 1, "norns out"});   // read what norns sends to its subscribers
    const uint8_t on[3] = {0x90, 60, 100}, off[3] = {0x80, 60, 0}, on2[3] = {0x91, 64, 90};
    t.sendTo(nc, 0, on, 3); t.sendTo(nc, 0, off, 3); t.sendTo(nc, 0, on2, 3);
    int got = 0;
    for (int i = 0; i < 200; i++) {
        got += t.poll([&](int c, int p, const uint8_t *d, size_t n) {
            std::printf("  from %d:%d", c, p); for (size_t k = 0; k < n; k++) std::printf(" %02x", d[k]); std::printf("\n");
        });
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    std::printf("probe: %d messages back from norns client %d\n", got, nc);
    return got >= 3 ? 0 : 1;
}

// dump: subscribe to the given ports (client:port ...) for N seconds and print every message with a timestamp.
// Read-only towards MPC: adds a subscription next to MPC's own, removed when the tool exits.
static int dump(double seconds, int argc, char **argv) {
    alsamidi::Seq t;
    if (!t.open("nornsrt-dump")) { std::printf("dump: %s\n", t.error().c_str()); return 1; }
    for (int i = 0; i < argc; i++) {
        int c = 0, p = 0;
        if (std::sscanf(argv[i], "%d:%d", &c, &p) == 2) std::printf("connect %d:%d %s\n", c, p, t.connect({c, p, argv[i]}) ? "ok" : "FAILED");
    }
    std::fflush(stdout);
    const auto t0 = std::chrono::steady_clock::now();
    int total = 0;
    while (std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() < seconds) {
        total += t.poll([&](int c, int p, const uint8_t *d, size_t n) {
            const double at = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            std::printf("%7.3f %d:%d", at, c, p);
            for (size_t k = 0; k < n && k < 24; k++) std::printf(" %02x", d[k]);
            if (n > 24) std::printf(" ... (%zu bytes)", n);
            std::printf("\n");
            std::fflush(stdout);
        });
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    std::printf("dump: %d messages\n", total);
    return 0;
}

int main(int argc, char **argv) {
    if (argc > 1 && std::strcmp(argv[1], "probe") == 0) return probe();
    if (argc > 2 && std::strcmp(argv[1], "dump") == 0) return dump(std::atof(argv[2]), argc - 3, argv + 3);
    alsamidi::Seq a, b;
    if (!a.open("nornsrt-test-a") || !b.open("nornsrt-test-b")) { std::printf("open failed: %s %s\n", a.error().c_str(), b.error().c_str()); return 1; }
    std::printf("clients a=%d (in port %d) b=%d\n", a.clientId(), a.inPort(), b.clientId());
    const std::vector<std::vector<uint8_t>> msgs = {
        {0x90, 60, 100}, {0x80, 60, 0}, {0xb3, 7, 64}, {0xe0, 0x00, 0x40}, {0xf8}, {0xc5, 12}, {0xf0, 0x7e, 0x7f, 0x06, 0x01, 0xf7}};
    for (auto &m : msgs) b.sendTo(a.clientId(), a.inPort(), m.data(), m.size());
    std::vector<std::vector<uint8_t>> got;
    for (int i = 0; i < 50 && got.size() < msgs.size(); i++) {
        a.poll([&](int c, int p, const uint8_t *d, size_t n) { (void)p; if (c == b.clientId()) got.emplace_back(d, d + n); });
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    int ok = got == msgs;
    for (auto &m : got) { std::printf("  got"); for (auto x : m) std::printf(" %02x", x); std::printf("\n"); }
    std::printf("loopback: %s (%zu of %zu)\n", ok ? "PASS" : "FAIL", got.size(), msgs.size());
    auto ins = a.hardwareInputs();
    for (auto &p : ins) std::printf("hardware input %d:%d \"%s\"\n", p.client, p.port, p.name.c_str());
    if (argc > 1 && std::strcmp(argv[1], "subscribe") == 0) {
        for (auto &p : ins) std::printf("connect %d:%d %s\n", p.client, p.port, a.connect(p) ? "ok" : "FAILED");
        std::ifstream f("/proc/asound/seq/clients"); std::string line, all;
        while (std::getline(f, line)) if (line.find("nornsrt-test-a") != std::string::npos || line.find("Connect") != std::string::npos || line.find("Client") == 0 || line.find("Port") != std::string::npos) all += line + "\n";
        std::cout << all;
        for (auto &p : ins) a.disconnect(p);
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        int n = a.poll([](int c, int p, const uint8_t *d, size_t n) { std::printf("  live input %d:%d %zu bytes (%02x)\n", c, p, n, d[0]); });
        std::printf("live messages while subscribed: %d\n", n);
    }
    return ok ? 0 : 1;
}

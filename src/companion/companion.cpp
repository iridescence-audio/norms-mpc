// SPDX-License-Identifier: GPL-3.0-or-later
#include "companion.h"

#include <algorithm>
#include <arpa/inet.h>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0   // macOS: SO_NOSIGPIPE on each socket instead
#endif

namespace companion {

extern const char *kPage;   // page.cpp

namespace {
using clk = std::chrono::steady_clock;
constexpr size_t kMaxRequest = 4096;
constexpr int kMaxClients = 4;
constexpr int kMaxBadCodes = 20;
constexpr size_t kMaxInputs = 256;

void nonblocking(int fd) { fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK); fcntl(fd, F_SETFD, FD_CLOEXEC); }
void noSigpipe(int fd) {
#ifdef SO_NOSIGPIPE
    int one = 1; setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
#else
    (void)fd;
#endif
}

std::string base64(const uint8_t *p, size_t n) {
    static const char *t = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string o; o.reserve((n + 2) / 3 * 4);
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = (uint32_t)p[i] << 16 | (i + 1 < n ? (uint32_t)p[i + 1] << 8 : 0) | (i + 2 < n ? p[i + 2] : 0);
        o += t[v >> 18 & 63]; o += t[v >> 12 & 63];
        o += i + 1 < n ? t[v >> 6 & 63] : '='; o += i + 2 < n ? t[v & 63] : '=';
    }
    return o;
}

// value of key in a query string "a=1&b=2" (no percent-decoding: every value we accept is digits or '-')
bool queryValue(const std::string &q, const char *key, std::string &out) {
    const size_t kl = std::strlen(key);
    size_t p = 0;
    while (p <= q.size()) {
        size_t e = q.find('&', p); if (e == std::string::npos) e = q.size();
        if (e - p > kl && q.compare(p, kl, key) == 0 && q[p + kl] == '=') { out = q.substr(p + kl + 1, e - p - kl - 1); return true; }
        p = e + 1;
    }
    return false;
}

bool smallInt(const std::string &s, int lo, int hi, int &v) {
    if (s.empty() || s.size() > 4) return false;
    char *end = nullptr; long x = std::strtol(s.c_str(), &end, 10);
    if (*end || x < lo || x > hi) return false;
    v = (int)x; return true;
}

std::string response(const char *status, const char *type, const std::string &body, const char *extra = "") {
    char h[512];
    std::snprintf(h, sizeof h, "HTTP/1.1 %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\nCache-Control: no-store\r\n"
                  "X-Content-Type-Options: nosniff\r\nConnection: close\r\n%s\r\n", status, type, body.size(), extra);
    return h + body;
}
} // namespace

struct Server::Client {
    int fd = -1;
    std::string in, out;
    bool sse = false, closeAfterWrite = false;
    uint32_t sentCount = 0, sentGrid = 0;
    clk::time_point since = clk::now(), lastSend = clk::now();
};

std::string Server::lastError() const { std::lock_guard<std::mutex> g(mutex_); return error_; }

std::string Server::localAddress() {
    std::string best;
    ifaddrs *ifs = nullptr;
    if (getifaddrs(&ifs) != 0) return best;
    for (ifaddrs *i = ifs; i; i = i->ifa_next) {
        if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET || (i->ifa_flags & IFF_LOOPBACK) || !(i->ifa_flags & IFF_UP)) continue;
        char b[INET_ADDRSTRLEN];
        inet_ntop(AF_INET, &((sockaddr_in *)i->ifa_addr)->sin_addr, b, sizeof b);
        best = b;
        if (std::strncmp(i->ifa_name, "wlan", 4) == 0 || std::strncmp(i->ifa_name, "en", 2) == 0) break;   // prefer Wi-Fi / ethernet
    }
    freeifaddrs(ifs);
    return best;
}

bool Server::start(int firstPort, int tries, bool loopbackOnly) {
    if (running()) return true;
    {
        uint32_t r = 0;
        int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
        if (fd < 0 || read(fd, &r, sizeof r) != (ssize_t)sizeof r) { if (fd >= 0) close(fd); std::lock_guard<std::mutex> g(mutex_); error_ = "no random source"; return false; }
        close(fd);
        char c[8]; std::snprintf(c, sizeof c, "%06u", r % 1000000u); code_ = c;
    }
    badCodes_ = 0;
    for (int p = firstPort; p < firstPort + tries; p++) {
        int fd = socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0) break;
        int one = 1; setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
        sockaddr_in a{}; a.sin_family = AF_INET; a.sin_port = htons((uint16_t)p);
        a.sin_addr.s_addr = htonl(loopbackOnly ? INADDR_LOOPBACK : INADDR_ANY);
        if (bind(fd, (sockaddr *)&a, sizeof a) == 0 && listen(fd, 8) == 0) { listenFd_ = fd; port_ = p; break; }
        close(fd);
    }
    if (listenFd_ < 0) { std::lock_guard<std::mutex> g(mutex_); error_ = "no free port"; return false; }
    nonblocking(listenFd_);
    if (pipe(wakeFd_) != 0) { close(listenFd_); listenFd_ = -1; std::lock_guard<std::mutex> g(mutex_); error_ = "pipe failed"; return false; }
    nonblocking(wakeFd_[0]); nonblocking(wakeFd_[1]);
    quit_.store(false);
    running_.store(true, std::memory_order_release);
    thread_ = std::thread([this] { loop(); });
    return true;
}

void Server::stop() {
    if (!thread_.joinable()) return;
    quit_.store(true, std::memory_order_release);
    char b = 1; (void)!write(wakeFd_[1], &b, 1);
    thread_.join();
    close(listenFd_); close(wakeFd_[0]); close(wakeFd_[1]);
    listenFd_ = wakeFd_[0] = wakeFd_[1] = -1; port_ = 0;
    running_.store(false, std::memory_order_release);
}

void Server::offerFrame(const uint8_t levels[128 * 64], uint32_t count) {
    std::lock_guard<std::mutex> g(mutex_);
    std::memcpy(frame_, levels, sizeof frame_);
    frameCount_ = count;
}

void Server::offerGrid(const uint8_t levels[128], uint32_t count) {
    std::lock_guard<std::mutex> g(mutex_);
    std::memcpy(grid_, levels, sizeof grid_);
    gridCount_ = count;
}

size_t Server::takeInput(std::vector<Input> &out) {
    std::lock_guard<std::mutex> g(mutex_);
    const size_t n = inputs_.size();
    out.insert(out.end(), inputs_.begin(), inputs_.end());
    inputs_.clear();
    return n;
}

bool Server::codeOk(const std::string &query) {
    if (badCodes_ >= kMaxBadCodes) return false;
    std::string c;
    bool ok = queryValue(query, "c", c) && c.size() == code_.size();
    if (ok) { unsigned d = 0; for (size_t i = 0; i < c.size(); i++) d |= (unsigned)(c[i] ^ code_[i]); ok = d == 0; }
    if (!ok) badCodes_++;
    return ok;
}

void Server::handle(Client &c) {
    const size_t end = c.in.find("\r\n\r\n");
    if (end == std::string::npos) {
        if (c.in.size() > kMaxRequest) { c.out = response("431 Request Header Fields Too Large", "text/plain", "too large\n"); c.closeAfterWrite = true; }
        return;
    }
    const size_t le = c.in.find("\r\n");
    const std::string line = c.in.substr(0, le);
    c.in.clear();
    const size_t s1 = line.find(' '), s2 = line.find(' ', s1 + 1);
    const std::string method = s1 == std::string::npos ? "" : line.substr(0, s1);
    const std::string target = s2 == std::string::npos ? "" : line.substr(s1 + 1, s2 - s1 - 1);
    const size_t qm = target.find('?');
    const std::string path = target.substr(0, qm), query = qm == std::string::npos ? "" : target.substr(qm + 1);
    c.closeAfterWrite = true;
    if (method != "GET" && method != "POST") { c.out = response("405 Method Not Allowed", "text/plain", "method\n"); return; }
    if (method == "GET" && (path == "/" || path == "/index.html")) {
        c.out = response("200 OK", "text/html; charset=utf-8", kPage,
                         "Content-Security-Policy: default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; connect-src 'self'\r\n");
        return;
    }
    if (path != "/events" && path != "/input") { c.out = response("404 Not Found", "text/plain", "not found\n"); return; }
    if (!codeOk(query)) {
        c.out = response("403 Forbidden", "text/plain", badCodes_ >= kMaxBadCodes ? "locked: turn Screen off and on\n" : "wrong code\n");
        return;
    }
    if (path == "/events" && method == "GET") {
        c.out = "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\n"
                "Connection: keep-alive\r\n\r\nretry: 1000\n\n";
        c.sse = true; c.closeAfterWrite = false; c.sentCount = 0; c.sentGrid = 0;   // the current frame follows at once
        return;
    }
    if (path == "/input" && method == "POST") {
        std::string a, b; int n = 0, v = 0; Input in{};
        std::string g; int gy = 0;
        if (queryValue(query, "k", a) && queryValue(query, "z", b) && smallInt(a, 1, 3, n) && smallInt(b, 0, 1, v)) in = {Input::Key, n, v};
        else if (queryValue(query, "e", a) && queryValue(query, "d", b) && smallInt(a, 1, 3, n) && smallInt(b, -64, 64, v)) in = {Input::Enc, n, v};
        else if (queryValue(query, "gx", a) && queryValue(query, "gy", g) && queryValue(query, "gz", b) && smallInt(a, 1, 16, n) &&
                 smallInt(g, 1, 8, gy) && smallInt(b, 0, 1, v)) in = {Input::Grid, n, v, gy};
        else { c.out = response("400 Bad Request", "text/plain", "k=1..3&z=0|1, e=1..3&d=-64..64 or gx=1..16&gy=1..8&gz=0|1\n"); return; }
        {
            std::lock_guard<std::mutex> g(mutex_);
            if (inputs_.size() < kMaxInputs) inputs_.push_back(in);
        }
        c.out = response("204 No Content", "text/plain", "");
        return;
    }
    c.out = response("405 Method Not Allowed", "text/plain", "method\n");
}

void Server::loop() {
    std::vector<Client> cs;
    std::vector<pollfd> pf;
    uint8_t frame[128 * 64];
    uint8_t packed[128 * 32];
    std::string event, gridEvent;
    uint32_t eventCount = 0, gridCount = 0;
    uint8_t grid[128];
    auto lastBeat = clk::now();
    while (!quit_.load(std::memory_order_acquire)) {
        pf.clear();
        pf.push_back({wakeFd_[0], POLLIN, 0});
        pf.push_back({listenFd_, (short)((int)cs.size() < kMaxClients ? POLLIN : 0), 0});
        for (auto &c : cs) pf.push_back({c.fd, (short)(POLLIN | (c.out.empty() ? 0 : POLLOUT)), 0});
        poll(pf.data(), (nfds_t)pf.size(), 15);
        if (pf[0].revents & POLLIN) { char b[16]; while (read(wakeFd_[0], b, sizeof b) > 0) {} }
        const auto now = clk::now();
        // the latest frame, encoded once for every subscriber
        {
            std::lock_guard<std::mutex> g(mutex_);
            if (frameCount_ != eventCount) { std::memcpy(frame, frame_, sizeof frame); eventCount = frameCount_; event.clear(); }
            if (gridCount_ != gridCount) { std::memcpy(grid, grid_, sizeof grid); gridCount = gridCount_; gridEvent.clear(); }
        }
        if (event.empty() && eventCount) {
            for (int i = 0; i < 128 * 32; i++) packed[i] = (uint8_t)((frame[2 * i] & 15) << 4 | (frame[2 * i + 1] & 15));
            event = "data: " + base64(packed, sizeof packed) + "\n\n";
        }
        if (gridEvent.empty() && gridCount) {
            static const char *hex = "0123456789abcdef";
            gridEvent = "event: grid\ndata: ";
            for (uint8_t v : grid) gridEvent += hex[v & 15];
            gridEvent += "\n\n";
        }
        const bool beat = now - lastBeat > std::chrono::seconds(15);
        if (beat) lastBeat = now;
        for (size_t i = 0; i < cs.size(); i++) {
            Client &c = cs[i];
            const short re = pf[i + 2].revents;   // cs and pf[2..] are in the same order (no client added since poll)
            bool dead = (re & (POLLERR | POLLHUP | POLLNVAL)) != 0;
            if (!dead && (re & POLLIN)) {
                char b[2048];
                ssize_t n = recv(c.fd, b, sizeof b, 0);
                if (n <= 0) dead = !(n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK));
                else if (!c.sse) { c.in.append(b, (size_t)n); if (c.out.empty()) handle(c); }
            }
            if (!dead && c.sse && c.out.empty()) {   // latest frame wins: a slow client skips frames
                if (now - c.lastSend >= std::chrono::milliseconds(33)) {
                    if (eventCount != c.sentCount && !event.empty()) { c.out = event; c.sentCount = eventCount; }
                    if (gridCount != c.sentGrid && !gridEvent.empty()) { c.out += gridEvent; c.sentGrid = gridCount; }
                    if (!c.out.empty()) c.lastSend = now;
                }
                if (c.out.empty() && beat) c.out = ": beat\n\n";
            }
            if (!dead && !c.out.empty()) {
                ssize_t n = send(c.fd, c.out.data(), c.out.size(), MSG_NOSIGNAL);
                if (n > 0) c.out.erase(0, (size_t)n);
                else if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK) dead = true;
                if (c.out.empty() && c.closeAfterWrite) dead = true;
            }
            if (!c.sse && c.out.empty() && now - c.since > std::chrono::seconds(5)) dead = true;   // slow or idle request
            if (dead) { close(c.fd); c.fd = -1; }
        }
        cs.erase(std::remove_if(cs.begin(), cs.end(), [](const Client &c) { return c.fd < 0; }), cs.end());
        if (pf[1].revents & POLLIN) {   // after the pass, so cs and pf stay aligned within it
            for (;;) {
                int fd = accept(listenFd_, nullptr, nullptr);
                if (fd < 0) break;
                if ((int)cs.size() >= kMaxClients) { close(fd); continue; }
                nonblocking(fd); noSigpipe(fd);
                int one = 1; setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
                Client c; c.fd = fd; cs.push_back(std::move(c));
            }
        }
        clients_.store((int)cs.size(), std::memory_order_relaxed);
    }
    for (auto &c : cs) close(c.fd);
    clients_.store(0);
}

} // namespace companion

// companion: the norns screen and keys/encoders in a web browser on the same network.
//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// A tiny HTTP server on its own thread, started only on request (the plugin's Screen switch). It serves:
//   GET  /              one self-contained page (no external resources)
//   GET  /events?c=CODE  Server-Sent Events: the 128x64 screen, 4 bits per pixel, base64, at most 30 frames/s
//   POST /input?c=CODE&k=N&z=Z  or  &e=N&d=D  or  &gx=X&gy=Y&gz=Z   key, encoder (N 1-3) or grid (16x8) event
//   (the same /events stream carries "event: grid" messages with the 16x8 LED levels once a grid is offered)
// Every request except the page needs the pairing code (6 random digits per start, shown on the MPC). After 20 wrong
// codes the server refuses all further requests until it is restarted. Nothing else is served: no files, no script
// upload, no Lua. Requests are limited to 4 KB, at most 4 clients at once.
//
// Threads: the server never touches the norns runtime. The control thread hands it frames (offerFrame) and takes
// input events (takeInput); both are short mutex sections, never on the audio thread.
#pragma once
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace companion {

struct Input {
    enum Kind { Key, Enc, Grid } kind;
    int n, v, y = 0;   // Key: n 1-3, v = z; Enc: n 1-3, v = delta; Grid: n = x 1-16, y 1-8, v = z
};

class Server {
  public:
    Server() = default;
    ~Server() { stop(); }
    Server(const Server &) = delete;
    Server &operator=(const Server &) = delete;

    // binds the first free port in [firstPort, firstPort + tries); false if none (lastError says why)
    bool start(int firstPort = 5800, int tries = 16, bool loopbackOnly = false);
    void stop();
    bool running() const { return running_.load(std::memory_order_acquire); }
    int port() const { return port_; }
    const std::string &code() const { return code_; }
    std::string lastError() const;
    static std::string localAddress();   // first non-loopback IPv4 address, or ""

    void offerFrame(const uint8_t levels[128 * 64], uint32_t count);   // levels 0-15
    void offerGrid(const uint8_t levels[128], uint32_t count);          // 16x8 row-major, levels 0-15
    size_t takeInput(std::vector<Input> &out);                          // appends, returns how many
    int clients() const { return clients_.load(std::memory_order_relaxed); }

  private:
    struct Client;
    void loop();
    void handle(Client &c);
    bool codeOk(const std::string &query);

    std::thread thread_;
    std::atomic<bool> running_{false}, quit_{false};
    int listenFd_ = -1, wakeFd_[2] = {-1, -1}, port_ = 0;
    std::string code_;
    int badCodes_ = 0;
    std::atomic<int> clients_{0};

    mutable std::mutex mutex_;   // guards everything below
    uint8_t frame_[128 * 64] = {};
    uint32_t frameCount_ = 0;
    uint8_t grid_[128] = {};
    uint32_t gridCount_ = 0;
    std::vector<Input> inputs_;
    std::string error_;
};

} // namespace companion

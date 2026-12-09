// SuperCollider engines on the embedded scsynth (src/scsynth): what each CroneEngine does in sclang, done here.
//
// SPDX-License-Identifier: GPL-3.0-or-later   (the engines' logic follows their GPL-3.0 .sc files)
//
// A norns engine is a .sc class: SynthDefs, buses and nodes made in alloc, and commands (addCommand) that start
// synths or set their controls. The SynthDefs are compiled ahead of time from the engine's own source
// (tools/scsyndef, sc_synthdefs.h); each engine's alloc and commands are an Engine below, which turns them into the
// OSC messages sclang would have sent. Everything here runs on the runtime's control thread, nodeEnded included
// (the runtime posts scsynth's /n_end notifications over to it).
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace sce {

// minimal OSC message writer
struct OscMsg {
    std::vector<uint8_t> addr, args;
    std::string tags = ",";
    static void pad(std::vector<uint8_t> &v) { while (v.size() % 4) v.push_back(0); }
    static void str(std::vector<uint8_t> &v, const std::string &x) { v.insert(v.end(), x.begin(), x.end()); v.push_back(0); pad(v); }
    static void be32(std::vector<uint8_t> &v, uint32_t x) { for (int k = 3; k >= 0; k--) v.push_back((uint8_t)(x >> (8 * k))); }
    explicit OscMsg(const std::string &a) { str(addr, a); }
    OscMsg &i(int32_t x) { tags += 'i'; be32(args, (uint32_t)x); return *this; }
    OscMsg &f(float x) { tags += 'f'; uint32_t u; std::memcpy(&u, &x, 4); be32(args, u); return *this; }
    OscMsg &s(const std::string &x) { tags += 's'; str(args, x); return *this; }
    OscMsg &b(const unsigned char *p, size_t n) { tags += 'b'; be32(args, (uint32_t)n); args.insert(args.end(), p, p + n); pad(args); return *this; }
    std::vector<uint8_t> bytes() const { std::vector<uint8_t> v = addr; str(v, tags); v.insert(v.end(), args.begin(), args.end()); return v; }
};

using Send = std::function<void(const std::vector<uint8_t> &)>;
struct Blob { const unsigned char *data; size_t size; };

class Engine {
  public:
    virtual ~Engine() = default;
    // the engine's alloc after its SynthDefs are in: groups, buses, permanent synths
    virtual void alloc(const Send &) {}
    // command idx (0-based, the order of commands()) with its numeric arguments
    virtual void command(int idx, const double *a, int n, const Send &) = 0;
    // a node of this engine ended (doneAction, or freed)
    virtual void nodeEnded(int) {}
};

struct Desc {
    const char *name;
    std::vector<std::pair<const char *, const char *>> commands;   // {name, OSC format} as the engine's addCommand
    std::vector<Blob> defs;                                         // SynthDefs to /d_recv before alloc
    std::unique_ptr<Engine> (*make)();
};

// the SuperCollider engines this build has
const std::vector<Desc> &engines();
const Desc *find(const std::string &name);

} // namespace sce

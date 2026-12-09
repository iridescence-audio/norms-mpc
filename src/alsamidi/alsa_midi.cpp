// SPDX-License-Identifier: GPL-3.0-or-later
#include "alsa_midi.h"

#include <cerrno>
#include <cstring>
#include <dlfcn.h>

namespace alsamidi {

namespace {
// alsa-lib constants (asoundlib.h; stable ABI)
constexpr int kOpenDuplex = 3, kNonblock = 1;
constexpr unsigned kCapRead = 1u << 0, kCapWrite = 1u << 1, kCapSubsRead = 1u << 5, kCapSubsWrite = 1u << 6;
constexpr unsigned kTypeMidiGeneric = 1u << 1, kTypeApplication = 1u << 20;
constexpr int kKernelClient = 2;
constexpr unsigned char kQueueDirect = 253;
// snd_seq_event_t byte offsets
constexpr int kOffQueue = 3, kOffSrcClient = 12, kOffSrcPort = 13, kOffDstClient = 14, kOffDstPort = 15;
constexpr size_t kEventSize = 28;
} // namespace

struct Seq::Api {
    int (*seq_open)(void **, const char *, int, int);
    int (*seq_close)(void *);
    int (*set_client_name)(void *, const char *);
    int (*client_id)(void *);
    int (*create_simple_port)(void *, const char *, unsigned, unsigned);
    int (*connect_from)(void *, int, int, int);
    int (*disconnect_from)(void *, int, int, int);
    int (*event_input)(void *, void **);
    int (*event_output_direct)(void *, void *);
    int (*cinfo_malloc)(void **);
    void (*cinfo_free)(void *);
    void (*cinfo_set_client)(void *, int);
    int (*query_next_client)(void *, void *);
    int (*cinfo_get_client)(const void *);
    const char *(*cinfo_get_name)(const void *);
    int (*cinfo_get_type)(const void *);
    int (*pinfo_malloc)(void **);
    void (*pinfo_free)(void *);
    void (*pinfo_set_client)(void *, int);
    void (*pinfo_set_port)(void *, int);
    int (*query_next_port)(void *, void *);
    int (*pinfo_get_port)(const void *);
    const char *(*pinfo_get_name)(const void *);
    unsigned (*pinfo_get_capability)(const void *);
    int (*mev_new)(size_t, void **);
    void (*mev_free)(void *);
    long (*mev_decode)(void *, unsigned char *, long, const void *);
    int (*mev_encode_byte)(void *, int, void *);
    void (*mev_reset_encode)(void *);
    void (*mev_no_status)(void *, int);
};

bool Seq::open(const char *clientName) {
    close();
    lib_ = dlopen("libasound.so.2", RTLD_NOW | RTLD_LOCAL);
    if (!lib_) { err_ = "libasound.so.2 not found"; return false; }
    api_ = new Api{};
    bool ok = true;
    auto sym = [&](auto &fp, const char *name) {
        void *p = dlsym(lib_, name);
        if (!p) ok = false;
        std::memcpy(&fp, &p, sizeof p);
    };
    sym(api_->seq_open, "snd_seq_open"); sym(api_->seq_close, "snd_seq_close");
    sym(api_->set_client_name, "snd_seq_set_client_name"); sym(api_->client_id, "snd_seq_client_id");
    sym(api_->create_simple_port, "snd_seq_create_simple_port");
    sym(api_->connect_from, "snd_seq_connect_from"); sym(api_->disconnect_from, "snd_seq_disconnect_from");
    sym(api_->event_input, "snd_seq_event_input"); sym(api_->event_output_direct, "snd_seq_event_output_direct");
    sym(api_->cinfo_malloc, "snd_seq_client_info_malloc"); sym(api_->cinfo_free, "snd_seq_client_info_free");
    sym(api_->cinfo_set_client, "snd_seq_client_info_set_client"); sym(api_->query_next_client, "snd_seq_query_next_client");
    sym(api_->cinfo_get_client, "snd_seq_client_info_get_client"); sym(api_->cinfo_get_name, "snd_seq_client_info_get_name");
    sym(api_->cinfo_get_type, "snd_seq_client_info_get_type");
    sym(api_->pinfo_malloc, "snd_seq_port_info_malloc"); sym(api_->pinfo_free, "snd_seq_port_info_free");
    sym(api_->pinfo_set_client, "snd_seq_port_info_set_client"); sym(api_->pinfo_set_port, "snd_seq_port_info_set_port");
    sym(api_->query_next_port, "snd_seq_query_next_port"); sym(api_->pinfo_get_port, "snd_seq_port_info_get_port");
    sym(api_->pinfo_get_name, "snd_seq_port_info_get_name"); sym(api_->pinfo_get_capability, "snd_seq_port_info_get_capability");
    sym(api_->mev_new, "snd_midi_event_new"); sym(api_->mev_free, "snd_midi_event_free");
    sym(api_->mev_decode, "snd_midi_event_decode"); sym(api_->mev_encode_byte, "snd_midi_event_encode_byte");
    sym(api_->mev_reset_encode, "snd_midi_event_reset_encode"); sym(api_->mev_no_status, "snd_midi_event_no_status");
    if (!ok) { err_ = "libasound.so.2 lacks a sequencer symbol"; close(); return false; }
    if (api_->seq_open(&h_, "default", kOpenDuplex, kNonblock) < 0) { h_ = nullptr; err_ = "no ALSA sequencer"; close(); return false; }
    api_->set_client_name(h_, clientName);
    inPort_ = api_->create_simple_port(h_, "in", kCapWrite | kCapSubsWrite, kTypeMidiGeneric | kTypeApplication);
    outPort_ = api_->create_simple_port(h_, "out", kCapRead | kCapSubsRead, kTypeMidiGeneric | kTypeApplication);
    if (inPort_ < 0 || outPort_ < 0 || api_->mev_new(1024, &dec_) < 0 || api_->mev_new(1024, &enc_) < 0) {
        err_ = "could not create ports"; close(); return false;
    }
    api_->mev_no_status(dec_, 1);   // every decoded message carries its status byte (norns expects that)
    return true;
}

void Seq::close() {
    if (api_) {
        if (dec_) api_->mev_free(dec_);
        if (enc_) api_->mev_free(enc_);
        if (h_) api_->seq_close(h_);   // closing the client removes its ports and subscriptions
    }
    dec_ = enc_ = h_ = nullptr;
    delete api_; api_ = nullptr;
    if (lib_) dlclose(lib_);
    lib_ = nullptr;
    inPort_ = outPort_ = -1;
}

int Seq::clientId() const { return h_ ? api_->client_id(h_) : -1; }

std::vector<Port> Seq::hardwareInputs() {
    std::vector<Port> out;
    if (!h_) return out;
    void *ci = nullptr, *pi = nullptr;
    if (api_->cinfo_malloc(&ci) < 0) return out;
    if (api_->pinfo_malloc(&pi) < 0) { api_->cinfo_free(ci); return out; }
    api_->cinfo_set_client(ci, -1);
    const int self = clientId();
    while (api_->query_next_client(h_, ci) >= 0) {
        const int c = api_->cinfo_get_client(ci);
        if (c == 0 || c == self || api_->cinfo_get_type(ci) != kKernelClient) continue;
        const std::string cname = api_->cinfo_get_name(ci) ? api_->cinfo_get_name(ci) : "";
        api_->pinfo_set_client(pi, c);
        api_->pinfo_set_port(pi, -1);
        while (api_->query_next_port(h_, pi) >= 0) {
            const unsigned caps = api_->pinfo_get_capability(pi);
            if ((caps & (kCapRead | kCapSubsRead)) != (kCapRead | kCapSubsRead)) continue;
            const std::string pname = api_->pinfo_get_name(pi) ? api_->pinfo_get_name(pi) : "";
            if (pname.find("Public") != std::string::npos || pname.find("Private") != std::string::npos) continue;   // MPC internals
            out.push_back({c, api_->pinfo_get_port(pi), pname.compare(0, cname.size(), cname) == 0 ? pname : cname + " " + pname});
        }
    }
    api_->pinfo_free(pi);
    api_->cinfo_free(ci);
    return out;
}

bool Seq::connect(const Port &p) { return h_ && api_->connect_from(h_, inPort_, p.client, p.port) >= 0; }
void Seq::disconnect(const Port &p) { if (h_) api_->disconnect_from(h_, inPort_, p.client, p.port); }

int Seq::poll(const std::function<void(int, int, const uint8_t *, size_t)> &f) {
    if (!h_) return 0;
    int count = 0;
    unsigned char buf[1024];
    for (int guard = 0; guard < 4096; guard++) {   // bounded per call
        void *ev = nullptr;
        const int r = api_->event_input(h_, &ev);
        if (r < 0 || !ev) break;   // -EAGAIN: nothing pending (non-blocking), or an error
        const long n = api_->mev_decode(dec_, buf, sizeof buf, ev);
        if (n > 0) {
            const unsigned char *e = (const unsigned char *)ev;
            f(e[kOffSrcClient], e[kOffSrcPort], buf, (size_t)n);
            count++;
        }
    }
    return count;
}

bool Seq::sendTo(int client, int port, const uint8_t *bytes, size_t n) {
    if (!h_) return false;
    alignas(8) unsigned char ev[64];
    api_->mev_reset_encode(enc_);
    bool ok = true;
    for (size_t i = 0; i < n; i++) {
        std::memset(ev, 0, sizeof ev);
        if (api_->mev_encode_byte(enc_, bytes[i], ev) == 1) {   // a complete event
            ev[kOffQueue] = kQueueDirect;
            ev[kOffSrcPort] = (unsigned char)outPort_;
            ev[kOffDstClient] = (unsigned char)client;
            ev[kOffDstPort] = (unsigned char)port;
            if (api_->event_output_direct(h_, ev) < 0) ok = false;
        }
    }
    static_assert(kEventSize <= sizeof ev, "event buffer");
    return ok;
}

bool Seq::send(const Port &p, const uint8_t *bytes, size_t n) { return sendTo(p.client, p.port, bytes, n); }

} // namespace alsamidi

// alsamidi: MIDI devices for norns through the ALSA sequencer, without headers or a link-time dependency.
//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// libasound.so.2 is dlopen'ed (on the MPC it is already loaded in MPC's process). The plugin's own sequencer client
// subscribes *in addition* to hardware MIDI inputs (the DIN ports, USB devices): ALSA delivers to every subscriber,
// so MPC's own connections are untouched. Events are converted to raw MIDI bytes with alsa-lib's snd_midi_event
// coder; the only struct fields touched directly are the address and queue bytes of snd_seq_event_t (layout fixed
// by the ALSA ABI: type, flags, tag, queue, 8-byte time, source{client,port}, dest{client,port}, 12-byte data).
//
// Thread use: one thread (the control thread), non-blocking; nothing here is real-time safe.
#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace alsamidi {

struct Port { int client = 0, port = 0; std::string name; };   // name: "<client name> <port name>"

class Seq {
  public:
    Seq() = default;
    ~Seq() { close(); }
    Seq(const Seq &) = delete;
    Seq &operator=(const Seq &) = delete;

    bool open(const char *clientName);   // false: no libasound or no sequencer (error() says which)
    void close();
    bool isOpen() const { return h_ != nullptr; }
    const std::string &error() const { return err_; }
    int clientId() const;

    // hardware MIDI inputs worth offering to norns: readable, subscribable ports of kernel clients (DIN, USB),
    // excluding the System client and the MPC's internal "Public"/"Private" ports
    std::vector<Port> hardwareInputs();
    // our input port <- src, and our output port -> src (scripts' midi out goes back to the same device)
    bool connect(const Port &p);
    void disconnect(const Port &p);

    // drain pending input: f(client, port, bytes, n) for each MIDI message (sysex included); returns messages read
    int poll(const std::function<void(int, int, const uint8_t *, size_t)> &f);
    // raw MIDI bytes to one device (through our output port, direct, not queued)
    bool send(const Port &p, const uint8_t *bytes, size_t n);
    // raw MIDI bytes to whoever subscribes to our output port (MPC connects itself to new sequencer ports)
    bool sendSubscribers(const uint8_t *bytes, size_t n) { return sendTo(254, 253, bytes, n); }   // SUBSCRIBERS, UNKNOWN

    // test support: a second client can address our input port directly
    int inPort() const { return inPort_; }
    bool sendTo(int client, int port, const uint8_t *bytes, size_t n);

  private:
    struct Api;
    Api *api_ = nullptr;
    void *lib_ = nullptr, *h_ = nullptr, *dec_ = nullptr, *enc_ = nullptr;
    int inPort_ = -1, outPort_ = -1;
    std::string err_;
};

} // namespace alsamidi

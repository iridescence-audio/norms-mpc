// orgrt: an Organelle inside a plugin. One Pure Data instance (libpd, multi-instance build) runs C&G's mother.pd
// and a patch's main.pd; this class plays the part of the Organelle's "mother" program around it: the panel (knobs,
// keys, aux, encoder, footswitch), the OLED (C&G's OledScreen code), the LED and MIDI.
//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Threads:
//   control thread  load()/unload(), the panel calls, step() (drains what Pd said, renders the OLED), frame()
//   audio thread    process() only: drains the panel's queue into Pd, runs Pd in 64-frame ticks
// A Pd instance belongs to one thread at a time: load() builds a new instance on the control thread (the patch's
// loadbangs run there), then publishes it to the audio thread; the previous instance is freed on the control thread
// once the audio thread has let go of it. Pd's messages are computed in process(), as with libpd anywhere.
//
// Latency: 64 frames (Pd's block), whatever the host's block size.
#pragma once
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

class OledScreen;

namespace orgrt {

struct Options {
    std::string motherDir;   // mother.pd, override.pd, override2.pd, version (src/organelle/mother/make_mother.py)
    std::string userDir;     // the Organelle's /usbdrive and /sdcard (patch data, recordings)
    std::string libDir;      // extra abstractions searched by every patch (may be empty)
    int sampleRate = 44100;
    FILE *log = stderr;
};

struct HostClock { bool valid = false, playing = false; double bpm = 120, beat = 0; };   // for abl_link~

class Runtime {
  public:
    explicit Runtime(const Options &o);
    ~Runtime();
    Runtime(const Runtime &) = delete;
    Runtime &operator=(const Runtime &) = delete;

    // control thread ----------------------------------------------------------------------------------------
    bool load(const std::string &patchDir);   // main.pd in patchDir; false (lastError) if Pd could not open it
    void unload();
    const std::string &patchDir() const { return patchDir_; }
    std::string lastError() const;
    long errorCount() const { return errors_.load(); }

    // the panel. Knobs and volume 0..1 (the Organelle's 0-1023), keys 1-24 (key 0 is aux), encoder +1/-1.
    void setKnob(int k, float v);   // k 0-3 knobs, 4 volume, 5 expression pedal
    void key(int k, bool down);     // 0 = aux, 1-24 = the keys
    void aux(bool down) { key(0, down); }
    void encoderTurn(int dir);      // to the patch (only meaningful when encoderToPatch())
    void encoderButton(bool down);
    void footswitch(bool down);
    void midiIn(const uint8_t *bytes, size_t n);   // one complete message (notes, CCs, program change, bend, clock)

    // pump what Pd said since the last call (OLED, LED, prints, MIDI out); then render. now in seconds.
    void step(double now);
    uint32_t frame(uint8_t levels[128 * 64]) const;   // the OLED as levels 0/15; returns a change counter
    int led() const { return ledFlash_ > 0 ? 7 : led_; }   // 0 off, 1-7 colours (Organelle LED codes); 7 while flashing
    bool encoderToPatch() const;                       // the patch asked for the encoder (/enablepatchsub)
    bool takeGoHome() { bool g = goHome_; goHome_ = false; return g; }   // the patch asked for the menu
    struct MidiOut { uint8_t b[3]; uint8_t n; };
    void takeMidiOut(std::vector<MidiOut> &out) { out.swap(midiOut_); midiOut_.clear(); }

    // audio thread ------------------------------------------------------------------------------------------
    void setHostClock(const HostClock &c);   // before process(): the MPC's tempo and position at the block start
    void process(const float *inL, const float *inR, float *outL, float *outR, int n);
    bool running() const { return live_.load(std::memory_order_acquire) != nullptr; }

    // for the hooks (C callbacks) --------------------------------------------------------------------------
    struct Instance;
    struct Sub;   // a [pd~] of the patch
    void hookMessage(Instance *in, const char *recv, const char *sel, int argc, const void *argv);
    void hookPrint(Instance *in, const char *s);
    void hookMidi(Instance *in, uint8_t a, uint8_t b, uint8_t c, int n);
    bool mapPath(Instance *in, const char *path, char *out, int size) const;
    bool mapPathExact(Instance *in, const char *path, char *out, int size) const;

  private:
    struct Command;                          // panel -> Pd (control -> audio)
    void send(const Command &c);             // queue, or straight into Pd while the instance is still ours
    void deliver(Instance *in, const Command &c);   // into Pd, on the instance's owner thread
    void retire(Instance *in);
    void installHooks();
    void serviceSubs(Instance *in);
    void freeSub(Sub *s);
    void drain(Instance *in);                // Pd -> host records
    void handleOsc(const std::vector<std::string> &syms, const std::vector<float> &nums, const std::vector<char> &types);
    void render();

    Options opt_;
    std::string patchDir_;
    std::atomic<Instance *> live_{nullptr};
    std::atomic<int> inProcess_{0};
    Instance *owned_ = nullptr;   // the instance being built (control thread)
    // FIFO to Pd's 64-frame blocks (audio thread)
    float fin_[2][64] = {}, fout_[2][64] = {};
    int fpos_ = 0;
    HostClock clock_;            // audio thread

    // mother state (control thread)
    std::unique_ptr<OledScreen> oled_[5];   // AUX, MENU, PATCH, ALERT, SCREENSAVER as AppData::Screen
    int current_ = 2;                       // PATCH
    uint8_t shown_[128 * 64] = {};
    uint32_t shownCount_ = 1;
    int led_ = 0, ledFlash_ = 0, vu_[5] = {};
    bool patchSub_ = false, auxSub_ = false, goHome_ = false;
    int knobs_[6] = {512, 512, 512, 512, 1023, 0};
    std::vector<MidiOut> midiOut_;
    std::string printLine_;
    std::chrono::steady_clock::time_point logWindow_{};
    long logLines_ = 0, logSkipped_ = 0;
    std::atomic<long> errors_{0};
    mutable std::mutex errMutex_;
    std::string lastError_;
    double lastRender_ = -1;
};

} // namespace orgrt

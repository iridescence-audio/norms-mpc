// nornsrt: runs the original norns Lua code (lua/core, lua/lib, unchanged) against a per-instance native `_norns`
// layer whose audio side is cutd (norns 3.x crone softcut host). One Runtime per plugin instance.
//
// Threads:
//   control thread  boot(), load(), step(), key(), enc(), param writes   (all Lua runs here)
//   audio thread    process()                                          (never Lua, never allocates)
//   disk worker     owned by cutd; results are handed to the control thread
//
// Time: step(now) takes the control thread's clock in seconds (wall time in a plugin, audio time in the offline CLI,
// so offline renders are deterministic).
#pragma once
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <memory>
#ifdef NORNSRT_SC
#include "sc_engines.h"
#include "sch.h"
#endif
#include <string>
#include <vector>

#include "cutd.h"
#include "coyote.h"
#include "screen.h"
#include "spsc_ring.h"

struct lua_State;

namespace nornsrt {

struct Options {
    std::string home;               // norns home: <home>/norns/lua (the norns tree), <home>/dust/{code,data,audio}
    std::string version = "260819"; // norns.version.update reported to scripts (norns 3.0.2)
    uint32_t sampleRate = 44100;
    size_t bufFrames = 1u << 22;    // per softcut buffer, power of two
    size_t luaMemLimit = 96u << 20; // bytes
    long instructionBudget = 200;   // millions of Lua instructions per event before it is aborted
    FILE *trace = nullptr;          // JSONL trace of every _norns primitive call (same format as poc/lua-boot)
    FILE *log = stderr;             // print() and errors
    long long randomSeed = -1;      // >= 0: every math.randomseed() call uses this seed (deterministic test runs)
};

class Runtime {
  public:
    explicit Runtime(const Options &o);
    ~Runtime();
    Runtime(const Runtime &) = delete;
    Runtime &operator=(const Runtime &) = delete;

    // control thread
    bool boot();                                  // false: the norns core did not boot (see lastError())
    bool load(const std::string &scriptPath);     // norns.script.load; init() runs on a following step()
    void step(double now);                        // timers, clocks, polls, audio events
    void key(int n, int z);
    void enc(int n, int delta);
    // project state: the script's saved parameters as pset text (the format of params:write), and applying such
    // text through norns' own params:read (via a temporary file in the script's data folder). Control thread only.
    std::string paramsState();
    bool applyParamsState(const std::string &psetText);
    // softcut voice state for the project: the last value of every voice setting the script made (the "ledger",
    // cleared by softcut.reset) and each voice's position, as text. softcutState() may be called from any thread
    // while the runtime is kept alive; restoreSoftcut() on the control thread replays it (recording forced off).
    std::string softcutState();
    void restoreSoftcut(const std::string &text);
    // MIDI devices (norns' midi.devices): the frontend plugs them in and feeds their input; what scripts send is
    // queued for the frontend (takeMidiOut). Up to 8 devices; ids are 1-based.
    int addMidi(const std::string &name);         // returns the id, or 0 when full
    void midiIn(int id, const uint8_t *bytes, size_t n);
    struct MidiOut { int id; std::vector<uint8_t> bytes; };
    size_t takeMidiOut(std::vector<MidiOut> &out);   // control thread; appends
    // virtual grid (16x8, varibright): hot-plugged like a USB grid (_norns.monome.add); the frontend shows its LEDs
    void addGrid();                               // idempotent
    bool hasGrid() const { return grid_.added; }
    bool gridUsed() const { return gridUsed_; }   // the loaded script called grid.connect()
    void gridKey(int x, int y, int z);            // 1-based, physical 16x8 coordinates
    uint32_t gridFrame(uint8_t out[128]) const;   // physical row-major levels 0-15; returns the refresh count
    const std::string &lastError() const { return lastError_; }
    long errorCount() const { return errors_; }
    long onsetCount() const { return onsetCount_; }
    long unimplementedCount() const { return unimplemented_; }
    double now() const { return now_; }

    // audio thread (block <= 2048 frames; in and out may alias)
    void process(const float *inL, const float *inR, float *outL, float *outR, int frames);

    // for tests and frontends
    cutd::Client *softcut() { return cut_; }
    Screen &screen() { return *screen_; }

    // virtual grid state (control thread; the published copy is read by frontends under its mutex)
    struct Grid {
        bool added = false;
        int8_t led[16][16] = {};   // [y][x] in script coordinates (16x16 covers every rotation)
        int rotation = 0, intensity = 15;
        mutable std::mutex pubMutex;
        uint8_t pub[128] = {};
        uint32_t refreshes = 0;
        int cols() const { return rotation & 1 ? 8 : 16; }
        int rows() const { return rotation & 1 ? 16 : 8; }
        void toPhysical(int sx, int sy, int &px, int &py) const;   // script -> physical (0-based)
        void toScript(int px, int py, int &sx, int &sy) const;     // physical -> script
    } grid_;
    bool gridUsed_ = false;
    struct CutEntry { std::string prim, name; int a = 0, b = 0; float v = 0; };
    std::mutex ledgerMutex_;
    std::map<std::string, CutEntry> ledger_;
    void note(const char *prim, const std::string &name, int a, int b, float v) {
        std::lock_guard<std::mutex> g(ledgerMutex_);
        ledger_[std::string(prim) + "|" + name + "|" + std::to_string(a) + "|" + std::to_string(b)] = CutEntry{prim, name, a, b, v};
    }
    void clearLedger() { std::lock_guard<std::mutex> g(ledgerMutex_); ledger_.clear(); }
    struct MidiDev { int id = 0; std::string name; bool clockIn = true; } midiDevs_[8];
    int midiCount_ = 0;
    std::vector<MidiOut> midiOut_;

    // ---- implementation details used by the C primitives (public for the static callbacks) ----
    struct Metro { bool running = false; double period = 1.0, next = 0; int stage = 0, count = -1; };
    struct ClockWait { bool sync = false; double at = 0; double beat = 0, syncBeat = 1, syncOffset = 0; };
    struct Poll { int idx; std::string name; bool running = false; double period = 0.1, next = 0; };
    void trace(const char *fn, int nargs, int base);
    void traceName(const char *fn) { trace(fn, 0, 1); }
    void markUnimplemented(const char *name);
    double beats() const { return beat0_ + (now_ - beatTime0_) * tempo_ / 60.0; }
    void setTempo(double bpm) { beat0_ = beats(); beatTime0_ = now_; tempo_ = bpm > 1 ? bpm : 1; }
    std::string execute(const std::string &cmd, bool *ok = nullptr);   // sandboxed shell emulator
    bool inJail(const std::string &path) const;
    // norns' own home is /home/we: scripts that write it out in full get this runtime's home instead
    std::string mapPath(const std::string &path) const;
    void post(std::function<void()> f);           // from any thread: run on the control thread at the next step

    Options opt_;
    lua_State *L_ = nullptr;
    Screen *screen_ = nullptr;
    cutd::Client *cut_ = nullptr;
    double now_ = 0, tempo_ = 120, beat0_ = 0, beatTime0_ = 0;
    int clockSource_ = 0;   // matron clock_source_t: 0 internal, 1 midi, 2 link (here: the host), 3 crow
    double internalTempo_ = 120, linkTempo_ = 120, linkQuantum_ = 4, hostAlign_ = 0;
    bool linkStartStop_ = false, hostEngaged_ = false;
    uint32_t hostStarts_ = 0, hostStops_ = 0;
    void hostClockTick();
    void rescheduleSync(bool toZero);   // clock_scheduler_reschedule_sync_events / _reset_sync_events
    void clockEvent(const char *which); // _norns.clock.start / .stop (matron EVENT_CLOCK_START / _STOP)
    std::vector<Metro> metros_;
    std::vector<std::pair<long, ClockWait>> clocks_;
    std::vector<Poll> polls_;
    std::string lastError_;
    long errors_ = 0, unimplemented_ = 0, onsetCount_ = 0;
    size_t luaBytes_ = 0;
    long budgetLeft_ = 0;
    std::vector<std::string> unimplementedNames_;
    // events handed over from other threads
    std::mutex postMutex_;
    std::deque<std::function<void()>> posted_;
    // engine (native, or scsynth for the SuperCollider ones). engineName_ is the control thread's; the audio thread
    // only reads engineId_ (0 None, 1 TestSine, 2 SimpleDelay, 3 a SuperCollider engine)
    std::string engineName_ = "None";
    std::atomic<int> engineId_{0};
#ifdef NORNSRT_SC
    // embedded scsynth (src/scsynth): created by load_engine on the control thread, run by the audio thread in
    // 32-frame blocks through a FIFO (latency 32 frames), retired with the same handshake as the plugin's runtime
    std::atomic<World *> scWorld_{nullptr};
    std::atomic<int> scInUse_{0};
    float scIn_[2][32] = {}, scOut_[2][32] = {};
    int scPos_ = 0;
    std::atomic<int> scGen_{0};   // bumped per World, so replies from an old one are dropped
    std::unique_ptr<sce::Engine> scEngine_;   // the engine's sclang side (sc_engines.cpp), control thread
    void scStart(const sce::Desc &d);
    void scStop();
    void scSend(const std::vector<uint8_t> &packet);
    void scTrace(const std::vector<uint8_t> &packet);
#endif
    std::atomic<float> sineHz_{220.f}, sineAmp_{0.f};
    double sinePhase_ = 0;
    // SimpleDelay (oooooo): Coyote onset detector on Mix(SoundIn [0, 1]); onsets go to Lua as osc.event("onset")
    std::atomic<float> onsetThresholdDb_{-60.f};
    Coyote coyote_;
    float coyoteIn_[Coyote::kBlock];
    int coyoteFill_ = 0;
    bool coyoteReady_ = false;
    float onsetTrigPrev_ = 0;
    long audioFrames_ = 0;
    SpscRing<double, 256> onsets_;
    float sineAmpNow_ = 0, sineHzNow_ = 220;
    // mixer subset (crone MixerClient levels the scripts set through audio.lua); applied per block
    std::atomic<float> levelAdc_{1}, levelDac_{1}, levelExt_{1}, levelCutMaster_{1}, levelMonitor_{0};
    std::atomic<float> levelAdcCut_{1}, levelExtCut_{0}, levelTapeCut_{0};
    // crone's effects (MixerClient::processFx): Zita reverb on the aux bus, stereo compressor on the insert bus.
    // Levels, switches and parameters come from the control thread; the audio thread applies them per block.
    std::atomic<float> levelMonitorRev_{0}, levelExtRev_{0}, levelCutRev_{0}, levelRevDac_{0}, compMix_{0};
    std::atomic<float> levelTape_{0}, levelTapeRev_{0};   // crone tape playback level and its reverb send
    std::atomic<bool> reverbAllowed_{true};   // the host's switch: off skips the reverb whatever the script asks
    double screenRefreshNext_ = 0;   // matron's EVENT_SCREEN_REFRESH: the global refresh() at 60 Hz
    bool tapePollOn_ = false;                 // crone's tape poll (status every 50 ms, file-close edges)
    double tapeNext_ = 0;
    bool tapePrevRec_ = false, tapePrevPlay_ = false;
    void tapeTick();
    std::atomic<bool> revOn_{false}, compOn_{false};
    std::atomic<float> revParam_[5], compParam_[6];   // crone ReverbParam / CompressorParam order
    std::atomic<uint32_t> fxParamSeq_{1};
    uint32_t fxParamApplied_ = 0;
    struct Fx;
    Fx *fx_ = nullptr;
    // poll sources measured on the audio thread
    std::atomic<float> ampIn_[2] = {}, ampOut_[2] = {};
    float peakIn_[2] = {}, peakOut_[2] = {}, peakEng_[2] = {}, peakMon_[2] = {}, peakCut_[2] = {};
    // norns' MIX meters (crone's vu poll): audio thread publishes peaks, control thread calls _norns.vu every 50 ms
    std::atomic<float> vuPeak_[10] = {};   // in L/R, out L/R, eng L/R, mon L/R, cut L/R
    bool vuOn_ = false;
    double vuNext_ = 0;
    void vuTick();
    // MPC (host) clock as norns' "link" clock source: tempo, and the song position as a beat line that the host
    // side keeps continuous across loop wraps and relocations (beat), next to the raw position (ppq); starts/stops
    // count the transport's edges. Free-running time (metros, clock.sleep) never depends on it.
    struct HostClock { bool valid = false, playing = false; double bpm = 120, beat = 0, ppq = 0, barLen = 0; uint32_t starts = 0, stops = 0; };
    HostClock host_;
    void setHostClock(const HostClock &h) { host_ = h; }   // control thread, before step()
    // the plugin's Clock setting: 0 free (leave norns' clock source alone; undo our own choice), 1 follow the host's
    // tempo and bar position, 2 also its play/stop. Sets norns' own parameters, so the norns menu shows it.
    void applyClockFollow(int mode);
    void setReverbAllowed(bool on) { reverbAllowed_.store(on); }   // host thread; applied from the next block
    // scratch (no allocation in process)
    float cutInL_[2048], cutInR_[2048], cutOutL_[2048], cutOutR_[2048], extL_[2048], extR_[2048];

  private:
    bool call(int nargs, int nresults);           // pcall with traceback; budget reset
    bool runString(const char *code, const char *name);
    void registerPrimitives();
    void fireTimers();
    void pollAudioEvents();
};

} // namespace nornsrt

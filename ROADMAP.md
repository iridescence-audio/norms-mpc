# Roadmap

Principles: reuse before writing; every milestone ends with tests on the desktop **and** a measurement on the Live II;
nothing is installed on the MPC without the owner's approval (MPC-PLATFORM-HANDBOOK.md §2: plan first, back up, never
restart `acvs` without asking; benchmark binaries may run from `/tmp` and are deleted after).

## Milestones

| # | Milestone | Content | Done when |
|---|---|---|---|
| M0 | Repository | move to a space-free path, `git init`; vendor by manifest (softcut-lib `14241f2` + ssp perf patch, norns `lua/` + crone sources at a pin, Lua 5.3.6, concurrentqueue `593df78`, dr_wav); desktop CMake build; CI script | clean build on Intel macOS; `bench/` and `poc/` reproducible |
| M1 | **Headless softcut MPC effect** — **built and installed 2026-11-18**, awaiting a hands-on test | `src/cutd` (crone per instance, JACK-free, per-block phase events, ramp rate fix, by-ref pan) + `src/plugins/softcut` (Cranes-style dual looper) | done: host_sim PASS; **bit-identical to stock crone** (48 kHz; 44.1 kHz with `CUTD_KEEP_48K_RAMPS`); functional record/loop/reverse test PASS; device bench 5.5 %; installed on the Live II. Open: record and loop on the MPC itself; buffer clear (needs the disk worker, M2) |
| M2 (status 2026-11-18) | **runtime done on desktop and device CLI** | `src/nornsrt` (Lua 5.3.6 with `LUA_COMPAT_5_2`, unchanged norns `lua/`, native `_norns` layer on cutd, per-instance disk worker on dr_wav, sandbox, native TestSine and SimpleDelay/Coyote engines) + `nornsrt-cli` (offline, deterministic) | all 9 softcut-studies, Cranes, Barcode, Reels, Tunnels, oooooo, mlre run with **0 Lua errors and 0 unimplemented primitives**; Cranes records and loops by K2 timing; oooooo arms and records on a native onset; on the Live II (CLI from `/tmp`): boot+load 131–177 ms, Cranes 5.5 % audio + 0.1 % control. Open: MPC plugin frontend (M3), screen, trace comparison with real norns |
| M2 | **softcut-studies running** | `nornsrt`: Lua VM per instance, norns `lua/` unchanged, `_norns` T1 set, scheduler, sandbox shims, polls report; desktop CLI runner; MPC effect loads a script from the dust root | all 9 studies run in the CLI and in the effect; differential traces equal (§ Testing); H2, H3, H5 |
| M3 (status 2026-11-18) | **norns plugin built and installed** | `src/plugins/norns` (`monome - VST - norns` 0.6.0): nornsrt inside an SDK effect; Script/K1–K3/E1–E3/Level/Status; control thread clocked by audio time; bundled home with Cranes, softcut-studies, oooooo | desktop: Cranes records and loops through the plugin's host interface; host_sim PASS; device bench 8.8 % of one core all threads, peak block 12.7 %; installed on the Live II, app restarted 02:10; **02:28 replaced by 0.1.1** (and softcut by 0.1.2) after a crash fix: uninitialised softcut write index on a reused heap, now calloc'd, with a dirty-heap regression test. **0.2.0 (02:52)**: the screen in a browser (Screen switch, `src/companion`), rasteriser 6× faster. **0.3.0 (06:26)**: virtual grid. **0.4.0 (06:34)**: project state (script params in the MPC project, exact round trip on all targets). **0.5.0 (06:40)**: per-script buffer size (manifest; oooooo/mlre/Reels 2^24), oooooo in the plugin on the device 14.3 % of one core. **0.10.0/0.11.0 (12:11)**: buffers in the project (owner-verified across an MPC restart), per-script layouts, HELP. **0.6.0 (06:54)**: MIDI switch (`src/alsamidi`; DIN/USB inputs and MPC itself as norns midi devices). Open: hands-on test on the MPC (keyboard, MIDI track → norns) |
| M3 | **Cranes** | K1–K3/E1–E3 bridge, generic skin, pinned parameters, project state; framebuffer + browser companion v0 (norns-remote page) | Cranes records, loops, overdubs, changes loop points and speeds on the Live II; project reload restores parameters; H4, H6, H10 |
| M4 | Reels, Tunnels, Barcode, oooooo | engine registry + native TestSine, native SimpleDelay (Coyote onset port), shell/file shims, installer with recursive submodules | each runs on the device; differential traces equal |
| M5 | Controllers | instrument variant (pads, MIDI), MIDI into the effect via ALSA port (if H4), MIDI out, browser grid/arc, pads-as-grid | mlre playable from the browser grid and the pads |
| M5 (status 2026-11-18) | **browser grid done** | runtime virtual 16×8 varibright grid (`Runtime::addGrid`, `grid_*`/`monome_*` primitives with matron's semantics), hot-plugged when Screen is switched on; companion page grid (multi-touch) | mlre/Cranes/oooooo/Cheat Codes 2 drive it, 0 errors; plugin 0.3.0 installed 06:26. Open: arc, pads-as-grid, MIDI, rotation check against a real grid |
| M6 | Catalogue | harness in CI over the catalogue; native PolyPerc/PolySub; Cheat Codes 2 core | catalogue runtime pass rate tracked per release |
| G | Native graphics (independent, timeboxed) | G1–G4 below | decision recorded; off by default |
| S | SuperCollider (long-term) | S1–S3 below | decision recorded |

## Testing pipeline (Intel Mac)

| Stage | Tool | Status |
|---|---|---|
| 1. Desktop softcut engine | `bench/`, `poc/crone-host` → `cutd` tests | PoCs work |
| 2. Lua runtime harness | `poc/lua-boot` (stock Lua 5.3.6, original `lua/`) → `nornsrt` CLI | PoC works: 85/111 no-SC catalogue scripts run |
| 3. Reference environment | (a) the same upstream Lua + crone code in our harness (always available); (b) **authentic norns**: a small norns *mod* that wraps every `_norns.*` primitive at `system_post_startup` and writes the same JSONL trace as our harness — runs on a real norns or in Docker (`norns-desktop`, linux/amd64, works on Intel macOS) | (a) done; (b) to write |
| 4. Behavioural + audio comparison | trace diff (same script, seed, scripted key/enc/MIDI timeline, virtual clock); audio: replay a trace's command stream into stock crone vs `cutd` offline, compare samples (bit-exact), and against a real-norns capture at 48 kHz with tolerance | to write |
| 5. MPC SDK simulator | `.sdk-tools/host_sim` | used (Display Probe: PASS) |
| 6. ARM32 cross-build + test | SDK zig (`arm-linux-gnueabihf.2.31`, Cortex-A17); qemu-arm user mode for unit tests (Meta4MPCXXL's practice) | cross-build works (bench, probe) |
| 7. Device | Live II, approved installs via `tools/mpc_remote.py`; benches from `/tmp` | in use (DEVICE-PLAN: every install logged) |
| 8. Regression | catalogue harness + target traces in CI; device benches per release | partly: bundle audit per release (`analysis/bundle-audit-*.tsv`, run under the device's home path), plugin `test/run_tests.sh`; no CI |

What the comparisons cover: init and parameter registration (trace), softcut commands, loop boundaries and rates
(audio replay), phase events (trace timing at block granularity), clock callbacks (virtual time), screen (framebuffer
vs norns `screen_export_png`), controller events, file operations (sandbox log), psets (file content).

Benchmarks to run every milestone (BENCHMARKS.md): audio callback mean/p99/worst; memory; control-event latency
(param write → audible change); clock accuracy (sync vs host ppq); 1–4 instances; script switching; 1 h recording;
buffer save/load; 1 000 × create/destroy; failing scripts (error, infinite loop, memory blow-up).

## Hardware experiments (each needs the owner's go-ahead)

| # | Question | Method | Success |
|---|---|---|---|
| H1 | A17 cost of softcut and of the crone host | run `softcut_bench-arm32` and the crone-host PoC from `/tmp`, `taskset`, block 32…512 | **done**: softcut 6 voices 12.9 %, crone host 18.1 % (2 voices 5.3 %), block size irrelevant (BENCHMARKS §0); next: perf patch, p99 |
| H2 | SDK plugin with Lua + norns `lua/` loads | M2 build on device | loads in < 1 s, no xruns at load |
| H3 | Large buffers | allocate 2×16/32/64 MB per instance, 1 and 2 instances; watch free memory and MPC behaviour | stable; RSS as expected |
| H4 | MIDI into an effect | plugin-owned ALSA sequencer input port selected as a MIDI track's output: notes, CCs, timing vs block | notes arrive with ≤ 1 block jitter |
| H4 (survey 2026-11-18, read-only) | | `/proc/asound/seq/clients`: hardware client 20 "MPC Live II" (ports 2/3 = MIDI Port A/B, DIN), JUCE client 128 (MPC's virtual MIDI in/out ×2), MPC's engine client 129 subscribed to both; `libasound.so.2` already mapped in MPC's process | route 1: the plugin subscribes as an extra reader of 20:2/20:3 (and of USB MIDI clients as they appear), exactly like norns' device list, without changing MPC's connections; route 2 (track output → plugin port) needs MPC to list a port created after start: **MPC subscribes to a new client by itself** (0.6.0 test) |
| H4 (status 2026-11-18) | **implemented, partly verified** | norns plugin 0.6.0 MIDI switch: DIN/USB inputs as norns devices + device "MPC" (MPC's own subscriptions); runtime `addMidi`/`midiIn`/`midi_send` | loopback 7/7 on the device's sequencer; MPC-route echo 3/3 inside the plugin; open: real keyboard, MIDI track output set to "norns" |
| H5 | Threads while idle | control thread timers and host notifications with transport stopped / plugin page closed / bypass | Lua timers keep time; notifications delivered on resume |
| H6 | Screen cost | UpdateDisplay at 1–10 Hz with text readouts; value-driven widgets (sliders, Plotter) at 30 Hz | no audio impact; UI responsive |
| H7 | Parameter concurrency | host writes during process + Lua-side param changes | no feedback loops, no lost writes |
| H8 | monome grid over USB | is `/dev/ttyUSB*`/`ttyACM*` created; can the plugin open it | grid usable or ruled out |
| H9 | Files | dust root on `/sdcard`; external drives `noexec` (irrelevant for Lua); project folder location for buffer persistence | paths settled |
| H10 | Companion server — **done 2026-11-18** | plugin HTTP + SSE on the LAN, inside the plugin on the Live II, streaming | reachable over Wi-Fi (no packet filter); +0.27 % of one core for the whole process, audio thread unchanged |
| H11 (status 2026-11-18, norns 0.17.0 journal) | **what the MPC reports** | tempo and position flags always valid; the cycle (loop) flag always set; while stopped the raw position reads 0.000; a 4-bar sequence wraps 16 → 0 and the plugin's beat line carried on (16.68, 1 jump absorbed); 3 start/stop pairs seen; blocks of 128 at ~44.08 kHz. awake followed play/stop on the device (owner). **Tempo changes make the MPC's ppq jump** (7 jumps over one 95 → 82 BPM move; 0.56 beats in one case): 0.17.0 absorbed them smoothly and drifted off the bar grid (0.14 beats after several changes); **0.17.1** rounds every jump's offset to whole bars (bar = time signature from the host), so loops of whole bars stay seamless and norns stays on the MPC's grid; owner: tempo changes and other time signatures work. Open: song mode |
| H11 | Transport edge cases | ppq at loop points, locate, tempo change; block sizes | clock follows within a block |

## Native graphics experiments (independent; do not block M1–M3)

| # | Step | Notes |
|---|---|---|
| G1 | **Read-only display probe** on the Live II — **done 2026-11-18** (standalone CLI from `/tmp`) | 800×1280 portrait, XR24; idle overlay planes 38 and 40 with AR24; no zpos/alpha properties; ILI2117 touch 0…2048, 10 slots (RESEARCH §13.2) |
| G2 — **done 2026-11-18** (`poc/overlay-test`, standalone from `/tmp`, owner watching) | animated 384×768 ARGB rectangle on plane 38 / crtc 37 via a duplicate of MPC's DRM master descriptor (`pidfd_getfd`): **visible above MPC's UI**, MPC's touch and controls kept working, removed cleanly (3 runs); redraw ≤ 4.1 ms; orientation: buffer (0,0) = top right as held, buffer +y = leftwards → view (u,v) ↦ buffer (v, 767−u) |
| G2 (original plan) | Animated rectangle on a spare overlay plane, only on our page | adapt Pseudo-X-Y-pad `common/xyz_pad.c` (MIT + credit); test page changes, dialogs, removal, two instances, project load, CPU, audio stability; `off` flag; fail safe when no plane |
| G3 — **first version 2026-11-18** (norns plugin 0.7.0) | `src/overlay`: plane 38 (else 40) through a duplicate of MPC's DRM descriptor found in `/proc/self/fd`; 6x, rotation from G2, redraw on screen_update only, control thread; frames checked by the owner on the device from `/tmp` before install. Open: hide when the plugin page is not shown (Pseudo-X-Y-pad markers), cost per frame |
| G3 (original plan) | norns framebuffer on the plane | integer scaling; update only on `screen_update`; draw off the audio thread; hide when the page is hidden |
| G4 — **done 2026-11-18** (norns plugin 0.8.0/0.9.0) | `src/overlay` Surface: SURFACE page (skin_post.py: no controls, ignoreMousePresses, marker background `ff0b1622`), page detection by sampling 3 scanout pixels at 5 Hz (read-only GETFB2/MAP_DUMB), `/dev/input/event0` read without grab (MPC does not grab it; calibration: u = (2048 − y)·1280/2048, v = x·800/2048), per-finger tracking; layout: screen 3x, K1-K3, SCRIPTS list, 16x8 grid of 80x52 cells; owner plays it as an instrument |
| G4 (original plan) | Touch grid | raw multitouch (read, never grab), 16×8, LED levels from the script, empty skin region |

Known from the source: Pseudo-X-Y-pad and VADER ran this on a **Force** (portrait panel, plane 38, ILI2117 touch,
MPC OS 3.9.1); none of it is known for the Live II. VADER 0.5.0–0.5.3 found UI lag from per-frame `SETPLANE` and from
full-picture marker searches, then moved its main display to the browser (0.6.0).

## Loopback (internal resampling to audio tracks)

| # | Step |
|---|---|
| L1 — **installed 2026-11-18 20:41 (Loopback Probe 0.1.0)** | in-process observation of the MPC app's `snd_pcm_readi`/`snd_pcm_writei` (its GOT slots pointed at wrappers; `src/loopback/alsa_hook`), log only. Hook mechanism verified on the Live II from /tmp with a stand-in program and a fake libasound (install, calls counted, uninstall restores, plugin code pinned) |
| L2 — **installed 2026-11-18 20:48 (Loopback Probe 0.2.0)** | Source for Input 1,2: physical / Main 1/2 / Out 3/4 / Out 5/6 (the output pair's newest period into the next read, one period later); feedback guard (full-scale loop for 17 periods → physical); per-channel levels in the log. Tested on the Live II from /tmp with the stand-in program: loop bit-exact (5120 samples), physical untouched, guard trips. Open: confirm the channel map and the full-scale channel on the device; measure where recordings land (MPC's latency compensation) |
| L2.1 — **installed 2026-11-18 21:07 (0.2.1)** | owner's first recording through Out 3/4 worked but sounded choppy: two instances (one left on physical) re-applied their Source every 100 ms and Input 1,2 flipped about 10×/s. Now the hook is reference-counted, Source applies on change only (latest change wins, an instance resets only what it set), one instance logs, and the stream formats are read within 100 ms of the streams appearing (the loop waited for the 2 s log tick). On-device test `test/two_instances` (stand-in host, the real plugin loaded twice): 500/500 reads looped, release order correct |
| L2.2 — **verified on the device 2026-11-18** | owner recorded a track routed to Out 3,4 into an audio track on Input 1,2 with Source = Out 3/4: "sounds good". Journal after the restart: one instance, Source set once, 22 log windows (44 s) steady on Out 3/4, no read errors or short reads, guard never tripped. Open: where the recording lands against the beat (MPC's input latency compensation vs the 1-period loop), a final plugin name and page, Input 1 / Input 2 as mono sources |
| L3 — **installed 2026-11-18 21:20 (Loopback 1.0.0; probe removed)** | the finished plugin `src/plugins/loopback` ("monome - VST - Loopback", replaces the probe): Source, Status, Level; logs on changes and once a minute; refuses to hook when another copy has (e.g. the probe still loaded). **Timing measured** (owner's click take, 120 BPM, woodblock on every beat, Out 3/4 → audio track): every hit +131 samples (8 of them the sample's attack) = one period late; MPC applies no input-latency compensation in standalone and uses the input read after writing period n for period n+1, so one period (2.9 ms) is the floor. The planned Delay setting could only add lateness and was dropped. Stand-in tests on the Live II pass |

## Parked

- **Launchpad grid (on hold, 2026-11-18):** two Launchpad Mini MK2s on the MPC's USB-A ports as one 16×8 grid. Pad
  presses already reach the plugin (it subscribes to every hardware MIDI input); to build: pad → grid.key mapping
  with stable left/right order, grid LEDs → Launchpad colours (4 red/green levels), optional round buttons as K1–K3.
  Waiting until the owner has the hardware. A real monome grid over USB is also possible (FTDI built into the MPC
  kernel; cdc-acm loads on plug-in).

## Features and SuperCollider

| # | Step |
|---|---|
| BUNDLE — **0.18.1–0.19.2 (2026-11-18)** | script checklist page for the owner (descriptions, remove ticks; 30 removed); clean home path (`/tmp/nornshome` from 0.19.2: the 0.18.1 name had a `-` and broke 9 nb scripts on the MPC), io.popen, cjson, `/home/we` mapping, whole projects with libraries (`bundle-full.txt`), softcut load clamp (a crash), output clip. Audit under the device's exact path: 144 of 146 clean; circles and pitfalls are script bugs. nc01-drone (124 MB of audio) left out while developing |
| CLOCK — **installed 2026-11-18 (0.17.0 at 19:48, 0.17.1 at 20:12)** | the MPC as norns' "link" clock source, opt-in per project (Clock: free / MPC tempo / MPC + play). Host side: tempo, song position and play state from every audio block; loop wraps and relocations folded into a continuous beat line (sequence-locked snapshot). Runtime: `clock_set_source`, `clock_link_set_quantum/_start_stop_sync/_tempo`, `get_number_of_peers`; bar phase aligned to the link quantum on start; with start/stop sync, play = beat at the MPC position + waiting `clock.sync` released + `clock.transport.start`, stop = `clock.transport.stop` (matron's link behaviour). Metros and `clock.sleep` never follow it. Tested: CLI simulated MPC (`--mpc`, `--clock-follow`), plugin `clock_host`; the device log line `norns: transport …` answers H11 (what the MPC reports) once installed. Open: MIDI clock source (proposal B) |
| TAPE — **installed 2026-11-18 (0.16.0; folder fix in 0.16.1/0.17.0)** | crone's `Tape.h` unchanged (record the output pre master level to WAV; play a WAV into softcut/reverb/mix; loop, pause, status poll, file events) on small shims (`jack_ringbuffer_shim.h`, `tape_sndfile.h` on dr_wav, `spsc_queue_shim.h`); files at the host rate. Plugin: **Reverb** switch (on; off skips the reverb, output then bit-identical to 0.14), and TAPE recordings + script data kept in `<drive>/MPC Documents/norns/{tape,data}` (an update replaces the plugin folder). Checked: CLI on Mac and on the Live II (`--pace 1`), plugin tests. Open: install, try the TAPE menu on the device |
| FX — **done 2026-11-18 (plugin 0.15.0)** | norns' own reverb (Zita, aux bus) and compressor (insert bus) from crone's Faust-generated C++, routed as `MixerClient::processFx`; `rev_*`, `comp_*`, `level_*_rev`, `level_rev_dac`, `comp_mix` implemented. As on norns, reverb starts ON (engine and softcut sends −9 dB), compressor OFF. Cost on the Live II +2.5 % of one core (cranes 6.4 → 8.8 %, mlre 20.4 → 23.0 %). Still silent: norns tape (record/play), `level_tape_rev` |
| S5 — **done 2026-11-18 (plugin 0.14.0)** | MollyThePoly: SynthDefs compiled from the engine's own source with sclang 3.13 (`tools/scsyndef/compile.sh`, kept in `compiled/`), the engine's alloc/commands in `src/nornsrt/sc_engines.cpp` (voices, stealing, /n_end bookkeeping). Matches real scsynth on the same messages (level ratio 0.996, envelope correlation 0.994). Live II: 1 voice ~10.7 %, 10 voices 42 % of one core (with NOVA_SIMD, as upstream builds it). 9 Molly scripts bundled. Next: PolySub, Ack, Passersby |
| S4 — **done 2026-11-18 (plugin 0.13.0)** | prebuilt scsynth (`src/scsynth/out/libsch-arm32/arm64.a`) linked into the plugin's ARM builds by its private SDK copy (`-DNORNSRT_SC`); the native test build stays without. On the Live II from /tmp: awake inside the plugin plays (RMS 0.106 with silent input), audio thread 9.5 %, whole process 14 % of one core. 31 PolyPerc scripts bundled (34/35 ran with 0 errors) |
| S3 — **done 2026-11-18 (CLI)** | PolyPerc engine in nornsrt via embedded scsynth: awake/rebound/orbital/drift play; Live II: awake 9.7 % audio. Next: the plugin build (S4), more engines |
| S1 — **done 2026-11-18** | Mac: PolyPerc 0.75 % of real time (RESEARCH §14.1) |
| S2 — **done 2026-11-18** | Live II from /tmp: PolyPerc ~5 voices 3.5 % of one core, bit-identical to the Mac render |
| S1 (plan) | Desktop: scsynth as a library driven from a host callback (PluginCollider `SCPluginDriver` pattern), `mBufLength` 32, 44.1 kHz; PolyPerc SynthDef precompiled; measure CPU and memory |
| S2 | ARM32: the same with the SDK zig toolchain (static libscsynth, core UGens only); run from `/tmp` on the Live II |
| S3 | Engine bridge: `load_engine`/`send_command` → `/s_new`/`/n_set` for PolyPerc; compare with norns' sound |

## Risks

| Risk | Likelihood | Impact | Mitigation |
|---|---|---|---|
| A17 CPU too low for 6 voices + Lua + display | medium | high | perf patch, crone mixing optimisation, per-block phase, idle voices skipped, measure early (H1) |
| MPC refuses or slows with 128 MB per instance | medium | high | per-script buffer size; one shared runtime per process later |
| No MIDI into the effect | medium | medium | instrument variant for MIDI scripts; ALSA route (H4) |
| Screen only in a browser | high (on-MPC) | medium | skin readouts and widgets; overlay experiment (G) |
| norns 3.x churn (pre-release) | medium | low | pin; Lua API identical to 2.9.4 for softcut/clock; re-vendor by manifest |
| Scripts without licences | certain | legal | bundled only in the owner's personal build; never published (LICENSING.md §3) |
| A plugin bug crashes the MPC app | low | high (unsaved work lost) | clamps on every buffer access in inherited code, output clip, audits with the device's exact paths, installs only after the owner saves |
| Plugin runs as root | certain | security | sandbox, no shell, opt-in network |

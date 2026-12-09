# Research: native norns / softcut compatibility on the MPC Live II

Status: started as the research phase (2026-11-17); since 2026-11-18 most of it has run on the owner's Live II
(see §12 for which questions are answered, ARCHITECTURE.md §0 for what was built). Every claim is marked with how it
is known:

- **[src]** read in the pinned source (file and line given where useful)
- **[bench]** measured here (see BENCHMARKS.md)
- **[device]** measured on an MPC by someone, with the source of the measurement named
- **[doc]** stated in vendor or project documentation, not checked in code
- **[inference]** my reasoning from the above; treat as a hypothesis

Companion documents: ARCHITECTURE.md (the proposed design), COMPATIBILITY.md (the target scripts),
ROADMAP.md (milestones and hardware experiments), BENCHMARKS.md, LICENSING.md, MPC-PLATFORM-HANDBOOK.md (what earlier
MPC work on this device found).

---

## 1. Sources and pinned revisions

All repositories are shallow clones in `upstream/` (not to be shipped; see LICENSING.md).

| Repository | Revision | Date | Licence | Role here |
|---|---|---|---|---|
| monome/softcut-lib | `14241f2a94a7` | 2024-12-31 | GPL-3.0 | the DSP to reuse |
| monome/norns | `227aa0442181` | 2026-10-26 | GPL-3.0 | Lua core + libs to reuse; crone/matron as reference |
| norns submodule `crone/softcut` | `ce870c55fae1` | (softcut-lib `jack_client_fixes`) | GPL-3.0 | what norns actually runs |
| monome/softcut-studies | `e1a9a388adc0` | 2024-12-19 | **no licence file** | milestone-1 test scripts |
| monome/norns-community | `66fdba21b52e` | 2026-11-15 | **no licence file** | catalog (355 entries) |
| ha1dcre/verdandi | `71679f8114303` | 2026-11-17 | GPL-3.0 | full norns port to macOS + AUv3 |
| shakfu/ssp | `c5c7899d1875` | 2026-11-04 | AGPL-3.0 (sfct module GPL-3.0) | softcut on a Cortex-A17 module |
| inmusic-software/mpc-plugin-builder-sdk | `febd2ca5bd9e` | 2026-11-07 | MIT | the supported MPC route |
| open-mpc/mpc-vst-plugins | `a880eab321c8` | 2026-11-17 | MIT | community wrapper + device notes |
| sunskiefer/Meta4MPCXXL | `6277c5efeb39` | 2026-10-23 | GPL-3.0 | integration reference (section 10) |
| Target scripts | see COMPATIBILITY.md §1 | | mostly no licence file | compatibility targets |
| shakfu/softcut-py | `6e714ae4bfe2` | 2026-09-29 | GPL-3.0 | softcut host reference (§12a) |
| djhardrich/schwung-norns | `a5e3c80045f8` | 2026-07-21 | GPL-3.0 | norns on Ableton Move (§12a) |
| charlesvestal/schwung | `7175f155ad77` | 2026-11-14 | see repo | Move host framework |
| robbielyman/seamstress, seamstress-v1 | `c984005aa250`, `dc8cea5f8b53` | 2025 | MIT, GPL-3.0 | Lua runtime patterns |
| schollz/norns-desktop, winder/norns-dev | `701f641b9285`, `a13ad4c20381` | 2024, 2021 | none, see repo | reference environments |
| monome/maiden | `2e64f7d59284` | 2026-07-30 | GPL-3.0 | script manager API |
| 0xmch/norns-remote | `b216a9f94489` | 2026-11-14 | MIT | browser screen (reuse) |
| sunskiefer/Pseudo-X-Y-pad, VADER | `4ff888968f74`, `6a7e8951d70d` | 2026-11 | MIT + credit, PolyForm NC | native graphics (§13) |
| jacob-sabella mpc-addin-sample-draw-handler, mpc-addin-remote | `17bc9c3fa47c`, `77480c6f59c5` | 2026-11 | MIT | graphics fallbacks (§13) |
| PluginCollider, scsynth-rs, SuperSonic, SuperColliderAU | `d3abcc006345`, `dda52a29e48b`, `6fe558316d7b`, `f9bbd414a346` | | GPL-3.0, GPL-3.0, AGPL-3.0, GPL | SuperCollider (§14) |
| norns-community catalogue clones | 348 repos, each `.rev.txt` | 2026-11-17 | per repo | `upstream/catalog/`, sparse (Lua/SC/licence/readme) |

**softcut-lib main and the norns pin are the same DSP.** `git diff --stat ce870c55 14241f2` touches only `readme.md`
[src]. Pinning `14241f2` loses nothing.

norns-web.mofongo.io was read through its public pages only (landing, docs, catalog): it is a browser player that
re-implements norns' midi/softcut/screen/clock APIs in JavaScript (softcut as a Web Audio AudioWorklet, screen on a
128×64 canvas with 16 levels, MIDI CC mapped to `enc`/`key`). No source repository, licence or Lua VM is named; the
docs describe JavaScript modules, not Lua [doc]. Useful only as a UI reference for the browser companion (section 9);
nothing to reuse.

---

## 2. softcut-lib: the DSP

### 2.1 Shape and dependencies

`softcut-lib/` is about 1 900 lines of C++ (`include/softcut/*.h`, `src/*.cpp`) [src]. Classes: `Softcut<N>` (array of
voices, thin setters), `Voice` (pre/post SVF, rate/pre/rec `LogRamp`s, phase quantisation), `ReadWriteHead` (two
crossfaded `SubHead`s, loop logic, record-once), `SubHead` (4-point Hermite read, resampled write with soft clipper,
pre/rec fade curves), `Resampler`, `Svf`, `FadeCurves`, `SoftClip`.

**Native dependencies: the C++ standard library only.** No allocation, file I/O, threads or locks in the processing
path [src]. Two small caveats: `ReadWriteHead::cutToPhase` writes to `std::cerr` on a "should never happen" path, and
`Voice::processBlockMono` builds a `std::function` per block (captures only `this`, so no heap allocation in libstdc++
or libc++; it does cost an indirect call per sample).

The JACK/OSC client in `clients/softcut_jack_osc` is not needed.

### 2.2 Sample-rate handling

All positions and times cross the API in **seconds** and are converted with the current rate (`ReadWriteHead::setLoopStartSeconds`
etc.) [src], so the DSP itself runs at any rate. What is in samples, not seconds:

| Item | Where | Consequence at 44.1 kHz |
|---|---|---|
| record offset −8 samples | `Voice::reset` → `setRecOffsetSamples(-8)` | 0.18 ms instead of 0.17 ms; inaudible |
| buffer length (power of two frames) | `SubHead::setBuffer` asserts 2^N | 2^24 frames = 380.4 s instead of 349.5 s |
| `LogRamp` constructed with 48 000 | `Voice::Voice` | corrected by `setSampleRate`, which every host calls first |
| SVF max fc = 0.4·sr | `Svf::setSampleRate` | 17.6 kHz instead of 19.2 kHz; crone clamps fc to 12 kHz anyway (`SoftcutClient.cpp`) |

So a 44.1 kHz Softcut is behaviourally the 48 kHz Softcut with time measured correctly. The real 48 kHz differences
come from the **host and scripts** (section 7).

### 2.3 Behaviour that a faithful port must keep

- **Fade-time quirk**: `Voice::reset` calls `setFadeTime(0.01)` and then `sch.init()`, which sets 0.1 s; the effective
  default is 0.1 s [src; also noted in ssp `sfct-perf.patch`]. Scripts were tuned against it, so keep it.
- **Uninitialised members**: `Svf` and parts of `Voice` rely on zeroed static storage; norns holds the whole
  `SoftcutClient` (including both buffers) as one object. A plain heap `new` can give NaN (ssp
  `external/softcut-lib/README.md`, `softcut-lib-fixes.patch`). Allocate in zeroed memory (our bench does) or apply
  the fix patch.
- **Buffer writes from the disk worker race with the audio thread** in norns (`BufDiskWorker` writes into the live
  buffer) [src]. A port should be at least this permissive; it need not be stricter.
- Rec/play flag transitions, record-once, `voice_sync`, and the fact that `SoftcutClient::mixInput` feeds a voice only
  while its rec flag is set, and `mixOutput` only while its play flag is set [src].

### 2.4 Per-sample costs (optimisation candidates)

From reading `Voice::processBlockMono`, `ReadWriteHead`, `SubHead` [src]:

1. `updateQuantPhase()` runs **every sample**: a double division (`(phase + offset) / (sr * quant)`), `floor`, and an
   atomic store. Only its last value per block is observable by the poll thread in practice.
2. `mixFade` calls `sinf` twice per sample, even at fade 0 or 1.
3. `std::function` indirect call per sample.
4. `setRate` (recomputes fade increment and both resamplers) every sample even when the rate ramp is idle.
5. Both SVFs run even when their mix is 0, and **a stopped voice still runs its filters and phase update**:
   measured 0.16 % of a host core per stopped voice vs 0.43 % playing [bench].

ssp's `sfct-perf.patch` removes 2–4 with **byte-identical output** (checked over 9.6 M samples by its author) and
reports roughly halving per-voice cost on the SSP's Cortex-A17 [device, ssp `docs/dev/sfct.md`; the measurement
conditions are not fully recorded there]. 1 and 5 are further candidates (BENCHMARKS.md §4).

---

## 3. The norns softcut host (crone)

`crone/src/SoftcutClient.{h,cpp}` [src]:

- `NumVoices = 6`, `NumBuffers = 2`, `BufFrames = 16 777 216` (2^24): **2 × 64 MB = 128 MB** of buffer, ~349.5 s each at
  48 kHz. Lua's `softcut.BUFFER_SIZE` is hard-coded as `16777216 / 48000` (`lua/core/softcut.lua:23`).
- Commands arrive through a lock-free queue (`Commands::softcutCommands.handlePending` at the top of `process`) as
  `{id, idx_0, idx_1, value}` packets; values are clamped there (rate ±64, positions to buffer length, filter fc
  10–12 000 Hz, rq 0.0001–20). The clamps are part of observable behaviour.
- Routing per block: input bus per voice = ADC L/R × `inLevel[ch][voice]` + Σ other voices' outputs ×
  `fbLevel[src][dst]` (one-block feedback latency); output = equal-power pan of each playing voice ×
  `outLevel`. Levels are `LogRamp`s with slew times settable per voice.
- `phasePoll`: a thread checks every voice's quantised phase every **1 ms** (`setPeriod(1)`, `CronePoll.h` waits in ms)
  and sends a change as `softcut/phase` to matron. With `phase_quant(0.01)` (Cranes) that is up to 100 events/s/voice.
- `BufDiskWorker` (libsndfile, one static worker thread for all buffers): read/write/clear/copy/render. It **does not
  resample**: frames are copied raw and seconds are converted with the system rate (`BufDiskWorker::secToFrame`) [src].
  It is process-global (static registry), unsuitable as-is for several plugin instances.

`crone/src/MixerClient.cpp` routes ADC → `adc_cut`, engine (SuperCollider) → `ext_cut`, tape playback → `tape_cut`
into softcut, softcut → DAC (× `cut_master`) and → reverb aux; it also hosts the Zita reverb and a compressor (Faust
DSP) and the tape recorder/player. Scripts call these through `audio.*` (`audio.level_adc_cut`, `audio.level_eng_cut`,
`audio.level_tape_cut`, `audio.comp_mix`, `audio.rev_*`).

matron ↔ crone is OSC over liblo (`crone/src/OscInterface.cpp`, 95 methods) [src]. A single-process port does not need
OSC: the Lua side can call the host directly.

---

## 4. matron and the Lua side

### 4.1 What scripts actually call

Scripts never call crone. They call Lua modules in `norns/lua/core` and `lua/lib` (33 500 lines including tests),
which call **`_norns.*` primitives** registered in C by `matron/src/weaver.cc` (178 of them) [src]. Example:
`softcut.rate(v, r)` is `_norns.cut_param("rate", v, r)` (`lua/core/softcut.lua:67`). The softcut module is a thin
shim over 9 primitives (`cut_param`, `cut_param_ii`, `cut_param_iif`, `level_cut`, `pan_cut`, `level_input_cut`,
`level_cut_cut`, `cut_enable`, the `cut_buffer_*` family, polls) plus three callbacks (`_norns.softcut_phase`,
`softcut_render`, `softcut_position`). The deprecated `softcut.filter_*` names are aliases for `pre_filter_*`
(`softcut.lua:179-186`), and Reels uses them.

Primitive groups (`_norns.` prefix omitted), from `weaver.cc` registrations:

| Group | Count | Examples | Needed for softcut scripts |
|---|---|---|---|
| softcut | 21 | `cut_param`, `cut_buffer_read_mono`, `cut_query_position` | yes |
| mixer / audio routing | 30 | `level_adc_cut`, `level_eng_cut`, `rev_param`, `comp_mix` | partly |
| tape | 11 | `tape_record_open` | rarely |
| clock / metro / time | 22 | `clock_schedule_sync`, `metro_start`, `get_time` | yes |
| screen | 45 | `screen_move`, `screen_text`, `screen_update` | for display |
| devices | 17 | `grid_set_led`, `arc_set_led`, `midi_send`, `crow_send`, `serial_send` | per script |
| engine / polls | 10 | `load_engine`, `send_command`, `start_poll` | SC scripts |
| system | 22 | `execute`, `system_cmd`, `platform`, `audio_connect`, `sound_file_inspect` | `sound_file_inspect` (via `audio.file_info`) |

### 4.2 Why matron itself cannot be reused in-process

- **Process-global state**: `static lua_State *lvm` (`weaver.cc:70`), a global `globalL` in `lua_eval.cc`, 200
  `static` declarations in `weaver.cc` alone, global event queue (`events.cc`), metro and clock arrays [src]. Several
  plugin instances in one MPC process would share one Lua VM. Making it instance-scoped is a rewrite of the parts that
  matter.
- **Linux device stack**: matron's `wscript` requires ALSA, libudev, libevdev, libgpiod, liblo, cairo, Lua 5.3, avahi,
  libsndfile, JACK, libmonome, nng [src]. Verdandi's inventory counts 64 libudev calls in `device_monitor.cc` alone
  (`verdandi/macos/docs/01-linux-inventar-matron-crone.md`).
- **Process model**: matron is a main loop that owns stdin/REPL sockets, threads per metro, and expects crone and
  SuperCollider as separate processes.

What *is* reusable from matron as reference or verbatim (GPL): the clock scheduler arithmetic
(`clocks/clock_scheduler.cc`, e.g. `clock_scheduler_next_clock_beat`, a pure function), metro semantics, the event
dispatch order, and `screen.cc`'s mapping of `screen_*` primitives to cairo calls.

### 4.3 Lua 5.3 embedding

- norns uses **Lua 5.3** (`conf.check_cfg(package='lua53')`). Lua is MIT, about 30 000 lines of portable C, and builds
  for armhf with the SDK's zig without dependencies [inference; standard property of Lua].
- LuaJIT is not an option: it implements 5.1 semantics; norns scripts rely on 5.3 integer/float distinction, `//`,
  bitwise operators and `utf8` [inference from the norns libs; not yet counted across the catalog].
- Isolation per plugin instance: one `lua_State` per instance created with `lua_newstate` and a custom allocator
  (per-instance memory cap and accounting), `lua_sethook(L, f, LUA_MASKCOUNT, n)` as a watchdog for runaway loops,
  and a curated global environment (no `os.execute`, `io.popen`, `package.loadlib`, `require` of C modules; `io.open`
  limited to a virtual dust tree). Every `lua_pcall` from the event loop is already how matron calls scripts
  (`w_run_code`/`_norns.*` callbacks).
- norns' own `script.lua` swaps `_G`'s metatable per script and clears callbacks, metros, clocks, polls and softcut
  on unload (`Script.clear`, `lua/core/script.lua`) [src]; reusing it keeps script switching faithful.
- lua-cjson: norns bundles it (`third-party/lua-cjson`, MIT); 15 catalog scripts ship a Linux `cjson.so`
  (Verdandi scan). Provide `cjson` as a built-in module.

---

## 5. Existing ports and what they teach

### 5.1 Verdandi (norns on macOS + AUv3)

A complete port of the norns **stack**: jackd, SuperCollider + sc3-plugins, matron, crone, maiden, all bundled
(`verdandi/readme-macos.md`) [doc]. The AUv3 sends DAW audio/MIDI over UDP to a bridge JACK client that resamples
between clocks [doc]. That model needs separate processes, JACK and hundreds of MB; it is the opposite of what the
MPC allows (one plugin `.so` inside the MPC process, no sandbox, root). Its value for us:

- **Catalog scan** (`macos/docs/02-katalog-scan.md`, `catalog-scan.json`, 351 repos, 2026-10-19): 140 scripts use no
  SuperCollider engine, 49 a built-in engine (PolyPerc, PolySub…), 129 their own engine, 41 another catalog script's
  engine; 100 repos call the shell (63 only POSIX file commands such as mkdir/rm/cp); 82 hard-code `/home/we`.
- It confirms the "keep the original Lua, emulate the platform" route works for unchanged catalog scripts on a
  non-norns OS.

### 5.2 ssp `sfct` (softcut on the Percussa SSP)

The SSP is a Rockchip quad Cortex-A17 module — the same CPU family as the MPC Live II [doc]. `sfct` runs 8 softcut
voices in a JUCE plugin [src, `plugins/sfct`, `docs/dev/sfct.md`]:

- vendored softcut-lib at our pin with three patches: state initialisation fixes, `Voice(bool fixQuirks)` +
  thread-safe head readback, and the byte-identical performance patch;
- threading: the audio thread never allocates or blocks; loads fill staging buffers then swap pointers at block start;
  saves copy 32 768 frames per buffer per block to a worker; clears are sliced across blocks; waveform peaks are
  scanned 4 096 frames per block;
- feedback reads each voice's previous 64-frame chunk (fixed latency whatever the host block);
- MIDI-clock tempo averaged over 4 beats (1 beat gave 176 test failures from jitter);
- measured ~10 % average DSP load for 8 voices after the patch on the A17 [device, ssp's own readout].

This is the closest prior art for the DSP host. Its patches are GPL-3.0 and directly reusable (LICENSING.md).

### 5.3 open-mpc / mpc-vst-plugins

The community toolchain before the SDK. Its wrapper's engine contract is **44.1 kHz interleaved int16 stereo in fixed
128-frame blocks** (`wrapper/engine.h:2`) [src]: unsuitable for softcut (16-bit quantisation in a feedback/overdub
loop). Its `docs/NOTES.md` is a large set of device findings; the ones that matter here are listed in section 6.

### 5.4 norns-web

See section 1. A JavaScript re-implementation; no reusable code; confirms the 128×64×16-level canvas model.

---

## 6. The MPC host contract (what constrains the design)

From the SDK `docs/host-contract.md` [doc], the platform handbook [device], and open-mpc `docs/NOTES.md` [device as
noted there]:

| Topic | Fact | Source |
|---|---|---|
| Rate | 44 100 Hz fixed | SDK; handbook |
| Blocks | user choice 32–512 frames; treat as maximum | SDK |
| Processing | in place; float; frame count varies per call | SDK |
| Threads | process on an RT thread; parameter writes from load/presets/automation can arrive on the UI thread *during* process | SDK |
| CPU | 4 × Cortex-A17 @ 1.6 GHz, armhf; 4 AudioWorker threads; ~12 % idle | handbook [device] |
| Memory | ~2 GB; MPC locks memory and checks free memory before loading; nothing >~100 MB tried | SDK; handbook |
| MIDI in | instruments only; effects get none; instrument audio inputs are silenced | SDK |
| MIDI out | VST MIDI out discarded; **workaround: plugin opens its own ALSA sequencer port**, MPC hot-detects it; usable as MIDI input of other tracks after "Enable Track" | open-mpc NOTES 2026-09-23, Force 2026-10-08 [device] |
| MIDI into an effect | **a plugin's own ALSA sequencer input port can be chosen as a MIDI track's output**; tested with CCs moving a knob on the Live II | open-mpc NOTES.md ~line 1454 [device] |
| Channels | MPC hands a plugin every note-on as channel 1 (note-off on its original channel) | open-mpc NOTES [device] |
| Transport | tempo, ppq, bar start, playing/recording/cycling, loop points on every block | SDK; open-mpc [device] |
| Parameters | fixed count read once; floats 0–1; names/value text re-read only on `UpdateDisplay`, which **rebuilds the page** | SDK |
| UpdateDisplay | rebuilds the screen and re-lists programs (closes the PRESET popup); open-mpc throttles to ≤ 1 per 50 ms | open-mpc `wrapper/vst2_wrap.c:685` |
| Host notifications | sent only from `processReplacing`; when MPC stops calling it nothing reaches the screen | open-mpc `docs/PORTING.md` |
| UI | no plugin editor; JSON skins only; Meter/Plotter/HaloDisplay/Indicator/Path widgets bound to parameters; "picture" widgets keyed on a value move without UpdateDisplay | SDK `ui-reference.md`; open-mpc |
| Text | value text > 24 chars works (open-mpc `PARAM_TEXT_MAX`) | open-mpc [device] |
| State | opaque chunk, up to 128 MB accepted | SDK [doc]; open-mpc verified 64 KB offline only |
| Files | plugin runs as root, can read/write anywhere; external drives mounted `noexec` | handbook [device] |
| Network | no sandbox; plugins have run HTTP servers and clients (open-mpc Plugin Manager, Daemon) | open-mpc [device] |
| Q-Links | relative encoders internally (CC 0x10–0x13, ±1 accelerated to ~±4); MPC converts to absolute parameter values | open-mpc NOTES [device] |

Consequences for norns:

- **No 128×64 screen can be drawn on the MPC display** with the supported route. The options are value-driven widgets
  (positions, levels, a scrolling plotter), text readouts refreshed by throttled UpdateDisplay, or a separate view
  (browser). See ARCHITECTURE.md §7; no commitment yet.
- **Encoders**: norns `enc(n, d)` needs deltas; MPC delivers absolute parameter values. Deltas can be derived from
  successive values (with wrap-around handling), which is how open-mpc's `qlink_ticks` works.
- **Instrument vs effect**: a Softcut looper needs track audio (effect) *and* often pads/MIDI. The ALSA input-port
  route may give an effect MIDI; this is the most valuable hardware experiment (ROADMAP H4).

---

## 7. 44.1 kHz native vs strict 48 kHz

### 7.1 What differs, from evidence

| Mechanism | Evidence | Effect of running natively at 44.1 kHz |
|---|---|---|
| Softcut DSP | seconds-based API (§2.2) | identical behaviour, correct timing |
| `softcut.BUFFER_SIZE` | constant `16777216/48000` in `softcut.lua:23` | scripts see 349.5 s; real buffer at 2^24 frames is 380 s; harmless (smaller than reality) |
| Buffer files | `BufDiskWorker` copies raw frames, no resampling [src] | a 48 kHz file plays 8.1 % slow and flat on the MPC; a 44.1 kHz file plays **correctly** (on norns it plays 8.8 % fast) |
| Scripts dividing by 48000 | analyser: Reels `libreels.lua:267-268`, oooooo `oooooo.lua:1003-1005`, mlre `mlre.lua:2339`, Cheat Codes 2 (9 places), softcut-studies (3) | file lengths computed 8.8 % too long; reading `len/48000` seconds at 44.1 kHz reads 8.8 % *more* frames than the file has; oooooo also sets a rate correction `samplerate/48000` |
| Tutorial assets | softcut-studies `01.wav` and `whirl1.aif` are **44.1 kHz** although `1-basics.lua:7` says files must be 48 kHz [src] | on norns they play 8.8 % sharp; at 44.1 kHz they play at true pitch |

So "native 44.1 kHz" is *more correct* for sound but *different from norns* wherever a script assumes the norns rate.

### 7.2 Options

1. **Native 44.1 kHz** (default proposal): Softcut at 44.1 kHz; `audio.file_info` returns true file rates;
   `softcut.BUFFER_SIZE` from the real buffer. Cheapest; the scripts' `/48000` literals give slightly wrong lengths.
2. **Native + compatibility shims**: optionally resample files to the system rate on `buffer_read_*` (in the worker,
   off the RT thread) so that "a file is N seconds long" holds. This deliberately departs from norns' raw-frame
   behaviour, so make it per-script configurable.
3. **Strict 48 kHz**: run the whole Softcut host at 48 kHz with a resampler at the plugin boundary (44.1 → 48 → 44.1).
   Costs: two polyphase resamplers per channel, ~9 % more DSP work inside, added latency (filter delay) and a
   fractional block-size mismatch (128 host frames ↔ 139.3 internal frames) that needs a FIFO. Gains: bit-for-bit
   comparability with norns renders, and scripts' 48 kHz literals become right.

Recommendation: build 1 first, keep the Softcut host rate a runtime parameter so that 3 can be measured (BENCHMARKS
§3 plans the comparison), and decide per script through the compatibility manifest. Test oracle work (comparing
against real norns output) should run the host at 48 kHz offline, which costs nothing.

---

## 8. The competing approaches

| | A. Full norns stack | B. matron reused in-process | C. `_norns` native layer + original Lua (proposed) | D. Re-implemented Lua API |
|---|---|---|---|---|
| What runs | jackd + crone + matron + SC as processes | matron C++ inside the plugin | new instance-scoped C++ implementing `_norns.*`; norns `lua/core` + `lua/lib` unchanged | own Lua modules mimicking `softcut`, `screen`… |
| Evidence | Verdandi does it on macOS | matron has process-global state (§4.2) | norns' Lua talks to C only through `_norns` (§4.1) | norns-web does this in JS |
| Multi-instance | no (one JACK graph, one matron) | no without rewrite | yes (one `lua_State` + host per instance) | yes |
| Fidelity to scripts | highest | high | high: same Lua code, same call order | drifts with every norns release |
| Size / deps | 100s of MB; JACK, SC | ALSA, udev, cairo, liblo, nng… | Lua 5.3, softcut-lib, a sound-file reader, optional rasteriser | small |
| Fits MPC rules | no (separate processes, no supported route) | poorly | yes | yes |
| Work | port + process mgmt | large refactor | moderate: ~100 primitives to implement for softcut-only scripts | large and endless |
| Upstream tracking | merge | merge, painful | re-vendor `lua/` at a new pin, diff `weaver.cc` registrations | manual |

**Recommendation: C.** It reuses everything scripts touch (Lua) and everything that makes the sound (softcut-lib),
and re-implements only the narrow, well-defined C boundary that matron and crone provide, in a form that can have one
instance per plugin. The analyser (section 11) measures exactly that boundary per script.

---

## 9. Display, controls and the browser companion

Investigated, not decided (as requested):

- **On-MPC skin, script-agnostic**: a fixed parameter bank with dynamic names and value text (open-mpc
  `dynamic_name`/`dynamic_display`, used by Meta4MPCXXL), plus value-driven widgets for state that changes fast:
  voice positions as sliders/HaloDisplay, levels as Meter, a Plotter for a scrolling trace. These move with
  `audioMasterAutomate` and need no page rebuild [doc/SDK; picture-widget behaviour from open-mpc].
- **Text screen approximation**: norns screens are mostly text and lines. Text readouts refreshed through throttled
  UpdateDisplay (≤ 10/s) can carry a few lines of a script's text; cost of page rebuilds on the Live II is unmeasured
  (ROADMAP H6).
- **Script-specific generated skins**: possible from the analyser's param list, but parameter identity must stay
  stable per script (ARCHITECTURE §6).
- **Virtual framebuffer**: implement `screen_*` primitives against a 128×64, 4-bit buffer (cairo is what norns uses;
  a small software rasteriser is lighter). Needed in every option, because scripts call `redraw()` and some read
  pixels back (`screen.peek`).
- **Browser companion**: the plugin serves the framebuffer, a virtual grid/arc and keys/encoders over HTTP +
  WebSocket on the LAN, opt-in. Precedents on MPC hardware: open-mpc's Plugin Manager VST (serves a web UI from a
  plugin) [device per open-mpc]; Meta4MPCXXL's receiver (section 10.3) is a minimal plain-socket HTTP server.

---

## 10. Meta4MPCXXL (sunskiefer/Meta4MPCXXL @ `6277c5e`, 2026-10-23)

### 10.0 What it is, and what is verified

A 4ms MetaModule patch player as an instrument and an effect plugin, **targeting the Akai Force**. Its own code is
~2 400 lines in `src/` (`engine.cc` 1 042, `wifi.cc` 342, `pages.cc` 270, `cv_port.cc` 236, `library.cc` 123,
`replaced/async_thread_control.cc` 143), on top of 4ms's vendored firmware (`third_party/metamodule`, upstream
`8c0922d8`) and the open-mpc wrapper (git submodule `third_party/mpc-vst-plugins` → the author's fork at `3845bea`,
not fetched here).

**Nothing in it has run on an MPC or a Force.** README, CHANGELOG 0.1.0–0.1.2 and `TESTING.md` all say "not yet run on
a Force"; the device checklist in `TESTING.md` is empty. Verified: x86 offline tests (`test/test_engine.cc`) and a
qemu-arm run of the armv7 objects for the first 4 patches. **No Live II testing exists.** Treat every runtime claim as
unverified on hardware; where it relies on open-mpc device findings, those are cited separately.

### 10.1 Dynamic parameters and Q-Link mapping

- **Fixed slots, paged meaning**: 8 generic parameters `k1..k8` (`params.json`, `dynamic_name`, `dynamic_display`) +
  `page`, `page_prev/next`, five `tab_N` buttons. `Pages::build` (`src/pages.cc`) builds pages of 8 from (1) the
  patch's knob sets, then (2) every settable parameter of every module in element order, titles like `BRAIDS 1/2`.
  `get_param("kN_name")`/`("kN_display")` answer from the current page; `set_param("kN")` writes through to the
  module parameter (`Pages::set`, snapping switches, knob sets moving all their maps).
- **Change reporting**: `next_changed()` (`engine.cc`) returns `k1..k8`, `page`, `patch` keys through the open-mpc
  `mpc_engine_changed()` hook, so the wrapper sends `audioMasterAutomate` (plus UpdateDisplay for names).
- **Weakness for norns**: host automation and MIDI-learn bind to the *slot* (`k3`), not to the underlying parameter.
  Recording automation on page 2 then switching page applies it to a different parameter. Acceptable for a patch
  browser, not for a looper whose params are performance controls. Our design pins script parameters to stable slots
  and pages only the view (ARCHITECTURE §6).

**Transferable**: the pager itself (bank of N generic slots + dynamic names/values + page/tab navigation), the
naming/trimming rules (16 chars, `trim_to`), the "answer the host's read-back with the request, not the still-loading
state" trick in `set_param("patch")`.

### 10.2 User interface

- Layout in the open-mpc `layout.conf` DSL (steppers, tab list, readouts, knobs) compiled by open-mpc tools, then
  `tools/post_skin.py` bakes fonts into images (MPC draws live text only in its own fonts). Knob colour per Q-Link is
  chosen by encoding it in the knob **radius** (`layout.conf` comment) — a creative workaround of the generator.
- Live text: `status`, `patch_name`, `page_pos`, `wifi_addr` readouts (`PARAM_TEXT_MAX 64`), refreshed by the
  wrapper's 100 ms readout poll and ≤ 20 UpdateDisplay/s throttle (open-mpc `vst2_wrap.c`).
- Patch switching without restarting the plugin: worker loads, audio thread swaps (10.4).
- No parameter-driven graphics beyond knobs; no framebuffer.

**Transferable**: a script-agnostic page (script name stepper, page tabs, 8 knobs with dynamic names, status line) is
exactly the "universal norns interface" skeleton. **Not transferable as code**: it depends on the open-mpc wrapper and
DSL, not the Akai SDK.

### 10.3 Wireless transfer

`src/wifi.{hh,cc}`: one thread per instance; plain POSIX sockets; HTTP/1.1 hand-parsed; binds `INADDR_ANY` on the
first free port 8045–8052; accepts only `POST /action` with a FlatBuffers `UploadPatch` (VCV hub protocol, schema
from 4ms-vcv), ≤ 1 MB; writes `<drive>/Meta4MPCXXL/<sanitised>.yml` via `.part` + `rename`; answers a FlatBuffers
`Result`; callback hands the path to the worker. Off by default.

Observations: no authentication (any LAN host can write `.yml` files while it is on); the thread polls every 100 ms
even when switched off; `sock_`/`port_` are read from the UI thread without synchronisation (benign race in
`address()`); one request at a time with 5 s I/O timeouts. Not verified on hardware.

**For the norns companion**: the shape is right (opt-in, per instance, sanitised names, atomic writes, worker
callback), but we need WebSocket push (screen frames), static file serving, a token or pairing code, and a
read-only default. Reuse the pattern, not the code.

### 10.4 Real-time engine integration

- Rate: hard-coded `SampleRate = 44100.f`; patches run at 44.1 kHz (no resampling).
- Blocks: the open-mpc wrapper hands fixed 128-frame **int16 interleaved** blocks (`wrapper/engine.h`); Meta4MPCXXL
  converts to volts and back per sample. The int16 path is a fidelity loss we must not copy.
- Loading: `run_worker` scans/loads on a worker; `take_ready()` on the audio thread does `try_lock` + pointer swap,
  old patch moved to `trash` for the worker to free. Patch *construction* allocates on the worker only. This is the
  same publish/swap pattern the handbook recommends (§7) and ssp uses.
- Shared module state: `replaced/async_thread_control.cc` replaces 4ms's stub with fixed task slots, a lock, and a
  reference-counted runner thread so multiple instances can load/unload safely and no thread outlives the `.so`.
  The comment documents a real hazard: **MPC may unload the `.so` after the last instance; no thread may outlive it.**
  The known limit "MIDI router is one per process" (TESTING.md) shows the cost of global state in vendored engines.
- Denormals: `DenormalGuard` sets FPSCR FZ around render/MIDI (the SDK framework does this already).
- CPU: `-O3 -ffast-math`, `-mcpu=cortex_a17`, `-ffp-contract=off`; CPU only measured on x86 (2–10 %).
- Failure handling: non-finite outputs zeroed; a failed load leaves a note in `status`.

### 10.5 Clock and transport

`Inst::song_pos` (open-mpc `HAS_SONG_POS`) converts host ppq/bpm/playing per block into **MIDI clock pulse frame
offsets** (24 PPQN), resyncing when the next expected pulse is more than 1.5 ticks from where ppq says it should be
(loop/locate), plus Start/Stop on play-state edges; pulses are fired at their frame within the block.
**Transferable**: the resync rule and per-frame placement map directly onto a "host" clock source for norns'
`clock.sync` (ARCHITECTURE §5), better than deriving beats from wall time.

### 10.6 State

`get_state`/`set_state`: a small versioned text format (`M4XXL 1`), the patch referenced by **relative path and
label** (re-found by `find_entry` when the library changes), and only parameters that differ from the patch file,
capped (2 000 / 5 500 chars) to stay under the wrapper's 8 KB chunk. Restore is applied on the worker to the next load
of that patch, then the page. **Transferable**: identity by name with fallback, store-only-changes, versioned text,
apply-on-load. For norns the chunk also needs param values by id, pset-like data and references to audio files.

### 10.7 Build and deployment

`build.sh` + `tools/build_engine.py`: compiles each vendored unit with the flags recorded from 4ms's own headless build
(`manifest.json`, produced by `tools/vendor_metamodule.py` from `compile_commands.json` and ninja's dep log), via
`python3 -m ziglang c++ -target arm-linux-gnueabihf.2.31 -mcpu=cortex_a17`; files that must avoid the vendored
SDK's libc shadow headers are compiled separately (`PLAIN_SOURCES`) — a real pitfall they hit (opendir found
nothing). `-D_FILE_OFFSET_BITS=64` was needed because 32-bit `readdir`/`stat` failed under qemu (CHANGELOG). Tests:
`test/run_tests.sh` (x86 engine test + the wrapper's `host_test.c`). Installer via open-mpc release tooling, which
stops and restarts MPC.

**Transferable**: vendoring by manifest (exact upstream file set and flags; easy re-vendor and diff); building the
armv7 objects into an x86/qemu test as a smoke test; `-D_FILE_OFFSET_BITS=64` for any file code.

### 10.8 Summary for our project

| Category | Items |
|---|---|
| **Reusable code** (GPL-3.0, compatible with our GPL plugin) | `song_pos` pulse placement (`engine.cc`); `library.cc` scanning (depth/size limits, no symlinks, sorted, find by rel/label); `clean_name`/atomic save in `wifi.cc`; the refcounted background-runner idea in `replaced/async_thread_control.cc` |
| **Patterns to adopt** | worker load + RT `try_lock` swap + trash list; fixed slot bank with dynamic names/values; state = identity by name + changed values, versioned; vendoring by manifest; armv7-objects-under-qemu smoke test; no thread may outlive the `.so` |
| **Time savers** | the page/tab/stepper skin skeleton as a template for a generic norns page; the FlatBuffers-free subset of the HTTP receiver as a starting point for the companion's upload endpoint |
| **MPC-specific discoveries it relies on** (from open-mpc, device-verified there) | ALSA sequencer output port as plugin MIDI out; dynamic names/value text; readout polling and UpdateDisplay throttling; long value text |
| **Needs investigation** | everything at runtime on hardware; whether open-mpc readout/UpdateDisplay behaviour holds under the Akai SDK framework (different wrapper) on the Live II |
| **Unsuitable for norns** | the int16 / fixed-128 open-mpc engine contract; slot-bound automation; process-global MIDI router style of shared state; `-ffast-math` (softcut must stay bit-faithful) |
| **Licensing** | GPL-3.0; code reuse makes our plugin GPL-3.0, which softcut-lib and norns already require |
| **Unverified assumptions** | that it loads, plays, saves, receives over Wi-Fi or meets its CPU budget on any MPC; Force results would still not transfer automatically to the Live II |

---

## 11. The dependency and API analyser

`tools/norns-analyze/norns_analyze.py` (Python 3, standard library only, never executes scanned code):

- a real Lua tokenizer (comments, long strings and escapes handled), so commented-out code is not counted;
- extracts dotted/method calls and assignments, global definitions (`init`, `redraw`, `key`, `enc`…), `require` /
  `include` / `dofile` targets with resolution against the repo and norns' `lua/core` + `lua/lib`;
- softcut: functions and call counts, callbacks, buffer operations, literal voice indices, literal buffer times;
- engines (`engine.name`), engine commands called, SuperCollider classes, UGens and commands from `.sc` files;
- controllers (grid, arc, midi, crow, hid, keyboard, osc), shell calls with their argument expressions, filesystem
  calls, `/home/we` literals, `_path` use, dynamic code (`load`), and literal `48000`s;
- a tier estimate against the planned runtime capabilities (ARCHITECTURE §10).

Run: `python3 -I tools/norns-analyze/norns_analyze.py --norns upstream/norns --md analysis/targets.md --json
analysis/targets.json <script dirs…>`. Output for the targets is in `analysis/`. Limits: static only; it cannot tell
optional from required controllers (Cranes' grid is optional) or evaluate computed arguments; those are checked by
hand in COMPATIBILITY.md.

---

## 12a. Second research round (in progress, 2026-11-17) — supersedes parts of §3, §4.2 and §8

**norns 3.x converged runtime.** PR monome/norns#1893 was merged 2026-05-27; `main` (our pin `227aa04`) *is* the
converged runtime. Lua → `weaver.cc:_set_cut_param` → `oracle.cc:o_set_cut_param` → `crone_set_cut_param`
(`crone/src/crone_param_dispatch.cpp`) → `Commands::softcutCommands` (moodycamel `ConcurrentQueue`, `try_enqueue`) →
`SoftcutClient::process`. Callbacks go back via `o_poll_callback_*` → matron `event_post`. No OSC on the softcut path;
SuperCollider still via OSC. Still blocking embedding as-is: crone is a JACK client (`crone/src/Client.h`), and
`Commands::softcutCommands/mixerCommands`, `BufDiskWorker`, `crone.cpp`'s client pointers and matron's `lvm` are
process-global. Status: v3.0.0–3.0.2 are **pre-releases**; stable is v2.9.4; 3.0.1 fixed a softcut
phase_quant/phase_offset/render regression. Between v2.9.4 and main, the softcut pin is identical, `softcut.lua` and
`clock.lua` are unchanged, `SoftcutClient.cpp` differs only by the moved phase poll (+12 lines).
**Implication: reuse crone's `SoftcutClient`/`Bus.h`/`Commands`/`BufDiskWorker`/`crone_param_dispatch` nearly verbatim,
with a non-JACK `Client` base and the globals made per-instance.** This replaces writing our own softcut host.

**softcut-py** (`6e714ae`, GPL-3.0): `clients/softcut-osc` + `src/shared` (~1 200 lines) is a clean miniaudio host,
but less faithful than crone: mono input with one gain per voice (no `level_input_cut` L/R matrix — Cranes needs it),
level/pan slews accepted and ignored, `enable` mapped to play, no crone clamps (rate > 64 would overflow the
resampler's 64-frame buffer), `std::function` command ring. Its own `docs/dev/norns-api.md` lists these gaps. Reuse:
its softcut-lib patches (`thirdparty/patches/*`, keep `fixQuirks=false` — upstream records polarity-inverted during
raised-cosine rec fades and norns does too), `src/shared/buffer_ops.hpp` (after checking against `BufDiskWorker`),
dr_wav (reads WAV and AIFF). **Not the primary reference.**

**schwung-norns** (`a5e3c80`, GPL-3.0): full norns stack in a Debian chroot on Move, bridged by FIFOs/SHM; not
in-process. Reusable ideas: `patches/screen-fifo.patch` (pack cairo ARGB to 4-bit, 1 024 bytes/frame); 16×8 grid paged
over 8×4 pads in 4 colour-coded quadrants. MPC equivalent: 16 pads × 8 banks = 128 = 16×8 (each bank a 4×4 tile), **input
only** — the SDK gives no pad-LED control.
**Seamstress v1/v2**: Zig, Lua 5.4, process-global state, no softcut; v2 alpha. Patterns only.
**norns-desktop / norns-dev**: Docker stacks (2024 / 2021, pre-converged); official `norns/Dockerfile` is an armv8 CI
build container. Usable as a reference environment on Intel macOS only through Docker/qemu.
**norns-remote** (`b216a9f`, **MIT**): `index.html` (509 lines) draws 128×64×16 from WebSocket binary frames =
zlib(8 192 bytes, one per pixel), JSON params/levels, JSON key/enc input. **Directly reusable as the companion page**
with a small C++ WebSocket endpoint. **maiden** (GPL-3.0, Go/gin): `/api/v1/dust` CRUD + catalog install; its REPL is
unrestricted Lua to matron — keep off; its web UI could sit on a restricted reimplementation of the dust API.
**Verdandi AUv3**: audio/MIDI pipe over UDP to the running app; empty parameter tree, no tempo, no state.

## 12b. PoC 1 result: original norns Lua core on a stub `_norns` (poc/lua-boot)

`poc/lua-boot/harness.lua` boots **unmodified** `upstream/norns/lua` exactly as `weaver.cc` does (config.lua,
`require core/norns`, `_startup`, `_post_startup`, `startup_status.ok`) on stock Lua 5.3.6 (sha256 verified), with
`_norns` a recording stub plus a virtual-time scheduler for metros and `clock_schedule_sleep/sync` (matron's
`next_clock_beat` arithmetic), then loads a script and feeds key/encoder events.

- All 9 softcut-studies, Cranes, Barcode, oooooo and mlre **load, init and run with zero Lua errors** (traces in
  `poc/lua-boot/out/`). Boot touches 59 primitives; script phases 75 (`primitives.json`).
- Failures found are platform contracts the native layer must provide, not norns problems: `~/version.txt`
  (mlre requires ≥ 231114); the periodic `_norns.stat` event (system menu); **poll registration**
  (Reels: `poll.set("amp_in_r")` is nil until the host reports crone's polls); **engine command reports** (Tunnels:
  `engine.amp` nil until TestSine's commands are reported); Cheat Codes 2 failed on `MISSING INCLUDE
  lib/cc_pattern_time` (repo content/submodule issue, to check).
- Shell commands issued by norns' own libraries through `_norns.execute`: `mkdir -p`, `ls -pL
  --group-directories-first <dir>` (`util.scandir` → file params), `find … -name "*.lua"` (script list), `nmcli`
  (Wi-Fi). These need safe native shims; everything else is refused.

**Conclusion: approach C (norns Lua unchanged + per-instance native `_norns`) is confirmed, and its C++ side is
built from converged crone code rather than written fresh.** The catalogue-wide run of the same harness
(`analysis/catalog-runtime.json`): 85 of the 111 no-SuperCollider repos with an entry script run error-free;
COMPATIBILITY.md §3 has the breakdown and the failure causes.

## 12c. PoC 2 result: crone's SoftcutClient without JACK (poc/crone-host)

Unmodified `SoftcutClient.cpp`, `Bus.h`, `Utilities.h`, `CronePoll.h`, `Commands.h` build and run behind four shims
(a JACK-free `Client` base, `oracle.h`, `Commands.cpp` minus the mixer, a registry-only disk worker). Findings:
two instances **share** the static command queue (B consumed A's commands); `panMixEpFrom` copies an 8 KB bus by
value per voice per block; the client's `LogRamp`s keep a 48 kHz rate. On the desktop the 1 ms phase-poll thread
doubled audio-thread cost and the by-reference fix saved 23 %, but **on the Live II both effects are small (~3 % and
~1.5 %)**; there crone's host costs 5.3 % of a core for 2 voices and 18.1 % for 6, about 40 % above bare softcut
(12.9 %) **[device, BENCHMARKS §0]**. Design consequences: ARCHITECTURE §3, §12.

## 12d. Corrections to sections 3, 4.2 and 8

- §3 describes crone's processing correctly, but in norns 3.x the matron ↔ crone link for softcut is **not OSC** any
  more: `oracle.cc` calls `crone_*` functions directly (§12a). OSC remains for SuperCollider.
- §4.2 stands for matron; crone is reusable (§12c).
- §8's recommendation stands and is sharpened in ARCHITECTURE.md §1: approach C with the audio half taken from
  converged crone.

## 12e. MIDI on the Live II: ALSA sequencer survey (2026-11-18, read-only, ROADMAP H4)

`/proc/asound/seq/clients` on MPC OS 3.10.1 with the MPC app running:

| Client | Ports | Connections |
|---|---|---|
| 0 System | Timer, Announce | |
| 20 "MPC Live II" (kernel) | 0 MPC Public, 1 MPC Private, 2 MPC MIDI Port A, 3 MPC MIDI Port B (all RWeX) | A ↔ 129:0/129:3, B ↔ 129:1/129:4 |
| 128 "JUCE" (user, in MPC's process) | Virtual MIDI Output 1/2 (-We-), Virtual MIDI Input 1/2 (R-e-) | to/from 129 |
| 129 "MPC 3" (user, MPC's MIDI engine) | 8 ports mirroring A, B and the two virtual pairs | |

`/dev/snd`: `seq`, `midiC1D0` (rawmidi of the Live II's own MIDI), `controlC0/1`, `pcmC0D0p/c`. `libasound.so.2`
(1.2.x, `/usr/lib`) is already mapped into MPC's process, so a plugin can `dlopen` it without shipping anything.

What it means: MPC itself reads and writes MIDI through sequencer subscriptions, and a sequencer port takes any
number of subscribers. A plugin-owned client can therefore *add* a subscription to the DIN inputs (20:2, 20:3) and to
USB MIDI clients when they appear (Announce port), giving norns its `midi` devices the way norns lists them,
without touching MPC's own connections. Untested at the time of the survey: whether MPC's MIDI track output can target a port that a
plugin creates after the app has started (the effect gets no MIDI from the host).

**Follow-up the same night (norns plugin 0.6.0, `src/alsamidi`):** when the plugin's sequencer client "norns"
appears, **MPC's engine (client 129) subscribes to it by itself in both directions** (129:9 → norns:in,
norns:out → 129:8), so MPC does notice ports created after it started. A test client acting as MPC sent notes
into the plugin; an echo script received them and its reply reached the subscribers (3/3). The plugin's
subscriptions to the DIN inputs 20:2/20:3 coexist with MPC's and vanish when it closes. Still open: a MIDI track
whose output is set to "norns" in MPC's UI, and a real keyboard (needs someone at the MPC).

## 13. Native graphics on the MPC display (investigated 2026-11-17)

Sources: sunskiefer/Pseudo-X-Y-pad `4ff8889` (2026-11-05, MIT with a credit requirement), sunskiefer/VADER `6a7e895`
(2026-11-13, now **PolyForm Noncommercial**), jacob-sabella/mpc-addin-sample-draw-handler `17bc9c3`,
jacob-sabella/mpc-addin-remote `77480c6` (both MIT).

### 13.1 What the source shows (Pseudo-X-Y-pad `common/xyz_pad.c`, 925 lines)

| Claim | Verified in source | Where |
|---|---|---|
| finds MPC's DRM descriptor | yes: scans `/proc/self/fd`, `readlink`, tries `GETRESOURCES` on each | `find_card_fds` (l. 65) |
| enumerates planes, picks a spare ARGB plane | yes: universal-planes client cap, `GETPLANERESOURCES`/`GETPLANE`, ranks by format and zpos, then **sets zpos to max** on the chosen plane | `drm_setup_fd` (l. 225-300) |
| allocates and maps buffers | yes: `CREATE_DUMB`, `ADDFB2`, `MAP_DUMB`, `mmap`; two buffers | `create_buffer` (l. 151) |
| double buffering | two buffers exist; current code (from VADER 0.5.2/0.5.3) draws in ordinary memory and copies changed rows into the plane buffer after `WAIT_VBLANK`, plane set once | `pad_thread` (l. 791-900) |
| detects rotation | yes: four cases from marker positions in MPC's scanout | `find_page`, `ui_to_fb` (l. 426-470) |
| page detection by marker pixels | yes: two 2×2 blocks of unique colours written into the page background by `common/skin_post.py`; scanout read via `GETCRTC` → `GETFB2` → `PRIME_HANDLE_TO_FD` → read-only `mmap`, released at once; full search ≤ 2/s, otherwise 8 pixels | `scanout_open`, `locate` (l. 310-510) |
| hides when navigating away | yes: `SETPLANE` with fb 0 when markers vanish | `pad_thread` |
| raw multitouch | yes: scans `/dev/input/event*` for MT axes, reads events on its own thread, **does not grab** (no `EVIOCGRAB` anywhere) | `touch_open`, `touch_read` (l. 686-785) |
| one owner per process | yes: a mutex-protected global owner; other instances fall back to knobs | `g_owner` (l. 786) |
| thread-safe values | partly: `volatile float` x/y plus `__atomic_or_fetch` on the change bits | `pad_set` (l. 717) |

### 13.2 What is known about hardware

- Shown working on an **Akai Force**, MPC OS **3.9.1**, by the author (README "Status, honestly"; INTEGRATION.md:
  2026-11-04): portrait 800×1280 XR24 scanout, plane 38 with ARGB, touch `/dev/input/event0` "ILI2117", range
  0…2048. Version 0.0.1 failed on the device; the newest XYZ-SOUND 0.1.0 has not been run; its knob readouts did not
  appear in the author's test.
- **MPC Live II, MPC OS 3.10.1 — G1 done 2026-11-18** (read-only standalone probe run from `/tmp`, own DRM descriptor,
  log `poc/device-bench/display-probe-cli.log`) **[device]**:
  - `/dev/dri/card1`: Rockchip DRM; one CRTC (37), one connector (43, DSI type 16, 94×150 mm), **panel 800×1280
    portrait**, `panel orientation = Left Side Up`; scanout fb 800×1280 **XR24**, pitch 3200, linear (modifier 0).
    `/dev/dri/card0`: panfrost (Mali GPU), render-only.
  - Planes: 33 primary (in use by MPC, 17 formats), 35 cursor (idle), **38 overlay (idle; 17 formats incl. AR24,
    NV12)** and **40 overlay (idle; 8 formats incl. AR24)**. Plane properties expose only `type` and `IN_FORMATS`:
    **no zpos, alpha, rotation or blend-mode properties**, so stacking order is fixed by the driver and per-pixel alpha
    of AR24 is the only blending control [inference from the property list].
  - Touch: `/dev/input/event0` "ILI2117 Touchscreen", X/Y and MT X/Y 0…2048, 10 MT slots; `event1` "gpio-keys".
  - The MPC process holds `event0`, `event1` and `card1` (fd 11) open.
  - **MPC does not instantiate plugins while scanning at start-up** (2026-11-18): Display Probe was installed with
    an `autorun` marker that probes in its constructor; after an app restart the plugin folder showed no new log, so
    no instance was created during the scan [device]. So a plugin's constructor (and a Lua VM boot there) costs
    nothing at MPC start-up; it runs when the plugin is inserted on a track or a project loads it.
  - So the Live II matches the Force's published facts (same plane number 38, same touch controller and range,
    portrait panel). What remains unknown: whether `SETPLANE` on 38/40 through MPC's descriptor works on 3.10.1 and
    what it costs MPC's UI (G2 needs someone at the screen to see it; the composed plane does not appear in scanout
    read-back).
- **G2 done 2026-11-18 (owner at the screen):** a standalone tool (`poc/overlay-test`) took a duplicate of MPC's
  `/dev/dri/card1` descriptor (fd 11) with `pidfd_getfd`, created a 384×768 AR24 dumb buffer, and `SETPLANE` on plane
  38 / crtc 37 at (208,256) succeeded. The owner saw the rectangle **above** MPC's UI in the middle of the screen,
  MPC's touch, knobs and buttons kept working around it, and it vanished completely when the plane was switched off
  (three runs, no kernel messages). Orientation as the MPC is held: buffer (0,0) is the top-right corner, buffer x
  runs top→bottom, buffer y runs right→left; so a landscape view pixel (u,v) on a 768×384 area maps to buffer
  (x = v, y = 767 − u). Redrawing the whole 384×768 buffer costs ≤ 4.1 ms on the A17.
- **Touch and scanout facts (2026-11-18):** MPC does **not** grab `/dev/input/event0` (an `EVIOCGRAB` test succeeded
  and was released at once), so a plugin can read every touch next to MPC. Calibration from three touches: as held,
  u = (2048 − raw y)·1280/2048 and v = raw x·800/2048. A read-only scanout capture (`poc/overlay-test/screen_grab`,
  GETFB2 + MAP_DUMB) shows MPC double-buffers XR24 800×1280 framebuffers; a plugin page's content spans rows
  110–737 as held (1280×628), header 0–109, tabs 738–799. The control surface (buttons, pads, encoders) is the
  USB-MIDI device `midiC1D0`, opened directly by MPC (the sequencer's "MPC Private" port refuses subscribers, "MPC
  Public" carried nothing while every button was pressed); `gpio-keys` is only the power key. So physical buttons
  cannot be shared with a plugin short of USB sniffing; pads via a MIDI track routed to norns remain the route.
- VADER's changelog records the costs on the Force: per-frame `SETPLANE` lagged MPC's own UI (fixed by setting the
  plane once and copying rows after vblank, 0.5.2/0.5.3); the whole-scanout marker search lagged page changes when
  run often; MPC Remote screenshots do not show the plane (the display controller composes it). From 0.6.0 VADER's
  live display is a browser page and the overlay is off unless a file enables it.
- The install route used by Pseudo-X-Y-pad edits `MPC.settings` (the pre-3.10.1 community route); the SDK route
  (`VST2 Plugins`) should work for the same code, unverified.

### 13.3 Assessment for norns

- Reusable: plane discovery and setup, buffer handling, marker-based page detection with rotation, touch reading —
  a generic "draw a rectangle on our page" module is ~600 lines of `xyz_pad.c`, MIT with credit.
- Concerns to resolve before adopting: it acts through MPC's **own** DRM master descriptor (`SET_CLIENT_CAP` and
  `OBJ_SETPROPERTY zpos` change state MPC might rely on); a 128×64 norns screen scaled ×6 is 768×384 ARGB = 1.2 MB per
  frame copy at 30 fps unless only changed rows are copied (VADER's approach); modal dialogs and the Q-Link sidebar
  can cover the region while the markers stay visible; multiple plugins doing this in one process need a shared owner.
- The browser companion stays the primary display (ARCHITECTURE §7); the overlay is an experiment behind G1–G4.
- Stage 1 tool written and built: `poc/display-probe` (SDK effect, pass-through; **read-only**, own DRM descriptor,
  no MPC descriptor used, no plane/property writes, no grabs); host_sim PASS (20/0/0). Not installed.
- Addins as fallbacks: the sample draw handler wraps `ioctl` inside MPC via `LD_PRELOAD` and exists only for the MPC
  Sample; mpc-addin-remote captures the screen read-only (`GETFB2`, `MAP_DUMB`). Both need a systemd `LD_PRELOAD`
  drop-in, i.e. persistent OS changes; useful for diagnostics, not for the product.

## 14. SuperCollider (long-term; investigated 2026-11-17)

Sources: asb2m10/plugincollider `d3abcc0` (GPL-3.0), mitchmindtree/scsynth-rs `dda52a2` (GPL-3.0), samaaron/supersonic
`6fe5583` (AGPL-3.0), supercollider/SuperColliderAU `f9bbd41` (2021); norns `sc/engines`.

- **scsynth in a plugin is solved on desktops.** PluginCollider subclasses `SC_AudioDriver` (`source/SCPluginDriver.cpp`):
  the plugin callback copies inputs into `mAudioBus`, runs scheduled OSC bundles at sample offsets, calls `World_Run`
  once per SC block, copies touched outputs back; OSC goes in-process through `World_SendPacket`; `World_New` with
  `mBufLength`, `mRealTimeMemorySize`, `mMaxWireBufs` (`source/SCProcess.cpp`). It loads precompiled `.scsyndef` files
  and needs no sclang. It slices host blocks as `numSamples / mBufLength`, so the host block must be a multiple
  (its README asks for power-of-two DAW buffers). **On the MPC, `mBufLength` 32 divides every selectable block size
  (32–512).** scsynth allocates real-time memory from its own pool (`mRealTimeMemorySize`), preallocated.
- scsynth-rs statically links libscsynth with patches for host-driven processing (Linux and wasm only; the author
  plans to park it). SuperSonic is an AGPL fork with an `EmbeddedHost`, alpha. SuperColliderAU is unmaintained.
- **sclang is the hard part.** norns engines are `CroneEngine` subclasses whose `alloc` runs sclang code (SynthDefs,
  Synths, buses, routines, `addCommand` closures, `OSCFunc` responders — e.g. oooooo's SimpleDelay). Options:
  A. native rewrites (§COMPATIBILITY 3: built-ins add 42 repos, top 10 engines 78);
  B. embedded scsynth + SynthDefs precompiled on a desktop + engine logic re-expressed as data (works for engines
     whose commands are `synth.set`/`Synth.new`; per-engine effort otherwise);
  C. embedded scsynth + a headless sclang child process with the original norns class library — most compatible,
     but a second process, sclang's start-up time and memory, and process spawning from inside MPC (untested);
  D. none of the ports found offers an in-process sclang.
- Catalogue: 223 repos reference an engine; 153 use only core UGens; 66 are hybrid.
- Proposed PoC (S1–S3 in ROADMAP): libscsynth on the desktop driven by a host callback at 44.1 kHz with
  `mBufLength` 32 and a precompiled PolyPerc; then the same cross-built with the SDK zig for armv7 (core UGens,
  static), run from `/tmp` on the Live II; then the engine bridge for PolyPerc. Architecture impact now: keep the
  engine interface backend-neutral (ARCHITECTURE §11); zero cost when unused.

### 14.1 S1 and S2 results (2026-11-18)

- Source: SuperCollider **3.14.0** `d263b8c` (the commit PluginCollider pins), submodules nova-tt `692a885`,
  nova-simd `2bdc68b`, in `upstream/sc/supercollider`. Build: `src/scsynth/build.sh` (no CMake; desktop clang, or
  `TARGET=arm` with the SDK zig): scsynth server sources, TLSF, the core UGen plugins linked statically
  (`STATIC_PLUGINS`, PluginCollider's `SC_Lib_Cintf.cpp`), bundled Boost filesystem/system, green FFT;
  `NO_LIBSNDFILE` for now (no DiskIn/DiskOut, no /b_read). Host driver `src/scsynth/sch.{h,cpp}` (PluginCollider's
  SCPluginDriver without JUCE): `sch::create/send/process/destroy`, `mBufLength` 32. An empty `mUGensPluginPath`
  is required: otherwise scsynth also loads whatever sits in the system's and the user's extension folders (it
  loaded a VSTPlugin.scx from the Mac's user folder in the first run).
- SynthDefs without sclang: `tools/scsyndef/scsyndef.py` writes SCgf v2 files from a UGen graph; PolyPerc written
  from norns' `Engine_PolyPerc.sc` loaded with `/d_recv` on the first try.
- **S1 (Mac):** World_New 6 ms; PolyPerc, a note every 250 ms (release 1.2 s, ~5 voices): 0.75 % of real time.
  Pitches checked in the render (441/245/276 Hz for 440/247/277).
- **S2 (Live II, from /tmp):** World_New 5.7 ms; the same 20 s: **3.5 % of one A17 core pinned** (4.3 % unpinned,
  paced), slowest 128-frame block 0.43-0.87 ms of 2.9 ms; the output is **bit-identical** to the Mac render at
  16 bit. Static ARM test binary 17 MB.
- So scsynth itself is cheap enough on the Live II; what remains is the engine layer (sclang's job on norns).
- **S3 (engine bridge, nornsrt, 2026-11-18):** `NORNSRT_SC` builds embed scsynth in the runtime. `engine.load("PolyPerc")`
  creates a World on the control thread (SynthDef from `src/nornsrt/sc_synthdefs.h`, generated by
  `scsyndef.py --header`, sent with /d_recv; notes before its /done wait in a short queue); the audio thread runs it
  in 32-frame blocks through a FIFO (32 frames latency) into norns' engine bus, now stereo; switching engines
  retires the World with an in-use counter. Commands follow `Engine_PolyPerc.sc` exactly (hz = /s_new with the
  stored amp/pw/release/cutoff/gain/pan). Replies are routed per World (`World_SendPacketWithContext`). Also fixed:
  the audio thread compared the `engineName_` std::string while the control thread could assign it (now an
  atomic engine id). Results, CLI: awake, rebound, orbital, drift play (0 Lua errors); circles and zellen are
  silent without interaction (as expected). On the Live II (ARM CLI from /tmp, pinned): **awake 9.7 % audio**
  (PolyPerc + its softcut delay) + 1.5 % control, **drift 4.1 %** + 0.75 %; boot 115 ms.

- **S5 (MollyThePoly, 2026-11-18):** method for engines with their own .sc: the SynthDefs are copied verbatim
  from the engine (`tools/scsyndef/engines/<Engine>.scd`) and compiled with the local sclang 3.13
  (`compile.sh` → `compiled/<Engine>/*.scsyndef`, committed, so builds need no SuperCollider); `scsyndef.py --header`
  puts them in `sc_synthdefs.h`. Each engine's alloc and commands are a small C++ class (`src/nornsrt/sc_engines.cpp`)
  that sends the OSC sclang would have sent: Molly makes its voice group, lfo (head) and mixer (tail), keeps the
  voice list with the engine's stealing rule and forgets voices on /n_end (`/notify 1`). Definitions are now
  installed synchronously before the World runs (`sch::loadDefs`, /d_recv's stages 2+3 in one go), which removed
  the waiting queue and made offline renders deterministic; `sch::Options::seed` pins the noise UGens for `--seed`.
  Verified by replaying the CLI's message trace (`NORNSRT_SC_TRACE=1`) in the real scsynth (NRT): level ratio 0.996,
  10 ms envelope correlation 0.994 once aligned for the 32-frame FIFO + host block; the rest is the synth's random
  drift/noise. Building scsynth with `NOVA_SIMD` and `-fno-math-errno` (as upstream) cut Molly's cost ~10 %.

- **MPC transport (2026-11-18, norns 0.17.0 on the Live II, owner playing a 4-bar sequence at 120 BPM with
  Clock = MPC + play):** VstTimeInfo arrives every block with tempo and ppq valid and the cycle flag set even when
  not looping on purpose (flags 22 stopped, 23 playing); while stopped ppq is 0.000, so the position is only
  meaningful while playing; the sequence loop wraps ppq 16 → 0 (absorbed: norns' beat ran on to 16.68); edges
  counted correctly (3 starts, 3 stops); awake started and stopped with the MPC. Blocks stayed 128 frames.
  Tempo changes while playing make the MPC's ppq jump (several jumps per knob move); norns 0.17.1 keeps its
  beat line at ppq + whole bars (time signature from VstTimeInfo), test `clock_host` (3/4, 9-beat loop, jump).

- **MPC audio I/O (Loopback Probe 0.1.0 inside MPC 3.10.1 on the Live II, 2026-11-18):** the hook found 4 import
  slots (readi, writei, readn, writen) in the main program, which is not position-independent (loaded at 0x400000).
  Capture: `hw:0` S32_LE, 2 ch, 44100 Hz, period 128, buffer 256. Playback: `hw:0` S32_LE, 6 ch, 44100 Hz,
  period 128, buffer 384. One thread runs the loop: write a period, then read a period (order W R W R …, 344.5
  calls/s each = 44100/128); readi blocks 0.9-2.7 ms (it paces the loop), writei returns in 6-26 µs; no errors, no
  short reads, no non-interleaved calls. So a loopback can copy the period just written into the next read: one
  period (2.9 ms) later. The output's peak read 1.0 in every window (some channel at full scale or a non-audio
  channel), to be resolved per channel before substituting input.
  Channel map (0.2.0, owner routing a track to Out 3,4): stream channels 1-2 = Main, 3-4 = Out 3/4, 5-6 = Out 5/6;
  the full-scale readings were the mix itself clipping. With Source = Out 3/4 an audio track on Input 1,2 records
  that track (0.2.1, owner: "sounds good"); the menu greys Input 1,2 out on some audio tracks for reasons of the
  track's own settings (a new audio track offered it).
  Timing (Loopback, 2026-11-18, project "Loopback test" on the MPC SSD): a woodblock on every beat at 120 BPM routed
  to Out 3/4 and recorded on Input 1,2 lands +131 samples on all 17 beats (attack ≈ 8): one period late. The app's
  loop is write period n, read the input it will use for period n+1; standalone MPC has no input-latency setting.

## 12. Unresolved questions (status 2026-11-18)

Answered on the device unless marked open:

1. **64–128 MB per instance: yes.** oooooo, mlre and Reels run with 2 × 64 MB (BENCHMARKS §0.2d). Two such
   instances: not measured.
2. **MIDI into an effect: yes**, through the plugin's own ALSA sequencer client (§12e); the owner plays scripts from
   it. Latency not measured.
3. **Worker threads while idle:** MPC keeps calling `process` while stopped; the control thread follows audio time
   and falls back to wall time. Bypass and closed pages: not measured separately.
4. **UpdateDisplay cost:** open (the plugin calls it only on status changes).
5. **monome grid over USB serial:** open (FTDI and cdc-acm are in the kernel; untried). Launchpads parked.
6. **A17 cost of 6 voices:** 12.9 % unmodified (BENCHMARKS §0); the ssp perf patch is not applied.
7. **Host vs Lua parameter writes:** no feedback loops seen in use (E1–E3 endless test, project round trips).
8. **`audio.level_*` routing:** expressible: ADC = the track's input, engine = embedded scsynth, tape = crone's
   `Tape.h`; reverb and compressor are crone's.
9. **Strict 48 kHz:** not needed so far; scripts that assume 48 kHz buffer lengths are handled by buffer sizes and
   the real `softcut.BUFFER_SIZE`.
10. **Overlay plane: yes** (§13.2, G2–G4): plane 38 above MPC's UI, MPC's touch and controls unaffected.
11. **Per-block phase vs crone's 1 ms poll:** no script has shown a difference; no formal differential test.
12. **sclang in the MPC process:** not needed; SynthDefs are precompiled and engines ported to C++ (§14.1).

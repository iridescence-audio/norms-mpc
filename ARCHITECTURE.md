# Architecture

Status: written as the design on 2026-11-17; **§0 describes what was built** (norns plugin 0.19.1 and Loopback
1.0.0 on the owner's Live II, 2026-11-18). The later sections keep the design reasoning, with "As built" notes
where the build differs. Facts are marked as in RESEARCH.md: **[src]**, **[bench]**, **[poc]**, **[device]**,
**[assumption]**.

## 0. As built (2026-11-18)

One SDK **effect**, `monome - VST - norns` (`src/plugins/norns`), holds one runtime per instance:

| Part | Where | What it does |
|---|---|---|
| Runtime | `src/nornsrt` | Lua 5.3.6 (compiled as C++) running norns' `lua/` unchanged; native `_norns` primitives; control thread clocked by processed audio; sandbox (home jail, shell stand-in, `/home/we` mapped to the home); 60 Hz `refresh()` as matron |
| softcut | `src/cutd` | crone's `SoftcutClient`, `BufDiskWorker`, commands, per instance and JACK-free; buffer size per script (`nornsrt-buffers.txt`, 2^22–2^24 frames); file loads clamped to the buffer |
| Mixer and effects | `src/cutd/crone` | crone's Zita reverb and stereo compressor (Faust output), `Tape.h` (TAPE record/play), MixerClient routing; Reverb switch skips the reverb |
| Engines | `src/scsynth`, `src/nornsrt/sc_engines.cpp` | embedded scsynth 3.14 (core UGens), precompiled SynthDefs; PolyPerc and MollyThePoly as C++ engine classes; native TestSine/SimpleDelay |
| Screen | `src/nornsrt/screen.cpp` | 128×64 4-bit rasteriser (stb_truetype), drawn on the control thread |
| SURFACE | `src/overlay` | the norns screen, K1–K3, script list and a 16×8 touch grid drawn on a spare display plane while the plugin's SURFACE page is open; raw touch, never grabbed |
| Companion | `src/companion` | the screen, keys, encoders and grid in a browser on the LAN (Screen switch, pairing code) |
| MIDI | `src/alsamidi` | own ALSA sequencer client: MPC and the hardware ports as norns MIDI devices; MIDI switch gates traffic |
| Host clock | `Norns.cpp` | MPC tempo/position/play as norns' link clock source (Clock: free / MPC tempo / MPC + play), bar-grid lock |
| Project state | `Norns.cpp`, `Runtime::paramsState` | script params (pset text), softcut ledger and used buffer audio in the MPC project |
| User files | `Norns.cpp` | home at `/tmp/nornshome` (link to `Content/home`); TAPE and script data in `MPC Documents/norns/{tape,data}` so updates keep them |

Plugin output is clipped at full scale (as norns' converter does). The bundle (personal use) is built from
`bundle-catalog.txt` (Lua files of catalogue clones) and `bundle-full.txt` (whole projects with their libraries).

A second plugin, `monome - VST - Loopback` (`src/plugins/loopback`, `src/loopback`), is independent of norns: it
hooks the MPC app's ALSA calls so Input 1,2 can carry Main, Out 3/4 or Out 5/6 (internal resampling).

## 1. Decision

**Run the original norns Lua code unchanged on Lua 5.3, against a per-instance native `_norns` layer whose audio
half is norns 3.x crone code made instance-scoped and JACK-free, inside an Akai-SDK plugin.**

Why, in one line each:

- Scripts only touch the platform through `_norns.*` primitives; the norns Lua core boots and runs 13 of 16 test
  scripts unchanged on a stub layer **[poc: poc/lua-boot]**.
- norns 3.x already moved crone into the same process with direct calls and lock-free queues **[src: PR #1893]**;
  its `SoftcutClient` compiles and runs without JACK behind four small shims **[poc: poc/crone-host]**. Reusing it is
  less code and more faithful than softcut-py (missing input matrix and slews) or a fresh host.
- matron itself is not reused as a library: process-global state and a Linux device stack **[src]**. Its small,
  self-contained algorithms are (clock scheduler arithmetic, metro semantics).
- The Akai SDK is the supported route and gives float audio; the open-mpc wrapper's int16 / 128-frame contract would
  degrade softcut's overdub loop **[src]**. Meta4MPCXXL and open-mpc supply MPC patterns, not the audio path.

Rejected: full norns stack (JACK, separate processes: Verdandi, schwung-norns); embedding converged norns whole
(singletons, JACK, matron main loop); Seamstress (Lua 5.4, different API); norns-web (JS reimplementation).

## 2. Components

```mermaid
flowchart TB
  subgraph MPC["MPC process (one per device)"]
    subgraph FE["Plugin frontend (Akai SDK mpc::Plugin)"]
      FX["Effect variant\n(track audio in)"]
      INST["Instrument variant\n(pads + MIDI)"]
      PB["Parameter bridge\npinned slots · pager · K1-3/E1-3"]
    end
    subgraph RT["nornsrt (per instance, no MPC headers)"]
      CTL["Control thread\nLua 5.3 VM + norns lua/ (unchanged)\n_norns primitives · scheduler (metro, clock, polls)"]
      AUD["Audio host (crone code)\nSoftcutClient · Bus · Commands · mixer subset\nsoftcut-lib (+ perf patch)"]
      ENG["Engines\nnative: None, TestSine, SimpleDelay(onset), PolyPerc…\nlater: scsynth backend"]
      DISK["Disk worker\nbuffer read/write/copy/clear/render"]
      FB["Framebuffer\n128×64×4-bit, screen_* renderer"]
    end
    NET["Companion server (opt-in)\nnorns-remote protocol · dust upload"]
    OVL["DRM overlay (experimental, off)"]
  end
  CTL -- "CommandPacket ring (SPSC)" --> AUD
  AUD -- "event ring: phase, position, render, onset, MIDI" --> CTL
  CTL -- jobs --> DISK
  DISK -- "buffer writes / results" --> AUD
  CTL -- frames --> FB
  FB --> NET
  FB -.-> OVL
  FE -- "process(): audio, MIDI, transport snapshot" --> AUD
  PB <-- "param ring both ways" --> CTL
  ENG --> AUD
```

Code layout (proposed; moves to a space-free path before building, see MPC-PLATFORM-HANDBOOK.md §3):

| Module | Content | Depends on |
|---|---|---|
| `third_party/` | softcut-lib `14241f2` (+ ssp perf patch), Lua 5.3.6, norns `lua/` at a pin, concurrentqueue `593df78`, dr_wav | — |
| `cutd/` | crone `SoftcutClient`, `Bus`, `Commands`, `BufDiskWorker`, `crone_param_dispatch`, mixer subset; JACK-free `Client`; per-instance | softcut-lib |
| `nornsrt/` | Lua VM, `_norns` primitives, scheduler, sandbox, engines, framebuffer, persistence; C++ API `Runtime::create/process/destroy` | cutd, Lua |
| `frontends/mpc/` | SDK plugin(s), parameter bridge, skins | nornsrt, SDK framework |
| `frontends/desktop/` | CLI offline renderer, trace recorder, desktop VST2 (SDK `--target desktop`) | nornsrt |
| `tools/` | analyser, catalogue summary, differential test runner | Python stdlib |

## 3. Threads and real-time rules

| Thread | Owner | Does | Never |
|---|---|---|---|
| Audio | MPC | drain command ring; `SoftcutClient::process`; engines; publish quantised phase per block; transport snapshot; host notifications | Lua, allocation, locks, I/O, logging |
| Control | per instance | Lua VM; event loop; metros, clock coroutines, polls; screen drawing into the back framebuffer | touch audio state directly |
| Disk | per instance (or pool with per-instance queues) | file read/write, copy/clear/render of buffers | block the control thread |
| Network / display | one per process, opt-in | serve frames and input; overlay presentation | run Lua from the network |

- **Commands**: crone's `CommandPacket {id, idx0, idx1, value}` in a per-instance moodycamel queue, preallocated,
  `try_enqueue` (no allocation) **[src]**. PoC 2 showed the stock static queue is shared between instances **[poc]**.
- **Events back**: a per-instance SPSC ring of small PODs. **The quantised phase is computed once per block on the
  audio thread and pushed only when it changes**, replacing crone's 1 ms `CronePoll` thread: one fewer 1 kHz thread
  per instance. Its cost on the A17 is small (~3 % of the host's cost when sharing a core **[device: BENCHMARKS §0]**;
  the 2× seen on the desktop did not reproduce), so this is a design choice, not an optimisation. Equivalent to what
  norns' poll can observe, since a block renders in a burst [assumption, to verify with the differential tests].
- **Transport**: per block, a seqlock snapshot `{sample time, ppq, bpm, playing, bar start}` for the clock.
- **Parameters**: SDK parameter writes can arrive on the UI thread during `process` **[doc]**; they go into a ring to
  the control thread, which calls the Lua param action. Lua-side param changes go back through a ring and are reported
  to the host from the next `process` call **[device: open-mpc]**.
- **Idle host**: when MPC stops calling `process` (transport stop, bypass), the control thread keeps its own timer;
  queued host notifications wait for the next `process` [assumption, ROADMAP H5].
- Atomics with explicit ordering everywhere; no `volatile` for synchronisation (Pseudo-X-Y-pad uses volatile floats;
  not adopted).

### 3.1 Implementation notes (2026-11-18, from building M1–M3)

- **Control clock = audio time.** The plugin's control thread advances norns time by the samples the host has
  processed (falling back to wall time only when the host stops calling `process`), so metros and clocks stay
  locked to the audio when the MPC renders faster or slower than real time. Limit: a key/encoder parameter that the
  host toggles twice between two control steps (1 ms) during a faster-than-real-time render is seen once or not at
  all; Lua cannot run on the audio thread, so this is inherent.
- **`cut_reset` on the audio thread.** norns calls `SoftcutClient::reset()` from the control thread (a data race);
  cutd sets a flag the audio thread honours at the next block. That made reset's cost visible: it zeroed softcut's
  unused 18.9 MB `TestBuffers` and recomputed fade tables; both removed bit-exactly (`src/softcut-lib/UPSTREAM.diff`).
- **Buffers pre-touched** at allocation, so first writes never page-fault on the audio thread.
- **Lua output** (`print`) goes to the log (MPC's journal), never stdout (the SDK's `host_sim dump` reads stdout).
- **Lua build**: `LUA_COMPAT_5_2` is required (norns uses `math.pow`); in the SDK build Lua is compiled as C++
  (`NORNSRT_LUA_CPP`), so Lua errors unwind C++ frames properly.

## 4. The `_norns` layer

Implemented in C++, registered into the per-instance `lua_State` exactly as `weaver.cc` names them, so
`lua/core/*.lua` runs unmodified. Priorities from the runtime traces (`poc/lua-boot/out/primitives.json`) and the
catalogue:

| Group | Implementation |
|---|---|
| softcut (`cut_param*`, `cut_buffer_*`, `level_*cut*`, `pan_cut`, `cut_enable`, polls, `cut_query_position`, `cut_reset`) | post to `cutd` exactly as `oracle.cc` → `crone_*` do; buffer ops to the disk worker |
| clock (`clock_schedule_sleep/sync`, `clock_cancel`, tempo, source) | per-instance scheduler; matron's `next_clock_beat` arithmetic; sources: internal, **host transport**, MIDI clock |
| metro (`metro_start/stop/set_time`), `get_time` | per-instance timer wheel on the control thread |
| polls (`start_poll`, `set_poll_time`, `request_poll_value`) + boot report | report crone's standard polls (`amp_in_l/r`, `amp_out_l/r`…) at boot; Reels fails without them **[poc]** |
| engines (`load_engine`, `free_engine`, `send_command`, `report_engines`) | native engine registry reporting commands like SuperCollider would; Tunnels fails without the report **[poc]** |
| mixer (`level_adc`, `level_dac`, `level_ext`, `level_cut_master`, `level_adc_cut`, `level_ext_cut`, `monitor_*`) | crone `MixerClient` subset; **as built:** reverb, compressor and tape implemented with crone's own code (0.15.0, 0.16.0) |
| screen (45 primitives) | framebuffer renderer (§7) |
| system (`execute`, `system_cmd`, `system_glob`, `platform`, `sound_file_inspect`, `stat` event, `version.txt`) | sandbox shims (§8); stats from the plugin; `version.txt` = the pinned norns release; lua-cjson as `_json` / `require "cjson"` |
| devices (`grid_*`, `arc_*`, `midi_send`, `osc_send`, `crow_send`, `serial_send`, `hid`) | virtual grid/arc (browser, pads); MIDI via host/ALSA ports; crow/serial/hid: absent devices |

## 5. Clock and timing

- norns' clock runs internally and schedules coroutines in wall time; softcut commands take effect at the next audio
  block **[src]**. The port keeps that: jitter ≤ one host block plus scheduling latency, as on norns.
- **Host source**: `clock.get_beats` = host ppq while playing; `clock.sync` resumes at the wall time predicted from
  the latest transport snapshot, re-predicted every block. Meta4MPCXXL's resync rule (jump when the expected beat is
  more than 1.5 ticks off) handles loops and locates **[src]**. Start/stop map to `clock.transport.start/stop`.
- When the MPC transport is stopped, the internal clock keeps running at the last tempo (norns behaviour when no
  external clock).
- Sample-accurate quantised looping is an *extension* (timestamped commands applied at a frame offset), off by
  default because norns itself does not do it.
- **As built (0.17.x):** the host is norns' **link** source rather than a new source, opt-in per project. Each
  block's tempo/ppq/play goes into a sequence-locked snapshot; loop wraps and locates fold into a continuous beat
  line; ppq jumps from tempo changes are rounded to whole bars, so bar-locked material stays on the MPC's grid. With
  start/stop sync, play/stop drive `clock.transport.start/stop` as matron's link code does. Metros and
  `clock.sleep` never follow it. Not built: MIDI clock as a source.

## 6. MPC integration

**As built:** one effect only. MIDI reaches it through its own ALSA sequencer client (MPC subscribes to it by itself;
a MIDI track's output can be "norns"), so no instrument variant was needed; the SURFACE touch grid plays the role of
pads. Parameters: E1–E3 (endless, deltas from absolute writes), Mix, K1–K3, Script, Level, Status, Screen, MIDI, MPC
Screen, Reverb, Clock; no pinned script-parameter slots (script params live in the norns menu and in the project).
The design below is kept for reference.

- **Two plugins, one runtime**: an **effect** (track audio → softcut input; the only way to record audio) and an
  **instrument** (pads and MIDI; input silenced) **[doc]**. Cranes, Reels, oooooo, Barcode, mlre are effects.
- **MIDI into the effect**: a plugin-owned ALSA sequencer input port chosen as a MIDI track's output delivered CCs on
  a Live II **[device: open-mpc NOTES]**; to be verified for notes and timing (ROADMAP H4). MIDI out via an ALSA
  sequencer output port **[device: open-mpc]**.
- **Parameter bridge**: a fixed bank sized once (e.g. 48 host parameters):
  - P0 master level (host nudges parameter 0) **[doc]**;
  - K1–K3 as momentary buttons, E1–E3 as relative encoders (deltas from successive absolute writes, re-centred;
    Q-Links are relative internally **[device: open-mpc]**);
  - **pinned slots** P7..: each holds one script parameter by id, chosen per script (auto from `params` order, or
    a user/curated map), stored in the project. Automation binds to the slot, and the slot keeps meaning the same
    parameter — fixing the weakness of Meta4MPCXXL's paged `k1..k8` (§10.1 of RESEARCH);
  - a **pager view** (Meta4MPCXXL pattern) to browse every parameter on the screen without changing pinned slots.
- **Generic skin**, one per frontend, script-agnostic: script name + status readouts, 8 dynamic knobs, page tabs,
  K/E controls, voice position sliders bound to read-only parameters. Script-specific skins can be generated later
  from the analyser's param list.

## 7. Display and controls (three consumers of one framebuffer; all built)

1. **Framebuffer** (always): `screen_*` primitives render into a 128×64 4-bit buffer on the control thread,
   double-buffered, published on `screen_update`. Renderer: keep norns' cairo-based `screen.cc` semantics
   (fonts, text extents, curves, clipping, `peek`); cairo for ARMv7 is a build cost to evaluate against a small
   software rasteriser that matches norns' output pixel for pixel (differential test against `screen_export_png`).
2. **Browser companion** (first): **built 2026-11-18** as `src/companion` instead of norns-remote's protocol: one
   own page, Server-Sent Events out (base64 of the 4-bit frame), POST for keys/encoders, no WebSocket/zlib code
   needed. Switched on by the plugin's **Screen** parameter; code and port shown in Status. Opt-in, LAN, pairing
   code, no files and no REPL (§8, `src/companion/README.md`). Virtual grid/arc on the page later.

   Status of item 1: the rasteriser (`src/nornsrt/screen.{h,cpp}`, stb_truetype for the TrueType faces) is in the
   runtime and the plugin. Frame-hash regression over eight scripts (`src/nornsrt/test/run_screen_tests.sh`);
   inputs from scripts are sanitised (non-finite or huge coordinates, widths, font sizes; bounded tessellation).
   Not yet compared with real norns output (`screen_export_png`), BDF faces fall back to `norns.ttf`.
3. **Native overlay** (**as built: the SURFACE page, 0.9.0, on by default via MPC Screen**; originally planned as
   experimental, off): Pseudo-X-Y-pad/VADER DRM-plane route — spare overlay plane,
   page detection by skin marker pixels, raw multitouch. Shown on a Force only; VADER's author moved its main display
   to the browser after UI lag **[src: VADER CHANGELOG 0.5.x–0.6.0]**. Gated by ROADMAP G1–G4; never on the audio
   thread; one owner per process; hides on page change.
4. **Grid**: browser grid (first; **built 2026-11-18**, a virtual 16×8 grid in the runtime, shown and played on the
   companion page); pads as grid input in the instrument (8 banks × 16 pads = 16×8, input only, no
   LEDs **[doc: SDK has no pad-LED control]**); touchscreen grid on the overlay later (G4).

## 8. Sandbox and safety

**As built:** file access is confined to the runtime's home (`inJail`), which since 0.18.1 is a clean path
(`/tmp/nornshome` since 0.19.2, a link to the plugin's `Content/home`: the plugin folder name's spaces and `-` broke scripts'
Lua patterns; 0.18.1–0.19.1 used `/tmp/norns-home`, whose `-` still broke nb's pattern, so hs010, tetra and thorns
failed to load on the MPC; a home path with any Lua pattern character is now refused at compile time). Paths under
`/home/we` (norns' own home, written out by some scripts) map to it (0.19.0). `io.popen`
returns a file object over the shell stand-in's output; the stand-in also does `cd <dir>; ls`, plain `ls`, and
`cp [-r]` inside the home. Network and downloads (curl, git) are refused, so scripts that fetch content are not
bundled.

- Plugins run as root in MPC's process **[device]**. The Lua environment gets: no `os.execute`/`io.popen`/
  `package.loadlib`/C `require`; `io.open` limited to a per-device dust root (`<drive>/norns/dust`); `_norns.execute`
  and `os.execute` replaced by an allow-list emulator (`mkdir -p`, `ls -pL …`, `find … -name "*.lua"`, `cp *.pset`,
  `rm` inside dust) — the commands norns' own libraries issue **[poc]**; everything else refused and logged.
- Per-instance memory cap through the Lua allocator; instruction-count hook as a watchdog; script errors stop the
  script (norns behaviour) while audio continues.
- Network: off by default; LAN bind with a pairing code shown on the plugin page; read-only screen by default;
  uploads limited to the dust tree and size-capped; no Lua REPL unless explicitly enabled for a session.
  As built (companion 0.2.0): screen out + K/E in only, no uploads; 20 wrong codes lock it until switched off and on.

## 9. Memory and persistence

- Buffers (**as built, norns plugin 0.5.0**: `Content/home/nornsrt-buffers.txt` maps script → exponent, default 22;
  a script with another size gets a freshly booted runtime, audio passing through for those ~0.2 s; desktop peak
  RSS with 2^24 166 MB). Planned: two power-of-two mono buffers per instance, sized per script from its manifest: 2^22 (95 s, 2×16 MB),
  2^23 (190 s, 2×32 MB, default) or 2^24 (380 s, 2×64 MB: mlre, oooooo). Allocated off the audio thread at script load
  and swapped in. Whether the MPC commits locked memory for these is ROADMAP H3.
- Project chunk (versioned text): runtime version, script identity (path, content hash, norns version), every param
  by id (norns pset text), pinned slot map, frontend state. norns' own `pset` files keep working in the dust tree.
  **As built (norns plugin 0.4.0):** the SDK chunk's extra state is `nornsrt-state 1` + `script: <name>` + the
  pset text (`Runtime::paramsState`, params:write's format). The control thread refreshes a cached copy every
  0.5 s, so the host's save never waits on Lua. On load it is applied with norns' own `params:read`
  (`Runtime::applyParamsState`, via a temporary file in the script's data folder) once that script has run init;
  the script's `action_read` hook is suspended for that read (it exists for numbered psets: mlre loads session files
  there). Round trip exact for Cranes (51 params), Barcode, Reels, Tunnels, oooooo (319), mlre (520), Cheat Codes 2.
  Not yet: content hash/version in the header, pinned slots.
  **Version 2 (0.10.0)** adds a softcut ledger (last value of every voice setting since softcut.reset, plus positions)
  and the used part of both buffers as 16-bit PCM; restore order: params, buffers, ledger (buffers/enables, settings,
  levels/routing, positions, play; recording off). Round trip tested on the desktop (a Cranes loop from instance A
  plays in instance B fed silence).
- Audio buffers: norns itself does not persist softcut buffers; scripts that want it write files. Optional
  "keep buffers with project" writes the used regions to WAV beside the project on save (disk worker), restored
  asynchronously on load.

## 10. Capability tiers (used by the analyser and the roadmap)

| Tier | Provides |
|---|---|
| T0 | Lua + norns libraries |
| T1 | softcut, params, clock (internal + host), metro, polls, safe shell/file shims, native None/TestSine engines |
| T2 | screen framebuffer + K1–3/E1–3 (browser and skin) |
| T3 | MIDI in/out, virtual grid/arc, pads-as-grid |
| T4 | native engines (SimpleDelay onset, PolyPerc, PolySub, then by catalogue count) |
| T5 | scsynth backend (long-term) |

## 11. SuperCollider

**As built (0.13.0–0.14.0):** scsynth embedded as described below, without sclang: SynthDefs compiled on the Mac and
embedded, each engine's sclang logic ported to a small C++ class (PolyPerc, MollyThePoly). Engines with their own
.sc beyond those (Ack, Passersby, PolySub...) are not available yet; their scripts are not bundled.

Keep the engine boundary (`load_engine`, `send_command`, polls, `ext` audio bus) backend-neutral so an embedded
scsynth can sit behind it: PluginCollider's host-driven `SC_AudioDriver` pattern (`source/SCPluginDriver.cpp`),
`mBufLength` 32 so every MPC block size (32–512) is a whole number of SC blocks. sclang is the hard part (CroneEngine
classes build synths at run time); options and catalogue counts are in RESEARCH.md §14. Cost when unused: zero (not
loaded).

## 12. Expected cost (device numbers now in BENCHMARKS.md §0)

| Item | Desktop measurement | A17 expectation |
|---|---|---|
| softcut, 6 voices play+rec | 3.4 % of a Haswell core **[bench]** | **12.9 % of an A17 core [device]**, unmodified; ssp reports ~10 % for 8 voices after its perf patch **[device: ssp]** |
| crone host, 2 voices (Cranes) / 6 voices | 4.7 % / 15.6 % (desktop, by-ref) **[poc]** | **5.3 % / 18.1 % [device]**; target after the perf patch and mixing optimisations: ≤ 12 % for 6 voices |
| Lua control thread | not measured | depends on script; Cranes runs metros at 100 Hz and 30 Hz |
| Memory | buffers 32–128 MB + Lua ~2–10 MB + norns lua/ in VM | ROADMAP H3 |

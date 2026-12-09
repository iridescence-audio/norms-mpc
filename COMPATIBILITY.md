# Compatibility

Evidence-based. Sources: the static analyser (`tools/norns-analyze/`, outputs in `analysis/`), the runtime harness
(`poc/lua-boot/`: original norns `lua/` on Lua 5.3.6 with a recording `_norns` stub, 8–12 virtual seconds with
simulated key/encoder input), and reading the code (file:line given). "Runtime OK" means: boots, loads, runs `init()`
and the scheduled metros/clocks/input with zero Lua errors on the stub — **not** that it sounds right; audio
correctness is the differential test's job (ROADMAP M2).

Buffer sizes are per buffer, at 44.1 kHz: 2^22 frames = 95 s (16 MB), 2^23 = 190 s (32 MB), 2^24 = 380 s (64 MB).

## 1. Target scripts

| Script | Revision | Licence | Voices | Buffers needed | Engine | Controllers | Keys/enc | Files & shell | Literal 48000 | Runtime (PoC) |
|---|---|---|---|---|---|---|---|---|---|---|
| Cranes | `c2f8d47` 2024-11-12 | none | 2 (`TRACKS = 2`, cranes.lua:58) | 2 × ≥ 61 s → 2^22 (cranes.lua:118) | none | grid **optional** ("grid optional", cranes.lua:3) | **required**: record is K2 (cranes.lua:553) | none | none | **OK** |
| Barcode | `8287bfe` 2021-10-17 | MIT | 6 (barcode.lua:190) | 1 at a time, 60 s loops (barcode.lua:444) → 2^22 | none | none | required | `os.execute` mkdir -p ×3, `echo … >` ×1 (barcode.lua:53, 692-693); tab.save/load; buffer read/write | none | **OK** |
| Reels | `00ed5a1` 2020-11-17 | none | 4 tracks (+6-voice loops at init) | 4 × 60 s end to end on buffer 1 = 240 s → **2^24** (libreels.lua:13, 401) | none | none | required | buffer read/write, `util.make_dir`, fileselect/textentry | libreels.lua:267-268 (`len / 48000`) | init error: needs **poll** `amp_in_r` (libreels.lua:385) |
| Tunnels | `ceba643` 2019-11-14 | none | 4 | < 1 s literal loops → 2^22 | `TestSine` (built-in; tunnels.lua:26); alt. entry `passersby-tnl.lua` uses Passersby (other repo) | midi (Passersby variant) | required | none | none | init error: needs **engine command report** (`engine.amp`, tunnels.lua:171) |
| oooooo | `67c29d3` 2023-09-13 | MIT | 6 loops (oooooo.lua:67-74) | 6 × 80 s on 2 buffers to 243 s → **2^24** | **SimpleDelay** (own; an onset detector, §2); SimpleDelayKolor only with kolor | grid (grido), midi, osc (onset), crow refs; kolor/middy/norns.online optional (`util.file_exists` guards) | required | `os.execute` mkdir ×2 + echo (oooooo.lua:1020-1022); io.open; `load()` in its json lib | oooooo.lua:1003-1005 (file length and rate correction) | **OK** (full clone) |
| mlre | `ba88531` 2025-04-24 | none | 6 tracks | 6 × 57 s + gaps ≈ 348 s per side, both buffers → **2^24** (mlre.lua:44-45, 861-862) | none | **grid** (mlr design), arc, midi, crow trigger outputs, `clock.link` | required | `os.execute` mkdir, `norns.system_cmd` `rm -r` (sessions), `util.scandir`; needs `norns.version.required = 231114` | mlre.lua:2339 (`len / 48000`) | **OK** (full clone, `version.txt` present) |
| Cheat Codes 2 | `7134bd5` 2025-09-29 | none | 6 (3 banks + delay voices, lib/delay.lua) | literals to 71.5 s → 2^22–2^23 | PolyPerc (built-in) | grid (central), arc, midi, osc, **crow ii** (Just Friends, W/), `nb` voices (git submodule) | required | heavy io.*; `os.execute`: `aubiogo` binary from another repo (onset detection), ImageMagick `convert`, `rm -r`, `mkdir`; `_norns.screen_export_png`; 8 `/home/we` literals | 9 places | blocked: `lib/nb` **submodule** missing → script switches to its own fail-state page |
| softcut-studies 1–9 | `e1a9a38` 2024-12-19 | none | ≤ 3 | ≤ 5 s literals → 2^22 | none | none | used | buffer read/write; files shipped are **44.1 kHz** although `1-basics.lua:7` says 48 kHz | 7-files:21, 8-copy:25, 9-query:68 | **OK** (all 9) |

Full static detail per script: `analysis/targets.md`; runtime traces: `poc/lua-boot/out/*.trace.jsonl`.

### Notes per target

- **Cranes** (first major milestone) needs exactly the T1 + T2 set: softcut with **per-channel input routing**
  (`softcut.level_input_cut(1,1,1)`, `(2,2,1)`: left → voice 1, right → voice 2, cranes.lua:132-135; softcut-py lacks
  this matrix), `phase_quant(0.01)` events (up to 100/s/voice), 100 Hz and 30 Hz metros, `clock.run`, K1–K3/E1–E3,
  screen. It runs as an **effect** (it records the track). No files, no shell, no engine.
- **Barcode**: `audio.comp_mix(1)` turns on norns' compressor (barcode.lua:56): no-op first, a documented difference.
  `echo name > file` needs a write shim or a one-line shell emulation.
- **Reels, Tunnels**: one platform contract each (polls report; engine command report with native TestSine). Both
  are then expected to run.
- **oooooo**: needs the onset "engine" (§2) and `audio.level_tape_cut` input type "tape" (no tape on MPC: that input
  type is silent). Largest memory user with mlre.
- **mlre**: a grid instrument. Without a grid it is not playable; the browser grid or pads-as-grid (ARCHITECTURE §7).
  **Browser grid done 2026-11-18** (norns plugin 0.3.0): mlre detects the virtual grid, lights its pages and takes
  presses; Cranes, oooooo and Cheat Codes 2 also drive it; all targets 0 errors with the grid plugged in.
- **Cheat Codes 2**: the hardest target: submodules, external binaries (`aubiogo`), crow ii and grid. Its core
  sampler should run once submodules are installed; `aubiogo` onset slicing would need a native replacement.

### Runtime status (real nornsrt runtime, 2026-11-18)

With the native runtime (`src/nornsrt`, real softcut audio through cutd), run offline by `nornsrt-cli`:

| Script | Result |
|---|---|
| softcut-studies 1–9 | all run, 0 Lua errors, 0 unimplemented primitives; recording studies record the input; 7-files writes WAVs to `dust/audio` |
| Cranes | runs; K2 starts recording, K2 again sets `loop_end = 1 + measured time` and plays the loop (verified with the input silenced) |
| Barcode | runs, 0 errors (its `norns.online` sharing is absent and skipped by the script itself) |
| Reels | runs (needed the poll report: `amp_in_l/r`) |
| Tunnels | runs with the native TestSine engine |
| oooooo | runs with the native SimpleDelay engine (Coyote port): K1 held ≥ 0.25 s + K3 arms, an input onset starts recording, one pass is recorded |
| mlre | runs (needs `version.txt` ≥ 231114; the runtime writes 260819) |
| Cheat Codes 2 | not run yet: needs its `nb` submodule installed |

Two norns behaviours the tests confirmed and the frontends must respect: K1 reaches a script only after it is held
for 0.25 s (`menu.lua` `KEY1_HOLD_TIME`; a shorter press toggles the system menu), and Lua must be built with
`LUA_COMPAT_5_2` (norns' `controlspec.lua` uses `math.pow`).

## 2. oooooo's "SimpleDelay" engine is an onset detector

`lib/Engine_SimpleDelay.sc` (oooooo `67c29d3`) [src]:

- allocates two 0.03 s buffers it never uses (left from an earlier delay; the delay synth is commented out);
- runs one synth: `Mix(SoundIn.ar([0,1]))` → `Coyote.kr(input, fastLag: 0.05, fastMul: 0.9, thresh: threshold.dbamp,
  minDur: 0.2)` → `Trig.kr` → `SendTrig`; a responder forwards each trigger as OSC `onset` to matron (port 10111);
- one command, `threshold` (dB; the script's "rec thresh" parameter, −70 … −32, default −60, oooooo.lua:124-129).

oooooo's `osc_in` (oooooo.lua:1984) starts recording on every armed loop whose input type is line-in when an `onset`
arrives. So the native replacement is a mono onset detector on the effect's input, ~50 lines, negligible CPU, raising
`_norns.osc.event("onset", {1, t})`. **Done 2026-11-18**: `src/nornsrt/coyote.h` ports **Coyote** line by line from
sc3-plugins `25eacaf` `source/BatUGens/BatUGens.cpp` (GPL-2.0-or-later), keeping scsynth's control-rate behaviour
(coefficients at sample rate / 64, tracker over every audio sample of each 64-frame block, gate and minimum duration
per block); `Trig.kr → SendTrig.kr` becomes "rising edge of the output". `SimpleDelayKolor` (only with the kolor
script installed) is a sample player and out of scope.

## 2b. Real-runtime run of the catalogue (2026-11-18)

All 138 repositories without a SuperCollider engine, 160 scripts, run 8 s each in nornsrt-cli (input, keys,
encoders, grid and MIDI devices): **148 scripts with 0 Lua errors and 0 unimplemented calls**. Failures: io.popen
(refused by the sandbox: norns.online, paracosms), script errors that need missing assets or hardware (lorenz, ORTF,
cryptkeeper, nc03-ds gimbal/wards, bitters, schicksalslied, shnthsalslied, cccccccc, one clock error). The passing
repos are bundled in the norns plugin from 0.12.0 (`src/plugins/norns/bundle-catalog.txt`), Lua files only.
Note: norns mods are not loaded (they extend the system; Mods.scan also failed on paths containing '-').

## 3. Whole catalogue (norns-community `66fdba2`, 348 repos analysed)

Static (`analysis/catalog-summary.md`):

| Class | Repos | Runtime OK on the stub (`analysis/catalog-runtime.json`) |
|---|---|---|
| softcut-only | 42 (12 %) | 28 |
| no engine (sequencers, MIDI/crow tools, visuals) | 83 (24 %) | 57 (14 have no root entry script) |
| hybrid (softcut + SuperCollider engine) | 66 (19 %) | 7 |
| SuperCollider only | 157 (45 %) | 19 (most fail at engine commands, as expected) |

- **125 repos (36 %) need no SuperCollider**; with an entry script, 85 of 111 already run error-free on the stub.
- Runtime failures among those, by cause: missing git submodules (`nb`, `nest`, json libs) — the installer must clone
  recursively as maiden does (`maiden/pkg/dust/project.go:257`); poll reports (`amp_in_*`, `pitch_in_*`); absent data
  files (some are artefacts of the catalogue's Lua-only checkout); `cjson`; scripts calling `io.popen`.
- Engines: 47 references to built-ins (PolyPerc 35, PolySub 7, TestSine 4), 141 to a repo's own engine, 41 to another
  repo's (MollyThePoly 11, Ack 7, Passersby 6, MxSynths 4, Timber 4…). **42 repos need only built-in engines.**
- 153 of 223 engine repos use only core UGens (by Verdandi's classification); top non-core: Decimator 29, SVF 9,
  MoogLadder 8, SineShaper 8, SawDPW 8, DFM1 7.
- Controllers among no-SC repos (references, optional or required): MIDI 63, grid 42, crow 38, arc 11, OSC 7, HID 6.
- Shell among no-SC repos: 39 call it; 17 with commands beyond simple file operations.
- Licences: **190 repos have no licence file**, 81 MIT, 63 GPL-3.0, others few. The runtime must never bundle
  scripts; users install them from their source (LICENSING.md).
- Six repos use literal buffer times above 190 s (repl-looper, sam, nc03-ds, rpmate, clcks, piwip) — besides Reels,
  mlre and oooooo found by reading.

### Static unlock order (no-SC repos, cumulative; optional use counted as required, so pessimistic)

| Add | Runnable |
|---|---|
| base: T1 + T2 | 19 |
| + MIDI | 42 |
| + grid | 61 |
| + crow | 84 |
| + wider shell emulation | 96 |
| + arc | 106 |
| + OSC, HID, tape, Link, native binaries | 125 |

The runtime harness shows the static order understates the base: 85 run with no device present at all, because most
controller use is optional.

### SuperCollider options, in catalogue terms

| Option | Adds (repos) |
|---|---|
| Native PolyPerc, PolySub, TestSine | 42 (9 hybrid) |
| Native top-10 engines | 78 |
| Embedded scsynth + precompiled SynthDefs | up to 223; 153 with core UGens only; each engine's sclang logic re-expressed |
| Embedded scsynth + headless sclang with original CroneEngine classes | 220 (3 engines missing from the catalogue) |

## 4. API backlog, ordered by what it unlocks

1. T1 core: softcut (incl. input matrix, feedback, slews, phase events), params/psets, clock (internal + host),
   metros, `get_time`, safe file/shell shims, `version.txt`, `stat`. → softcut-studies, Cranes, Barcode.
2. Poll reports and values (`amp_in_l/r`, `amp_out_l/r`, `pitch_in_l/r`). → Reels and others.
3. Engine registry + native TestSine/None. → Tunnels.
4. ~~Screen framebuffer + browser companion; K/E mapping on the MPC.~~ Done 2026-11-18 (norns plugin 0.2.0, `src/companion`).
5. Installer with recursive submodules; `cjson` built-in.
6. MIDI: ~~ALSA port route for the effect~~ (0.6.0: DIN/USB inputs and MPC itself as norns devices; needs a
   hands-on check); instrument variant; ~~virtual grid~~ (done, 0.3.0); pads-as-grid.
7. Native SimpleDelay (Coyote onset) → oooooo; PolyPerc/PolySub → 42 more repos.
8. Crow: an absent-device stub keeps scripts running; ii devices cannot be supported without hardware.
9. scsynth backend (long-term, ARCHITECTURE §11).

## Screen refresh hook (fixed in norns plugin 0.17.3, 2026-11-18)

matron calls the global `refresh()` at 60 Hz from its screen thread (`ssd1322.cc` posts EVENT_SCREEN_REFRESH,
`weaver.cc` calls `refresh`); norns' Lua keeps it `norns.none` while a script loads and in the menu, and installs the
script's own in play mode. nornsrt did not post it, so scripts that draw only from `refresh()` showed a frozen
screen: among the bundled ones Lamellae (owner report: static pattern, no scrolling), Plasma and Giro. The runtime now
calls `refresh` every 1/60 s of its clock. Bundled scripts defining it: dreamsequence, forge, giro, lamellae,
magpie, plasma (14 repos in the catalogue).

## Bundle audit (2026-11-18, norns plugin 0.19.0)

`analysis/bundle-audit-2026-11-18-0.19.0.tsv`: all 157 scripts in 123 folders, 8 s each in nornsrt-cli with
input, keys, encoders, grid and MIDI, each with its nornsrt-buffers.txt buffer size. **155 run clean**; circles
(errors after key presses, circles.lua:240) and pitfalls (fails on its first load only, in its own scale setup;
the error handler then overflows Lua's C-call limit, so it reads "error in error handling", as on a norns) are
bugs in the scripts. What fixed the rest:

- **Whole projects** (`src/plugins/norns/bundle-full.txt`, clones in `upstream/full/`, SETUP.md): hs010, mosaic,
  n.kria, tetra (nb submodule), thorns (nb as its own folder, `require 'nb/lib/nb'`), wrms (nest, cartographer,
  crowify), tambla (rxi-json), skylines (presets), nc01-drone (its three recordings, 124 MB: the package grows
  from 11 MB to 126 MB), u (REF factory files), abacus (starter sounds).
- **`/home/we` means the norns home**: paths a script writes out in full (skylines' presets) are mapped in io.open,
  io.lines, loadfile, dofile, os.remove, the shell stand-in and the softcut/tape/file primitives.
- **`softcut.BUFFER_SIZE` is the real buffer length** (norns' 349.5 s only with 2^24 frames at 48 kHz).
- **Softcut file reads clamp to the buffer** (crone's readBufferMono/Stereo trusted the duration: vorpal's 250 s
  load into a 95 s buffer segfaulted; a crash in the MPC app). nc01-drone and wrms (cartographer hard-codes
  349.5 s and puts its second loop at 175 s, so the loops overlapped and fed back to 24x full scale) get 2^24.
- **The plugin clips its norns output at full scale** (norns' converter does; NaN becomes silence), so a runaway
  patch can no longer hand the MPC 20x full scale.
- Removed: tulpamancer (downloads with curl), taweeet (streams bird recordings from a web server with curl).
- **0.19.2: the home path itself.** 0.18.1 moved norns' home to `/tmp/norns-home` to get rid of the plugin
  folder's spaces and `-`, but that name has a `-` too. nb (the voice library) finds its own folder with
  `source:match("@?" .. _path.code .. "(.*/)")`, which fails with any pattern character in the path, so **9 scripts
  failed to load on the MPC from 0.18.1 to 0.19.1**: arcologies, dreamsequence, hs010, mosaic, muses, n.kria,
  scholastic, tetra, thorns (the desktop audits used hyphen-free paths and missed it; owner's report: hs010 "load
  fail"). Now `/tmp/nornshome`, checked at compile time; the audit runs under that exact path:
  `analysis/bundle-audit-2026-11-18-0.19.2.tsv`, 144 of 146 clean (circles, pitfalls as above).
- 0.19.1 leaves nc01-drone out again (owner's request while in development; `bundle-full.txt` keeps the line,
  commented, and its buffer size).

## Bundle audit (2026-11-18, norns plugin 0.18.1)

Every bundled script run in nornsrt-cli under a dash-free home (as on the MPC from 0.18.1), counting load
failures (`### SCRIPT ERROR`), which earlier runs had not counted: `analysis/bundle-audit-2026-11-18.tsv`.
Fixed by the runtime: arcologies ('-' in the home path broke nb's Lua pattern), abacus (io.popen returned nil),
plonky (cjson). Removed from the bundle: amenbreak, o-o-o, zxcvbn, graintopia, tapedeck, faeng, tunnels'
passersby-tnl (their own SuperCollider engines). Still failing (16 folders): missing git submodules or sibling
repos (nb: hs010, metronome, midiplayer, mosaic, n.kria, tetra, thorns; nest: wrms; rxi-json: tambla; nornsLib:
taweeet; kolor: tmi; luaunit: forge), missing assets from the Lua-only clones (3d, tulpamancer; abacus has no
starter sounds), script errors at start-up (folio, nc01-drone/three-eyes, pitfalls, skylines, u/REF); circles
errors while running. The owner's removal checklist (a private page) (marks
collection).


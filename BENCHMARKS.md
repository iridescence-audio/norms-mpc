# Benchmarks

Percentages are of one core in real time (CPU time ÷ audio time). Sections 1–3 are **desktop** measurements (Intel
Core i7-4770HQ, 2.2 GHz Haswell, macOS, clang -O2 `-ffp-contract=off`). **Section 0 is the MPC Live II**, and where
the two disagree the device wins: several desktop ratios did not carry over (see 0.3).

## 0. MPC Live II (Cortex-A17, MPC OS 3.10.1), 2026-11-17 — ROADMAP H1 / DEVICE-PLAN Gate A

Method: armv7 binaries from `poc/device-bench/build_arm.sh` (SDK zig 0.17.1, `-O2 -ffp-contract=off`, Cortex-A17),
copied to `/tmp`, SHA-256 verified on the device, run with `taskset 2` (one core) while MPC was running but idle
(no project playing; ~97 % CPU idle before the runs; an earlier attempt was postponed because another session was
scanning the drives), then deleted. Raw output: `poc/device-bench/results-softcut.txt`, `results-crone.txt`.

### 0.1 softcut-lib voices alone (unmodified `14241f2`)

| Scenario (44.1 kHz) | block 32 | block 128 | block 512 | per voice (128) | 48 kHz, block 128 |
|---|---|---|---|---|---|
| idle: 6 voices enabled, stopped | 3.88 % | 3.83 % | 3.82 % | 0.64 % | 4.16 % |
| play, 1 voice | 1.32 % | 1.31 % | 1.31 % | 1.31 % | 1.43 % |
| play, 6 voices | 8.23 % | 8.17 % | 8.11 % | 1.36 % | 8.88 % |
| play + rec, 2 voices (Cranes-like) | 4.11 % | 4.08 % | 4.07 % | 2.04 % | 4.44 % |
| play + rec, 6 voices | 13.02 % | 12.91 % | 12.86 % | 2.15 % | 14.06 % |
| play + rec + rate/cut modulation, 6 voices | 13.17 % | 12.90 % | 12.84 % | 2.15 % | 14.03 % |

### 0.2 crone's SoftcutClient (norns 3.x host code, play + rec, stereo input matrix, one feedback path)

| Variant (44.1 kHz) | 1 voice | 2 voices | 6 voices | per voice (6) |
|---|---|---|---|---|
| as is, 1 ms phase-poll thread on the same core, block 128 | 2.62 % | 5.58 % | 18.91 % | 3.15 % |
| as is, no poll thread, block 128 | 2.54 % | 5.43 % | 18.33 % | 3.06 % |
| `panMixEpFrom` by reference, no poll, block 128 | 2.50 % | 5.33 % | 18.06 % | 3.01 % |
| by reference, no poll, block 32 | 2.55 % | 5.44 % | 18.33 % | 3.06 % |
| by reference, poll thread free to use other cores, block 128 | 2.50 % | 5.33 % | 18.10 % | 3.02 % |

### 0.2b The M1 plugin itself (`monome - VST - softcut` 0.1.0, arm32 `.so`), 2026-11-18

`vstbench-arm32` (mpc looper `tools/vstbench`: loads the `.so` as MPC does; 48 kHz, 256-frame blocks), `taskset 2`,
20 s each; raw: `poc/device-bench/results-softcut-plugin.txt`.

| Case | Mean | Peak block | Set-up |
|---|---|---|---|
| 2 voices recording + overdubbing, music-like input | **5.47 %** | 9.1 % | 46 ms |
| 2 voices playing, music-like input | 3.62 % | 6.8 % | 45 ms |
| inserted, silence (voices playing) | 3.60 % | 8.9 % | 44 ms |

Consistent with §0.2 (crone host, 2 voices, 5.3 % at 44.1 kHz). The set-up time is mostly the 32 MB buffer
allocation. An instance never sleeps yet: softcut voices run whether or not there is input.

### 0.2c The whole runtime (`nornsrt-cli`, armv7, from `/tmp`), 2026-11-18

Original norns `lua/` on Lua 5.3.6, native `_norns`, cutd; offline and deterministic (control steps interleaved
with 128-frame blocks at 44.1 kHz), `taskset 2`; raw: `poc/device-bench/results-nornsrt-cli.txt`.

| Script (input, events) | boot + load | audio | control (Lua) | Lua errors |
|---|---|---|---|---|
| Cranes (live input, K2 record / K2 loop, E3, K3) | 131–132 ms | 5.45–5.49 % | 0.12–0.13 % | 0 |
| softcut-studies 1-basics (file loop) | 142 ms | 2.22–2.27 % | 0.07 % | 0 |
| softcut-studies 6-routing (live input) | 142 ms | 4.66 % | 0.09 % | 0 |
| oooooo (live input, K1-hold + K3 arms, records on an onset; 31 onsets) | 177 ms | 6.06 % | 2.33 % | 0 |

The Lua side is cheap except for scripts that run fast LFO clocks (oooooo: six loops' LFOs on `clock.sync` at
1/24 beat). Boot (norns core + script + init) fits comfortably in an instance's creation.

### 0.2d The norns plugin (`monome - VST - norns` 0.1.0, Cranes loaded), 2026-11-18

`vstbench-arm32`, 48 kHz / 256-frame blocks, music-like input (`fx`) or silence (`idle`); `VST_PACE=5` counts every
thread of the process (audio + Lua control thread + disk worker) over 25 s after a 5 s settle; raw:
`poc/device-bench/results-norns-plugin.txt`.

| Case | Whole process (all threads) | Audio thread | Peak block |
|---|---|---|---|
| first build | 8.29 % | 5.79 % | **205.6 %** |
| + buffer pages pre-touched, control thread at nice 5 | 8.77 % | 5.88 % | 149.2 % |
| **+ softcut `TestBuffers` stubbed (final)**, unpinned | **8.75 %** | **5.83 %** | **12.7 %** |
| final, pinned to one core | 8.31 % | 5.70 % | 7.7 % |
| final, idle (silence; Cranes' voices still run) | 7.55 % | 5.79 % | 17.3 % |
| **0.1.1** (calloc'd client, screen rasteriser linked and drawing Cranes' redraws), unpinned | 8.78 % | 5.86 % | 19.1 % |
| **0.2.0, Screen on**, a browser on the Mac streaming over Wi-Fi | 9.05 % | 5.84 % | 13.9 % |
| **0.5.0, oooooo** (6 loops, LFO clocks, runtime with 2 × 2^24-frame buffers = 128 MB) | 14.32 % | 5.75 % | 29.7 % |

oooooo's extra cost over Cranes is the control thread (its LFOs on `clock.sync` and the screen), not audio.

### 0.2f scsynth (SuperCollider 3.14.0, core UGens) from /tmp, 2026-11-18

`src/scsynth/test/polyperc_test`: PolyPerc (norns' engine SynthDef), a note every 250 ms, release 1.2 s, 20 s at
44.1 kHz, 128-frame host blocks, scsynth blocks of 32.

| Case | CPU (one core) | Slowest block |
|---|---|---|
| Live II, pinned (`taskset 2`), unpaced | 3.51 % | 0.43 ms |
| Live II, unpinned, paced in real time | 4.33 % | 0.87 ms |
| Mac (Haswell), unpaced | 0.75 % | 0.06 ms |

MollyThePoly (`nornsrt-cli` ARM32 from /tmp, molly_the_poly.lua, 10 s, 48 kHz, 128-frame blocks, pinned; includes
softcut and the runtime):

| Case | audio (one core) | control |
|---|---|---|
| 1 voice at a time | 10.7 % | 2.6 % |
| 10 voices held (the engine's maximum), scsynth -O2 | 46.7–48.1 % | 4.2 % |
| 10 voices held, scsynth -O2 + NOVA_SIMD + -fno-math-errno (shipped) | 42.0–42.9 % | 4.2 % |

norns reverb + compressor (crone effects, plugin 0.15.0; ARM32 CLI from /tmp, 10 s, 48 kHz, 128-frame blocks,
pinned, input + keys; reverb on as norns defaults, compressor off):

| Script | audio before | audio with the effects |
|---|---|---|
| cranes | 6.38 % | 8.83 % |
| mlre | 20.44 % | 22.99 % |
| awake | 9.7 % (0.13.0) | 12.76 % |

### 0.2e Screen drawing (control thread), 2026-11-18

Share of real time spent in Lua + drawing (`nornsrt-cli`, 10 s, input, K/E events, `--seed 1`), desktop Haswell,
before/after restricting each fill to its bounding box (output identical: same FNV hash over every published frame):

| Script | frames | before | after |
|---|---|---|---|
| Reels (tape reels animated) | 600 | 12.3 % | 1.9 % |
| oooooo (six loop circles) | 200 | 3.3 % | 1.4 % |
| Barcode | 42 | 0.61 % | 0.11 % |
| Tunnels | 101 | 0.32 % | 0.16 % |

On the Live II (ARM CLI, oooooo, real time with the companion streaming): control 4.75 % of real time (2.33 %
before the screen was drawn at all), audio 5.01 %.

The spikes were real audio-thread work, found by timing thread CPU per block on the desktop: norns' `cut_reset`
(boot and every script load) runs `Voice::reset()` for 6 voices, which zeroed softcut's unused **`TestBuffers`
debug buffers: 3 MB per voice, 18.9 MB per instance** — and recomputed the fade tables 6 times per voice. Both are
fixed in `src/softcut-lib` with output bit-identical to upstream (desktop: slowest block 1 722 → 217 µs CPU).

### 0.3 What the device says

- **Budget**: unmodified softcut costs ~2.15 % of an A17 core per recording voice (3.8× the Haswell figure);
  crone's host adds ~40 % on top: **Cranes' 2 voices ≈ 5.3 %, 6 voices ≈ 18 % of one core per instance**. The
  handbook's target is "a few percent per instance"; the optimisation list in §4 is needed for 6-voice scripts.
- **Block size hardly matters** (32 vs 512 within 1–2 %): per-sample work dominates.
- **48 kHz costs ~9 % more** per second, as expected; no reason for strict-48 kHz processing on cost grounds alone.
- **Stopped voices still cost 0.64 % each** (filters + per-sample phase update): skipping idle voices is worth having.
- **The desktop findings about crone did not transfer**: the 1 ms phase-poll thread costs ~3 % here (pinned to the
  same core) and nothing measurable when it may run elsewhere, against 2× on the desktop; passing the bus by reference
  saves ~1.5 %, against 23 % on the desktop. Haswell effects (hyper-threading, turbo, cache-line contention) inflated
  both. Per-block phase publication is still the cleaner design (no 1 kHz thread per instance), but it is no longer a
  performance argument.

## 1. softcut-lib voices alone (`bench/softcut_bench.cpp`)

Unmodified softcut-lib `14241f2`, `Softcut<6>` in zeroed memory, 2^22-frame buffers, block 128, 20 s per scenario,
white-noise input. Excludes all host mixing.

| Scenario | 44.1 kHz | 48 kHz |
|---|---|---|
| idle: 6 voices enabled, stopped | 0.97 % (0.16 %/voice) | 1.06 % |
| play, 1 voice | 0.49 % | 0.45 % |
| play, 6 voices | 2.59 % (0.43 %/voice) | 2.50 % |
| play + rec (overdub), 2 voices (Cranes-like) | 1.04 % | 1.53 % |
| play + rec, 6 voices | 3.41 % (0.57 %/voice) | 4.04 % |
| play + rec + rate/cut modulation, 6 voices | 3.87 % | 3.67 % |

- A **stopped** voice still costs ~30–40 % of a playing one (filters and per-sample phase update run regardless).
- 44.1 vs 48 kHz differ within run-to-run noise per sample; per second 48 kHz costs ~9 % more by construction.
- `bench/build_bench.sh arm` builds the same benchmark for armv7 (SDK zig 0.17.1, glibc 2.31, Cortex-A17); not run.

## 2. crone's SoftcutClient (`poc/crone-host`)

The norns 3.x host code itself: command queue, stereo ADC → voice input matrix with `LogRamp`s, voice→voice
feedback ramps, equal-power pan to stereo. All voices play + record, one feedback path, block 128, 44.1 kHz.

| Variant | 1 voice | 2 voices | 6 voices |
|---|---|---|---|
| crone as is, 1 ms phase-poll thread running | 1.90 % | 6.20 % | 20.27 % |
| `panMixEpFrom` by reference (output identical) | 2.15 % | 4.70 % | 15.62 % |
| same, no phase-poll thread | 1.40 % | 2.61 % | 8.04 % |

Findings (desktop; **see §0.3: on the A17 the first two were small**):
- the 1 ms `CronePoll` thread doubled audio-thread cost on this machine (A17: ~3 %);
- `Bus::panMixEpFrom` copies an 8 KB bus by value per voice per block and calls `cosf`+`sinf` per sample per voice;
- what remains (≈1.3 %/voice vs 0.57 %/voice bare) is crone's mixing: per-sample ramps on every input and feedback
  path, even at zero gain. Candidates: skip converged zero-gain ramps, per-block pan gains while the pan ramp is idle.
  Each optimisation must keep output bit-identical (replay test).

## 3. Lua control side (`poc/lua-boot`, stock Lua 5.3.6)

| Measurement | Result |
|---|---|
| boot norns `lua/` (config, core modules, menu, startup) + load and init Cranes | 0.09 s wall, 3.2 MB peak RSS (whole process) |
| 60 virtual seconds of Cranes control (100 Hz + 30 Hz metros, clocks, screen calls) | 0.06 s CPU ≈ 0.1 % of a core |
| catalogue sweep: 332 scripts × (boot + load + 8 virtual s) | ~6 min total including process start-up |

The control side looks cheap; the A17 and real `screen_*` rendering will raise it (ROADMAP H2).

## 4. Optimisation candidates (all must stay bit-exact unless stated)

| Candidate | Source | Expected |
|---|---|---|
| ssp `sfct-perf.patch`: no `std::function`, `setRate` only on change, no `sinf` at fade 0/1, skip silent head | ssp `external/softcut-lib/patches` | −21 % on x86, ~−50 % per voice on A17 (ssp's readout) |
| quantised phase computed once per block | this project | removes a double division + atomic store per sample |
| crone pan by reference; per-block pan gains when the ramp is idle | PoC 2 | −23 % measured (by-ref only) |
| skip zero-gain, converged input/feedback ramps | PoC 2 | large at 6 voices (36 feedback ramps) |
| skip SVFs when mix = 0 | ssp notes | ~−12 %, **not** bit-exact (stale filter state on resume) |

## 5. Next device measurements (ROADMAP H1–H3, M1–M3)

- Done: §0 (means only). Next: per-block p99/worst, and the ssp perf patch on the A17.
- For plugin builds: `vstbench-arm32` with `VST_PACE` (threads counted via `getrusage`), alongside an ordinary MPC
  project to see the real headroom (MPC idles at ~12 % on its own meter).
- Memory: RSS before/after instance creation with 2^22/2^23/2^24 buffers, 1–4 instances.
- Long runs: 1 h recording loop; 1 000 × create/destroy; script switching; failing scripts.

## 6. Reference points from other projects on the same CPU family

| Project | Number | Source |
|---|---|---|
| ssp `sfct`, 8 softcut voices on a Cortex-A17 (Percussa SSP) | ~10 % average, ~20 % peak (module's DSP readout) | ssp `docs/dev/sfct.md` |
| MPC Live II plugins | Micro-Shift 1.25 %, Braids 1.4 %, PlateauXXL 4.6 %, Clif Tape 8.6 % | MPC-PLATFORM-HANDBOOK.md §8 |
| Display Probe (host_sim, desktop) | 0.01 % average (pass-through) | `poc/display-probe` |

## 7. Organelle patches (libpd 0.56.5) on the Live II, 2026-11-19

`src/organelle/build_cli_arm.sh` (orgrt-cli, arm32, -O2), 10 s offline per patch, a quiet 220 Hz input, knobs moved,
a chord and single keys played; pinned to core 1 (`taskset 2`); share of one core spent in `Runtime::process`
(Pd's DSP and messages). All with 0 Pd errors. Files copied to `/tmp/lx-orgbench` and deleted after.

| Patch | % of one core |
|---|---|
| Synthesizers/Basic Poly | 17.2 |
| Synthesizers/Rhodey | 7.8 |
| Synthesizers/CZZ-Multi | 22.9 |
| Synthesizers/Zone | 7.4 |
| Synthesizers/Arp-III (AAARRRPPP) | 3.1 |
| Effects/Granular Freezer | 24.9 |
| Effects/Vocoder RL | 6.6 |
| Effects/Quilt | 3.9 |
| Samplers/Nori Grains | 20.6 |
| Samplers/Phase Vocoder | 6.8 |
| Samplers/Segmenti | 9.4 |
| Hybrids/1008 | 14.7 |

The installed plugin (`organelle-arm32.so`, vstbench `fx`, VST_PACE=4, 10 s): Basic Poly loaded, no notes:
whole process 20.7 % of one core (audio thread 17.4 %; the control thread, MIDI polling and the 1 ms loop ~3 %).

All 108 official patches, the same way (6 s each, five batches in `/tmp/lx-orgcat`, deleted after), 2026-11-19 07:25:
no crashes; mean 9.4 % of one core; heaviest Synthesizers/KS_Strings 44.9, Namesake 39.6, Samplers/Loop Jam Rec 26.7,
Synthesizers/FunFX 25.8, CA Additive 25.5, Drummy 25.2. Pd errors as on the desktop, plus Transient Segmenti (a
folder named in another case; fixed in plugin 0.1.2, see DEVICE-PLAN).

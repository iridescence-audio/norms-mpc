# Organelle patches on the MPC Live II: feasibility (2026-11-18)

Question: what would it take to run Critter & Guitari Organelle patches on the Live II, reusing the norns port, and
is it practical given the different hardware? Desk research and source reading only; nothing has been built or run.
Evidence tags as in RESEARCH.md: **[src]** read in source, **[web]** stated by a project page, **[assumption]**.

## 0. Status (2026-11-19, overnight build)

**Built and installed on the Live II: `Critter and Guitari - VST - Organelle` 0.1.2** (personal use), following
§1a as a separate plugin (owner's choice over Option A in §5). Not yet played inside the MPC app: the hands-on
checklist is in DEVICE-PLAN.md ("Organelle 0.1.2").

| Piece | Where | State |
|---|---|---|
| libpd 0.56.5 (MPC 3 CE's pins and flags), no dlopen, path mapping, numeric array names, folders made on write | `src/pdlib/build.sh` | desktop, arm32, arm64 |
| Runtime: one Pd instance per patch running C&G's mother.pd + main.pd; the mother program's part (OLED via C&G's OledScreen, knobs, keys, aux, encoder, footswitch, LED, MIDI in) | `src/organelle/orgrt.*`, `oled/`, `mother/make_mother.py` | 100 of 108 official patches run cleanly on the desktop (`tools/catalogue.sh`); all 108 run on the Live II without crashing |
| Built-in externals: routeOSC, abl_link~ (follows the MPC's tempo and position), clockfix (rebuilt from the binary's behaviour), clocker family, moog~, folder_list, midifile, waveplayer~, freeverb~ (public-domain Freeverb), tanh~, pvu~, shell and else/dir stand-ins, pd~ (a second Pd instance) + stdout | `src/organelle/externals/` | |
| Plugin: effect, Volume, Knob 1-4 on Q-Links 1-4, Patch, Encoder/Push/Aux/Foot, MIDI (DIN/USB inputs direct, plus "Organelle A/B/..." ports for MIDI tracks), patch menu on the OLED, project state (patch by name, port letter) | `src/plugins/organelle/` | host_sim PASS 20/0/0; on the device (outside the app) loads Basic Poly with 0 Pd errors |
| SURFACE page: the panel of the mockup (OLED 4x, knob tiles, < PUSH >, LED, FOOT, PATCHES, INFO, AUX + 24 keys, multi-touch) | `src/orgsurface/` | rendered on the desktop; on the device only from tomorrow's test |
| Browser page (Screen switch): the norns companion page; K1 aux, K2 push, K3 foot, E1 encoder, grid rows 7-8 the keys | `src/companion` (unchanged) | |

Measured on the Live II (BENCHMARKS.md §7): 3-25 % of one core per patch; the plugin with Basic Poly ~21 %.

Open: the 8 patches outside the CHECKED list (DEVICE-PLAN item 8); patches' MIDI out is dropped; files patches write
into their own folder are replaced by a plugin update (use `/usbdrive` paths = MPC Documents/Organelle); the
desktop check plays each patch for 6 s, so problems that need longer playing or the aux pages are not caught.

## 1. Answer in short

**Yes, and it is a much smaller job than norns was.** An Organelle patch is a Pure Data patch that talks to the
hardware only through a small, fixed interface (about 25 Pd send/receive names and about 30 OSC addresses). The
hard parts of the norns port (softcut, Lua shims, clock, engines) have no counterpart here. What's needed:

1. **libpd** inside the plugin. Someone has already built it for the Live II: MPC 3 CE ships Pd 0.56.5 through
   libpd as an MPC plugin, multi-instance, with a recipe we can copy (§3.1).
2. **A replacement for "mother"**: C&G's own `mother.pd` (BSD-3) plus a small C++ host that receives the patch's
   OLED and LED commands. C&G's `OledScreen.cpp`, fonts and OSC dispatch (also BSD-3) can be reused as they are.
3. **The front end we already have**: screen on the MPC display (SURFACE overlay) and in the browser (companion),
   Q-Links, multi-touch, MIDI through ALSA ports, project state, the patch list. All of it is in the norns plugin.

Hardware fit is better than norns: the Live II's **four physical Q-Links are the Organelle's four knobs** (both
absolute 0-1), the 44.1 kHz rate is the Organelle's own rate, and the 128×64 OLED is the size of norns' screen. Only
the 24-note keyboard needs a substitute: touch keys on the surface, plus MIDI keyboards (§1a).

## 1a. Design decision (owner, 2026-11-18)

**One effect plugin whose SURFACE page is the instrument.** The Organelle is designed as one self-contained
instrument: load a patch, read its screen, play its knobs and keys, feed its line input. The port keeps that rather
than spreading the instrument over MPC tracks and routing.

- **Form:** an effect on an audio track, so audio-input patches work as designed (58 of the 108 official patches
  read the input, and every one of those also reads the keys). No instrument variant for now.
- **The SURFACE page is the Organelle** (mockup, 1280×628 content area): the OLED at 4× (512×256) top left; four
  knob read-outs turned by **Q-Links 1-4**; encoder ‹ push ›, LED, footswitch, Patches and Help on the right; **24
  touch keys plus aux** across the full width (about 78 px per white key), every finger tracked separately, so aux +
  key combinations and held keys work. Volume is the plugin's Level on the next Q-Link bank.
- **Three ways to play, in order:**
  1. the touch keys (always there, nothing to route);
  2. a **MIDI or USB keyboard plugged into the MPC**, read by the plugin directly (as norns lists hardware ports),
     with no MIDI track: how an Organelle takes a USB keyboard;
  3. an **optional MIDI track routed to the plugin**, only when the notes themselves should be recorded or sequenced
     by the MPC. Verified by the owner on 2026-11-18 with norns + molly_the_poly: a MIDI track can choose the plugin's
     port as its output and plays it.
- **Recording:** the audio is recorded like any MPC track. MIDI is recorded only via option 3.
- **Known differences from the hardware:** touch keys have no feel (option 2 covers expressive playing; Organelle
  keys have no velocity either); the keys and Q-Link mapping exist only while the SURFACE page is on screen; one
  instance owns the surface at a time.
- **Dropped for now:** the instrument variant, an audio send/bus plugin into an instrument, physical pads as buttons
  (the MPC holds its controller port; RESEARCH §13.2).
- **To fix first (found in the same test):** with two instances, MPC's output list shows "norns" and "norns (2)" and
  nothing says which is which. Name each instance's port (e.g. a letter saved with the project and shown in Status).
- **Still unchecked for option 3:** notes in a bounce/export rendered faster than real time, and the MIDI track's
  routing surviving a project reload.

## 2. Prior art: what others have done

| Project | What it is | Useful to us |
|---|---|---|
| **[MPC 3 CE](https://github.com/zsoltf/mpc-3-ce)** (zsoltf, MIT, active: v0.4.5 on 2026-11-11) | Patched MPC firmware for the **Live II** (3.10.0 Gen1) with Pd 0.56.5 via libpd as MPC plugins ("Pd Sketch Synth/FX"), plus a touch patch editor | **Yes, most of all.** Proves libpd runs as a plugin on this CPU and OS. Its `vst2/pd-engine` gives a pinned Pd/libpd, the build flags, multi-instance `t_pdinstance` use and a fix that keeps libpd from replacing MPC's SIGFPE handler **[src]**. The firmware patch, editor and Docker build are not needed: we stay on stock firmware with the SDK |
| **[MPC-PD-LAB](https://github.com/carballocba/MPC-PD-LAB)** (MPC One Gen1, no licence shown) | libpd in a VST2 through sd88me's int16 wrapper; one 350 ms delay; not tested on hardware **[web]** | Little: single instance, 128-frame blocks only, int16. Confirms the idea, nothing more |
| **[NornsMother](https://github.com/oxbown/NornsMother)** (oxbown, BSD, last commit 2020-05) | Organelle patches on norns: a modified `mother.pd` and externals, run by TheTechnobear's **Sidekick** with Pd as a separate process | The **control mapping** for a norns-like surface (aux = K1, knobs = encoders, volume and menu encoder on K3 combos, notes from a MIDI keyboard). Its code needs Sidekick, JACK and a Pd process, so it does not carry over. Supports patches for **OS ≤ 2.1** only **[web]** |
| **Zynthian Organelle widget** ([blog, 2025-06](https://blog.zynthian.org/2025/06/organelle-emulation/), [forum](https://discourse.zynthian.org/t/puredata-organelle-patches-in-zynthian/10995)) | OLED/LED widget in Zynthian's UI, an `organelle_mother` Pd patch, rebuilt externals; Pd as a JACK process | Lessons: 4 knobs map to 4 encoders cleanly; **multi-page patches (aux + key to change screen)** were the hard part on a box without an aux button; tempo-synced patches needed the `clocker`/`abl_link~` externals rebuilt **[web]**. Repository not linked from the pages |
| **[organelle-emulator](https://github.com/bembidiona/organelle-emulator)** (2021, no licence) | Desktop: pygame OLED + Pd mother (MOM) over OSC; multi-page works **[web]** | A reference for multi-page handling; needs `versioncheck` bypassed |
| Desktop Mother / [another mother](https://patchstorage.com/another-mother/) (Patchstorage) | Vanilla-Pd mother patches for laptops, sliders as knobs | Shows the interface is small enough to fake in pure Pd |
| **[Orac](https://github.com/TheTechnobear/Orac)** / Sidekick / [NuiLite](https://github.com/TheTechnobear/NuiLite) (TheTechnobear) | Pd modular for Organelle, Pi, norns; Sidekick switches apps on norns | Not needed for patches. Orac itself is an Organelle patch, so it would run if its MEC externals were built (later, optional) |
| [plugdata](https://github.com/plugdata-team/plugdata) / Camomile | Pd as desktop plugins (JUCE) | No: they need an editor window the MPC never opens, and plugdata is far too heavy for the A17. Its bundled ELSE/cyclone builds are a source if a patch needs them |

Nobody has run Organelle patches on an MPC. Nobody has used libpd as a plugin on **stock** Live II firmware either,
but MPC 3 CE's plugins are ordinary in-process plugins, and our SDK plugins already do everything else needed.

## 3. What has to be built

### 3.1 libpd for the plugin (reuse MPC 3 CE's recipe)

From `vst2/pd-engine/build-in-container.sh` and `engine.c` **[src]**:

- Pure Data `f009fd8` (0.56.5) + libpd `ba0dc63`, `make libs/libpd.a MULTI=true UTIL=false EXTRA=false`.
- Flags `-DPDINSTANCE -DPDTHREADS -DLIBPD_EMBED_NO_SIGNALS -fvisibility=hidden`, `-march=armv7-a -mfpu=vfpv3-d16
  -mfloat-abi=hard`. Their 11-line `libpd-embed.patch` stops `libpd_init` from setting SIGFPE to ignored for the
  whole MPC process. Take it.
- One `t_pdinstance` per plugin instance; `libpd_set_instance` before every call; `libpd_process_float` in 64-frame
  ticks, MIDI events rounded to the next tick.
- Port the build to the SDK's zig toolchain (we don't need their Docker). Pd is plain C99 with few dependencies
  [assumption: builds cleanly with zig cc; check first].

MPC block sizes (32-512) are not always multiples of 64. A 64-frame FIFO handles that, adding 1.45 ms latency.

### 3.2 Mother replacement

How the real thing works **[src: Organelle_OS `main.cpp`, `MainMenu.cpp`, `fw_dir/mother.pd`]**: the C++ `mother`
program reads the panel, draws the OLED and runs the menu. It starts `pd -rt -nogui mother.pd main.pd`, and the two
talk OSC over UDP (4000 to Pd, 4001 from Pd). Inside Pd, `mother.pd` turns OSC into plain sends the patch uses:

- to the patch: `knob1..4`, `vol`, `notes` (and `notesRaw`), `aux`, `fs`, `exp`, `enc`, `encbut`, `midiCh`…, audio
  on `r~ inL/inR`;
- from the patch: `catch~ outL/outR`, `screenLine1..5`, `led`, and `oscOut`. Graphics patches send `/oled/gClear`,
  `gLine`, `gPrintln`, `gWaveform`, `gFlip`… to mother through `oscOut`.

In the plugin:

- Keep `mother.pd` and replace only its network objects (`udpsend`/`udpreceive`, `packOSC`/`unpackOSC`/`routeOSC`)
  with `[s]`/`[r]` that libpd hooks bind to. Desktop Mother, NornsMother and Zynthian all did a version of this.
- Port C&G's `OledScreen.cpp` (743 lines, BSD-3) and fonts unchanged, and the `/oled/*`, `/led`, `/knobs/set` and
  `/oled/setscreen` handlers from `main.cpp`. Render into the 128×64 buffer the norns screen pipeline already sends
  to the overlay and companion (1-bit OLED as levels 0/15).
- From `MainMenu.cpp`, port only the patch-facing parts: the patch list, the aux screen (`/oled/aux/*`), the
  patch's own submenu (`enableSubMenu`), and save/recall state. WiFi, USB and the other system pages are dropped.

### 3.3 Externals

Of the 108 official patches ([Organelle_Patches](https://github.com/critterandguitari/Organelle_Patches)):
**76 use `abl_link~` or `clocker`** (tempo), 36 include binary `.pd_linux` files (mostly `abl_link~`), and a few use
`freeverb~`, `moog~`, `folder_list`, `strippath`, `midifile`. Build them from source into the plugin as built-ins
(Pd's `*_setup()` called at init) instead of loading the patches' own armhf binaries into MPC's root process:

- `clocker` and friends from C&G's [Organelle_pd_extra](https://github.com/critterandguitari/Organelle_pd_extra)
  and [owenosborn/clocker](https://github.com/owenosborn/clocker);
- `abl_link~`: a small stand-in that follows the **MPC transport** (we already read tempo and position every
  block) rather than real Ableton Link on the LAN. Patches then lock to the MPC tempo, which is more useful here;
- the rest from their published sources (freeverb~ and moog~ are old pd-extended objects).

Some community patches use cyclone or ELSE objects. Add those libraries only if the catalogue run (§5, P4) shows they
matter.

### 3.4 Front end (mostly reuse)

| Organelle | Live II | State |
|---|---|---|
| Knobs 1-4 (absolute) | **Q-Links 1-4**, as four new automatable host parameters | New params + skin page |
| Volume | the plugin's Level parameter | Exists |
| Encoder turn / push | Q-Link (relative, the E1-E3 method) + touch button | Exists in norns |
| Aux button, LED | touch button; LED drawn on the surface | Small |
| 24 keys + aux key | touch keys on the surface (multi-touch already tracked per finger); MIDI/USB keyboards read directly; optional MIDI track for sequencing (§1a) | Layout new; MIDI exists |
| Footswitch, expression | MIDI CC 64 / an expression CC (mother already reads MIDI); touch button | Small |
| OLED 128×64 | SURFACE overlay on the MPC display; companion page in a browser | Exists |
| Line/mic in | effect plugin on an audio track (58 of 108 patches use input) | Same as norns |
| Patch browser | the SCRIPTS picker | Exists |
| Saved state | patch name + knob values + Pd's saveState in the project chunk | Pattern exists |

Organelle keys send fixed velocity; pads and MIDI give real velocity, which patches accept as MIDI notes.

## 4. Practical issues and risks

1. **Blocking file I/O on the audio thread (the main design risk).** In libpd, Pd's messages run inside
   `process`. `soundfiler` (67 of 108 patches), `text`/`textfile` and folder listings read the disk in Pd's message
   domain, so a sampler loading a file would stall **MPC's** audio worker, not just the patch. On the Organelle Pd
   is its own process, so a stall only hurts the patch. Options:
   (a) run Pd on the audio thread as MPC 3 CE does: simplest, lowest latency, glitch risk while samples load;
   (b) run each instance's Pd on its own thread feeding a ring buffer (the JV-880 pattern, handbook §7): isolates
   MPC, costs one host block of latency and a little more code. **Start with (a), measure with sampler patches, and
   switch to (b) if they glitch.** Leave room for (b) in the API from day one.
2. **CPU.** Pd processes each patch on one core. Organelle M runs on a CM3 (A53, 1.2 GHz) and Organelle S2/4 on a
   CM4 (A72, 1.5 GHz) **[src: Organelle_OS README]**; the original Organelle on a quad Cortex-A9 **[assumption]**. The A17 at 1.6 GHz should handle patches written for the first two.
   Heavy S2-era patches may not fit, and each instance shares the MPC's audio workers. Unmeasured: P1 below
   benchmarks this before any plugin work.
3. **One overlay owner per process.** The SURFACE overlay assumes one owner. A separate Organelle plugin `.so` next
   to norns in the same project would need cross-library coordination (both would claim plane 38). Option A in §5
   avoids this.
4. **Patch-side shell calls.** 187 files send to `oscOut`, mostly OLED. A few patches call system scripts (save to
   USB, reboot). Drop unknown commands and map the save path to MPC Documents, as norns' shell stand-in does.
5. **Patch generations.** NornsMother supports OS ≤ 2.1 only. Current patches (OS 4/5: graphics, submenus, new
   screens) need the current `mother.pd`. Because we reuse C&G's own current files, older and newer patches both
   work. `versioncheck.pd` can report the version we emulate.
6. **Non-Pd patches** (`main.scd` SuperCollider, `main.py` Python, `run.sh`, ChucK/Csound on newer units) are out of
   scope: no sclang or Python in the MPC process. They are a small share of patches **[assumption: count on
   Patchstorage during P4]**.
7. **Naming.** "Organelle" is C&G's trademark. Under the handbook's rule this is a personal-use build and must not be
   published under that name.

## 5. Plan that minimises new code

**Option A (recommended): Organelle patches as a second backend in the existing norns plugin.** The SCRIPTS list
gets an ORGANELLE section. Picking a patch boots a Pd instance instead of the Lua VM, behind the same frontend. Reused
unchanged: plugin shell, install flow, Level/Mix, SURFACE overlay and picker, companion page, MIDI ports, TAPE,
project-chunk machinery, `mpc_remote.py` deployment. New: the Pd backend, the mother bridge, four knob parameters on
a new skin page, and the Organelle layout on the surface (§1a), which the overlay shows instead of the norns layout
while a patch is loaded. Whether the Organelle later becomes its own plugin in MPC's browser is still open.

**Option B: a separate "Organelle" plugin** sharing `overlay/`, `companion/`, `alsamidi/` and the screen pipeline.
Cleaner identity and skin, but it needs a frontend fork (`Norns.cpp` is 964 lines), its own skin, and the
plane-ownership fix (§4.3). Worth it only once A has shown the patches are worth playing.

Phases (each ends in something testable):

| | Step | Done when |
|---|---|---|
| P0 | libpd built with the SDK toolchain on the Mac; mother bridge + OledScreen port; desktop CLI that runs a patch with scripted knobs and notes and writes WAV + OLED PNGs | 10 official patches (synth, sampler, effect, graphics, multi-page) render on the Mac with no Pd errors |
| P1 | Device benchmark from `/tmp` under the standing exception (Gate A style): libpd + 5 patches, pinned core | CPU per patch known; go/no-go on the A17 |
| P2 | Pd backend in the norns plugin (Option A), knobs on Q-Links, OLED on companion and SURFACE, Organelle surface layout (touch keys, aux, encoder), MIDI keyboards direct, per-instance port names | Plays a synth patch from the touch keys and a plugged-in keyboard, and an audio-in patch on a track's input |
| P3 | `abl_link~` stand-in following MPC transport, `clocker`, other externals; MIDI-track bounce and reload checks | Tempo-synced and multi-page patches work |
| P4 | Catalogue run: all 108 official patches plus a Patchstorage sample through the CLI, like `bundle-catalog.txt` | A compatibility list; a decision on cyclone/ELSE and option (b) threading |

Compared with norns, P0-P2 are where most of the work is, and nearly all of it is integration of code that already
exists (libpd, C&G's mother files, our front end), not new DSP or shims.

## 6. Sources

- Organelle OS: https://github.com/critterandguitari/Organelle_OS (BSD-3; `main.cpp`, `MainMenu.cpp`,
  `OledScreen.cpp`, `fw_dir/mother.pd`, `fw_dir/mother.scd`; version 5.1 at time of reading)
- Organelle patches: https://github.com/critterandguitari/Organelle_Patches (108 `main.pd`; per-patch licences)
- Organelle programming docs: http://docs.critterandguitari.com/Organelle/organelle_programming/
- MPC 3 CE: https://github.com/zsoltf/mpc-3-ce (`vst2/pd-engine/`, `vst2/pd-touch-prototype/hosted-plugin.cc`)
- MPC-PD-LAB: https://github.com/carballocba/MPC-PD-LAB
- NornsMother: https://github.com/oxbown/NornsMother; thread https://llllllll.co/t/norns-mother-organelle-patches-on-norns/30237
  (forum blocked automated reading; README used instead)
- Zynthian: https://blog.zynthian.org/2025/06/organelle-emulation/,
  https://discourse.zynthian.org/t/puredata-organelle-patches-in-zynthian/10995
- Desktop emulators: https://github.com/bembidiona/organelle-emulator, https://patchstorage.com/desktop-mother/,
  https://patchstorage.com/another-mother/, https://forum.critterandguitari.com/t/desktop-mother-patch/132
- plugdata and Organelle: https://forum.critterandguitari.com/t/the-organelle-and-plug-data/9533
- Orac / Sidekick: https://github.com/TheTechnobear/Orac, https://github.com/TheTechnobear/NuiLite
- Pi and other clones: https://community.blokas.io/t/compatibility-with-organelle-patches/104,
  https://www.synthtopia.com/content/2019/04/12/free-open-source-modular-orac-2-0-now-for-organelle-eurorack-raspberry-pi/
- libpd multi-instance: https://lists.puredata.info/pipermail/pd-dev/2016-04/020637.html

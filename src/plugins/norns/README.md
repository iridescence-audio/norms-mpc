# norns / Dustbin (Milestone 3)

The norns runtime (`src/nornsrt`: original norns `lua/` on Lua 5.3, native `_norns`, `src/cutd` softcut) as an MPC
effect. The track's audio is norns' input; the output is norns' mix. Scripts come from the plugin's own norns home,
`Content/home/dust/code`. Controls: Script (value text = name), K1–K3, E1–E3 (relative), Level, Status, Screen.

**Screen** (0.2.0, off by default): starts the companion server (`src/companion`). Status then ends in
`| <code> :<port>`; open `http://<MPC address>:<port>/` on a phone or computer on the same network and enter the
code. The page shows norns' screen and has K1–K3 and E1–E3. A new code each time Screen is switched on.
Switching Screen on also plugs a virtual 16×8 grid into norns (0.3.0): scripts see "monome 128 virtual" as grid 1;
the page shows its LEDs and takes presses (several fingers at once). It stays plugged in until the plugin is unloaded.

Fonts: `norns.ttf`, Roboto and Vera with their notices; norns' other faces fall back to `norns.ttf`.

**Buffers in the project** (0.10.0): the used part of both softcut buffers (16-bit) and the voices' settings and
positions are saved in the MPC project and restored after the script's parameters; recording is restored off.
Scripts that keep loop lengths in their own variables (Cranes, mlre) play back correctly but only learn of the loop
when you touch its controls.

**SuperCollider engines** (0.13.0, ARM builds): PolyPerc runs on an embedded scsynth (`src/scsynth`, SuperCollider
3.14.0, core UGens), started only when a script loads it. 31 PolyPerc scripts are bundled (awake in CORE).
MollyThePoly (0.14.0) too: 9 scripts (molly_the_poly, loom, fugu, corners, metrix, animator, fibonacci, QUENCE,
traffic). Ten held Molly voices cost about 42 % of one core on the Live II, so big chords are the heavy case.

**Reverb and compressor** (0.15.0): norns' own effects (crone's Zita reverb and stereo compressor), with norns'
defaults: reverb on, engine and softcut sent at −9 dB; compressor off. Change them in the norns menu (PARAMETERS →
REVERB / COMPRESSOR). Costs about 2.5 % of one core.

**Clock** (0.17.0, NORNS page, saved with the project): *free* (default) leaves norns on its own clock. *MPC
tempo* makes the MPC norns' clock (norns' CLOCK source shows "link"): tempo and bar position follow the MPC and
beat-locked steps line up with its bars; a looping sequence never makes norns' beats jump back. *MPC + play* also
starts and stops scripts with the MPC's transport (awake, mlre...). Scripts' free-running timers never follow it.

**TAPE and Reverb switch** (0.16.0): norns' TAPE (K1 menu → TAPE) records the output to WAV and plays WAVs back
into the mix. Recordings go to *MPC Documents/norns/tape* on the internal drive (load them in MPC's browser);
script data to *MPC Documents/norns/data*, so plugin updates keep both. **Reverb** (NORNS page, saved with the
project) turns norns' reverb off completely for a dry signal and saves its CPU.

**Layouts and HELP** (0.11.0): scripts that call `grid.connect()` get the grid layout; the rest get the norns screen
at 8x with K1 K2 K3 SCRIPTS HELP in a column. HELP shows `help/<script>.txt` (curated; '/' in names as '_') or the
script's header comments.

**SURFACE page** (0.9.0; MPC Screen switch, on by default): a touch surface on the MPC's own display, drawn on a
spare display plane only while the SURFACE tab is open (`src/overlay`). Top strip: the norns screen at 3x, K1-K3
(hold, combinations) and SCRIPTS (the script list; tap one to load it). Below: a 16x8 grid across the full width,
LEDs from the script, several fingers at once. One instance per MPC can own it.

**Layout and Q-Links** (0.9.0): first block E1 E2 E3 Mix (Q-Links 1-4 on both pages; E1-E3 endless), then K1 K2 K3
Script, then Level Status Screen MIDI, then MPC Screen. Mix: 0 = the input untouched, 1 = norns only (norns' own
monitor level decides whether the input is part of norns' output).

**Buffers** (0.5.0): softcut buffer size per script from `nornsrt-buffers.txt` (in `Content/home`): Reels, oooooo
and mlre get 2 × 380 s (2^24 frames, 128 MB), Cheat Codes 2 190 s, everything else 95 s. Choosing a script with
another size rebuilds the runtime (a fraction of a second, the input passes through meanwhile).

**MIDI** (0.6.0, off by default): the plugin's own ALSA sequencer client "norns" listens to the MPC's MIDI inputs
(DIN A/B, USB devices) next to MPC itself, and MPC connects to it too: in norns' device list, 1 = MPC (set a MIDI
track's output to "norns"), then the hardware ports. Scripts' MIDI out goes back to the same device. `src/alsamidi`.
Since 0.18.0 the ports are always listed to norns (scripts see them in their menus from the first load) and the
**MIDI** switch is a gate: off (default) nothing passes in or out, on it flows; switching off sends All Notes Off.
The value reads e.g. "off (3 ports)". Test on the device from /tmp: `test/midigate_host.cpp`.

**Project state** (0.4.0): the script's norns parameters are saved with the MPC project and restored when it
loads (after the script has started). Since 0.10.0 the buffers too (above).

**Scripts' files and paths** (0.18.1–0.19.2): norns sees its home as `/tmp/nornshome`, a link to `Content/home`
made at each start (the plugin folder's name has spaces and `-`, which break scripts' Lua patterns; 0.18.1–0.19.1
used `/tmp/norns-home`, which still broke nb-based scripts). Paths a script writes as `/home/we/...` (norns' own
home) mean this home. `io.popen` returns the shell stand-in's output; `require "cjson"` works.

**Whole projects** (0.19.0): scripts that need more than their Lua files (libraries as git submodules, presets,
audio, factory data) are bundled from full clones listed in `bundle-full.txt`; nb is installed as its own folder,
as on a norns. `softcut.BUFFER_SIZE` reports the real buffer length; softcut file loads stop at the buffer's end.
The output is clipped at full scale, as norns' converter does.

Tests: `test/run_tests.sh` after `./build.sh` (Cranes record/loop through K2, Screen server with grid, project state
through the chunk calls).

GPL-3.0-or-later. Two editions from one source: `./build.sh` makes the public **Dustbin** (iridescence; `plugin.json`,
`README.public.md`, the open-source scripts of `bundle-public.txt`, documents folder `MPC Documents/Dustbin`, home link
`/tmp/dustbinhome`, MIDI client "Dustbin"); `EDITION=personal ./build.sh` the owner's "monome - VST - norns"
(`plugin.personal.json`, into `build-personal/` and `dist-personal/`), never published under that name. Both editions
link scripts found in `MPC Documents/<docs>/code/` into `dust/code` (0.19.3). In the personal edition: The scripts bundled for testing (Cranes, Barcode, Reels, Tunnels, oooooo, mlre, softcut-studies; since 0.5.1 the whole target list except Cheat Codes 2, whose `lib/nb` submodule is missing) are the
authors' own, copied for personal use on the owner's device; most have no licence and must not be redistributed.
The bundle now: `bundle-catalog.txt` (Lua files of catalogue clones), `bundle-full.txt` (whole projects), the
targets above; 122 folders in 0.19.2, audit in `analysis/bundle-audit-2026-11-18-0.19.2.tsv`. The owner's
checklist page decides removals.

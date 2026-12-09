# norms, Pd Patch Host and Loopback for the Akai MPC

Three MPC plugins (VST2, built with Akai's MPC plugin SDK), from a project that ports norns' software to the MPC:

| Plugin | What it does | Version |
|---|---|---|
| **norms** | Runs norns scripts as an audio effect: the original norns Lua library, softcut, norns' reverb and compressor, PolyPerc and MollyThePoly engines, a touch surface with a 16x8 grid on the MPC's screen, MIDI, and a browser screen. 37 open-source scripts included, 85 more downloadable from their authors inside the plugin. | 0.20.0 |
| **Pd Patch Host** | Runs Organelle-format Pure Data patches as an audio effect (libpd), with the instrument's panel on the MPC's touchscreen. 100 open-source patches included. | 0.1.3 |
| **Loopback** | Internal resampling: an audio track records the MPC's own Main or Out 3/4, 5/6. | 1.0.1 |

**Tested on an MPC Live II with MPC OS 3.10.1 only.** Each plugin's `README.public.md` (the README in its release
zip) explains its controls and what it writes outside its folder.

Not affiliated with or endorsed by monome, Critter & Guitari, Akai Professional or inMusic (see `NOTICE.md`).

## Install

From the [OpenMPC catalogue](https://open-mpc.github.io), or download a release zip here and copy its
`iridescence - VST - <Name>` folder into `VST2 Plugins` on the MPC's drive, then restart the MPC app.

## More norns scripts

Only scripts with an open-source licence can ship inside norms. 85 more run in it (Cranes, mlre, Reels, Tunnels,
awake, softcut-studies, mosaic, n.kria, wrms and others), but their repositories carry no licence, so norms downloads
them from their authors instead: on the MPC, **SURFACE > SCRIPTS > GET MORE**, then tap a script or GET ALL. Each comes
from its author's GitHub repository at the commit norms was tested with, checked against the SHA-256 in
`src/plugins/norns/getmore/get-more.tsv` (made by `tools/gen-get-more.py`), into `MPC Documents/norms/code/`.
They are for your own use; don't redistribute them.

Without a network on the MPC, fetch them on a computer and copy them over:

```sh
git clone https://github.com/iridescence-audio/norms-mpc && cd norms-mpc
tools/get-scripts.sh                 # all of them into ./norms-scripts/code (needs git)
tools/get-scripts.sh cranes mlre     # or only some; --list shows the names
```

Then copy the folders in `norms-scripts/code/` to `MPC Documents/norms/code/` on the MPC's drive and reload norms.

## Build

See `BUILDING.md`: `tools/upstream/fetch.sh` fetches the pinned third-party sources and the zig cross compiler, then
each plugin's `build.sh` builds and tests it and makes the SDK zip.

## Where things are

| Path | What |
|---|---|
| `src/nornsrt` | the norns runtime: norns' Lua on Lua 5.3, a native `_norns`, screen, clock, MIDI, files |
| `src/cutd` | crone's softcut, reverb, compressor and tape, without JACK |
| `src/softcut-lib` | softcut, patched (`UPSTREAM.diff`) |
| `src/scsynth` | embedded scsynth for the PolyPerc and MollyThePoly engines (`tools/scsyndef`: compiled SynthDefs) |
| `src/organelle`, `src/pdlib`, `src/orgsurface` | the Organelle-patch runtime on libpd, libpd's build, its touch surface |
| `src/overlay`, `src/companion`, `src/alsamidi` | touch surface on the MPC's display, browser screen server, ALSA MIDI client |
| `src/loopback` | the in-process ALSA hook behind Loopback |
| `src/plugins/<plugin>` | each plugin: its MPC wrapper, `plugin.json`, skin, tests, `build.sh` |
| `ARCHITECTURE.md`, `COMPATIBILITY.md`, `BENCHMARKS.md`, `ORGANELLE.md`, `ROADMAP.md`, `RESEARCH.md`, `LICENSING.md` | how it works, what runs, how fast, what's next, the research behind it, and the licence map |

The documents were written during development and still name the plugins by their working names ("norns plugin",
"Organelle plugin"); the public builds are norms and Pd Patch Host. A build also has a personal edition for the
original author's own device, which this repository does not include. They also refer to `MPC-PLATFORM-HANDBOOK.md`
(MPC platform notes) and `DEVICE-PLAN.md` (the device test log), which are not published yet.

## Licence

GPL-3.0-or-later (`LICENSE`). Third-party code, content and credits: `NOTICE.md`.

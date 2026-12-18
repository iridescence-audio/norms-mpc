# norms

Runs norns scripts on an Akai MPC as an audio effect: the original norns Lua library, softcut, norns' reverb and
compressor, and two SuperCollider engines (PolyPerc, MollyThePoly), in one plugin. The track's audio is the script's
input; the plugin's output is the script's mix.

Not affiliated with or endorsed by monome. norns is monome's; this plugin is an independent port of its open-source
(GPL-3.0) software.

**Tested on:** MPC Live II, MPC OS 3.10.1. Other MPCs and OS versions are untested.

## Install

From the OpenMPC catalogue (Plugin Manager or the site's download), or copy the folder `iridescence - VST - norms`
into `VST2 Plugins` on the MPC's drive and restart the MPC app. Load it as an insert effect on an audio track.

## Play

- **Script** picks the script (the value shows its name). **K1-K3** are norns' keys, **E1-E3** its encoders
  (Q-Links 1-3, endless), **Mix** blends the dry input (0) with the script (1).
- **SURFACE** page: norns' screen, keys, the script list and a 16x8 grid on the MPC's touchscreen (multi-touch). One
  instance per MPC can own it.
- **Screen** (off by default): starts a small web server on the MPC. Status shows a 6-digit code and port; open
  `http://<MPC address>:<port>/` on a phone or computer on the same network, enter the code, and you get norns'
  screen, keys, encoders and a grid.
- **MIDI** (off by default): MIDI ports reach the script. A MIDI track whose output is "norms" plays it too.
- **Clock**: free, MPC tempo, or MPC tempo + transport. **Reverb**: off for a dry signal.
- Script parameters, and the used part of the softcut buffers, are saved with the MPC project.

## Scripts

37 scripts with open-source licences come with the plugin (each folder keeps its `LICENSE`), among them Barcode,
oooooo, abacus, tambla, u, Molly the Poly, loom, changes, arcologies and QUENCE.

**Add your own:** copy a script's folder (as you would get it from GitHub or maiden, e.g. `cranes/` with
`cranes.lua` inside) to `MPC Documents/norms/code/` on the same drive, then reload the plugin. Scripts that need a
library installed separately (such as `nb`) need it in `code/` too.

**abacus** comes without its original demo sample (the Amen break is someone else's recording): copy a WAV into
`MPC Documents/norms/tape`, reload abacus, then PARAMS > save/load > choose sample, load sample. Its screen and HELP say so.

**GET MORE: 85 more scripts (Cranes, mlre, Reels, Tunnels, awake, mosaic, n.kria and others).** Their authors
haven't given them a licence, so they can't come with norms, but norms can fetch them for you: SURFACE > SCRIPTS >
GET MORE, then tap a script (or GET ALL). Each one is downloaded from its author's GitHub repository, at the version
norms was tested with, into `MPC Documents/norms/code/`, and appears in the list straight away; tap it there (OK) to
play it. Needs the MPC on a network with internet access. Every download is checked against a checksum that ships
with norms (`Content/getmore/get-more.tsv`) and refused if it differs. They are for your own use. Without a network:
`tools/get-scripts.sh` in https://github.com/@REPO@ fetches the same scripts on a computer.

Not supported: crow, arc, norns mods, Ableton Link, SuperCollider engines other than PolyPerc and MollyThePoly,
and the norns system menu's WIFI/UPDATE pages. A script that needs another engine (Timber, Passersby, ...) doesn't
start: its screen says `error: no engine <name>`, and Status names the missing engine.

## Files outside the plugin folder

The plugin writes to `MPC Documents/norms/` on its own drive: `code/` (your scripts), `tape/` (TAPE recordings,
also visible in the MPC's browser) and `data/` (script data and presets). A plugin update keeps them. It also makes
a link `/tmp/normshome` at each start.

## Source and licence

GPL-3.0-or-later. Source, build instructions and the full list of third-party code and notices:
https://github.com/@REPO@ (see `NOTICE.md`).

# Pd Patch Host

Runs Organelle-format Pure Data patches on an Akai MPC as an audio effect: libpd (Pd 0.56.5), the open-source
`mother.pd` host patch, and the instrument's panel (screen, four knobs, encoder, aux, footswitch and 24 keys) on the
MPC's touchscreen. The track's audio is the patch's line input; the plugin's output is the patch's output.

Not affiliated with or endorsed by Critter & Guitari. Organelle is their instrument; this plugin runs patches written
for it, using their open-source (BSD-3-Clause) host code.

**Tested on:** MPC Live II, MPC OS 3.10.1. Other MPCs and OS versions are untested.

## Install

From the OpenMPC catalogue (Plugin Manager or the site's download), or copy the folder
`iridescence - VST - Pd Patch Host` into `VST2 Plugins` on the MPC's drive and restart the MPC app. Load it as an
insert effect on an audio track.

## Play

- **SURFACE** page: the patch's screen and the whole panel, multi-touch. **Knob 1-4** are on Q-Links 1-4.
- **Patch** picks the patch; turning the encoder when the patch doesn't use it opens the patch menu.
- **MIDI** (on by default): keyboards on the MPC's MIDI inputs play the patch. Each instance also has its own port,
  "Pd Patch Host A", "B", ...: set a MIDI track's output to it to sequence the patch.
- **Screen** (off by default): starts a small web server on the MPC with the screen and controls in a browser on
  the same network (Status shows a 6-digit code and port).
- The patch and knob positions are saved with the MPC project.

## Patches

100 of Critter & Guitari's official patches come with the plugin, the ones that carry a licence (BSD-3-Clause or
GPL); each keeps its `LICENSE.txt`. `organelle-core.txt` in the plugin's `Content` lists the ones checked to run.

**Add your own:** copy a patch folder (with its `main.pd`) to `MPC Documents/Pd Patch Host/Patches/` on the same
drive, then reload the plugin. Patches that need compiled externals not built into the plugin will report missing
objects.

## Files outside the plugin folder

`MPC Documents/Pd Patch Host/` on its own drive (your patches and what patches save), and links in `/tmp`
(`pdhosthome`, `pdhostpatchA`...) made at each start.

## Source and licence

GPL-3.0-or-later. Source, build instructions and the full list of third-party code and notices:
https://github.com/@REPO@ (see `NOTICE.md`).

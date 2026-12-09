# Organelle (MPC plugin)

Critter & Guitari Organelle patches (Pure Data) on the MPC Live II. Two editions from one source: `./build.sh` makes
the public **Pd Patch Host** (iridescence; `plugin.json`, `README.public.md`: only the 100 patches with a licence file),
`EDITION=personal ./build.sh` the owner's **Organelle** (`plugin.personal.json`, all 108; never published: "Organelle"
is C&G's name). Patches and host code are C&G's (BSD-3-Clause or GPL, see `Content/LICENSE.critterandguitari.txt`).

Design and status: `ORGANELLE.md` in the repository root. Below, "Organelle" is the personal edition's name; the
public edition's port names, documents folder and /tmp links say "Pd Patch Host" / `pdhost` instead.

- Insert **Organelle** (Critter and Guitari) on an audio track: the track's audio is the Organelle's input.
- **SURFACE** page: the Organelle's panel on the MPC display: OLED, knob tiles (Q-Links 1-4), encoder < PUSH >,
  LED, FOOT, PATCHES (the patch list; CHECKED = ran cleanly on the desktop, ALL = everything), INFO (the patch's
  notes), AUX and 24 keys. Several fingers at once.
- **MIDI**: keyboards on the MPC's MIDI/USB inputs play the patch directly. A MIDI track can also send to
  "Organelle A" (B, C... for further instances) to sequence or record the notes.
- Your own patches: `MPC Documents/Organelle/Patches/<Patch>/main.pd` (or one folder deeper). They are listed
  first. Organelle paths: `/usbdrive` and `/sdcard` are `MPC Documents/Organelle`; `/tmp/patch` is the patch.
- Patches that only run on an Organelle: SuperCollider, Python, shell-script patches; patches that need
  externals not built in (see `src/organelle/externals/orgext.c` for what is).

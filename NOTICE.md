# Notices

The plugins in this repository (Dustbin, Pd Patch Host, Loopback) are licensed GPL-3.0-or-later (`LICENSE`). They
compile in, or ship, the following third-party work. Each licence's text travels with the code: in this repository
where the code is tracked here, in the fetched source (`tools/upstream/fetch.sh`, pins in `tools/upstream/upstream.lock`)
otherwise, and inside the release zips where content is bundled.

Not affiliated with or endorsed by monome, Critter & Guitari, Akai Professional or inMusic. "norns", "softcut" and
"monome" are monome's; "Organelle" is Critter & Guitari's; "MPC" and "Akai" are inMusic's. They are named here only
to describe what the software is compatible with.

## Compiled into the plugins

| Component | Where | Licence |
|---|---|---|
| norns `lua/` (core + lib), crone sources (SoftcutClient, Bus, Commands, BufDiskWorker, Tape, Window, param dispatch), matron clock arithmetic | norns `227aa04`; adapted in `src/nornsrt`, `src/cutd` | GPL-3.0 (monome) |
| crone effects `ZitaReverb.h`, `StereoCompressor.h` (Faust output of norns' `crone/dsp`, Faust library `re.zita_rev1_stereo`) | `src/cutd/crone` | GPL-3.0 (norns) |
| softcut-lib, with patches from ssp `c5c7899` and softcut-py `6e714ae` | `src/softcut-lib` | GPL-3.0 (monome; patch authors credited in `src/softcut-lib/UPSTREAM.diff`) |
| Coyote onset algorithm (oooooo's engine), ported | sc3-plugins BatUGens | GPL-3.0 |
| SuperCollider 3.14.0 scsynth and core UGens; PolyPerc engine (norns); MollyThePoly engine (Mark Eats) | `src/scsynth`, `src/nornsrt/sc_engines.cpp`, `tools/scsyndef` | GPL-3.0 |
| PluginCollider sources (scsynth embedding) | plugincollider `d3abcc0` | GPL-3.0 |
| Lua 5.3.6 | `poc/third_party/lua-5.3.6.tar.gz` | MIT (Lua.org, PUC-Rio) |
| lua-cjson | `src/nornsrt/third_party/lua-cjson` | MIT (Mark Pulford) |
| moodycamel concurrentqueue `593df78` | fetched | Simplified BSD / Boost (dual) |
| dr_wav v0.14.6 (via softcut-py) | `src/cutd/third_party` | Unlicense or MIT-0 |
| stb_truetype `f58f558` | `src/nornsrt/third_party` | public domain or MIT |
| Akai MPC plugin SDK framework `febd2ca` | fetched | MIT (inMusic) |
| norns-remote page `b216a9f` (companion page shape) | `src/companion` | MIT |
| Pseudo X/Y pad overlay code `4ff8889` | `src/overlay` | MIT, with this credit: **Pseudo X/Y pad for akai mpc community plugins, by L'Cronx (https://github.com/sunskiefer/Pseudo-X-Y-pad)** |
| libpd `ba0dc63` and Pure Data 0.56-5 | fetched, built by `src/pdlib` | BSD-3-Clause (Miller Puckette and others) |
| Organelle OS: `mother.pd` (made into `Content/mother`), OledScreen, fonts | Organelle_OS `59d2610`; `src/organelle` | BSD-3-Clause (Critter & Guitari) |
| clocker, clockfill, midiclocker `bfe08f9` | fetched | BSD-3-Clause (Owen Osborn) |
| ggee `moog~` `8d6e7f2` | fetched | BSD-style (Guenter Geiger and others) |
| hcs `folder_list` `29d86d7` | fetched | GPL-3.0 |
| midifile `a9bbe2d` | fetched | GPL-2.0-or-later (Martin Peach) |
| `waveplayer~` (CG-Pd-Library, from the Zone patch) | Organelle_Patches `72d19ed` | BSD-3-Clause (Critter & Guitari) |
| freeverb~ (Jezar at Dreampoint's Freeverb algorithm, new implementation) | `src/organelle/externals` | public domain algorithm; ours GPL-3.0 |

## Shipped as content

| Content | Plugin | Licence |
|---|---|---|
| norns fonts `norns.ttf` (GPL-3.0), Roboto (Apache-2.0), Bitstream Vera (Bitstream licence); notices copied | Dustbin | as stated; `basis33`, `liquid`, `Particle` have no notice and are not shipped |
| 37 norns scripts (`src/plugins/norns/bundle-public.txt`) | Dustbin | each its own MIT, GPL-3.0 or Unlicense, its `LICENSE` kept in its folder |
| 100 Organelle patches (those with a licence file) | Pd Patch Host | each its own BSD-3-Clause or GPL, its `LICENSE.txt` kept in its folder |
| Pure Data `extra/` abstractions | Pd Patch Host | BSD-3-Clause |

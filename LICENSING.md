# Licensing

Not legal advice; a map of obligations from the licence files at the pinned revisions.

## 1. Components we intend to ship (compiled into the plugin)

| Component | Revision | Licence | Obligation |
|---|---|---|---|
| softcut-lib | `14241f2` | GPL-3.0 | the plugin binary is GPL-3.0; ship or offer source |
| norns `lua/` (core + lib) and crone sources (`SoftcutClient`, `Bus`, `Commands`, `BufDiskWorker`, `crone_param_dispatch`, matron clock arithmetic) | `227aa04` | GPL-3.0 | same |
| ssp / softcut-py softcut patches | ssp `c5c7899`, softcut-py `6e714ae` | GPL-3.0 (ssp repo is AGPL-3.0 but its README states `sfct`/softcut parts are GPL-3.0; softcut-py GPL-3.0) | same; keep patch attribution |
| Lua 5.3.6 | release tarball, sha256 `fc5fd69b…466d60` | MIT | keep notice |
| moodycamel concurrentqueue | `593df78` | Simplified BSD / Boost (dual) | keep notice |
| dr_wav (from softcut-py) | v0.14.6 | Unlicense or MIT-0 | none |
| Akai MPC plugin SDK framework | `febd2ca` | MIT | keep notice |
| norns-remote page (`index.html`) | `b216a9f` | MIT | keep notice |
| Pseudo-X-Y-pad overlay code (experimental) | `4ff8889` | MIT **with a credit requirement**: the plugin's user-visible docs must say "Pseudo X/Y pad for akai mpc community plugins, by L'Cronx (https://github.com/sunskiefer/Pseudo-X-Y-pad)" | compatible with GPL-3.0 only if the credit is treated as a reasonable attribution notice (GPL §7b); keep it in README/about text |
| norns fonts (bundled in the norns plugin since 0.1.1) | norns `resources/` | `norns.ttf` (norns repo, GPL-3.0), Roboto Apache-2.0, Bitstream Vera; `basis33.ttf`, `liquid.ttf`, `Particle.ttf` have **no notice** in the repo → not shipped (fallback to `norns.ttf`); BDF faces not used yet | ship notices (`roboto-LICENSE.txt`, `vera-LICENSE.txt` are copied) |
| stb_truetype `f58f558` | `src/nornsrt/third_party` | public domain / MIT (dual) | none needed |
| crone effects: `ZitaReverb.h`, `StereoCompressor.h` (Faust 2.7.4 output of norns `crone/dsp/*.dsp`, Faust library `re.zita_rev1_stereo`) | norns `227aa04` | GPL-3.0 (norns); Faust-generated code carries no extra terms; `src/cutd/crone/faust_shim.h` is ours (replaces the Faust architecture headers) | same as norns |
| crone `Tape.h`, `Window.{h,cpp}`, `cos_win.h` | norns `227aa04` | GPL-3.0 | same; our shims for JACK ring buffer / libsndfile / queue are GPL-3.0 |
| Coyote onset algorithm (oooooo) | sc3-plugins BatUGens | GPL-3.0 | port is GPL-3.0 |

**Result: the plugin is GPL-3.0.** That is compatible with every MIT/BSD part above and with the SDK. A release must
include the complete corresponding source (or a written offer) and all notices.

## 2. Reference-only projects (studied, not copied)

| Project | Licence | Note |
|---|---|---|
| Meta4MPCXXL `6277c5e` | GPL-3.0 | patterns adopted; small code reuse would be fine under GPL |
| open-mpc mpc-vst-plugins `a880eab` | MIT | wrapper not used (int16 contract) |
| VADER `6a7e895` | **PolyForm Noncommercial 1.0.0** | **not open source; do not copy** current VADER code. Its 0.5.0 overlay code reached us through Pseudo-X-Y-pad, whose NOTICE says it was MIT at 0.5.0 |
| Verdandi | GPL-3.0 | catalogue scan data cited |
| schwung-norns | GPL-3.0 | ideas only |
| Seamstress v1 / v2 | GPL-3.0 / MIT | ideas only |
| maiden | GPL-3.0 | API shape only |
| mpc-addin-sample-draw-handler, mpc-addin-remote | MIT | not used (LD_PRELOAD addins) |
| PluginCollider, scsynth-rs | GPL-3.0 | future SC work would be GPL anyway |
| SuperSonic | **AGPL-3.0-or-later** (`LICENSE`, `COPYING`) | its network clause would apply to the plugin's companion server; prefer upstream scsynth (GPL-3.0) |
| SuperColliderAU | GPL (via SuperCollider) | stale (2021) |

## 3. Scripts and content (never bundled)

- **190 of 348 catalogue repos have no licence file** (all rights reserved by default), including Cranes, Reels,
  Tunnels, mlre, Cheat Codes 2 and monome's softcut-studies; Barcode and oooooo are MIT; 63 repos are GPL-3.0.
- So a published plugin would ship **no scripts and no sample content**. Users install scripts themselves from the
  original repositories (as maiden does on a norns: a recursive git clone); the runtime is a host for them, like
  norns.
- **The owner's personal build bundles scripts** (`bundle-catalog.txt`, `bundle-full.txt`, the target list) for use
  on the owner's own MPC only. That build must never be shared or published, and neither may its zip.
- Test fixtures in this repository's `upstream/` (clones) are for local research only; `upstream/` must stay out of any
  published repository or release.

## 4. Names and trademarks

- "norns", "monome", "softcut" are monome's; Verdandi renamed for this reason. Publish under a name of our own
  ("for norns scripts" as a description is fair use of the name; not as the product name).
- "MPC", "Akai", "Force" are inMusic's; the SDK permits describing compatibility.
- MPC-PLATFORM-HANDBOOK.md §2: plugins named after trademarks stay personal-use only.

## 5. The public edition (2026-12-08)

The plugins are published as **norms** (norns), **Pd Patch Host** (Organelle) and **Loopback**, by
**iridescence**, on the OpenMPC catalogue, from a public repository exported by `tools/export-public.sh` (no
personal edition, device log, platform handbook, analysis data or help text paraphrased from unlicensed scripts).

- One source, two editions: `build.sh` makes the public edition (`plugin.json`, `EDITION_PUBLIC=1`: own uids `IrNm`,
  `IrPd`, `IrLb`, documents folders, /tmp links and MIDI names, so both editions can sit on one MPC);
  `EDITION=personal build.sh` makes the owner's (`plugin.personal.json`, old names and uids, into `build-personal/`,
  `dist-personal/`). Personal zips are never published.
- norms bundles only the scripts in `src/plugins/norns/bundle-public.txt`: repositories with MIT, GPL or Unlicense
  licences whose libraries are licensed too (37). Left out: no licence; CC BY-NC-ND (shfts); `nb`, `nest` and
  `cartographer` have no licence, so scripts that need or vendor them (hs010, thorns, tetra, mosaic, wrms,
  dreamsequence, muses) are out. Each bundled folder keeps its LICENSE (the build fails otherwise).
- The other 85 script folders of the personal bundle are not redistributed: `tools/get-scripts.sh` lets a user
  download them from their authors' repositories (pins in `tools/norms-extra-scripts.txt`) for their own use, as
  maiden does on a norns. Lua files identical to the personal bundle; 104 of their 106 scripts run with 0 Lua errors
  under nornsrt-cli (fugu and scarlet fail on their own bugs under synthetic key presses) (2026-12-09).
  Since 0.20.0 norms does the same on the MPC (SURFACE > SCRIPTS > GET MORE): it ships only the list
  (`src/plugins/norns/getmore/get-more.tsv`: repository, commit and SHA-256 of each archive, no script code) and
  `get-more.sh`, which downloads at the user's request from the authors' GitHub repositories and refuses any archive
  whose checksum differs (BusyBox wget does not check TLS certificates). Lua identical to the personal bundle.
- Pd Patch Host bundles the 100 official patches with a licence file (94 BSD-3-Clause, 6 GPL); 8 have none and are
  left out. Organelle_OS (mother.pd, OledScreen) is BSD-3-Clause; the plugin ships C&G's, libpd's and Pd's notices.
- Third-party code and credits for the public repository: `tools/public/NOTICE.md`; pins: `tools/upstream/upstream.lock`.

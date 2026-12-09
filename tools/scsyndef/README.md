# tools/scsyndef

SynthDefs for the SuperCollider engines that the runtime runs on its embedded scsynth (`src/scsynth`,
`src/nornsrt/sc_engines.cpp`).

- `scsyndef.py`: writes SCgf v2 files without sclang from a UGen graph described in Python (PolyPerc), and
  `--header <file>` writes `src/nornsrt/sc_synthdefs.h` with those plus every compiled file below.
- `engines/<Engine>.scd`: an engine's SynthDefs copied verbatim from its `.sc` (licence and source noted at the top).
- `compile.sh [Engine…]`: runs the local sclang (`SCLANG=…` to override; default the SuperCollider.app one) on each
  `.scd`, writing `compiled/<Engine>/<def>.scsyndef`. The compiled files are kept, so building needs no SuperCollider.

Adding an engine: copy its SynthDefs into `engines/<Engine>.scd`, run `compile.sh <Engine>` and
`scsyndef.py --header ../../src/nornsrt/sc_synthdefs.h`, then write its alloc and commands as an `Engine` in
`sc_engines.cpp` and list it in `engines()`. Check it against the real scsynth by replaying a
`NORNSRT_SC_TRACE=1` run of `nornsrt-cli` in NRT mode.

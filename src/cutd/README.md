# cutd — norns' softcut host as a per-instance library

norns 3.x crone code (`monome/norns` `227aa04`, `crone/src`) with softcut-lib `14241f2`, made instance-scoped and
JACK-free for plugin hosting. GPL-3.0 (as norns). Every change against upstream is in `UPSTREAM.diff`; files not listed
there are byte-identical copies (`Utilities.h`, `Commands.h`, `BufDiskWorker.h`, `CronePoll.h`).

| Change | Where | Audio effect |
|---|---|---|
| per-instance command queue `SoftcutClient::commands` (was the process-global `Commands::softcutCommands`) | `SoftcutClient.{h,cpp}` | none |
| buffers on the heap, size per instance (power of two), zeroed (was 2 × 64 MB inside the object) | `SoftcutClient.{h,cpp}` | none |
| no 1 ms phase-poll thread; the audio thread runs the same `checkVoiceQuantPhase` once per block into `phaseEvents` (SPSC ring) when `phaseEventsOn` | `SoftcutClient.{h,cpp}`, `spsc_ring.h` | none |
| `Bus::panMixEpFrom` takes its bus by reference (was by value: an 8 KB copy per voice per block) | `Bus.h` | none |
| level/pan/input/feedback `LogRamp`s get the real sample rate (were left at 48 kHz); `-DCUTD_KEEP_48K_RAMPS` restores norns' behaviour | `SoftcutClient.cpp` | slew times now correct at 44.1 kHz |
| unused `#include <sndfile.hh>` removed; `oracle.h` (matron) no longer included | `SoftcutClient.cpp` | none |
| `Client.h` without JACK: `render(inL, inR, outL, outR, n)` | `crone/Client.h` | none |
| `Commands.cpp` without the mixer half (`commands.cpp`); BufDiskWorker registry stub (`bufdisk_stub.cpp`, file jobs come in M2) | | none |

Added after M1 (2026-11-18):

| Change | Where | Audio effect |
|---|---|---|
| `BufDiskWorker` per instance (was a static class with one detached, unstoppable thread); joinable worker stopped before buffers are freed; `pending()` job count; file I/O through `sndfile_drwav.h` (dr_wav: WAV, AIFF, RF64, W64; no FLAC/OGG) | `crone/BufDiskWorker.{h,cpp}` | none (crossfade arithmetic verbatim) |
| written files carry the real sample rate (norns always writes 48000); `-DCUTD_KEEP_48K_FILE_HEADER` restores norns | `BufDiskWorker.cpp` | file headers only |
| `resetPending`: `crone_cut_reset` is honoured by the audio thread at the next block (norns called `reset()` from the control thread) | `SoftcutClient.{h,cpp}` | none |
| buffer pages pre-touched in the constructor | `SoftcutClient.cpp` | none |
| softcut-lib vendored in `src/softcut-lib` with `TestBuffers` stubbed (18.9 MB of unused debug buffers per instance, zeroed on every reset) and default fade tables computed once | `src/softcut-lib/UPSTREAM.diff` | none (bit-identical) |

| `cutd::create` allocates the client with `calloc` + placement new and checks `buffersOk()`; `cutd::destroy` | `cutd.h` | none (see below) |

**Zeroed memory is required.** softcut's `SubHead::wrIdx_` (and some other members) have no initialiser: on norns
the client is a static object, so they start at 0. A plain `new` on a heap that has been used before (as in a
plugin host that has loaded and freed other plugins) gives them garbage, and the first recorded sample writes out
of bounds: exit 139 in `SubHead::poke` on the desktop as soon as there was input. `test/dirty_heap_test.cpp`
fills and frees 256 MB of 0xA5 before creating a client and records into it; it passes with the calloc'd create and
crashes with a plain `new` (checked by mutation). Plugins 0.1.0 (norns) and 0.1.1 (softcut) had this bug; softcut
0.1.2 and norns 0.1.1 do not.

Unit tests: `test/run_tests.sh` (dirty-heap create + record under ASan/UBSan; disk jobs). Tests: `test/run_equiv.sh` (stock crone + pristine softcut-lib vs cutd + vendored softcut-lib: bit-identical at
48 kHz), `test/disk_test.cpp` (AIFF/WAV read, write round trip, copy and clear with fades, render, worker join).

**Equivalence test** (`test/run_equiv.sh [seconds]`): one scripted 6-voice session (record/play toggles, negative
rates, loop changes, cuts, level/pan slews, feedback, filters, voice sync, buffer switch, disable/enable) rendered by
stock crone and by cutd:

| Rate, block | Result |
|---|---|
| 48 kHz, 128 | bit-identical (2 880 000 samples) |
| 48 kHz, 37 | bit-identical |
| 44.1 kHz, 128 | differs only through the ramp fix (max 0.0063); **bit-identical with `-DCUTD_KEEP_48K_RAMPS`** |

API: `cutd.h` (`cutd::create(sampleRate, bufFrames)`, `render()`, `commands.post(Id, …)`, `phaseEvents.pop()`).
Thread rules are in the header. Build: see `test/run_equiv.sh` (needs `poc/third_party/concurrentqueue`).

# Building

Needs macOS or Linux with git, Python 3, rsync and a C++ compiler for the native test build (Xcode command line
tools on macOS). The ARM builds use zig, which the fetch script installs into `.cache/zigenv`.

```sh
tools/upstream/fetch.sh                 # third-party sources at their pins (upstream.lock) and zig 0.17.1
src/plugins/loopback/build.sh           # about a minute
src/plugins/organelle/build.sh          # Pd Patch Host: builds libpd, runs every bundled patch on the desktop
src/plugins/norns/build.sh              # Dustbin: builds scsynth once (several minutes), then the plugin
```

Each build copies the SDK into a temporary folder (zig breaks on spaces in paths), builds the native test version and
the arm32/arm64 `.so`s, runs the SDK's `host_sim` test, and writes:

- `src/plugins/<plugin>/build/` — the plugin folder (`iridescence - VST - <Name>`) to copy into `VST2 Plugins`;
- `src/plugins/<plugin>/dist/<slug>-<version>-mpc.zip` — the SDK zip.

`tools/release.sh` turns those into the release assets the OpenMPC catalogue reads.

Tests: `src/plugins/norns/test/run_tests.sh` after a Dustbin build (script load, recording, screen server, project
state).

## Pins

`tools/upstream/upstream.lock` holds every third-party repository the builds read, at the commit the releases were
built from. To move one: change its commit, run `fetch.sh`, rebuild, and update `NOTICE.md` if its licence changed.
Scripts and patches bundled in the plugins are listed in `src/plugins/norns/bundle-public.txt` and selected by
licence in `src/plugins/organelle/build.sh`.

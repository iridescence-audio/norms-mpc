# companion — norns' screen and controls in a browser

GPL-3.0-or-later. Used by the norns plugin (Screen switch) and by `nornsrt-cli --serve`. Plain POSIX sockets, no
third-party code, no zlib/WebSocket: one page, Server-Sent Events out, POST in.

| Endpoint | What |
|---|---|
| `GET /` | the page (`page.cpp`): canvas, E1–E3 (drag, wheel, −/+), K1–K3 (hold), keyboard 1/2/3 and q/a w/s e/d |
| `GET /events?c=CODE` | SSE: one event per published frame, 128×64 levels packed 2 per byte, base64 (5.4 KB), ≤ 30/s, latest frame wins for slow clients, `: beat` every 15 s |
| `event: grid` (same stream) | 16×8 LED levels as 128 hex digits, on each `monome_refresh` (0.3.0) |
| `POST /input?c=CODE&k=N&z=Z` / `&e=N&d=D` | key (N 1–3, Z 0/1) or encoder (D −64…64) into the control thread's queue (≤ 256 pending) |
| `POST /input?c=CODE&gx=X&gy=Y&gz=Z` | grid press/release (X 1–16, Y 1–8) |

**Safety.** Off unless switched on. Binds the first free port from 5800 (16 tried), all interfaces, so phones and
laptops on the same network can connect; `--serve 0` in the CLI binds loopback only. Six random digits from
`/dev/urandom` per start, compared in constant time; 20 wrong codes lock the server until it is switched off and
on. Request headers ≤ 4 KB (431), ≤ 4 clients (more wait in the backlog), idle requests closed after 5 s. Only the
three paths exist: no files, no script upload, no Lua. The page carries a CSP that allows nothing but its own inline
code and same-origin requests. Not encrypted (plain HTTP on the LAN), like norns' own maiden.

**Threads.** The server thread never touches the runtime. The owner (the plugin's control thread, or the CLI loop)
calls `offerFrame()` when `Screen::frame()` reports a new publish count and `takeInput()` before each runtime step;
both are short mutex sections. Nothing runs on the audio thread.

**Tests** (2026-11-18): curl and a raw-socket script on the desktop (page 200; wrong or missing code 403; bad input
400; other paths 404; PUT 405; 8 KB header 431; idle sockets dropped after 5 s; fifth client waits; lockout after
20 wrong codes); the page in a browser at desktop and 375 px width (no horizontal scroll; keys and encoders reach
Reels); on the Live II from `/tmp` (ARM CLI, oooooo): page in 71 ms over Wi-Fi, 20 frames/s, input accepted, no
packet filter on the device (no iptables tables); inside the plugin on the Live II (`vstbench`, Screen on,
streaming to the Mac): whole process 9.05 % of one core against 8.78 % with Screen off, audio thread unchanged.

Later: grid and arc on the page (virtual grid), parameter list, the norns-remote protocol if a client needs it.

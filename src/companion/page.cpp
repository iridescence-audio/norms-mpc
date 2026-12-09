// SPDX-License-Identifier: GPL-3.0-or-later
// The companion page: one file, no external resources. Screen from /events (SSE), keys and encoders to /input.
namespace companion {
extern const char *kPage;
const char *kPage = R"HTML(<!doctype html>
<html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>norns screen</title>
<style>
:root { --bg:#111; --panel:#1c1c1c; --fg:#ddd; --dim:#888; --key:#2a2a2a; --keyon:#e8e8e8; }
* { box-sizing:border-box; }
body { margin:0; background:var(--bg); color:var(--fg); font:15px/1.4 system-ui,sans-serif; -webkit-user-select:none; user-select:none; }
main { max-width:780px; margin:0 auto; padding:16px; }
#scr { width:100%; aspect-ratio:2/1; image-rendering:pixelated; image-rendering:crisp-edges; background:#000; display:block; border-radius:6px; }
.row { display:grid; grid-template-columns:repeat(3,minmax(0,1fr)); gap:10px; margin-top:14px; }
.enc, .key { background:var(--panel); border-radius:10px; padding:8px; text-align:center; touch-action:none; }
.enc .lab, .key .lab { color:var(--dim); font-size:13px; }
.enc .pad { height:64px; border-radius:50%; width:64px; margin:6px auto; border:2px solid #444; position:relative; cursor:ns-resize; }
.enc .pad::after { content:""; position:absolute; left:50%; top:6px; width:2px; height:20px; background:var(--fg); transform-origin:50% 26px; transform:rotate(var(--a,0deg)); }
.enc .bt { display:flex; gap:6px; justify-content:center; }
.enc .bt button { flex:1 1 0; min-width:0; padding:8px 0; }
button { font:inherit; color:var(--fg); background:var(--key); border:0; border-radius:8px; padding:8px 14px; min-width:44px; min-height:40px; }
.key button { width:100%; min-height:56px; }
.key button.on { background:var(--keyon); color:#111; }
#bar { display:flex; justify-content:space-between; align-items:center; margin-top:12px; color:var(--dim); font-size:13px; gap:8px; flex-wrap:wrap; }
#grid { display:none; grid-template-columns:repeat(16,minmax(0,1fr)); gap:3px; margin-top:14px; touch-action:none; }
#grid.on { display:grid; }
#grid div { aspect-ratio:1; border-radius:3px; background:rgb(var(--l,40),var(--l,40),var(--l,40)); }
#grid div.down { outline:2px solid #6af; outline-offset:-2px; }
#code { width:8em; font:inherit; background:var(--panel); color:var(--fg); border:1px solid #444; border-radius:6px; padding:6px; }
</style></head><body><main>
<canvas id="scr" width="128" height="64"></canvas>
<div class="row" id="encs"></div>
<div class="row" id="keys"></div>
<div id="grid" aria-label="grid 16 by 8"></div>
<div id="bar"><span id="st">not connected</span>
<label>code <input id="code" inputmode="numeric" maxlength="6" autocomplete="off"></label></div>
<p style="color:var(--dim);font-size:13px">K1 counts only when held for a quarter of a second, as on norns. Keys: 1 2 3 = K1-K3 (hold); q/a w/s e/d = E1-E3 up/down. The grid appears when the script lights it.</p>
</main>
<script>
"use strict";
const cv = document.getElementById("scr"), cx = cv.getContext("2d"), img = cx.createImageData(128, 64);
const st = document.getElementById("st"), codeIn = document.getElementById("code");
let code = new URLSearchParams(location.search).get("c") || "";
try { code = code || sessionStorage.getItem("norns-code") || ""; } catch (e) {}
codeIn.value = code;
let es = null;
function connect() {
  if (es) es.close();
  if (!/^\d{6}$/.test(code)) { st.textContent = "enter the 6-digit code shown on the MPC (Screen)"; return; }
  try { sessionStorage.setItem("norns-code", code); } catch (e) {}
  es = new EventSource("/events?c=" + code);
  st.textContent = "connecting";
  es.onopen = () => st.textContent = "connected";
  es.onerror = () => st.textContent = "not connected (wrong code, or Screen is off)";
  es.addEventListener("grid", (m) => {
    const d = m.data; gridEl.classList.add("on");
    for (let i = 0; i < 128 && i < d.length; i++) cells[i].style.setProperty("--l", 40 + parseInt(d[i], 16) * 14);
  });
  es.onmessage = (m) => {
    const b = atob(m.data), d = img.data;
    for (let i = 0; i < 4096; i++) {
      const v = b.charCodeAt(i), hi = (v >> 4) * 17, lo = (v & 15) * 17, p = i * 8;
      d[p] = d[p + 1] = d[p + 2] = hi; d[p + 3] = 255;
      d[p + 4] = d[p + 5] = d[p + 6] = lo; d[p + 7] = 255;
    }
    cx.putImageData(img, 0, 0);
  };
}
const gridEl = document.getElementById("grid"), cells = [];
for (let i = 0; i < 128; i++) { const c = document.createElement("div"); c.dataset.i = i; gridEl.appendChild(c); cells.push(c); }
const held = new Map();   // pointerId -> cell index (several fingers at once)
function gridSend(i, z) { cells[i].classList.toggle("down", !!z); send("gx=" + (i % 16 + 1) + "&gy=" + (Math.floor(i / 16) + 1) + "&gz=" + z); }
gridEl.addEventListener("pointerdown", (e) => {
  const i = e.target.dataset ? e.target.dataset.i : undefined; if (i === undefined) return;
  e.preventDefault(); held.set(e.pointerId, +i); gridSend(+i, 1);
});
const gridUp = (e) => { if (held.has(e.pointerId)) { gridSend(held.get(e.pointerId), 0); held.delete(e.pointerId); } };
addEventListener("pointerup", gridUp); addEventListener("pointercancel", gridUp);
codeIn.addEventListener("input", () => { code = codeIn.value.trim(); if (code.length === 6) connect(); });
function send(q) { if (/^\d{6}$/.test(code)) fetch("/input?c=" + code + "&" + q, { method: "POST" }).catch(() => {}); }
const keyEls = [];
for (let n = 1; n <= 3; n++) {
  const box = document.createElement("div"); box.className = "key";
  box.innerHTML = '<div class="lab">K' + n + '</div><button>K' + n + '</button>';
  const b = box.querySelector("button"); keyEls[n] = b;
  const down = (e) => { e.preventDefault(); if (!b.classList.contains("on")) { b.classList.add("on"); send("k=" + n + "&z=1"); } };
  const up = () => { if (b.classList.contains("on")) { b.classList.remove("on"); send("k=" + n + "&z=0"); } };
  b.addEventListener("pointerdown", (e) => { b.setPointerCapture(e.pointerId); down(e); });
  b.addEventListener("pointerup", up); b.addEventListener("pointercancel", up);
  document.getElementById("keys").appendChild(box);
}
const angle = [0, 0, 0, 0];
function enc(n, d) {
  if (!d) return;
  angle[n] += d * 12; document.getElementById("pad" + n).style.setProperty("--a", angle[n] + "deg");
  send("e=" + n + "&d=" + Math.max(-64, Math.min(64, d)));
}
for (let n = 1; n <= 3; n++) {
  const box = document.createElement("div"); box.className = "enc";
  box.innerHTML = '<div class="lab">E' + n + '</div><div class="pad" id="pad' + n + '"></div><div class="bt"><button>-</button><button>+</button></div>';
  const pad = box.querySelector(".pad"), bs = box.querySelectorAll("button");
  bs[0].onclick = () => enc(n, -1); bs[1].onclick = () => enc(n, 1);
  let lastY = null, rest = 0;
  pad.addEventListener("pointerdown", (e) => { pad.setPointerCapture(e.pointerId); lastY = e.clientY; rest = 0; });
  pad.addEventListener("pointermove", (e) => {
    if (lastY === null) return;
    rest += (lastY - e.clientY) / 6; lastY = e.clientY;
    const s = Math.trunc(rest); rest -= s; enc(n, s);
  });
  const end = () => { lastY = null; };
  pad.addEventListener("pointerup", end); pad.addEventListener("pointercancel", end);
  pad.addEventListener("wheel", (e) => { e.preventDefault(); enc(n, e.deltaY < 0 ? 1 : -1); }, { passive: false });
  document.getElementById("encs").appendChild(box);
}
const encKeys = { q: [1, 1], a: [1, -1], w: [2, 1], s: [2, -1], e: [3, 1], d: [3, -1] };
addEventListener("keydown", (e) => {
  if (e.target === codeIn) return;
  if (e.key in encKeys) { enc(encKeys[e.key][0], encKeys[e.key][1]); return; }
  const n = "123".indexOf(e.key) + 1;
  if (n && !e.repeat && !keyEls[n].classList.contains("on")) { keyEls[n].classList.add("on"); send("k=" + n + "&z=1"); }
});
addEventListener("keyup", (e) => {
  const n = "123".indexOf(e.key) + 1;
  if (n && keyEls[n].classList.contains("on")) { keyEls[n].classList.remove("on"); send("k=" + n + "&z=0"); }
});
connect();
</script></body></html>
)HTML";
} // namespace companion

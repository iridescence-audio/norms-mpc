#!/usr/bin/env python3
"""norns-analyze: static dependency and API analyser for norns scripts.

Reads Lua (and SuperCollider engine) sources and reports what a script needs from
the platform: softcut functions, other norns APIs, engines, controllers, file and
shell access, local include graph, and an estimate of which MPC runtime tier can
run it. It never executes, loads or imports anything from the scanned folders.

Usage:
    python3 -I norns_analyze.py [--norns <norns repo>] [--json out.json] [--md out.md] <script dir> [...]

With --norns the tool also resolves `require`/`include` targets against norns'
own lua/core and lua/lib, and reports which `_norns.*` primitives the norns
libraries used by each script reach (one level: library file -> _norns calls).
"""
from __future__ import annotations

import argparse
import json
import os
import re
import sys
from collections import Counter, defaultdict

# --------------------------------------------------------------------------
# Lua tokenizer (comments stripped, strings decoded enough for analysis)
# --------------------------------------------------------------------------

NAME, STRING, NUMBER, OP = "name", "string", "number", "op"
_LONG_OPEN = re.compile(r"\[(=*)\[")
_NUM = re.compile(r"0[xX][0-9a-fA-F]*(\.[0-9a-fA-F]*)?([pP][+-]?\d+)?|(\d+\.?\d*|\.\d+)([eE][+-]?\d+)?")
_NAME = re.compile(r"[A-Za-z_][A-Za-z0-9_]*")
_OPS3 = ("...",)
_OPS2 = ("==", "~=", "<=", ">=", "..", "::", "//", "<<", ">>")


def tokenize(src: str):
    """Yield (kind, value, line). Comments are dropped."""
    i, n, line = 0, len(src), 1
    while i < n:
        c = src[i]
        if c == "\n":
            line += 1
            i += 1
            continue
        if c in " \t\r\f\v":
            i += 1
            continue
        if src.startswith("--", i):
            m = _LONG_OPEN.match(src, i + 2)
            if m:
                close = "]" + m.group(1) + "]"
                j = src.find(close, m.end())
                j = n if j < 0 else j + len(close)
                line += src.count("\n", i, j)
                i = j
            else:
                j = src.find("\n", i)
                i = n if j < 0 else j
            continue
        m = _LONG_OPEN.match(src, i)
        if m:
            close = "]" + m.group(1) + "]"
            j = src.find(close, m.end())
            j = n if j < 0 else j
            val = src[m.end():j]
            yield (STRING, val, line)
            line += src.count("\n", i, j)
            i = j + len(close)
            continue
        if c in "\"'":
            j, buf = i + 1, []
            while j < n and src[j] != c:
                if src[j] == "\\" and j + 1 < n:
                    nxt = src[j + 1]
                    buf.append({"n": "\n", "t": "\t"}.get(nxt, nxt))
                    if nxt == "\n":
                        line += 1
                    j += 2
                    continue
                if src[j] == "\n":  # unterminated; stop at end of line
                    break
                buf.append(src[j])
                j += 1
            yield (STRING, "".join(buf), line)
            i = j + 1
            continue
        if c.isdigit() or (c == "." and i + 1 < n and src[i + 1].isdigit()):
            m = _NUM.match(src, i)
            yield (NUMBER, m.group(0), line)
            i = m.end()
            continue
        m = _NAME.match(src, i)
        if m:
            yield (NAME, m.group(0), line)
            i = m.end()
            continue
        for op in _OPS3 + _OPS2:
            if src.startswith(op, i):
                yield (OP, op, line)
                i += len(op)
                break
        else:
            yield (OP, c, line)
            i += 1


def to_number(s: str):
    try:
        return float(int(s, 16)) if s.lower().startswith("0x") else float(s)
    except ValueError:
        return None


# --------------------------------------------------------------------------
# Knowledge about norns and the planned MPC runtime
# --------------------------------------------------------------------------

LUA_KEYWORDS = {
    "and", "break", "do", "else", "elseif", "end", "false", "for", "function", "goto", "if", "in",
    "local", "nil", "not", "or", "repeat", "return", "then", "true", "until", "while",
}

# Global namespaces norns provides to scripts (core/*.lua plus the libs
# norns preloads as globals). Anything else with a dot is the script's own.
NORNS_NAMESPACES = {
    "softcut", "audio", "screen", "clock", "metro", "poll", "params", "paramset", "controlspec",
    "grid", "arc", "midi", "crow", "hid", "keyboard", "gamepad", "osc", "serial", "engine",
    "util", "tab", "norns", "_norns", "_path", "os", "io", "wifi", "tape", "mix", "menu",
    "string", "table", "math", "coroutine", "debug", "package", "utf8", "json", "musicutil",
    "pmap", "hook", "mods", "sequins", "lattice",
}

# MPC capability tiers (see ARCHITECTURE.md / ROADMAP.md).
#   T0  pure Lua / libraries, no platform service
#   T1  headless runtime: softcut, params, clock, metro, polls, mixer levels, buffer files
#   T2  display and norns keys/encoders (virtual framebuffer, browser or skin mapping)
#   T3  external controllers (grid, arc, MIDI in via instrument, virtual grid in browser)
#   X   not planned / needs a native replacement (SuperCollider engines, crow, shell, HID)
TIER_BY_NAMESPACE = {
    "softcut": "T1", "audio": "T1", "clock": "T1", "metro": "T1", "poll": "T1", "params": "T1",
    "paramset": "T1", "controlspec": "T1", "util": "T0", "tab": "T0", "musicutil": "T0",
    "sequins": "T0", "lattice": "T1", "string": "T0", "table": "T0", "math": "T0", "json": "T0",
    "screen": "T2", "norns": "T1", "_path": "T1",
    "grid": "T3", "arc": "T3", "midi": "T3", "osc": "X", "crow": "X", "hid": "X",
    "keyboard": "X", "gamepad": "X", "serial": "X", "engine": "X", "wifi": "X", "_norns": "X",
}

# functions that touch the OS outside the sandbox
SHELL_CALLS = {"os.execute", "io.popen", "util.os_capture", "norns.system_cmd", "_norns.execute",
               "_norns.system_cmd", "util.os_capture_bg"}
FS_CALLS = {"io.open", "io.lines", "os.remove", "os.rename", "util.make_dir", "util.scandir",
            "util.file_exists", "os.tmpname", "io.output", "io.input", "loadfile", "dofile",
            "tab.save", "tab.load"}
DANGEROUS = {"load", "loadstring", "package.loadlib", "require_native", "debug.sethook",
             "debug.getregistry", "setmetatable(_G"}

SOFTCUT_BUFFER_FNS = {
    "buffer_read_mono", "buffer_read_stereo", "buffer_write_mono", "buffer_write_stereo",
    "buffer_clear", "buffer_clear_channel", "buffer_clear_region", "buffer_clear_region_channel",
    "buffer_copy_mono", "buffer_copy_stereo", "render_buffer",
}
SOFTCUT_NO_VOICE = SOFTCUT_BUFFER_FNS | {"level_input_cut", "level_cut_cut", "event_phase", "event_render",
                                         "event_position", "poll_start_phase", "poll_stop_phase", "reset"}
SOFTCUT_TIME_ARGS = {  # function -> indices (0-based) of arguments that are buffer seconds
    "loop_start": (1,), "loop_end": (1,), "position": (1,),
    "buffer_clear_region": (0, 1), "buffer_clear_region_channel": (1, 2),
    "buffer_read_mono": (1, 2, 3), "buffer_read_stereo": (1, 2, 3),
    "buffer_copy_mono": (2, 3, 4), "buffer_copy_stereo": (0, 1, 2),
    "buffer_write_mono": (1, 2), "buffer_write_stereo": (1, 2),
}

CONTROLLER_HINTS = {
    "grid": ("grid.connect", "grid.add", "grid.vports"),
    "arc": ("arc.connect", "arc.add"),
    "midi": ("midi.connect", "midi.add", "midi.vports", "midi.devices"),
    "crow": ("crow.",),
    "hid": ("hid.connect", "hid.add"),
    "keyboard": ("keyboard.code", "keyboard.char"),
    "osc": ("osc.event", "osc.send"),
}


# --------------------------------------------------------------------------
# Lua file analysis
# --------------------------------------------------------------------------

def analyse_lua(text: str):
    toks = list(tokenize(text))
    out = {
        "calls": Counter(),          # dotted / method names that are called
        "assigns": Counter(),        # dotted names assigned (callbacks, engine.name ...)
        "globals_defined": set(),
        "requires": [],              # (kind, target, line)
        "engine_names": [],
        "strings": [],
        "softcut_time_literals": defaultdict(list),
        "softcut_voice_literals": set(),
        "sr48_literals": [],
        "ns_touch": Counter(),       # namespace -> references (any a.b / a:b / a[...] use)
        "shell_args": [],
        "lines": text.count("\n") + 1,
    }
    n = len(toks)
    i = 0
    while i < n:
        kind, val, line = toks[i]
        # global function definitions: function name(...) / function a.b:c(...)
        if kind == NAME and val == "function" and i + 1 < n and toks[i + 1][0] == NAME:
            prev = toks[i - 1][1] if i > 0 else None
            if prev != "local":
                j, parts = i + 1, [toks[i + 1][1]]
                while j + 2 < n and toks[j + 1][1] in (".", ":") and toks[j + 2][0] == NAME:
                    parts.append(toks[j + 2][1])
                    j += 2
                if len(parts) == 1:
                    out["globals_defined"].add(parts[0])
        if kind == STRING:
            out["strings"].append((val, line))
        if kind == NUMBER and to_number(val) in (48000.0, 47999.0, 96000.0):
            out["sr48_literals"].append(line)
        if kind == NAME and val not in LUA_KEYWORDS:
            prevtok = toks[i - 1][1] if i > 0 else None
            if prevtok in (".", ":"):  # middle of a chain already handled
                i += 1
                continue
            # build a dotted chain a.b.c or a.b:c
            parts, seps, j = [val], [], i
            while j + 2 < n and toks[j + 1][1] in (".", ":") and toks[j + 2][0] == NAME:
                seps.append(toks[j + 1][1])
                parts.append(toks[j + 2][1])
                j += 2
            name = parts[0] + "".join(s + p for s, p in zip(seps, parts[1:]))
            if len(parts) > 1 or (j + 1 < n and toks[j + 1][1] == "["):
                out["ns_touch"][parts[0]] += 1
            nxt = toks[j + 1] if j + 1 < n else (None, None, None)
            if nxt[1] in ("(", "{") or nxt[0] == STRING:
                out["calls"][name] += 1
                # first-argument capture
                args = _call_args(toks, j + 1)
                if name in ("require", "include", "dofile", "loadfile") and args and args[0] and args[0][0][0] == STRING:
                    out["requires"].append((name, args[0][0][1], line))
                if name in SHELL_CALLS and args:
                    out["shell_args"].append((name, _render(args[0]), line))
                if name.startswith("softcut.") and len(parts) == 2:
                    fn = parts[1]
                    if fn not in SOFTCUT_NO_VOICE and args and len(args[0]) == 1 and args[0][0][0] == NUMBER:
                        v = to_number(args[0][0][1])
                        if v is not None:
                            out["softcut_voice_literals"].add(int(v))
                    for k in SOFTCUT_TIME_ARGS.get(fn, ()):
                        if k < len(args) and len(args[k]) == 1 and args[k][0][0] == NUMBER:
                            v = to_number(args[k][0][1])
                            if v is not None:
                                out["softcut_time_literals"][fn].append(v)
            elif nxt[1] == "=" and (j + 2 >= n or toks[j + 2][1] != "="):
                out["assigns"][name] += 1
                if len(parts) == 1 and prevtok != "local" and toks[j + 2][1] == "function":
                    out["globals_defined"].add(name)
                if name == "engine.name" and j + 2 < n and toks[j + 2][0] == STRING:
                    out["engine_names"].append((toks[j + 2][1], line))
            i = j + 1
            continue
        i += 1
    return out


def _call_args(toks, k):
    """Return list of argument token lists for a call whose '(' or literal starts at k."""
    if k >= len(toks):
        return []
    if toks[k][0] == STRING:
        return [[toks[k]]]
    if toks[k][1] == "{":
        return [[toks[k]]]
    if toks[k][1] != "(":
        return []
    depth, args, cur = 0, [], []
    for t in toks[k + 1:]:
        if t[1] in ("(", "{", "["):
            depth += 1
        elif t[1] in (")", "}", "]"):
            if depth == 0:
                if cur:
                    args.append(cur)
                return args
            depth -= 1
        elif t[1] == "," and depth == 0:
            args.append(cur)
            cur = []
            continue
        cur.append(t)
        if len(cur) > 200:
            break
    return args


def _render(arg):
    out = []
    for kind, val, _ in arg:
        out.append(repr(val) if kind == STRING else val)
    return " ".join(out)[:200]


# --------------------------------------------------------------------------
# SuperCollider engine scan (heuristic)
# --------------------------------------------------------------------------

_SC_CLASS = re.compile(r"^\s*(Engine_\w+)\s*:\s*CroneEngine", re.M)
_SC_UGEN = re.compile(r"\b([A-Z][A-Za-z0-9]+)\.(ar|kr|ir)\b")
_SC_COMMAND = re.compile(r"addCommand\s*\(\s*[\\']?\"?(\w+)")


def analyse_sc(text: str):
    return {
        "engines": _SC_CLASS.findall(text),
        "ugens": sorted(set(m.group(1) for m in _SC_UGEN.finditer(_strip_sc_comments(text)))),
        "commands": sorted(set(_SC_COMMAND.findall(text))),
    }


def _strip_sc_comments(t):
    t = re.sub(r"/\*.*?\*/", "", t, flags=re.S)
    return re.sub(r"//[^\n]*", "", t)


# --------------------------------------------------------------------------
# Script (repository) analysis
# --------------------------------------------------------------------------

def norns_lib_index(norns_root):
    """Map module name -> (path, set of _norns primitives it calls)."""
    idx = {}
    if not norns_root:
        return idx
    for sub in ("lua/core", "lua/lib"):
        base = os.path.join(norns_root, sub)
        for dp, _, fns in os.walk(base):
            if "/test" in dp:
                continue
            for fn in fns:
                if not fn.endswith(".lua"):
                    continue
                p = os.path.join(dp, fn)
                rel = os.path.relpath(p, os.path.join(norns_root, "lua"))[:-4]
                with open(p, encoding="utf-8", errors="replace") as f:
                    a = analyse_lua(f.read())
                prims = sorted({c.split(".", 1)[1] for c in a["calls"] if c.startswith("_norns.")})
                for key in (rel, rel.split("/", 1)[1], os.path.basename(rel)):
                    idx.setdefault(key, (rel, prims))
    return idx


def analyse_repo(root, norns_idx):
    root = os.path.abspath(root)
    name = os.path.basename(root.rstrip("/"))
    files = {}
    sc = {"engines": set(), "ugens": set(), "commands": set(), "files": []}
    other = []
    for dp, dns, fns in os.walk(root):
        dns[:] = [d for d in dns if d != ".git"]
        for fn in sorted(fns):
            p = os.path.join(dp, fn)
            rel = os.path.relpath(p, root)
            if fn.endswith(".lua"):
                with open(p, encoding="utf-8", errors="replace") as f:
                    files[rel] = analyse_lua(f.read())
            elif fn.endswith(".sc"):
                with open(p, encoding="utf-8", errors="replace") as f:
                    s = analyse_sc(f.read())
                sc["files"].append(rel)
                for k in ("engines", "ugens", "commands"):
                    sc[k].update(s[k])
            else:
                other.append(rel)

    entry_points = sorted(r for r, a in files.items()
                          if "/" not in r and ({"init", "redraw", "enc", "key"} & a["globals_defined"]))

    # include graph: resolve within repo first, then norns libs, else external
    graph, external, norns_libs = defaultdict(set), set(), set()
    for rel, a in files.items():
        for kind, target, line in a["requires"]:
            t = target.replace(".", "/") if kind == "require" and "/" not in target else target
            t = t[:-4] if t.endswith(".lua") else t
            cands = [t, t.split("/", 1)[1] if t.startswith(name + "/") else None,
                     os.path.join(os.path.dirname(rel), t)]
            hit = next((c + ".lua" for c in cands if c and (c + ".lua") in files), None)
            if hit:
                graph[rel].add(hit)
            elif t in norns_idx or os.path.basename(t) in norns_idx:
                norns_libs.add(norns_idx.get(t, norns_idx.get(os.path.basename(t)))[0])
            elif t in ("cjson",):
                external.add(t + " (native module)")
            else:
                external.add(t)

    calls, assigns, touch = Counter(), Counter(), Counter()
    strings, shell, engines, lit = [], [], [], defaultdict(list)
    voices = set()
    sr48 = []
    lines = 0
    for rel, a in files.items():
        calls.update(a["calls"])
        touch.update(a["ns_touch"])
        assigns.update(a["assigns"])
        lines += a["lines"]
        engines += [(e, rel, ln) for e, ln in a["engine_names"]]
        shell += [(c, arg, rel, ln) for c, arg, ln in a["shell_args"]]
        strings += [(s, rel, ln) for s, ln in a["strings"]]
        voices |= a["softcut_voice_literals"]
        sr48 += [f"{rel}:{ln}" for ln in a["sr48_literals"]]
        for k, v in a["softcut_time_literals"].items():
            lit[k] += v

    def ns_of(c):
        return re.split(r"[.:]", c, maxsplit=1)[0]

    softcut_fns = Counter({c.split(".", 1)[1]: k for c, k in calls.items()
                           if c.startswith("softcut.") and c.count(".") == 1})
    softcut_cb = sorted(c for c in assigns if c.startswith("softcut."))
    api = defaultdict(Counter)
    for c, k in calls.items():
        ns = ns_of(c)
        if ns in NORNS_NAMESPACES and ("." in c or ":" in c):
            api[ns][c] += k
    for c, k in assigns.items():
        ns = ns_of(c)
        if ns in NORNS_NAMESPACES and "." in c:
            api[ns][c + " ="] += k

    controllers = {}
    for ctl, hints in CONTROLLER_HINTS.items():
        used = sorted({c for c in list(calls) + list(assigns) if any(c.startswith(h) for h in hints)})
        if used:
            controllers[ctl] = used
    for ctl in CONTROLLER_HINTS:  # any reference at all (crow.output[1](), arc.add = ...)
        if touch.get(ctl) and ctl not in controllers:
            controllers[ctl] = [f"{touch[ctl]} references"]
    shell_calls = sorted({c for c in calls if c in SHELL_CALLS})
    fs_calls = sorted({c for c in calls if c in FS_CALLS})
    danger = sorted({c for c in calls if c in DANGEROUS})
    home_we = sorted({(s[:80], f) for s, f, _ in strings if "/home/we" in s})
    audio_files = sorted({s for s, _, _ in strings if re.search(r"\.(wav|aif|aiff|flac)$", s, re.I)})
    path_uses = sorted({c for c in list(calls) + [k for k in assigns] if c.startswith("_path")} |
                       {"_path." + m for m in set(re.findall(r"_path\.(\w+)", " ".join(
                           open(os.path.join(root, r), encoding="utf-8", errors="replace").read() for r in files)))})

    engine_set = sorted({e for e, _, _ in engines})
    globals_def = set().union(*[a["globals_defined"] for a in files.values()]) if files else set()
    tiers = set()
    for ns in api:
        tiers.add(TIER_BY_NAMESPACE.get(ns, "T0"))
    for ctl in controllers:
        tiers.add(TIER_BY_NAMESPACE.get(ctl, "X"))
    if {"key", "enc"} & set(globals_def):
        tiers.add("T2")
    if engine_set:
        tiers.add("X")
    if shell_calls:
        tiers.add("X")
    max_lit = max((v for vs in lit.values() for v in vs), default=None)

    reached = {}
    for lib in sorted(norns_libs):
        prims = next((p for r, p in norns_idx.values() if r == lib), [])
        reached[lib] = prims

    return {
        "name": name,
        "lua_files": len(files),
        "lua_lines": lines,
        "entry_points": entry_points,
        "other_files": other,
        "engines": [{"name": e, "file": f, "line": ln} for e, f, ln in engines],
        "engine_names": engine_set,
        "sc": {"files": sc["files"], "engines": sorted(sc["engines"]), "ugens": sorted(sc["ugens"]),
               "commands": sorted(sc["commands"])},
        "engine_commands_called": sorted({c for c in calls if c.startswith("engine.") and c != "engine.name"}),
        "sample_rate_literals_48k": sr48,
        "softcut": {
            "functions": dict(sorted(softcut_fns.items())),
            "callbacks_assigned": softcut_cb,
            "buffer_ops": sorted(f for f in softcut_fns if f in SOFTCUT_BUFFER_FNS),
            "max_literal_seconds": max_lit,
            "voice_literals": sorted(voices),
            "literal_seconds": {k: sorted(set(v)) for k, v in lit.items()},
        },
        "api": {ns: dict(sorted(v.items())) for ns, v in sorted(api.items())},
        "controllers": controllers,
        "include_graph": {k: sorted(v) for k, v in sorted(graph.items())},
        "norns_libs": sorted(norns_libs),
        "norns_primitives_via_libs": reached,
        "external_requires": sorted(external),
        "shell": {"calls": shell_calls, "args": [{"call": c, "arg": a, "file": f, "line": ln}
                                                  for c, a, f, ln in shell]},
        "filesystem_calls": fs_calls,
        "dangerous_calls": danger,
        "home_we_literals": [{"text": t, "file": f} for t, f in home_we],
        "path_vars": path_uses,
        "audio_file_literals": audio_files,
        "globals_defined": sorted(set().union(*[a["globals_defined"] for a in files.values()])) if files else [],
        "tier_estimate": max(tiers, key=lambda t: "T0 T1 T2 T3 X".split().index(t)) if tiers else "T0",
        "tiers_touched": sorted(tiers),
    }


# --------------------------------------------------------------------------
# Report
# --------------------------------------------------------------------------

def markdown(reports):
    out = ["# norns-analyze report", "",
           "Static scan; nothing in the scanned folders was executed. Counts are call sites, not runtime calls.", ""]
    out += ["| Script | Lua files / lines | Engine | Softcut fns | Buffer ops | Controllers | Shell | Tier |",
            "|---|---|---|---|---|---|---|---|"]
    for r in reports:
        ctl = ", ".join(sorted(r["controllers"])) or "-"
        out.append(f"| {r['name']} | {r['lua_files']} / {r['lua_lines']} | {', '.join(r['engine_names']) or '-'} | "
                   f"{len(r['softcut']['functions'])} | {len(r['softcut']['buffer_ops'])} | {ctl} | "
                   f"{', '.join(r['shell']['calls']) or '-'} | {r['tier_estimate']} |")
    for r in reports:
        out += ["", f"## {r['name']}", ""]
        out.append(f"- Entry points: {', '.join(r['entry_points']) or '?'}")
        out.append(f"- Globals defined: {', '.join(r['globals_defined'])}")
        out.append(f"- Engine: {', '.join(r['engine_names']) or 'none'}"
                   + (f"; engine commands called: {', '.join(r['engine_commands_called'])}" if r["engine_commands_called"] else ""))
        if r["sc"]["files"]:
            out.append(f"- SuperCollider files: {', '.join(r['sc']['files'])}; classes {', '.join(r['sc']['engines'])}; "
                       f"UGens {', '.join(r['sc']['ugens'])}; commands {', '.join(r['sc']['commands'])}")
        sc = r["softcut"]
        out.append(f"- Softcut functions ({len(sc['functions'])}): " +
                   ", ".join(f"{k}×{v}" for k, v in sc["functions"].items()))
        if sc["callbacks_assigned"]:
            out.append(f"- Softcut callbacks assigned: {', '.join(sc['callbacks_assigned'])}")
        out.append(f"- Max literal buffer time: {sc['max_literal_seconds']}; literal voice indices: {sc['voice_literals'] or '-'}")
        for ns, fns in r["api"].items():
            if ns == "softcut":
                continue
            out.append(f"- `{ns}`: " + ", ".join(f"{k}×{v}" for k, v in fns.items()))
        out.append(f"- Literal 48000 (sample-rate assumption?): {', '.join(r['sample_rate_literals_48k']) or '-'}")
        out.append(f"- Controllers: {json.dumps(r['controllers'])}")
        out.append(f"- norns libs: {', '.join(r['norns_libs']) or '-'}; external requires: {', '.join(r['external_requires']) or '-'}")
        if r["include_graph"]:
            out.append("- Include graph: " + "; ".join(f"{k} → {', '.join(v)}" for k, v in r["include_graph"].items()))
        out.append(f"- Shell: {json.dumps(r['shell']['args'])}")
        out.append(f"- Filesystem calls: {', '.join(r['filesystem_calls']) or '-'}; `/home/we` literals: {len(r['home_we_literals'])}; "
                   f"path vars: {', '.join(r['path_vars']) or '-'}")
        if r["dangerous_calls"]:
            out.append(f"- Dynamic code: {', '.join(r['dangerous_calls'])}")
        out.append(f"- Tier estimate: **{r['tier_estimate']}** (touches {', '.join(r['tiers_touched'])})")
    return "\n".join(out) + "\n"


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("dirs", nargs="+")
    ap.add_argument("--norns", help="path to a monome/norns checkout")
    ap.add_argument("--json")
    ap.add_argument("--md")
    a = ap.parse_args(argv)
    idx = norns_lib_index(a.norns)
    reports = [analyse_repo(d, idx) for d in a.dirs]
    if a.json:
        with open(a.json, "w") as f:
            json.dump(reports, f, indent=1, sort_keys=False, default=list)
    md = markdown(reports)
    if a.md:
        with open(a.md, "w") as f:
            f.write(md)
    if not a.json and not a.md:
        sys.stdout.write(md)
    return 0


if __name__ == "__main__":
    sys.exit(main())

#!/usr/bin/env python3
"""Aggregate norns_analyze.py output for the whole norns-community catalogue into a compatibility matrix.

    python3 -I catalog_summary.py analysis/catalog.json upstream/catalog [verdandi catalog-scan.json] > analysis/catalog-summary.md

Classes:
  softcut-only  softcut used, no SuperCollider engine
  no-engine     neither softcut nor an engine (sequencers, MIDI/crow tools, visuals)
  hybrid        softcut and an engine
  sc-only       an engine, no softcut
Engines are resolved as built-in (norns/sc/engines), own (Engine_X defined in the repo), another catalogue repo's,
or missing. UGen kinds (core / sc3-plugins / other) come from Verdandi's catalog scan when given.
"""
import json
import os
import re
import sys
from collections import Counter, defaultdict

BUILTIN = {"PolyPerc", "PolySub", "TestSine", "SimplePassThru", "None"}
SAFE_SHELL = re.compile(r"^\s*'?(mkdir|rm|cp|mv|ls|touch|cat|echo|find)\b")


def licence_of(repo_dir):
    for fn in sorted(os.listdir(repo_dir)):
        if re.match(r"(?i)^(licen[cs]e|copying)", fn):
            try:
                head = open(os.path.join(repo_dir, fn), encoding="utf-8", errors="replace").read(3000)
            except IsADirectoryError:
                continue
            for pat, name in [(r"GNU AFFERO", "AGPL-3.0"), (r"GNU LESSER", "LGPL"), (r"GNU GENERAL PUBLIC LICENSE\s+Version 3", "GPL-3.0"),
                              (r"GNU GENERAL PUBLIC LICENSE\s+Version 2", "GPL-2.0"), (r"MIT License|Permission is hereby granted", "MIT"),
                              (r"Apache License", "Apache-2.0"), (r"Mozilla Public", "MPL-2.0"), (r"BSD", "BSD"),
                              (r"Creative Commons|CC BY|CC0", "CC"), (r"Unlicense|public domain", "Unlicense/PD"), (r"PolyForm", "PolyForm")]:
                if re.search(pat, head, re.I):
                    return name
            return "other"
    return "none"


def tree_info(repo_dir):
    """files and sizes from git ls-tree (written at clone time; blobs were not downloaded)."""
    out = {"so": [], "audio_bytes": 0, "audio_files": 0}
    p = os.path.join(repo_dir, ".tree.txt")
    if not os.path.exists(p):
        return out
    for line in open(p, encoding="utf-8", errors="replace"):
        parts = line.rstrip("\n").split(None, 4)
        if len(parts) < 5:
            continue
        size, path = parts[3], parts[4]
        if path.endswith(".so"):
            out["so"].append(path)
        if re.search(r"\.(wav|aif|aiff|flac)$", path, re.I) and size.isdigit():
            out["audio_files"] += 1
            out["audio_bytes"] += int(size)
    return out


def main():
    reports = json.load(open(sys.argv[1]))
    cat_dir = sys.argv[2]
    ukinds = {}
    if len(sys.argv) > 3:
        for r in json.load(open(sys.argv[3]))["repos"]:
            for u, k in r.get("ugen_kinds", {}).items():
                ukinds.setdefault(u, k)

    defined_by = defaultdict(set)
    for r in reports:
        for e in r["sc"]["engines"]:
            defined_by[e.replace("Engine_", "")].add(r["name"])

    rows = []
    for r in reports:
        sc_fns = r["softcut"]["functions"]
        uses_softcut = bool(sc_fns)
        engines = [e for e in r["engine_names"] if e != "None"]
        own = {e.replace("Engine_", "") for e in r["sc"]["engines"]}
        # a repo that defines an engine but sets engine.name indirectly still needs SC
        if not engines and own:
            engines = sorted(own)
        res = {}
        for e in engines:
            if e in BUILTIN:
                res[e] = "builtin"
            elif e in own:
                res[e] = "own"
            elif defined_by.get(e):
                res[e] = "other:" + ",".join(sorted(defined_by[e]))
            else:
                res[e] = "missing"
        cls = ("hybrid" if engines else "softcut-only") if uses_softcut else ("sc-only" if engines else "no-engine")
        ugens = r["sc"]["ugens"]
        nonstd = sorted(u for u in ugens if ukinds.get(u) not in (None, "core"))
        shell_args = [a["arg"] for a in r["shell"]["args"]]
        unsafe_shell = [a for a in shell_args if not SAFE_SHELL.match(a)]
        rd = os.path.join(cat_dir, r["name"])
        ti = tree_info(rd)
        api = r["api"]
        ctl = r["controllers"]
        rows.append({
            "repo": r["name"], "class": cls, "engines": res, "softcut_fns": len(sc_fns),
            "buffer_ops": r["softcut"]["buffer_ops"], "max_sec": r["softcut"]["max_literal_seconds"],
            "voices": r["softcut"]["voice_literals"],
            "grid": "grid" in ctl, "arc": "arc" in ctl, "crow": "crow" in ctl, "midi": "midi" in ctl,
            "hid": "hid" in ctl or "keyboard" in ctl, "osc": "osc" in ctl,
            "screen": "screen" in api, "keys": bool({"key", "enc"} & set(r["globals_defined"])),
            "shell": bool(r["shell"]["calls"]), "unsafe_shell": unsafe_shell,
            "home_we": len(r["home_we_literals"]), "sr48": len(r["sample_rate_literals_48k"]),
            "load": "load" in r["dangerous_calls"], "external": r["external_requires"],
            "nonstd_ugens": nonstd, "licence": licence_of(rd) if os.path.isdir(rd) else "?",
            "native_so": ti["so"], "audio_files": ti["audio_files"], "audio_mb": round(ti["audio_bytes"] / 1e6, 1),
            "lua_lines": r["lua_lines"], "clock_link": any(k.startswith("clock.link") for k in api.get("clock", {})),
            "tape": any("tape" in k for k in api.get("audio", {})),
        })

    n = len(rows)
    out = []
    p = out.append
    p("# norns-community catalogue: compatibility analysis\n")
    p(f"Static scan of {n} repositories (norns-community `community.json`, clones in `upstream/catalog/`, Lua/SC files only). "
      "Generated by `tools/norns-analyze/catalog_summary.py`; nothing in the repositories was executed. "
      "A repo can hold several scripts; it is counted once.\n")
    cc = Counter(r["class"] for r in rows)
    p("## Audio engine classes\n")
    p("| Class | Repos | Share |\n|---|---|---|")
    for k in ("softcut-only", "no-engine", "hybrid", "sc-only"):
        p(f"| {k} | {cc[k]} | {100 * cc[k] / n:.0f} % |")
    no_sc = [r for r in rows if r["class"] in ("softcut-only", "no-engine")]
    p(f"\nRepos with **no SuperCollider dependency**: {len(no_sc)} ({100 * len(no_sc) / n:.0f} %). "
      f"Repos using softcut at all: {cc['softcut-only'] + cc['hybrid']}.\n")

    # engines
    ec, kinds = Counter(), Counter()
    for r in rows:
        for e, k in r["engines"].items():
            ec[e] += 1
            kinds[k.split(":")[0]] += 1
    p("## Engines\n")
    p("Engine references by origin: " + ", ".join(f"{k} {v}" for k, v in kinds.most_common()) + ".\n")
    p("| Engine | Repos using it | Origin |\n|---|---|---|")
    for e, k in ec.most_common(25):
        origin = next(r["engines"][e] for r in rows if e in r["engines"])
        p(f"| {e} | {k} | {origin.split(':')[0]}{' (' + origin.split(':',1)[1][:60] + ')' if ':' in origin else ''} |")
    builtin_only = [r for r in rows if r["engines"] and all(v == "builtin" for v in r["engines"].values())]
    p(f"\nRepos whose only engines are norns built-ins (PolyPerc, PolySub, TestSine, SimplePassThru): **{len(builtin_only)}**.\n")
    sc_rows = [r for r in rows if r["engines"]]
    std_only = [r for r in sc_rows if not r["nonstd_ugens"]]
    p(f"Engine repos whose own SC code uses only core UGens (by Verdandi's UGen classification): {len(std_only)} of {len(sc_rows)}.\n")
    uc = Counter(u for r in rows for u in r["nonstd_ugens"])
    if uc:
        p("Most used non-core UGens: " + ", ".join(f"{u} {c}" for u, c in uc.most_common(15)) + ".\n")

    # controllers etc. among no-SC repos
    def share(lst, key):
        return sum(1 for r in lst if r[key])
    p("## Requirements of the repos with no SuperCollider dependency\n")
    p(f"Of the {len(no_sc)} repos:\n")
    p("| Need | Repos | Note |\n|---|---|---|")
    for key, note in [("screen", "draws on the norns screen"), ("keys", "defines key()/enc()"), ("grid", "references grid (optional or required)"),
                      ("midi", "references midi"), ("arc", "references arc"), ("crow", "references crow"), ("hid", "HID / keyboard"),
                      ("osc", "OSC in/out"), ("shell", "shell calls (os.execute / util.os_capture / norns.system_cmd)"),
                      ("load", "dynamic Lua load()"), ("clock_link", "Ableton Link clock calls"), ("tape", "norns tape")]:
        p(f"| {key} | {share(no_sc, key)} | {note} |")
    p(f"| unsafe shell | {sum(1 for r in no_sc if r['unsafe_shell'])} | shell commands outside mkdir/rm/cp/mv/ls/touch/cat/echo/find |")
    p(f"| /home/we literals | {sum(1 for r in no_sc if r['home_we'])} | hard-coded paths |")
    p(f"| literal 48000 | {sum(1 for r in no_sc if r['sr48'])} | sample-rate assumptions to review |")
    p(f"| native .so | {sum(1 for r in no_sc if r['native_so'])} | Linux binaries shipped in the repo |")

    # greedy unlock order for no-SC repos
    p("\n## What each capability unlocks (no-SC repos, cumulative)\n")
    p("A repo counts as runnable once every capability it references is available. Base = softcut + params + clock + "
      "metro + polls + safe file shims + key/enc mapping + screen (framebuffer, shown in the browser or on the MPC).\n")
    caps = ["grid", "midi", "arc", "osc", "crow", "hid", "unsafe_shell", "native_so", "clock_link", "tape"]
    def needs(r):
        s = set()
        for c in caps:
            v = r.get(c)
            if v:
                s.add(c)
        return s
    have, order = set(), []
    remaining = list(no_sc)
    p("| Step | Add | Repos runnable (cumulative) |\n|---|---|---|")
    base = sum(1 for r in remaining if not needs(r))
    p(f"| 0 | base | {base} |")
    step = 0
    while True:
        best, gain = None, 0
        for c in caps:
            if c in have:
                continue
            g = sum(1 for r in remaining if needs(r) and needs(r) <= have | {c})
            if g > gain:
                best, gain = c, g
        if not best:
            break
        have.add(best)
        step += 1
        p(f"| {step} | {best} | {sum(1 for r in remaining if needs(r) <= have)} |")
    p("\nNote: 'grid' and 'midi' include optional use (Cranes runs without a grid). The real unlock counts for those are higher "
      "at earlier steps; the runtime harness (poc/lua-boot) is the check.\n")

    # SC options
    p("## SuperCollider: what each option would add (repos)\n")
    hy = [r for r in rows if r["class"] == "hybrid"]
    sco = [r for r in rows if r["class"] == "sc-only"]
    p(f"- Hybrid (softcut + engine): {len(hy)}; SC-only: {len(sco)}.")
    p(f"- Native re-implementation of the 4 built-in engines alone would add: {len(builtin_only)} repos "
      f"({sum(1 for r in builtin_only if r['class']=='hybrid')} hybrid).")
    top = [e for e, _ in ec.most_common(10)]
    covered = [r for r in sc_rows if set(r["engines"]) <= set(top)]
    p(f"- Native re-implementation of the 10 most used engines ({', '.join(top)}): {len(covered)} repos.")
    p(f"- Embedded scsynth + precompiled SynthDefs (engine logic re-expressed without sclang): all {len(sc_rows)} engine repos in principle; "
      f"{len(std_only)} need only core UGens. Engines with sclang logic beyond addCommand → Synth.set need per-engine work.")
    p(f"- Embedded scsynth + headless sclang running the original CroneEngine classes: all {len(sc_rows)} (minus missing engines: "
      f"{sum(1 for r in sc_rows if 'missing' in r['engines'].values())}).\n")

    # licences
    lc = Counter(r["licence"] for r in rows)
    p("## Licences (redistribution)\n")
    p("| Licence file | Repos |\n|---|---|")
    for k, v in lc.most_common():
        p(f"| {k} | {v} |")
    p("\nRepos without a licence file may not be redistributed; the runtime installs them on the user's behalf from their source.\n")

    # buffers
    big = [r for r in rows if r["max_sec"] and r["max_sec"] > 190]
    p("## Buffer duration (literal seconds in softcut calls; a lower bound)\n")
    p(f"Repos with a literal position or length above 190 s (more than 2^23 frames at 44.1 kHz): {len(big)}"
      + (": " + ", ".join(r["repo"] for r in big[:20]) if big else "") + ".\n")

    p("## Per-repo table\n")
    p("| Repo | Class | Engines | Softcut fns | Grid | Arc | Crow | MIDI | Shell | Licence | Max s |\n|---|---|---|---|---|---|---|---|---|---|---|")
    for r in sorted(rows, key=lambda x: x["repo"].lower()):
        eng = ", ".join(f"{e}({k.split(':')[0]})" for e, k in r["engines"].items()) or "-"
        yn = lambda v: "y" if v else ""
        p(f"| {r['repo']} | {r['class']} | {eng} | {r['softcut_fns']} | {yn(r['grid'])} | {yn(r['arc'])} | {yn(r['crow'])} | "
          f"{yn(r['midi'])} | {'unsafe' if r['unsafe_shell'] else yn(r['shell'])} | {r['licence']} | {r['max_sec'] if r['max_sec'] else ''} |")
    print("\n".join(out))
    json.dump(rows, open(os.path.join(os.path.dirname(sys.argv[1]), "catalog-summary.json"), "w"), indent=1)


if __name__ == "__main__":
    main()

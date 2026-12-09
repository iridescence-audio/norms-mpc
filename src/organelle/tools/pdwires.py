#!/usr/bin/env python3
"""Show how objects matching a pattern are wired in a Pd file (each canvas level separately).
usage: pdwires.py <file.pd> <substring>"""
import sys

def main(path, pat):
    text = open(path, errors="replace").read()
    stmts = [s.strip().replace("\n", " ") for s in text.split(";\n")]
    stack = []   # per canvas: (objs, conns)
    def flush(objs, conns):
        for i, l in enumerate(objs):
            if pat in l:
                print(i, l[:100])
                for c in conns:
                    if c[0] == i: print("   out%d -> [%s] in%d" % (c[1], objs[c[2]][:70] if c[2] < len(objs) else "?", c[3]))
                    if c[2] == i: print("   in%d <- [%s] out%d" % (c[3], objs[c[0]][:70] if c[0] < len(objs) else "?", c[1]))
    for s in stmts:
        if s.startswith("#N canvas"):
            stack.append(([], [])); continue
        if s.startswith("#X restore"):
            objs, conns = stack.pop(); flush(objs, conns)
            if stack: stack[-1][0].append("subpatch " + s)
            continue
        if not stack: continue
        objs, conns = stack[-1]
        if s.startswith("#X connect"):
            conns.append(list(map(int, s.split()[2:6])))
        elif s.startswith(("#X obj", "#X msg", "#X floatatom", "#X symbolatom", "#X text", "#X listbox", "#X array", "#X scalar")):
            objs.append(s)
    while stack:
        objs, conns = stack.pop(); flush(objs, conns)

main(sys.argv[1], sys.argv[2])

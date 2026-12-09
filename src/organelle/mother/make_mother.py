#!/usr/bin/env python3
"""Make the MPC port's mother.pd from Critter & Guitari's (Organelle_OS fw_dir/mother.pd, BSD-3-Clause).

On an Organelle, mother.pd talks to the "mother" program over OSC/UDP (4000 in, 4001 out) with mrpeach's
udpreceive/unpackOSC/packOSC/udpsend. In the plugin, Pd runs inside the host process: the host binds the receiver
"oscOut" (libpd) to get what patches and mother send, and sends what the panel does to the receiver "oscIn" as
lists ("/key 3 100"), so only those four network objects change. They become closed [spigot]s, which keeps every
object index and connection of the file intact. Everything else (routeOSC, override, override2, MIDI, knobs, VU,
state) is C&G's, unchanged; routeOSC is a built-in of the plugin (src/organelle/externals).

usage: make_mother.py <Organelle_OS dir> <output dir>   (writes mother.pd, override.pd, override2.pd)
"""
import os, re, shutil, sys

src, out = sys.argv[1], sys.argv[2]
os.makedirs(out, exist_ok=True)
text = open(os.path.join(src, "fw_dir", "mother.pd")).read()
n = 0
for name in ("udpreceive", "unpackOSC", "packOSC", "udpsend"):
    text, k = re.subn(r"(#X obj -?\d+ -?\d+ )%s( [^;]*)?;" % name, r"\1spigot;", text)
    n += k
assert n == 4, "expected the four network objects of C&G's mother.pd, found %d" % n
open(os.path.join(out, "mother.pd"), "w").write(text)
ext = os.path.join(src, "platforms", "organelle_cm", "rootfs", "home", "music", "Pd", "externals")
for a in ("override.pd", "override2.pd"):
    shutil.copy(os.path.join(ext, a), os.path.join(out, a))
open(os.path.join(out, "version"), "w").write(open(os.path.join(src, "fw_dir", "version")).read())
print("make_mother: mother.pd (4 network objects closed), override.pd, override2.pd, version")

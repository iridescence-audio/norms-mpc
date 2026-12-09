#!/usr/bin/env python3
"""Post-process the SDK-generated skin for the Organelle plugin (after the norns plugin's skin_post.py).

1. Q-Link banks run by rows, top row first ("RowTopDown"): the Live II's four knobs are Knob 1-4 on the first bank.
2. A second page, SURFACE: no controls, MPC's own touch handling off, a unique background colour that the plugin's
   surface (src/orgsurface) looks for, so the Organelle's panel shows only while this page is open. Every Q-Link bank
   of that page is Knob 1-4.

usage: skin_post.py "<plugin folder>/Plugin Skins"
"""
import json, sys, copy, os

MARKER = "ff221a0b"   # must match orgsurface::kMarkerRgb (0x221a0b)
ROW_BOUNDS = ["8 30 1264 140", "8 181 1264 140", "8 331 1264 140", "8 482 1264 140"]


def param_index(params, name):
    return next(p["index"] for p in params if p["name"] == name)


def surface_tag(tabs, params):
    """A value control bound to the 'Surface' parameter on the SURFACE page: when MPC builds the page it asks that
    instance for the value text, which is how an instance learns that its SURFACE page is the one open."""
    src = next(c for c in tabs[0]["componentDefinition"]["componentsData"] if c["componentData"]["name"] == "Status")
    tag = copy.deepcopy(src)
    tag["componentData"]["name"] = "SurfaceTag"
    tag["handle remapping"]["map"][0]["value"] = "Parameter %d" % param_index(params, "Surface")
    tag["bounds"]["acceptsHWFocus"] = "No"
    tag["bounds"]["bounds"] = "1150 540 120 80"
    return tag


def main(skins):
    tui_path, ql_path = os.path.join(skins, "TUI.json"), os.path.join(skins, "Q-Links.json")
    params = json.load(open(os.path.join(os.path.dirname(skins.rstrip("/")), "..", "params.json")))["params"]
    tui = json.load(open(tui_path))
    tabs = tui["pageData"]["tabs"]
    assert len(tabs) == 1, "expected the single generated ORGANELLE page"
    tabs[0]["qlinkBoundsData"] = list(ROW_BOUNDS)
    surface = {
        "version": tabs[0].get("version", 1),
        "tabName": "SURFACE",
        "fnKeyIndex": 1,
        "fnKeySubIndex": 0,
        "componentDefinition": {
            "version": 2,
            "actions": [],
            "backgroundData": {"version": 1,
                               "focussed": {"version": 1, "colour": MARKER, "image": ""},
                               "unfocussed": {"version": 1, "colour": MARKER, "image": ""}},
            "ignoreMousePresses": True,
            "disableCoarseDataWheel": False,
            "componentsData": [],
        },
        "qlinkBoundsData": [],
    }
    for k, v in tabs[0]["componentDefinition"].items():
        surface["componentDefinition"].setdefault(k, copy.deepcopy(v) if k not in ("componentsData",) else [])
    surface["componentDefinition"]["componentsData"] = [surface_tag(tabs, params)]
    surface["componentDefinition"]["ignoreMousePresses"] = True
    for k, v in tabs[0].items():
        if k not in surface:
            surface[k] = copy.deepcopy(v)
    tabs.append(surface)
    json.dump(tui, open(tui_path, "w"), indent=4)

    ql = json.load(open(ql_path))
    sm = ql["Screen Mode Q-Links"]["map"]
    assert len(sm) == 1
    sm[0]["Bank Direction"] = "RowTopDown"
    # the ORGANELLE page: the controls in page order, so bank 1 = Knob 1-4
    order = ["Knob 1", "Knob 2", "Knob 3", "Knob 4", "Volume", "Encoder", "Patch", "Status", "Aux", "Push", "Foot",
             "MIDI", "MPC Screen", "Screen"]
    for q in range(1, 17):
        sm[0]["Q-Links"]["Q-Link %d" % q] = param_index(params, order[(q - 1) % len(order)])
    second = copy.deepcopy(sm[0])
    second["Tab"] = 2
    knobs = [param_index(params, "Knob %d" % k) for k in range(1, 5)]
    for q in range(1, 17):
        second["Q-Links"]["Q-Link %d" % q] = knobs[(q - 1) % 4]
    sm.append(second)
    json.dump(ql, open(ql_path, "w"), indent=4)
    print("skin_post: rows for Q-Link banks (bank 1 = Knob 1-4); SURFACE page added (marker %s)" % MARKER)


if __name__ == "__main__":
    main(sys.argv[1])

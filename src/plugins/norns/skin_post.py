#!/usr/bin/env python3
"""Post-process the SDK-generated skin for the norns plugin.

1. Q-Link banks run by rows, top row first ("RowTopDown"), so the Live II's four knobs drive E1 E2 E3 Level together;
   the focus rectangles become the four rows.
2. A second page, SURFACE: no controls, MPC's own touch handling off (ignoreMousePresses), and a unique background
   colour. The plugin's overlay (src/overlay) shows the norns surface only while that colour is on screen, i.e. only
   while this page is open. Its Q-Links are the same as the NORNS page's.

usage: skin_post.py "<plugin folder>/Plugin Skins"
"""
import json, sys, copy, os

MARKER = "ff0b1622"   # must match overlay::kMarkerRgb (0x0b1622)
ROW_BOUNDS = ["8 30 1264 140", "8 181 1264 140", "8 331 1264 140", "8 482 1264 140"]


def surface_tag(tabs, params_json):
    """A value control bound to the 'Surface' parameter on the SURFACE page: when MPC builds the page it asks that
    instance for the value text, which is how an instance learns that its SURFACE page is the one open."""
    params = json.load(open(params_json))["params"]
    idx = next(p["index"] for p in params if p["name"] == "Surface")
    src = next(c for c in tabs[0]["componentDefinition"]["componentsData"] if c["componentData"]["name"] == "Status")
    tag = copy.deepcopy(src)
    tag["componentData"]["name"] = "SurfaceTag"
    tag["handle remapping"]["map"][0]["value"] = "Parameter %d" % idx
    tag["bounds"]["acceptsHWFocus"] = "No"
    tag["bounds"]["bounds"] = "1150 540 120 80"   # under the overlay; the page ignores touches anyway
    return tag


def main(skins):
    tui_path, ql_path = os.path.join(skins, "TUI.json"), os.path.join(skins, "Q-Links.json")
    tui = json.load(open(tui_path))
    tabs = tui["pageData"]["tabs"]
    assert len(tabs) == 1, "expected the single generated NORNS page"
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
    # carry over any other keys of the generated tab's componentDefinition that the MPC may expect
    for k, v in tabs[0]["componentDefinition"].items():
        surface["componentDefinition"].setdefault(k, copy.deepcopy(v) if k not in ("componentsData",) else [])
    surface["componentDefinition"]["componentsData"] = [surface_tag(tabs, os.path.join(os.path.dirname(skins.rstrip("/")), "..", "params.json"))]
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
    second = copy.deepcopy(sm[0])
    second["Tab"] = 2
    # SURFACE: every bank is E1 E2 E3 Mix (parameters 0-3), so the knobs are the encoders whatever bank is selected
    for q in range(1, 17):
        second["Q-Links"]["Q-Link %d" % q] = (q - 1) % 4
    sm.append(second)
    json.dump(ql, open(ql_path, "w"), indent=4)
    print("skin_post: rows for Q-Link banks; SURFACE page added (marker %s)" % MARKER)


if __name__ == "__main__":
    main(sys.argv[1])

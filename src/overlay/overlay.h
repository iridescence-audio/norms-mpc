// overlay: a norns surface on the MPC Live II's own touchscreen (ROADMAP G3/G4).
//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// What was verified on the Live II (MPC OS 3.10.1, 2026-11-18, owner at the screen):
//  - G2: plane 38 on crtc 37 accepts an ARGB8888 dumb buffer through MPC's DRM master descriptor and is composed
//    above MPC's UI; MPC keeps working; switching the plane off removes it.
//  - geometry (read-only scanout capture): as the MPC is held the screen is 1280x800 landscape; MPC's header is
//    rows 0-109, a plugin page's content rows 110-737, the page tabs rows 738-799. The panel is portrait 800x1280:
//    a landscape pixel (u,v) is panel/buffer pixel (x = v, y = 1279 - u).
//  - touch: /dev/input/event0 (ILI2117, 0..2048, 10 slots) is not grabbed by MPC; raw x runs down the screen as held
//    (v = x * 800/2048), raw y runs right-to-left (u = (2048 - y) * 1280/2048).
//
// The surface covers the plugin page's content area (1280x628 as held) and is shown only while the plugin's SURFACE
// page is on screen: that page has no controls, ignores touches, and a unique background colour (kMarkerRgb, set by
// skin_post.py) that this module samples in MPC's own scanout a few times a second (read-only). Layout: a top strip
// with the norns screen at 3x and K1-K3, and a 16x8 grid across the full width below (80x52 cells); E1-E3 are the
// first Q-Link row. Every finger is tracked on its own, so keys and pads can be held together.
//
// One owner per process. Linux only (elsewhere start() fails). Thread use: the caller's thread only (the plugin's
// control thread); never the audio thread. Nothing of MPC's display state is changed besides our own plane.
#pragma once
#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace overlay {

constexpr uint32_t kMarkerRgb = 0x0b1622;   // SURFACE page background (skin_post.py MARKER)

struct Rect { int a0, b0, a1, b1; bool in(int a, int b) const { return a >= a0 && a < a1 && b >= b0 && b < b1; } };   // content area

struct Event { enum Kind { Key, Enc, Grid, Script, Fetch } kind; int n, v, y = 0; };   // as companion::Input; Script: n = index;
                                                                            // Fetch: n = GET MORE entry, -1 = all

class Surface {
  public:
    Surface() = default;
    ~Surface() { stop(); }
    Surface(const Surface &) = delete;
    Surface &operator=(const Surface &) = delete;

    bool start();                 // false: no display, plane busy, or another owner (error())
    void setScripts(const std::vector<std::string> &names, const std::vector<bool> &core = {}) { scripts_ = names; core_ = core; }
    // GET MORE: the scripts norms can download (setMore with names and a state each), and a line of status
    enum MoreState : uint8_t { MoreAvailable, MoreInstalled, MoreBusy, MoreFailed };
    void setMore(const std::vector<std::string> &names, const std::vector<uint8_t> &states, const std::string &status);
    void setCurrent(int index) { if (index != current_) { current_ = index; if (picker_ && visible_) drawPicker(); } }
    void setGridMode(bool on, std::vector<Event> &events);    // grid layout (grid scripts) or the big-screen layout
    void setHelp(const std::vector<std::string> &lines);       // shown by HELP
    void stop();                  // plane off, buffers freed, touch closed
    void releaseHeld(std::vector<Event> &events) { releaseAll(events); }   // key/pad releases for whatever is held
    bool running() const { return fd_ >= 0; }
    bool visible() const { return visible_; }
    const std::string &error() const { return err_; }

#ifdef OVERLAY_TEST
    // test hook: draw into caller memory (panel orientation, 628 x 1280 ARGB) without any device
    void renderForTest(uint32_t *buf, uint32_t pitchBytes, const uint8_t *screen, const uint8_t *grid, bool gridMode, int panel, int heldKey) {
        px_ = buf; pitch_ = pitchBytes; std::copy(screen, screen + 128 * 64, screen_); std::copy(grid, grid + 128, grid_);
        gridMode_ = gridMode; picker_ = panel == 1 || panel == 3; help_ = panel == 2; if (picker_) pickerOpenAtCurrent(); if (panel == 3) { pickMore_ = true; pickExtra_ = false; } if (heldKey >= 0) keyDown_[heldKey] = true; drawAll(); px_ = nullptr;
    }
#endif
    // call often (every ~1 ms is fine): page check (5 Hz), touch, redraws of what changed; appends input events
    void tick(double now, const uint8_t screen[128 * 64], uint32_t screenCount, const uint8_t grid[128], uint32_t gridCount,
              std::vector<Event> &events);

  private:
    struct Touch { int id = -1, x = 0, y = 0; bool down = false; int zone = -1, a0 = 0, b0 = 0, rest = 0; };
    void checkPage();
    void setVisible(bool on);
    void readTouch(std::vector<Event> &events);
    void contactDown(Touch &t, std::vector<Event> &events);
    void contactMove(Touch &t, std::vector<Event> &events);
    void contactUp(Touch &t, std::vector<Event> &events);
    void releaseAll(std::vector<Event> &events);
    void fill(int a0, int b0, int a1, int b1, uint32_t argb);   // content-area coordinates (a right, b down)
    void drawAll();
    void drawScreen(const uint8_t *screen);
    void drawGrid(bool all = false);
    void drawKey(int k);
    void drawScriptsButton();
    void drawHelpButton();
    void drawButton(const Rect &r, const std::string &label, bool on, bool labelBottom);
    void drawPicker();
    void drawHelp();
    void drawPanelOrContent();
    int pickerIndexAt(int a, int b) const;
    int pickerPerPage() const;
    Rect stripCell(int i) const;
    bool pickerJump(int letter);
    std::vector<int> pickerView() const;
    void pickerGeometry(int &top, int &rows, int &cw, int &ch) const;
    void pickerOpenAtCurrent();
    static constexpr int kPrevPage = -3, kNextPage = -4, kToCore = -5, kToExtra = -6, kToMore = -7, kGetAll = -8, kLetter = -100;
    bool strip() const { return pickExtra_ || pickMore_; }   // the list has the strip row on top
    Rect getAllCell() const;
    Rect moreStripCell() const;
    bool panelOpen() const { return picker_ || help_; }
    void drawText(int a, int b, const std::string &s, int scale, uint32_t argb);
    uint32_t scanoutPixel(int u, int v);

    int fd_ = -1, touchFd_ = -1;
    uint32_t plane_ = 0, crtc_ = 0, fb_ = 0, handle_ = 0, pitch_ = 0, crtcX_ = 0;
    uint64_t size_ = 0;
    void *px_ = nullptr;
    std::string err_;
    bool visible_ = false;
    double nextCheck_ = 0;
    // MPC's scanout buffers, mapped read-only for the marker check (cached per framebuffer id)
    struct Scan { uint32_t fbId = 0, handle = 0, pitch = 0, width = 0, height = 0; uint64_t bytes = 0; void *p = nullptr; };
    Scan scans_[4];
    // state shown
    uint8_t screen_[128 * 64] = {}, grid_[128] = {};
    int8_t drawnLevel_[128] = {};
    bool drawnHeld_[128] = {};
    uint32_t screenCount_ = ~0u, gridCount_ = ~0u;
    bool keyDown_[3] = {}, padDown_[128] = {};
    int keyHolders_[3] = {}, padHolders_[128] = {};   // fingers on each key / pad
    Touch touch_[10];
    std::vector<std::string> scripts_;
    std::vector<bool> core_;              // per script: in the CORE group (else EXTRA)
    bool pickExtra_ = false;              // the list shows the EXTRA group
    bool pickMore_ = false;               // the list shows GET MORE (the scripts norms can download)
    std::vector<std::string> moreNames_;
    std::vector<uint8_t> moreStates_;
    std::string moreStatus_;
    int current_ = -1;
    bool picker_ = false;                 // the script list is open
    bool help_ = false;                   // the help text is open
    bool gridMode_ = true;                // layout with the grid (grid scripts) or with the big screen
    int helpPage_ = 0, pickPage_ = 0;
    std::vector<std::string> helpLines_;
    int slot_ = 0;
};

} // namespace overlay

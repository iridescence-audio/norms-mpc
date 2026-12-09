// orgsurface: the Organelle's panel on the MPC Live II's own touchscreen (the plugin's SURFACE page).
//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// A fork of src/overlay (the norns surface; the DRM plane, page detection and touch code are the same, verified on
// the Live II, see overlay.h): only the layout and the controls differ. The norns plugin's own copy is untouched.
//
// Layout (content area 1280x628 as held, a rightwards, b downwards):
//   top left   the OLED at 4x (512x256)
//   top right  four knob tiles (values; turned with Q-Links 1-4, or dragged up/down), then a row of buttons:
//              encoder < PUSH >, the LED, FOOT (footswitch), PATCHES (the patch list), INFO (the patch's notes)
//   bottom     AUX and two octaves of keys (24), every finger tracked on its own
// The patch list and the notes open over the keys.
//
// Coexisting with the norns surface in the same MPC process: both use a free overlay plane while their own page is
// on screen (different marker colours). A plugin that leaves its page switches its plane off, so this surface
// checks each time it looks at the page that its buffer is still on the plane, and puts it back if not; when it
// leaves its page it switches the plane off only if its own buffer is still on it.
//
// Thread use: the caller's thread only (the plugin's control thread); never the audio thread.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace orgsurface {

constexpr uint32_t kMarkerRgb = 0x221a0b;   // SURFACE page background (the Organelle plugin's skin_post.py)

struct Rect { int a0, b0, a1, b1; bool in(int a, int b) const { return a >= a0 && a < a1 && b >= b0 && b < b1; } };

struct Event {
    enum Kind { Key, Enc, Push, Foot, Knob, Patch } kind;
    int n = 0, v = 0;   // Key: n 0 (aux) - 24, v down; Enc: v +1/-1; Push/Foot: v down; Knob: n 0-3; Patch: n index
    float f = 0;        // Knob: new value 0-1
};

class Surface {
  public:
    Surface() = default;
    ~Surface() { stop(); }
    Surface(const Surface &) = delete;
    Surface &operator=(const Surface &) = delete;

    bool start();
    void stop();
    bool running() const { return fd_ >= 0; }
    bool visible() const { return visible_; }
    const std::string &error() const { return err_; }

    void setPatches(const std::vector<std::string> &names, const std::vector<bool> &core);
    void setCurrent(int index) { if (index != current_) { current_ = index; if (picker_ && visible_) drawPicker(); } }
    void setInfo(const std::vector<std::string> &lines);
    void releaseHeld(std::vector<Event> &events) { releaseAll(events); }

    // call every ~1 ms: page check (5 Hz), touch, redraws of what changed; appends input events
    void tick(double now, const uint8_t screen[128 * 64], uint32_t screenCount, const float knobs[4], int led,
              std::vector<Event> &events);

#ifdef ORGSURFACE_TEST
    // test hook: draw into caller memory (panel orientation, 628 x 1280 ARGB) without any device
    void renderForTest(uint32_t *buf, uint32_t pitchBytes, const uint8_t *screen, const float *knobs, int led, int panel,
                       int heldKey) {
        px_ = buf; pitch_ = pitchBytes;
        for (int i = 0; i < 128 * 64; i++) screen_[i] = screen[i];
        for (int k = 0; k < 4; k++) knobs_[k] = knobs[k];
        led_ = led; picker_ = panel == 1; info_ = panel == 2;
        if (heldKey >= 0) keyDown_[heldKey] = true;
        drawAll(); px_ = nullptr;
    }
#endif

  private:
    struct Touch { int id = -1, x = 0, y = 0; bool down = false; int zone = -1, b0 = 0; float k0 = 0; };
    void checkPage();
    void setVisible(bool on);
    void readTouch(std::vector<Event> &events);
    void contactDown(Touch &t, std::vector<Event> &events);
    void contactMove(Touch &t, std::vector<Event> &events);
    void contactUp(Touch &t, std::vector<Event> &events);
    void releaseAll(std::vector<Event> &events);
    void fill(int a0, int b0, int a1, int b1, uint32_t argb);
    void drawText(int a, int b, const std::string &s, int scale, uint32_t argb);
    void drawAll();
    void drawScreen();
    void drawKnob(int k);
    void drawButtons();
    void drawButton(const Rect &r, const std::string &label, bool on, uint32_t accent = 0);
    void drawLed();
    void drawKeys();
    void drawKey(int k);
    void drawPanelOrKeys();
    void drawPicker();
    void drawInfo();
    int keyAt(int a, int b) const;   // 0 aux, 1-24, -1
    // patch list (the norns surface's script list: CHECKED group first, then ALL with an A-Z strip)
    std::vector<int> pickerView() const;
    int pickerPerPage() const;
    Rect stripCell(int c) const;
    void pickerGeometry(int &top, int &rows, int &cw, int &ch) const;
    int pickerIndexAt(int a, int b) const;
    bool pickerJump(int letter);
    void pickerOpenAtCurrent();
    static constexpr int kPrevPage = -3, kNextPage = -4, kToCore = -5, kToExtra = -6, kLetter = -100;
    uint32_t scanoutPixel(int u, int v);
    bool planeShowsUs();

    int fd_ = -1, touchFd_ = -1;
    uint32_t plane_ = 0, crtc_ = 0, fb_ = 0, handle_ = 0, pitch_ = 0, crtcX_ = 0;
    uint64_t size_ = 0;
    void *px_ = nullptr;
    std::string err_;
    bool visible_ = false;
    double nextCheck_ = 0;
    struct Scan { uint32_t fbId = 0, handle = 0, pitch = 0, width = 0, height = 0; uint64_t bytes = 0; void *p = nullptr; };
    Scan scans_[4];
    uint8_t screen_[128 * 64] = {};
    uint32_t screenCount_ = ~0u;
    float knobs_[4] = {-1, -1, -1, -1};
    int led_ = -1;
    bool keyDown_[25] = {};
    int keyHolders_[25] = {};
    bool pushDown_ = false, footDown_ = false;
    int pushHolders_ = 0, footHolders_ = 0;
    Touch touch_[10];
    std::vector<std::string> patches_;
    std::vector<bool> core_;
    bool pickExtra_ = false, picker_ = false, info_ = false;
    int current_ = -1, pickPage_ = 0, infoPage_ = 0;
    std::vector<std::string> infoLines_;
    int slot_ = 0;
};

} // namespace orgsurface

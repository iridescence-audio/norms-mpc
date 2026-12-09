// SPDX-License-Identifier: GPL-3.0-or-later
// The DRM plane, page detection, touch reading and 5x7 font are copied from src/overlay/overlay.cpp (the norns
// surface, verified on the Live II); layout, controls and the plane hand-over checks are the Organelle's.
#include "orgsurface.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#if defined(__linux__)
#include <dirent.h>
#include <fcntl.h>
#include <linux/input.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace orgsurface {

namespace {
std::atomic<bool> g_owner{false};   // one Organelle surface per process

constexpr int kA = 1280, kB = 628, kTop = 110;
// layout, content-area coordinates
const Rect kScreen = {12, 10, 12 + 512, 10 + 256};
constexpr int kScale = 4;
Rect knobRect(int k) { const int a0 = 540 + k * 186; return {a0, 10, a0 + 174, 130}; }
const Rect kEncDown = {540, 142, 636, 266}, kPush = {646, 142, 774, 266}, kEncUp = {784, 142, 880, 266},
           kLedR = {890, 142, 962, 266}, kFoot = {972, 142, 1060, 266}, kPatches = {1070, 142, 1272, 200},
           kInfo = {1070, 208, 1272, 266};
const Rect kAux = {12, 282, 108, 620};
constexpr int kWhiteA0 = 120, kWhiteA1 = 1272, kKeyB0 = 282, kKeyB1 = 620, kBlackB1 = 482, kBlackW = 52;
const Rect kPanel = {0, 276, kA, kB};
constexpr int kPickCols = 4, kPickRows = 5, kPickGap = 8, kStripUnits = 31, kStripH = 44;
constexpr uint32_t kBg = 0xFF101010, kFrame = 0xFF2C2C2C, kBtnUp = 0xFF2A2E35, kBtnDown = 0xFFE8E8E8,
                   kWhite = 0xFFE4E2DA, kWhiteDown = 0xFF5DCAA5, kBlack = 0xFF24262B, kBlackDown = 0xFF1D9E75,
                   kTeal = 0xFF5DCAA5, kMuted = 0xFF888780;
constexpr int kSemi[7] = {0, 2, 4, 5, 7, 9, 11};
int whiteA(int i) { return kWhiteA0 + i * (kWhiteA1 - kWhiteA0) / 14; }
// black keys sit on the boundaries before white keys 1, 2, 4, 5, 6 of each octave
bool blackAt(int boundary) { const int w = boundary % 7; return w == 1 || w == 2 || w == 4 || w == 5 || w == 6; }
int whiteKeyNumber(int i) { return 1 + (i / 7) * 12 + kSemi[i % 7]; }
int blackKeyNumber(int boundary) { return whiteKeyNumber(boundary - 1) + 1; }
Rect blackRect(int boundary) { const int c = whiteA(boundary); return {c - kBlackW / 2, kKeyB0, c + kBlackW / 2, kBlackB1}; }
uint32_t ledColour(int c) {
    switch (c) {   // the Organelle's LED codes
    case 1: return 0xFFE24B4A; case 2: return 0xFFEFC027; case 3: return 0xFF4CC04A; case 4: return 0xFF4AC8D8;
    case 5: return 0xFF3A6AE8; case 6: return 0xFFB04AD8; case 7: return 0xFFF0F0F0; default: return 0xFF303030;
    }
}

// 5x7 pixel font for labels (rows top to bottom, bit 4 = left column); lower case drawn as upper case
const uint8_t *glyph(char c) {
    static const uint8_t az[26][7] = {
        {0x0E,0x11,0x11,0x1F,0x11,0x11,0x11},{0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E},{0x0E,0x11,0x10,0x10,0x10,0x11,0x0E},
        {0x1E,0x11,0x11,0x11,0x11,0x11,0x1E},{0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F},{0x1F,0x10,0x10,0x1E,0x10,0x10,0x10},
        {0x0E,0x11,0x10,0x17,0x11,0x11,0x0F},{0x11,0x11,0x11,0x1F,0x11,0x11,0x11},{0x0E,0x04,0x04,0x04,0x04,0x04,0x0E},
        {0x07,0x02,0x02,0x02,0x02,0x12,0x0C},{0x11,0x12,0x14,0x18,0x14,0x12,0x11},{0x10,0x10,0x10,0x10,0x10,0x10,0x1F},
        {0x11,0x1B,0x15,0x15,0x11,0x11,0x11},{0x11,0x11,0x19,0x15,0x13,0x11,0x11},{0x0E,0x11,0x11,0x11,0x11,0x11,0x0E},
        {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10},{0x0E,0x11,0x11,0x11,0x15,0x12,0x0D},{0x1E,0x11,0x11,0x1E,0x14,0x12,0x11},
        {0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E},{0x1F,0x04,0x04,0x04,0x04,0x04,0x04},{0x11,0x11,0x11,0x11,0x11,0x11,0x0E},
        {0x11,0x11,0x11,0x11,0x11,0x0A,0x04},{0x11,0x11,0x11,0x15,0x15,0x15,0x0A},{0x11,0x11,0x0A,0x04,0x0A,0x11,0x11},
        {0x11,0x11,0x11,0x0A,0x04,0x04,0x04},{0x1F,0x01,0x02,0x04,0x08,0x10,0x1F}};
    static const uint8_t d09[10][7] = {
        {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E},{0x04,0x0C,0x04,0x04,0x04,0x04,0x0E},{0x0E,0x11,0x01,0x02,0x04,0x08,0x1F},
        {0x1F,0x02,0x04,0x02,0x01,0x11,0x0E},{0x02,0x06,0x0A,0x12,0x1F,0x02,0x02},{0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E},
        {0x06,0x08,0x10,0x1E,0x11,0x11,0x0E},{0x1F,0x01,0x02,0x04,0x08,0x08,0x08},{0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E},
        {0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C}};
    static const uint8_t dash[7] = {0,0,0,0x1F,0,0,0}, slash[7] = {0x01,0x01,0x02,0x04,0x08,0x10,0x10},
                         under[7] = {0,0,0,0,0,0,0x1F}, dot[7] = {0,0,0,0,0,0x0C,0x0C}, space[7] = {0},
                         ques[7] = {0x0E,0x11,0x01,0x02,0x04,0,0x04}, colon[7] = {0,0x0C,0x0C,0,0x0C,0x0C,0},
                         lpar[7] = {0x02,0x04,0x08,0x08,0x08,0x04,0x02}, rpar[7] = {0x08,0x04,0x02,0x02,0x02,0x04,0x08},
                         plus[7] = {0,0x04,0x04,0x1F,0x04,0x04,0}, equal[7] = {0,0,0x1F,0,0x1F,0,0},
                         comma[7] = {0,0,0,0,0x0C,0x04,0x08}, excl[7] = {0x04,0x04,0x04,0x04,0x04,0,0x04},
                         apos[7] = {0x04,0x04,0x08,0,0,0,0}, quot[7] = {0x0A,0x0A,0,0,0,0,0},
                         gt[7] = {0x08,0x04,0x02,0x01,0x02,0x04,0x08}, lt[7] = {0x02,0x04,0x08,0x10,0x08,0x04,0x02},
                         amp[7] = {0x0C,0x12,0x14,0x08,0x15,0x12,0x0D}, at[7] = {0x0E,0x11,0x17,0x15,0x17,0x10,0x0E},
                         hash[7] = {0x0A,0x0A,0x1F,0x0A,0x1F,0x0A,0x0A}, star[7] = {0,0x04,0x15,0x0E,0x15,0x04,0},
                         pct[7] = {0x18,0x19,0x02,0x04,0x08,0x13,0x03}, lbr[7] = {0x0E,0x08,0x08,0x08,0x08,0x08,0x0E},
                         rbr[7] = {0x0E,0x02,0x02,0x02,0x02,0x02,0x0E}, semi[7] = {0,0x0C,0x0C,0,0x0C,0x04,0x08},
                         tilde[7] = {0,0,0x08,0x15,0x02,0,0}, pipe[7] = {0x04,0x04,0x04,0x04,0x04,0x04,0x04};
    if (c >= 'a' && c <= 'z') return az[c - 'a'];
    if (c >= 'A' && c <= 'Z') return az[c - 'A'];
    if (c >= '0' && c <= '9') return d09[c - '0'];
    switch (c) {
    case '-': return dash; case '/': return slash; case '_': return under; case '.': return dot; case ' ': return space;
    case ':': return colon; case '(': return lpar; case ')': return rpar; case '+': return plus; case '=': return equal;
    case ',': return comma; case '!': return excl; case '\'': return apos; case '"': return quot; case '>': return gt;
    case '<': return lt; case '&': return amp; case '@': return at; case '#': return hash; case '*': return star;
    case '%': return pct; case '[': return lbr; case ']': return rbr; case ';': return semi; case '~': return tilde;
    case '|': return pipe;
    }
    return ques;
}

} // namespace

#if defined(__linux__)
namespace {
struct version_t { int major, minor, patch; size_t name_len; char *name; size_t date_len; char *date; size_t desc_len; char *desc; };
struct card_res_t { uint64_t fb_ptr, crtc_ptr, conn_ptr, enc_ptr; uint32_t n_fbs, n_crtcs, n_conns, n_encs, min_w, max_w, min_h, max_h; };
struct modeinfo_t { uint32_t clock; uint16_t hd, hss, hse, ht, hsk, vd, vss, vse, vt, vsc; uint32_t vrefresh, flags, type; char name[32]; };
struct crtc_t { uint64_t set_conn_ptr; uint32_t n_conns, crtc_id, fb_id, x, y, gamma_size, mode_valid; modeinfo_t mode; };
struct plane_t { uint32_t plane_id, crtc_id, fb_id, possible_crtcs, gamma_size, n_formats; uint64_t format_ptr; };
struct create_dumb_t { uint32_t height, width, bpp, flags, handle, pitch; uint64_t size; };
struct map_dumb_t { uint32_t handle, pad; uint64_t offset; };
struct destroy_dumb_t { uint32_t handle; };
struct gem_close_t { uint32_t handle, pad; };
struct fb_cmd2_t { uint32_t fb_id, width, height, pixel_format, flags; uint32_t handles[4], pitches[4], offsets[4]; uint64_t modifier[4]; };
struct set_plane_t { uint32_t plane_id, crtc_id, fb_id, flags; int32_t crtc_x, crtc_y; uint32_t crtc_w, crtc_h, src_x, src_y, src_h, src_w; };
#define D_IOWR(nr, T) _IOWR('d', nr, T)
#define D_IOW(nr, T) _IOW('d', nr, T)
const unsigned long IOC_VERSION = D_IOWR(0x00, version_t);
const unsigned long IOC_GEM_CLOSE = D_IOW(0x09, gem_close_t);
const unsigned long IOC_GETRESOURCES = D_IOWR(0xA0, card_res_t);
const unsigned long IOC_GETCRTC = D_IOWR(0xA1, crtc_t);
const unsigned long IOC_RMFB = D_IOWR(0xAF, unsigned int);
const unsigned long IOC_CREATE_DUMB = D_IOWR(0xB2, create_dumb_t);
const unsigned long IOC_MAP_DUMB = D_IOWR(0xB3, map_dumb_t);
const unsigned long IOC_DESTROY_DUMB = D_IOWR(0xB4, destroy_dumb_t);
const unsigned long IOC_GETPLANE = D_IOWR(0xB6, plane_t);
const unsigned long IOC_SETPLANE = D_IOWR(0xB7, set_plane_t);
const unsigned long IOC_ADDFB2 = D_IOWR(0xB8, fb_cmd2_t);
const unsigned long IOC_GETFB2 = D_IOWR(0xCE, fb_cmd2_t);
const uint32_t FMT_AR24 = 'A' | ('R' << 8) | ('2' << 16) | ((uint32_t)'4' << 24);

// MPC's own descriptor for the scanout device, found among our process's descriptors, duplicated
int dupDisplayFd() {
    DIR *d = opendir("/proc/self/fd");
    if (!d) return -1;
    int out = -1;
    while (dirent *e = readdir(d)) {
        char path[64], target[128] = {0};
        std::snprintf(path, sizeof path, "/proc/self/fd/%s", e->d_name);
        const ssize_t n = readlink(path, target, sizeof target - 1);
        if (n <= 0 || std::strncmp(target, "/dev/dri/card", 13) != 0) continue;
        const int fd = std::atoi(e->d_name);
        char name[32] = {0};
        version_t v{}; v.name = name; v.name_len = sizeof name - 1;
        if (ioctl(fd, IOC_VERSION, &v) != 0 || std::strcmp(name, "rockchip") != 0) continue;
        out = fcntl(fd, F_DUPFD_CLOEXEC, 0);
        break;
    }
    closedir(d);
    return out;
}
} // namespace

bool Surface::start() {
    if (running()) return true;
    bool expected = false;
    if (!g_owner.compare_exchange_strong(expected, true)) { err_ = "another instance shows the surface"; return false; }
    auto fail = [&](const char *what) { err_ = what; stop(); return false; };
    fd_ = dupDisplayFd();
    if (fd_ < 0) { g_owner.store(false); err_ = "no display device"; return false; }
    uint32_t crtcs[8] = {};
    card_res_t res{}; res.crtc_ptr = (uint64_t)(uintptr_t)crtcs; res.n_crtcs = 8;
    if (ioctl(fd_, IOC_GETRESOURCES, &res) != 0) return fail("display resources unreadable");
    int crtcIndex = -1;
    crtc_t active{};
    for (uint32_t i = 0; i < res.n_crtcs && i < 8; i++) {
        crtc_t c{}; c.crtc_id = crtcs[i];
        if (ioctl(fd_, IOC_GETCRTC, &c) == 0 && c.mode_valid && c.fb_id) { crtc_ = c.crtc_id; crtcIndex = (int)i; active = c; break; }
    }
    if (crtcIndex < 0) return fail("no active display");
    if (active.mode.hd != 800 || active.mode.vd != 1280) return fail("not the Live II panel layout");
    // the idle ARGB overlay planes found on the Live II. A plane the norns surface shows right now is busy; one it
    // uses while its page is closed looks free, and both surfaces only show while their own page is open.
    for (uint32_t id : {40u, 38u}) {
        uint32_t fmts[32] = {};
        plane_t p{}; p.plane_id = id; p.format_ptr = (uint64_t)(uintptr_t)fmts; p.n_formats = 32;
        if (ioctl(fd_, IOC_GETPLANE, &p) != 0) continue;
        if (p.crtc_id || p.fb_id || !(p.possible_crtcs & (1u << crtcIndex))) continue;
        bool argb = false;
        for (uint32_t k = 0; k < p.n_formats && k < 32; k++) argb |= fmts[k] == FMT_AR24;
        if (argb) { plane_ = id; break; }
    }
    if (!plane_) return fail("no free overlay plane");
    create_dumb_t cd{}; cd.width = kB; cd.height = kA; cd.bpp = 32;
    if (ioctl(fd_, IOC_CREATE_DUMB, &cd) != 0) return fail("no display buffer");
    handle_ = cd.handle; pitch_ = cd.pitch; size_ = cd.size;
    map_dumb_t md{}; md.handle = handle_;
    if (ioctl(fd_, IOC_MAP_DUMB, &md) != 0) return fail("display buffer not mappable");
    px_ = mmap(nullptr, size_, PROT_READ | PROT_WRITE, MAP_SHARED, fd_, (off_t)md.offset);
    if (px_ == MAP_FAILED) { px_ = nullptr; return fail("display buffer not mappable"); }
    fb_cmd2_t fb{}; fb.width = kB; fb.height = kA; fb.pixel_format = FMT_AR24; fb.handles[0] = handle_; fb.pitches[0] = pitch_;
    if (ioctl(fd_, IOC_ADDFB2, &fb) != 0) return fail("framebuffer refused");
    fb_ = fb.fb_id;
    crtcX_ = kTop;
    touchFd_ = open("/dev/input/event0", O_RDONLY | O_NONBLOCK | O_CLOEXEC);   // read only, never grabbed
    drawAll();
    visible_ = false;
    nextCheck_ = 0;
    err_.clear();
    return true;
}

bool Surface::planeShowsUs() {
    plane_t p{}; p.plane_id = plane_;
    return ioctl(fd_, IOC_GETPLANE, &p) == 0 && p.fb_id == fb_;
}

void Surface::stop() {
    if (fd_ >= 0) {
        if (visible_ && plane_ && planeShowsUs()) { set_plane_t off{}; off.plane_id = plane_; ioctl(fd_, IOC_SETPLANE, &off); }
        if (fb_) { unsigned int id = fb_; ioctl(fd_, IOC_RMFB, &id); }
        if (px_) munmap(px_, size_);
        if (handle_) { destroy_dumb_t dd{handle_}; ioctl(fd_, IOC_DESTROY_DUMB, &dd); }
        for (auto &s : scans_) {
            if (s.p) munmap(s.p, s.bytes);
            if (s.handle) { gem_close_t gc{s.handle, 0}; ioctl(fd_, IOC_GEM_CLOSE, &gc); }
            s = Scan{};
        }
        close(fd_);
        g_owner.store(false);
    }
    if (touchFd_ >= 0) close(touchFd_);
    touchFd_ = fd_ = -1;
    plane_ = crtc_ = fb_ = handle_ = pitch_ = 0; size_ = 0; px_ = nullptr; visible_ = false;
    for (auto &t : touch_) t = Touch{};
    std::memset(keyHolders_, 0, sizeof keyHolders_); std::memset(keyDown_, 0, sizeof keyDown_);
    pushDown_ = footDown_ = false; pushHolders_ = footHolders_ = 0;
    screenCount_ = ~0u; led_ = -1; for (auto &k : knobs_) k = -1;
}

uint32_t Surface::scanoutPixel(int u, int v) {
    crtc_t c{}; c.crtc_id = crtc_;
    if (ioctl(fd_, IOC_GETCRTC, &c) != 0 || !c.fb_id) return 0xFFFFFFFFu;
    Scan *s = nullptr;
    for (auto &e : scans_) if (e.fbId == c.fb_id && e.p) s = &e;
    if (!s) {
        Scan *slot = &scans_[0];
        for (auto &e : scans_) if (!e.p) { slot = &e; break; }
        if (slot->p) {
            munmap(slot->p, slot->bytes);
            gem_close_t gc{slot->handle, 0}; ioctl(fd_, IOC_GEM_CLOSE, &gc);
            *slot = Scan{};
        }
        fb_cmd2_t fb{}; fb.fb_id = c.fb_id;
        if (ioctl(fd_, IOC_GETFB2, &fb) != 0 || !fb.handles[0]) return 0xFFFFFFFFu;
        map_dumb_t md{}; md.handle = fb.handles[0];
        void *p = MAP_FAILED;
        const uint64_t bytes = (uint64_t)fb.pitches[0] * fb.height;
        if (ioctl(fd_, IOC_MAP_DUMB, &md) == 0) p = mmap(nullptr, bytes, PROT_READ, MAP_SHARED, fd_, (off_t)md.offset);
        if (p == MAP_FAILED) { gem_close_t gc{fb.handles[0], 0}; ioctl(fd_, IOC_GEM_CLOSE, &gc); return 0xFFFFFFFFu; }
        *slot = Scan{c.fb_id, fb.handles[0], fb.pitches[0], fb.width, fb.height, bytes, p};
        s = slot;
    }
    const int x = v, y = 1279 - u;
    if (x < 0 || y < 0 || (uint32_t)x >= s->width || (uint32_t)y >= s->height) return 0xFFFFFFFFu;
    return ((const uint32_t *)s->p)[(size_t)y * (s->pitch / 4) + (size_t)x] & 0xFFFFFFu;
}

void Surface::checkPage() {
    // three points of the page background, away from the overlay's own drawing (the overlay is composed above the
    // scanout, so the marker stays readable underneath it) and from where MPC draws Q-Link rectangles
    const int pts[3][2] = {{6, kTop + 6}, {640, kTop + kB - 8}, {1180, kTop + 300}};
    int hits = 0;
    for (auto &p : pts) hits += scanoutPixel(p[0], p[1]) == kMarkerRgb;
    const bool on = hits >= 2;
    if (on && visible_ && !planeShowsUs()) visible_ = false;   // another surface switched our plane off: back on
    setVisible(on);
}

void Surface::setVisible(bool on) {
    if (on == visible_) return;
    set_plane_t sp{}; sp.plane_id = plane_;
    if (on) {
        sp.crtc_id = crtc_; sp.fb_id = fb_; sp.crtc_x = (int32_t)crtcX_; sp.crtc_y = 0; sp.crtc_w = kB; sp.crtc_h = kA;
        sp.src_w = (uint32_t)kB << 16; sp.src_h = (uint32_t)kA << 16;
        drawAll();
    } else if (!planeShowsUs()) {   // someone else's buffer is on the plane now: leave it
        visible_ = false;
        return;
    }
    if (ioctl(fd_, IOC_SETPLANE, &sp) == 0) visible_ = on;
}

void Surface::readTouch(std::vector<Event> &events) {
    if (touchFd_ < 0) return;
    input_event ev[64];
    for (;;) {
        const ssize_t n = read(touchFd_, ev, sizeof ev);
        if (n <= 0) break;
        for (ssize_t i = 0; i < n / (ssize_t)sizeof(input_event); i++) {
            const input_event &e = ev[i];
            if (e.type == EV_ABS) {
                if (e.code == ABS_MT_SLOT) slot_ = e.value >= 0 && e.value < 10 ? e.value : 0;
                else if (e.code == ABS_MT_TRACKING_ID) touch_[slot_].id = e.value;
                else if (e.code == ABS_MT_POSITION_X) touch_[slot_].x = e.value;
                else if (e.code == ABS_MT_POSITION_Y) touch_[slot_].y = e.value;
            } else if (e.type == EV_SYN && e.code == SYN_REPORT) {
                for (auto &t : touch_) {
                    if (t.id >= 0 && !t.down) { t.down = true; contactDown(t, events); }
                    else if (t.id >= 0 && t.down) contactMove(t, events);
                    else if (t.id < 0 && t.down) { contactUp(t, events); t.down = false; }
                }
            }
        }
    }
}
#else
bool Surface::start() { err_ = "the MPC surface exists only on the device"; return false; }
void Surface::stop() {}
bool Surface::planeShowsUs() { return false; }
uint32_t Surface::scanoutPixel(int, int) { return 0xFFFFFFFFu; }
void Surface::checkPage() {}
void Surface::setVisible(bool) {}
void Surface::readTouch(std::vector<Event> &) {}
#endif

// ------------------------------------------------------------------------------------------------ drawing
void Surface::fill(int a0, int b0, int a1, int b1, uint32_t argb) {
    if (!px_) return;
    a0 = std::max(a0, 0); b0 = std::max(b0, 0); a1 = std::min(a1, kA); b1 = std::min(b1, kB);
    const uint32_t stride = pitch_ / 4;
    uint32_t *buf = (uint32_t *)px_;
    for (int a = a0; a < a1; a++) {
        uint32_t *row = buf + (size_t)(kA - 1 - a) * stride;   // buffer y = 1279 - a, x = b
        for (int b = b0; b < b1; b++) row[b] = argb;
    }
}

void Surface::drawText(int a, int b, const std::string &str, int scale, uint32_t argb) {
    for (char c : str) {
        const uint8_t *g = glyph((unsigned char)c < 0x80 ? c : ' ');
        for (int row = 0; row < 7; row++)
            for (int col = 0; col < 5; col++)
                if (g[row] & (0x10 >> col)) fill(a + col * scale, b + row * scale, a + (col + 1) * scale, b + (row + 1) * scale, argb);
        a += 6 * scale;
    }
}

void Surface::drawScreen() {
    fill(kScreen.a0 - 4, kScreen.b0 - 4, kScreen.a1 + 4, kScreen.b1 + 4, kFrame);
    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 128; x++) {
            const int a = kScreen.a0 + x * kScale, b = kScreen.b0 + y * kScale;
            fill(a, b, a + kScale, b + kScale, screen_[y * 128 + x] ? 0xFFFFFFFF : 0xFF000000);
        }
}

void Surface::drawKnob(int k) {
    const Rect r = knobRect(k);
    fill(r.a0, r.b0, r.a1, r.b1, kFrame);
    fill(r.a0 + 2, r.b0 + 2, r.a1 - 2, r.b1 - 2, 0xFF22252B);
    drawText(r.a0 + 14, r.b0 + 14, "KNOB " + std::to_string(k + 1), 2, kMuted);
    const float v = std::min(1.f, std::max(0.f, knobs_[k]));
    const int w = r.a1 - r.a0 - 28;
    fill(r.a0 + 14, r.b0 + 44, r.a1 - 14, r.b0 + 54, 0xFF444441);
    fill(r.a0 + 14, r.b0 + 44, r.a0 + 14 + (int)std::lround(w * v), r.b0 + 54, kTeal);
    char buf[16]; std::snprintf(buf, sizeof buf, "%.2f", v);
    drawText(r.a0 + 14, r.b0 + 70, buf, 4, 0xFFF1EFE8);
}

void Surface::drawButton(const Rect &r, const std::string &label, bool on, uint32_t accent) {
    fill(r.a0, r.b0, r.a1, r.b1, on ? kBtnDown : 0xFF5F5E5A);
    if (!on) fill(r.a0 + 2, r.b0 + 2, r.a1 - 2, r.b1 - 2, accent ? accent : kBtnUp);
    int scale = 3;
    if ((int)label.size() * 6 * scale > r.a1 - r.a0 - 12) scale = 2;
    const int w = (int)label.size() * 6 * scale - scale;
    drawText((r.a0 + r.a1 - w) / 2, (r.b0 + r.b1) / 2 - 7 * scale / 2, label, scale, on ? 0xFF202020 : 0xFFF1EFE8);
}

void Surface::drawLed() {
    fill(kLedR.a0, kLedR.b0, kLedR.a1, kLedR.b1, 0xFF22252B);
    const int ca = (kLedR.a0 + kLedR.a1) / 2, cb = kLedR.b0 + 44, r = 16;
    const uint32_t col = ledColour(led_);
    for (int db = -r; db <= r; db++) {
        const int half = (int)std::sqrt((double)(r * r - db * db));
        fill(ca - half, cb + db, ca + half + 1, cb + db + 1, col);
    }
    drawText(ca - 17, kLedR.b1 - 30, "LED", 2, kMuted);
}

void Surface::drawButtons() {
    drawButton(kEncDown, "<", false);
    drawButton(kPush, "PUSH", pushDown_);
    drawButton(kEncUp, ">", false);
    drawLed();
    drawButton(kFoot, "FOOT", footDown_);
    drawButton(kPatches, "PATCHES", picker_, 0xFF2A3A50);
    drawButton(kInfo, "INFO", info_, 0xFF2A3A50);
}

void Surface::drawKey(int k) { (void)k; drawKeys(); }   // black keys overlap white ones: redraw the keyboard

void Surface::drawKeys() {
    if (picker_ || info_) return;
    drawButton(kAux, "AUX", keyDown_[0], 0xFF2A2E35);
    fill(kWhiteA0 - 4, kKeyB0 - 4, kWhiteA1 + 4, kKeyB1 + 4, kBg);
    for (int i = 0; i < 14; i++) {
        const int a0 = whiteA(i) + 1, a1 = whiteA(i + 1) - 1, key = whiteKeyNumber(i);
        fill(a0, kKeyB0, a1, kKeyB1, keyDown_[key] ? kWhiteDown : kWhite);
    }
    for (int b = 1; b < 14; b++) {
        if (!blackAt(b)) continue;
        const Rect r = blackRect(b);
        fill(r.a0, r.b0, r.a1, r.b1, keyDown_[blackKeyNumber(b)] ? kBlackDown : kBlack);
    }
}

void Surface::drawPanelOrKeys() {
    fill(kPanel.a0, kPanel.b0, kPanel.a1, kPanel.b1, kBg);
    if (picker_) drawPicker();
    else if (info_) drawInfo();
    else drawKeys();
}

void Surface::drawAll() {
    fill(0, 0, kA, kB, kBg);
    drawScreen();
    for (int k = 0; k < 4; k++) drawKnob(k);
    drawButtons();
    drawPanelOrKeys();
}

int Surface::keyAt(int a, int b) const {
    if (kAux.in(a, b)) return 0;
    if (b < kKeyB0 || b >= kKeyB1 || a < kWhiteA0 || a >= kWhiteA1) return -1;
    if (b < kBlackB1)
        for (int bd = 1; bd < 14; bd++) if (blackAt(bd) && blackRect(bd).in(a, b)) return blackKeyNumber(bd);
    for (int i = 0; i < 14; i++) if (a >= whiteA(i) && a < whiteA(i + 1)) return whiteKeyNumber(i);
    return -1;
}

// ------------------------------------------------------------------------------------------------ patch list
static int letterOf(const std::string &name) {
    const size_t s = name.rfind('/');
    const char c = name.empty() ? '#' : name[s == std::string::npos ? 0 : s + 1];
    if (c >= 'a' && c <= 'z') return c - 'a' + 1;
    if (c >= 'A' && c <= 'Z') return c - 'A' + 1;
    return 0;
}

void Surface::setPatches(const std::vector<std::string> &names, const std::vector<bool> &core) {
    patches_ = names; core_ = core;
    if (picker_ && visible_) drawPicker();
}

void Surface::setInfo(const std::vector<std::string> &lines) {
    infoLines_ = lines; infoPage_ = 0;
    if (info_ && visible_) drawInfo();
}

std::vector<int> Surface::pickerView() const {
    std::vector<int> v;
    bool anyCore = false;
    for (size_t i = 0; i < core_.size(); i++) anyCore |= core_[i];
    for (size_t i = 0; i < patches_.size(); i++) {
        const bool core = i < core_.size() && core_[i];
        if (!anyCore || core != pickExtra_ || pickExtra_) v.push_back((int)i);   // ALL shows every patch
    }
    if (!pickExtra_ && anyCore) {
        v.clear();
        for (size_t i = 0; i < patches_.size(); i++) if (i < core_.size() && core_[i]) v.push_back((int)i);
    }
    return v;
}

int Surface::pickerPerPage() const { return pickExtra_ ? kPickCols * (kPickRows - 1) : kPickCols * kPickRows - 1; }

Rect Surface::stripCell(int c) const {
    const int u = (kPanel.a1 - kPanel.a0 - 2 * kPickGap) / kStripUnits;
    const int a0 = kPanel.a0 + kPickGap + (c == 0 ? 0 : (c + 1) * u), w = c == 0 ? 2 * u : u;
    return {a0 + 2, kPanel.b0 + kPickGap, a0 + w - 2, kPanel.b0 + kPickGap + kStripH};
}

void Surface::pickerGeometry(int &top, int &rows, int &cw, int &ch) const {
    top = pickExtra_ ? kPanel.b0 + kPickGap + kStripH + kPickGap : kPanel.b0 + kPickGap;
    rows = pickExtra_ ? kPickRows - 1 : kPickRows;
    cw = (kPanel.a1 - kPanel.a0 - (kPickCols + 1) * kPickGap) / kPickCols;
    ch = (kPanel.b1 - top - rows * kPickGap) / rows;
}

void Surface::drawPicker() {
    fill(kPanel.a0, kPanel.b0, kPanel.a1, kPanel.b1, kBg);
    const std::vector<int> view = pickerView();
    const int per = pickerPerPage(), pages = std::max(1, ((int)view.size() + per - 1) / per);
    pickPage_ = ((pickPage_ % pages) + pages) % pages;
    if (pickExtra_) {
        bool has[27] = {}, onPage[27] = {};
        for (size_t k = 0; k < view.size(); k++) {
            const int c = letterOf(patches_[(size_t)view[k]]);
            has[c] = true;
            if ((int)k / per == pickPage_) onPage[c] = true;
        }
        for (int c = 0; c < 30; c++) {
            const Rect r = stripCell(c);
            std::string label; bool lit = false, avail = true; int scale = 3;
            if (c == 0) { label = "CHECKED"; scale = 1; }
            else if (c == 1) label = "<";
            else if (c == 29) label = ">";
            else { const int k = c - 2; label = k == 0 ? "#" : std::string(1, (char)('A' + k - 1)); avail = has[k]; lit = onPage[k]; }
            fill(r.a0, r.b0, r.a1, r.b1, (c == 0 || lit) ? 0xFF3A4A60 : kBtnUp);
            if (r.a1 - r.a0 < 30 && scale == 3) scale = 2;
            const int w = (int)label.size() * 6 * scale - scale;
            drawText((r.a0 + r.a1) / 2 - w / 2, (r.b0 + r.b1) / 2 - (7 * scale) / 2, label, scale,
                     !avail ? 0xFF4A4A4A : (lit || c == 0) ? 0xFFE8F0F8 : 0xFFB0B0B0);
        }
    }
    int top, rows, cw, ch; pickerGeometry(top, rows, cw, ch);
    auto cellAt = [&](int slot, int &a, int &b) {
        const int col = slot / rows, row = slot % rows;
        a = kPanel.a0 + kPickGap + col * (cw + kPickGap); b = top + row * (ch + kPickGap);
    };
    for (int slot = 0; slot < per; slot++) {
        const int k = pickPage_ * per + slot;
        if (k >= (int)view.size()) break;
        const int i = view[(size_t)k];
        int a, b; cellAt(slot, a, b);
        const bool cur = i == current_;
        fill(a, b, a + cw, b + ch, cur ? kBtnDown : kFrame);
        if (!cur) fill(a + 2, b + 2, a + cw - 2, b + ch - 2, kBtnUp);
        std::string name = patches_[(size_t)i];
        const size_t sl = name.rfind('/');
        if (sl != std::string::npos) name = name.substr(sl + 1);
        int scale = 3;
        if ((int)name.size() * 18 > cw - 24) scale = 2;
        if ((int)name.size() * 12 > cw - 24) name = name.substr(0, (size_t)((cw - 24) / 12));
        drawText(a + 12, b + (ch - 7 * scale) / 2, name, scale, cur ? 0xFF101010 : 0xFFD8D8D8);
    }
    if (!pickExtra_) {
        int a, b; cellAt(kPickCols * kPickRows - 1, a, b);
        fill(a, b, a + cw, b + ch, 0xFF3A4A60);
        drawText(a + 12, b + (ch - 21) / 2, "ALL PATCHES >", 3, 0xFFE8F0F8);
    } else if (pages > 1) {
        const std::string pg = std::to_string(pickPage_ + 1) + "/" + std::to_string(pages);
        drawText(kPanel.a1 - kPickGap - (int)pg.size() * 12, kPanel.b1 - 18, pg, 2, 0xFF7A7A7A);
    }
}

int Surface::pickerIndexAt(int a, int b) const {
    if (!kPanel.in(a, b)) return -1;
    if (pickExtra_)
        for (int c = 0; c < 30; c++)
            if (stripCell(c).in(a, b)) return c == 0 ? kToCore : c == 1 ? kPrevPage : c == 29 ? kNextPage : kLetter - (c - 2);
    int top, rows, cw, ch; pickerGeometry(top, rows, cw, ch);
    if (b < top) return -1;
    const int col = (a - kPanel.a0 - kPickGap) / (cw + kPickGap), row = (b - top) / (ch + kPickGap);
    if (col < 0 || col >= kPickCols || row < 0 || row >= rows) return -1;
    const int slot = col * rows + row;
    if (!pickExtra_ && slot == kPickCols * kPickRows - 1) return kToExtra;
    const std::vector<int> view = pickerView();
    const int k = pickPage_ * pickerPerPage() + slot;
    return slot < pickerPerPage() && k < (int)view.size() ? view[(size_t)k] : -1;
}

bool Surface::pickerJump(int letter) {
    const std::vector<int> view = pickerView();
    for (size_t k = 0; k < view.size(); k++)
        if (letterOf(patches_[(size_t)view[k]]) == letter) { pickPage_ = (int)k / pickerPerPage(); return true; }
    return false;
}

void Surface::pickerOpenAtCurrent() {
    pickExtra_ = current_ >= 0 && current_ < (int)core_.size() && !core_[(size_t)current_];
    pickPage_ = 0;
    const std::vector<int> view = pickerView();
    for (size_t k = 0; k < view.size(); k++) if (view[k] == current_) pickPage_ = (int)k / std::max(1, pickerPerPage());
}

void Surface::drawInfo() {
    fill(kPanel.a0, kPanel.b0, kPanel.a1, kPanel.b1, 0xFF181818);
    const int scale = 2, lineH = 9 * scale, colW = (kPanel.a1 - kPanel.a0 - 36) / 2;
    const int perCol = (kPanel.b1 - kPanel.b0 - 40) / lineH, chars = colW / (6 * scale);
    std::vector<std::string> wrapped;
    for (const std::string &ln : infoLines_) {
        if (ln.empty()) { wrapped.push_back(""); continue; }
        std::string rest = ln;
        while (!rest.empty()) {
            if ((int)rest.size() <= chars) { wrapped.push_back(rest); break; }
            size_t cut = rest.rfind(' ', (size_t)chars);
            if (cut == std::string::npos || cut == 0) cut = (size_t)chars;
            wrapped.push_back(rest.substr(0, cut));
            rest = rest.substr(cut);
            while (!rest.empty() && rest[0] == ' ') rest.erase(0, 1);
        }
    }
    if (wrapped.empty()) wrapped.push_back("no notes for this patch");
    const int perPage = perCol * 2, pages = std::max(1, ((int)wrapped.size() + perPage - 1) / perPage);
    infoPage_ %= pages;
    for (int i = 0; i < perPage; i++) {
        const size_t k = (size_t)(infoPage_ * perPage + i);
        if (k >= wrapped.size()) break;
        const int col = i / perCol, row = i % perCol;
        drawText(kPanel.a0 + 12 + col * (colW + 12), kPanel.b0 + 12 + row * lineH, wrapped[k], scale, 0xFFD8D8D8);
    }
    if (pages > 1) {
        const std::string pg = "page " + std::to_string(infoPage_ + 1) + "/" + std::to_string(pages) + " - tap for more";
        drawText(kPanel.a1 - 12 - (int)pg.size() * 12, kPanel.b1 - 24, pg, 2, 0xFF7A7A7A);
    }
}

// ------------------------------------------------------------------------------------------------ touch -> events
void Surface::contactDown(Touch &t, std::vector<Event> &events) {
    t.zone = -1;
    if (!visible_) return;   // a touch that began elsewhere stays MPC's
    const int a = (2048 - t.y) * kA / 2048, b = t.x * 800 / 2048 - kTop;
    if (b < 0 || b >= kB) return;
    for (int k = 0; k < 4; k++)
        if (knobRect(k).in(a, b)) { t.zone = 200 + k; t.b0 = b; t.k0 = std::max(0.f, knobs_[k]); return; }
    if (kEncDown.in(a, b) || kEncUp.in(a, b)) { Event e{Event::Enc}; e.v = kEncUp.in(a, b) ? 1 : -1; events.push_back(e); return; }
    if (kPush.in(a, b)) {
        t.zone = 300;
        if (pushHolders_++ == 0) { pushDown_ = true; drawButtons(); Event e{Event::Push}; e.v = 1; events.push_back(e); }
        return;
    }
    if (kFoot.in(a, b)) {
        t.zone = 301;
        if (footHolders_++ == 0) { footDown_ = true; drawButtons(); Event e{Event::Foot}; e.v = 1; events.push_back(e); }
        return;
    }
    if (kPatches.in(a, b) || kInfo.in(a, b)) {
        const bool patchesBtn = kPatches.in(a, b);
        const bool open = patchesBtn ? !picker_ : !info_;
        std::vector<Event> rel;
        if (open) for (auto &o : touch_) if (&o != &t && o.down && o.zone >= 0 && o.zone <= 24) contactUp(o, events);   // keys go under the panel
        if (patchesBtn && open) pickerOpenAtCurrent();
        picker_ = patchesBtn && open;
        info_ = !patchesBtn && open;
        drawButtons();
        drawPanelOrKeys();
        return;
    }
    if (picker_) {
        const int i = pickerIndexAt(a, b);
        if (i == kPrevPage) { pickPage_--; drawPicker(); }
        else if (i == kNextPage) { pickPage_++; drawPicker(); }
        else if (i == kToCore) { pickExtra_ = false; pickPage_ = 0; drawPicker(); }
        else if (i == kToExtra) { pickExtra_ = true; pickPage_ = 0; drawPicker(); }
        else if (i <= kLetter) { if (pickerJump(kLetter - i)) drawPicker(); }
        else if (i >= 0) t.zone = 400 + i;   // chosen on release
        return;
    }
    if (info_) { if (kPanel.in(a, b)) { infoPage_++; drawInfo(); } return; }
    const int k = keyAt(a, b);
    if (k >= 0) {
        t.zone = k;
        if (keyHolders_[k]++ == 0) { keyDown_[k] = true; drawKey(k); Event e{Event::Key}; e.n = k; e.v = 1; events.push_back(e); }
    }
}

void Surface::contactMove(Touch &t, std::vector<Event> &events) {
    if (t.zone >= 200 && t.zone < 204) {   // knob tile: drag up/down, full range over 400 px
        const int b = t.x * 800 / 2048 - kTop;
        const float v = std::min(1.f, std::max(0.f, t.k0 + (float)(t.b0 - b) / 400.f));
        const int k = t.zone - 200;
        if (std::fabs(v - knobs_[k]) >= 0.002f) { Event e{Event::Knob}; e.n = k; e.f = v; events.push_back(e); knobs_[k] = v; drawKnob(k); }
    }
}

void Surface::contactUp(Touch &t, std::vector<Event> &events) {
    if (t.zone >= 400 && picker_) {
        const int a = (2048 - t.y) * kA / 2048, b = t.x * 800 / 2048 - kTop;
        if (pickerIndexAt(a, b) == t.zone - 400) {
            Event e{Event::Patch}; e.n = t.zone - 400; events.push_back(e);
            current_ = t.zone - 400;
            picker_ = false;
            drawButtons();
            drawPanelOrKeys();
        }
    } else if (t.zone == 300) {
        if (pushHolders_ > 0 && --pushHolders_ == 0) { pushDown_ = false; drawButtons(); Event e{Event::Push}; e.v = 0; events.push_back(e); }
    } else if (t.zone == 301) {
        if (footHolders_ > 0 && --footHolders_ == 0) { footDown_ = false; drawButtons(); Event e{Event::Foot}; e.v = 0; events.push_back(e); }
    } else if (t.zone >= 0 && t.zone <= 24) {
        const int k = t.zone;
        if (keyHolders_[k] > 0 && --keyHolders_[k] == 0) { keyDown_[k] = false; drawKey(k); Event e{Event::Key}; e.n = k; e.v = 0; events.push_back(e); }
    }
    t.zone = -1;
}

void Surface::releaseAll(std::vector<Event> &events) {
    for (auto &t : touch_) if (t.down) contactUp(t, events);
}

void Surface::tick(double now, const uint8_t screen[128 * 64], uint32_t screenCount, const float knobs[4], int led,
                   std::vector<Event> &events) {
    if (!running()) return;
    if (now >= nextCheck_) {
        nextCheck_ = now + 0.2;   // 5 Hz
        const bool was = visible_;
        checkPage();
        if (was && !visible_) releaseAll(events);
    }
    readTouch(events);
    if (screenCount != screenCount_) {
        screenCount_ = screenCount;
        std::memcpy(screen_, screen, sizeof screen_);
        if (visible_) drawScreen();
    }
    for (int k = 0; k < 4; k++) {
        bool dragging = false;
        for (auto &t : touch_) dragging |= t.down && t.zone == 200 + k;
        if (!dragging && std::fabs(knobs[k] - knobs_[k]) >= 0.004f) { knobs_[k] = knobs[k]; if (visible_) drawKnob(k); }
    }
    if (led != led_) { led_ = led; if (visible_) drawLed(); }
}

} // namespace orgsurface

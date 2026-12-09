// SPDX-License-Identifier: GPL-3.0-or-later
#include "overlay.h"

#include <algorithm>
#include <atomic>
#include <cctype>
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

namespace overlay {

namespace {
std::atomic<bool> g_owner{false};   // one surface per process

// content area as held: a = 0..1279 rightwards, b = 0..627 downwards; screen rows 110..737
constexpr int kA = 1280, kB = 628, kTop = 110;
// layouts (content-area coordinates). With a grid script: a top strip (screen 3x, K1-K3, SCRIPTS, HELP) and the
// 16x8 grid across the full width (80x52 cells). Without: the screen at 8x and a column of big buttons.
struct Layout {
    Rect screen; int scale;
    Rect key[3], scripts, help;
    bool grid; int gridA, gridB, cellW, cellH, padW, padH;
    Rect panel; int pickCols, pickRows;   // where the script list and the help text appear
};
const Layout kWithGrid = {
    {8, 6, 8 + 384, 6 + 192}, 3,
    {{408, 8, 590, 196}, {602, 8, 784, 196}, {796, 8, 978, 196}}, {990, 8, 1140, 196}, {1152, 8, 1272, 196},
    true, 0, 206, 80, 52, 72, 44,
    {0, 206, kA, kB}, 3, 6};
const Layout kScreenOnly = {
    {8, 58, 8 + 1024, 58 + 512}, 8,
    {{1044, 8, 1272, 122}, {1044, 132, 1272, 246}, {1044, 256, 1272, 370}}, {1044, 380, 1272, 494}, {1044, 504, 1272, 618},
    false, 0, 0, 0, 0, 0, 0,
    {0, 0, 1036, kB}, 2, 8};
constexpr int kPickGap = 8;
constexpr uint32_t kBg = 0xFF101010, kFrame = 0xFF2C2C2C, kKeyUp = 0xFF2A2A2A, kKeyDown = 0xFFE8E8E8, kHeld = 0xFF4A90FF;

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

uint32_t grey(int level) { const uint32_t g = (uint32_t)(level & 15) * 17; return 0xFF000000u | g << 16 | g << 8 | g; }
uint32_t led(int level) {   // monome varibright: dark when off, warm white when full
    const int l = level < 0 ? 0 : level > 15 ? 15 : level;
    const uint32_t c = 0x2a + (uint32_t)l * 13, b = c * 85 / 100;
    return 0xFF000000u | c << 16 | c << 8 | b;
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
    for (uint32_t id : {38u, 40u}) {   // the idle overlay planes found on the Live II, ARGB8888 capable
        uint32_t fmts[32] = {};
        plane_t p{}; p.plane_id = id; p.format_ptr = (uint64_t)(uintptr_t)fmts; p.n_formats = 32;
        if (ioctl(fd_, IOC_GETPLANE, &p) != 0) continue;
        if (p.crtc_id || p.fb_id || !(p.possible_crtcs & (1u << crtcIndex))) continue;
        bool argb = false;
        for (uint32_t k = 0; k < p.n_formats && k < 32; k++) argb |= fmts[k] == FMT_AR24;
        if (argb) { plane_ = id; break; }
    }
    if (!plane_) return fail("no free overlay plane");
    // buffer in panel orientation: width = content height (628), height = content width (1280)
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

void Surface::stop() {
    if (fd_ >= 0) {
        if (visible_ && plane_) { set_plane_t off{}; off.plane_id = plane_; ioctl(fd_, IOC_SETPLANE, &off); }
        if (fb_) { unsigned int id = fb_; ioctl(fd_, IOC_RMFB, &id); }
        if (px_) munmap(px_, size_);
        if (handle_) { destroy_dumb_t dd{handle_}; ioctl(fd_, IOC_DESTROY_DUMB, &dd); }
        for (auto &s : scans_) {
            if (s.p) munmap(s.p, s.bytes);
            if (s.handle) { gem_close_t gc{s.handle, 0}; ioctl(fd_, IOC_GEM_CLOSE, &gc); }   // our handle reference only
            s = Scan{};
        }
        close(fd_);   // our duplicate only; MPC's descriptor stays open
        g_owner.store(false);
    }
    if (touchFd_ >= 0) close(touchFd_);
    touchFd_ = fd_ = -1;
    plane_ = crtc_ = fb_ = handle_ = pitch_ = 0; size_ = 0; px_ = nullptr; visible_ = false;
    for (auto &t : touch_) t = Touch{};
    std::memset(keyHolders_, 0, sizeof keyHolders_); std::memset(padHolders_, 0, sizeof padHolders_);
    std::memset(keyDown_, 0, sizeof keyDown_); std::memset(padDown_, 0, sizeof padDown_);
    screenCount_ = gridCount_ = ~0u;
}

// one pixel of MPC's current scanout at landscape (u, v), read-only; 0xFFFFFFFF when unreadable
uint32_t Surface::scanoutPixel(int u, int v) {
    crtc_t c{}; c.crtc_id = crtc_;
    if (ioctl(fd_, IOC_GETCRTC, &c) != 0 || !c.fb_id) return 0xFFFFFFFFu;
    Scan *s = nullptr;
    for (auto &e : scans_) if (e.fbId == c.fb_id && e.p) s = &e;
    if (!s) {
        Scan *slot = &scans_[0];
        for (auto &e : scans_) if (!e.p) { slot = &e; break; }
        if (slot->p) {   // evict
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
    const int x = v, y = 1279 - u;   // landscape -> panel
    if (x < 0 || y < 0 || (uint32_t)x >= s->width || (uint32_t)y >= s->height) return 0xFFFFFFFFu;
    return ((const uint32_t *)s->p)[(size_t)y * (s->pitch / 4) + (size_t)x] & 0xFFFFFFu;
}

void Surface::checkPage() {
    // three points in the content area, away from where MPC draws Q-Link rectangles or sidebars
    const int pts[3][2] = {{6, kTop + 6}, {640, kTop + kB - 8}, {1180, kTop + 300}};
    int hits = 0;
    for (auto &p : pts) hits += scanoutPixel(p[0], p[1]) == kMarkerRgb;
    setVisible(hits >= 2);
}

void Surface::setVisible(bool on) {
    if (on == visible_) return;
    set_plane_t sp{}; sp.plane_id = plane_;
    if (on) {
        sp.crtc_id = crtc_; sp.fb_id = fb_; sp.crtc_x = (int32_t)crtcX_; sp.crtc_y = 0; sp.crtc_w = kB; sp.crtc_h = kA;
        sp.src_w = (uint32_t)kB << 16; sp.src_h = (uint32_t)kA << 16;
        drawAll();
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
uint32_t Surface::scanoutPixel(int, int) { return 0xFFFFFFFFu; }
void Surface::checkPage() {}
void Surface::setVisible(bool) {}
void Surface::readTouch(std::vector<Event> &) {}
#endif

// ------------------------------------------------------------------------------------------------ drawing
static const Layout &L(bool grid) { return grid ? kWithGrid : kScreenOnly; }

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

void Surface::drawScreen(const uint8_t *screen) {
    if (panelOpen() && !gridMode_) return;   // the panel covers the screen in the screen-only layout
    const Layout &l = L(gridMode_);
    const int s = l.scale;
    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 128; x++) {
            const int a = l.screen.a0 + x * s, b = l.screen.b0 + y * s;
            fill(a, b, a + s, b + s, grey(screen[y * 128 + x]));
        }
}

void Surface::drawButton(const Rect &r, const std::string &label, bool on, bool labelBottom) {
    fill(r.a0, r.b0, r.a1, r.b1, on ? kKeyDown : kFrame);
    if (!on) fill(r.a0 + 3, r.b0 + 3, r.a1 - 3, r.b1 - 3, kKeyUp);
    const int scale = 3, w = (int)label.size() * 6 * scale - scale;
    const int b = labelBottom ? r.b1 - 36 : (r.b0 + r.b1) / 2 - 10;
    drawText((r.a0 + r.a1 - w) / 2, b, label, scale, on ? 0xFF303030 : 0xFFA0A0A0);
}

void Surface::drawKey(int k) { drawButton(L(gridMode_).key[k], "K" + std::to_string(k + 1), keyDown_[k], gridMode_); }
void Surface::drawScriptsButton() { drawButton(L(gridMode_).scripts, "SCRIPTS", picker_, false); }
void Surface::drawHelpButton() { drawButton(L(gridMode_).help, "HELP", help_, false); }

// the script list in two groups: CORE (the curated scripts, one page, with an EXTRA button) and EXTRA (the rest,
// with an index strip on top: CORE, < # A..Z >)
static constexpr int kStripUnits = 34, kStripH = 48;   // CORE takes two units, MORE (GET MORE) three at the end
static int letterOf(const std::string &name) {   // 0 = '#' (not a letter), 1..26 = A..Z
    const char c = name.empty() ? '#' : name[0];
    if (c >= 'a' && c <= 'z') return c - 'a' + 1;
    if (c >= 'A' && c <= 'Z') return c - 'A' + 1;
    return 0;
}

std::vector<int> Surface::pickerView() const {
    std::vector<int> v;
    if (pickMore_) {
        for (size_t i = 0; i < moreNames_.size(); i++) v.push_back((int)i);
        return v;
    }
    for (size_t i = 0; i < scripts_.size(); i++) {
        const bool core = i < core_.size() && core_[i];
        if (core != pickExtra_) v.push_back((int)i);
    }
    // by name, case-insensitively: scripts downloaded while running are appended to the list, not sorted into it
    auto lower = [](std::string x) { for (auto &c : x) c = (char)std::tolower((unsigned char)c); return x; };
    std::stable_sort(v.begin(), v.end(), [&](int a, int b) { return lower(scripts_[(size_t)a]) < lower(scripts_[(size_t)b]); });
    return v;
}

int Surface::pickerPerPage() const {
    const Layout &l = L(gridMode_);
    if (strip()) return l.pickCols * (l.pickRows - 1);                         // strip row on top
    return l.pickCols * l.pickRows - 1 - (moreNames_.empty() ? 0 : 1);        // EXTRA (and GET MORE) cells
}

// strip cell c: 0 = CORE (two units wide), 1 = '<', 2..28 = '#', A..Z, 29 = '>' (GET MORE: 2 = '>')
Rect Surface::stripCell(int c) const {
    const Layout &l = L(gridMode_);
    const int u = (l.panel.a1 - l.panel.a0 - 2 * kPickGap) / kStripUnits;
    const int a0 = l.panel.a0 + kPickGap + (c == 0 ? 0 : (c + 1) * u), w = c == 0 ? 2 * u : u;
    return {a0 + 2, l.panel.b0 + kPickGap, a0 + w - 2, l.panel.b0 + kPickGap + kStripH};
}

Rect Surface::moreStripCell() const {   // EXTRA's strip: MORE after '>' (opens GET MORE)
    const Layout &l = L(gridMode_);
    const int u = (l.panel.a1 - l.panel.a0 - 2 * kPickGap) / kStripUnits;
    const int a0 = l.panel.a0 + kPickGap + 31 * u;
    return {a0 + 2, l.panel.b0 + kPickGap, a0 + 3 * u - 2, l.panel.b0 + kPickGap + kStripH};
}

Rect Surface::getAllCell() const {   // GET MORE's strip: CORE < > [GET ALL] status
    const Layout &l = L(gridMode_);
    const int u = (l.panel.a1 - l.panel.a0 - 2 * kPickGap) / kStripUnits;
    const int a0 = l.panel.a0 + kPickGap + 4 * u;
    return {a0 + 2, l.panel.b0 + kPickGap, a0 + 6 * u - 2, l.panel.b0 + kPickGap + kStripH};
}

void Surface::pickerGeometry(int &top, int &rows, int &cw, int &ch) const {
    const Layout &l = L(gridMode_);
    top = strip() ? l.panel.b0 + kPickGap + kStripH + kPickGap : l.panel.b0 + kPickGap;
    rows = strip() ? l.pickRows - 1 : l.pickRows;
    cw = (l.panel.a1 - l.panel.a0 - (l.pickCols + 1) * kPickGap) / l.pickCols;
    ch = (l.panel.b1 - top - rows * kPickGap) / rows;
}

void Surface::setMore(const std::vector<std::string> &names, const std::vector<uint8_t> &states, const std::string &status) {
    const bool changed = names != moreNames_ || states != moreStates_ || status != moreStatus_;
    moreNames_ = names; moreStates_ = states; moreStatus_ = status;
    if (changed && picker_ && visible_ && (pickMore_ || !pickExtra_)) drawPicker();
}

void Surface::drawPicker() {
    const Layout &l = L(gridMode_);
    fill(l.panel.a0, l.panel.b0, l.panel.a1, l.panel.b1, kBg);
    const std::vector<int> view = pickerView();
    const int per = pickerPerPage(), pages = std::max(1, ((int)view.size() + per - 1) / per);
    pickPage_ = ((pickPage_ % pages) + pages) % pages;
    auto stripButton = [&](const Rect &r, const std::string &label, int scale, uint32_t bg, uint32_t fg) {
        fill(r.a0, r.b0, r.a1, r.b1, bg);
        if (r.a1 - r.a0 < 30 && scale == 3) scale = 2;
        const int w = (int)label.size() * 6 * scale - scale;
        drawText((r.a0 + r.a1) / 2 - w / 2, (r.b0 + r.b1) / 2 - (7 * scale) / 2, label, scale, fg);
    };
    if (pickMore_) {
        stripButton(stripCell(0), "CORE", 2, 0xFF3A4A60, 0xFFE8F0F8);
        stripButton(stripCell(1), "<", 3, kKeyUp, 0xFFB0B0B0);
        stripButton(stripCell(2), ">", 3, kKeyUp, 0xFFB0B0B0);
        stripButton(getAllCell(), "GET ALL", 2, 0xFF2E4A32, 0xFFE8F0F8);
        const Rect g = getAllCell();
        std::string s = moreStatus_;
        const int room = (l.panel.a1 - kPickGap - (g.a1 + 16)) / 12;
        if ((int)s.size() > room) s = s.substr(0, (size_t)std::max(0, room));
        drawText(g.a1 + 16, (g.b0 + g.b1) / 2 - 7, s, 2, 0xFFB0B0B0);
    } else if (pickExtra_) {
        bool has[27] = {}, onPage[27] = {};
        for (size_t k = 0; k < view.size(); k++) {
            const int c = letterOf(scripts_[(size_t)view[k]]);
            has[c] = true;
            if ((int)k / per == pickPage_) onPage[c] = true;
        }
        for (int c = 0; c < 30; c++) {
            std::string label; bool lit = false, avail = true; int scale = 3;
            if (c == 0) { label = "CORE"; scale = 2; }
            else if (c == 1) label = "<";
            else if (c == 29) label = ">";
            else { const int k = c - 2; label = k == 0 ? "#" : std::string(1, (char)('A' + k - 1)); avail = has[k]; lit = onPage[k]; }
            stripButton(stripCell(c), label, scale, c == 0 ? 0xFF3A4A60 : lit ? 0xFF3A4A60 : kKeyUp,
                        !avail ? 0xFF4A4A4A : (lit || c == 0) ? 0xFFE8F0F8 : 0xFFB0B0B0);
        }
        if (!moreNames_.empty()) stripButton(moreStripCell(), "MORE", 2, 0xFF2E4A32, 0xFFE8F0F8);
    }
    int top, rows, cw, ch; pickerGeometry(top, rows, cw, ch);
    auto cellAt = [&](int slot, int &a, int &b) {
        const int col = slot / rows, row = slot % rows;   // down the columns, like a list
        a = l.panel.a0 + kPickGap + col * (cw + kPickGap); b = top + row * (ch + kPickGap);
    };
    for (int slot = 0; slot < per; slot++) {
        const int k = pickPage_ * per + slot;
        if (k >= (int)view.size()) break;
        const int i = view[(size_t)k];
        int a, b; cellAt(slot, a, b);
        if (pickMore_) {   // name, and what a tap does: GET, ... (downloading), OK (there: tap to play), RETRY
            const uint8_t st = (size_t)i < moreStates_.size() ? moreStates_[(size_t)i] : MoreAvailable;
            const uint32_t bg = st == MoreInstalled ? 0xFF24402A : st == MoreBusy ? 0xFF3A4A60 : st == MoreFailed ? 0xFF5A2A2A : kKeyUp;
            fill(a, b, a + cw, b + ch, kFrame);
            fill(a + 2, b + 2, a + cw - 2, b + ch - 2, bg);
            const std::string tag = st == MoreInstalled ? "OK" : st == MoreBusy ? "..." : st == MoreFailed ? "RETRY" : "GET";
            const int tagW = (int)tag.size() * 12;
            std::string name = moreNames_[(size_t)i];
            int scale = 3;
            if ((int)name.size() * 18 > cw - 36 - tagW) scale = 2;
            if ((int)name.size() * 12 > cw - 36 - tagW) name = name.substr(0, (size_t)std::max(0, (cw - 36 - tagW) / 12));
            drawText(a + 12, b + (ch - 7 * scale) / 2, name, scale, 0xFFD8D8D8);
            drawText(a + cw - 12 - tagW, b + (ch - 14) / 2, tag, 2, st == MoreAvailable ? 0xFF8FD08F : 0xFFB0B0B0);
            continue;
        }
        const bool cur = i == current_;
        fill(a, b, a + cw, b + ch, cur ? kKeyDown : kFrame);
        if (!cur) fill(a + 2, b + 2, a + cw - 2, b + ch - 2, kKeyUp);
        std::string name = scripts_[(size_t)i];
        if (name.compare(0, 16, "softcut-studies/") == 0) name = "studies/" + name.substr(16);
        int scale = 3;
        if ((int)name.size() * 18 > cw - 24) scale = 2;
        if ((int)name.size() * 12 > cw - 24) name = name.substr(0, (size_t)((cw - 24) / 12));
        drawText(a + 12, b + (ch - 7 * scale) / 2, name, scale, cur ? 0xFF101010 : 0xFFD8D8D8);
    }
    if (!strip()) {   // the last cell opens the extra scripts, the one above it GET MORE
        int a, b; cellAt(l.pickCols * l.pickRows - 1, a, b);
        fill(a, b, a + cw, b + ch, 0xFF3A4A60);
        drawText(a + 12, b + (ch - 21) / 2, "EXTRA SCRIPTS >", 3, 0xFFE8F0F8);
        if (!moreNames_.empty()) {
            cellAt(l.pickCols * l.pickRows - 2, a, b);
            fill(a, b, a + cw, b + ch, 0xFF2E4A32);
            drawText(a + 12, b + (ch - 21) / 2, "GET MORE >", 3, 0xFFE8F0F8);
        }
    } else if (pages > 1) {
        const std::string pg = std::to_string(pickPage_ + 1) + "/" + std::to_string(pages);
        drawText(l.panel.a1 - kPickGap - (int)pg.size() * 12, l.panel.b1 - 18, pg, 2, 0xFF7A7A7A);
    }
}

// entry under (a,b): a script index (GET MORE: an entry index); kPrevPage / kNextPage / kLetter - k / kToCore /
// kToExtra / kToMore / kGetAll for the controls; -1 for nothing
int Surface::pickerIndexAt(int a, int b) const {
    const Layout &l = L(gridMode_);
    if (!l.panel.in(a, b)) return -1;
    if (pickMore_) {
        if (stripCell(0).in(a, b)) return kToCore;
        if (stripCell(1).in(a, b)) return kPrevPage;
        if (stripCell(2).in(a, b)) return kNextPage;
        if (getAllCell().in(a, b)) return kGetAll;
    } else if (pickExtra_) {
        if (!moreNames_.empty() && moreStripCell().in(a, b)) return kToMore;
        for (int c = 0; c < 30; c++)
            if (stripCell(c).in(a, b)) return c == 0 ? kToCore : c == 1 ? kPrevPage : c == 29 ? kNextPage : kLetter - (c - 2);
    }
    int top, rows, cw, ch; pickerGeometry(top, rows, cw, ch);
    if (b < top) return -1;
    const int col = (a - l.panel.a0 - kPickGap) / (cw + kPickGap), row = (b - top) / (ch + kPickGap);
    if (col < 0 || col >= l.pickCols || row < 0 || row >= rows) return -1;
    const int slot = col * rows + row;
    if (!strip() && slot == l.pickCols * l.pickRows - 1) return kToExtra;
    if (!strip() && !moreNames_.empty() && slot == l.pickCols * l.pickRows - 2) return kToMore;
    const std::vector<int> view = pickerView();
    const int k = pickPage_ * pickerPerPage() + slot;
    return slot < pickerPerPage() && k < (int)view.size() ? view[(size_t)k] : -1;
}

bool Surface::pickerJump(int letter) {
    const std::vector<int> view = pickerView();
    for (size_t k = 0; k < view.size(); k++)
        if (letterOf(scripts_[(size_t)view[k]]) == letter) { pickPage_ = (int)k / pickerPerPage(); return true; }
    return false;
}

void Surface::pickerOpenAtCurrent() {
    pickMore_ = false;
    pickExtra_ = current_ >= 0 && current_ < (int)core_.size() && !core_[(size_t)current_];
    pickPage_ = 0;
    const std::vector<int> view = pickerView();
    for (size_t k = 0; k < view.size(); k++) if (view[k] == current_) pickPage_ = (int)k / std::max(1, pickerPerPage());
}

// help text: two columns of 2x text, wrapped; a tap on the panel turns the page
void Surface::drawHelp() {
    const Layout &l = L(gridMode_);
    fill(l.panel.a0, l.panel.b0, l.panel.a1, l.panel.b1, 0xFF181818);
    const int scale = 2, lineH = 9 * scale, colW = (l.panel.a1 - l.panel.a0 - 36) / 2;
    const int perCol = (l.panel.b1 - l.panel.b0 - 40) / lineH, chars = colW / (6 * scale);
    std::vector<std::string> wrapped;
    for (const std::string &ln : helpLines_) {
        if (ln.empty()) { wrapped.push_back(""); continue; }
        // word wrap: break at the last space that fits, keep the line's indentation on continuation lines
        size_t indent = 0; while (indent < ln.size() && ln[indent] == ' ') indent++;
        if (indent > (size_t)chars / 2) indent = 0;
        std::string rest = ln;
        bool first = true;
        while (!rest.empty()) {
            const size_t room = (size_t)chars - (first ? 0 : indent);
            if (rest.size() <= room) { wrapped.push_back((first ? "" : std::string(indent, ' ')) + rest); break; }
            size_t cut = rest.rfind(' ', room);
            if (cut == std::string::npos || cut == 0) cut = room;
            wrapped.push_back((first ? "" : std::string(indent, ' ')) + rest.substr(0, cut));
            rest = rest.substr(cut);
            while (!rest.empty() && rest[0] == ' ') rest.erase(0, 1);
            first = false;
        }
    }
    if (wrapped.empty()) wrapped.push_back("no help text for this script");
    const int perPage = perCol * 2, pages = std::max(1, ((int)wrapped.size() + perPage - 1) / perPage);
    helpPage_ %= pages;
    for (int i = 0; i < perPage; i++) {
        const size_t k = (size_t)(helpPage_ * perPage + i);
        if (k >= wrapped.size()) break;
        const int col = i / perCol, row = i % perCol;
        drawText(l.panel.a0 + 12 + col * (colW + 12), l.panel.b0 + 12 + row * lineH, wrapped[k], scale, 0xFFD8D8D8);
    }
    if (pages > 1) {
        const std::string pg = "page " + std::to_string(helpPage_ + 1) + "/" + std::to_string(pages) + " - tap for more";
        drawText(l.panel.a1 - 12 - (int)pg.size() * 12, l.panel.b1 - 24, pg, 2, 0xFF7A7A7A);
    }
}

void Surface::drawGrid(bool all) {
    if (!gridMode_ || panelOpen()) return;
    const Layout &l = L(true);
    for (int i = 0; i < 128; i++) {
        const int8_t lvl = (int8_t)grid_[i];
        if (!all && drawnLevel_[i] == lvl && drawnHeld_[i] == padDown_[i]) continue;   // only pads that changed
        drawnLevel_[i] = lvl; drawnHeld_[i] = padDown_[i];
        const int col = i % 16, row = i / 16;
        const int a = l.gridA + col * l.cellW, b = l.gridB + row * l.cellH, ma = (l.cellW - l.padW) / 2, mb = (l.cellH - l.padH) / 2;
        fill(a, b, a + l.cellW, b + l.cellH, kBg);
        if (padDown_[i]) fill(a + ma - 3, b + mb - 3, a + ma + l.padW + 3, b + mb + l.padH + 3, kHeld);
        fill(a + ma, b + mb, a + ma + l.padW, b + mb + l.padH, led(grid_[i]));
    }
}

void Surface::drawPanelOrContent() {
    if (picker_) drawPicker();
    else if (help_) drawHelp();
    else {
        const Layout &l = L(gridMode_);
        fill(l.panel.a0, l.panel.b0, l.panel.a1, l.panel.b1, kBg);
        if (!gridMode_) {
            fill(l.screen.a0 - 4, l.screen.b0 - 4, l.screen.a1 + 4, l.screen.b1 + 4, kFrame);
            drawScreen(screen_);
        }
        drawGrid(true);
    }
}

void Surface::drawAll() {
    const Layout &l = L(gridMode_);
    fill(0, 0, kA, kB, kBg);
    if (gridMode_) {
        fill(l.screen.a0 - 4, l.screen.b0 - 4, l.screen.a1 + 4, l.screen.b1 + 4, kFrame);
        drawScreen(screen_);
    }
    for (int i = 0; i < 3; i++) drawKey(i);
    drawScriptsButton();
    drawHelpButton();
    drawPanelOrContent();
}

void Surface::setGridMode(bool on, std::vector<Event> &events) {
    if (on == gridMode_) return;
    releaseAll(events);   // nothing stays held across a layout change
    gridMode_ = on;
    std::memset(drawnLevel_, -1, sizeof drawnLevel_);
    if (visible_) drawAll();
}

void Surface::setHelp(const std::vector<std::string> &lines) {
    helpLines_ = lines;
    helpPage_ = 0;
    if (help_ && visible_) drawHelp();
}

// ------------------------------------------------------------------------------------------------ touch -> events
void Surface::contactDown(Touch &t, std::vector<Event> &events) {
    t.zone = -1;
    if (!visible_) return;   // a touch that began elsewhere stays MPC's
    const int a = (2048 - t.y) * kA / 2048, b = t.x * 800 / 2048 - kTop;
    if (b < 0 || b >= kB) return;
    const Layout &l = L(gridMode_);
    for (int k = 0; k < 3; k++)
        if (l.key[k].in(a, b)) {
            t.zone = 100 + k;
            if (keyHolders_[k]++ == 0) { keyDown_[k] = true; drawKey(k); events.push_back({Event::Key, k + 1, 1}); }
            return;
        }
    if (l.scripts.in(a, b) || l.help.in(a, b)) {   // SCRIPTS / HELP: open or close their panel
        const bool scriptsBtn = l.scripts.in(a, b);
        t.zone = scriptsBtn ? 300 : 301;
        const bool open = scriptsBtn ? !picker_ : !help_;
        if (scriptsBtn && open) pickerOpenAtCurrent();
        picker_ = scriptsBtn && open;
        help_ = !scriptsBtn && open;
        drawScriptsButton(); drawHelpButton();
        drawPanelOrContent();
        return;
    }
    if (picker_) {
        const int i = pickerIndexAt(a, b);
        if (i == kPrevPage) { pickPage_--; drawPicker(); }
        else if (i == kNextPage) { pickPage_++; drawPicker(); }
        else if (i == kToCore) { pickExtra_ = pickMore_ = false; pickPage_ = 0; drawPicker(); }
        else if (i == kToExtra) { pickExtra_ = true; pickMore_ = false; pickPage_ = 0; drawPicker(); }
        else if (i == kToMore) { pickMore_ = true; pickExtra_ = false; pickPage_ = 0; drawPicker(); }
        else if (i == kGetAll) events.push_back({Event::Fetch, -1, 0});
        else if (i <= kLetter) { if (pickerJump(kLetter - i)) drawPicker(); }
        else if (i >= 0) t.zone = (pickMore_ ? 1000 : 400) + i;   // chosen on release
        return;
    }
    if (help_) { if (l.panel.in(a, b)) { helpPage_++; drawHelp(); } return; }
    if (gridMode_ && a >= l.gridA && a < l.gridA + 16 * l.cellW && b >= l.gridB && b < l.gridB + 8 * l.cellH) {
        const int i = (b - l.gridB) / l.cellH * 16 + (a - l.gridA) / l.cellW;
        t.zone = i;
        if (padHolders_[i]++ == 0) { padDown_[i] = true; drawGrid(); events.push_back({Event::Grid, i % 16 + 1, 1, i / 16 + 1}); }
    }
}

void Surface::contactMove(Touch &, std::vector<Event> &) {}   // keys and pads act on down/up only

void Surface::contactUp(Touch &t, std::vector<Event> &events) {
    if (t.zone >= 1000) {   // GET MORE entry: norms downloads it (or plays it, when it is there); the list stays open
        const int a = (2048 - t.y) * kA / 2048, b = t.x * 800 / 2048 - kTop;
        const int i = t.zone - 1000;
        if (picker_ && pickMore_ && pickerIndexAt(a, b) == i) {
            events.push_back({Event::Fetch, i, 0});
            if ((size_t)i < moreStates_.size() && moreStates_[(size_t)i] == MoreInstalled) {   // there: it gets played
                picker_ = false;
                drawScriptsButton();
                drawPanelOrContent();
            }
        }
    } else if (t.zone >= 400 && picker_) {
        const int a = (2048 - t.y) * kA / 2048, b = t.x * 800 / 2048 - kTop;
        if (pickerIndexAt(a, b) == t.zone - 400) {   // released on the same entry
            events.push_back({Event::Script, t.zone - 400, 0});
            current_ = t.zone - 400;
            picker_ = false;
            drawScriptsButton();
            drawPanelOrContent();
        }
    } else if (t.zone >= 100 && t.zone <= 102) {
        const int k = t.zone - 100;
        if (keyHolders_[k] > 0 && --keyHolders_[k] == 0) { keyDown_[k] = false; drawKey(k); events.push_back({Event::Key, k + 1, 0}); }
    } else if (t.zone >= 0 && t.zone < 128) {
        const int i = t.zone;
        if (padHolders_[i] > 0 && --padHolders_[i] == 0) { padDown_[i] = false; drawGrid(); events.push_back({Event::Grid, i % 16 + 1, 0, i / 16 + 1}); }
    }
    t.zone = -1;
}

void Surface::releaseAll(std::vector<Event> &events) {
    for (auto &t : touch_) if (t.down) contactUp(t, events);
}

void Surface::tick(double now, const uint8_t screen[128 * 64], uint32_t screenCount, const uint8_t grid[128], uint32_t gridCount,
                   std::vector<Event> &events) {
    if (!running()) return;
    if (now >= nextCheck_) {
        nextCheck_ = now + 0.2;   // 5 Hz
        const bool was = visible_;
        checkPage();
        if (was && !visible_) releaseAll(events);   // left the page: nothing stays held
    }
    readTouch(events);
    if (screenCount != screenCount_) {
        screenCount_ = screenCount;
        std::memcpy(screen_, screen, sizeof screen_);
        if (visible_) drawScreen(screen_);
    }
    if (gridCount != gridCount_) {
        gridCount_ = gridCount;
        std::memcpy(grid_, grid, sizeof grid_);
        if (visible_) drawGrid();
    }
}

} // namespace overlay

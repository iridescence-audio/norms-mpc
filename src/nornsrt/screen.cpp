// nornsrt screen rasteriser; see screen.h.
#include "screen.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>

#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include "third_party/stb_truetype.h"

namespace nornsrt {

// matron/src/hardware/screen.cc font_path order (69 faces); index 0 = norns.ttf (Lua face 1)
static const char *kFonts[] = {
    "norns.ttf", "liquid.ttf", "Roboto-Thin.ttf", "Roboto-Light.ttf", "Roboto-Regular.ttf", "Roboto-Medium.ttf",
    "Roboto-Bold.ttf", "Roboto-Black.ttf", "Roboto-ThinItalic.ttf", "Roboto-LightItalic.ttf", "Roboto-Italic.ttf",
    "Roboto-MediumItalic.ttf", "Roboto-BoldItalic.ttf", "Roboto-BlackItalic.ttf", "VeraBd.ttf", "VeraBI.ttf",
    "VeraIt.ttf", "VeraMoBd.ttf", "VeraMoBI.ttf", "VeraMoIt.ttf", "VeraMono.ttf", "VeraSeBd.ttf", "VeraSe.ttf",
    "Vera.ttf"};   // 24..66: BDF/PCF bitmap faces (fallback), 67 Particle.ttf, 68 norns.ttf
static constexpr int kNumFaces = 69;

struct Screen::Font {
    std::vector<unsigned char> data;
    stbtt_fontinfo info{};
    bool ok = false;
};

Screen::Screen(std::string resourceDir) : resources_(std::move(resourceDir)) { fonts_.assign(kNumFaces, nullptr); }
Screen::~Screen() { for (auto *f : fonts_) delete f; }

Screen::Font *Screen::font(int face) {
    if (face < 0 || face >= kNumFaces) face = 0;
    std::string file = face < 24 ? kFonts[face] : face == 67 ? "Particle.ttf" : "norns.ttf";
    if (face >= 24 && face < 67) face = 0;   // bitmap faces: not loaded yet, use norns.ttf
    if (!fonts_[face]) {
        auto *f = new Font;
        std::ifstream in(resources_ + "/" + file, std::ios::binary);
        f->data.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        f->ok = !f->data.empty() && stbtt_InitFont(&f->info, f->data.data(), stbtt_GetFontOffsetForIndex(f->data.data(), 0));
        fonts_[face] = f;
    }
    return fonts_[face]->ok ? fonts_[face] : (face ? font(0) : nullptr);
}

void Screen::level(int z) { st_.level = z < 0 ? 0 : (z > 15 ? 15 : z); }
void Screen::fontFace(int i) { if (i >= 0 && i < kNumFaces) st_.face = i; }

void Screen::rotate(double r) {   // cairo_rotate: m = R * m (applied in user space first)
    if (!std::isfinite(r)) return;   // cairo would enter an error state; we ignore the call
    const double c = std::cos(r), s = std::sin(r);
    double *m = st_.m;
    double a = m[0] * c + m[2] * s, b = m[1] * c + m[3] * s, cc = -m[0] * s + m[2] * c, d = -m[1] * s + m[3] * c;
    m[0] = a; m[1] = b; m[2] = cc; m[3] = d;
}
void Screen::translate(double x, double y) {
    const double nx = st_.m[4] + st_.m[0] * x + st_.m[2] * y, ny = st_.m[5] + st_.m[1] * x + st_.m[3] * y;
    if (!std::isfinite(nx) || !std::isfinite(ny) || std::fabs(nx) > 1e6 || std::fabs(ny) > 1e6) return;   // ignored
    st_.m[4] = nx;
    st_.m[5] = ny;
}
Screen::Pt Screen::user(Pt d) const {
    const double *m = st_.m;
    double det = m[0] * m[3] - m[1] * m[2];
    if (std::fabs(det) < 1e-12) return d;
    double x = d.x - m[4], y = d.y - m[5];
    return {(m[3] * x - m[2] * y) / det, (-m[1] * x + m[0] * y) / det};
}

// ------------------------------------------------------------------------------------------------ path

void Screen::move(double x, double y) {
    cur_ = start_ = sane(dev(x, y));
    hasPoint_ = true;
    path_.push_back({{cur_}, false});
}
// Device-space points are kept finite and within +-1e6 px: a script's inf/NaN or huge values would otherwise
// reach integer conversions and the sort in the scan converter (undefined behaviour). Invisible on a 128x64 screen.
void Screen::lineToDev(Pt p) {
    p = sane(p);
    if (!hasPoint_ || path_.empty()) { cur_ = start_ = p; hasPoint_ = true; path_.push_back({{p}, false}); return; }
    if (path_.back().closed) path_.push_back({{cur_}, false});
    path_.back().pts.push_back(p);
    cur_ = p;
}
void Screen::line(double x, double y) { lineToDev(dev(x, y)); }
void Screen::moveRel(double x, double y) { if (!hasPoint_) return; Pt v = devVec(x, y); cur_ = start_ = sane({cur_.x + v.x, cur_.y + v.y}); path_.push_back({{cur_}, false}); }
void Screen::lineRel(double x, double y) { if (!hasPoint_) return; Pt v = devVec(x, y); lineToDev({cur_.x + v.x, cur_.y + v.y}); }
void Screen::curve(double x1, double y1, double x2, double y2, double x3, double y3) {
    if (!hasPoint_) move(x1, y1);
    Pt p0 = cur_, p1 = dev(x1, y1), p2 = dev(x2, y2), p3 = dev(x3, y3);
    const int n = 24;
    for (int i = 1; i <= n; i++) {
        double t = (double)i / n, u = 1 - t;
        lineToDev({u * u * u * p0.x + 3 * u * u * t * p1.x + 3 * u * t * t * p2.x + t * t * t * p3.x,
                   u * u * u * p0.y + 3 * u * u * t * p1.y + 3 * u * t * t * p2.y + t * t * t * p3.y});
    }
}
void Screen::curveRel(double x1, double y1, double x2, double y2, double x3, double y3) {
    if (!hasPoint_) return;
    Pt u = user(cur_);
    curve(u.x + x1, u.y + y1, u.x + x2, u.y + y2, u.x + x3, u.y + y3);
}
void Screen::arc(double x, double y, double r, double a1, double a2) {   // cairo_arc: increasing angles
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(r) || !std::isfinite(a1) || !std::isfinite(a2)) return;
    if (a2 < a1) { a2 = std::fmod(a2 - a1, 2 * M_PI); if (a2 < 0) a2 += 2 * M_PI; a2 += a1; }   // as cairo_arc
    if (a2 - a1 > 4 * M_PI) a2 = a1 + 4 * M_PI;   // further turns retrace the same pixels
    Pt s = dev(x + r * std::cos(a1), y + r * std::sin(a1));
    s = sane(s);
    if (hasPoint_) lineToDev(s); else { cur_ = start_ = s; hasPoint_ = true; path_.push_back({{s}, false}); }
    const double rr = std::max(0.5, std::fabs(r));
    int n = (int)std::ceil((a2 - a1) / (2 * std::acos(std::max(0.0, 1 - 0.1 / rr))));
    n = std::min(std::max(n, 1), 2048);   // a segment per 0.1 px of error, at most 2048 (bounds work per call)
    for (int i = 1; i <= n; i++) {
        double a = a1 + (a2 - a1) * i / n;
        lineToDev(dev(x + r * std::cos(a), y + r * std::sin(a)));
    }
}
void Screen::rect(double x, double y, double w, double h) {   // cairo_rectangle: move, 3 lines, close
    move(x, y); lineRel(w, 0); lineRel(0, h); lineRel(-w, 0); closePath();
}
void Screen::closePath() {
    if (!hasPoint_ || path_.empty()) return;
    path_.back().closed = true;
    cur_ = start_ = path_.back().pts.front();
}
bool Screen::currentPoint(double &x, double &y) const {
    if (!hasPoint_) { x = y = 0; return false; }
    Pt u = user(cur_); x = u.x; y = u.y;
    return true;
}

// ------------------------------------------------------------------------------------------------ raster

void Screen::plot(int x, int y, double cov) {
    if (x < 0 || y < 0 || x >= W || y >= H || cov <= 0) return;
    const double src = st_.level * 17.0;
    double v = fb_[y][x] * (1 - cov) + src * cov;   // OVER with an opaque grey source
    fb_[y][x] = (uint8_t)std::lround(std::min(255.0, std::max(0.0, v)));
}

// polygons in device space; each is filled with the non-zero rule and the results are OR-ed (stroke pieces) or the
// whole set is one non-zero fill (fill)
void Screen::fillPolys(const std::vector<std::vector<Pt>> &polys, bool unionEach) {
    // Scanline fill at pixel centres (ss x ss samples per pixel with AA), non-zero winding. Only the rows a polygon
    // spans are scanned, and only the samples actually set are resolved and cleared: the mask stays all-zero
    // between calls, so a small shape costs in proportion to its size, not the screen's.
    const int ss = st_.aa ? 4 : 1, MW = W * ss, MH = H * ss;
    static thread_local std::vector<uint8_t> mask(size_t(W * 4) * (H * 4), 0);
    static thread_local std::vector<std::pair<double, int>> xs;
    struct Span { const std::vector<Pt> *p; double ylo, yhi; };
    static thread_local std::vector<Span> spans;
    int bx0 = MW, bx1 = -1, by0 = MH, by1 = -1;   // samples set
    auto rasterise = [&](const Span *set, size_t count) {
        double ylo = 1e300, yhi = -1e300;
        for (size_t k = 0; k < count; k++) { ylo = std::min(ylo, set[k].ylo); yhi = std::max(yhi, set[k].yhi); }
        // clamp as doubles before converting: scripts can pass huge or infinite coordinates
        const int sy0 = (int)std::max(0.0, std::floor(ylo * ss) - 1), sy1 = (int)std::min((double)MH, std::ceil(yhi * ss) + 1);
        for (int sy = sy0; sy < sy1; sy++) {
            const double yc = (sy + 0.5) / ss;
            xs.clear();
            for (size_t k = 0; k < count; k++) {
                if (yc < set[k].ylo || yc >= set[k].yhi) continue;
                const std::vector<Pt> &poly = *set[k].p;
                const size_t n = poly.size();
                for (size_t i = 0; i < n; i++) {
                    Pt a = poly[i], b = poly[(i + 1) % n];
                    if (a.y == b.y) continue;
                    int dir = a.y < b.y ? 1 : -1;
                    double elo = std::min(a.y, b.y), ehi = std::max(a.y, b.y);
                    if (yc < elo || yc >= ehi) continue;   // top-inclusive, bottom-exclusive
                    xs.push_back({a.x + (yc - a.y) * (b.x - a.x) / (b.y - a.y), dir});
                }
            }
            if (xs.empty()) continue;
            std::sort(xs.begin(), xs.end());
            int wind = 0;
            for (size_t i = 0; i < xs.size(); i++) {
                wind += xs[i].second;
                if (wind != 0 && i + 1 < xs.size()) {
                    double xa = xs[i].first, xb = xs[i + 1].first;
                    // sample centres in [xa, xb)
                    const int s0 = (int)std::max(0.0, std::ceil(xa * ss - 0.5)), s1 = (int)std::min((double)MW, std::ceil(xb * ss - 0.5));
                    if (s0 >= s1) continue;
                    std::memset(&mask[(size_t)sy * MW + s0], 1, (size_t)(s1 - s0));
                    bx0 = std::min(bx0, s0); bx1 = std::max(bx1, s1 - 1); by0 = std::min(by0, sy); by1 = std::max(by1, sy);
                }
            }
        }
    };
    spans.clear();
    for (auto &p : polys) {
        if (p.empty()) continue;
        double lo = p[0].y, hi = p[0].y;
        for (auto &q : p) { lo = std::min(lo, q.y); hi = std::max(hi, q.y); }
        if (hi < 0 || lo > H) continue;   // no sample centre can be inside
        spans.push_back({&p, lo, hi});
    }
    if (spans.empty()) return;
    if (unionEach) { for (auto &sp : spans) rasterise(&sp, 1); }
    else rasterise(spans.data(), spans.size());
    if (bx1 < 0) return;
    for (int y = by0 / ss; y <= by1 / ss; y++)
        for (int x = bx0 / ss; x <= bx1 / ss; x++) {
            int c = 0;
            for (int j = 0; j < ss; j++) {
                uint8_t *row = &mask[(size_t)(y * ss + j) * MW + x * ss];
                for (int i = 0; i < ss; i++) { c += row[i]; row[i] = 0; }
            }
            if (c) plot(x, y, (double)c / (ss * ss));
        }
}

void Screen::fill() {
    std::vector<std::vector<Pt>> polys;
    for (auto &sp : path_) if (sp.pts.size() >= 3) polys.push_back(sp.pts);   // fill closes every subpath
    if (!polys.empty()) fillPolys(polys, false);
    path_.clear();
    hasPoint_ = false;
}

void Screen::stroke() {
    // pen width in device space (uniform scale assumed; norns scripts translate/rotate, rarely scale)
    const double det = std::fabs(st_.m[0] * st_.m[3] - st_.m[1] * st_.m[2]);
    const double hw = 0.5 * st_.lineWidth * std::sqrt(det > 0 ? det : 1);
    std::vector<std::vector<Pt>> polys;
    auto circle = [&](Pt c) {
        std::vector<Pt> p;
        int n = (int)std::min(256.0, std::max(8.0, std::ceil(hw * 8)));
        for (int i = 0; i < n; i++) p.push_back({c.x + hw * std::cos(2 * M_PI * i / n), c.y + hw * std::sin(2 * M_PI * i / n)});
        polys.push_back(p);
    };
    for (auto &sp : path_) {
        std::vector<Pt> pts;
        for (auto &p : sp.pts) if (pts.empty() || std::hypot(p.x - pts.back().x, p.y - pts.back().y) > 1e-9) pts.push_back(p);
        if (sp.closed && pts.size() > 1 && std::hypot(pts.front().x - pts.back().x, pts.front().y - pts.back().y) < 1e-9) pts.pop_back();
        const size_t n = pts.size();
        if (n < 2) continue;
        const size_t segs = sp.closed ? n : n - 1;
        auto normal = [&](size_t i) {
            Pt a = pts[i], b = pts[(i + 1) % n];
            double dx = b.x - a.x, dy = b.y - a.y, l = std::hypot(dx, dy);
            return Pt{-dy / l * hw, dx / l * hw};
        };
        for (size_t i = 0; i < segs; i++) {
            Pt a = pts[i], b = pts[(i + 1) % n], nn = normal(i);
            double ex = 0, ey = 0;
            if (!sp.closed && st_.cap == 2) { double l = std::hypot(b.x - a.x, b.y - a.y); ex = (b.x - a.x) / l * hw; ey = (b.y - a.y) / l * hw; }
            Pt a2 = a, b2 = b;
            if (!sp.closed && st_.cap == 2 && i == 0) { a2.x -= ex; a2.y -= ey; }
            if (!sp.closed && st_.cap == 2 && i == segs - 1) { b2.x += ex; b2.y += ey; }
            polys.push_back({{a2.x + nn.x, a2.y + nn.y}, {b2.x + nn.x, b2.y + nn.y}, {b2.x - nn.x, b2.y - nn.y}, {a2.x - nn.x, a2.y - nn.y}});
        }
        // joins
        const size_t firstJoin = sp.closed ? 0 : 1, lastJoin = sp.closed ? n : n - 1;
        for (size_t j = firstJoin; j < lastJoin; j++) {
            size_t ip = (j + n - 1) % n;
            Pt v = pts[j], n0 = normal(ip), n1 = normal(j);
            if (st_.join == 1) { circle(v); continue; }
            double cross = n0.x * n1.y - n0.y * n1.x;
            if (std::fabs(cross) < 1e-12) continue;
            double s = cross > 0 ? -1 : 1;   // outer side
            Pt o0 = {v.x + s * n0.x, v.y + s * n0.y}, o1 = {v.x + s * n1.x, v.y + s * n1.y};
            std::vector<Pt> tri = {v, o0, o1};
            if (st_.join == 0) {   // miter if within the limit
                double cosT = (n0.x * n1.x + n0.y * n1.y) / (hw * hw);
                double ratio = 1.0 / std::sqrt(std::max(1e-12, (1 + cosT) / 2));
                if (ratio <= st_.miterLimit) {
                    Pt mdir = {s * (n0.x + n1.x), s * (n0.y + n1.y)};
                    double ml = std::hypot(mdir.x, mdir.y);
                    Pt tip = {v.x + mdir.x / ml * hw * ratio, v.y + mdir.y / ml * hw * ratio};
                    tri = {v, o0, tip, o1};
                }
            }
            polys.push_back(tri);
        }
        if (!sp.closed && st_.cap == 1) { circle(pts.front()); circle(pts.back()); }
    }
    if (!polys.empty()) fillPolys(polys, true);
    path_.clear();
    hasPoint_ = false;
}

void Screen::clear() { std::memset(fb_, 0, sizeof fb_); }

// ------------------------------------------------------------------------------------------------ text

static std::vector<int> codepoints(const std::string &s) {
    std::vector<int> out;
    for (size_t i = 0; i < s.size();) {
        unsigned char c = (unsigned char)s[i];
        int cp = c, n = 1;
        if (c >= 0xF0 && i + 3 < s.size()) { cp = ((c & 7) << 18) | ((s[i + 1] & 63) << 12) | ((s[i + 2] & 63) << 6) | (s[i + 3] & 63); n = 4; }
        else if (c >= 0xE0 && i + 2 < s.size()) { cp = ((c & 15) << 12) | ((s[i + 1] & 63) << 6) | (s[i + 2] & 63); n = 3; }
        else if (c >= 0xC0 && i + 1 < s.size()) { cp = ((c & 31) << 6) | (s[i + 1] & 63); n = 2; }
        out.push_back(cp);
        i += n;
    }
    return out;
}

void Screen::inkExtents(const std::string &s, double &x0, double &x1, double &y0, double &y1, double &advance) {
    x0 = y0 = 1e9; x1 = y1 = -1e9; advance = 0;
    Font *f = font(st_.face);
    if (!f) { x0 = x1 = y0 = y1 = 0; return; }
    const float scale = stbtt_ScaleForMappingEmToPixels(&f->info, (float)st_.fontSize);
    double pen = 0;
    for (int cp : codepoints(s)) {
        int adv, lsb, bx0, by0, bx1, by1;
        stbtt_GetCodepointHMetrics(&f->info, cp, &adv, &lsb);
        stbtt_GetCodepointBitmapBoxSubpixel(&f->info, cp, scale, scale, (float)(pen - std::floor(pen)), 0, &bx0, &by0, &bx1, &by1);
        if (bx1 > bx0 && by1 > by0) {
            x0 = std::min(x0, std::floor(pen) + bx0); x1 = std::max(x1, std::floor(pen) + bx1);
            y0 = std::min(y0, (double)by0); y1 = std::max(y1, (double)by1);
        }
        pen += adv * scale;
    }
    advance = pen;
    if (x0 > x1) { x0 = x1 = 0; y0 = y1 = 0; }
}

void Screen::textExtents(const std::string &s, double &w, double &h) {
    double x0, x1, y0, y1, adv;
    inkExtents(s, x0, x1, y0, y1, adv);
    w = x1 - x0; h = y1 - y0;
}

void Screen::drawText(const std::string &s, double dxUser) {
    if (!hasPoint_) { cur_ = dev(0, 0); hasPoint_ = true; }   // cairo shows text at (0,0) without a current point
    Font *f = font(st_.face);
    if (!f) return;
    const float scale = stbtt_ScaleForMappingEmToPixels(&f->info, (float)st_.fontSize);
    Pt origin = user(cur_);
    origin.x += dxUser;
    double pen = 0;
    const bool axisAligned = std::fabs(st_.m[1]) < 1e-9 && std::fabs(st_.m[2]) < 1e-9 && st_.m[0] == 1 && st_.m[3] == 1;
    for (int cp : codepoints(s)) {
        int adv, lsb;
        stbtt_GetCodepointHMetrics(&f->info, cp, &adv, &lsb);
        int bw, bh, xo, yo;
        // glyphs are placed at the device pixel grid like FreeType does for unscaled text
        double gx = origin.x + pen;
        float frac = axisAligned ? (float)(dev(gx, origin.y).x - std::floor(dev(gx, origin.y).x)) : 0.f;
        if (axisAligned) {   // skip glyphs entirely off screen without rasterising them
            int ix0, iy0, ix1, iy1;
            stbtt_GetCodepointBitmapBoxSubpixel(&f->info, cp, scale, scale, frac, 0, &ix0, &iy0, &ix1, &iy1);
            Pt d = dev(gx, origin.y);
            const double px = std::floor(d.x), py = std::floor(d.y + 0.5);
            if (px + ix1 < 0 || px + ix0 >= W || py + iy1 < 0 || py + iy0 >= H) { pen += adv * scale; continue; }
        }
        unsigned char *bmp = stbtt_GetCodepointBitmapSubpixel(&f->info, scale, scale, frac, 0, cp, &bw, &bh, &xo, &yo);
        if (bmp) {
            for (int j = 0; j < bh; j++)
                for (int i = 0; i < bw; i++) {
                    unsigned char c = bmp[j * bw + i];
                    if (!c) continue;
                    double cov = st_.aa ? c / 255.0 : (c >= 128 ? 1.0 : 0.0);
                    if (cov <= 0) continue;
                    if (axisAligned) {
                        Pt d = dev(gx, origin.y);
                        plot((int)std::floor(d.x) + xo + i, (int)std::floor(d.y + 0.5) - 0 + yo + j - 0, cov);   // baseline row = y
                    } else {
                        Pt d = dev(gx + xo + i + 0.5, origin.y + yo + j + 0.5);
                        plot((int)std::floor(d.x), (int)std::floor(d.y), cov);
                    }
                }
            stbtt_FreeBitmap(bmp, nullptr);
        }
        pen += adv * scale;
    }
    cur_ = dev(origin.x + pen, origin.y);   // cairo_show_text advances the current point
    path_.clear();
}

void Screen::text(const std::string &s) { drawText(s, 0); }
void Screen::textRight(const std::string &s) { double w, h; textExtents(s, w, h); drawText(s, -w); }
void Screen::textCenter(const std::string &s) { double w, h; textExtents(s, w, h); drawText(s, -w * 0.5); }
void Screen::textTrim(const std::string &s, double width) {   // screen.cc: drop characters until it fits
    std::string t = s;
    double w, h;
    do {
        if (t.empty()) return;
        t.pop_back();
        textExtents(t, w, h);
        if (t.empty()) return;
    } while (w > width);
    drawText(t, 0);
}

// ------------------------------------------------------------------------------------------------ pixels

std::string Screen::peek(int x, int y, int w, int h) const {
    w = std::min(w, W - x); h = std::min(h, H - y);
    std::string out;
    if (w <= 0 || h <= 0 || x < 0 || y < 0) return out;
    out.resize((size_t)w * h);
    size_t k = 0;
    for (int j = y; j < y + h; j++) for (int i = x; i < x + w; i++) out[k++] = (char)(fb_[j][i] & 0xF);   // as screen.cc
    return out;
}

void Screen::poke(int x, int y, int w, int h, const unsigned char *buf) {
    w = std::min(w, W - x); h = std::min(h, H - y);
    if (w <= 0 || h <= 0 || x < 0 || y < 0) return;
    const unsigned char *p = buf;
    for (int j = y; j < y + h; j++) for (int i = x; i < x + w; i++) { int v = *p++ & 0xF; fb_[j][i] = (uint8_t)(v | (v << 4)); }
}

void Screen::publish() {
    std::lock_guard<std::mutex> g(pubMutex_);
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) pub_[y * W + x] = fb_[y][x] >> 4;
    pubCount_++;
}

uint32_t Screen::frame(uint8_t out[W * H]) const {
    std::lock_guard<std::mutex> g(pubMutex_);
    std::memcpy(out, pub_, sizeof pub_);
    return pubCount_;
}

} // namespace nornsrt

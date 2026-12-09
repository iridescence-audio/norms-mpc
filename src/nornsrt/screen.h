// nornsrt screen: the norns 128x64, 16-level display as a software rasteriser that follows matron's screen.cc
// (cairo) conventions: path ops in user space under an affine transform, OVER with opaque grey levels z/15,
// non-antialiased rasterisation by default (norns' script.lua sets screen.aa(0)) with pixel-centre sampling and
// top/left-inclusive edges, butt caps / miter joins by default, text from the norns fonts (stb_truetype).
//
// Not covered yet: the 43 BDF/PCF bitmap faces (fall back to norns.ttf), screen_set_operator (OVER only),
// PNG / image functions, exact cairo AA (4x4 supersampling instead).
//
// Thread use: every drawing call from the control thread; publish() makes a copy that another thread reads with
// frame() (the companion server).
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace nornsrt {

class Screen {
  public:
    static constexpr int W = 128, H = 64;
    explicit Screen(std::string resourceDir);
    ~Screen();

    // state
    void level(int z);
    void lineWidth(double w) { st_.lineWidth = std::isfinite(w) ? std::min(std::max(w, 0.0), 4096.0) : 1.0; }
    void lineCap(const std::string &s) { st_.cap = s == "round" ? 1 : s == "square" ? 2 : 0; }
    void lineJoin(const std::string &s) { st_.join = s == "round" ? 1 : s == "bevel" ? 2 : 0; }
    void miterLimit(double m) { st_.miterLimit = std::isfinite(m) ? m : 10.0; }
    void aa(int on) { st_.aa = on != 0; }
    void fontFace(int index0);   // 0-based (weaver subtracts 1)
    void fontSize(double z) { st_.fontSize = std::isfinite(z) ? std::min(std::max(z, 0.0), 1024.0) : 8.0; }   // bounded: glyph bitmaps scale with it
    void save() { stack_.push_back(st_); }
    void restore() { if (!stack_.empty()) { st_ = stack_.back(); stack_.pop_back(); } }
    void rotate(double r);
    void translate(double x, double y);

    // path
    void move(double x, double y);
    void line(double x, double y);
    void moveRel(double x, double y);
    void lineRel(double x, double y);
    void curve(double x1, double y1, double x2, double y2, double x3, double y3);
    void curveRel(double x1, double y1, double x2, double y2, double x3, double y3);
    void arc(double x, double y, double r, double a1, double a2);
    void rect(double x, double y, double w, double h);
    void closePath();
    bool currentPoint(double &x, double &y) const;   // user space

    // painting
    void stroke();
    void fill();
    void clear();
    void text(const std::string &s);
    void textRight(const std::string &s);
    void textCenter(const std::string &s);
    void textTrim(const std::string &s, double w);
    void textExtents(const std::string &s, double &w, double &h);
    std::string peek(int x, int y, int w, int h) const;
    void poke(int x, int y, int w, int h, const unsigned char *levels);

    // display
    void publish();                                   // screen_update
    uint32_t frame(uint8_t out[W * H]) const;         // levels 0-15, returns the publish count

  private:
    struct Pt { double x, y; };
    struct SubPath { std::vector<Pt> pts; bool closed = false; };
    struct State {
        double m[6] = {1, 0, 0, 1, 0, 0};   // cairo matrix: x' = a x + c y + e, y' = b x + d y + f
        int level = 15;
        double lineWidth = 1.0, miterLimit = 10.0;
        int cap = 0, join = 0;   // butt/round/square, miter/round/bevel
        bool aa = false;
        int face = 0;
        double fontSize = 8.0;
    };
    struct Font;

    Pt dev(double x, double y) const { return {st_.m[0] * x + st_.m[2] * y + st_.m[4], st_.m[1] * x + st_.m[3] * y + st_.m[5]}; }
    Pt devVec(double x, double y) const { return {st_.m[0] * x + st_.m[2] * y, st_.m[1] * x + st_.m[3] * y}; }
    Pt user(Pt d) const;
    static Pt sane(Pt p) {
        auto c = [](double v) { return std::isnan(v) ? 0.0 : std::min(std::max(v, -1e6), 1e6); };
        return {c(p.x), c(p.y)};
    }
    void lineToDev(Pt p);
    void fillPolys(const std::vector<std::vector<Pt>> &polys, bool unionEach);
    void plot(int x, int y, double coverage);
    Font *font(int face);
    void drawText(const std::string &s, double dx);
    void inkExtents(const std::string &s, double &x0, double &x1, double &y0, double &y1, double &advance);

    std::string resources_;
    State st_;
    std::vector<State> stack_;
    std::vector<SubPath> path_;
    bool hasPoint_ = false;
    Pt cur_{0, 0}, start_{0, 0};   // device space
    uint8_t fb_[H][W] = {};        // 8-bit grey (level * 17)
    std::vector<Font *> fonts_;
    mutable std::mutex pubMutex_;
    uint8_t pub_[H * W] = {};
    uint32_t pubCount_ = 0;
};

} // namespace nornsrt

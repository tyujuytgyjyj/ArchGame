#include "ui/Ui.h"
#include "ui/OobeFont.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "core/Settings.h"
#include "miniz.h"
#include "ui/UiFont.h"

namespace ag {

void buildFontAtlas(std::vector<uint8_t>& out) {
    static_assert(kUiFontAtlasW <= kFontAtlasW && kUiFontAtlasH >= kAtlasPixelRows, "pixel font fits the shared atlas");
    static_assert(kInterRegW == kFontAtlasW && kInterBoldW == kFontAtlasW, "Inter atlases span the shared atlas width");
    static_assert(kAtlasInterRegY + kInterRegH == kAtlasInterBoldY && kAtlasInterBoldY + kInterBoldH == kAtlasWhiteY, "atlas rows");
    out.assign((size_t)kFontAtlasW * kFontAtlasH, 0);
    // Anonymous Pro (the legacy pixel font): its glyph cells only; the old white strip is replaced below
    for (int y = 0; y < kAtlasPixelRows; ++y)
        std::memcpy(&out[(size_t)y * kFontAtlasW], &kUiFontAtlas[(size_t)y * kUiFontAtlasW], (size_t)kUiFontAtlasW);
    // Inter, inflated from the compressed tables the onboarding screens already ship
    auto inflateInto = [&](const uint8_t* z, size_t zn, size_t rawN, int y0) {
        std::vector<uint8_t> raw(rawN);
        mz_ulong n = (mz_ulong)rawN;
        if (mz_uncompress(raw.data(), &n, z, (mz_ulong)zn) == MZ_OK && n == rawN)
            std::memcpy(&out[(size_t)y0 * kFontAtlasW], raw.data(), rawN);
    };
    inflateInto(kInterRegZlib, kInterRegZlibSize, kInterRegRawSize, kAtlasInterRegY);
    inflateInto(kInterBoldZlib, kInterBoldZlibSize, kInterBoldRawSize, kAtlasInterBoldY);
    for (int y = kAtlasWhiteY; y < kFontAtlasH; ++y)
        std::memset(&out[(size_t)y * kFontAtlasW], 255, (size_t)kFontAtlasW);
}

// middle of the white strip (linear filtering never reaches a glyph from there)
static const float kWhiteU = 0.5f, kWhiteV = (kAtlasWhiteY + 4.0f) / kFontAtlasH;

static float lerpf(float a, float b, float t) { return a + (b - a) * t; }
static uint32_t lerpCol(uint32_t a, uint32_t b, float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    uint32_t o = 0;
    for (int sh = 0; sh < 32; sh += 8) o |= (uint32_t)std::lround(lerpf((float)((a >> sh) & 255), (float)((b >> sh) & 255), t)) << sh;
    return o;
}
static uint32_t withAlpha(uint32_t c, float a) { return (c & 0x00FFFFFFu) | ((uint32_t)std::clamp((int)std::lround(a * 255.0f), 0, 255) << 24); }

void Ui::begin(int sw, int sh, const Input& in, float dt) {
    verts_.clear();
    logos_.clear();
    w_ = std::max(1, sw);
    h_ = std::max(1, sh);
    scale_ = std::max(1, (int)std::lround(h_ / 360.0f));
    in_ = &in;
    dt_ = std::clamp(dt, 0.0f, 0.1f);
    mx_ = in.mouseX;
    my_ = in.mouseY;
    mouseDown_ = in.down[1];
    mousePressed_ = in.pressed[1];
    mouseReleased_ = in.released[1];
    if (hot_ && hot_ == lastHot_) hoverTime_ += dt;
    else hoverTime_ = 0;
    hoverEvent_ = hot_ != 0 && hot_ != lastHot_;
    lastHot_ = hot_;
    hot_ = 0;
    tip_.clear();
    overUi_ = false;
    clickEvent_ = false;
    primaryClick_ = false;
    focusMoved_ = false;
    foc_.clear();
    if (!mouseDown_ && !mousePressed_ && !mouseReleased_) active_ = 0;

    // ---- keyboard / controller navigation pulses (one frame each)
    auto padPressed = [&](int bit) { return in.pad.connected && (in.pad.pressed & bit) != 0; };
    navX_ = navY_ = 0;
    navTab_ = navTabBack_ = false;
    navXTaken_ = false;
    if (in.pressed[0x28] || padPressed(0x0002)) navY_ += 1;   // down
    if (in.pressed[0x26] || padPressed(0x0001)) navY_ -= 1;   // up
    if (in.pressed[0x27] || padPressed(0x0008)) navX_ += 1;   // right
    if (in.pressed[0x25] || padPressed(0x0004)) navX_ -= 1;   // left
    if (in.pressed[0x09]) { if (in.down[0x10]) navTabBack_ = true; else navTab_ = true; }
    if (in.pad.connected) {   // left stick with auto-repeat
        int sx = in.pad.lx > 0.6f ? 1 : in.pad.lx < -0.6f ? -1 : 0, sy = in.pad.ly > 0.6f ? -1 : in.pad.ly < -0.6f ? 1 : 0;
        if (sx || sy) {
            stickRepeat_ -= dt_;
            if (stickRepeat_ <= 0.0f) {
                bool first = stickRepeat_ == 0.0f || stickRepeat_ < -1.0f;
                if (std::abs(sy) >= std::abs(sx)) navY_ += sy; else navX_ += sx;
                stickRepeat_ = first ? 0.35f : 0.12f;
            }
        } else stickRepeat_ = 0.0f;
    }
    navX_ = std::clamp(navX_, -1, 1);
    navY_ = std::clamp(navY_, -1, 1);
    activate_ = in.pressed[0x0D] || in.pressed[0x20] || padPressed(0x1000);
    const bool navInput = navX_ || navY_ || navTab_ || navTabBack_ || activate_;
    if (navInput) kbd_ = true;
    if (std::fabs(mx_ - lastMx_) > 0.5f || std::fabs(my_ - lastMy_) > 0.5f || in.pressed[1]) { if (!navInput) kbd_ = false; }
    lastMx_ = mx_;
    lastMy_ = my_;
}

float Ui::animate(uint32_t id, float target, float speed) {
    auto it = anim_.find(id);
    if (it == anim_.end()) it = anim_.emplace(id, target).first;   // a widget that has just appeared starts at its state: no slide-in on open
    float& v = it->second;
    float d = target - v;
    float step = speed * dt_;
    v = std::fabs(d) <= step ? target : v + (d > 0 ? step : -step);
    const float out = v;
    if (anim_.size() > 4096) anim_.clear();   // widgets come and go between screens; the table never grows without bound
    return out;
}

bool Ui::registerFocus(uint32_t id, float x, float y, float w, float h) {
    foc_.push_back({id, x, y, w, h});
    return kbd_ && focusId_ == id;
}

int Ui::navTakeX(uint32_t id) {
    if (!(kbd_ && focusId_ == id) || navXTaken_ || navX_ == 0) return 0;
    navXTaken_ = true;
    return navX_;
}

void Ui::focusRing(float x, float y, float w, float h, float r) {
    const float u = unit();
    roundFrame(x - 2 * u, y - 2 * u, w + 4 * u, h + 4 * u, r + 2 * u, std::max(1.5f, 1.5f * u), ident::AccentHi);
}

// ---- primitives -----------------------------------------------------------------------------

void Ui::quad(float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1, uint32_t c) {
    verts_.push_back({x0, y0, u0, v0, c});
    verts_.push_back({x1, y0, u1, v0, c});
    verts_.push_back({x1, y1, u1, v1, c});
    verts_.push_back({x0, y0, u0, v0, c});
    verts_.push_back({x1, y1, u1, v1, c});
    verts_.push_back({x0, y1, u0, v1, c});
}

void Ui::rect(float x, float y, float w, float h, uint32_t c) { quad(x, y, x + w, y + h, kWhiteU, kWhiteV, kWhiteU, kWhiteV, c); }

void Ui::frame(float x, float y, float w, float h, float t, uint32_t c) {
    rect(x, y, w, t, c);
    rect(x, y + h - t, w, t, c);
    rect(x, y + t, t, h - 2 * t, c);
    rect(x + w - t, y + t, t, h - 2 * t, c);
}

namespace {
struct RP { float x, y, nx, ny; };
// Perimeter of a rounded rectangle, clockwise from the top-left arc, with outward normals.
void roundPoly(float x, float y, float w, float h, float r, int segs, std::vector<RP>& out) {
    out.clear();
    r = std::clamp(r, 0.75f, std::max(0.75f, std::min(w, h) * 0.5f));
    const float cxs[4] = {x + r, x + w - r, x + w - r, x + r};
    const float cys[4] = {y + r, y + r, y + h - r, y + h - r};
    const float a0[4] = {3.14159265f, 4.71238898f, 0.0f, 1.57079633f};
    for (int c = 0; c < 4; ++c)
        for (int i = 0; i <= segs; ++i) {
            float a = a0[c] + 1.57079633f * (float)i / (float)segs;
            float ca = std::cos(a), sa = std::sin(a);
            out.push_back({cxs[c] + r * ca, cys[c] + r * sa, ca, sa});
        }
}
int segsFor(float r) { return std::clamp((int)std::ceil(r / 2.5f), 2, 12); }
}  // namespace

void Ui::roundRect(float x, float y, float w, float h, float r, uint32_t c) {
    if (w <= 0.0f || h <= 0.0f || (c >> 24) == 0) return;
    static thread_local std::vector<RP> P;
    roundPoly(x, y, w, h, r, segsFor(r), P);
    const float cx = x + w * 0.5f, cy = y + h * 0.5f, aa = 1.0f;
    const uint32_t c0 = c & 0x00FFFFFFu;
    const size_t n = P.size();
    for (size_t i = 0; i < n; ++i) {
        const RP& a = P[i];
        const RP& b = P[(i + 1) % n];
        verts_.push_back({cx, cy, kWhiteU, kWhiteV, c});
        verts_.push_back({a.x, a.y, kWhiteU, kWhiteV, c});
        verts_.push_back({b.x, b.y, kWhiteU, kWhiteV, c});
        // one pixel of coverage fade outside the edge
        verts_.push_back({a.x, a.y, kWhiteU, kWhiteV, c});
        verts_.push_back({b.x, b.y, kWhiteU, kWhiteV, c});
        verts_.push_back({b.x + b.nx * aa, b.y + b.ny * aa, kWhiteU, kWhiteV, c0});
        verts_.push_back({a.x, a.y, kWhiteU, kWhiteV, c});
        verts_.push_back({b.x + b.nx * aa, b.y + b.ny * aa, kWhiteU, kWhiteV, c0});
        verts_.push_back({a.x + a.nx * aa, a.y + a.ny * aa, kWhiteU, kWhiteV, c0});
    }
}

void Ui::roundFrame(float x, float y, float w, float h, float r, float t, uint32_t c) {
    if (w <= 0.0f || h <= 0.0f || (c >> 24) == 0) return;
    t = std::max(t, 1.0f);
    static thread_local std::vector<RP> O, I;
    const int segs = segsFor(r);
    roundPoly(x, y, w, h, r, segs, O);
    roundPoly(x + t, y + t, w - 2 * t, h - 2 * t, std::max(0.75f, r - t), segs, I);
    const float aa = 1.0f;
    const uint32_t c0 = c & 0x00FFFFFFu;
    const size_t n = O.size();
    auto V = [&](float px, float py, uint32_t col) { verts_.push_back({px, py, kWhiteU, kWhiteV, col}); };
    for (size_t i = 0; i < n; ++i) {
        const RP& a = O[i];
        const RP& b = O[(i + 1) % n];
        const RP& ia = I[i];
        const RP& ib = I[(i + 1) % n];
        // the ring
        V(a.x, a.y, c); V(b.x, b.y, c); V(ib.x, ib.y, c);
        V(a.x, a.y, c); V(ib.x, ib.y, c); V(ia.x, ia.y, c);
        // outer fade
        V(a.x, a.y, c); V(b.x, b.y, c); V(b.x + b.nx * aa, b.y + b.ny * aa, c0);
        V(a.x, a.y, c); V(b.x + b.nx * aa, b.y + b.ny * aa, c0); V(a.x + a.nx * aa, a.y + a.ny * aa, c0);
        // inner fade
        V(ia.x, ia.y, c); V(ib.x, ib.y, c); V(ib.x - ib.nx * aa, ib.y - ib.ny * aa, c0);
        V(ia.x, ia.y, c); V(ib.x - ib.nx * aa, ib.y - ib.ny * aa, c0); V(ia.x - ia.nx * aa, ia.y - ia.ny * aa, c0);
    }
}

void Ui::disc(float cx, float cy, float r, uint32_t c) { roundRect(cx - r, cy - r, 2 * r, 2 * r, r, c); }

void Ui::gradientRect(float x, float y, float w, float h, uint32_t top, uint32_t bottom) {
    verts_.push_back({x, y, kWhiteU, kWhiteV, top});
    verts_.push_back({x + w, y, kWhiteU, kWhiteV, top});
    verts_.push_back({x + w, y + h, kWhiteU, kWhiteV, bottom});
    verts_.push_back({x, y, kWhiteU, kWhiteV, top});
    verts_.push_back({x + w, y + h, kWhiteU, kWhiteV, bottom});
    verts_.push_back({x, y + h, kWhiteU, kWhiteV, bottom});
}

void Ui::softShadow(float x, float y, float w, float h, float r, float blur, float alpha) {
    const int n = 6;
    const uint32_t base = 0x00000000u;
    for (int k = n; k >= 1; --k) {
        float e = blur * (float)k / (float)n;
        float a = alpha * (1.0f / (float)n) * (1.9f - 1.5f * (float)(k - 1) / (float)n);
        roundRect(x - e, y - e + blur * 0.35f, w + 2 * e, h + 2 * e, r + e, withAlpha(base, std::clamp(a, 0.0f, 1.0f)));
    }
}

// ---- type (Inter, proportional) ---------------------------------------------------------------

float Ui::pxForScale(int sc) const {
    int k = sc ? sc : scale_;
    return k <= 1 ? 11.0f : 8.5f * (float)k;
}

float Ui::typeWidth(const std::string& s, float px, bool bold) const {
    const float sc = px / (bold ? 40.0f : 22.0f);
    const OobeGlyph* tbl = bold ? kInterBoldGlyphs : kInterRegGlyphs;
    float w = 0.0f;
    for (unsigned char ch : s) {
        if (ch < 32 || ch > 126) ch = '?';
        w += tbl[ch - 32].adv * sc;
    }
    return w;
}

void Ui::type(float x, float y, const std::string& s, uint32_t color, float px, bool bold, bool shadow) {
    if (s.empty() || (color >> 24) == 0) return;
    const float sc = px / (bold ? 40.0f : 22.0f);
    const OobeGlyph* tbl = bold ? kInterBoldGlyphs : kInterRegGlyphs;
    const float y0 = (float)(bold ? kAtlasInterBoldY : kAtlasInterRegY);
    x = std::floor(x);
    y = std::floor(y);
    auto glyphs = [&](float ox, float oy, uint32_t c) {
        float cx = ox;
        for (unsigned char ch : s) {
            if (ch < 32 || ch > 126) ch = '?';
            const OobeGlyph& g = tbl[ch - 32];
            if (g.w > 0 && g.h > 0) {
                float gx = cx + g.ox * sc, gy = oy + g.oy * sc;
                quad(gx, gy, gx + g.w * sc, gy + g.h * sc, (float)g.x / kFontAtlasW, (y0 + g.y) / kFontAtlasH,
                     (float)(g.x + g.w) / kFontAtlasW, (y0 + g.y + g.h) / kFontAtlasH, c);
            }
            cx += g.adv * sc;
        }
    };
    if (shadow) glyphs(x + std::max(1.0f, px * 0.05f), y + std::max(1.0f, px * 0.06f), withAlpha(0u, ((color >> 24) & 255) / 255.0f * 0.6f));
    glyphs(x, y, color);
}

void Ui::typeCentered(float cx, float y, const std::string& s, uint32_t color, float px, bool bold) {
    type(cx - typeWidth(s, px, bold) * 0.5f, y, s, color, px, bold);
}

void Ui::typeRight(float rx, float y, const std::string& s, uint32_t color, float px, bool bold) {
    type(rx - typeWidth(s, px, bold), y, s, color, px, bold);
}

float Ui::textWidth(const std::string& s, int sc) const {
    int k = sc ? sc : scale_;
    return typeWidth(s, pxForScale(k), k > scale_);
}

// Legacy entry point: y is the top of an 8-unit capital box (the layouts were made for a pixel font whose
// capitals fill it); the proportional face is set so the middle of its capitals lands on the middle of that box.
void Ui::text(float x, float y, const std::string& s, uint32_t color, int sc, bool shadow) {
    int k = sc ? sc : scale_;
    float px = pxForScale(k);
    bool bold = k > scale_;
    float capMid = (bold ? 0.6125f : 0.6364f) * px;   // top of the line box -> middle of the capitals
    type(x, y + 4.0f * (float)k - capMid, s, color, px, bold, shadow || autoShadow_);
}

void Ui::textCentered(float cx, float y, const std::string& s, uint32_t color, int sc) {
    text(cx - textWidth(s, sc) * 0.5f, y, s, color, sc);
}

// ---- surfaces ---------------------------------------------------------------------------------

void Ui::panel(float x, float y, float w, float h) {
    const float u = unit();
    roundRect(x, y, w, h, 8 * u, col::alpha(ident::Bg0, 0.9f));
    roundFrame(x, y, w, h, 8 * u, std::max(1.0f, u), ident::StrokeSoft);
}

// Control surface (the legacy "bevel"): translucent white over the panel, hairline stroke.
void Ui::bevel(float x, float y, float w, float h, bool hot, bool pressed, bool disabled) {
    const float u = unit();
    float a = disabled ? 0.04f : pressed ? 0.03f : hot ? 0.10f : 0.05f;
    roundRect(x, y, w, h, 6 * u, withAlpha(0x00FFFFFFu, a));
    roundFrame(x, y, w, h, 6 * u, std::max(1.0f, u), hot && !disabled ? col::alpha(ident::Accent, 0.9f) : ident::StrokeSoft);
}

void Ui::identPanel(float x, float y, float w, float h, float fillAlpha) {
    const float u = unit();
    roundRect(x, y, w, h, 8 * u, col::alpha(ident::Bg1, fillAlpha));
    roundFrame(x, y, w, h, 8 * u, std::max(1.0f, u), ident::StrokeSoft);
}

void Ui::card(float x, float y, float w, float h, float r, float fillAlpha, bool shadow) {
    const float u = unit();
    if (shadow) softShadow(x, y, w, h, r, 14 * u, 0.45f);
    roundRect(x, y, w, h, r, col::alpha(ident::Bg1, fillAlpha));
    roundFrame(x, y, w, h, r, std::max(1.0f, u), ident::StrokeSoft);
    // faint top highlight, the way Windows 11 lights a raised surface
    rect(x + r, y + 0.5f, std::max(0.0f, w - 2.0f * r), 1.0f, withAlpha(0x00FFFFFFu, 0.09f));
}

bool Ui::hit(float x, float y, float w, float h) const { return mx_ >= x && my_ >= y && mx_ < x + w && my_ < y + h; }

uint32_t Ui::hash(const char* id) const {
    uint32_t h = 2166136261u;
    for (const char* p = id; *p; ++p) { h ^= (uint8_t)*p; h *= 16777619u; }
    return h ? h : 1;
}

void Ui::setTooltip(const char* tip) {
    if (tip) tip_ = tip;
}

// ---- widgets ----------------------------------------------------------------------------------

bool Ui::button(const char* id, float x, float y, float w, float h, const std::string& label, const char* tip, bool disabled) {
    uint32_t hid = hash(id);
    const float u = unit();
    bool over = hit(x, y, w, h);
    if (over) { hot_ = hid; overUi_ = true; if (tip) tip_ = tip; }
    bool focus = registerFocus(hid, x, y, w, h);
    bool clicked = false;
    if (over && mousePressed_ && !disabled) active_ = hid;
    if (active_ == hid && mouseReleased_ && over && !disabled) clicked = true;
    if (focus && activate_ && !disabled) clicked = true;
    if (clicked) clickEvent_ = true;
    bool pressed = active_ == hid && mouseDown_;
    float ha = animate(hid, over || focus ? 1.0f : 0.0f);
    float a = disabled ? 0.03f : pressed ? 0.03f : lerpf(0.055f, 0.11f, ha);
    roundRect(x, y, w, h, 6 * u, withAlpha(0x00FFFFFFu, a));
    roundFrame(x, y, w, h, 6 * u, std::max(1.0f, u), lerpCol(ident::StrokeSoft, col::alpha(ident::Accent, 0.85f), disabled ? 0.0f : ha * 0.8f));
    if (focus) focusRing(x, y, w, h, 6 * u);
    uint32_t tc = disabled ? ident::TextMute : lerpCol(ident::Text, ident::AccentHi, ha * 0.35f);
    float px = pxForScale(0);
    while (px > 10.0f && typeWidth(label, px) + 14.0f * u > w) px -= 1.0f;   // a long label steps down (never overflows)
    typeCentered(x + w * 0.5f, y + (h - px * 1.0f) * 0.5f - px * 0.08f, label, tc, px);
    return clicked;
}

bool Ui::menuButton(const char* id, float x, float y, float w, float h, const std::string& label, bool primary, const char* tip) {
    uint32_t hid = hash(id);
    const float u = unit();
    bool over = hit(x, y, w, h);
    if (over) { hot_ = hid; overUi_ = true; if (tip) tip_ = tip; }
    bool focus = registerFocus(hid, x, y, w, h);
    bool clicked = false;
    if (over && mousePressed_) active_ = hid;
    if (active_ == hid && mouseReleased_ && over) clicked = true;
    if (focus && activate_) clicked = true;
    if (clicked) { clickEvent_ = true; if (primary) primaryClick_ = true; }
    bool pressed = active_ == hid && mouseDown_;
    float ha = animate(hid, over || focus ? 1.0f : 0.0f);
    const float r = 7 * u;
    float px = pxForScale(0) * (primary ? 1.0f : 0.96f);
    float ty = y + (h - px) * 0.5f - px * 0.08f;
    if (primary) {
        if (ha > 0.01f) softShadow(x, y, w, h, r, 10 * u, 0.30f * ha);
        roundRect(x, y, w, h, r, pressed ? 0xFF034CC0 : lerpCol(ident::Accent, ident::AccentHi, ha));
        type(x + 14 * u, ty, label, 0xFF100C0A, px, true);
        icon(11, x + w - 16 * u, y + h * 0.5f, 7 * u, 0xFF100C0A);
    } else {
        roundRect(x, y, w, h, r, withAlpha(0x00FFFFFFu, pressed ? 0.03f : lerpf(0.0f, 0.10f, ha)));
        if (ha > 0.01f) roundRect(x + 3 * u, y + h * 0.5f - 7 * u * ha, 3 * u, 14 * u * ha, 1.5f * u, ident::Accent);   // the marker slides in
        type(x + 14 * u + 6 * u * ha, ty, label, lerpCol(ident::TextDim, ident::Text, ha), px);
        if (ha > 0.05f) icon(11, x + w - 16 * u, y + h * 0.5f, 6 * u, withAlpha(ident::Accent, ha));
    }
    if (focus) focusRing(x, y, w, h, r);
    return clicked;
}

bool Ui::pill(const char* id, float x, float y, float w, float h, const std::string& label, bool accent, const char* tip) {
    uint32_t hid = hash(id);
    const float u = unit();
    bool over = hit(x, y, w, h);
    if (over) { hot_ = hid; overUi_ = true; if (tip) tip_ = tip; }
    bool focus = registerFocus(hid, x, y, w, h);
    bool clicked = false;
    if (over && mousePressed_) active_ = hid;
    if (active_ == hid && mouseReleased_ && over) clicked = true;
    if (focus && activate_) clicked = true;
    if (clicked) clickEvent_ = true;
    float ha = animate(hid, over || focus ? 1.0f : 0.0f);
    bool pressed = active_ == hid && mouseDown_;
    if (accent) roundRect(x, y, w, h, h * 0.5f, lerpCol(withAlpha(ident::Accent, 0.22f), withAlpha(ident::Accent, 0.4f), ha));
    else roundRect(x, y, w, h, h * 0.5f, withAlpha(0x00FFFFFFu, pressed ? 0.04f : lerpf(0.06f, 0.13f, ha)));
    roundFrame(x, y, w, h, h * 0.5f, std::max(1.0f, u), accent ? col::alpha(ident::Accent, 0.8f) : ident::StrokeSoft);
    if (focus) focusRing(x, y, w, h, h * 0.5f);
    float px = pxForScale(0) * 0.9f;
    typeCentered(x + w * 0.5f, y + (h - px) * 0.5f - px * 0.08f, label, accent ? ident::AccentHi : lerpCol(ident::TextDim, ident::Text, ha), px);
    return clicked;
}

bool Ui::cardButton(const char* id, float x, float y, float w, float h, bool selected, float r, const char* tip) {
    uint32_t hid = hash(id);
    const float u = unit();
    bool over = hit(x, y, w, h);
    if (over) { hot_ = hid; overUi_ = true; if (tip) tip_ = tip; }
    bool focus = registerFocus(hid, x, y, w, h);
    bool clicked = false;
    if (over && mousePressed_) active_ = hid;
    if (active_ == hid && mouseReleased_ && over) clicked = true;
    if (focus && activate_) clicked = true;
    if (clicked) clickEvent_ = true;
    float ha = animate(hid, over || focus ? 1.0f : 0.0f);
    float sa = animate(hid ^ 0x2545F491u, selected ? 1.0f : 0.0f, 12.0f);
    softShadow(x, y, w, h, r, (6.0f + 6.0f * ha) * u, 0.30f);
    roundRect(x, y, w, h, r, lerpCol(withAlpha(ident::Bg1, 0.90f), withAlpha(ident::Bg2, 0.96f), std::max(ha * 0.8f, sa * 0.6f)));
    roundFrame(x, y, w, h, r, std::max(1.0f, u) * (1.0f + sa), lerpCol(ident::StrokeSoft, col::alpha(ident::Accent, 1.0f), std::max(sa, ha * 0.55f)));
    if (focus) focusRing(x, y, w, h, r);
    return clicked;
}

bool Ui::tile(const char* id, float x, float y, float w, float h, const std::string& title, const std::string& sub, int ic,
              bool primary, const char* tip) {
    uint32_t hid = hash(id);
    const float u = unit();
    bool over = hit(x, y, w, h);
    if (over) { hot_ = hid; overUi_ = true; if (tip) tip_ = tip; }
    bool focus = registerFocus(hid, x, y, w, h);
    bool clicked = false;
    if (over && mousePressed_) active_ = hid;
    if (active_ == hid && mouseReleased_ && over) clicked = true;
    if (focus && activate_) clicked = true;
    if (clicked) { clickEvent_ = true; if (primary) primaryClick_ = true; }
    float ha = animate(hid, over || focus ? 1.0f : 0.0f, 10.0f);
    bool pressed = active_ == hid && mouseDown_;
    const float lift = (pressed ? -0.5f : 2.0f) * u * ha;
    const float ty = y - lift;
    const float r = 10 * u;
    softShadow(x, ty, w, h, r, (8.0f + 10.0f * ha) * u, 0.40f + 0.2f * ha);
    if (primary) {
        roundRect(x, ty, w, h, r, lerpCol(ident::Accent, ident::AccentHi, ha * 0.8f));
        gradientRect(x + 1, ty + 1, w - 2, h * 0.5f, 0x22FFFFFF, 0x00FFFFFF);
    } else {
        roundRect(x, ty, w, h, r, lerpCol(withAlpha(ident::Bg1, 0.88f), withAlpha(ident::Bg2, 0.96f), ha));
        roundFrame(x, ty, w, h, r, std::max(1.0f, u), lerpCol(ident::StrokeSoft, col::alpha(ident::Accent, 0.9f), ha));
    }
    const uint32_t fg = primary ? 0xFF100C0A : ident::Text;
    const uint32_t fg2 = primary ? 0xCC100C0A : ident::TextDim;
    float ic_r = 17 * u;
    disc(x + 16 * u + ic_r, ty + 16 * u + ic_r, ic_r, primary ? 0x26000000 : withAlpha(ident::Accent, 0.16f + 0.1f * ha));
    icon(ic, x + 16 * u + ic_r, ty + 16 * u + ic_r, 14 * u, primary ? 0xFF100C0A : ident::AccentHi);
    float tpx = pxForScale(0) * 1.12f, spx = pxForScale(0) * 0.78f;
    type(x + 16 * u, ty + h - 16 * u - tpx - spx * 1.5f, title, fg, tpx, true);
    type(x + 16 * u, ty + h - 14 * u - spx * 1.15f, sub, fg2, spx);
    if (focus) focusRing(x, ty, w, h, r);
    return clicked;
}

bool Ui::sliderInt(const char* id, float x, float y, float w, float h, const std::string& label, int& value, int lo, int hi,
                   int step, const char* tip, const char* suffix) {
    uint32_t hid = hash(id);
    const float u = unit();
    bool over = hit(x, y, w, h);
    if (over) { hot_ = hid; overUi_ = true; if (tip) tip_ = tip; }
    bool focus = registerFocus(hid, x, y, w, h);
    if (over && mousePressed_) active_ = hid;
    int old = value;
    char vbuf[48];
    std::snprintf(vbuf, sizeof(vbuf), "%d%s", value, suffix);
    char vmax[48];
    std::snprintf(vmax, sizeof(vmax), "%d%s", std::max(std::abs(hi), std::abs(lo)), suffix);
    const float px = pxForScale(0) * 0.95f;
    const float vw = typeWidth(vmax, px, true);
    const float tx0 = x + std::max(w * 0.42f, typeWidth(label, px) + 24 * u), tx1 = x + w - 16 * u - vw - 10 * u;
    const float tw = std::max(8.0f, tx1 - tx0);
    if (active_ == hid && mouseDown_) {
        float f = std::clamp((mx_ - tx0) / tw, 0.0f, 1.0f);
        int v = lo + (int)std::lround(f * (hi - lo) / step) * step;
        value = std::clamp(v, lo, hi);
    }
    if (over && in_ && in_->wheel != 0) value = std::clamp(value + step * (in_->wheel > 0 ? 1 : -1), lo, hi);
    if (int d = navTakeX(hid)) value = std::clamp(value + d * step, lo, hi);
    float ha = animate(hid, over || active_ == hid || focus ? 1.0f : 0.0f);
    roundRect(x, y, w, h, 6 * u, withAlpha(0x00FFFFFFu, lerpf(0.04f, 0.075f, ha)));
    float f = hi > lo ? (float)(value - lo) / (float)(hi - lo) : 0;
    type(x + 12 * u, y + (h - px) * 0.5f - px * 0.08f, label, lerpCol(ident::TextDim, ident::Text, ha), px);
    float cy = y + h * 0.5f, th = 3.0f * u;
    roundRect(tx0, cy - th * 0.5f, tw, th, th * 0.5f, 0x38FFFFFF);
    roundRect(tx0, cy - th * 0.5f, std::max(th, tw * f), th, th * 0.5f, ident::Accent);
    float kr = lerpf(6.0f, 7.5f, ha) * u, kx = tx0 + tw * f;
    disc(kx, cy + 0.5f * u, kr + 1.5f * u, 0x30000000);
    disc(kx, cy, kr, 0xFFF2F2F2);
    disc(kx, cy, kr * 0.42f, ident::Accent);
    typeRight(x + w - 12 * u, y + (h - px) * 0.5f - px * 0.08f, vbuf, ident::Text, px, true);
    if (focus) focusRing(x, y, w, h, 6 * u);
    return value != old;
}

bool Ui::toggle(const char* id, float x, float y, float w, float h, const std::string& label, int& value, const char* tip) {
    uint32_t hid = hash(id);
    const float u = unit();
    bool over = hit(x, y, w, h);
    if (over) { hot_ = hid; overUi_ = true; if (tip) tip_ = tip; }
    bool focus = registerFocus(hid, x, y, w, h);
    bool clicked = false;
    if (over && mousePressed_) active_ = hid;
    if (active_ == hid && mouseReleased_ && over) clicked = true;
    if (focus && activate_) clicked = true;
    if (int d = navTakeX(hid)) { if ((d > 0) != (value != 0)) clicked = true; }
    if (clicked) { value = value ? 0 : 1; clickEvent_ = true; }
    float ha = animate(hid, over || focus ? 1.0f : 0.0f);
    float on = animate(hid ^ 0x9E3779B9u, value ? 1.0f : 0.0f, 9.0f);
    roundRect(x, y, w, h, 6 * u, withAlpha(0x00FFFFFFu, lerpf(0.04f, 0.075f, ha)));
    const float px = pxForScale(0) * 0.95f;
    type(x + 12 * u, y + (h - px) * 0.5f - px * 0.08f, label, lerpCol(ident::TextDim, ident::Text, ha), px);
    const float sw = 36 * u, sh = 18 * u, sx = x + w - 14 * u - sw, sy = y + (h - sh) * 0.5f;
    roundRect(sx, sy, sw, sh, sh * 0.5f, lerpCol(0x00FFFFFF, ident::Accent, on));
    if (on < 0.98f) roundFrame(sx, sy, sw, sh, sh * 0.5f, std::max(1.0f, u), withAlpha(0x00FFFFFFu, lerpf(0.55f, 0.0f, on)));
    float kr = lerpf(4.5f, 6.0f, std::max(on, ha * 0.4f)) * u;
    disc(sx + sh * 0.5f + (sw - sh) * on, sy + sh * 0.5f, kr, lerpCol(0xFFE6E6E6, 0xFF100C0A, on));
    typeRight(sx - 8 * u, y + (h - px) * 0.5f - px * 0.08f, value ? "On" : "Off", ident::TextMute, px * 0.9f);
    if (focus) focusRing(x, y, w, h, 6 * u);
    return clicked;
}

bool Ui::cycle(const char* id, float x, float y, float w, float h, const std::string& label, int& value,
               const std::vector<std::string>& options, const char* tip) {
    if (options.empty()) return false;
    uint32_t hid = hash(id);
    const float u = unit();
    int idx = std::clamp(value, 0, (int)options.size() - 1);
    bool over = hit(x, y, w, h);
    if (over) { hot_ = hid; overUi_ = true; if (tip) tip_ = tip; }
    bool focus = registerFocus(hid, x, y, w, h);
    const float px = pxForScale(0) * 0.95f;
    float vw = 0;
    for (const auto& o : options) vw = std::max(vw, typeWidth(o, px));
    const float fw = std::min(w * 0.58f, std::max(w * 0.30f, vw + 56 * u)), fx = x + w - 10 * u - fw, fh = h - 8 * u, fy = y + 4 * u;
    bool changed = false;
    if (over && mousePressed_) active_ = hid;
    if (active_ == hid && mouseReleased_ && over) {
        bool left = mx_ < fx + fw * 0.5f && mx_ >= fx;
        value = left ? (idx + (int)options.size() - 1) % (int)options.size() : (idx + 1) % (int)options.size();
        clickEvent_ = true; changed = true;
    } else if (over && in_ && in_->pressed[2]) {   // right click cycles backwards
        value = (idx + (int)options.size() - 1) % (int)options.size();
        clickEvent_ = true; changed = true;
    } else if (int d = navTakeX(hid)) {
        value = (idx + (d > 0 ? 1 : (int)options.size() - 1)) % (int)options.size();
        clickEvent_ = true; changed = true;
    } else if (focus && activate_) {
        value = (idx + 1) % (int)options.size();
        clickEvent_ = true; changed = true;
    }
    idx = std::clamp(value, 0, (int)options.size() - 1);
    float ha = animate(hid, over || focus ? 1.0f : 0.0f);
    roundRect(x, y, w, h, 6 * u, withAlpha(0x00FFFFFFu, lerpf(0.04f, 0.075f, ha)));
    type(x + 12 * u, y + (h - px) * 0.5f - px * 0.08f, label, lerpCol(ident::TextDim, ident::Text, ha), px);
    roundRect(fx, fy, fw, fh, 5 * u, withAlpha(0x00FFFFFFu, lerpf(0.07f, 0.12f, ha)));
    roundFrame(fx, fy, fw, fh, 5 * u, std::max(1.0f, u), ident::StrokeSoft);
    icon(11, fx + fw - 12 * u, y + h * 0.5f, 8 * u, lerpCol(ident::TextDim, ident::AccentHi, ha));
    icon(12, fx + 12 * u, y + h * 0.5f, 8 * u, lerpCol(ident::TextDim, ident::AccentHi, ha));
    typeCentered(fx + fw * 0.5f, y + (h - px) * 0.5f - px * 0.08f, options[idx], ident::Text, px, true);
    if (focus) focusRing(x, y, w, h, 6 * u);
    return changed;
}

bool Ui::tab(const char* id, float x, float y, float w, float h, const std::string& label, bool selected) {
    uint32_t hid = hash(id);
    const float u = unit();
    bool over = hit(x, y, w, h);
    if (over) { hot_ = hid; overUi_ = true; }
    bool focus = registerFocus(hid, x, y, w, h);
    bool clicked = false;
    if (over && mousePressed_) active_ = hid;
    if (active_ == hid && mouseReleased_ && over) clicked = true;
    if (focus && activate_) clicked = true;
    if (clicked) clickEvent_ = true;
    float ha = animate(hid, over || focus ? 1.0f : 0.0f);
    float sa = animate(hid ^ 0x51ED270Bu, selected ? 1.0f : 0.0f, 12.0f);
    roundRect(x, y, w, h, 6 * u, withAlpha(0x00FFFFFFu, std::max(lerpf(0.0f, 0.07f, ha), sa * 0.05f)));
    float px = pxForScale(0) * 0.95f;
    while (px > 9.0f && typeWidth(label, px) + 10.0f * u > w) px -= 1.0f;
    typeCentered(x + w * 0.5f, y + (h - px) * 0.5f - px * 0.1f - 1.0f * u * 0.0f, label, lerpCol(ident::TextDim, ident::Text, std::max(sa, ha * 0.8f)), px, selected);
    float uw = std::min(w - 12 * u, typeWidth(label, px, true) + 8 * u) * sa;
    if (uw > 1.0f) roundRect(x + (w - uw) * 0.5f, y + h - 4.5f * u, uw, 2.5f * u, 1.25f * u, ident::Accent);
    if (focus) focusRing(x, y, w, h, 6 * u);
    return clicked;
}

bool Ui::keyBind(const char* id, float x, float y, float w, float h, const std::string& label, int& key, const char* tip) {
    uint32_t hid = hash(id);
    const float u = unit();
    bool changed = false;
    if (bindingId_ == hid && in_) {
        int k = in_->lastPressedKey;
        if (k == 27) bindingId_ = 0;
        else if (k == 46) { key = 0; bindingId_ = 0; changed = true; }
        else if (k > 0 && !(k == 1 && hit(x, y, w, h) && mousePressed_ && false)) {
            key = k;
            bindingId_ = 0;
            changed = true;
        }
    }
    bool over = hit(x, y, w, h);
    if (over) { hot_ = hid; overUi_ = true; if (tip) tip_ = tip; }
    bool focus = registerFocus(hid, x, y, w, h);
    bool waiting = bindingId_ == hid;
    bool wasWaiting = waiting;
    bool clicked = false;
    if (over && mousePressed_) active_ = hid;
    if (active_ == hid && mouseReleased_ && over) clicked = true;
    if (focus && activate_) clicked = true;
    if (clicked) clickEvent_ = true;
    if (clicked && !wasWaiting && !changed) bindingId_ = hid;
    waiting = bindingId_ == hid;
    float ha = animate(hid, over || focus || waiting ? 1.0f : 0.0f);
    roundRect(x, y, w, h, 6 * u, withAlpha(0x00FFFFFFu, lerpf(0.04f, 0.075f, ha)));
    const float px = pxForScale(0) * 0.95f;
    type(x + 12 * u, y + (h - px) * 0.5f - px * 0.08f, label, lerpCol(ident::TextDim, ident::Text, ha), px);
    std::string kv = waiting ? std::string("Press a key...") : std::string(keyName(key));
    float kw = std::max(52 * u, typeWidth(kv, px * 0.92f, true) + 22 * u), kh = h - 10 * u;
    float kx = x + w - 10 * u - kw, ky = y + 5 * u;
    roundRect(kx, ky, kw, kh, 5 * u, waiting ? ident::Accent : withAlpha(0x00FFFFFFu, 0.10f));
    roundFrame(kx, ky, kw, kh, 5 * u, std::max(1.0f, u), waiting ? ident::AccentHi : ident::StrokeStrong);
    roundRect(kx + 2 * u, ky + kh - 3 * u, kw - 4 * u, 1.5f * u, 0.75f * u, waiting ? 0x33000000 : 0x14FFFFFF);   // keycap lip
    typeCentered(kx + kw * 0.5f, ky + (kh - px * 0.92f) * 0.5f - px * 0.08f, kv, waiting ? 0xFF100C0A : ident::Text, px * 0.92f, true);
    if (focus) focusRing(x, y, w, h, 6 * u);
    return changed;
}

void Ui::end() {
    // ---- settle keyboard / controller focus for the next frame
    if (!foc_.empty() && (kbd_ || navX_ || navY_ || navTab_ || navTabBack_)) {
        int cur = -1;
        for (int i = 0; i < (int)foc_.size(); ++i) if (foc_[i].id == focusId_) { cur = i; break; }
        uint32_t before = focusId_;
        if (cur < 0) {
            if (navX_ || navY_ || navTab_ || navTabBack_ || activate_) focusId_ = foc_.front().id;
        } else if (navTab_) {
            focusId_ = foc_[(size_t)((cur + 1) % (int)foc_.size())].id;
        } else if (navTabBack_) {
            focusId_ = foc_[(size_t)((cur + (int)foc_.size() - 1) % (int)foc_.size())].id;
        } else if (navY_ || (navX_ && !navXTaken_)) {
            const Focusable& c = foc_[(size_t)cur];
            float ccx = c.x + c.w * 0.5f, ccy = c.y + c.h * 0.5f;
            float best = 1e30f; int bi = -1;
            for (int i = 0; i < (int)foc_.size(); ++i) {
                if (i == cur) continue;
                float dx = foc_[i].x + foc_[i].w * 0.5f - ccx, dy = foc_[i].y + foc_[i].h * 0.5f - ccy;
                float along = navY_ ? dy * (float)navY_ : dx * (float)navX_;
                float across = navY_ ? std::fabs(dx) : std::fabs(dy);
                if (along < 3.0f) continue;
                float score = along + 2.0f * across;
                if (score < best) { best = score; bi = i; }
            }
            if (bi >= 0) focusId_ = foc_[(size_t)bi].id;
        }
        if (focusId_ != before) focusMoved_ = true;
    }
    if (tip_.empty() || hoverTime_ < 0.35f) return;
    // word-wrap the tooltip to ~44 characters
    std::vector<std::string> lines;
    std::string cur, word;
    auto flushWord = [&]() {
        if (cur.size() + word.size() + 1 > 44 && !cur.empty()) { lines.push_back(cur); cur.clear(); }
        if (!cur.empty()) cur += ' ';
        cur += word;
        word.clear();
    };
    for (char c : tip_) {
        if (c == ' ') flushWord();
        else if (c == '\n') { flushWord(); lines.push_back(cur); cur.clear(); }
        else word += c;
    }
    flushWord();
    if (!cur.empty()) lines.push_back(cur);
    const float u = unit(), px = pxForScale(0) * 0.82f, lh = px * 1.35f;
    float maxw = 0;
    for (auto& l : lines) maxw = std::max(maxw, typeWidth(l, px));
    float bw = maxw + 22 * u, bh = lh * (float)lines.size() + 14 * u;
    float bx = std::min(mx_ + 14 * u, (float)w_ - bw - 6 * u), by = std::min(my_ + 18 * u, (float)h_ - bh - 6 * u);
    softShadow(bx, by, bw, bh, 7 * u, 14 * u, 0.5f);
    roundRect(bx, by, bw, bh, 7 * u, col::alpha(0xFF1E1B19, 0.97f));
    roundFrame(bx, by, bw, bh, 7 * u, std::max(1.0f, u), ident::StrokeStrong);
    for (size_t i = 0; i < lines.size(); ++i) type(bx + 11 * u, by + 7 * u + lh * (float)i, lines[i], ident::Text, px);
}

// ---- icons ------------------------------------------------------------------------------------

namespace {
// a rotated thick line as a quad (plus a one pixel fade on both long edges)
}
void Ui::icon(int which, float cx, float cy, float sz, uint32_t c) {
    const float u = unit();
    auto line = [&](float x0, float y0, float x1, float y1, float wd) {
        float dx = x1 - x0, dy = y1 - y0, l = std::sqrt(dx * dx + dy * dy);
        if (l < 0.01f) return;
        float nx = -dy / l * wd * 0.5f, ny = dx / l * wd * 0.5f;
        uint32_t c0 = c & 0x00FFFFFFu;
        auto V = [&](float px, float py, uint32_t cc) { verts_.push_back({px, py, kWhiteU, kWhiteV, cc}); };
        V(x0 + nx, y0 + ny, c); V(x1 + nx, y1 + ny, c); V(x1 - nx, y1 - ny, c);
        V(x0 + nx, y0 + ny, c); V(x1 - nx, y1 - ny, c); V(x0 - nx, y0 - ny, c);
        float fx = -dy / l, fy = dx / l;   // 1 px fade
        V(x0 + nx, y0 + ny, c); V(x1 + nx, y1 + ny, c); V(x1 + nx + fx, y1 + ny + fy, c0);
        V(x0 + nx, y0 + ny, c); V(x1 + nx + fx, y1 + ny + fy, c0); V(x0 + nx + fx, y0 + ny + fy, c0);
        V(x0 - nx, y0 - ny, c); V(x1 - nx, y1 - ny, c); V(x1 - nx - fx, y1 - ny - fy, c0);
        V(x0 - nx, y0 - ny, c); V(x1 - nx - fx, y1 - ny - fy, c0); V(x0 - nx - fx, y0 - ny - fy, c0);
    };
    auto tri = [&](float x0, float y0, float x1, float y1, float x2, float y2) {
        verts_.push_back({x0, y0, kWhiteU, kWhiteV, c}); verts_.push_back({x1, y1, kWhiteU, kWhiteV, c}); verts_.push_back({x2, y2, kWhiteU, kWhiteV, c});
    };
    const float k = sz * 0.5f, t = std::max(1.5f, 1.7f * u);
    switch (which) {
    case 0: case 9: tri(cx - k * 0.55f, cy - k * 0.85f, cx - k * 0.55f, cy + k * 0.85f, cx + k * 0.85f, cy); break;                 // play
    case 1: roundRect(cx - k * 0.95f, cy - k * 0.1f, k * 0.9f, k * 0.9f, 1.5f * u, c); roundRect(cx + k * 0.05f, cy - k * 0.1f, k * 0.9f, k * 0.9f, 1.5f * u, c);
            roundRect(cx - k * 0.45f, cy - k * 1.0f, k * 0.9f, k * 0.9f, 1.5f * u, c); break;                                      // blocks
    case 2: disc(cx, cy - k * 0.25f, k * 0.62f, c); tri(cx - k * 0.5f, cy - k * 0.05f, cx + k * 0.5f, cy - k * 0.05f, cx, cy + k * 0.95f); break;   // pin
    case 3: roundFrame(cx - k * 0.9f, cy - k * 0.9f, k * 1.8f, k * 1.8f, k * 0.9f, t, c); typeCentered(cx, cy - k * 0.78f, "?", c, k * 1.5f, true); break;
    case 4: {   // gear: ring with teeth
        roundFrame(cx - k * 0.55f, cy - k * 0.55f, k * 1.1f, k * 1.1f, k * 0.55f, t * 1.2f, c);
        for (int i = 0; i < 8; ++i) { float a = 0.7853982f * (float)i; line(cx + std::cos(a) * k * 0.6f, cy + std::sin(a) * k * 0.6f, cx + std::cos(a) * k * 0.98f, cy + std::sin(a) * k * 0.98f, t * 1.5f); }
        break; }
    case 5: line(cx - k * 0.7f, cy - k * 0.7f, cx + k * 0.7f, cy + k * 0.7f, t * 1.2f); line(cx + k * 0.7f, cy - k * 0.7f, cx - k * 0.7f, cy + k * 0.7f, t * 1.2f); break;   // exit (x)
    case 6: roundFrame(cx - k * 0.9f, cy - k * 0.9f, k * 1.8f, k * 1.8f, k * 0.9f, t, c); disc(cx, cy - k * 0.42f, t * 0.8f, c); line(cx, cy - k * 0.1f, cx, cy + k * 0.5f, t); break;   // info
    case 7: line(cx - k * 0.25f, cy - k * 0.9f, cx - k * 0.25f, cy - k * 0.2f, t * 1.2f); line(cx + k * 0.25f, cy - k * 0.9f, cx + k * 0.25f, cy - k * 0.2f, t * 1.2f);
            tri(cx - k * 0.25f, cy - k * 0.25f, cx + k * 0.25f, cy - k * 0.25f, cx - k * 0.85f, cy + k * 0.85f); tri(cx + k * 0.25f, cy - k * 0.25f, cx + k * 0.85f, cy + k * 0.85f, cx - k * 0.85f, cy + k * 0.85f);
            break;   // flask
    case 8: line(cx - k * 0.8f, cy + k * 0.8f, cx + k * 0.35f, cy - k * 0.35f, t * 1.5f); disc(cx + k * 0.5f, cy - k * 0.5f, k * 0.45f, c); break;   // wrench
    case 10: tri(cx - k * 1.0f, cy - k * 0.1f, cx + k * 1.0f, cy - k * 0.1f, cx, cy - k * 0.95f); roundRect(cx - k * 0.7f, cy - k * 0.15f, k * 1.4f, k * 1.05f, 1.5f * u, c); break;   // home
    case 11: line(cx - k * 0.35f, cy - k * 0.8f, cx + k * 0.45f, cy, t); line(cx + k * 0.45f, cy, cx - k * 0.35f, cy + k * 0.8f, t); break;   // chevron right
    case 12: line(cx + k * 0.35f, cy - k * 0.8f, cx - k * 0.45f, cy, t); line(cx - k * 0.45f, cy, cx + k * 0.35f, cy + k * 0.8f, t); break;   // chevron left
    default: break;
    }
}

// ---- AAA OOBE Inter typography & studio visual primitives ------------------

void Ui::oobeRect(float x, float y, float w, float h, uint32_t color) {
    if (w <= 0.0f || h <= 0.0f) return;
    logos_.push_back({x, y, w, h, 1.0f, 5, 0.0f, 0.0f, 1.0f, 1.0f, color});
}

void Ui::oobeFrame(float x, float y, float w, float h, float t, uint32_t color) {
    oobeRect(x, y, w, t, color);
    oobeRect(x, y + h - t, w, t, color);
    oobeRect(x, y + t, t, h - 2.0f * t, color);
    oobeRect(x + w - t, y + t, t, h - 2.0f * t, color);
}

float Ui::oobeTextWidth(const std::string& s, float pxHeight, bool bold) const {
    const float basePx = bold ? 40.0f : 22.0f;
    const float sc = pxHeight / basePx;
    const OobeGlyph* tbl = bold ? kInterBoldGlyphs : kInterRegGlyphs;
    float x = 0.0f;
    for (unsigned char ch : s) {
        if (ch < 32 || ch > 126) ch = ' ';
        x += tbl[ch - 32].adv * sc;
    }
    return x;
}

void Ui::oobeText(float x, float y, const std::string& s, uint32_t color, float pxHeight, bool bold) {
    if (s.empty()) return;
    const float basePx = bold ? 40.0f : 22.0f;
    const float sc = pxHeight / basePx;
    const OobeGlyph* tbl = bold ? kInterBoldGlyphs : kInterRegGlyphs;
    const float aw = (float)(bold ? kInterBoldW : kInterRegW);
    const float ah = (float)(bold ? kInterBoldH : kInterRegH);
    const int texId = bold ? 4 : 3;
    float cx = x;
    for (unsigned char ch : s) {
        if (ch < 32 || ch > 126) ch = ' ';
        const OobeGlyph& g = tbl[ch - 32];
        if (g.w > 0 && g.h > 0) {
            float gx = cx + g.ox * sc;
            float gy = y + g.oy * sc;
            float gw = g.w * sc;
            float gh = g.h * sc;
            logos_.push_back({gx, gy, gw, gh, 1.0f, texId,
                              g.x / aw, g.y / ah, (g.x + g.w) / aw, (g.y + g.h) / ah, color});
        }
        cx += g.adv * sc;
    }
}

void Ui::oobeTextCentered(float cx, float y, const std::string& s, uint32_t color, float pxHeight, bool bold) {
    oobeText(std::floor(cx - oobeTextWidth(s, pxHeight, bold) * 0.5f), y, s, color, pxHeight, bold);
}

void Ui::oobeTextRight(float rx, float y, const std::string& s, uint32_t color, float pxHeight, bool bold) {
    oobeText(std::floor(rx - oobeTextWidth(s, pxHeight, bold)), y, s, color, pxHeight, bold);
}

bool Ui::oobeButton(const char* id, float x, float y, float w, float h, const std::string& label, bool primary, float pxHeight) {
    uint32_t hid = hash(id);
    bool over = hit(x, y, w, h);
    if (over) { hot_ = hid; overUi_ = true; }
    bool clicked = false;
    if (over && mousePressed_) active_ = hid;
    if (active_ == hid && mouseReleased_) {
        if (over) { clicked = true; clickEvent_ = true; }
        active_ = 0;
    }
    bool press = (active_ == hid && over);
    uint32_t bg = primary
        ? (press ? 0xFF034AB8u : (over ? ident::AccentHi : ident::Accent))
        : (press ? 0xFF232730u : (over ? 0xFF1C2029u : 0xFF13161Cu));
    uint32_t brd = primary ? (over ? 0xFF4CA8FFu : ident::AccentHi) : (over ? ident::Accent : 0xFF2A2F3Bu);
    oobeRect(x, y, w, h, bg);
    oobeFrame(x, y, w, h, 1.0f, brd);
    uint32_t tc = primary ? 0xFF0A0A0Cu : (over ? col::White : ident::Text);
    oobeTextCentered(x + w * 0.5f, y + (h - pxHeight * 1.15f) * 0.5f, label, tc, pxHeight, primary);
    return clicked;
}

bool Ui::oobeKeyRow(const char* id, float x, float y, float w, float h, const std::string& label, int& key, bool accent) {
    uint32_t hid = hash(id);
    bool over = hit(x, y, w, h);
    if (over) { hot_ = hid; overUi_ = true; }
    bool waiting = (bindingId_ == hid);
    if (over && mousePressed_ && bindingId_ == 0) {
        bindingId_ = hid;
        clickEvent_ = true;
    }
    bool changed = false;
    if (waiting && in_) {
        if (in_->pressed[27]) {
            bindingId_ = 0;
        } else if (in_->pressed[46]) {
            key = 0;
            bindingId_ = 0;
            changed = true;
            clickEvent_ = true;
        } else if (in_->wheel != 0) {
            key = in_->wheel > 0 ? 0x100 : 0x101;
            bindingId_ = 0;
            changed = true;
            clickEvent_ = true;
        } else {
            for (int vk = 1; vk < 256; ++vk) {
                if (vk == 27 || vk == 46) continue;
                if (vk == 1 && over) continue;
                if (in_->pressed[vk]) {
                    key = vk;
                    bindingId_ = 0;
                    changed = true;
                    clickEvent_ = true;
                    break;
                }
            }
        }
    }
    uint32_t bg = waiting ? 0xFF1F1610u : (over ? 0xFF181B22u : 0xFF101218u);
    uint32_t brd = waiting ? ident::AccentHi : (over ? ident::Accent : 0xFF232732u);
    oobeRect(x, y, w, h, bg);
    oobeFrame(x, y, w, h, 1.0f, brd);
    if (accent || waiting) oobeRect(x, y, 3.0f, h, ident::Accent);

    float lblPx = std::clamp(h * 0.42f, 11.5f, 15.0f);
    oobeText(x + 12.0f, y + (h - lblPx * 1.15f) * 0.5f, label, waiting ? col::White : ident::Text, lblPx, false);

    std::string kval = waiting ? "Press key..." : std::string(keyName(key));
    float badgePx = std::clamp(h * 0.39f, 11.0f, 14.0f);
    float bw = std::max(56.0f, oobeTextWidth(kval, badgePx, true) + 18.0f);
    float bh = h - 10.0f;
    float bx = x + w - bw - 8.0f;
    float by = y + 5.0f;
    oobeRect(bx, by, bw, bh, waiting ? ident::Accent : (accent ? 0xFF1E140Eu : 0xFF191D26u));
    oobeFrame(bx, by, bw, bh, 1.0f, waiting ? ident::AccentHi : (accent ? ident::Accent : 0xFF333948u));
    oobeTextCentered(bx + bw * 0.5f, by + (bh - badgePx * 1.15f) * 0.5f, kval,
                     waiting ? 0xFF0A0A0Cu : (accent ? ident::AccentHi : col::White), badgePx, true);
    return changed;
}

bool Ui::oobeSlider(const char* id, float x, float y, float w, float h, const std::string& label, int& value, int lo, int hi, int step, const char* suffix) {
    uint32_t hid = hash(id);
    bool over = hit(x, y, w, h);
    if (over) { hot_ = hid; overUi_ = true; }
    if (over && mousePressed_) active_ = hid;
    if (!mouseDown_ && active_ == hid) active_ = 0;
    bool changed = false;
    float trackX = x + 12.0f, trackW = w - 24.0f;
    if (active_ == hid && trackW > 1.0f) {
        float t = std::clamp((mx_ - trackX) / trackW, 0.0f, 1.0f);
        int nv = lo + (int)std::round(t * (float)(hi - lo) / (float)step) * step;
        nv = std::clamp(nv, lo, hi);
        if (nv != value) { value = nv; changed = true; }
    }
    oobeRect(x, y, w, h, over ? 0xFF151820u : 0xFF101218u);
    oobeFrame(x, y, w, h, 1.0f, over ? 0xFF353B4Bu : 0xFF232732u);
    float px = std::clamp(h * 0.34f, 11.0f, 13.5f);
    oobeText(x + 12.0f, y + 6.0f, label, ident::TextDim, px, false);
    oobeTextRight(x + w - 12.0f, y + 6.0f, std::to_string(value) + suffix, col::White, px, true);
    float ty = y + h - 10.0f;
    float t = (hi > lo) ? std::clamp((float)(value - lo) / (float)(hi - lo), 0.0f, 1.0f) : 0.0f;
    oobeRect(trackX, ty, trackW, 3.0f, 0xFF282D3Au);
    oobeRect(trackX, ty, trackW * t, 3.0f, ident::Accent);
    oobeRect(trackX + trackW * t - 4.0f, ty - 3.5f, 8.0f, 10.0f, col::White);
    return changed;
}

}  // namespace ag

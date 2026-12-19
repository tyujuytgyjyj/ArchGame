// Immediate-mode UI. Produces a textured triangle list (antialiased font atlas + a white strip)
// that the renderer draws in screen space with linear filtering.
#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "ui/Input.h"

namespace ag {

struct UiVertex {
    float x, y, u, v;
    uint32_t color;   // RGBA8
};

struct UiImageQuad {
    float x, y, w, h;
    float alpha = 1.0f;
    int texId = 0;  // 0=SINK logo, 1=OOBE 3D Controller, 2=OOBE 3D Kb+Mouse, 3=InterReg, 4=InterBold, 5=SolidWhite
    float u0 = 0.0f, v0 = 0.0f, u1 = 1.0f, v1 = 1.0f;
    uint32_t color = 0xFFFFFFFFu;
};

// One R8 atlas shared by every UI vertex (so text and shapes keep painter's order):
//   y    0..215  Anonymous Pro Bold, ASCII 32..127, 16 x 6 cells of 24 x 36 px (monospace pixel font)
//   y  216..343  Inter Regular  (proportional, base size 22 px)
//   y  344..599  Inter Bold     (proportional, base size 40 px)
//   y  600..607  white strip (solid fills sample its middle)
constexpr int kFontAtlasW = 512, kFontAtlasH = 608;
constexpr int kAtlasPixelRows = 216, kAtlasInterRegY = 216, kAtlasInterBoldY = 344, kAtlasWhiteY = 600;
void buildFontAtlas(std::vector<uint8_t>& out);

namespace col {
constexpr uint32_t White = 0xFFFFFFFF, Black = 0xFF000000, Gray = 0xFFA0A0A0, Dark = 0xFF303030;
constexpr uint32_t Yellow = 0xFF55FFFF, Red = 0xFF5555FF, Green = 0xFF55FF55, Blue = 0xFFFFAA55, Orange = 0xFF3399FF;
inline uint32_t rgba(int r, int g, int b, int a = 255) { return (uint32_t)r | ((uint32_t)g << 8) | ((uint32_t)b << 16) | ((uint32_t)a << 24); }
inline uint32_t alpha(uint32_t c, float a) { return (c & 0x00FFFFFF) | ((uint32_t)(((c >> 24) & 255) * a) << 24); }
}  // namespace col

// The ArchGame identity: dark concrete greys, one disciplined safety orange.
namespace ident {
constexpr uint32_t Bg0 = 0xFF191614, Bg1 = 0xFF241F1C, Bg2 = 0xFF302A25, Line = 0xFF423A34;
constexpr uint32_t Accent = 0xFF045DE8, AccentHi = 0xFF068CF4;
constexpr uint32_t Text = 0xFFF5F3F1, TextDim = 0xFFB0A8A0, TextMute = 0xFF7D756E;
constexpr uint32_t Good = 0xFF6FB36A, Warn = 0xFF2FB4E8, Bad = 0xFF4646D8;
// Windows 11 style layering on top of the brand greys: translucent white fills and hairline strokes.
constexpr uint32_t FillRest = 0x0DFFFFFF, FillHover = 0x17FFFFFF, FillPress = 0x08FFFFFF;   // 5 % / 9 % / 3 % white
constexpr uint32_t StrokeSoft = 0x1AFFFFFF, StrokeStrong = 0x33FFFFFF;                     // 10 % / 20 % white
constexpr uint32_t Scrim = 0xA0000000;
}  // namespace ident

class Ui {
public:
    void begin(int screenW, int screenH, const Input& in, float dt);
    void end();   // draws the tooltip of the hovered widget, then settles keyboard / controller focus
    const std::vector<UiVertex>& vertices() const { return verts_; }
    const std::vector<UiImageQuad>& logos() const { return logos_; }
    void logo(float x, float y, float w, float h, float alpha = 1.0f) { logos_.push_back({x, y, w, h, alpha, 0, 0, 0, 1, 1, col::White}); }
    // AAA OOBE vector-smooth Inter typography & studio visual primitives (painter's order in logos_ pass)
    void oobeImage(int texId, float x, float y, float w, float h, float alpha = 1.0f, uint32_t color = col::White) {
        logos_.push_back({x, y, w, h, alpha, texId, 0.0f, 0.0f, 1.0f, 1.0f, color});
    }
    void oobeRect(float x, float y, float w, float h, uint32_t color);
    void oobeFrame(float x, float y, float w, float h, float t, uint32_t color);
    float oobeTextWidth(const std::string& s, float pxHeight, bool bold = false) const;
    void oobeText(float x, float y, const std::string& s, uint32_t color, float pxHeight, bool bold = false);
    void oobeTextCentered(float cx, float y, const std::string& s, uint32_t color, float pxHeight, bool bold = false);
    void oobeTextRight(float rx, float y, const std::string& s, uint32_t color, float pxHeight, bool bold = false);
    bool oobeButton(const char* id, float x, float y, float w, float h, const std::string& label, bool primary, float pxHeight = 14.0f);
    bool oobeKeyRow(const char* id, float x, float y, float w, float h, const std::string& label, int& key, bool accent = false);
    bool oobeSlider(const char* id, float x, float y, float w, float h, const std::string& label, int& value, int lo, int hi, int step, const char* suffix = "");

    int scale() const { return scale_; }
    int width() const { return w_; }
    int height() const { return h_; }
    bool mouseOverUi() const { return overUi_; }
    // events for sound feedback
    float mouseX() const { return mx_; }
    float mouseY() const { return my_; }
    bool clickInRect(float x, float y, float w, float h) const {
        return mousePressed_ && mx_ >= x && mx_ <= x + w && my_ >= y && my_ <= y + h;
    }
    bool clickedThisFrame() const { return clickEvent_; }
    bool primaryClickedThisFrame() const { return primaryClick_; }   // a call-to-action button was activated
    bool hoverChangedThisFrame() const { return hoverEvent_ || focusMoved_; }
    // keyboard / controller navigation: true while the last input came from the keyboard or a pad
    bool keyboardFocusActive() const { return kbd_; }
    uint32_t focusedId() const { return focusId_; }
    // Layout unit: 1 design px at 360p; every rounded-rect radius, padding and stroke scales with it.
    float unit() const { return (float)scale_ * 0.5f; }
    // text drawn straight over the 3D scene (the HUD) gets a soft drop shadow so it stays readable on any background
    void setAutoShadow(bool on) { autoShadow_ = on; }
    bool autoShadow() const { return autoShadow_; }

    // primitives (pixel coordinates, top-left origin)
    void rect(float x, float y, float w, float h, uint32_t color);
    void frame(float x, float y, float w, float h, float t, uint32_t color);
    // Anti-aliased rounded shapes (radius in pixels, clamped to half the short side).
    void roundRect(float x, float y, float w, float h, float r, uint32_t color);
    void roundFrame(float x, float y, float w, float h, float r, float t, uint32_t color);
    void gradientRect(float x, float y, float w, float h, uint32_t top, uint32_t bottom);
    void disc(float cx, float cy, float r, uint32_t color);
    // Soft drop shadow under a rounded rectangle (a stack of faint layers, so it needs no blur pass).
    void softShadow(float x, float y, float w, float h, float r, float blur, float alpha = 0.35f);
    // Text. The legacy `scale` argument maps to a point size (scale 2 -> 18 px); text is proportional
    // (Inter) and a scale above the screen's base scale is set in Bold (headings).
    void text(float x, float y, const std::string& s, uint32_t color, int scale = 0, bool shadow = true);
    float textWidth(const std::string& s, int scale = 0) const;
    void textCentered(float cx, float y, const std::string& s, uint32_t color, int scale = 0);
    // Text by pixel size, y = top of the line box.
    float typeWidth(const std::string& s, float px, bool bold = false) const;
    void type(float x, float y, const std::string& s, uint32_t color, float px, bool bold = false, bool shadow = false);
    void typeCentered(float cx, float y, const std::string& s, uint32_t color, float px, bool bold = false);
    void typeRight(float rx, float y, const std::string& s, uint32_t color, float px, bool bold = false);
    // px for a legacy scale value
    float pxForScale(int scale) const;
    void panel(float x, float y, float w, float h);   // dark translucent panel with a border
    void bevel(float x, float y, float w, float h, bool hot, bool pressed, bool disabled = false);
    // Identity panel: dark concrete fill with a 1 px steel border (alpha 0..1 scales the fill).
    void identPanel(float x, float y, float w, float h, float fillAlpha = 0.86f);
    // Fluent-style surface: soft shadow, translucent dark fill, hairline stroke, optional top highlight.
    void card(float x, float y, float w, float h, float r, float fillAlpha = 0.86f, bool shadow = true);

    // widgets (id must be unique per frame)
    bool button(const char* id, float x, float y, float w, float h, const std::string& label, const char* tip = nullptr,
                bool disabled = false);
    // Main-menu button: flat, left-aligned label, orange marker bar and hairline on hover;
    // primary = the orange call to action.
    bool menuButton(const char* id, float x, float y, float w, float h, const std::string& label, bool primary,
                    const char* tip = nullptr);
    bool sliderInt(const char* id, float x, float y, float w, float h, const std::string& label, int& value, int lo, int hi,
                   int step, const char* tip = nullptr, const char* suffix = "");
    bool toggle(const char* id, float x, float y, float w, float h, const std::string& label, int& value, const char* tip = nullptr);
    bool cycle(const char* id, float x, float y, float w, float h, const std::string& label, int& value,
               const std::vector<std::string>& options, const char* tip = nullptr);
    bool tab(const char* id, float x, float y, float w, float h, const std::string& label, bool selected);
    // Large main-menu tile: rounded card with a title, a one-line description and an icon glyph.
    bool tile(const char* id, float x, float y, float w, float h, const std::string& title, const std::string& sub, int icon,
              bool primary, const char* tip = nullptr);
    // Small secondary pill button (Options, Credits, Exit ...).
    // a whole selectable card: draws the hover / selected chrome and returns true on click (or Enter on focus); the caller draws its content on top
    bool cardButton(const char* id, float x, float y, float w, float h, bool selected, float r, const char* tip = nullptr);
    bool pill(const char* id, float x, float y, float w, float h, const std::string& label, bool accent = false, const char* tip = nullptr);
    // Simple vector icons (drawn from rounded rects and discs): 0 play, 1 sandbox, 2 map, 3 tutorial, 4 gear, 5 power,
    // 6 info, 7 lab, 8 tools, 9 resume, 10 home, 11 chevron right
    void icon(int which, float cx, float cy, float size, uint32_t color);
    // Click, then press any key / mouse button to bind. Esc cancels, Delete clears.
    bool keyBind(const char* id, float x, float y, float w, float h, const std::string& label, int& key, const char* tip = nullptr);
    bool waitingForKey() const { return bindingId_ != 0; }
    void setTooltip(const char* tip);
    // The animation clock of a widget (0..1, eased toward `target`): hover, press and switch travel.
    float animate(uint32_t id, float target, float speed = 14.0f);

private:
    struct Focusable { uint32_t id; float x, y, w, h; };
    // registers a widget for keyboard / controller navigation; returns true when it is the focused one
    bool registerFocus(uint32_t id, float x, float y, float w, float h);
    // true on the frame the focused widget is activated with Enter / Space / the pad's A button
    bool activated(uint32_t id) const { return kbd_ && focusId_ == id && activate_; }
    void focusRing(float x, float y, float w, float h, float r);
    int navTakeX(uint32_t id);   // left / right pressed while this widget has focus (consumed)
    bool hit(float x, float y, float w, float h) const;
    uint32_t hash(const char* id) const;
    void quad(float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1, uint32_t c);
    std::vector<UiVertex> verts_;
    std::vector<UiImageQuad> logos_;
    int w_ = 1280, h_ = 720, scale_ = 2;
    float mx_ = 0, my_ = 0;
    bool mouseDown_ = false, mousePressed_ = false, mouseReleased_ = false;
    const Input* in_ = nullptr;
    uint32_t hot_ = 0, lastHot_ = 0, active_ = 0, bindingId_ = 0;
    float hoverTime_ = 0;
    std::string tip_;
    bool overUi_ = false, clickEvent_ = false, hoverEvent_ = false, primaryClick_ = false;
    // animation + navigation state
    float dt_ = 0.016f;
    bool autoShadow_ = false;
    std::unordered_map<uint32_t, float> anim_;
    std::vector<Focusable> foc_;
    uint32_t focusId_ = 0;
    bool kbd_ = false, activate_ = false, focusMoved_ = false;
    int navX_ = 0, navY_ = 0;   // one-frame pulses: -1 / +1
    bool navTab_ = false, navTabBack_ = false, navXTaken_ = false;
    float stickRepeat_ = 0.0f;
    float lastMx_ = -1, lastMy_ = -1;
};

// RAII: text drawn inside the scope gets the HUD drop shadow
struct UiShadowScope {
    Ui& u;
    bool prev;
    explicit UiShadowScope(Ui& ui) : u(ui), prev(ui.autoShadow()) { u.setAutoShadow(true); }
    ~UiShadowScope() { u.setAutoShadow(prev); }
};

}  // namespace ag

#pragma once

// LabFire immediate-mode UI kit (t-fire-ui-kit).
//
// Adapted from LabAvatar's examples/ui_kit.h/.cpp (MIT License,
// Copyright (c) 2026 Nick Porcino), which adapted its orthographic top-left
// stage, rect/circle/line primitives and Slug glFont/glText rendering from
// LabGL's font demo and Sankey UI kit. LabFire keeps the same lean pattern
// (no Dear ImGui / manipula / LabLayout dependency) and adds the primitives
// the HUD and tunables panel need: rounded rects, tracked/ellipsized text,
// clipping, chips/buttons/checkboxes, slider rows, section headers, scroll
// helpers, claim priority and pointer/keyboard plumbing.
//
// Coordinate system: logical canvas 1600x900, origin top-left, Y down.
// logicalScale = fbH / 900; logicalW = fbW / logicalScale; logicalH = 900.
// Rendering is immediate GL through LabGL's dispatch table (glBegins/GL_FONT);
// callers must call beginFrame(fbW, fbH) before primitives and endFrame()
// after the UI pass (both are no-ops for scene state restoration beyond the
// documented blend/depth/scissor defaults).

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace labfire::ui {

struct Color {
    float r = 1.0f;
    float g = 1.0f;
    float b = 1.0f;
    float a = 1.0f;
};

struct Rect {
    float x = 0.0f;
    float y = 0.0f;
    float w = 0.0f;
    float h = 0.0f;
    float right() const { return x + w; }
    float bottom() const { return y + h; }
};

// Visual tokens from docs/ui-design.md §2.2 (reference hud.gd/tunables_panel.gd).
inline constexpr Color kEmber{1.0f, 0.478431f, 0.101961f, 1.0f};           // #ff7a1a
inline constexpr Color kAsh{0.788235f, 0.760784f, 0.721569f, 1.0f};        // #c9c2b8
inline constexpr Color kDim{0.788235f, 0.760784f, 0.721569f, 0.62f};
inline constexpr Color kEmberSoft{1.0f, 0.43f, 0.08f, 0.26f};
inline constexpr Color kPanelBg{0.03f, 0.035f, 0.045f, 0.90f};
inline constexpr Color kPanelBorder{1.0f, 0.48f, 0.10f, 0.35f};
inline constexpr Color kPartsCardBg{0.02f, 0.02f, 0.03f, 0.62f};
inline constexpr Color kBarTrack{1.0f, 1.0f, 1.0f, 0.09f};
inline constexpr Color kChipBg{0.0f, 0.0f, 0.0f, 0.35f};
inline constexpr Color kChipActiveBg{1.0f, 0.35f, 0.04f, 0.35f};
inline constexpr Color kChipActiveBorder{1.0f, 0.478431f, 0.101961f, 1.0f};
inline constexpr Color kChipInactiveBorder{0.788235f, 0.760784f, 0.721569f, 0.35f};
inline constexpr Color kBootBg{0.019608f, 0.023529f, 0.031373f, 1.0f};     // #050608
inline constexpr Color kSliderTrack{0.14f, 0.17f, 0.24f, 1.0f};
inline constexpr Color kSliderFill{1.0f, 0.478431f, 0.101961f, 1.0f};
inline constexpr Color kSliderActive{1.0f, 0.784314f, 0.235294f, 1.0f};    // #ffc83c
inline constexpr Color kRowHover{1.0f, 1.0f, 1.0f, 0.06f};
inline constexpr Color kScrollTrack{1.0f, 1.0f, 1.0f, 0.07f};

// BurnablePart heat-state colors 0..5 (#8fdc74,#d8e070,#f2c330,#ff7a1a,#e8281a,#ff5a1a).
Color partStateColor(int state);

// ---- layout helpers -------------------------------------------------------

bool contains(const Rect& rect, float x, float y);
Rect inset(const Rect& rect, float dx, float dy);
Rect intersect(const Rect& a, const Rect& b);

// Logical metrics (docs/ui-design.md §2.1).
float logicalScale(int fbH);
float logicalWidth(int fbW, int fbH);
float logicalHeight();

// Window points -> framebuffer pixels (DPI scale) -> logical UI coordinates.
void windowPointerToFramebuffer(int winW, int winH, int fbW, int fbH,
                                float winX, float winY, float& fbX, float& fbY);
void framebufferToLogical(int fbW, int fbH, float fbX, float fbY,
                          float& logicalX, float& logicalY);
void windowPointerToLogical(int winW, int winH, int fbW, int fbH,
                            float winX, float winY, float& logicalX, float& logicalY);

struct PixelRect { int x = 0; int y = 0; int w = 0; int h = 0; };
// Converts a top-left logical rect to a GL bottom-left framebuffer scissor rect
// (clamped to [0,fbW]x[0,fbH]); degenerate/outside rects yield w=0/h=0.
PixelRect logicalRectToScissor(const Rect& logical, int fbW, int fbH);

// ---- font lifecycle / text ------------------------------------------------

// Resolves the font path before calling this; font lifecycle warms the
// standard UI point sizes once. If the path is missing/not a regular file,
// logs one warning, disables text rendering, and returns false (shapes and
// sliders still render; textWidth falls back to a deterministic approximation).
bool initFonts(const std::string& fontPath);
void shutdownFonts();
bool fontsReady();
const std::string& fontPath();
void warmFonts(const float* pointSizes, size_t count);

float textWidth(float pt, const char* text);
float textWidth(float pt, const std::string& text);
// Shortens UTF-8 text with an ellipsis so its measured width fits maxWidth.
std::string ellipsize(float pt, const std::string& text, float maxWidth);

void drawText(float x, float baselineY, float pt, Color color, const char* text);
void drawText(float x, float baselineY, float pt, Color color, const std::string& text);
void drawTextRight(float rightX, float baselineY, float pt, Color color, const char* text);
void drawTextCentered(float centerX, float baselineY, float pt, Color color, const char* text);
// ASCII display tracking (per-glyph extra spacing); falls back to drawText
// for non-ASCII text.
void drawTextTracked(float x, float baselineY, float pt, Color color,
                     const char* text, float tracking);

// ---- frame / clipping -----------------------------------------------------

void beginFrame(int fbW, int fbH);
void endFrame();
int frameFramebufferWidth();
int frameFramebufferHeight();
float frameLogicalWidth();
float frameLogicalHeight();
bool frameActive();

// All subsequent draws are clipped to the logical rect; coordinates are
// converted to framebuffer pixels and GL's bottom-left scissor convention.
void setClip(const Rect& logical);
void clearClip();
bool clipActive();
Rect currentClip();

// ---- primitives -----------------------------------------------------------

void fillRect(const Rect& rect, Color color);
void strokeRect(const Rect& rect, float thickness, Color color);
void fillRoundedRect(const Rect& rect, float radius, Color color);
void fillCircle(float cx, float cy, float radius, Color color, int segments = 24);
void strokeCircle(float cx, float cy, float radius, Color color, float thickness = 1.5f,
                  int segments = 24);
void fillTriangle(float x0, float y0, float x1, float y1, float x2, float y2, Color color);
void drawLine(float x0, float y0, float x1, float y1, Color color, float width = 1.0f);

// ---- widgets / widgets layout --------------------------------------------

// Reference TunablesPanel._format: span<=0.5 -> "%.3f", <=20 -> "%.2f", else "%.1f".
void formatTunableValue(float value, float lo, float hi, char* buf, size_t bufSize);
std::string formatTunableValue(float value, float lo, float hi);

float sliderRatio(float value, float lo, float hi);
float sliderValueFromX(const Rect& track, float logicalX, float lo, float hi);
Rect sliderTrackForRow(const Rect& row); // x+8, y+22, w-16, height 5

// Draws one expanded slider row (hover/active background, label/value text,
// track, ember fill, knob). `active` = being dragged or capture-selected.
void drawSliderRow(const Rect& row, const Rect& track, const char* label,
                   float value, float lo, float hi, bool active, bool hovered,
                   bool enabled = true);

float chipWidth(float pt, const char* label, float paddingX = 12.0f);
void drawChip(const Rect& rect, const char* label, float pt, bool active,
              bool hovered, bool enabled = true);
// Button / clickable text: dark chip with hover ember border/text.
void drawButton(const Rect& rect, const char* label, float pt, bool hovered,
                bool pressed = false, bool enabled = true);
// Checkbox row; `box` is the 14x14 box rect inside `row` (hit test box or row).
void drawCheckbox(const Rect& row, const Rect& box, const char* label, bool checked,
                  bool hovered, bool enabled = true);
// Collapsible section header row (24 px high): [+] / [-] indicator + title.
void drawSectionHeader(const Rect& row, const char* title, bool folded, bool hovered);
// 2 px scrollbar indicator inside `viewport` when contentHeight > viewport.h.
void drawScrollbar(const Rect& viewport, float scrollY, float contentHeight);

struct ScrollState {
    float scrollY = 0.0f;
    float contentHeight = 0.0f;
    float viewportHeight = 0.0f;
    float maxScroll() const;
    void clamp();
    bool scrollBy(float deltaY);
    bool scrollTo(float y);
};

// ---- claim priority -------------------------------------------------------

// Selection policy (docs/ui-design.md §5.3): if the pointer is inside the
// panel, panel widgets/background claim the press; otherwise a HUD chip
// claims; otherwise the scene claims. `resolveUiClaim` applies that order.
enum class UiClaimKind {
    Scene,
    Chip,
    PanelHeader,
    PanelSlider,
    PanelControl,
    PanelBackground,
};

struct UiClaim {
    UiClaimKind kind = UiClaimKind::Scene;
    int section = -1;
    int row = -1;
    bool consumed() const { return kind != UiClaimKind::Scene; }
    bool isPanel() const {
        return kind == UiClaimKind::PanelHeader || kind == UiClaimKind::PanelSlider ||
               kind == UiClaimKind::PanelControl || kind == UiClaimKind::PanelBackground;
    }
};

struct UiClaimRect {
    Rect rect;
    UiClaimKind kind = UiClaimKind::Scene;
    int section = -1;
    int row = -1;
};

UiClaim resolveUiClaim(const Rect& panelRect, const UiClaimRect* items, size_t itemCount,
                       float logicalX, float logicalY);

// ---- test seam (docs/verification-plan.md §2.6) ---------------------------

// Parses LABFIRE_UI_TEST=unfold=<idx>[,unfold=<idx>...][,scroll=<px>][,active=<sec>:<row>].
// Unknown/malformed tokens are ignored with a warning (when logWarnings).
struct UiTestView {
    bool valid = false;
    std::vector<int> unfoldSections;
    bool hasScroll = false;
    float scroll = 0.0f;
    bool hasActive = false;
    int activeSection = -1;
    int activeRow = -1;
};

UiTestView parseUiTestEnv(const char* value, bool logWarnings = true);
// Reads LABFIRE_UI_TEST only when enabled (--still/--probe); otherwise returns
// an empty view without touching the interactive state.
UiTestView loadUiTestEnv(bool enabled);

// ---- pointer / keyboard plumbing -----------------------------------------

// Buttons use RGFW's order: 0 = left, 1 = middle, 2 = right.
struct PointerState {
    float fbX = 0.0f;
    float fbY = 0.0f;
    float logicalX = 0.0f;
    float logicalY = 0.0f;
    bool down[3] = {false, false, false};
    bool pressed[3] = {false, false, false};
    bool released[3] = {false, false, false};
    float wheelX = 0.0f;
    float wheelY = 0.0f;
    bool insideWindow = false;

    void onMove(int winW, int winH, int fbW, int fbH, float winX, float winY);
    void onButton(int button, bool isDown);
    void onScroll(float dx, float dy);
    void onEnter();
    void onLeave();
    void endFrame();    // clears one-shot pressed/released/wheel, keeps down/position
    void focusLost();   // clears all held buttons + edges/wheel, insideWindow=false
};

// Edge/repeat state for RGFW key codes (0..255): pressed/released are
// one-shot per frame, repeat events set repeated but never re-trigger pressed.
struct KeyState {
    static constexpr int kKeyCount = 256;
    bool held[kKeyCount] = {};
    bool pressed[kKeyCount] = {};
    bool released[kKeyCount] = {};
    bool repeated[kKeyCount] = {};

    void onKey(unsigned key, bool isDown, bool repeat);
    bool isHeld(unsigned key) const;
    bool wasPressed(unsigned key) const;
    bool wasReleased(unsigned key) const;
    bool wasRepeat(unsigned key) const;
    void endFrame();   // clears pressed/released/repeated, keeps held
    void focusLost();  // clears held and all edges (focus loss must not stick)
};

// ---- probe unit self-test -------------------------------------------------

struct UiSelfTestCase {
    std::string id;
    bool pass = false;
    std::string detail;
};

struct UiSelfTestReport {
    bool ran = true;
    std::vector<UiSelfTestCase> cases;
};

// Pure coordinate/hit/slider/scroll/test-seam/input unit tests (no GL).
UiSelfTestReport uiSelfTest();

} // namespace labfire::ui

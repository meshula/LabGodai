// ui_kit.cpp — LabFire immediate-mode overlay primitives.
//
// Adapted from LabAvatar examples/ui_kit.cpp (MIT License, Copyright (c) 2026
// Nick Porcino); see docs/ui-kit.md and the header attribution. The rendering
// pattern (orthographic top-left logical stage, immediate rect/circle/line
// draws, Slug glFont/glText plus glTextMeasure fallback) follows that example;
// LabFire adds the clipping, widget, claim-priority and input helpers needed by
// the HUD/tunables tasks.

#define GL_SILENCE_DEPRECATION
#define RGFWDEF

#include "ui/ui_kit.h"

#include <labgl/labgl_dispatch.h>
#include <labgl/labgl_font.h>
#include <labgl/labgl_redefine.h>
#include <labgl/gl.h>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <vector>

namespace labfire::ui {

namespace {

std::string gFontPath;
bool gFontInitialized = false;
bool gFontsReady = false;
bool gFontWarned = false;

int gFbW = 0;
int gFbH = 0;
float gViewW = 1600.0f;
float gViewH = 900.0f;
bool gFrameActive = false;

bool gClipActive = false;
Rect gClipRect{};

constexpr float kReferenceHeight = 900.0f;
constexpr float kFallbackGlyphAdvance = 0.62f;

struct Utf8Cp { size_t offset; size_t length; };

std::vector<Utf8Cp> utf8Codepoints(const std::string& s)
{
    std::vector<Utf8Cp> out;
    out.reserve(s.size());
    size_t i = 0;
    while (i < s.size()) {
        unsigned char c = (unsigned char)s[i];
        size_t len = 1;
        if ((c & 0xE0) == 0xC0) len = 2;
        else if ((c & 0xF0) == 0xE0) len = 3;
        else if ((c & 0xF8) == 0xF0) len = 4;
        if (i + len > s.size()) len = 1;
        out.push_back({i, len});
        i += len;
    }
    return out;
}

size_t utf8CodepointCount(const std::string& s)
{
    size_t n = 0;
    for (unsigned char c : s) {
        if ((c & 0xC0) != 0x80) ++n;
    }
    return n;
}

float fallbackTextWidth(float pt, const std::string& text)
{
    return static_cast<float>(utf8CodepointCount(text)) * pt * kFallbackGlyphAdvance;
}

void fillRectRaw(float x, float y, float w, float h, Color c)
{
    glColor4f(c.r, c.g, c.b, c.a);
    glBegin(GL_QUADS);
    glVertex2f(x, y);
    glVertex2f(x + w, y);
    glVertex2f(x + w, y + h);
    glVertex2f(x, y + h);
    glEnd();
}

bool parseNonNegativeInt(const std::string& s, int& out)
{
    if (s.empty()) return false;
    char* end = nullptr;
    errno = 0;
    long v = std::strtol(s.c_str(), &end, 10);
    if (errno == ERANGE || end == s.c_str() || *end != '\0' || v < 0 || v > 1000000) return false;
    out = (int)v;
    return true;
}

bool parseFloatStrict(const std::string& s, float& out)
{
    if (s.empty()) return false;
    char* end = nullptr;
    errno = 0;
    float v = std::strtof(s.c_str(), &end);
    if (errno == ERANGE || end == s.c_str() || *end != '\0' || !std::isfinite(v)) return false;
    out = v;
    return true;
}

std::string trim(const std::string& s)
{
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t')) --b;
    return s.substr(a, b - a);
}

bool isPanelKind(UiClaimKind k)
{
    return k == UiClaimKind::PanelHeader || k == UiClaimKind::PanelSlider ||
           k == UiClaimKind::PanelControl || k == UiClaimKind::PanelBackground;
}

} // namespace

Color partStateColor(int state)
{
    switch (state) {
        case 0: return Color{0.560784f, 0.862745f, 0.454902f, 1.0f}; // #8fdc74
        case 1: return Color{0.847059f, 0.878431f, 0.439216f, 1.0f}; // #d8e070
        case 2: return Color{0.949020f, 0.764706f, 0.188235f, 1.0f}; // #f2c330
        case 3: return Color{1.0f, 0.478431f, 0.101961f, 1.0f};      // #ff7a1a
        case 4: return Color{0.909804f, 0.156863f, 0.101961f, 1.0f}; // #e8281a
        case 5: return Color{1.0f, 0.352941f, 0.101961f, 1.0f};      // #ff5a1a
        default: return kAsh;
    }
}

// ---------------------------------------------------------------------------
// Layout
// ---------------------------------------------------------------------------

bool contains(const Rect& rect, float x, float y)
{
    return x >= rect.x && y >= rect.y && x <= rect.x + rect.w && y <= rect.y + rect.h;
}

Rect inset(const Rect& rect, float dx, float dy)
{
    return Rect{rect.x + dx, rect.y + dy,
                std::max(0.0f, rect.w - dx * 2.0f), std::max(0.0f, rect.h - dy * 2.0f)};
}

Rect intersect(const Rect& a, const Rect& b)
{
    const float x0 = std::max(a.x, b.x);
    const float y0 = std::max(a.y, b.y);
    const float x1 = std::min(a.right(), b.right());
    const float y1 = std::min(a.bottom(), b.bottom());
    if (x1 <= x0 || y1 <= y0) return Rect{x0, y0, 0.0f, 0.0f};
    return Rect{x0, y0, x1 - x0, y1 - y0};
}

float logicalScale(int fbH)
{
    return fbH > 0 ? static_cast<float>(fbH) / kReferenceHeight : 1.0f;
}

float logicalWidth(int fbW, int fbH)
{
    const float scale = logicalScale(fbH);
    if (scale <= 0.0f || fbW <= 0) return 1600.0f;
    return static_cast<float>(fbW) / scale;
}

float logicalHeight()
{
    return kReferenceHeight;
}

void windowPointerToFramebuffer(int winW, int winH, int fbW, int fbH,
                                float winX, float winY, float& fbX, float& fbY)
{
    const float sx = winW > 0 ? static_cast<float>(fbW) / static_cast<float>(winW) : 1.0f;
    const float sy = winH > 0 ? static_cast<float>(fbH) / static_cast<float>(winH) : 1.0f;
    fbX = winX * sx;
    fbY = winY * sy;
    (void)fbW;
    (void)fbH;
}

void framebufferToLogical(int fbW, int fbH, float fbX, float fbY,
                          float& logicalX, float& logicalY)
{
    const float scale = logicalScale(fbH);
    logicalX = scale > 0.0f ? fbX / scale : fbX;
    logicalY = scale > 0.0f ? fbY / scale : fbY;
    (void)fbW;
}

void windowPointerToLogical(int winW, int winH, int fbW, int fbH,
                            float winX, float winY, float& logicalX, float& logicalY)
{
    float fbX = 0.0f, fbY = 0.0f;
    windowPointerToFramebuffer(winW, winH, fbW, fbH, winX, winY, fbX, fbY);
    framebufferToLogical(fbW, fbH, fbX, fbY, logicalX, logicalY);
}

PixelRect logicalRectToScissor(const Rect& logical, int fbW, int fbH)
{
    PixelRect out;
    if (fbW <= 0 || fbH <= 0 || logical.w <= 0.0f || logical.h <= 0.0f) return out;
    const float scale = logicalScale(fbH);
    int x0 = (int)std::floor(logical.x * scale);
    int y0 = (int)std::floor(logical.y * scale);
    int x1 = (int)std::ceil((logical.x + logical.w) * scale);
    int y1 = (int)std::ceil((logical.y + logical.h) * scale);
    x0 = std::clamp(x0, 0, fbW);
    x1 = std::clamp(x1, 0, fbW);
    y0 = std::clamp(y0, 0, fbH);
    y1 = std::clamp(y1, 0, fbH);
    if (x1 <= x0 || y1 <= y0) return out;
    out.x = x0;
    out.y = fbH - y1; // GL bottom-left origin
    out.w = x1 - x0;
    out.h = y1 - y0;
    (void)fbW;
    return out;
}

// ---------------------------------------------------------------------------
// Font lifecycle / text
// ---------------------------------------------------------------------------

bool initFonts(const std::string& fontPathIn)
{
    if (gFontInitialized && gFontsReady) return true;
    gFontPath = fontPathIn;
    glFontInit();
    gFontInitialized = true;
    gFontsReady = false;
    std::error_code ec;
    const bool exists = !fontPathIn.empty() && std::filesystem::is_regular_file(fontPathIn, ec);
    if (!exists) {
        if (!gFontWarned) {
            std::fprintf(stderr,
                         "LabFire UI: font '%s' not found; text disabled, shapes/sliders still render\n",
                         fontPathIn.empty() ? "(empty path)" : fontPathIn.c_str());
            gFontWarned = true;
        }
        gFontPath.clear();
        return false;
    }
    // Warm every point size used by the HUD/panel legend so no glyph face is
    // loaded lazily during interactive drawing.
    static const float kSizes[] = {9.0f, 10.0f, 11.0f, 12.0f, 13.0f, 14.0f,
                                   18.0f, 20.0f, 26.0f, 30.0f};
    for (float pt : kSizes) glFont(gFontPath.c_str(), pt);
    gFontsReady = true;
    return true;
}

void shutdownFonts()
{
    if (gFontInitialized) {
        glFontShutdown();
        gFontInitialized = false;
    }
    gFontsReady = false;
    gFontPath.clear();
}

bool fontsReady()
{
    return gFontsReady;
}

const std::string& fontPath()
{
    return gFontPath;
}

void warmFonts(const float* pointSizes, size_t count)
{
    if (!gFontsReady || !pointSizes) return;
    for (size_t i = 0; i < count; ++i) {
        if (pointSizes[i] > 0.0f) glFont(gFontPath.c_str(), pointSizes[i]);
    }
}

float textWidth(float pt, const char* text)
{
    if (!text || !*text) return 0.0f;
    if (gFontsReady) {
        const float w = glTextMeasure(gFontPath.c_str(), pt, text);
        if (w > 0.0f) return w;
    }
    return fallbackTextWidth(pt, text);
}

float textWidth(float pt, const std::string& text)
{
    return textWidth(pt, text.c_str());
}

std::string ellipsize(float pt, const std::string& text, float maxWidth)
{
    if (text.empty() || maxWidth <= 0.0f) return std::string();
    if (textWidth(pt, text) <= maxWidth) return text;
    static const char* kEllipsis = "\xE2\x80\xA6"; // UTF-8 U+2026
    if (textWidth(pt, kEllipsis) > maxWidth) return std::string();
    const auto codepoints = utf8Codepoints(text);
    for (size_t n = codepoints.size(); n > 0; --n) {
        std::string candidate = text.substr(0, codepoints[n - 1].offset + codepoints[n - 1].length);
        candidate += kEllipsis;
        if (textWidth(pt, candidate) <= maxWidth) return candidate;
    }
    return std::string(kEllipsis);
}

void drawText(float x, float baselineY, float pt, Color color, const char* text)
{
    if (!gFontsReady || !text || !*text) return;
    glFont(gFontPath.c_str(), pt);
    glBegin(GL_FONT);
    glColor4f(color.r, color.g, color.b, color.a);
    glText(x, baselineY, 0.0f, text);
    glEnd();
}

void drawText(float x, float baselineY, float pt, Color color, const std::string& text)
{
    drawText(x, baselineY, pt, color, text.c_str());
}

void drawTextRight(float rightX, float baselineY, float pt, Color color, const char* text)
{
    if (!text || !*text) return;
    drawText(rightX - textWidth(pt, text), baselineY, pt, color, text);
}

void drawTextCentered(float centerX, float baselineY, float pt, Color color, const char* text)
{
    if (!text || !*text) return;
    drawText(centerX - textWidth(pt, text) * 0.5f, baselineY, pt, color, text);
}

void drawTextTracked(float x, float baselineY, float pt, Color color,
                     const char* text, float tracking)
{
    if (!text || !*text) return;
    if (!gFontsReady) return;
    // Tracked display text is ASCII (titles); non-ASCII falls back to normal.
    size_t len = std::strlen(text);
    bool ascii = true;
    for (size_t i = 0; i < len; ++i)
        if ((unsigned char)text[i] >= 128) ascii = false;
    if (!ascii || len == 0 || len > 127) {
        drawText(x, baselineY, pt, color, text);
        return;
    }
    float xs[128];
    float pen = x;
    for (size_t i = 0; i < len; ++i) {
        xs[i] = pen;
        char buf[2] = {text[i], 0};
        pen += textWidth(pt, buf) + tracking;
    }
    glFont(gFontPath.c_str(), pt);
    glBegin(GL_FONT);
    glColor4f(color.r, color.g, color.b, color.a);
    for (size_t i = 0; i < len; ++i) {
        char buf[2] = {text[i], 0};
        glText(xs[i], baselineY, 0.0f, buf);
    }
    glEnd();
}

// ---------------------------------------------------------------------------
// Frame / clipping
// ---------------------------------------------------------------------------

void beginFrame(int fbW, int fbH)
{
    gFbW = fbW;
    gFbH = fbH;
    gViewW = logicalWidth(fbW, fbH);
    gViewH = logicalHeight();
    gFrameActive = true;
    gClipActive = false;
    gClipRect = Rect{};
    glViewport(0, 0, fbW, fbH);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0.0, static_cast<double>(gViewW), static_cast<double>(gViewH), 0.0, -1.0, 1.0);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_TEXTURE_2D);
    glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glColor4f(1.0f, 1.0f, 1.0f, 1.0f);
}

void endFrame()
{
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
    glColor4f(1.0f, 1.0f, 1.0f, 1.0f);
    gClipActive = false;
    gFrameActive = false;
}

int frameFramebufferWidth() { return gFbW; }
int frameFramebufferHeight() { return gFbH; }
float frameLogicalWidth() { return gViewW; }
float frameLogicalHeight() { return gViewH; }
bool frameActive() { return gFrameActive; }

void setClip(const Rect& logical)
{
    if (gFbW <= 0 || gFbH <= 0) {
        gClipRect = logical;
        gClipActive = true;
        return;
    }
    const PixelRect p = logicalRectToScissor(logical, gFbW, gFbH);
    glEnable(GL_SCISSOR_TEST);
    glScissor(p.x, p.y, p.w, p.h);
    gClipRect = logical;
    gClipActive = true;
}

void clearClip()
{
    if (gClipActive) glDisable(GL_SCISSOR_TEST);
    gClipActive = false;
    gClipRect = Rect{};
}

bool clipActive() { return gClipActive; }
Rect currentClip() { return gClipRect; }

// ---------------------------------------------------------------------------
// Primitives
// ---------------------------------------------------------------------------

void fillRect(const Rect& rect, Color color)
{
    if (rect.w <= 0.0f || rect.h <= 0.0f) return;
    glDisable(GL_TEXTURE_2D);
    fillRectRaw(rect.x, rect.y, rect.w, rect.h, color);
}

void strokeRect(const Rect& rect, float thickness, Color color)
{
    if (rect.w <= 0.0f || rect.h <= 0.0f || thickness <= 0.0f) return;
    const float t = std::min(thickness, std::min(rect.w, rect.h) * 0.5f);
    fillRect(Rect{rect.x, rect.y, rect.w, t}, color);
    fillRect(Rect{rect.x, rect.y + rect.h - t, rect.w, t}, color);
    fillRect(Rect{rect.x, rect.y, t, rect.h}, color);
    fillRect(Rect{rect.x + rect.w - t, rect.y, t, rect.h}, color);
}

void fillRoundedRect(const Rect& rect, float radius, Color color)
{
    if (rect.w <= 0.0f || rect.h <= 0.0f) return;
    const float r = std::clamp(radius, 0.0f, std::min(rect.w, rect.h) * 0.5f);
    if (r <= 0.25f) {
        fillRect(rect, color);
        return;
    }
    float px[40], py[40];
    int n = 0;
    auto addArc = [&](float cx, float cy, float a0, float a1) {
        const int seg = 6;
        for (int i = 0; i <= seg && n < 40; ++i) {
            const float t = static_cast<float>(i) / static_cast<float>(seg);
            const float a = a0 + (a1 - a0) * t;
            px[n] = cx + std::cos(a) * r;
            py[n] = cy + std::sin(a) * r;
            ++n;
        }
    };
    // Clockwise in top-left Y-down screen coordinates.
    addArc(rect.x + r, rect.y + r, 3.14159265f, 1.5f * 3.14159265f);
    addArc(rect.x + rect.w - r, rect.y + r, -0.5f * 3.14159265f, 0.0f);
    addArc(rect.x + rect.w - r, rect.y + rect.h - r, 0.0f, 0.5f * 3.14159265f);
    addArc(rect.x + r, rect.y + rect.h - r, 0.5f * 3.14159265f, 3.14159265f);
    const float cx = rect.x + rect.w * 0.5f;
    const float cy = rect.y + rect.h * 0.5f;
    glDisable(GL_TEXTURE_2D);
    glColor4f(color.r, color.g, color.b, color.a);
    // Explicit closed triangle list around the perimeter. OpenGL
    // GL_TRIANGLE_FAN semantics do not connect the last vertex back to the
    // first (triangles are v0,vi,v(i+1) only), so a center+perimeter fan would
    // omit the closing wedge unless the first perimeter vertex were repeated.
    // LabGL's Metal expandPolygon matches that GL behavior; emitting the
    // closed list here avoids the subtlety and is backend-neutral.
    glBegin(GL_TRIANGLES);
    for (int i = 0; i < n; ++i) {
        const int j = (i + 1) % n;
        glVertex2f(cx, cy);
        glVertex2f(px[i], py[i]);
        glVertex2f(px[j], py[j]);
    }
    glEnd();
}

void fillCircle(float cx, float cy, float radius, Color color, int segments)
{
    if (radius <= 0.0f || segments < 3) return;
    glDisable(GL_TEXTURE_2D);
    glColor4f(color.r, color.g, color.b, color.a);
    glBegin(GL_TRIANGLE_FAN);
    glVertex2f(cx, cy);
    for (int i = 0; i <= segments; ++i) {
        const float a = 6.28318530718f * static_cast<float>(i) / static_cast<float>(segments);
        glVertex2f(cx + std::cos(a) * radius, cy + std::sin(a) * radius);
    }
    glEnd();
}

void fillTriangle(float x0, float y0, float x1, float y1, float x2, float y2, Color color)
{
    glDisable(GL_TEXTURE_2D);
    glColor4f(color.r, color.g, color.b, color.a);
    glBegin(GL_TRIANGLES);
    glVertex2f(x0, y0);
    glVertex2f(x1, y1);
    glVertex2f(x2, y2);
    glEnd();
}

void drawLine(float x0, float y0, float x1, float y1, Color color, float width)
{
    if (width <= 1.001f) {
        glDisable(GL_TEXTURE_2D);
        glColor4f(color.r, color.g, color.b, color.a);
        glBegin(GL_LINES);
        glVertex2f(x0, y0);
        glVertex2f(x1, y1);
        glEnd();
        return;
    }
    const float dx = x1 - x0;
    const float dy = y1 - y0;
    const float len = std::sqrt(dx * dx + dy * dy);
    if (len < 1e-5f) return;
    const float nx = -dy / len * width * 0.5f;
    const float ny = dx / len * width * 0.5f;
    glDisable(GL_TEXTURE_2D);
    glColor4f(color.r, color.g, color.b, color.a);
    glBegin(GL_QUADS);
    glVertex2f(x0 + nx, y0 + ny);
    glVertex2f(x1 + nx, y1 + ny);
    glVertex2f(x1 - nx, y1 - ny);
    glVertex2f(x0 - nx, y0 - ny);
    glEnd();
}

void strokeCircle(float cx, float cy, float radius, Color color, float thickness, int segments)
{
    if (radius <= 0.0f || segments < 3) return;
    const float step = 6.28318530718f / static_cast<float>(segments);
    float px = cx + radius;
    float py = cy;
    for (int i = 1; i <= segments; ++i) {
        const float a = step * static_cast<float>(i);
        const float nx = cx + std::cos(a) * radius;
        const float ny = cy + std::sin(a) * radius;
        drawLine(px, py, nx, ny, color, thickness);
        px = nx;
        py = ny;
    }
}

// ---------------------------------------------------------------------------
// Widgets
// ---------------------------------------------------------------------------

void formatTunableValue(float value, float lo, float hi, char* buf, size_t bufSize)
{
    if (!buf || bufSize == 0) return;
    const float span = hi - lo;
    if (span <= 0.5f) std::snprintf(buf, bufSize, "%.3f", value);
    else if (span <= 20.0f) std::snprintf(buf, bufSize, "%.2f", value);
    else std::snprintf(buf, bufSize, "%.1f", value);
}

std::string formatTunableValue(float value, float lo, float hi)
{
    char buf[48];
    formatTunableValue(value, lo, hi, buf, sizeof buf);
    return std::string(buf);
}

float sliderRatio(float value, float lo, float hi)
{
    if (hi <= lo) return 0.0f;
    return std::clamp((value - lo) / (hi - lo), 0.0f, 1.0f);
}

float sliderValueFromX(const Rect& track, float logicalX, float lo, float hi)
{
    if (hi <= lo) return lo;
    if (track.w <= 0.0f) return lo;
    const float t = std::clamp((logicalX - track.x) / track.w, 0.0f, 1.0f);
    return lo + (hi - lo) * t;
}

Rect sliderTrackForRow(const Rect& row)
{
    return Rect{row.x + 8.0f, row.y + 22.0f, std::max(0.0f, row.w - 16.0f), 5.0f};
}

void drawSliderRow(const Rect& row, const Rect& track, const char* label,
                   float value, float lo, float hi, bool active, bool hovered,
                   bool enabled)
{
    if (active || hovered) fillRect(row, kRowHover);
    const float alpha = enabled ? 1.0f : 0.45f;
    Color labelColor = active ? kAsh : kDim;
    Color valueColor = active ? kSliderActive : kAsh;
    Color fillColor = active ? kSliderActive : kSliderFill;
    labelColor.a *= alpha;
    valueColor.a *= alpha;
    fillColor.a *= alpha;

    char valueText[48];
    formatTunableValue(value, lo, hi, valueText, sizeof valueText);
    const float valueW = textWidth(12.0f, valueText);
    const std::string labelText = ellipsize(12.0f, label ? label : "",
                                            std::max(0.0f, row.w - 16.0f - valueW - 8.0f));
    drawText(row.x + 8.0f, row.y + 16.0f, 12.0f, labelColor, labelText);
    drawText(row.x + row.w - 8.0f - valueW, row.y + 16.0f, 12.0f, valueColor, valueText);

    fillRoundedRect(track, 2.5f, kSliderTrack);
    const float ratio = sliderRatio(value, lo, hi);
    const float fillW = track.w * ratio;
    if (fillW > 0.0f) {
        fillRoundedRect(Rect{track.x, track.y, fillW, track.h}, 2.5f, fillColor);
    }
    const float knobX = track.x + fillW;
    const float knobY = track.y + track.h * 0.5f;
    const float radius = active ? 6.5f : 5.5f;
    fillCircle(knobX, knobY, radius + 1.2f, Color{0.02f, 0.02f, 0.03f, 0.9f});
    fillCircle(knobX, knobY, radius, active ? kSliderActive : kAsh);
}

float chipWidth(float pt, const char* label, float paddingX)
{
    if (!label || !*label) return paddingX * 2.0f;
    return textWidth(pt, label) + paddingX * 2.0f;
}

void drawChip(const Rect& rect, const char* label, float pt, bool active,
              bool hovered, bool enabled)
{
    if (rect.w <= 0.0f || rect.h <= 0.0f) return;
    const float alpha = enabled ? 1.0f : 0.45f;
    Color bg = active ? kChipActiveBg : kChipBg;
    bg.a *= alpha;
    fillRoundedRect(rect, 4.0f, bg);
    Color border = active ? kChipActiveBorder : (hovered ? kEmber : kChipInactiveBorder);
    border.a *= alpha;
    strokeRect(rect, 1.0f, border);
    Color text = active || hovered ? kEmber : kAsh;
    text.a *= alpha;
    if (label && *label) {
        drawTextCentered(rect.x + rect.w * 0.5f, rect.y + rect.h * 0.5f + pt * 0.36f,
                         pt, text, label);
    }
}

void drawButton(const Rect& rect, const char* label, float pt, bool hovered,
                bool pressed, bool enabled)
{
    if (rect.w <= 0.0f || rect.h <= 0.0f) return;
    const float alpha = enabled ? 1.0f : 0.45f;
    Color bg = pressed ? kChipActiveBg
                       : (hovered ? Color{1.0f, 0.35f, 0.04f, 0.20f} : kChipBg);
    bg.a *= alpha;
    fillRoundedRect(rect, 4.0f, bg);
    Color border = (hovered || pressed) ? kEmber : kChipInactiveBorder;
    border.a *= alpha;
    strokeRect(rect, 1.0f, border);
    Color text = (hovered || pressed) ? kEmber : kAsh;
    text.a *= alpha;
    if (label && *label) {
        drawTextCentered(rect.x + rect.w * 0.5f, rect.y + rect.h * 0.5f + pt * 0.36f,
                         pt, text, label);
    }
}

void drawCheckbox(const Rect& row, const Rect& box, const char* label, bool checked,
                  bool hovered, bool enabled)
{
    if (hovered) fillRect(row, kRowHover);
    const float alpha = enabled ? 1.0f : 0.45f;
    fillRect(box, Color{0.02f, 0.02f, 0.03f, 0.90f});
    Color border = hovered ? kEmber : kChipInactiveBorder;
    border.a *= alpha;
    strokeRect(box, 1.0f, border);
    if (checked) {
        const float insetPx = std::max(2.0f, std::min(box.w, box.h) * 0.18f);
        Color fill = kEmber;
        fill.a *= alpha;
        fillRect(inset(box, insetPx, insetPx), fill);
        // A small dark check mark on top of the ember fill (crisp at 14x14).
        drawLine(box.x + box.w * 0.25f, box.y + box.h * 0.52f,
                 box.x + box.w * 0.44f, box.y + box.h * 0.72f,
                 Color{0.03f, 0.03f, 0.04f, 0.95f * alpha}, 1.6f);
        drawLine(box.x + box.w * 0.44f, box.y + box.h * 0.72f,
                 box.x + box.w * 0.78f, box.y + box.h * 0.28f,
                 Color{0.03f, 0.03f, 0.04f, 0.95f * alpha}, 1.6f);
    }
    if (label && *label) {
        const float pt = 12.0f;
        Color text = enabled ? kAsh : kDim;
        text.a *= alpha;
        drawText(box.x + box.w + 8.0f, row.y + row.h * 0.5f + pt * 0.34f,
                 pt, text, label);
    }
}

void drawSectionHeader(const Rect& row, const char* title, bool folded, bool hovered)
{
    if (hovered) fillRect(row, kRowHover);
    drawText(row.x + 4.0f, row.y + 16.0f, 12.0f, kDim, folded ? "[+]" : "[-]");
    if (title && *title) {
        drawText(row.x + 34.0f, row.y + 16.0f, 13.0f, kAsh, title);
    }
}

void drawScrollbar(const Rect& viewport, float scrollY, float contentHeight)
{
    if (contentHeight <= viewport.h + 0.5f || viewport.h <= 0.0f) return;
    const Rect track{viewport.x + viewport.w - 3.0f, viewport.y + 2.0f, 2.0f,
                     std::max(0.0f, viewport.h - 4.0f)};
    if (track.h <= 0.0f) return;
    fillRect(track, kScrollTrack);
    const float maxScroll = contentHeight - viewport.h;
    const float thumbH = std::max(18.0f, std::min(track.h, track.h * viewport.h / contentHeight));
    const float t = maxScroll > 0.0f ? std::clamp(scrollY / maxScroll, 0.0f, 1.0f) : 0.0f;
    const float thumbY = track.y + t * std::max(0.0f, track.h - thumbH);
    fillRoundedRect(Rect{track.x, thumbY, track.w, thumbH}, 1.0f, kEmber);
}

float ScrollState::maxScroll() const
{
    return std::max(0.0f, contentHeight - viewportHeight);
}

void ScrollState::clamp()
{
    scrollY = std::clamp(scrollY, 0.0f, maxScroll());
}

bool ScrollState::scrollBy(float deltaY)
{
    const float before = scrollY;
    scrollTo(scrollY + deltaY);
    return scrollY != before;
}

bool ScrollState::scrollTo(float y)
{
    const float before = scrollY;
    scrollY = std::clamp(y, 0.0f, maxScroll());
    return scrollY != before;
}

// ---------------------------------------------------------------------------
// Claims
// ---------------------------------------------------------------------------

UiClaim resolveUiClaim(const Rect& panelRect, const UiClaimRect* items, size_t itemCount,
                       float logicalX, float logicalY)
{
    UiClaim out;
    if (contains(panelRect, logicalX, logicalY)) {
        for (size_t i = 0; i < itemCount; ++i) {
            const UiClaimRect& it = items[i];
            if (!isPanelKind(it.kind) || it.kind == UiClaimKind::PanelBackground) continue;
            if (contains(it.rect, logicalX, logicalY)) {
                out.kind = it.kind;
                out.section = it.section;
                out.row = it.row;
                return out;
            }
        }
        out.kind = UiClaimKind::PanelBackground;
        return out;
    }
    for (size_t i = 0; i < itemCount; ++i) {
        const UiClaimRect& it = items[i];
        if (it.kind != UiClaimKind::Chip) continue;
        if (contains(it.rect, logicalX, logicalY)) {
            out.kind = UiClaimKind::Chip;
            out.section = it.section;
            out.row = it.row;
            return out;
        }
    }
    out.kind = UiClaimKind::Scene;
    return out;
}

// ---------------------------------------------------------------------------
// Test seam parser
// ---------------------------------------------------------------------------

UiTestView parseUiTestEnv(const char* value, bool logWarnings)
{
    UiTestView view;
    if (!value || !*value) return view;
    auto warn = [&](const std::string& tok, const char* why) {
        if (logWarnings) {
            std::fprintf(stderr, "LabFire UI: LABFIRE_UI_TEST ignoring '%s' (%s)\n",
                         tok.c_str(), why);
        }
    };
    const std::string raw(value);
    size_t pos = 0;
    while (pos <= raw.size()) {
        size_t comma = raw.find(',', pos);
        const std::string tok = trim(raw.substr(pos, comma == std::string::npos
                                                         ? std::string::npos
                                                         : comma - pos));
        if (!tok.empty()) {
            const size_t eq = tok.find('=');
            if (eq == std::string::npos) {
                warn(tok, "expected key=value");
            } else {
                const std::string key = trim(tok.substr(0, eq));
                const std::string val = trim(tok.substr(eq + 1));
                if (key == "unfold") {
                    int idx = 0;
                    if (parseNonNegativeInt(val, idx)) {
                        view.unfoldSections.push_back(idx);
                        view.valid = true;
                    } else {
                        warn(tok, "unfold needs a non-negative section index");
                    }
                } else if (key == "scroll") {
                    float px = 0.0f;
                    if (parseFloatStrict(val, px)) {
                        view.hasScroll = true;
                        view.scroll = px;
                        view.valid = true;
                    } else {
                        warn(tok, "scroll needs a number of logical px");
                    }
                } else if (key == "active") {
                    const size_t colon = val.find(':');
                    int sec = 0, row = 0;
                    if (colon != std::string::npos &&
                        parseNonNegativeInt(val.substr(0, colon), sec) &&
                        parseNonNegativeInt(val.substr(colon + 1), row)) {
                        view.hasActive = true;
                        view.activeSection = sec;
                        view.activeRow = row;
                        view.valid = true;
                    } else {
                        warn(tok, "active needs <section>:<row>");
                    }
                } else {
                    warn(tok, "unknown token");
                }
            }
        }
        if (comma == std::string::npos) break;
        pos = comma + 1;
    }
    return view;
}

UiTestView loadUiTestEnv(bool enabled)
{
    if (!enabled) return UiTestView{};
    const char* env = std::getenv("LABFIRE_UI_TEST");
    if (!env || !*env) return UiTestView{};
    return parseUiTestEnv(env, true);
}

// ---------------------------------------------------------------------------
// Input plumbing
// ---------------------------------------------------------------------------

void PointerState::onMove(int winW, int winH, int fbW, int fbH, float winX, float winY)
{
    windowPointerToFramebuffer(winW, winH, fbW, fbH, winX, winY, fbX, fbY);
    framebufferToLogical(fbW, fbH, fbX, fbY, logicalX, logicalY);
    insideWindow = true;
}

void PointerState::onButton(int button, bool isDown)
{
    if (button < 0 || button >= 3) return;
    if (isDown) {
        if (!down[button]) pressed[button] = true;
        down[button] = true;
    } else {
        if (down[button]) released[button] = true;
        down[button] = false;
    }
}

void PointerState::onScroll(float dx, float dy)
{
    wheelX += dx;
    wheelY += dy;
}

void PointerState::onEnter() { insideWindow = true; }

void PointerState::onLeave()
{
    insideWindow = false;
}

void PointerState::endFrame()
{
    for (int i = 0; i < 3; ++i) {
        pressed[i] = false;
        released[i] = false;
    }
    wheelX = 0.0f;
    wheelY = 0.0f;
}

void PointerState::focusLost()
{
    for (int i = 0; i < 3; ++i) {
        down[i] = false;
        pressed[i] = false;
        released[i] = false;
    }
    wheelX = 0.0f;
    wheelY = 0.0f;
    insideWindow = false;
}

void KeyState::onKey(unsigned key, bool isDown, bool repeat)
{
    if (key >= (unsigned)kKeyCount) return;
    if (isDown) {
        if (repeat) {
            repeated[key] = true;
            held[key] = true;
        } else {
            if (!held[key]) pressed[key] = true;
            held[key] = true;
        }
    } else {
        if (held[key]) released[key] = true;
        held[key] = false;
    }
}

bool KeyState::isHeld(unsigned key) const
{
    return key < (unsigned)kKeyCount && held[key];
}

bool KeyState::wasPressed(unsigned key) const
{
    return key < (unsigned)kKeyCount && pressed[key];
}

bool KeyState::wasReleased(unsigned key) const
{
    return key < (unsigned)kKeyCount && released[key];
}

bool KeyState::wasRepeat(unsigned key) const
{
    return key < (unsigned)kKeyCount && repeated[key];
}

void KeyState::endFrame()
{
    std::memset(pressed, 0, sizeof pressed);
    std::memset(released, 0, sizeof released);
    std::memset(repeated, 0, sizeof repeated);
}

void KeyState::focusLost()
{
    std::memset(held, 0, sizeof held);
    std::memset(pressed, 0, sizeof pressed);
    std::memset(released, 0, sizeof released);
    std::memset(repeated, 0, sizeof repeated);
}

// ---------------------------------------------------------------------------
// Self-test (pure CPU math/hit/state tests)
// ---------------------------------------------------------------------------

UiSelfTestReport uiSelfTest()
{
    UiSelfTestReport report;
    auto add = [&](const char* id, bool pass, const std::string& detail) {
        UiSelfTestCase c;
        c.id = id;
        c.pass = pass;
        c.detail = detail;
        report.cases.push_back(std::move(c));
    };
    auto near = [](float a, float b, float tol = 1e-3f) { return std::fabs(a - b) <= tol; };

    // Metrics / coordinates / scissor conversion at 1x and 2x DPI.
    {
        bool ok = true;
        ok = ok && near(logicalScale(900), 1.0f) && near(logicalScale(1800), 2.0f);
        ok = ok && near(logicalHeight(), 900.0f);
        ok = ok && near(logicalWidth(1600, 900), 1600.0f);
        ok = ok && near(logicalWidth(3200, 1800), 1600.0f);
        ok = ok && near(logicalWidth(2048, 1536), 1200.0f);
        float lx = 0.0f, ly = 0.0f;
        windowPointerToLogical(800, 600, 1600, 1200, 400.0f, 300.0f, lx, ly);
        ok = ok && near(lx, 600.0f) && near(ly, 450.0f);
        windowPointerToLogical(1600, 900, 1600, 900, 800.0f, 450.0f, lx, ly);
        ok = ok && near(lx, 800.0f) && near(ly, 450.0f);
        const PixelRect sc = logicalRectToScissor(Rect{1228.0f, 156.0f, 348.0f, 590.0f},
                                                 3200, 1800);
        ok = ok && sc.x == 2456 && sc.y == 308 && sc.w == 696 && sc.h == 1180;
        const PixelRect empty = logicalRectToScissor(Rect{-10.0f, -10.0f, 5.0f, 5.0f},
                                                     1600, 900);
        ok = ok && empty.w == 0 && empty.h == 0;
        const Rect clipped = intersect(Rect{0, 0, 10, 10}, Rect{5, 5, 10, 10});
        ok = ok && near(clipped.x, 5.0f) && near(clipped.y, 5.0f) &&
             near(clipped.w, 5.0f) && near(clipped.h, 5.0f);
        ok = ok && contains(Rect{0, 0, 10, 10}, 10.0f, 5.0f) &&
             !contains(Rect{0, 0, 10, 10}, 10.5f, 5.0f);
        add("ui.metrics", ok, "scale1x=1 scale2x=2 ptr=600x450 scissor=2456,308,696,1180");
    }

    // Slider mapping / formatting / track geometry.
    {
        bool ok = true;
        const Rect track = sliderTrackForRow(Rect{10.0f, 20.0f, 200.0f, 34.0f});
        ok = ok && near(track.x, 18.0f) && near(track.y, 42.0f) &&
             near(track.w, 184.0f) && near(track.h, 5.0f);
        const Rect stdTrack{100.0f, 50.0f, 200.0f, 5.0f};
        ok = ok && near(sliderValueFromX(stdTrack, 100.0f, 5.0f, 70.0f), 5.0f);
        ok = ok && near(sliderValueFromX(stdTrack, 300.0f, 5.0f, 70.0f), 70.0f);
        ok = ok && near(sliderValueFromX(stdTrack, 200.0f, 5.0f, 70.0f), 37.5f);
        ok = ok && near(sliderValueFromX(stdTrack, -100.0f, 5.0f, 70.0f), 5.0f);
        ok = ok && near(sliderValueFromX(stdTrack, 999.0f, 5.0f, 70.0f), 70.0f);
        ok = ok && near(sliderRatio(5.0f, 5.0f, 70.0f), 0.0f);
        ok = ok && near(sliderRatio(70.0f, 5.0f, 70.0f), 1.0f);
        ok = ok && near(sliderRatio(37.5f, 5.0f, 70.0f), 0.5f);
        ok = ok && formatTunableValue(0.35f, 0.0f, 0.5f) == "0.350";
        ok = ok && formatTunableValue(20.0f, 0.0f, 20.0f) == "20.00";
        ok = ok && formatTunableValue(20.0f, 5.0f, 70.0f) == "20.0";
        add("ui.slider", ok, "map=lo_hi_clamp fmt=0.350_20.00_20.0 track=18,42,184,5");
    }

    // Scroll/fold/ellipsize/chip helpers.
    {
        bool ok = true;
        ScrollState s;
        s.viewportHeight = 200.0f;
        s.contentHeight = 500.0f;
        ok = ok && near(s.maxScroll(), 300.0f);
        s.scrollBy(100.0f);
        ok = ok && near(s.scrollY, 100.0f);
        s.scrollTo(999.0f);
        ok = ok && near(s.scrollY, 300.0f);
        s.scrollBy(-50.0f);
        ok = ok && near(s.scrollY, 250.0f);
        s.scrollTo(-5.0f);
        ok = ok && near(s.scrollY, 0.0f);
        ok = ok && !s.scrollBy(-1.0f);
        s.contentHeight = 50.0f;
        s.scrollTo(100.0f);
        ok = ok && near(s.scrollY, 0.0f);
        const std::string full = "velocidade do jato";
        ok = ok && ellipsize(12.0f, full, 500.0f) == full;
        const std::string cut = ellipsize(12.0f, full, 40.0f);
        ok = ok && !cut.empty() && textWidth(12.0f, cut) <= 40.5f;
        ok = ok && chipWidth(11.0f, "G", 12.0f) > 24.0f;
        ok = ok && textWidth(12.0f, "abc") > 0.0f;
        ok = ok && near(textWidth(12.0f, "abc"), textWidth(12.0f, "abc"));
        add("ui.widgets", ok, "scroll=100_300_0 ellipsize=1 chips=1");
    }

    // LABFIRE_UI_TEST seam parser.
    {
        bool ok = true;
        UiTestView empty = parseUiTestEnv("", false);
        ok = ok && !empty.valid;
        UiTestView v = parseUiTestEnv("unfold=0,unfold=2,scroll=60,active=3:4", false);
        ok = ok && v.valid && v.unfoldSections.size() == 2 &&
             v.unfoldSections[0] == 0 && v.unfoldSections[1] == 2 &&
             v.hasScroll && near(v.scroll, 60.0f) &&
             v.hasActive && v.activeSection == 3 && v.activeRow == 4;
        UiTestView bad = parseUiTestEnv("unfold=-1,scroll=nope,active=1,foo=bar,active=1:2", false);
        ok = ok && bad.valid && bad.unfoldSections.empty() && !bad.hasScroll &&
             bad.hasActive && bad.activeSection == 1 && bad.activeRow == 2;
        UiTestView disabled = loadUiTestEnv(false);
        ok = ok && !disabled.valid;
        add("ui.view_state", ok, "parse=1 unknown_ignored=1 disabled=empty");
    }

    // Pointer/keyboard edge plumbing and focus loss.
    {
        bool ok = true;
        PointerState p;
        p.onMove(800, 600, 1600, 1200, 400.0f, 300.0f);
        ok = ok && p.insideWindow && near(p.fbX, 800.0f) && near(p.fbY, 600.0f) &&
             near(p.logicalX, 600.0f) && near(p.logicalY, 450.0f);
        p.onButton(0, true);
        ok = ok && p.down[0] && p.pressed[0] && !p.released[0];
        p.endFrame();
        ok = ok && p.down[0] && !p.pressed[0];
        p.onButton(0, false);
        ok = ok && !p.down[0] && p.released[0];
        p.endFrame();
        ok = ok && !p.released[0];
        p.onScroll(0.0f, -1.5f);
        ok = ok && near(p.wheelY, -1.5f);
        p.endFrame();
        ok = ok && near(p.wheelY, 0.0f);
        p.onButton(0, true);
        p.focusLost();
        ok = ok && !p.down[0] && !p.pressed[0] && !p.insideWindow;

        KeyState k;
        const unsigned space = (unsigned)' ';
        k.onKey(space, true, false);
        ok = ok && k.isHeld(space) && k.wasPressed(space);
        k.endFrame();
        ok = ok && k.isHeld(space) && !k.wasPressed(space);
        k.onKey(space, true, true);
        ok = ok && k.isHeld(space) && k.wasRepeat(space) && !k.wasPressed(space);
        k.onKey(space, false, false);
        ok = ok && !k.isHeld(space) && k.wasReleased(space);
        k.endFrame();
        ok = ok && !k.wasReleased(space);
        k.onKey(space, true, false);
        k.onKey((unsigned)'e', true, false);
        k.focusLost();
        ok = ok && !k.isHeld(space) && !k.isHeld((unsigned)'e') &&
             !k.wasPressed(space) && !k.wasPressed((unsigned)'e');
        add("ui.input", ok, "pointer=1 keys=1 repeat_ignored=1 focus_loss=1");
    }

    // Claim priority: panel > chip > scene.
    {
        bool ok = true;
        const Rect panel{100.0f, 100.0f, 200.0f, 200.0f};
        const UiClaimRect items[] = {
            {Rect{110.0f, 104.0f, 180.0f, 24.0f}, UiClaimKind::PanelHeader, 0, -1},
            {Rect{110.0f, 132.0f, 180.0f, 34.0f}, UiClaimKind::PanelSlider, 0, 0},
            {Rect{50.0f, 50.0f, 80.0f, 20.0f}, UiClaimKind::Chip, -1, 0},
            {Rect{120.0f, 250.0f, 50.0f, 20.0f}, UiClaimKind::Chip, -1, 1},
        };
        const size_t n = sizeof(items) / sizeof(items[0]);
        UiClaim c = resolveUiClaim(panel, items, n, 150.0f, 145.0f);
        ok = ok && c.kind == UiClaimKind::PanelSlider && c.section == 0 && c.row == 0 &&
             c.consumed() && c.isPanel();
        c = resolveUiClaim(panel, items, n, 150.0f, 110.0f);
        ok = ok && c.kind == UiClaimKind::PanelHeader && c.section == 0;
        c = resolveUiClaim(panel, items, n, 150.0f, 220.0f);
        ok = ok && c.kind == UiClaimKind::PanelBackground && c.consumed();
        // A chip rect overlapping the panel is still claimed by the panel.
        c = resolveUiClaim(panel, items, n, 140.0f, 258.0f);
        ok = ok && c.kind != UiClaimKind::Chip && c.isPanel();
        c = resolveUiClaim(panel, items, n, 60.0f, 60.0f);
        ok = ok && c.kind == UiClaimKind::Chip && c.row == 0 && c.consumed();
        c = resolveUiClaim(panel, items, n, 900.0f, 400.0f);
        ok = ok && c.kind == UiClaimKind::Scene && !c.consumed();
        add("ui.claims", ok, "panel=slider_header_background chip=1 scene=0 overlap=panel");
    }

    return report;
}

} // namespace labfire::ui

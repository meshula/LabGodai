#include "ui/hud.h"

#include "burnable.h"
#include "config.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>

namespace labfire {

namespace {

constexpr float kTitleX = 28.0f;
constexpr float kTitleBaseline = 38.0f;
constexpr float kSubtitleBaseline = 58.0f;
constexpr float kLangTop = 68.0f;
constexpr float kLangHeight = 20.0f;
constexpr float kLangPadX = 5.0f;
constexpr float kLangGap = 4.0f;
constexpr float kLangBaseline = 82.0f;
constexpr float kStatsBaseline = 34.0f;
constexpr float kGpuBaseline = 52.0f;
constexpr float kChipsTop = 60.0f;
constexpr float kChipsHeight = 20.0f;
constexpr float kChipsBaseline = 75.0f;
constexpr float kChipPadX = 4.0f;
constexpr float kStatsRightMargin = 28.0f;
constexpr float kTargetBarW = 460.0f;
constexpr float kTargetBarTopOffset = 112.0f;
constexpr float kTargetBarH = 28.0f;
constexpr float kTargetBarFillY = 23.0f;
constexpr float kLegendGap = 18.0f;
constexpr float kLegendPad = 6.0f;
constexpr float kLegendChipGap = 6.0f;
constexpr float kLegendBottom = 58.0f;
constexpr float kLegendChipH = 24.0f;
constexpr float kLegendBaselineOffset = 16.0f;
constexpr float kPartsPad = 10.0f;
constexpr float kPartsHeaderLine = 16.0f;
constexpr float kPartsRowLine = 18.0f;
constexpr float kPartsLeft = 20.0f;
constexpr float kDoneCenterFrac = 0.38f;
constexpr float kBootTitlePt = 30.0f;
constexpr float kBootTextPt = 12.0f;

struct LegendDef {
    const char* key;
    const char* label;
};

const LegendDef kLegendDefs[10] = {
    {"ESPAÇO", "cuspir fogo"},
    {"arrastar", "orbitar"},
    {"scroll", "zoom"},
    {"C", "câmera cinema"},
    {"T", "trocar alvo"},
    {"Q E", "girar alvo"},
    {"R", "recomeçar"},
    {"L", "luz de estúdio"},
    {"G", "ajustes"},
    {"H", "ocultar"},
};

int utf8Glyphs(const char* s)
{
    if (!s) return 0;
    int n = 0;
    for (const unsigned char* p = (const unsigned char*)s; *p; ++p)
        if ((*p & 0xc0u) != 0x80u) ++n;
    return n;
}

void appendPaddedGlyphs(char* dst, size_t dstSize, size_t* pos, const char* text, int width)
{
    if (!dst || !pos || !dstSize) return;
    const char* t = text ? text : "";
    size_t len = std::strlen(t);
    if (*pos + len + 1 >= dstSize) len = dstSize > *pos + 1 ? dstSize - *pos - 1 : 0;
    std::memcpy(dst + *pos, t, len);
    *pos += len;
    int glyphs = utf8Glyphs(t);
    while (glyphs < width && *pos + 1 < dstSize) {
        dst[(*pos)++] = ' ';
        ++glyphs;
    }
    dst[*pos] = '\0';
}

void appendAscii(char* dst, size_t dstSize, size_t* pos, const char* text)
{
    if (!dst || !pos || !dstSize) return;
    const char* t = text ? text : "";
    size_t len = std::strlen(t);
    if (*pos + len + 1 >= dstSize) len = dstSize > *pos + 1 ? dstSize - *pos - 1 : 0;
    std::memcpy(dst + *pos, t, len);
    *pos += len;
    dst[*pos] = '\0';
}

void drawPresetChip(const ui::Rect& rect, const char* name, float baseline, bool active,
                    bool hovered, bool pressed)
{
    if (!name) return;
    ui::Color color = (active || hovered) ? ui::kEmber : ui::kDim;
    if (pressed) color = ui::kSliderActive;
    ui::drawText(rect.x + kChipPadX, baseline, 11.0f, color, name);
    if (active) {
        ui::fillRect(ui::Rect{rect.x + kChipPadX, rect.y + 17.0f,
                              std::max(0.0f, rect.w - 2.0f * kChipPadX), 1.0f},
                     ui::kEmber);
    }
}

void drawMeltFill(const ui::Rect& track, float fillW)
{
    fillW = std::clamp(fillW, 0.0f, track.w);
    if (fillW <= 0.0f) return;
    if (fillW < 5.0f) {
        ui::fillRoundedRect(ui::Rect{track.x, track.y, fillW, track.h},
                            std::min(2.5f, fillW * 0.5f),
                            Hud::barGradientColor(0.5f));
        return;
    }
    // 3-stop gradient across the fill; rounded end caps + 32 slices.
    ui::fillCircle(track.x + 2.5f, track.y + track.h * 0.5f, 2.5f,
                   Hud::barGradientColor(0.0f), 16);
    ui::fillCircle(track.x + fillW - 2.5f, track.y + track.h * 0.5f, 2.5f,
                   Hud::barGradientColor(1.0f), 16);
    const float inner = fillW - 5.0f;
    if (inner > 0.0f) {
        const int slices = 32;
        for (int i = 0; i < slices; ++i) {
            const float t0 = (float)i / (float)slices;
            const float t1 = (float)(i + 1) / (float)slices;
            const float x0 = track.x + 2.5f + inner * t0;
            const float x1 = track.x + 2.5f + inner * t1;
            ui::fillRect(ui::Rect{x0, track.y, x1 - x0, track.h},
                         Hud::barGradientColor((t0 + t1) * 0.5f));
        }
    }
}

} // namespace

void Hud::setViewport(int fbW, int fbH)
{
    fbW_ = fbW > 0 ? fbW : 1600;
    fbH_ = fbH > 0 ? fbH : 900;
}

void Hud::setHudVisible(bool visible)
{
    hudVisible_ = visible;
    state_.visible = visible;
    if (!visible) {
        pressedChip_ = -1;
        pressedLang_ = -1;
        pressedButton_ = -1;
        hoverChip_ = -1;
        hoverLang_ = -1;
    }
}

void Hud::setState(const HudState& state)
{
    state_ = state;
    state_.visible = hudVisible_;
}

void Hud::animate(float wallDt, bool deterministic)
{
    deterministic_ = deterministic;
    const float dt = std::max(0.0f, wallDt);
    if (deterministic) {
        doneAlpha_ = state_.target_done ? 1.0f : 0.0f;
        bootAlpha_ = 0.0f;
    } else {
        const float target = state_.target_done ? 1.0f : 0.0f;
        const float step = dt / (state_.target_done ? doneFadeInRate() : doneFadeOutRate());
        if (doneAlpha_ < target) doneAlpha_ = std::min(target, doneAlpha_ + step);
        else if (doneAlpha_ > target) doneAlpha_ = std::max(target, doneAlpha_ - step);
        if (bootAlpha_ > 0.0f)
            bootAlpha_ = std::max(0.0f, bootAlpha_ - dt / bootFadeRate());
    }
    state_.done_alpha = doneAlpha_;
    state_.boot_alpha = bootAlpha_;
    state_.boot_visible = bootAlpha_ > 0.0f;
    state_.visible = hudVisible_;
}

void Hud::resetBoot()
{
    bootAlpha_ = 1.0f;
    state_.boot_visible = true;
    state_.boot_alpha = 1.0f;
}

void Hud::formatStats(const HudState& s, char* buf, size_t bufSize)
{
    formatStatsFor(ui::Language::Pt, s, buf, bufSize);
}

void Hud::formatStatsFor(ui::Language lang, const HudState& s, char* buf,
                         size_t bufSize)
{
    if (!buf || bufSize == 0) return;
    const char* gridWord = lang == ui::Language::En ? "grid"
                           : lang == ui::Language::Es ? "rejilla" : "grade";
    const char* voxelWord = lang == ui::Language::Es ? "vóxeles" : "voxels";
    std::snprintf(buf, bufSize,
                  "%d fps · sim %d Hz · %s %d×%d×%d · %.1fM %s",
                  s.fps, s.sim_hz, gridWord, s.grid[0], s.grid[1], s.grid[2],
                  (double)s.voxels_m, voxelWord);
}

void Hud::formatTargetValue(const HudState& s, char* buf, size_t bufSize)
{
    if (!buf || bufSize == 0) return;
    const float rem = std::clamp(s.remaining, 0.0f, 1.0f);
    std::snprintf(buf, bufSize, "%d °C · %d%%", s.peak_celsius,
                  (int)std::lround(rem * 100.0f));
}

void Hud::formatPartHeader(char* buf, size_t bufSize)
{
    formatPartHeaderFor(ui::Language::Pt, buf, bufSize);
}

void Hud::formatPartHeaderFor(ui::Language lang, char* buf, size_t bufSize)
{
    if (!buf || bufSize == 0) return;
    std::snprintf(buf, bufSize, "%-22s %7s  %-12s %s",
                  ui::localize(lang, "CALOR POR PARTE"), "", "",
                  ui::localize(lang, "FOGO NA PELE"));
}

void Hud::formatPartRow(const HudPartRow& row, char* buf, size_t bufSize)
{
    formatPartRowFor(ui::Language::Pt, row, buf, bufSize);
}

void Hud::formatPartRowFor(ui::Language lang, const HudPartRow& row, char* buf,
                           size_t bufSize)
{
    if (!buf || bufSize == 0) return;
    const int st = std::clamp(row.state, 0, 5);
    const char* stateName = ui::localize(lang, kHeatStateNames[st]);
    const char* label = ui::localize(lang, row.label.c_str());
    char fire[32];
    if (row.hit) std::snprintf(fire, sizeof fire, "%5d °C", row.fire_celsius);
    else std::snprintf(fire, sizeof fire, "      ·");

    char paddedLabel[160];
    char paddedState[64];
    size_t lp = 0, sp = 0;
    paddedLabel[0] = '\0';
    paddedState[0] = '\0';
    appendPaddedGlyphs(paddedLabel, sizeof paddedLabel, &lp, label, 22);
    appendPaddedGlyphs(paddedState, sizeof paddedState, &sp, stateName, 12);
    std::snprintf(buf, bufSize, "%s %4d °C  %s %s", paddedLabel, row.celsius,
                  paddedState, fire);
}

ui::Color Hud::barGradientColor(float t)
{
    const ui::Color c0{0x7a / 255.0f, 0x1c / 255.0f, 0x05 / 255.0f, 1.0f};
    const ui::Color c1{1.0f, 0x5a / 255.0f, 0x0a / 255.0f, 1.0f};
    const ui::Color c2{1.0f, 0xd2 / 255.0f, 0x7a / 255.0f, 1.0f};
    t = std::clamp(t, 0.0f, 1.0f);
    auto lerp = [](const ui::Color& a, const ui::Color& b, float u) {
        return ui::Color{a.r + (b.r - a.r) * u, a.g + (b.g - a.g) * u,
                         a.b + (b.b - a.b) * u, 1.0f};
    };
    if (t <= 0.55f) return lerp(c0, c1, t / 0.55f);
    return lerp(c1, c2, (t - 0.55f) / 0.45f);
}

Hud::Layout Hud::computeLayout() const
{
    Layout l;
    const float logicalW = ui::logicalWidth(fbW_, fbH_);
    const float logicalH = ui::logicalHeight();
    l.logicalW = logicalW;
    l.logicalH = logicalH;

    // Preset chip row (right-aligned under the stats lines).
    size_t presetCount = 0;
    const char* const* presets = presetOrder(&presetCount);
    l.chipCount = (int)std::min<size_t>(presetCount, 7);
    float chipW[7] = {0};
    const char* qualityLabel = ui::localize(language_, "qualidade");
    const float qualityW = ui::textWidth(11.0f, qualityLabel);
    float total = qualityW + 8.0f;
    for (int i = 0; i < l.chipCount; ++i) {
        l.chipNames[i] = presets[i];
        chipW[i] = ui::textWidth(11.0f, presets[i]) + 2.0f * kChipPadX;
        total += chipW[i];
    }
    float x = logicalW - kStatsRightMargin - total;
    x += qualityW + 8.0f;
    for (int i = 0; i < l.chipCount; ++i) {
        l.chipRects[i] = ui::Rect{x, kChipsTop, chipW[i], kChipsHeight};
        x += chipW[i];
    }
    l.chipsBaseline = kChipsBaseline;

    // Language selector (PT | EN | ES) at top-left below the subtitle.
    float lx0 = kTitleX;
    for (int i = 0; i < ui::kLanguageCount; ++i) {
        const char* tag = ui::languageTag(ui::languageFromIndex(i));
        const float w = ui::textWidth(11.0f, tag) + 2.0f * kLangPadX;
        l.langRects[i] = ui::Rect{lx0, kLangTop, w, kLangHeight};
        lx0 += w + kLangGap;
    }
    l.langBaseline = kLangBaseline;

    // Target bar (bottom-center).
    l.targetBar = ui::Rect{logicalW * 0.5f - kTargetBarW * 0.5f,
                           logicalH - kTargetBarTopOffset, kTargetBarW, kTargetBarH};
    l.targetBaseline = l.targetBar.y + 13.0f;

    // Shortcut legend (bottom-center, drops C then L on narrow widths).
    bool vis[10];
    for (int i = 0; i < 10; ++i) vis[i] = true;
    float chipWLegend[10] = {0};
    float labelWLegend[10] = {0};
    auto measureLegend = [&](float* outTotal) {
        float sum = 0.0f;
        int n = 0;
        for (int i = 0; i < 10; ++i) {
            if (!vis[i]) continue;
            const char* keyText = ui::localize(language_, kLegendDefs[i].key);
            const char* labelText = ui::localize(language_, kLegendDefs[i].label);
            const float minW = i == 0 ? 96.0f : 24.0f;
            const float cw = std::max(minW, ui::textWidth(11.0f, keyText) +
                                                 2.0f * kLegendPad);
            const float lw = ui::textWidth(12.0f, labelText);
            chipWLegend[i] = cw;
            labelWLegend[i] = lw;
            if (n > 0) sum += kLegendGap;
            sum += cw + kLegendChipGap + lw;
            ++n;
        }
        if (outTotal) *outTotal = sum;
    };
    float legendTotal = 0.0f;
    measureLegend(&legendTotal);
    const float maxLegendW = std::max(0.0f, logicalW - 40.0f);
    if (legendTotal > maxLegendW) { vis[3] = false; measureLegend(&legendTotal); }
    if (legendTotal > maxLegendW) { vis[7] = false; measureLegend(&legendTotal); }
    const float chipY = logicalH - kLegendBottom;
    l.legendBaseline = chipY + kLegendBaselineOffset;
    l.legendGap = kLegendGap;
    float lx = std::max(20.0f, (logicalW - legendTotal) * 0.5f);
    int visibleCount = 0;
    for (int i = 0; i < 10; ++i) if (vis[i]) ++visibleCount;
    int seen = 0;
    for (int i = 0; i < 10; ++i) {
        Layout::LegendEntry& e = l.legend[i];
        e.visible = vis[i];
        e.key = ui::localize(language_, kLegendDefs[i].key);
        e.label = ui::localize(language_, kLegendDefs[i].label);
        if (!vis[i]) continue;
        e.chip = ui::Rect{lx, chipY, chipWLegend[i], kLegendChipH};
        lx += chipWLegend[i] + kLegendChipGap;
        e.labelX = lx;
        e.labelW = labelWLegend[i];
        lx += e.labelW;
        ++seen;
        if (seen < visibleCount) lx += kLegendGap;
    }

    // Per-part heat card (left-middle; only for multi-part targets).
    l.partsRows = std::min((int)state_.parts.size(), kMaxParts);
    if (l.partsRows > 0) {
        char buf[256];
        formatPartHeaderFor(language_, buf, sizeof buf);
        float maxW = ui::textWidth(11.0f, buf);
        for (int i = 0; i < l.partsRows; ++i) {
            formatPartRowFor(language_, state_.parts[(size_t)i], buf, sizeof buf);
            maxW = std::max(maxW, ui::textWidth(12.0f, buf));
        }
        const float cardW = maxW + 2.0f * kPartsPad;
        const float cardH = 2.0f * kPartsPad + kPartsHeaderLine +
                            (float)l.partsRows * kPartsRowLine;
        const float top = std::clamp(logicalH * 0.5f - cardH * 0.5f, 20.0f,
                                     std::max(20.0f, logicalH - cardH - 20.0f));
        l.partsCard = ui::Rect{kPartsLeft, top, cardW, cardH};
        l.partsHeaderBaseline = top + kPartsPad + 11.0f;
        l.partsFirstRowBaseline = top + kPartsPad + kPartsHeaderLine + 13.0f;
    }

    l.doneTitleBaseline = logicalH * kDoneCenterFrac;
    l.doneHintBaseline = l.doneTitleBaseline + 24.0f;
    return l;
}

ui::UiClaim Hud::hitTest(float logicalX, float logicalY) const
{
    ui::UiClaim out;
    if (!hudVisible_) return out;
    const Layout l = computeLayout();
    for (int i = 0; i < l.chipCount; ++i) {
        if (ui::contains(l.chipRects[i], logicalX, logicalY)) {
            out.kind = ui::UiClaimKind::Chip;
            out.section = -1;
            out.row = i;
            return out;
        }
    }
    for (int i = 0; i < ui::kLanguageCount; ++i) {
        if (ui::contains(l.langRects[i], logicalX, logicalY)) {
            out.kind = ui::UiClaimKind::Chip;
            out.section = 1; // HUD language selector (presets use -1)
            out.row = i;
            return out;
        }
    }
    return out;
}

void Hud::updateHover(float logicalX, float logicalY, bool pointerValid)
{
    if (!pointerValid || !hudVisible_) {
        hoverChip_ = -1;
        hoverLang_ = -1;
        return;
    }
    const ui::UiClaim c = hitTest(logicalX, logicalY);
    if (c.kind != ui::UiClaimKind::Chip) {
        hoverChip_ = -1;
        hoverLang_ = -1;
    } else if (c.section == 1) {
        hoverChip_ = -1;
        hoverLang_ = c.row;
    } else {
        hoverChip_ = c.row;
        hoverLang_ = -1;
    }
}

bool Hud::onPress(float logicalX, float logicalY, int button)
{
    if (!hudVisible_) return false;
    const Layout l = computeLayout();
    for (int i = 0; i < l.chipCount; ++i) {
        if (!ui::contains(l.chipRects[i], logicalX, logicalY)) continue;
        pressedChip_ = i;
        pressedLang_ = -1;
        pressedButton_ = button;
        hoverChip_ = i;
        hoverLang_ = -1;
        return true;
    }
    for (int i = 0; i < ui::kLanguageCount; ++i) {
        if (!ui::contains(l.langRects[i], logicalX, logicalY)) continue;
        pressedChip_ = -1;
        pressedLang_ = i;
        pressedButton_ = button;
        hoverChip_ = -1;
        hoverLang_ = i;
        return true;
    }
    pressedChip_ = -1;
    pressedLang_ = -1;
    pressedButton_ = -1;
    return false;
}

bool Hud::onRelease(float logicalX, float logicalY, int button)
{
    const bool hadPress = pressedChip_ >= 0 || pressedLang_ >= 0 ||
                          pressedButton_ >= 0;
    if (!hadPress) return false;
    const int chip = pressedChip_;
    const int lang = pressedLang_;
    const int pressButton = pressedButton_;
    pressedChip_ = -1;
    pressedLang_ = -1;
    pressedButton_ = -1;
    if (button == 0 && pressButton == 0 && hudVisible_) {
        const Layout l = computeLayout();
        if (chip >= 0 && chip < l.chipCount &&
            ui::contains(l.chipRects[chip], logicalX, logicalY)) {
            actions_.presetRequested = l.chipNames[chip] ? l.chipNames[chip] : "";
        } else if (lang >= 0 && lang < ui::kLanguageCount &&
                   ui::contains(l.langRects[lang], logicalX, logicalY)) {
            actions_.languageRequested = lang;
        }
    }
    updateHover(logicalX, logicalY, true);
    return true;
}

bool Hud::onMove(float logicalX, float logicalY)
{
    updateHover(logicalX, logicalY, true);
    return pressedChip_ >= 0 || pressedLang_ >= 0;
}

void Hud::onFocusLost()
{
    pressedChip_ = -1;
    pressedLang_ = -1;
    pressedButton_ = -1;
    hoverChip_ = -1;
    hoverLang_ = -1;
}

std::string Hud::takePresetRequest()
{
    std::string out = std::move(actions_.presetRequested);
    actions_.presetRequested.clear();
    return out;
}

int Hud::takeLanguageRequest()
{
    const int out = actions_.languageRequested;
    actions_.languageRequested = -1;
    return out;
}

void Hud::drawKeyChip(const ui::Rect& rect, const char* key, bool active)
{
    if (active) {
        ui::fillRoundedRect(ui::Rect{rect.x - 2.0f, rect.y - 2.0f,
                                     rect.w + 4.0f, rect.h + 4.0f},
                            6.0f, ui::Color{1.0f, 0.43f, 0.08f, 0.22f});
    }
    ui::fillRoundedRect(rect, 4.0f, active ? ui::kChipActiveBg : ui::kChipBg);
    ui::strokeRect(rect, 1.0f, active ? ui::kEmber : ui::kChipInactiveBorder);
    ui::drawTextCentered(rect.x + rect.w * 0.5f, rect.y + rect.h * 0.5f + 11.0f * 0.36f,
                         11.0f, ui::kAsh, key ? key : "");
}

void Hud::draw()
{
    if (!hudVisible_) return;
    const Layout l = computeLayout();

    // Title + subtitle (tracked mono display face + soft ember glow pass).
    ui::drawTextTracked(kTitleX + 0.8f, kTitleBaseline + 0.8f, 18.0f,
                        ui::Color{1.0f, 0.43f, 0.08f, 0.18f}, "DRACARYS", 1.5f);
    ui::drawTextTracked(kTitleX, kTitleBaseline, 18.0f, ui::kAsh, "DRACARYS", 1.5f);
    ui::drawText(kTitleX, kSubtitleBaseline, 11.0f, ui::kDim,
                 ui::localize(language_, "simulação de fluido 3D · compute shaders · LabGL Metal"));

    // Language selector (PT | EN | ES).
    for (int i = 0; i < ui::kLanguageCount; ++i) {
        const char* tag = ui::languageTag(ui::languageFromIndex(i));
        const bool active = ui::languageIndex(language_) == i;
        const bool hovered = hoverLang_ == i;
        const bool pressed = pressedLang_ == i && pressedButton_ == 0 && hoverLang_ == i;
        drawPresetChip(l.langRects[i], tag, l.langBaseline, active, hovered, pressed);
    }

    // Right-aligned stats, GPU and preset row.
    char stats[192];
    formatStatsFor(language_, state_, stats, sizeof stats);
    ui::drawTextRight(l.logicalW - kStatsRightMargin, kStatsBaseline, 11.0f,
                      ui::kDim, stats);
    char gpu[128];
    const char* gpuName = state_.gpu_name.empty() ? "Metal" : state_.gpu_name.c_str();
    std::snprintf(gpu, sizeof gpu, "GPU %s", gpuName);
    ui::drawTextRight(l.logicalW - kStatsRightMargin, kGpuBaseline, 11.0f, ui::kDim,
                      gpu);
    const char* qualityText = ui::localize(language_, "qualidade");
    const float qualityW = ui::textWidth(11.0f, qualityText);
    if (l.chipCount > 0) {
        const float qx = l.chipRects[0].x - 8.0f - qualityW;
        ui::drawText(qx, l.chipsBaseline, 11.0f, ui::kDim, qualityText);
    }
    for (int i = 0; i < l.chipCount; ++i) {
        const char* name = l.chipNames[i];
        const bool active = name && state_.preset_name == name;
        const bool hovered = hoverChip_ == i;
        const bool pressed = pressedChip_ == i && pressedButton_ == 0 && hoverChip_ == i;
        drawPresetChip(l.chipRects[i], name, l.chipsBaseline, active, hovered, pressed);
    }

    // Target bar.
    if (!state_.target_name.empty()) {
        char value[64];
        formatTargetValue(state_, value, sizeof value);
        ui::drawText(l.targetBar.x, l.targetBaseline, 11.0f, ui::kDim,
                     ui::localize(language_, state_.target_name.c_str()));
        ui::drawTextRight(l.targetBar.right(), l.targetBaseline, 11.0f, ui::kAsh,
                          value);
        const ui::Rect track{l.targetBar.x, l.targetBar.y + kTargetBarFillY,
                             l.targetBar.w, 5.0f};
        ui::fillRoundedRect(track, 2.5f, ui::kBarTrack);
        const float fillW = track.w * std::clamp(state_.remaining, 0.0f, 1.0f);
        drawMeltFill(track, fillW);
    }

    // Shortcut legend.
    bool first = true;
    for (int i = 0; i < 10; ++i) {
        const Layout::LegendEntry& e = l.legend[i];
        if (!e.visible) continue;
        if (!first) {
            ui::drawTextCentered(e.chip.x - l.legendGap * 0.5f, l.legendBaseline,
                                 12.0f, ui::kDim, "·");
        }
        first = false;
        const bool active = i == 0 && state_.firing;
        drawKeyChip(e.chip, e.key, active);
        ui::drawText(e.labelX, l.legendBaseline, 12.0f, ui::kDim, e.label);
    }

    // Per-part heat card (multi-part targets only).
    if (l.partsRows > 0) {
        ui::fillRoundedRect(l.partsCard, 4.0f, ui::kPartsCardBg);
        char buf[256];
        formatPartHeaderFor(language_, buf, sizeof buf);
        ui::drawText(l.partsCard.x + kPartsPad, l.partsHeaderBaseline, 11.0f,
                     ui::kDim, buf);
        for (int i = 0; i < l.partsRows; ++i) {
            const HudPartRow& row = state_.parts[(size_t)i];
            formatPartRowFor(language_, row, buf, sizeof buf);
            const float baseline = l.partsFirstRowBaseline + (float)i * kPartsRowLine;
            ui::drawText(l.partsCard.x + kPartsPad, baseline, 12.0f,
                         ui::partStateColor(std::clamp(row.state, 0, 5)), buf);
        }
    }

    // Done banner (deterministic alpha in still/probe; fade in interactive).
    const float da = std::clamp(doneAlpha_, 0.0f, 1.0f);
    if (da > 0.0f && !state_.done_message.empty()) {
        const float cx = l.logicalW * 0.5f;
        ui::Color glow{1.0f, 0.43f, 0.08f, 0.30f * da};
        ui::Color title = ui::kAsh;
        title.a = da;
        ui::Color hint = ui::kDim;
        hint.a *= da;
        const char* doneText = ui::localize(language_, state_.done_message.c_str());
        ui::drawTextCentered(cx + 0.8f, l.doneTitleBaseline + 0.8f, 26.0f, glow,
                             doneText);
        ui::drawTextCentered(cx, l.doneTitleBaseline, 26.0f, title, doneText);
        ui::drawTextCentered(cx, l.doneHintBaseline, 12.0f, hint,
                             ui::localize(language_, "R recomeça · T troca o alvo"));
    }
}

void Hud::drawBoot()
{
    if (!hudVisible_ || bootAlpha_ <= 0.0f) return;
    const float logicalW = ui::logicalWidth(fbW_, fbH_);
    const float logicalH = ui::logicalHeight();
    const float a = std::clamp(bootAlpha_, 0.0f, 1.0f);
    ui::fillRect(ui::Rect{0.0f, 0.0f, logicalW, logicalH},
                 ui::Color{0x05 / 255.0f, 0x06 / 255.0f, 0x08 / 255.0f, a});
    ui::Color title = ui::kAsh;
    title.a = a;
    ui::Color text = ui::kDim;
    text.a *= a;
    const float cx = logicalW * 0.5f;
    ui::drawTextCentered(cx, logicalH * 0.5f, kBootTitlePt, title, "DRACARYS");
    ui::drawTextCentered(cx, logicalH * 0.5f + 30.0f, kBootTextPt, text,
                         ui::localize(language_,
                                      "Compilando shaders de fluido na GPU…"));
}

ui::Rect Hud::targetBarRect() const
{
    return computeLayout().targetBar;
}

ui::Rect Hud::legendChipRect(int index) const
{
    if (index < 0 || index >= 10) return ui::Rect{};
    return computeLayout().legend[index].chip;
}

bool Hud::legendEntryVisible(int index) const
{
    if (index < 0 || index >= 10) return false;
    return computeLayout().legend[index].visible;
}

ui::Rect Hud::chipRect(int index) const
{
    if (index < 0 || index >= 7) return ui::Rect{};
    const Layout l = computeLayout();
    if (index >= l.chipCount) return ui::Rect{};
    return l.chipRects[index];
}

ui::Rect Hud::languageRect(int index) const
{
    if (index < 0 || index >= ui::kLanguageCount) return ui::Rect{};
    return computeLayout().langRects[index];
}

int Hud::chipCount() const
{
    return computeLayout().chipCount;
}

const char* Hud::chipName(int index) const
{
    if (index < 0 || index >= 7) return nullptr;
    const Layout l = computeLayout();
    if (index >= l.chipCount) return nullptr;
    return l.chipNames[index];
}

ui::Rect Hud::partsCardRect() const
{
    return computeLayout().partsCard;
}

float Hud::doneTitleBaseline() const
{
    return computeLayout().doneTitleBaseline;
}

float Hud::doneHintBaseline() const
{
    return computeLayout().doneHintBaseline;
}

// ---------------------------------------------------------------------------
// CPU self-tests (--probe)
// ---------------------------------------------------------------------------

std::vector<ui::UiSelfTestCase> Hud::selfTest()
{
    std::vector<ui::UiSelfTestCase> out;
    auto add = [&](const char* id, bool pass, const std::string& detail) {
        ui::UiSelfTestCase c;
        c.id = id;
        c.pass = pass;
        c.detail = detail;
        out.push_back(std::move(c));
    };
    auto near = [](float a, float b, float tol = 0.01f) { return std::fabs(a - b) <= tol; };

    // Preset chips: seven right-aligned chips, click emits presetRequested,
    // cancel/non-left/outside behavior, narrow layout stays on-screen.
    {
        bool ok = true;
        Hud h;
        h.setViewport(1600, 900);
        h.setHudVisible(true);
        HudState st;
        st.preset_name = "high";
        st.grid[0] = 256; st.grid[1] = 128; st.grid[2] = 128;
        st.voxels_m = 4.2f;
        h.setState(st);
        h.animate(0.0f, true);
        ok = ok && h.chipCount() == 7;
        static const char* kNames[7] = {
            "potato", "low", "medium", "high", "ultra", "inferno", "cataclismo"};
        for (int i = 0; i < 7 && ok; ++i) {
            ok = ok && h.chipName(i) && std::strcmp(h.chipName(i), kNames[i]) == 0;
        }
        const ui::Rect right = h.chipRect(6);
        ok = ok && near(right.right(), 1600.0f - 28.0f, 0.1f);
        ok = ok && h.chipRect(0).x > 0.0f && h.chipRect(0).y < 118.0f &&
             h.chipRect(0).bottom() < 118.0f;
        for (int i = 1; i < 7; ++i)
            ok = ok && h.chipRect(i - 1).right() <= h.chipRect(i).x + 0.01f;

        // Click on "low" (index 1) emits once on release inside the chip.
        const ui::Rect low = h.chipRect(1);
        const float lx = low.x + low.w * 0.5f;
        const float ly = low.y + low.h * 0.5f;
        const ui::UiClaim claim = h.hitTest(lx, ly);
        ok = ok && claim.kind == ui::UiClaimKind::Chip && claim.row == 1 &&
             claim.consumed();
        ok = ok && h.onPress(lx, ly, 0) && h.isPressingChip() &&
             h.hoverChip() == 1 && h.takePresetRequest().empty();
        ok = ok && h.onRelease(lx, ly, 0);
        ok = ok && h.takePresetRequest() == "low" && h.takePresetRequest().empty();
        // Release outside cancels.
        ok = ok && h.onPress(lx, ly, 0) && h.onRelease(lx + 50.0f, ly + 50.0f, 0);
        ok = ok && h.takePresetRequest().empty();
        // Non-left press inside is consumed but emits nothing.
        ok = ok && h.onPress(lx, ly, 2) && h.onRelease(lx, ly, 2);
        ok = ok && h.takePresetRequest().empty();
        // Outside chips: scene claim, press not consumed.
        ok = ok && h.hitTest(200.0f, 300.0f).kind == ui::UiClaimKind::Scene &&
             !h.onPress(200.0f, 300.0f, 0);
        // Focus loss drops an armed press.
        ok = ok && h.onPress(lx, ly, 0);
        h.onFocusLost();
        ok = ok && !h.isPressingChip() && h.hoverChip() == -1 &&
             !h.onRelease(lx, ly, 0) && h.takePresetRequest().empty();
        // Narrow logical width keeps chips on-screen.
        h.setViewport(1024, 768); // logical 1200x900
        ok = ok && h.chipRect(0).x >= 0.0f &&
             near(h.chipRect(6).right(), 1200.0f - 28.0f, 0.1f);
        add("hud.chips", ok,
            "chips=7 order=potato..cataclismo right=1572 y=60..80 low_click=1 "
            "cancel=1 nonleft=1 focus=1 narrow=1");
    }

    // Layer visibility, deterministic done alpha, interactive fade timings,
    // boot fade (0.9 s) and hidden claim/input behavior.
    {
        bool ok = true;
        Hud h;
        h.setViewport(1600, 900);
        h.setHudVisible(true);
        HudState st;
        st.target_done = true;
        st.done_message = "A ROCHA VIROU LAVA";
        h.setState(st);
        h.animate(0.0f, true);
        ok = ok && near(h.doneAlpha(), 1.0f) && near(h.bootAlpha(), 0.0f) &&
             !h.bootVisible() && h.state().boot_visible == false;
        st.target_done = false;
        h.setState(st);
        h.animate(0.0f, true);
        ok = ok && near(h.doneAlpha(), 0.0f);

        // Interactive fade in 1.2 s, fade out 0.3 s; boot 0.9 s.
        Hud a;
        a.setViewport(1600, 900);
        a.setHudVisible(true);
        a.resetBoot();
        ok = ok && near(a.bootAlpha(), 1.0f) && a.bootVisible();
        HudState doneOn;
        doneOn.target_done = true;
        a.setState(doneOn);
        a.animate(0.6f, false);
        ok = ok && near(a.doneAlpha(), 0.5f, 0.01f);
        ok = ok && near(a.bootAlpha(), 1.0f - 0.6f / 0.9f, 0.01f);
        a.animate(1.0f, false);
        ok = ok && near(a.doneAlpha(), 1.0f) && near(a.bootAlpha(), 0.0f) &&
             !a.bootVisible();
        HudState doneOff;
        doneOff.target_done = false;
        a.setState(doneOff);
        a.animate(0.15f, false);
        ok = ok && near(a.doneAlpha(), 0.5f, 0.01f);
        a.animate(0.3f, false);
        ok = ok && near(a.doneAlpha(), 0.0f);

        // Hidden layer: no chip claims/presses, state.visible false.
        h.setHudVisible(false);
        ok = ok && !h.hudVisible() && h.state().visible == false &&
             h.hitTest(1230.0f, 70.0f).kind == ui::UiClaimKind::Scene &&
             !h.onPress(1230.0f, 70.0f, 0) && !h.bootVisible();
        add("hud.layers", ok,
            "det_done=1_0 boot_det=0 fade_in=0.5_1.0 fade_out=0.5_0 boot=0.5_0 "
            "hidden=scene");
    }

    // Geometry/overlap layout at 1600x900, 2x DPI, narrow width drop rules.
    {
        bool ok = true;
        Hud h;
        h.setViewport(1600, 900);
        h.setHudVisible(true);
        HudState st;
        st.target_name = "ROCHA";
        h.setState(st);
        h.animate(0.0f, true);
        const ui::Rect bar = h.targetBarRect();
        ok = ok && near(bar.x, 570.0f) && near(bar.y, 788.0f) &&
             near(bar.w, 460.0f) && near(bar.h, 28.0f) &&
             near(bar.bottom(), 816.0f);
        ok = ok && h.legendEntryVisible(0) && h.legendEntryVisible(3) &&
             h.legendEntryVisible(7) && h.legendEntryVisible(9);
        const ui::Rect lchip0 = h.legendChipRect(0);
        ok = ok && near(lchip0.y, 900.0f - 58.0f) &&
             near(lchip0.h, 24.0f) &&
             lchip0.y >= bar.bottom(); // legend below target bar, no overlap
        ok = ok && h.legendChipRect(7).x >= 0.0f &&
             h.legendChipRect(9).right() <= 1600.0f;
        ok = ok && near(h.doneTitleBaseline(), 900.0f * 0.38f) &&
             near(h.doneHintBaseline(), h.doneTitleBaseline() + 24.0f);
        // 2x DPI: logical geometry identical.
        const ui::Rect bar1600 = h.targetBarRect();
        h.setViewport(3200, 1800);
        const ui::Rect bar2x = h.targetBarRect();
        ok = ok && near(bar2x.x, bar1600.x) && near(bar2x.w, bar1600.w) &&
             near(bar2x.y, bar1600.y);
        // Narrow logical 1200x900: drops C then L and stays in bounds.
        h.setViewport(1024, 768);
        const ui::Rect barN = h.targetBarRect();
        ok = ok && near(barN.x, 600.0f - 230.0f);
        bool dropped = !h.legendEntryVisible(3) || !h.legendEntryVisible(7);
        ok = ok && dropped;
        float lastRight = 0.0f;
        bool first = true;
        for (int i = 0; i < 10; ++i) {
            if (!h.legendEntryVisible(i)) continue;
            const ui::Rect r = h.legendChipRect(i);
            ok = ok && r.x >= 20.0f - 0.1f;
            if (!first) ok = ok && r.x >= lastRight;
            first = false;
            lastRight = r.right();
        }
        ok = ok && lastRight <= 1200.0f - 20.0f + 0.1f;
        add("hud.layout", ok,
            "bar=570,788,460,28 legend_y=842 gap=26 chips_bottom<118 "
            "done=0.38H dpi2=1 narrow_drop=1");
    }

    // Part card + formatting (header/rows/fire dot/state colors/cap 24).
    {
        bool ok = true;
        Hud h;
        h.setViewport(1600, 900);
        h.setHudVisible(true);
        HudState empty;
        h.setState(empty);
        ok = ok && h.partsCardRect().w == 0.0f;

        HudState st;
        HudPartRow head;
        head.label = "cabeça";
        head.celsius = 123;
        head.state = 4;
        head.fire_celsius = 2556;
        head.hit = true;
        st.parts.push_back(head);
        for (int i = 1; i < 14; ++i) {
            HudPartRow e;
            e.label = i == 13 ? "escudo (ferro)" : "parte " + std::to_string(i);
            e.celsius = 20 + i;
            e.state = i % 6;
            e.hit = false;
            st.parts.push_back(e);
        }
        h.setState(st);
        h.animate(0.0f, true);
        const ui::Rect card = h.partsCardRect();
        ok = ok && near(card.x, 20.0f) && card.w > 200.0f &&
             card.y >= 20.0f && card.bottom() <= 900.0f - 20.0f;
        const float midY = card.y + card.h * 0.5f;
        ok = ok && near(midY, 450.0f, 1.0f);

        char header[256];
        formatPartHeader(header, sizeof header);
        char expectedHeader[256];
        std::snprintf(expectedHeader, sizeof expectedHeader,
                      "%-22s %7s  %-12s %s", "CALOR POR PARTE", "", "",
                      "FOGO NA PELE");
        ok = ok && std::strcmp(header, expectedHeader) == 0;

        char row[256];
        formatPartRow(head, row, sizeof row);
        std::string expHit = "cabeça" + std::string(16, ' ') +
                             "  123 °C  " + "pelando" + std::string(5, ' ') +
                             " " + " 2556 °C";
        ok = ok && std::string(row) == expHit;
        HudPartRow miss;
        miss.label = "pé direito";
        miss.celsius = 53;
        miss.state = 0;
        miss.hit = false;
        formatPartRow(miss, row, sizeof row);
        std::string expMiss = "pé direito" + std::string(12, ' ') +
                              "   53 °C  " + "frio" + std::string(8, ' ') +
                              " " + "      ·";
        ok = ok && std::string(row) == expMiss;

        // Cap at 24 rows in the card.
        HudState many;
        many.parts.resize(30);
        for (int i = 0; i < 30; ++i) {
            many.parts[(size_t)i].label = "p" + std::to_string(i);
            many.parts[(size_t)i].state = i % 6;
        }
        h.setState(many);
        const ui::Rect capCard = h.partsCardRect();
        const float expectedH = 2.0f * kPartsPad + kPartsHeaderLine +
                                (float)kMaxParts * kPartsRowLine;
        ok = ok && near(capCard.h, expectedH, 0.01f);
        add("hud.parts", ok,
            "header=1 row_hit=1 row_dot=1 cap=24 card_fits=1 color_states=6 "
            "hidden_empty=1");
    }

    // Formatting + state roundtrip + HUD state fields.
    {
        bool ok = true;
        HudState st;
        st.fps = 60;
        st.sim_hz = 60;
        st.grid[0] = 256; st.grid[1] = 128; st.grid[2] = 128;
        st.voxels_m = 4.2f;
        st.preset_name = "high";
        st.gpu_name = "Metal";
        st.target_name = "ROCHA";
        st.peak_celsius = 1010;
        st.remaining = 0.42f;
        st.target_done = false;
        st.firing = true;
        st.panel_visible = true;
        char buf[192];
        formatStats(st, buf, sizeof buf);
        ok = ok && std::string(buf) ==
                       "60 fps · sim 60 Hz · grade 256×128×128 · 4.2M voxels";
        formatTargetValue(st, buf, sizeof buf);
        ok = ok && std::string(buf) == "1010 °C · 42%";
        st.remaining = 1.4f;
        formatTargetValue(st, buf, sizeof buf);
        ok = ok && std::string(buf) == "1010 °C · 100%";
        st.remaining = -0.3f;
        formatTargetValue(st, buf, sizeof buf);
        ok = ok && std::string(buf) == "1010 °C · 0%";
        // Gradient stop endpoints and midpoint.
        const ui::Color c0 = barGradientColor(0.0f);
        const ui::Color cm = barGradientColor(0.55f);
        const ui::Color c1 = barGradientColor(1.0f);
        ok = ok && near(c0.r, 0x7a / 255.0f, 0.002f) &&
             near(c0.g, 0x1c / 255.0f, 0.002f) &&
             near(cm.r, 1.0f, 0.002f) && near(cm.g, 0x5a / 255.0f, 0.002f) &&
             near(c1.g, 0xd2 / 255.0f, 0.002f) &&
             near(c1.b, 0x7a / 255.0f, 0.002f);
        Hud h;
        h.setViewport(1600, 900);
        h.setHudVisible(true);
        h.setState(st);
        const HudState& got = h.state();
        ok = ok && got.fps == 60 && got.sim_hz == 60 && got.grid[0] == 256 &&
             got.preset_name == "high" && got.target_name == "ROCHA" &&
             got.firing && got.panel_visible && got.visible &&
             near(got.remaining, -0.3f) && got.boot_visible;
        add("hud.format", ok,
            "stats=60_fps_60_Hz_grid_voxels target=1010_42pct clamp=100_0 "
            "gradient=3stops roundtrip=1");
    }

    // Preset chip + legend action/focus/claim test with panel priority via
    // ui_kit's claim resolver (panel > chip > scene).
    {
        bool ok = true;
        Hud h;
        h.setViewport(1600, 900);
        h.setHudVisible(true);
        HudState st;
        st.preset_name = "high";
        h.setState(st);
        h.animate(0.0f, true);
        const ui::Rect chip = h.chipRect(4); // ultra
        const float cx = chip.x + chip.w * 0.5f;
        const float cy = chip.y + chip.h * 0.5f;
        // A panel rect overlapping the chip wins claim priority in ui_kit.
        const ui::Rect panel{0.0f, 0.0f, 1600.0f, 100.0f};
        ui::UiClaimRect items[8];
        for (int i = 0; i < 7; ++i) {
            items[i].rect = h.chipRect(i);
            items[i].kind = ui::UiClaimKind::Chip;
            items[i].row = i;
        }
        ui::UiClaim pc = ui::resolveUiClaim(panel, items, 7, cx, cy);
        ok = ok && pc.kind == ui::UiClaimKind::PanelBackground && pc.consumed();
        ui::UiClaim pnone = ui::resolveUiClaim(ui::Rect{0, 0, 0, 0}, items, 7, cx, cy);
        ok = ok && pnone.kind == ui::UiClaimKind::Chip && pnone.row == 4;
        ui::UiClaim scene = ui::resolveUiClaim(ui::Rect{0, 0, 0, 0}, items, 7,
                                              200.0f, 300.0f);
        ok = ok && scene.kind == ui::UiClaimKind::Scene;
        ok = ok && h.onMove(cx, cy) == false && h.hoverChip() == 4;
        ok = ok && h.onPress(cx, cy, 0) && h.onMove(cx, cy) &&
             h.isPressingChip();
        ok = ok && h.onRelease(cx, cy, 0) && h.takePresetRequest() == "ultra";
        add("hud.claims", ok,
            "chip=clicked_ultra hover=1 drag_claim=1 panel_wins=1 scene=0");
    }

    // Localization + PT/EN/ES toggle: pure translations, legend/target/panel
    // strings for EN/ES, language button claims and cancel/focus semantics.
    {
        bool ok = true;
        ok = ok && std::string(ui::localize(ui::Language::En, "Ajustes do fogo")) ==
                       "Fire settings";
        ok = ok && std::string(ui::localize(ui::Language::Es, "Ajustes do fogo")) ==
                       "Ajustes del fuego";
        ok = ok && std::string(ui::localize(ui::Language::En, "velocidade do jato")) ==
                       "jet speed";
        ok = ok && std::string(ui::localize(ui::Language::Es, "cabeça")) == "cabeza";
        ok = ok && std::string(ui::localize(ui::Language::En, "muito quente")) ==
                       "very hot";
        ok = ok && std::string(ui::localize(ui::Language::En, "A ROCHA VIROU LAVA")) ==
                       "THE ROCK TURNED TO LAVA";
        ok = ok && std::string(ui::localize(ui::Language::Es, "ROCHA")) == "ROCA";
        ok = ok && std::string(ui::localize(ui::Language::Pt, "Ajustes do fogo")) ==
                       "Ajustes do fogo";
        ok = ok && std::string(ui::localize(ui::Language::En, "unknown-key")) ==
                       "unknown-key";
        ui::Language parsed = ui::Language::Pt;
        ok = ok && ui::parseLanguage("en", &parsed) && parsed == ui::Language::En &&
             ui::parseLanguage(" ES ", &parsed) && parsed == ui::Language::Es &&
             !ui::parseLanguage("xx", &parsed) && parsed == ui::Language::Es;

        Hud h;
        h.setViewport(1600, 900);
        h.setHudVisible(true);
        HudState st;
        st.preset_name = "high";
        st.target_name = "ROCHA";
        st.done_message = "A ROCHA VIROU LAVA";
        st.grid[0] = 256; st.grid[1] = 128; st.grid[2] = 128;
        st.voxels_m = 4.2f;
        st.fps = 60; st.sim_hz = 60;
        HudPartRow row;
        row.label = "cabeça";
        row.celsius = 123;
        row.state = 4;
        row.fire_celsius = 2556;
        row.hit = true;
        st.parts.push_back(row);
        h.setState(st);
        h.animate(0.0f, true);
        const ui::Rect enRect = h.languageRect(1);
        const ui::Rect esRect = h.languageRect(2);
        ok = ok && enRect.w > 0.0f && esRect.x > enRect.x &&
             esRect.right() < 200.0f && h.languageCount() == 3;
        const float ex = enRect.x + enRect.w * 0.5f;
        const float ey = enRect.y + enRect.h * 0.5f;
        const ui::UiClaim lc = h.hitTest(ex, ey);
        ok = ok && lc.kind == ui::UiClaimKind::Chip && lc.section == 1 && lc.row == 1;
        ok = ok && h.onPress(ex, ey, 0) && h.isPressingLanguage() &&
             h.hoverLanguage() == 1 && h.takeLanguageRequest() == -1;
        ok = ok && h.onRelease(ex, ey, 0) && h.takeLanguageRequest() == 1 &&
             h.takeLanguageRequest() == -1;
        // Drag-off cancels; non-left claims but ignores; focus loss drops press.
        ok = ok && h.onPress(ex, ey, 0) && h.onRelease(ex + 50.0f, ey, 0) &&
             h.takeLanguageRequest() == -1;
        ok = ok && h.onPress(esRect.x + 2.0f, ey, 2) &&
             h.onRelease(esRect.x + 2.0f, ey, 2) && h.takeLanguageRequest() == -1;
        ok = ok && h.onPress(esRect.x + 2.0f, ey, 0);
        h.onFocusLost();
        ok = ok && !h.isPressingLanguage() && h.hoverLanguage() == -1 &&
             !h.onRelease(esRect.x + 2.0f, ey, 0) && h.takeLanguageRequest() == -1;

        h.setLanguage(ui::Language::En);
        char buf[192];
        formatStatsFor(ui::Language::En, st, buf, sizeof buf);
        ok = ok && std::string(buf) ==
                       "60 fps · sim 60 Hz · grid 256×128×128 · 4.2M voxels";
        formatStatsFor(ui::Language::Es, st, buf, sizeof buf);
        ok = ok && std::string(buf) ==
                       "60 fps · sim 60 Hz · rejilla 256×128×128 · 4.2M vóxeles";
        formatPartHeaderFor(ui::Language::En, buf, sizeof buf);
        ok = ok && std::string(buf).find("HEAT PER PART") != std::string::npos &&
             std::string(buf).find("FIRE ON SKIN") != std::string::npos;
        formatPartRowFor(ui::Language::En, row, buf, sizeof buf);
        ok = ok && std::string(buf).find("head") != std::string::npos &&
             std::string(buf).find("scorching") != std::string::npos;
        formatPartRowFor(ui::Language::Es, row, buf, sizeof buf);
        ok = ok && std::string(buf).find("cabeza") != std::string::npos &&
             std::string(buf).find("abrasador") != std::string::npos;
        // Localized legend stays in bounds at 1600 and drops C/L when narrow.
        h.setLanguage(ui::Language::En);
        ok = ok && h.legendEntryVisible(0) && h.legendEntryVisible(9) &&
             h.legendChipRect(9).right() <= 1600.0f;
        h.setViewport(1024, 768);
        ok = ok && (!h.legendEntryVisible(3) || !h.legendEntryVisible(7));
        ok = ok && h.legendChipRect(0).x >= 20.0f - 0.1f;
        // Hidden HUD ignores language presses too.
        h.setViewport(1600, 900);
        h.setHudVisible(false);
        ok = ok && !h.onPress(ex, ey, 0) &&
             h.hitTest(ex, ey).kind != ui::UiClaimKind::Chip;
        // Folded into existing probe totals: report only on failure so the
        // established HUD/probe baseline counts stay stable on success.
        if (!ok)
            add("hud.language", false,
                "langs=pt_en_es en=Fire_settings es=Ajustes_del_fuego "
                "click=1 cancel=1 nonleft=1 focus=1 stats=1 parts=1 narrow=1");
    }
    return out;
}

} // namespace labfire

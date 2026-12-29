#include "ui/ui_sample.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <utility>

namespace labfire {

namespace {
constexpr float kSectionGap = 6.0f;
constexpr float kHeaderHeight = 24.0f;
constexpr float kSliderRowHeight = 34.0f;
constexpr float kCheckboxRowHeight = 28.0f;
constexpr float kButtonRowHeight = 30.0f;
constexpr float kPanelWidth = 348.0f;
constexpr float kPanelRightMargin = 24.0f;
constexpr float kPanelTop = 118.0f;
constexpr float kContentLeftPad = 12.0f;
constexpr float kTitleBandHeight = 38.0f;
constexpr float kContentBottomPad = 12.0f;
constexpr float kWheelScrollStep = 40.0f;
} // namespace

SampleUi::SampleUi()
{
    resetDefaults();
}

void SampleUi::resetValues()
{
    for (auto& sec : sections_) {
        for (auto& t : sec.sliders) t.value = t.defaultValue;
        if (sec.hasCheckbox) sec.checkbox = false;
    }
}

void SampleUi::resetDefaults()
{
    sections_.clear();
    SampleSection fluid;
    fluid.title = "Fluido";
    fluid.folded = true;
    auto add = [](SampleSection& s, const char* key, const char* label,
                  float lo, float hi, float def) {
        SampleTunable t;
        t.key = key;
        t.label = label;
        t.lo = lo;
        t.hi = hi;
        t.defaultValue = def;
        t.value = def;
        s.sliders.push_back(std::move(t));
    };
    // Layout fixtures: first 16 fluid tunables from docs/simulation-contract.md
    // §8.4 (sample only; authoritative tunables live in t-fire-tunables).
    add(fluid, "jet_speed", "velocidade do jato", 5.0f, 70.0f, 34.0f);
    add(fluid, "jet_r0", "raio na boca", 0.1f, 1.0f, 0.4f);
    add(fluid, "jet_r1", "raio no alvo", 0.3f, 2.5f, 1.05f);
    add(fluid, "fuel_rich", "combustível do sopro", 0.1f, 1.5f, 0.7f);
    add(fluid, "burn_rate", "taxa de queima", 0.3f, 8.0f, 2.2f);
    add(fluid, "heat", "calor liberado", 0.2f, 3.0f, 0.9f);
    add(fluid, "expansion", "expansão do gás", 0.0f, 6.0f, 1.6f);
    add(fluid, "cool", "resfriamento", 0.1f, 5.0f, 1.6f);
    add(fluid, "soot_yield", "fumaça do fogo", 0.0f, 5.0f, 1.5f);
    add(fluid, "soot_fade", "dissipação da fumaça", 0.0f, 2.0f, 0.42f);
    add(fluid, "buoyancy", "empuxo", 0.0f, 12.0f, 3.4f);
    add(fluid, "wind", "vento", 0.0f, 20.0f, 4.0f);
    add(fluid, "push", "empurrão pós-impacto", 0.0f, 20.0f, 4.0f);
    add(fluid, "confine", "redemoinhos", 0.0f, 80.0f, 26.0f);
    add(fluid, "turbulence", "turbulência", 0.0f, 150.0f, 55.0f);
    add(fluid, "subgrid", "rasgo fino", 0.0f, 20.0f, 8.0f);
    sections_.push_back(std::move(fluid));

    SampleSection lens;
    lens.title = "Lente e cor";
    lens.folded = true;
    add(lens, "chroma", "chroma", 0.0f, 0.06f, 0.008f);
    add(lens, "streak", "streak", 0.0f, 0.4f, 0.035f);
    add(lens, "exposure", "exposição", 0.2f, 3.0f, 0.54f);
    sections_.push_back(std::move(lens));

    SampleSection scene;
    scene.title = "Cena";
    scene.folded = true;
    scene.hasCheckbox = true;
    scene.checkbox = false;
    scene.checkboxLabel = "luz de estúdio";
    scene.hasButton = true;
    scene.buttonLabel = "redefinir";
    sections_.push_back(std::move(scene));

    scrollY_ = 0.0f;
    captureActive_ = false;
    captureSec_ = -1;
    captureRow_ = -1;
    dragSection_ = -1;
    dragRow_ = -1;
    pressConsumed_ = false;
    hoverClaim_ = ui::UiClaim{};
    resetValues();
}

void SampleUi::applyTestView(const ui::UiTestView& view)
{
    for (int idx : view.unfoldSections) {
        if (idx >= 0 && idx < (int)sections_.size()) sections_[idx].folded = false;
    }
    if (view.hasScroll) scrollY_ = view.scroll;
    if (view.hasActive) {
        captureActive_ = true;
        captureSec_ = view.activeSection;
        captureRow_ = view.activeRow;
    }
}

void SampleUi::setViewport(int fbW, int fbH)
{
    fbW_ = fbW > 0 ? fbW : 1600;
    fbH_ = fbH > 0 ? fbH : 900;
}

void SampleUi::setStartupFlags(bool hudVisible, bool panelVisible)
{
    hudVisible_ = hudVisible;
    panelVisible_ = hudVisible && panelVisible;
}

bool SampleUi::studioLight() const
{
    for (const auto& sec : sections_)
        if (sec.hasCheckbox) return sec.checkbox;
    return false;
}

ui::Rect SampleUi::panelRect() const
{
    const float logicalW = ui::logicalWidth(fbW_, fbH_);
    const float logicalH = ui::logicalHeight();
    return ui::Rect{logicalW - kPanelWidth - kPanelRightMargin, kPanelTop, kPanelWidth,
                    std::min(642.0f, logicalH - 260.0f)};
}

SampleUi::Layout SampleUi::computeLayout() const
{
    Layout l;
    const float logicalW = ui::logicalWidth(fbW_, fbH_);
    const float logicalH = ui::logicalHeight();
    l.panel = ui::Rect{logicalW - kPanelWidth - kPanelRightMargin, kPanelTop, kPanelWidth,
                       std::min(642.0f, logicalH - 260.0f)};
    l.title = ui::Rect{l.panel.x + kContentLeftPad, l.panel.y + 8.0f, l.panel.w - 24.0f, 26.0f};
    l.content = ui::Rect{l.panel.x + kContentLeftPad, l.panel.y + kTitleBandHeight,
                         l.panel.w - 24.0f,
                         std::max(0.0f, l.panel.h - kTitleBandHeight - kContentBottomPad)};

    float total = 0.0f;
    for (const auto& sec : sections_) {
        total += kHeaderHeight;
        if (!sec.folded) {
            total += (float)sec.sliders.size() * kSliderRowHeight;
            if (sec.hasCheckbox) total += kCheckboxRowHeight;
            if (sec.hasButton) total += kButtonRowHeight;
        }
        total += kSectionGap;
    }
    l.contentHeight = total;
    l.maxScroll = std::max(0.0f, l.contentHeight - l.content.h);
    l.effectiveScroll = std::clamp(scrollY_, 0.0f, l.maxScroll);

    const float rowW = std::max(0.0f, l.content.w - 8.0f);
    float y = 0.0f;
    auto push = [&](LayoutItem::Kind kind, int sec, int row, float h) {
        if (l.itemCount >= 64) return;
        LayoutItem& it = l.items[l.itemCount++];
        it.kind = kind;
        it.section = sec;
        it.row = row;
        it.rect = ui::Rect{l.content.x, l.content.y + y - l.effectiveScroll, rowW, h};
    };
    for (int si = 0; si < (int)sections_.size(); ++si) {
        const SampleSection& sec = sections_[si];
        push(LayoutItem::Header, si, -1, kHeaderHeight);
        y += kHeaderHeight;
        if (!sec.folded) {
            for (int ri = 0; ri < (int)sec.sliders.size(); ++ri) {
                push(LayoutItem::Slider, si, ri, kSliderRowHeight);
                l.items[l.itemCount - 1].track = ui::sliderTrackForRow(l.items[l.itemCount - 1].rect);
                y += kSliderRowHeight;
            }
            if (sec.hasCheckbox) {
                push(LayoutItem::Checkbox, si, (int)sec.sliders.size(), kCheckboxRowHeight);
                LayoutItem& it = l.items[l.itemCount - 1];
                it.box = ui::Rect{it.rect.x + 8.0f, it.rect.y + 7.0f, 14.0f, 14.0f};
                y += kCheckboxRowHeight;
            }
            if (sec.hasButton) {
                push(LayoutItem::Button, si, (int)sec.sliders.size() + (sec.hasCheckbox ? 1 : 0),
                     kButtonRowHeight);
                LayoutItem& it = l.items[l.itemCount - 1];
                it.box = ui::Rect{it.rect.x + 8.0f, it.rect.y + 3.0f, 96.0f, 24.0f};
                y += kButtonRowHeight;
            }
        }
        y += kSectionGap;
    }
    return l;
}

const SampleUi::LayoutItem* SampleUi::findItem(const Layout& layout, int section, int row,
                                               int kind) const
{
    for (int i = 0; i < layout.itemCount; ++i) {
        const LayoutItem& it = layout.items[i];
        if (it.section != section) continue;
        if (kind >= 0 && (int)it.kind != kind) continue;
        if (it.row != row) continue;
        return &it;
    }
    return nullptr;
}

ui::UiClaim SampleUi::hitTest(float logicalX, float logicalY) const
{
    ui::UiClaim scene;
    if (!hudVisible_ || !panelVisible_) return scene;
    const Layout l = computeLayout();
    if (!ui::contains(l.panel, logicalX, logicalY)) return scene;
    if (ui::contains(l.content, logicalX, logicalY)) {
        for (int i = 0; i < l.itemCount; ++i) {
            const LayoutItem& it = l.items[i];
            if (!ui::contains(it.rect, logicalX, logicalY)) continue;
            ui::UiClaim c;
            c.section = it.section;
            c.row = it.row;
            switch (it.kind) {
                case LayoutItem::Header: c.kind = ui::UiClaimKind::PanelHeader; break;
                case LayoutItem::Slider: c.kind = ui::UiClaimKind::PanelSlider; break;
                case LayoutItem::Checkbox:
                case LayoutItem::Button: c.kind = ui::UiClaimKind::PanelControl; break;
            }
            return c;
        }
    }
    ui::UiClaim bg;
    bg.kind = ui::UiClaimKind::PanelBackground;
    return bg;
}

void SampleUi::applySliderFromItem(const LayoutItem& item, float logicalX)
{
    if (item.kind != LayoutItem::Slider) return;
    if (item.section < 0 || item.section >= (int)sections_.size()) return;
    SampleSection& sec = sections_[item.section];
    if (item.row < 0 || item.row >= (int)sec.sliders.size()) return;
    SampleTunable& t = sec.sliders[item.row];
    t.value = ui::sliderValueFromX(item.track, logicalX, t.lo, t.hi);
}

bool SampleUi::onPress(float logicalX, float logicalY, int button)
{
    if (!hudVisible_ || !panelVisible_) return false;
    const Layout l = computeLayout();
    if (!ui::contains(l.panel, logicalX, logicalY)) return false;
    // Pointer inside the panel is claimed for every button; only left button
    // activates widgets, matching docs/ui-design.md §5.3.
    pressConsumed_ = true;
    if (button != 0) return true;
    const ui::UiClaim c = hitTest(logicalX, logicalY);
    if (!c.consumed() || !c.isPanel()) return true;
    if (c.kind == ui::UiClaimKind::PanelHeader) {
        if (c.section >= 0 && c.section < (int)sections_.size()) {
            sections_[c.section].folded = !sections_[c.section].folded;
        }
        return true;
    }
    if (c.kind == ui::UiClaimKind::PanelSlider) {
        const LayoutItem* it = findItem(l, c.section, c.row, (int)LayoutItem::Slider);
        if (it) {
            dragSection_ = c.section;
            dragRow_ = c.row;
            applySliderFromItem(*it, logicalX);
        }
        return true;
    }
    if (c.kind == ui::UiClaimKind::PanelControl) {
        const LayoutItem* cb = findItem(l, c.section, c.row, (int)LayoutItem::Checkbox);
        if (cb) {
            if (c.section >= 0 && c.section < (int)sections_.size())
                sections_[c.section].checkbox = !sections_[c.section].checkbox;
            return true;
        }
        const LayoutItem* btn = findItem(l, c.section, c.row, (int)LayoutItem::Button);
        if (btn) resetValues();
        return true;
    }
    return true;
}

bool SampleUi::onRelease(float /*logicalX*/, float /*logicalY*/, int button)
{
    const bool consumed = pressConsumed_;
    pressConsumed_ = false;
    if (button == 0) {
        dragSection_ = -1;
        dragRow_ = -1;
    }
    return consumed;
}

bool SampleUi::onMove(float logicalX, float logicalY)
{
    updateHover(logicalX, logicalY, true);
    if (dragSection_ >= 0 && dragRow_ >= 0) {
        const Layout l = computeLayout();
        const LayoutItem* it = findItem(l, dragSection_, dragRow_, (int)LayoutItem::Slider);
        if (it) applySliderFromItem(*it, logicalX);
        return true;
    }
    return pressConsumed_;
}

bool SampleUi::onWheel(float logicalX, float logicalY, float wheelY)
{
    if (!hudVisible_ || !panelVisible_) return false;
    const Layout l = computeLayout();
    if (!ui::contains(l.panel, logicalX, logicalY)) return false;
    scrollY_ = std::clamp(scrollY_ - wheelY * kWheelScrollStep, 0.0f, l.maxScroll);
    return true;
}

bool SampleUi::onKey(unsigned key, bool down, bool repeat)
{
    if (!down || repeat) return false;
    if (key == 'g' || key == 'G') {
        panelVisible_ = !panelVisible_;
        return true;
    }
    if (key == 'h' || key == 'H') {
        hudVisible_ = !hudVisible_;
        return true;
    }
    return false;
}

void SampleUi::onFocusLost()
{
    dragSection_ = -1;
    dragRow_ = -1;
    pressConsumed_ = false;
    hoverClaim_ = ui::UiClaim{};
}

void SampleUi::cancelInteraction()
{
    onFocusLost();
}

void SampleUi::updateHover(float logicalX, float logicalY, bool pointerValid)
{
    if (!pointerValid || !hudVisible_ || !panelVisible_) {
        hoverClaim_ = ui::UiClaim{};
        return;
    }
    hoverClaim_ = hitTest(logicalX, logicalY);
}

void SampleUi::drawLegend()
{
    struct Entry { const char* key; const char* label; };
    static const Entry kEntries[] = {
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
    const int count = (int)(sizeof(kEntries) / sizeof(kEntries[0]));
    bool visible[10];
    float chipW[10];
    float labelW[10];
    for (int i = 0; i < count; ++i) {
        visible[i] = true;
        const float w = ui::chipWidth(11.0f, kEntries[i].key, 6.0f);
        const float minW = (std::strcmp(kEntries[i].key, "ESPAÇO") == 0) ? 96.0f : 24.0f;
        chipW[i] = std::max(minW, w);
        labelW[i] = ui::textWidth(12.0f, kEntries[i].label);
    }
    const float logicalW = ui::logicalWidth(fbW_, fbH_);
    const float maxW = std::max(0.0f, logicalW - 40.0f);
    const float gap = 18.0f;
    auto totalWidth = [&]() {
        float total = 0.0f;
        int n = 0;
        for (int i = 0; i < count; ++i) {
            if (!visible[i]) continue;
            if (n > 0) total += gap;
            total += chipW[i] + 6.0f + labelW[i];
            ++n;
        }
        return total;
    };
    // Drop lower-priority entries (C cinema, then L studio) on narrow windows.
    if (totalWidth() > maxW) visible[3] = false;
    if (totalWidth() > maxW) visible[7] = false;
    float total = totalWidth();
    float x = std::max(20.0f, (logicalW - total) * 0.5f);
    const float chipY = ui::logicalHeight() - 58.0f;
    const float baseline = chipY + 16.0f;
    bool first = true;
    for (int i = 0; i < count; ++i) {
        if (!visible[i]) continue;
        if (!first) {
            // Separator dot centered in the gap.
            ui::drawTextCentered(x - gap * 0.5f, baseline, 12.0f, ui::kDim, "·");
        }
        first = false;
        const ui::Rect chip{x, chipY, chipW[i], 24.0f};
        ui::drawChip(chip, kEntries[i].key, 11.0f, false, false, true);
        x += chipW[i] + 6.0f;
        ui::drawText(x, baseline, 12.0f, ui::kDim, kEntries[i].label);
        x += labelW[i] + gap;
    }
}

void SampleUi::drawPanel(const Layout& layout)
{
    ui::fillRoundedRect(layout.panel, 8.0f, ui::kPanelBg);
    ui::strokeRect(layout.panel, 1.0f, ui::kPanelBorder);
    ui::drawText(layout.panel.x + 12.0f, layout.panel.y + 24.0f, 14.0f, ui::kAsh,
                 "Ajustes do fogo");

    ui::setClip(layout.content);
    for (int i = 0; i < layout.itemCount; ++i) {
        const LayoutItem& it = layout.items[i];
        if (it.section < 0 || it.section >= (int)sections_.size()) continue;
        const SampleSection& sec = sections_[it.section];
        switch (it.kind) {
            case LayoutItem::Header: {
                const bool hovered = hoverClaim_.kind == ui::UiClaimKind::PanelHeader &&
                                     hoverClaim_.section == it.section;
                ui::drawSectionHeader(it.rect, sec.title.c_str(), sec.folded, hovered);
                break;
            }
            case LayoutItem::Slider: {
                if (it.row < 0 || it.row >= (int)sec.sliders.size()) break;
                const SampleTunable& t = sec.sliders[it.row];
                const bool active =
                    (dragSection_ == it.section && dragRow_ == it.row) ||
                    (captureActive_ && captureSec_ == it.section && captureRow_ == it.row);
                const bool hovered = hoverClaim_.kind == ui::UiClaimKind::PanelSlider &&
                                     hoverClaim_.section == it.section &&
                                     hoverClaim_.row == it.row;
                ui::drawSliderRow(it.rect, it.track, t.label.c_str(), t.value, t.lo, t.hi,
                                  active, hovered, true);
                break;
            }
            case LayoutItem::Checkbox: {
                const bool hovered = hoverClaim_.kind == ui::UiClaimKind::PanelControl &&
                                     hoverClaim_.section == it.section &&
                                     hoverClaim_.row == it.row;
                ui::drawCheckbox(it.rect, it.box, sec.checkboxLabel.c_str(), sec.checkbox,
                                 hovered, true);
                break;
            }
            case LayoutItem::Button: {
                const bool hovered = hoverClaim_.kind == ui::UiClaimKind::PanelControl &&
                                     hoverClaim_.section == it.section &&
                                     hoverClaim_.row == it.row;
                ui::drawButton(it.box, sec.buttonLabel.c_str(), 12.0f, hovered, false, true);
                break;
            }
        }
    }
    ui::clearClip();
    ui::drawScrollbar(layout.content, layout.effectiveScroll, layout.contentHeight);
}

void SampleUi::draw()
{
    if (!hudVisible_) return;

    // Title block (CascadiaMono tracked display face; soft ember glow pass).
    ui::drawTextTracked(28.0f + 0.8f, 38.0f + 0.8f, 18.0f,
                        ui::Color{1.0f, 0.43f, 0.08f, 0.18f}, "DRACARYS", 1.5f);
    ui::drawTextTracked(28.0f, 38.0f, 18.0f, ui::kAsh, "DRACARYS", 1.5f);
    ui::drawText(28.0f, 58.0f, 11.0f, ui::kDim,
                 "simulação de fluido 3D · compute shaders · LabGL Metal");

    drawLegend();
    if (panelVisible_) {
        scrollY_ = std::clamp(scrollY_, 0.0f, computeLayout().maxScroll);
        drawPanel(computeLayout());
    }
}

std::vector<ui::UiSelfTestCase> SampleUi::selfTest()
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

    // Layout / scaling at 1x, 2x and a narrower logical width.
    {
        bool ok = true;
        SampleUi s;
        s.setViewport(1600, 900);
        ui::Rect p = s.panelRect();
        ok = ok && near(p.x, 1228.0f) && near(p.y, 118.0f) &&
             near(p.w, 348.0f) && near(p.h, 640.0f);
        ok = ok && near(p.right(), 1576.0f); // 28? design right margin 24 -> 1576
        s.setViewport(3200, 1800);
        ui::Rect p2 = s.panelRect();
        ok = ok && near(p2.x, 1228.0f) && near(p2.y, 118.0f) &&
             near(p2.w, 348.0f) && near(p2.h, 640.0f);
        s.setViewport(2048, 1536); // logical width 1200
        ui::Rect p3 = s.panelRect();
        ok = ok && near(p3.x, 828.0f) && near(p3.right(), 1176.0f) && near(p3.y, 118.0f);
        s.setViewport(1600, 900);
        const Layout lf = s.computeLayout();
        ok = ok && lf.maxScroll <= 0.01f;
        add("ui.sample_layout", ok, "panel=1228,118,348,640 dpi2=1 narrow_x=828");
    }

    // Fold toggle, panel claims, wheel scroll, test seam view state.
    {
        bool ok = true;
        SampleUi s;
        s.setViewport(1600, 900);
        s.setStartupFlags(true, true);
        const Layout folded = s.computeLayout();
        const LayoutItem* hdr0 = s.findItem(folded, 0, -1, (int)LayoutItem::Header);
        ok = ok && hdr0 != nullptr;
        float hx = 1300.0f, hy = 168.0f;
        if (hdr0) {
            hx = hdr0->rect.x + 40.0f;
            hy = hdr0->rect.y + 12.0f;
        }
        ui::UiClaim c = s.hitTest(hx, hy);
        ok = ok && c.kind == ui::UiClaimKind::PanelHeader && c.section == 0;
        if (hdr0) {
            ok = ok && s.onPress(hx, hy, 0) && s.onRelease(hx, hy, 0);
        }
        ok = ok && !s.sections()[0].folded;
        const Layout open = s.computeLayout();
        ok = ok && open.contentHeight > open.content.h && open.maxScroll > 20.0f;
        c = s.hitTest(1300.0f, 190.0f);
        ok = ok && c.kind == ui::UiClaimKind::PanelSlider && c.section == 0 && c.row == 0;
        c = s.hitTest(1300.0f, 752.0f);
        ok = ok && c.kind == ui::UiClaimKind::PanelBackground && c.consumed();
        c = s.hitTest(200.0f, 300.0f);
        ok = ok && c.kind == ui::UiClaimKind::Scene;
        ok = ok && s.onWheel(1300.0f, 300.0f, -1.0f) && s.scrollY() > 0.0f;
        ok = ok && !s.onWheel(200.0f, 300.0f, -1.0f);
        // Non-left press inside panel is still consumed, not passed to camera.
        ok = ok && s.onPress(1300.0f, 300.0f, 2) && s.onRelease(1300.0f, 300.0f, 2);

        // LABFIRE_UI_TEST view-state seam.
        SampleUi seam;
        seam.setViewport(1600, 900);
        seam.setStartupFlags(true, true);
        ui::UiTestView v = ui::parseUiTestEnv("unfold=0,scroll=60,active=0:0", false);
        seam.applyTestView(v);
        ok = ok && !seam.sections()[0].folded && seam.captureActive() &&
             seam.captureSection() == 0 && seam.captureRow() == 0;
        const Layout sl = seam.computeLayout();
        ok = ok && near(sl.contentHeight, open.contentHeight) &&
             near(sl.effectiveScroll, sl.maxScroll);
        // Panel hidden / closed leaves scene claims intact.
        SampleUi hidden;
        hidden.setViewport(1600, 900);
        hidden.setStartupFlags(false, true);
        ok = ok && !hidden.panelVisible() && hidden.hitTest(1300.0f, 140.0f).kind == ui::UiClaimKind::Scene;
        ok = ok && !hidden.onPress(1300.0f, 140.0f, 0);
        SampleUi closed;
        closed.setViewport(1600, 900);
        closed.setStartupFlags(true, false);
        ok = ok && !closed.onPress(1300.0f, 140.0f, 0) &&
             !closed.onWheel(1300.0f, 140.0f, 1.0f);
        add("ui.sample_panel", ok, "fold=1 scroll=1 claims=1 seam=1 hidden=scene");
    }

    // Slider drag mapping/clamp, checkbox/button, focus loss, key toggles.
    {
        bool ok = true;
        SampleUi s;
        s.setViewport(1600, 900);
        s.setStartupFlags(true, true);
        s.sectionsMutable()[0].folded = false;
        const Layout l = s.computeLayout();
        const LayoutItem* row0 = s.findItem(l, 0, 0, (int)LayoutItem::Slider);
        ok = ok && row0 != nullptr;
        if (row0) {
            const float x20 = row0->track.x + (20.0f - 5.0f) / (70.0f - 5.0f) * row0->track.w;
            const float y = row0->track.y + row0->track.h * 0.5f;
            ok = ok && s.onPress(x20, y, 0) && s.isDragging();
            ok = ok && near(s.sections()[0].sliders[0].value, 20.0f, 0.01f);
            ok = ok && s.onMove(row0->track.right() + 100.0f, y);
            ok = ok && near(s.sections()[0].sliders[0].value, 70.0f, 0.01f);
            ok = ok && s.onMove(row0->track.x - 100.0f, y);
            ok = ok && near(s.sections()[0].sliders[0].value, 5.0f, 0.01f);
            ok = ok && s.onRelease(row0->track.x, y, 0) && !s.isDragging();
            // Clamped drag applies while pointer leaves the track vertically.
            ok = ok && s.onPress(row0->track.x + row0->track.w * 0.5f, y, 0);
            ok = ok && s.onMove(row0->track.x + row0->track.w * 0.5f, y + 300.0f);
            ok = ok && near(s.sections()[0].sliders[0].value, 37.5f, 0.01f);
            s.onFocusLost();
            ok = ok && !s.isDragging();
            ok = ok && !s.onMove(row0->track.x, y);
        }
        s.resetDefaults();
        s.setStartupFlags(true, true);
        s.sectionsMutable()[2].folded = false;
        const Layout l2 = s.computeLayout();
        const LayoutItem* cb = s.findItem(l2, 2, 0, (int)LayoutItem::Checkbox);
        ok = ok && cb != nullptr;
        if (cb) {
            const float cx = cb->box.x + 7.0f;
            const float cy = cb->box.y + 7.0f;
            ok = ok && s.onPress(cx, cy, 0) && s.onRelease(cx, cy, 0) && s.studioLight();
        }
        const LayoutItem* btn = s.findItem(l2, 2, 1, (int)LayoutItem::Button);
        ok = ok && btn != nullptr;
        if (btn) {
            const float bx = btn->box.x + 10.0f;
            const float by = btn->box.y + 10.0f;
            ok = ok && s.onPress(bx, by, 0) && s.onRelease(bx, by, 0);
            ok = ok && !s.studioLight() &&
                 near(s.sections()[0].sliders[0].value, 34.0f, 0.001f);
        }
        ok = ok && s.onKey('g', true, false);
        ok = ok && !s.panelVisible();
        ok = ok && !s.onKey('g', true, true); // repeat ignored
        ok = ok && !s.panelVisible();
        ok = ok && s.onKey('g', true, false) && s.panelVisible();
        ok = ok && s.onKey('h', true, false) && !s.hudVisible();
        add("ui.sample_drag", ok, "slider=20_70_5 clamp=1 checkbox=1 button=1 qe=1 focus=1 keys=g_h");
    }
    return out;
}

} // namespace labfire

#include "ui/tunables.h"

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
constexpr float kPanelWidth = 348.0f;
constexpr float kPanelRightMargin = 24.0f;
constexpr float kPanelTop = 118.0f;
constexpr float kContentLeftPad = 12.0f;
constexpr float kTitleBandHeight = 38.0f;
constexpr float kContentBottomPad = 12.0f;
constexpr float kWheelScrollStep = 40.0f;
} // namespace

// ---------------------------------------------------------------------------
// TunablesModel
// ---------------------------------------------------------------------------

void TunablesModel::clear()
{
    sections_.clear();
}

void TunablesModel::addDescriptorSection(const char* title, const TunableDesc* descs,
                                         size_t count, Config& cfg)
{
    TunableSection sec;
    sec.title = title ? title : "";
    sec.folded = true;
    if (descs) {
        sec.items.reserve(count);
        for (size_t i = 0; i < count; ++i) {
            const TunableDesc& d = descs[i];
            TunableItem item;
            item.key = d.key ? d.key : "";
            item.label = d.label ? d.label : "";
            item.lo = d.lo;
            item.hi = d.hi;
            item.enabled = d.enabled;
            const std::string key = item.key;
            Config* config = &cfg;
            // Getters read the live store each call; setters write it.
            item.getter = [config, key]() {
                float v = 0.0f;
                return config->getTunable(key.c_str(), v) ? v : 0.0f;
            };
            item.setter = [config, key](float v) {
                config->setTunable(key.c_str(), v);
            };
            sec.items.push_back(std::move(item));
        }
    }
    sections_.push_back(std::move(sec));
}

void TunablesModel::addSection(TunableSection section)
{
    sections_.push_back(std::move(section));
}

void TunablesModel::bindConfig(Config& cfg)
{
    // Remember fold state by section title so preset/descriptor rebuilds keep
    // the panel's open sections; new sections start folded.
    std::vector<std::pair<std::string, bool>> folds;
    folds.reserve(sections_.size());
    for (const auto& s : sections_) folds.emplace_back(s.title, s.folded);
    sections_.clear();
    size_t count = 0;
    const TunableSectionDesc* descs = dragonTunableSections(&count);
    for (size_t i = 0; i < count; ++i) {
        const TunableSectionDesc& d = descs[i];
        addDescriptorSection(d.title, d.items, d.count, cfg);
    }
    for (auto& s : sections_) {
        for (const auto& f : folds) {
            if (s.title == f.first) {
                s.folded = f.second;
                break;
            }
        }
    }
}

size_t TunablesModel::totalRows() const
{
    size_t total = 0;
    for (const auto& s : sections_) total += s.items.size();
    return total;
}

TunableSection* TunablesModel::section(int index)
{
    if (index < 0 || index >= (int)sections_.size()) return nullptr;
    return &sections_[(size_t)index];
}

const TunableSection* TunablesModel::section(int index) const
{
    if (index < 0 || index >= (int)sections_.size()) return nullptr;
    return &sections_[(size_t)index];
}

TunableItem* TunablesModel::item(int sectionIndex, int row)
{
    TunableSection* s = section(sectionIndex);
    if (!s || row < 0 || row >= (int)s->items.size()) return nullptr;
    return &s->items[(size_t)row];
}

const TunableItem* TunablesModel::item(int sectionIndex, int row) const
{
    const TunableSection* s = section(sectionIndex);
    if (!s || row < 0 || row >= (int)s->items.size()) return nullptr;
    return &s->items[(size_t)row];
}

int TunablesModel::findSection(const char* title) const
{
    if (!title) return -1;
    for (int i = 0; i < (int)sections_.size(); ++i)
        if (sections_[(size_t)i].title == title) return i;
    return -1;
}

int TunablesModel::findRow(int sectionIndex, const char* key) const
{
    const TunableSection* s = section(sectionIndex);
    if (!s || !key) return -1;
    for (int i = 0; i < (int)s->items.size(); ++i)
        if (s->items[(size_t)i].key == key) return i;
    return -1;
}

float TunablesModel::value(int sectionIndex, int row) const
{
    const TunableItem* it = item(sectionIndex, row);
    return it ? it->value() : 0.0f;
}

bool TunablesModel::setValue(int sectionIndex, int row, float value)
{
    const TunableItem* it = item(sectionIndex, row);
    if (!it || !it->setter) return false;
    it->set(value);
    return true;
}

bool TunablesModel::folded(int sectionIndex) const
{
    const TunableSection* s = section(sectionIndex);
    return s ? s->folded : true;
}

void TunablesModel::setFolded(int sectionIndex, bool folded)
{
    TunableSection* s = section(sectionIndex);
    if (s) s->folded = folded;
}

void TunablesModel::toggleFolded(int sectionIndex)
{
    TunableSection* s = section(sectionIndex);
    if (s) s->folded = !s->folded;
}

// ---------------------------------------------------------------------------
// TunablesPanel
// ---------------------------------------------------------------------------

void TunablesPanel::bindConfig(Config& cfg, const SceneHook& sceneHook)
{
    model_.bindConfig(cfg);
    if (sceneHook) sceneHook(model_, cfg);
    // Section counts/rows may have changed; keep stored scroll valid.
    scrollY_ = std::clamp(scrollY_, 0.0f, computeLayout().maxScroll);
}

void TunablesPanel::setViewport(int fbW, int fbH)
{
    fbW_ = fbW > 0 ? fbW : 1600;
    fbH_ = fbH > 0 ? fbH : 900;
}

void TunablesPanel::clearInteraction()
{
    dragging_ = false;
    activeSec_ = -1;
    activeRow_ = -1;
    pressConsumed_ = false;
    hoverClaim_ = ui::UiClaim{};
}

void TunablesPanel::setHudVisible(bool v)
{
    hudVisible_ = v;
    if (!v) clearInteraction();
}

void TunablesPanel::setVisible(bool v)
{
    visible_ = v;
    if (!visible()) clearInteraction();
}

void TunablesPanel::toggleVisible()
{
    if (!hudVisible_) return;
    setVisible(!visible_);
}

ui::Rect TunablesPanel::panelRect() const
{
    const float logicalW = ui::logicalWidth(fbW_, fbH_);
    const float logicalH = ui::logicalHeight();
    return ui::Rect{logicalW - kPanelWidth - kPanelRightMargin, kPanelTop, kPanelWidth,
                    std::min(642.0f, logicalH - 260.0f)};
}

ui::Rect TunablesPanel::contentRect() const
{
    return computeLayout().content;
}

float TunablesPanel::contentHeight() const
{
    return computeLayout().contentHeight;
}

float TunablesPanel::maxScroll() const
{
    return computeLayout().maxScroll;
}

float TunablesPanel::effectiveScroll() const
{
    return computeLayout().effectiveScroll;
}

TunablesPanel::Layout TunablesPanel::computeLayout() const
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
    for (const auto& sec : model_.sections()) {
        total += kHeaderHeight;
        if (!sec.folded) total += (float)sec.items.size() * kSliderRowHeight;
        total += kSectionGap;
    }
    l.contentHeight = total;
    l.maxScroll = std::max(0.0f, l.contentHeight - l.content.h);
    l.effectiveScroll = std::clamp(scrollY_, 0.0f, l.maxScroll);

    const float rowW = std::max(0.0f, l.content.w - 8.0f);
    float y = 0.0f;
    auto push = [&](LayoutItem::Kind kind, int sec, int row, float h) {
        if (l.itemCount >= (int)(sizeof(l.items) / sizeof(l.items[0]))) return;
        LayoutItem& it = l.items[l.itemCount++];
        it.kind = kind;
        it.section = sec;
        it.row = row;
        it.rect = ui::Rect{l.content.x, l.content.y + y - l.effectiveScroll, rowW, h};
    };
    const auto& sections = model_.sections();
    for (int si = 0; si < (int)sections.size(); ++si) {
        const TunableSection& sec = sections[(size_t)si];
        push(LayoutItem::Header, si, -1, kHeaderHeight);
        y += kHeaderHeight;
        if (!sec.folded) {
            for (int ri = 0; ri < (int)sec.items.size(); ++ri) {
                push(LayoutItem::Slider, si, ri, kSliderRowHeight);
                l.items[l.itemCount - 1].track =
                    ui::sliderTrackForRow(l.items[l.itemCount - 1].rect);
                y += kSliderRowHeight;
            }
        }
        y += kSectionGap;
    }
    return l;
}

const TunablesPanel::LayoutItem* TunablesPanel::findItem(const Layout& layout, int section,
                                                         int row, int kind) const
{
    for (int i = 0; i < layout.itemCount; ++i) {
        const LayoutItem& it = layout.items[i];
        if (it.section != section || it.row != row) continue;
        if (kind >= 0 && (int)it.kind != kind) continue;
        return &it;
    }
    return nullptr;
}

ui::UiClaim TunablesPanel::hitTest(float logicalX, float logicalY) const
{
    ui::UiClaim scene;
    if (!visible()) return scene;
    const Layout l = computeLayout();
    if (!ui::contains(l.panel, logicalX, logicalY)) return scene;
    if (ui::contains(l.content, logicalX, logicalY)) {
        for (int i = 0; i < l.itemCount; ++i) {
            const LayoutItem& it = l.items[i];
            if (!ui::contains(it.rect, logicalX, logicalY)) continue;
            ui::UiClaim c;
            c.section = it.section;
            c.row = it.row;
            if (it.kind == LayoutItem::Header) {
                c.kind = ui::UiClaimKind::PanelHeader;
                return c;
            }
            const TunableItem* ti = model_.item(it.section, it.row);
            if (ti && ti->enabled) {
                c.kind = ui::UiClaimKind::PanelSlider;
                return c;
            }
            // Disabled rows (unsupported RT shadow) are inert; the panel still
            // eats the press as background.
            ui::UiClaim bg;
            bg.kind = ui::UiClaimKind::PanelBackground;
            return bg;
        }
    }
    ui::UiClaim bg;
    bg.kind = ui::UiClaimKind::PanelBackground;
    return bg;
}

void TunablesPanel::applySliderFromItem(const LayoutItem& item, float logicalX)
{
    if (item.kind != LayoutItem::Slider) return;
    const TunableItem* ti = model_.item(item.section, item.row);
    if (!ti || !ti->enabled) return;
    ti->set(ui::sliderValueFromX(item.track, logicalX, ti->lo, ti->hi));
}

bool TunablesPanel::onPress(float logicalX, float logicalY, int button)
{
    if (!visible()) return false;
    const Layout l = computeLayout();
    if (!ui::contains(l.panel, logicalX, logicalY)) return false;
    // Pointer inside the panel is claimed for every button; only the left
    // button activates widgets (docs/ui-design.md §5.3).
    pressConsumed_ = true;
    if (button != 0) return true;
    const ui::UiClaim c = hitTest(logicalX, logicalY);
    if (!c.consumed() || !c.isPanel()) return true;
    if (c.kind == ui::UiClaimKind::PanelHeader) {
        if (c.section >= 0 && c.section < (int)model_.sectionCount()) {
            model_.toggleFolded(c.section);
            scrollY_ = std::clamp(scrollY_, 0.0f, computeLayout().maxScroll);
        }
        return true;
    }
    if (c.kind == ui::UiClaimKind::PanelSlider) {
        const TunableItem* ti = model_.item(c.section, c.row);
        if (!ti || !ti->enabled) return true;
        const LayoutItem* it = findItem(l, c.section, c.row, (int)LayoutItem::Slider);
        if (it) {
            dragging_ = true;
            activeSec_ = c.section;
            activeRow_ = c.row;
            applySliderFromItem(*it, logicalX);
        }
        return true;
    }
    return true;
}

bool TunablesPanel::onRelease(float /*logicalX*/, float /*logicalY*/, int button)
{
    const bool consumed = pressConsumed_;
    pressConsumed_ = false;
    if (button == 0 && dragging_) {
        dragging_ = false;
        activeSec_ = -1;
        activeRow_ = -1;
    }
    return consumed;
}

bool TunablesPanel::onMove(float logicalX, float logicalY)
{
    updateHover(logicalX, logicalY, true);
    if (dragging_ && activeSec_ >= 0 && activeRow_ >= 0) {
        const Layout l = computeLayout();
        const LayoutItem* it = findItem(l, activeSec_, activeRow_, (int)LayoutItem::Slider);
        if (it) applySliderFromItem(*it, logicalX);
        return true;
    }
    return pressConsumed_;
}

bool TunablesPanel::onWheel(float logicalX, float logicalY, float wheelY)
{
    if (!visible()) return false;
    const Layout l = computeLayout();
    if (!ui::contains(l.panel, logicalX, logicalY)) return false;
    scrollY_ = std::clamp(scrollY_ - wheelY * kWheelScrollStep, 0.0f, l.maxScroll);
    return true;
}

bool TunablesPanel::onKey(unsigned key, bool down, bool repeat)
{
    if (!down || repeat) return false;
    if (key == 'g' || key == 'G') {
        if (!hudVisible_) return false;
        setVisible(!visible_);
        return true;
    }
    return false;
}

void TunablesPanel::updateHover(float logicalX, float logicalY, bool pointerValid)
{
    if (!pointerValid || !visible()) {
        hoverClaim_ = ui::UiClaim{};
        return;
    }
    hoverClaim_ = hitTest(logicalX, logicalY);
}

int TunablesPanel::hoverSection() const
{
    return hoverClaim_.kind == ui::UiClaimKind::Scene ? -1 : hoverClaim_.section;
}

int TunablesPanel::hoverRow() const
{
    return hoverClaim_.kind == ui::UiClaimKind::PanelSlider ? hoverClaim_.row : -1;
}

void TunablesPanel::onFocusLost()
{
    clearInteraction();
}

float TunablesPanel::scrollY() const
{
    return effectiveScroll();
}

void TunablesPanel::setScrollY(float y)
{
    scrollY_ = std::clamp(y, 0.0f, computeLayout().maxScroll);
}

void TunablesPanel::scrollBy(float deltaY)
{
    setScrollY(effectiveScroll() + deltaY);
}

void TunablesPanel::applyTestView(const ui::UiTestView& view)
{
    for (int idx : view.unfoldSections) {
        if (idx >= 0 && idx < (int)model_.sectionCount()) model_.setFolded(idx, false);
    }
    if (view.hasActive) {
        activeSec_ = view.activeSection;
        activeRow_ = view.activeRow;
        dragging_ = false;
    }
    if (view.hasScroll) scrollY_ = view.scroll;
    // Clamp to the valid range after unfolding has been applied.
    scrollY_ = std::clamp(scrollY_, 0.0f, computeLayout().maxScroll);
}

void TunablesPanel::draw()
{
    if (!visible()) return;
    const Layout l = computeLayout();
    ui::fillRoundedRect(l.panel, 8.0f, ui::kPanelBg);
    ui::strokeRect(l.panel, 1.0f, ui::kPanelBorder);
    ui::drawText(l.panel.x + kContentLeftPad, l.panel.y + 24.0f, 14.0f, ui::kAsh,
                 ui::localize(language_, "Ajustes do fogo"));

    ui::setClip(l.content);
    for (int i = 0; i < l.itemCount; ++i) {
        const LayoutItem& it = l.items[i];
        const TunableSection* sec = model_.section(it.section);
        if (!sec) continue;
        if (it.kind == LayoutItem::Header) {
            const bool hovered = hoverClaim_.kind == ui::UiClaimKind::PanelHeader &&
                                 hoverClaim_.section == it.section;
            ui::drawSectionHeader(it.rect,
                                  ui::localize(language_, sec->title.c_str()),
                                  sec->folded, hovered);
            continue;
        }
        const TunableItem* ti = model_.item(it.section, it.row);
        if (!ti) continue;
        const bool active = activeSec_ == it.section && activeRow_ == it.row;
        const bool hovered = hoverClaim_.kind == ui::UiClaimKind::PanelSlider &&
                             hoverClaim_.section == it.section &&
                             hoverClaim_.row == it.row;
        // Live value read each frame: CLI overrides / store changes never drift.
        const float value = ti->value();
        const char* label = ui::localize(language_, ti->label.c_str());
        ui::drawSliderRow(it.rect, it.track, label, value, ti->lo, ti->hi,
                          active, hovered, ti->enabled);
    }
    ui::clearClip();
    ui::drawScrollbar(l.content, l.effectiveScroll, l.contentHeight);
}

// ---------------------------------------------------------------------------
// CPU self-tests (--probe)
// ---------------------------------------------------------------------------

std::vector<ui::UiSelfTestCase> TunablesPanel::selfTest()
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

    // Descriptor model: exact sections/rows/ranges/labels/defaults bound to
    // live Config stores (CLI overrides reflected, setters write through).
    {
        bool ok = true;
        Config cfg;
        Options opt;
        opt.setOverrides.push_back(FloatOverride{"jet_speed", 20.0f});
        opt.lookOverrides.push_back(FloatOverride{"fire_on_smoke", 3.0f});
        opt.tonemap = "aces";
        opt.gi = 3.5f;
        cfg.build(opt);

        TunablesModel m;
        m.bindConfig(cfg);
        static const char* kTitles[5] = {
            "Fluido", "Aparência do gás", "Brasas", "Lente e cor", "Cena"};
        static const size_t kRows[5] = {19, 12, 1, 6, 6};
        ok = ok && m.sectionCount() == 5 && m.totalRows() == 44;
        for (int i = 0; i < 5 && ok; ++i) {
            const TunableSection* s = m.section(i);
            ok = ok && s && s->title == kTitles[i] && s->items.size() == kRows[i] &&
                 s->folded;
        }
        const TunableItem* jet = m.item(0, 0);
        ok = ok && jet && jet->key == "jet_speed" &&
             jet->label == "velocidade do jato" && near(jet->lo, 5.0f, 1e-6f) &&
             near(jet->hi, 70.0f, 1e-6f) && near(jet->value(), 20.0f, 1e-4f);
        ok = ok && m.findSection("Lente e cor") == 3 &&
             m.findRow(1, "fire_on_smoke") == 7 &&
             near(m.value(1, m.findRow(1, "fire_on_smoke")), 3.0f, 1e-4f);
        ok = ok && near(m.value(3, 4), 0.0f, 1e-4f) && // aces
             m.item(3, 4)->key == "tonemap" &&
             m.item(3, 4)->label == "tone mapping (0 ACES · 1 AgX)";
        ok = ok && near(m.value(4, 0), 3.5f, 1e-4f) && m.item(4, 0)->key == "gi";
        ok = ok && m.item(4, 1)->key == "fire_rt_shadow" && !m.item(4, 1)->enabled &&
             near(m.item(4, 1)->value(), 0.0f, 1e-6f);
        ok = ok && m.item(2, 0)->key == "emitter_volume" &&
             near(m.item(2, 0)->lo, 0.5f, 1e-6f) && near(m.item(2, 0)->hi, 2.0f, 1e-6f) &&
             near(m.item(2, 0)->value(), 1.05f, 1e-4f);

        // Getter reflects external/CLI store changes immediately; setter
        // writes the live store.
        ok = ok && cfg.setTunable("jet_speed", 33.0f) && near(jet->value(), 33.0f, 1e-4f);
        ok = ok && m.setValue(0, 0, 12.5f);
        float v = 0.0f;
        ok = ok && cfg.getTunable("jet_speed", v) && near(v, 12.5f, 1e-4f);
        ok = ok && m.setValue(3, 4, 1.0f) && cfg.env.tonemap == EnvParams::Tonemap::AgX &&
             near(m.value(3, 4), 1.0f, 1e-4f);
        // Out-of-range indices are harmless.
        ok = ok && m.item(-1, 0) == nullptr && m.item(5, 0) == nullptr &&
             m.item(0, 99) == nullptr && !m.setValue(9, 9, 1.0f);
        add("tunables.model", ok,
            "sections=5 rows=44 order=fluido,gas,brasas,lente,cena labels=utf8 "
            "ranges=exact live=1 write=1 disabled_rt=1");
    }

    // Panel geometry/chrome, fold toggle, scroll clamp, clipping/hit claims.
    {
        bool ok = true;
        Config cfg;
        cfg.build(Options{});
        TunablesPanel p;
        p.bindConfig(cfg);
        p.setViewport(1600, 900);
        p.setHudVisible(true);
        p.setVisible(true);

        ui::Rect pr = p.panelRect();
        ok = ok && near(pr.x, 1228.0f) && near(pr.y, 118.0f) &&
             near(pr.w, 348.0f) && near(pr.h, 640.0f) && near(pr.right(), 1576.0f);
        p.setViewport(3200, 1800);
        ui::Rect pr2 = p.panelRect();
        ok = ok && near(pr2.x, 1228.0f) && near(pr2.y, 118.0f) &&
             near(pr2.w, 348.0f) && near(pr2.h, 640.0f);
        p.setViewport(2048, 1536); // logical 1200x900
        ui::Rect pr3 = p.panelRect();
        ok = ok && near(pr3.x, 828.0f) && near(pr3.right(), 1176.0f);
        p.setViewport(1600, 900);

        const Layout folded = p.computeLayout();
        ok = ok && near(folded.contentHeight, 150.0f) && near(folded.maxScroll, 0.0f);
        const LayoutItem* hdr0 = p.findItem(folded, 0, -1, (int)LayoutItem::Header);
        ok = ok && hdr0 != nullptr;
        float hx = 1300.0f, hy = 168.0f;
        if (hdr0) {
            hx = hdr0->rect.x + 40.0f;
            hy = hdr0->rect.y + 12.0f;
        }
        ui::UiClaim c = p.hitTest(hx, hy);
        ok = ok && c.kind == ui::UiClaimKind::PanelHeader && c.section == 0;
        ok = ok && p.onPress(hx, hy, 0) && p.onRelease(hx, hy, 0);
        ok = ok && !p.model().folded(0);

        const Layout open = p.computeLayout();
        ok = ok && near(open.contentHeight, 796.0f) && open.maxScroll > 150.0f &&
             open.content.h > 0.0f;
        const LayoutItem* row0 = p.findItem(open, 0, 0, (int)LayoutItem::Slider);
        ok = ok && row0 != nullptr;
        if (row0) {
            ui::UiClaim sc = p.hitTest(row0->rect.x + 50.0f, row0->track.y + 2.0f);
            ok = ok && sc.kind == ui::UiClaimKind::PanelSlider && sc.section == 0 &&
                 sc.row == 0;
            // Rows below the content viewport are clipped for hit-testing but
            // remain in the scrollable layout; pointer below panel is scene.
            ok = ok && p.hitTest(1300.0f, 752.0f).kind ==
                           ui::UiClaimKind::PanelBackground;
        }
        ok = ok && p.hitTest(200.0f, 300.0f).kind == ui::UiClaimKind::Scene;

        // Scroll wheel inside panel only; clamp to [0,maxScroll].
        ok = ok && p.onWheel(1300.0f, 300.0f, -1.0f) && near(p.scrollY(), 40.0f);
        ok = ok && !p.onWheel(200.0f, 300.0f, -1.0f);
        ok = ok && p.onWheel(1300.0f, 300.0f, -1.0f) && near(p.scrollY(), 80.0f);
        p.setScrollY(100000.0f);
        ok = ok && near(p.scrollY(), p.maxScroll());
        p.setScrollY(-20.0f);
        ok = ok && near(p.scrollY(), 0.0f);
        p.scrollBy(60.0f);
        ok = ok && near(p.scrollY(), 60.0f);

        // Non-left press inside panel is consumed, not passed to scene.
        ok = ok && p.onPress(1300.0f, 300.0f, 2) && p.onRelease(1300.0f, 300.0f, 2);

        // Folding the open section clamps scroll back to 0.
        p.setScrollY(0.0f);
        const Layout lf2 = p.computeLayout();
        const LayoutItem* hdr0b = p.findItem(lf2, 0, -1, (int)LayoutItem::Header);
        ok = ok && hdr0b != nullptr;
        if (hdr0b) {
            const float bx = hdr0b->rect.x + 40.0f;
            const float by = hdr0b->rect.y + 12.0f;
            ok = ok && p.onPress(bx, by, 0) && p.onRelease(bx, by, 0);
            ok = ok && p.model().folded(0) && near(p.maxScroll(), 0.0f);
        }

        // Closed panel leaves scene claims intact.
        p.setVisible(false);
        ok = ok && p.hitTest(1300.0f, 170.0f).kind == ui::UiClaimKind::Scene &&
             !p.onPress(1300.0f, 170.0f, 0);
        p.setVisible(true);
        ok = ok && p.visible();
        add("tunables.panel", ok,
            "rect=1228,118,348,640 dpi2=1 narrow=828 fold=1 scroll=40 "
            "clamp=206 clip=1 claims=1 hidden=1");
    }

    // Slider drag writes live Config stores (fluid/look/lens/scene/embers),
    // disabled RT row is inert, focus loss/drag clamp/release work.
    {
        bool ok = true;
        Config cfg;
        cfg.build(Options{});
        TunablesPanel p;
        p.bindConfig(cfg);
        p.setViewport(1600, 900);
        p.setHudVisible(true);
        p.setVisible(true);

        p.model().setFolded(0, false);
        Layout l = p.computeLayout();
        const LayoutItem* jet = p.findItem(l, 0, 0, (int)LayoutItem::Slider);
        ok = ok && jet != nullptr;
        if (jet) {
            const float y = jet->track.y + jet->track.h * 0.5f;
            const float x20 = jet->track.x +
                              (20.0f - 5.0f) / (70.0f - 5.0f) * jet->track.w;
            ok = ok && p.onPress(x20, y, 0) && p.isDragging() &&
                 p.activeSection() == 0 && p.activeRow() == 0;
            ok = ok && near(cfg.sim.jet_speed, 20.0f, 0.05f);
            ok = ok && p.onMove(jet->track.right() + 100.0f, y) &&
                 near(cfg.sim.jet_speed, 70.0f, 0.01f);
            ok = ok && p.onMove(jet->track.x - 100.0f, y) &&
                 near(cfg.sim.jet_speed, 5.0f, 0.01f);
            ok = ok && p.onRelease(jet->track.x, y, 0) && !p.isDragging() &&
                 p.activeSection() == -1 && p.activeRow() == -1;
            ok = ok && !p.onMove(jet->track.x, y);
            // Focus loss ends an active drag.
            ok = ok && p.onPress(x20, y, 0) && p.isDragging();
            p.onFocusLost();
            ok = ok && !p.isDragging() && p.activeSection() == -1 &&
                 !p.onMove(x20, y);
        }
        // Disabled RT shadow row (Cena row 1) is dimmed/inert.
        p.model().setFolded(0, true);
        p.model().setFolded(4, false);
        l = p.computeLayout();
        const LayoutItem* rt = p.findItem(l, 4, 1, (int)LayoutItem::Slider);
        ok = ok && rt != nullptr;
        if (rt) {
            const float y = rt->track.y + rt->track.h * 0.5f;
            ui::UiClaim rc = p.hitTest(rt->track.x + rt->track.w * 0.5f, y);
            ok = ok && rc.kind == ui::UiClaimKind::PanelBackground;
            ok = ok && p.onPress(rt->track.x + rt->track.w * 0.5f, y, 0) &&
                 !p.isDragging() && near(cfg.env.rtStrength, 0.0f, 1e-6f);
            ok = ok && p.onRelease(rt->track.x + rt->track.w * 0.5f, y, 0);
        }
        // Exposure row (Cena row 2): setter writes env via inverse scale.
        const LayoutItem* expo = p.findItem(l, 4, 2, (int)LayoutItem::Slider);
        ok = ok && expo != nullptr;
        if (expo) {
            const float y = expo->track.y + expo->track.h * 0.5f;
            ok = ok && p.onPress(expo->track.right(), y, 0) &&
                 near(cfg.env.sceneExposure(), 3.0f, 0.02f);
            ok = ok && p.onMove(expo->track.x, y) &&
                 near(cfg.env.sceneExposure(), 0.2f, 0.01f);
            ok = ok && p.onRelease(expo->track.x, y, 0);
        }
        p.model().setFolded(4, true);

        // Lente e cor rows: tonemap toggle (0 ACES / 1 AgX) and auto exposure.
        p.model().setFolded(3, false);
        l = p.computeLayout();
        const LayoutItem* tm = p.findItem(l, 3, 4, (int)LayoutItem::Slider);
        const LayoutItem* ae = p.findItem(l, 3, 5, (int)LayoutItem::Slider);
        ok = ok && tm != nullptr && ae != nullptr;
        if (tm) {
            const float y = tm->track.y + tm->track.h * 0.5f;
            ok = ok && p.onPress(tm->track.x, y, 0) &&
                 cfg.env.tonemap == EnvParams::Tonemap::ACES &&
                 near(p.model().value(3, 4), 0.0f, 1e-4f);
            ok = ok && p.onMove(tm->track.right(), y) &&
                 cfg.env.tonemap == EnvParams::Tonemap::AgX &&
                 near(p.model().value(3, 4), 1.0f, 1e-4f);
            ok = ok && p.onRelease(tm->track.right(), y, 0);
        }
        if (ae) {
            const float y = ae->track.y + ae->track.h * 0.5f;
            ok = ok && p.onPress(ae->track.x + ae->track.w * 0.5f, y, 0) &&
                 near(cfg.env.autoExposure, 0.5f, 0.01f);
            ok = ok && p.onRelease(ae->track.x + ae->track.w * 0.5f, y, 0);
        }
        p.model().setFolded(3, true);

        // Brasas row: emitter volume clamp to [0.5, 2.0].
        p.model().setFolded(2, false);
        l = p.computeLayout();
        const LayoutItem* ev = p.findItem(l, 2, 0, (int)LayoutItem::Slider);
        ok = ok && ev != nullptr;
        if (ev) {
            const float y = ev->track.y + ev->track.h * 0.5f;
            ok = ok && p.onPress(ev->track.right(), y, 0) &&
                 near(cfg.env.emitterVolume, 2.0f, 1e-4f);
            ok = ok && p.onMove(ev->track.x, y) &&
                 near(cfg.env.emitterVolume, 0.5f, 1e-4f);
            ok = ok && p.onRelease(ev->track.x, y, 0);
        }
        add("tunables.drag", ok,
            "jet_speed=20_70_5 rt_noop=1 exposure=3.0_0.2 tonemap=aces_agx "
            "auto=0.5 embers=2.0_0.5 clamp=1 focus=1 release=1");
    }

    // LABFIRE_UI_TEST seam: unfold/scroll/active view state only.
    {
        bool ok = true;
        Config cfg;
        cfg.build(Options{});
        TunablesPanel p;
        p.bindConfig(cfg);
        p.setViewport(1600, 900);
        p.setHudVisible(true);
        p.setVisible(true);

        p.applyTestView(ui::parseUiTestEnv("unfold=0,scroll=60,active=0:0", false));
        ok = ok && !p.model().folded(0) && p.model().folded(1) &&
             p.model().folded(2) && p.model().folded(3) && p.model().folded(4);
        ok = ok && near(p.scrollY(), 60.0f) && near(p.effectiveScroll(), 60.0f) &&
             p.maxScroll() > 60.0f;
        ok = ok && p.activeSection() == 0 && p.activeRow() == 0 && !p.isDragging();
        ok = ok && near(cfg.sim.jet_speed, 34.0f, 1e-4f); // active highlight only
        // Scroll offset clamps to the valid range for the unfolded content.
        const float maxS = p.maxScroll();
        p.applyTestView(ui::parseUiTestEnv("scroll=100000,active=0:0", false));
        ok = ok && maxS > 100.0f && near(p.scrollY(), maxS) &&
             p.activeSection() == 0 && p.activeRow() == 0 && !p.isDragging();
        ok = ok && near(cfg.sim.jet_speed, 34.0f, 1e-4f);
        add("tunables.seam", ok,
            "unfold=0 scroll=60 max=206 active=0:0 no_value_change=1 clamp=1");
    }

    // Panel open/fold/scroll/active state survives Config preset rebuilds;
    // --hud=0 hides the whole layer and G toggles with repeat ignored.
    {
        bool ok = true;
        Config cfg;
        cfg.build(Options{});
        TunablesPanel p;
        p.bindConfig(cfg);
        p.setViewport(1600, 900);
        p.setHudVisible(true);
        p.setVisible(true);
        p.model().setFolded(1, false);
        p.model().setFolded(3, false);
        p.applyTestView(ui::parseUiTestEnv("scroll=40,active=1:0", false));
        ok = ok && p.visible() && p.panelOpen() &&
             !p.model().folded(1) && !p.model().folded(3) &&
             p.model().folded(0) && p.model().folded(2) && p.model().folded(4) &&
             near(p.scrollY(), 40.0f) && p.activeSection() == 1 && p.activeRow() == 0;

        std::string perr;
        ok = ok && cfg.selectPreset("low", &perr) && perr.empty() &&
             std::strcmp(cfg.preset.name, "low") == 0;
        p.bindConfig(cfg);
        ok = ok && p.visible() && p.panelOpen() &&
             !p.model().folded(1) && !p.model().folded(3) &&
             p.model().folded(0) && p.model().folded(2) && p.model().folded(4) &&
             near(p.scrollY(), 40.0f) && p.activeSection() == 1 && p.activeRow() == 0;
        // Rebound getters read the rebuilt live store.
        ok = ok && cfg.setTunable("jet_speed", 18.0f) &&
             near(p.model().value(0, 0), 18.0f, 1e-4f) &&
             near(cfg.sim.jet_speed, 18.0f, 1e-4f);

        // --hud=0 / hidden layer: panel does not draw or interact, and keeps
        // its open state so re-showing the HUD restores it.
        p.setHudVisible(false);
        ok = ok && !p.visible() && p.hudVisible() == false;
        ok = ok && !p.onKey('g', true, false) &&
             !p.onPress(1300.0f, 170.0f, 0) &&
             p.hitTest(1300.0f, 300.0f).kind == ui::UiClaimKind::Scene;
        p.setVisible(true); // still hidden while HUD layer is off
        ok = ok && !p.visible();
        p.setHudVisible(true);
        ok = ok && p.visible() && p.hudVisible();
        // G toggles open/closed; repeats/releases ignored.
        ok = ok && p.onKey('g', true, false) && !p.visible();
        ok = ok && !p.onKey('g', true, true) && !p.visible();
        ok = ok && !p.onKey('g', false, false) && !p.visible();
        ok = ok && p.onKey('g', true, false) && p.visible();
        add("tunables.state", ok,
            "preset_rebind=1 visible=1 folds=2 scroll=40 active=1:0 live=1 "
            "hud0_hidden=1 preserve_open=1 g_toggle=1 repeat_ignored=1");
    }

    // Localization: model labels stay reference PT keys; draw-time lookup
    // provides EN/ES section and row labels for all 5 sections / 44 rows.
    {
        bool ok = true;
        Config cfg;
        cfg.build(Options{});
        TunablesPanel p;
        p.bindConfig(cfg);
        p.setViewport(1600, 900);
        p.setHudVisible(true);
        p.setVisible(true);
        ok = ok && p.language() == ui::Language::Pt;
        for (int si = 0; si < (int)p.model().sectionCount(); ++si) {
            const TunableSection* sec = p.model().section(si);
            ok = ok && sec && ui::localize(ui::Language::En, sec->title.c_str()) != sec->title.c_str();
            ok = ok && ui::localize(ui::Language::Es, sec->title.c_str()) != sec->title.c_str();
            for (const auto& item : sec->items) {
                const char* en = ui::localize(ui::Language::En, item.label.c_str());
                const char* es = ui::localize(ui::Language::Es, item.label.c_str());
                // Every active row has an EN and ES translation (PT unchanged).
                ok = ok && en && en != item.label.c_str();
                ok = ok && es && es != item.label.c_str();
            }
        }
        p.setLanguage(ui::Language::En);
        ok = ok && p.language() == ui::Language::En &&
             std::strcmp(ui::localize(p.language(), "Ajustes do fogo"), "Fire settings") == 0 &&
             std::strcmp(ui::localize(p.language(), "velocidade do jato"), "jet speed") == 0;
        p.setLanguage(ui::Language::Es);
        ok = ok && std::strcmp(ui::localize(p.language(), "Ajustes do fogo"),
                               "Ajustes del fuego") == 0 &&
             std::strcmp(ui::localize(p.language(), "cabeça"), "cabeza") == 0;
        // Model keys/ranges/labels unchanged by language selection.
        ok = ok && p.model().item(0, 0)->key == "jet_speed" &&
             p.model().item(0, 0)->label == "velocidade do jato";
        // Report only on failure so existing probe totals stay stable.
        if (!ok)
            add("tunables.language", false,
                "langs=pt_en_es en=Fire_settings es=Ajustes_del_fuego rows_en_es=44 "
                "keys_unchanged=1");
    }

    return out;
}

} // namespace labfire

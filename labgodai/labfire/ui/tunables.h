#pragma once

// LabFire live tunables panel (t-fire-tunables).
//
// Ports scripts/ui/tunables_panel.gd + scripts/fire_app.gd::_build_panel:
// collapsible sections with one live slider row per parameter, bound to the
// Config live stores (docs/simulation-contract.md §8.4, docs/ui-design.md
// §4/§6.2). Descriptors carry key/label/lo/hi/getter/setter/enabled; getters
// read the live Config each time they are called, setters write the live
// store, so CLI overrides (--set/--look/--tonemap/--gi/...) and panel edits
// never drift. Panel state (visible, scroll_y, active_slider, hover_row,
// folds) is UI-local and survives descriptor rebinds/preset rebuilds.
//
// Scene-specific sections are provided through descriptor hooks: dragon uses
// the 5 sections Fluido, Aparência do gás, Brasas, Lente e cor, Cena (from
// config.h::dragonTunableSections); corridor "Tochas" is stretch-only and
// not scheduled. Chrome: right-anchored 348-wide box, title "Ajustes do fogo",
// clipped/scrollable list, wheel scroll, drag sliders, [+] / [-] headers.

#include "config.h"
#include "ui/localization.h"
#include "ui/ui_kit.h"

#include <functional>
#include <string>
#include <vector>

namespace labfire {

// One live row (docs/ui-design.md §6.2). Getters/setters are bound to a live
// Config store; enabled=false rows are drawn dimmed and non-interactive.
struct TunableItem {
    std::string key;
    std::string label;
    float lo = 0.0f;
    float hi = 1.0f;
    std::function<float()> getter;
    std::function<void(float)> setter;
    bool enabled = true;

    float value() const { return getter ? getter() : lo; }
    void set(float v) const {
        if (setter) setter(v);
    }
};

struct TunableSection {
    std::string title;
    std::vector<TunableItem> items;
    bool folded = true;
};

// Tunable descriptors grouped into sections, bound to the Config stores.
class TunablesModel {
public:
    void clear();

    // Dragon P0/P1 sections in reference order (Fluido 19, Aparência do gás
    // 12, Brasas 1, Lente e cor 6, Cena 6) bound to `cfg`. Fold state of
    // existing sections with the same title is preserved; new sections start
    // folded (true). The caller keeps `cfg` alive while the model is bound.
    void bindConfig(Config& cfg);
    // Adds one section from a descriptor table (same getter/setter binding);
    // scene hooks (dragon/corridor stretch) can append extra sections.
    void addDescriptorSection(const char* title, const TunableDesc* descs, size_t count,
                              Config& cfg);
    void addSection(TunableSection section);

    size_t sectionCount() const { return sections_.size(); }
    size_t totalRows() const;
    std::vector<TunableSection>& sections() { return sections_; }
    const std::vector<TunableSection>& sections() const { return sections_; }
    TunableSection* section(int index);
    const TunableSection* section(int index) const;
    TunableItem* item(int sectionIndex, int row);
    const TunableItem* item(int sectionIndex, int row) const;

    int findSection(const char* title) const;
    int findRow(int sectionIndex, const char* key) const;
    float value(int sectionIndex, int row) const;
    bool setValue(int sectionIndex, int row, float value);
    bool folded(int sectionIndex) const;
    void setFolded(int sectionIndex, bool folded);
    void toggleFolded(int sectionIndex);

private:
    std::vector<TunableSection> sections_;
};

// Immediate-mode panel bound to a TunablesModel (docs/ui-design.md §4/§6.2).
class TunablesPanel {
public:
    using SceneHook = std::function<void(TunablesModel&, Config&)>;

    TunablesPanel() = default;

    // Rebinds the dragon sections (plus optional scene hook) to `cfg` while
    // keeping panel visibility/scroll/active-slider/fold state.
    void bindConfig(Config& cfg, const SceneHook& sceneHook = {});
    TunablesModel& model() { return model_; }
    const TunablesModel& model() const { return model_; }

    void setViewport(int fbW, int fbH);

    // UI language for drawn labels (model descriptor labels remain the
    // reference Portuguese keys used by probes).
    void setLanguage(ui::Language lang) { language_ = lang; }
    ui::Language language() const { return language_; }

    // Master HUD enable (--hud=0 / H layer). Disabling hides the panel and
    // blocks interaction without discarding the panel-open/fold/scroll state.
    void setHudVisible(bool visible);
    bool hudVisible() const { return hudVisible_; }
    // Panel open state (--panel / G). Effective visibility requires both.
    void setVisible(bool visible);
    bool panelOpen() const { return visible_; }
    bool visible() const { return visible_ && hudVisible_; }
    void toggleVisible();

    // Panel-local state (docs/ui-design.md §4.2/§6.2).
    float scrollY() const;
    void setScrollY(float y);
    void scrollBy(float deltaY);
    int activeSection() const { return activeSec_; }
    int activeRow() const { return activeRow_; }
    int hoverSection() const;
    int hoverRow() const;
    bool isDragging() const { return dragging_; }
    const ui::UiClaim& hoverClaim() const { return hoverClaim_; }

    // Test-only LABFIRE_UI_TEST seam (--still/--probe only): unfold indices,
    // scroll offset (clamped), active-slider highlight (does not change live
    // values by itself).
    void applyTestView(const ui::UiTestView& view);

    ui::Rect panelRect() const;
    ui::Rect contentRect() const;
    float contentHeight() const;
    float maxScroll() const;
    float effectiveScroll() const;

    // Claims/input: panel > HUD chip > scene (only panel part implemented
    // here). Return true when the panel consumed the event.
    ui::UiClaim hitTest(float logicalX, float logicalY) const;
    bool onPress(float logicalX, float logicalY, int button);
    bool onRelease(float logicalX, float logicalY, int button);
    bool onMove(float logicalX, float logicalY);
    bool onWheel(float logicalX, float logicalY, float wheelY);
    bool onKey(unsigned key, bool down, bool repeat); // G toggles panel
    void updateHover(float logicalX, float logicalY, bool pointerValid);
    void onFocusLost();
    void cancelInteraction() { onFocusLost(); }

    // Draw between ui::beginFrame()/ui::endFrame().
    void draw();

    // CPU-only model/panel/drag/seam/state checks for --probe.
    static std::vector<ui::UiSelfTestCase> selfTest();

private:
    struct LayoutItem {
        enum Kind { Header, Slider };
        Kind kind = Header;
        int section = -1;
        int row = -1;
        ui::Rect rect;
        ui::Rect track;
    };
    struct Layout {
        ui::Rect panel;
        ui::Rect title;
        ui::Rect content;
        float contentHeight = 0.0f;
        float maxScroll = 0.0f;
        float effectiveScroll = 0.0f;
        int itemCount = 0;
        LayoutItem items[80];
    };

    Layout computeLayout() const;
    const LayoutItem* findItem(const Layout& layout, int section, int row, int kind) const;
    void applySliderFromItem(const LayoutItem& item, float logicalX);
    void clearInteraction();

    TunablesModel model_;
    ui::Language language_ = ui::Language::Pt;
    int fbW_ = 1600;
    int fbH_ = 900;
    bool hudVisible_ = true;
    bool visible_ = false;
    float scrollY_ = 0.0f;
    int activeSec_ = -1;
    int activeRow_ = -1;
    bool dragging_ = false;
    bool pressConsumed_ = false;
    ui::UiClaim hoverClaim_{};
};

} // namespace labfire

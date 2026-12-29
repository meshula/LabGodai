#pragma once

// LabFire UI kit sample/test screen (t-fire-ui-kit).
//
// Temporary deterministic sample built only from the ui_kit primitives:
// title/legend chrome, a right-anchored scrollable/clipped panel with
// collapsible sections, slider rows, a checkbox and a button. It exercises the
// font path, logical scaling, hit-testing/drag math, claim priority, wheel
// scrolling and the LABFIRE_UI_TEST view-state seam (--still/--probe only)
// before t-fire-hud/t-fire-tunables replace it with the full HUD/panel.
//
// The panel's sample rows are layout fixtures (first 16 fluid labels/ranges
// from docs/simulation-contract.md §8.4); the authoritative tunables schema
// and live parameter stores are owned by t-fire-tunables.

#include "ui/ui_kit.h"

#include <string>
#include <vector>

namespace labfire {

struct SampleTunable {
    std::string key;
    std::string label;
    float lo = 0.0f;
    float hi = 1.0f;
    float defaultValue = 0.0f;
    float value = 0.0f;
};

struct SampleSection {
    std::string title;
    bool folded = true;
    std::vector<SampleTunable> sliders;
    bool hasCheckbox = false;
    bool checkbox = false;
    std::string checkboxLabel;
    bool hasButton = false;
    std::string buttonLabel;
};

class SampleUi {
public:
    SampleUi();

    // Rebuilds section fixtures with default values.
    void resetDefaults();
    // Applies the test-only LABFIRE_UI_TEST view state (unfold/scroll/active).
    void applyTestView(const ui::UiTestView& view);
    void setViewport(int fbW, int fbH);
    void setStartupFlags(bool hudVisible, bool panelVisible);

    bool hudVisible() const { return hudVisible_; }
    bool panelVisible() const { return panelVisible_; }
    void setHudVisible(bool v) { hudVisible_ = v; }
    void setPanelVisible(bool v) { panelVisible_ = v && hudVisible_; }
    void toggleHud() { hudVisible_ = !hudVisible_; }
    void togglePanel() { panelVisible_ = !panelVisible_; }

    ui::Rect panelRect() const;
    // Claim priority for this sample: panel widgets/background > scene (the
    // legend chips are non-interactive chrome; chip claims are unit-tested in
    // ui_kit's resolveUiClaim).
    ui::UiClaim hitTest(float logicalX, float logicalY) const;

    // Event plumbing: return true when the UI consumed the pointer/key event.
    bool onPress(float logicalX, float logicalY, int button);
    bool onRelease(float logicalX, float logicalY, int button);
    bool onMove(float logicalX, float logicalY);
    bool onWheel(float logicalX, float logicalY, float wheelY);
    bool onKey(unsigned key, bool down, bool repeat);
    void onFocusLost();
    void updateHover(float logicalX, float logicalY, bool pointerValid);
    void cancelInteraction();
    bool isDragging() const { return dragSection_ >= 0; }

    // Draw the sample UI; call between ui::beginFrame/endFrame. No-op when
    // hudVisible_ is false (--hud=0 clean captures).
    void draw();

    const std::vector<SampleSection>& sections() const { return sections_; }
    std::vector<SampleSection>& sectionsMutable() { return sections_; }
    float scrollY() const { return scrollY_; }
    bool captureActive() const { return captureActive_; }
    int captureSection() const { return captureSec_; }
    int captureRow() const { return captureRow_; }
    bool studioLight() const;

    // CPU-only sample layout/panel/drag/claim tests for --probe.
    static std::vector<ui::UiSelfTestCase> selfTest();

private:
    struct LayoutItem {
        enum Kind { Header, Slider, Checkbox, Button };
        Kind kind = Header;
        int section = -1;
        int row = -1;
        ui::Rect rect;
        ui::Rect track;
        ui::Rect box;
    };
    struct Layout {
        ui::Rect panel;
        ui::Rect title;
        ui::Rect content;
        float contentHeight = 0.0f;
        float maxScroll = 0.0f;
        float effectiveScroll = 0.0f;
        int itemCount = 0;
        LayoutItem items[64];
    };

    Layout computeLayout() const;
    const LayoutItem* findItem(const Layout& layout, int section, int row, int kind) const;
    void applySliderFromItem(const LayoutItem& item, float logicalX);
    void drawLegend();
    void drawPanel(const Layout& layout);
    void resetValues();

    int fbW_ = 1600;
    int fbH_ = 900;
    bool hudVisible_ = true;
    bool panelVisible_ = false;
    bool captureActive_ = false;
    int captureSec_ = -1;
    int captureRow_ = -1;
    float scrollY_ = 0.0f;
    int dragSection_ = -1;
    int dragRow_ = -1;
    bool pressConsumed_ = false;
    ui::UiClaim hoverClaim_;
    std::vector<SampleSection> sections_;
};

} // namespace labfire

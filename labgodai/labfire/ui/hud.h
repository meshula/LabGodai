#pragma once

// LabFire informational HUD (t-fire-hud).
//
// Port of scripts/ui/hud.gd + docs/ui-design.md §3/§6.1 using ui_kit:
// title/subtitle, top-right stats + GPU + seven clickable quality preset chips
// (click emits presetRequested; App drives the runtime preset rebuild),
// bottom-center target bar (name, peak °C, remaining %, 3-stop melt gradient),
// dragon shortcut legend (Space chip highlighted while firing), per-part heat
// card for multi-part targets (dummy), centred done banner with fade, and the
// boot overlay (full-window dark fade, suppressed in --still/--probe/--hud=0).
//
// HudState is filled by App from live sim/config/targets state; Hud draws it
// and owns only animation state (done alpha 1.2/0.3 s, boot alpha 0.9 s) and
// pointer interaction for the preset chips. Visibility semantics: `--hud=0`
// starts the whole layer hidden (panel handled by TunablesPanel); H toggles
// the chrome layer only (panel independent). In deterministic modes the
// caller passes deterministic=true: stats are nominal 60 fps / 60 Hz, done
// alpha matches the target done flag, boot is fully hidden.

#include "ui/localization.h"
#include "ui/ui_kit.h"

#include <string>
#include <vector>

namespace labfire {

struct HudPartRow {
    std::string label;      // Burnable.part_report().label
    int celsius = 20;       // rounded mean part °C
    int state = 0;          // 0..5 BurnablePart heat state
    int fire_celsius = 0;   // gas max °C at skin (valid if hit)
    bool hit = false;
};

// docs/ui-design.md §6.1.
struct HudState {
    bool visible = true;          // H toggle / --hud=0
    bool boot_visible = true;     // suppressed in still/probe
    float boot_alpha = 1.0f;      // 1 -> 0 over 0.9s
    bool firing = false;
    int fps = 0;                  // still mode: fixed 60
    int sim_hz = 0;               // still mode: fixed 60
    int grid[3] = {0, 0, 0};
    float voxels_m = 0.0f;        // cells / 1e6
    std::string gpu_name;
    std::string preset_name;      // active preset
    std::string target_name;      // material.hud_name
    std::string done_message;     // material.done_message
    float remaining = 1.0f;       // 1 - melted clamped
    int peak_celsius = 20;
    bool target_done = false;
    float done_alpha = 0.0f;      // fade 1.2/0.3
    std::vector<HudPartRow> parts; // empty -> hide parts card
    bool panel_visible = false;   // G / --panel
    bool corridor_enabled = false; // stretch only (legend/controls)
};

struct HudActions {
    std::string presetRequested;  // empty if none
    int languageRequested = -1;   // 0=PT, 1=EN, 2=ES; -1 if none
};

class Hud {
public:
    static constexpr int kMaxParts = 24;

    Hud() = default;

    void setViewport(int fbW, int fbH);
    // Master chrome visibility (--hud=0 / H hideable layer; panel independent).
    void setHudVisible(bool visible);
    bool hudVisible() const { return hudVisible_; }

    void setState(const HudState& state);
    const HudState& state() const { return state_; }

    // UI language for display strings (reference data in HudState stays PT).
    void setLanguage(ui::Language lang) { language_ = lang; }
    ui::Language language() const { return language_; }

    // Deterministic capture/probe mode: boot suppressed, done alpha exact.
    void setDeterministic(bool deterministic) { deterministic_ = deterministic; }
    bool deterministic() const { return deterministic_; }

    // Animation: call once per frame after setState(); wallDt in seconds.
    void animate(float wallDt, bool deterministic);
    void resetBoot();
    float doneAlpha() const { return doneAlpha_; }
    float bootAlpha() const { return bootAlpha_; }
    bool bootVisible() const { return hudVisible_ && bootAlpha_ > 0.0f; }
    float bootFadeRate() const { return 0.9f; }
    float doneFadeInRate() const { return 1.2f; }
    float doneFadeOutRate() const { return 0.3f; }

    // Pointer interaction for preset chips (claims chips; rest is scene).
    void updateHover(float logicalX, float logicalY, bool pointerValid);
    ui::UiClaim hitTest(float logicalX, float logicalY) const;
    bool onPress(float logicalX, float logicalY, int button);
    bool onRelease(float logicalX, float logicalY, int button);
    bool onMove(float logicalX, float logicalY);
    void onFocusLost();
    bool isPressingChip() const { return pressedChip_ >= 0 || pressedLang_ >= 0; }
    bool isPressingLanguage() const { return pressedLang_ >= 0; }
    int hoverChip() const { return hoverChip_; }
    int hoverLanguage() const { return hoverLang_; }
    int pressedChip() const { return pressedChip_; }
    int pressedLanguage() const { return pressedLang_; }
    std::string takePresetRequest();
    int takeLanguageRequest();

    // Draw hideable HUD layer; call between ui::beginFrame/endFrame.
    void draw();
    // Draw boot overlay on top of HUD + panel (call after TunablesPanel::draw).
    void drawBoot();

    // Geometry / layout snapshots used by probes/self-tests.
    ui::Rect targetBarRect() const;
    ui::Rect legendChipRect(int index) const;   // index into legend entries
    ui::Rect chipRect(int index) const;         // preset chip index 0..6
    ui::Rect languageRect(int index) const;     // 0=PT, 1=EN, 2=ES
    int chipCount() const;
    int languageCount() const { return ui::kLanguageCount; }
    const char* chipName(int index) const;
    bool legendEntryVisible(int index) const;
    int legendEntryCount() const { return 10; }
    ui::Rect partsCardRect() const;
    float doneTitleBaseline() const;
    float doneHintBaseline() const;

    // Pure formatting helpers (reference formats; shared with draw/tests).
    static void formatStats(const HudState& s, char* buf, size_t bufSize);
    static void formatStatsFor(ui::Language lang, const HudState& s, char* buf,
                               size_t bufSize);
    static void formatTargetValue(const HudState& s, char* buf, size_t bufSize);
    static void formatPartHeader(char* buf, size_t bufSize);
    static void formatPartHeaderFor(ui::Language lang, char* buf, size_t bufSize);
    static void formatPartRow(const HudPartRow& row, char* buf, size_t bufSize);
    static void formatPartRowFor(ui::Language lang, const HudPartRow& row, char* buf,
                                 size_t bufSize);
    static ui::Color barGradientColor(float t);

    // CPU-only HUD checks for --probe.
    static std::vector<ui::UiSelfTestCase> selfTest();

private:
    struct Layout {
        float logicalW = 1600.0f;
        float logicalH = 900.0f;
        ui::Rect chipRects[7];
        const char* chipNames[7] = {};
        int chipCount = 0;
        float chipsBaseline = 75.0f;
        ui::Rect langRects[ui::kLanguageCount];
        float langBaseline = 0.0f;
        ui::Rect targetBar;
        float targetBaseline = 801.0f;
        struct LegendEntry {
            bool visible = false;
            ui::Rect chip;
            float labelX = 0.0f;
            float labelW = 0.0f;
            const char* key = "";
            const char* label = "";
        };
        LegendEntry legend[10];
        float legendBaseline = 858.0f;
        float legendGap = 18.0f;
        ui::Rect partsCard;
        int partsRows = 0;
        float partsHeaderBaseline = 0.0f;
        float partsFirstRowBaseline = 0.0f;
        float doneTitleBaseline = 342.0f;
        float doneHintBaseline = 366.0f;
    };

    Layout computeLayout() const;
    static void drawKeyChip(const ui::Rect& rect, const char* key, bool active);

    HudState state_;
    HudActions actions_;
    int fbW_ = 1600;
    int fbH_ = 900;
    bool hudVisible_ = true;
    bool deterministic_ = false;
    float doneAlpha_ = 0.0f;
    float bootAlpha_ = 1.0f;
    ui::Language language_ = ui::Language::Pt;
    int hoverChip_ = -1;
    int hoverLang_ = -1;
    int pressedChip_ = -1;
    int pressedLang_ = -1;
    int pressedButton_ = -1;
};

} // namespace labfire

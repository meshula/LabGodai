#pragma once

// LabFire application shell (t-fire-scaffold).
//
// Owns the showcase_host callbacks, CLI options, asset loader, fixed-step
// pre-roll / clock shell, deterministic output hooks (--still/--probe/--profile/
// --sim-view) and placeholder frame rendering. Simulation, scene, volume/post
// and UI modules plug into the marked hooks in later tasks.

#include "config.h"
#include "assets.h"
#include "burnable.h"
#include "embers.h"
#include "targets.h"
#include "gpu.h"
#include "noise_lut.h"
#include "post.h"
#include "scene_target.h"
#include "scenes/dragon.h"
#include "scenes/dragon_scene.h"
#include "sim.h"
#include "sim_view.h"
#include "volume.h"
#include "ui/hud.h"
#include "ui/input.h"
#include "ui/tunables.h"
#include "labfire_platform.h"
#include "showcase_host.h"

#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

namespace labfire {

class App {
public:
    App();

    void configure(const Config& cfg) { config_ = cfg; }
    const Options& options() const { return config_.opts; }
    const Config& config() const { return config_; }
    Config& mutableConfig() { return config_; }

    // showcase_host callbacks
    bool onInit(LabglShowcase& s);
    void onEvent(LabglShowcase& s, const RGFW_event& ev);
    void onFrame(LabglShowcase& s, float hostDt);
    void onResize(LabglShowcase& s);
    void onShutdown(LabglShowcase& s);

    int exitCode() const { return exitCode_; }
    GpuContext& gpu() { return gpu_; }

    // Hooks filled in by later tasks. Scaffold implementations are no-ops or
    // placeholder draws; keeping them here fixes the call order.
    void stepSimulation(float dt);       // one fixed 1/60 simulation step
    void relight();                      // once per frame when a step ran
    void drainDeterministicState();      // deterministic pre-roll end only (async drains)

private:
    void updateBreath(float dt);
    void updateSceneLights();
    bool updateEmbers(float simDt);
    Burnable* activeBody();
    const Burnable* activeBody() const;
    bool hasActiveBody() const { return targetsReady_ && targets_.active() != nullptr; }
    void syncActiveTargetName();
    bool applyPendingTargetActions();
    bool processScriptedTargetActions();
    bool nextTarget();
    bool resetTarget(bool syncReadbacks = true);
    void runPreRoll(LabglShowcase& s);
    int runProbes(LabglShowcase& s);
    bool captureStill(LabglShowcase& s);
    bool renderSceneAndVolume(LabglShowcase& s, float sceneDt);
    void updateInteractiveFiring();
    void flushBodyEvents();
    void renderUi(LabglShowcase& s);
    void refreshHudState();
    void applyUiVisibility();
    void applyUiLanguage();
    void setLanguage(ui::Language lang);
    void measureHudStats(float wallDt, int steps);
    void requestPresetSwitch(const std::string& name);
    bool applyPendingPresetSwitch(LabglShowcase& s);
    bool rebuildForPreset(const char* name, std::string* error = nullptr);
    void updateProfile(LabglShowcase& s, double wallDt);
    void handleEvent(LabglShowcase& s, const RGFW_event& ev);
    void updateWorldScorch();
    void toggleFullscreen(LabglShowcase& s);
    bool applySyntheticInputOnce(LabglShowcase& s);
    void dispatchSyntheticEvent(LabglShowcase& s, const ui::SyntheticInputEvent& ev);
    bool runInputRoutingProbe(LabglShowcase& s, std::string* detail);

    Config config_;
    FixedStepClock clock_;
    Assets assets_;
    GpuContext gpu_;
    NoiseLut noiseLut_;
    FireSim sim_;
    SceneRenderer scene_;
    VolumeRenderer volume_;
    PostChain post_;
    BodyKernels bodyKernels_;
    Targets targets_;
    Embers embers_;
    Dragon dragon_;
    bool dragonReady_ = false;
    bool targetsReady_ = false;
    bool bodyFailed_ = false;
    bool embersReady_ = false;
    bool embersFailed_ = false;
    bool pendingNextTarget_ = false;
    bool pendingResetTarget_ = false;
    bool nextAfterDone_ = false;
    bool resetAfterDone_ = false;
    bool preRollPhase_ = true;
    bool simFailed_ = false;
    bool relightFailed_ = false;
    bool sceneFailed_ = false;
    bool volumeFailed_ = false;
    bool postFailed_ = false;
    // Reference main.gd _scene_step breath envelope (deterministic, driven by
    // firing_ and the fixed simulation clock) and the per-frame impact/jet
    // OmniLight3D equivalents.
    SceneEnvelopeState envelope_;
    ScenePointLights sceneLights_;
    Hud hud_;
    TunablesPanel tunables_;
    ui::Language language_ = ui::Language::Pt;
    bool uiEnabled_ = true;
    bool chromeVisible_ = true;
    bool hudDeterministic_ = false;
    bool switchToDone_ = true;
    bool hasPendingPreset_ = false;
    std::string pendingPreset_;
    float hudFps_ = 60.0f;
    float hudSimRate_ = 60.0f;
    double hudMeasureTime_ = 0.0;
    int hudMeasureFrames_ = 0;
    int hudMeasureSteps_ = 0;
    ui::PointerState pointer_;
    ui::KeyState keys_;
    bool havePointerLogical_ = false;
    int exitCode_ = 0;
    bool ready_ = false;
    bool probeRun_ = false;
    bool stillPending_ = false;
    bool stillWritten_ = false;

    double wallClock_ = 0.0;             // wall time from first interactive frame
    bool firstFrame_ = true;
    std::chrono::steady_clock::time_point lastFrameClock_;
    std::chrono::steady_clock::time_point firstFrameClock_;
    bool haveFirstFrameClock_ = false;
    bool firing_ = false;

    // Synthetic input seam (LABFIRE_INPUT_TEST, deterministic runs only) and
    // F11/--fullscreen state.
    ui::InputScript syntheticInput_;
    bool syntheticInputApplied_ = false;
    bool syntheticInputDryRun_ = false;
    bool fullscreen_ = false;
    uint64_t fullscreenToggles_ = 0;

    // --profile interval accumulators
    double profileClock_ = 0.0;
    uint64_t intervalFrames_ = 0;
    uint64_t intervalSteps_ = 0;
    double intervalWall_ = 0.0;
    std::vector<float> intervalFrameMs_;
    std::vector<double> intervalGpuMs_;

    int fbW_ = 0;
    int fbH_ = 0;
    uint64_t resizeCount_ = 0;
};

} // namespace labfire

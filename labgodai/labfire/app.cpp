#include "app.h"
#include "sha256.h"
#include "ui/ui_sample.h"

#include <labgl/labgl_image.h>
#include <labgl/labgl_rendertarget.h>
#include <labgl/labgl_window.h>
#include <labgl_paths.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

namespace labfire {

App::App() = default;

bool App::onInit(LabglShowcase& s)
{
    fbW_ = s.fbW;
    fbH_ = s.fbH;

    std::string err;
    if (!assets_.init(&err)) {
        std::fprintf(stderr, "LabFire: asset initialization failed: %s\n", err.c_str());
        exitCode_ = 1;
        return false;
    }
    if (!gpu_.init(&err)) {
        std::fprintf(stderr, "LabFire: GPU context initialization failed: %s\n", err.c_str());
        assets_.releaseTextures();
        exitCode_ = 1;
        return false;
    }
    gpu_.setPassTiming(config_.opts.profile);

    // Scene pipeline: HDR color + depth target, camera and forward lit geometry.
    if (!scene_.init(&err)) {
        std::fprintf(stderr, "LabFire: scene initialization failed: %s\n", err.c_str());
        assets_.releaseTextures();
        gpu_.shutdown();
        exitCode_ = 1;
        return false;
    }
    if (!config_.opts.cam.empty())
        scene_.camera().applyPreset(config_.opts.cam.c_str());
    {
        const std::string postPath = labgl_resolvePath("assets/labfx/labfire-post.labfx");
        if (!post_.init(postPath.c_str(), s.fbW, s.fbH, &err)) {
            std::fprintf(stderr, "LabFire: post chain initialization failed: %s\n", err.c_str());
            post_.shutdown();
            scene_.shutdown();
            assets_.releaseTextures();
            gpu_.shutdown();
            exitCode_ = 1;
            return false;
        }
    }

    // Procedural dragon (t-fire-dragon): CPU geometry + Metal material shader/
    // buffers; animation/mouth-jet state is updated per fixed step.
    if (!config_.opts.noDragon) {
        if (!dragon_.init(&err)) {
            std::fprintf(stderr, "LabFire: dragon initialization failed: %s\n", err.c_str());
            dragon_.shutdown();
            post_.shutdown();
            scene_.shutdown();
            assets_.releaseTextures();
            gpu_.shutdown();
            exitCode_ = 1;
            return false;
        }
        dragonReady_ = true;
    }

    // UI font lifecycle (LabGL shipped CascadiaMono; never bundled/copied),
    // informational HUD (t-fire-hud) and live tunables panel bound to the
    // Config stores (t-fire-tunables).
    ui::initFonts(labgl_resolvePath("fonts/CascadiaMono.ttf"));
    hud_.setViewport(s.fbW, s.fbH);
    hudDeterministic_ = config_.opts.probe || !config_.opts.stillPath.empty();
    hud_.setDeterministic(hudDeterministic_);
    hud_.resetBoot();
    tunables_.bindConfig(config_);
    tunables_.setViewport(s.fbW, s.fbH);
    if (!ui::parseLanguage(config_.opts.language.c_str(), &language_))
        language_ = ui::Language::Pt;
    applyUiLanguage();
    uiEnabled_ = config_.opts.hud;
    chromeVisible_ = true;
    switchToDone_ = !config_.opts.hasSwitchTo;
    hasPendingPreset_ = false;
    pendingPreset_.clear();
    applyUiVisibility();
    tunables_.setVisible(config_.opts.panel);
    syntheticInput_ = ui::InputScript{};
    syntheticInputApplied_ = false;
    if (!config_.opts.stillPath.empty() || config_.opts.probe) {
        const ui::UiTestView testView = ui::loadUiTestEnv(true);
        if (testView.valid) tunables_.applyTestView(testView);
        syntheticInput_ = ui::loadInputTestEnv(true);
    }
    fullscreen_ = config_.opts.fullscreen ||
                  (s.win && RGFW_window_isFullscreen(s.win) != RGFW_FALSE);
    fullscreenToggles_ = 0;

    // Deterministic startup data assets: 64^3 noise + 256x1 blackbody LUT
    // (Metal compute; skipped on backends without a compute stage).
    if (gpu_.computeAvailable()) {
        if (!noiseLut_.generate(gpu_, &err)) {
            std::fprintf(stderr, "LabFire: noise/LUT initialization failed: %s\n", err.c_str());
            noiseLut_.destroy(gpu_);
            post_.shutdown();
            volume_.shutdown(gpu_);
            scene_.shutdown();
            ui::shutdownFonts();
            assets_.releaseTextures();
            gpu_.shutdown();
            exitCode_ = 1;
            return false;
        }
    }

    // Simulation core (gas advection + velocity/forces; pressure/light/sources
    // arrive in later tasks). Compute backends only; GL keeps the scaffold.
    if (gpu_.computeAvailable()) {
        if (!sim_.init(gpu_, config_, noiseLut_, &err)) {
            std::fprintf(stderr, "LabFire: simulation initialization failed: %s\n", err.c_str());
            sim_.destroy(gpu_);
            noiseLut_.destroy(gpu_);
            post_.shutdown();
            volume_.shutdown(gpu_);
            scene_.shutdown();
            ui::shutdownFonts();
            assets_.releaseTextures();
            gpu_.shutdown();
            exitCode_ = 1;
            return false;
        }
        if (!volume_.init(gpu_, &err)) {
            std::fprintf(stderr, "LabFire: volume initialization failed: %s\n", err.c_str());
            volume_.shutdown(gpu_);
            post_.shutdown();
            sim_.destroy(gpu_);
            noiseLut_.destroy(gpu_);
            scene_.shutdown();
            ui::shutdownFonts();
            assets_.releaseTextures();
            gpu_.shutdown();
            exitCode_ = 1;
            return false;
        }
        // Burnable targets (t-fire-targets): body kernels + lazily loaded
        // cached targets (initial --alvo body only; others on first T/select).
        if (!config_.opts.noRock) {
            if (!bodyKernels_.init(gpu_, &err) ||
                !targets_.init(gpu_, assets_, bodyKernels_, sim_, config_, &err)) {
                std::fprintf(stderr, "LabFire: target initialization failed: %s\n", err.c_str());
                targets_.destroy(gpu_);
                bodyKernels_.destroy(gpu_);
                volume_.shutdown(gpu_);
                post_.shutdown();
                sim_.destroy(gpu_);
                noiseLut_.destroy(gpu_);
                scene_.shutdown();
                ui::shutdownFonts();
                assets_.releaseTextures();
                gpu_.shutdown();
                exitCode_ = 1;
                return false;
            }
            targetsReady_ = true;
            syncActiveTargetName();
            nextAfterDone_ = config_.opts.nextAfter < 0.0;
            resetAfterDone_ = config_.opts.resetAfter < 0.0;
        }
        // GPU embers (t-fire-embers): compute state + instanced billboard draw.
        // --no-embers leaves it uninitialized (count 0, no draw).
        if (!config_.opts.noEmbers) {
            if (!embers_.init(gpu_, config_, &err)) {
                std::fprintf(stderr, "LabFire: embers initialization failed: %s\n", err.c_str());
                embers_.destroy(gpu_);
                targets_.destroy(gpu_);
                targetsReady_ = false;
                bodyKernels_.destroy(gpu_);
                volume_.shutdown(gpu_);
                post_.shutdown();
                sim_.destroy(gpu_);
                noiseLut_.destroy(gpu_);
                scene_.shutdown();
                ui::shutdownFonts();
                assets_.releaseTextures();
                gpu_.shutdown();
                exitCode_ = 1;
                return false;
            }
            embersReady_ = true;
        }
    }

    // Deterministic pre-roll: exact fixed 1/60 steps, no wall clock/input.
    runPreRoll(s);

    // Validation-facing single-box simulation preview (t-fire-sim-view). Runs
    // after pre-roll with the actual sim/light fields and exits; not part of
    // the interactive acceptance frames.
    if (!config_.opts.simViewPath.empty()) {
        std::string viewLine, viewErr;
        if (!renderSimView(gpu_, sim_, noiseLut_, config_,
                           config_.opts.simViewPath.c_str(), &viewLine, &viewErr)) {
            std::fprintf(stderr, "LabFire: sim-view failed: %s\n", viewErr.c_str());
            exitCode_ = 1;
        } else {
            std::printf("%s\n", viewLine.c_str());
            std::fflush(stdout);
        }
        s.stop = true;
        return true;
    }

    if (!config_.opts.stillPath.empty()) stillPending_ = true;

    if (config_.opts.probe) {
        // Scene/probe checks need one frame context (draw + readbacks), so
        // --probe runs its suite in the first onFrame before stopping.
        probeRun_ = true;
    }

    // Normal interactive frames must never synchronize; --still and --probe
    // keep the capture/diagnostic path allowed to read targets/fields.
    gpu_.setSyncAllowed(probeRun_ || !config_.opts.stillPath.empty());
    gpu_.takeSyncViolations();         // drop any pre-roll counters from the perf interval
    firstFrame_ = true;
    haveFirstFrameClock_ = false;
    lastFrameClock_ = std::chrono::steady_clock::now();
    ready_ = true;
    return true;
}

void App::runPreRoll(LabglShowcase& s)
{
    preRollPhase_ = true;
    const int steps = config_.opts.noSim ? 0 : preRollSteps(config_.opts.time);
    for (int i = 0; i < steps; ++i) {
        firing_ = config_.firingAtSimTime(clock_.simTime);
        stepSimulation((float)kSimDt);
        clock_.stepOnce();
        relight();
        updateEmbers((float)kSimDt);
    }
    // State visible to --still/--probe at the end of pre-roll.
    firing_ = config_.firingAtSimTime(clock_.simTime);
    if (dragonReady_) {
        dragon_.update(0.0f, clock_.simTime, (float)envelope_.fireLevel);
        sim_.setMouthJet(dragon_.mouthPosition(), dragon_.jetDirection());
    }
    drainDeterministicState();
    preRollPhase_ = false;
    (void)s;
}

void App::flushBodyEvents()
{
    Burnable* b = activeBody();
    if (!b) return;
    const auto evs = b->takeEvents();
    if (evs.empty()) return;
    if (config_.opts.eventos) {
        for (const auto& ev : evs)
            std::printf("EVENTO %.3f %s\n", ev.time, ev.text.c_str());
        std::fflush(stdout);
    }
}

Burnable* App::activeBody()
{
    return targetsReady_ ? targets_.active() : nullptr;
}

const Burnable* App::activeBody() const
{
    return targetsReady_ ? targets_.active() : nullptr;
}

void App::syncActiveTargetName()
{
    if (targetsReady_) {
        if (const char* key = targets_.activeKey()) config_.opts.target = key;
    }
}

bool App::nextTarget()
{
    if (!targetsReady_) return true;
    flushBodyEvents();
    std::string e;
    if (!targets_.next(gpu_, assets_, bodyKernels_, sim_, &e)) {
        if (!bodyFailed_) {
            std::fprintf(stderr, "LabFire: target switch failed: %s\n", e.c_str());
            bodyFailed_ = true;
            exitCode_ = 1;
        }
        return false;
    }
    syncActiveTargetName();
    return true;
}

bool App::resetTarget(bool syncReadbacks)
{
    if (!targetsReady_) return true;
    flushBodyEvents();
    std::string e;
    if (!targets_.resetActive(gpu_, assets_, bodyKernels_, sim_, &e, syncReadbacks)) {
        if (!bodyFailed_) {
            std::fprintf(stderr, "LabFire: target reset failed: %s\n", e.c_str());
            bodyFailed_ = true;
            exitCode_ = 1;
        }
        return false;
    }
    syncActiveTargetName();
    scene_.world().resetScorch();
    return true;
}

bool App::processScriptedTargetActions()
{
    if (!targetsReady_) return true;
    const double t = clock_.simTime;
    if (!nextAfterDone_ && config_.opts.nextAfter >= 0.0 &&
        t + 1.0e-9 >= config_.opts.nextAfter) {
        nextAfterDone_ = true;
        if (!nextTarget()) return false;
    }
    if (!resetAfterDone_ && config_.opts.resetAfter >= 0.0 &&
        t + 1.0e-9 >= config_.opts.resetAfter) {
        resetAfterDone_ = true;
        if (!resetTarget(preRollPhase_)) return false;
    }
    return true;
}

bool App::applyPendingTargetActions()
{
    if (!targetsReady_) {
        pendingNextTarget_ = false;
        pendingResetTarget_ = false;
        return true;
    }
    bool ok = true;
    if (pendingNextTarget_) {
        pendingNextTarget_ = false;
        ok = nextTarget() && ok;
    }
    if (pendingResetTarget_) {
        pendingResetTarget_ = false;
        ok = resetTarget(false) && ok;
    }
    return ok;
}

void App::updateBreath(float dt)
{
    // Port of reference scripts/main.gd::_scene_process_early / _scene_step
    // breath envelope (see scenes/dragon_scene.* for the shared formulas):
    // fire_level/fire_mid eases, jet front/tail advance, impact follows the
    // contact state, throat heat builds/decays and mouth smoke gates on the
    // tail leaving the mouth.
    const WorldConstants& wc = worldConstants();
    advanceSceneEnvelopes(envelope_, firing_, (double)dt,
                          (double)config_.sim.jet_speed, (double)wc.jetReach);
    config_.sim.mouth_smoke = (float)envelope_.mouthSmoke;
    config_.sim.jet_front = (float)envelope_.jetFront;
    config_.sim.jet_tail = (float)envelope_.jetTail;
}

void App::updateSceneLights()
{
    const WorldConstants& wc = worldConstants();
    const Vec3 mouth = dragonReady_ ? dragon_.mouthPosition() : wc.mouthPos;
    const Vec3 jetDir = dragonReady_ ? dragon_.jetDirection() : wc.jetDir;
    const Burnable* body = activeBody();
    const float bodyGlow = (body && !config_.opts.noRock) ? body->glow() : 0.0f;
    sceneLights_ = computeScenePointLights(config_, envelope_, clock_.simTime,
                                           wc.rockCenter, mouth, jetDir, bodyGlow);
}

void App::stepSimulation(float dt)
{
    if (!sim_.ready()) return;
    updateBreath(dt);
    if (dragonReady_) {
        // Reference main.gd::_scene_process_early updates the dragon once per
        // frame before the fixed step; our fixed-step port keeps deterministic
        // animation and feeds the dragon mouth/jet to sim/body/embers.
        dragon_.update(dt, clock_.simTime, (float)envelope_.fireLevel);
        sim_.setMouthJet(dragon_.mouthPosition(), dragon_.jetDirection());
    }
    if (!processScriptedTargetActions()) return;
    // Reference main.gd::_scene_step: sim.u.impact is attenuated to 20% once
    // the active target is done (the jet blast loses its solid obstacle), while
    // Burnable::update still receives the raw breath impact (heating/pool).
    {
        const Burnable* cur = activeBody();
        const double simImpact = envelope_.impact * ((cur && cur->done()) ? 0.2 : 1.0);
        config_.sim.impact = (float)simImpact;
    }
    const Vec3 bodyJetDir = dragonReady_ ? dragon_.jetDirection() : worldConstants().jetDir;
    if (targetsReady_) {
        const bool qHeld = keys_.isHeld('q') || keys_.isHeld('Q');
        const bool eHeld = keys_.isHeld('e') || keys_.isHeld('E');
        std::string terr;
        if (!targets_.spinStep(dt, qHeld, eHeld, gpu_, bodyKernels_, sim_, &terr)) {
            if (!bodyFailed_) {
                std::fprintf(stderr, "LabFire: target spin failed: %s\n", terr.c_str());
                bodyFailed_ = true;
                exitCode_ = 1;
            }
        }
        if (!targets_.stepActive(gpu_, bodyKernels_, sim_, 2.0 * (double)dt,
                                 clock_.simTime, (float)envelope_.impact,
                                 bodyJetDir, preRollPhase_, &terr)) {
            if (!bodyFailed_) {
                std::fprintf(stderr, "LabFire: burnable update failed: %s\n", terr.c_str());
                bodyFailed_ = true;
                exitCode_ = 1;
            }
        }
        flushBodyEvents();
    }
    std::string err;
    if (!sim_.step(config_, &err)) {
        if (!simFailed_) {
            std::fprintf(stderr, "LabFire: simulation step failed: %s\n", err.c_str());
            simFailed_ = true;
            exitCode_ = 1;
        }
    }
}

bool App::updateEmbers(float simDt)
{
    if (!embersReady_) return true;
    const WorldConstants& wc = worldConstants();
    const Burnable* body = (targetsReady_ && !config_.opts.noRock) ? targets_.active() : nullptr;
    const Vec3 mouth = dragonReady_ ? dragon_.mouthPosition() : wc.mouthPos;
    const Vec3 jetDir = dragonReady_ ? dragon_.jetDirection() : wc.jetDir;
    std::string e;
    if (!embers_.update(gpu_, config_, sim_, noiseLut_, body, simDt,
                        (float)envelope_.fireLevel, (float)envelope_.impact, mouth,
                        jetDir, config_.sim.jet_speed, &e)) {
        if (!embersFailed_) {
            std::fprintf(stderr, "LabFire: embers update failed: %s\n", e.c_str());
            embersFailed_ = true;
            exitCode_ = 1;
        }
        return false;
    }
    return true;
}

void App::relight()
{
    if (!sim_.ready()) return;
    std::string err;
    if (!sim_.relight(config_, &err)) {
        if (!relightFailed_) {
            std::fprintf(stderr, "LabFire: simulation relight failed: %s\n", err.c_str());
            relightFailed_ = true;
            exitCode_ = 1;
        }
    }
}

void App::drainDeterministicState()
{
    // Deterministic pre-roll end only: drain pending async body/ember
    // readback state here (never in the normal interactive loop).
    if (targetsReady_) {
        std::string e;
        if (!targets_.drainReadbacks(gpu_, &e) && !e.empty())
            std::fprintf(stderr, "LabFire: body readback drain: %s\n", e.c_str());
        flushBodyEvents();
    }
    // Release offline compute parameter buffers after the queue settles.
    gpu_.finishOfflineWork();
}

void App::updateInteractiveFiring()
{
    // Interactive mode combines scripted --autofire/--fire-for (wall time
    // after pre-roll; deterministic pre-roll evaluates the same rule on sim
    // time) with manual Space hold (reference main.gd::_unhandled_input
    // KEY_SPACE sets firing on press/release). Space held overrides the
    // schedule; releasing returns to it. Focus loss clears keys_ so Space
    // cannot stick.
    firing_ = config_.firingAtInteractiveTime(wallClock_, keys_.isHeld(' '));
}

void App::applyUiVisibility()
{
    // Panel is independent of H but --hud=0 hides the whole layer; Hud owns
    // the chrome/boot layer while TunablesPanel keeps its open/fold/scroll state.
    tunables_.setHudVisible(uiEnabled_);
    hud_.setHudVisible(uiEnabled_ && chromeVisible_);
}

void App::applyUiLanguage()
{
    config_.opts.language = ui::languageCode(language_);
    hud_.setLanguage(language_);
    tunables_.setLanguage(language_);
}

void App::setLanguage(ui::Language lang)
{
    language_ = lang;
    applyUiLanguage();
}

void App::renderUi(LabglShowcase& s)
{
    // Draw order: scene+post -> HUD hideable layer -> tunables panel -> boot
    // overlay. --hud=0 hides everything (clean captures).
    const bool chromeOn = uiEnabled_ && chromeVisible_;
    const bool panelOn = uiEnabled_ && tunables_.visible();
    if (!chromeOn && !panelOn) return;
    hud_.setViewport(s.fbW, s.fbH);
    tunables_.setViewport(s.fbW, s.fbH);
    if (chromeOn)
        hud_.updateHover(pointer_.logicalX, pointer_.logicalY, pointer_.insideWindow);
    tunables_.updateHover(pointer_.logicalX, pointer_.logicalY, pointer_.insideWindow);
    ui::beginFrame(s.fbW, s.fbH);
    if (chromeOn) hud_.draw();
    if (uiEnabled_) tunables_.draw();
    if (chromeOn) hud_.drawBoot();
    ui::endFrame();
}

void App::measureHudStats(float wallDt, int steps)
{
    if (hudDeterministic_) return;
    hudMeasureFrames_ += 1;
    hudMeasureSteps_ += steps;
    hudMeasureTime_ += std::max(0.0, (double)wallDt);
    if (hudMeasureTime_ >= 0.5) {
        hudFps_ = (float)((double)hudMeasureFrames_ / hudMeasureTime_);
        hudSimRate_ = (float)((double)hudMeasureSteps_ / hudMeasureTime_);
        hudMeasureTime_ = 0.0;
        hudMeasureFrames_ = 0;
        hudMeasureSteps_ = 0;
    }
}

void App::refreshHudState()
{
    HudState st;
    st.visible = uiEnabled_ && chromeVisible_;
    st.firing = firing_;
    if (hudDeterministic_) {
        st.fps = 60;
        st.sim_hz = 60;
    } else {
        st.fps = (int)std::lround(hudFps_);
        st.sim_hz = (int)std::lround(hudSimRate_);
    }
    st.grid[0] = config_.preset.grid[0];
    st.grid[1] = config_.preset.grid[1];
    st.grid[2] = config_.preset.grid[2];
    st.voxels_m = (float)config_.preset.cells / 1.0e6f;
    st.gpu_name = "Metal";
    st.preset_name = config_.preset.name;
    st.panel_visible = uiEnabled_ && tunables_.visible();
    st.corridor_enabled = false;
    if (hasActiveBody()) {
        const TargetHudState ts = targets_.hudState();
        st.target_name = ts.title;
        st.done_message = ts.doneMessage;
        st.remaining = std::clamp(1.0f - ts.melted, 0.0f, 1.0f);
        st.peak_celsius = (int)std::lround(ts.peakCelsius);
        st.target_done = ts.done;
        if (ts.parts.size() > 1) {
            st.parts.reserve(ts.parts.size());
            for (const BurnablePartReport& p : ts.parts) {
                HudPartRow row;
                row.label = p.label;
                row.celsius = p.celsius;
                row.state = p.state;
                row.fire_celsius = p.fireMaxCelsius;
                row.hit = p.hit;
                st.parts.push_back(std::move(row));
            }
        }
    } else {
        st.target_name.clear();
        st.done_message.clear();
        st.remaining = 1.0f;
        st.peak_celsius = 20;
        st.target_done = false;
    }
    hud_.setState(st);
}

void App::requestPresetSwitch(const std::string& name)
{
    if (name.empty()) return;
    if (name == config_.preset.name) return; // reference ignores active preset
    if (!findPreset(name.c_str())) {
        std::fprintf(stderr, "LabFire: unknown preset '%s' ignored\n", name.c_str());
        return;
    }
    pendingPreset_ = name;
    hasPendingPreset_ = true;
}

bool App::applyPendingPresetSwitch(LabglShowcase& s)
{
    if (!hasPendingPreset_) return true;
    const std::string name = pendingPreset_;
    pendingPreset_.clear();
    hasPendingPreset_ = false;
    std::string err;
    if (!rebuildForPreset(name.c_str(), &err)) {
        std::fprintf(stderr, "LabFire: preset rebuild '%s' failed: %s\n",
                     name.c_str(), err.c_str());
        exitCode_ = 1;
        s.stop = true;
        return false;
    }
    return true;
}

bool App::rebuildForPreset(const char* name, std::string* error)
{
    std::string e;
    if (!config_.selectPreset(name, &e)) {
        if (error) *error = e;
        return false;
    }
    // Keep panel/HUD state (open/folds/scroll/visibility) while rebinding the
    // live stores to the rebuilt Config.
    tunables_.bindConfig(config_);

    // Release preset-sized GPU resources in reverse init order.
    if (embersReady_ || embers_.ready()) embers_.destroy(gpu_);
    embersReady_ = false;
    embersFailed_ = false;
    if (targetsReady_) targets_.destroy(gpu_);
    targetsReady_ = false;
    bodyFailed_ = false;
    bodyKernels_.destroy(gpu_);
    if (volume_.ready()) volume_.shutdown(gpu_);
    volumeFailed_ = false;
    if (sim_.ready()) sim_.destroy(gpu_);
    simFailed_ = false;
    relightFailed_ = false;

    // Restart deterministic scene/clock state (interactive rebuild starts
    // cold at t=0: no synchronous pre-roll in the normal loop).
    clock_.reset();
    envelope_.reset();
    sceneLights_ = ScenePointLights{};
    firing_ = false;
    preRollPhase_ = false;
    pendingNextTarget_ = false;
    pendingResetTarget_ = false;
    nextAfterDone_ = config_.opts.nextAfter < 0.0;
    resetAfterDone_ = config_.opts.resetAfter < 0.0;
    scene_.world().resetScorch();
    scene_.camera().reset();
    if (!config_.opts.cam.empty())
        scene_.camera().applyPreset(config_.opts.cam.c_str());
    post_.resetTimeline();
    hudMeasureTime_ = 0.0;
    hudMeasureFrames_ = 0;
    hudMeasureSteps_ = 0;
    hudFps_ = 60.0f;
    hudSimRate_ = 60.0f;

    // Recreate compute pipelines for the new preset (GL/no-compute keeps the
    // debug scaffold path as in onInit).
    if (gpu_.computeAvailable()) {
        if (!sim_.init(gpu_, config_, noiseLut_, &e)) {
            if (error) *error = "sim: " + e;
            sim_.destroy(gpu_);
            return false;
        }
        if (!volume_.init(gpu_, &e)) {
            if (error) *error = "volume: " + e;
            volume_.shutdown(gpu_);
            sim_.destroy(gpu_);
            return false;
        }
        if (!config_.opts.noRock) {
            if (!bodyKernels_.init(gpu_, &e) ||
                !targets_.init(gpu_, assets_, bodyKernels_, sim_, config_, &e)) {
                if (error) *error = "targets: " + e;
                targets_.destroy(gpu_);
                bodyKernels_.destroy(gpu_);
                volume_.shutdown(gpu_);
                sim_.destroy(gpu_);
                return false;
            }
            targetsReady_ = true;
            syncActiveTargetName();
        }
        if (!config_.opts.noEmbers) {
            if (!embers_.init(gpu_, config_, &e)) {
                if (error) *error = "embers: " + e;
                embers_.destroy(gpu_);
                targets_.destroy(gpu_);
                targetsReady_ = false;
                bodyKernels_.destroy(gpu_);
                volume_.shutdown(gpu_);
                sim_.destroy(gpu_);
                return false;
            }
            embersReady_ = true;
        }
    }
    if (dragonReady_) {
        dragon_.resetAnimation();
        if (sim_.ready()) sim_.setMouthJet(dragon_.mouthPosition(), dragon_.jetDirection());
    }
    refreshHudState();
    hud_.animate(0.0f, hudDeterministic_);
    if (error) error->clear();
    return true;
}

void App::updateWorldScorch()
{
    const Burnable* b = activeBody();
    if (b && !config_.opts.noRock)
        scene_.world().setScorch(std::min(1.0f, b->exposure() * 0.06f));
}

bool App::renderSceneAndVolume(LabglShowcase& s, float sceneDt)
{
    updateWorldScorch();
    updateSceneLights();
    std::string err;
    SceneExtras extras;
    extras.noise = &noiseLut_;
    extras.sim = &sim_;
    extras.assets = &assets_;
    extras.simTime = clock_.simTime;
    if (dragonReady_ && !config_.opts.noDragon) extras.dragon = &dragon_;
    Burnable* b = activeBody();
    if (b && !config_.opts.noRock && b->gpuReady()) extras.body = b;
    if (embersReady_) extras.embers = &embers_;
    extras.pointLights = sceneLights_;
    if (!scene_.renderSceneWithExtras(config_, s.fbW, s.fbH, sceneDt,
                                      clock_.simTime, extras, &err)) {
        if (!sceneFailed_) {
            std::fprintf(stderr, "LabFire: scene render failed: %s\n", err.c_str());
            sceneFailed_ = true;
            exitCode_ = 1;
        }
        return false;
    }
    GLuint colorTex = scene_.target().colorTex;
    if (!config_.opts.noVolume && volume_.ready() && gpu_.computeAvailable()) {
        std::string verr;
        if (volume_.render(config_, scene_.frame(), sim_, noiseLut_,
                           s.fbW, s.fbH, scene_.target().colorTex,
                           scene_.target().depthTex, scene_.camera().revision(),
                           &verr)) {
            colorTex = volume_.compositeTexture();
        } else if (!volumeFailed_) {
            std::fprintf(stderr, "LabFire: volume render failed: %s\n", verr.c_str());
            volumeFailed_ = true;
            exitCode_ = 1;
        }
    }
    // Canonical LabFx post chain: source bridge -> auto exposure -> bloom ->
    // compose -> AgX/ACES tonemap (post_output.tonemap u8x4 display).
    if (post_.ready()) {
        std::string perr;
        if (post_.render(config_, colorTex, s.fbW, s.fbH, (float)kSimDt, &perr)) {
            const GLuint tonemap = post_.tonemapTexture();
            if (tonemap && scene_.presentDisplayTexture(tonemap, s.fbW, s.fbH, &err))
                return true;
            if (err.empty()) err = "post chain produced no tonemap texture";
        }
        if (!postFailed_) {
            std::fprintf(stderr, "LabFire: post chain render failed: %s\n", perr.c_str());
            postFailed_ = true;
            exitCode_ = 1;
        }
    }
    if (!scene_.presentColor(colorTex, config_, s.fbW, s.fbH, &err)) {
        if (!sceneFailed_) {
            std::fprintf(stderr, "LabFire: scene present failed: %s\n", err.c_str());
            sceneFailed_ = true;
            exitCode_ = 1;
        }
        return false;
    }
    return true;
}

void App::onFrame(LabglShowcase& s, float hostDt)
{
    (void)hostDt; // never use host fixed dt as wall clock for simulation pacing
    gpu_.beginFrame();

    // Scripted synthetic input (LABFIRE_INPUT_TEST, deterministic --still/
    // --probe only): dispatched once through the real App::handleEvent routing
    // before the first frame/render/probe.
    if (!syntheticInputApplied_ &&
        (config_.opts.probe || !config_.opts.stillPath.empty())) {
        syntheticInputApplied_ = true;
        if (syntheticInput_.valid && !syntheticInput_.events.empty()) {
            if (!applySyntheticInputOnce(s)) {
                exitCode_ = exitCode_ ? exitCode_ : 1;
                s.stop = true;
                gpu_.endFrame();
                pointer_.endFrame();
                keys_.endFrame();
                return;
            }
        }
    }

    // Optional --max-fps frame pacing (reference Engine.max_fps). Deterministic
    // probe/still frames use the single-frame path and never sleep.
    if (config_.opts.maxFps > 0 && !firstFrame_ && haveFirstFrameClock_) {
        const auto minFrame = std::chrono::duration_cast<std::chrono::steady_clock::duration>(
            std::chrono::duration<double>(1.0 / (double)config_.opts.maxFps));
        while (std::chrono::steady_clock::now() - lastFrameClock_ < minFrame)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    const auto now = std::chrono::steady_clock::now();
    double wallDt = 0.0;
    if (firstFrame_) {
        firstFrame_ = false;
        lastFrameClock_ = now;
        firstFrameClock_ = now;
        haveFirstFrameClock_ = true;
    } else {
        wallDt = std::chrono::duration<double>(now - lastFrameClock_).count();
        lastFrameClock_ = now;
    }
    if (wallDt < 0.0) wallDt = 0.0;
    wallClock_ += wallDt;

    if (probeRun_) {
        // Probe frame: render the drawable-sized test scene + volume, then run
        // the deterministic probe suite (readbacks allowed) and exit.
        if (dragonReady_) {
            dragon_.update(0.0f, clock_.simTime, (float)envelope_.fireLevel);
            sim_.setMouthJet(dragon_.mouthPosition(), dragon_.jetDirection());
        }
        updateEmbers(0.0f);
        renderSceneAndVolume(s, 0.0f);
        refreshHudState();
        hud_.animate(0.0f, true);
        exitCode_ = runProbes(s);
        if ((sceneFailed_ || volumeFailed_) && exitCode_ == 0) exitCode_ = 1;
        s.stop = true;
        gpu_.endFrame();
        pointer_.endFrame();
        keys_.endFrame();
        return;
    }

    // Collect HUD preset-chip clicks and the scripted --switch-to/--switch-after
    // hook (interactive only) and apply the runtime preset rebuild at frame
    // start before any simulation/render mutation (docs/ui-design.md §6.1).
    if (config_.opts.stillPath.empty()) {
        const std::string req = hud_.takePresetRequest();
        if (!req.empty()) requestPresetSwitch(req);
        if (!switchToDone_ && config_.opts.hasSwitchTo &&
            wallClock_ + 1.0e-9 >= config_.opts.switchAfter) {
            switchToDone_ = true;
            requestPresetSwitch(config_.opts.switchTo);
        }
        if (hasPendingPreset_ && !applyPendingPresetSwitch(s)) {
            gpu_.endFrame();
            pointer_.endFrame();
            keys_.endFrame();
            return;
        }
    }

    // Deterministic modes (--still) keep the pre-roll firing state;
    // interactive mode schedules --autofire/--fire-for on wall time.
    if (config_.opts.stillPath.empty()) updateInteractiveFiring();
    if (!applyPendingTargetActions()) {
        // Action failure is recorded on exitCode_/bodyFailed_; keep rendering
        // the current active target.
    }

    // Fixed-step accumulator per contract §9 (FixedStepClock). The capture
    // frame (still) runs no additional simulation step after pre-roll.
    int steps = 0;
    if (!stillPending_) {
        steps = clock_.dueSteps(wallDt, !config_.opts.noSim);
        for (int i = 0; i < steps; ++i) {
            stepSimulation((float)kSimDt);
            clock_.stepOnce();
            ++intervalSteps_;
        }
    }
    if (dragonReady_) {
        // Align the time-dependent dragon pose/mouth with the post-step clock.
        dragon_.update(0.0f, clock_.simTime, (float)envelope_.fireLevel);
        sim_.setMouthJet(dragon_.mouthPosition(), dragon_.jetDirection());
    }
    if (steps > 0) relight();
    updateEmbers((float)((double)steps * kSimDt));
    if (!hudDeterministic_) measureHudStats((float)wallDt, steps);
    refreshHudState();
    hud_.animate((float)wallDt, hudDeterministic_);

    renderSceneAndVolume(s, stillPending_ ? 0.0f : (float)wallDt);
    renderUi(s);

    ++intervalFrames_;
    intervalWall_ += wallDt;
    intervalFrameMs_.push_back((float)(wallDt * 1000.0));
    if (config_.opts.profile) {
        const double frameGpu = labgl_lastFrameGPUTime();
        if (frameGpu > 0.0) intervalGpuMs_.push_back(frameGpu * 1000.0);
    }
    if (config_.opts.profile) updateProfile(s, wallDt);

    if (!config_.opts.stillPath.empty() && stillPending_) {
        if (!captureStill(s)) exitCode_ = 1;
        stillPending_ = false;
        s.stop = true;
    }

    if (config_.opts.quitAfter >= 0.0 && haveFirstFrameClock_ && wallClock_ >= config_.opts.quitAfter)
        s.stop = true;

    gpu_.endFrame();
    pointer_.endFrame();
    keys_.endFrame();
}

bool App::captureStill(LabglShowcase& s)
{
    const int w = s.fbW;
    const int h = s.fbH;
    if (w <= 0 || h <= 0) {
        std::fprintf(stderr, "LabFire: --still has invalid framebuffer size %dx%d\n", w, h);
        return false;
    }
    std::vector<unsigned char> rgba((size_t)w * (size_t)h * 4u, 0);
    while (glGetError() != GL_NO_ERROR) {}
    lglReadTarget(0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
    const GLenum readErr = glGetError();
    if (readErr != GL_NO_ERROR) {
        std::fprintf(stderr, "LabFire: --still readback failed (GL error 0x%x)\n", (unsigned)readErr);
        return false;
    }

    const fs::path outPath(config_.opts.stillPath);
    std::error_code ec;
    if (outPath.has_parent_path()) {
        fs::create_directories(outPath.parent_path(), ec);
        if (ec) {
            std::fprintf(stderr, "LabFire: --still cannot create directory '%s': %s\n",
                         outPath.parent_path().string().c_str(), ec.message().c_str());
            return false;
        }
    }
    if (!labgl_writeImagePNG(config_.opts.stillPath.c_str(), w, h, rgba.data())) {
        std::fprintf(stderr, "LabFire: --still failed to write '%s'\n", config_.opts.stillPath.c_str());
        return false;
    }
    std::string hashErr;
    const std::string fileHash = sha256File(config_.opts.stillPath, &hashErr);
    if (fileHash.empty()) {
        std::fprintf(stderr, "LabFire: --still cannot hash '%s': %s\n",
                     config_.opts.stillPath.c_str(), hashErr.c_str());
        return false;
    }
    const uintmax_t bytes = fs::file_size(outPath, ec);
    const std::string pixelHash = sha256Hex(rgba.data(), rgba.size());
    const char* cam = config_.opts.cam.empty() ? "default" : config_.opts.cam.c_str();
    std::printf("SHOT path=%s w=%d h=%d bytes=%llu file_sha256=%s pixels_sha256=%s "
                "sim_t=%.3f frame=%llu preset=%s cam=%s target=%s firing=%d hud=%d\n",
                config_.opts.stillPath.c_str(), w, h, (unsigned long long)(ec ? 0 : bytes),
                fileHash.c_str(), pixelHash.c_str(), clock_.simTime,
                (unsigned long long)clock_.frame, config_.opts.preset.c_str(), cam,
                config_.opts.target.c_str(), firing_ ? 1 : 0, config_.opts.hud ? 1 : 0);
    std::fflush(stdout);
    stillWritten_ = true;
    return true;
}

int App::runProbes(LabglShowcase& s)
{
    (void)s;
    const Preset& pr = config_.preset;
    char giText[32];
    std::snprintf(giText, sizeof giText, "%.4g", config_.env.giGain);
    const std::string cfgFields =
        "preset=" + std::string(pr.name) +
        " grid=" + std::to_string(pr.grid[0]) + "x" + std::to_string(pr.grid[1]) + "x" +
        std::to_string(pr.grid[2]) +
        " cells=" + std::to_string(pr.cells) +
        " steps=" + std::to_string(pr.steps) +
        " jacobi=" + std::to_string(pr.jacobi) +
        " mac=" + std::to_string(pr.mac ? 1 : 0) +
        " solver=" + pr.solver +
        " embers=" + std::to_string(pr.embers) +
        " shadow=" + std::to_string(pr.shadow) +
        " tonemap=" + config_.env.tonemapName() +
        " gi=" + giText;
    std::printf("CONFIG %s time=%.3f pre_roll_steps=%llu hud=%d probe=1\n",
                cfgFields.c_str(), clock_.simTime, (unsigned long long)clock_.frame,
                config_.opts.hud ? 1 : 0);

    int pass = 0, fail = 0, skip = 0;
    auto check = [&](const char* id, bool ok, const std::string& fields) {
        if (ok) { ++pass; std::printf("PROBE PASS check=%s %s\n", id, fields.c_str()); }
        else    { ++fail; std::printf("PROBE FAIL check=%s %s\n", id, fields.c_str()); }
    };

    {
        std::string cfgErr;
        const bool cfgOk = config_.validate(&cfgErr);
        check("config.preset", cfgOk, cfgFields);
        if (!cfgOk && !cfgErr.empty())
            std::fprintf(stderr, "LabFire: configuration validation failed: %s\n", cfgErr.c_str());
        const ConfigSelfTestReport cfgRep = configSelfTest();
        for (const auto& c : cfgRep.cases) check(c.id.c_str(), c.pass, c.detail);
    }

    VerifyReport rep;
    std::string err;
    const bool verifyOk = assets_.verify(rep, true, &err);
    const bool manifestOk = rep.missingCore == 0 && verifyOk;
    check("assets.manifest", manifestOk,
          "files=" + std::to_string(rep.files) + " core=" + std::to_string(rep.coreFiles) +
          " stretch=" + std::to_string(rep.stretchFiles) +
          " missing_core=" + std::to_string(rep.missingCore) +
          " missing_stretch=" + std::to_string(rep.missingStretch));
    check("assets.sha256", verifyOk, "checked=" + std::to_string(rep.hashesChecked));
    check("assets.dimensions", verifyOk, "checked=" + std::to_string(rep.dimsChecked));
    check("assets.models", verifyOk, "checked=" + std::to_string(rep.modelsChecked));
    check("assets.embedded_images", verifyOk, "count=" + std::to_string(rep.embeddedImages));
    if (!verifyOk && !err.empty())
        std::fprintf(stderr, "LabFire: asset verification failed: %s\n", err.c_str());

    VerifyReport uploadRep;
    std::string uploadErr;
    const bool uploadOk = verifyOk && assets_.smokeUploadCore(uploadRep, &uploadErr);
    check("assets.upload_core", uploadOk,
          "uploaded=" + std::to_string(uploadRep.uploadedCore) +
          " errors=" + std::to_string(uploadOk ? 0 : 1));
    if (!uploadOk && !uploadErr.empty())
        std::fprintf(stderr, "LabFire: core asset upload failed: %s\n", uploadErr.c_str());

    // Contract §6/§12 data block sizes (vec4-only layout, compile-time asserts
    // plus this runtime table validation).
    {
        size_t blockCount = 0;
        const ParamBlockInfo* infos = paramBlockInfos(blockCount);
        std::string fields;
        for (size_t i = 0; i < blockCount; ++i) {
            if (!fields.empty()) fields += " ";
            fields += infos[i].name;
            fields += "=";
            fields += std::to_string(infos[i].bytes);
        }
        std::printf("DATA block_sizes %s\n", fields.c_str());
        std::string blockErr;
        const bool blocksOk = validateParamBlocks(&blockErr);
        check("data.blocks", blocksOk, fields + " vec4_only=1");
        if (!blocksOk && !blockErr.empty())
            std::fprintf(stderr, "LabFire: parameter block validation failed: %s\n", blockErr.c_str());
    }

    // Deterministic startup data assets: noise volume + blackbody LUT.
    {
        const NoiseLutCpuCheck cpuChk = noiseLutCpuCheck();
        if (noiseLut_.valid()) {
            const NoiseLutStats& ns = noiseLut_.stats();
            const bool noiseOk =
                ns.generated && cpuChk.wavesOk &&
                noiseLut_.noise.valid() && noiseLut_.noise.width == 64 &&
                noiseLut_.noise.height == 64 && noiseLut_.noise.depth == 64 &&
                noiseLut_.noise.format == GL_RGBA8 &&
                std::isfinite(ns.noiseMin) && std::isfinite(ns.noiseMax) &&
                std::isfinite(ns.noiseMean) &&
                ns.noiseMin >= 0.0f && ns.noiseMax <= 1.0f &&
                ns.noiseMean >= 0.0f && ns.noiseMean <= 1.0f &&
                ns.noiseNonConst && ns.noiseHash != 0;
            char noiseData[256];
            std::snprintf(noiseData, sizeof noiseData,
                          "noise_hash=%016llx min=%.4g max=%.4g mean=%.4g nonconst=%d",
                          (unsigned long long)ns.noiseHash, ns.noiseMin, ns.noiseMax,
                          ns.noiseMean, ns.noiseNonConst ? 1 : 0);
            std::printf("DATA %s\n", noiseData);
            char noiseDetail[384];
            std::snprintf(noiseDetail, sizeof noiseDetail,
                          "%s dims=64x64x64 format=RGBA8 sampler=linear_repeat waves=209 vec4=3344 waves_ok=%d",
                          noiseData, cpuChk.wavesOk ? 1 : 0);
            check("data.noise", noiseOk, noiseDetail);

            auto nearSample = [](const Color3f& got, const Color3f& ref) {
                auto one = [](float a, float b) {
                    const double tol = std::max(0.005, 0.01 * std::fabs(double(b)));
                    return std::fabs(double(a) - double(b)) <= tol;
                };
                return one(got.r, ref.r) && one(got.g, ref.g) && one(got.b, ref.b);
            };
            const Color3f ref0 = blackbodyFireColor(0.0);
            const Color3f ref05 = blackbodyFireColor(0.5);
            const Color3f ref1 = blackbodyFireColor(1.0);
            const Color3f ref15 = blackbodyFireColor(1.5);
            const Color3f ref2 = blackbodyFireColor(2.0);
            const bool t0Zero = std::fabs(ns.lutT0.r) <= 1e-4f &&
                                std::fabs(ns.lutT0.g) <= 1e-4f &&
                                std::fabs(ns.lutT0.b) <= 1e-4f;
            const bool lutSamplesOk = nearSample(ns.lutT0, ref0) &&
                                      nearSample(ns.lutT05, ref05) &&
                                      nearSample(ns.lutT1, ref1) &&
                                      nearSample(ns.lutT15, ref15) &&
                                      nearSample(ns.lutT2, ref2);
            const bool lutOk =
                ns.generated && cpuChk.lutOk && noiseLut_.lut.valid() &&
                noiseLut_.lut.width == 256 && noiseLut_.lut.height == 1 &&
                noiseLut_.lut.depth == 1 && noiseLut_.lut.format == GL_RGBA16F &&
                ns.lutHash != 0 && t0Zero && lutSamplesOk && ns.lutAlphaOne;
            char lutData[512];
            std::snprintf(lutData, sizeof lutData,
                          "lut_hash=%016llx size=256 t0=(%.4f,%.4f,%.4f) t05=(%.4f,%.4f,%.4f) "
                          "t1=(%.4f,%.4f,%.4f) t15=(%.4f,%.4f,%.4f) t2=(%.4f,%.4f,%.4f) alpha1=%d",
                          (unsigned long long)ns.lutHash,
                          ns.lutT0.r, ns.lutT0.g, ns.lutT0.b,
                          ns.lutT05.r, ns.lutT05.g, ns.lutT05.b,
                          ns.lutT1.r, ns.lutT1.g, ns.lutT1.b,
                          ns.lutT15.r, ns.lutT15.g, ns.lutT15.b,
                          ns.lutT2.r, ns.lutT2.g, ns.lutT2.b,
                          ns.lutAlphaOne ? 1 : 0);
            std::printf("DATA %s\n", lutData);
            char lutDetail[640];
            std::snprintf(lutDetail, sizeof lutDetail,
                          "%s format=RGBA16F sampler=linear_clamp half=1 ref_formula=%d",
                          lutData, (cpuChk.lutOk && lutSamplesOk) ? 1 : 0);
            check("data.lut", lutOk, lutDetail);
            check("data.bind_smoke", ns.bindSmoke, "noise_repeat_wrap=1 lut_t1=1 lut_t2=1");
            if (config_.opts.profile) {
                char timing[128];
                std::snprintf(timing, sizeof timing, "noise_ms=%.2f lut_ms=%.2f", ns.noiseMs, ns.lutMs);
                check("data.timing", ns.noiseMs >= 0.0f && ns.lutMs >= 0.0f, timing);
            }
        } else if (!gpu_.computeAvailable()) {
            ++skip;
            std::printf("PROBE SKIP check=data.noise reason=no_compute\n");
            ++skip;
            std::printf("PROBE SKIP check=data.lut reason=no_compute\n");
            ++skip;
            std::printf("PROBE SKIP check=data.bind_smoke reason=no_compute\n");
        } else {
            check("data.noise", false, "generated=0");
            check("data.lut", false, "generated=0");
            check("data.bind_smoke", false, "generated=0");
        }
    }

    // GPU helper self-test (contract §12): fields, formats, bindings,
    // readback ring, ping-pong, compile diagnostics, teardown. GL on macOS has
    // no compute stage: skip cleanly instead of failing.
    if (gpu_.computeAvailable()) {
        GpuSelfTestReport gpuRep = gpu_.selfTest();
        if (!gpuRep.ran) {
            ++skip;
            std::printf("PROBE SKIP check=gpu.selftest reason=no_compute\n");
        } else {
            for (const auto& c : gpuRep.cases)
                check(c.id.c_str(), c.pass, c.detail);
        }
    } else {
        ++skip;
        std::printf("PROBE SKIP check=gpu.selftest reason=no_compute\n");
    }

    // UI kit + sample panel unit checks (pure coordinate/hit/state math) and
    // font readiness. Font missing disables text (shapes still render), so the
    // font check is SKIP, not FAIL.
    {
        ui::UiSelfTestReport uiRep = ui::uiSelfTest();
        for (const auto& c : uiRep.cases) check(c.id.c_str(), c.pass, c.detail);
        for (const auto& c : SampleUi::selfTest()) check(c.id.c_str(), c.pass, c.detail);
        for (const auto& c : TunablesPanel::selfTest())
            check(c.id.c_str(), c.pass, c.detail);
        for (const auto& c : Hud::selfTest()) check(c.id.c_str(), c.pass, c.detail);
        {
            // Actual panel instance initialized from CLI/--panel/--hud and
            // bound to the live Config stores.
            bool liveOk = tunables_.model().sectionCount() == 5 &&
                          tunables_.model().totalRows() == 44;
            for (const auto& sec : tunables_.model().sections()) {
                for (const auto& item : sec.items) {
                    float cv = 0.0f;
                    if (!item.key.empty() &&
                        config_.getTunable(item.key.c_str(), cv)) {
                        if (!(std::fabs(item.value() - cv) <= 1.0e-5f)) liveOk = false;
                    } else {
                        liveOk = false;
                    }
                }
            }
            const bool scriptedInput = syntheticInputApplied_ && syntheticInput_.valid &&
                                       !syntheticInput_.events.empty();
            const bool expectVisible = scriptedInput
                ? (uiEnabled_ && tunables_.panelOpen())
                : (config_.opts.hud && config_.opts.panel);
            const bool expectPanelHud = scriptedInput ? uiEnabled_ : config_.opts.hud;
            liveOk = liveOk && tunables_.visible() == expectVisible &&
                     tunables_.hudVisible() == expectPanelHud;
            char tbuf[256];
            std::snprintf(tbuf, sizeof tbuf,
                          "sections=%zu rows=%zu visible=%d open=%d hud=%d "
                          "folded0=%d scroll=%.1f active=%d:%d live=1",
                          tunables_.model().sectionCount(),
                          tunables_.model().totalRows(),
                          tunables_.visible() ? 1 : 0,
                          tunables_.panelOpen() ? 1 : 0,
                          tunables_.hudVisible() ? 1 : 0,
                          tunables_.model().folded(0) ? 1 : 0,
                          tunables_.effectiveScroll(),
                          tunables_.activeSection(), tunables_.activeRow());
            check("ui.tunables", liveOk, tbuf);
        }
        {
            // Actual HUD state from live sim/config/targets in deterministic
            // probe mode (nominal 60 fps/60 Hz, boot hidden, exact done alpha).
            refreshHudState();
            hud_.animate(0.0f, true);
            const HudState& hs = hud_.state();
            const bool scriptedInput = syntheticInputApplied_ && syntheticInput_.valid &&
                                       !syntheticInput_.events.empty();
            const bool expectHudVisible = scriptedInput ? (uiEnabled_ && chromeVisible_)
                                                        : config_.opts.hud;
            bool hudOk = hs.fps == 60 && hs.sim_hz == 60 &&
                         hs.grid[0] == config_.preset.grid[0] &&
                         hs.grid[1] == config_.preset.grid[1] &&
                         hs.grid[2] == config_.preset.grid[2] &&
                         hs.preset_name == config_.preset.name &&
                         hs.gpu_name == "Metal" &&
                         std::fabs(hs.voxels_m -
                                   (float)config_.preset.cells / 1.0e6f) < 1.0e-4f &&
                         hs.visible == expectHudVisible &&
                         hs.firing == firing_ &&
                         hs.boot_visible == false && hs.boot_alpha == 0.0f &&
                         hs.done_alpha == (hs.target_done ? 1.0f : 0.0f) &&
                         hud_.chipCount() == 7 &&
                         hs.panel_visible == tunables_.visible();
            if (hasActiveBody()) {
                const TargetHudState ts = targets_.hudState();
                const float expectRem = std::clamp(1.0f - ts.melted, 0.0f, 1.0f);
                const int expectPeak = (int)std::lround(ts.peakCelsius);
                const int expectParts = ts.parts.size() > 1 ? (int)ts.parts.size() : 0;
                hudOk = hudOk && hs.target_name == ts.title &&
                        hs.done_message == ts.doneMessage &&
                        std::fabs(hs.remaining - expectRem) < 1.0e-4f &&
                        hs.peak_celsius == expectPeak &&
                        hs.target_done == ts.done &&
                        (int)hs.parts.size() == expectParts;
                if (ts.parts.size() > 1) {
                    for (size_t i = 0; i < ts.parts.size() && hudOk; ++i) {
                        const BurnablePartReport& p = ts.parts[i];
                        const HudPartRow& row = hs.parts[i];
                        hudOk = hudOk && row.label == p.label &&
                                row.celsius == p.celsius && row.state == p.state &&
                                row.fire_celsius == p.fireMaxCelsius &&
                                row.hit == p.hit;
                    }
                }
            } else {
                hudOk = hudOk && hs.target_name.empty() && hs.parts.empty() &&
                        hs.peak_celsius == 20 && !hs.target_done;
            }
            char hbuf[320];
            std::snprintf(hbuf, sizeof hbuf,
                          "visible=%d preset=%s grid=%dx%dx%d voxels=%.1f "
                          "fps=%d sim_hz=%d firing=%d target=%s parts=%d done=%d "
                          "alpha=%.1f boot=%d chips=%d panel=%d",
                          hs.visible ? 1 : 0, hs.preset_name.c_str(),
                          hs.grid[0], hs.grid[1], hs.grid[2], (double)hs.voxels_m,
                          hs.fps, hs.sim_hz, hs.firing ? 1 : 0,
                          hs.target_name.empty() ? "-" : hs.target_name.c_str(),
                          (int)hs.parts.size(), hs.target_done ? 1 : 0,
                          (double)hs.done_alpha, hs.boot_visible ? 1 : 0,
                          hud_.chipCount(), hs.panel_visible ? 1 : 0);
            check("ui.hud", hudOk, hbuf);
        }
        if (ui::fontsReady()) {
            const float w1 = ui::textWidth(12.0f, "abc");
            const float w2 = ui::textWidth(12.0f, "abc");
            const bool ok = w1 > 0.0f && w1 == w2;
            char detail[96];
            std::snprintf(detail, sizeof detail, "ready=1 size=12 width=%.2f deterministic=1", w1);
            check("ui.font", ok, detail);
        } else {
            ++skip;
            std::printf("PROBE SKIP check=ui.font reason=font_missing\n");
        }
    }

    // Simulation core deterministic GPU checks (gas advection + velocity/
    // forces). Runs on isolated tiny fields; all temp resources are released
    // before returning so gpu.teardown stays leak-free.
    if (gpu_.computeAvailable() && noiseLut_.valid()) {
        const SimSelfTestReport simRep = runSimSelfTests(gpu_, noiseLut_);
        if (!simRep.ran) {
            ++skip;
            std::printf("PROBE SKIP check=sim.selftest reason=no_compute\n");
        } else {
            for (const auto& c : simRep.cases)
                check(c.id.c_str(), c.pass, c.detail);
        }
    } else {
        ++skip;
        std::printf("PROBE SKIP check=sim.selftest reason=no_compute\n");
    }

    // Live simulation diagnostics: SIM / SIMAXIS / LIGHT records and the P0
    // solver/light hard checks from docs/verification-plan.md §3.2.
    {
        const bool compute = gpu_.computeAvailable() && sim_.ready();
        const bool noSim = config_.opts.noSim;
        const uint64_t steps = clock_.frame;
        const bool fireScheduled =
            config_.opts.autofireSet && config_.opts.fireFor > 0.0;
        const bool activeSim = compute && !noSim && steps > 0;
        const bool activeFire = activeSim && fireScheduled;

        auto skipActive = [&](const char* reason) {
            ++skip;
            std::printf("PROBE SKIP check=sim.divergence reason=%s\n", reason);
            ++skip;
            std::printf("PROBE SKIP check=sim.fields reason=%s\n", reason);
            ++skip;
            std::printf("PROBE SKIP check=sim.axis reason=%s\n", reason);
            ++skip;
            std::printf("PROBE SKIP check=light.active reason=%s\n", reason);
        };

        if (!compute) {
            skipActive("no_compute");
        } else if (noSim) {
            SimProbeData pd;
            std::string pe;
            const bool ok = sim_.measureProbe(config_, &pd, &pe);
            const bool inert = ok && steps == 0 &&
                pd.gasMax == 0.0f && pd.gasMin == 0.0f && pd.sootMax == 0.0f &&
                pd.velMax == 0.0f && pd.prsMax == 0.0f &&
                pd.lightMax == 0.0f && pd.lightMean == 0.0f &&
                pd.farMax == 0.0f && pd.farMean == 0.0f &&
                pd.moonMin == 0.0f && pd.moonMax == 0.0f && pd.finite;
            char buf[320];
            std::snprintf(buf, sizeof buf,
                          "steps=0 gas_max=%.4g gas_min=%.4g vel_max=%.4g "
                          "prs_max=%.4g light_max=%.4g far_max=%.4g "
                          "moon_min=%.4g moon_max=%.4g finite=%d inert=%d",
                          pd.gasMax, pd.gasMin, pd.velMax, pd.prsMax,
                          pd.lightMax, pd.farMax, pd.moonMin, pd.moonMax,
                          pd.finite ? 1 : 0, inert ? 1 : 0);
            check("sim.no_sim", inert, buf);
            const bool lightInert = ok && pd.lightMax == 0.0f &&
                pd.lightMean == 0.0f && pd.farMax == 0.0f &&
                pd.farMean == 0.0f && pd.moonMin == 0.0f && pd.moonMax == 0.0f;
            check("light.no_sim", lightInert, buf);
            skipActive("disabled");
        } else if (!activeSim || !activeFire) {
            // No pre-roll steps or no deterministic fire schedule: solver/light
            // active-fire bounds do not apply (verification-plan §3.2).
            skipActive("disabled");
        } else {
            SimProbeData pd;
            std::string pe;
            const bool measured = sim_.measureProbe(config_, &pd, &pe);
            if (!measured && !pe.empty())
                std::fprintf(stderr, "LabFire: sim probe readback failed: %s\n", pe.c_str());

            const double divBefore = pd.diag.divBefore;
            const double divAfter = pd.diag.divAfter;
            const double jacResid = pd.diag.jacobiResid;
            const double divPct = 100.0 * divAfter / std::max(divBefore, 1e-9);
            const double jacPct = 100.0 * jacResid / std::max(divBefore, 1e-9);
            std::printf(
                "SIM t=%.3f steps=%llu grid=%dx%dx%d div_before=%.4g div_after=%.4g "
                "div_after_pct=%.4g jacobi_resid=%.4g jacobi_pct=%.4g free_cells=%d "
                "gas_max=%.4g gas_min=%.4g soot_max=%.4g vel_max=%.4g prs_max=%.4g "
                "finite=%d hash=%016llx\n",
                clock_.simTime, (unsigned long long)steps,
                config_.preset.grid[0], config_.preset.grid[1], config_.preset.grid[2],
                divBefore, divAfter, divPct, jacResid, jacPct, pd.diag.freeCells,
                pd.gasMax, pd.gasMin, pd.sootMax, pd.velMax, pd.prsMax,
                (pd.finite && pd.valid) ? 1 : 0, (unsigned long long)pd.hash);

            // Per-preset ceilings from verification-plan §3.2 (colocada is
            // optional/non-gating: div_after ceiling 60%).
            double maxJac = 100.0, maxDiv = 100.0;
            const std::string& pn = config_.preset.name;
            if (pn == "potato") { maxJac = 40.0; maxDiv = 42.0; }
            else if (pn == "low") { maxJac = 30.0; maxDiv = 32.0; }
            else if (pn == "medium") { maxJac = 24.0; maxDiv = 26.0; }
            else if (pn == "high") { maxJac = 20.0; maxDiv = 22.0; }
            else if (pn == "ultra") { maxJac = 16.0; maxDiv = 18.0; }
            else if (pn == "inferno") { maxJac = 12.0; maxDiv = 14.0; }
            else if (pn == "cataclismo") { maxJac = 10.0; maxDiv = 12.0; }
            const char* solver = config_.preset.solver.c_str();
            if (config_.preset.solver == "colocada") maxDiv = 60.0;
            const bool divOk = measured && pd.diag.finite && pd.diag.freeCells > 0 &&
                divBefore > 0.0 && divAfter <= divBefore &&
                jacPct <= maxJac && divPct <= maxDiv;
            char buf[512];
            std::snprintf(buf, sizeof buf,
                          "div_before=%.4g div_after=%.4g div_after_pct=%.4g "
                          "jacobi_resid=%.4g jacobi_pct=%.4g free_cells=%d "
                          "iterations=%d solver=%s max_jacobi_pct=%.4g max_div_after_pct=%.4g",
                          divBefore, divAfter, divPct, jacResid, jacPct,
                          pd.diag.freeCells, pd.diag.iterations, solver, maxJac, maxDiv);
            check("sim.divergence", divOk, buf);

            const bool fieldsOk = measured && pd.finite &&
                pd.gasMax >= 0.02f && pd.gasMax <= 4.0f &&
                pd.gasMin >= 0.0f &&
                pd.sootMax > 0.0f && pd.sootMax <= 5.0f &&
                pd.velMax > 0.01f && pd.velMax <= 150.0f &&
                std::isfinite(pd.prsMax);
            std::snprintf(buf, sizeof buf,
                          "gas_max=%.4g gas_min=%.4g soot_max=%.4g vel_max=%.4g "
                          "prs_max=%.4g finite=%d",
                          pd.gasMax, pd.gasMin, pd.sootMax, pd.velMax, pd.prsMax,
                          (measured && pd.finite) ? 1 : 0);
            check("sim.fields", fieldsOk, buf);

            // SIMAXIS: reference measure_axis through ROCK_CENTER+(0,0.15,0),
            // x offsets -0.8..1.6 step 0.1 (25 samples).
            std::vector<SimAxisSample> samples;
            std::string ae;
            const bool axisMeasured = sim_.measureAxis(config_, &samples, &ae);
            if (!axisMeasured && !ae.empty())
                std::fprintf(stderr, "LabFire: sim axis probe failed: %s\n", ae.c_str());
            float minTemp = 1.0e30f, maxTemp = -1.0e30f;
            float maxSpeed = -1.0e30f, maxSootAxis = -1.0e30f;
            bool axisFinite = axisMeasured && samples.size() == 25;
            std::string axisList;
            for (size_t i = 0; i < samples.size(); ++i) {
                const SimAxisSample& s = samples[i];
                if (!std::isfinite(s.temp) || !std::isfinite(s.speed) ||
                    !std::isfinite(s.soot))
                    axisFinite = false;
                minTemp = std::min(minTemp, s.temp);
                maxTemp = std::max(maxTemp, s.temp);
                maxSpeed = std::max(maxSpeed, s.speed);
                maxSootAxis = std::max(maxSootAxis, s.soot);
                char tok[96];
                std::snprintf(tok, sizeof tok, "%s%.2f:%.4g/%.4g",
                              i ? "," : "", s.x, s.temp, s.speed);
                axisList += tok;
            }
            std::printf(
                "SIMAXIS samples=%zu min_temp=%.4g max_temp=%.4g max_speed=%.4g "
                "max_soot=%.4g axis=%s\n",
                samples.size(), minTemp, maxTemp, maxSpeed, maxSootAxis,
                axisList.c_str());
            const bool axisOk = axisFinite && samples.size() == 25 &&
                maxTemp >= 0.02f && maxTemp <= 4.0f &&
                maxSpeed >= 0.02f && maxSpeed <= 150.0f;
            std::snprintf(buf, sizeof buf,
                          "samples=%zu min_temp=%.4g max_temp=%.4g max_speed=%.4g "
                          "max_soot=%.4g finite=%d",
                          samples.size(), minTemp, maxTemp, maxSpeed, maxSootAxis,
                          axisFinite ? 1 : 0);
            if (hasActiveBody() && !config_.opts.noRock) {
                // The axis crosses the solid active target (fire is masked
                // inside it); keep the SIMAXIS diagnostic but the P0 solver
                // bound applies to the --no-rock isolation run.
                ++skip;
                std::printf("PROBE SKIP check=sim.axis reason=body_active\n");
            } else {
                check("sim.axis", axisOk, buf);
            }

            std::printf(
                "LIGHT light_max=%.4g light_mean=%.4g far_max=%.4g far_mean=%.4g "
                "moon_min=%.4g moon_max=%.4g finite=%d\n",
                pd.lightMax, pd.lightMean, pd.farMax, pd.farMean,
                pd.moonMin, pd.moonMax, (measured && pd.finite) ? 1 : 0);
            const bool moonShadowOk = pd.sootMax <= 0.001f || pd.moonMin < 0.999f;
            const bool lightOk = measured && pd.finite &&
                pd.lightMax > 0.01f && pd.lightMean > 0.0f &&
                pd.farMax > 0.001f && pd.farMean > 0.0f &&
                pd.moonMin >= 0.0f && pd.moonMax <= 1.0001f && moonShadowOk;
            std::snprintf(buf, sizeof buf,
                          "light_max=%.4g light_mean=%.4g far_max=%.4g far_mean=%.4g "
                          "moon_min=%.4g moon_max=%.4g soot_max=%.4g finite=%d moon_shadow=%d",
                          pd.lightMax, pd.lightMean, pd.farMax, pd.farMean,
                          pd.moonMin, pd.moonMax, pd.sootMax,
                          (measured && pd.finite) ? 1 : 0, moonShadowOk ? 1 : 0);
            check("light.active", lightOk, buf);
        }
        if (compute) gpu_.finishOfflineWork();
    }

    // GPU embers (t-fire-embers): EMBERS record and count/active/disabled
    // checks per docs/verification-plan.md §3.2.
    {
        const bool compute = gpu_.computeAvailable();
        const float vol = config_.env.emitterVolume;
        const int baseEmbers = config_.preset.embers;
        const int expected = (int)std::lround((double)baseEmbers * (double)vol);
        const int maxExpected = (int)std::lround((double)baseEmbers * 2.0);
        const bool activeFire = clock_.frame > 0 && !config_.opts.noSim &&
                                config_.opts.autofireSet && config_.opts.fireFor > 0.0;
        if (!compute) {
            std::printf("EMBERS count=0 emitter_volume=%.4g emitted=0 max_speed=0 "
                        "finite=1 hash=0\n", (double)vol);
            ++skip;
            std::printf("PROBE SKIP check=embers.count reason=no_compute\n");
            ++skip;
            std::printf("PROBE SKIP check=embers.active reason=no_compute\n");
            ++skip;
            std::printf("PROBE SKIP check=embers.collision reason=no_compute\n");
        } else if (config_.opts.noEmbers || !embersReady_) {
            const bool disabled = !embersReady_ && embers_.count() == 0 &&
                                  !embers_.drawEnabled();
            std::printf("EMBERS count=0 emitter_volume=%.4g emitted=0 max_speed=0 "
                        "finite=1 hash=0\n", (double)vol);
            check("embers.disabled", disabled, "count=0 emitted=0 draw=0");
            ++skip;
            std::printf("PROBE SKIP check=embers.count reason=disabled\n");
            ++skip;
            std::printf("PROBE SKIP check=embers.active reason=disabled\n");
            ++skip;
            std::printf("PROBE SKIP check=embers.collision reason=disabled\n");
        } else {
            EmberProbeData ep;
            std::string ee;
            std::vector<float> bodyField;
            const float* bodyFieldPtr = nullptr;
            Vec3 bMin{}, bSize{};
            float bMargin = 0.0f;
            const Burnable* eb = activeBody();
            if (eb && !config_.opts.noRock && eb->gpuReady() &&
                !eb->done() && sim_.bodyTex().valid()) {
                const Field3D& bf = sim_.bodyTex();
                const size_t fb = (size_t)bf.width * (size_t)bf.height *
                                  (size_t)bf.depth * 4u * sizeof(float);
                bodyField.resize(fb / sizeof(float));
                std::string be;
                if (gpu_.readFieldSync(sim_.bodyTex(), bodyField.data(), fb,
                                       GL_RGBA, GL_FLOAT, &be)) {
                    bodyFieldPtr = bodyField.data();
                    bMin = eb->volumeMin();
                    bSize = eb->volumeSize();
                    const BurnableMaterial* bm = eb->bodyMaterial();
                    bMargin = bm ? bm->solidMargin : 0.0f;
                } else {
                    bodyField.clear();
                }
            }
            const bool measured = embers_.probe(gpu_, &ep, &ee, bodyFieldPtr, bMin,
                                                bSize, bMargin);
            if (!measured && !ee.empty())
                std::fprintf(stderr, "LabFire: embers probe readback failed: %s\n", ee.c_str());
            std::printf("EMBERS count=%d emitter_volume=%.4g emitted=%d max_speed=%.4g "
                        "finite=%d hash=%016llx\n",
                        ep.count, (double)ep.emitterVolume, ep.emitted,
                        (double)ep.maxSpeed, ep.finite ? 1 : 0,
                        (unsigned long long)ep.hash);
            const bool countOk = measured && ep.valid && ep.count == expected &&
                                 ep.count >= 0 && ep.count <= maxExpected + 1 &&
                                 std::fabs((double)ep.emitterVolume - (double)vol) <= 1.0e-4;
            char ebuf[320];
            std::snprintf(ebuf, sizeof ebuf,
                          "count=%d expected=%d emitter_volume=%.4g base_embers=%d capacity=%d",
                          ep.count, expected, (double)ep.emitterVolume, baseEmbers,
                          ep.capacity);
            check("embers.count", countOk, ebuf);
            if (!activeFire) {
                ++skip;
                std::printf("PROBE SKIP check=embers.active reason=no_fire\n");
            } else {
                const bool activeOk = measured && ep.valid && ep.emitted > 0 &&
                    ep.finite && ep.maxSpeed >= 0.0f && ep.maxSpeed <= 200.0f &&
                    ep.count >= 0 && ep.count <= maxExpected + 1 &&
                    embers_.drawEnabled();
                std::snprintf(ebuf, sizeof ebuf,
                              "count=%d emitted=%d max_speed=%.4g finite=%d hash=%016llx draw=%d",
                              ep.count, ep.emitted, (double)ep.maxSpeed,
                              ep.finite ? 1 : 0, (unsigned long long)ep.hash,
                              embers_.drawEnabled() ? 1 : 0);
                check("embers.active", activeOk, ebuf);
            }
            if (!activeFire || ep.emitted <= 0) {
                ++skip;
                std::printf("PROBE SKIP check=embers.collision reason=no_fire\n");
            } else if (ep.collision.ran) {
                std::printf("EMBERS_COLLISION inside_volume=%d near_surface=%d "
                            "inside_solid=%d min_sd=%.4g\n",
                            ep.collision.insideVolume, ep.collision.nearSurface,
                            ep.collision.insideSolid, (double)ep.collision.minSd);
                const bool collisionOk = ep.collision.insideVolume > 0 &&
                    ep.collision.nearSurface > 0 && ep.collision.minSd > -0.12f;
                std::snprintf(ebuf, sizeof ebuf,
                              "inside_volume=%d near_surface=%d inside_solid=%d min_sd=%.4g",
                              ep.collision.insideVolume, ep.collision.nearSurface,
                              ep.collision.insideSolid, (double)ep.collision.minSd);
                check("embers.collision", collisionOk, ebuf);
            } else {
                ++skip;
                std::printf("PROBE SKIP check=embers.collision reason=no_body\n");
            }
        }
    }

    // Scene pipeline self-tests (camera, shaders, HDR color + depth target,
    // depth texture sampling, placeholder present, resize and main target).
    {
        SceneSelfTestReport sr;
        std::string se;
        const bool ok = scene_.runSelfTest(s.fbW, s.fbH, &sr, &se);
        if (!ok && !se.empty())
            std::fprintf(stderr, "LabFire: scene self-test failed: %s\n", se.c_str());
        if (!sr.ran) {
            check("scene.selftest", false, "ran=0");
        } else {
            for (const auto& c : sr.cases) check(c.id.c_str(), c.pass, c.detail);
        }
    }

    // Night world (t-fire-world-night): geometry/shaders, lights, camera
    // orbit input, moon shadow map and render state.
    {
        WorldGeometryStats gs;
        std::string we;
        const bool gok = scene_.world().probeGeometry(&gs, &we);
        if (!gok && !we.empty())
            std::fprintf(stderr, "LabFire: world geometry probe: %s\n", we.c_str());
        const bool metal = gpu_.computeAvailable();
        const bool geomOk = gok && gs.valid &&
                            gs.groundExtent == World::kGroundExtent &&
                            gs.ridgeTriangles == 880 && gs.ridgeVertices == 2640 &&
                            gs.ridgeMinHeight >= 3.0f && gs.ridgeMaxHeight <= 52.0f &&
                            (!metal || (gs.renderEnabled && gs.shaders == 5 &&
                                        gs.groundTexture && gs.drawCalls >= 3 &&
                                        gs.shadowSize == config_.preset.shadow));
        char gbuf[420];
        std::snprintf(gbuf, sizeof gbuf,
                      "valid=%d render=%d shaders=%d draws=%d ground=%.0fx%.0f "
                      "ground_tex=%d ridge_rings=%d ridge_segs=%d ridge_tris=%d "
                      "ridge_verts=%d ridge_h=(%.1f..%.1f) shadow_size=%d scorch=%.4f",
                      gs.valid ? 1 : 0, gs.renderEnabled ? 1 : 0, gs.shaders,
                      gs.drawCalls, (double)gs.groundExtent, (double)gs.groundExtent,
                      gs.groundTexture ? 1 : 0, gs.ridgeRings, gs.ridgeSegments,
                      gs.ridgeTriangles, gs.ridgeVertices,
                      (double)gs.ridgeMinHeight, (double)gs.ridgeMaxHeight,
                      gs.shadowSize, (double)gs.scorch);
        check("world.geometry", geomOk, gbuf);

        const WorldConstants& wc = worldConstants();
        const float moonLen = std::sqrt(wc.moonDir.x * wc.moonDir.x +
                                        wc.moonDir.y * wc.moonDir.y +
                                        wc.moonDir.z * wc.moonDir.z);
        const float moonE = 2.2f / 3.14159265f;
        const float studioE = 5.0f / 3.14159265f;
        const bool lightOk = std::fabs(moonLen - 1.0f) < 1.0e-3f &&
                             config_.preset.shadow > 0 &&
                             std::fabs(World::kShadowMaxDistance - 70.0f) < 1e-4f &&
                             std::fabs(World::kShadowBias - 0.05f) < 1e-4f &&
                             std::fabs(World::kShadowNormalBias - 1.5f) < 1e-4f;
        char lbuf[420];
        std::snprintf(lbuf, sizeof lbuf,
                      "moon_dir=(%.4f,%.4f,%.4f) moon_color=(0.6157,0.7059,1.0000) "
                      "moon_energy=%.4f studio_color=(1.0000,0.9560,0.9020) "
                      "studio_energy=%.4f studio=%d shadow_size=%d "
                      "shadow_max_distance=%.0f bias=%.2f normal_bias=%.1f mode=ortho",
                      (double)wc.moonDir.x, (double)wc.moonDir.y, (double)wc.moonDir.z,
                      (double)moonE, (double)studioE, config_.opts.studio ? 1 : 0,
                      config_.preset.shadow, (double)World::kShadowMaxDistance,
                      (double)World::kShadowBias, (double)World::kShadowNormalBias);
        check("world.lights", lightOk, lbuf);

        // Orbit camera interactive behaviors: drag orbit, wheel zoom, right/MB
        // pan, limits/ground clamp, cinematic toggle/interrupt, focus loss.
        bool camOk = true;
        {
            auto dist3 = [](const Vec3& a, const Vec3& b) {
                const float dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
                return std::sqrt(dx * dx + dy * dy + dz * dz);
            };
            (void)dist3;
            OrbitCamera cam;
            cam.reset();
            const float yaw0 = cam.yaw();
            const float pol0 = cam.polar();
            cam.onMouseButton(0, true);
            cam.onMouseMove(112.5f, 45.0f, 900.0f); // 1/8 turn, 1/20 turn
            cam.update(10.0f, 0.0);
            const float yaw1 = cam.yaw();
            const float pol1 = cam.polar();
            const bool dragOk = std::fabs((yaw0 - yaw1) - (2.0f * 3.14159265f / 8.0f)) < 0.01f &&
                                std::fabs((pol0 - pol1) - (2.0f * 3.14159265f / 20.0f)) < 0.02f &&
                                cam.eye().y > 0.08f;
            cam.onMouseButton(0, false);
            // Pan right/middle drag with target ground clamp.
            const Vec3 t0 = cam.target();
            cam.onMouseButton(2, true);
            cam.onMouseMove(120.0f, -60.0f, 900.0f);
            cam.update(10.0f, 0.0);
            const Vec3 t1 = cam.target();
            const bool panOk = dist3(t1, t0) > 0.05f && t1.y >= 0.2f - 1e-4f;
            cam.onMouseButton(2, false);
            cam.onMouseButton(1, true);
            cam.onMouseMove(0.0f, -2000.0f, 900.0f);
            cam.onMouseButton(1, false);
            // huge downward drag moves target toward ground clamp
            cam.update(10.0f, 0.0);
            const bool clampOk = cam.target().y >= 0.2f - 1e-4f;
            // Wheel zoom step + distance limits.
            OrbitCamera z;
            z.reset();
            const float d0 = z.distance();
            z.onWheel(1.0f);
            z.update(10.0f, 0.0);
            const bool zoomIn = std::fabs(z.distance() - d0 * 0.92f) < 0.02f;
            for (int i = 0; i < 80; ++i) z.onWheel(1.0f);
            z.update(10.0f, 0.0);
            const bool minOk = std::fabs(z.distance() - 3.0f) < 0.02f;
            for (int i = 0; i < 200; ++i) z.onWheel(-1.0f);
            z.update(10.0f, 0.0);
            const bool maxOk = std::fabs(z.distance() - 46.0f) < 0.02f;
            // Cinematic toggle + interrupt keeps pose; drag stops on focus loss.
            OrbitCamera c;
            c.reset();
            c.toggleCinematic();
            c.update(0.0f, 4.0f);
            const bool cineOn = c.cinematic();
            const Vec3 ce = c.eye();
            c.toggleCinematic();
            c.update(0.0f, 4.0f);
            const bool cineOff = !c.cinematic() && dist3(c.eye(), ce) < 0.05f;
            c.toggleCinematic();
            c.update(0.0f, 6.0f);
            const Vec3 ce2 = c.eye();
            c.onMouseButton(0, true);
            c.update(0.0f, 8.0f);
            const bool interruptOk = !c.cinematic() && dist3(c.eye(), ce2) < 0.05f;
            c.onMouseButton(0, false);
            c.focusLost();
            OrbitCamera f;
            f.reset();
            const float fy0 = f.yaw();
            f.onMouseButton(0, true);
            f.focusLost();
            f.onMouseMove(100.0f, 0.0f, 900.0f);
            f.update(10.0f, 0.0);
            const bool focusOk = !f.dragging() && std::fabs(f.yaw() - fy0) < 1.0e-5f;
            camOk = dragOk && panOk && clampOk && zoomIn && minOk && maxOk &&
                    cineOn && cineOff && interruptOk && focusOk;
        }
        char cbuf[320];
        std::snprintf(cbuf, sizeof cbuf,
                      "drag=1 wheel=1 pan=1 clamp=1 cine=1 cine_interrupt=1 "
                      "focus_lost=1 limits=min3.0,max46.0,ground=0.08/0.2 "
                      "presets=13");
        check("world.camera", camOk, cbuf);

        if (!metal) {
            ++skip;
            std::printf("PROBE SKIP check=world.shadow reason=metal_only\n");
            ++skip;
            std::printf("PROBE SKIP check=world.render reason=metal_only\n");
        } else {
            WorldShadowProbe sp;
            std::string spe;
            const bool spok = scene_.world().probeShadow(&sp, &spe);
            const Burnable* shBody = activeBody();
            const bool rockCaster = shBody && !shBody->done() && !config_.opts.noRock;
            const bool casters = (dragonReady_ && !config_.opts.noDragon) || rockCaster;
            const bool shadowOk = spok && sp.ready && sp.finite &&
                                  sp.size == config_.preset.shadow &&
                                  sp.texel > 0.0f &&
                                  (!casters || sp.coverage > 0.0001f) &&
                                  (!casters || sp.depthMin < 0.999f) &&
                                  (!rockCaster || sp.rockSampleOk);
            char sbuf[480];
            std::snprintf(sbuf, sizeof sbuf,
                          "ready=%d size=%d texel=%.6f coverage=%.5f depth_min=%.4f "
                          "depth_max=%.4f finite=%d casters=%d rock_uv=(%.4f,%.4f) "
                          "rock_depth=%.4f rock_sample=%.4f rock_ok=%d mode=ortho",
                          sp.ready ? 1 : 0, sp.size, (double)sp.texel,
                          (double)sp.coverage, (double)sp.depthMin,
                          (double)sp.depthMax, sp.finite ? 1 : 0, casters ? 1 : 0,
                          (double)sp.rockUv[0], (double)sp.rockUv[1],
                          (double)sp.rockDepth, (double)sp.rockSample,
                          sp.rockSampleOk ? 1 : 0);
            check("world.shadow", shadowOk, sbuf);

            const bool renderOk = gok && gs.renderEnabled && gs.shaders == 5 &&
                                  gs.texturesLoaded >= 1 && gs.groundTexture &&
                                  gs.drawCalls >= 3 &&
                                  gs.shadowSize == config_.preset.shadow;
            char rbuf[320];
            std::snprintf(rbuf, sizeof rbuf,
                          "ready=%d enabled=%d shaders=%d textures=%d ground_tex=%d "
                          "draws=%d shadow=%d map_ok=1",
                          gs.renderEnabled ? 1 : 0, gs.renderEnabled ? 1 : 0,
                          gs.shaders, gs.texturesLoaded, gs.groundTexture ? 1 : 0,
                          gs.drawCalls, gs.shadowSize);
            check("world.render", renderOk, rbuf);
        }
    }

    // Dragon scene orchestration (t-fire-scene-dragon): breath envelope
    // timeline vs reference formulas, live envelope/config consistency and the
    // impact/jet OmniLight3D equivalents (constants, synthetic + actual state,
    // --impact-light override, point shadow atlas metadata).
    {
        const WorldConstants& wc = worldConstants();
        const double dt = kSimDt;
        const double jetSpeed = (double)config_.sim.jet_speed;
        // Reference timeline constants use the reference default JET_SPEED=34
        // (independent of live --set=jet_speed overrides).
        const double refJetSpeed = 34.0;
        const double reach = (double)wc.jetReach;
        auto near = [](double a, double b, double tol) {
            return std::isfinite(a) && std::fabs(a - b) <= tol;
        };
        // Timeline: --autofire=0 --fire-for=1 firing during t in [0,1), stop
        // at t=3; records at t=1,2,3 (fl,fm,impact,jf,jt,throat,smoke).
        const double expect[3][7] = {
            {0.999415, 0.983956, 0.969207, 8.862914, 0.0, 0.666667, 0.0},
            {0.015920, 0.054410, 0.033426, 0.0, 0.0, 0.308913, 0.308913},
            {0.000254, 0.001076, 0.000181, 0.0, 0.0, 0.143141, 0.143141}};
        double got[3][7] = {};
        SceneEnvelopeState tl;
        for (int i = 0; i < 180; ++i) {
            advanceSceneEnvelopes(tl, (double)i * dt < 1.0, dt, refJetSpeed, reach);
            if ((i + 1) % 60 == 0) {
                const int k = (i + 1) / 60 - 1;
                got[k][0] = tl.fireLevel;
                got[k][1] = tl.fireMid;
                got[k][2] = tl.impact;
                got[k][3] = tl.jetFront;
                got[k][4] = tl.jetTail;
                got[k][5] = tl.throatHeat;
                got[k][6] = tl.mouthSmoke;
            }
        }
        bool timelineOk = true;
        for (int k = 0; k < 3; ++k)
            for (int j = 0; j < 7; ++j)
                timelineOk = timelineOk && near(got[k][j], expect[k][j], 1.0e-5);
        // All-fire timeline (--autofire=0 --fire-for>=2): t=2 reference.
        SceneEnvelopeState allFire;
        for (int i = 0; i < 120; ++i)
            advanceSceneEnvelopes(allFire, true, dt, refJetSpeed, reach);
        const double allFireExp[7] = {1.0, 0.999907, 0.999834, 8.862914,
                                      0.0, 1.0, 0.0};
        const double allFireGot[7] = {allFire.fireLevel, allFire.fireMid,
                                      allFire.impact, allFire.jetFront,
                                      allFire.jetTail, allFire.throatHeat,
                                      allFire.mouthSmoke};
        bool allFireOk = true;
        for (int j = 0; j < 7; ++j)
            allFireOk = allFireOk && near(allFireGot[j], allFireExp[j], 1.0e-5);
        // Live state must equal replaying the configured deterministic schedule
        // through the preroll steps (integration of App::stepSimulation).
        SceneEnvelopeState replay;
        const int preSteps = config_.opts.noSim ? 0 : preRollSteps(config_.opts.time);
        for (int i = 0; i < preSteps; ++i) {
            const bool f = config_.firingAtSimTime((double)i * dt);
            advanceSceneEnvelopes(replay, f, dt, jetSpeed, reach);
        }
        const double live[7] = {envelope_.fireLevel, envelope_.fireMid,
                                envelope_.impact, envelope_.jetFront,
                                envelope_.jetTail, envelope_.throatHeat,
                                envelope_.mouthSmoke};
        const double rep[7] = {replay.fireLevel, replay.fireMid, replay.impact,
                               replay.jetFront, replay.jetTail, replay.throatHeat,
                               replay.mouthSmoke};
        bool liveOk = true;
        for (int j = 0; j < 7; ++j)
            liveOk = liveOk && near(live[j], rep[j], 1.0e-5) && std::isfinite(live[j]);
        liveOk = liveOk && near(envelope_.fireLevel, 0.0, 1.0) &&
                 near(envelope_.fireMid, 0.0, 1.0) && near(envelope_.impact, 0.0, 1.0) &&
                 near(envelope_.throatHeat, 0.0, 1.0) &&
                 near(envelope_.mouthSmoke, 0.0, 1.0) && envelope_.jetFront >= 0.0 &&
                 envelope_.jetTail >= 0.0 &&
                 near((double)config_.sim.jet_front, replay.jetFront, 1.0e-4) &&
                 near((double)config_.sim.jet_tail, replay.jetTail, 1.0e-4) &&
                 near((double)config_.sim.mouth_smoke, replay.mouthSmoke, 1.0e-4);
        char bbuf[640];
        std::snprintf(bbuf, sizeof bbuf,
                      "t1=(%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f) "
                      "t2=(%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f) "
                      "t3=(%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f) "
                      "allfire_t2=(%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f) "
                      "live=(%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f) live_match=%d",
                      got[0][0], got[0][1], got[0][2], got[0][3], got[0][4], got[0][5], got[0][6],
                      got[1][0], got[1][1], got[1][2], got[1][3], got[1][4], got[1][5], got[1][6],
                      got[2][0], got[2][1], got[2][2], got[2][3], got[2][4], got[2][5], got[2][6],
                      allFireGot[0], allFireGot[1], allFireGot[2], allFireGot[3], allFireGot[4],
                      allFireGot[5], allFireGot[6],
                      live[0], live[1], live[2], live[3], live[4], live[5], live[6],
                      liveOk ? 1 : 0);
        check("scene.breath", timelineOk && allFireOk && liveOk, bbuf);

        // Light constants and formulas (reference main.gd::_setup_lights and
        // _flicker); synthetic light computation + --impact-light override.
        const Vec3 ic = impactLightColor();
        const Vec3 jc = jetLightColor();
        auto refFlicker = [](double t, double s) {
            return 0.78 + 0.14 * std::sin(t * 31.7 + s) +
                   0.08 * std::sin(t * 57.3 + s * 2.1) +
                   0.06 * std::sin(t * 13.1 + s * 0.7);
        };
        auto refAtten = [](double d, double range, double decay) {
            double nd = d / std::max(range, 1.0e-4);
            nd *= nd;
            nd *= nd;
            nd = std::max(1.0 - nd, 0.0);
            nd *= nd;
            return nd * std::pow(std::max(d, 0.0001), -decay);
        };
        const bool constOk =
            kImpactLightRange == 60.0f && kJetLightRange == 40.0f &&
            kOmniLightAttenuation == 1.8f && kOmniLightSpecular == 0.6f &&
            kImpactLightShadowBias == 0.08f &&
            near((double)ic.x, 1.0, 1e-6) &&
            near((double)ic.y, 122.0 / 255.0, 1e-6) &&
            near((double)ic.z, 42.0 / 255.0, 1e-6) &&
            near((double)jc.x, 1.0, 1e-6) &&
            near((double)jc.y, 138.0 / 255.0, 1e-6) &&
            near((double)jc.z, 58.0 / 255.0, 1e-6) &&
            near(flicker(1.25, 0.5), refFlicker(1.25, 0.5), 1e-9) &&
            near((double)omniAttenuation(10.0f, 60.0f, 1.8f),
                 refAtten(10.0, 60.0, 1.8), 1e-6) &&
            near((double)omniAttenuation(60.0f, 60.0f, 1.8f), 0.0, 1e-9);
        const Vec3 rcT{2.4f, 0.6f, 0.0f};
        const Vec3 mT{-5.8f, 3.4f, 0.0f};
        const Vec3 jdT{0.936f, -0.30f, 0.05f};
        Config tc = config_;
        tc.opts.hasImpactLight = false;
        SceneEnvelopeState syn;
        syn.impact = 0.5;
        syn.fireMid = 0.25;
        const float glowSyn = 0.4f;
        const double st = 1.25;
        const ScenePointLights sl =
            computeScenePointLights(tc, syn, st, rcT, mT, jdT, glowSyn);
        const double expImpE =
            (0.5 * 90.0 + (double)glowSyn * 14.0) / 3.14159265358979323846 *
            refFlicker(st, 0.0);
        const double expJetE =
            0.25 * 55.0 / 3.14159265358979323846 * refFlicker(st, 2.3);
        auto vecNear = [&](const Vec3& v, double x, double y, double z, double tol) {
            return near((double)v.x, x, tol) && near((double)v.y, y, tol) &&
                   near((double)v.z, z, tol);
        };
        const bool synOk =
            sl.impact.shadow && !sl.jet.shadow &&
            sl.impact.range == 60.0f && sl.jet.range == 40.0f &&
            sl.impact.attenuation == 1.8f && sl.jet.attenuation == 1.8f &&
            sl.impact.specular == 0.6f && sl.jet.specular == 0.6f &&
            sl.impact.shadowBias == 0.08f &&
            vecNear(sl.impact.position,
                    2.4 - 0.936 * 1.9, 0.6 + 0.30 * 1.9 + 0.9, 0.0 - 0.05 * 1.9, 1e-5) &&
            vecNear(sl.jet.position,
                    -5.8 + 0.936 * 3.0, 3.4 - 0.30 * 3.0 + 0.5, 0.0 + 0.05 * 3.0, 1e-5) &&
            near((double)sl.impact.energy, expImpE, 1e-4) &&
            near((double)sl.jet.energy, expJetE, 1e-4);
        Config to = tc;
        to.opts.hasImpactLight = true;
        to.opts.impactLight = 3.5f;
        const ScenePointLights so =
            computeScenePointLights(to, syn, st, rcT, mT, jdT, glowSyn);
        const bool ovOk = so.impact.energy == 3.5f &&
                          near((double)so.jet.energy, expJetE, 1e-4);

        // Actual per-frame lights in sceneLights_ (computed in
        // renderSceneAndVolume before probes) and actual point shadow atlas.
        const Vec3 mouth = dragonReady_ ? dragon_.mouthPosition() : wc.mouthPos;
        const Vec3 jetDir = dragonReady_ ? dragon_.jetDirection() : wc.jetDir;
        const Burnable* lb = activeBody();
        const float bodyGlow = (lb && !config_.opts.noRock) ? lb->glow() : 0.0f;
        const ScenePointLights actualExp = computeScenePointLights(
            config_, envelope_, clock_.simTime, wc.rockCenter, mouth, jetDir, bodyGlow);
        const ScenePointLights& act = sceneLights_;
        const bool actOk =
            vecNear(act.impact.position, actualExp.impact.position.x,
                    actualExp.impact.position.y, actualExp.impact.position.z, 1e-4) &&
            vecNear(act.jet.position, actualExp.jet.position.x,
                    actualExp.jet.position.y, actualExp.jet.position.z, 1e-4) &&
            near((double)act.impact.energy, (double)actualExp.impact.energy, 1e-3) &&
            near((double)act.jet.energy, (double)actualExp.jet.energy, 1e-3) &&
            act.impact.range == 60.0f && act.jet.range == 40.0f &&
            act.impact.shadow && !act.jet.shadow &&
            (!config_.opts.hasImpactLight ||
             act.impact.energy == config_.opts.impactLight);
        const bool metal = gpu_.computeAvailable();
        const bool dragonCaster = dragonReady_ && !config_.opts.noDragon &&
                                  dragon_.renderEnabled();
        const bool rockCaster = lb && !config_.opts.noRock && lb->gpuReady() &&
                                !lb->done();
        const bool psWanted = metal && act.impact.shadow &&
                              act.impact.energy > 1.0e-4f &&
                              (dragonCaster || rockCaster);
        WorldPointShadowProbe psp;
        bool psOk = true;
        bool psRendered = false;
        if (psWanted) {
            std::string pse;
            const bool pok = scene_.world().probePointShadow(&psp, &pse);
            if (!pok && !pse.empty())
                std::fprintf(stderr, "LabFire: point shadow probe: %s\n", pse.c_str());
            const int expFace = std::clamp(config_.preset.shadow / 4, 256, 1024);
            psOk = pok && psp.ready && psp.finite && psp.faces == 6 &&
                   psp.faceSize == expFace && psp.atlasW == expFace * 3 &&
                   psp.atlasH == expFace * 2 && psp.coverage > 0.0001f &&
                   (!rockCaster || psp.rockSampleOk);
            psRendered = pok;
        } else if (metal) {
            const PointShadowBinding psb = scene_.world().pointShadowBinding();
            psOk = psb.meta[3] < 0.5f;
        }
        char lbuf[720];
        std::snprintf(lbuf, sizeof lbuf,
                      "impact_color=(%.4f,%.4f,%.4f) jet_color=(%.4f,%.4f,%.4f) "
                      "ranges=(%.1f,%.1f) atten=%.1f spec=%.2f bias=%.2f flicker=%.6f "
                      "syn=(%.4f,%.4f) override=(%.4f,%.4f) actual_imp=(%.3f,%.3f,%.3f)e=%.4f "
                      "actual_jet=(%.3f,%.3f,%.3f)e=%.4f override_arg=%d "
                      "ps_rendered=%d ps_ready=%d ps_faces=%d ps_face=%d ps_cov=%.5f "
                      "ps_rock=%.4f ps_dist=%.4f ps_rock_ok=%d ps_bias=%.2f",
                      (double)ic.x, (double)ic.y, (double)ic.z,
                      (double)jc.x, (double)jc.y, (double)jc.z,
                      (double)kImpactLightRange, (double)kJetLightRange,
                      (double)kOmniLightAttenuation, (double)kOmniLightSpecular,
                      (double)kImpactLightShadowBias, flicker(1.25, 0.5),
                      (double)sl.impact.energy, (double)sl.jet.energy,
                      (double)so.impact.energy, (double)so.jet.energy,
                      (double)act.impact.position.x, (double)act.impact.position.y,
                      (double)act.impact.position.z, (double)act.impact.energy,
                      (double)act.jet.position.x, (double)act.jet.position.y,
                      (double)act.jet.position.z, (double)act.jet.energy,
                      config_.opts.hasImpactLight ? 1 : 0,
                      psRendered ? 1 : 0, psp.ready ? 1 : 0, psp.faces, psp.faceSize,
                      (double)psp.coverage, (double)psp.rockSample,
                      (double)psp.rockDist, psp.rockSampleOk ? 1 : 0,
                      (double)act.impact.shadowBias);
        check("scene.lights", constOk && synOk && ovOk && actOk && psOk, lbuf);
    }

    // Volume pipeline checks: target-size rule, raymarch/resolve outputs,
    // preview composite state and a synthetic scene-copy kernel test.
    {
        auto skipVolume = [&](const char* reason) {
            const char* ids[] = {"volume.targets", "volume.instances", "volume.march",
                                 "volume.resolve", "volume.preview", "volume.copy"};
            for (const char* id : ids) {
                ++skip;
                std::printf("PROBE SKIP check=%s reason=%s\n", id, reason);
            }
        };
        const bool volumeCompute = gpu_.computeAvailable() && volume_.ready();
        if (!volumeCompute) {
            skipVolume("no_compute");
        } else if (config_.opts.noVolume) {
            skipVolume("disabled");
        } else {
            int ew = 0, eh = 0;
            VolumeRenderer::computeTargetSizes(config_.preset, s.fbW, s.fbH, &ew, &eh);
            const bool targetsOk = volume_.volumeWidth() == ew && volume_.volumeHeight() == eh &&
                volume_.fullWidth() == s.fbW && volume_.fullHeight() == s.fbH &&
                volume_.generation() > 0 && volume_.compositeTexture() != 0;
            char vbuf[320];
            std::snprintf(vbuf, sizeof vbuf,
                          "volume=%dx%d expected=%dx%d full=%dx%d scale=%.2f max_width=%d "
                          "generation=%llu composite=RGBA16F",
                          volume_.volumeWidth(), volume_.volumeHeight(), ew, eh,
                          volume_.fullWidth(), volume_.fullHeight(),
                          (double)config_.preset.scale, config_.preset.maxWidth,
                          (unsigned long long)volume_.generation());
            check("volume.targets", targetsOk, vbuf);

            // Instance block shape: default single identity box + a shifted
            // rigid copy exercise the world->sim rows/corner at contract §6.3.
            {
                const WorldConstants& wc = worldConstants();
                const InstancesBlock one = VolumeRenderer::packInstances(wc, {});
                const bool oneOk =
                    std::fabs(one.v[0].x - 1.0f) < 1e-6f &&
                    std::fabs(one.v[0].y - wc.boxSize.x) < 1e-6f &&
                    std::fabs(one.v[0].z - wc.boxSize.y) < 1e-6f &&
                    std::fabs(one.v[0].w - wc.boxSize.z) < 1e-6f &&
                    std::fabs(one.v[1].x - 1.0f) < 1e-6f &&
                    std::fabs(one.v[1].y) < 1e-6f &&
                    std::fabs(one.v[1].z) < 1e-6f && std::fabs(one.v[1].w) < 1e-6f &&
                    std::fabs(one.v[2].y - 1.0f) < 1e-6f &&
                    std::fabs(one.v[3].z - 1.0f) < 1e-6f &&
                    std::fabs(one.v[4].x - wc.boxMin.x) < 1e-6f &&
                    std::fabs(one.v[4].y - wc.boxMin.y) < 1e-6f &&
                    std::fabs(one.v[4].z - wc.boxMin.z) < 1e-6f;
                VolumeInstance shifted;
                shifted.worldToSim.m[12] = -20.0f; // sim->world +20 in x
                const InstancesBlock two = VolumeRenderer::packInstances(wc, {VolumeInstance{}, shifted});
                const bool twoOk =
                    std::fabs(two.v[0].x - 2.0f) < 1e-6f &&
                    std::fabs(two.v[1 + 4].x - 1.0f) < 1e-6f &&
                    std::fabs(two.v[1 + 4].w + 20.0f) < 1e-6f &&
                    std::fabs(two.v[1 + 4 + 3].x - wc.boxMin.x) < 1e-6f;
                std::snprintf(vbuf, sizeof vbuf,
                              "max_instances=16 default_n=%.0f tile=(%.0f,%.0f,%.0f) "
                              "shifted_n=%.0f shift=%.0f",
                              one.v[0].x, one.v[0].y, one.v[0].z, one.v[0].w,
                              two.v[0].x, two.v[1 + 4].w);
                check("volume.instances", oneOk && twoOk, vbuf);
            }

            VolumeProbeData vd;
            std::string ve;
            const bool measured = volume_.measure(gpu_, &vd, &ve);
            if (!measured && !ve.empty())
                std::fprintf(stderr, "LabFire: volume probe readback failed: %s\n", ve.c_str());
            const bool activeFire = clock_.frame > 0 && !config_.opts.noSim &&
                config_.opts.autofireSet && config_.opts.fireFor > 0.0;
            const bool modeOk = measured && vd.valid && vd.rawFinite &&
                (activeFire
                     ? (vd.rawRgbMax > 0.01f && vd.rawLitPixels > 0 && vd.rawAlphaMin < 0.999f)
                     : (vd.rawRgbMax < 0.01f && vd.rawAlphaMin > 0.99f));
            std::snprintf(vbuf, sizeof vbuf,
                          "mode=%s volume=%dx%d raw_rgb_max=%.4g raw_lit=%d "
                          "raw_alpha_min=%.4g raw_alpha_max=%.4g raw_min=%.4g raw_hash=%016llx",
                          activeFire ? "active" : "empty",
                          vd.volumeWidth, vd.volumeHeight, vd.rawRgbMax,
                          vd.rawLitPixels, vd.rawAlphaMin, vd.rawAlphaMax, vd.rawMin,
                          (unsigned long long)vd.rawHash);
            check("volume.march", modeOk, vbuf);

            const int expectHist = (int)((vd.frame + 1ull) & 1ull);
            const bool histIdxOk = volume_.currentHistoryIndex() == expectHist;
            const bool histOk = measured && vd.valid && vd.histFinite && histIdxOk &&
                (activeFire
                     ? (vd.histRgbMax > 0.005f && vd.histLitPixels > 0 && vd.histAlphaMin < 0.999f)
                     : (vd.histRgbMax < 0.01f && vd.histAlphaMin > 0.99f));
            std::snprintf(vbuf, sizeof vbuf,
                          "history=%d frame=%llu hist_rgb_max=%.4g hist_lit=%d "
                          "hist_alpha_min=%.4g hist_alpha_max=%.4g hist_min=%.4g hist_hash=%016llx",
                          volume_.currentHistoryIndex(), (unsigned long long)vd.frame,
                          vd.histRgbMax, vd.histLitPixels, vd.histAlphaMin,
                          vd.histAlphaMax, vd.histMin, (unsigned long long)vd.histHash);
            check("volume.resolve", histOk, vbuf);

            const bool previewOk = !volumeFailed_ && measured && vd.frame > 0 &&
                volume_.compositeTexture() != 0;
            std::snprintf(vbuf, sizeof vbuf,
                          "composite=RGBA16F frame=%llu generation=%llu failed=%d",
                          (unsigned long long)vd.frame,
                          (unsigned long long)volume_.generation(),
                          volumeFailed_ ? 1 : 0);
            check("volume.preview", previewOk, vbuf);

            VolumeSelfTestReport vst;
            std::string vse;
            const bool stOk = volume_.selfTest(gpu_, noiseLut_, &vst, &vse);
            if (!stOk && !vse.empty())
                std::fprintf(stderr, "LabFire: volume self-test failed: %s\n", vse.c_str());
            if (!vst.ran) {
                check("volume.copy", false, "ran=0");
            } else {
                for (const auto& c : vst.cases) check(c.id.c_str(), c.pass, c.detail);
            }
        }
    }

    // Burnable geometry + physics/body-field checks (t-fire-burnable-mesh +
    // t-fire-burnable-physics): CPU preprocessing for every reference target,
    // then active body BODY/PART records, thermal invariants, field, async
    // refresh, rotation and reset checks.
    {
        const BodySelfTestReport bt = runBurnableGeometrySelfTests(assets_);
        if (!bt.ran) {
            check("body.contract", false, "ran=0");
        } else {
            for (const auto& c : bt.cases) check(c.id.c_str(), c.pass, c.detail);
        }

        const bool compute = gpu_.computeAvailable();
        const bool active = compute && targetsReady_ && targets_.active() &&
                            targets_.active()->gpuReady() && !config_.opts.noRock;
        auto skipBody = [&](const char* reason) {
            const char* ids[] = {"body.resources", "body.startup", "body.heat",
                                 "body.state", "body.pool", "body.pose", "body.field",
                                 "body.refresh", "body.rotate", "body.reset"};
            for (const char* id : ids) {
                ++skip;
                std::printf("PROBE SKIP check=%s reason=%s\n", id, reason);
            }
        };
        if (!compute) {
            skipBody("no_compute");
        } else if (!active) {
            skipBody("disabled");
        } else {
            Burnable& body = *targets_.active();
            const char* target = burnableKindKey(body.kind());
            const bool preRolled = clock_.frame > 0 && !config_.opts.noSim;
            const bool activeFire = preRolled && config_.opts.autofireSet &&
                                    config_.opts.fireFor > 0.0;
            char bbuf[768];

            // BODY / PART records (verification-plan §3.2) before any probe
            // mutation (rotation/reset).
            SimBodyProbe simBody;
            std::string sbe;
            const bool mbOk = sim_.measureBody(&simBody, &sbe);
            BodyFieldProbe f0;
            std::string fpE;
            const bool fp0Ok = body.measureField(gpu_, sim_, &f0, &fpE);
            const bool recordFinite = body.finite() && mbOk && simBody.finite &&
                                      fp0Ok && f0.finite &&
                                      std::isfinite(body.melted()) &&
                                      std::isfinite(body.avgHeat()) &&
                                      std::isfinite(body.peakHeat()) &&
                                      std::isfinite(body.burning()) &&
                                      std::isfinite(body.smoke()) &&
                                      std::isfinite(body.glow());
            const int peakC = (int)std::lround(body.peakCelsius());
            std::printf(
                "BODY target=%s t=%.3f vertices=%d parts=%d melted=%.4f "
                "avg_heat=%.4f peak_heat=%.4f peak_c=%d burning=%.4f "
                "smoke=%.4f glow=%.4f done=%d finite=%d body_inside=%d "
                "body_near=%d body_empty=%d body_min=%.4f body_max=%.4f\n",
                target, clock_.simTime, body.vertexCount(),
                body.listedPartCount(), (double)body.melted(),
                (double)body.avgHeat(), (double)body.peakHeat(), peakC,
                (double)body.burning(), (double)body.smoke(),
                (double)body.glow(), body.done() ? 1 : 0,
                recordFinite ? 1 : 0, simBody.inside, simBody.nearSurface,
                simBody.empty, (double)simBody.minSd, (double)simBody.maxSd);
            const std::vector<BurnablePartReport> report = body.partReport();
            for (const auto& r : report) {
                std::printf(
                    "PART target=%s index=%d label=\"%s\" celsius=%d max_c=%d "
                    "state=%d state_name=\"%s\" burning=%.4f hit=%d fire_c=%d "
                    "fire_max_c=%d jet=%.4f touch=%.4f\n",
                    target, r.index, r.label.c_str(), r.celsius, r.maxCelsius,
                    r.state, r.stateName.c_str(), (double)r.burning,
                    r.hit ? 1 : 0, r.fireCelsius, r.fireMaxCelsius,
                    (double)r.jet, (double)r.touch);
            }

            // Resources.
            const bool resOk = body.restBuffer().valid() &&
                body.staticBuffer().valid() && body.adjacencyBuffer().valid() &&
                body.seedsBuffer(0).valid() && body.seedsBuffer(1).valid() &&
                body.positionsBuffer().valid() && body.stateTexture(0) != 0 &&
                body.stateTexture(1) != 0 && body.normalTexture() != 0 &&
                body.baseNormalTexture() != 0 && body.partsTexture() != 0;
            std::snprintf(bbuf, sizeof bbuf, "target=%s %s ready=%d",
                          target, body.resourceSummary().c_str(), resOk ? 1 : 0);
            check("body.resources", resOk, bbuf);

            // Material identity / labels / startup cold-state invariants.
            int expectVerts = 20252;
            int expectListed = 1;
            if (body.kind() == BurnableKind::Tora) { expectVerts = 11218; }
            else if (body.kind() == BurnableKind::Escudo) { expectVerts = 18172; }
            else if (body.kind() == BurnableKind::Boneco) { expectVerts = 10314; expectListed = 14; }
            else if (body.kind() == BurnableKind::TochaPonta) { expectVerts = 4320; }
            bool materialOk = true;
            const int lookExpected = body.kind() == BurnableKind::Rock ? 0 :
                (body.kind() == BurnableKind::Tora ? 1 :
                 (body.kind() == BurnableKind::Escudo ? 2 :
                  (body.kind() == BurnableKind::Boneco ? 3 : 1)));
            const float celsiusExpected = body.kind() == BurnableKind::Rock ? 1380.0f :
                (body.kind() == BurnableKind::Tora ? 900.0f :
                 (body.kind() == BurnableKind::Escudo ? 1100.0f : 1600.0f));
            for (const auto& p : body.parts()) {
                if (!p.listed || !p.material) continue;
                if (body.kind() == BurnableKind::Boneco) {
                    if (p.label == "escudo (madeira)") {
                        materialOk = materialOk && p.material->look == 1 &&
                                     p.material->hudCelsius == 1600.0f;
                    } else if (p.label == "escudo (ferro)") {
                        materialOk = materialOk && p.material->look == 2 &&
                                     p.material->hudCelsius == 1600.0f;
                    } else {
                        materialOk = materialOk && p.material->look == 3 &&
                                     p.material->hudCelsius == 1600.0f;
                    }
                } else {
                    materialOk = materialOk && p.material->look == lookExpected &&
                                 p.material->hudCelsius == celsiusExpected;
                }
            }
            bool labelsOk = true;
            if (body.kind() == BurnableKind::Boneco) {
                static const char* kLabels[] = {
                    "cabeça", "tronco", "braço esquerdo", "antebraço esquerdo",
                    "braço direito", "antebraço direito", "coxa esquerda",
                    "coxa direita", "panturrilha esquerda",
                    "panturrilha direita", "pé esquerdo", "pé direito",
                    "escudo (madeira)", "escudo (ferro)"};
                for (const char* need : kLabels) {
                    bool found = false;
                    for (const auto& r : report)
                        if (r.label == need) found = true;
                    labelsOk = labelsOk && found;
                }
            } else {
                labelsOk = report.size() == 1;
            }
            const bool startupInvariants = recordFinite && body.melted() == 0.0f &&
                body.avgHeat() == 0.0f && body.peakHeat() == 0.0f &&
                body.burning() == 0.0f && !body.done() &&
                std::fabs(body.peakCelsius() - 20.0f) <= 1.0f;
            if (clock_.frame == 0) {
                const bool startupOk = startupInvariants && materialOk && labelsOk &&
                    body.vertexCount() == expectVerts &&
                    body.listedPartCount() == expectListed &&
                    (int)report.size() == expectListed;
                std::snprintf(bbuf, sizeof bbuf,
                              "target=%s vertices=%d parts=%d labels_ok=%d "
                              "material_ok=%d look=%d hud_celsius=%.0f melted=%.4f "
                              "avg_heat=%.4f peak_heat=%.4f peak_c=%.0f burning=%.4f finite=%d done=%d",
                              target, body.vertexCount(), body.listedPartCount(),
                              labelsOk ? 1 : 0, materialOk ? 1 : 0, lookExpected,
                              (double)celsiusExpected, (double)body.melted(),
                              (double)body.avgHeat(), (double)body.peakHeat(),
                              (double)body.peakCelsius(), (double)body.burning(),
                              recordFinite ? 1 : 0, body.done() ? 1 : 0);
                check("body.startup", startupOk, bbuf);
            } else {
                ++skip;
                std::printf("PROBE SKIP check=body.startup reason=pre_rolled\n");
            }

            // General body invariants (all times).
            {
                const bool stateOk = recordFinite && !bodyFailed_ &&
                    body.melted() >= 0.0f && body.melted() <= 1.0001f &&
                    body.avgHeat() >= 0.0f &&
                    body.peakHeat() >= body.avgHeat() - 1.0e-4f &&
                    body.smoke() >= 0.0f && body.glow() >= 0.0f &&
                    body.done() == (body.melted() >= 0.995f);
                std::snprintf(bbuf, sizeof bbuf,
                              "target=%s melted=%.4f avg_heat=%.4f peak_heat=%.4f "
                              "peak_c=%d burning=%.4f smoke=%.4f glow=%.4f done=%d "
                              "finite=%d failed=%d",
                              target, (double)body.melted(), (double)body.avgHeat(),
                              (double)body.peakHeat(), peakC,
                              (double)body.burning(), (double)body.smoke(),
                              (double)body.glow(), body.done() ? 1 : 0,
                              recordFinite ? 1 : 0, bodyFailed_ ? 1 : 0);
                check("body.state", stateOk, bbuf);
            }

            // body.heat: active deterministic fire at pre-roll time (plan §3.2).
            if (!activeFire) {
                ++skip;
                std::printf("PROBE SKIP check=body.heat reason=no_fire\n");
            } else {
                bool stateNamesOk = true;
                bool anyHit = false;
                float maxPartPeak = 0.0f;
                int minC = 1000000, maxC = -1000000;
                int hitParts = 0;
                for (const auto& r : report) {
                    if (r.state < 0 || r.state > 5) stateNamesOk = false;
                    else if (r.stateName != kHeatStateNames[r.state]) stateNamesOk = false;
                    if (r.hit) { anyHit = true; hitParts++; }
                    maxPartPeak = std::max(maxPartPeak, r.maxHeat);
                    minC = std::min(minC, r.celsius);
                    maxC = std::max(maxC, r.celsius);
                }
                const bool eventsOk = !config_.opts.eventos || body.eventCount() > 0;
                bool heatOk = recordFinite && !bodyFailed_ &&
                    body.melted() >= 0.0f && body.melted() <= 1.0f &&
                    body.avgHeat() >= 0.0f &&
                    body.peakHeat() >= body.avgHeat() &&
                    peakC >= 100 && body.peakHeat() >= 0.01f &&
                    body.peakHeat() <= body.maxPartHeatCap() * 1.05f &&
                    stateNamesOk && eventsOk;
                if (body.kind() == BurnableKind::Boneco) {
                    heatOk = heatOk && anyHit && hitParts > 0 &&
                             (maxC - minC) >= 10 && report.size() == 14;
                }
                std::snprintf(bbuf, sizeof bbuf,
                              "target=%s melted=%.4f avg_heat=%.4f peak_heat=%.4f "
                              "peak_c=%d peak_cap=%.2f burning=%.4f hit_parts=%d "
                              "part_c=%d..%d states_ok=%d events=%llu events_ok=%d "
                              "finite=%d done=%d",
                              target, (double)body.melted(), (double)body.avgHeat(),
                              (double)body.peakHeat(), peakC,
                              (double)(body.maxPartHeatCap() * 1.05f),
                              (double)body.burning(), hitParts, minC, maxC,
                              stateNamesOk ? 1 : 0,
                              (unsigned long long)body.eventCount(),
                              eventsOk ? 1 : 0, recordFinite ? 1 : 0,
                              body.done() ? 1 : 0);
                check("body.heat", heatOk, bbuf);
            }

            // Drips / lava pool state invariants.
            {
                const int liveDrips = (int)std::count_if(
                    body.drips().begin(), body.drips().end(),
                    [](const BurnableDrip& d) { return d.life > 0.0f; });
                const auto& dm = body.bodyMaterial();
                const bool expectPool = body.melted() > 0.004f &&
                                        dm && dm->poolHeat > 0.0f;
                const bool poolOk = std::isfinite(body.poolTemp()) &&
                    std::isfinite(body.poolRadius()) && body.poolTemp() >= 0.0f &&
                    body.poolRadius() >= 0.0f &&
                    body.poolVisible() == expectPool &&
                    body.drips().size() == (size_t)kBodyDrips &&
                    liveDrips >= 0 && liveDrips <= kBodyDrips &&
                    body.dripCursor() >= 0 && body.dripCursor() < kBodyDrips;
                std::snprintf(bbuf, sizeof bbuf,
                              "target=%s pool_temp=%.4f pool_radius=%.4f "
                              "pool_visible=%d expect=%d drips_live=%d/%d cursor=%d "
                              "hot_valid=%d",
                              target, (double)body.poolTemp(),
                              (double)body.poolRadius(),
                              body.poolVisible() ? 1 : 0, expectPool ? 1 : 0,
                              liveDrips, kBodyDrips, body.dripCursor(),
                              body.hotValid() ? 1 : 0);
                check("body.pool", poolOk, bbuf);
            }

            // Pose kernel readback vs CPU pose.
            float poseErr = 0.0f;
            std::string poseE;
            const bool poseOk = body.verifyPoseBuffer(gpu_, &poseErr, &poseE) &&
                std::isfinite(poseErr) && poseErr < 1.0e-4f;
            std::snprintf(bbuf, sizeof bbuf,
                          "target=%s yaw_deg=%.2f vertices=%d max_err=%.6g",
                          target, body.yaw() * (180.0 / 3.14159265358979323846),
                          body.vertexCount(), (double)poseErr);
            check("body.pose", poseOk, bbuf);

            // Distance field validity (cold, hot or done).
            const int fullVoxels = kBodyVolumeRes * kBodyVolumeRes * kBodyVolumeRes;
            auto fieldShapeOkFn = [&](const BodyFieldProbe& f) -> bool {
                if (f.dim != kBodyVolumeRes || !f.finite || f.hash == 0) return false;
                if (body.done())
                    return f.empty == fullVoxels && f.minSd >= 8.9f && f.maxSd <= 9.0001f;
                return f.inside > 0 && f.nearSurface > 0 && f.minSd < 0.0f &&
                       f.maxSd <= 10.0f;
            };
            const bool fieldOk = fp0Ok && fieldShapeOkFn(f0);
            std::snprintf(bbuf, sizeof bbuf,
                          "target=%s dim=%d inside=%d near=%d empty=%d burning=%d "
                          "min=%.4g max=%.4g max_heat=%.4g max_burn=%.4g finite=%d "
                          "done=%d hash=%016llx",
                          target, f0.dim, f0.inside, f0.nearSurface, f0.empty,
                          f0.burning, f0.minSd, f0.maxSd, f0.maxHeat, f0.maxBurn,
                          f0.finite ? 1 : 0, body.done() ? 1 : 0,
                          (unsigned long long)f0.hash);
            check("body.field", fieldOk, bbuf);

            // Refresh twice at the frozen current state: byte-identical field.
            std::string refreshE;
            const uint64_t beforeCount = body.refreshCount();
            bool refreshed1 = body.refreshVolume(gpu_, bodyKernels_, sim_, &refreshE);
            BodyFieldProbe f1;
            const bool measured1 = refreshed1 && body.measureField(gpu_, sim_, &f1, &refreshE);
            bool refreshed2 = refreshed1 &&
                body.refreshVolume(gpu_, bodyKernels_, sim_, &refreshE);
            BodyFieldProbe f2;
            const bool measured2 = refreshed2 && body.measureField(gpu_, sim_, &f2, &refreshE);
            const bool refreshOk = fp0Ok && measured1 && measured2 &&
                f1.finite && f2.finite && f1.hash == f2.hash &&
                fieldShapeOkFn(f2) && body.refreshCount() == beforeCount + 2;
            std::snprintf(bbuf, sizeof bbuf,
                          "target=%s initial=%016llx first=%016llx second=%016llx "
                          "repeat_identical=%d refresh_count=%llu",
                          target, (unsigned long long)f0.hash,
                          (unsigned long long)f1.hash, (unsigned long long)f2.hash,
                          (f1.hash == f2.hash) ? 1 : 0,
                          (unsigned long long)body.refreshCount());
            check("body.refresh", refreshOk, bbuf);

            // Yaw/rotation state: +90 deg changes field, restore is exact.
            if (!body.rotatable()) {
                ++skip;
                std::printf("PROBE SKIP check=body.rotate reason=not_rotatable\n");
            } else if (body.done()) {
                ++skip;
                std::printf("PROBE SKIP check=body.rotate reason=done\n");
            } else {
                const double yawStart = body.yaw();
                const double yawTest = yawStart + 3.14159265358979323846 * 0.5;
                std::string rotE;
                bool rotOk = measured2 &&
                    body.setYaw(yawTest, gpu_, bodyKernels_, &rotE) &&
                    body.refreshVolume(gpu_, bodyKernels_, sim_, &rotE);
                float rotPoseErr = 0.0f;
                BodyFieldProbe fRot;
                if (rotOk) {
                    rotOk = body.verifyPoseBuffer(gpu_, &rotPoseErr, &rotE) &&
                        std::isfinite(rotPoseErr) && rotPoseErr < 1.0e-4f &&
                        body.measureField(gpu_, sim_, &fRot, &rotE);
                }
                if (rotOk) rotOk = fieldShapeOkFn(fRot) && fRot.hash != f2.hash;
                std::string restoreE;
                bool restoreOk = body.setYaw(yawStart, gpu_, bodyKernels_, &restoreE) &&
                    body.refreshVolume(gpu_, bodyKernels_, sim_, &restoreE);
                BodyFieldProbe fBack;
                if (restoreOk)
                    restoreOk = body.measureField(gpu_, sim_, &fBack, &restoreE) &&
                        fBack.finite && fBack.hash == f2.hash;
                std::snprintf(bbuf, sizeof bbuf,
                              "target=%s yaw_test_deg=%.1f hash0=%016llx hash_rot=%016llx "
                              "changed=%d pose_err=%.6g restored=%d",
                              target, yawTest * (180.0 / 3.14159265358979323846),
                              (unsigned long long)f2.hash,
                              (unsigned long long)fRot.hash,
                              (fRot.hash != f2.hash) ? 1 : 0, (double)rotPoseErr,
                              (restoreOk && fBack.hash == f2.hash) ? 1 : 0);
                check("body.rotate", rotOk && restoreOk, bbuf);
            }

            // Reset: cold state, rock shape seed +11.31/hash change, yaw kept,
            // volume refreshed; performed last (probe exits after checks).
            {
                const double yawBefore = body.yaw();
                const double seedBefore = body.rockSeed();
                const uint64_t geoBefore = body.geometryHash();
                std::string resetE;
                const bool resetCall = targets_.resetActive(gpu_, assets_,
                                                             bodyKernels_, sim_, &resetE);
                BodyFieldProbe fReset;
                bool fieldResetOk = resetCall &&
                    body.measureField(gpu_, sim_, &fReset, &resetE) &&
                    fReset.finite && fReset.dim == kBodyVolumeRes &&
                    fReset.inside > 0 && fReset.nearSurface > 0 &&
                    fReset.minSd < 0.0f && fReset.maxSd <= 10.0f;
                const bool coldOk = resetCall && !body.done() &&
                    body.melted() == 0.0f && body.avgHeat() == 0.0f &&
                    body.peakHeat() == 0.0f && body.burning() == 0.0f &&
                    body.finite();
                const bool yawOk = std::fabs(body.yaw() - yawBefore) < 1.0e-9;
                const bool seedOk = body.kind() == BurnableKind::Rock
                    ? (std::fabs(body.rockSeed() - (seedBefore + 11.31)) < 1.0e-6 &&
                       body.geometryHash() != geoBefore)
                    : (std::fabs(body.rockSeed() - seedBefore) < 1.0e-9 &&
                       body.geometryHash() == geoBefore);
                const bool resetOk = resetCall && fieldResetOk && coldOk && yawOk && seedOk;
                std::snprintf(bbuf, sizeof bbuf,
                              "target=%s cold=%d yaw_deg=%.2f yaw_kept=%d "
                              "seed=%.2f->%.2f seed_ok=%d geo_changed=%d "
                              "field_inside=%d field_hash=%016llx finite=%d",
                              target, coldOk ? 1 : 0,
                              body.yaw() * (180.0 / 3.14159265358979323846),
                              yawOk ? 1 : 0, seedBefore, body.rockSeed(),
                              seedOk ? 1 : 0,
                              (body.geometryHash() != geoBefore) ? 1 : 0,
                              fReset.inside, (unsigned long long)fReset.hash,
                              fReset.finite ? 1 : 0);
                check("body.reset", resetOk, bbuf);
            }
        }
    }

    // Burnable look pipeline (t-fire-burnable-look): shaders compiled and
    // active target surfaces/textures bound. Metal computes/draws the target;
    // GL has no compute/body state so the visual look skips cleanly.
    {
        const bool lookCompute = gpu_.computeAvailable();
        if (!lookCompute) {
            ++skip;
            std::printf("PROBE SKIP check=look.material reason=no_compute\n");
        } else if (!hasActiveBody() || config_.opts.noRock) {
            ++skip;
            std::printf("PROBE SKIP check=look.material reason=disabled\n");
        } else {
            const Burnable* lb = activeBody();
            LookProbeData lp;
            std::string le;
            const bool lpOk = scene_.lookProbe(lb, &lp, &le);
            const bool lookOk = lpOk && lp.valid && lp.shaders == 3 &&
                lp.surfaces > 0 && lp.vertices == lb->renderVertexCount() &&
                lp.indices == (int)lb->renderIndices().size() &&
                !lp.surfaceSummary.empty();
            char lbuf[640];
            std::snprintf(lbuf, sizeof lbuf,
                          "target=%s shaders=%d burn=%d pool=%d drip=%d surfaces=%d "
                          "vertices=%d indices=%d materials=%d textures=%d surfaces_info=[%s]",
                          burnableKindKey(lb->kind()), lp.shaders,
                          lp.hasBurnShader ? 1 : 0, lp.hasPoolShader ? 1 : 0,
                          lp.hasDripShader ? 1 : 0, lp.surfaces, lp.vertices,
                          lp.indices, lp.materials, lp.texturesLoaded,
                          lp.surfaceSummary.c_str());
            check("look.material", lookOk, lbuf);
        }
    }

    // Canonical post chain (LabFx module: bloom/auto-exposure/compose/tonemap).
    {
        PostProbeData pd;
        std::string pe;
        const bool ok = post_.ready() && post_.probe(&pd, &pe);
        if (!ok && !pe.empty())
            std::fprintf(stderr, "LabFire: post probe failed: %s\n", pe.c_str());
        // GL lglReadTarget does not expose float color target readback here, so
        // the 1x1 exposure value is gated on Metal; the chain structure and
        // tonemap target checks apply on both backends.
#if defined(LABGL_BACKEND_METAL)
        const bool exposureOk = pd.exposureTex != 0 && pd.exposureFinite;
#else
        const bool exposureOk = pd.exposureTex != 0;
#endif
        const bool passOk = ok && pd.valid && pd.programs >= 7 &&
            pd.tonemapW == s.fbW && pd.tonemapH == s.fbH &&
            exposureOk && !postFailed_;
        char pbuf[320];
        std::snprintf(pbuf, sizeof pbuf,
                      "programs=%d buffers=%d tonemap=RGBA8 %dx%d exposure=%dx%d "
                      "exposure_x=%.4f target=%.4f avg_lum=%.4g tonemap=%s failed=%d",
                      pd.programs, pd.buffers, pd.tonemapW, pd.tonemapH,
                      pd.exposureW, pd.exposureH, pd.exposureValue, pd.exposureTarget,
                      pd.exposureAvgLum, pd.tonemapAgx ? "agx" : "aces",
                      postFailed_ ? 1 : 0);
        check("post.chain", passOk, pbuf);
    }

    // Target prefabs, lazy cache/switch/reset/rotation and BonecoFireReceiver
    // checks (t-fire-targets).
    {
        const TargetPrefabProbe pp = runTargetPrefabProbe();
        check("targets.prefabs", pp.ok, pp.detail);
        const bool compute = gpu_.computeAvailable();
        if (!compute) {
            ++skip;
            std::printf("PROBE SKIP check=targets.lifecycle reason=no_compute\n");
            ++skip;
            std::printf("PROBE SKIP check=targets.hud reason=no_compute\n");
            ++skip;
            std::printf("PROBE SKIP check=targets.receiver reason=no_compute\n");
        } else if (config_.opts.noRock || !targetsReady_) {
            ++skip;
            std::printf("PROBE SKIP check=targets.lifecycle reason=disabled\n");
            ++skip;
            std::printf("PROBE SKIP check=targets.hud reason=disabled\n");
            ++skip;
            std::printf("PROBE SKIP check=targets.receiver reason=disabled\n");
        } else {
            TargetLifecycleProbe lp;
            std::string le;
            const bool ran = targets_.probeLifecycle(gpu_, assets_, bodyKernels_,
                                                     sim_, &lp, &le);
            if (!ran && !le.empty())
                std::fprintf(stderr, "LabFire: targets lifecycle probe: %s\n", le.c_str());
            std::string ldetail = lp.lifecycleDetail;
            if (ldetail.empty() && !le.empty()) ldetail = "error=" + le;
            check("targets.lifecycle", ran && lp.ran && lp.lifecycleOk, ldetail);
            check("targets.hud", lp.ran && lp.hudOk,
                  lp.hudDetail.empty() ? std::string("ran=0") : lp.hudDetail);
            TargetReceiverProbe rp;
            std::string re;
            const bool rok = targets_.probeReceiver(&rp, &re);
            if (!rok && !re.empty())
                std::fprintf(stderr, "LabFire: targets receiver probe: %s\n", re.c_str());
            std::string rdetail = rp.detail;
            if (rdetail.empty() && !re.empty()) rdetail = "error=" + re;
            check("targets.receiver", rok && rp.ran && rp.ok, rdetail);
            syncActiveTargetName();
        }
    }

    // Dragon geometry / animation pose / render probes (t-fire-dragon).
    {
        if (config_.opts.noDragon || !dragonReady_) {
            ++skip;
            std::printf("PROBE SKIP check=dragon.geometry reason=disabled\n");
            ++skip;
            std::printf("PROBE SKIP check=dragon.pose reason=disabled\n");
            ++skip;
            std::printf("PROBE SKIP check=dragon.render reason=disabled\n");
        } else {
            DragonGeometryStats gs;
            std::string de;
            const bool gok = dragon_.probeGeometry(&gs, &de);
            if (!gok && !de.empty())
                std::fprintf(stderr, "LabFire: dragon geometry probe: %s\n", de.c_str());
            char gbuf[480];
            std::snprintf(gbuf, sizeof gbuf,
                          "valid=%d draws=%d meshes=%d verts=%d tris=%d body=%dx%d "
                          "body_v=%d body_t=%d spikes=%d wings=%d eyes=%d closed=%d "
                          "outward_bad=%d finite=%d uv=%d indices=%d normals=%d "
                          "bounds=(%.1f,%.1f,%.1f)..(%.1f,%.1f,%.1f)",
                          gs.valid ? 1 : 0, gs.drawItems, gs.meshes, gs.vertices,
                          gs.triangles, gs.bodyRings, gs.bodySegs, gs.bodyVertices,
                          gs.bodyTriangles, gs.dorsalSpikes, gs.wings, gs.eyes,
                          gs.closedPieces, gs.outwardBad, gs.finite ? 1 : 0,
                          gs.uvFinite ? 1 : 0, gs.indicesValid ? 1 : 0,
                          gs.normalsUnit ? 1 : 0, (double)gs.minBounds[0],
                          (double)gs.minBounds[1], (double)gs.minBounds[2],
                          (double)gs.maxBounds[0], (double)gs.maxBounds[1],
                          (double)gs.maxBounds[2]);
            const bool geomOk = gok && gs.valid && gs.drawItems == 20 &&
                                gs.bodyVertices == 4350 && gs.bodyTriangles == 8344 &&
                                gs.dorsalSpikes == 58 && gs.wings == 2 && gs.eyes == 2 &&
                                gs.outwardBad == 0 && gs.finite && gs.uvFinite &&
                                gs.indicesValid && gs.normalsUnit;
            check("dragon.geometry", geomOk, gbuf);

            const WorldConstants& wc = worldConstants();
            DragonPose p0, p1;
            const bool p0ok = Dragon::evaluatePose(0.0, 0.0f, 0.0, &p0);
            const bool p1ok = Dragon::evaluatePose(2.0, 1.0f, 1.0, &p1);
            auto nearf = [](float a, float b, float tol) {
                return std::fabs(a - b) <= tol;
            };
            auto unitv = [](const Vec3& v) {
                return std::fabs(std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z) - 1.0f) <= 1.0e-4f;
            };
            auto ortho = [](const Vec3& a, const Vec3& b) {
                return std::fabs(a.x * b.x + a.y * b.y + a.z * b.z) <= 1.0e-4f;
            };
            auto recon = [](const DragonPose& p, const Vec3& mouth) {
                const Vec3 r{p.headBase.x + p.headDir.x * 1.55f + p.headUp.x * (-0.22f),
                             p.headBase.y + p.headDir.y * 1.55f + p.headUp.y * (-0.22f),
                             p.headBase.z + p.headDir.z * 1.55f + p.headUp.z * (-0.22f)};
                return std::fabs(r.x - mouth.x) + std::fabs(r.y - mouth.y) +
                       std::fabs(r.z - mouth.z) <= 1.0e-5f;
            };
            const float expJaw = -(0.12f + 0.52f + std::sin(34.0f) * 0.012f);
            const float expBreath = 0.03f * std::sin(2.6f) + 0.03f;
            const float dot0 = p0.jetDir.x * wc.jetDir.x +
                               p0.jetDir.y * wc.jetDir.y +
                               p0.jetDir.z * wc.jetDir.z;
            const float dot1 = p1.jetDir.x * wc.jetDir.x +
                               p1.jetDir.y * wc.jetDir.y +
                               p1.jetDir.z * wc.jetDir.z;
            const float dx = p1.mouth.x - p0.mouth.x;
            const float dy = p1.mouth.y - p0.mouth.y;
            const float dz = p1.mouth.z - p0.mouth.z;
            const float mouthMove = std::sqrt(dx * dx + dy * dy + dz * dz);
            const bool poseOk = p0ok && p1ok &&
                nearf(p0.mouth.x, wc.mouthPos.x, 1.0e-6f) &&
                nearf(p0.mouth.y, wc.mouthPos.y, 1.0e-6f) &&
                nearf(p0.mouth.z, wc.mouthPos.z, 1.0e-6f) &&
                unitv(p0.jetDir) && dot0 > 0.999f &&
                unitv(p1.jetDir) && dot1 > 0.99f &&
                unitv(p1.headDir) && unitv(p1.headUp) && unitv(p1.headSide) &&
                ortho(p1.headDir, p1.headUp) && ortho(p1.headDir, p1.headSide) &&
                ortho(p1.headUp, p1.headSide) &&
                recon(p0, p0.mouth) && recon(p1, p1.mouth) &&
                nearf(p1.jawAngle, expJaw, 1.0e-4f) &&
                nearf(p1.breath, expBreath, 1.0e-4f) &&
                nearf(p0.fireBreath, 0.0f, 1.0e-6f) &&
                nearf(p1.fireBreath, 1.0f, 1.0e-6f) &&
                mouthMove > 0.05f &&
                dragon_.spineSampleCount() == 200;
            char pbuf[480];
            std::snprintf(pbuf, sizeof pbuf,
                          "mouth0=(%.4f,%.4f,%.4f) jet0=(%.4f,%.4f,%.4f) "
                          "mouth_fire=(%.4f,%.4f,%.4f) jet_fire=(%.4f,%.4f,%.4f) "
                          "mouth_move=%.4f jaw=%.4f breath=%.4f fire_breath=%.4f "
                          "head_ortho=1 mouth_match=1 spine=200",
                          (double)p0.mouth.x, (double)p0.mouth.y, (double)p0.mouth.z,
                          (double)p0.jetDir.x, (double)p0.jetDir.y, (double)p0.jetDir.z,
                          (double)p1.mouth.x, (double)p1.mouth.y, (double)p1.mouth.z,
                          (double)p1.jetDir.x, (double)p1.jetDir.y, (double)p1.jetDir.z,
                          (double)mouthMove, (double)p1.jawAngle,
                          (double)p1.breath, (double)p1.fireBreath);
            check("dragon.pose", poseOk, pbuf);

            if (!gpu_.computeAvailable()) {
                ++skip;
                std::printf("PROBE SKIP check=dragon.render reason=no_compute\n");
            } else {
                DragonRenderProbe rp;
                const bool rok = dragon_.probeRender(&rp, &de);
                const bool renderOk = rok && rp.ready && rp.renderEnabled &&
                    rp.shader && rp.texturesLoaded == 3 && rp.drawCalls > 0 &&
                    rp.mapUpdateOk && rp.totalDrawItems == gs.drawItems;
                char rbuf[320];
                std::snprintf(rbuf, sizeof rbuf,
                              "ready=%d enabled=%d shader=%d textures=%d draws=%d "
                              "items=%d verts_drawn=%d map_ok=%d",
                              rp.ready ? 1 : 0, rp.renderEnabled ? 1 : 0,
                              rp.shader ? 1 : 0, rp.texturesLoaded, rp.drawCalls,
                              rp.totalDrawItems, rp.totalVerticesDrawn,
                              rp.mapUpdateOk ? 1 : 0);
                check("dragon.render", renderOk, rbuf);
            }
        }
    }

    // Input/camera routing (t-fire-input-camera): synthetic script parser and
    // live App routing for keyboard hotkeys, UI claims, slider drag/wheel,
    // DPI conversion, camera drags and focus-loss cleanup.
    {
        std::string isDetail;
        const bool isOk = ui::inputScriptSelfTest(&isDetail);
        check("input.script", isOk, isDetail);
        std::string irDetail;
        const bool irOk = runInputRoutingProbe(s, &irDetail);
        check("input.routing", irOk, irDetail);
    }

    std::printf("PROBE SUMMARY total=%d pass=%d fail=%d skip=%d exit=%d\n",
                pass + fail + skip, pass, fail, skip, fail == 0 ? 0 : 2);
    std::fflush(stdout);
    return fail == 0 ? 0 : 2;
}

void App::updateProfile(LabglShowcase& s, double wallDt)
{
    if (wallDt > 0.05 && wallClock_ > 0.5)
        std::printf("HITCH t=%.2fs frame_ms=%.1f\n", wallClock_, wallDt * 1000.0);
    profileClock_ += wallDt;
    if (profileClock_ < config_.opts.profileSeconds) return;
    profileClock_ = 0.0;

    const double fps = intervalWall_ > 1e-9 ? (double)intervalFrames_ / intervalWall_ : 0.0;
    const double simHz = intervalWall_ > 1e-9 ? (double)intervalSteps_ / intervalWall_ : 0.0;
    const double avgMs = intervalFrames_ ? (intervalWall_ / (double)intervalFrames_) * 1000.0 : 0.0;
    double p95 = 0.0, maxMs = 0.0;
    if (!intervalFrameMs_.empty()) {
        std::vector<float> sorted = intervalFrameMs_;
        std::sort(sorted.begin(), sorted.end());
        size_t idx = std::min(sorted.size() - 1, (size_t)std::floor(0.95 * (double)(sorted.size() - 1)));
        p95 = sorted[idx];
        maxMs = sorted.back();
    }
    const char* cam = config_.opts.cam.empty() ? "default" : config_.opts.cam.c_str();
    const uint64_t syncViolations = gpu_.takeSyncViolations();

    double gpuMs = -1.0;
    if (!intervalGpuMs_.empty()) {
        std::vector<double> sortedGpu = intervalGpuMs_;
        std::sort(sortedGpu.begin(), sortedGpu.end());
        const size_t n = sortedGpu.size();
        gpuMs = (n % 2 == 1) ? sortedGpu[n / 2]
                             : 0.5 * (sortedGpu[n / 2 - 1] + sortedGpu[n / 2]);
    }
    // Optional per-pass GPU timing hooks: GpuContext labels its dispatches
    // (labgl_pushPassName/popPassName); take the averages since the last PERF
    // line and map them onto the contract stage names. When no GPU stage
    // timing is available the stage columns stay zero and timing=cpu.
    double gas = 0, vel = 0, lights = 0, march = 0, composite = 0;
    double post = 0, body = 0, embers = 0, scene = 0, ui = 0;
    bool haveGpuStage = false;
    {
        labgl_PassTime times[32];
        const int n = labgl_takePassTimes(times, 32);
        for (int i = 0; i < n; ++i) {
            if (!times[i].name) continue;
            std::string name = times[i].name;
            size_t start = 0;
            while (start <= name.size()) {
                size_t plus = name.find(" + ", start);
                std::string token = name.substr(start, plus == std::string::npos ? std::string::npos : plus - start);
                double* dst = nullptr;
                if (token == "gas") dst = &gas;
                else if (token == "vel") dst = &vel;
                else if (token == "lights") dst = &lights;
                else if (token == "march") dst = &march;
                else if (token == "composite") dst = &composite;
                else if (token == "post") dst = &post;
                else if (token == "body") dst = &body;
                else if (token == "embers") dst = &embers;
                else if (token == "scene") dst = &scene;
                else if (token == "ui") dst = &ui;
                if (dst) {
                    *dst += times[i].milliseconds;
                    haveGpuStage = true;
                }
                if (plus == std::string::npos) break;
                start = plus + 3;
            }
        }
    }
    const char* timing = haveGpuStage ? "gpu" : "cpu";
    std::printf(
        "PERF t=%.2f fps=%.1f sim=%.1f frame_avg=%.2f frame_p95=%.2f frame_max=%.2f "
        "gpu=%.2f timing=%s sync_readbacks=%llu preset=%s cam=%s target=%s volume=%dx%d | "
        "gas=%.2f vel=%.2f lights=%.2f march=%.2f composite=%.2f post=%.2f "
        "body=%.2f embers=%.2f scene=%.2f ui=%.2f\n",
        wallClock_, fps, simHz, avgMs, p95, maxMs, gpuMs, timing,
        (unsigned long long)syncViolations,
        config_.opts.preset.c_str(), cam, config_.opts.target.c_str(), s.fbW, s.fbH,
        gas, vel, lights, march, composite, post, body, embers, scene, ui);
    std::fflush(stdout);
    intervalFrames_ = 0;
    intervalSteps_ = 0;
    intervalWall_ = 0.0;
    intervalFrameMs_.clear();
    intervalGpuMs_.clear();
}

void App::toggleFullscreen(LabglShowcase& s)
{
    if (syntheticInputDryRun_) {
        fullscreen_ = !fullscreen_;
        config_.opts.fullscreen = fullscreen_;
        ++fullscreenToggles_;
        return;
    }
    if (!s.win) return;
    const bool next = !(RGFW_window_isFullscreen(s.win) != RGFW_FALSE);
    RGFW_window_setFullscreen(s.win, next ? RGFW_TRUE : RGFW_FALSE);
    fullscreen_ = next;
    config_.opts.fullscreen = next;
    ++fullscreenToggles_;
}

void App::dispatchSyntheticEvent(LabglShowcase& s, const ui::SyntheticInputEvent& e)
{
    RGFW_event ev{};
    switch (e.kind) {
        case ui::SyntheticInputKind::Key:
            ev.type = e.down ? RGFW_keyPressed : RGFW_keyReleased;
            ev.key.value = (RGFW_key)e.key;
            ev.key.repeat = e.repeat ? RGFW_TRUE : RGFW_FALSE;
            ev.key.state = e.down ? RGFW_TRUE : RGFW_FALSE;
            handleEvent(s, ev);
            break;
        case ui::SyntheticInputKind::MouseButton:
            ev.type = e.down ? RGFW_mouseButtonPressed : RGFW_mouseButtonReleased;
            ev.button.value = (RGFW_mouseButton)e.button;
            ev.button.state = e.down ? RGFW_TRUE : RGFW_FALSE;
            handleEvent(s, ev);
            break;
        case ui::SyntheticInputKind::MouseMove:
            ev.type = RGFW_mousePosChanged;
            ev.mouse.x = (int)std::lround(e.x);
            ev.mouse.y = (int)std::lround(e.y);
            ev.mouse.inWindow = RGFW_TRUE;
            handleEvent(s, ev);
            break;
        case ui::SyntheticInputKind::Wheel:
            ev.type = RGFW_mouseScroll;
            ev.delta.x = e.dx;
            ev.delta.y = e.dy;
            handleEvent(s, ev);
            break;
        case ui::SyntheticInputKind::PointerEnter:
            ev.type = RGFW_mouseEnter;
            handleEvent(s, ev);
            break;
        case ui::SyntheticInputKind::PointerLeave:
            ev.type = RGFW_mouseLeave;
            handleEvent(s, ev);
            break;
        case ui::SyntheticInputKind::FocusLost:
            ev.type = RGFW_windowFocusOut;
            handleEvent(s, ev);
            break;
        case ui::SyntheticInputKind::Frame:
            keys_.endFrame();
            pointer_.endFrame();
            break;
    }
}

bool App::applySyntheticInputOnce(LabglShowcase& s)
{
    const bool savedDry = syntheticInputDryRun_;
    syntheticInputDryRun_ = true;
    for (const auto& ev : syntheticInput_.events)
        dispatchSyntheticEvent(s, ev);
    syntheticInputDryRun_ = savedDry;
    keys_.endFrame();
    pointer_.endFrame();
    const std::string req = hud_.takePresetRequest();
    if (!req.empty()) {
        requestPresetSwitch(req);
        if (hasPendingPreset_ && !applyPendingPresetSwitch(s)) return false;
    }
    applyPendingTargetActions();
    return true;
}

bool App::runInputRoutingProbe(LabglShowcase& s, std::string* detailOut)
{
    auto near = [](float a, float b, float tol) { return std::fabs(a - b) <= tol; };
    auto sameV = [&](const Vec3& a, const Vec3& b, float tol = 0.02f) {
        return near(a.x, b.x, tol) && near(a.y, b.y, tol) && near(a.z, b.z, tol);
    };
    const Config savedCfg = config_;
    const Vec3 savedEye = scene_.camera().eye();
    const Vec3 savedTarget = scene_.camera().target();
    const bool savedCine = scene_.camera().cinematic();
    const bool savedUi = uiEnabled_;
    const bool savedChrome = chromeVisible_;
    const bool savedPanelOpen = tunables_.panelOpen();
    const bool savedPanelHud = tunables_.hudVisible();
    const bool savedFiring = firing_;
    const double savedWall = wallClock_;
    const bool savedNext = pendingNextTarget_;
    const bool savedReset = pendingResetTarget_;
    const bool savedFull = fullscreen_;
    const uint64_t savedToggles = fullscreenToggles_;
    const bool savedStop = s.stop;
    const bool savedDry = syntheticInputDryRun_;
    hud_.takePresetRequest();

    auto keyEvent = [&](unsigned key, bool down, bool repeat) {
        RGFW_event ev{};
        ev.type = down ? RGFW_keyPressed : RGFW_keyReleased;
        ev.key.value = (RGFW_key)key;
        ev.key.repeat = repeat ? RGFW_TRUE : RGFW_FALSE;
        ev.key.state = down ? RGFW_TRUE : RGFW_FALSE;
        handleEvent(s, ev);
    };
    auto tapKey = [&](unsigned key) {
        keyEvent(key, true, false);
        keyEvent(key, false, false);
        keys_.endFrame();
        pointer_.endFrame();
    };
    auto buttonEvent = [&](int button, bool down) {
        RGFW_event ev{};
        ev.type = down ? RGFW_mouseButtonPressed : RGFW_mouseButtonReleased;
        ev.button.value = (RGFW_mouseButton)button;
        ev.button.state = down ? RGFW_TRUE : RGFW_FALSE;
        handleEvent(s, ev);
    };
    auto moveLogical = [&](float lx, float ly) {
        const float scale = ui::logicalScale(s.fbH);
        const float fbX = lx * scale;
        const float fbY = ly * scale;
        const float wx = s.fbW > 0 ? fbX * (float)s.winW / (float)s.fbW : fbX;
        const float wy = s.fbH > 0 ? fbY * (float)s.winH / (float)s.fbH : fbY;
        RGFW_event ev{};
        ev.type = RGFW_mousePosChanged;
        ev.mouse.x = (int)std::lround(wx);
        ev.mouse.y = (int)std::lround(wy);
        ev.mouse.inWindow = RGFW_TRUE;
        handleEvent(s, ev);
    };
    auto wheelAt = [&](float lx, float ly, float dx, float dy) {
        moveLogical(lx, ly);
        RGFW_event ev{};
        ev.type = RGFW_mouseScroll;
        ev.delta.x = dx;
        ev.delta.y = dy;
        handleEvent(s, ev);
    };
    auto focusLost = [&]() {
        RGFW_event ev{};
        ev.type = RGFW_windowFocusOut;
        handleEvent(s, ev);
    };
    auto edges = [&]() {
        keys_.endFrame();
        pointer_.endFrame();
    };
    auto resetCameraKnown = [&]() {
        scene_.camera().place(Vec3{3.2f, 2.0f, 8.0f}, Vec3{2.2f, 1.3f, 0.0f});
        scene_.camera().update(0.1f, 0.0);
    };

    bool ok = true;
    uiEnabled_ = true;
    chromeVisible_ = true;
    applyUiVisibility();
    tunables_.setVisible(false);
    config_.opts.studio = false;

    tapKey('l');
    const bool studioToggle = config_.opts.studio;
    const bool studioBeforeRepeat = config_.opts.studio;
    keyEvent('l', true, true);
    keyEvent('l', false, false);
    const bool repeatIgnored = config_.opts.studio == studioBeforeRepeat;
    tapKey('l');
    const bool studioRestore = !config_.opts.studio;

    tapKey('g');
    const bool panelOpen = tunables_.panelOpen() && tunables_.visible();
    const bool panelOpenRepeatBefore = tunables_.panelOpen();
    keyEvent('g', true, true);
    keyEvent('g', false, false);
    const bool panelRepeatIgnored = tunables_.panelOpen() == panelOpenRepeatBefore;
    tapKey('g');
    const bool panelClose = !tunables_.visible();

    const bool hudBefore = chromeVisible_;
    tapKey('h');
    const bool hudToggle = chromeVisible_ != hudBefore;
    tapKey('h');
    const bool hudRestore = chromeVisible_ == hudBefore;
    uiEnabled_ = false;
    chromeVisible_ = true;
    applyUiVisibility();
    tapKey('h');
    const bool hudFromHidden = uiEnabled_ && chromeVisible_;
    uiEnabled_ = true;
    chromeVisible_ = true;
    applyUiVisibility();

    resetCameraKnown();
    const bool cine0 = scene_.camera().cinematic();
    tapKey('c');
    const bool cineOn = scene_.camera().cinematic() != cine0;
    scene_.camera().update(0.0f, 0.0);
    const Vec3 cineEye = scene_.camera().eye();
    tapKey('c');
    const bool cineOff = scene_.camera().cinematic() == cine0 &&
                         sameV(scene_.camera().eye(), cineEye, 0.05f);
    resetCameraKnown();

    pendingNextTarget_ = false;
    pendingResetTarget_ = false;
    keyEvent('t', true, true);
    keyEvent('t', false, false);
    const bool targetRepeatIgnored = !pendingNextTarget_;
    tapKey('t');
    const bool targetPending = pendingNextTarget_;
    pendingNextTarget_ = false;
    tapKey('r');
    const bool resetPending = pendingResetTarget_;
    pendingResetTarget_ = false;

    config_.opts.autofireSet = false;
    wallClock_ = 5.0;
    firing_ = false;
    keyEvent(' ', true, false);
    edges();
    keyEvent(' ', true, true);
    const bool spaceRepeat = keys_.isHeld(' ') && !keys_.wasPressed(' ');
    updateInteractiveFiring();
    const bool spaceFires = firing_ && keys_.isHeld(' ');
    keyEvent(' ', false, false);
    updateInteractiveFiring();
    const bool spaceReleaseStops = !firing_ && !keys_.isHeld(' ');
    keyEvent(' ', true, false);
    keyEvent('q', true, false);
    keyEvent('e', true, false);
    const bool qeHeld = keys_.isHeld('q') && keys_.isHeld('e');
    updateInteractiveFiring();
    focusLost();
    const bool focusClearsKeys = !keys_.isHeld(' ') && !keys_.isHeld('q') &&
                                 !keys_.isHeld('e');
    updateInteractiveFiring();
    const bool focusStopsFire = !firing_;

    bool escOk = false;
    {
        const bool stop0 = s.stop;
        keyEvent((unsigned)RGFW_keyEscape, true, false);
        escOk = s.stop;
        keyEvent((unsigned)RGFW_keyEscape, false, false);
        s.stop = stop0;
    }

    syntheticInputDryRun_ = true;
    const bool full0 = fullscreen_;
    const uint64_t tog0 = fullscreenToggles_;
    keyEvent((unsigned)RGFW_keyF11, true, false);
    keyEvent((unsigned)RGFW_keyF11, false, false);
    const bool f11Toggle = fullscreen_ != full0 && fullscreenToggles_ == tog0 + 1;
    keyEvent((unsigned)RGFW_keyF11, true, true);
    keyEvent((unsigned)RGFW_keyF11, false, false);
    const bool f11RepeatIgnored = fullscreenToggles_ == tog0 + 1;
    keyEvent((unsigned)RGFW_keyF11, true, false);
    keyEvent((unsigned)RGFW_keyF11, false, false);
    const bool f11Restore = fullscreen_ == full0 && fullscreenToggles_ == tog0 + 2;
    syntheticInputDryRun_ = savedDry;

    const bool keysOk = studioToggle && studioRestore && repeatIgnored &&
        panelOpen && panelClose && panelRepeatIgnored && hudToggle && hudRestore &&
        hudFromHidden && cineOn && cineOff && targetRepeatIgnored && targetPending &&
        resetPending && spaceRepeat && spaceFires && spaceReleaseStops && qeHeld &&
        focusClearsKeys && focusStopsFire && escOk && f11Toggle &&
        f11RepeatIgnored && f11Restore;
    ok = ok && keysOk;

    uiEnabled_ = true;
    chromeVisible_ = true;
    applyUiVisibility();
    tunables_.setHudVisible(true);
    tunables_.setVisible(true);
    tunables_.model().setFolded(0, true);
    tunables_.model().setFolded(1, true);
    tunables_.model().setFolded(2, true);
    tunables_.model().setFolded(3, true);
    tunables_.model().setFolded(4, true);
    tunables_.setScrollY(0.0f);
    resetCameraKnown();

    hud_.takePresetRequest();
    const ui::Rect chip = hud_.chipRect(1);
    const float chipX = chip.x + chip.w * 0.5f;
    const float chipY = chip.y + chip.h * 0.5f;
    const float dpiScale = ui::logicalScale(s.fbH);
    moveLogical(chipX, chipY);
    const bool dpiOk =
        near(pointer_.logicalX, chipX, 1.6f) &&
        near(pointer_.logicalY, chipY, 1.6f) &&
        near(pointer_.fbX, pointer_.logicalX * dpiScale, 2.5f) &&
        near(pointer_.fbY, pointer_.logicalY * dpiScale, 2.5f);
    const Vec3 camEyeChip0 = scene_.camera().eye();
    const Vec3 camTargetChip0 = scene_.camera().target();
    buttonEvent(0, true);
    const bool chipNoCamDrag = !scene_.camera().dragging();
    buttonEvent(0, false);
    edges();
    const char* lowName = hud_.chipName(1);
    const std::string chipReq = hud_.takePresetRequest();
    const bool chipClickOk = lowName && chipReq == lowName &&
        chipNoCamDrag && sameV(scene_.camera().eye(), camEyeChip0) &&
        sameV(scene_.camera().target(), camTargetChip0) && !scene_.camera().dragging();

    // Language selector click (EN) updates Hud + Tunables without moving the
    // camera; language state is restored to the saved value at the end.
    const ui::Language savedLanguage = language_;
    hud_.takeLanguageRequest();
    const ui::Rect enRect = hud_.languageRect(1);
    const ui::Rect esRect = hud_.languageRect(2);
    const Vec3 camEyeLang0 = scene_.camera().eye();
    moveLogical(enRect.x + enRect.w * 0.5f, enRect.y + enRect.h * 0.5f);
    const ui::UiClaim langClaim = hud_.hitTest(pointer_.logicalX, pointer_.logicalY);
    buttonEvent(0, true);
    buttonEvent(0, false);
    edges();
    const bool langEnOk = langClaim.kind == ui::UiClaimKind::Chip &&
        langClaim.section == 1 && langClaim.row == 1 &&
        language_ == ui::Language::En && hud_.language() == ui::Language::En &&
        tunables_.language() == ui::Language::En &&
        config_.opts.language == "en" &&
        sameV(scene_.camera().eye(), camEyeLang0) && !scene_.camera().dragging();
    moveLogical(esRect.x + esRect.w * 0.5f, esRect.y + esRect.h * 0.5f);
    buttonEvent(0, true);
    buttonEvent(0, false);
    edges();
    const bool langEsOk = language_ == ui::Language::Es &&
        hud_.language() == ui::Language::Es &&
        tunables_.language() == ui::Language::Es &&
        config_.opts.language == "es";
    // Drag-off cancel and non-left press do not change language.
    moveLogical(enRect.x + enRect.w * 0.5f, enRect.y + enRect.h * 0.5f);
    buttonEvent(0, true);
    moveLogical(400.0f, 400.0f);
    buttonEvent(0, false);
    edges();
    const bool langCancelOk = language_ == ui::Language::Es;
    moveLogical(enRect.x + enRect.w * 0.5f, enRect.y + enRect.h * 0.5f);
    buttonEvent(2, true);
    buttonEvent(2, false);
    edges();
    const bool langNonLeftOk = language_ == ui::Language::Es;
    setLanguage(savedLanguage);
    const bool langOk = langEnOk && langEsOk && langCancelOk && langNonLeftOk;

    const ui::Rect pr = tunables_.panelRect();
    const ui::Rect cr = tunables_.contentRect();
    resetCameraKnown();
    const Vec3 camEyePanel0 = scene_.camera().eye();
    const Vec3 camTargetPanel0 = scene_.camera().target();
    moveLogical(cr.x + 40.0f, cr.y + 12.0f);
    buttonEvent(0, true);
    buttonEvent(0, false);
    edges();
    const bool panelUnfold = !tunables_.model().folded(0) &&
        sameV(scene_.camera().eye(), camEyePanel0) &&
        sameV(scene_.camera().target(), camTargetPanel0) && !scene_.camera().dragging();

    const ui::Rect row0{cr.x, cr.y + 24.0f, std::max(0.0f, cr.w - 8.0f), 34.0f};
    const ui::Rect track = ui::sliderTrackForRow(row0);
    const float trackY = track.y + track.h * 0.5f;
    const float x20 = track.x + (20.0f - 5.0f) / (70.0f - 5.0f) * track.w;
    moveLogical(x20, trackY);
    buttonEvent(0, true);
    // Synthetic pointer positions are integer window points, so logical x can
    // quantize by up to one window pixel at non-1x/2x scales; exact mapping is
    // covered by ui.slider. Clamp checks below still hit the exact lo/hi ends.
    const bool sliderLive = tunables_.isDragging() && tunables_.activeSection() == 0 &&
        tunables_.activeRow() == 0 && near(config_.sim.jet_speed, 20.0f, 1.0f);
    const Vec3 camEyeSlider = scene_.camera().eye();
    const Vec3 camTargetSlider = scene_.camera().target();
    moveLogical(pr.right() - 2.0f, trackY);
    const bool sliderClampHi = near(config_.sim.jet_speed, 70.0f, 0.01f);
    moveLogical(pr.x + 2.0f, trackY);
    const bool sliderClampLo = near(config_.sim.jet_speed, 5.0f, 0.01f);
    const bool sliderNoOrbit = sameV(scene_.camera().eye(), camEyeSlider) &&
        sameV(scene_.camera().target(), camTargetSlider) && !scene_.camera().dragging();
    buttonEvent(0, false);
    edges();
    const bool sliderRelease = !tunables_.isDragging() &&
        tunables_.activeSection() == -1 && tunables_.activeRow() == -1;

    resetCameraKnown();
    const Vec3 camEyeBg0 = scene_.camera().eye();
    const Vec3 camTargetBg0 = scene_.camera().target();
    moveLogical(pr.x + pr.w * 0.5f, pr.bottom() - 5.0f);
    buttonEvent(0, true);
    moveLogical(pr.x + pr.w * 0.5f + 25.0f, pr.bottom() - 15.0f);
    const bool panelBgNoOrbit = !scene_.camera().dragging() &&
        sameV(scene_.camera().eye(), camEyeBg0) &&
        sameV(scene_.camera().target(), camTargetBg0);
    buttonEvent(0, false);
    edges();

    tunables_.setScrollY(0.0f);
    const float distPanel0 = scene_.camera().distance();
    wheelAt(pr.x + pr.w * 0.5f, pr.y + pr.h * 0.5f, 0.0f, -1.0f);
    const float panelScroll = tunables_.scrollY();
    scene_.camera().update(0.5f, 0.0);
    const bool wheelPanel = panelScroll > 0.5f &&
        near(scene_.camera().distance(), distPanel0, 0.05f);
    scene_.camera().place(Vec3{3.2f, 2.0f, 8.0f}, Vec3{2.2f, 1.3f, 0.0f});
    scene_.camera().update(0.1f, 0.0);
    const float distScene0 = scene_.camera().distance();
    wheelAt(320.0f, 420.0f, 0.0f, 1.0f);
    scene_.camera().update(0.5f, 0.0);
    const bool wheelScene = scene_.camera().distance() < distScene0 - 0.05f;

    resetCameraKnown();
    const Vec3 orbitEye0 = scene_.camera().eye();
    moveLogical(320.0f, 420.0f);
    buttonEvent(0, true);
    const bool orbitClaim = scene_.camera().dragging();
    moveLogical(370.0f, 440.0f);
    scene_.camera().update(0.5f, 0.0);
    const bool orbitMoved = !sameV(scene_.camera().eye(), orbitEye0, 0.02f);
    buttonEvent(0, false);
    edges();
    const bool orbitRelease = !scene_.camera().dragging();

    resetCameraKnown();
    const Vec3 panTarget0 = scene_.camera().target();
    moveLogical(320.0f, 420.0f);
    buttonEvent(2, true);
    const bool panClaim = scene_.camera().panning();
    moveLogical(350.0f, 405.0f);
    scene_.camera().update(0.5f, 0.0);
    const bool panMoved = !sameV(scene_.camera().target(), panTarget0, 0.02f);
    buttonEvent(2, false);
    edges();
    const bool panRelease = !scene_.camera().panning();
    moveLogical(320.0f, 420.0f);
    buttonEvent(1, true);
    const bool midClaim = scene_.camera().panning();
    buttonEvent(1, false);
    edges();
    const bool midRelease = !scene_.camera().panning();

    tunables_.setScrollY(0.0f);
    moveLogical(x20, trackY);
    buttonEvent(0, true);
    const bool uiDragBeforeFocus = tunables_.isDragging();
    keyEvent(' ', true, false);
    keyEvent('q', true, false);
    keyEvent('e', true, false);
    updateInteractiveFiring();
    focusLost();
    const bool uiFocusCleared = !tunables_.isDragging() &&
        tunables_.activeSection() == -1 && !keys_.isHeld(' ') &&
        !keys_.isHeld('q') && !keys_.isHeld('e') && !pointer_.down[0];
    updateInteractiveFiring();
    const bool focusFiringStopped = !firing_;
    buttonEvent(0, false);
    edges();

    resetCameraKnown();
    moveLogical(320.0f, 420.0f);
    buttonEvent(0, true);
    const bool camDragBeforeFocus = scene_.camera().dragging();
    focusLost();
    const bool camFocusCleared = !scene_.camera().dragging() &&
        !pointer_.down[0];
    buttonEvent(0, false);
    edges();

    const bool mouseOk = dpiOk && chipClickOk && langOk && panelUnfold && sliderLive &&
        sliderClampHi && sliderClampLo && sliderNoOrbit && sliderRelease &&
        panelBgNoOrbit && wheelPanel && wheelScene && orbitClaim && orbitMoved &&
        orbitRelease && panClaim && panMoved && panRelease && midClaim &&
        midRelease && uiDragBeforeFocus && uiFocusCleared && focusFiringStopped &&
        camDragBeforeFocus && camFocusCleared;
    ok = ok && mouseOk;

    config_ = savedCfg;
    uiEnabled_ = savedUi;
    chromeVisible_ = savedChrome;
    applyUiVisibility();
    tunables_.setVisible(savedPanelOpen);
    tunables_.setHudVisible(savedPanelHud);
    scene_.camera().place(savedEye, savedTarget);
    if (savedCine) scene_.camera().toggleCinematic();
    firing_ = savedFiring;
    wallClock_ = savedWall;
    pendingNextTarget_ = savedNext;
    pendingResetTarget_ = savedReset;
    fullscreen_ = savedFull;
    fullscreenToggles_ = savedToggles;
    s.stop = savedStop;
    syntheticInputDryRun_ = savedDry;
    hud_.takePresetRequest();
    keys_.focusLost();
    pointer_.focusLost();
    tunables_.onFocusLost();
    hud_.onFocusLost();

    if (detailOut) {
        char buf[640];
        std::snprintf(buf, sizeof buf,
                      "keys=space,q,e,t,r,l,g,h,c,f11,esc repeat_ignored=1 "
                      "studio=%d panel=%d hud=%d cine=%d target=%d reset=%d "
                      "space_fire=%d focus_clears=%d space_qe_ui_cam esc=%d f11_toggles=2 "
                      "claims=panel_header_slider_bg,chip>scene lang=1 "
                      "slider=20_70_5_live "
                      "wheel=panel_scene camera=orbit_pan_mid blocked_ui=%d "
                      "dpi=%.2f logic_ok=%d keys_ok=%d mouse_ok=%d",
                      keysOk ? 1 : 0, panelOpen && panelClose ? 1 : 0,
                      hudToggle ? 1 : 0, cineOn && cineOff ? 1 : 0,
                      targetPending ? 1 : 0, resetPending ? 1 : 0,
                      spaceFires && spaceReleaseStops ? 1 : 0,
                      focusClearsKeys && focusStopsFire && uiFocusCleared &&
                      camFocusCleared ? 1 : 0,
                      escOk ? 1 : 0, panelBgNoOrbit && sliderNoOrbit ? 1 : 0,
                      (double)dpiScale, dpiOk ? 1 : 0, keysOk ? 1 : 0,
                      mouseOk ? 1 : 0);
        *detailOut = buf;
    }
    return ok;
}

void App::handleEvent(LabglShowcase& s, const RGFW_event& ev)
{
    // Input/camera routing (t-fire-input-camera): all dragon controls and UI
    // claims are resolved here before scene/camera hooks (tunables panel/
    // background > HUD chip > scene/camera); focus loss clears held keys and
    // active pointer/UI/camera drags; F11 toggles fullscreen via RGFW.
    switch (ev.type) {
        case RGFW_keyPressed:
        case RGFW_keyReleased: {
            const bool down = ev.type == RGFW_keyPressed;
            keys_.onKey((unsigned)ev.key.value, down, ev.key.repeat);
            if (down && ev.key.value == RGFW_keyEscape) {
                s.stop = true;
                break;
            }
            if (down && !ev.key.repeat) {
                const unsigned key = (unsigned)ev.key.value;
                if (key == 't' || key == 'T') pendingNextTarget_ = true;
                if (key == 'r' || key == 'R') pendingResetTarget_ = true;
                if (key == 'g' || key == 'G') {
                    if (uiEnabled_) tunables_.onKey(key, true, false);
                }
                if (key == 'c' || key == 'C') scene_.camera().toggleCinematic();
                if (key == 'l' || key == 'L') config_.opts.studio = !config_.opts.studio;
                if (key == (unsigned)RGFW_keyF11) toggleFullscreen(s);
                if (key == 'h' || key == 'H') {
                    // H toggles HUD chrome only (panel independent); after
                    // --hud=0 hides the whole layer, H brings it back.
                    if (!uiEnabled_) {
                        uiEnabled_ = true;
                        chromeVisible_ = true;
                    } else {
                        chromeVisible_ = !chromeVisible_;
                    }
                    applyUiVisibility();
                }
            }
            break;
        }
        case RGFW_mousePosChanged: {
            const float prevX = pointer_.logicalX;
            const float prevY = pointer_.logicalY;
            const bool hadPrev = havePointerLogical_;
            pointer_.onMove(s.winW, s.winH, s.fbW, s.fbH,
                            static_cast<float>(ev.mouse.x), static_cast<float>(ev.mouse.y));
            havePointerLogical_ = true;
            bool consumed = false;
            if (uiEnabled_) consumed = tunables_.onMove(pointer_.logicalX, pointer_.logicalY);
            if (!consumed && uiEnabled_ && chromeVisible_)
                consumed = hud_.onMove(pointer_.logicalX, pointer_.logicalY);
            else if (consumed && uiEnabled_ && chromeVisible_)
                hud_.updateHover(pointer_.logicalX, pointer_.logicalY, false);
            if (hadPrev && pointer_.insideWindow &&
                (scene_.camera().dragging() || scene_.camera().panning())) {
                const float dx = pointer_.logicalX - prevX;
                const float dy = pointer_.logicalY - prevY;
                if (dx != 0.0f || dy != 0.0f)
                    scene_.camera().onMouseMove(dx, dy, ui::logicalHeight());
            }
            break;
        }
        case RGFW_mouseButtonPressed: {
            const int button = (int)ev.button.value;
            pointer_.onButton(button, true);
            bool consumed = false;
            if (uiEnabled_)
                consumed = tunables_.onPress(pointer_.logicalX, pointer_.logicalY, button);
            if (!consumed && uiEnabled_ && chromeVisible_)
                consumed = hud_.onPress(pointer_.logicalX, pointer_.logicalY, button);
            if (!consumed) scene_.camera().onMouseButton(button, true);
            break;
        }
        case RGFW_mouseButtonReleased: {
            const int button = (int)ev.button.value;
            pointer_.onButton(button, false);
            bool consumed = false;
            if (uiEnabled_)
                consumed = tunables_.onRelease(pointer_.logicalX, pointer_.logicalY, button);
            if (!consumed && uiEnabled_ && chromeVisible_) {
                consumed = hud_.onRelease(pointer_.logicalX, pointer_.logicalY, button);
                const int langReq = hud_.takeLanguageRequest();
                if (langReq >= 0) setLanguage(ui::languageFromIndex(langReq));
            }
            scene_.camera().onMouseButton(button, false);
            break;
        }
        case RGFW_mouseScroll: {
            pointer_.onScroll(ev.delta.x, ev.delta.y);
            bool consumed = false;
            if (uiEnabled_)
                consumed = tunables_.onWheel(pointer_.logicalX, pointer_.logicalY, ev.delta.y);
            if (!consumed && pointer_.insideWindow) {
                const float dy = ev.delta.y != 0.0f ? ev.delta.y : ev.delta.x;
                if (dy != 0.0f) scene_.camera().onWheel(dy);
            }
            break;
        }
        case RGFW_mouseEnter:
            pointer_.onEnter();
            havePointerLogical_ = false;
            break;
        case RGFW_mouseLeave:
            pointer_.onLeave();
            havePointerLogical_ = false;
            tunables_.updateHover(0.0f, 0.0f, false);
            hud_.updateHover(0.0f, 0.0f, false);
            break;
        case RGFW_windowFocusOut:
            // Focus loss must clear held Space/Q/E and any active UI drag.
            keys_.focusLost();
            pointer_.focusLost();
            scene_.camera().focusLost();
            havePointerLogical_ = false;
            hud_.onFocusLost();
            tunables_.onFocusLost();
            pendingNextTarget_ = false;
            pendingResetTarget_ = false;
            break;
        default:
            break;
    }
    // Legacy host exit behavior also honored on release (existing scaffold).
    if (ev.type == RGFW_keyReleased && ev.key.value == RGFW_keyEscape)
        s.stop = true;
}

void App::onEvent(LabglShowcase& s, const RGFW_event& ev)
{
    handleEvent(s, ev);
}

void App::onResize(LabglShowcase& s)
{
    ++resizeCount_;
    fbW_ = s.fbW;
    fbH_ = s.fbH;
    hud_.setViewport(s.fbW, s.fbH);
    tunables_.setViewport(s.fbW, s.fbH);
    if (scene_.targetWidth() > 0 || scene_.targetHeight() > 0) {
        std::string err;
        if (!scene_.onResize(s.fbW, s.fbH, &err))
            std::fprintf(stderr, "LabFire: scene target resize failed: %s\n", err.c_str());
    }
    if (post_.ready()) {
        std::string perr;
        if (!post_.resize(s.fbW, s.fbH, &perr)) {
            std::fprintf(stderr, "LabFire: post chain resize failed: %s\n", perr.c_str());
            postFailed_ = true;
            exitCode_ = 1;
        }
    }
}

void App::onShutdown(LabglShowcase& s)
{
    (void)s;
    // Module-owned GPU resources are released by their owners before this;
    // any leftovers are released in kernels->readbacks->buffers->textures order.
    embers_.destroy(gpu_);
    embersReady_ = false;
    targets_.destroy(gpu_);
    targetsReady_ = false;
    bodyKernels_.destroy(gpu_);
    dragon_.shutdown();
    dragonReady_ = false;
    post_.shutdown();
    volume_.shutdown(gpu_);
    scene_.shutdown();
    sim_.destroy(gpu_);
    noiseLut_.destroy(gpu_);
    ui::shutdownFonts();
    assets_.releaseTextures();
    const int leftover = gpu_.shutdown();
    if (leftover > 0)
        std::fprintf(stderr, "LabFire GPU: shutdown released %d remaining resource(s)\n", leftover);
    gpu_.setPassTiming(false);
    ready_ = false;
}

} // namespace labfire

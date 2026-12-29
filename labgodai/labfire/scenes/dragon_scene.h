#pragma once

// Main dragon scene helpers (t-fire-scene-dragon): port of scripts/main.gd
// breath/jet envelope state machine and the impact/jet OmniLight3D equivalent
// parameters (reference main.gd::_setup_lights / _scene_process_early /
// _scene_step / _scene_process). Kept pure/CPU so App and probes share the
// exact formulas.

#include "config.h"

#include <string>

namespace labfire {

struct SceneEnvelopeState {
    double fireLevel = 0.0;   // fire_level (7/s attack, 4/s release envelope)
    double fireMid = 0.0;     // fire_mid (5/s follower used by jet light)
    double impact = 0.0;      // impact envelope (5/s toward contact state)
    double jetFront = 0.0;    // jet front distance (m)
    double jetTail = 0.0;     // jet tail distance (m)
    double throatHeat = 0.0;  // throat heat (1.5 s build, 1.3 s decay)
    double mouthSmoke = 0.0;  // mouth smoke amount (0..1)

    void reset() { *this = SceneEnvelopeState{}; }
};

struct ScenePointLight {
    Vec3 position{0.0f, 0.0f, 0.0f};
    float range = 1.0f;
    Vec3 color{1.0f, 1.0f, 1.0f};
    float energy = 0.0f;      // Godot-compatible light energy (already includes flicker/override)
    float attenuation = 1.0f; // reference omni_attenuation (decay exponent)
    float specular = 1.0f;    // reference light_specular amount
    float shadowBias = 0.0f;  // reference omni shadow bias (world units)
    bool shadow = false;
};

struct ScenePointLights {
    ScenePointLight impact;
    ScenePointLight jet;
};

// Reference light constants (scripts/main.gd::_setup_lights).
constexpr float kImpactLightRange = 60.0f;
constexpr float kJetLightRange = 40.0f;
constexpr float kOmniLightAttenuation = 1.8f;
constexpr float kOmniLightSpecular = 0.6f;
constexpr float kImpactLightShadowBias = 0.08f;

Vec3 impactLightColor();
Vec3 jetLightColor();

// Reference main.gd::_flicker(t, s).
double flicker(double time, double seed);

// Reference Godot get_omni_attenuation(distance, inv_range, decay); exposed
// for probes and documentation.
float omniAttenuation(float distance, float range, float decay);

// Advance fire_level/fire_mid/jet_front/jet_tail/impact/throat_heat/
// mouth_smoke by one fixed step (reference _scene_process_early +
// _scene_step). `firing` is sampled for this step before it runs.
void advanceSceneEnvelopes(SceneEnvelopeState& state, bool firing, double dt,
                           double jetSpeed, double jetReach);

// Compute impact/jet light positions/energies for the frame (reference
// main.gd::_scene_process). `bodyGlow` is the active Burnable glow (0 when no
// body/--no-rock). `cfg.opts.hasImpactLight` overrides impact energy exactly.
ScenePointLights computeScenePointLights(const Config& cfg,
                                         const SceneEnvelopeState& state,
                                         double simTime,
                                         const Vec3& rockCenter,
                                         const Vec3& mouth,
                                         const Vec3& jetDir,
                                         float bodyGlow);

} // namespace labfire

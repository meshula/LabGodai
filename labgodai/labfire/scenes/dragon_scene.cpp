#include "scenes/dragon_scene.h"

#include <algorithm>
#include <cmath>

namespace labfire {

namespace {
constexpr double kPi = 3.14159265358979323846;

double smoothstepd(double e0, double e1, double x)
{
    double t = std::clamp((x - e0) / (e1 - e0), 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}
} // namespace

Vec3 impactLightColor() { return Vec3{1.0f, 0x7a / 255.0f, 0x2a / 255.0f}; } // #ff7a2a
Vec3 jetLightColor() { return Vec3{1.0f, 0x8a / 255.0f, 0x3a / 255.0f}; }    // #ff8a3a

double flicker(double t, double s)
{
    return 0.78 + 0.14 * std::sin(t * 31.7 + s) +
           0.08 * std::sin(t * 57.3 + s * 2.1) +
           0.06 * std::sin(t * 13.1 + s * 0.7);
}

float omniAttenuation(float distance, float range, float decay)
{
    float nd = distance / std::max(range, 1.0e-4f);
    nd *= nd;
    nd *= nd; // nd^4
    nd = std::max(1.0f - nd, 0.0f);
    nd *= nd; // nd^2
    return nd * std::pow(std::max(distance, 0.0001f), -decay);
}

void advanceSceneEnvelopes(SceneEnvelopeState& s, bool firing, double dt,
                           double jetSpeed, double jetReach)
{
    const double goal = firing ? 1.0 : 0.0;
    const double rate = goal > s.fireLevel ? 7.0 : 4.0;
    s.fireLevel += (goal - s.fireLevel) * std::min(1.0, dt * rate);
    s.fireMid += (s.fireLevel - s.fireMid) * std::min(1.0, dt * 5.0);

    const double advance = jetSpeed * 0.6 * dt;
    if (firing) {
        s.jetFront = std::min(jetReach + 1.5, s.jetFront + advance);
        s.jetTail = 0.0;
    } else if (s.jetFront > 0.0) {
        s.jetTail += advance;
        if (s.jetTail >= s.jetFront + 1.0) {
            s.jetFront = 0.0;
            s.jetTail = 0.0;
        }
    }

    const double impactOn =
        (s.jetFront >= jetReach - 0.4 && s.jetTail < jetReach) ? 1.0 : 0.0;
    s.impact += (impactOn - s.impact) * std::min(1.0, dt * 5.0);

    if (firing)
        s.throatHeat = std::min(1.0, s.throatHeat + dt / 1.5);
    else
        s.throatHeat *= std::exp(-dt / 1.3);

    const double tailGate = s.jetFront > 0.0 ? s.jetTail : 9.0;
    s.mouthSmoke = firing ? 0.0 : s.throatHeat * smoothstepd(0.3, 1.2, tailGate);
}

ScenePointLights computeScenePointLights(const Config& cfg,
                                         const SceneEnvelopeState& state,
                                         double simTime,
                                         const Vec3& rockCenter,
                                         const Vec3& mouth,
                                         const Vec3& jetDir,
                                         float bodyGlow)
{
    ScenePointLights out;
    const double t = simTime;
    const double flickerImpact = flicker(t, 0.0);
    const double flickerJet = flicker(t, 2.3);

    ScenePointLight& impact = out.impact;
    impact.position = Vec3{rockCenter.x - jetDir.x * 1.9f,
                           rockCenter.y - jetDir.y * 1.9f + 0.9f,
                           rockCenter.z - jetDir.z * 1.9f};
    impact.range = kImpactLightRange;
    impact.color = impactLightColor();
    impact.attenuation = kOmniLightAttenuation;
    impact.specular = kOmniLightSpecular;
    impact.shadowBias = kImpactLightShadowBias;
    impact.shadow = true;
    double impactEnergy = (state.impact * 90.0 + (double)bodyGlow * 14.0) / kPi *
                          flickerImpact;
    if (cfg.opts.hasImpactLight) impactEnergy = (double)cfg.opts.impactLight;
    impact.energy = (float)impactEnergy;

    ScenePointLight& jet = out.jet;
    jet.position = Vec3{mouth.x + jetDir.x * 3.0f,
                        mouth.y + jetDir.y * 3.0f + 0.5f,
                        mouth.z + jetDir.z * 3.0f};
    jet.range = kJetLightRange;
    jet.color = jetLightColor();
    jet.attenuation = kOmniLightAttenuation;
    jet.specular = kOmniLightSpecular;
    jet.shadowBias = 0.0f;
    jet.shadow = false;
    jet.energy = (float)(state.fireMid * 55.0 / kPi * flickerJet);
    return out;
}

} // namespace labfire

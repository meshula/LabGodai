#pragma once

// Procedural wyvern dragon (t-fire-dragon): port of scripts/scene/dragon.gd +
// geo_builder.gd, its spatial materials (dragon_body/skin/horn/wing/flat/glow)
// and breath-driven animation / mouth-jet tracking.
//
// - Geometry: Catmull-Rom centripetal splines, tubes/spikes/blobs/lofts/cones,
//   150x29 vertex-shader-equivalent body tube (rebuilt on CPU from 200 spine
//   samples), 58 dorsal spikes, lofted skull/jaw, horn crown, teeth, tongue,
//   eyes, glowing gullet, digitigrade legs/claws, two wing skeletons + red
//   scalloped membranes. All pieces are built once at init; the body tube and
//   dorsal spikes are updated per frame in shared CPU-side buffers.
// - Materials: one MSL shader (shaders/dragon.msl) with kind branches matching
//   dragon_body/skin/horn/wing/flat/glow, sampling dragon.scales/belly/wing,
//   FireSim light/far/vis, NoiseLut noise/LUT, hero moon + studio direct light
//   and scene ambient/fire GI. Metal-only draw; GL keeps CPU geometry/probes.
// - Animation: Dragon::update(dt, time, fire) ports dragon.gd::update: breath
//   envelope, recoil, head sway/shake, jaw opening, mouth/jet direction,
//   13-point spine deformation, 200 arc-length samples, spikes, wing flap.
//   App drives it per fixed step with fireLevel_ and feeds mouth/jet to
//   FireSim, Burnable targets and Embers.
// - RT register_rt piece list is intentionally dormant (LabFire has no RT;
//   rt_strength stays 0, documented in docs/dragon.md).

#include "config.h"
#include "scenes/dragon_scene.h"

#include <labgl/gl.h>

#include <memory>
#include <string>

namespace labfire {

class Assets;
class FireSim;
class NoiseLut;
struct ShadowBinding;
struct PointShadowBinding;

struct DragonPose {
    Vec3 mouth;      // mouth_position (world)
    Vec3 jetDir;     // normalized jet_direction
    Vec3 headDir;
    Vec3 headUp;
    Vec3 headSide;
    Vec3 headBase;
    float jawAngle = 0.0f;
    float breath = 0.0f;     // chest swell (0.03*sin + 0.03*fire)
    float fireBreath = 0.0f; // shared fire_breath = fire_level (glow/emission)
    float recoil = 0.0f;
    float flap = 0.0f;
};

struct DragonGeometryStats {
    bool valid = false;
    int drawItems = 0;
    int meshes = 0;
    int vertices = 0;
    int triangles = 0;
    int bodyRings = 150;
    int bodySegs = 28;
    int bodyVertices = 4350;
    int bodyTriangles = 8344;
    int dorsalSpikes = 58;
    int wings = 2;
    int eyes = 2;
    int closedPieces = 0;
    int outwardBad = 0;
    bool finite = true;
    bool uvFinite = true;
    bool indicesValid = true;
    bool normalsUnit = true;
    float minBounds[3] = {0, 0, 0};
    float maxBounds[3] = {0, 0, 0};
};

struct DragonRenderProbe {
    bool ready = false;
    bool renderEnabled = false;
    bool shader = false;
    int texturesLoaded = 0;
    int drawCalls = 0;
    int totalDrawItems = 0;
    int totalVerticesDrawn = 0;
    bool mapUpdateOk = true;
};

class Dragon {
public:
    Dragon();
    ~Dragon();
    Dragon(const Dragon&) = delete;
    Dragon& operator=(const Dragon&) = delete;

    // Builds CPU geometry and (Metal) shader/buffers; on GL only CPU state.
    bool init(std::string* error = nullptr);
    void shutdown();
    bool ready() const;

    // Advance animation state (port of dragon.gd::update). dt is the fixed/
    // frame delta used for recoil easing; time is simulated time; fire is the
    // breath envelope 0..1.
    void update(float dt, double time, float fire);
    void resetAnimation();

    const Vec3& mouthPosition() const;
    const Vec3& jetDirection() const;
    const DragonPose& pose() const;
    const Vec3& spineSample(int index) const; // 0..199
    int spineSampleCount() const;

    bool renderEnabled() const;

    // Draw into the currently bound scene target with the scene camera matrices
    // on the GL stack (no matrix gets pushed by this call).
    void draw(const Config& cfg, FireSim& sim, const NoiseLut& noise,
              Assets& assets, const float cameraEye[3], double simTime,
              const ShadowBinding& shadow, const ScenePointLights& lights,
              const PointShadowBinding& pointShadow);

    // Draw casters into the currently bound moon shadow target with the
    // caller's shadow shader (u_lightVP already set); uses per-item u_model.
    void drawShadow(GLuint shadowShader);

    bool probeGeometry(DragonGeometryStats* out, std::string* error = nullptr) const;
    bool probeRender(DragonRenderProbe* out, std::string* error = nullptr) const;

    // Pure pose math for deterministic probes (same formulas as update).
    static bool evaluatePose(double time, float fire, double recoil, DragonPose* out);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace labfire

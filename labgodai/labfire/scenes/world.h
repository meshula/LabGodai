#pragma once

// Outdoor night world (t-fire-world-night): port of scripts/scene/world_env.gd
// outdoor path: night sky, moon + studio directional lighting, 600x600
// textured/scorched ground with fire GI/fog, procedural distant ridge, and a
// directional moon shadow map sized by the active preset.
//
// Metal-only render/shader path; CPU geometry/probe data stays available on GL
// (scene rendering on GL keeps its debug-scene fallback).

#include "config.h"
#include "scenes/dragon_scene.h"

#include <labgl/gl.h>

#include <memory>
#include <string>

namespace labfire {

class Assets;
class FireSim;
class NoiseLut;
struct SceneCameraFrame;

// Light-space shadow map binding handed to material shaders/actors.
struct ShadowBinding {
    GLuint texture = 0;
    float lightVP[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    // x = 1/shadowSize (texel), y = depth bias, z = enabled (0/1), w = PCF radius
    float params[4] = {1.0f / 2048.0f, 0.0030f, 0.0f, 1.0f};
};

// Impact OmniLight point-shadow atlas binding (3x2 faces, linear distance /
// range stored in RGBA16F, GL-oriented cells; see pointShadowFace in shaders).
struct PointShadowBinding {
    GLuint texture = 0;
    float lightPos[3] = {0.0f, 0.0f, 0.0f};
    float range = 60.0f;
    float bias = 0.08f;
    // x = 1/3 atlas-u, y = 1/2 atlas-v, z = range, w = enabled
    float meta[4] = {1.0f / 3.0f, 0.5f, 60.0f, 0.0f};
    int faceSize = 0;
    int atlasW = 0;
    int atlasH = 0;
};

struct WorldPointShadowProbe {
    bool ready = false;
    bool finite = false;
    int faceSize = 0;
    int atlasW = 0;
    int atlasH = 0;
    int faces = 6;
    float coverage = 0.0f;
    float rockSample = 1.0f;
    float rockDist = 0.0f;
    bool rockSampleOk = false;
    float lightPos[3] = {0.0f, 0.0f, 0.0f};
    float range = 0.0f;
    float bias = 0.0f;
};

struct WorldGeometryStats {
    bool valid = false;
    bool renderEnabled = false;
    int shaders = 0;
    int texturesLoaded = 0;
    int drawCalls = 0;
    float groundExtent = 600.0f;
    bool groundTexture = false;
    int ridgeRings = 2;
    int ridgeSegments = 220;
    int ridgeTriangles = 880;
    int ridgeVertices = 2640;
    float ridgeMinHeight = 0.0f;
    float ridgeMaxHeight = 0.0f;
    float ridgeMinRadius = 170.0f;
    float ridgeMaxRadius = 260.0f;
    int shadowSize = 0;
    float shadowMaxDistance = 70.0f;
    float shadowBias = 0.05f;
    float shadowNormalBias = 1.5f;
    bool finite = true;
    float scorch = 0.0f;
};

struct WorldShadowProbe {
    bool ready = false;
    int size = 0;
    bool finite = true;
    float coverage = 0.0f;
    float depthMin = 1.0f;
    float depthMax = 1.0f;
    float texel = 0.0f;
    float rockUv[2] = {0.0f, 0.0f};
    float rockDepth = 0.0f;
    float rockSample = 0.0f;
    bool rockSampleOk = false;
    float lightVP[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
};

class World {
public:
    World();
    ~World();
    World(const World&) = delete;
    World& operator=(const World&) = delete;

    bool init(std::string* error = nullptr);
    void shutdown();
    bool renderEnabled() const;
    int shaderCount() const;

    // Called inside the scene pass: sky first (depth off), then ground+ridge
    // (depth on, matrices already loaded on the GL stack).
    void drawSky(const Config& cfg, const SceneCameraFrame& frame, Assets& assets);
    void drawGroundAndRidge(const Config& cfg, const SceneCameraFrame& frame,
                            FireSim& sim, const NoiseLut& noise, Assets& assets,
                            const ShadowBinding& shadow,
                            const ScenePointLights& lights,
                            const PointShadowBinding& pointShadow);

    // Moon shadow pass: binds/clears the preset-sized shadow target, sets the
    // shadow shader + u_lightVP, exposes the shader for caster draws; call
    // endShadowPass() after drawing casters.
    bool beginShadowPass(const Config& cfg, const SceneCameraFrame& frame,
                         ShadowBinding* out, std::string* error = nullptr);
    void endShadowPass();
    GLuint shadowShader() const;

    // Impact OmniLight point-shadow atlas: 6 perspective faces rendered into
    // a 3x2 RGBA16F atlas (linear distance/range). begin clears/binds the
    // atlas and shadow shader; call setPointShadowFace(face) then draw casters
    // with pointShadowShader() for each face; end unbinds and returns the
    // binding metadata.
    bool beginPointShadowPass(const Config& cfg, const Vec3& lightPos,
                              float range, std::string* error = nullptr);
    void setPointShadowFace(int face);
    void endPointShadowPass();
    GLuint pointShadowShader() const;
    PointShadowBinding pointShadowBinding() const;
    bool probePointShadow(WorldPointShadowProbe* out, std::string* error = nullptr);

    void setScorch(float value);
    void resetScorch();
    float scorch() const;

    bool probeGeometry(WorldGeometryStats* out, std::string* error = nullptr) const;
    bool probeShadow(WorldShadowProbe* out, std::string* error = nullptr);

    static constexpr float kGroundExtent = 600.0f;
    static constexpr float kShadowMaxDistance = 70.0f;
    static constexpr float kShadowBias = 0.05f;
    static constexpr float kShadowNormalBias = 1.5f;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace labfire

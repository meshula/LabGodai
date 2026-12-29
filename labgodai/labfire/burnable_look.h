#pragma once

// Burnable deformation + appearance rendering (t-fire-burnable-look).
//
// Draws the active Burnable mesh with the GPU body state textures and the four
// reference looks (0 stone, 1 wood, 2 iron, 3 dummy), plus the lava/ember pool
// and drip instances. Metal-only (the GL variant has no compute stage/body
// state); SceneRenderer owns one instance and calls draw() inside the scene
// pass after the debug ground/geometry.

#include "config.h"
#include "scenes/dragon_scene.h"

#include <labgl/gl.h>

#include <cstdint>
#include <string>
#include <vector>

namespace labfire {

class Assets;
class Burnable;
struct BurnableMaterial;
class FireSim;
class NoiseLut;

struct ShadowBinding;
struct PointShadowBinding;

struct LookProbeData {
    bool valid = false;
    int shaders = 0;
    int materials = 0;
    int texturesLoaded = 0;
    int surfaces = 0;
    int vertices = 0;
    int indices = 0;
    bool hasBurnShader = false;
    bool hasPoolShader = false;
    bool hasDripShader = false;
    std::string surfaceSummary;
};

class BurnableLook {
public:
    BurnableLook() = default;
    ~BurnableLook() = default;
    BurnableLook(const BurnableLook&) = delete;
    BurnableLook& operator=(const BurnableLook&) = delete;

    bool init(std::string* error = nullptr);
    void shutdown();
    bool enabled() const { return enabled_; }
    GLuint burnShader() const { return burnShader_; }

    // Called inside the scene render pass with the camera view on the matrix
    // stack (after opaque debug geometry, before volume/post).
    void draw(const Config& cfg, const Burnable& body, FireSim& sim,
              const NoiseLut& noise, Assets& assets, double simTime,
              const float cameraEye[3], const ShadowBinding& shadow,
              const ScenePointLights& lights,
              const PointShadowBinding& pointShadow);

    // Moon shadow caster pass (rest mesh + pose matrix, u_model only).
    // The caller has already bound the shadow shader and u_lightVP.
    void drawShadow(GLuint shadowShader, const Burnable& body);

    bool probe(const Burnable* body, LookProbeData* out,
               std::string* error = nullptr) const;

private:
    struct MatTextures {
        const BurnableMaterial* material = nullptr;
        GLuint albedo = 0;
        GLuint normal = 0;
        GLuint orm = 0;
        bool useNormal = false;
        bool useOrm = false;
    };

    struct BodyMesh {
        const Burnable* body = nullptr;
        uint64_t geometryHash = 0;
        GLuint vbo = 0;
        GLuint ibo = 0;
        struct Range {
            int first = 0; // index offset in ibo
            int count = 0;
        };
        std::vector<Range> ranges;
    };

    bool initUniforms(std::string* error);
    void shutdownBodyMesh();
    bool ensureBodyMesh(const Burnable& body);
    const MatTextures& materialTextures(const BurnableMaterial* material,
                                        Assets& assets);
    void drawBody(const Config& cfg, const Burnable& body, FireSim& sim,
                  const NoiseLut& noise, Assets& assets, double simTime,
                  const float eye[3], const ShadowBinding& shadow,
                  const ScenePointLights& lights,
                  const PointShadowBinding& pointShadow);
    void drawDrips(const Burnable& body);
    void drawPool(const Config& cfg, const Burnable& body, const NoiseLut& noise,
                  double simTime);
    GLuint whiteTexture();

    bool enabled_ = false;
    GLuint burnShader_ = 0;
    GLuint poolShader_ = 0;
    GLuint dripShader_ = 0;
    GLuint whiteTex_ = 0;
    std::vector<MatTextures> matCache_;
    std::vector<float> dripSphere_;
    BodyMesh bodyMesh_;
    bool uniformsInit_ = false;
    uint64_t drawCount_ = 0;
    uint64_t bodyDrawCount_ = 0;
};

} // namespace labfire

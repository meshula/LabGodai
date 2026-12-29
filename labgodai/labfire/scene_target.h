#pragma once

// Scene pipeline: offscreen HDR color + depth target, LabCamera-backed orbit
// camera and a forward lit-geometry draw path (t-fire-scene-pipeline).
//
// - SceneTarget: RGBA16F color + depth texture + framebuffer at drawable size,
//   rebuilt on resize. The depth texture is sampleable by the volume pass and
//   can also be read back synchronously in probe/still phases.
// - OrbitCamera: reference orbit/dragon-preset camera wrapped around
//   LabCamera's lc_camera. Produces view/projection matrices and the ray
//   reconstruction inputs (eye, forward/right/up, tan half-FOV, near/far)
//   consumed later by the volume raymarch.
// - SceneRenderer: forward metallic-roughness shading with two view-space
//   directional lights + hemisphere ambient, a debug/test scene (lit ground
//   plane, colored cube, sphere and emissive marker), a placeholder ACES
//   present pass to the root target, and scene self-test/probe helpers.
//
// Conventions documented in docs/scene-pipeline.md:
//   * scene color is linear HDR RGBA16F; present writes display-linear values
//     to the sRGB root (the root encodes on store);
//   * vertex attributes follow LabGL ImmVertex slots: 0 position, 1 color,
//     2 texcoord, 3 normal, 4 tangent;
//   * material/shaders use a forward metallic-roughness BRDF (GGX + Schlick)
//     with per-draw base color/emissive/metallic/roughness uniforms and two
//     directional lights; future dragon/burnable/steel materials extend the
//     same shader/bindings with texture maps and fire-light 3D textures.

#include "burnable_look.h"
#include "config.h"
#include "scenes/world.h"

#include <labgl/gl.h>
#include <LabCamera/LabCamera.h>

#include <cstdint>
#include <string>
#include <vector>

namespace labfire {

class Embers;
class Dragon;

struct Mat4f {
    float m[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
};

Mat4f mat4Mul(const Mat4f& a, const Mat4f& b);

struct SceneCameraFrame {
    float eye[3] = {0, 0, 0};
    float forward[3] = {0, 0, -1};
    float right[3] = {1, 0, 0};
    float up[3] = {0, 1, 0};
    float tanX = 0.383864f;
    float tanY = 0.383864f;
    float nearPlane = 0.1f;
    float farPlane = 900.0f;
    float fovYDeg = 42.0f;
    Mat4f view;
    Mat4f projection;
    Mat4f viewProjection;
    int width = 0;
    int height = 0;
};

class OrbitCamera {
public:
    OrbitCamera();

    void reset();
    void place(const Vec3& eye, const Vec3& target);
    void applyPreset(const char* name);
    void update(float dt, double time);
    void buildFrame(int width, int height, SceneCameraFrame* out) const;

    // Interactive orbit input (reference orbit_camera.gd _unhandled_input):
    // left drag orbits, right/middle drag pans, wheel zooms (positive = in).
    // Any input interrupts the cinematic path while keeping the current pose.
    void onMouseButton(int button, bool down); // 0 left, 1 middle, 2 right
    void onMouseMove(float dxLogical, float dyLogical, float logicalHeight);
    void onWheel(float deltaY);
    void toggleCinematic();
    void interruptCinematic();
    void focusLost();
    bool dragging() const { return dragging_; }
    bool panning() const { return panning_; }

    bool cinematic() const { return cinematic_; }
    Vec3 target() const { return target_; }
    float distance() const { return distance_; }
    float yaw() const { return yaw_; }
    float polar() const { return polar_; }
    Vec3 eye() const;
    uint64_t revision() const { return revision_; }

private:
    void fromPosition(const Vec3& eye);
    void apply();
    void setupLens();

    lc_camera cam_{};
    Vec3 target_{};
    Vec3 goalTarget_{};
    float distance_ = 16.0f;
    float yaw_ = 0.0f;
    float polar_ = 1.2f;
    float goalDistance_ = 16.0f;
    float goalYaw_ = 0.0f;
    float goalPolar_ = 1.2f;
    float minDistance_ = 3.0f;
    float maxDistance_ = 46.0f;
    float maxPolar_ = 1.555088f; // PI * 0.495
    float damping_ = 9.0f;
    bool cinematic_ = false;
    bool dragging_ = false;
    bool panning_ = false;
    uint64_t revision_ = 0;
};

struct SceneTarget {
    GLuint colorTex = 0;
    GLuint depthTex = 0;
    GLuint renderTarget = 0;
    int width = 0;
    int height = 0;
    uint64_t generation = 0;

    bool valid() const { return colorTex != 0 && depthTex != 0 && renderTarget != 0; }
    bool ensureSize(int w, int h, std::string* error = nullptr);
    void release();
};

struct SceneProbeCase {
    std::string id;
    bool pass = false;
    std::string detail;
};

// Optional per-frame extras drawn inside the scene pass (active burnable
// target: deformed mesh, lava pool, drips; GPU embers). Null in scene
// self-tests.
struct SceneExtras {
    Dragon* dragon = nullptr;
    const Burnable* body = nullptr;
    FireSim* sim = nullptr;
    const NoiseLut* noise = nullptr;
    Assets* assets = nullptr;
    Embers* embers = nullptr;
    double simTime = 0.0;
    ScenePointLights pointLights;
};

struct SceneSelfTestReport {
    bool ran = false;
    std::vector<SceneProbeCase> cases;
};

class SceneRenderer {
public:
    SceneRenderer();

    bool init(std::string* error = nullptr);
    void shutdown();

    // Sizes the main scene target to the drawable (and releases/recreates on
    // changes). Safe to call between frames (resize callback) or every frame.
    bool onResize(int fbW, int fbH, std::string* error = nullptr);

    // Updates the camera, renders the debug scene into the offscreen target,
    // then runs the placeholder tonemap present into the root drawable.
    bool renderFrame(const Config& cfg, int fbW, int fbH, float dt, double time,
                     std::string* error = nullptr);
    // Split path for volume integration: render scene only, then present a
    // caller-supplied HDR color texture (scene color or volume composite).
    bool renderScene(const Config& cfg, int fbW, int fbH, float dt, double time,
                     std::string* error = nullptr);
    bool renderSceneWithExtras(const Config& cfg, int fbW, int fbH, float dt,
                               double time, const SceneExtras& extras,
                               std::string* error = nullptr);
    bool lookProbe(const Burnable* body, LookProbeData* out,
                   std::string* error = nullptr) const;
    bool presentColor(GLuint colorTex, const Config& cfg, int fbW, int fbH,
                      std::string* error = nullptr);
    bool presentDisplayTexture(GLuint displayTex, int fbW, int fbH,
                               std::string* error = nullptr);

    // Self-tests: camera math, shader compile, color+depth rendering, depth
    // texture sampling, present tonemap, resize and the main target state.
    bool runSelfTest(int mainW, int mainH, SceneSelfTestReport* out,
                     std::string* error = nullptr);

    const SceneTarget& target() const { return target_; }
    const SceneCameraFrame& frame() const { return frame_; }
    OrbitCamera& camera() { return camera_; }
    const OrbitCamera& camera() const { return camera_; }
    World& world() { return world_; }
    const World& world() const { return world_; }
    int targetWidth() const { return target_.width; }
    int targetHeight() const { return target_.height; }

private:
    bool ensureShaders(std::string* error);
    void initUniforms();
    void renderSceneInto(SceneTarget& target, const SceneCameraFrame& frame,
                         const Config* cfg, const SceneExtras* extras,
                         std::string* error);
    void drawDebugGeometry(const SceneCameraFrame& frame, bool hideProps);
    void drawMesh(const Vec3* positions, const Vec3* normals, const Vec3* colors,
                  size_t vertexCount, float metallic, float roughness,
                  const float emissive[3], const float baseColor[4]);
    bool presentInto(GLuint rt, int w, int h, GLuint colorTex, GLuint depthTex,
                     float exposure, int mode, const SceneCameraFrame* frame,
                     std::string* error);
    bool presentRoot(const Config& cfg, int fbW, int fbH, std::string* error);
    bool readTargetColor(GLuint rt, int x, int y, int w, int h, float* rgba);
    bool readTargetDepth(GLuint rt, int x, int y, float* depth);
    bool samplePresentDepth(const SceneTarget& scene, const SceneCameraFrame& frame,
                            int px, int py, float* depthOut);
    bool samplePresentColor(const SceneTarget& scene, const SceneCameraFrame& frame,
                            float exposure, int px, int py, float* rgbOut);

    GLuint geomShader_ = 0;
    GLuint presentShader_ = 0;
    BurnableLook burnLook_;
    World world_;
    ShadowBinding frameShadow_;
    PointShadowBinding framePointShadow_;
    SceneTarget target_;
    OrbitCamera camera_;
    SceneCameraFrame frame_;
    std::vector<float> groundVerts_;
    std::vector<float> cubeVerts_;
    std::vector<float> sphereVerts_;
    std::vector<float> markerVerts_;
    bool initialized_ = false;
};

} // namespace labfire

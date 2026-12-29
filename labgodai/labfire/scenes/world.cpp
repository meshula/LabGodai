#include "scenes/world.h"

#include "assets.h"
#include "labfire_sim_msl_embedded.h"
#include "noise_lut.h"
#include "sim.h"
#include "scene_target.h"

#include <labgl/labgl_dispatch.h>
#include <labgl/labgl_pipeline.h>
#include <labgl/labgl_redefine.h>
#include <labgl/labgl_rendertarget.h>
#include <labgl/labgl_window.h>
#include <labgl/gl.h>
#include <LabCamera/LabCamera.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

namespace labfire {

namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr int kRidgeSegments = 220;
constexpr int kRidgeRings = 2;
constexpr float kRidgeRingRadius[kRidgeRings] = {170.0f, 260.0f};
constexpr float kRidgeRingMinH[kRidgeRings] = {3.0f, 12.0f};
constexpr float kRidgeRingMaxH[kRidgeRings] = {22.0f, 52.0f};

// Reference NoiseField.Mulberry32 (32-bit wrapping arithmetic).
struct Mulberry32 {
    uint32_t a = 0;
    explicit Mulberry32(uint32_t seed) : a(seed) {}
    double next()
    {
        a = (a + 0x6D2B79F5u);
        uint32_t t = a;
        t = ((t ^ (t >> 15)) * (t | 1u));
        t = (t ^ (t + (((t ^ (t >> 7)) * (t | 61u)))));
        t = (t ^ (t >> 14));
        return (double)t / 4294967296.0;
    }
};

struct Mat4 {
    float m[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
};

Mat4 identity4() { return Mat4{}; }

Mat4 mul4(const Mat4& a, const Mat4& b)
{
    Mat4 o;
    for (int c = 0; c < 4; ++c) {
        for (int r = 0; r < 4; ++r) {
            float s = 0.0f;
            for (int k = 0; k < 4; ++k) s += a.m[k * 4 + r] * b.m[c * 4 + k];
            o.m[c * 4 + r] = s;
        }
    }
    return o;
}

Mat4 fromLc(const lc_m44f& m)
{
    Mat4 out;
    const float* src = reinterpret_cast<const float*>(&m);
    std::memcpy(out.m, src, sizeof(out.m));
    return out;
}

void setF4(GLuint sh, const char* name, float x, float y, float z, float w)
{
    const float v[4] = {x, y, z, w};
    lglShaderUniform(sh, name, GL_FLOAT_VEC4, v);
}

void setM4(GLuint sh, const char* name, const Mat4& m)
{
    lglShaderUniform(sh, name, GL_FLOAT_MAT4, m.m);
}

void setS(GLuint sh, const char* name, GLenum type, GLuint tex)
{
    lglShaderUniform(sh, name, type, &tex);
}

GLuint makeWhiteTexture()
{
    GLuint tex = 0;
    glGenTextures(1, &tex);
    if (!tex) return 0;
    const unsigned char px[4] = {255, 255, 255, 255};
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);
    return tex;
}

} // namespace

struct World::Impl {
    bool geometryValid = false;
    bool gpuReady = false;
    GLuint skyShader = 0;
    GLuint groundShader = 0;
    GLuint ridgeShader = 0;
    GLuint shadowShader = 0;
    GLuint pointShadowShader = 0;
    GLuint whiteTex = 0;
    GLuint groundTex = 0;
    bool texturesAttempted = false;
    bool groundTexLoaded = false;
    int texturesLoaded = 0;

    GLuint shadowColor = 0;
    GLuint shadowDepth = 0;
    GLuint shadowRT = 0;
    int shadowSize = 0;
    bool shadowValid = false;
    Mat4 lastLightVP;
    float lastShadowParams[4] = {1.0f / 2048.0f, 0.003f, 0.0f, 1.0f};

    // Impact point-shadow atlas (3x2 faces, linear distance/range).
    GLuint pointColor = 0;
    GLuint pointDepth = 0;
    GLuint pointRT = 0;
    int pointFaceSize = 0;
    int pointAtlasW = 0;
    int pointAtlasH = 0;
    bool pointShadowValid = false;
    Vec3 pointLightPos{};
    float pointRange = 60.0f;
    float pointBias = 0.08f;
    Mat4 pointFaceVP[6];

    std::vector<Vec3> ridgeVerts;
    float ridgeMinH = 1.0e9f;
    float ridgeMaxH = -1.0e9f;
    float scorch = 0.0f;
    int drawCalls = 0;

    void buildRidge();
    bool ensureTextures(Assets& assets);
    void initUniforms();
    bool createShaders(std::string* error);
    void shutdownShadowTarget();
    bool ensureShadowTarget(int size, std::string* error);
    void shutdownPointShadowTarget();
    bool ensurePointShadowTarget(int faceSize, std::string* error);
    void shutdownGpu();
};

void World::Impl::buildRidge()
{
    ridgeVerts.clear();
    ridgeMinH = 1.0e9f;
    ridgeMaxH = -1.0e9f;
    Mulberry32 rng(77u);
    for (int ring = 0; ring < kRidgeRings; ++ring) {
        const float radius = kRidgeRingRadius[ring];
        const float hMin = kRidgeRingMinH[ring];
        const float hMax = kRidgeRingMaxH[ring];
        float h = hMin + (float)rng.next() * (hMax - hMin);
        std::vector<float> hs((size_t)kRidgeSegments + 1, 0.0f);
        for (int i = 0; i <= kRidgeSegments; ++i) {
            h += (float)(rng.next() - 0.5) * (hMax - hMin) * 0.32f;
            h = std::clamp(h, hMin, hMax);
            hs[(size_t)i] = h;
        }
        hs[(size_t)kRidgeSegments] = hs[0];
        for (float y : hs) {
            ridgeMinH = std::min(ridgeMinH, y);
            ridgeMaxH = std::max(ridgeMaxH, y);
        }
        for (int i = 0; i < kRidgeSegments; ++i) {
            const float a0 = (float)i / (float)kRidgeSegments * 2.0f * kPi;
            const float a1 = (float)(i + 1) / (float)kRidgeSegments * 2.0f * kPi;
            const Vec3 p0{std::cos(a0) * radius, -2.0f, std::sin(a0) * radius};
            const Vec3 p1{std::cos(a1) * radius, -2.0f, std::sin(a1) * radius};
            const Vec3 t0{p0.x, hs[(size_t)i], p0.z};
            const Vec3 t1{p1.x, hs[(size_t)i + 1], p1.z};
            ridgeVerts.push_back(p0);
            ridgeVerts.push_back(p1);
            ridgeVerts.push_back(t1);
            ridgeVerts.push_back(p0);
            ridgeVerts.push_back(t1);
            ridgeVerts.push_back(t0);
        }
    }
    bool finite = true;
    for (const Vec3& v : ridgeVerts)
        finite = finite && std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
    geometryValid = finite && (int)ridgeVerts.size() == kRidgeSegments * kRidgeRings * 6 &&
                    ridgeMinH >= 3.0f && ridgeMaxH <= 52.0f &&
                    ridgeMaxH > ridgeMinH;
}

bool World::Impl::ensureTextures(Assets& assets)
{
    if (texturesAttempted) return texturesLoaded > 0;
    texturesAttempted = true;
    const GLuint white = whiteTex ? whiteTex : 0;
    GLuint t = 0;
    std::string e;
    if (assets.loadTexture2D("world.ground", t, &e) && t) {
        groundTex = t;
        groundTexLoaded = true;
        texturesLoaded = 1;
    } else {
        groundTex = white;
        groundTexLoaded = false;
        texturesLoaded = 0;
    }
    return groundTexLoaded;
}

void World::Impl::initUniforms()
{
    const Mat4 ident = identity4();
    const GLuint white = whiteTex ? whiteTex : 0;

    // Sky: u_cameraRight, u_cameraUp, u_cameraForward, u_params, u_moonDir.
    setF4(skyShader, "u_cameraRight", 1, 0, 0, 0);
    setF4(skyShader, "u_cameraUp", 0, 1, 0, 0);
    setF4(skyShader, "u_cameraForward", 0, 0, -1, 0);
    setF4(skyShader, "u_params", 0.38f, 0.38f, 0.0f, 0.0f);
    setF4(skyShader, "u_moonDir", 0.0f, 1.0f, 0.0f, 0.0f);

    // Ground: u_cameraPos, u_params, u_flag, u_moonDir, u_moonColor,
    // u_lightVP, u_shadowParams; samplers ground/fire near/far/vis/shadow.
    setF4(groundShader, "u_cameraPos", 0, 2, 8, 1);
    setF4(groundShader, "u_params", 0, 0, 2.4f, 0.0f);
    setF4(groundShader, "u_flag", 2.2f, 0.0f, 0.0f, 0.0f);
    setF4(groundShader, "u_moonDir", 0, 1, 0, 0);
    setF4(groundShader, "u_moonColor", 0.4312f, 0.4944f, 0.7005f, 0.0f);
    setM4(groundShader, "u_lightVP", ident);
    setF4(groundShader, "u_shadowParams", 1.0f / 2048.0f, 0.003f, 0.0f, 1.0f);
    setF4(groundShader, "u_impactPosRange", 0.0f, 0.0f, 0.0f, 60.0f);
    setF4(groundShader, "u_impactColorEnergy", 1.0f, 0.5f, 0.16f, 0.0f);
    setF4(groundShader, "u_impactParams", 1.8f, 0.6f, 0.08f, 1.0f);
    setF4(groundShader, "u_jetPosRange", 0.0f, 0.0f, 0.0f, 40.0f);
    setF4(groundShader, "u_jetColorEnergy", 1.0f, 0.54f, 0.23f, 0.0f);
    setF4(groundShader, "u_jetParams", 1.8f, 0.6f, 0.0f, 0.0f);
    setF4(groundShader, "u_pointShadowMeta", 1.0f / 3.0f, 0.5f, 60.0f, 0.0f);
    setS(groundShader, "ground_tex", GL_SAMPLER_2D, white);
    setS(groundShader, "fire_light_near", GL_SAMPLER_3D, white);
    setS(groundShader, "fire_light_far", GL_SAMPLER_3D, white);
    setS(groundShader, "fire_light_vis", GL_SAMPLER_3D, white);
    setS(groundShader, "shadow_map", GL_SAMPLER_2D, white);
    setS(groundShader, "point_shadow_map", GL_SAMPLER_2D, white);

    // Shadow: u_lightVP, u_model.
    setM4(shadowShader, "u_lightVP", ident);
    setM4(shadowShader, "u_model", ident);
    // Point shadow: u_lightVP, u_model, u_lightPosFar.
    setM4(pointShadowShader, "u_lightVP", ident);
    setM4(pointShadowShader, "u_model", ident);
    setF4(pointShadowShader, "u_lightPosFar", 0.0f, 2.0f, 0.0f, 60.0f);
    // Ridge declares no user uniforms (builtins only).
}

bool World::Impl::createShaders(std::string* error)
{
#if !defined(LABGL_BACKEND_METAL)
    (void)error;
    gpuReady = false;
    return true;
#else
    auto makeShader = [&](const char* name, const char* msl, GLuint* out) -> bool {
        GLuint sh = lglDefineShader(name, nullptr, nullptr, msl, nullptr);
        if (!sh || !lglWaitShader(sh)) {
            if (error) *error = std::string(name) + " shader compile/link failed";
            if (sh) lglDeleteShader(sh);
            return false;
        }
        *out = sh;
        return true;
    };
    if (!makeShader("labfire_world_sky", sim_msl::kSkyMsl, &skyShader) ||
        !makeShader("labfire_world_ground", sim_msl::kGroundMsl, &groundShader) ||
        !makeShader("labfire_world_ridge", sim_msl::kRidgeMsl, &ridgeShader) ||
        !makeShader("labfire_world_shadow", sim_msl::kShadowMsl, &shadowShader) ||
        !makeShader("labfire_world_shadow_point", sim_msl::kShadowPointMsl,
                    &pointShadowShader)) {
        shutdownGpu();
        return false;
    }
    whiteTex = makeWhiteTexture();
    if (!whiteTex) {
        if (error) *error = "world white texture creation failed";
        shutdownGpu();
        return false;
    }
    initUniforms();
    gpuReady = true;
    if (error) error->clear();
    return true;
#endif
}

void World::Impl::shutdownShadowTarget()
{
    if (shadowRT) { glDeleteRenderTarget(shadowRT); shadowRT = 0; }
    if (shadowColor) { glDeleteTextures(1, &shadowColor); shadowColor = 0; }
    if (shadowDepth) { glDeleteTextures(1, &shadowDepth); shadowDepth = 0; }
    shadowSize = 0;
    shadowValid = false;
}

bool World::Impl::ensureShadowTarget(int size, std::string* error)
{
    if (size <= 0) return false;
    if (shadowRT && shadowSize == size) return true;
    shutdownShadowTarget();
    while (glGetError() != GL_NO_ERROR) {}

    glGenTextures(1, &shadowColor);
    if (!shadowColor) {
        if (error) *error = "world shadow color texture creation failed";
        return false;
    }
    glBindTexture(GL_TEXTURE_2D, shadowColor);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, size, size, 0, GL_RGBA, GL_FLOAT, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);

    glGenTextures(1, &shadowDepth);
    if (!shadowDepth) {
        if (error) *error = "world shadow depth texture creation failed";
        shutdownShadowTarget();
        return false;
    }
    glBindTexture(GL_TEXTURE_2D, shadowDepth);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, size, size, 0,
                 GL_DEPTH_COMPONENT, GL_FLOAT, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);

    glGenRenderTarget(GL_TRUE, &shadowRT);
    if (!shadowRT) {
        if (error) *error = "world shadow target creation failed";
        shutdownShadowTarget();
        return false;
    }
    glRenderTargetTexture(shadowRT, GL_COLOR_ATTACHMENT0, shadowColor);
    glRenderTargetTexture(shadowRT, GL_DEPTH_ATTACHMENT, shadowDepth);
    const GLenum err = glGetError();
    if (err != GL_NO_ERROR) {
        if (error) {
            char buf[96];
            std::snprintf(buf, sizeof buf, "world shadow target error 0x%x", (unsigned)err);
            *error = buf;
        }
        shutdownShadowTarget();
        return false;
    }
    shadowSize = size;
    if (error) error->clear();
    return true;
}

void World::Impl::shutdownGpu()
{
#if defined(LABGL_BACKEND_METAL)
    shutdownShadowTarget();
    shutdownPointShadowTarget();
    if (skyShader) { lglUseShader(0); lglDeleteShader(skyShader); skyShader = 0; }
    if (groundShader) { lglDeleteShader(groundShader); groundShader = 0; }
    if (ridgeShader) { lglDeleteShader(ridgeShader); ridgeShader = 0; }
    if (shadowShader) { lglDeleteShader(shadowShader); shadowShader = 0; }
    if (pointShadowShader) { lglDeleteShader(pointShadowShader); pointShadowShader = 0; }
    if (whiteTex) { glDeleteTextures(1, &whiteTex); whiteTex = 0; }
#endif
    groundTex = 0;
    groundTexLoaded = false;
    texturesAttempted = false;
    texturesLoaded = 0;
    gpuReady = false;
    shadowValid = false;
}

World::World() = default;
World::~World() = default;

bool World::init(std::string* error)
{
    shutdown();
    impl_ = std::make_unique<Impl>();
    impl_->buildRidge();
    if (!impl_->geometryValid) {
        if (error) *error = "world ridge geometry validation failed";
        return false;
    }
    if (!impl_->createShaders(error)) return false;
    if (error) error->clear();
    return true;
}

void World::shutdown()
{
    if (!impl_) return;
    impl_->shutdownGpu();
    impl_.reset();
}

bool World::renderEnabled() const
{
    return impl_ && impl_->gpuReady;
}

int World::shaderCount() const
{
    if (!impl_) return 0;
    return (impl_->skyShader ? 1 : 0) + (impl_->groundShader ? 1 : 0) +
           (impl_->ridgeShader ? 1 : 0) + (impl_->shadowShader ? 1 : 0) +
           (impl_->pointShadowShader ? 1 : 0);
}

void World::setScorch(float value)
{
    if (!impl_) return;
    if (std::isfinite(value) && value > impl_->scorch)
        impl_->scorch = std::clamp(value, 0.0f, 1.0f);
}

void World::resetScorch()
{
    if (impl_) impl_->scorch = 0.0f;
}

float World::scorch() const
{
    return impl_ ? impl_->scorch : 0.0f;
}

void World::drawSky(const Config& cfg, const SceneCameraFrame& frame, Assets& assets)
{
    if (!impl_ || !impl_->gpuReady) return;
    (void)cfg;
    (void)assets;
    const WorldConstants& wc = worldConstants();
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    lglUseShader(impl_->skyShader);
    setF4(impl_->skyShader, "u_cameraRight", frame.right[0], frame.right[1], frame.right[2], 0.0f);
    setF4(impl_->skyShader, "u_cameraUp", frame.up[0], frame.up[1], frame.up[2], 0.0f);
    setF4(impl_->skyShader, "u_cameraForward", frame.forward[0], frame.forward[1],
          frame.forward[2], 0.0f);
    setF4(impl_->skyShader, "u_params", frame.tanX, frame.tanY, 0.0f, 0.0f);
    setF4(impl_->skyShader, "u_moonDir", wc.moonDir.x, wc.moonDir.y, wc.moonDir.z, 0.0f);
    glBegin(GL_TRIANGLES);
    glVertex3f(-1.0f, -1.0f, 0.0f);
    glVertex3f(1.0f, -1.0f, 0.0f);
    glVertex3f(1.0f, 1.0f, 0.0f);
    glVertex3f(-1.0f, -1.0f, 0.0f);
    glVertex3f(1.0f, 1.0f, 0.0f);
    glVertex3f(-1.0f, 1.0f, 0.0f);
    glEnd();
    lglUseShader(0);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    ++impl_->drawCalls;
}

GLuint World::shadowShader() const
{
    return impl_ ? impl_->shadowShader : 0;
}

bool World::beginShadowPass(const Config& cfg, const SceneCameraFrame& frame,
                            ShadowBinding* out, std::string* error)
{
    (void)frame;
    if (!impl_ || !impl_->gpuReady || !out) return false;
    const int size = std::clamp(cfg.preset.shadow, 64, 4096);
    if (!impl_->ensureShadowTarget(size, error)) return false;
    const WorldConstants& wc = worldConstants();
    lc_camera lcam;
    lc_camera_set_defaults(&lcam);
    lcam.projection = lc_projection_orthographic;
    lcam.ortho_height.m = kShadowMaxDistance;
    lcam.optics.znear = 5.0f;
    lcam.optics.zfar = 115.0f;
    lc_mount_look_at(&lcam.mount,
                     lc_v3f{wc.moonDir.x * 60.0f, wc.moonDir.y * 60.0f, wc.moonDir.z * 60.0f},
                     lc_v3f{0.0f, 0.0f, 0.0f}, lc_v3f{0.0f, 1.0f, 0.0f});
    const Mat4 lightView = fromLc(lc_mount_gl_view_transform(&lcam.mount));
    const Mat4 lightProj = fromLc(lc_camera_orthographic(&lcam, 1.0f));
    impl_->lastLightVP = mul4(lightProj, lightView);
    impl_->lastShadowParams[0] = 1.0f / (float)size;
    impl_->lastShadowParams[1] = 0.0030f;
    impl_->lastShadowParams[2] = 1.0f;
    impl_->lastShadowParams[3] = 1.0f;

    glBindRenderTarget(impl_->shadowRT);
    glViewport(0, 0, size, size);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glDisable(GL_TEXTURE_2D);
    glDisable(GL_LIGHTING);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glDepthMask(GL_TRUE);
    glDepthRange(0.0, 1.0);
    glClearColor(1.0f, 1.0f, 1.0f, 1.0f);
    glClearDepth(1.0);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    lglUseShader(impl_->shadowShader);
    setM4(impl_->shadowShader, "u_lightVP", impl_->lastLightVP);
    setM4(impl_->shadowShader, "u_model", identity4());
    labgl_pushPassName("scene");

    out->texture = impl_->shadowColor;
    std::memcpy(out->lightVP, impl_->lastLightVP.m, sizeof(out->lightVP));
    std::memcpy(out->params, impl_->lastShadowParams, sizeof(out->params));
    if (error) error->clear();
    return true;
}

void World::endShadowPass()
{
    if (!impl_ || !impl_->gpuReady) return;
    labgl_popPassName();
    lglUseShader(0);
    glDepthMask(GL_TRUE);
    impl_->shadowValid = true;
    glBindRenderTarget(glGetRootRenderTarget());
}

void World::Impl::shutdownPointShadowTarget()
{
    if (pointRT) { glDeleteRenderTarget(pointRT); pointRT = 0; }
    if (pointColor) { glDeleteTextures(1, &pointColor); pointColor = 0; }
    if (pointDepth) { glDeleteTextures(1, &pointDepth); pointDepth = 0; }
    pointFaceSize = pointAtlasW = pointAtlasH = 0;
    pointShadowValid = false;
}

bool World::Impl::ensurePointShadowTarget(int faceSize, std::string* error)
{
    if (faceSize <= 0) return false;
    if (pointRT && pointFaceSize == faceSize) return true;
    shutdownPointShadowTarget();
    while (glGetError() != GL_NO_ERROR) {}
    pointAtlasW = faceSize * 3;
    pointAtlasH = faceSize * 2;
    glGenTextures(1, &pointColor);
    if (!pointColor) {
        if (error) *error = "world point shadow color texture creation failed";
        return false;
    }
    glBindTexture(GL_TEXTURE_2D, pointColor);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, pointAtlasW, pointAtlasH, 0,
                 GL_RGBA, GL_FLOAT, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);
    glGenTextures(1, &pointDepth);
    if (!pointDepth) {
        if (error) *error = "world point shadow depth texture creation failed";
        shutdownPointShadowTarget();
        return false;
    }
    glBindTexture(GL_TEXTURE_2D, pointDepth);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, pointAtlasW, pointAtlasH,
                 0, GL_DEPTH_COMPONENT, GL_FLOAT, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);
    glGenRenderTarget(GL_TRUE, &pointRT);
    if (!pointRT) {
        if (error) *error = "world point shadow target creation failed";
        shutdownPointShadowTarget();
        return false;
    }
    glRenderTargetTexture(pointRT, GL_COLOR_ATTACHMENT0, pointColor);
    glRenderTargetTexture(pointRT, GL_DEPTH_ATTACHMENT, pointDepth);
    const GLenum err = glGetError();
    if (err != GL_NO_ERROR) {
        if (error) {
            char buf[96];
            std::snprintf(buf, sizeof buf, "world point shadow target error 0x%x",
                          (unsigned)err);
            *error = buf;
        }
        shutdownPointShadowTarget();
        return false;
    }
    pointFaceSize = faceSize;
    pointShadowValid = false;
    if (error) error->clear();
    return true;
}

bool World::beginPointShadowPass(const Config& cfg, const Vec3& lightPos,
                                 float range, std::string* error)
{
    if (!impl_ || !impl_->gpuReady) return false;
    const int faceSize = std::clamp(cfg.preset.shadow / 4, 256, 1024);
    if (!impl_->ensurePointShadowTarget(faceSize, error)) return false;
    const float r = std::max(range, 0.1f);
    impl_->pointLightPos = lightPos;
    impl_->pointRange = r;
    impl_->pointBias = 0.08f;

    // Six 90-degree perspective faces. The face basis matches the receiver
    // mapping in dPointShadow/bPointShadow/gPointShadow:
    //   +X: right=+Z up=+Y, -X: right=-Z up=+Y,
    //   +Y: right=-X up=-Z, -Y: right=-X up=+Z,
    //   +Z: right=-X up=+Y, -Z: right=+X up=+Y.
    static const float kAxes[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0},
                                      {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    static const float kUps[6][3] = {{0, 1, 0}, {0, 1, 0}, {0, 0, -1},
                                     {0, 0, 1}, {0, 1, 0}, {0, 1, 0}};
    lc_camera cam;
    lc_camera_set_defaults(&cam);
    cam.projection = lc_projection_perspective;
    const lc_radians fov{3.14159265358979323846f * 0.5f};
    cam.optics.focal_length = lc_sensor_focal_length_from_vertical_FOV(&cam.sensor, fov);
    cam.optics.znear = 0.1f;
    cam.optics.zfar = r;
    for (int face = 0; face < 6; ++face) {
        const lc_v3f eye{lightPos.x, lightPos.y, lightPos.z};
        const lc_v3f target{lightPos.x + kAxes[face][0],
                            lightPos.y + kAxes[face][1],
                            lightPos.z + kAxes[face][2]};
        const lc_v3f up{kUps[face][0], kUps[face][1], kUps[face][2]};
        lc_mount_look_at(&cam.mount, eye, target, up);
        const Mat4 view = fromLc(lc_mount_gl_view_transform(&cam.mount));
        const Mat4 proj = fromLc(lc_camera_perspective(&cam, 1.0f));
        impl_->pointFaceVP[face] = mul4(proj, view);
    }

    glBindRenderTarget(impl_->pointRT);
    glViewport(0, 0, impl_->pointAtlasW, impl_->pointAtlasH);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glDisable(GL_TEXTURE_2D);
    glDisable(GL_LIGHTING);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glDepthMask(GL_TRUE);
    glDepthRange(0.0, 1.0);
    glClearColor(1.0f, 1.0f, 1.0f, 1.0f);
    glClearDepth(1.0);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    lglUseShader(impl_->pointShadowShader);
    setF4(impl_->pointShadowShader, "u_lightPosFar", lightPos.x, lightPos.y,
          lightPos.z, r);
    setM4(impl_->pointShadowShader, "u_model", identity4());
    labgl_pushPassName("scene");
    if (error) error->clear();
    return true;
}

void World::setPointShadowFace(int face)
{
    if (!impl_ || !impl_->pointRT || face < 0 || face >= 6) return;
    const int col = face % 3;
    const int row = face / 3; // GL bottom-up cell rows: faces 0..2 bottom, 3..5 top
    glViewport(col * impl_->pointFaceSize, row * impl_->pointFaceSize,
               impl_->pointFaceSize, impl_->pointFaceSize);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glDepthMask(GL_TRUE);
    lglUseShader(impl_->pointShadowShader);
    setM4(impl_->pointShadowShader, "u_lightVP", impl_->pointFaceVP[face]);
    setM4(impl_->pointShadowShader, "u_model", identity4());
}

void World::endPointShadowPass()
{
    if (!impl_ || !impl_->gpuReady) return;
    labgl_popPassName();
    lglUseShader(0);
    glDepthMask(GL_TRUE);
    impl_->pointShadowValid = true;
    glBindRenderTarget(glGetRootRenderTarget());
}

GLuint World::pointShadowShader() const
{
    return impl_ ? impl_->pointShadowShader : 0;
}

PointShadowBinding World::pointShadowBinding() const
{
    PointShadowBinding b;
    if (!impl_ || !impl_->pointShadowValid || !impl_->pointColor) return b;
    b.texture = impl_->pointColor;
    b.lightPos[0] = impl_->pointLightPos.x;
    b.lightPos[1] = impl_->pointLightPos.y;
    b.lightPos[2] = impl_->pointLightPos.z;
    b.range = impl_->pointRange;
    b.bias = impl_->pointBias;
    b.meta[0] = 1.0f / 3.0f;
    b.meta[1] = 0.5f;
    b.meta[2] = impl_->pointRange;
    b.meta[3] = 1.0f;
    b.faceSize = impl_->pointFaceSize;
    b.atlasW = impl_->pointAtlasW;
    b.atlasH = impl_->pointAtlasH;
    return b;
}

bool World::probePointShadow(WorldPointShadowProbe* out, std::string* error)
{
    if (!out) return false;
    *out = WorldPointShadowProbe{};
    if (!impl_ || !impl_->gpuReady || !impl_->pointShadowValid ||
        !impl_->pointRT || impl_->pointFaceSize <= 0) {
        if (error) *error = "point shadow not rendered";
        return false;
    }
    WorldPointShadowProbe p;
    p.faceSize = impl_->pointFaceSize;
    p.atlasW = impl_->pointAtlasW;
    p.atlasH = impl_->pointAtlasH;
    p.faces = 6;
    p.lightPos[0] = impl_->pointLightPos.x;
    p.lightPos[1] = impl_->pointLightPos.y;
    p.lightPos[2] = impl_->pointLightPos.z;
    p.range = impl_->pointRange;
    p.bias = impl_->pointBias;
    bool finite = true;
#if defined(LABGL_BACKEND_METAL)
    while (glGetError() != GL_NO_ERROR) {}
    const size_t n = (size_t)p.atlasW * (size_t)p.atlasH;
    std::vector<float> buf(n * 4u, 1.0f);
    lglReadTarget(impl_->pointRT, 0, 0, p.atlasW, p.atlasH, GL_RGBA, GL_FLOAT,
                  buf.data());
    if (glGetError() != GL_NO_ERROR) {
        if (error) *error = "point shadow readback failed";
        return false;
    }
    size_t covered = 0;
    for (size_t i = 0; i < n; ++i) {
        const float d = buf[i * 4u];
        if (!std::isfinite(d)) finite = false;
        if (d < 0.999f) ++covered;
    }
    p.coverage = (float)((double)covered / (double)n);

    // Project the rock centre into the same face/UV mapping used by shaders.
    const WorldConstants& wc = worldConstants();
    const float rx = wc.rockCenter.x - p.lightPos[0];
    const float ry = wc.rockCenter.y - p.lightPos[1];
    const float rz = wc.rockCenter.z - p.lightPos[2];
    const float dist = std::sqrt(rx * rx + ry * ry + rz * rz);
    p.rockDist = dist / std::max(p.range, 0.1f);
    const float ax = std::fabs(rx), ay = std::fabs(ry), az = std::fabs(rz);
    int face = 0;
    float u = 0.5f, v = 0.5f;
    if (ax >= ay && ax >= az) {
        if (rx > 0) {
            face = 0;
            u = 0.5f * (1.0f + rz / ax);
            v = 0.5f * (1.0f + ry / ax);
        } else {
            face = 1;
            u = 0.5f * (1.0f - rz / ax);
            v = 0.5f * (1.0f + ry / ax);
        }
    } else if (ay >= ax && ay >= az) {
        if (ry > 0) {
            face = 2;
            u = 0.5f * (1.0f - rx / ay);
            v = 0.5f * (1.0f - rz / ay);
        } else {
            face = 3;
            u = 0.5f * (1.0f - rx / ay);
            v = 0.5f * (1.0f + rz / ay);
        }
    } else {
        if (rz > 0) {
            face = 4;
            u = 0.5f * (1.0f - rx / az);
            v = 0.5f * (1.0f + ry / az);
        } else {
            face = 5;
            u = 0.5f * (1.0f + rx / az);
            v = 0.5f * (1.0f + ry / az);
        }
    }
    const int col = face % 3, row = face / 3;
    const int rpx = std::clamp(col * p.faceSize + (int)(u * p.faceSize), 4,
                               p.atlasW - 5);
    const int rpy = std::clamp(row * p.faceSize + (int)(v * p.faceSize), 4,
                               p.atlasH - 5);
    float rb[8 * 8 * 4] = {};
    lglReadTarget(impl_->pointRT, rpx - 4, rpy - 4, 8, 8, GL_RGBA, GL_FLOAT, rb);
    if (glGetError() == GL_NO_ERROR) {
        float s = 1.0f;
        for (int i = 0; i < 64; ++i) s = std::min(s, rb[i * 4]);
        p.rockSample = s;
        // The rock centre itself is inside the caster; nearest surface depth
        // should sit at or in front of it (not a 1.0 background value).
        p.rockSampleOk = std::isfinite(s) && s <= p.rockDist + 0.02f &&
                         s >= p.rockDist - 0.35f;
    }
#else
    finite = false;
#endif
    p.finite = finite;
    p.ready = finite;
    *out = p;
    if (error) error->clear();
    return p.ready;
}

void World::drawGroundAndRidge(const Config& cfg, const SceneCameraFrame& frame,
                               FireSim& sim, const NoiseLut& noise, Assets& assets,
                               const ShadowBinding& shadow,
                               const ScenePointLights& lights,
                               const PointShadowBinding& pointShadow)
{
    if (!impl_ || !impl_->gpuReady) return;
    (void)noise;
    impl_->ensureTextures(assets);
    const WorldConstants& wc = worldConstants();
    const GLuint white = impl_->whiteTex;
    const GLuint groundTex = impl_->groundTexLoaded ? impl_->groundTex : white;
    const GLuint nearLight = sim.light(0).valid() ? sim.light(0).texture : white;
    const GLuint farLight = sim.lightFar(0).valid() ? sim.lightFar(0).texture : white;
    const GLuint visTex = sim.vis(0).valid() ? sim.vis(0).texture : white;
    const GLuint shadowTex = (shadow.texture && shadow.params[2] > 0.5f) ? shadow.texture : white;
    const GLuint pointShadowTex = (pointShadow.texture && pointShadow.meta[3] > 0.5f)
                                      ? pointShadow.texture : white;
    const float pointShadowMeta[4] = {
        pointShadow.meta[0], pointShadow.meta[1], pointShadow.meta[2],
        pointShadowTex == white ? 0.0f : 1.0f};
    const float moonColor[3] = {0.6157f * (2.2f / kPi),
                                0.7059f * (2.2f / kPi),
                                1.0f * (2.2f / kPi)};
    float shadowParams[4] = {shadow.params[0], shadow.params[1], shadow.params[2],
                             shadow.params[3]};
    if (shadowTex == white) shadowParams[2] = 0.0f;
    Mat4 lightVP;
    std::memcpy(lightVP.m, shadow.lightVP, sizeof(lightVP.m));

    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glDepthMask(GL_TRUE);
    glDisable(GL_TEXTURE_2D);

    lglUseShader(impl_->groundShader);
    setF4(impl_->groundShader, "u_cameraPos", frame.eye[0], frame.eye[1], frame.eye[2], 1.0f);
    setF4(impl_->groundShader, "u_params", cfg.opts.studio ? 1.0f : 0.0f, impl_->scorch,
          wc.rockCenter.x, wc.rockCenter.z);
    setF4(impl_->groundShader, "u_flag", cfg.env.giGain, cfg.env.rtStrength, 0.0f, 0.0f);
    setF4(impl_->groundShader, "u_moonDir", wc.moonDir.x, wc.moonDir.y, wc.moonDir.z, 0.0f);
    setF4(impl_->groundShader, "u_moonColor", moonColor[0], moonColor[1], moonColor[2], 0.0f);
    setM4(impl_->groundShader, "u_lightVP", lightVP);
    setF4(impl_->groundShader, "u_shadowParams", shadowParams[0], shadowParams[1],
          shadowParams[2], shadowParams[3]);
    {
        const ScenePointLight& il = lights.impact;
        const ScenePointLight& jl = lights.jet;
        setF4(impl_->groundShader, "u_impactPosRange", il.position.x, il.position.y,
              il.position.z, il.range);
        setF4(impl_->groundShader, "u_impactColorEnergy", il.color.x * il.energy,
              il.color.y * il.energy, il.color.z * il.energy, 0.0f);
        setF4(impl_->groundShader, "u_impactParams", il.attenuation, il.specular,
              il.shadowBias, il.shadow ? 1.0f : 0.0f);
        setF4(impl_->groundShader, "u_jetPosRange", jl.position.x, jl.position.y,
              jl.position.z, jl.range);
        setF4(impl_->groundShader, "u_jetColorEnergy", jl.color.x * jl.energy,
              jl.color.y * jl.energy, jl.color.z * jl.energy, 0.0f);
        setF4(impl_->groundShader, "u_jetParams", jl.attenuation, jl.specular, 0.0f, 0.0f);
        setF4(impl_->groundShader, "u_pointShadowMeta", pointShadowMeta[0],
              pointShadowMeta[1], pointShadowMeta[2], pointShadowMeta[3]);
    }
    setS(impl_->groundShader, "ground_tex", GL_SAMPLER_2D, groundTex);
    setS(impl_->groundShader, "fire_light_near", GL_SAMPLER_3D, nearLight);
    setS(impl_->groundShader, "fire_light_far", GL_SAMPLER_3D, farLight);
    setS(impl_->groundShader, "fire_light_vis", GL_SAMPLER_3D, visTex);
    setS(impl_->groundShader, "shadow_map", GL_SAMPLER_2D, shadowTex);
    setS(impl_->groundShader, "point_shadow_map", GL_SAMPLER_2D, pointShadowTex);

    const float e = kGroundExtent * 0.5f;
    glBegin(GL_TRIANGLES);
    glNormal3f(0.0f, 1.0f, 0.0f);
    glVertex3f(-e, 0.0f, -e);
    glVertex3f(-e, 0.0f, e);
    glVertex3f(e, 0.0f, e);
    glVertex3f(-e, 0.0f, -e);
    glVertex3f(e, 0.0f, e);
    glVertex3f(e, 0.0f, -e);
    glEnd();
    lglUseShader(0);
    ++impl_->drawCalls;

    lglUseShader(impl_->ridgeShader);
    glBegin(GL_TRIANGLES);
    for (const Vec3& v : impl_->ridgeVerts) glVertex3f(v.x, v.y, v.z);
    glEnd();
    lglUseShader(0);
    ++impl_->drawCalls;
}

bool World::probeGeometry(WorldGeometryStats* out, std::string* error) const
{
    if (!out) return false;
    *out = WorldGeometryStats{};
    if (!impl_) {
        if (error) *error = "world not initialized";
        return false;
    }
    WorldGeometryStats g;
    g.valid = impl_->geometryValid;
    g.renderEnabled = impl_->gpuReady;
    g.shaders = shaderCount();
    g.texturesLoaded = impl_->texturesLoaded;
    g.drawCalls = impl_->drawCalls;
    g.groundExtent = kGroundExtent;
    g.groundTexture = impl_->groundTexLoaded;
    g.ridgeTriangles = (int)(impl_->ridgeVerts.size() / 3);
    g.ridgeVertices = (int)impl_->ridgeVerts.size();
    g.ridgeMinHeight = impl_->ridgeMinH;
    g.ridgeMaxHeight = impl_->ridgeMaxH;
    g.shadowSize = impl_->shadowSize;
    g.finite = impl_->geometryValid;
    g.scorch = impl_->scorch;
    g.valid = g.finite && g.ridgeTriangles == 880 && g.ridgeVertices == 2640 &&
              g.groundExtent > 0.0f && g.ridgeMinHeight >= 3.0f &&
              g.ridgeMaxHeight <= 52.0f;
    *out = g;
    if (error) error->clear();
    return out->valid;
}

bool World::probeShadow(WorldShadowProbe* out, std::string* error)
{
    if (!out) return false;
    *out = WorldShadowProbe{};
    if (!impl_ || !impl_->gpuReady || !impl_->shadowValid || !impl_->shadowRT ||
        impl_->shadowSize <= 0) {
        if (error) *error = "shadow map not rendered";
        return false;
    }
    WorldShadowProbe p;
    p.size = impl_->shadowSize;
    p.texel = 1.0f / (float)p.size;
    std::memcpy(p.lightVP, impl_->lastLightVP.m, sizeof(p.lightVP));
    bool finite = true;
    for (int i = 0; i < 16; ++i) finite = finite && std::isfinite(p.lightVP[i]);
#if defined(LABGL_BACKEND_METAL)
    while (glGetError() != GL_NO_ERROR) {}
    const int readSize = std::min(p.size, 1024);
    const int readOff = (p.size - readSize) / 2;
    std::vector<float> buf((size_t)readSize * (size_t)readSize * 4u, 1.0f);
    lglReadTarget(impl_->shadowRT, readOff, readOff, readSize, readSize,
                  GL_RGBA, GL_FLOAT, buf.data());
    if (glGetError() != GL_NO_ERROR) {
        if (error) *error = "shadow map readback failed";
        return false;
    }
    int covered = 0;
    float dmin = 1.0f;
    float dmax = 0.0f;
    const size_t n = (size_t)readSize * (size_t)readSize;
    for (size_t i = 0; i < n; ++i) {
        const float d = buf[i * 4u];
        if (!std::isfinite(d)) { finite = false; continue; }
        if (d < 0.999f) ++covered;
        dmin = std::min(dmin, d);
        dmax = std::max(dmax, d);
    }
    p.coverage = (float)covered / (float)n;
    p.depthMin = dmin;
    p.depthMax = dmax;
    // Project the rock centre into the shadow map for direction/orientation
    // evidence (readback row matches clip-space uv; sample near its pixel).
    {
        const WorldConstants& wc = worldConstants();
        const float* m = impl_->lastLightVP.m;
        const float rx = wc.rockCenter.x, ry = wc.rockCenter.y, rz = wc.rockCenter.z;
        const float cx = m[0] * rx + m[4] * ry + m[8] * rz + m[12];
        const float cy = m[1] * rx + m[5] * ry + m[9] * rz + m[13];
        const float cz = m[2] * rx + m[6] * ry + m[10] * rz + m[14];
        const float cw = m[3] * rx + m[7] * ry + m[11] * rz + m[15];
        if (std::fabs(cw) > 1.0e-6f) {
            const float nx = cx / cw, ny = cy / cw, nz = cz / cw;
            const float u = nx * 0.5f + 0.5f, v = ny * 0.5f + 0.5f;
            p.rockUv[0] = u;
            p.rockUv[1] = v;
            p.rockDepth = nz * 0.5f + 0.5f;
            const int rpx = std::clamp((int)(u * (float)p.size), 4, p.size - 5);
            const int rpy = std::clamp((int)(v * (float)p.size), 4, p.size - 5);
            float rb[8 * 8 * 4] = {};
            lglReadTarget(impl_->shadowRT, rpx - 4, rpy - 4, 8, 8,
                          GL_RGBA, GL_FLOAT, rb);
            if (glGetError() == GL_NO_ERROR) {
                float s = 1.0f;
                for (int i = 0; i < 64; ++i) s = std::min(s, rb[i * 4]);
                p.rockSample = s;
                p.rockSampleOk = std::isfinite(s) && s <= p.rockDepth + 0.02f &&
                                 s >= p.rockDepth - 0.35f;
            }
        }
    }
#else
    finite = false;
#endif
    p.finite = finite;
    p.ready = finite;
    *out = p;
    if (error) error->clear();
    return p.ready;
}

} // namespace labfire

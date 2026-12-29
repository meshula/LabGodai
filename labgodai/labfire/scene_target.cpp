#include "scene_target.h"

#include "burnable.h"
#include "embers.h"
#include "scenes/dragon.h"
#include "labfire_sim_msl_embedded.h"

#include <labgl/labgl_dispatch.h>
#include <labgl/labgl_redefine.h>
#include <labgl/labgl_pipeline.h>
#include <labgl/labgl_rendertarget.h>
#include <labgl/labgl_window.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

namespace labfire {

namespace {

constexpr float kPi = 3.14159265358979323846f;

inline float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
inline float lerpf(float a, float b, float t) { return a + (b - a) * t; }

Vec3 add3(const Vec3& a, const Vec3& b) { return Vec3{a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec3 sub3(const Vec3& a, const Vec3& b) { return Vec3{a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec3 scale3(const Vec3& a, float s) { return Vec3{a.x * s, a.y * s, a.z * s}; }
float dot3(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec3 cross3(const Vec3& a, const Vec3& b)
{
    return Vec3{a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
Vec3 normalize3(const Vec3& v)
{
    const float l = std::sqrt(dot3(v, v));
    if (l < 1e-8f) return Vec3{0, 0, 1};
    return scale3(v, 1.0f / l);
}
float length3(const Vec3& v) { return std::sqrt(dot3(v, v)); }

// GL face winding / LabGL Metal offscreen winding is converted by the backend.
// Debug geometry uses explicit normals and disables culling, so winding only
// matters for triangle coverage.

Mat4f mat4FromLc(const lc_m44f& m)
{
    Mat4f out;
    const float* src = reinterpret_cast<const float*>(&m);
    // lc_m44f is four column vectors {x,y,z,w}; its memory layout is already
    // column-major 16 floats.
    std::memcpy(out.m, src, sizeof(out.m));
    return out;
}

void projectPoint(const SceneCameraFrame& frame, const Vec3& p,
                  float& ndcX, float& ndcY, float& ndcZ, float& wOut)
{
    const Mat4f& M = frame.viewProjection;
    const float x = M.m[0] * p.x + M.m[4] * p.y + M.m[8] * p.z + M.m[12];
    const float y = M.m[1] * p.x + M.m[5] * p.y + M.m[9] * p.z + M.m[13];
    const float z = M.m[2] * p.x + M.m[6] * p.y + M.m[10] * p.z + M.m[14];
    const float w = M.m[3] * p.x + M.m[7] * p.y + M.m[11] * p.z + M.m[15];
    wOut = w;
    const float iw = std::fabs(w) > 1e-8f ? 1.0f / w : 0.0f;
    ndcX = x * iw;
    ndcY = y * iw;
    ndcZ = z * iw;
}

inline float acesTone(float x)
{
    x = std::max(x, 0.0f);
    const float t = x * (2.51f * x + 0.03f);
    const float u = x * (2.43f * x + 0.59f) + 0.14f;
    return clampf(t / std::max(u, 1e-6f), 0.0f, 1.0f);
}

const char* kSceneForwardVertGlsl = R"GLSL(#version 410
in vec4 a_position;
in vec4 a_color;
in vec3 a_normal;
out vec3 vNormal;
out vec3 vViewPos;
out vec3 vColor;
uniform mat4 u_modelview;
uniform mat4 u_modelviewProjection;
uniform mat3 u_normalMatrix;
void main()
{
    vec4 pView = u_modelview * vec4(a_position.xyz, 1.0);
    vViewPos = pView.xyz;
    vNormal = normalize(u_normalMatrix * a_normal);
    vColor = a_color.rgb;
    gl_Position = u_modelviewProjection * vec4(a_position.xyz, 1.0);
}
)GLSL";

const char* kSceneForwardFragGlsl = R"GLSL(#version 410
in vec3 vNormal;
in vec3 vViewPos;
in vec3 vColor;
out vec4 fragColor;
uniform vec4 u_baseColor;
uniform vec4 u_emissive;
uniform vec4 u_material;     // x metallic, y roughness
uniform vec4 u_lightDir0;    // xyz view-space direction toward light 0
uniform vec4 u_lightColor0;
uniform vec4 u_lightDir1;
uniform vec4 u_lightColor1;
uniform vec4 u_ambientSky;
uniform vec4 u_ambientGround;

float dGGX(float NdotH, float roughness)
{
    float a = roughness * roughness;
    float a2 = a * a;
    float d = NdotH * NdotH * (a2 - 1.0) + 1.0;
    return a2 / max(3.14159265359 * d * d, 1.0e-6);
}
float g1(float NdotX, float roughness)
{
    float r = roughness + 1.0;
    float k = (r * r) / 8.0;
    return NdotX / max(NdotX * (1.0 - k) + k, 1.0e-5);
}
vec3 lightOne(vec3 N, vec3 V, vec3 L, vec3 radiance, vec3 base, vec3 F0,
              float metallic, float roughness)
{
    float NdotL = max(dot(N, L), 0.0);
    if (NdotL <= 0.0) return vec3(0.0);
    vec3 H = normalize(V + L);
    float NdotV = max(dot(N, V), 1.0e-4);
    float NdotH = max(dot(N, H), 0.0);
    float VdotH = max(dot(V, H), 0.0);
    float D = dGGX(NdotH, roughness);
    float G = g1(NdotV, roughness) * g1(NdotL, roughness);
    vec3 F = F0 + (vec3(1.0) - F0) * pow(1.0 - VdotH, 5.0);
    vec3 spec = (D * G * F) / max(4.0 * NdotV * NdotL, 1.0e-4);
    vec3 diffuse = base * (1.0 - metallic) / 3.14159265359;
    return (diffuse + spec) * radiance * NdotL;
}
void main()
{
    vec3 N = normalize(vNormal);
    if (!(dot(N, N) > 0.0)) N = vec3(0.0, 0.0, 1.0);
    vec3 V = normalize(-vViewPos);
    vec3 base = u_baseColor.rgb * vColor;
    float metallic = clamp(u_material.x, 0.0, 1.0);
    float roughness = clamp(u_material.y, 0.04, 1.0);
    vec3 F0 = mix(vec3(0.04), base, metallic);
    vec3 lo = lightOne(N, V, normalize(u_lightDir0.xyz), u_lightColor0.rgb,
                       base, F0, metallic, roughness);
    lo += lightOne(N, V, normalize(u_lightDir1.xyz), u_lightColor1.rgb,
                   base, F0, metallic, roughness);
    vec3 ambient = mix(u_ambientGround.rgb, u_ambientSky.rgb,
                       clamp(N.y * 0.5 + 0.5, 0.0, 1.0));
    vec3 color = lo + ambient * base * (1.0 - metallic) + u_emissive.rgb;
    fragColor = vec4(max(color, vec3(0.0)), 1.0);
}
)GLSL";

const char* kScenePresentVertGlsl = R"GLSL(#version 410
in vec4 a_position;
in vec2 a_texcoord;
out vec2 vUV;
void main()
{
    vUV = a_texcoord;
    gl_Position = vec4(a_position.xy, 0.0, 1.0);
}
)GLSL";

const char* kScenePresentFragGlsl = R"GLSL(#version 410
in vec2 vUV;
out vec4 fragColor;
uniform vec4 u_presentParams;
uniform vec4 u_resolution;
uniform sampler2D u_sceneColor;
uniform sampler2D u_sceneDepth;
void main()
{
    int mode = int(u_presentParams.y + 0.5);
    if (mode == 1) {
        float d = texture(u_sceneDepth, vUV).r;
        fragColor = vec4(d, d, d, 1.0);
        return;
    }
    if (mode == 2) {
        vec3 s = clamp(texture(u_sceneColor, vUV).rgb, 0.0, 1.0);
        vec3 lin = mix(s / 12.92, pow((s + 0.055) / 1.055, vec3(2.4)),
                       step(vec3(0.04045), s));
        fragColor = vec4(lin, 1.0);
        return;
    }
    vec3 hdr = max(texture(u_sceneColor, vUV).rgb, vec3(0.0));
    hdr *= max(u_presentParams.x, 0.0);
    vec3 mapped = (hdr * (2.51 * hdr + 0.03)) /
                  max(hdr * (2.43 * hdr + 0.59) + 0.14, vec3(1.0e-6));
    mapped = clamp(mapped, vec3(0.0), vec3(1.0));
    fragColor = vec4(mapped, 1.0);
}
)GLSL";

void pushVertex(std::vector<float>& v, const Vec3& p, const Vec3& n, const float c[3])
{
    v.push_back(p.x); v.push_back(p.y); v.push_back(p.z);
    v.push_back(n.x); v.push_back(n.y); v.push_back(n.z);
    v.push_back(c[0]); v.push_back(c[1]); v.push_back(c[2]);
}

void pushTri(std::vector<float>& v, const Vec3& a, const Vec3& b, const Vec3& c,
             const Vec3& n, const float col[3])
{
    pushVertex(v, a, n, col);
    pushVertex(v, b, n, col);
    pushVertex(v, c, n, col);
}

void pushQuad(std::vector<float>& v, const Vec3& a, const Vec3& b, const Vec3& c,
              const Vec3& d, const Vec3& n, const float col[3])
{
    pushTri(v, a, b, c, n, col);
    pushTri(v, a, c, d, n, col);
}

void pushBox(std::vector<float>& v, const Vec3& center, float half, const float col[3])
{
    const float x0 = center.x - half, x1 = center.x + half;
    const float y0 = center.y - half, y1 = center.y + half;
    const float z0 = center.z - half, z1 = center.z + half;
    pushQuad(v, {x0, y0, z1}, {x1, y0, z1}, {x1, y1, z1}, {x0, y1, z1}, {0, 0, 1}, col);
    pushQuad(v, {x1, y0, z0}, {x0, y0, z0}, {x0, y1, z0}, {x1, y1, z0}, {0, 0, -1}, col);
    pushQuad(v, {x1, y0, z1}, {x1, y0, z0}, {x1, y1, z0}, {x1, y1, z1}, {1, 0, 0}, col);
    pushQuad(v, {x0, y0, z0}, {x0, y0, z1}, {x0, y1, z1}, {x0, y1, z0}, {-1, 0, 0}, col);
    pushQuad(v, {x0, y1, z1}, {x1, y1, z1}, {x1, y1, z0}, {x0, y1, z0}, {0, 1, 0}, col);
    pushQuad(v, {x0, y0, z0}, {x1, y0, z0}, {x1, y0, z1}, {x0, y0, z1}, {0, -1, 0}, col);
}

void pushSphere(std::vector<float>& v, const Vec3& center, float radius,
                int slices, int stacks, const float col[3])
{
    for (int iy = 0; iy < stacks; ++iy) {
        const float t0 = kPi * (float)iy / (float)stacks;
        const float t1 = kPi * (float)(iy + 1) / (float)stacks;
        for (int ix = 0; ix < slices; ++ix) {
            const float p0 = 2.0f * kPi * (float)ix / (float)slices;
            const float p1 = 2.0f * kPi * (float)(ix + 1) / (float)slices;
            auto point = [&](float theta, float phi) {
                const float st = std::sin(theta), ct = std::cos(theta);
                return Vec3{center.x + radius * st * std::cos(phi),
                            center.y + radius * ct,
                            center.z + radius * st * std::sin(phi)};
            };
            const Vec3 a = point(t0, p0), b = point(t1, p0);
            const Vec3 c = point(t1, p1), d = point(t0, p1);
            const Vec3 na = normalize3(sub3(a, center));
            const Vec3 nb = normalize3(sub3(b, center));
            const Vec3 nc = normalize3(sub3(c, center));
            const Vec3 nd = normalize3(sub3(d, center));
            // Both triangles per quad; the pole bands emit one degenerate
            // triangle each (poles collapse to a single point).
            pushVertex(v, a, na, col);
            pushVertex(v, b, nb, col);
            pushVertex(v, c, nc, col);
            pushVertex(v, a, na, col);
            pushVertex(v, c, nc, col);
            pushVertex(v, d, nd, col);
        }
    }
}

} // namespace

// ---------------------------------------------------------------------------
// Mat4
// ---------------------------------------------------------------------------

Mat4f mat4Mul(const Mat4f& a, const Mat4f& b)
{
    Mat4f o;
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            float s = 0.0f;
            for (int k = 0; k < 4; ++k) s += a.m[k * 4 + r] * b.m[c * 4 + k];
            o.m[c * 4 + r] = s;
        }
    }
    return o;
}

// ---------------------------------------------------------------------------
// OrbitCamera (port of reference scripts/scene/orbit_camera.gd)
// ---------------------------------------------------------------------------

OrbitCamera::OrbitCamera()
{
    setupLens();
    reset();
}

void OrbitCamera::setupLens()
{
    lc_camera_set_defaults(&cam_);
    lc_radians fov{42.0f * kPi / 180.0f};
    cam_.optics.focal_length = lc_sensor_focal_length_from_vertical_FOV(&cam_.sensor, fov);
    cam_.optics.znear = 0.1f;
    cam_.optics.zfar = 900.0f;
    cam_.optics.focus_distance.m = 16.0f;
    cam_.sensor.handedness = -1.0f; // right-handed GL view (looks down -Z)
}

void OrbitCamera::reset()
{
    // Reference OrbitCamera._ready(): target/exported defaults, then
    // _from_position(global_position) using the main.tscn camera spawn
    // Transform3D(1,0,0, 0,1,0, 0,0,1, 1.2,3.6,15.5) and _apply().
    // That yields distance 15.9903, polar 1.508218, yaw 0.240419 instead of
    // the pre-ready exported 16 / 1.2 / 0 state.
    target_ = Vec3{-2.6f, 2.6f, 0.0f};
    goalTarget_ = target_;
    yaw_ = 0.0f;
    goalYaw_ = 0.0f;
    polar_ = 1.2f;
    goalPolar_ = 1.2f;
    distance_ = 16.0f;
    goalDistance_ = 16.0f;
    cinematic_ = false;
    dragging_ = false;
    panning_ = false;
    fromPosition(Vec3{1.2f, 3.6f, 15.5f});
    ++revision_;
    apply();
}

Vec3 OrbitCamera::eye() const
{
    const lc_v3f p = cam_.mount.transform.position;
    return Vec3{p.x, p.y, p.z};
}

void OrbitCamera::fromPosition(const Vec3& positionWorld)
{
    const Vec3 offset = sub3(positionWorld, target_);
    const float len = std::max(length3(offset), 0.001f);
    distance_ = clampf(len, minDistance_, maxDistance_);
    polar_ = clampf(std::acos(clampf(offset.y / len, -1.0f, 1.0f)), 0.02f, maxPolar_);
    yaw_ = std::atan2(offset.x, offset.z);
    goalDistance_ = distance_;
    goalPolar_ = polar_;
    goalYaw_ = yaw_;
}

void OrbitCamera::apply()
{
    const float sp = std::sin(polar_);
    const Vec3 offset{sp * std::sin(yaw_) * distance_,
                      std::cos(polar_) * distance_,
                      sp * std::cos(yaw_) * distance_};
    Vec3 pos = add3(target_, offset);
    pos.y = std::max(pos.y, 0.08f);
    lc_mount_look_at(&cam_.mount, lc_v3f{pos.x, pos.y, pos.z},
                     lc_v3f{target_.x, target_.y, target_.z},
                     lc_v3f{0.0f, 1.0f, 0.0f});
}

void OrbitCamera::place(const Vec3& eyePos, const Vec3& lookTarget)
{
    target_ = lookTarget;
    goalTarget_ = lookTarget;
    dragging_ = false;
    panning_ = false;
    cinematic_ = false;
    fromPosition(eyePos);
    ++revision_;
    apply();
}

void OrbitCamera::applyPreset(const char* name)
{
    if (!name || !*name) return;
    auto placeAt = [&](float ex, float ey, float ez, float tx, float ty, float tz) {
        cinematic_ = false;
        place(Vec3{ex, ey, ez}, Vec3{tx, ty, tz});
    };
    if (std::strcmp(name, "front") == 0) placeAt(8.5f, 2.4f, 10.5f, -1.5f, 2.6f, 0.0f);
    else if (std::strcmp(name, "side") == 0) placeAt(-0.5f, 3.4f, 17.0f, -1.0f, 2.8f, 0.0f);
    else if (std::strcmp(name, "rock") == 0) placeAt(3.2f, 2.0f, 8.0f, 2.2f, 1.3f, 0.0f);
    else if (std::strcmp(name, "top") == 0) placeAt(-1.0f, 16.0f, 9.0f, -1.0f, 1.5f, 0.0f);
    else if (std::strcmp(name, "alvo") == 0) placeAt(-1.2f, 2.3f, 4.2f, 2.4f, 1.3f, 0.0f);
    else if (std::strcmp(name, "atras") == 0) placeAt(15.5f, 2.5f, 0.4f, 2.4f, 1.7f, 0.0f);
    else if (std::strcmp(name, "boneco") == 0) placeAt(0.4f, 1.8f, 3.6f, 2.3f, 1.0f, 0.0f);
    else if (std::strcmp(name, "perfil") == 0) placeAt(2.9f, 1.7f, 5.2f, 2.6f, 1.35f, 0.0f);
    else if (std::strcmp(name, "ref") == 0) placeAt(-3.0f, 3.0f, 13.5f, -2.0f, 2.4f, 0.0f);
    else if (std::strcmp(name, "behind") == 0) placeAt(-11.0f, 10.5f, 15.0f, -4.5f, 1.2f, 0.0f);
    else if (std::strcmp(name, "dragon") == 0) placeAt(-1.5f, 4.2f, 13.0f, -9.5f, 3.4f, 0.0f);
    else if (std::strcmp(name, "head") == 0) placeAt(-2.2f, 3.6f, 4.6f, -5.8f, 3.4f, 0.0f);
    else if (std::strcmp(name, "cinema") == 0) {
        cinematic_ = true;
        dragging_ = false;
        panning_ = false;
        ++revision_;
    }
}

void OrbitCamera::interruptCinematic()
{
    if (!cinematic_) return;
    cinematic_ = false;
    fromPosition(eye());
    ++revision_;
}

void OrbitCamera::toggleCinematic()
{
    if (cinematic_) interruptCinematic();
    else {
        cinematic_ = true;
        dragging_ = false;
        panning_ = false;
        ++revision_;
    }
}

void OrbitCamera::onMouseButton(int button, bool down)
{
    if (button == 0) {
        dragging_ = down;
        if (down) interruptCinematic();
    } else if (button == 1 || button == 2) {
        panning_ = down;
        if (down) interruptCinematic();
    }
}

void OrbitCamera::onMouseMove(float dxLogical, float dyLogical, float logicalHeight)
{
    const float height = std::max(logicalHeight, 1.0f);
    if (dragging_) {
        goalYaw_ -= dxLogical / height * 2.0f * kPi;
        goalPolar_ = clampf(goalPolar_ - dyLogical / height * 2.0f * kPi,
                            0.02f, maxPolar_);
        ++revision_;
    } else if (panning_) {
        const float fovY = 42.0f * kPi / 180.0f;
        const float scale = distance_ * std::tan(fovY * 0.5f) * 2.0f / height;
        const Vec3 fwd = normalize3(sub3(target_, eye()));
        const Vec3 right = normalize3(cross3(fwd, Vec3{0.0f, 1.0f, 0.0f}));
        const Vec3 up = cross3(right, fwd);
        goalTarget_ = add3(goalTarget_,
                           scale3(add3(scale3(right, -dxLogical), scale3(up, dyLogical)),
                                  scale));
        goalTarget_.y = std::max(goalTarget_.y, 0.2f);
        ++revision_;
    }
}

void OrbitCamera::onWheel(float deltaY)
{
    if (deltaY == 0.0f) return;
    interruptCinematic();
    if (deltaY > 0.0f)
        goalDistance_ = std::max(minDistance_, goalDistance_ * 0.92f);
    else
        goalDistance_ = std::min(maxDistance_, goalDistance_ / 0.92f);
    ++revision_;
}

void OrbitCamera::focusLost()
{
    dragging_ = false;
    panning_ = false;
}

void OrbitCamera::update(float dt, double time)
{
    const Vec3 prevEye = eye();
    const Vec3 prevTarget = target_;
    if (cinematic_) {
        const float a = (float)(time * 0.11);
        const float r = 12.5f + std::sin((float)(time * 0.07)) * 3.5f;
        const Vec3 pos{-0.6f + std::cos(a) * r,
                       3.8f + std::sin((float)(time * 0.09)) * 1.6f,
                       std::sin(a) * r};
        fromPosition(pos);
    } else if (dt > 0.0f) {
        const float k = 1.0f - std::exp(-dt * damping_);
        yaw_ = lerpf(yaw_, goalYaw_, k);
        polar_ = lerpf(polar_, goalPolar_, k);
        distance_ = lerpf(distance_, goalDistance_, k);
        target_.x = lerpf(target_.x, goalTarget_.x, k);
        target_.y = lerpf(target_.y, goalTarget_.y, k);
        target_.z = lerpf(target_.z, goalTarget_.z, k);
    }
    apply();
    // Moving camera frames invalidate temporal volume history via revision().
    if (length3(sub3(eye(), prevEye)) > 1.0e-4f ||
        length3(sub3(target_, prevTarget)) > 1.0e-4f) {
        ++revision_;
    }
}

void OrbitCamera::buildFrame(int width, int height, SceneCameraFrame* out) const
{
    if (!out) return;
    const int w = std::max(width, 1);
    const int h = std::max(height, 1);
    const float aspect = (float)w / (float)h;
    const Mat4f view = mat4FromLc(lc_mount_gl_view_transform(&cam_.mount));
    const Mat4f proj = mat4FromLc(lc_camera_perspective(&cam_, aspect));

    SceneCameraFrame f;
    f.width = w;
    f.height = h;
    f.view = view;
    f.projection = proj;
    f.viewProjection = mat4Mul(proj, view);
    f.nearPlane = cam_.optics.znear;
    f.farPlane = cam_.optics.zfar;
    f.eye[0] = cam_.mount.transform.position.x;
    f.eye[1] = cam_.mount.transform.position.y;
    f.eye[2] = cam_.mount.transform.position.z;
    // View rows in column-major storage: basis vectors in world space.
    const float right[3] = {view.m[0], view.m[4], view.m[8]};
    const float up[3] = {view.m[1], view.m[5], view.m[9]};
    const float back[3] = {view.m[2], view.m[6], view.m[10]};
    for (int i = 0; i < 3; ++i) {
        f.right[i] = right[i];
        f.up[i] = up[i];
        f.forward[i] = -back[i];
    }
    const float fovY = lc_camera_vertical_FOV(&cam_).rad;
    f.fovYDeg = fovY * 180.0f / kPi;
    f.tanY = std::tan(fovY * 0.5f);
    f.tanX = f.tanY * aspect;
    *out = f;
}

// ---------------------------------------------------------------------------
// SceneTarget
// ---------------------------------------------------------------------------

void SceneTarget::release()
{
    if (renderTarget) {
        glDeleteRenderTarget(renderTarget);
        renderTarget = 0;
    }
    if (colorTex || depthTex) {
        GLuint texs[2] = {colorTex, depthTex};
        glDeleteTextures(2, texs);
        colorTex = 0;
        depthTex = 0;
    }
    width = 0;
    height = 0;
}

bool SceneTarget::ensureSize(int w, int h, std::string* error)
{
    if (w <= 0 || h <= 0) {
        if (error) *error = "scene target dimensions must be positive";
        return false;
    }
    if (valid() && width == w && height == h) return true;

    release();
    while (glGetError() != GL_NO_ERROR) {}

    glGenTextures(1, &colorTex);
    if (!colorTex) {
        if (error) *error = "scene target: glGenTextures(color) failed";
        release();
        return false;
    }
    glBindTexture(GL_TEXTURE_2D, colorTex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, w, h, 0, GL_RGBA, GL_FLOAT, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);

    glGenTextures(1, &depthTex);
    if (!depthTex) {
        if (error) *error = "scene target: glGenTextures(depth) failed";
        release();
        return false;
    }
    glBindTexture(GL_TEXTURE_2D, depthTex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, w, h, 0,
                 GL_DEPTH_COMPONENT, GL_FLOAT, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);

    glGenRenderTarget(GL_TRUE, &renderTarget);
    if (!renderTarget) {
        if (error) *error = "scene target: glGenRenderTarget failed";
        release();
        return false;
    }
    glRenderTargetTexture(renderTarget, GL_COLOR_ATTACHMENT0, colorTex);
    glRenderTargetTexture(renderTarget, GL_DEPTH_ATTACHMENT, depthTex);

    const GLenum err = glGetError();
    if (err != GL_NO_ERROR) {
        if (error) {
            char buf[128];
            std::snprintf(buf, sizeof buf, "scene target %dx%d creation error 0x%x", w, h, err);
            *error = buf;
        }
        release();
        return false;
    }
    width = w;
    height = h;
    ++generation;
    if (error) error->clear();
    return true;
}

// ---------------------------------------------------------------------------
// SceneRenderer
// ---------------------------------------------------------------------------

SceneRenderer::SceneRenderer() = default;

void SceneRenderer::initUniforms()
{
    // Order MUST match the MSL structs: lglShaderUniform assigns packed
    // offsets on first call in call order.
    const float white[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    const float zero4[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    const float base[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    const float material[4] = {0.0f, 0.5f, 0.0f, 0.0f};
    const float dir0[4] = {0.0f, 0.0f, 1.0f, 0.0f};
    const float light0[4] = {1.0f, 1.0f, 1.0f, 0.0f};
    const float dir1[4] = {0.0f, 1.0f, 0.0f, 0.0f};
    const float light1[4] = {0.5f, 0.5f, 0.5f, 0.0f};
    const float ambientSky[4] = {0.15f, 0.18f, 0.24f, 0.0f};
    const float ambientGround[4] = {0.05f, 0.045f, 0.04f, 0.0f};

    lglShaderUniform(geomShader_, "u_baseColor", GL_FLOAT_VEC4, base);
    lglShaderUniform(geomShader_, "u_emissive", GL_FLOAT_VEC4, zero4);
    lglShaderUniform(geomShader_, "u_material", GL_FLOAT_VEC4, material);
    lglShaderUniform(geomShader_, "u_lightDir0", GL_FLOAT_VEC4, dir0);
    lglShaderUniform(geomShader_, "u_lightColor0", GL_FLOAT_VEC4, light0);
    lglShaderUniform(geomShader_, "u_lightDir1", GL_FLOAT_VEC4, dir1);
    lglShaderUniform(geomShader_, "u_lightColor1", GL_FLOAT_VEC4, light1);
    lglShaderUniform(geomShader_, "u_ambientSky", GL_FLOAT_VEC4, ambientSky);
    lglShaderUniform(geomShader_, "u_ambientGround", GL_FLOAT_VEC4, ambientGround);
    (void)white;

    // Present shader: sampler slots allocate texture indices in call order.
    GLuint tex = 0;
    lglShaderUniform(presentShader_, "u_sceneColor", GL_SAMPLER_2D, &tex);
    lglShaderUniform(presentShader_, "u_sceneDepth", GL_SAMPLER_2D, &tex);
    const float params[4] = {1.0f, 0.0f, 0.1f, 900.0f};
    const float res[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    lglShaderUniform(presentShader_, "u_presentParams", GL_FLOAT_VEC4, params);
    lglShaderUniform(presentShader_, "u_resolution", GL_FLOAT_VEC4, res);
}

bool SceneRenderer::ensureShaders(std::string* error)
{
    if (geomShader_ && presentShader_) return true;
    geomShader_ = lglDefineShader("labfire_scene_forward",
                                  kSceneForwardVertGlsl, kSceneForwardFragGlsl,
                                  sim_msl::kSceneForwardMsl, nullptr);
    if (!geomShader_ || !lglWaitShader(geomShader_)) {
        if (error) *error = "scene forward shader compile/link failed";
        if (geomShader_) { lglDeleteShader(geomShader_); geomShader_ = 0; }
        return false;
    }
    presentShader_ = lglDefineShader("labfire_scene_present",
                                     kScenePresentVertGlsl, kScenePresentFragGlsl,
                                     sim_msl::kScenePresentMsl, nullptr);
    if (!presentShader_ || !lglWaitShader(presentShader_)) {
        if (error) *error = "scene present shader compile/link failed";
        if (presentShader_) { lglDeleteShader(presentShader_); presentShader_ = 0; }
        lglDeleteShader(geomShader_);
        geomShader_ = 0;
        return false;
    }
    initUniforms();
    return true;
}

bool SceneRenderer::init(std::string* error)
{
    if (initialized_) return true;
    if (!ensureShaders(error)) return false;

    // Debug scene (world metres, Y-up): ground plane, colored cube, sphere,
    // HDR emissive marker. All geometry uses the same forward shader.
    {
        const float groundCol[3] = {0.32f, 0.34f, 0.38f};
        const Vec3 n{0, 1, 0};
        pushQuad(groundVerts_, {-12, 0, -10}, {12, 0, -10}, {12, 0, 10}, {-12, 0, 10}, n, groundCol);
    }
    {
        const float cubeCol[3] = {0.90f, 0.32f, 0.16f};
        pushBox(cubeVerts_, {-1.4f, 0.75f, 1.4f}, 0.75f, cubeCol);
    }
    {
        const float sphereCol[3] = {0.20f, 0.52f, 0.95f};
        pushSphere(sphereVerts_, {2.4f, 1.2f, 0.0f}, 1.15f, 24, 12, sphereCol);
    }
    {
        const float markerCol[3] = {0.06f, 0.06f, 0.06f};
        pushBox(markerVerts_, {1.0f, 0.55f, 1.0f}, 0.40f, markerCol);
    }

    if (!world_.init(error)) {
        lglDeleteShader(presentShader_);
        presentShader_ = 0;
        lglDeleteShader(geomShader_);
        geomShader_ = 0;
        return false;
    }
    if (!burnLook_.init(error)) {
        world_.shutdown();
        lglDeleteShader(presentShader_);
        presentShader_ = 0;
        lglDeleteShader(geomShader_);
        geomShader_ = 0;
        return false;
    }

    camera_.reset();
    initialized_ = true;
    if (error) error->clear();
    return true;
}

void SceneRenderer::shutdown()
{
    world_.shutdown();
    burnLook_.shutdown();
    if (geomShader_) {
        lglUseShader(0);
        lglDeleteShader(geomShader_);
        geomShader_ = 0;
    }
    if (presentShader_) {
        lglDeleteShader(presentShader_);
        presentShader_ = 0;
    }
    target_.release();
    initialized_ = false;
}

bool SceneRenderer::onResize(int fbW, int fbH, std::string* error)
{
    return target_.ensureSize(fbW, fbH, error);
}

bool SceneRenderer::renderScene(const Config& cfg, int fbW, int fbH,
                                float dt, double time, std::string* error)
{
    if (!initialized_ && !init(error)) return false;
    if (!target_.ensureSize(fbW, fbH, error)) return false;
    camera_.update(dt, time);
    camera_.buildFrame(fbW, fbH, &frame_);
    frameShadow_ = ShadowBinding{};
    framePointShadow_ = PointShadowBinding{};
    renderSceneInto(target_, frame_, &cfg, nullptr, error);
    return error ? error->empty() : true;
}

bool SceneRenderer::renderSceneWithExtras(const Config& cfg, int fbW, int fbH,
                                          float dt, double time,
                                          const SceneExtras& extras,
                                          std::string* error)
{
    if (!initialized_ && !init(error)) return false;
    if (!target_.ensureSize(fbW, fbH, error)) return false;
    camera_.update(dt, time);
    camera_.buildFrame(fbW, fbH, &frame_);
    frameShadow_ = ShadowBinding{};
    framePointShadow_ = PointShadowBinding{};
    if (world_.renderEnabled() && extras.sim && extras.noise && extras.assets) {
        const bool dragonCaster = extras.dragon && extras.dragon->renderEnabled();
        const bool bodyCaster = extras.body && !extras.body->done();
        ShadowBinding sb;
        std::string serr;
        if (world_.beginShadowPass(cfg, frame_, &sb, &serr)) {
            if (dragonCaster) extras.dragon->drawShadow(world_.shadowShader());
            if (bodyCaster) burnLook_.drawShadow(world_.shadowShader(), *extras.body);
            world_.endShadowPass();
            frameShadow_ = sb;
        } else if (!serr.empty()) {
            std::fprintf(stderr, "LabFire: world shadow pass failed: %s\n", serr.c_str());
        }
        const ScenePointLight& impact = extras.pointLights.impact;
        if (impact.shadow && impact.energy > 1.0e-4f &&
            (dragonCaster || bodyCaster)) {
            std::string perr;
            if (world_.beginPointShadowPass(cfg, impact.position, impact.range, &perr)) {
                for (int face = 0; face < 6; ++face) {
                    world_.setPointShadowFace(face);
                    if (dragonCaster) extras.dragon->drawShadow(world_.pointShadowShader());
                    if (bodyCaster) burnLook_.drawShadow(world_.pointShadowShader(), *extras.body);
                }
                world_.endPointShadowPass();
                framePointShadow_ = world_.pointShadowBinding();
                framePointShadow_.bias = impact.shadowBias;
            } else if (!perr.empty()) {
                std::fprintf(stderr, "LabFire: world point shadow pass failed: %s\n",
                             perr.c_str());
            }
        }
    }
    renderSceneInto(target_, frame_, &cfg, &extras, error);
    return error ? error->empty() : true;
}

bool SceneRenderer::lookProbe(const Burnable* body, LookProbeData* out,
                              std::string* error) const
{
    return burnLook_.probe(body, out, error);
}

bool SceneRenderer::presentColor(GLuint colorTex, const Config& cfg, int fbW, int fbH,
                                 std::string* error)
{
    if (!initialized_ && !init(error)) return false;
    if (!colorTex) {
        if (error) *error = "scene present: null color texture";
        return false;
    }
    const float exposure = std::max(0.05f, cfg.env.sceneExposure());
    return presentInto(glGetRootRenderTarget(), fbW, fbH, colorTex,
                       target_.depthTex, exposure, 0, &frame_, error);
}

bool SceneRenderer::presentDisplayTexture(GLuint displayTex, int fbW, int fbH,
                                           std::string* error)
{
    if (!initialized_ && !init(error)) return false;
    if (!displayTex) {
        if (error) *error = "scene present: null display texture";
        return false;
    }
    return presentInto(glGetRootRenderTarget(), fbW, fbH, displayTex,
                       target_.depthTex, 1.0f, 2, &frame_, error);
}

bool SceneRenderer::renderFrame(const Config& cfg, int fbW, int fbH,
                                float dt, double time, std::string* error)
{
    if (!renderScene(cfg, fbW, fbH, dt, time, error)) return false;
    return presentColor(target_.colorTex, cfg, fbW, fbH, error);
}

void SceneRenderer::renderSceneInto(SceneTarget& target, const SceneCameraFrame& frame,
                                    const Config* cfg, const SceneExtras* extras,
                                    std::string* error)
{
    if (!target.valid()) {
        if (error) *error = "scene render: target is not valid";
        return;
    }
    const GLuint root = glGetRootRenderTarget();
    glBindRenderTarget(root);
    glClearColor(0.004f, 0.005f, 0.008f, 1.0f);
    glClearDepth(1.0);
    glBindRenderTarget(target.renderTarget);
    glViewport(0, 0, target.width, target.height);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glDisable(GL_TEXTURE_2D);
    glDisable(GL_LIGHTING);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glDepthMask(GL_TRUE);
    glDepthRange(0.0, 1.0);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    glMatrixMode(GL_PROJECTION);
    glLoadMatrixf(frame.projection.m);
    glMatrixMode(GL_MODELVIEW);
    glLoadMatrixf(frame.view.m);

    const bool hasBurnTarget = extras && extras->body && cfg &&
                               (extras->body->gpuReady() || extras->body->done());
    const bool hasDragon = extras && extras->dragon && cfg &&
                           extras->dragon->renderEnabled();
    const bool hasWorld = cfg && world_.renderEnabled() && extras &&
                          extras->sim && extras->noise && extras->assets;
    lglUseShader(geomShader_);
    labgl_pushPassName("scene");
    if (hasWorld) {
        world_.drawSky(*cfg, frame, *extras->assets);
        world_.drawGroundAndRidge(*cfg, frame, *extras->sim, *extras->noise,
                                  *extras->assets, frameShadow_, extras->pointLights,
                                  framePointShadow_);
    } else {
        drawDebugGeometry(frame, hasBurnTarget || hasDragon);
    }
    if (hasDragon && cfg && extras->sim && extras->noise && extras->assets) {
        extras->dragon->draw(*cfg, *extras->sim, *extras->noise,
                             *extras->assets, frame.eye, extras->simTime,
                             frameShadow_, extras->pointLights, framePointShadow_);
    }
    if (hasBurnTarget && cfg && extras->sim && extras->noise && extras->assets) {
        burnLook_.draw(*cfg, *extras->body, *extras->sim, *extras->noise,
                       *extras->assets, extras->simTime, frame.eye, frameShadow_,
                       extras->pointLights, framePointShadow_);
    }
    if (extras && extras->embers && extras->noise && extras->embers->drawEnabled()) {
        extras->embers->draw(*extras->noise, frame.right, frame.up);
    }
    labgl_popPassName();
    lglUseShader(0);
    glBindRenderTarget(root);
    if (error) error->clear();
}

void SceneRenderer::drawMesh(const Vec3* positions, const Vec3* normals,
                             const Vec3* colors, size_t vertexCount,
                             float metallic, float roughness,
                             const float emissive[3], const float baseColor[4])
{
    const float material[4] = {metallic, roughness, 0.0f, 0.0f};
    const float em[4] = {emissive[0], emissive[1], emissive[2], 0.0f};
    lglShaderUniform(geomShader_, "u_baseColor", GL_FLOAT_VEC4, baseColor);
    lglShaderUniform(geomShader_, "u_emissive", GL_FLOAT_VEC4, em);
    lglShaderUniform(geomShader_, "u_material", GL_FLOAT_VEC4, material);
    glBegin(GL_TRIANGLES);
    for (size_t i = 0; i < vertexCount; ++i) {
        glNormal3f(normals[i].x, normals[i].y, normals[i].z);
        glColor3f(colors[i].x, colors[i].y, colors[i].z);
        glVertex3f(positions[i].x, positions[i].y, positions[i].z);
    }
    glEnd();
}

void SceneRenderer::drawDebugGeometry(const SceneCameraFrame& frame, bool hideProps)
{
    // View-space directional lights so the BRDF runs in eye space (matches
    // the matrix stack / normal matrix conventions).
    auto toView = [&](const Vec3& d) -> Vec3 {
        return Vec3{dot3(Vec3{frame.right[0], frame.right[1], frame.right[2]}, d),
                    dot3(Vec3{frame.up[0], frame.up[1], frame.up[2]}, d),
                    -dot3(Vec3{frame.forward[0], frame.forward[1], frame.forward[2]}, d)};
    };
    const Vec3 keyDir = toView(normalize3(Vec3{-0.4f, 0.8f, 0.45f}));
    const Vec3 fillDir = toView(normalize3(Vec3{0.6f, 0.25f, 0.6f}));
    const float l0[4] = {keyDir.x, keyDir.y, keyDir.z, 0.0f};
    const float c0[4] = {2.8f, 2.55f, 2.25f, 0.0f};
    const float l1[4] = {fillDir.x, fillDir.y, fillDir.z, 0.0f};
    const float c1[4] = {0.55f, 0.65f, 0.85f, 0.0f};
    const float sky[4] = {0.18f, 0.21f, 0.28f, 0.0f};
    const float ground[4] = {0.06f, 0.055f, 0.05f, 0.0f};
    lglShaderUniform(geomShader_, "u_lightDir0", GL_FLOAT_VEC4, l0);
    lglShaderUniform(geomShader_, "u_lightColor0", GL_FLOAT_VEC4, c0);
    lglShaderUniform(geomShader_, "u_lightDir1", GL_FLOAT_VEC4, l1);
    lglShaderUniform(geomShader_, "u_lightColor1", GL_FLOAT_VEC4, c1);
    lglShaderUniform(geomShader_, "u_ambientSky", GL_FLOAT_VEC4, sky);
    lglShaderUniform(geomShader_, "u_ambientGround", GL_FLOAT_VEC4, ground);

    const float base[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    const float noEmissive[3] = {0.0f, 0.0f, 0.0f};
    const float markerEmissive[3] = {2.4f, 0.55f, 0.12f};

    auto drawFlat = [&](const std::vector<float>& verts, float metallic,
                        float roughness, const float emissive[3]) {
        const size_t n = verts.size() / 9;
        std::vector<Vec3> pos(n), nrm(n), col(n);
        for (size_t i = 0; i < n; ++i) {
            const float* v = &verts[i * 9];
            pos[i] = Vec3{v[0], v[1], v[2]};
            nrm[i] = Vec3{v[3], v[4], v[5]};
            col[i] = Vec3{v[6], v[7], v[8]};
        }
        drawMesh(pos.data(), nrm.data(), col.data(), n, metallic, roughness,
                 emissive, base);
    };

    drawFlat(groundVerts_, 0.0f, 0.94f, noEmissive);
    if (!hideProps) {
        drawFlat(cubeVerts_, 0.0f, 0.72f, noEmissive);
        drawFlat(sphereVerts_, 0.15f, 0.26f, noEmissive);
        drawFlat(markerVerts_, 0.0f, 0.5f, markerEmissive);
    }
}

bool SceneRenderer::presentInto(GLuint rt, int w, int h, GLuint colorTex, GLuint depthTex,
                                float exposure, int mode, const SceneCameraFrame* frame,
                                std::string* error)
{
    if (!initialized_ && !init(error)) return false;
    if (!presentShader_) {
        if (error) *error = "scene present: shader missing";
        return false;
    }
    const GLuint root = glGetRootRenderTarget();
    if (rt != root) glBindRenderTarget(root);
    glBindRenderTarget(rt);
    glViewport(0, 0, w, h);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_TEXTURE_2D);
    glDisable(GL_LIGHTING);
    glColor4f(1.0f, 1.0f, 1.0f, 1.0f);

    lglUseShader(presentShader_);
    const GLuint color = colorTex;
    const GLuint depth = depthTex;
    lglShaderUniform(presentShader_, "u_sceneColor", GL_SAMPLER_2D, &color);
    lglShaderUniform(presentShader_, "u_sceneDepth", GL_SAMPLER_2D, &depth);
    const float params[4] = {exposure, (float)mode,
                             frame ? frame->nearPlane : 0.1f,
                             frame ? frame->farPlane : 900.0f};
    const float res[4] = {(float)w, (float)h, 1.0f / (float)std::max(w, 1),
                          1.0f / (float)std::max(h, 1)};
    lglShaderUniform(presentShader_, "u_presentParams", GL_FLOAT_VEC4, params);
    lglShaderUniform(presentShader_, "u_resolution", GL_FLOAT_VEC4, res);

    labgl_pushPassName("post");
    glBegin(GL_TRIANGLES);
    glTexCoord2f(0.0f, 0.0f); glVertex2f(-1.0f, -1.0f);
    glTexCoord2f(1.0f, 0.0f); glVertex2f( 1.0f, -1.0f);
    glTexCoord2f(1.0f, 1.0f); glVertex2f( 1.0f,  1.0f);
    glTexCoord2f(0.0f, 0.0f); glVertex2f(-1.0f, -1.0f);
    glTexCoord2f(1.0f, 1.0f); glVertex2f( 1.0f,  1.0f);
    glTexCoord2f(0.0f, 1.0f); glVertex2f(-1.0f,  1.0f);
    glEnd();
    labgl_popPassName();
    lglUseShader(0);
    glBindRenderTarget(root);
    if (error) error->clear();
    return true;
}

bool SceneRenderer::presentRoot(const Config& cfg, int fbW, int fbH, std::string* error)
{
    const float exposure = std::max(0.05f, cfg.env.sceneExposure());
    return presentInto(glGetRootRenderTarget(), fbW, fbH,
                       target_.colorTex, target_.depthTex, exposure, 0, &frame_, error);
}

bool SceneRenderer::readTargetColor(GLuint rt, int x, int y, int w, int h, float* rgba)
{
    if (!rgba || w <= 0 || h <= 0) return false;
    while (glGetError() != GL_NO_ERROR) {}
    lglReadTarget(rt, x, y, w, h, GL_RGBA, GL_FLOAT, rgba);
    return glGetError() == GL_NO_ERROR;
}

bool SceneRenderer::readTargetDepth(GLuint rt, int x, int y, float* depth)
{
    if (!depth) return false;
#if defined(LABGL_BACKEND_METAL)
    while (glGetError() != GL_NO_ERROR) {}
    lglReadTarget(rt, x, y, 1, 1, GL_DEPTH_COMPONENT, GL_FLOAT, depth);
    return glGetError() == GL_NO_ERROR;
#else
    (void)rt; (void)x; (void)y;
    return false;
#endif
}

bool SceneRenderer::samplePresentDepth(const SceneTarget& scene,
                                       const SceneCameraFrame& frame,
                                       int px, int py, float* depthOut)
{
    if (!depthOut || !scene.valid()) return false;
    GLuint tex = 0, rt = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, scene.width, scene.height, 0,
                 GL_RGBA, GL_FLOAT, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glBindTexture(GL_TEXTURE_2D, 0);
    glGenRenderTarget(GL_FALSE, &rt);
    glRenderTargetTexture(rt, GL_COLOR_ATTACHMENT0, tex);
    std::string err;
    const bool drew = presentInto(rt, scene.width, scene.height,
                                  scene.colorTex, scene.depthTex, 1.0f, 1, &frame, &err);
    float px4[4] = {0, 0, 0, 0};
    const int cx = std::clamp(px, 0, scene.width - 1);
    const int cy = std::clamp(py, 0, scene.height - 1);
    const bool read = drew && readTargetColor(rt, cx, cy, 1, 1, px4);
    glBindRenderTarget(glGetRootRenderTarget());
    glDeleteRenderTarget(rt);
    glDeleteTextures(1, &tex);
    if (!read) return false;
    *depthOut = px4[0];
    return true;
}

bool SceneRenderer::samplePresentColor(const SceneTarget& scene,
                                       const SceneCameraFrame& frame,
                                       float exposure, int px, int py, float* rgbOut)
{
    if (!rgbOut || !scene.valid()) return false;
    GLuint tex = 0, rt = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, scene.width, scene.height, 0,
                 GL_RGBA, GL_FLOAT, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glBindTexture(GL_TEXTURE_2D, 0);
    glGenRenderTarget(GL_FALSE, &rt);
    glRenderTargetTexture(rt, GL_COLOR_ATTACHMENT0, tex);
    std::string err;
    const bool drew = presentInto(rt, scene.width, scene.height,
                                  scene.colorTex, scene.depthTex, exposure, 0, &frame, &err);
    float px4[4] = {0, 0, 0, 0};
    const int cx = std::clamp(px, 0, scene.width - 1);
    const int cy = std::clamp(py, 0, scene.height - 1);
    const bool read = drew && readTargetColor(rt, cx, cy, 1, 1, px4);
    glBindRenderTarget(glGetRootRenderTarget());
    glDeleteRenderTarget(rt);
    glDeleteTextures(1, &tex);
    if (!read) return false;
    rgbOut[0] = px4[0];
    rgbOut[1] = px4[1];
    rgbOut[2] = px4[2];
    return true;
}

bool SceneRenderer::runSelfTest(int mainW, int mainH, SceneSelfTestReport* out,
                                std::string* error)
{
    if (!out) return false;
    *out = SceneSelfTestReport{};
    out->ran = true;
    if (!initialized_ && !init(error)) return false;

    auto add = [&](const char* id, bool pass, const std::string& detail) {
        out->cases.push_back(SceneProbeCase{id, pass, detail});
    };

    // 1) Camera matrices, ray inputs, presets and aspect.
    {
        OrbitCamera cam;
        cam.applyPreset("rock");
        cam.update(0.0f, 0.0);
        SceneCameraFrame f96, f128;
        cam.buildFrame(96, 64, &f96);
        cam.buildFrame(128, 80, &f128);
        const Vec3 eye = cam.eye();
        const Vec3 target = cam.target();
        bool finite = true;
        for (int i = 0; i < 16; ++i) {
            finite = finite && std::isfinite(f96.view.m[i]) &&
                     std::isfinite(f96.projection.m[i]) &&
                     std::isfinite(f96.viewProjection.m[i]);
        }
        const float rightLen = std::sqrt(dot3({f96.right[0], f96.right[1], f96.right[2]},
                                              {f96.right[0], f96.right[1], f96.right[2]}));
        const float upLen = std::sqrt(dot3({f96.up[0], f96.up[1], f96.up[2]},
                                           {f96.up[0], f96.up[1], f96.up[2]}));
        const float fwdLen = std::sqrt(dot3({f96.forward[0], f96.forward[1], f96.forward[2]},
                                            {f96.forward[0], f96.forward[1], f96.forward[2]}));
        const Vec3 r{f96.right[0], f96.right[1], f96.right[2]};
        const Vec3 u{f96.up[0], f96.up[1], f96.up[2]};
        const Vec3 fw{f96.forward[0], f96.forward[1], f96.forward[2]};
        const bool ortho = std::fabs(rightLen - 1.0f) < 1e-4f &&
                           std::fabs(upLen - 1.0f) < 1e-4f &&
                           std::fabs(fwdLen - 1.0f) < 1e-4f &&
                           std::fabs(dot3(r, u)) < 1e-4f &&
                           std::fabs(dot3(r, fw)) < 1e-4f &&
                           std::fabs(dot3(u, fw)) < 1e-4f;
        const bool projMatch = std::fabs(f96.projection.m[0] * f96.tanX - 1.0f) < 1e-3f &&
                               std::fabs(f96.projection.m[5] * f96.tanY - 1.0f) < 1e-3f;
        const float aspectRatio = f128.tanX / f96.tanX;
        const bool aspectOk = std::fabs(aspectRatio - (128.0f / 80.0f) / (96.0f / 64.0f)) < 1e-3f;
        const float nearDepth = 0.5f * (-1.0f) + 0.5f; // expected GL depth at near
        float nx, ny, nz, nw, fx, fy, fz, farW;
        projectPoint(f96, add3(Vec3{f96.eye[0], f96.eye[1], f96.eye[2]},
                               scale3(fw, f96.nearPlane)), nx, ny, nz, nw);
        projectPoint(f96, add3(Vec3{f96.eye[0], f96.eye[1], f96.eye[2]},
                               scale3(fw, f96.farPlane)), fx, fy, fz, farW);
        const bool depthOk = nw > 0 && farW > 0 &&
                             std::fabs((0.5f * nz + 0.5f) - nearDepth) < 1e-3f &&
                             std::fabs((0.5f * fz + 0.5f) - 1.0f) < 1e-3f;
        const bool eyeOk = length3(sub3(eye, Vec3{3.2f, 2.0f, 8.0f})) < 0.02f &&
                           length3(sub3(target, Vec3{2.2f, 1.3f, 0.0f})) < 0.02f;
        OrbitCamera camDef;
        SceneCameraFrame fdef;
        camDef.buildFrame(1600, 900, &fdef);
        const Vec3 defEye = camDef.eye();
        const Vec3 defTarget = camDef.target();
        // Reference _ready() places the camera at the main.tscn spawn
        // (1.2,3.6,15.5) looking at target (-2.6,2.6,0).
        const bool defOk =
            length3(sub3(defEye, Vec3{1.2f, 3.6f, 15.5f})) < 0.02f &&
            length3(sub3(defTarget, Vec3{-2.6f, 2.6f, 0.0f})) < 1e-4f &&
            std::fabs(camDef.distance() - 15.990309f) < 1e-3f &&
            std::fabs(camDef.polar() - 1.508218f) < 1e-3f &&
            std::fabs(camDef.yaw() - 0.240419f) < 1e-3f;
        OrbitCamera camCine;
        camCine.applyPreset("cinema");
        camCine.update(0.0f, 4.0);
        const Vec3 c0 = camCine.eye();
        camCine.update(0.0f, 4.0);
        const Vec3 c1 = camCine.eye();
        const bool cineOk = camCine.cinematic() &&
                            length3(sub3(c0, c1)) < 1e-4f &&
                            std::fabs(c0.x) < 20.0f;
        const bool pass = finite && ortho && projMatch && aspectOk && depthOk &&
                          eyeOk && defOk && cineOk;
        char buf[320];
        std::snprintf(buf, sizeof buf,
                      "fov=%.1f near=%.2f far=%.0f presets=13 ortho=%d proj=%d aspect=%d "
                      "depth=%d rock=%d default=%d cine=%d ray_right=%.4f",
                      f96.fovYDeg, f96.nearPlane, f96.farPlane,
                      ortho ? 1 : 0, projMatch ? 1 : 0, aspectOk ? 1 : 0,
                      depthOk ? 1 : 0, eyeOk ? 1 : 0, defOk ? 1 : 0, cineOk ? 1 : 0,
                      rightLen);
        add("scene.camera", pass, buf);
    }

    // 2) Shaders compiled and initialized.
    add("scene.shader", geomShader_ != 0 && presentShader_ != 0,
        std::string("forward=") + (geomShader_ ? "1" : "0") +
        " present=" + (presentShader_ ? "1" : "0") +
        " color=RGBA16F depth=DEPTH24");

    OrbitCamera testCam;
    testCam.applyPreset("rock");
    testCam.update(0.0f, 0.0);
    SceneCameraFrame testFrame;
    testCam.buildFrame(96, 64, &testFrame);

    const Vec3 sphereCenter{2.4f, 1.2f, 0.0f};
    const float sphereRadius = 1.15f;
    const Vec3 eyeV{testFrame.eye[0], testFrame.eye[1], testFrame.eye[2]};
    Vec3 toCenter = normalize3(sub3(sphereCenter, eyeV));
    const Vec3 frontPoint = sub3(sphereCenter, scale3(toCenter, sphereRadius));
    float snx, sny, snz, snw;
    projectPoint(testFrame, frontPoint, snx, sny, snz, snw);
    const int spherePx = std::clamp((int)std::floor((snx * 0.5f + 0.5f) * 96.0f), 0, 95);
    const int spherePy = std::clamp((int)std::floor((sny * 0.5f + 0.5f) * 64.0f), 0, 63);
    const float expectedSphereDepth = 0.5f * snz + 0.5f;

    // 3) Offscreen target color/depth render and resize.
    {
        SceneTarget tmp;
        std::string e;
        bool pass = tmp.ensureSize(96, 64, &e);
        const uint64_t gen0 = tmp.generation;
        const GLuint handles0[3] = {tmp.colorTex, tmp.depthTex, tmp.renderTarget};
        std::string err;
        renderSceneInto(tmp, testFrame, nullptr, nullptr, &err);
        std::vector<float> color((size_t)tmp.width * (size_t)tmp.height * 4u, 0.0f);
        const bool read0 = pass && readTargetColor(tmp.renderTarget, 0, 0, tmp.width,
                                                   tmp.height, color.data());
        float maxColor = 0.0f;
        int litPixels = 0;
        int bluePixels = 0;
        float blueMax = 0.0f;
        const size_t pixelCount = (size_t)tmp.width * (size_t)tmp.height;
        for (size_t i = 0; read0 && i < pixelCount; ++i) {
            const float* c = &color[i * 4u];
            const float m = std::max(c[0], std::max(c[1], c[2]));
            maxColor = std::max(maxColor, m);
            if (c[0] > 0.02f || c[1] > 0.02f || c[2] > 0.02f) ++litPixels;
            if (c[2] > c[0] * 1.2f && c[2] > 0.05f) {
                ++bluePixels;
                blueMax = std::max(blueMax, c[2]);
            }
        }
        const bool colorOk = read0 && litPixels > int(pixelCount / 10) &&
                             bluePixels > 20 && maxColor > 1.0f && blueMax > 0.05f;

        // Resize rebuild: old handles must be replaced, dimensions updated.
        std::string e2;
        const bool resized = pass && tmp.ensureSize(128, 80, &e2);
        const bool changedHandles = resized &&
            (tmp.colorTex != handles0[0] || tmp.depthTex != handles0[1] ||
             tmp.renderTarget != handles0[2]);
        const uint64_t gen1 = tmp.generation;
        SceneCameraFrame frame128;
        testCam.buildFrame(128, 80, &frame128);
        renderSceneInto(tmp, frame128, nullptr, nullptr, &err);
        std::vector<float> color2((size_t)tmp.width * (size_t)tmp.height * 4u, 0.0f);
        const bool read1 = resized &&
            readTargetColor(tmp.renderTarget, 0, 0, tmp.width, tmp.height, color2.data());
        int litPixels2 = 0;
        for (size_t i = 0; read1 && i < color2.size(); i += 4) {
            if (color2[i] > 0.02f || color2[i + 1] > 0.02f || color2[i + 2] > 0.02f)
                ++litPixels2;
        }
        const bool colorOk2 = read1 && litPixels2 > int((size_t)tmp.width * (size_t)tmp.height / 10);
        const uint64_t gen2 = tmp.generation;
        const bool sameSize = resized && tmp.ensureSize(128, 80, &e2);
        const bool idempotent = sameSize && tmp.generation == gen2;
        const bool dims = tmp.width == 128 && tmp.height == 80;
        // GL may reuse deleted texture/RT names; generation + new renders
        // prove the rebuild, handles_changed is informational there.
        pass = pass && colorOk && resized && gen1 > gen0 &&
               colorOk2 && dims && idempotent;
        char buf[384];
        std::snprintf(buf, sizeof buf,
                      "color=RGBA16F depth=DEPTH24 init=96x64 resized=%dx%d gen=%llu->%llu "
                      "handles_changed=%d lit0=%d/%zu lit1=%d max_hdr=%.2f blue=%d "
                      "span_ok=%d idempotent=%d",
                      tmp.width, tmp.height, (unsigned long long)gen0,
                      (unsigned long long)gen1, changedHandles ? 1 : 0,
                      litPixels, pixelCount, litPixels2, maxColor, bluePixels,
                      (gen1 > gen0 && dims) ? 1 : 0, idempotent ? 1 : 0);
        add("scene.target", pass, buf);
        tmp.release();
    }

    // 4) Depth texture sampleable through the present shader and matching the
    // projected front-surface depth; background samples at the clear value.
    SceneTarget probeScene;
    bool probeSceneOk = false;
    if (probeScene.ensureSize(96, 64)) {
        probeSceneOk = true;
        std::string err;
        renderSceneInto(probeScene, testFrame, nullptr, nullptr, &err);
    }
    float sampledSphereDepth = 0.0f, sampledBgDepth = 0.0f;
    bool depthSampleOk = probeSceneOk &&
        samplePresentDepth(probeScene, testFrame, spherePx, spherePy, &sampledSphereDepth);
    const bool bgSampleOk = probeSceneOk &&
        samplePresentDepth(probeScene, testFrame, 2, 60, &sampledBgDepth);
    const float depthErr = std::fabs(sampledSphereDepth - expectedSphereDepth);
    const bool depthPass = depthSampleOk && bgSampleOk &&
                           sampledSphereDepth > 0.0f && sampledSphereDepth < 1.0f &&
                           depthErr < 0.04f && sampledBgDepth > 0.995f;
    {
        char buf[256];
        std::snprintf(buf, sizeof buf,
                      "expected=%.4f sampled=%.4f err=%.4f bg=%.4f px=%d,%d "
                      "linear_depth_texture=1",
                      expectedSphereDepth, sampledSphereDepth, depthErr,
                      sampledBgDepth, spherePx, spherePy);
        add("scene.depth", depthPass, buf);
    }
#if defined(LABGL_BACKEND_METAL)
    // Direct depth readback on Metal (the GL backend only reads color with
    // lglReadTarget; its depth path is covered by the shader probe above).
    {
        float direct = 0.0f;
        const bool ok = probeSceneOk && readTargetDepth(probeScene.renderTarget,
                                                        spherePx, spherePy, &direct);
        const bool pass = ok && std::fabs(direct - sampledSphereDepth) < 2e-3f &&
                          direct > 0.0f && direct < 1.0f;
        char buf[160];
        std::snprintf(buf, sizeof buf, "readback=%.4f shader=%.4f err=%.5f",
                      direct, sampledSphereDepth, std::fabs(direct - sampledSphereDepth));
        add("scene.depth_readback", pass, buf);
    }
#endif

    // 5) Present tonemap matches CPU ACES for an actual scene pixel.
    {
        float presentRgb[3] = {0, 0, 0};
        float hdr[3] = {0, 0, 0};
        bool colorOk = false;
        if (probeSceneOk) {
            float px4[4] = {0, 0, 0, 0};
            colorOk = readTargetColor(probeScene.renderTarget, spherePx, spherePy, 1, 1, px4);
            hdr[0] = px4[0]; hdr[1] = px4[1]; hdr[2] = px4[2];
        }
        const bool presented = probeSceneOk &&
            samplePresentColor(probeScene, testFrame, 1.0f, spherePx, spherePy, presentRgb);
        const float exp0 = acesTone(hdr[0]);
        const float exp1 = acesTone(hdr[1]);
        const float exp2 = acesTone(hdr[2]);
        const float err = std::max(std::fabs(presentRgb[0] - exp0),
                                   std::max(std::fabs(presentRgb[1] - exp1),
                                            std::fabs(presentRgb[2] - exp2)));
        const bool pass = colorOk && presented && err < 0.025f &&
                          presentRgb[0] >= 0.0f && presentRgb[0] <= 1.0f &&
                          presentRgb[1] >= 0.0f && presentRgb[1] <= 1.0f &&
                          presentRgb[2] >= 0.0f && presentRgb[2] <= 1.0f;
        char buf[256];
        std::snprintf(buf, sizeof buf,
                      "hdr=(%.3f,%.3f,%.3f) aces_expected=(%.3f,%.3f,%.3f) "
                      "present=(%.3f,%.3f,%.3f) err=%.4f exposure=1.0",
                      hdr[0], hdr[1], hdr[2], exp0, exp1, exp2,
                      presentRgb[0], presentRgb[1], presentRgb[2], err);
        add("scene.present", pass, buf);
    }

    // 6) Main drawable-resolution scene target state (rendered in this frame).
    {
        const bool pass = target_.valid() && target_.width == mainW &&
                          target_.height == mainH && target_.generation > 0;
        char buf[192];
        std::snprintf(buf, sizeof buf,
                      "width=%d height=%d color=RGBA16F depth=DEPTH24 generation=%llu "
                      "drawable_match=%d",
                      target_.width, target_.height,
                      (unsigned long long)target_.generation, pass ? 1 : 0);
        add("scene.main", pass, buf);
    }

    probeScene.release();
    if (error) error->clear();
    return true;
}

} // namespace labfire

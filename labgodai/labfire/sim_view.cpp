#include "sim_view.h"

#include "labfire_sim_msl_embedded.h"
#include "sha256.h"

#include <labgl/labgl_image.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <vector>

namespace fs = std::filesystem;

namespace labfire {

namespace {

inline Vec4 v4(float x, float y, float z, float w) { return Vec4{x, y, z, w}; }

Vec3 normalize3(const Vec3& v)
{
    const float l = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
    if (l < 1e-8f) return Vec3{0.0f, 0.0f, 1.0f};
    return Vec3{v.x / l, v.y / l, v.z / l};
}

Vec3 sub3(const Vec3& a, const Vec3& b) { return Vec3{a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec3 cross3(const Vec3& a, const Vec3& b)
{
    return Vec3{a.y * b.z - a.z * b.y,
                a.z * b.x - a.x * b.z,
                a.x * b.y - a.y * b.x};
}

VolumeBlock packViewParams(const Config& cfg, int w, int h)
{
    const WorldConstants& wc = worldConstants();
    const LookParams& lk = cfg.look;
    // Three-quarter validation view framing the whole simulation box from the
    // mouth side toward the rock; no scene geometry/depth is involved.
    const Vec3 eye{-2.0f, 4.5f, 17.5f};
    const Vec3 target{0.5f, 3.0f, 0.0f};
    const Vec3 fwd = normalize3(sub3(target, eye));
    const Vec3 right = normalize3(cross3(fwd, Vec3{0.0f, 1.0f, 0.0f}));
    const Vec3 up = cross3(right, fwd);
    const double fovY = 45.0 * 3.14159265358979323846 / 180.0;
    const float tanY = (float)std::tan(fovY * 0.5);
    const float tanX = tanY * (float)w / (float)h;
    const int steps = std::max(4, cfg.preset.steps);

    VolumeBlock b{};
    b.v[0] = v4(eye.x, eye.y, eye.z, 0.1f);                 // eye + near
    b.v[1] = v4(right.x * tanX, right.y * tanX, right.z * tanX, 900.0f);
    b.v[2] = v4(up.x * tanY, up.y * tanY, up.z * tanY, 0.0f); // frame%64 = 0
    b.v[3] = v4(fwd.x, fwd.y, fwd.z, (float)steps);
    b.v[4] = v4(wc.boxMin.x, wc.boxMin.y, wc.boxMin.z, wc.lutTmax);
    b.v[5] = v4(wc.boxSize.x, wc.boxSize.y, wc.boxSize.z, 0.0f); // rt_strength=0
    b.v[6] = v4(lk.thickness, lk.edge, lk.flame_body, lk.emit_gain);
    b.v[7] = v4(lk.front_boost, lk.smoke_albedo, lk.relief, lk.fire_on_smoke);
    b.v[8] = v4(lk.far_on_smoke, lk.moon_on_smoke, lk.hold_hue, lk.history);
    b.v[9] = v4(wc.moonDir.x, wc.moonDir.y, wc.moonDir.z, 0.0f);
    b.v[10] = v4(cfg.post.haze, cfg.post.vignette, cfg.post.grain, 0.0f);
    b.v[11] = v4((float)w, (float)h, (float)w, (float)h);
    b.v[12] = v4(cfg.lens.chroma, cfg.lens.streak, cfg.lens.soot_tint,
                 cfg.lens.phase_g);
    return b;
}

inline float aces(float x)
{
    const float t = x * (2.51f * x + 0.03f);
    const float u = x * (2.43f * x + 0.59f) + 0.14f;
    return std::clamp(t / u, 0.0f, 1.0f);
}

inline unsigned char toByte(float linear)
{
    const float c = aces(std::max(linear, 0.0f));
    const float g = std::pow(c, 1.0f / 2.2f);
    return (unsigned char)std::lround(std::clamp(g, 0.0f, 1.0f) * 255.0f);
}

} // namespace

bool renderSimView(GpuContext& gpu, FireSim& sim, NoiseLut& noise,
                   const Config& cfg, const char* path, std::string* outLine,
                   std::string* error)
{
    if (!path || !*path) {
        if (error) *error = "sim-view path is empty";
        return false;
    }
    if (!sim.ready()) {
        if (error) *error = "sim-view requires a ready simulation";
        return false;
    }
    if (!noise.noise.valid() || !noise.lut.valid()) {
        if (error) *error = "sim-view requires noise and LUT fields";
        return false;
    }

    const int W = kSimViewWidth;
    const int H = kSimViewHeight;
    std::string err;
    std::string msl = "#include <metal_stdlib>\nusing namespace metal;\n\n";
    msl += sim_msl::kVolumeCommonMsl;
    msl += "\n";
    msl += sim_msl::kSimViewMarchMsl;

    KernelSpec spec;
    spec.name = "labfire_sim_view_march";
    spec.msl = msl;
    spec.paramBlockBytes = (int)sizeof(VolumeBlock);
    spec.bindings = {
        requireSampler(1, 1), requireSampler(2, 2), requireSampler(3, 3),
        requireSampler(4, 4), requireSampler(5, 5), requireImage(6),
    };
    Kernel kernel = gpu.createKernel(spec, &err);
    if (!kernel.valid()) {
        if (error) *error = "sim_view_march kernel: " + (err.empty() ? kernel.lastError : err);
        return false;
    }
    Field3D outField = gpu.createField3D("sim_view_out", W, H, 1, GL_RGBA32F,
                                         LGL_TEX3D_USAGE_DEFAULT, &err);
    if (!outField.valid()) {
        gpu.destroyKernel(kernel);
        if (error) *error = "sim_view output field: " + err;
        return false;
    }

    const VolumeBlock block = packViewParams(cfg, W, H);
    bool dispatched = false;
    {
        Pass p(gpu, kernel);
        p.label("march");
        p.params(block)
            .sampler(1, sim.gas(0), 1)
            .sampler(2, sim.light(0), 2)
            .sampler(3, sim.lightFar(0), 3)
            .sampler(4, sim.moon(), 4)
            .sampler(5, noise.lut, 5)
            .image(6, outField);
        p.threadgroup(8, 8, 1);
        std::string de;
        dispatched = p.dispatchForGrid(W, H, 1, &de);
        if (!dispatched && error) *error = "sim_view_march dispatch: " + de;
    }

    std::vector<float> hdr;
    bool readOk = false;
    if (dispatched) {
        hdr.assign((size_t)W * (size_t)H * 4u, 0.0f);
        GpuContext::SyncScope sync(gpu);
        readOk = gpu.readFieldSync(outField, hdr.data(), hdr.size() * sizeof(float),
                                   GL_RGBA, GL_FLOAT, &err);
        if (!readOk && error) *error = "sim_view readback: " + err;
    }
    gpu.finishOfflineWork();
    gpu.destroyKernel(kernel);
    gpu.destroyField3D(outField);
    if (!dispatched || !readOk) return false;

    std::vector<unsigned char> rgba((size_t)W * (size_t)H * 4u, 0);
    const float bg[3] = {0.004f, 0.005f, 0.008f};
    unsigned long long nonBlack = 0;
    float maxChannel = 0.0f;
    for (size_t i = 0; i < (size_t)W * (size_t)H; ++i) {
        const float* v = &hdr[i * 4u];
        const float trans = std::clamp(v[3], 0.0f, 1.0f);
        for (int c = 0; c < 3; ++c) {
            const float val = bg[c] * trans + v[c];
            maxChannel = std::max(maxChannel, val);
            const unsigned char b = toByte(val);
            rgba[i * 4u + (size_t)c] = b;
            if (b > 2) ++nonBlack;
        }
        rgba[i * 4u + 3u] = 255;
    }

    const fs::path outPath(path);
    std::error_code ec;
    if (outPath.has_parent_path()) {
        fs::create_directories(outPath.parent_path(), ec);
        if (ec) {
            if (error) *error = "cannot create directory '" + outPath.parent_path().string() + "': " + ec.message();
            return false;
        }
    }
    if (!labgl_writeImagePNG(path, W, H, rgba.data())) {
        if (error) *error = std::string("failed to write PNG '") + path + "'";
        return false;
    }
    const std::string fileHash = sha256File(path, &err);
    if (fileHash.empty()) {
        if (error) *error = "cannot hash sim-view PNG: " + err;
        return false;
    }
    const std::string pixelHash = sha256Hex(rgba.data(), rgba.size());
    char line[512];
    std::snprintf(line, sizeof line,
                  "SIMVIEW path=%s w=%d h=%d steps=%d file_sha256=%s pixels_sha256=%s "
                  "nonblack=%llu max_hdr=%.4f sim_t=%.3f frame=%llu preset=%s",
                  path, W, H, std::max(4, cfg.preset.steps), fileHash.c_str(),
                  pixelHash.c_str(), nonBlack, maxChannel, sim.simTime(),
                  (unsigned long long)sim.frame(), cfg.preset.name);
    if (outLine) *outLine = line;
    if (error) error->clear();
    return true;
}

} // namespace labfire

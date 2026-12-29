#include "sim.h"

#include "labfire_sim_msl_embedded.h"

#include <labgl/labgl_dispatch.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

namespace labfire {

namespace {

std::string composeMsl(const char* defines, const char* body)
{
    std::string out;
    out.reserve(4096);
    out += "#include <metal_stdlib>\nusing namespace metal;\n\n";
    if (defines && *defines) {
        out += defines;
        out += "\n";
    }
    out += sim_msl::kSimCommonMsl;
    out += "\n";
    out += body;
    return out;
}

std::vector<BindingRequirement> bindingsGasForward()
{
    return {requireSampler(1, 1), requireSampler(2, 2), requireSampler(3, 3),
            requireSampler(4, 4), requireImage(5)};
}

std::vector<BindingRequirement> bindingsGasCorrect()
{
    return {requireSampler(1, 1), requireSampler(2, 2), requireSampler(3, 3),
            requireSampler(4, 4), requireSampler(5, 5), requireImage(6)};
}

std::vector<BindingRequirement> bindingsMacAdvect()
{
    return {requireSampler(1, 1), requireImage(2)};
}

std::vector<BindingRequirement> bindingsMacCenter()
{
    return {requireSampler(0, 0), requireImage(1)};
}

std::vector<BindingRequirement> bindingsMacToFaces()
{
    return {requireSampler(1, 1), requireSampler(2, 2), requireSampler(3, 3),
            requireSampler(4, 4), requireImage(5)};
}

std::vector<BindingRequirement> bindingsVelSources()
{
    return {requireSampler(1, 1), requireSampler(2, 2), requireSampler(3, 3),
            requireSampler(4, 4), requireImage(5)};
}

std::vector<BindingRequirement> bindingsVelCurl()
{
    return {requireSampler(1, 1), requireImage(2)};
}

std::vector<BindingRequirement> bindingsVelConfine()
{
    return {requireSampler(1, 1), requireSampler(2, 2), requireSampler(3, 3),
            requireSampler(4, 4), requireImage(5)};
}

std::vector<BindingRequirement> bindingsVelAdvect()
{
    return {requireSampler(1, 1), requireImage(2)};
}

std::vector<BindingRequirement> bindingsGasSources()
{
    return {requireSampler(1, 1), requireSampler(2, 2), requireSampler(3, 3),
            requireSampler(4, 4), requireSampler(5, 5), requireImage(6)};
}

std::vector<BindingRequirement> bindingsDivergence()
{
    return {requireSampler(1, 1), requireSampler(2, 2), requireSampler(3, 3),
            requireImage(4), requireImage(5)};
}

std::vector<BindingRequirement> bindingsJacobi()
{
    return {requireSampler(1, 1), requireSampler(2, 2), requireImage(3)};
}

std::vector<BindingRequirement> bindingsProject()
{
    return {requireSampler(1, 1), requireSampler(2, 2), requireSampler(3, 3),
            requireImage(4)};
}

std::vector<BindingRequirement> bindingsDiag()
{
    return {requireSampler(1, 1), requireSampler(2, 2), requireSampler(3, 3),
            requireSsbo(4)};
}

std::vector<BindingRequirement> bindingsLightMoon()
{
    return {requireSampler(1, 1), requireImage(2)};
}

std::vector<BindingRequirement> bindingsLightGather()
{
    return {requireSampler(1, 1), requireSampler(2, 2), requireSampler(3, 3),
            requireSampler(4, 4), requireImage(5)};
}

std::vector<BindingRequirement> bindingsLightPair()
{
    return {requireSampler(0, 0), requireSampler(1, 1), requireImage(2)};
}

bool readAuto(GpuContext& gpu, Field3D& field, std::vector<float>& out, std::string* error)
{
    size_t channels = 4;
    GLenum fmt = GL_RGBA;
    if (field.format == GL_R32F) {
        channels = 1;
        fmt = GL_RED;
    } else if (field.format == GL_RG32F) {
        channels = 2;
        fmt = GL_RG;
    } else if (field.format == GL_RGBA16F || field.format == GL_RGBA32F ||
               field.format == GL_RGBA8 || field.format == GL_R8 ||
               field.format == GL_RG8) {
        channels = 4;
        fmt = GL_RGBA;
    }
    const size_t count = (size_t)field.width * (size_t)field.height *
                         (size_t)field.depth * channels;
    out.assign(count, 0.0f);
    return gpu.readFieldSync(field, out.data(), out.size() * sizeof(float), fmt,
                             GL_FLOAT, error);
}

bool readRGBA(GpuContext& gpu, Field3D& field, std::vector<float>& out, std::string* error)
{
    if (field.format == GL_R32F || field.format == GL_RG32F)
        return readAuto(gpu, field, out, error);
    return readAuto(gpu, field, out, error);
}

inline size_t texelIndex(int W, int H, int x, int y, int z)
{
    return (((size_t)z * (size_t)H + (size_t)y) * (size_t)W + (size_t)x) * 4u;
}

struct GasStats {
    double mass = 0.0;
    double cx = 0.0, cy = 0.0, cz = 0.0;
    float vmin = 1.0e30f;
    float vmax = -1.0e30f;
    float rmax = 0.0f;
    bool finite = true;
    bool nonneg = true;
    uint64_t hash = 0;
};

GasStats computeGasStats(const std::vector<float>& v, int W, int H, int D,
                         const Vec3& bmin, const Vec3& bsize)
{
    GasStats s;
    double mx = 0.0, my = 0.0, mz = 0.0;
    for (int z = 0; z < D; ++z) {
        const double wz = bmin.z + ((double)z + 0.5) / (double)D * bsize.z;
        for (int y = 0; y < H; ++y) {
            const double wy = bmin.y + ((double)y + 0.5) / (double)H * bsize.y;
            for (int x = 0; x < W; ++x) {
                const double wx = bmin.x + ((double)x + 0.5) / (double)W * bsize.x;
                const size_t i = texelIndex(W, H, x, y, z);
                for (int c = 0; c < 4; ++c) {
                    const float f = v[i + (size_t)c];
                    if (!std::isfinite(f)) s.finite = false;
                    s.vmin = std::min(s.vmin, f);
                    s.vmax = std::max(s.vmax, f);
                    if (f < -1.0e-4f) s.nonneg = false;
                }
                const double d = (double)v[i];
                if (d < 0.0) s.nonneg = false;
                s.mass += d;
                mx += d * wx;
                my += d * wy;
                mz += d * wz;
                s.rmax = std::max(s.rmax, v[i]);
            }
        }
    }
    if (s.mass > 1.0e-12) {
        s.cx = mx / s.mass;
        s.cy = my / s.mass;
        s.cz = mz / s.mass;
    }
    s.hash = fnv1a64(v.data(), v.size() * sizeof(float));
    return s;
}

inline Vec4 makeVec4(float x, float y, float z, float w)
{
    return Vec4{x, y, z, w};
}

// Small test fixture configuration: 32x16x16 grid (half 16x8x8, quarter
// 8x4x4, eighth 4x2x2) matching the reference integer division rule.
Config makeTestConfig(bool macCormack = true, const char* solver = "mac",
                      const char* gasVel = "centro")
{
    Config cfg;
    Options opts;
    opts.preset = "low";
    opts.solver = solver;
    opts.gasVelocity = gasVel;
    opts.macCormack = macCormack;
    cfg.build(opts);
    cfg.preset.name = "test";
    cfg.preset.grid[0] = 32;
    cfg.preset.grid[1] = 16;
    cfg.preset.grid[2] = 16;
    cfg.preset.half[0] = 16;
    cfg.preset.half[1] = 8;
    cfg.preset.half[2] = 8;
    cfg.preset.quarter[0] = 8;
    cfg.preset.quarter[1] = 4;
    cfg.preset.quarter[2] = 4;
    cfg.preset.eighth[0] = 4;
    cfg.preset.eighth[1] = 2;
    cfg.preset.eighth[2] = 2;
    cfg.preset.cells = 32 * 16 * 16;
    cfg.preset.mac = macCormack;
    cfg.preset.solver = solver;
    cfg.preset.gasVelocity = gasVel;
    return cfg;
}

// Test seed kernels (authored MSL, test-only; not part of the sim pass chain).
const char* kSeedFillMsl = R"MSL(
#include <metal_stdlib>
using namespace metal;
struct Blk { float4 v[17]; };
kernel void compute_main(constant Blk& P [[buffer(1)]],
                         texture3d<float, access::write> dst [[texture(0)]],
                         uint3 gid [[thread_position_in_grid]])
{
    uint3 N = uint3(dst.get_width(), dst.get_height(), dst.get_depth());
    if (any(gid >= N)) return;
    dst.write(P.v[0], gid);
}
)MSL";

const char* kSeedFarMsl = R"MSL(
#include <metal_stdlib>
using namespace metal;
struct Blk { float4 v[17]; };
kernel void compute_main(constant Blk& P [[buffer(1)]],
                         texture3d<float, access::write> dst [[texture(0)]],
                         uint3 gid [[thread_position_in_grid]])
{
    uint3 N = uint3(dst.get_width(), dst.get_height(), dst.get_depth());
    if (any(gid >= N)) return;
    float3 uvw = (float3(gid) + 0.5) / float3(N);
    float thresh = P.v[0].x;
    float a = (thresh <= 0.0 || uvw.x < thresh) ? 1.0 : 0.0;
    dst.write(float4(0.0, 0.0, 0.0, a), gid);
}
)MSL";

const char* kSeedGasBlobMsl = R"MSL(
#include <metal_stdlib>
using namespace metal;
kernel void compute_main(texture3d<float, access::write> dst [[texture(0)]],
                         uint3 gid [[thread_position_in_grid]])
{
    uint3 N = uint3(dst.get_width(), dst.get_height(), dst.get_depth());
    if (any(gid >= N)) return;
    float3 uvw = (float3(gid) + 0.5) / float3(N);
    float3 w = uvw * float3(16.0, 8.0, 8.0) + float3(-6.0, 0.0, -4.0);
    float3 d = w - float3(-2.0, 4.0, 0.0);
    float dens = exp(-dot(d, d) / (2.0 * 1.0 * 1.0));
    dst.write(float4(dens, dens * 0.5, 0.0, 0.0), gid);
}
)MSL";

const char* kSeedShearMsl = R"MSL(
#include <metal_stdlib>
using namespace metal;
kernel void compute_main(texture3d<float, access::write> dst [[texture(0)]],
                         uint3 gid [[thread_position_in_grid]])
{
    uint3 N = uint3(dst.get_width(), dst.get_height(), dst.get_depth());
    if (any(gid >= N)) return;
    float3 uvw = (float3(gid) + 0.5) / float3(N);
    float3 w = uvw * float3(16.0, 8.0, 8.0) + float3(-6.0, 0.0, -4.0);
    float u = 1.0 * (w.y - 4.0);
    float v = 3.0 * (w.x - 2.0);
    float ww = 0.5 * w.z;
    dst.write(float4(u, v, ww, 0.0), gid);
}
)MSL";

const char* kSeedVortexMsl = R"MSL(
#include <metal_stdlib>
using namespace metal;
kernel void compute_main(texture3d<float, access::write> dst [[texture(0)]],
                         uint3 gid [[thread_position_in_grid]])
{
    uint3 N = uint3(dst.get_width(), dst.get_height(), dst.get_depth());
    if (any(gid >= N)) return;
    float3 uvw = (float3(gid) + 0.5) / float3(N);
    float3 w = uvw * float3(16.0, 8.0, 8.0) + float3(-6.0, 0.0, -4.0);
    float3 d = w - float3(2.0, 4.0, 0.0);
    float sigma = 2.2;
    float env = exp(-dot(d.xy, d.xy) / (2.0 * sigma * sigma));
    float omega = 1.5;
    float vx = -omega * d.y * env;
    float vy = omega * d.x * env;
    dst.write(float4(vx, vy, 0.0, 0.0), gid);
}
)MSL";

const char* kSeedHotBlobMsl = R"MSL(
#include <metal_stdlib>
using namespace metal;
kernel void compute_main(texture3d<float, access::write> dst [[texture(0)]],
                         uint3 gid [[thread_position_in_grid]])
{
    uint3 N = uint3(dst.get_width(), dst.get_height(), dst.get_depth());
    if (any(gid >= N)) return;
    float3 uvw = (float3(gid) + 0.5) / float3(N);
    float3 w = uvw * float3(16.0, 8.0, 8.0) + float3(-6.0, 0.0, -4.0);
    float3 d = w - float3(-2.0, 4.0, 0.0);
    float dens = exp(-dot(d, d) / (2.0 * 1.1 * 1.1));
    dst.write(float4(dens * 0.8, dens * 1.2, 0.0, 0.0), gid);
}
)MSL";

const char* kSeedMacDivMsl = R"MSL(
#include <metal_stdlib>
using namespace metal;
kernel void compute_main(texture3d<float, access::write> dst [[texture(0)]],
                         uint3 gid [[thread_position_in_grid]])
{
    uint3 N = uint3(dst.get_width(), dst.get_height(), dst.get_depth());
    if (any(gid >= N)) return;
    float3 n = float3(N);
    float3 bmin = float3(-6.0, 0.0, -4.0);
    float3 bsize = float3(16.0, 8.0, 8.0);
    // Face positions: texture texel coordinates sit on cell faces (x-, y-, z-).
    float3 wf = float3(gid) / n * bsize + bmin;
    float a = 0.35;
    float3 c = float3(2.0, 4.0, 0.0);
    dst.write(float4(a * (wf.x - c.x), a * (wf.y - c.y),
                     a * (wf.z - c.z), 0.0), gid);
}
)MSL";

const char* kSeedColDivMsl = R"MSL(
#include <metal_stdlib>
using namespace metal;
kernel void compute_main(texture3d<float, access::write> dst [[texture(0)]],
                         uint3 gid [[thread_position_in_grid]])
{
    uint3 N = uint3(dst.get_width(), dst.get_height(), dst.get_depth());
    if (any(gid >= N)) return;
    float3 n = float3(N);
    float3 bmin = float3(-6.0, 0.0, -4.0);
    float3 bsize = float3(16.0, 8.0, 8.0);
    float3 w = (float3(gid) + 0.5) / n * bsize + bmin;
    float a = 0.35;
    float3 c = float3(2.0, 4.0, 0.0);
    dst.write(float4(a * (w.x - c.x), a * (w.y - c.y),
                     a * (w.z - c.z), 0.0), gid);
}
)MSL";

const char* kSeedBodySphereMsl = R"MSL(
#include <metal_stdlib>
using namespace metal;
kernel void compute_main(texture3d<float, access::write> dst [[texture(0)]],
                         uint3 gid [[thread_position_in_grid]])
{
    uint3 N = uint3(dst.get_width(), dst.get_height(), dst.get_depth());
    if (any(gid >= N)) return;
    float3 uvw = (float3(gid) + 0.5) / float3(N);
    float3 w = uvw * float3(8.0, 8.0, 8.0) + float3(-2.0, 0.0, -4.0);
    float sd = length(w - float3(2.0, 4.0, 0.0)) - 1.5;
    // g = surface heat (0 here so the measure_body test cannot pass by
    // reading this channel), b = burning fraction (gas_sources pyrolysis).
    dst.write(float4(sd, 0.0, 0.8, 0.0), gid);
}
)MSL";

} // namespace

// ---------------------------------------------------------------------------
// FireSim
// ---------------------------------------------------------------------------

FireSim::FireSim() = default;

bool FireSim::createField(GpuContext& gpu, Field3D& field, const char* name,
                          int w, int h, int d, GLenum format, bool linear,
                          bool repeat, std::string* error)
{
    std::string err;
    field = gpu.createField3D(name, w, h, d, format, LGL_TEX3D_USAGE_DEFAULT, &err);
    if (!field.valid()) {
        if (error) *error = err;
        return false;
    }
    if (!gpu.setFieldSampler(field, repeat, linear, &err)) {
        if (error) *error = err;
        return false;
    }
    if (!gpu.clearField3D(field, &err)) {
        if (error) *error = err;
        return false;
    }
    return true;
}

bool FireSim::createKernel(GpuContext& gpu, Kernel& kernel, const char* name,
                           const char* defines, const char* body, int paramBytes,
                           const std::vector<BindingRequirement>& bindings,
                           std::string* error)
{
    KernelSpec spec;
    spec.name = name;
    spec.msl = composeMsl(defines, body);
    spec.paramBlockBytes = paramBytes;
    spec.bindings = bindings;
    std::string err;
    kernel = gpu.createKernel(spec, &err);
    if (!kernel.valid()) {
        if (error) *error = std::string("Simulation kernel '") + name + "': " +
                            (err.empty() ? kernel.lastError : err);
        return false;
    }
    return true;
}

bool FireSim::init(GpuContext& gpu, const Config& cfg, NoiseLut& noise,
                   std::string* error)
{
    destroy(gpu);
    if (!gpu.computeAvailable()) {
        if (error) *error = "simulation requires a compute backend";
        return false;
    }
    if (!noise.noise.valid()) {
        if (error) *error = "simulation requires the generated noise texture";
        return false;
    }
    gpu_ = &gpu;
    noise_ = &noise;
    {
        const WorldConstants& wc = worldConstants();
        mouthPos_ = wc.mouthPos;
        jetDir_ = wc.jetDir;
    }
    for (int i = 0; i < 3; ++i) {
        grid_[i] = std::max(1, cfg.preset.grid[i]);
        half_[i] = std::max(1, grid_[i] / 2);
        quarter_[i] = std::max(1, grid_[i] / 4);
        eighth_[i] = std::max(1, grid_[i] / 8);
    }

    std::string err;
    auto createFieldSet = [&]() -> bool {
        const int gw = grid_[0], gh = grid_[1], gd = grid_[2];
        const int hw = half_[0], hh = half_[1], hd = half_[2];
        const int qw = quarter_[0], qh = quarter_[1], qd = quarter_[2];
        const int ew = eighth_[0], eh = eighth_[1], ed = eighth_[2];
        if (!createField(gpu, gas_[0], "gasA", gw, gh, gd, GL_RGBA16F, true, false, &err)) return false;
        if (!createField(gpu, gas_[1], "gasB", gw, gh, gd, GL_RGBA16F, true, false, &err)) return false;
        if (!createField(gpu, gasTmp_, "gasTmp", gw, gh, gd, GL_RGBA16F, true, false, &err)) return false;
        for (int i = 0; i < 3; ++i) {
            const char* vn[3] = {"velA", "velB", "velC"};
            const char* cn[3] = {"centerA", "centerB", "centerC"};
            if (!createField(gpu, vel_[i], vn[i], hw, hh, hd, GL_RGBA16F, true, false, &err)) return false;
            if (!createField(gpu, centered_[i], cn[i], hw, hh, hd, GL_RGBA16F, true, false, &err)) return false;
        }
        if (!createField(gpu, prs_[0], "prsA", hw, hh, hd, GL_R32F, false, false, &err)) return false;
        if (!createField(gpu, prs_[1], "prsB", hw, hh, hd, GL_R32F, false, false, &err)) return false;
        if (!createField(gpu, rhs_, "rhs", hw, hh, hd, GL_RG32F, false, false, &err)) return false;
        if (!createField(gpu, curl_, "curl", hw, hh, hd, GL_RGBA16F, true, false, &err)) return false;
        if (!createField(gpu, moon_, "moonT", hw, hh, hd, GL_RGBA16F, true, false, &err)) return false;
        if (!createField(gpu, light_[0], "lightA", qw, qh, qd, GL_RGBA16F, true, false, &err)) return false;
        if (!createField(gpu, light_[1], "lightB", qw, qh, qd, GL_RGBA16F, true, false, &err)) return false;
        if (!createField(gpu, lightSrc_, "lightSrc", qw, qh, qd, GL_RGBA16F, true, false, &err)) return false;
        if (!createField(gpu, lightFar_[0], "farA", ew, eh, ed, GL_RGBA16F, true, false, &err)) return false;
        if (!createField(gpu, lightFar_[1], "farB", ew, eh, ed, GL_RGBA16F, true, false, &err)) return false;
        if (!createField(gpu, vis_[0], "visA", qw, qh, qd, GL_RGBA16F, true, false, &err)) return false;
        if (!createField(gpu, vis_[1], "visB", qw, qh, qd, GL_RGBA16F, true, false, &err)) return false;
        if (!createField(gpu, bodyTex_, "body", kBodyRes, kBodyRes, kBodyRes,
                         GL_RGBA16F, true, false, &err)) return false;
        return true;
    };
    auto createKernelSet = [&]() -> bool {
        const char* gasC = "#define USE_NOISE\n#define USE_GAS_BACK";
        const char* gasF = "#define USE_NOISE\n#define USE_GAS_BACK\n#define MAC";
        if (!createKernel(gpu, kGasForwardCenter_, "labfire_gas_forward", gasC,
                          sim_msl::kGasForwardMsl, (int)sizeof(SimBlock),
                          bindingsGasForward(), &err)) return false;
        if (!createKernel(gpu, kGasCorrectCenter_, "labfire_gas_correct", gasC,
                          sim_msl::kGasCorrectMsl, (int)sizeof(SimBlock),
                          bindingsGasCorrect(), &err)) return false;
        if (!createKernel(gpu, kGasForwardFaces_, "labfire_gas_forward_faces", gasF,
                          sim_msl::kGasForwardMsl, (int)sizeof(SimBlock),
                          bindingsGasForward(), &err)) return false;
        if (!createKernel(gpu, kGasCorrectFaces_, "labfire_gas_correct_faces", gasF,
                          sim_msl::kGasCorrectMsl, (int)sizeof(SimBlock),
                          bindingsGasCorrect(), &err)) return false;
        if (!createKernel(gpu, kMacAdvect_, "labfire_mac_advect", "#define MAC",
                          sim_msl::kMacAdvectMsl, (int)sizeof(SimBlock),
                          bindingsMacAdvect(), &err)) return false;
        if (!createKernel(gpu, kMacCenter_, "labfire_mac_center", nullptr,
                          sim_msl::kMacCenterMsl, 0, bindingsMacCenter(), &err)) return false;
        if (!createKernel(gpu, kMacToFaces_, "labfire_mac_to_faces", "#define USE_BODY",
                          sim_msl::kMacToFacesMsl, (int)sizeof(SimBlock),
                          bindingsMacToFaces(), &err)) return false;
        if (!createKernel(gpu, kVelAdvect_, "labfire_vel_advect", nullptr,
                          sim_msl::kVelAdvectMsl, (int)sizeof(SimBlock),
                          bindingsVelAdvect(), &err)) return false;
        if (!createKernel(gpu, kVelSources_, "labfire_vel_sources",
                          "#define USE_NOISE\n#define USE_BODY\n#define USE_BEAM",
                          sim_msl::kVelSourcesMsl, (int)sizeof(SimBlock),
                          bindingsVelSources(), &err)) return false;
        if (!createKernel(gpu, kVelCurl_, "labfire_vel_curl", nullptr,
                          sim_msl::kVelCurlMsl, (int)sizeof(SimBlock),
                          bindingsVelCurl(), &err)) return false;
        if (!createKernel(gpu, kVelConfine_, "labfire_vel_confine", "#define USE_NOISE",
                          sim_msl::kVelConfineMsl, (int)sizeof(SimBlock),
                          bindingsVelConfine(), &err)) return false;
        const char* gasSrcC = "#define USE_NOISE\n#define USE_BODY\n#define USE_BEAM";
        const char* gasSrcF = "#define USE_NOISE\n#define USE_BODY\n#define USE_BEAM\n#define MAC";
        if (!createKernel(gpu, kGasSourcesCenter_, "labfire_gas_sources", gasSrcC,
                          sim_msl::kGasSourcesMsl, (int)sizeof(SimBlock),
                          bindingsGasSources(), &err)) return false;
        if (!createKernel(gpu, kGasSourcesFaces_, "labfire_gas_sources_faces", gasSrcF,
                          sim_msl::kGasSourcesMsl, (int)sizeof(SimBlock),
                          bindingsGasSources(), &err)) return false;
        if (!createKernel(gpu, kMacDivergence_, "labfire_mac_divergence", "#define USE_BODY",
                          sim_msl::kMacDivergenceMsl, (int)sizeof(SimBlock),
                          bindingsDivergence(), &err)) return false;
        if (!createKernel(gpu, kVelDivergence_, "labfire_vel_divergence", "#define USE_BODY",
                          sim_msl::kVelDivergenceMsl, (int)sizeof(SimBlock),
                          bindingsDivergence(), &err)) return false;
        if (!createKernel(gpu, kVelJacobiMac_, "labfire_vel_jacobi_mac", "#define MAC",
                          sim_msl::kVelJacobiMsl, (int)sizeof(SimBlock),
                          bindingsJacobi(), &err)) return false;
        if (!createKernel(gpu, kVelJacobiCol_, "labfire_vel_jacobi", nullptr,
                          sim_msl::kVelJacobiMsl, (int)sizeof(SimBlock),
                          bindingsJacobi(), &err)) return false;
        if (!createKernel(gpu, kMacProject_, "labfire_mac_project", nullptr,
                          sim_msl::kMacProjectMsl, (int)sizeof(SimBlock),
                          bindingsProject(), &err)) return false;
        if (!createKernel(gpu, kVelProject_, "labfire_vel_project", nullptr,
                          sim_msl::kVelProjectMsl, (int)sizeof(SimBlock),
                          bindingsProject(), &err)) return false;
        if (!createKernel(gpu, kDiagDivergenceMac_, "labfire_diag_divergence_mac",
                          "#define MAC", sim_msl::kDiagDivergenceMsl,
                          (int)sizeof(SimBlock), bindingsDiag(), &err)) return false;
        if (!createKernel(gpu, kDiagDivergenceCol_, "labfire_diag_divergence",
                          nullptr, sim_msl::kDiagDivergenceMsl,
                          (int)sizeof(SimBlock), bindingsDiag(), &err)) return false;
        if (!createKernel(gpu, kLightMoon_, "labfire_light_moon", nullptr,
                          sim_msl::kLightMoonMsl, (int)sizeof(SimBlock),
                          bindingsLightMoon(), &err)) return false;
        if (!createKernel(gpu, kLightGather_, "labfire_light_gather",
                          "#define USE_NOISE\n#define USE_BODY\n#define USE_BEAM\n#define USE_LUT",
                          sim_msl::kLightGatherMsl, (int)sizeof(SimBlock),
                          bindingsLightGather(), &err)) return false;
        if (!createKernel(gpu, kLightDiffuse_, "labfire_light_diffuse", nullptr,
                          sim_msl::kLightDiffuseMsl, 0, bindingsLightPair(), &err)) return false;
        if (!createKernel(gpu, kLightFar_, "labfire_light_far", nullptr,
                          sim_msl::kLightFarMsl, 0, bindingsLightPair(), &err)) return false;
        return true;
    };
    if (!createFieldSet() || !createKernelSet()) {
        destroy(gpu);
        if (error) *error = err;
        return false;
    }
    diagBuf_ = gpu.createBuffer("diag_divergence", 64u * 16u,
                                GpuContext::kDefaultBufferUsage, &err);
    if (!diagBuf_.valid()) {
        destroy(gpu);
        if (error) *error = err;
        return false;
    }
    ready_ = true;
    frame_ = 0;
    time_ = 0.0;
    if (error) error->clear();
    return true;
}

void FireSim::destroy(GpuContext& gpu)
{
    Kernel* kernels[] = {
        &kGasForwardCenter_, &kGasCorrectCenter_, &kGasForwardFaces_,
        &kGasCorrectFaces_, &kMacAdvect_, &kMacCenter_, &kMacToFaces_,
        &kVelAdvect_, &kVelSources_, &kVelCurl_, &kVelConfine_,
        &kGasSourcesCenter_, &kGasSourcesFaces_, &kMacDivergence_,
        &kVelDivergence_, &kVelJacobiMac_, &kVelJacobiCol_, &kMacProject_,
        &kVelProject_, &kDiagDivergenceMac_, &kDiagDivergenceCol_,
        &kLightMoon_, &kLightGather_, &kLightDiffuse_, &kLightFar_,
    };
    for (Kernel* k : kernels) {
        if (k->valid()) gpu.destroyKernel(*k);
    }
    if (diagBuf_.valid()) gpu.destroyBuffer(diagBuf_);
    Field3D* fields[] = {
        &gas_[0], &gas_[1], &gasTmp_, &vel_[0], &vel_[1], &vel_[2],
        &centered_[0], &centered_[1], &centered_[2], &prs_[0], &prs_[1],
        &rhs_, &curl_, &moon_, &light_[0], &light_[1], &lightSrc_,
        &lightFar_[0], &lightFar_[1], &vis_[0], &vis_[1], &bodyTex_,
    };
    for (Field3D* f : fields) {
        if (f->valid()) gpu.destroyField3D(*f);
    }
    {
        const WorldConstants& wc = worldConstants();
        mouthPos_ = wc.mouthPos;
        jetDir_ = wc.jetDir;
    }
    ready_ = false;
    gpu_ = nullptr;
    noise_ = nullptr;
}

SimBlock FireSim::packParams(const Config& cfg, double time) const
{
    const WorldConstants& wc = worldConstants();
    const SimParams& u = cfg.sim;
    SimBlock b{};
    b.v[0] = makeVec4(wc.boxMin.x, wc.boxMin.y, wc.boxMin.z, (float)kSimDt);
    b.v[1] = makeVec4(wc.boxSize.x, wc.boxSize.y, wc.boxSize.z, (float)time);
    b.v[2] = makeVec4(mouthPos_.x, mouthPos_.y, mouthPos_.z, wc.jetReach);
    b.v[3] = makeVec4(jetDir_.x, jetDir_.y, jetDir_.z, u.jet_speed);
    b.v[4] = makeVec4(u.jet_front, u.jet_tail, u.jet_r0, u.jet_r1);
    b.v[5] = makeVec4(u.impact, u.fuel_rich, u.burn_rate, u.heat);
    b.v[6] = makeVec4(u.soot_yield, u.expansion, u.cool, u.soot_fade);
    b.v[7] = makeVec4(u.buoyancy, u.weight, u.drag, u.wind);
    b.v[8] = makeVec4(u.push, u.confine, u.subgrid, u.viscosity);
    const Vec3 rockCenter = bodyObstacleActive_ ? bodyObstacleCenter_ : wc.rockCenter;
    const float rockRadius = bodyObstacleActive_ ? bodyObstacleRadius_ : u.rock_radius;
    const float rockSmoke = bodyObstacleActive_ ? bodyObstacleSmoke_ : u.rock_smoke;
    b.v[9] = makeVec4(u.turbulence, u.wrap * body_.wrapGain,
                      rockRadius, rockSmoke);
    b.v[10] = makeVec4(body_.min.x, body_.min.y, body_.min.z, wc.lutTmax);
    b.v[11] = makeVec4(body_.size.x, body_.size.y, body_.size.z, body_.margin);
    b.v[12] = makeVec4(rockCenter.x, rockCenter.y, rockCenter.z,
                       u.mouth_smoke * u.mouth_smoke_gain);
    b.v[13] = makeVec4(body_.bounce, body_.fuel, body_.soot,
                       body_.active ? 1.0f : 0.0f);
    b.v[14] = makeVec4(wc.moonDir.x, wc.moonDir.y, wc.moonDir.z, 0.0f);
    b.v[15] = makeVec4(wc.windDir.x, wc.windDir.y, wc.windDir.z, 0.0f);
    // tile_w = 0 (single dragon box), noise freq/rate/body scale from --set.
    b.v[16] = makeVec4(0.0f, u.noise_freq, u.noise_rate, u.body_scale);
    return b;
}

bool FireSim::runGasAdvectPasses(const Config& cfg, const SimBlock& params,
                                 bool macCormack, bool faces, std::string* error)
{
    if (!ready_) return true;
    GpuContext& gpu = *gpu_;
    Kernel& fwd = faces ? kGasForwardFaces_ : kGasForwardCenter_;
    Kernel& cor = faces ? kGasCorrectFaces_ : kGasCorrectCenter_;
    Field3D* velField = nullptr;
    if (faces) velField = &vel_[0];
    else if (cfg.preset.solver == "mac") velField = &centered_[0];
    else velField = &vel_[0];

    std::string err;
    if (macCormack) {
        {
            Pass p(gpu, fwd);
            p.label("gas");
            p.params(params)
                .sampler(1, lightFar_[0], 1)
                .sampler(2, gas_[0], 2)
                .sampler(3, *velField, 3)
                .sampler(4, noise_->noise, 4)
                .image(5, gasTmp_);
            if (!p.dispatchForGrid(grid_[0], grid_[1], grid_[2], &err)) {
                if (error) *error = "gas_forward: " + err;
                return false;
            }
        }
        {
            Pass p(gpu, cor);
            p.label("gas");
            p.params(params)
                .sampler(1, lightFar_[0], 1)
                .sampler(2, gas_[0], 2)
                .sampler(3, gasTmp_, 3)
                .sampler(4, *velField, 4)
                .sampler(5, noise_->noise, 5)
                .image(6, gas_[1]);
            if (!p.dispatchForGrid(grid_[0], grid_[1], grid_[2], &err)) {
                if (error) *error = "gas_correct: " + err;
                return false;
            }
        }
    } else {
        Pass p(gpu, fwd);
        p.label("gas");
        p.params(params)
            .sampler(1, lightFar_[0], 1)
            .sampler(2, gas_[0], 2)
            .sampler(3, *velField, 3)
            .sampler(4, noise_->noise, 4)
            .image(5, gas_[1]);
        if (!p.dispatchForGrid(grid_[0], grid_[1], grid_[2], &err)) {
            if (error) *error = "gas_forward (plain): " + err;
            return false;
        }
    }
    return true;
}

bool FireSim::runGasSourcesPass(const Config& cfg, const SimBlock& params,
                                bool faces, std::string* error)
{
    if (!ready_) return true;
    GpuContext& gpu = *gpu_;
    Field3D* velField = nullptr;
    if (faces) velField = &vel_[0];
    else if (cfg.preset.solver == "mac") velField = &centered_[0];
    else velField = &vel_[0];
    Kernel& src = faces ? kGasSourcesFaces_ : kGasSourcesCenter_;
    std::string err;
    Pass p(gpu, src);
    p.label("gas");
    p.params(params)
        .sampler(1, lightFar_[0], 1)
        .sampler(2, gas_[1], 2)
        .sampler(3, *velField, 3)
        .sampler(4, noise_->noise, 4)
        .sampler(5, bodyTex_, 5)
        .image(6, gas_[0]);
    if (!p.dispatchForGrid(grid_[0], grid_[1], grid_[2], &err)) {
        if (error) *error = "gas_sources: " + err;
        return false;
    }
    return true;
}

bool FireSim::runGasPasses(const Config& cfg, const SimBlock& params,
                           bool macCormack, bool faces, std::string* error)
{
    if (!ready_) return true;
    if (!runGasAdvectPasses(cfg, params, macCormack, faces, error)) return false;
    return runGasSourcesPass(cfg, params, faces, error);
}

bool FireSim::runGasAdvectOnly(const Config& cfg, const SimBlock& params,
                               bool macCormack, bool faces, std::string* error)
{
    if (!ready_) return true;
    if (!runGasAdvectPasses(cfg, params, macCormack, faces, error)) return false;
    // Test-only handoff: keep the advection result at index 0 for chained
    // transport steps without running gas_sources.
    std::swap(gas_[0], gas_[1]);
    gas_[0].name = "gasA";
    gas_[1].name = "gasB";
    return true;
}

bool FireSim::runVelocityPasses(const Config& cfg, const SimBlock& params,
                                std::string* error)
{
    if (!ready_) return true;
    GpuContext& gpu = *gpu_;
    std::string err;
    const int hw = half_[0], hh = half_[1], hd = half_[2];

    if (cfg.preset.solver == "mac") {
        {
            Pass p(gpu, kMacAdvect_);
            p.label("vel");
            p.params(params)
                .sampler(1, vel_[0], 1)
                .image(2, vel_[1]);
            if (!p.dispatchForGrid(hw, hh, hd, &err)) {
                if (error) *error = "mac_advect: " + err;
                return false;
            }
        }
        {
            Pass p(gpu, kMacCenter_);
            p.label("vel");
            p.sampler(0, vel_[1], 0).image(1, centered_[0]);
            if (!p.dispatchForGrid(hw, hh, hd, &err)) {
                if (error) *error = "mac_center (advected): " + err;
                return false;
            }
        }
        {
            Pass p(gpu, kVelSources_);
            p.label("vel");
            p.params(params)
                .sampler(1, centered_[0], 1)
                .sampler(2, gas_[0], 2)
                .sampler(3, noise_->noise, 3)
                .sampler(4, bodyTex_, 4)
                .image(5, centered_[1]);
            if (!p.dispatchForGrid(hw, hh, hd, &err)) {
                if (error) *error = "vel_sources: " + err;
                return false;
            }
        }
        {
            Pass p(gpu, kVelCurl_);
            p.label("vel");
            p.params(params)
                .sampler(1, centered_[1], 1)
                .image(2, curl_);
            if (!p.dispatchForGrid(hw, hh, hd, &err)) {
                if (error) *error = "vel_curl: " + err;
                return false;
            }
        }
        {
            Pass p(gpu, kVelConfine_);
            p.label("vel");
            p.params(params)
                .sampler(1, curl_, 1)
                .sampler(2, centered_[1], 2)
                .sampler(3, gas_[0], 3)
                .sampler(4, noise_->noise, 4)
                .image(5, centered_[2]);
            if (!p.dispatchForGrid(hw, hh, hd, &err)) {
                if (error) *error = "vel_confine: " + err;
                return false;
            }
        }
        {
            Pass p(gpu, kMacToFaces_);
            p.label("vel");
            p.params(params)
                .sampler(1, vel_[1], 1)
                .sampler(2, centered_[0], 2)
                .sampler(3, centered_[2], 3)
                .sampler(4, bodyTex_, 4)
                .image(5, vel_[2]);
            if (!p.dispatchForGrid(hw, hh, hd, &err)) {
                if (error) *error = "mac_to_faces: " + err;
                return false;
            }
        }
        {
            Pass p(gpu, kMacDivergence_);
            p.label("vel");
            p.params(params)
                .sampler(1, vel_[2], 1)
                .sampler(2, prs_[0], 2)
                .sampler(3, bodyTex_, 3)
                .image(4, prs_[1])
                .image(5, rhs_);
            if (!p.dispatchForGrid(hw, hh, hd, &err)) {
                if (error) *error = "mac_divergence: " + err;
                return false;
            }
        }
        if (!runJacobiIterations(params, cfg.preset.jacobi, true, error))
            return false;
        {
            Pass p(gpu, kMacProject_);
            p.label("vel");
            p.params(params)
                .sampler(1, prs_[0], 1)
                .sampler(2, rhs_, 2)
                .sampler(3, vel_[2], 3)
                .image(4, vel_[0]);
            if (!p.dispatchForGrid(hw, hh, hd, &err)) {
                if (error) *error = "mac_project: " + err;
                return false;
            }
        }
        {
            Pass p(gpu, kMacCenter_);
            p.label("vel");
            p.sampler(0, vel_[0], 0).image(1, centered_[0]);
            if (!p.dispatchForGrid(hw, hh, hd, &err)) {
                if (error) *error = "mac_center (final): " + err;
                return false;
            }
        }
    } else {
        {
            Pass p(gpu, kVelAdvect_);
            p.label("vel");
            p.params(params)
                .sampler(1, vel_[0], 1)
                .image(2, vel_[1]);
            if (!p.dispatchForGrid(hw, hh, hd, &err)) {
                if (error) *error = "vel_advect: " + err;
                return false;
            }
        }
        {
            Pass p(gpu, kVelSources_);
            p.label("vel");
            p.params(params)
                .sampler(1, vel_[1], 1)
                .sampler(2, gas_[0], 2)
                .sampler(3, noise_->noise, 3)
                .sampler(4, bodyTex_, 4)
                .image(5, vel_[0]);
            if (!p.dispatchForGrid(hw, hh, hd, &err)) {
                if (error) *error = "vel_sources (colocada): " + err;
                return false;
            }
        }
        {
            Pass p(gpu, kVelCurl_);
            p.label("vel");
            p.params(params)
                .sampler(1, vel_[0], 1)
                .image(2, curl_);
            if (!p.dispatchForGrid(hw, hh, hd, &err)) {
                if (error) *error = "vel_curl (colocada): " + err;
                return false;
            }
        }
        {
            Pass p(gpu, kVelConfine_);
            p.label("vel");
            p.params(params)
                .sampler(1, curl_, 1)
                .sampler(2, vel_[0], 2)
                .sampler(3, gas_[0], 3)
                .sampler(4, noise_->noise, 4)
                .image(5, vel_[1]);
            if (!p.dispatchForGrid(hw, hh, hd, &err)) {
                if (error) *error = "vel_confine (colocada): " + err;
                return false;
            }
        }
        {
            Pass p(gpu, kVelDivergence_);
            p.label("vel");
            p.params(params)
                .sampler(1, vel_[1], 1)
                .sampler(2, prs_[0], 2)
                .sampler(3, bodyTex_, 3)
                .image(4, prs_[1])
                .image(5, rhs_);
            if (!p.dispatchForGrid(hw, hh, hd, &err)) {
                if (error) *error = "vel_divergence: " + err;
                return false;
            }
        }
        if (!runJacobiIterations(params, cfg.preset.jacobi, false, error))
            return false;
        {
            Pass p(gpu, kVelProject_);
            p.label("vel");
            p.params(params)
                .sampler(1, prs_[0], 1)
                .sampler(2, rhs_, 2)
                .sampler(3, vel_[1], 3)
                .image(4, vel_[0]);
            if (!p.dispatchForGrid(hw, hh, hd, &err)) {
                if (error) *error = "vel_project: " + err;
                return false;
            }
        }
    }
    return true;
}

bool FireSim::runJacobiIterations(const SimBlock& params, int iterations,
                                  bool mac, std::string* error)
{
    GpuContext& gpu = *gpu_;
    const int hw = half_[0], hh = half_[1], hd = half_[2];
    Kernel& jac = mac ? kVelJacobiMac_ : kVelJacobiCol_;
    std::string err;
    auto runOdd = [&]() -> bool {
        Pass p(gpu, jac);
        p.label("vel");
        p.params(params)
            .sampler(1, prs_[1], 1)
            .sampler(2, rhs_, 2)
            .image(3, prs_[0]);
        return p.dispatchForGrid(hw, hh, hd, &err);
    };
    auto runEven = [&]() -> bool {
        Pass p(gpu, jac);
        p.label("vel");
        p.params(params)
            .sampler(1, prs_[0], 1)
            .sampler(2, rhs_, 2)
            .image(3, prs_[1]);
        return p.dispatchForGrid(hw, hh, hd, &err);
    };
    const int n = std::max(2, iterations & ~1);
    for (int i = 0; i < n; i += 2) {
        if (!runOdd()) {
            if (error) *error = "vel_jacobi (odd): " + err;
            return false;
        }
        if (!runEven()) {
            if (error) *error = "vel_jacobi (even): " + err;
            return false;
        }
    }
    // Contract: N/2 (odd, even) pairs followed by one final odd pass so the
    // chain ends on prs[0] (N+1 dispatches total).
    if (!runOdd()) {
        if (error) *error = "vel_jacobi (final odd): " + err;
        return false;
    }
    return true;
}

bool FireSim::measureDivergence(const Config& cfg, SimDiagnostics* out,
                                std::string* error)
{
    if (!out) return false;
    *out = SimDiagnostics{};
    if (!ready_) return false;
    GpuContext& gpu = *gpu_;
    const bool mac = cfg.preset.solver == "mac";
    const SimBlock params = packParams(cfg, time_);
    Kernel& diag = mac ? kDiagDivergenceMac_ : kDiagDivergenceCol_;
    std::string err;
    Pass p(gpu, diag);
    p.label("vel");
    p.params(params)
        .sampler(1, vel_[0], 1)
        .sampler(2, rhs_, 2)
        .sampler(3, prs_[0], 3)
        .ssbo(4, diagBuf_);
    p.threadgroup(64, 1, 1);
    if (!p.dispatch(1, 1, 1, &err)) {
        if (error) *error = "diag_divergence: " + err;
        return false;
    }
    float partial[64 * 4] = {};
    if (!gpu.readBufferSync(diagBuf_, partial, sizeof(partial), 0, &err)) {
        if (error) *error = "diag_divergence readback: " + err;
        return false;
    }
    double sb = 0.0, sa = 0.0, ss = 0.0, count = 0.0;
    bool finite = true;
    for (int i = 0; i < 64; ++i) {
        const float* f = partial + i * 4;
        for (int c = 0; c < 4; ++c)
            if (!std::isfinite(f[c])) finite = false;
        sb += f[0];
        sa += f[1];
        count += f[2];
        ss += f[3];
    }
    out->freeCells = (int)std::lround(count);
    out->iterations = cfg.preset.jacobi;
    out->finite = finite;
    if (count > 0.5) {
        out->divBefore = std::sqrt(sb / count);
        out->divAfter = std::sqrt(sa / count);
        out->jacobiResid = std::sqrt(ss / count);
    }
    return true;
}

bool FireSim::measureProbe(const Config& cfg, SimProbeData* out,
                           std::string* error)
{
    if (!out) return false;
    *out = SimProbeData{};
    if (!ready_) return false;
    GpuContext& gpu = *gpu_;
    std::string err;
    if (!measureDivergence(cfg, &out->diag, &err)) {
        if (error) *error = err;
        return false;
    }

    bool finite = out->diag.finite;
    uint64_t h = 14695981039346656037ull;
    auto hashBytes = [&](const std::vector<float>& v) {
        h = fnv1a64(v.data(), v.size() * sizeof(float), h);
    };
    auto readOne = [&](Field3D& f, std::vector<float>& v) -> bool {
        std::string e;
        if (!readAuto(gpu, f, v, &e)) {
            err = e;
            return false;
        }
        return true;
    };

    std::vector<float> v;

    // gas[0]: r soot, g temperature, b fuel, a burn rate.
    if (!readOne(gas_[0], v)) { if (error) *error = "probe gas: " + err; return false; }
    float gmin = 1.0e30f, gmax = -1.0e30f, sootMax = 0.0f;
    for (size_t i = 0; i + 3 < v.size(); i += 4) {
        for (int c = 0; c < 4; ++c) {
            const float f = v[i + (size_t)c];
            if (!std::isfinite(f)) finite = false;
            gmin = std::min(gmin, f);
            gmax = std::max(gmax, f);
        }
        sootMax = std::max(sootMax, v[i]);
    }
    out->gasMin = gmin;
    out->gasMax = gmax;
    out->sootMax = sootMax;
    hashBytes(v);
    std::vector<float>().swap(v);

    // vel[0]: MAC faces / colocada center. Speed = xyz vector magnitude.
    if (!readOne(vel_[0], v)) { if (error) *error = "probe vel: " + err; return false; }
    float velMax = 0.0f;
    for (size_t i = 0; i + 3 < v.size(); i += 4) {
        for (int c = 0; c < 4; ++c)
            if (!std::isfinite(v[i + (size_t)c])) finite = false;
        const float sp = std::sqrt(v[i] * v[i] + v[i + 1] * v[i + 1] +
                                   v[i + 2] * v[i + 2]);
        velMax = std::max(velMax, sp);
    }
    out->velMax = velMax;
    hashBytes(v);
    std::vector<float>().swap(v);

    if (!readOne(centered_[0], v)) { if (error) *error = "probe centered: " + err; return false; }
    for (float f : v) if (!std::isfinite(f)) finite = false;
    hashBytes(v);
    std::vector<float>().swap(v);

    if (!readOne(prs_[0], v)) { if (error) *error = "probe prs: " + err; return false; }
    float prsMax = 0.0f;
    for (float f : v) {
        if (!std::isfinite(f)) finite = false;
        prsMax = std::max(prsMax, std::fabs(f));
    }
    out->prsMax = prsMax;
    hashBytes(v);
    std::vector<float>().swap(v);

    // Near fire light: quarter grid; max/mean over RGB channels.
    if (!readOne(light_[0], v)) { if (error) *error = "probe light: " + err; return false; }
    float lmax = 0.0f;
    double lsum = 0.0;
    size_t lcount = 0;
    for (size_t i = 0; i + 3 < v.size(); i += 4) {
        for (int c = 0; c < 4; ++c)
            if (!std::isfinite(v[i + (size_t)c])) finite = false;
        lmax = std::max(lmax, std::max(v[i], std::max(v[i + 1], v[i + 2])));
        lsum += (double)v[i] + (double)v[i + 1] + (double)v[i + 2];
        lcount += 3;
    }
    out->lightMax = lmax;
    out->lightMean = lcount ? (float)(lsum / (double)lcount) : 0.0f;
    hashBytes(v);
    std::vector<float>().swap(v);

    // Far fire light: eighth grid; RGB max/mean (alpha is occupancy mask).
    if (!readOne(lightFar_[0], v)) { if (error) *error = "probe far: " + err; return false; }
    float fmax = 0.0f;
    double fsum = 0.0;
    size_t fcount = 0;
    for (size_t i = 0; i + 3 < v.size(); i += 4) {
        for (int c = 0; c < 4; ++c)
            if (!std::isfinite(v[i + (size_t)c])) finite = false;
        fmax = std::max(fmax, std::max(v[i], std::max(v[i + 1], v[i + 2])));
        fsum += (double)v[i] + (double)v[i + 1] + (double)v[i + 2];
        fcount += 3;
    }
    out->farMax = fmax;
    out->farMean = fcount ? (float)(fsum / (double)fcount) : 0.0f;
    hashBytes(v);
    std::vector<float>().swap(v);

    // Moon visibility in the red channel.
    if (!readOne(moon_, v)) { if (error) *error = "probe moon: " + err; return false; }
    float mmin = 1.0e30f, mmax = -1.0e30f;
    for (size_t i = 0; i + 3 < v.size(); i += 4) {
        for (int c = 0; c < 4; ++c)
            if (!std::isfinite(v[i + (size_t)c])) finite = false;
        mmin = std::min(mmin, v[i]);
        mmax = std::max(mmax, v[i]);
    }
    out->moonMin = mmin;
    out->moonMax = mmax;

    // Body distance/heat field joins the SIM hash only when a body is active.
    if (body_.active) {
        std::vector<float>().swap(v);
        if (!readOne(bodyTex_, v)) { if (error) *error = "probe body: " + err; return false; }
        for (float f : v) if (!std::isfinite(f)) finite = false;
        hashBytes(v);
    }

    out->finite = finite;
    out->hash = h;
    out->valid = true;
    if (error) error->clear();
    return true;
}

bool FireSim::measureAxis(const Config& cfg, std::vector<SimAxisSample>* out,
                          std::string* error)
{
    (void)cfg;
    if (!out) return false;
    out->clear();
    if (!ready_) return false;
    GpuContext& gpu = *gpu_;
    std::vector<float> gasV, velV;
    std::string err;
    if (!readAuto(gpu, gas_[0], gasV, &err)) {
        if (error) *error = "measure_axis gas: " + err;
        return false;
    }
    if (!readAuto(gpu, vel_[0], velV, &err)) {
        if (error) *error = "measure_axis vel: " + err;
        return false;
    }
    const WorldConstants& wc = worldConstants();
    const Vec3 boxMin = wc.boxMin;
    const Vec3 boxSize = wc.boxSize;
    auto fieldIndex = [](int x, int y, int z, int W, int H) -> size_t {
        return (((size_t)z * (size_t)H + (size_t)y) * (size_t)W + (size_t)x) * 4u;
    };
    const float atx = wc.rockCenter.x;
    const float aty = wc.rockCenter.y + 0.15f;
    const float atz = wc.rockCenter.z;
    for (int si = 0; si < 25; ++si) {
        const float x = -0.8f + 0.1f * (float)si;
        const float px = atx + x, py = aty, pz = atz;
        SimAxisSample sm;
        sm.x = x;
        const float ux = (px - boxMin.x) / boxSize.x;
        const float uy = (py - boxMin.y) / boxSize.y;
        const float uz = (pz - boxMin.z) / boxSize.z;
        const int gx = (int)std::floor(ux * (float)grid_[0]);
        const int gy = (int)std::floor(uy * (float)grid_[1]);
        const int gz = (int)std::floor(uz * (float)grid_[2]);
        if (gx >= 0 && gy >= 0 && gz >= 0 && gx < grid_[0] && gy < grid_[1] && gz < grid_[2]) {
            const size_t i = fieldIndex(gx, gy, gz, grid_[0], grid_[1]);
            sm.soot = gasV[i];
            sm.temp = gasV[i + 1];
        }
        const int vx = (int)std::floor(ux * (float)half_[0]);
        const int vy = (int)std::floor(uy * (float)half_[1]);
        const int vz = (int)std::floor(uz * (float)half_[2]);
        if (vx >= 0 && vy >= 0 && vz >= 0 && vx < half_[0] && vy < half_[1] && vz < half_[2]) {
            const size_t i = fieldIndex(vx, vy, vz, half_[0], half_[1]);
            // Reference measure_axis reads the first velocity component (MAC u
            // face / colocada x).
            sm.speed = velV[i];
        }
        out->push_back(sm);
    }
    if (error) error->clear();
    return true;
}

bool FireSim::measureBody(SimBodyProbe* out, std::string* error)
{
    if (!out) return false;
    *out = SimBodyProbe{};
    if (!ready_) return false;
    std::vector<float> v;
    std::string err;
    if (!readAuto(*gpu_, bodyTex_, v, &err)) {
        if (error) *error = "measure_body: " + err;
        return false;
    }
    bool finite = true;
    float lo = 1.0e30f, hi = -1.0e30f;
    for (size_t i = 0; i + 3 < v.size(); i += 4) {
        for (int c = 0; c < 4; ++c)
            if (!std::isfinite(v[i + (size_t)c])) finite = false;
        const float sd = v[i];
        lo = std::min(lo, sd);
        hi = std::max(hi, sd);
        if (sd < 0.0f) ++out->inside;
        else if (sd < 0.1f) ++out->nearSurface;
        if (sd >= 8.9f) ++out->empty;
        // Reference measure_body reads decode_half(i + 4): channel b, burning.
        if (v[i + 2] > 0.05f) ++out->burning;
    }
    out->minSd = lo;
    out->maxSd = hi;
    out->finite = finite;
    if (error) error->clear();
    return true;
}

bool FireSim::step(const Config& cfg, std::string* error)
{
    if (!ready_) return true;
    time_ = std::fmod((double)frame_ * kSimDt, 4096.0);
    const SimBlock block = packParams(cfg, time_);
    const bool macCormack = cfg.preset.mac;
    const bool faces = cfg.preset.solver == "mac" &&
                       cfg.preset.gasVelocity == "faces";
    if (!runGasPasses(cfg, block, macCormack, faces, error)) return false;
    if (!runVelocityPasses(cfg, block, error)) return false;
    ++frame_;
    return true;
}

bool FireSim::relight(const Config& cfg, std::string* error)
{
    if (!ready_) return true;
    GpuContext& gpu = *gpu_;
    const SimBlock block = packParams(cfg, time_);
    const int qw = quarter_[0], qh = quarter_[1], qd = quarter_[2];
    const int ew = eighth_[0], eh = eighth_[1], ed = eighth_[2];
    const int hw = half_[0], hh = half_[1], hd = half_[2];
    std::string err;

    {
        Pass p(gpu, kLightMoon_);
        p.label("lights");
        p.params(block)
            .sampler(1, gas_[0], 1)
            .image(2, moon_);
        if (!p.dispatchForGrid(hw, hh, hd, &err)) {
            if (error) *error = "light_moon: " + err;
            return false;
        }
    }
    {
        Pass p(gpu, kLightGather_);
        p.label("lights");
        p.params(block)
            .sampler(1, gas_[0], 1)
            .sampler(2, noise_->noise, 2)
            .sampler(3, bodyTex_, 3)
            .sampler(4, noise_->lut, 4)
            .image(5, lightSrc_);
        if (!p.dispatchForGrid(qw, qh, qd, &err)) {
            if (error) *error = "light_gather: " + err;
            return false;
        }
    }
    // Near light diffuse: six A/B pairs, light[0] -> light[1] -> light[0].
    for (int i = 0; i < 6; ++i) {
        {
            Pass p(gpu, kLightDiffuse_);
            p.label("lights");
            p.sampler(0, lightSrc_, 0)
                .sampler(1, light_[0], 1)
                .image(2, light_[1]);
            if (!p.dispatchForGrid(qw, qh, qd, &err)) {
                if (error) *error = "light_diffuse A: " + err;
                return false;
            }
        }
        {
            Pass p(gpu, kLightDiffuse_);
            p.label("lights");
            p.sampler(0, lightSrc_, 0)
                .sampler(1, light_[1], 1)
                .image(2, light_[0]);
            if (!p.dispatchForGrid(qw, qh, qd, &err)) {
                if (error) *error = "light_diffuse B: " + err;
                return false;
            }
        }
    }
    // Far light: six A/B pairs, light_far[0] -> light_far[1] -> light_far[0].
    // Reads stabilized near light[0] as in reference pass ordering.
    for (int i = 0; i < 6; ++i) {
        {
            Pass p(gpu, kLightFar_);
            p.label("lights");
            p.sampler(0, lightFar_[0], 0)
                .sampler(1, light_[0], 1)
                .image(2, lightFar_[1]);
            if (!p.dispatchForGrid(ew, eh, ed, &err)) {
                if (error) *error = "light_far A: " + err;
                return false;
            }
        }
        {
            Pass p(gpu, kLightFar_);
            p.label("lights");
            p.sampler(0, lightFar_[1], 0)
                .sampler(1, light_[0], 1)
                .image(2, lightFar_[0]);
            if (!p.dispatchForGrid(ew, eh, ed, &err)) {
                if (error) *error = "light_far B: " + err;
                return false;
            }
        }
    }
    return true;
}

// ---------------------------------------------------------------------------
// Deterministic GPU self-tests
// ---------------------------------------------------------------------------

SimSelfTestReport runSimSelfTests(GpuContext& gpu, NoiseLut& noise)
{
    SimSelfTestReport report;
    if (!gpu.computeAvailable() || !noise.noise.valid()) return report;
    report.ran = true;

    GpuContext::SyncScope allowSync(gpu);

    auto addCase = [&](const char* id, bool ok, const std::string& detail) {
        SimSelfTestCase c;
        c.id = id;
        c.pass = ok;
        c.detail = detail;
        report.cases.push_back(std::move(c));
    };

    Config cfg = makeTestConfig(true, "mac", "centro");
    // Pure advection parameters for gas transport tests.
    SimParams zeroForces = cfg.sim;
    zeroForces.subgrid = 0.0f;
    zeroForces.turbulence = 0.0f;
    zeroForces.confine = 0.0f;
    zeroForces.buoyancy = 0.0f;
    zeroForces.weight = 0.0f;
    zeroForces.wind = 0.0f;
    zeroForces.drag = 0.0f;
    zeroForces.push = 0.0f;
    zeroForces.viscosity = 0.0f;
    zeroForces.jet_front = 0.0f;
    zeroForces.jet_tail = 0.0f;
    zeroForces.impact = 0.0f;
    zeroForces.rock_smoke = 0.0f;
    zeroForces.mouth_smoke = 0.0f;
    cfg.sim = zeroForces;

    FireSim sim;
    std::string err;
    bool initOk = sim.init(gpu, cfg, noise, &err);

    Kernel kFill, kFar, kBlob, kShear, kVortex, kBody, kMacDiv, kColDiv, kHotBlob;
    struct Cleanup {
        GpuContext& gpu;
        FireSim& sim;
        Kernel* kernels[9];
        ~Cleanup()
        {
            for (Kernel* k : kernels) {
                if (k && k->valid()) gpu.destroyKernel(*k);
            }
            sim.destroy(gpu);
            gpu.finishOfflineWork();
        }
    } cleanup{gpu, sim,
              {&kFill, &kFar, &kBlob, &kShear, &kVortex, &kBody,
               &kMacDiv, &kColDiv, &kHotBlob}};

    auto compileSeed = [&](Kernel& k, const char* name, const char* msl,
                           int paramBytes, const std::vector<BindingRequirement>& b) -> bool {
        KernelSpec spec;
        spec.name = name;
        spec.msl = msl;
        spec.paramBlockBytes = paramBytes;
        spec.bindings = b;
        std::string e;
        k = gpu.createKernel(spec, &e);
        return k.valid();
    };
    bool seedsOk = initOk &&
        compileSeed(kFill, "labfire_test_fill", kSeedFillMsl, (int)sizeof(SimBlock),
                    {requireImage(0)}) &&
        compileSeed(kFar, "labfire_test_far", kSeedFarMsl, (int)sizeof(SimBlock),
                    {requireImage(0)}) &&
        compileSeed(kBlob, "labfire_test_blob", kSeedGasBlobMsl, 0,
                    {requireImage(0)}) &&
        compileSeed(kShear, "labfire_test_shear", kSeedShearMsl, 0,
                    {requireImage(0)}) &&
        compileSeed(kVortex, "labfire_test_vortex", kSeedVortexMsl, 0,
                    {requireImage(0)}) &&
        compileSeed(kBody, "labfire_test_body", kSeedBodySphereMsl, 0,
                    {requireImage(0)}) &&
        compileSeed(kMacDiv, "labfire_test_mac_div", kSeedMacDivMsl, 0,
                    {requireImage(0)}) &&
        compileSeed(kColDiv, "labfire_test_col_div", kSeedColDivMsl, 0,
                    {requireImage(0)}) &&
        compileSeed(kHotBlob, "labfire_test_hot_blob", kSeedHotBlobMsl, 0,
                    {requireImage(0)});

    if (!seedsOk) {
        const char* ids[] = {"sim.gas.mac", "sim.gas.plain", "sim.gas.faces",
                             "sim.gas.mask", "sim.gas.subgrid",
                             "sim.gas.sources.quiescent",
                             "sim.gas.sources.jet",
                             "sim.gas.sources.combust",
                             "sim.gas.sources.combust_burndown",
                             "sim.gas.sources.overrides",
                             "sim.gas.sources.body",
                             "sim.gas.sources.mouth", "sim.light",
                             "sim.probe.body", "sim.pressure.mac",
                             "sim.pressure.colocada"};
        for (const char* id : ids) addCase(id, false, "init_or_seed_compile=0");
        if (!initOk && !err.empty()) {
            report.cases.back().detail += " err=" + err;
        }
        return report;
    }

    auto seedParam = [&](Kernel& k, Field3D& f, const Vec4& val) -> bool {
        SimBlock b{};
        b.v[0] = val;
        Pass p(gpu, k);
        p.params(b).image(0, f);
        std::string e;
        return p.dispatchForGrid(f.width, f.height, f.depth, &e);
    };
    auto seedSimple = [&](Kernel& k, Field3D& f) -> bool {
        Pass p(gpu, k);
        p.image(0, f);
        std::string e;
        return p.dispatchForGrid(f.width, f.height, f.depth, &e);
    };
    auto readField = [&](Field3D& f, std::vector<float>& out) -> bool {
        std::string e;
        return readAuto(gpu, f, out, &e);
    };

    const Vec3 bmin = worldConstants().boxMin;
    const Vec3 bsize = worldConstants().boxSize;
    const int GW = sim.grid(0), GH = sim.grid(1), GD = sim.grid(2);
    const int HW = sim.halfGrid(0), HH = sim.halfGrid(1), HD = sim.halfGrid(2);
    const float testVx = 1.5f, testVy = 0.5f;
    const int transportSteps = 30;

    auto prepareTransport = [&](bool faces, float vx, float vy) -> bool {
        if (!seedParam(kFar, sim.lightFar(0), makeVec4(0.0f, 0, 0, 0))) return false;
        if (!seedSimple(kBlob, sim.gas(0))) return false;
        if (faces) {
            if (!seedParam(kFill, sim.vel(0), makeVec4(vx, vy, 0.0f, 0.0f))) return false;
        } else {
            if (!seedParam(kFill, sim.centered(0), makeVec4(vx, vy, 0.0f, 0.0f))) return false;
        }
        return true;
    };
    auto runTransport = [&](bool macCormack, bool faces, const Config& c,
                            std::vector<float>& out) -> bool {
        sim.resetClock();
        if (!prepareTransport(faces, testVx, testVy)) return false;
        for (int i = 0; i < transportSteps; ++i) {
            const SimBlock b = sim.packParams(c, (double)i * kSimDt);
            std::string e;
            if (!sim.runGasAdvectOnly(c, b, macCormack, faces, &e)) return false;
        }
        if (!readField(sim.gas(0), out)) return false;
        return true;
    };

    GasStats initialStats;
    {
        std::vector<float> initOut;
        if (prepareTransport(false, 0.0f, 0.0f) && readField(sim.gas(0), initOut)) {
            initialStats = computeGasStats(initOut, GW, GH, GD, bmin, bsize);
        }
    }
    const double expectedDx = (double)testVx * transportSteps * kSimDt;
    const double expectedDy = (double)testVy * transportSteps * kSimDt;

    auto detailGas = [&](const char* mode, const GasStats& s, double dex, double dey,
                         bool deterministic, const char* extra) {
        char buf[512];
        std::snprintf(buf, sizeof buf,
                      "mode=%s mass=%.6f mass_ratio=%.6f centroid=(%.4f,%.4f,%.4f) "
                      "expect_d=(%.3f,%.3f) err=(%.4f,%.4f) min=%.4g max=%.4g "
                      "finite=%d nonneg=%d deterministic=%d hash=%016llx%s%s",
                      mode, s.mass,
                      initialStats.mass > 1e-12 ? s.mass / initialStats.mass : 0.0,
                      s.cx, s.cy, s.cz, expectedDx, expectedDy, dex, dey,
                      s.vmin, s.vmax, s.finite ? 1 : 0, s.nonneg ? 1 : 0,
                      deterministic ? 1 : 0, (unsigned long long)s.hash,
                      (extra && *extra) ? " " : "", (extra && *extra) ? extra : "");
        return std::string(buf);
    };

    // --- gas MacCormack (centered velocity) ---
    {
        std::vector<float> a, b;
        bool okRun = runTransport(true, false, cfg, a);
        GasStats s = okRun ? computeGasStats(a, GW, GH, GD, bmin, bsize) : GasStats{};
        bool okRepeat = okRun && runTransport(true, false, cfg, b);
        uint64_t h2 = okRepeat ? fnv1a64(b.data(), b.size() * sizeof(float)) : 0;
        double dex = std::fabs(s.cx - (initialStats.cx + expectedDx));
        double dey = std::fabs(s.cy - (initialStats.cy + expectedDy));
        double deSum = std::fabs(s.cx + s.cy + s.cz - (initialStats.cx + initialStats.cy +
                                                        initialStats.cz + expectedDx + expectedDy));
        bool massOk = s.mass > 1e-6 && std::fabs(s.mass / initialStats.mass - 1.0) <= 0.08;
        bool centroidOk = dex <= 0.12 && dey <= 0.12 && deSum <= 0.15;
        bool ok = okRun && okRepeat && s.finite && s.nonneg && s.hash != 0 &&
                  h2 == s.hash && massOk && centroidOk && sim.gas(0).valid();
        char extra[128];
        std::snprintf(extra, sizeof extra, "index0=1 passes=2 checksum_repeat=1");
        addCase("sim.gas.mac", ok, detailGas("mac", s, dex, dey, h2 == s.hash, extra));
    }
    // --- gas plain semi-Lagrangian ---
    {
        std::vector<float> a, b;
        bool okRun = runTransport(false, false, cfg, a);
        GasStats s = okRun ? computeGasStats(a, GW, GH, GD, bmin, bsize) : GasStats{};
        bool okRepeat = okRun && runTransport(false, false, cfg, b);
        uint64_t h2 = okRepeat ? fnv1a64(b.data(), b.size() * sizeof(float)) : 0;
        double dex = std::fabs(s.cx - (initialStats.cx + expectedDx));
        double dey = std::fabs(s.cy - (initialStats.cy + expectedDy));
        bool massOk = s.mass > 1e-6 && std::fabs(s.mass / initialStats.mass - 1.0) <= 0.12;
        bool centroidOk = dex <= 0.15 && dey <= 0.15;
        bool ok = okRun && okRepeat && s.finite && s.nonneg && s.hash != 0 &&
                  h2 == s.hash && massOk && centroidOk;
        char extra[128];
        std::snprintf(extra, sizeof extra, "index0=1 passes=1 checksum_repeat=1");
        addCase("sim.gas.plain", ok, detailGas("plain", s, dex, dey, h2 == s.hash, extra));
    }
    // --- gas MacCormack with MAC faces velocity source (--gasvel=faces) ---
    {
        std::vector<float> a;
        bool okRun = runTransport(true, true, cfg, a);
        GasStats s = okRun ? computeGasStats(a, GW, GH, GD, bmin, bsize) : GasStats{};
        double dex = std::fabs(s.cx - (initialStats.cx + expectedDx));
        double dey = std::fabs(s.cy - (initialStats.cy + expectedDy));
        bool ok = okRun && s.finite && s.nonneg && s.mass > 1e-6 &&
                  std::fabs(s.mass / initialStats.mass - 1.0) <= 0.08 &&
                  dex <= 0.12 && dey <= 0.12;
        addCase("sim.gas.faces", ok, detailGas("mac_faces", s, dex, dey, true, "source=vel0_mac"));
    }
    // --- occupancy mask: inactive cells are exactly zero ---
    {
        bool ok = false;
        std::string extra;
        // far_tex is the 1/8-resolution occupancy grid (4x2x2 here): seeding
        // active below uvw.x=0.3 leaves alpha 0 from x=0.375 outward after
        // linear filtering; check cells safely past that transition.
        if (seedParam(kFar, sim.lightFar(0), makeVec4(0.3f, 0, 0, 0)) &&
            seedSimple(kBlob, sim.gas(0)) &&
            seedParam(kFill, sim.centered(0), makeVec4(0.0f, 0.0f, 0.0f, 0.0f))) {
            sim.resetClock();
            const SimBlock b = sim.packParams(cfg, 0.0);
            std::string e;
            std::vector<float> out;
            if (sim.runGasAdvectOnly(cfg, b, true, false, &e) && readField(sim.gas(0), out)) {
                int inactiveBad = 0, activeNonzero = 0;
                for (int z = 0; z < GD; ++z)
                    for (int y = 0; y < GH; ++y)
                        for (int x = 0; x < GW; ++x) {
                            const double ux = ((double)x + 0.5) / (double)GW;
                            const size_t i = texelIndex(GW, GH, x, y, z);
                            if (ux >= 0.4) {
                                if (out[i] != 0.0f || out[i + 1] != 0.0f ||
                                    out[i + 2] != 0.0f || out[i + 3] != 0.0f)
                                    ++inactiveBad;
                            } else if (out[i] > 0.01f) {
                                ++activeNonzero;
                            }
                        }
                ok = inactiveBad == 0 && activeNonzero > 0;
                char buf[160];
                std::snprintf(buf, sizeof buf, "threshold=0.3 check_x=0.40 inactive_bad=%d active_nonzero=%d",
                              inactiveBad, activeNonzero);
                extra = buf;
            }
        }
        if (extra.empty()) extra = "seed_failed=1";
        addCase("sim.gas.mask", ok, extra);
    }
    // --- sub-grid turbulence deterministic, non-negative and changes result ---
    {
        Config subCfg = cfg;
        subCfg.sim.subgrid = 8.0f;
        Config zeroCfg = cfg;
        zeroCfg.sim.subgrid = 0.0f;
        auto runSub = [&](const Config& c, int steps, std::vector<float>& out) -> bool {
            sim.resetClock();
            if (!prepareTransport(false, testVx, testVy)) return false;
            for (int i = 0; i < steps; ++i) {
                const SimBlock b = sim.packParams(c, (double)i * kSimDt);
                std::string e;
                if (!sim.runGasAdvectOnly(c, b, true, false, &e)) return false;
            }
            return readField(sim.gas(0), out);
        };
        std::vector<float> a, b, z;
        const int steps = 10;
        bool okA = runSub(subCfg, steps, a);
        bool okB = okA && runSub(subCfg, steps, b);
        bool okZ = okA && runSub(zeroCfg, steps, z);
        GasStats sa = okA ? computeGasStats(a, GW, GH, GD, bmin, bsize) : GasStats{};
        uint64_t hb = okB ? fnv1a64(b.data(), b.size() * sizeof(float)) : 0;
        uint64_t hz = okZ ? fnv1a64(z.data(), z.size() * sizeof(float)) : 0;
        bool ok = okA && okB && okZ && sa.finite && sa.nonneg && sa.rmax > 0.02f &&
                  sa.hash == hb && sa.hash != hz;
        char buf[220];
        std::snprintf(buf, sizeof buf,
                      "subgrid=8 steps=%d max=%.4f min=%.4g finite=%d nonneg=%d "
                      "deterministic=%d differs_from_zero=%d hash=%016llx",
                      steps, sa.rmax, sa.vmin, sa.finite ? 1 : 0, sa.nonneg ? 1 : 0,
                      sa.hash == hb ? 1 : 0, sa.hash != hz ? 1 : 0,
                      (unsigned long long)sa.hash);
        addCase("sim.gas.subgrid", ok, buf);
    }

    // -----------------------------------------------------------------------
    // Gas sources tests (t-fire-gas-sources)
    // -----------------------------------------------------------------------
    auto sampleIdx = [&](const std::vector<float>& v, int x, int y, int z, float o[4]) {
        const size_t i = texelIndex(GW, GH, x, y, z);
        for (int c = 0; c < 4; ++c) o[c] = v[i + c];
    };
    auto sampleWorld = [&](const std::vector<float>& v, float wx, float wy, float wz,
                           float o[4]) {
        int ix = (int)std::floor((wx - bmin.x) / bsize.x * (float)GW);
        int iy = (int)std::floor((wy - bmin.y) / bsize.y * (float)GH);
        int iz = (int)std::floor((wz - bmin.z) / bsize.z * (float)GD);
        ix = std::clamp(ix, 0, GW - 1);
        iy = std::clamp(iy, 0, GH - 1);
        iz = std::clamp(iz, 0, GD - 1);
        sampleIdx(v, ix, iy, iz, o);
    };
    auto runSourceOnly = [&](const Config& c, double t, std::vector<float>& out) -> bool {
        const SimBlock b = sim.packParams(c, t);
        std::string e;
        return sim.runGasSourcesPass(c, b, false, &e) && readField(sim.gas(0), out);
    };
    auto sstepD = [](double e0, double e1, double x) {
        double t = std::clamp((x - e0) / (e1 - e0), 0.0, 1.0);
        return t * t * (3.0 - 2.0 * t);
    };
    const double kDt = kSimDt;
    const Vec3 mouthW = worldConstants().mouthPos;
    const Vec3 jetW = worldConstants().jetDir;

    // Quiescent gas stays zero.
    {
        Config qc = cfg;
        sim.resetClock();
        sim.setBodyState(SimBodyState{});
        bool ok = seedParam(kFar, sim.lightFar(0), makeVec4(0, 0, 0, 0)) &&
                  seedParam(kFill, sim.gas(0), makeVec4(0, 0, 0, 0)) &&
                  seedParam(kFill, sim.gas(1), makeVec4(0, 0, 0, 0)) &&
                  seedParam(kFill, sim.centered(0), makeVec4(0, 0, 0, 0));
        std::vector<float> out;
        ok = ok && runSourceOnly(qc, 0.0, out);
        float maxAbs = 0.0f;
        if (ok)
            for (float f : out) maxAbs = std::max(maxAbs, std::fabs(f));
        ok = ok && maxAbs <= 1.0e-6f;
        char buf[160];
        std::snprintf(buf, sizeof buf, "max_abs=%.7g all_channels_zero=%d",
                      maxAbs, maxAbs <= 1.0e-6f ? 1 : 0);
        addCase("sim.gas.sources.quiescent", ok, buf);
    }
    // Jet injection produces fuel/heat along the mouth->target beam.
    {
        Config jc = cfg;
        jc.sim.jet_front = 10.0f;
        jc.sim.jet_tail = 0.0f;
        sim.resetClock();
        sim.setBodyState(SimBodyState{});
        bool ok = seedParam(kFar, sim.lightFar(0), makeVec4(0, 0, 0, 0)) &&
                  seedParam(kFill, sim.gas(1), makeVec4(0, 0, 0, 0)) &&
                  seedParam(kFill, sim.centered(0), makeVec4(0, 0, 0, 0));
        std::vector<float> out, out2;
        ok = ok && runSourceOnly(jc, 0.0, out);
        bool finite = ok, nonneg = ok;
        float maxSoot = 0, maxT = 0, maxFuel = 0, maxBurn = 0;
        int nonzero = 0;
        float corner[4] = {1, 1, 1, 1};
        if (ok) {
            for (size_t i = 0; i < out.size(); i += 4) {
                for (int c = 0; c < 4; ++c) {
                    if (!std::isfinite(out[i + c])) finite = false;
                    if (out[i + c] < -1e-4f) nonneg = false;
                }
                maxSoot = std::max(maxSoot, out[i]);
                maxT = std::max(maxT, out[i + 1]);
                maxFuel = std::max(maxFuel, out[i + 2]);
                maxBurn = std::max(maxBurn, out[i + 3]);
                if (out[i] + out[i + 1] + out[i + 2] + out[i + 3] > 1e-4f) ++nonzero;
            }
            sampleIdx(out, GW - 1, GH - 1, GD - 1, corner);
        }
        ok = ok && runSourceOnly(jc, 0.0, out2);
        uint64_t h1 = ok ? fnv1a64(out.data(), out.size() * sizeof(float)) : 0;
        uint64_t h2 = ok ? fnv1a64(out2.data(), out2.size() * sizeof(float)) : 0;
        bool cornerZero = std::fabs(corner[0]) < 1e-6f && std::fabs(corner[1]) < 1e-6f &&
                          std::fabs(corner[2]) < 1e-6f && std::fabs(corner[3]) < 1e-6f;
        ok = ok && finite && nonneg && maxFuel > 0.05f && maxT > 0.05f &&
             maxBurn > 0.01f && maxSoot <= 4.001f && maxT <= 2.001f &&
             maxFuel <= 1.001f && nonzero > 20 && cornerZero && h1 != 0 && h1 == h2;
        char buf[320];
        std::snprintf(buf, sizeof buf,
                      "max_fuel=%.4f max_temp=%.4f max_soot=%.4f max_burn=%.4f "
                      "nonzero=%d corner_zero=%d finite=%d nonneg=%d deterministic=%d hash=%016llx",
                      maxFuel, maxT, maxSoot, maxBurn, nonzero, cornerZero ? 1 : 0,
                      finite ? 1 : 0, nonneg ? 1 : 0, h1 == h2 ? 1 : 0,
                      (unsigned long long)h1);
        addCase("sim.gas.sources.jet", ok, buf);
    }
    // Combustion one-step analytic check at an interior cell.
    {
        Config cc = cfg; // zeroForces: jet/mouth/body off, wind 0
        sim.resetClock();
        sim.setBodyState(SimBodyState{});
        bool ok = seedParam(kFar, sim.lightFar(0), makeVec4(0, 0, 0, 0)) &&
                  seedParam(kFill, sim.gas(1), makeVec4(0.0f, 0.5f, 0.5f, 0.0f)) &&
                  seedParam(kFill, sim.centered(0), makeVec4(0, 0, 0, 0));
        std::vector<float> out;
        ok = ok && runSourceOnly(cc, 0.0, out);
        float got[4] = {};
        sampleIdx(out, GW / 2, GH / 2, GD / 2, got);
        const double burned = std::min(0.5, (double)cc.sim.burn_rate * kDt);
        const double fuelE = 0.5 - burned;
        const double Tpre = 0.5 + burned * (double)cc.sim.heat;
        const double Tcool = std::max(Tpre * std::exp(-(double)cc.sim.cool * 2.2 * kDt) -
                                          Tpre * Tpre * Tpre * Tpre * kDt * 0.4,
                                      0.0);
        double sootE = (Tpre - Tcool) * (double)cc.sim.soot_yield *
                       (1.0 - sstepD(0.35, 0.95, Tcool));
        sootE *= std::exp(-(double)cc.sim.soot_fade * kDt);
        const double sootOut = std::max(sootE - 0.0004, 0.0);
        const double TOut = std::max(Tcool - 0.0004, 0.0);
        const double burnOut = burned / kDt;
        const double errS = std::fabs(got[0] - sootOut);
        const double errT = std::fabs(got[1] - TOut);
        const double errF = std::fabs(got[2] - fuelE);
        const double errB = std::fabs(got[3] - burnOut);
        bool finite = std::isfinite(got[0]) && std::isfinite(got[1]) &&
                      std::isfinite(got[2]) && std::isfinite(got[3]);
        ok = ok && finite && errS < 3e-3 && errT < 3e-3 && errF < 3e-3 && errB < 3e-3;
        char buf[280];
        std::snprintf(buf, sizeof buf,
                      "expected=(soot=%.5f,T=%.5f,fuel=%.5f,burn=%.5f) "
                      "got=(%.5f,%.5f,%.5f,%.5f) err=(%.5g,%.5g,%.5g,%.5g)",
                      sootOut, TOut, fuelE, burnOut,
                      got[0], got[1], got[2], got[3], errS, errT, errF, errB);
        addCase("sim.gas.sources.combust", ok, buf);
    }
    // Burn-down curve: fuel decreases by BURN_RATE*DT per step while burning.
    {
        Config cc = cfg;
        sim.resetClock();
        sim.setBodyState(SimBodyState{});
        bool ok = seedParam(kFar, sim.lightFar(0), makeVec4(0, 0, 0, 0)) &&
                  seedParam(kFill, sim.centered(0), makeVec4(0, 0, 0, 0));
        const int stepsList[3] = {5, 10, 20};
        float fuelVals[3] = {};
        float tempVals[3] = {};
        double maxErr = 0.0;
        bool finite = true;
        std::string perStepError;
        for (int si = 0; si < 3 && ok; ++si) {
            const int N = stepsList[si];
            ok = seedParam(kFill, sim.gas(1), makeVec4(0.0f, 1.0f, 1.0f, 0.0f));
            for (int step = 0; step < N && ok; ++step) {
                const SimBlock b = sim.packParams(cc, (double)step * kDt);
                std::string e;
                if (!sim.runGasSourcesPass(cc, b, false, &e)) {
                    ok = false;
                    break;
                }
                if (step + 1 < N) {
                    std::swap(sim.gas(0), sim.gas(1));
                    sim.gas(0).name = "gasA";
                    sim.gas(1).name = "gasB";
                }
            }
            if (!ok) break;
            std::vector<float> out;
            ok = readField(sim.gas(0), out);
            if (!ok) break;
            float got[4] = {};
            sampleIdx(out, GW / 2, GH / 2, GD / 2, got);
            fuelVals[si] = got[2];
            tempVals[si] = got[1];
            for (int c = 0; c < 4; ++c)
                if (!std::isfinite(got[c])) finite = false;
            const double expectFuel = std::max(0.0, 1.0 - N * (double)cc.sim.burn_rate * kDt);
            const double err = std::fabs(got[2] - expectFuel);
            maxErr = std::max(maxErr, err);
            char eb[80];
            std::snprintf(eb, sizeof eb, "%s%d:%.5f(err=%.4g)", si ? "," : "",
                          N, got[2], err);
            perStepError += eb;
        }
        bool decreasing = fuelVals[0] > fuelVals[1] && fuelVals[1] > fuelVals[2];
        ok = ok && finite && maxErr < 0.01 && decreasing && fuelVals[2] > 0.01f &&
             fuelVals[2] < 0.9f;
        char buf[280];
        std::snprintf(buf, sizeof buf,
                      "fuel_steps=%s T=(%.4f,%.4f,%.4f) monotonic=%d max_err=%.5g finite=%d",
                      perStepError.c_str(), tempVals[0], tempVals[1], tempVals[2],
                      decreasing ? 1 : 0, maxErr, finite ? 1 : 0);
        addCase("sim.gas.sources.combust_burndown", ok, buf);
    }
    // --set style parameter override changes output measurably.
    {
        Config baseC = cfg;
        Config ovC = cfg;
        ovC.sim.burn_rate = 4.4f;
        ovC.sim.heat = 1.8f;
        sim.resetClock();
        sim.setBodyState(SimBodyState{});
        bool ok = seedParam(kFar, sim.lightFar(0), makeVec4(0, 0, 0, 0)) &&
                  seedParam(kFill, sim.centered(0), makeVec4(0, 0, 0, 0)) &&
                  seedParam(kFill, sim.gas(1), makeVec4(0.0f, 0.5f, 0.5f, 0.0f));
        std::vector<float> baseOut, ovOut;
        ok = ok && runSourceOnly(baseC, 0.0, baseOut);
        ok = seedParam(kFill, sim.gas(1), makeVec4(0.0f, 0.5f, 0.5f, 0.0f)) &&
             runSourceOnly(ovC, 0.0, ovOut);
        float bGot[4] = {}, oGot[4] = {};
        sampleIdx(baseOut, GW / 2, GH / 2, GD / 2, bGot);
        sampleIdx(ovOut, GW / 2, GH / 2, GD / 2, oGot);
        uint64_t hb = ok ? fnv1a64(baseOut.data(), baseOut.size() * sizeof(float)) : 0;
        uint64_t ho = ok ? fnv1a64(ovOut.data(), ovOut.size() * sizeof(float)) : 0;
        ok = ok && hb != ho && oGot[2] < bGot[2] - 0.02f && oGot[1] > bGot[1] + 0.01f;
        char buf[220];
        std::snprintf(buf, sizeof buf,
                      "base_fuel=%.5f over_fuel=%.5f base_T=%.5f over_T=%.5f differs=%d hashes=%016llx/%016llx",
                      bGot[2], oGot[2], bGot[1], oGot[1], hb != ho ? 1 : 0,
                      (unsigned long long)hb, (unsigned long long)ho);
        addCase("sim.gas.sources.overrides", ok, buf);
    }
    // Body shell smoke + pyrolysis near a burning body; far corner stays zero.
    {
        Config bc = cfg;
        SimBodyState body;
        body.min = Vec3{-2.0f, 0.0f, -4.0f};
        body.size = Vec3{8.0f, 8.0f, 8.0f};
        body.active = true;
        body.margin = 0.0f;
        body.fuel = 1.0f;
        body.soot = 1.0f;
        body.wrapGain = 1.0f;
        sim.resetClock();
        sim.setBodyState(body);
        bool ok = seedSimple(kBody, sim.bodyTex()) &&
                  seedParam(kFar, sim.lightFar(0), makeVec4(0, 0, 0, 0)) &&
                  seedParam(kFill, sim.gas(1), makeVec4(0, 0, 0, 0)) &&
                  seedParam(kFill, sim.centered(0), makeVec4(0, 0, 0, 0));
        std::vector<float> out;
        ok = ok && runSourceOnly(bc, 0.0, out);
        float maxSoot = 0, maxT = 0, maxFuel = 0;
        float corner[4] = {1, 1, 1, 1};
        bool finite = ok, nonneg = ok;
        if (ok) {
            for (int z = 0; z < GD; ++z) {
                const float wz = bmin.z + ((float)z + 0.5f) / (float)GD * bsize.z;
                for (int y = 0; y < GH; ++y) {
                    const float wy = bmin.y + ((float)y + 0.5f) / (float)GH * bsize.y;
                    for (int x = 0; x < GW; ++x) {
                        const float wx = bmin.x + ((float)x + 0.5f) / (float)GW * bsize.x;
                        const size_t i = texelIndex(GW, GH, x, y, z);
                        for (int c = 0; c < 4; ++c) {
                            if (!std::isfinite(out[i + c])) finite = false;
                            if (out[i + c] < -1e-4f) nonneg = false;
                        }
                        const float dx = wx - 2.0f, dy = wy - 4.0f, dz = wz;
                        const float r = std::sqrt(dx * dx + dy * dy + dz * dz);
                        if (r > 1.55f && r < 2.0f) {
                            maxSoot = std::max(maxSoot, out[i]);
                            maxT = std::max(maxT, out[i + 1]);
                            maxFuel = std::max(maxFuel, out[i + 2]);
                        }
                    }
                }
            }
            sampleIdx(out, GW - 1, GH - 1, GD - 1, corner);
        }
        bool cornerZero = std::fabs(corner[0]) < 1e-6f && std::fabs(corner[1]) < 1e-6f &&
                          std::fabs(corner[2]) < 1e-6f && std::fabs(corner[3]) < 1e-6f;
        ok = ok && finite && nonneg && maxSoot > 0.002f && maxT > 0.05f &&
             maxFuel > 0.15f && cornerZero;
        char buf[220];
        std::snprintf(buf, sizeof buf,
                      "shell_max_soot=%.5f shell_max_T=%.5f shell_max_fuel=%.5f "
                      "corner_zero=%d finite=%d nonneg=%d",
                      maxSoot, maxT, maxFuel, cornerZero ? 1 : 0,
                      finite ? 1 : 0, nonneg ? 1 : 0);
        addCase("sim.gas.sources.body", ok, buf);
    }
    // Mouth smoke residue after the breath stops.
    {
        Config mc = cfg;
        mc.sim.mouth_smoke = 1.0f;
        mc.sim.mouth_smoke_gain = 4.0f; // test grid cells are 0.5 m; puff sigma is 0.15 m
        sim.resetClock();
        sim.setBodyState(SimBodyState{});
        bool ok = seedParam(kFar, sim.lightFar(0), makeVec4(0, 0, 0, 0)) &&
                  seedParam(kFill, sim.gas(1), makeVec4(0, 0, 0, 0)) &&
                  seedParam(kFill, sim.centered(0), makeVec4(0, 0, 0, 0));
        std::vector<float> out;
        ok = ok && runSourceOnly(mc, 0.0, out);
        const float px = mouthW.x + jetW.x * 0.2f;
        const float py = mouthW.y + jetW.y * 0.2f;
        const float pz = mouthW.z + jetW.z * 0.2f;
        float maxSoot = 0, maxT = 0;
        float corner[4] = {1, 1, 1, 1};
        bool finite = ok;
        if (ok) {
            for (int z = 0; z < GD; ++z) {
                const float wz = bmin.z + ((float)z + 0.5f) / (float)GD * bsize.z;
                for (int y = 0; y < GH; ++y) {
                    const float wy = bmin.y + ((float)y + 0.5f) / (float)GH * bsize.y;
                    for (int x = 0; x < GW; ++x) {
                        const float wx = bmin.x + ((float)x + 0.5f) / (float)GW * bsize.x;
                        const size_t i = texelIndex(GW, GH, x, y, z);
                        for (int c = 0; c < 4; ++c)
                            if (!std::isfinite(out[i + c])) finite = false;
                        const float dx = wx - px, dy = wy - py, dz = wz - pz;
                        if (dx * dx + dy * dy + dz * dz < 0.6f * 0.6f) {
                            maxSoot = std::max(maxSoot, out[i]);
                            maxT = std::max(maxT, out[i + 1]);
                        }
                    }
                }
            }
            sampleIdx(out, GW - 1, GH - 1, GD - 1, corner);
        }
        bool cornerZero = std::fabs(corner[0]) < 1e-6f && std::fabs(corner[1]) < 1e-6f &&
                          std::fabs(corner[2]) < 1e-6f && std::fabs(corner[3]) < 1e-6f;
        ok = ok && finite && maxSoot > 1e-4f && maxT > 1e-4f && cornerZero;
        char buf[200];
        std::snprintf(buf, sizeof buf,
                      "mouth_max_soot=%.5f mouth_max_T=%.5f corner_zero=%d finite=%d",
                      maxSoot, maxT, cornerZero ? 1 : 0, finite ? 1 : 0);
        addCase("sim.gas.sources.mouth", ok, buf);
    }

    // -----------------------------------------------------------------------
    // Fire light passes test (t-fire-light-passes)
    // -----------------------------------------------------------------------
    {
        Config lc = cfg; // zeroForces; body inactive; jet/impact/mouth off
        sim.resetClock();
        sim.setBodyState(SimBodyState{});
        bool ok = seedSimple(kHotBlob, sim.gas(0)) &&
                  seedParam(kFill, sim.light(0), makeVec4(0, 0, 0, 0)) &&
                  seedParam(kFill, sim.light(1), makeVec4(0, 0, 0, 0)) &&
                  seedParam(kFill, sim.lightSrc(), makeVec4(0, 0, 0, 0)) &&
                  seedParam(kFill, sim.lightFar(0), makeVec4(0, 0, 0, 0)) &&
                  seedParam(kFill, sim.lightFar(1), makeVec4(0, 0, 0, 0)) &&
                  seedParam(kFill, sim.moon(), makeVec4(1, 0, 0, 1));
        std::string e;
        ok = ok && sim.relight(lc, &e);
        std::vector<float> lightV, farV, moonV;
        ok = ok && readField(sim.light(0), lightV) &&
             readField(sim.lightFar(0), farV) &&
             readField(sim.moon(), moonV);
        const int qW = sim.quarterGrid(0), qH = sim.quarterGrid(1), qD = sim.quarterGrid(2);
        const int eW = sim.eighthGrid(0), eH = sim.eighthGrid(1), eD = sim.eighthGrid(2);
        const int hW = sim.halfGrid(0), hH = sim.halfGrid(1), hD = sim.halfGrid(2);
        bool finite = ok;
        float lightMax = 0.0f;
        float moonMin = 1.0f, moonMax = 0.0f;
        float farMax = 0.0f, farMean = 0.0f;
        int borderBad = 0, occCells = 0;
        if (ok) {
            for (size_t i = 0; i + 3 < lightV.size(); i += 4) {
                for (int c = 0; c < 4; ++c)
                    if (!std::isfinite(lightV[i + c])) finite = false;
                lightMax = std::max(lightMax,
                                    std::max(lightV[i], std::max(lightV[i + 1], lightV[i + 2])));
            }
            for (int z = 0; z < eD; ++z)
                for (int y = 0; y < eH; ++y)
                    for (int x = 0; x < eW; ++x) {
                        const size_t i = texelIndex(eW, eH, x, y, z);
                        for (int c = 0; c < 4; ++c) {
                            if (!std::isfinite(farV[i + c])) finite = false;
                        }
                        farMax = std::max(farMax, std::max(farV[i], std::max(farV[i + 1], farV[i + 2])));
                        farMean += farV[i + 3];
                        if (farV[i + 3] > 0.02f) ++occCells;
                        if (farV[i] < -1e-4f || farV[i + 1] < -1e-4f ||
                            farV[i + 2] < -1e-4f || farV[i + 3] < -1e-4f)
                            ++borderBad;
                    }
            farMean /= (float)(eW * eH * eD);
            for (int z = 0; z < hD; ++z)
                for (int y = 0; y < hH; ++y)
                    for (int x = 0; x < hW; ++x) {
                        const size_t i = texelIndex(hW, hH, x, y, z);
                        for (int c = 0; c < 4; ++c)
                            if (!std::isfinite(moonV[i + c])) finite = false;
                        moonMin = std::min(moonMin, moonV[i]);
                        moonMax = std::max(moonMax, moonV[i]);
                    }
            // Decay/symmetry of near light around the central blob octant:
            // quarter grid indices x=1/2, y=1/2, z=1/2 are symmetric about
            // the blob center (-2,4,0) in this test grid.
            float centerAvg = 0.0f, cornerAvg = 0.0f;
            int centerCount = 0;
            for (int z = 1; z <= 2; ++z)
                for (int y = 1; y <= 2; ++y)
                    for (int x = 1; x <= 2; ++x) {
                        const size_t i = texelIndex(qW, qH, x, y, z);
                        const float sum = lightV[i] + lightV[i + 1] + lightV[i + 2];
                        centerAvg = std::max(centerAvg, sum);
                        ++centerCount;
                    }
            (void)centerCount;
            for (int z = 0; z < qD; ++z)
                for (int y = 0; y < qH; ++y)
                    for (int x = 0; x < qW; ++x) {
                        if ((x == 1 || x == 2) && (y == 1 || y == 2) &&
                            (z == 1 || z == 2))
                            continue;
                        const size_t i = texelIndex(qW, qH, x, y, z);
                        cornerAvg = std::max(cornerAvg,
                                             lightV[i] + lightV[i + 1] + lightV[i + 2]);
                    }
            float symErr = 0.0f;
            for (int z = 1; z <= 2; ++z)
                for (int y = 1; y <= 2; ++y)
                    for (int x = 1; x <= 2; ++x) {
                        const int mx = 3 - x, my = 3 - y, mz = 3 - z;
                        const size_t a = texelIndex(qW, qH, x, y, z);
                        const size_t b = texelIndex(qW, qH, mx, my, mz);
                        for (int c = 0; c < 3; ++c)
                            symErr = std::max(symErr, std::fabs(lightV[a + c] - lightV[b + c]));
                    }
            ok = ok && finite && lightMax > 1e-4f && centerAvg > cornerAvg &&
                 cornerAvg > -1e-4f && symErr < 0.05f && farMax > 1e-4f &&
                 farMean > 0.0f && occCells > 0 && borderBad == 0 &&
                 moonMin >= 0.0f && moonMin < 0.999f && moonMax <= 1.0001f;
            char buf[360];
            std::snprintf(buf, sizeof buf,
                          "light_max=%.5f center_avg=%.5f corner_max=%.5f sym_err=%.6f "
                          "far_max=%.5f far_occ_mean=%.4f occ_cells=%d moon_min=%.5f "
                          "moon_max=%.5f finite=%d",
                          lightMax, centerAvg, cornerAvg, symErr, farMax, farMean,
                          occCells, moonMin, moonMax, finite ? 1 : 0);
            addCase("sim.light", ok, buf);
        } else {
            addCase("sim.light", false, "light_pass_failed=1");
        }
    }

    // -----------------------------------------------------------------------
    // measure_body diagnostic hook (reference measure_body)
    // -----------------------------------------------------------------------
    {
        bool ok = seedSimple(kBody, sim.bodyTex());
        SimBodyProbe pb;
        std::string e;
        ok = ok && sim.measureBody(&pb, &e);
        ok = ok && pb.finite && pb.inside > 0 && pb.nearSurface > 0 &&
             pb.burning > 0 && pb.minSd < 0.0f && pb.maxSd <= 10.0f;
        char buf[220];
        std::snprintf(buf, sizeof buf,
                      "inside=%d near=%d empty=%d burning=%d min=%.4g max=%.4g finite=%d",
                      pb.inside, pb.nearSurface, pb.empty, pb.burning,
                      pb.minSd, pb.maxSd, pb.finite ? 1 : 0);
        addCase("sim.probe.body", ok, buf);
    }

    // -----------------------------------------------------------------------
    // Pressure solver tests (t-fire-pressure)
    // -----------------------------------------------------------------------
    auto passMacDivergence = [&](const SimBlock& b, std::string* e) -> bool {
        Pass p(gpu, sim.kMacDivergence_);
        p.label("vel");
        p.params(b)
            .sampler(1, sim.vel(2), 1)
            .sampler(2, sim.prs(0), 2)
            .sampler(3, sim.bodyTex(), 3)
            .image(4, sim.prs(1))
            .image(5, sim.rhs());
        return p.dispatchForGrid(HW, HH, HD, e);
    };
    auto passMacProject = [&](const SimBlock& b, std::string* e) -> bool {
        Pass p(gpu, sim.kMacProject_);
        p.label("vel");
        p.params(b)
            .sampler(1, sim.prs(0), 1)
            .sampler(2, sim.rhs(), 2)
            .sampler(3, sim.vel(2), 3)
            .image(4, sim.vel(0));
        return p.dispatchForGrid(HW, HH, HD, e);
    };
    auto passVelDivergence = [&](const SimBlock& b, std::string* e) -> bool {
        Pass p(gpu, sim.kVelDivergence_);
        p.label("vel");
        p.params(b)
            .sampler(1, sim.vel(1), 1)
            .sampler(2, sim.prs(0), 2)
            .sampler(3, sim.bodyTex(), 3)
            .image(4, sim.prs(1))
            .image(5, sim.rhs());
        return p.dispatchForGrid(HW, HH, HD, e);
    };
    auto passVelProject = [&](const SimBlock& b, std::string* e) -> bool {
        Pass p(gpu, sim.kVelProject_);
        p.label("vel");
        p.params(b)
            .sampler(1, sim.prs(0), 1)
            .sampler(2, sim.rhs(), 2)
            .sampler(3, sim.vel(1), 3)
            .image(4, sim.vel(0));
        return p.dispatchForGrid(HW, HH, HD, e);
    };

    // MAC divergent synthetic field: projection lowers divergence, ends at
    // prs[0], deterministic; solid masks keep zero flux.
    {
        Config pc = cfg; // zeroForces base, solver mac
        pc.preset.solver = "mac";
        pc.preset.jacobi = 128;
        sim.resetClock();
        sim.setBodyState(SimBodyState{});
        auto seedPressure = [&]() -> bool {
            return seedSimple(kMacDiv, sim.vel(2)) &&
                   seedParam(kFill, sim.prs(0), makeVec4(0, 0, 0, 0)) &&
                   seedParam(kFill, sim.prs(1), makeVec4(0, 0, 0, 0)) &&
                   seedParam(kFill, sim.rhs(), makeVec4(0, 0, 0, 0));
        };
        const float expectedDiv = 3.0f * 0.35f;
        auto runMacPressure = [&](std::vector<float>& velOut,
                                  std::vector<float>& rhsOut,
                                  std::vector<float>& prsOut,
                                  SimDiagnostics& diag) -> bool {
            std::string e;
            seedPressure();
            const SimBlock b = sim.packParams(pc, 0.0);
            if (!passMacDivergence(b, &e)) return false;
            if (!sim.runJacobiIterations(b, pc.preset.jacobi, true, &e)) return false;
            if (!passMacProject(b, &e)) return false;
            if (!sim.measureDivergence(pc, &diag, &e)) return false;
            return readField(sim.vel(0), velOut) &&
                   readField(sim.rhs(), rhsOut) &&
                   readField(sim.prs(0), prsOut);
        };
        std::vector<float> velOut, rhsOut, prsOut;
        SimDiagnostics diag;
        bool ok = runMacPressure(velOut, rhsOut, prsOut, diag);
        float rhsMid = 0.0f, rhsMask = 0.0f, prsMid = 0.0f, ghostRhs = 0.0f, ghostPrs = 0.0f;
        auto idx1 = [&](int x, int y, int z) -> size_t {
            return ((size_t)z * (size_t)HH + (size_t)y) * (size_t)HW + (size_t)x;
        };
        if (ok) {
            const size_t mid = idx1(HW / 2, HH / 2, HD / 2);
            const size_t gidx = idx1(HW - 1, HH - 1, HD - 1);
            rhsMid = rhsOut[mid * 2];
            rhsMask = rhsOut[mid * 2 + 1];
            prsMid = prsOut[mid];
            ghostRhs = rhsOut[gidx * 2];
            ghostPrs = prsOut[gidx];
        }
        const bool divOk = diag.finite && diag.freeCells > 0 && diag.iterations == 128 &&
                           std::fabs(diag.divBefore - expectedDiv) < 0.1 &&
                           diag.divAfter <= diag.divBefore * 0.35 &&
                           diag.jacobiResid <= diag.divBefore * 0.6;
        bool finite = ok;
        if (ok) {
            for (float f : velOut) if (!std::isfinite(f)) finite = false;
            for (float f : rhsOut) if (!std::isfinite(f)) finite = false;
            for (float f : prsOut) if (!std::isfinite(f)) finite = false;
        }
        // Deterministic repeat.
        std::vector<float> vel2, rhs2, prs2;
        SimDiagnostics diag2;
        bool ok2 = ok && runMacPressure(vel2, rhs2, prs2, diag2);
        uint64_t h1 = ok ? fnv1a64(velOut.data(), velOut.size() * sizeof(float)) : 0;
        uint64_t h2 = ok2 ? fnv1a64(vel2.data(), vel2.size() * sizeof(float)) : 0;
        const bool detOk = ok2 && h1 != 0 && h1 == h2;

        // Solid body: masks and zero flux on solid-adjacent faces.
        SimBodyState body;
        body.min = Vec3{-2.0f, 0.0f, -4.0f};
        body.size = Vec3{8.0f, 8.0f, 8.0f};
        body.active = true;
        body.margin = 0.0f;
        sim.setBodyState(body);
        std::string e;
        bool solOk = seedSimple(kBody, sim.bodyTex()) && seedPressure();
        SimBlock sb = sim.packParams(pc, 0.0);
        solOk = solOk && passMacDivergence(sb, &e) &&
                sim.runJacobiIterations(sb, pc.preset.jacobi, true, &e) &&
                passMacProject(sb, &e);
        std::vector<float> solVel, solRhs, solPrs;
        SimDiagnostics solDiag;
        solOk = solOk && readField(sim.vel(0), solVel) &&
                readField(sim.rhs(), solRhs) &&
                sim.measureDivergence(pc, &solDiag, &e);
        int solidCells = 0, solidBad = 0, floorBad = 0;
        if (solOk) {
            for (int z = 0; z < HD; ++z)
                for (int y = 0; y < HH; ++y)
                    for (int x = 0; x < HW; ++x) {
                        const size_t i = texelIndex(HW, HH, x, y, z);
                        const size_t i1 = idx1(x, y, z);
                        const int mask = (int)std::lround(solRhs[i1 * 2 + 1]);
                        if (mask & 1) {
                            ++solidCells;
                            if (solVel[i] != 0.0f || solVel[i + 1] != 0.0f ||
                                solVel[i + 2] != 0.0f)
                                ++solidBad;
                        }
                        if (((mask & 2) != 0 || (mask & 1) != 0) && solVel[i] != 0.0f)
                            ++solidBad;
                        if (((mask & 8) != 0 || (mask & 1) != 0 || y == 0) &&
                            solVel[i + 1] != 0.0f)
                            ++solidBad;
                        if (((mask & 32) != 0 || (mask & 1) != 0) &&
                            solVel[i + 2] != 0.0f)
                            ++solidBad;
                        if (y == 0 && std::fabs(solVel[i + 1]) > 1e-6f) ++floorBad;
                    }
        }
        const bool maskOk = solOk && solidCells > 0 && solidBad == 0 && floorBad == 0 &&
                            solDiag.finite && solDiag.freeCells > 0 &&
                            solDiag.freeCells <= diag.freeCells && solDiag.divAfter < solDiag.divBefore;
        sim.setBodyState(SimBodyState{});
        ok = ok && divOk && finite && detOk && maskOk &&
             std::fabs(rhsMid - expectedDiv) < 0.05 && std::fabs(rhsMask) < 0.5f &&
             std::fabs(ghostRhs) < 1e-6f && std::fabs(ghostPrs) < 1e-6f &&
             std::fabs(prsMid) > 1e-5f;
        char buf[420];
        std::snprintf(buf, sizeof buf,
                      "div_before=%.5f div_after=%.5f div_after_pct=%.2f jacobi_resid=%.5f "
                      "jacobi_pct=%.2f free_cells=%d iters=%d rhs_mid=%.5f prs_mid=%.5f "
                      "solid_cells=%d solid_bad=%d floor_bad=%d body_free=%d deterministic=%d "
                      "hash=%016llx finite=%d",
                      diag.divBefore, diag.divAfter,
                      100.0 * diag.divAfter / std::max(diag.divBefore, 1e-9),
                      diag.jacobiResid,
                      100.0 * diag.jacobiResid / std::max(diag.divBefore, 1e-9),
                      diag.freeCells, diag.iterations, rhsMid, prsMid,
                      solidCells, solidBad, floorBad, solDiag.freeCells,
                      detOk ? 1 : 0, (unsigned long long)h1, finite ? 1 : 0);
        addCase("sim.pressure.mac", ok, buf);
    }
    // Colocada projection path (optional): finite and reduces divergence.
    {
        Config pc = cfg;
        pc.preset.solver = "colocada";
        pc.preset.jacobi = 24;
        sim.resetClock();
        sim.setBodyState(SimBodyState{});
        bool ok = seedSimple(kColDiv, sim.vel(1)) &&
                  seedParam(kFill, sim.prs(0), makeVec4(0, 0, 0, 0)) &&
                  seedParam(kFill, sim.prs(1), makeVec4(0, 0, 0, 0)) &&
                  seedParam(kFill, sim.rhs(), makeVec4(0, 0, 0, 0));
        std::string e;
        const SimBlock b = sim.packParams(pc, 0.0);
        ok = ok && passVelDivergence(b, &e) &&
             sim.runJacobiIterations(b, pc.preset.jacobi, false, &e) &&
             passVelProject(b, &e);
        SimDiagnostics diag;
        ok = ok && sim.measureDivergence(pc, &diag, &e);
        std::vector<float> velOut;
        if (ok) ok = readField(sim.vel(0), velOut);
        bool finite = ok;
        if (ok)
            for (float f : velOut) if (!std::isfinite(f)) finite = false;
        ok = ok && finite && diag.finite && diag.freeCells > 0 &&
             diag.divBefore > 0.5 && diag.divAfter < diag.divBefore * 0.9;
        char buf[280];
        std::snprintf(buf, sizeof buf,
                      "solver=colocada div_before=%.5f div_after=%.5f div_after_pct=%.2f "
                      "jacobi_resid=%.5f free_cells=%d iters=%d finite=%d",
                      diag.divBefore, diag.divAfter,
                      100.0 * diag.divAfter / std::max(diag.divBefore, 1e-9),
                      diag.jacobiResid, diag.freeCells, diag.iterations,
                      finite ? 1 : 0);
        addCase("sim.pressure.colocada", ok, buf);
    }

    // -----------------------------------------------------------------------
    // Velocity / force tests (MAC + colocada)
    // -----------------------------------------------------------------------
    const float invDt = 1.0f / (float)kSimDt;
    auto passMacAdvect = [&](const SimBlock& b, std::string* e) -> bool {
        Pass p(gpu, sim.kMacAdvect_);
        p.label("vel");
        p.params(b).sampler(1, sim.vel(0), 1).image(2, sim.vel(1));
        return p.dispatchForGrid(HW, HH, HD, e);
    };
    auto passMacCenter = [&](Field3D& src, Field3D& dst, std::string* e) -> bool {
        Pass p(gpu, sim.kMacCenter_);
        p.label("vel");
        p.sampler(0, src, 0).image(1, dst);
        return p.dispatchForGrid(HW, HH, HD, e);
    };
    auto passVelAdvect = [&](const SimBlock& b, std::string* e) -> bool {
        Pass p(gpu, sim.kVelAdvect_);
        p.label("vel");
        p.params(b).sampler(1, sim.vel(0), 1).image(2, sim.vel(1));
        return p.dispatchForGrid(HW, HH, HD, e);
    };
    auto passVelSources = [&](const SimBlock& b, Field3D& velSrc, Field3D& out,
                              std::string* e) -> bool {
        Pass p(gpu, sim.kVelSources_);
        p.label("vel");
        p.params(b)
            .sampler(1, velSrc, 1)
            .sampler(2, sim.gas(0), 2)
            .sampler(3, noise.noise, 3)
            .sampler(4, sim.bodyTex(), 4)
            .image(5, out);
        return p.dispatchForGrid(HW, HH, HD, e);
    };
    auto passVelCurl = [&](const SimBlock& b, Field3D& src, std::string* e) -> bool {
        Pass p(gpu, sim.kVelCurl_);
        p.label("vel");
        p.params(b).sampler(1, src, 1).image(2, sim.curl());
        return p.dispatchForGrid(HW, HH, HD, e);
    };
    auto passVelConfine = [&](const SimBlock& b, Field3D& src, Field3D& out,
                              std::string* e) -> bool {
        Pass p(gpu, sim.kVelConfine_);
        p.label("vel");
        p.params(b)
            .sampler(1, sim.curl(), 1)
            .sampler(2, src, 2)
            .sampler(3, sim.gas(0), 3)
            .sampler(4, noise.noise, 4)
            .image(5, out);
        return p.dispatchForGrid(HW, HH, HD, e);
    };
    auto passMacToFaces = [&](const SimBlock& b, std::string* e) -> bool {
        Pass p(gpu, sim.kMacToFaces_);
        p.label("vel");
        p.params(b)
            .sampler(1, sim.vel(1), 1)
            .sampler(2, sim.centered(0), 2)
            .sampler(3, sim.centered(2), 3)
            .sampler(4, sim.bodyTex(), 4)
            .image(5, sim.vel(2));
        return p.dispatchForGrid(HW, HH, HD, e);
    };

    // --- MAC/colocada constant velocity advection + mac_center ---
    {
        Config vc = cfg;
        sim.resetClock();
        sim.setBodyState(SimBodyState{});
        bool ok = true;
        std::string e;
        // MAC faces
        ok = ok && seedParam(kFill, sim.vel(0), makeVec4(2.0f, 3.0f, 4.0f, 0.0f));
        SimBlock b = sim.packParams(vc, 0.0);
        ok = ok && passMacAdvect(b, &e);
        std::vector<float> out;
        ok = ok && readField(sim.vel(1), out);
        float macErr = 0.0f;
        if (ok) {
            for (size_t i = 0; i < out.size(); i += 4) {
                macErr = std::max(macErr, std::fabs(out[i] - 2.0f));
                macErr = std::max(macErr, std::fabs(out[i + 1] - 3.0f));
                macErr = std::max(macErr, std::fabs(out[i + 2] - 4.0f));
            }
        }
        bool centerRun = ok && passMacCenter(sim.vel(1), sim.centered(0), &e);
        std::vector<float> cOut;
        bool centerRead = centerRun && readField(sim.centered(0), cOut);
        float centerErr = 0.0f;
        if (centerRead) {
            for (size_t i = 0; i < cOut.size(); i += 4) {
                centerErr = std::max(centerErr, std::fabs(cOut[i] - 2.0f));
                centerErr = std::max(centerErr, std::fabs(cOut[i + 1] - 3.0f));
                centerErr = std::max(centerErr, std::fabs(cOut[i + 2] - 4.0f));
                centerErr = std::max(centerErr, std::fabs(cOut[i + 3]));
            }
        }
        // Colocada advection
        bool coloc = seedParam(kFill, sim.vel(0), makeVec4(2.0f, 3.0f, 4.0f, 0.0f)) &&
                     passVelAdvect(b, &e);
        std::vector<float> colOut;
        bool colRead = coloc && readField(sim.vel(1), colOut);
        float colErr = 0.0f;
        if (colRead) {
            for (size_t i = 0; i < colOut.size(); i += 4) {
                colErr = std::max(colErr, std::fabs(colOut[i] - 2.0f));
                colErr = std::max(colErr, std::fabs(colOut[i + 1] - 3.0f));
                colErr = std::max(colErr, std::fabs(colOut[i + 2] - 4.0f));
            }
        }
        ok = ok && centerRead && colRead && macErr < 0.02f && centerErr < 0.02f &&
             colErr < 0.02f;
        char buf[240];
        std::snprintf(buf, sizeof buf,
                      "mac_err=%.5f center_err=%.5f colocada_err=%.5f v=(2,3,4)",
                      macErr, centerErr, colErr);
        addCase("sim.vel.advect", ok, buf);
    }
    // --- analytic curl on linear shear field ---
    {
        Config vc = cfg;
        sim.resetClock();
        bool ok = seedSimple(kShear, sim.centered(1));
        SimBlock b = sim.packParams(vc, 0.0);
        std::string e;
        ok = ok && passVelCurl(b, sim.centered(1), &e);
        std::vector<float> curlOut;
        ok = ok && readField(sim.curl(), curlOut);
        float maxErr = 0.0f, czMid = 0.0f;
        int interior = 0;
        if (ok) {
            for (int z = 1; z < HD - 1; ++z)
                for (int y = 1; y < HH - 1; ++y)
                    for (int x = 1; x < HW - 1; ++x) {
                        const size_t i = texelIndex(HW, HH, x, y, z);
                        maxErr = std::max(maxErr, std::fabs(curlOut[i]));
                        maxErr = std::max(maxErr, std::fabs(curlOut[i + 1]));
                        maxErr = std::max(maxErr, std::fabs(curlOut[i + 2] - 2.0f));
                        maxErr = std::max(maxErr, std::fabs(curlOut[i + 3] - 2.0f));
                        ++interior;
                    }
            czMid = curlOut[texelIndex(HW, HH, HW / 2, HH / 2, HD / 2) + 2];
        }
        ok = ok && interior > 0 && maxErr < 0.05f;
        char buf[160];
        std::snprintf(buf, sizeof buf,
                      "interior_cells=%d expected=(0,0,2) cz_mid=%.4f max_err=%.5f",
                      interior, czMid, maxErr);
        addCase("sim.vel.curl", ok, buf);
    }
    // --- vorticity confinement increases swirl, zero confine is identity ---
    {
        Config zeroC = cfg;
        Config confC = cfg;
        confC.sim.confine = 18.0f;
        sim.resetClock();
        bool ok = seedSimple(kVortex, sim.centered(1));
        std::vector<float> inVec;
        ok = ok && readField(sim.centered(1), inVec);
        std::string e;
        SimBlock bZero = sim.packParams(zeroC, 0.0);
        SimBlock bConf = sim.packParams(confC, 0.0);
        ok = ok && passVelCurl(bZero, sim.centered(1), &e);
        ok = ok && passVelConfine(bZero, sim.centered(1), sim.centered(2), &e);
        std::vector<float> outZero;
        ok = ok && readField(sim.centered(2), outZero);
        ok = ok && passVelConfine(bConf, sim.centered(1), sim.centered(2), &e);
        std::vector<float> outConf;
        bool confRead = ok && readField(sim.centered(2), outConf);
        float idErr = 0.0f, inMax = 0.0f, confMax = 0.0f, zeroMax = 0.0f;
        bool finite = true;
        if (ok && confRead) {
            for (size_t i = 0; i < inVec.size(); i += 4) {
                for (int c = 0; c < 4; ++c) {
                    if (!std::isfinite(outZero[i + c]) || !std::isfinite(outConf[i + c]))
                        finite = false;
                    idErr = std::max(idErr, std::fabs(outZero[i + c] - inVec[i + c]));
                }
                const float si = std::sqrt(inVec[i] * inVec[i] + inVec[i + 1] * inVec[i + 1] +
                                           inVec[i + 2] * inVec[i + 2]);
                const float sz = std::sqrt(outZero[i] * outZero[i] + outZero[i + 1] * outZero[i + 1] +
                                           outZero[i + 2] * outZero[i + 2]);
                const float sc = std::sqrt(outConf[i] * outConf[i] + outConf[i + 1] * outConf[i + 1] +
                                           outConf[i + 2] * outConf[i + 2]);
                inMax = std::max(inMax, si);
                zeroMax = std::max(zeroMax, sz);
                confMax = std::max(confMax, sc);
            }
        }
        ok = ok && confRead && finite && idErr < 0.005f && inMax > 0.05f &&
             confMax > inMax * 1.001f;
        char buf[200];
        std::snprintf(buf, sizeof buf,
                      "input_max=%.5f confine0_max=%.5f confine18_max=%.5f "
                      "identity_err=%.6f finite=%d",
                      inMax, zeroMax, confMax, idErr, finite ? 1 : 0);
        addCase("sim.vel.confine", ok, buf);
    }
    // --- buoyant plume acceleration (sources direct + full MAC chain) ---
    {
        Config bc = cfg;
        bc.sim = zeroForces;
        bc.sim.buoyancy = 3.4f;
        bc.sim.weight = 0.05f;
        sim.resetClock();
        sim.setBodyState(SimBodyState{});
        bool ok = seedParam(kFill, sim.centered(0), makeVec4(0, 0, 0, 0)) &&
                  seedParam(kFill, sim.gas(0), makeVec4(0.0f, 1.0f, 0.0f, 0.0f));
        std::string e;
        SimBlock b = sim.packParams(bc, 0.0);
        ok = ok && passVelSources(b, sim.centered(0), sim.centered(1), &e);
        std::vector<float> srcOut;
        ok = ok && readField(sim.centered(1), srcOut);
        const float expectedA = 3.4f * 1.0f * (float)kSimDt;
        const size_t mid = texelIndex(HW, HH, HW / 2, HH / 2, HD / 2);
        float srcY = ok ? srcOut[mid + 1] : 0.0f;
        float srcX = ok ? srcOut[mid] : 0.0f;
        float srcZ = ok ? srcOut[mid + 2] : 0.0f;
        // Full MAC pipeline: advect -> center -> sources -> curl -> confine ->
        // faces -> identity projection -> center final.
        bool fullOk = ok;
        for (int i = 0; i < 3 && fullOk; ++i) {
            fullOk = seedParam(kFill, sim.vel(i), makeVec4(0, 0, 0, 0));
            fullOk = fullOk && seedParam(kFill, sim.centered(i), makeVec4(0, 0, 0, 0));
        }
        fullOk = fullOk && seedParam(kFill, sim.gas(0), makeVec4(0.0f, 1.0f, 0.0f, 0.0f)) &&
                 seedParam(kFill, sim.prs(0), makeVec4(0, 0, 0, 0)) &&
                 seedParam(kFill, sim.prs(1), makeVec4(0, 0, 0, 0)) &&
                 seedParam(kFill, sim.rhs(), makeVec4(0, 0, 0, 0));
        std::string fe;
        fullOk = fullOk && sim.runVelocityPasses(bc, b, &fe);
        std::vector<float> fullC, fullV;
        fullOk = fullOk && readField(sim.centered(0), fullC) &&
                 readField(sim.vel(0), fullV);
        float fullCY = fullOk ? fullC[mid + 1] : 0.0f;
        uint32_t faceMid = fullOk ? (uint32_t)(texelIndex(HW, HH, HW / 2, HH / 2, HD / 2) / 4) : 0;
        float faceY = fullOk ? fullV[(size_t)faceMid * 4 + 1] : 0.0f;
        float maxSpeed = 0.0f;
        bool finite = true;
        if (fullOk) {
            for (size_t i = 0; i < fullC.size(); i += 4) {
                for (int c = 0; c < 4; ++c)
                    if (!std::isfinite(fullC[i + c]) || !std::isfinite(fullV[i + c]))
                        finite = false;
                maxSpeed = std::max(maxSpeed, std::sqrt(fullC[i] * fullC[i] +
                                                        fullC[i + 1] * fullC[i + 1] +
                                                        fullC[i + 2] * fullC[i + 2]));
            }
        }
        ok = ok && fullOk && finite && std::fabs(srcX) < 0.01f && std::fabs(srcZ) < 0.01f &&
             std::fabs(srcY - expectedA) < 0.003f &&
             std::fabs(fullCY - expectedA) < 0.008f && faceY > 0.01f &&
             maxSpeed < 200.0f;
        char buf[240];
        std::snprintf(buf, sizeof buf,
                      "expected_ay=%.5f source_ay=%.5f source_ax=%.5f source_az=%.5f "
                      "full_center_ay=%.5f full_face_y=%.5f max_speed=%.4f finite=%d",
                      expectedA, srcY, srcX, srcZ, fullCY, faceY, maxSpeed,
                      finite ? 1 : 0);
        addCase("sim.vel.buoyancy", ok, buf);
    }
    // --- optional colocada solver: full chain stable/finite, differs from MAC ---
    {
        Config mc = cfg; // zeroForces base, solver mac
        mc.preset.solver = "mac";
        mc.sim = zeroForces;
        mc.sim.buoyancy = 3.4f;
        mc.sim.weight = 0.05f;
        Config cc = mc;
        cc.preset.solver = "colocada";
        sim.resetClock();
        sim.setBodyState(SimBodyState{});
        auto runFull = [&](const Config& c, std::vector<float>& velOut) -> bool {
            bool ok = true;
            for (int i = 0; i < 3 && ok; ++i) {
                ok = seedParam(kFill, sim.vel(i), makeVec4(0, 0, 0, 0));
                ok = ok && seedParam(kFill, sim.centered(i), makeVec4(0, 0, 0, 0));
            }
            ok = ok && seedParam(kFill, sim.gas(0), makeVec4(0.0f, 1.0f, 0.0f, 0.0f)) &&
                 seedParam(kFill, sim.prs(0), makeVec4(0, 0, 0, 0)) &&
                 seedParam(kFill, sim.prs(1), makeVec4(0, 0, 0, 0)) &&
                 seedParam(kFill, sim.rhs(), makeVec4(0, 0, 0, 0));
            SimBlock b = sim.packParams(c, 0.0);
            std::string e;
            ok = ok && sim.runVelocityPasses(c, b, &e);
            ok = ok && readField(sim.vel(0), velOut);
            return ok;
        };
        std::vector<float> macV, colV;
        bool okMac = runFull(mc, macV);
        bool okCol = okMac && runFull(cc, colV);
        bool finite = okCol;
        const size_t mid = texelIndex(HW, HH, HW / 2, HH / 2, HD / 2);
        const size_t floorMid = texelIndex(HW, HH, HW / 2, 0, HD / 2);
        float macMidY = okMac ? macV[mid + 1] : 0.0f;
        float colMidY = okCol ? colV[mid + 1] : 0.0f;
        float macFloorY = okMac ? macV[floorMid + 1] : -1.0f;
        float colFloorY = okCol ? colV[floorMid + 1] : -1.0f;
        uint64_t macHash = okMac ? fnv1a64(macV.data(), macV.size() * sizeof(float)) : 0;
        uint64_t colHash = okCol ? fnv1a64(colV.data(), colV.size() * sizeof(float)) : 0;
        if (okCol) {
            for (float f : colV) {
                if (!std::isfinite(f)) finite = false;
            }
        }
        const float expectedA = 3.4f * (float)kSimDt;
        bool ok = okMac && okCol && finite && macHash != 0 && colHash != 0 &&
                  macHash != colHash && std::fabs(colMidY - expectedA) < 0.008f &&
                  std::fabs(macFloorY) < 1e-4f && colFloorY > 0.01f;
        char buf[240];
        std::snprintf(buf, sizeof buf,
                      "mac_center_ay=%.5f colocada_ay=%.5f mac_floor_y=%.5f "
                      "colocada_floor_y=%.5f differs=%d finite=%d mac_hash=%016llx col_hash=%016llx",
                      macMidY, colMidY, macFloorY, colFloorY,
                      macHash != colHash ? 1 : 0, finite ? 1 : 0,
                      (unsigned long long)macHash, (unsigned long long)colHash);
        addCase("sim.vel.colocada", ok, buf);
    }
    // --- body bounce and solid face mask ---
    {
        Config bc = cfg;
        bc.sim = zeroForces;
        bc.sim.wrap = 0.0f;
        SimBodyState body;
        body.min = Vec3{-2.0f, 0.0f, -4.0f};
        body.size = Vec3{8.0f, 8.0f, 8.0f};
        body.active = true;
        body.margin = 0.0f;
        body.wrapGain = 1.0f;
        sim.resetClock();
        sim.setBodyState(body);
        bool ok = seedSimple(kBody, sim.bodyTex()) &&
                  seedParam(kFill, sim.centered(0), makeVec4(-1.0f, 0.0f, 0.0f, 0.0f)) &&
                  seedParam(kFill, sim.gas(0), makeVec4(0, 0, 0, 0));
        std::string e;
        SimBlock b = sim.packParams(bc, 0.0);
        ok = ok && passVelSources(b, sim.centered(0), sim.centered(1), &e);
        std::vector<float> out0, out1;
        bool read0 = ok && readField(sim.centered(1), out0);
        body.bounce = 1.0f;
        sim.setBodyState(body);
        b = sim.packParams(bc, 0.0);
        bool run1 = ok && passVelSources(b, sim.centered(0), sim.centered(1), &e);
        bool read1 = run1 && readField(sim.centered(1), out1);
        float maxRad0 = -10.0f, maxRad1 = -10.0f, maxIn0 = 0.0f, maxIn1 = 0.0f;
        bool finite = true;
        if (read0 && read1) {
            for (int z = 0; z < HD; ++z) {
                const float wz = bmin.z + ((float)z + 0.5f) / (float)HD * bsize.z;
                for (int y = 0; y < HH; ++y) {
                    const float wy = bmin.y + ((float)y + 0.5f) / (float)HH * bsize.y;
                    for (int x = 0; x < HW; ++x) {
                        const float wx = bmin.x + ((float)x + 0.5f) / (float)HW * bsize.x;
                        const size_t i = texelIndex(HW, HH, x, y, z);
                        for (int c = 0; c < 4; ++c) {
                            if (!std::isfinite(out0[i + c]) || !std::isfinite(out1[i + c]))
                                finite = false;
                        }
                        const float dx = wx - 2.0f, dy = wy - 4.0f, dz = wz - 0.0f;
                        const float r = std::sqrt(dx * dx + dy * dy + dz * dz);
                        if (r > 1.50f && r < 1.90f && dx > 0.5f) {
                            // Front (+x) shell: the seeded -x flow is inward
                            // here, so radial velocity measures bounce/removal.
                            const float nx = dx / r, ny = dy / r, nz = dz / r;
                            const float r0 = out0[i] * nx + out0[i + 1] * ny + out0[i + 2] * nz;
                            const float r1 = out1[i] * nx + out1[i + 1] * ny + out1[i + 2] * nz;
                            maxRad0 = std::max(maxRad0, r0);
                            maxRad1 = std::max(maxRad1, r1);
                        }
                        if (r < 1.0f) {
                            maxIn0 = std::max(maxIn0, std::sqrt(out0[i] * out0[i] +
                                                                out0[i + 1] * out0[i + 1] +
                                                                out0[i + 2] * out0[i + 2]));
                            maxIn1 = std::max(maxIn1, std::sqrt(out1[i] * out1[i] +
                                                                out1[i + 1] * out1[i + 1] +
                                                                out1[i + 2] * out1[i + 2]));
                        }
                    }
                }
            }
        }
        // Solid faces zeroed by mac_to_faces; floor face y zeroed.
        bool faceOk = read0 && read1 &&
                      seedParam(kFill, sim.vel(1), makeVec4(1, 1, 1, 0)) &&
                      seedParam(kFill, sim.centered(0), makeVec4(0, 0, 0, 0)) &&
                      seedParam(kFill, sim.centered(2), makeVec4(0, 0, 0, 0));
        body.bounce = 0.0f;
        sim.setBodyState(body);
        b = sim.packParams(bc, 0.0);
        faceOk = faceOk && passMacToFaces(b, &e);
        std::vector<float> faceOut;
        faceOk = faceOk && readField(sim.vel(2), faceOut);
        int solidBad = 0, floorBad = 0;
        float farFace = 0.0f;
        if (faceOk) {
            for (int z = 0; z < HD; ++z) {
                const float wz = bmin.z + ((float)z + 0.5f) / (float)HD * bsize.z;
                for (int y = 0; y < HH; ++y) {
                    const float wy = bmin.y + ((float)y + 0.5f) / (float)HH * bsize.y;
                    for (int x = 0; x < HW; ++x) {
                        const float wx = bmin.x + ((float)x + 0.5f) / (float)HW * bsize.x;
                        const size_t i = texelIndex(HW, HH, x, y, z);
                        const float dx = wx - 2.0f, dy = wy - 4.0f, dz = wz;
                        const float r = std::sqrt(dx * dx + dy * dy + dz * dz);
                        if (r < 0.9f) {
                            if (faceOut[i] != 0.0f || faceOut[i + 1] != 0.0f ||
                                faceOut[i + 2] != 0.0f)
                                ++solidBad;
                        }
                        if (y == 0 && std::fabs(faceOut[i + 1]) > 1.0e-4f) ++floorBad;
                        if (r > 3.0f && y > 1) {
                            farFace = std::max(farFace,
                                               std::min(std::min(faceOut[i], faceOut[i + 1]),
                                                        faceOut[i + 2]));
                        }
                    }
                }
            }
        }
        bool bounceOk = read0 && read1 && finite && maxRad0 <= 0.002f &&
                        maxRad1 > 0.15f && maxRad1 > maxRad0 + 0.10f &&
                        maxIn0 < 0.002f && maxIn1 < 0.002f;
        bool maskOk = faceOk && solidBad == 0 && floorBad == 0 && farFace > 0.9f &&
                      farFace < 1.1f;
        ok = bounceOk && maskOk;
        char buf[300];
        std::snprintf(buf, sizeof buf,
                      "bounce0_max_radial=%.4f bounce1_max_radial=%.4f inside_max=%.6f "
                      "finite=%d solid_bad=%d floor_bad=%d far_face=%.4f",
                      maxRad0, maxRad1, std::max(maxIn0, maxIn1), finite ? 1 : 0,
                      solidBad, floorBad, farFace);
        addCase("sim.vel.body", ok, buf);
    }
    // --- finite multi-step default MAC pipeline (full chain, no sync in loop) ---
    {
        sim.resetClock();
        sim.setBodyState(SimBodyState{});
        Config fc = makeTestConfig(true, "mac", "centro");
        bool ok = seedParam(kFar, sim.lightFar(0), makeVec4(0, 0, 0, 0)) &&
                  seedParam(kFill, sim.gas(0), makeVec4(0.25f, 1.0f, 0.3f, 0.05f)) &&
                  seedParam(kFill, sim.centered(0), makeVec4(0.1f, 0.0f, 0.0f, 0.0f)) &&
                  seedParam(kFill, sim.vel(0), makeVec4(0.1f, 0.0f, 0.0f, 0.0f));
        // Clear other scratch fields so the chain starts deterministic.
        ok = ok && seedParam(kFill, sim.centered(1), makeVec4(0, 0, 0, 0)) &&
             seedParam(kFill, sim.centered(2), makeVec4(0, 0, 0, 0)) &&
             seedParam(kFill, sim.vel(1), makeVec4(0, 0, 0, 0)) &&
             seedParam(kFill, sim.vel(2), makeVec4(0, 0, 0, 0)) &&
             seedParam(kFill, sim.prs(0), makeVec4(0, 0, 0, 0)) &&
             seedParam(kFill, sim.prs(1), makeVec4(0, 0, 0, 0)) &&
             seedParam(kFill, sim.rhs(), makeVec4(0, 0, 0, 0));
        std::string e;
        for (int i = 0; i < 3 && ok; ++i) {
            if (!sim.step(fc, &e)) ok = false;
        }
        std::vector<float> g, v, c, curlV, prsV, rhsV;
        bool readOk = ok && readField(sim.gas(0), g) && readField(sim.vel(0), v) &&
                      readField(sim.centered(0), c) && readField(sim.curl(), curlV) &&
                      readField(sim.prs(0), prsV) && readField(sim.rhs(), rhsV);
        bool finite = readOk;
        bool gasNonneg = true;
        float gasMax = 0.0f, velMax = 0.0f;
        if (readOk) {
            auto scan = [&](const std::vector<float>& x, bool nonneg, float* mx) {
                for (size_t i = 0; i < x.size(); ++i) {
                    if (!std::isfinite(x[i])) finite = false;
                    if (nonneg && x[i] < -1e-4f) gasNonneg = false;
                    if (mx) *mx = std::max(*mx, std::fabs(x[i]));
                }
            };
            scan(g, true, &gasMax);
            scan(v, false, &velMax);
            scan(c, false, nullptr);
            scan(curlV, false, nullptr);
            scan(prsV, false, nullptr);
            scan(rhsV, false, nullptr);
        }
        ok = finite && gasNonneg && gasMax > 0.02f && gasMax < 10.0f &&
             velMax > 0.01f && velMax < 250.0f && sim.frame() == 3;
        uint64_t fhash = readOk ? fnv1a64(g.data(), g.size() * sizeof(float)) : 0;
        if (readOk) {
            fhash = fnv1a64(v.data(), v.size() * sizeof(float), fhash);
            fhash = fnv1a64(c.data(), c.size() * sizeof(float), fhash);
        }
        char buf[240];
        std::snprintf(buf, sizeof buf,
                      "steps=3 frame=%llu gas_max=%.4f vel_max=%.4f gas_nonneg=%d "
                      "finite=%d pressure=mac_jacobi hash=%016llx",
                      (unsigned long long)sim.frame(), gasMax, velMax,
                      gasNonneg ? 1 : 0, finite ? 1 : 0,
                      (unsigned long long)fhash);
        addCase("sim.vel.finite", ok, buf);
    }

    return report;
}

} // namespace labfire

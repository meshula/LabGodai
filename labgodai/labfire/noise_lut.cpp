#include "noise_lut.h"

#include <labgl/labgl_dispatch.h>
#include <labgl/labgl_redefine.h>
#include <labgl/gl.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace labfire {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kTau = 6.28318530717958647692;

struct V3f {
    float x = 0.0f, y = 0.0f, z = 0.0f;
};

float dotV3(const V3f& a, const V3f& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
V3f crossV3(const V3f& a, const V3f& b)
{
    return V3f{a.y * b.z - a.z * b.y,
               a.z * b.x - a.x * b.z,
               a.x * b.y - a.y * b.x};
}
float lenV3(const V3f& a) { return std::sqrt(dotV3(a, a)); }
float lenSqV3(const V3f& a) { return dotV3(a, a); }

struct Mulberry32 {
    uint32_t a = 0;
    explicit Mulberry32(uint32_t seed) : a(seed) {}
    double next()
    {
        a += 0x6D2B79F5u;
        uint32_t t = a;
        t = (t ^ (t >> 15)) * (t | 1u);
        t = t ^ (t + ((t ^ (t >> 7)) * (t | 61u)));
        return double(t ^ (t >> 14)) / 4294967296.0;
    }
};

double roundJs(double x)
{
    return std::floor(x + 0.5);
}

double smoothstepD(double edge0, double edge1, double x)
{
    double t = std::clamp((x - edge0) / (edge1 - edge0), 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

double bbG(double x, double mu, double s1, double s2)
{
    const double t = (x - mu) / (x < mu ? s1 : s2);
    return std::exp(-0.5 * t * t);
}

void bbCieXyz(double lambda, double& X, double& Y, double& Z)
{
    X = 1.056 * bbG(lambda, 599.8, 37.9, 31.0) +
        0.362 * bbG(lambda, 442.0, 16.0, 26.7) -
        0.065 * bbG(lambda, 501.1, 20.4, 26.2);
    Y = 0.821 * bbG(lambda, 568.8, 46.9, 40.5) +
        0.286 * bbG(lambda, 530.9, 16.3, 31.1);
    Z = 1.217 * bbG(lambda, 437.0, 11.8, 36.0) +
        0.681 * bbG(lambda, 459.0, 26.0, 13.8);
}

const char* kNoiseRawMsl = R"MSL(
#include <metal_stdlib>
using namespace metal;
struct Waves { float4 v[209]; };
constant float TAU = 6.28318530717959;
kernel void compute_main(constant Waves& W [[buffer(1)]],
                         texture3d<float, access::write> dst [[texture(0)]],
                         uint3 c [[thread_position_in_grid]])
{
    uint3 N = uint3(dst.get_width(), dst.get_height(), dst.get_depth());
    if (any(c >= N)) return;
    float3 p = float3(c) / float3(N);
    float3 v = float3(0.0);
    for (int i = 0; i < 64; ++i) {
        v += W.v[i].xyz * sin(TAU * dot(W.v[i].xyz, p) + W.v[i].w);
    }
    float sc = 0.0;
    for (int i = 0; i < 40; ++i) {
        float4 kp = W.v[128 + i];
        sc += W.v[168 + i].x * sin(TAU * dot(kp.xyz, p) + kp.w);
    }
    dst.write(float4(v, sc), c);
}
)MSL";

const char* kNoiseNormMsl = R"MSL(
#include <metal_stdlib>
using namespace metal;
struct Waves { float4 v[209]; };
kernel void compute_main(constant Waves& W [[buffer(1)]],
                         texture3d<float, access::write> dst [[texture(0)]],
                         texture3d<float> src [[texture(1)]],
                         uint3 c [[thread_position_in_grid]])
{
    uint3 N = uint3(dst.get_width(), dst.get_height(), dst.get_depth());
    if (any(c >= N)) return;
    float4 raw = src.read(c, 0);
    float4 nrm = W.v[208];
    dst.write(float4(raw.xyz / nrm.x * 0.5 + 0.5, raw.w / nrm.y * 0.5 + 0.5), c);
}
)MSL";

const char* kBindSmokeMsl = R"MSL(
#include <metal_stdlib>
using namespace metal;
kernel void compute_main(texture3d<float> noise_tex [[texture(0)]],
                         sampler noise_smp [[sampler(0)]],
                         texture3d<float> lut_tex [[texture(1)]],
                         sampler lut_smp [[sampler(1)]],
                         texture3d<float, access::write> out [[texture(2)]],
                         uint3 gid [[thread_position_in_grid]])
{
    if (gid.x >= 4 || gid.y >= 4 || gid.z >= 1) return;
    float nA = noise_tex.sample(noise_smp, float3(0.125, 0.125, 0.5), level(0.0)).a;
    float nB = noise_tex.sample(noise_smp, float3(1.125, 2.125, 0.5), level(0.0)).a;
    float4 lut1 = lut_tex.sample(lut_smp, float3(0.5, 0.5, 0.5), level(0.0));
    float4 lut2 = lut_tex.sample(lut_smp, float3(1.0, 0.5, 0.5), level(0.0));
    if (gid.x == 0 && gid.y == 0) out.write(float4(nA, nB, nA, nB), gid);
    else if (gid.x == 1 && gid.y == 0) out.write(lut1, gid);
    else if (gid.x == 2 && gid.y == 0) out.write(lut2, gid);
    else out.write(float4(0.0), gid);
}
)MSL";

Color3f sampleLutLinear(const std::vector<float>& texels, int size, double t)
{
    if (size <= 0 || texels.size() < size_t(size) * 4u) return Color3f{};
    const double u = std::clamp(t / double(kLutTmax), 0.0, 1.0);
    const double pos = u * double(size) - 0.5;
    const int i0 = int(std::floor(pos));
    const double f = pos - double(i0);
    auto fetch = [&](int i, int c) -> double {
        const int ci = std::clamp(i, 0, size - 1);
        return texels[size_t(ci) * 4u + size_t(c)];
    };
    return Color3f{
        float(fetch(i0, 0) * (1.0 - f) + fetch(i0 + 1, 0) * f),
        float(fetch(i0, 1) * (1.0 - f) + fetch(i0 + 1, 1) * f),
        float(fetch(i0, 2) * (1.0 - f) + fetch(i0 + 1, 2) * f),
    };
}

bool lutSampleNear(const Color3f& got, const Color3f& expected)
{
    auto ch = [](float a, float b) {
        const double tol = std::max(0.005, 0.01 * std::fabs(double(b)));
        return std::fabs(double(a) - double(b)) <= tol;
    };
    return ch(got.r, expected.r) && ch(got.g, expected.g) && ch(got.b, expected.b);
}

} // namespace

// ---------------------------------------------------------------------------
// CPU helpers
// ---------------------------------------------------------------------------

float blackbodyG(double x, double mu, double s1, double s2)
{
    return float(bbG(x, mu, s1, s2));
}

Color3f blackbodyRgb(double kelvin)
{
    double X = 0.0, Y = 0.0, Z = 0.0;
    const double c2 = 1.4388e7; // nm*K
    for (int i = 0; i <= 80; ++i) {
        const double l = 380.0 + 5.0 * double(i);
        const double planck = 1.0 / (std::pow(l, 5.0) * (std::exp(c2 / (l * kelvin)) - 1.0));
        double cx = 0.0, cy = 0.0, cz = 0.0;
        bbCieXyz(l, cx, cy, cz);
        X += cx * planck;
        Y += cy * planck;
        Z += cz * planck;
    }
    const double r = std::max(3.2406 * X - 1.5372 * Y - 0.4986 * Z, 0.0);
    const double g = std::max(-0.9689 * X + 1.8758 * Y + 0.0415 * Z, 0.0);
    const double b = std::max(0.0557 * X - 0.2040 * Y + 1.0570 * Z, 0.0);
    const double m = std::max(std::max(r, g), std::max(b, 1e-30));
    return Color3f{float(r / m), float(g / m), float(b / m)};
}

Color3f blackbodyFireColor(double t)
{
    const Color3f c = blackbodyRgb(800.0 + t * 1100.0);
    const double on = smoothstepD(0.1, 0.4, t);
    const double intensity = on * std::pow(t, 2.2) * (1.0 + 0.9 * t * t);
    const double sat = smoothstepD(0.2, 0.9, t);
    return Color3f{
        float(double(c.r) * intensity),
        float(double(c.g) * (0.72 + 0.28 * sat) * intensity),
        float(double(c.b) * (0.5 + 0.5 * sat) * intensity),
    };
}

uint16_t floatToHalf(float f)
{
    uint32_t x = 0;
    std::memcpy(&x, &f, sizeof x);
    const uint32_t sign = (x >> 16) & 0x8000u;
    const uint32_t mant = x & 0x007fffffu;
    int exp = int((x >> 23) & 0xffu) - 127 + 15;
    if (exp <= 0) {
        if (exp < -10) return uint16_t(sign);
        const uint32_t m = mant | 0x00800000u;
        const int shift = 14 - exp;
        uint32_t h = m >> shift;
        const uint32_t rem = m & ((1u << shift) - 1u);
        const uint32_t half = 1u << (shift - 1);
        if (rem > half || (rem == half && (h & 1u))) ++h;
        return uint16_t(sign | h);
    }
    if (exp >= 31) return uint16_t(sign | 0x7c00u);
    uint32_t h = sign | (uint32_t(exp) << 10) | (mant >> 13);
    const uint32_t rem = mant & 0x1fffu;
    if (rem > 0x1000u || (rem == 0x1000u && (h & 1u))) ++h;
    return uint16_t(h);
}

float halfToFloat(uint16_t h)
{
    const uint32_t sign = uint32_t(h & 0x8000u) << 16;
    uint32_t exp = (h >> 10) & 0x1fu;
    uint32_t mant = h & 0x3ffu;
    uint32_t out = 0;
    if (exp == 0) {
        if (mant == 0) {
            out = sign;
        } else {
            exp = 1;
            while ((mant & 0x400u) == 0) {
                mant <<= 1;
                --exp;
            }
            mant &= 0x3ffu;
            out = sign | ((exp + 127 - 15) << 23) | (mant << 13);
        }
    } else if (exp == 31) {
        out = sign | 0x7f800000u | (mant << 13);
    } else {
        out = sign | ((exp + 127 - 15) << 23) | (mant << 13);
    }
    float f = 0.0f;
    std::memcpy(&f, &out, sizeof f);
    return f;
}

uint64_t fnv1a64(const void* data, size_t bytes, uint64_t basis)
{
    const uint8_t* p = static_cast<const uint8_t*>(data);
    uint64_t h = basis;
    for (size_t i = 0; i < bytes; ++i) {
        h ^= uint64_t(p[i]);
        h *= 1099511628211ull;
    }
    return h;
}

std::vector<uint16_t> buildBlackbodyLutHalf(int size)
{
    std::vector<uint16_t> out;
    if (size <= 0) return out;
    out.resize(size_t(size) * 4u);
    for (int i = 0; i < size; ++i) {
        const double t = size > 1 ? (double(i) / double(size - 1)) * double(kLutTmax) : 0.0;
        const Color3f c = blackbodyFireColor(t);
        out[size_t(i) * 4u + 0u] = floatToHalf(c.r);
        out[size_t(i) * 4u + 1u] = floatToHalf(c.g);
        out[size_t(i) * 4u + 2u] = floatToHalf(c.b);
        out[size_t(i) * 4u + 3u] = floatToHalf(1.0f);
    }
    return out;
}

std::vector<float> buildBlackbodyLutFloat(int size)
{
    std::vector<uint16_t> halfs = buildBlackbodyLutHalf(size);
    std::vector<float> out(halfs.size());
    for (size_t i = 0; i < halfs.size(); ++i) out[i] = halfToFloat(halfs[i]);
    return out;
}

WavesBlock buildNoiseWaves(uint64_t* blockHash)
{
    Mulberry32 rng(1337u);
    WavesBlock b{};
    // 64 Kolmogorov waves: k_phase[64], amp[64].
    int count = 0;
    while (count < 64) {
        const V3f k{float(roundJs(rng.next() * 20.0 - 10.0)),
                    float(roundJs(rng.next() * 20.0 - 10.0)),
                    float(roundJs(rng.next() * 20.0 - 10.0))};
        const float length = lenV3(k);
        if (length < 2.0f || length > 10.0f) continue;
        const V3f r{float(rng.next() - 0.5), float(rng.next() - 0.5), float(rng.next() - 0.5)};
        V3f cr = crossV3(r, k);
        const float crLen = lenV3(cr);
        if (crLen > 1e-20f) {
            cr.x /= crLen;
            cr.y /= crLen;
            cr.z /= crLen;
        }
        const double ampScale = std::pow(double(length), -5.0 / 6.0);
        const V3f amp{float(double(cr.x) * ampScale),
                      float(double(cr.y) * ampScale),
                      float(double(cr.z) * ampScale)};
        const float phase = float(rng.next() * kTau);
        b[count] = Vec4{k.x, k.y, k.z, phase};
        b[64 + count] = Vec4{amp.x, amp.y, amp.z, 0.0f};
        ++count;
    }
    // 40 scalar periodic fBm waves: sk_phase[40] at 128..167, s_amp[40] at 168..207.
    for (int i = 0; i < 40; ++i) {
        const int oct = 1 + int(std::floor(rng.next() * 3.0));
        const double f = std::pow(2.0, double(oct));
        V3f k{float(roundJs((rng.next() * 2.0 - 1.0) * f)),
              float(roundJs((rng.next() * 2.0 - 1.0) * f)),
              float(roundJs((rng.next() * 2.0 - 1.0) * f))};
        if (lenSqV3(k) == 0.0f) k = V3f{1.0f, 1.0f, 2.0f};
        const float phase = float(rng.next() * kTau);
        b[128 + i] = Vec4{k.x, k.y, k.z, phase};
        const float amp = 1.0f / lenV3(k);
        b[168 + i] = Vec4{amp, 0.0f, 0.0f, 0.0f};
    }
    b[208] = Vec4{1.0f, 1.0f, 0.0f, 0.0f};
    if (blockHash) *blockHash = fnv1a64(&b, sizeof(b));
    return b;
}

// ---------------------------------------------------------------------------
// NoiseLut GPU generation
// ---------------------------------------------------------------------------

NoiseLut::NoiseLut() = default;

void NoiseLut::destroy(GpuContext& gpu)
{
    if (lut.valid()) gpu.destroyField3D(lut);
    if (noise.valid()) gpu.destroyField3D(noise);
    stats_ = NoiseLutStats{};
}

bool NoiseLut::uploadLut(GpuContext& gpu, const std::vector<uint16_t>& halfBytes,
                         std::string* error)
{
    if (!lut.valid()) {
        if (error) *error = "LUT field not created";
        return false;
    }
    if (halfBytes.size() != 256u * 4u) {
        if (error) *error = "LUT upload expects 256 RGBA16F texels";
        return false;
    }
    GLint prev = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_3D, &prev);
    while (glGetError() != GL_NO_ERROR) {}
    glBindTexture(GL_TEXTURE_3D, lut.texture);
    glTexSubImage3D(GL_TEXTURE_3D, 0, 0, 0, 0, 256, 1, 1,
                    GL_RGBA, GL_HALF_FLOAT, halfBytes.data());
    const GLenum err = glGetError();
    glBindTexture(GL_TEXTURE_3D, (GLuint)prev);
    if (err != GL_NO_ERROR) {
        if (error) *error = "LUT glTexSubImage3D failed";
        return false;
    }
    if (!gpu.setFieldSampler(lut, false, true, error)) return false;
    return true;
}

bool NoiseLut::smokeBind(GpuContext& gpu, std::string* error)
{
    if (!noise.valid() || !lut.valid()) {
        if (error) *error = "noise/lut fields not generated";
        return false;
    }
    KernelSpec spec;
    spec.name = "noise_lut_smoke";
    spec.msl = kBindSmokeMsl;
    spec.bindings = {requireSampler(0, 0), requireSampler(1, 1), requireImage(2)};
    std::string err;
    Kernel k = gpu.createKernel(spec, &err);
    if (!k.valid()) {
        if (error) *error = "bind smoke kernel: " + err;
        return false;
    }
    Field3D out = gpu.createField3D("noise_lut_smoke_out", 4, 4, 1, GL_RGBA32F,
                                    LGL_TEX3D_USAGE_DEFAULT, &err);
    if (!out.valid()) {
        gpu.destroyKernel(k);
        if (error) *error = "bind smoke field: " + err;
        return false;
    }
    bool ok = false;
    {
        Pass p(gpu, k);
        p.label("gpu.noise_lut_smoke");
        p.sampler(0, noise, 0).sampler(1, lut, 1).image(2, out, 0);
        p.threadgroup(4, 4, 1);
        if (!p.dispatch(1, 1, 1, &err)) {
            if (error) *error = "bind smoke dispatch: " + err;
        } else {
            std::vector<float> vals(4 * 4 * 4, 0.0f);
            if (!gpu.readFieldSync(out, vals.data(), vals.size() * sizeof(float),
                                   GL_RGBA, GL_FLOAT, &err)) {
                if (error) *error = "bind smoke readback: " + err;
            } else {
                auto at = [&](int x, int y, int c) { return vals[(size_t(y) * 4u + size_t(x)) * 4u + size_t(c)]; };
                const float nA = at(0, 0, 0);
                const float nB = at(0, 0, 1);
                const Color3f lut1Got{at(1, 0, 0), at(1, 0, 1), at(1, 0, 2)};
                const Color3f lut2Got{at(2, 0, 0), at(2, 0, 1), at(2, 0, 2)};
                const Color3f lut1Ref = blackbodyFireColor(1.0);
                const Color3f lut2Ref = blackbodyFireColor(2.0);
                const float lutAlpha1 = at(1, 0, 3);
                const float lutAlpha2 = at(2, 0, 3);
                auto nearLut = [](const Color3f& got, const Color3f& ref) {
                    auto one = [](float a, float b) {
                        return std::fabs(double(a) - double(b)) <= std::max(0.02, 0.02 * std::fabs(double(b)));
                    };
                    return one(got.r, ref.r) && one(got.g, ref.g) && one(got.b, ref.b);
                };
                const bool noiseOk = std::isfinite(nA) && std::isfinite(nB) &&
                                     nA >= 0.0f && nA <= 1.0f && nB >= 0.0f && nB <= 1.0f &&
                                     std::fabs(nA - nB) < 1e-3f;
                const bool lutOk = nearLut(lut1Got, lut1Ref) && nearLut(lut2Got, lut2Ref) &&
                                   std::fabs(lutAlpha1 - 1.0f) < 0.01f &&
                                   std::fabs(lutAlpha2 - 1.0f) < 0.01f;
                ok = noiseOk && lutOk;
                if (!ok && error) {
                    char buf[256];
                    std::snprintf(buf, sizeof buf,
                                  "bind smoke values mismatch noise=(%.4f,%.4f) lut1=(%.4f,%.4f,%.4f) lut2=(%.4f,%.4f,%.4f)",
                                  nA, nB, lut1Got.r, lut1Got.g, lut1Got.b,
                                  lut2Got.r, lut2Got.g, lut2Got.b);
                    *error = buf;
                }
            }
        }
    }
    gpu.destroyKernel(k);
    gpu.destroyField3D(out);
    if (ok) stats_.bindSmoke = true;
    return ok;
}

bool NoiseLut::generate(GpuContext& gpu, std::string* error)
{
    if (valid()) return true;
    if (!gpu.ready()) {
        if (error) *error = "NoiseLut::generate: GPU context not initialized";
        return false;
    }
    if (!gpu.computeAvailable()) {
        if (error) *error = "NoiseLut::generate: compute stage unavailable on this backend";
        return false;
    }
    if (stats_.generated) destroy(gpu);

    auto fail = [&](const std::string& msg) {
        if (error) *error = msg;
        destroy(gpu);
        return false;
    };

    const auto noiseStart = std::chrono::steady_clock::now();

    WavesBlock waves = buildNoiseWaves();
    std::string err;
    KernelSpec rawSpec;
    rawSpec.name = "noise_gen_raw";
    rawSpec.msl = kNoiseRawMsl;
    rawSpec.paramBlockBytes = int(sizeof(WavesBlock));
    rawSpec.bindings = {requireImage(0)};
    Kernel rawKernel = gpu.createKernel(rawSpec, &err);
    if (!rawKernel.valid()) return fail("noise raw kernel: " + err);

    KernelSpec normSpec;
    normSpec.name = "noise_gen_norm";
    normSpec.msl = kNoiseNormMsl;
    normSpec.paramBlockBytes = int(sizeof(WavesBlock));
    normSpec.bindings = {requireImage(0), requireSampler(1, 0)};
    Kernel normKernel = gpu.createKernel(normSpec, &err);
    if (!normKernel.valid()) {
        gpu.destroyKernel(rawKernel);
        return fail("noise norm kernel: " + err);
    }

    Field3D raw = gpu.createField3D("noiseRaw", 64, 64, 64, GL_RGBA32F,
                                    LGL_TEX3D_USAGE_DEFAULT, &err);
    if (!raw.valid()) {
        gpu.destroyKernel(rawKernel);
        gpu.destroyKernel(normKernel);
        return fail("noise raw field: " + err);
    }
    Field3D out = gpu.createField3D("noise3d", 64, 64, 64, GL_RGBA8,
                                    LGL_TEX3D_USAGE_DEFAULT, &err);
    if (!out.valid()) {
        gpu.destroyKernel(rawKernel);
        gpu.destroyKernel(normKernel);
        gpu.destroyField3D(raw);
        return fail("noise output field: " + err);
    }

    {
        Pass p(gpu, rawKernel);
        p.label("gpu.noise_raw");
        p.params(waves).image(0, raw, 0).threadgroup(4, 4, 4);
        if (!p.dispatchForGrid(64, 64, 64, &err)) {
            gpu.destroyKernel(rawKernel);
            gpu.destroyKernel(normKernel);
            gpu.destroyField3D(raw);
            gpu.destroyField3D(out);
            return fail("noise raw pass: " + err);
        }
    }

    std::vector<float> rawValues(size_t(64 * 64 * 64) * 4u, 0.0f);
    if (!gpu.readFieldSync(raw, rawValues.data(), rawValues.size() * sizeof(float),
                           GL_RGBA, GL_FLOAT, &err)) {
        gpu.destroyKernel(rawKernel);
        gpu.destroyKernel(normKernel);
        gpu.destroyField3D(raw);
        gpu.destroyField3D(out);
        return fail("noise raw readback: " + err);
    }
    float maxV = 1e-6f;
    float maxS = 1e-6f;
    for (size_t i = 0; i + 3 < rawValues.size(); i += 4) {
        maxV = std::max(maxV, std::max(std::fabs(rawValues[i]),
                 std::max(std::fabs(rawValues[i + 1]), std::fabs(rawValues[i + 2]))));
        maxS = std::max(maxS, std::fabs(rawValues[i + 3]));
    }
    waves[208] = Vec4{maxV, maxS, 0.0f, 0.0f};

    {
        Pass p(gpu, normKernel);
        p.label("gpu.noise_norm");
        p.params(waves).image(0, out, 0).sampler(1, raw, 0).threadgroup(4, 4, 4);
        if (!p.dispatchForGrid(64, 64, 64, &err)) {
            gpu.destroyKernel(rawKernel);
            gpu.destroyKernel(normKernel);
            gpu.destroyField3D(raw);
            gpu.destroyField3D(out);
            return fail("noise norm pass: " + err);
        }
    }

    std::vector<uint8_t> noiseBytes(size_t(64 * 64 * 64) * 4u, 0);
    if (!gpu.readFieldSync(out, noiseBytes.data(), noiseBytes.size(),
                           GL_RGBA, GL_UNSIGNED_BYTE, &err)) {
        gpu.destroyKernel(rawKernel);
        gpu.destroyKernel(normKernel);
        gpu.destroyField3D(raw);
        gpu.destroyField3D(out);
        return fail("noise output readback: " + err);
    }
    if (!gpu.setFieldSampler(out, true, true, &err)) {
        gpu.destroyKernel(rawKernel);
        gpu.destroyKernel(normKernel);
        gpu.destroyField3D(raw);
        gpu.destroyField3D(out);
        return fail("noise sampler: " + err);
    }

    gpu.destroyKernel(rawKernel);
    gpu.destroyKernel(normKernel);
    gpu.destroyField3D(raw);

    uint32_t minByte = 255, maxByte = 0;
    double sum = 0.0;
    for (uint8_t v : noiseBytes) {
        minByte = std::min<uint32_t>(minByte, v);
        maxByte = std::max<uint32_t>(maxByte, v);
        sum += double(v) / 255.0;
    }
    stats_.noiseHash = fnv1a64(noiseBytes.data(), noiseBytes.size());
    stats_.noiseMin = float(minByte) / 255.0f;
    stats_.noiseMax = float(maxByte) / 255.0f;
    stats_.noiseMean = float(sum / double(noiseBytes.size()));
    stats_.noiseNonConst = (stats_.noiseMax - stats_.noiseMin) > 0.05f;
    stats_.noiseMaxV = maxV;
    stats_.noiseMaxS = maxS;
    stats_.noiseMs = float(std::chrono::duration<double, std::milli>(
                               std::chrono::steady_clock::now() - noiseStart).count());
    noise = std::move(out);

    // ---- LUT ----
    const auto lutStart = std::chrono::steady_clock::now();
    const std::vector<uint16_t> halfBytes = buildBlackbodyLutHalf(256);
    stats_.lutHash = fnv1a64(halfBytes.data(), halfBytes.size() * sizeof(uint16_t));
    lut = gpu.createField3D("lut_tex", 256, 1, 1, GL_RGBA16F,
                            LGL_TEX3D_USAGE_DEFAULT, &err);
    if (!lut.valid()) return fail("LUT field: " + err);
    if (!uploadLut(gpu, halfBytes, &err)) return fail("LUT upload: " + err);

    std::vector<float> lutTexels(size_t(256) * 4u, 0.0f);
    if (!gpu.readFieldSync(lut, lutTexels.data(), lutTexels.size() * sizeof(float),
                           GL_RGBA, GL_FLOAT, &err)) {
        return fail("LUT readback: " + err);
    }
    stats_.lutT0 = sampleLutLinear(lutTexels, 256, 0.0);
    stats_.lutT05 = sampleLutLinear(lutTexels, 256, 0.5);
    stats_.lutT1 = sampleLutLinear(lutTexels, 256, 1.0);
    stats_.lutT15 = sampleLutLinear(lutTexels, 256, 1.5);
    stats_.lutT2 = sampleLutLinear(lutTexels, 256, 2.0);
    bool alphaOne = true;
    for (int i = 0; i < 256; ++i) {
        if (std::fabs(lutTexels[size_t(i) * 4u + 3u] - 1.0f) > 0.01f) alphaOne = false;
    }
    stats_.lutAlphaOne = alphaOne;
    stats_.lutMs = float(std::chrono::duration<double, std::milli>(
                             std::chrono::steady_clock::now() - lutStart).count());

    if (!smokeBind(gpu, &err)) {
        return fail("bind smoke: " + err);
    }
    stats_.generated = true;
    if (error) error->clear();
    return true;
}

// ---------------------------------------------------------------------------
// Independent CPU checks
// ---------------------------------------------------------------------------

NoiseLutCpuCheck noiseLutCpuCheck()
{
    NoiseLutCpuCheck out;
    bool wavesOk = true;
    uint64_t h1 = 0, h2 = 0;
    WavesBlock b1 = buildNoiseWaves(&h1);
    WavesBlock b2 = buildNoiseWaves(&h2);
    wavesOk = wavesOk && sizeof(WavesBlock) == 3344 && WavesBlock::kVec4s == 209;
    wavesOk = wavesOk && h1 == h2 && std::memcmp(&b1, &b2, sizeof(b1)) == 0;
    for (int i = 0; i < 64 && wavesOk; ++i) {
        const Vec4 kp = b1[i];
        const Vec4 amp = b1[64 + i];
        const V3f k{kp.x, kp.y, kp.z};
        const V3f a{amp.x, amp.y, amp.z};
        const float len = lenV3(k);
        if (len < 2.0f - 1e-4f || len > 10.0f + 1e-4f) wavesOk = false;
        if (std::fabs(k.x - std::round(k.x)) > 1e-4f ||
            std::fabs(k.y - std::round(k.y)) > 1e-4f ||
            std::fabs(k.z - std::round(k.z)) > 1e-4f) wavesOk = false;
        const float expectedAmp = std::pow(len, -5.0f / 6.0f);
        if (std::fabs(lenV3(a) - expectedAmp) > expectedAmp * 0.01f) wavesOk = false;
        if (std::fabs(dotV3(a, k)) > expectedAmp * len * 0.01f) wavesOk = false;
        if (kp.w < 0.0f || kp.w > float(kTau) + 1e-3f) wavesOk = false;
        if (amp.w != 0.0f) wavesOk = false;
    }
    for (int i = 0; i < 40 && wavesOk; ++i) {
        const Vec4 kp = b1[128 + i];
        const Vec4 amp = b1[168 + i];
        const V3f k{kp.x, kp.y, kp.z};
        const float len = lenV3(k);
        if (len <= 0.0f) wavesOk = false;
        if (std::fabs(k.x - std::round(k.x)) > 1e-4f ||
            std::fabs(k.y - std::round(k.y)) > 1e-4f ||
            std::fabs(k.z - std::round(k.z)) > 1e-4f) wavesOk = false;
        if (std::fabs(double(amp.x) - 1.0 / double(len)) > 1e-4) wavesOk = false;
        if (amp.y != 0.0f || amp.z != 0.0f || amp.w != 0.0f) wavesOk = false;
    }
    wavesOk = wavesOk && b1[208].x == 1.0f && b1[208].y == 1.0f;

    bool lutOk = true;
    // Hardcoded reference blackbody.gd fire_color(t) outputs (double math).
    struct Exp { double t; double r, g, b; };
    static const Exp kExp[] = {
        {0.0, 0.0, 0.0, 0.0},
        {0.5, 0.2666061100, 0.0240792727, 0.0},
        {1.0, 1.9, 0.4607437910, 0.0},
        {1.5, 7.3811859927, 2.7264542234, 0.4459894790},
        {2.0, 21.1360497319, 10.2301300419, 3.2652530935},
    };
    for (const Exp& e : kExp) {
        const Color3f got = blackbodyFireColor(e.t);
        const Color3f ref{float(e.r), float(e.g), float(e.b)};
        if (!lutSampleNear(got, ref)) lutOk = false;
    }
    // Half conversion roundtrip on representative LUT values.
    const float probes[] = {0.0f, 0.5f, 1.9f, 0.012f, 21.136f, 0.4459f};
    for (float v : probes) {
        const float back = halfToFloat(floatToHalf(v));
        const double tol = std::max(0.001, 0.01 * std::fabs(double(v)));
        if (std::fabs(double(back) - double(v)) > tol) lutOk = false;
    }
    // Positive/negative zeros and max half roundtrip sanity.
    if (halfToFloat(floatToHalf(65504.0f)) != 65504.0f) lutOk = false;
    if (halfToFloat(floatToHalf(-2.5f)) != -2.5f) lutOk = false;

    out.wavesOk = wavesOk;
    out.lutOk = lutOk;
    out.ok = wavesOk && lutOk;
    char detail[160];
    std::snprintf(detail, sizeof detail,
                  "wave_hash=%016llx waves=209 vec4=3344 lut_ref=1 half=1",
                  (unsigned long long)h1);
    out.detail = detail;
    if (!out.ok) {
        if (!wavesOk) out.error += "waves ";
        if (!lutOk) out.error += "lut ";
        out.error += "check failed";
    }
    return out;
}

} // namespace labfire

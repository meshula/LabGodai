#include "burnable.h"

#include "assets.h"
#include "labfire_sim_msl_embedded.h"
#include "noise_lut.h"
#include "sim.h"

#include <labgl/labgl_dispatch.h>
#include <labgl/labgl_redefine.h>
#include <labgl/gl.h>
#include <labgl/labgl_mesh.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <limits>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace labfire {

namespace {

constexpr float kPiF = 3.14159265358979323846f;
constexpr float kTauF = 6.28318530717958647692f;
constexpr float kEdge = 0.025f;

inline float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
inline float lerpf(float a, float b, float t) { return a + (b - a) * t; }
inline float smoothF(float e0, float e1, float x)
{
    float t = clampf((x - e0) / (e1 - e0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

struct V3 {
    float x = 0.0f, y = 0.0f, z = 0.0f;
};
inline V3 v3(float x, float y, float z) { return V3{x, y, z}; }
inline V3 add(V3 a, V3 b) { return V3{a.x + b.x, a.y + b.y, a.z + b.z}; }
inline V3 sub(V3 a, V3 b) { return V3{a.x - b.x, a.y - b.y, a.z - b.z}; }
inline V3 mul(V3 a, float s) { return V3{a.x * s, a.y * s, a.z * s}; }
inline float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V3 cross(V3 a, V3 b)
{
    return V3{a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline float len(V3 a) { return std::sqrt(dot(a, a)); }
inline V3 normalize(V3 a)
{
    const float l = len(a);
    if (l < 1.0e-12f) return V3{0.0f, 0.0f, 0.0f};
    return mul(a, 1.0f / l);
}
inline V3 lerpV3(V3 a, V3 b, float t) { return V3{lerpf(a.x, b.x, t), lerpf(a.y, b.y, t), lerpf(a.z, b.z, t)}; }
inline Vec3 toVec3(V3 v) { return Vec3{v.x, v.y, v.z}; }
inline V3 fromVec3(const Vec3& v) { return V3{v.x, v.y, v.z}; }

// ---------------------------------------------------------------------------
// FastNoiseLite Perlin (seed 1337, frequency 1, fractal none) — exact port of
// the FastNoiseLite 1.1.1 algorithm used by Godot's FastNoiseLite, needed by
// jitter and the procedural rock shape.
// ---------------------------------------------------------------------------

const float kGradients3D[256] = {
    0, 1, 1, 0,  0,-1, 1, 0,  0, 1,-1, 0,  0,-1,-1, 0,
    1, 0, 1, 0, -1, 0, 1, 0,  1, 0,-1, 0, -1, 0,-1, 0,
    1, 1, 0, 0, -1, 1, 0, 0,  1,-1, 0, 0, -1,-1, 0, 0,
    0, 1, 1, 0,  0,-1, 1, 0,  0, 1,-1, 0,  0,-1,-1, 0,
    1, 0, 1, 0, -1, 0, 1, 0,  1, 0,-1, 0, -1, 0,-1, 0,
    1, 1, 0, 0, -1, 1, 0, 0,  1,-1, 0, 0, -1,-1, 0, 0,
    0, 1, 1, 0,  0,-1, 1, 0,  0, 1,-1, 0,  0,-1,-1, 0,
    1, 0, 1, 0, -1, 0, 1, 0,  1, 0,-1, 0, -1, 0,-1, 0,
    1, 1, 0, 0, -1, 1, 0, 0,  1,-1, 0, 0, -1,-1, 0, 0,
    0, 1, 1, 0,  0,-1, 1, 0,  0, 1,-1, 0,  0,-1,-1, 0,
    1, 0, 1, 0, -1, 0, 1, 0,  1, 0,-1, 0, -1, 0,-1, 0,
    1, 1, 0, 0, -1, 1, 0, 0,  1,-1, 0, 0, -1,-1, 0, 0,
    0, 1, 1, 0,  0,-1, 1, 0,  0, 1,-1, 0,  0,-1,-1, 0,
    1, 0, 1, 0, -1, 0, 1, 0,  1, 0,-1, 0, -1, 0,-1, 0,
    1, 1, 0, 0, -1, 1, 0, 0,  1,-1, 0, 0, -1,-1, 0, 0,
    1, 1, 0, 0,  0,-1, 1, 0, -1, 1, 0, 0,  0,-1,-1, 0
};

inline int32_t fnlHash(int32_t seed, int32_t x, int32_t y, int32_t z)
{
    uint32_t h = (uint32_t)seed ^ (uint32_t)x ^ (uint32_t)y ^ (uint32_t)z;
    h *= 0x27d4eb2du;
    return (int32_t)h;
}

inline float fnlGradCoord(int32_t seed, int32_t x, int32_t y, int32_t z,
                          float xd, float yd, float zd)
{
    int32_t h = fnlHash(seed, x, y, z);
    h ^= (h >> 15); // arithmetic shift matches FastNoiseLite's signed int
    h &= 63 << 2;
    const float xg = kGradients3D[h];
    const float yg = kGradients3D[h | 1];
    const float zg = kGradients3D[h | 2];
    return xd * xg + yd * yg + zd * zg;
}

inline float fnlLerp(float a, float b, float t) { return a + t * (b - a); }
inline float fnlInterpQuintic(float t) { return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f); }
inline int32_t fnlFastFloor(float f) { return f >= 0.0f ? (int32_t)f : (int32_t)f - 1; }

float fnlSinglePerlin(int32_t seed, float x, float y, float z)
{
    constexpr int32_t PrimeX = 501125321;
    constexpr int32_t PrimeY = 1136930381;
    constexpr int32_t PrimeZ = 1720413743;

    int32_t fx0 = fnlFastFloor(x);
    int32_t fy0 = fnlFastFloor(y);
    int32_t fz0 = fnlFastFloor(z);
    const float xd0 = x - (float)fx0;
    const float yd0 = y - (float)fy0;
    const float zd0 = z - (float)fz0;
    const float xd1 = xd0 - 1.0f;
    const float yd1 = yd0 - 1.0f;
    const float zd1 = zd0 - 1.0f;
    const float xs = fnlInterpQuintic(xd0);
    const float ys = fnlInterpQuintic(yd0);
    const float zs = fnlInterpQuintic(zd0);

    auto mulPrime = [](int32_t c, int32_t p) -> int32_t {
        return (int32_t)((uint32_t)c * (uint32_t)p);
    };
    const int32_t x0 = mulPrime(fx0, PrimeX);
    const int32_t y0 = mulPrime(fy0, PrimeY);
    const int32_t z0 = mulPrime(fz0, PrimeZ);
    const int32_t x1 = (int32_t)((uint32_t)x0 + (uint32_t)PrimeX);
    const int32_t y1 = (int32_t)((uint32_t)y0 + (uint32_t)PrimeY);
    const int32_t z1 = (int32_t)((uint32_t)z0 + (uint32_t)PrimeZ);

    const float xf00 = fnlLerp(fnlGradCoord(seed, x0, y0, z0, xd0, yd0, zd0),
                               fnlGradCoord(seed, x1, y0, z0, xd1, yd0, zd0), xs);
    const float xf10 = fnlLerp(fnlGradCoord(seed, x0, y1, z0, xd0, yd1, zd0),
                               fnlGradCoord(seed, x1, y1, z0, xd1, yd1, zd0), xs);
    const float xf01 = fnlLerp(fnlGradCoord(seed, x0, y0, z1, xd0, yd0, zd1),
                               fnlGradCoord(seed, x1, y0, z1, xd1, yd0, zd1), xs);
    const float xf11 = fnlLerp(fnlGradCoord(seed, x0, y1, z1, xd0, yd1, zd1),
                               fnlGradCoord(seed, x1, y1, z1, xd1, yd1, zd1), xs);
    const float yf0 = fnlLerp(xf00, xf10, ys);
    const float yf1 = fnlLerp(xf01, xf11, ys);
    return fnlLerp(yf0, yf1, zs) * 0.964921414852142333984375f;
}

// FastNoiseLite instance configured as reference burnable.gd setup():
// seed 1337, Perlin, fractal none, frequency 1.
float bodyNoise(float x, float y, float z)
{
    return fnlSinglePerlin(1337, x, y, z);
}

// ---------------------------------------------------------------------------
// BurnableMaterial table (assets-plan §6.1)
// ---------------------------------------------------------------------------

const std::vector<BurnableMaterial>& materialTable()
{
    static const std::vector<BurnableMaterial> table = [] {
        std::vector<BurnableMaterial> t;
        BurnableMaterial base;
        base.key = "default";

        auto add = [&](BurnableMaterial m) { t.push_back(m); };

        BurnableMaterial rocha = base;
        rocha.key = "rocha";
        rocha.hudName = "ROCHA";
        rocha.doneMessage = "A ROCHA VIROU LAVA";
        rocha.hudCelsius = 1380.0f;
        rocha.look = 0;
        rocha.albedo = "rock.png";
        add(rocha);

        BurnableMaterial tora = base;
        tora.key = "tora";
        tora.hudName = "TORA";
        tora.doneMessage = "A TORA VIROU CINZA";
        tora.hudCelsius = 900.0f;
        tora.conductivity = 0.6f;
        tora.absorption = 0.7f;
        tora.jetGain = 1.0f;
        tora.jetReach = 0.6f;
        tora.gasHeating = 0.6f;
        tora.cooling = 0.05f;
        tora.radiativeCooling = 0.15f;
        tora.maxHeat = 1.1f;
        tora.meltPoint = 9.0f;
        tora.deform = 1;
        tora.ignitionPoint = 0.32f;
        tora.burnHeat = 0.2f;
        tora.burnRate = 0.018f;
        tora.erodeDepth = 0.22f;
        tora.releasedFuel = 0.75f;
        tora.releasedSoot = 4.0f;
        tora.wrapGain = 1.3f;
        tora.shellSmoke = 0.8f;
        tora.emberBounce = 0.15f;
        tora.emberFriction = 0.7f;
        tora.glowEmbers = 0.8f;
        tora.dripColor = Vec3{4.0f, 1.2f, 0.25f};
        tora.dripRate = 8.0f;
        tora.poolHeat = 0.7f;
        tora.look = 1;
        tora.albedo = "tora_albedo.png";
        tora.normalMap = "tora_normal.png";
        tora.orm = "tora_orm.png";
        add(tora);

        BurnableMaterial escudo = base;
        escudo.key = "escudo";
        escudo.hudName = "ESCUDO";
        escudo.doneMessage = "O ESCUDO DERRETEU";
        escudo.hudCelsius = 1100.0f;
        escudo.conductivity = 14.0f;
        escudo.substeps = 3;
        escudo.absorption = 0.07f;
        escudo.jetGain = 1.0f;
        escudo.jetReach = 1.2f;
        escudo.gasHeating = 0.15f;
        escudo.cooling = 0.03f;
        escudo.radiativeCooling = 0.06f;
        escudo.maxHeat = 1.6f;
        escudo.meltPoint = 1.4f;
        escudo.meltRate = 0.12f;
        escudo.deform = 2;
        escudo.solidMargin = 0.05f;
        escudo.flowBounce = 0.6f;
        escudo.wrapGain = 0.3f;
        escudo.shellSmoke = 0.2f;
        escudo.emberBounce = 0.75f;
        escudo.emberFriction = 0.15f;
        escudo.glowEmbers = 0.12f;
        escudo.dripColor = Vec3{6.0f, 3.5f, 1.2f};
        escudo.dripRate = 20.0f;
        escudo.poolHeat = 1.25f;
        escudo.look = 2;
        escudo.uvScale = 1.0f;
        escudo.albedo = "escudo_albedo.png";
        escudo.normalMap = "escudo_normal.png";
        escudo.orm = "escudo_orm.png";
        add(escudo);

        BurnableMaterial boneco = base;
        boneco.key = "boneco";
        boneco.hudName = "BONECO";
        boneco.doneMessage = "O BONECO VIROU CINZA";
        boneco.hudCelsius = 1600.0f;
        boneco.conductivity = 3.0f;
        boneco.substeps = 3;
        boneco.absorption = 0.03f;
        boneco.jetGain = 1.0f;
        boneco.jetReach = 100.0f;
        boneco.gasHeating = 1.8f;
        boneco.contactConductance = 0.8f;
        boneco.cooling = 0.03f;
        boneco.radiativeCooling = 0.15f;
        boneco.maxHeat = 0.4f;
        boneco.meltPoint = 9.0f;
        boneco.meltRate = 0.0f;
        boneco.deform = 1;
        boneco.ignitionPoint = 0.24f;
        boneco.burnHeat = 0.01f;
        boneco.burnRate = 0.0f;
        boneco.erodeDepth = 0.0f;
        boneco.releasedFuel = 0.5f;
        boneco.releasedSoot = 1.5f;
        boneco.solidMargin = 0.05f;
        boneco.flowBounce = 0.35f;
        boneco.wrapGain = 0.5f;
        boneco.shellSmoke = 0.35f;
        boneco.emberBounce = 0.3f;
        boneco.emberFriction = 0.5f;
        boneco.glowEmbers = 0.1f;
        boneco.dripColor = Vec3{4.0f, 1.2f, 0.25f};
        boneco.dripRate = 0.0f;
        boneco.poolHeat = 0.0f;
        boneco.look = 3;
        boneco.tint = Vec3{0.55f, 0.86f, 0.45f};
        add(boneco);

        BurnableMaterial madeira = base;
        madeira.key = "boneco_escudo_madeira";
        madeira.hudName = "ESCUDO";
        madeira.doneMessage = "O ESCUDO VIROU CINZA";
        madeira.hudCelsius = 1600.0f;
        madeira.conductivity = 0.6f;
        madeira.absorption = 0.045f;
        madeira.jetGain = 1.0f;
        madeira.jetReach = 100.0f;
        madeira.gasHeating = 1.2f;
        madeira.contactConductance = 0.3f;
        madeira.cooling = 0.05f;
        madeira.radiativeCooling = 0.2f;
        madeira.maxHeat = 0.6f;
        madeira.meltPoint = 9.0f;
        madeira.deform = 1;
        madeira.ignitionPoint = 0.19f;
        madeira.burnHeat = 0.065f;
        madeira.burnRate = 0.006f;
        madeira.erodeDepth = 0.03f;
        madeira.releasedFuel = 0.6f;
        madeira.releasedSoot = 3.0f;
        madeira.look = 1;
        madeira.charScale = 2.5f;
        madeira.albedo = "escudo_tabuas.png";
        madeira.orm = "escudo_tabuas_orm.png";
        add(madeira);

        BurnableMaterial ferro = base;
        ferro.key = "boneco_escudo_ferro";
        ferro.hudName = "ESCUDO";
        ferro.doneMessage = "O ESCUDO DERRETEU";
        ferro.hudCelsius = 1600.0f;
        ferro.conductivity = 14.0f;
        ferro.absorption = 0.03f;
        ferro.jetGain = 1.0f;
        ferro.jetReach = 100.0f;
        ferro.gasHeating = 1.0f;
        ferro.contactConductance = 1.5f;
        ferro.cooling = 0.03f;
        ferro.radiativeCooling = 0.1f;
        ferro.maxHeat = 1.0f;
        ferro.meltPoint = 9.0f;
        ferro.deform = 0;
        ferro.look = 2;
        ferro.uvScale = 1.0f;
        ferro.albedo = "escudo_ferro.png";
        ferro.orm = "escudo_ferro_orm.png";
        add(ferro);

        BurnableMaterial tocha = base;
        tocha.key = "tocha";
        tocha.hudName = "TOCHA";
        tocha.doneMessage = "A TOCHA APAGOU";
        tocha.hudCelsius = 1000.0f;
        tocha.conductivity = 0.8f;
        tocha.absorption = 0.8f;
        tocha.jetGain = 1.0f;
        tocha.jetReach = 100.0f;
        tocha.gasHeating = 1.2f;
        tocha.cooling = 0.05f;
        tocha.radiativeCooling = 0.12f;
        tocha.maxHeat = 1.2f;
        tocha.meltPoint = 9.0f;
        tocha.deform = 1;
        tocha.ignitionPoint = 0.3f;
        tocha.burnHeat = 0.35f;
        tocha.burnRate = 0.0015f;
        tocha.erodeDepth = 0.012f;
        tocha.releasedFuel = 0.9f;
        tocha.releasedSoot = 1.5f;
        tocha.startHeat = 0.9f;
        tocha.shellSmoke = 0.2f;
        tocha.emberBounce = 0.15f;
        tocha.emberFriction = 0.7f;
        tocha.glowEmbers = 0.5f;
        tocha.dripColor = Vec3{4.0f, 1.2f, 0.25f};
        tocha.dripRate = 0.0f;
        tocha.poolHeat = 0.0f;
        tocha.look = 1;
        tocha.charScale = 6.0f;
        tocha.albedo = "tocha_ponta_albedo.png";
        tocha.normalMap = "tocha_ponta_normal.png";
        tocha.orm = "tocha_ponta_orm.png";
        add(tocha);
        return t;
    }();
    return table;
}

// ---------------------------------------------------------------------------
// Procedural boneco (port of tools/modelos/boneco.gd)
// ---------------------------------------------------------------------------

struct RawMesh {
    std::vector<V3> pos;
    std::vector<V3> nrm;
    std::vector<Vec2> uv;
    std::vector<uint32_t> idx;
};

struct Vec3i { int x = 0, y = 0, z = 0; };

int boxKey(const Vec3i& g)
{
    // Grid coordinates are small (< 512) for every generator shape.
    return (g.x * 512 + g.y) * 512 + g.z;
}

RawMesh finishMesh(const std::vector<V3>& verts, const std::vector<Vec2>& uvs,
                   std::vector<uint32_t> tris,
                   const std::function<V3(V3)>& outDir = {})
{
    if (outDir) {
        for (size_t t = 0; t + 2 < tris.size(); t += 3) {
            const V3 a = verts[tris[t]];
            const V3 b = verts[tris[t + 1]];
            const V3 c = verts[tris[t + 2]];
            const V3 n0 = cross(sub(b, a), sub(c, a));
            if (dot(n0, outDir(a)) > 0.0f)
                std::swap(tris[t + 1], tris[t + 2]);
        }
    }
    std::vector<V3> normals(verts.size(), V3{0.0f, 0.0f, 0.0f});
    for (size_t t = 0; t + 2 < tris.size(); t += 3) {
        const V3 a = verts[tris[t]];
        const V3 b = verts[tris[t + 1]];
        const V3 c = verts[tris[t + 2]];
        // Clockwise front (Godot): outward normal is the reversed cross.
        const V3 fnrm = cross(sub(c, a), sub(b, a));
        for (int k = 0; k < 3; ++k) {
            V3& n = normals[tris[t + k]];
            n = add(n, fnrm);
        }
    }
    for (V3& n : normals) n = normalize(n);
    RawMesh out;
    out.pos = verts;
    out.nrm = normals;
    out.uv = uvs;
    out.idx = std::move(tris);
    return out;
}

template <typename ShapeFn, typename UvFn>
RawMesh boxMesh(Vec3i n, ShapeFn shape, UvFn uv)
{
    std::unordered_map<int, uint32_t> index;
    std::vector<V3> verts;
    std::vector<Vec2> uvs;
    std::vector<V3> cube;
    std::vector<uint32_t> tris;
    std::vector<V3> faceNormal;

    for (int axis = 0; axis < 3; ++axis) {
        for (int side : {-1, 1}) {
            const int uAxis = (axis + 1) % 3;
            const int vAxis = (axis + 2) % 3;
            const int nArr[3] = {n.x, n.y, n.z};
            const int nu = nArr[uAxis];
            const int nv = nArr[vAxis];
            std::vector<uint32_t> ids((size_t)(nu + 1) * (size_t)(nv + 1), 0);
            for (int i = 0; i <= nu; ++i) {
                for (int j = 0; j <= nv; ++j) {
                    Vec3i g;
                    int ga[3] = {0, 0, 0};
                    ga[axis] = side < 0 ? 0 : nArr[axis];
                    ga[uAxis] = i;
                    ga[vAxis] = j;
                    g.x = ga[0]; g.y = ga[1]; g.z = ga[2];
                    const int key = boxKey(g);
                    auto it = index.find(key);
                    uint32_t id = 0;
                    if (it == index.end()) {
                        const V3 c{
                            2.0f * (float)g.x / (float)n.x - 1.0f,
                            2.0f * (float)g.y / (float)n.y - 1.0f,
                            2.0f * (float)g.z / (float)n.z - 1.0f};
                        const V3 p = shape(c);
                        id = (uint32_t)verts.size();
                        index.emplace(key, id);
                        verts.push_back(p);
                        cube.push_back(c);
                        uvs.push_back(uv(p));
                    } else {
                        id = it->second;
                    }
                    ids[(size_t)i * (size_t)(nv + 1) + (size_t)j] = id;
                }
            }
            V3 fn{0.0f, 0.0f, 0.0f};
            if (axis == 0) fn.x = (float)side;
            else if (axis == 1) fn.y = (float)side;
            else fn.z = (float)side;
            for (int i = 0; i < nu; ++i) {
                for (int j = 0; j < nv; ++j) {
                    const uint32_t a = ids[(size_t)i * (size_t)(nv + 1) + (size_t)j];
                    const uint32_t b = ids[(size_t)(i + 1) * (size_t)(nv + 1) + (size_t)j];
                    const uint32_t c = ids[(size_t)(i + 1) * (size_t)(nv + 1) + (size_t)(j + 1)];
                    const uint32_t d = ids[(size_t)i * (size_t)(nv + 1) + (size_t)(j + 1)];
                    if (((i + j) & 1) == 0) {
                        tris.push_back(a); tris.push_back(b); tris.push_back(c);
                        tris.push_back(a); tris.push_back(c); tris.push_back(d);
                    } else {
                        tris.push_back(a); tris.push_back(b); tris.push_back(d);
                        tris.push_back(b); tris.push_back(c); tris.push_back(d);
                    }
                    faceNormal.push_back(fn);
                    faceNormal.push_back(fn);
                }
            }
        }
    }
    for (size_t t = 0; t + 2 < tris.size(); t += 3) {
        const V3 a = cube[tris[t]];
        const V3 b = cube[tris[t + 1]];
        const V3 c = cube[tris[t + 2]];
        const V3 n0 = cross(sub(b, a), sub(c, a));
        if (dot(n0, faceNormal[t / 3]) > 0.0f)
            std::swap(tris[t + 1], tris[t + 2]);
    }
    return finishMesh(verts, uvs, std::move(tris));
}

RawMesh bonecoSegment(V3 a, V3 b, float ra, float rb, float flat)
{
    const V3 axis = sub(b, a);
    const float length = len(axis);
    const V3 y = mul(axis, 1.0f / length);
    const V3 ref = std::fabs(y.z) < 0.9f ? V3{0, 0, 1} : V3{1, 0, 0};
    const V3 x = normalize(cross(ref, y));
    const V3 z = cross(x, y);
    const float rc = (ra + rb) * 0.5f;
    const float h = std::max(0.0f, length * 0.5f - rc * 0.85f);
    const float rmax = std::max(ra, rb) * std::max(1.0f, flat);
    const int nRound = std::max(3, (int)std::ceil(kTauF * rmax / 4.0f / kEdge));
    const int nLen = std::max(2, (int)std::ceil((2.0f * h + 2.0f * rc) / kEdge * 0.75f));
    const V3 center = mul(add(a, b), 0.5f);
    return boxMesh(Vec3i{nRound, nLen, nRound},
        [=](V3 c) -> V3 {
            const V3 s = normalize(c);
            const float t = (c.y + 1.0f) * 0.5f;
            const float r = lerpf(ra, rb, t);
            V3 local{s.x * r, s.y * rc + c.y * h, s.z * r * flat};
            return add(center, add(mul(x, local.x), add(mul(y, local.y), mul(z, local.z))));
        },
        [](V3 p) -> Vec2 { return Vec2{p.z + p.x, p.y}; });
}

RawMesh bonecoEllipsoid(V3 center, V3 radii, V3 bx, V3 by, V3 bz)
{
    const float rmax = std::max(radii.x, std::max(radii.y, radii.z));
    const int n = std::max(3, (int)std::ceil(kTauF * rmax / 4.0f / kEdge));
    return boxMesh(Vec3i{n, n, n},
        [=](V3 c) -> V3 {
            const V3 s = normalize(c);
            V3 local{s.x * radii.x, s.y * radii.y, s.z * radii.z};
            return add(center, add(mul(bx, local.x), add(mul(by, local.y), mul(bz, local.z))));
        },
        [](V3 p) -> Vec2 { return Vec2{p.z, p.y} * 2.0f; });
}

const V3 kShieldC{-0.52f, 1.30f, 0.0f};
constexpr float kShieldR = 0.6f;
constexpr float kShieldT = 0.035f;

RawMesh bonecoDisc()
{
    const int n = (int)std::ceil(kTauF * kShieldR / 4.0f / kEdge);
    return boxMesh(Vec3i{2, n, n},
        [](V3 c) -> V3 {
            const float u = c.y;
            const float v = c.z;
            const float dx = u * std::sqrt(1.0f - v * v * 0.5f);
            const float dz = v * std::sqrt(1.0f - u * u * 0.5f);
            const float d2 = dx * dx + dz * dz;
            const float dome = 0.025f * (1.0f - d2);
            return V3{kShieldC.x + c.x * kShieldT * 0.5f - dome,
                      kShieldC.y + dx * kShieldR,
                      kShieldC.z + dz * kShieldR};
        },
        [](V3 p) -> Vec2 {
            return Vec2{p.z / (2.0f * kShieldR) + 0.5f,
                        0.5f - (p.y - kShieldC.y) / (2.0f * kShieldR)};
        });
}

RawMesh bonecoTorus()
{
    const float big = kShieldR;
    const float smallX = 0.028f;
    const float smallR = 0.022f;
    const int nu = (int)std::ceil(kTauF * big / kEdge);
    const int nv = std::max(8, (int)std::ceil(kTauF * smallX / kEdge));
    std::vector<V3> verts;
    std::vector<Vec2> uvs;
    verts.reserve((size_t)nu * (size_t)nv);
    uvs.reserve((size_t)nu * (size_t)nv);
    for (int i = 0; i < nu; ++i) {
        const float ang = kTauF * (float)i / (float)nu;
        const V3 ring{0.0f, std::cos(ang), std::sin(ang)};
        for (int j = 0; j < nv; ++j) {
            const float b = kTauF * (float)j / (float)nv;
            V3 p = V3{kShieldC.x - 0.004f, kShieldC.y, kShieldC.z};
            p = add(p, mul(ring, big + std::cos(b) * smallR));
            p.x += std::sin(b) * smallX;
            verts.push_back(p);
            uvs.push_back(Vec2{ang * big * 2.0f, b * smallX * 2.0f});
        }
    }
    std::vector<uint32_t> tris;
    for (int i = 0; i < nu; ++i) {
        for (int j = 0; j < nv; ++j) {
            const uint32_t q0 = (uint32_t)(i * nv + j);
            const uint32_t q1 = (uint32_t)(((i + 1) % nu) * nv + j);
            const uint32_t q2 = (uint32_t)(((i + 1) % nu) * nv + (j + 1) % nv);
            const uint32_t q3 = (uint32_t)(i * nv + (j + 1) % nv);
            tris.push_back(q0); tris.push_back(q1); tris.push_back(q2);
            tris.push_back(q0); tris.push_back(q2); tris.push_back(q3);
        }
    }
    auto outDir = [big](V3 p) -> V3 {
        const V3 rel = sub(p, kShieldC);
        const V3 onRing = add(mul(normalize(V3{0.0f, rel.y, rel.z}), big), kShieldC);
        return sub(p, onRing);
    };
    return finishMesh(verts, uvs, std::move(tris), outDir);
}

RawMesh bonecoStrap(V3 center, float half)
{
    const int nLen = (int)std::ceil(2.0f * half / kEdge);
    const float dy = center.y - kShieldC.y;
    return boxMesh(Vec3i{2, 3, nLen},
        [=](V3 c) -> V3 {
            const V3 s = normalize(c);
            const float z = c.z * half + s.z * 0.01f;
            const float dome = 0.025f * std::max(0.0f,
                1.0f - (dy * dy + z * z) / (kShieldR * kShieldR));
            return V3{center.x + c.x * 0.006f + s.x * 0.004f - dome,
                      center.y + c.y * 0.022f,
                      center.z + z};
        },
        [](V3 p) -> Vec2 { return Vec2{p.z, p.y} * 2.0f; });
}

struct SegmentDef {
    const char* node;
    const char* label;
    V3 a, b;
    float ra, rb, flat;
};

const SegmentDef kBonecoSegments[12] = {
    {"Cabeca", "cabeça", {0.0f, 1.55f, 0.0f}, {-0.02f, 1.76f, 0.0f}, 0.1f, 0.1f, 0.82f},
    {"Tronco", "tronco", {0.03f, 0.9f, 0.0f}, {0.02f, 1.46f, 0.0f}, 0.15f, 0.17f, 1.45f},
    {"BracoE", "braço esquerdo", {0.02f, 1.38f, 0.25f}, {-0.12f, 1.14f, 0.25f}, 0.058f, 0.05f, 1.0f},
    {"AntebracoE", "antebraço esquerdo", {-0.15f, 1.15f, 0.24f}, {-0.505f, 1.28f, 0.1f}, 0.048f, 0.042f, 1.0f},
    {"BracoD", "braço direito", {0.02f, 1.38f, -0.25f}, {-0.08f, 1.12f, -0.28f}, 0.058f, 0.05f, 1.0f},
    {"AntebracoD", "antebraço direito", {-0.11f, 1.11f, -0.27f}, {-0.5f, 1.12f, -0.15f}, 0.048f, 0.042f, 1.0f},
    {"CoxaE", "coxa esquerda", {0.03f, 0.9f, 0.1f}, {-0.04f, 0.5f, 0.11f}, 0.085f, 0.064f, 1.0f},
    {"CoxaD", "coxa direita", {0.03f, 0.9f, -0.1f}, {-0.04f, 0.5f, -0.11f}, 0.085f, 0.064f, 1.0f},
    {"PanturrilhaE", "panturrilha esquerda", {-0.04f, 0.47f, 0.11f}, {0.02f, 0.1f, 0.11f}, 0.062f, 0.045f, 1.0f},
    {"PanturrilhaD", "panturrilha direita", {-0.04f, 0.47f, -0.11f}, {0.02f, 0.1f, -0.11f}, 0.062f, 0.045f, 1.0f},
    {"PeE", "pé esquerdo", {0.06f, 0.05f, 0.11f}, {-0.17f, 0.045f, 0.12f}, 0.05f, 0.045f, 1.15f},
    {"PeD", "pé direito", {0.06f, 0.05f, -0.11f}, {-0.17f, 0.045f, -0.12f}, 0.05f, 0.045f, 1.15f},
};

// ---------------------------------------------------------------------------
// Procedural rock topology (port of rock_body.gd)
// ---------------------------------------------------------------------------

struct RockTopology {
    std::vector<V3> dirs;
    std::vector<int> tris; // Godot-clockwise outward
};

void buildRockTopology(RockTopology& out, int detail = 44)
{
    const float t = (1.0f + std::sqrt(5.0f)) / 2.0f;
    const V3 corners[12] = {
        v3(-1, t, 0), v3(1, t, 0), v3(-1, -t, 0), v3(1, -t, 0),
        v3(0, -1, t), v3(0, 1, t), v3(0, -1, -t), v3(0, 1, -t),
        v3(t, 0, -1), v3(t, 0, 1), v3(-t, 0, -1), v3(-t, 0, 1)
    };
    const int faces[60] = {
        0, 11, 5, 0, 5, 1, 0, 1, 7, 0, 7, 10, 0, 10, 11,
        1, 5, 9, 5, 11, 4, 11, 10, 2, 10, 7, 6, 7, 1, 8,
        3, 9, 4, 3, 4, 2, 3, 2, 6, 3, 6, 8, 3, 8, 9,
        4, 9, 5, 2, 4, 11, 6, 2, 10, 8, 6, 7, 9, 8, 1
    };
    const int cols = detail + 1;
    std::unordered_map<int, int> shared;
    std::vector<int> tris;

    auto addVertex = [&](V3 p) -> int {
        out.dirs.push_back(normalize(p));
        return (int)out.dirs.size() - 1;
    };
    auto cornerVertex = [&](int u, V3 p) -> int {
        const int key = -1 - u;
        auto it = shared.find(key);
        if (it != shared.end()) return it->second;
        const int id = addVertex(p);
        shared.emplace(key, id);
        return id;
    };
    auto edgeVertex = [&](int u, int v, int step, V3 p) -> int {
        const int key = u < v ? (u * 12 + v) * 64 + step
                              : (v * 12 + u) * 64 + (cols - step);
        auto it = shared.find(key);
        if (it != shared.end()) return it->second;
        const int id = addVertex(p);
        shared.emplace(key, id);
        return id;
    };

    for (int f = 0; f < 60; f += 3) {
        const int ia = faces[f], ib = faces[f + 1], ic = faces[f + 2];
        const V3 a = corners[ia], b = corners[ib], c = corners[ic];
        std::vector<std::vector<int>> grid;
        grid.reserve((size_t)cols + 1);
        for (int i = 0; i <= cols; ++i) {
            const V3 aj = lerpV3(a, c, (float)i / (float)cols);
            const V3 bj = lerpV3(b, c, (float)i / (float)cols);
            const int rows = cols - i;
            std::vector<int> row;
            row.reserve((size_t)rows + 1);
            for (int j = 0; j <= rows; ++j) {
                const V3 p = rows == 0 ? aj : lerpV3(aj, bj, (float)j / (float)rows);
                int index = 0;
                if (i == cols) {
                    index = cornerVertex(ic, p);
                } else if (i == 0 && j == 0) {
                    index = cornerVertex(ia, p);
                } else if (i == 0 && j == rows) {
                    index = cornerVertex(ib, p);
                } else if (i == 0) {
                    index = edgeVertex(ia, ib, j, p);
                } else if (j == 0) {
                    index = edgeVertex(ia, ic, i, p);
                } else if (j == rows) {
                    index = edgeVertex(ib, ic, i, p);
                } else {
                    index = addVertex(p);
                }
                row.push_back(index);
            }
            grid.push_back(std::move(row));
        }
        for (int i = 0; i < cols; ++i) {
            for (int j = 0; j < 2 * (cols - i) - 1; ++j) {
                const int k = j / 2;
                if ((j & 1) == 0) {
                    tris.push_back(grid[i][k + 1]);
                    tris.push_back(grid[i + 1][k]);
                    tris.push_back(grid[i][k]);
                } else {
                    tris.push_back(grid[i][k + 1]);
                    tris.push_back(grid[i + 1][k + 1]);
                    tris.push_back(grid[i + 1][k]);
                }
            }
        }
    }
    // Reference reverses the order so Godot (clockwise front) draws outward.
    out.tris.resize(tris.size());
    for (size_t i = 0; i + 2 < tris.size(); i += 3) {
        out.tris[i] = tris[i];
        out.tris[i + 1] = tris[i + 2];
        out.tris[i + 2] = tris[i + 1];
    }
}

// ---------------------------------------------------------------------------
// GLB transform helpers
// ---------------------------------------------------------------------------

V3 transformPoint(const labgl::m44f& m, V3 p)
{
    return V3{
        m.m[0] * p.x + m.m[4] * p.y + m.m[8] * p.z + m.m[12],
        m.m[1] * p.x + m.m[5] * p.y + m.m[9] * p.z + m.m[13],
        m.m[2] * p.x + m.m[6] * p.y + m.m[10] * p.z + m.m[14]};
}

V3 transformNormal(const labgl::m44f& m, V3 n)
{
    const V3 c0{m.m[0], m.m[1], m.m[2]};
    const V3 c1{m.m[4], m.m[5], m.m[6]};
    const V3 c2{m.m[8], m.m[9], m.m[10]};
    // Cofactor matrix (det * inverse-transpose) keeps normals perpendicular.
    const V3 r0 = cross(c1, c2);
    const V3 r1 = cross(c2, c0);
    const V3 r2 = cross(c0, c1);
    V3 out{r0.x * n.x + r1.x * n.y + r2.x * n.z,
           r0.y * n.x + r1.y * n.y + r2.y * n.z,
           r0.z * n.x + r1.z * n.y + r2.z * n.z};
    return normalize(out);
}

struct WeldKey {
    int x = 0, y = 0, z = 0, part = 0;
    bool operator==(const WeldKey& o) const
    {
        return x == o.x && y == o.y && z == o.z && part == o.part;
    }
};
struct WeldKeyHash {
    size_t operator()(const WeldKey& k) const
    {
        uint64_t h = (uint64_t)(uint32_t)k.x * 73856093ull;
        h ^= (uint64_t)(uint32_t)k.y * 19349663ull;
        h ^= (uint64_t)(uint32_t)k.z * 83492791ull;
        h ^= (uint64_t)(uint32_t)k.part * 2654435761ull;
        return (size_t)h;
    }
};

struct CellKey {
    int x = 0, y = 0, z = 0;
    bool operator==(const CellKey& o) const { return x == o.x && y == o.y && z == o.z; }
};
struct CellKeyHash {
    size_t operator()(const CellKey& k) const
    {
        uint64_t h = (uint64_t)(uint32_t)k.x * 73856093ull;
        h ^= (uint64_t)(uint32_t)k.y * 19349663ull;
        h ^= (uint64_t)(uint32_t)k.z * 83492791ull;
        return (size_t)h;
    }
};

inline CellKey contactCell(V3 p)
{
    return CellKey{(int)std::floor(p.x / kBodyContactDist),
                   (int)std::floor(p.y / kBodyContactDist),
                   (int)std::floor(p.z / kBodyContactDist)};
}

std::string composeBodyMsl(const char* defines, const char* body)
{
    std::string out;
    out.reserve(4096);
    out += "#include <metal_stdlib>\nusing namespace metal;\n\n";
    if (defines && *defines) {
        out += defines;
        out += "\n";
    }
    out += sim_msl::kBodyCommonMsl;
    out += "\n";
    out += sim_msl::kBodyHeatMsl;
    out += "\n";
    out += body;
    return out;
}

} // namespace

const BurnableMaterial& defaultBurnableMaterial()
{
    return materialTable().front();
}

const BurnableMaterial* findBurnableMaterial(const char* key)
{
    if (!key) return nullptr;
    for (const auto& m : materialTable())
        if (std::strcmp(m.key, key) == 0) return &m;
    return nullptr;
}

const char* burnableKindKey(BurnableKind kind)
{
    switch (kind) {
        case BurnableKind::Rock: return "rocha";
        case BurnableKind::Tora: return "tora";
        case BurnableKind::Escudo: return "escudo";
        case BurnableKind::Boneco: return "boneco";
        case BurnableKind::TochaPonta: return "tocha_ponta";
    }
    return "rocha";
}

bool parseBurnableKind(const char* key, BurnableKind* out)
{
    if (!key || !out) return false;
    if (std::strcmp(key, "rocha") == 0) { *out = BurnableKind::Rock; return true; }
    if (std::strcmp(key, "tora") == 0) { *out = BurnableKind::Tora; return true; }
    if (std::strcmp(key, "escudo") == 0) { *out = BurnableKind::Escudo; return true; }
    if (std::strcmp(key, "boneco") == 0) { *out = BurnableKind::Boneco; return true; }
    if (std::strcmp(key, "tocha_ponta") == 0) { *out = BurnableKind::TochaPonta; return true; }
    return false;
}

BurnableBuildOptions defaultBurnableBuildOptions(BurnableKind kind)
{
    BurnableBuildOptions o;
    o.basePoint = Vec3{kRockCenter.x, 0.0f, kRockCenter.z};
    o.volPad = 0.5f;
    o.rotatable = false;
    o.rockSeed = 3.7;
    if (kind == BurnableKind::Boneco) {
        o.volPad = 0.3f;
        o.rotatable = true;
    } else if (kind == BurnableKind::TochaPonta) {
        o.volPad = 0.1f;
    }
    return o;
}

// ---------------------------------------------------------------------------
// BodyKernels
// ---------------------------------------------------------------------------

bool BodyKernels::init(GpuContext& gpu, std::string* error)
{
    destroy(gpu);
    if (!gpu.computeAvailable()) {
        if (error) *error = "body kernels require a compute backend";
        return false;
    }
    auto make = [&](Kernel& out, const char* name, const char* defines,
                    const char* body, int paramBytes,
                    std::vector<BindingRequirement> reqs, const char* label) -> bool {
        KernelSpec spec;
        spec.name = name;
        spec.msl = composeBodyMsl(defines, body);
        spec.paramBlockBytes = paramBytes;
        spec.bindings = std::move(reqs);
        std::string e;
        out = gpu.createKernel(spec, &e);
        if (!out.valid()) {
            if (error) *error = std::string(label) + ": " +
                                (e.empty() ? out.lastError : e);
            return false;
        }
        return true;
    };
    const int pb = (int)sizeof(BodyBlock);
    if (!make(kSeed0_, "labfire_body_seed0", "#define BODY_SEED_MODE 0",
              sim_msl::kBodySeedMsl, pb,
              {requireSsbo(1), requireSampler(2, 2), requireSampler(3, 3),
               requireSsbo(4), requireSsbo(5)},
              "body seed0 kernel")) return false;
    if (!make(kSeed1_, "labfire_body_seed1", "#define BODY_SEED_MODE 1",
              sim_msl::kBodySeedMsl, pb,
              {requireSsbo(1), requireSampler(2, 2), requireSampler(3, 3),
               requireSsbo(4), requireSsbo(5)},
              "body seed1 kernel")) return false;
    for (int i = 0; i < 7; ++i) {
        char def[64];
        std::snprintf(def, sizeof def, "#define BODY_JFA_STEP %d", kJfaSteps[i]);
        char nm[64];
        std::snprintf(nm, sizeof nm, "labfire_body_jfa_%d", kJfaSteps[i]);
        if (!make(kJfa_[i], nm, def, sim_msl::kBodyJfaMsl, pb,
                  {requireSsbo(1), requireSsbo(2), requireSsbo(3)},
                  "body jfa kernel")) return false;
    }
    if (!make(kResolve_, "labfire_body_resolve", nullptr,
              sim_msl::kBodyResolveMsl, pb,
              {requireSsbo(1), requireSsbo(2), requireSampler(3, 3),
               requireSampler(4, 4), requireImage(5)},
              "body resolve kernel")) return false;
    if (!make(kPose_, "labfire_body_pose", nullptr, sim_msl::kBodyPoseMsl, pb,
              {requireSsbo(1), requireSsbo(2)},
              "body pose kernel")) return false;
    const std::vector<BindingRequirement> stepBindings = {
        requireSsbo(1), requireSsbo(2), requireSampler(3, 3),
        requireSampler(4, 4), requireSampler(5, 5), requireImage(6),
        requireSampler(7, 7)};
    if (!make(kStepA_, "labfire_body_step_a", nullptr,
              sim_msl::kBodyStepMsl, pb, stepBindings,
              "body step A kernel")) return false;
    if (!make(kStepB_, "labfire_body_step_b", nullptr,
              sim_msl::kBodyStepMsl, pb, stepBindings,
              "body step B kernel")) return false;
    if (!make(kFinalize_, "labfire_body_finalize", nullptr,
              sim_msl::kBodyFinalizeMsl, pb,
              {requireSsbo(1), requireSsbo(2), requireSampler(3, 3),
               requireSampler(4, 4), requireImage(5), requireImage(6)},
              "body finalize kernel")) return false;
    if (!make(kFinalizeBase_, "labfire_body_finalize_base",
              "#define BODY_BASE_NORMALS 1", sim_msl::kBodyFinalizeMsl, pb,
              {requireSsbo(1), requireSsbo(2), requireSampler(3, 3),
               requireSampler(4, 4), requireImage(5), requireImage(6),
               requireImage(7)},
              "body finalize base kernel")) return false;
    if (!make(kParts_, "labfire_body_parts", nullptr,
              sim_msl::kBodyPartsMsl, pb,
              {requireSsbo(1), requireSampler(2, 2), requireImage(3),
               requireSsbo(4), requireSampler(5, 5), requireSampler(6, 6),
               requireSampler(7, 7)},
              "body parts kernel")) return false;
    if (!make(kStats_, "labfire_body_stats", nullptr,
              sim_msl::kBodyStatsMsl, pb,
              {requireSsbo(1), requireSampler(2, 2), requireSampler(3, 3),
               requireSsbo(4)},
              "body stats kernel")) return false;
    if (error) error->clear();
    return true;
}

void BodyKernels::destroy(GpuContext& gpu)
{
    Kernel* ks[] = {&kSeed0_, &kSeed1_, &kJfa_[0], &kJfa_[1], &kJfa_[2],
                    &kJfa_[3], &kJfa_[4], &kJfa_[5], &kJfa_[6], &kResolve_,
                    &kPose_, &kStepA_, &kStepB_, &kFinalize_, &kFinalizeBase_,
                    &kParts_, &kStats_};
    for (Kernel* k : ks) {
        if (k && k->valid()) gpu.destroyKernel(*k);
    }
}

bool BodyKernels::valid() const
{
    if (!kSeed0_.valid() || !kSeed1_.valid() || !kResolve_.valid() || !kPose_.valid())
        return false;
    if (!kStepA_.valid() || !kStepB_.valid() || !kFinalize_.valid() ||
        !kFinalizeBase_.valid() || !kParts_.valid() || !kStats_.valid())
        return false;
    for (int i = 0; i < 7; ++i)
        if (!kJfa_[i].valid()) return false;
    return true;
}

// ---------------------------------------------------------------------------
// Burnable geometry preprocessing
// ---------------------------------------------------------------------------

bool Burnable::loadGlbSource(const char* assetKey, BurnableKind kind,
                             const BurnableBuildOptions& /*options*/, Assets& assets,
                             RawSource* out, std::string* error)
{
    std::unique_ptr<labgl::Rig> rig;
    std::string e;
    if (!assets.loadRig(assetKey, rig, &e) || !rig) {
        if (error) *error = std::string("burnable ") + burnableKindKey(kind) +
                            ": " + (e.empty() ? "loadRig failed" : e);
        return false;
    }
    RawSource src;
    src.ccwOutward = true; // glTF indices are CCW outward (verified per mesh)
    rig->forEachVisibleNode([&](const labgl::RigNode& node, const labgl::m44f& world) {
        if (!node.mesh) return;
        const labgl::Mesh& mesh = *node.mesh;
        if (mesh.frames.empty()) return;
        const auto& frame = mesh.frames[0].frame;
        if (frame.empty()) return;
        const uint32_t base = (uint32_t)src.pos.size();
        for (const labgl::ImmVertex& v : frame) {
            const V3 p = transformPoint(world, V3{v.pos[0], v.pos[1], v.pos[2]});
            V3 n = transformNormal(world, V3{v.normal[0], v.normal[1], v.normal[2]});
            if (!(dot(n, n) > 1.0e-12f)) n = V3{0.0f, 1.0f, 0.0f};
            src.pos.push_back(toVec3(p));
            src.nrm.push_back(toVec3(n));
            src.uv.push_back(Vec2{v.tc[0], v.tc[1]});
            src.part.push_back(0);
            src.materialSlot.push_back(0);
        }
        if (mesh.topology.indices.empty()) {
            for (uint32_t i = 0; i < (uint32_t)frame.size(); ++i)
                src.idx.push_back(base + i);
        } else {
            for (uint32_t idx : mesh.topology.indices)
                src.idx.push_back(base + idx);
        }
    });
    if (src.pos.empty()) {
        if (error) *error = std::string("burnable ") + burnableKindKey(kind) +
                            ": GLB has no visible mesh vertices";
        return false;
    }
    *out = std::move(src);
    if (error) error->clear();
    return true;
}

bool Burnable::buildBoneco(BurnableBuildOptions options, RawSource* out, std::string* error)
{
    (void)options;
    RawSource src;
    src.ccwOutward = false; // generated meshes are Godot-clockwise outward

    auto addMesh = [&](RawMesh&& mesh, int part, int matSlot) {
        const uint32_t offset = (uint32_t)src.pos.size();
        for (size_t i = 0; i < mesh.pos.size(); ++i) {
            src.pos.push_back(toVec3(mesh.pos[i]));
            src.nrm.push_back(toVec3(mesh.nrm[i]));
            src.uv.push_back(mesh.uv[i]);
            src.part.push_back(part);
            src.materialSlot.push_back(matSlot);
        }
        for (uint32_t idx : mesh.idx) src.idx.push_back(offset + idx);
    };

    // Root material/part 0 (no meshes outside parts for boneco).
    parts_.clear();
    parts_.push_back(BurnablePart{"", "boneco", findBurnableMaterial("boneco"), 0, 0, false});
    for (int i = 0; i < 12; ++i) {
        const SegmentDef& sd = kBonecoSegments[i];
        parts_.push_back(BurnablePart{sd.node, sd.label,
                                      findBurnableMaterial("boneco"), 0, 0, true});
        addMesh(bonecoSegment(sd.a, sd.b, sd.ra, sd.rb, sd.flat), i + 1, 0);
        if (i == 0) {
            addMesh(bonecoSegment(V3{0.025f, 1.42f, 0.0f}, V3{0.01f, 1.56f, 0.0f},
                                  0.048f, 0.044f, 1.0f), i + 1, 0);
        }
    }
    const int woodPart = (int)parts_.size();
    parts_.push_back(BurnablePart{"Madeira", "escudo (madeira)",
                                  findBurnableMaterial("boneco_escudo_madeira"),
                                  0, 0, true});
    addMesh(bonecoDisc(), woodPart, 1);
    const int ironPart = (int)parts_.size();
    parts_.push_back(BurnablePart{"Ferro", "escudo (ferro)",
                                  findBurnableMaterial("boneco_escudo_ferro"),
                                  0, 0, true});
    addMesh(bonecoTorus(), ironPart, 2);
    const V3 bossC = add(kShieldC, V3{-kShieldT * 0.5f - 0.03f, 0.0f, 0.0f});
    addMesh(bonecoEllipsoid(bossC, V3{0.07f, 0.13f, 0.13f},
                            V3{1, 0, 0}, V3{0, 1, 0}, V3{0, 0, 1}),
            ironPart, 2);
    for (float dy : {-0.27f, 0.27f}) {
        const float half = std::sqrt(kShieldR * kShieldR - dy * dy) - 0.02f;
        const V3 sc = add(kShieldC, V3{-kShieldT * 0.5f - 0.004f, dy, 0.0f});
        addMesh(bonecoStrap(sc, half), ironPart, 2);
    }
    bodyMaterial_ = findBurnableMaterial("boneco");
    materialKeys_ = {"boneco", "boneco_escudo_madeira", "boneco_escudo_ferro"};
    *out = std::move(src);
    (void)error;
    return true;
}

bool Burnable::buildRock(BurnableBuildOptions options, BurnableKind kind,
                         Assets& assets, std::string* error)
{
    (void)assets;
    (void)kind;
    RockTopology topo;
    buildRockTopology(topo, 44);
    const int n = (int)topo.dirs.size();
    if (n <= 0) {
        if (error) *error = "rock topology generated no vertices";
        return false;
    }
    parts_.clear();
    parts_.push_back(BurnablePart{"", "rocha", findBurnableMaterial("rocha"), n,
                                  (int)(topo.tris.size() / 3), true});
    bodyMaterial_ = findBurnableMaterial("rocha");
    materialKeys_ = {"rocha"};

    const V3 base = fromVec3(options.basePoint);
    const V3 center{base.x, base.y + kRockCenter.y, base.z};
    const float floorY = -kRockCenter.y + 0.02f;
    const float s = (float)options.rockSeed;

    positions_.resize((size_t)n);
    jitter_.resize((size_t)n);
    vertexPart_.assign((size_t)n, 0);
    renderPos_.resize((size_t)n);
    renderNrm_.assign((size_t)n, Vec3{0.0f, 1.0f, 0.0f});
    renderUv_.assign((size_t)n, Vec2{0.0f, 0.0f});
    renderSimIndex_.resize((size_t)n);
    renderPart_.assign((size_t)n, 0);

    for (int i = 0; i < n; ++i) {
        const V3 d = topo.dirs[i];
        float big = 0.0f;
        float amp = 0.5f;
        float f = 1.1f;
        for (int o = 0; o < 4; ++o) {
            big += amp * bodyNoise(d.x * f + s, d.y * f + s * 0.7f, d.z * f - s);
            amp *= 0.5f;
            f *= 2.03f;
        }
        const float ridged = 1.0f - std::fabs(bodyNoise(d.x * 3.1f + s, d.y * 3.1f, d.z * 3.1f)) * 2.0f;
        const float fine = bodyNoise(d.x * 9.0f + s, d.y * 9.0f, d.z * 9.0f);
        const float r = clampf(1.0f + big * 0.42f + ridged * 0.07f + fine * 0.03f,
                               0.72f, 1.3f) * kRockRadius;
        float y = d.y * r * 0.9f;
        if (y < floorY + 0.35f) {
            y = floorY + (y - floorY) * 0.25f +
                ((y < floorY) ? (floorY - y) * 0.2f : 0.0f);
        }
        if (y < floorY) y = floorY;
        const V3 p{center.x + d.x * r, center.y + y, center.z + d.z * r * 0.94f};
        positions_[i] = toVec3(p);
        renderPos_[i] = positions_[i];
        renderSimIndex_[i] = i;
        jitter_[i] = 0.75f + 0.5f * (bodyNoise(d.x * 5.0f - s, d.y * 5.0f,
                                               d.z * 5.0f + s) * 0.5f + 0.5f);
    }
    simTris_ = topo.tris;
    renderIndices_.resize(topo.tris.size());
    for (size_t i = 0; i < topo.tris.size(); ++i)
        renderIndices_[i] = (uint32_t)topo.tris[i];
    *error = std::string();
    return true;
}

bool Burnable::buildFromSource(const RawSource& src, bool weld,
                               const BurnableBuildOptions& options, std::string* error)
{
    (void)weld;
    const int nRaw = (int)src.pos.size();
    if (nRaw <= 0) {
        if (error) *error = std::string("burnable ") + burnableKindKey(kind_) +
                            ": no source vertices";
        return false;
    }
    std::unordered_map<WeldKey, int, WeldKeyHash> weldMap;
    positions_.clear();
    vertexPart_.clear();
    renderPos_ = src.pos;
    renderNrm_ = src.nrm;
    renderUv_ = src.uv;
    renderPart_ = src.part;
    renderIndices_ = src.idx;
    renderSimIndex_.resize((size_t)nRaw);
    for (int i = 0; i < nRaw; ++i) {
        const Vec3& p = src.pos[i];
        const int part = src.part[i];
        const WeldKey key{(int)std::lround((double)p.x * 2000.0),
                          (int)std::lround((double)p.y * 2000.0),
                          (int)std::lround((double)p.z * 2000.0), part};
        auto it = weldMap.find(key);
        int simIdx = -1;
        if (it == weldMap.end()) {
            simIdx = (int)positions_.size();
            weldMap.emplace(key, simIdx);
            positions_.push_back(p);
            vertexPart_.push_back(part);
        } else {
            simIdx = it->second;
        }
        renderSimIndex_[i] = simIdx;
    }
    const int n = (int)positions_.size();
    simTris_.clear();
    for (size_t i = 0; i + 2 < renderIndices_.size(); i += 3) {
        int a = renderSimIndex_[renderIndices_[i]];
        int b = renderSimIndex_[renderIndices_[i + 1]];
        int c = renderSimIndex_[renderIndices_[i + 2]];
        if (src.ccwOutward) {
            // Store simulation triangles in Godot-clockwise order so
            // _build_adjacency's (a,c,b) ring is CCW-outward (as reference).
            std::swap(b, c);
        }
        if (a != b && b != c && c != a) {
            simTris_.push_back(a);
            simTris_.push_back(b);
            simTris_.push_back(c);
        }
    }
    if (simTris_.empty()) {
        if (error) *error = std::string("burnable ") + burnableKindKey(kind_) +
                            ": no valid triangles after weld";
        return false;
    }
    jitter_.resize((size_t)n);
    for (int i = 0; i < n; ++i) {
        const Vec3 p = positions_[i];
        jitter_[i] = 0.75f + 0.5f * (bodyNoise(p.x * 5.0f, p.y * 5.0f, p.z * 5.0f) * 0.5f + 0.5f);
    }
    // Add base point world translation to generated/GLB local coordinates.
    const V3 base = fromVec3(options.basePoint);
    if (std::fabs(base.x) > 1.0e-30f || std::fabs(base.y) > 1.0e-30f ||
        std::fabs(base.z) > 1.0e-30f) {
        auto shift = [&](Vec3& q) { q.x += base.x; q.y += base.y; q.z += base.z; };
        for (Vec3& q : positions_) shift(q);
        for (Vec3& q : renderPos_) shift(q);
    }
    // Per-part counts and listed flags.
    for (auto& part : parts_) {
        part.vertexCount = 0;
        part.triangleCount = 0;
    }
    for (int part : vertexPart_) {
        if (part >= 0 && part < (int)parts_.size()) parts_[part].vertexCount++;
    }
    for (size_t i = 0; i + 2 < simTris_.size(); i += 3) {
        const int part = vertexPart_[simTris_[i]];
        if (part >= 0 && part < (int)parts_.size()) parts_[part].triangleCount++;
    }
    const bool hasPart0 = !vertexPart_.empty() &&
        std::find(vertexPart_.begin(), vertexPart_.end(), 0) != vertexPart_.end();
    for (int k = 0; k < (int)parts_.size(); ++k) {
        parts_[k].listed = (k > 0) || (parts_.size() == 1) || hasPart0;
    }
    (void)error;
    return true;
}

void Burnable::buildAdjacency()
{
    const int n = (int)positions_.size();
    adjacency_.assign((size_t)n * kBodyAdjStride, 0);
    brokenVertices_ = 0;
    adjacencyLinks_ = 0;
    std::unordered_map<uint64_t, int> nextOf;
    std::vector<int> first((size_t)n, -1);
    nextOf.reserve(simTris_.size());
    for (size_t i = 0; i + 2 < simTris_.size(); i += 3) {
        // Reference reverses Godot triangles here: (a, c, b) makes an
        // anti-clockwise ring seen from outside, so body_finalize normals out.
        const int a = simTris_[i];
        const int b = simTris_[i + 2];
        const int c = simTris_[i + 1];
        nextOf[((uint64_t)a * (uint64_t)n) + (uint64_t)b] = c;
        nextOf[((uint64_t)b * (uint64_t)n) + (uint64_t)c] = a;
        nextOf[((uint64_t)c * (uint64_t)n) + (uint64_t)a] = b;
        first[a] = b;
        first[b] = c;
        first[c] = a;
    }
    for (int v = 0; v < n; ++v) {
        const int start = first[v];
        int k = 0;
        if (start >= 0) {
            int cur = start;
            while (k < kBodyAdjMax) {
                adjacency_[(size_t)v * kBodyAdjStride + k] = cur;
                k++;
                auto it = nextOf.find(((uint64_t)v * (uint64_t)n) + (uint64_t)cur);
                if (it == nextOf.end()) {
                    brokenVertices_++;
                    break;
                }
                cur = it->second;
                if (cur == start) break;
            }
        }
        adjacency_[(size_t)v * kBodyAdjStride + kBodyAdjMax] = k;
        adjacencyLinks_ += k;
    }
    buildContacts();
    texW_ = kBodyTexWidth;
    texH_ = (n + texW_ - 1) / texW_;
}

void Burnable::buildContacts()
{
    contactVertices_ = 0;
    contactPairs_ = 0;
    if (parts_.size() < 2) return;
    bool touching = false;
    for (const auto& p : parts_)
        if (p.material && p.material->contactConductance > 0.0f) touching = true;
    if (!touching) return;
    std::unordered_map<CellKey, std::vector<int>, CellKeyHash> grid;
    grid.reserve(positions_.size());
    for (int v = 0; v < (int)positions_.size(); ++v)
        grid[contactCell(fromVec3(positions_[v]))].push_back(v);
    int linked = 0;
    for (int v = 0; v < (int)positions_.size(); ++v) {
        const int kv = vertexPart_[v];
        const BurnableMaterial* mat = (kv >= 0 && kv < (int)parts_.size())
            ? parts_[kv].material : nullptr;
        if (!mat || mat->contactConductance <= 0.0f) continue;
        const V3 p = fromVec3(positions_[v]);
        const CellKey c = contactCell(p);
        int best = -1;
        float bestD = kBodyContactDist * kBodyContactDist;
        for (int dz = -1; dz <= 1; ++dz) {
            for (int dy = -1; dy <= 1; ++dy) {
                for (int dx = -1; dx <= 1; ++dx) {
                    auto it = grid.find(CellKey{c.x + dx, c.y + dy, c.z + dz});
                    if (it == grid.end()) continue;
                    for (int u : it->second) {
                        if (vertexPart_[u] == kv) continue;
                        const V3 pu = fromVec3(positions_[u]);
                        const float ddx = p.x - pu.x, ddy = p.y - pu.y, ddz = p.z - pu.z;
                        const float d = ddx * ddx + ddy * ddy + ddz * ddz;
                        if (d < bestD) {
                            bestD = d;
                            best = u;
                        }
                    }
                }
            }
        }
        if (best >= 0) {
            adjacency_[(size_t)v * kBodyAdjStride + kBodyAdjMax + 1] = best + 1;
            linked++;
            // Count mutual links as one contact pair.
            const int back = adjacency_[(size_t)best * kBodyAdjStride + kBodyAdjMax + 1];
            if (back == v + 1) contactPairs_++;
        }
    }
    contactVertices_ = linked;
}

void Burnable::computeBaseNormals()
{
    const int n = (int)positions_.size();
    posedPositions_.resize((size_t)n);
    for (int i = 0; i < n; ++i) {
        const V3 p = fromVec3(positions_[i]);
        const V3 q{
            pose_[0][0] * p.x + pose_[0][1] * p.y + pose_[0][2] * p.z + pose_[0][3],
            pose_[1][0] * p.x + pose_[1][1] * p.y + pose_[1][2] * p.z + pose_[1][3],
            pose_[2][0] * p.x + pose_[2][1] * p.y + pose_[2][2] * p.z + pose_[2][3]};
        posedPositions_[i] = toVec3(q);
    }
    baseNormals_.assign((size_t)n, Vec3{0.0f, 1.0f, 0.0f});
    for (int v = 0; v < n; ++v) {
        const V3 p = fromVec3(posedPositions_[v]);
        const int count = adjacency_[(size_t)v * kBodyAdjStride + kBodyAdjMax];
        if (count < 3) {
            baseNormals_[v] = Vec3{0.0f, 1.0f, 0.0f};
            continue;
        }
        const int nb0 = adjacency_[(size_t)v * kBodyAdjStride];
        const V3 first = sub(fromVec3(posedPositions_[nb0]), p);
        V3 prev = first;
        V3 nrm{0.0f, 0.0f, 0.0f};
        for (int k = 1; k < count; ++k) {
            const int nb = adjacency_[(size_t)v * kBodyAdjStride + k];
            const V3 cur = sub(fromVec3(posedPositions_[nb]), p);
            nrm = add(nrm, cross(prev, cur));
            prev = cur;
        }
        nrm = add(nrm, cross(prev, first));
        const float l = len(nrm);
        if (l > 1.0e-12f) nrm = mul(nrm, 1.0f / l);
        else nrm = V3{0.0f, 1.0f, 0.0f};
        baseNormals_[v] = toVec3(nrm);
    }
}

void Burnable::measureShape()
{
    Vec3 lo{std::numeric_limits<float>::infinity(),
            std::numeric_limits<float>::infinity(),
            std::numeric_limits<float>::infinity()};
    Vec3 hi{-std::numeric_limits<float>::infinity(),
            -std::numeric_limits<float>::infinity(),
            -std::numeric_limits<float>::infinity()};
    for (const Vec3& p : positions_) {
        lo.x = std::min(lo.x, p.x); lo.y = std::min(lo.y, p.y); lo.z = std::min(lo.z, p.z);
        hi.x = std::max(hi.x, p.x); hi.y = std::max(hi.y, p.y); hi.z = std::max(hi.z, p.z);
    }
    boundsMin_ = lo;
    boundsMax_ = hi;
    extent_ = Vec3{(hi.x - lo.x) * 0.5f, (hi.y - lo.y) * 0.5f, (hi.z - lo.z) * 0.5f};
    if (kind_ == BurnableKind::Rock) {
        // RockBody overrides: original rock center/radius, not measured.
        center0_ = Vec3{basePoint_.x, basePoint_.y + kRockCenter.y, basePoint_.z};
    } else {
        center0_ = Vec3{(lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f, (lo.z + hi.z) * 0.5f};
    }
    if (rotatable_) {
        float r = 0.0f;
        for (const Vec3& p : positions_) {
            const float dx = p.x - basePoint_.x;
            const float dz = p.z - basePoint_.z;
            r = std::max(r, std::sqrt(dx * dx + dz * dz));
        }
        lo.x = basePoint_.x - r;
        lo.z = basePoint_.z - r;
        hi.x = basePoint_.x + r;
        hi.z = basePoint_.z + r;
        center0_.x = basePoint_.x;
        center0_.z = basePoint_.z;
    }
    measureFront();
    volumeMin_ = Vec3{lo.x - volPad_, lo.y - volPad_, lo.z - volPad_};
    volumeMin_.y = std::max(volumeMin_.y, -0.1f);
    volumeSize_ = Vec3{hi.x + volPad_ - volumeMin_.x,
                       hi.y + volPad_ - volumeMin_.y,
                       hi.z + volPad_ - volumeMin_.z};
    obstacleCenter_ = center0_;
    obstacleRadius_ = front0_;
}

void Burnable::measureFront()
{
    const Vec3 mouth = worldConstants().mouthPos;
    V3 toMouth = normalize(V3{mouth.x - center0_.x, mouth.y - center0_.y,
                              mouth.z - center0_.z});
    float front = 0.0f;
    float widest = 0.05f;
    for (const Vec3& p0 : positions_) {
        const V3 p = fromVec3(p0);
        const V3 rel{
            pose_[0][0] * p.x + pose_[0][1] * p.y + pose_[0][2] * p.z + pose_[0][3] - center0_.x,
            pose_[1][0] * p.x + pose_[1][1] * p.y + pose_[1][2] * p.z + pose_[1][3] - center0_.y,
            pose_[2][0] * p.x + pose_[2][1] * p.y + pose_[2][2] * p.z + pose_[2][3] - center0_.z};
        const float along = dot(rel, toMouth);
        widest = std::max(widest, along);
        const V3 off = sub(rel, mul(toMouth, along));
        if (len(off) < 0.2f) front = std::max(front, along);
    }
    if (front <= 0.0f) front = widest;
    if (kind_ == BurnableKind::Rock) front = kRockRadius;
    front0_ = front;
}

void Burnable::updatePoseFromYaw()
{
    // Pivot around the vertical axis through basePoint: R*(p-base)+base.
    const float c = (float)std::cos(yaw_);
    const float s = (float)std::sin(yaw_);
    const Vec3 b = basePoint_;
    pose_[0][0] = c;  pose_[0][1] = 0.0f; pose_[0][2] = s;
    pose_[1][0] = 0.0f; pose_[1][1] = 1.0f; pose_[1][2] = 0.0f;
    pose_[2][0] = -s; pose_[2][1] = 0.0f; pose_[2][2] = c;
    pose_[0][3] = b.x - (c * b.x + s * b.z);
    pose_[1][3] = 0.0f;
    pose_[2][3] = b.z - (-s * b.x + c * b.z);
}

void Burnable::buildRenderSurfaces()
{
    renderUv2_.resize(renderPos_.size());
    const float tw = (float)std::max(1, texW_);
    const float th = (float)std::max(1, texH_);
    for (size_t i = 0; i < renderSimIndex_.size(); ++i) {
        const int s = renderSimIndex_[i];
        renderUv2_[i] = Vec2{((float)(s % texW_) + 0.5f) / tw,
                             ((float)(s / texW_) + 0.5f) / th};
    }
    renderSurfaces_.clear();
    for (size_t t = 0; t + 2 < renderIndices_.size(); t += 3) {
        const uint32_t i0 = renderIndices_[t];
        const int part = (i0 < renderPart_.size()) ? renderPart_[i0] : 0;
        const BurnableMaterial* mat = (part >= 0 && part < (int)parts_.size() &&
                                       parts_[part].material)
            ? parts_[part].material : bodyMaterial_;
        BurnRenderSurface* surf = nullptr;
        for (auto& s : renderSurfaces_)
            if (s.material == mat) { surf = &s; break; }
        if (!surf) {
            renderSurfaces_.push_back(BurnRenderSurface{mat, {}});
            surf = &renderSurfaces_.back();
        }
        surf->indices.push_back(renderIndices_[t]);
        surf->indices.push_back(renderIndices_[t + 1]);
        surf->indices.push_back(renderIndices_[t + 2]);
    }
}

void Burnable::poseMatrix(float out[16]) const
{
    // Column-major GL order from row-major pose_[row][col].
    out[0] = pose_[0][0]; out[1] = pose_[1][0]; out[2] = pose_[2][0]; out[3] = 0.0f;
    out[4] = pose_[0][1]; out[5] = pose_[1][1]; out[6] = pose_[2][1]; out[7] = 0.0f;
    out[8] = pose_[0][2]; out[9] = pose_[1][2]; out[10] = pose_[2][2]; out[11] = 0.0f;
    out[12] = pose_[0][3]; out[13] = pose_[1][3]; out[14] = pose_[2][3]; out[15] = 1.0f;
}

void Burnable::poseInverseMatrix(float out[16]) const
{
    // Rigid inverse: R^T and -R^T * t.
    float inv[3][3];
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c)
            inv[r][c] = pose_[c][r];
    const float t[3] = {pose_[0][3], pose_[1][3], pose_[2][3]};
    const float ti[3] = {
        -(inv[0][0] * t[0] + inv[0][1] * t[1] + inv[0][2] * t[2]),
        -(inv[1][0] * t[0] + inv[1][1] * t[1] + inv[1][2] * t[2]),
        -(inv[2][0] * t[0] + inv[2][1] * t[1] + inv[2][2] * t[2])};
    out[0] = inv[0][0]; out[1] = inv[1][0]; out[2] = inv[2][0]; out[3] = 0.0f;
    out[4] = inv[0][1]; out[5] = inv[1][1]; out[6] = inv[2][1]; out[7] = 0.0f;
    out[8] = inv[0][2]; out[9] = inv[1][2]; out[10] = inv[2][2]; out[11] = 0.0f;
    out[12] = ti[0]; out[13] = ti[1]; out[14] = ti[2]; out[15] = 1.0f;
}

void Burnable::computeGeometryHash()
{
    uint64_t h = 14695981039346656037ull;
    auto feed = [&](const void* data, size_t bytes) {
        h = fnv1a64(data, bytes, h);
    };
    if (!positions_.empty()) feed(positions_.data(), positions_.size() * sizeof(Vec3));
    if (!jitter_.empty()) feed(jitter_.data(), jitter_.size() * sizeof(float));
    if (!vertexPart_.empty()) feed(vertexPart_.data(), vertexPart_.size() * sizeof(int));
    if (!simTris_.empty()) feed(simTris_.data(), simTris_.size() * sizeof(int));
    if (!adjacency_.empty()) feed(adjacency_.data(), adjacency_.size() * sizeof(int));
    if (!renderPos_.empty()) feed(renderPos_.data(), renderPos_.size() * sizeof(Vec3));
    if (!renderNrm_.empty()) feed(renderNrm_.data(), renderNrm_.size() * sizeof(Vec3));
    if (!renderUv_.empty()) feed(renderUv_.data(), renderUv_.size() * sizeof(Vec2));
    if (!renderIndices_.empty()) feed(renderIndices_.data(), renderIndices_.size() * sizeof(uint32_t));
    if (!renderPart_.empty()) feed(renderPart_.data(), renderPart_.size() * sizeof(int));
    geometryHash_ = h;
}

bool Burnable::buildGeometry(BurnableKind kind, const BurnableBuildOptions& options,
                             Assets& assets, std::string* error)
{
    kind_ = kind;
    basePoint_ = options.basePoint;
    volPad_ = options.volPad;
    rotatable_ = options.rotatable;
    rockSeed_ = options.rockSeed;
    yaw_ = 0.0;
    tick_ = 0;
    refreshCount_ = 0;
    pose_[0][0] = 1; pose_[0][1] = 0; pose_[0][2] = 0; pose_[0][3] = 0;
    pose_[1][0] = 0; pose_[1][1] = 1; pose_[1][2] = 0; pose_[1][3] = 0;
    pose_[2][0] = 0; pose_[2][1] = 0; pose_[2][2] = 1; pose_[2][3] = 0;
    positions_.clear();
    jitter_.clear();
    vertexPart_.clear();
    simTris_.clear();
    renderPos_.clear();
    renderNrm_.clear();
    renderUv_.clear();
    renderSimIndex_.clear();
    renderPart_.clear();
    renderIndices_.clear();
    adjacency_.clear();
    parts_.clear();
    materialKeys_.clear();
    texW_ = kBodyTexWidth;
    texH_ = 1;
    brokenVertices_ = 0;
    contactVertices_ = 0;
    contactPairs_ = 0;
    adjacencyLinks_ = 0;

    std::string e;
    if (kind == BurnableKind::Rock) {
        if (!buildRock(options, kind, assets, &e)) {
            if (error) *error = e;
            return false;
        }
    } else if (kind == BurnableKind::Boneco) {
        RawSource src;
        if (!buildBoneco(options, &src, &e)) {
            if (error) *error = e;
            return false;
        }
        if (!buildFromSource(src, true, options, &e)) {
            if (error) *error = e;
            return false;
        }
    } else {
        RawSource src;
        const std::string assetKey = std::string(burnableKindKey(kind)) + ".glb";
        if (!loadGlbSource(assetKey.c_str(), kind, options, assets, &src, &e)) {
            if (error) *error = e;
            return false;
        }
        std::string key = burnableKindKey(kind);
        const char* matKey = kind == BurnableKind::TochaPonta ? "tocha" : key.c_str();
        bodyMaterial_ = findBurnableMaterial(matKey);
        parts_.clear();
        const int part = 0;
        const std::string label = bodyMaterial_ ? bodyMaterial_->hudName : key;
        std::string lower = label;
        for (char& c : lower) c = (char)std::tolower((unsigned char)c);
        parts_.push_back(BurnablePart{"", lower, bodyMaterial_, 0, 0, true});
        materialKeys_ = {matKey};
        for (int& p : src.part) p = part;
        for (int& m : src.materialSlot) m = 0;
        if (!buildFromSource(src, true, options, &e)) {
            if (error) *error = e;
            return false;
        }
    }

    buildAdjacency();
    measureShape();
    computeBaseNormals();
    computeGeometryHash();
    buildRenderSurfaces();
    buildOptions_ = options;
    active_ = true;
    done_ = false;
    finite_ = true;
    melted_ = 0.0f;
    finish_ = 0.0f;
    exposure_ = 0.0f;
    smoke_ = 0.0f;
    glow_ = 0.0f;
    poolTemp_ = 0.0f;
    poolRadius_ = 0.0f;
    poolVisible_ = false;
    hotValid_ = false;
    hotNormal_ = Vec3{0.0f, 1.0f, 0.0f};
    frontDirty_ = 0.0f;
    tick_ = 0;
    refreshCount_ = 0;
    events_.clear();
    eventCount_ = 0;
    lastPartEventTime_ = -1.0;
    partsSeq_ = 0;
    partsSeen_ = 0;
    statsPending_ = false;
    partsPending_ = false;
    statsDiscard_ = false;
    partsDiscard_ = false;
    drips_.assign(kBodyDrips, BurnableDrip{});
    dripCursor_ = 0;
    rngState_ = 1337u;
    updatePartArraysSize();
    const BurnableMaterial& bm = bodyMaterial_ ? *bodyMaterial_ : defaultBurnableMaterial();
    avgHeat_ = bm.startHeat;
    peakHeat_ = bm.startHeat;
    burning_ = (bm.ignitionPoint > 0.0f && bm.startHeat > bm.ignitionPoint) ? 1.0f : 0.0f;
    if (error) error->clear();
    return true;
}

// ---------------------------------------------------------------------------
// GPU lifecycle
// ---------------------------------------------------------------------------

namespace {

bool createTex2D(const char* name, int w, int h, GLenum internalFormat,
                 GLuint* out, std::string* error)
{
    *out = 0;
    GLuint tex = 0;
    glGenTextures(1, &tex);
    if (!tex) {
        if (error) *error = std::string(name) + ": glGenTextures failed";
        return false;
    }
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexImage2D(GL_TEXTURE_2D, 0, (GLint)internalFormat, w, h, 0, GL_RGBA,
                 GL_FLOAT, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);
    const GLenum err = glGetError();
    if (err != GL_NO_ERROR) {
        glDeleteTextures(1, &tex);
        if (error) {
            char buf[128];
            std::snprintf(buf, sizeof buf, "%s: glTexImage2D %dx%d error 0x%x",
                          name, w, h, (unsigned)err);
            *error = buf;
        }
        return false;
    }
    *out = tex;
    return true;
}

bool uploadTex2D(GLuint tex, int w, int h, GLenum internalFormat,
                 const std::vector<float>& floats, const std::vector<uint16_t>* halfBytes,
                 std::string* error)
{
    glBindTexture(GL_TEXTURE_2D, tex);
    if (internalFormat == GL_RGBA16F && halfBytes) {
#if defined(LABGL_BACKEND_METAL)
        // Metal's glTexSubImage2D copies raw rows in the texture's pixel
        // format; pass packed halfs. The GL path accepts GL_FLOAT below.
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_SHORT,
                        halfBytes->data());
#else
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_FLOAT,
                        floats.data());
#endif
    } else {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_FLOAT,
                        floats.data());
    }
    glBindTexture(GL_TEXTURE_2D, 0);
    const GLenum err = glGetError();
    if (err != GL_NO_ERROR) {
        if (error) {
            char buf[128];
            std::snprintf(buf, sizeof buf, "body texture upload %dx%d error 0x%x",
                          w, h, (unsigned)err);
            *error = buf;
        }
        return false;
    }
    return true;
}

} // namespace

bool Burnable::createTexture2D(const char* name, int w, int h, GLenum internalFormat,
                               GLuint* out, std::string* error)
{
    return createTex2D(name, w, h, internalFormat, out, error);
}

void Burnable::releaseTextures()
{
    if (stateTex_[0] || stateTex_[1]) {
        GLuint ts[2] = {stateTex_[0], stateTex_[1]};
        glDeleteTextures(2, ts);
        stateTex_[0] = stateTex_[1] = 0;
    }
    if (normalTex_) { glDeleteTextures(1, &normalTex_); normalTex_ = 0; }
    if (baseNormalTex_) { glDeleteTextures(1, &baseNormalTex_); baseNormalTex_ = 0; }
}

bool Burnable::uploadStateTextures(std::string* error)
{
    const BurnableMaterial& m = bodyMaterial_ ? *bodyMaterial_ : defaultBurnableMaterial();
    const float h = m.startHeat;
    const float b = (m.ignitionPoint > 0.0f && h > m.ignitionPoint) ? 1.0f : 0.0f;
    const size_t nTexels = (size_t)texW_ * (size_t)texH_;
    std::vector<float> start(nTexels * 4u, 0.0f);
    for (size_t i = 0; i < nTexels; ++i) {
        start[i * 4u + 0] = h;
        start[i * 4u + 1] = 0.0f;
        start[i * 4u + 2] = b;
        start[i * 4u + 3] = h;
    }
    if (!uploadTex2D(stateTex_[0], texW_, texH_, GL_RGBA32F, start, nullptr, error))
        return false;
    if (!uploadTex2D(stateTex_[1], texW_, texH_, GL_RGBA32F, start, nullptr, error))
        return false;
    return true;
}

bool Burnable::runFinalizeBaseKernel(GpuContext& gpu, BodyKernels& kernels,
                                     std::string* error)
{
    const BodyBlock params = packParams(0.0f, 0.0f, worldConstants().jetDir, 0.0f);
    Pass p(gpu, kernels.finalizeBase());
    p.label("body");
    p.params(params)
        .ssbo(1, staticBuf_)
        .ssbo(2, adjacencyBuf_)
        .samplerTexture(3, stateTex_[1], 3)
        .samplerTexture(4, stateTex_[1], 4)
        .imageTexture(5, stateTex_[0], GL_RGBA32F)
        .imageTexture(6, normalTex_, GL_RGBA16F)
        .imageTexture(7, baseNormalTex_, GL_RGBA16F)
        .threadgroup(8, 8, 1);
    std::string e;
    if (!p.dispatchForGrid(texW_, texH_, 1, &e)) {
        if (error) *error = "body_finalize_base dispatch: " + e;
        return false;
    }
    return true;
}

bool Burnable::runFinalizeKernel(GpuContext& gpu, BodyKernels& kernels,
                                 std::string* error)
{
    const BodyBlock params = packParams(0.0f, 0.0f, worldConstants().jetDir, 0.0f);
    Pass p(gpu, kernels.finalize());
    p.label("body");
    p.params(params)
        .ssbo(1, staticBuf_)
        .ssbo(2, adjacencyBuf_)
        .samplerTexture(3, stateTex_[1], 3)
        .samplerTexture(4, baseNormalTex_, 4)
        .imageTexture(5, stateTex_[0], GL_RGBA32F)
        .imageTexture(6, normalTex_, GL_RGBA16F)
        .threadgroup(8, 8, 1);
    std::string e;
    if (!p.dispatchForGrid(texW_, texH_, 1, &e)) {
        if (error) *error = "body_finalize dispatch: " + e;
        return false;
    }
    return true;
}

bool Burnable::uploadNormalTextures(std::string* error)
{
    const size_t nTexels = (size_t)texW_ * (size_t)texH_;
    std::vector<float> floats(nTexels * 4u, 0.0f);
    std::vector<uint16_t> halfs(nTexels * 4u, 0);
    const int n = (int)baseNormals_.size();
    for (int i = 0; i < n; ++i) {
        const size_t o = (size_t)i * 4u;
        floats[o + 0] = baseNormals_[i].x;
        floats[o + 1] = baseNormals_[i].y;
        floats[o + 2] = baseNormals_[i].z;
        floats[o + 3] = 0.0f;
        halfs[o + 0] = floatToHalf(baseNormals_[i].x);
        halfs[o + 1] = floatToHalf(baseNormals_[i].y);
        halfs[o + 2] = floatToHalf(baseNormals_[i].z);
        halfs[o + 3] = floatToHalf(0.0f);
    }
    if (!uploadTex2D(normalTex_, texW_, texH_, GL_RGBA16F, floats, &halfs, error))
        return false;
    if (!uploadTex2D(baseNormalTex_, texW_, texH_, GL_RGBA16F, floats, &halfs, error))
        return false;
    return true;
}

bool Burnable::runPoseKernel(GpuContext& gpu, BodyKernels& kernels, std::string* error)
{
    const BodyBlock params = packParams(0.0f, 0.0f, worldConstants().jetDir, 0.0f);
    Pass p(gpu, kernels.pose());
    p.label("body");
    p.params(params)
        .ssbo(1, restBuf_)
        .ssbo(2, staticBuf_)
        .threadgroup(64, 1, 1);
    std::string e;
    if (!p.dispatchForGrid((int)positions_.size(), 1, 1, &e)) {
        if (error) *error = "body_pose dispatch: " + e;
        return false;
    }
    return true;
}

bool Burnable::initGpu(GpuContext& gpu, BodyKernels& kernels, std::string* error)
{
    releaseGpu(gpu);
    if (positions_.empty() || !kernels.valid()) {
        if (error) *error = "burnable initGpu: geometry/kernels not ready";
        return false;
    }
    gpu_ = &gpu;
    const int n = (int)positions_.size();
    std::string e;
    const GLuint usage = GpuContext::kDefaultBufferUsage;

    // rest/static: xyz + part*2+jitter.
    std::vector<float> rest((size_t)n * 4u, 0.0f);
    for (int i = 0; i < n; ++i) {
        const size_t o = (size_t)i * 4u;
        rest[o + 0] = positions_[i].x;
        rest[o + 1] = positions_[i].y;
        rest[o + 2] = positions_[i].z;
        rest[o + 3] = (float)vertexPart_[i] * 2.0f + jitter_[i];
    }
    restBuf_ = gpu.createBuffer("body_rest", rest.size() * sizeof(float), usage, &e);
    if (!restBuf_.valid() ||
        !gpu.updateBuffer(restBuf_, rest.data(), rest.size() * sizeof(float), 0, &e)) {
        if (error) *error = "body rest buffer: " + e;
        releaseGpu(gpu);
        return false;
    }
    staticBuf_ = gpu.createBuffer("body_static", rest.size() * sizeof(float), usage, &e);
    if (!staticBuf_.valid()) {
        if (error) *error = "body static buffer: " + e;
        releaseGpu(gpu);
        return false;
    }
    adjacencyBuf_ = gpu.createBuffer("body_adjacency",
                                     adjacency_.size() * sizeof(int), usage, &e);
    if (!adjacencyBuf_.valid() ||
        !gpu.updateBuffer(adjacencyBuf_, adjacency_.data(),
                          adjacency_.size() * sizeof(int), 0, &e)) {
        if (error) *error = "body adjacency buffer: " + e;
        releaseGpu(gpu);
        return false;
    }
    const size_t seedCount = (size_t)kBodyVolumeRes * kBodyVolumeRes * kBodyVolumeRes;
    for (int i = 0; i < 2; ++i) {
        seedsBuf_[i] = gpu.createBuffer(i == 0 ? "body_seeds0" : "body_seeds1",
                                        seedCount * sizeof(int), usage, &e);
        if (!seedsBuf_[i].valid()) {
            if (error) *error = "body seeds buffer: " + e;
            releaseGpu(gpu);
            return false;
        }
    }
    curPosBuf_ = gpu.createBuffer("body_positions", (size_t)n * 4u * sizeof(float), usage, &e);
    if (!curPosBuf_.valid()) {
        if (error) *error = "body positions buffer: " + e;
        releaseGpu(gpu);
        return false;
    }
    if (!createTexture2D("body_state0", texW_, texH_, GL_RGBA32F, &stateTex_[0], &e) ||
        !createTexture2D("body_state1", texW_, texH_, GL_RGBA32F, &stateTex_[1], &e) ||
        !createTexture2D("body_normal", texW_, texH_, GL_RGBA16F, &normalTex_, &e) ||
        !createTexture2D("body_base_normal", texW_, texH_, GL_RGBA16F, &baseNormalTex_, &e) ||
        !createTexture2D("body_parts", kBodyMaxParts, 1, GL_RGBA32F, &partsTex_, &e)) {
        if (error) *error = e;
        releaseGpu(gpu);
        return false;
    }
    {
        std::vector<float> zeros((size_t)kBodyMaxParts * 4u, 0.0f);
        if (!uploadTex2D(partsTex_, kBodyMaxParts, 1, GL_RGBA32F, zeros, nullptr, &e)) {
            if (error) *error = e;
            releaseGpu(gpu);
            return false;
        }
    }
    if (!uploadStateTextures(&e)) {
        if (error) *error = e;
        releaseGpu(gpu);
        return false;
    }
    statsRing_ = gpu.createReadback("body_stats",
                                    (size_t)kBodyStatThreads * 12u * sizeof(float), 3, &e);
    if (!statsRing_.valid()) {
        if (error) *error = "body stats readback: " + e;
        releaseGpu(gpu);
        return false;
    }
    partsRing_ = gpu.createReadback("body_parts",
                                    (size_t)kBodyMaxParts * kBodyPartFloats * sizeof(float),
                                    3, &e);
    if (!partsRing_.valid()) {
        if (error) *error = "body parts readback: " + e;
        releaseGpu(gpu);
        return false;
    }
    if (yaw_ != 0.0 && rotatable_) updatePoseFromYaw();
    if (!runPoseKernel(gpu, kernels, &e) ||
        !runFinalizeBaseKernel(gpu, kernels, &e) ||
        !runFinalizeKernel(gpu, kernels, &e)) {
        if (error) *error = e;
        releaseGpu(gpu);
        return false;
    }
    // Reference _upload_shape start-heat bookkeeping.
    const BurnableMaterial& bm = bodyMaterial_ ? *bodyMaterial_ : defaultBurnableMaterial();
    melted_ = 0.0f;
    avgHeat_ = bm.startHeat;
    peakHeat_ = bm.startHeat;
    burning_ = (bm.ignitionPoint > 0.0f && bm.startHeat > bm.ignitionPoint) ? 1.0f : 0.0f;
    statsPending_ = false;
    partsPending_ = false;
    statsDiscard_ = false;
    partsDiscard_ = false;
    if (error) error->clear();
    return true;
}

void Burnable::releaseGpu(GpuContext& gpu)
{
    if (!gpu_) return;
    auto dropBuf = [&](Buffer& b) {
        if (b.valid()) gpu.destroyBuffer(b);
    };
    if (statsRing_.valid()) gpu.destroyReadback(statsRing_);
    if (partsRing_.valid()) gpu.destroyReadback(partsRing_);
    dropBuf(restBuf_);
    dropBuf(staticBuf_);
    dropBuf(adjacencyBuf_);
    dropBuf(seedsBuf_[0]);
    dropBuf(seedsBuf_[1]);
    dropBuf(curPosBuf_);
    releaseTextures();
    if (partsTex_) { glDeleteTextures(1, &partsTex_); partsTex_ = 0; }
    statsPending_ = false;
    partsPending_ = false;
    gpu_ = nullptr;
    (void)gpu;
}

bool Burnable::setYaw(double angleRad, GpuContext& gpu, BodyKernels& kernels,
                      std::string* error)
{
    if (!rotatable_) return true;
    if (std::fabs(angleRad - yaw_) < 1e-9) return true;
    yaw_ = angleRad;
    updatePoseFromYaw();
    computeBaseNormals();
    frontDirty_ = 0.2f;
    if (!gpu_) {
        if (error) error->clear();
        return true;
    }
    if (gpu_ != &gpu) {
        if (error) *error = "burnable setYaw: GPU context mismatch";
        return false;
    }
    std::string e;
    if (!runPoseKernel(gpu, kernels, &e) ||
        !runFinalizeBaseKernel(gpu, kernels, &e) ||
        !runFinalizeKernel(gpu, kernels, &e)) {
        if (error) *error = e;
        return false;
    }
    if (error) error->clear();
    return true;
}

bool Burnable::refreshVolume(GpuContext& gpu, BodyKernels& kernels, FireSim& sim,
                             std::string* error)
{
    if (!gpu_ || gpu_ != &gpu || !sim.ready()) {
        if (error) *error = "burnable refreshVolume: resources/sim not ready";
        return false;
    }
    const BodyBlock params = packParams(0.0f, 0.0f, worldConstants().jetDir, 0.0f);
    const int n = (int)positions_.size();
    std::string e;
    bool ok = true;

    // 1) seed clear (MODE 0), 4x4x4 threads over 64^3 voxels.
    if (ok) {
        Pass p(gpu, kernels.seed(0));
        p.label("body");
        p.params(params)
            .ssbo(1, staticBuf_)
            .samplerTexture(2, stateTex_[0], 2)
            .samplerTexture(3, baseNormalTex_, 3)
            .ssbo(4, seedsBuf_[0])
            .ssbo(5, curPosBuf_)
            .threadgroup(4, 4, 4);
        ok = p.dispatchForGrid(kBodyVolumeRes, kBodyVolumeRes, kBodyVolumeRes, &e);
        if (!ok && error) *error = "body_seed0 dispatch: " + e;
    }
    // 2) vertex positions + seed marks (MODE 1), 64x1x1 threads.
    if (ok) {
        Pass p(gpu, kernels.seed(1));
        p.label("body");
        p.params(params)
            .ssbo(1, staticBuf_)
            .samplerTexture(2, stateTex_[0], 2)
            .samplerTexture(3, baseNormalTex_, 3)
            .ssbo(4, seedsBuf_[0])
            .ssbo(5, curPosBuf_)
            .threadgroup(64, 1, 1);
        ok = p.dispatchForGrid(n, 1, 1, &e);
        if (!ok && error) *error = "body_seed1 dispatch: " + e;
    }
    // 3) seven jump-flooding passes: 32,16,8,4,2,1,1 -> ends seeds[1].
    for (int k = 0; ok && k < 7; ++k) {
        Pass p(gpu, kernels.jfa(k));
        p.label("body");
        p.params(params)
            .ssbo(1, curPosBuf_)
            .ssbo(2, seedsBuf_[k % 2])
            .ssbo(3, seedsBuf_[(k + 1) % 2])
            .threadgroup(4, 4, 4);
        ok = p.dispatchForGrid(kBodyVolumeRes, kBodyVolumeRes, kBodyVolumeRes, &e);
        if (!ok && error) *error = "body_jfa dispatch: " + e;
    }
    // 4) resolve -> sim.bodyTex().
    if (ok) {
        Pass p(gpu, kernels.resolve());
        p.label("body");
        p.params(params)
            .ssbo(1, curPosBuf_)
            .ssbo(2, seedsBuf_[7 % 2])
            .samplerTexture(3, stateTex_[0], 3)
            .samplerTexture(4, normalTex_, 4)
            .image(5, sim.bodyTex())
            .threadgroup(8, 8, 1);
        ok = p.dispatchForGrid(kBodyVolumeRes, kBodyVolumeRes, 1, &e);
        if (!ok && error) *error = "body_resolve dispatch: " + e;
    }
    if (ok) ++refreshCount_;
    if (error) {
        if (ok) error->clear();
    }
    return ok;
}

bool Burnable::advanceTickAndRefresh(GpuContext& gpu, BodyKernels& kernels, FireSim& sim,
                                     std::string* error)
{
    ++tick_;
    if ((tick_ % (uint32_t)kBodyVolumeRefreshEvery) != 0) return true;
    return refreshVolume(gpu, kernels, sim, error);
}

BodyBlock Burnable::packParams(float dt, float impact, const Vec3& jetDir, float time) const
{
    const BurnableMaterial& m = bodyMaterial_ ? *bodyMaterial_ : defaultBurnableMaterial();
    const WorldConstants& wc = worldConstants();
    const float wrapAmount = (0.2f + 0.55f * melted_) * m.wrapGain;
    BodyBlock b;
    b.clear();
    b.v[0] = Vec4{jetDir.x, jetDir.y, jetDir.z, impact};
    b.v[1] = Vec4{wc.mouthPos.x, wc.mouthPos.y, wc.mouthPos.z, dt};
    b.v[2] = Vec4{basePoint_.x, basePoint_.y, basePoint_.z, time};
    b.v[3] = Vec4{wrapAmount, finish_, (float)vertexCount(), (float)kBodyTexWidth};
    b.v[4] = Vec4{done_ ? 1.0f : 0.0f, (float)tick_, (float)parts_.size(), 0.0f};
    b.v[5] = Vec4{wc.boxMin.x, wc.boxMin.y, wc.boxMin.z, 0.0f};
    b.v[6] = Vec4{wc.boxSize.x, wc.boxSize.y, wc.boxSize.z, 0.0f};
    b.v[7] = Vec4{volumeMin_.x, volumeMin_.y, volumeMin_.z, 0.0f};
    b.v[8] = Vec4{volumeSize_.x, volumeSize_.y, volumeSize_.z, 0.0f};
    b.v[9] = Vec4{pose_[0][0], pose_[0][1], pose_[0][2], pose_[0][3]};
    b.v[10] = Vec4{pose_[1][0], pose_[1][1], pose_[1][2], pose_[1][3]};
    b.v[11] = Vec4{pose_[2][0], pose_[2][1], pose_[2][2], pose_[2][3]};
    for (int k = 0; k < kBodyMaxParts; ++k) {
        const BurnableMaterial* pm = (k < (int)parts_.size() && parts_[k].material)
            ? parts_[k].material : &m;
        const int o = 12 + k * 4;
        b.v[o + 0] = Vec4{pm->conductivity, pm->absorption, pm->cooling,
                          pm->radiativeCooling};
        b.v[o + 1] = Vec4{pm->maxHeat, pm->meltPoint, pm->meltRate,
                          (float)pm->deform};
        b.v[o + 2] = Vec4{pm->ignitionPoint, pm->burnHeat, pm->burnRate,
                          pm->erodeDepth};
        b.v[o + 3] = Vec4{pm->gasHeating, pm->jetGain, pm->jetReach,
                          pm->contactConductance};
    }
    return b;
}

void Burnable::applyToSim(FireSim& sim, bool enabled) const
{
    const BurnableMaterial& m = bodyMaterial_ ? *bodyMaterial_ : defaultBurnableMaterial();
    SimBodyState body;
    body.min = volumeMin_;
    body.size = volumeSize_;
    body.margin = m.solidMargin;
    body.bounce = m.flowBounce;
    body.fuel = m.releasedFuel;
    body.soot = m.releasedSoot;
    body.wrapGain = m.wrapGain;
    body.active = enabled && active_ && !done_;
    sim.setBodyState(body);
    sim.setBodyObstacle(obstacleCenter_, obstacleRadius_, smoke_);
}

// ---------------------------------------------------------------------------
// Physics / thermal update, readbacks, drips, pool, events, reset
// ---------------------------------------------------------------------------

float Burnable::nextRand()
{
    rngState_ += 0x6D2B79F5u;
    uint32_t t = rngState_;
    t = (t ^ (t >> 15)) * (t | 1u);
    t ^= t + ((t ^ (t >> 7)) * (t | 61u));
    return (float)((t ^ (t >> 14)) / 4294967296.0);
}

float Burnable::gasCelsius(float t)
{
    return t <= 1.0f ? 20.0f + t * kBodyGasCelsius
                     : 20.0f + kBodyGasCelsius + (t - 1.0f) * 1100.0f;
}

int Burnable::heatStateOf(float celsius, bool lit, int previous)
{
    if (lit) return 5;
    constexpr float kThreshold[5] = {-1.0e30f, 45.0f, 85.0f, 130.0f, 185.0f};
    int s = 0;
    for (int k = 4; k >= 1; --k) {
        if (celsius >= kThreshold[k]) {
            s = k;
            break;
        }
    }
    const int prev = std::min(previous, 4);
    if (s < prev && celsius >= kThreshold[prev] - 4.0f) s = prev;
    return s;
}

void Burnable::updatePartArraysSize()
{
    const size_t n = parts_.size();
    partHeat_.assign(n, 0.0f);
    partMax_.assign(n, 0.0f);
    partBurn_.assign(n, 0.0f);
    partPeak_.assign(n, 0.0f);
    partGas_.assign(n, 0.0f);
    partGasMax_.assign(n, 0.0f);
    partJet_.assign(n, 0.0f);
    partJetMax_.assign(n, 0.0f);
    partTouch_.assign(n, 0.0f);
    partCalm_.assign(n, 0.0f);
    partState_.assign(n, 0);
    partHit_.assign(n, 0);
    partLit_.assign(n, 0);
}

bool Burnable::partListed(int k) const
{
    return k >= 0 && k < (int)parts_.size() && parts_[k].listed;
}

float Burnable::maxPartHeatCap() const
{
    float cap = bodyMaterial_ ? bodyMaterial_->maxHeat : defaultBurnableMaterial().maxHeat;
    for (int k = 0; k < (int)parts_.size(); ++k) {
        if (!partListed(k) || !parts_[k].material) continue;
        cap = std::max(cap, parts_[k].material->maxHeat);
    }
    return cap;
}

float Burnable::peakCelsius() const
{
    const BurnableMaterial& m = bodyMaterial_ ? *bodyMaterial_ : defaultBurnableMaterial();
    return 20.0f + peakHeat_ * m.hudCelsius;
}

std::vector<BurnablePartReport> Burnable::partReport() const
{
    std::vector<BurnablePartReport> out;
    out.reserve(parts_.size());
    for (int k = 0; k < (int)parts_.size(); ++k) {
        if (!partListed(k)) continue;
        const BurnableMaterial* pm = parts_[k].material ? parts_[k].material
                                                        : &defaultBurnableMaterial();
        const float heat = k < (int)partHeat_.size() ? partHeat_[k] : 0.0f;
        const float maxH = k < (int)partMax_.size() ? partMax_[k] : 0.0f;
        const float burn = k < (int)partBurn_.size() ? partBurn_[k] : 0.0f;
        const float gas = k < (int)partGas_.size() ? partGas_[k] : 0.0f;
        const float gasMax = k < (int)partGasMax_.size() ? partGasMax_[k] : 0.0f;
        const float jet = k < (int)partJet_.size() ? partJet_[k] : 0.0f;
        const float jetMax = k < (int)partJetMax_.size() ? partJetMax_[k] : 0.0f;
        const float touch = k < (int)partTouch_.size() ? partTouch_[k] : 0.0f;
        const int state = k < (int)partState_.size() ? partState_[k] : 0;
        const bool hit = k < (int)partHit_.size() && partHit_[k] == 1;
        BurnablePartReport r;
        r.index = k;
        r.label = parts_[k].label;
        r.heat = heat;
        r.maxHeat = maxH;
        r.burning = burn;
        r.celsius = (int)std::lround(20.0f + heat * pm->hudCelsius);
        r.maxCelsius = (int)std::lround(20.0f + maxH * pm->hudCelsius);
        r.fireCelsius = (int)std::lround(gasCelsius(gas));
        r.fireMaxCelsius = (int)std::lround(gasCelsius(gasMax));
        r.jet = jet;
        r.jetMax = jetMax;
        r.touch = touch;
        r.state = std::clamp(state, 0, 5);
        r.stateName = kHeatStateNames[r.state];
        r.hit = hit;
        out.push_back(std::move(r));
    }
    return out;
}

std::vector<BurnablePartEvent> Burnable::takeEvents()
{
    std::vector<BurnablePartEvent> out = std::move(events_);
    events_.clear();
    return out;
}

void Burnable::logEvent(double time, const std::string& text)
{
    events_.push_back(BurnablePartEvent{time, text});
    ++eventCount_;
}

void Burnable::applyStatsBytes(const float* f)
{
    if (!f || positions_.empty()) return;
    float sumMelt = 0.0f;
    float sumHeat = 0.0f;
    float sumBurn = 0.0f;
    float peak = 0.0f;
    float best = 0.0f;
    bool finite = true;
    hotValid_ = false;
    for (int t = 0; t < kBodyStatThreads; ++t) {
        const int o = t * 12;
        for (int c = 0; c < 12; ++c)
            if (!std::isfinite(f[o + c])) finite = false;
        sumMelt += f[o + 0];
        sumHeat += f[o + 1];
        peak = std::max(peak, f[o + 2]);
        sumBurn += f[o + 11];
        if (f[o + 3] > best && f[o + 7] > 0.5f) {
            best = f[o + 3];
            hotValid_ = true;
            hotPoint_ = Vec3{f[o + 4], f[o + 5], f[o + 6]};
            hotNormal_ = Vec3{f[o + 8], f[o + 9], f[o + 10]};
        }
    }
    const float inv = 1.0f / (float)std::max(1, (int)positions_.size());
    melted_ = sumMelt * inv;
    avgHeat_ = sumHeat * inv;
    burning_ = sumBurn * inv;
    peakHeat_ = peak;
    finite_ = finite_ && finite;
}

void Burnable::applyPartsBytes(const float* f)
{
    if (!f) return;
    bool finite = true;
    for (int k = 0; k < (int)parts_.size(); ++k) {
        const int o = k * kBodyPartFloats;
        for (int c = 0; c < kBodyPartFloats; ++c)
            if (!std::isfinite(f[o + c])) finite = false;
        partHeat_[k] = f[o + 0];
        partMax_[k] = f[o + 1];
        partBurn_[k] = f[o + 2];
        partPeak_[k] = f[o + 4];
        partGas_[k] = f[o + 6];
        partGasMax_[k] = f[o + 7];
        partJet_[k] = f[o + 8];
        partJetMax_[k] = f[o + 9];
        partTouch_[k] = f[o + 10];
    }
    finite_ = finite_ && finite;
    ++partsSeq_;
}

void Burnable::emitPartEvents(double dt, double time)
{
    (void)dt;
    if (partsSeen_ == partsSeq_) return;
    partsSeen_ = partsSeq_;
    if (parts_.size() <= 0) return;
    const float udt = (float)dt;
    const double eventDt = lastPartEventTime_ >= 0.0
        ? std::max(0.0, time - lastPartEventTime_) : 0.0;
    lastPartEventTime_ = time;

    auto partInfo = [&](int k) {
        const BurnableMaterial* pm = parts_[k].material ? parts_[k].material
                                                        : &defaultBurnableMaterial();
        BurnablePartReport r;
        r.index = k;
        r.label = parts_[k].label;
        r.heat = k < (int)partHeat_.size() ? partHeat_[k] : 0.0f;
        r.maxHeat = k < (int)partMax_.size() ? partMax_[k] : 0.0f;
        r.burning = k < (int)partBurn_.size() ? partBurn_[k] : 0.0f;
        r.celsius = (int)std::lround(20.0f + r.heat * pm->hudCelsius);
        r.maxCelsius = (int)std::lround(20.0f + r.maxHeat * pm->hudCelsius);
        r.fireCelsius = (int)std::lround(
            gasCelsius(k < (int)partGas_.size() ? partGas_[k] : 0.0f));
        r.fireMaxCelsius = (int)std::lround(
            gasCelsius(k < (int)partGasMax_.size() ? partGasMax_[k] : 0.0f));
        r.jet = k < (int)partJet_.size() ? partJet_[k] : 0.0f;
        r.jetMax = k < (int)partJetMax_.size() ? partJetMax_[k] : 0.0f;
        r.touch = k < (int)partTouch_.size() ? partTouch_[k] : 0.0f;
        r.state = std::clamp(k < (int)partState_.size() ? partState_[k] : 0, 0, 5);
        r.stateName = kHeatStateNames[r.state];
        r.hit = k < (int)partHit_.size() && partHit_[k] == 1;
        return r;
    };

    for (int k = 0; k < (int)parts_.size(); ++k) {
        if (!partListed(k)) continue;
        const BurnableMaterial* pm = parts_[k].material ? parts_[k].material
                                                        : &defaultBurnableMaterial();
        const int oldState = partState_[k];
        const bool lit = partBurn_[k] > 0.05f;
        const float celsius = 20.0f + partHeat_[k] * pm->hudCelsius;
        const int newState = heatStateOf(celsius, lit, oldState);
        const bool wasHit = partHit_[k] == 1;
        bool hit = partGasMax_[k] > kBodyHitGas &&
            (partJet_[k] > kBodyHitJet || partTouch_[k] > kBodyHitTouch);
        if (wasHit && !hit) {
            const bool held = partGasMax_[k] > kBodyHitGas * 0.5f &&
                (partJet_[k] > kBodyHitJet * 0.5f ||
                 partTouch_[k] > kBodyHitTouch * 0.5f);
            partCalm_[k] = held ? 0.0f : partCalm_[k] + udt;
            hit = partCalm_[k] < kBodyHitRelease;
        } else {
            partCalm_[k] = 0.0f;
        }
        const bool wasLit = partLit_[k] == 1;
        partState_[k] = newState;
        partHit_[k] = hit ? 1 : 0;
        partLit_[k] = lit ? 1 : 0;

        const std::string& label = parts_[k].label;
        const int castC = (int)std::lround(celsius);
        const BurnablePartReport info = partInfo(k);
        char buf[512];
        if (hit && !wasHit) {
            const int gasMaxC = info.fireMaxCelsius;
            std::snprintf(buf, sizeof buf,
                          "fogo atingiu %s: gás %d °C, jato %.2f, pele no fogo %d%%, parte a %d °C",
                          label.c_str(), gasMaxC, (double)partJet_[k],
                          (int)std::lround(partTouch_[k] * 100.0f), castC);
            logEvent(time, buf);
            if (receiver_) receiver_->onFireHit(time, *this, k, info);
        } else if (wasHit && !hit) {
            std::snprintf(buf, sizeof buf, "fogo saiu de %s (parte a %d °C)",
                          label.c_str(), castC);
            logEvent(time, buf);
            if (receiver_) receiver_->onFireHitEnded(time, *this, k, info);
        }
        if (newState != oldState) {
            std::snprintf(buf, sizeof buf, "%s: %s → %s (%d °C)",
                          label.c_str(), kHeatStateNames[std::clamp(oldState, 0, 5)],
                          kHeatStateNames[std::clamp(newState, 0, 5)], castC);
            logEvent(time, buf);
            if (receiver_) {
                receiver_->onPartStateChanged(time, *this, k, oldState, newState, info);
            }
        }
        if (lit && !wasLit) {
            std::snprintf(buf, sizeof buf, "%s pegou fogo (%d °C)",
                          label.c_str(), castC);
            logEvent(time, buf);
            if (receiver_) receiver_->onPartIgnited(time, *this, k, info);
        } else if (wasLit && !lit) {
            std::snprintf(buf, sizeof buf, "%s apagou (%d °C)",
                          label.c_str(), castC);
            logEvent(time, buf);
            if (receiver_) receiver_->onPartExtinguished(time, *this, k, info);
        }
    }
    if (receiver_) {
        receiver_->onPartsHeated(time, eventDt, *this, partReport());
    }
}

void Burnable::pollReadbacks(GpuContext& gpu)
{
    if (statsPending_) {
        std::vector<float> sf((size_t)kBodyStatThreads * 12u, 0.0f);
        if (gpu.pollReadback(statsRing_, sf.data(), sf.size() * sizeof(float))) {
            if (!statsDiscard_) applyStatsBytes(sf.data());
            statsDiscard_ = false;
            statsPending_ = false;
        }
    }
    if (partsPending_) {
        std::vector<float> pf((size_t)kBodyMaxParts * kBodyPartFloats, 0.0f);
        if (gpu.pollReadback(partsRing_, pf.data(), pf.size() * sizeof(float))) {
            if (!partsDiscard_) applyPartsBytes(pf.data());
            partsDiscard_ = false;
            partsPending_ = false;
        }
    }
}

bool Burnable::drainReadbacks(GpuContext& gpu, std::string* error)
{
    std::string e;
    if (statsPending_) {
        std::vector<float> sf((size_t)kBodyStatThreads * 12u, 0.0f);
        if (!gpu.syncReadback(statsRing_, sf.data(), sf.size() * sizeof(float), &e)) {
            if (error) *error = "body stats readback: " + e;
            return false;
        }
        if (!statsDiscard_) applyStatsBytes(sf.data());
        statsDiscard_ = false;
        statsPending_ = false;
    }
    if (partsPending_) {
        std::vector<float> pf((size_t)kBodyMaxParts * kBodyPartFloats, 0.0f);
        if (!gpu.syncReadback(partsRing_, pf.data(), pf.size() * sizeof(float), &e)) {
            if (error) *error = "body parts readback: " + e;
            return false;
        }
        if (!partsDiscard_) applyPartsBytes(pf.data());
        partsDiscard_ = false;
        partsPending_ = false;
    }
    if (error) error->clear();
    return true;
}

bool Burnable::gpuUpdate(GpuContext& gpu, BodyKernels& kernels, FireSim& sim,
                         const BodyBlock& params, bool writeVolume, int substeps,
                         bool syncReadbacks, std::string* error)
{
    std::string e;
    auto dispatchStep = [&](Kernel& k, int src, int dst) -> bool {
        Pass p(gpu, k);
        p.label("body");
        p.params(params)
            .ssbo(1, staticBuf_)
            .ssbo(2, adjacencyBuf_)
            .samplerTexture(3, baseNormalTex_, 3)
            .samplerTexture(4, stateTex_[src & 1], 4)
            .sampler(5, sim.gas(0), 5)
            .imageTexture(6, stateTex_[dst & 1], GL_RGBA32F)
            .sampler(7, sim.bodyTex(), 7)
            .threadgroup(8, 8, 1);
        return p.dispatchForGrid(texW_, texH_, 1, &e);
    };

    for (int s = 0; s < substeps - 1; ++s) {
        if (!dispatchStep(kernels.stepA(), 0, 1)) {
            if (error) *error = "body_step A dispatch: " + e;
            return false;
        }
        if (!dispatchStep(kernels.stepB(), 1, 0)) {
            if (error) *error = "body_step B dispatch: " + e;
            return false;
        }
    }
    if (!dispatchStep(kernels.stepA(), 0, 1)) {
        if (error) *error = "body_step A dispatch: " + e;
        return false;
    }
    // finalize: state[1] -> state[0] + normal_tex
    {
        Pass p(gpu, kernels.finalize());
        p.label("body");
        p.params(params)
            .ssbo(1, staticBuf_)
            .ssbo(2, adjacencyBuf_)
            .samplerTexture(3, stateTex_[1], 3)
            .samplerTexture(4, baseNormalTex_, 4)
            .imageTexture(5, stateTex_[0], GL_RGBA32F)
            .imageTexture(6, normalTex_, GL_RGBA16F)
            .threadgroup(8, 8, 1);
        if (!p.dispatchForGrid(texW_, texH_, 1, &e)) {
            if (error) *error = "body_finalize dispatch: " + e;
            return false;
        }
    }
    // per-part statistics (also fills parts_tex for look materials)
    if (!partsPending_) {
        Pass p(gpu, kernels.parts());
        p.label("body");
        p.params(params)
            .ssbo(1, staticBuf_)
            .samplerTexture(2, stateTex_[0], 2)
            .imageTexture(3, partsTex_, GL_RGBA32F)
            .readback(4, partsRing_)
            .samplerTexture(5, baseNormalTex_, 5)
            .sampler(6, sim.gas(0), 6)
            .sampler(7, sim.bodyTex(), 7)
            .threadgroup(64, 1, 1);
        if (!p.dispatch((unsigned)kBodyMaxParts, 1, 1, &e)) {
            if (error) *error = "body_parts dispatch: " + e;
            return false;
        }
        if (syncReadbacks) {
            std::vector<float> pf((size_t)kBodyMaxParts * kBodyPartFloats, 0.0f);
            if (!gpu.syncReadback(partsRing_, pf.data(), pf.size() * sizeof(float), &e)) {
                if (error) *error = "body parts readback: " + e;
                return false;
            }
            applyPartsBytes(pf.data());
            partsPending_ = false;
        } else {
            partsPending_ = true;
        }
    }
    // body volume JFA every third body tick (reference cadence)
    if (writeVolume) {
        if (!refreshVolume(gpu, kernels, sim, error)) return false;
    }
    // stats partials
    if (!statsPending_) {
        Pass p(gpu, kernels.stats());
        p.label("body");
        p.params(params)
            .ssbo(1, staticBuf_)
            .samplerTexture(2, baseNormalTex_, 2)
            .samplerTexture(3, stateTex_[0], 3)
            .readback(4, statsRing_)
            .threadgroup(64, 1, 1);
        if (!p.dispatch(1, 1, 1, &e)) {
            if (error) *error = "body_stats dispatch: " + e;
            return false;
        }
        if (syncReadbacks) {
            std::vector<float> sf((size_t)kBodyStatThreads * 12u, 0.0f);
            if (!gpu.syncReadback(statsRing_, sf.data(), sf.size() * sizeof(float), &e)) {
                if (error) *error = "body stats readback: " + e;
                return false;
            }
            applyStatsBytes(sf.data());
            statsPending_ = false;
        } else {
            statsPending_ = true;
        }
    }
    return true;
}

bool Burnable::updateDoneState(GpuContext& gpu, BodyKernels& kernels, FireSim& sim,
                               std::string* error)
{
    if (done_) return true;
    if (melted_ > 0.9f && finish_ <= 0.0f) finish_ = 0.6f;
    if (melted_ >= 0.995f) {
        done_ = true;
        melted_ = 1.0f;
        finish_ = 0.0f;
        hotValid_ = false;
        if (!refreshVolume(gpu, kernels, sim, error)) return false;
    }
    return true;
}

void Burnable::updateDrips(double dt)
{
    const BurnableMaterial& m = bodyMaterial_ ? *bodyMaterial_ : defaultBurnableMaterial();
    if (drips_.size() != (size_t)kBodyDrips) drips_.assign(kBodyDrips, BurnableDrip{});
    if (hotValid_ && nextRand() < (float)dt * m.dripRate) {
        dripCursor_ = (dripCursor_ + 1) % kBodyDrips;
        BurnableDrip& d = drips_[dripCursor_];
        d.pos = hotPoint_;
        d.vel = Vec3{
            hotNormal_.x * 0.8f + (nextRand() - 0.5f) * 0.6f,
            nextRand() * 0.6f,
            hotNormal_.z * 0.8f + (nextRand() - 0.5f) * 0.6f};
        d.life = 1.0f;
        d.size = 0.018f + nextRand() * 0.03f;
    }
    for (BurnableDrip& d : drips_) {
        if (d.life <= 0.0f) continue;
        d.vel.y -= kBodyDripGravity * (float)dt;
        d.pos.x += d.vel.x * (float)dt;
        d.pos.y += d.vel.y * (float)dt;
        d.pos.z += d.vel.z * (float)dt;
        if (d.pos.y < 0.03f) d.life = 0.0f;
    }
}

void Burnable::computePool(double dt, float impact)
{
    const BurnableMaterial& m = bodyMaterial_ ? *bodyMaterial_ : defaultBurnableMaterial();
    float target = std::min(m.poolHeat, melted_ * 3.0f) * (0.55f + 0.6f * impact);
    if (m.ignitionPoint > 0.0f) {
        target = std::min(m.poolHeat, melted_ * 2.0f) *
                 (0.45f + 0.4f * std::min(1.0f, burning_ * 3.0f) + 0.3f * impact);
    }
    const float rate = std::min(1.0f, (float)dt * (target > poolTemp_ ? 1.2f : 0.07f));
    poolTemp_ += (target - poolTemp_) * rate;
    poolRadius_ = 0.35f + 2.2f * std::sqrt(std::max(0.0f, melted_)) *
        clampf(std::max(extent_.x, extent_.z) / kRockRadius, 0.4f, 1.2f);
    poolVisible_ = melted_ > 0.004f && m.poolHeat > 0.0f;
}

void Burnable::updateObstacle()
{
    const BurnableMaterial& m = bodyMaterial_ ? *bodyMaterial_ : defaultBurnableMaterial();
    if (m.deform == 1) {
        const float e = m.erodeDepth * melted_;
        obstacleRadius_ = done_ ? 0.001f : std::max(0.02f, front0_ - e);
        obstacleCenter_ = center0_;
        return;
    }
    const float k = std::pow(std::max(0.0f, 1.0f - melted_), 0.55f);
    obstacleRadius_ = front0_ * (done_ ? 0.001f : std::max(0.02f, k));
    obstacleCenter_ = Vec3{center0_.x, center0_.y * std::max(0.05f, k), center0_.z};
}

bool Burnable::update(GpuContext& gpu, BodyKernels& kernels, FireSim& sim,
                      double dt, double time, float impact, const Vec3& jetDir,
                      bool syncReadbacks, std::string* error)
{
    if (!active_) return true;
    if (!gpu_ || gpu_ != &gpu) {
        if (error) *error = "burnable update: GPU resources not ready";
        return false;
    }
    const BurnableMaterial& m = bodyMaterial_ ? *bodyMaterial_ : defaultBurnableMaterial();
    if (impact > 0.05f) exposure_ += (float)dt * impact;
    if (!syncReadbacks) pollReadbacks(gpu);

    bool ok = true;
    std::string e;
    if (!done_ && melted_ > 0.9f && finish_ <= 0.0f) finish_ = 0.6f;
    const bool stillHot = avgHeat_ > 0.004f || burning_ > 0.001f;
    if ((impact > 0.01f || stillHot || finish_ > 0.0f) && !done_) {
        ++tick_;
        const int substeps = std::max(1, m.substeps);
        const BodyBlock params = packParams((float)(dt / (double)substeps),
                                            impact, jetDir, (float)time);
        const bool writeVolume = (tick_ % (uint32_t)kBodyVolumeRefreshEvery) == 0;
        if (!gpuUpdate(gpu, kernels, sim, params, writeVolume, substeps,
                       syncReadbacks, &e)) {
            if (error) *error = "body update: " + e;
            return false;
        }
    }
    if (!updateDoneState(gpu, kernels, sim, &e)) {
        if (error) *error = e;
        return false;
    }

    updateDrips(dt);
    emitPartEvents(dt, time);

    if (frontDirty_ > 0.0f) {
        frontDirty_ -= (float)dt;
        if (frontDirty_ <= 0.0f) {
            measureFront();
            frontDirty_ = 0.0f;
        }
    }

    computePool(dt, impact);
    updateObstacle();
    const float shell = std::min(1.6f, avgHeat_ * 2.6f) * (1.0f - melted_ * 0.5f);
    smoke_ = (done_ ? poolTemp_ * 0.6f : shell) * m.shellSmoke;
    glow_ = avgHeat_ * avgHeat_ * (1.0f - melted_) +
            poolTemp_ * poolTemp_ * std::min(1.0f, melted_ * 2.0f) * 0.6f +
            burning_ * 0.9f;
    if (error) {
        if (ok) error->clear();
    }
    return ok;
}

bool Burnable::resetAll(GpuContext& gpu, BodyKernels& kernels, Assets& assets,
                        FireSim& sim, std::string* error, bool syncReadbacks)
{
    if (!gpu_ || gpu_ != &gpu) {
        if (error) *error = "burnable reset: GPU resources not ready";
        return false;
    }
    std::string e;
    if (syncReadbacks) {
        if ((statsPending_ || partsPending_) && !drainReadbacks(gpu, &e)) {
            if (error) *error = e;
            return false;
        }
    } else if (statsPending_ || partsPending_) {
        // Interactive reset: keep the pending flags and mark the next
        // completions for discard so pollReadbacks never applies stale
        // pre-reset stats/parts and no synchronous wait happens in-frame.
        statsDiscard_ = statsPending_;
        partsDiscard_ = partsPending_;
    }
    if (kind_ == BurnableKind::Rock) {
        BurnableBuildOptions o = buildOptions_;
        o.basePoint = basePoint_;
        o.volPad = volPad_;
        o.rotatable = rotatable_;
        o.rockSeed = rockSeed_ + 11.31;
        releaseGpu(gpu);
        if (!buildGeometry(BurnableKind::Rock, o, assets, &e)) {
            if (error) *error = e;
            return false;
        }
        rockSeed_ = o.rockSeed;
        buildOptions_ = o;
        if (!initGpu(gpu, kernels, &e) ||
            !refreshVolume(gpu, kernels, sim, &e)) {
            if (error) *error = e;
            return false;
        }
        updateObstacle();
        if (error) error->clear();
        return true;
    }
    const BurnableMaterial& m = bodyMaterial_ ? *bodyMaterial_ : defaultBurnableMaterial();
    melted_ = 0.0f;
    finish_ = 0.0f;
    exposure_ = 0.0f;
    smoke_ = 0.0f;
    glow_ = 0.0f;
    poolTemp_ = 0.0f;
    poolRadius_ = 0.0f;
    poolVisible_ = false;
    hotValid_ = false;
    hotNormal_ = Vec3{0.0f, 1.0f, 0.0f};
    done_ = false;
    finite_ = true;
    avgHeat_ = m.startHeat;
    peakHeat_ = m.startHeat;
    burning_ = (m.ignitionPoint > 0.0f && m.startHeat > m.ignitionPoint) ? 1.0f : 0.0f;
    tick_ = 0;
    rngState_ = 1337u;
    dripCursor_ = 0;
    drips_.assign(kBodyDrips, BurnableDrip{});
    events_.clear();
    eventCount_ = 0;
    lastPartEventTime_ = -1.0;
    partsSeq_ = 0;
    partsSeen_ = 0;
    updatePartArraysSize();
    if (syncReadbacks) {
        statsPending_ = false;
        partsPending_ = false;
    }
    if (!uploadStateTextures(&e)) {
        if (error) *error = e;
        return false;
    }
    {
        std::vector<float> zeros((size_t)kBodyMaxParts * 4u, 0.0f);
        if (!uploadTex2D(partsTex_, kBodyMaxParts, 1, GL_RGBA32F, zeros, nullptr, &e)) {
            if (error) *error = e;
            return false;
        }
    }
    if (!runPoseKernel(gpu, kernels, &e) ||
        !runFinalizeBaseKernel(gpu, kernels, &e) ||
        !runFinalizeKernel(gpu, kernels, &e)) {
        if (error) *error = e;
        return false;
    }
    measureFront();
    frontDirty_ = 0.0f;
    updateObstacle();
    if (!refreshVolume(gpu, kernels, sim, &e)) {
        if (error) *error = e;
        return false;
    }
    if (error) error->clear();
    return true;
}

bool Burnable::measureField(GpuContext& gpu, FireSim& sim, BodyFieldProbe* out,
                            std::string* error) const
{
    if (!out) return false;
    *out = BodyFieldProbe{};
    if (!sim.ready() || !sim.bodyTex().valid()) {
        if (error) *error = "body field probe: body texture not ready";
        return false;
    }
    Field3D& field = sim.bodyTex();
    const size_t count = (size_t)field.width * (size_t)field.height *
                         (size_t)field.depth * 4u;
    std::vector<float> v(count, 0.0f);
    std::string e;
    if (!gpu.readFieldSync(field, v.data(), v.size() * sizeof(float),
                           GL_RGBA, GL_FLOAT, &e)) {
        if (error) *error = "body field probe: " + e;
        return false;
    }
    BodyFieldProbe d;
    d.dim = field.width;
    d.minSd = 1.0e30f;
    d.maxSd = -1.0e30f;
    bool finite = true;
    for (size_t i = 0; i + 3 < v.size(); i += 4) {
        const float sd = v[i];
        const float heat = v[i + 1];
        const float burn = v[i + 2];
        if (!std::isfinite(sd) || !std::isfinite(heat) || !std::isfinite(burn))
            finite = false;
        d.minSd = std::min(d.minSd, sd);
        d.maxSd = std::max(d.maxSd, sd);
        d.maxHeat = std::max(d.maxHeat, heat);
        d.maxBurn = std::max(d.maxBurn, burn);
        if (sd < 0.0f) d.inside++;
        else if (sd < 0.1f) d.nearSurface++;
        if (sd >= 8.9f) d.empty++;
        if (burn > 0.05f) d.burning++;
    }
    d.finite = finite;
    d.hash = fnv1a64(v.data(), v.size() * sizeof(float));
    *out = d;
    if (error) error->clear();
    return true;
}

bool Burnable::verifyPoseBuffer(GpuContext& gpu, float* maxError,
                                std::string* error)
{
    if (maxError) *maxError = 0.0f;
    if (!gpu_ || !staticBuf_.valid() || positions_.empty()) {
        if (error) *error = "body pose probe: static buffer not ready";
        return false;
    }
    const int n = (int)positions_.size();
    std::vector<float> back((size_t)n * 4u, 0.0f);
    std::string e;
    GpuContext::SyncScope allowSync(gpu);
    if (!gpu.readBufferSync(staticBuf_, back.data(), back.size() * sizeof(float), 0, &e)) {
        if (error) *error = "body pose probe: " + e;
        return false;
    }
    float maxErr = 0.0f;
    for (int i = 0; i < n; ++i) {
        const V3 p = fromVec3(positions_[i]);
        const V3 expected{
            pose_[0][0] * p.x + pose_[0][1] * p.y + pose_[0][2] * p.z + pose_[0][3],
            pose_[1][0] * p.x + pose_[1][1] * p.y + pose_[1][2] * p.z + pose_[1][3],
            pose_[2][0] * p.x + pose_[2][1] * p.y + pose_[2][2] * p.z + pose_[2][3]};
        const float err = std::max({std::fabs(back[(size_t)i * 4u] - expected.x),
                                    std::fabs(back[(size_t)i * 4u + 1] - expected.y),
                                    std::fabs(back[(size_t)i * 4u + 2] - expected.z)});
        maxErr = std::max(maxErr, err);
    }
    if (maxError) *maxError = maxErr;
    if (error) error->clear();
    return true;
}

std::string Burnable::resourceSummary() const
{
    char buf[480];
    std::snprintf(buf, sizeof buf,
                  "static_buf=%d rest_buf=%d adjacency_buf=%d seeds=2x%d cur_pos=%d "
                  "state=RGBA32F %dx%d x2 normal=RGBA16F %dx%d parts_tex=RGBA32F %dx1 "
                  "stats_ring=%d parts_ring=%d",
                  staticBuf_.valid() ? 1 : 0, restBuf_.valid() ? 1 : 0,
                  adjacencyBuf_.valid() ? 1 : 0,
                  kBodyVolumeRes * kBodyVolumeRes * kBodyVolumeRes,
                  (int)(positions_.size() * 4u), texW_, texH_, texW_, texH_,
                  kBodyMaxParts, statsRing_.valid() ? 1 : 0,
                  partsRing_.valid() ? 1 : 0);
    return buf;
}

int Burnable::listedPartCount() const
{
    int n = 0;
    for (const auto& p : parts_) if (p.listed) n++;
    return n;
}

// This second definition is intentionally replaced below by the Assets-aware
// implementation used by Burnable::buildGeometry.

// ---------------------------------------------------------------------------
// CPU geometry self-tests
// ---------------------------------------------------------------------------

BodySelfTestReport runBurnableGeometrySelfTests(Assets& assets)
{
    BodySelfTestReport rep;
    rep.ran = true;
    auto add = [&](const char* id, bool pass, std::string detail) {
        rep.cases.push_back(BodySelfTestCase{id, pass, std::move(detail)});
    };

    struct TargetDef {
        const char* id;
        BurnableKind kind;
        const char* key;
        int expectParts;       // array size incl root part 0
        int expectListed;
        int expectRawVerts;    // <= 0: unknown/procedural
        int expectRawTris;     // <= 0: unknown/procedural
        int expectContacts;    // 0 none; 1 require >0
        bool expectRotatable;
        float expectPad;
    };
    const TargetDef defs[] = {
        {"body.mesh.rock", BurnableKind::Rock, "rocha", 1, 1, 20252, 40500, 0, false, 0.5f},
        {"body.mesh.tora", BurnableKind::Tora, "tora", 1, 1, 12000, 22432, 0, false, 0.5f},
        {"body.mesh.escudo", BurnableKind::Escudo, "escudo", 1, 1, 20673, 36340, 0, false, 0.5f},
        {"body.mesh.boneco", BurnableKind::Boneco, "boneco", 15, 14, 0, 0, 1, true, 0.3f},
        {"body.mesh.tocha", BurnableKind::TochaPonta, "tocha_ponta", 1, 1, 4867, 8636, 0, false, 0.1f},
    };
    for (const TargetDef& d : defs) {
        Burnable b;
        std::string e;
        BurnableBuildOptions o = defaultBurnableBuildOptions(d.kind);
        const bool built = b.buildGeometry(d.kind, o, assets, &e);
        bool ok = built;
        if (built) {
            ok = ok && b.partCount() == d.expectParts &&
                 b.listedPartCount() == d.expectListed &&
                 b.closedSurface() && b.vertexCount() > 0 &&
                 b.renderVertexCount() > 0 && b.simTriangleCount() > 0 &&
                 b.geometryHash() != 0 &&
                 b.rotatable() == d.expectRotatable &&
                 std::fabs(b.volPad() - d.expectPad) < 1e-6f;
            if (d.expectRawVerts > 0)
                ok = ok && b.renderVertexCount() == d.expectRawVerts;
            if (d.expectRawTris > 0)
                ok = ok && b.renderTriangleCount() == d.expectRawTris;
            if (d.expectContacts > 0)
                ok = ok && b.contactVertices() > 0 && b.pairedContacts() > 0;
            else
                ok = ok && b.contactVertices() == 0;
            // Independent cross-check of adjacency ring count for closed mesh.
            const auto& adj = b.adjacency();
            int badCount = 0;
            for (int v = 0; v < b.vertexCount(); ++v) {
                const int c = adj[(size_t)v * kBodyAdjStride + kBodyAdjMax];
                if (c < 3 || c > kBodyAdjMax) badCount++;
            }
            ok = ok && badCount == 0;
            // Outward normal sanity: computed base normals from the adjacency
            // ring must align with source normals (GLB/procedural) or with the
            // radial direction for the rock (whose source normals are UP).
            double alignSum = 0.0;
            int alignN = 0;
            const auto& rp = b.renderPositions();
            const auto& rn = b.renderNormals();
            const auto& rsi = b.renderSimIndex();
            const auto& bn = b.baseNormals();
            for (size_t i = 0; i < rp.size(); ++i) {
                const int s = rsi[i];
                if (s < 0 || s >= (int)bn.size()) continue;
                V3 ref = fromVec3(rn[i]);
                if (d.kind == BurnableKind::Rock) {
                    ref = normalize(V3{rp[i].x - b.obstacleCenter().x,
                                       rp[i].y - b.obstacleCenter().y,
                                       rp[i].z - b.obstacleCenter().z});
                }
                const V3 nrm = fromVec3(bn[s]);
                alignSum += (double)dot(nrm, ref);
                alignN++;
            }
            const double normalAlign = alignN > 0 ? alignSum / (double)alignN : 0.0;
            ok = ok && alignN > 0 && normalAlign > 0.5;
            // Deterministic repeat: building the same target again yields the
            // same checksum (rock also checks its next-seed shape differs).
            Burnable b2;
            std::string e2;
            const bool built2 = b2.buildGeometry(d.kind, o, assets, &e2);
            ok = ok && built2 && b2.geometryHash() == b.geometryHash() &&
                 b2.vertexCount() == b.vertexCount();
            if (d.kind == BurnableKind::Rock) {
                BurnableBuildOptions o2 = o;
                o2.rockSeed += 11.31;
                Burnable b3;
                const bool built3 = b3.buildGeometry(d.kind, o2, assets, &e2);
                ok = ok && built3 && b3.vertexCount() == b.vertexCount() &&
                     b3.geometryHash() != b.geometryHash();
            }
        }
        char buf[640];
        if (built) {
            // Recompute alignment for the detail line (same formula as above).
            double alignSum = 0.0;
            int alignN = 0;
            const auto& rp = b.renderPositions();
            const auto& rn = b.renderNormals();
            const auto& rsi = b.renderSimIndex();
            const auto& bn = b.baseNormals();
            for (size_t i = 0; i < rp.size(); ++i) {
                const int s = rsi[i];
                if (s < 0 || s >= (int)bn.size()) continue;
                V3 ref = fromVec3(rn[i]);
                if (d.kind == BurnableKind::Rock) {
                    ref = normalize(V3{rp[i].x - b.obstacleCenter().x,
                                       rp[i].y - b.obstacleCenter().y,
                                       rp[i].z - b.obstacleCenter().z});
                }
                alignSum += (double)dot(fromVec3(bn[s]), ref);
                alignN++;
            }
            const double normalAlign = alignN > 0 ? alignSum / (double)alignN : 0.0;
            std::snprintf(buf, sizeof buf,
                          "target=%s verts=%d raw_verts=%d sim_tris=%d raw_tris=%d "
                          "parts=%d listed=%d closed=%d contacts=%d pairs=%d "
                          "rotatable=%d pad=%.2f vol=%.2fx%.2fx%.2f "
                          "obstacle=(%.2f,%.2f,%.2f) r=%.3f normal_align=%.3f "
                          "hash=%016llx",
                          d.key, b.vertexCount(), b.renderVertexCount(),
                          b.simTriangleCount(), b.renderTriangleCount(),
                          b.partCount(), b.listedPartCount(),
                          b.closedSurface() ? 1 : 0, b.contactVertices(),
                          b.pairedContacts(), b.rotatable() ? 1 : 0, b.volPad(),
                          b.volumeSize().x, b.volumeSize().y, b.volumeSize().z,
                          b.obstacleCenter().x, b.obstacleCenter().y,
                          b.obstacleCenter().z, b.obstacleRadius(), normalAlign,
                          (unsigned long long)b.geometryHash());
        } else {
            std::snprintf(buf, sizeof buf, "target=%s error=%s", d.key,
                          e.empty() ? "build failed" : e.c_str());
        }
        add(d.id, ok, buf);
    }

    // Contract constants/cadence checks (no GPU).
    {
        bool ok = sizeof(BodyBlock) == 1728 && kBodyTexWidth == 256 &&
                  kBodyMaxParts == 24 && kBodyAdjStride == 12 &&
                  kBodyAdjMax == 10 &&
                  std::fabs(kBodyContactDist - 0.035f) < 1e-7f &&
                  kBodyVolumeRes == 64 && kBodyVolumeRefreshEvery == 3 &&
                  kJfaSteps[0] == 32 && kJfaSteps[1] == 16 &&
                  kJfaSteps[2] == 8 && kJfaSteps[3] == 4 &&
                  kJfaSteps[4] == 2 && kJfaSteps[5] == 1 && kJfaSteps[6] == 1;
        // Cadence reference: volume refresh when tick % 3 == 0 (ticks 3,6,9).
        int dueCount = 0;
        for (uint32_t t = 1; t <= 9; ++t)
            if ((t % (uint32_t)kBodyVolumeRefreshEvery) == 0) dueCount++;
        ok = ok && dueCount == 3 && BodyKernels::rtFallback();
        char buf[320];
        std::snprintf(buf, sizeof buf,
                      "body_block=1728 tex_w=%d max_parts=%d nb_stride=%d nb_max=%d "
                      "contact_dist=%.3f vol_res=%d refresh_every=%d jfa=32,16,8,4,2,1,1 "
                      "cadence_hits=%d rt=fallback_no_ray_path",
                      kBodyTexWidth, kBodyMaxParts, kBodyAdjStride, kBodyAdjMax,
                      (double)kBodyContactDist, kBodyVolumeRes,
                      kBodyVolumeRefreshEvery, dueCount);
        add("body.contract", ok, buf);
    }
    return rep;
}

} // namespace labfire

#include "scenes/dragon.h"

#include "assets.h"
#include "labfire_sim_msl_embedded.h"
#include "noise_lut.h"
#include "sim.h"
#include "scenes/world.h"

#include <labgl/labgl_buffer.h>
#include <labgl/labgl_dispatch.h>
#include <labgl/labgl_mesh.h>
#include <labgl/labgl_pipeline.h>
#include <labgl/labgl_redefine.h>
#include <labgl/gl.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <functional>
#include <vector>

namespace labfire {

namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kTau = 6.28318530717958647692f;

constexpr int kRings = 150;
constexpr int kSegs = 28;
constexpr int kSpineN = 200;
constexpr int kSpikes = 58;
constexpr int kRtBodyRings = 56;
constexpr int kRtBodySegs = 12;

// ---------------------------------------------------------------------------
// Small vector / matrix math (column-major 4x4, matching lglShaderUniform)
// ---------------------------------------------------------------------------

struct V2 {
    float x = 0.0f;
    float y = 0.0f;
};

V2 v2(float x, float y) { return V2{x, y}; }

Vec3 v3(float x, float y, float z) { return Vec3{x, y, z}; }
Vec3 vadd(const Vec3& a, const Vec3& b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec3 vsub(const Vec3& a, const Vec3& b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec3 vmul(const Vec3& a, float s) { return {a.x * s, a.y * s, a.z * s}; }
Vec3 vlerp(const Vec3& a, const Vec3& b, float t)
{
    return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t};
}
float vdot(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec3 vcross(const Vec3& a, const Vec3& b)
{
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
float vlen2(const Vec3& a) { return vdot(a, a); }
float vlen(const Vec3& a) { return std::sqrt(vlen2(a)); }
Vec3 vnorm(const Vec3& a)
{
    const float l = vlen(a);
    if (l < 1.0e-8f) return {0.0f, 1.0f, 0.0f};
    return {a.x / l, a.y / l, a.z / l};
}
Vec3 vsubComp(const Vec3& a, const Vec3& b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }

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
Mat4 translate4(const Vec3& t)
{
    Mat4 o;
    o.m[12] = t.x; o.m[13] = t.y; o.m[14] = t.z;
    return o;
}
Mat4 scale4(const Vec3& s)
{
    Mat4 o;
    o.m[0] = s.x; o.m[5] = s.y; o.m[10] = s.z;
    return o;
}
Mat4 rotX4(float a)
{
    Mat4 o;
    const float c = std::cos(a), s = std::sin(a);
    o.m[5] = c; o.m[6] = s; o.m[9] = -s; o.m[10] = c;
    return o;
}
Mat4 rotY4(float a)
{
    Mat4 o;
    const float c = std::cos(a), s = std::sin(a);
    o.m[0] = c; o.m[2] = -s; o.m[8] = s; o.m[10] = c;
    return o;
}
Mat4 rotZ4(float a)
{
    Mat4 o;
    const float c = std::cos(a), s = std::sin(a);
    o.m[0] = c; o.m[1] = s; o.m[4] = -s; o.m[5] = c;
    return o;
}
// Godot Basis.from_euler(..., EULER_ORDER_XYZ): rotate X then Y then Z.
Mat4 eulerXYZ4(float x, float y, float z)
{
    return mul4(mul4(rotZ4(z), rotY4(y)), rotX4(x));
}
// Matrix with columns [xAxis yAxis zAxis origin] (Godot Transform3D basis, origin).
Mat4 basisCols4(const Vec3& xAxis, const Vec3& yAxis, const Vec3& zAxis,
                const Vec3& origin)
{
    Mat4 o;
    o.m[0] = xAxis.x; o.m[1] = xAxis.y; o.m[2] = xAxis.z; o.m[3] = 0.0f;
    o.m[4] = yAxis.x; o.m[5] = yAxis.y; o.m[6] = yAxis.z; o.m[7] = 0.0f;
    o.m[8] = zAxis.x; o.m[9] = zAxis.y; o.m[10] = zAxis.z; o.m[11] = 0.0f;
    o.m[12] = origin.x; o.m[13] = origin.y; o.m[14] = origin.z; o.m[15] = 1.0f;
    return o;
}
Vec3 transformPoint(const Mat4& m, const Vec3& p)
{
    return {m.m[0] * p.x + m.m[4] * p.y + m.m[8] * p.z + m.m[12],
            m.m[1] * p.x + m.m[5] * p.y + m.m[9] * p.z + m.m[13],
            m.m[2] * p.x + m.m[6] * p.y + m.m[10] * p.z + m.m[14]};
}
Vec3 transformDir(const Mat4& m, const Vec3& p)
{
    return {m.m[0] * p.x + m.m[4] * p.y + m.m[8] * p.z,
            m.m[1] * p.x + m.m[5] * p.y + m.m[9] * p.z,
            m.m[2] * p.x + m.m[6] * p.y + m.m[10] * p.z};
}

// Rotation taking UP (0,1,0) to `lean` (Basis(Quaternion(UP, lean))).
Mat4 rotFromUpTo(const Vec3& leanIn)
{
    const Vec3 lean = vnorm(leanIn);
    const Vec3 up{0.0f, 1.0f, 0.0f};
    const float d = std::clamp(vdot(up, lean), -1.0f, 1.0f);
    if (d > 0.999999f) return identity4();
    if (d < -0.999999f) return rotX4(kPi);
    const Vec3 axis = vnorm(vcross(up, lean));
    const float ang = std::acos(d);
    const float c = std::cos(ang), s = std::sin(ang), t = 1.0f - c;
    const float x = axis.x, y = axis.y, z = axis.z;
    Mat4 o;
    o.m[0] = t * x * x + c;     o.m[1] = t * x * y + s * z; o.m[2] = t * x * z - s * y;
    o.m[4] = t * x * y - s * z; o.m[5] = t * y * y + c;     o.m[6] = t * y * z + s * x;
    o.m[8] = t * x * z + s * y; o.m[9] = t * y * z - s * x; o.m[10] = t * z * z + c;
    return o;
}

// ---------------------------------------------------------------------------
// GeoBuilder (port of scripts/scene/geo_builder.gd)
// ---------------------------------------------------------------------------

struct CatmullSeg {
    Vec3 c0, c1, c2, c3;
};

std::vector<CatmullSeg> catmullSegments(const std::vector<Vec3>& points)
{
    const int count = (int)points.size();
    std::vector<CatmullSeg> out;
    if (count < 2) return out;
    out.reserve((size_t)(count - 1));
    for (int i = 0; i < count - 1; ++i) {
        const Vec3 p0 = (i > 0) ? points[(size_t)i - 1]
                                : vsub(vmul(points[0], 2.0f), points[1]);
        const Vec3 p1 = points[(size_t)i];
        const Vec3 p2 = points[(size_t)i + 1];
        const Vec3 p3 = (i + 2 < count)
                            ? points[(size_t)i + 2]
                            : vsub(vmul(points[(size_t)count - 1], 2.0f),
                                   points[(size_t)count - 2]);
        double dt0 = std::pow((double)vlen2(vsub(p0, p1)), 0.25);
        double dt1 = std::pow((double)vlen2(vsub(p1, p2)), 0.25);
        double dt2 = std::pow((double)vlen2(vsub(p2, p3)), 0.25);
        if (dt1 < 1e-4) dt1 = 1.0;
        if (dt0 < 1e-4) dt0 = dt1;
        if (dt2 < 1e-4) dt2 = dt1;
        const float fdt0 = (float)dt0, fdt1 = (float)dt1, fdt2 = (float)dt2;
        // Reference geo_builder.gd:
        //   t1 = ((p1-p0)/dt0 - (p2-p0)/(dt0+dt1) + (p2-p1)/dt1) * dt1
        //   t2 = ((p2-p1)/dt1 - (p3-p1)/(dt1+dt2) + (p3-p2)/dt2) * dt1
        //   c2 = (p2-p1)*3 - t1*2 - t2
        //   c3 = (p1-p2)*2 + t1 + t2
        const Vec3 t1 = vmul(vadd(vsub(vmul(vsub(p1, p0), 1.0f / fdt0),
                                      vmul(vsub(p2, p0), 1.0f / (fdt0 + fdt1))),
                                 vmul(vsub(p2, p1), 1.0f / fdt1)), fdt1);
        const Vec3 t2 = vmul(vadd(vsub(vmul(vsub(p2, p1), 1.0f / fdt1),
                                      vmul(vsub(p3, p1), 1.0f / (fdt1 + fdt2))),
                                 vmul(vsub(p3, p2), 1.0f / fdt2)), fdt1);
        const Vec3 c2 = vsub(vsub(vmul(vsub(p2, p1), 3.0f), vmul(t1, 2.0f)), t2);
        const Vec3 c3 = vadd(vadd(vmul(vsub(p1, p2), 2.0f), t1), t2);
        out.push_back(CatmullSeg{p1, t1, c2, c3});
    }
    return out;
}

Vec3 catmullPoint(const std::vector<CatmullSeg>& segs, float t)
{
    const int count = (int)segs.size();
    if (count <= 0) return {};
    const float p = std::clamp(t, 0.0f, 1.0f) * (float)count;
    const int i = std::min(count - 1, (int)std::floor(p));
    const float w = p - (float)i;
    const CatmullSeg& c = segs[(size_t)i];
    // c0 + (c1 + (c2 + c3 * w) * w) * w
    return vadd(c.c0, vmul(vadd(c.c1, vmul(vadd(c.c2, vmul(c.c3, w)), w)), w));
}

std::vector<Vec3> catmullPoints(const std::vector<Vec3>& points, int count)
{
    const auto segs = catmullSegments(points);
    std::vector<Vec3> out((size_t)count + 1);
    for (int i = 0; i <= count; ++i)
        out[(size_t)i] = catmullPoint(segs, (float)i / (float)count);
    return out;
}

int signf(float v) { return v > 0.0f ? 1 : (v < 0.0f ? -1 : 0); }

struct GeoBuilder {
    struct Piece {
        int firstVert = 0;
        int vertCount = 0;
        int firstIndex = 0;
        int indexCount = 0;
        bool closed = true;
        Vec3 center{};
    };
    std::vector<Vec3> verts;
    std::vector<V2> uvs;
    std::vector<uint32_t> indices;
    std::vector<Piece> pieces;

    void add(std::vector<Vec3> pv, std::vector<V2> puv,
             std::vector<uint32_t> pi, bool closed = true)
    {
        bool flip = false;
        if (closed && !pv.empty()) {
            Vec3 c{};
            for (const Vec3& p : pv) c = vadd(c, p);
            c = vmul(c, 1.0f / (float)pv.size());
            double volume = 0.0;
            for (size_t i = 0; i + 2 < pi.size(); i += 3) {
                const Vec3 a = vsub(pv[pi[i]], c);
                const Vec3 b = vsub(pv[pi[i + 1]], c);
                const Vec3 d = vsub(pv[pi[i + 2]], c);
                volume += (double)vdot(a, vcross(b, d));
            }
            flip = volume < 0.0;
        }
        const uint32_t base = (uint32_t)verts.size();
        Piece piece;
        piece.firstVert = (int)verts.size();
        piece.vertCount = (int)pv.size();
        piece.firstIndex = (int)indices.size();
        piece.closed = closed;
        {
            Vec3 c{};
            for (const Vec3& p : pv) c = vadd(c, p);
            if (!pv.empty()) c = vmul(c, 1.0f / (float)pv.size());
            piece.center = c;
        }
        verts.insert(verts.end(), pv.begin(), pv.end());
        if (puv.size() == pv.size()) {
            uvs.insert(uvs.end(), puv.begin(), puv.end());
        } else {
            for (size_t i = 0; i < pv.size(); ++i) uvs.push_back(V2{0.0f, 0.0f});
        }
        for (size_t i = 0; i + 2 < pi.size(); i += 3) {
            indices.push_back(base + pi[i]);
            if (flip) {
                indices.push_back(base + pi[i + 2]);
                indices.push_back(base + pi[i + 1]);
            } else {
                indices.push_back(base + pi[i + 1]);
                indices.push_back(base + pi[i + 2]);
            }
        }
        piece.indexCount = (int)indices.size() - piece.firstIndex;
        pieces.push_back(piece);
    }

    using RadiusFn = std::function<V2(float)>;

    void tubeOn(const std::vector<Vec3>& pts, const RadiusFn& radiusFn,
                int rings, int segs)
    {
        const int count = (int)pts.size();
        std::vector<Vec3> v;
        std::vector<V2> uv;
        std::vector<uint32_t> idx;
        const Vec3 upAxis{0.0f, 1.0f, 0.0f};
        for (int i = 0; i < rings; ++i) {
            const float t = (float)i / (float)(rings - 1);
            const float f = t * (float)(count - 1);
            const int i0 = std::min(count - 2, (int)std::floor(f));
            const Vec3 p = vlerp(pts[(size_t)i0], pts[(size_t)i0 + 1], f - (float)i0);
            const Vec3 tangent = vnorm(
                vsub(pts[(size_t)std::min(count - 1, i0 + 2)],
                     pts[(size_t)std::max(0, i0 - 1)]));
            Vec3 side = vcross(tangent, upAxis);
            if (vlen2(side) < 1.0e-5f) side = v3(0.0f, 0.0f, 1.0f);
            side = vnorm(side);
            const Vec3 up = vnorm(vcross(side, tangent));
            const V2 radius = radiusFn(t);
            const float rx = radius.x;
            const float ry = radius.y;
            const float cap = (i == 0 || i == rings - 1) ? 0.02f : 1.0f;
            for (int j = 0; j <= segs; ++j) {
                const float ang = (float)j / (float)segs * kTau;
                v.push_back(vadd(vadd(p, vmul(up, std::cos(ang) * ry * cap)),
                                 vmul(side, std::sin(ang) * rx * cap)));
                uv.push_back(v2((float)j / (float)segs, t));
                if (i < rings - 1 && j < segs) {
                    const uint32_t k = (uint32_t)(i * (segs + 1) + j);
                    const uint32_t s1 = (uint32_t)(segs + 1);
                    idx.push_back(k);
                    idx.push_back(k + 1);
                    idx.push_back(k + s1);
                    idx.push_back(k + 1);
                    idx.push_back(k + s1 + 1);
                    idx.push_back(k + s1);
                }
            }
        }
        add(std::move(v), std::move(uv), std::move(idx), true);
    }

    void tube(const std::vector<Vec3>& points, const RadiusFn& radiusFn,
              int rings = 14, int segs = 10)
    {
        tubeOn(catmullPoints(points, rings * 2), radiusFn, rings, segs);
    }

    void spike(const Vec3& base, const Vec3& mid, const Vec3& tip, float radius,
               int rings = 10, int segs = 7)
    {
        tube({base, mid, tip}, [radius](float t) {
            return V2{radius * std::pow(1.0f - t, 0.85f) + radius * 0.04f,
                      radius * std::pow(1.0f - t, 0.85f) + radius * 0.04f};
        }, rings, segs);
    }

    void straight(const Vec3& base, const Vec3& tip, float radius,
                  int rings = 6, int segs = 6)
    {
        spike(base, vlerp(base, tip, 0.5f), tip, radius, rings, segs);
    }

    void blob(const Vec3& center, float radius, const Vec3& scale,
              int widthSegs = 16, int heightSegs = 12)
    {
        std::vector<Vec3> v;
        std::vector<V2> uv;
        std::vector<uint32_t> idx;
        for (int iy = 0; iy <= heightSegs; ++iy) {
            const float fv = (float)iy / (float)heightSegs;
            for (int ix = 0; ix <= widthSegs; ++ix) {
                const float fu = (float)ix / (float)widthSegs;
                const Vec3 p{-std::cos(fu * kTau) * std::sin(fv * kPi) * radius,
                             std::cos(fv * kPi) * radius,
                             std::sin(fu * kTau) * std::sin(fv * kPi) * radius};
                v.push_back(vadd(Vec3{p.x * scale.x, p.y * scale.y, p.z * scale.z},
                                 center));
                uv.push_back(v2(fu, 1.0f - fv));
            }
        }
        for (int iy = 0; iy < heightSegs; ++iy) {
            for (int ix = 0; ix < widthSegs; ++ix) {
                const uint32_t a = (uint32_t)(iy * (widthSegs + 1) + ix + 1);
                const uint32_t b = (uint32_t)(iy * (widthSegs + 1) + ix);
                const uint32_t c = (uint32_t)((iy + 1) * (widthSegs + 1) + ix);
                const uint32_t d = (uint32_t)((iy + 1) * (widthSegs + 1) + ix + 1);
                if (iy != 0) { idx.push_back(a); idx.push_back(b); idx.push_back(d); }
                if (iy != heightSegs - 1) {
                    idx.push_back(b); idx.push_back(c); idx.push_back(d);
                }
            }
        }
        add(std::move(v), std::move(uv), std::move(idx), true);
    }

    // sections: [x, halfWidth, top, bottom]
    void loft(const std::vector<std::array<float, 4>>& sections, int segs = 22)
    {
        std::vector<Vec3> v;
        std::vector<uint32_t> idx;
        const int count = (int)sections.size();
        for (int i = 0; i < count; ++i) {
            const auto& s = sections[(size_t)i];
            const float x = s[0], w = s[1], top = s[2], bot = s[3];
            const float cy = (top + bot) * 0.5f;
            for (int j = 0; j <= segs; ++j) {
                const float a = (float)j / (float)segs * kTau;
                const float c = std::cos(a);
                const float sn = std::sin(a);
                const float z = (float)signf(sn) * std::pow(std::fabs(sn), 0.72f) * w;
                const float y = (c >= 0.0f)
                    ? cy + std::pow(c, 0.75f) * (top - cy)
                    : cy - std::pow(-c, 0.9f) * (cy - bot);
                v.push_back(v3(x, y, z));
                if (i < count - 1 && j < segs) {
                    const uint32_t k = (uint32_t)(i * (segs + 1) + j);
                    const uint32_t s1 = (uint32_t)(segs + 1);
                    idx.push_back(k);
                    idx.push_back(k + s1);
                    idx.push_back(k + 1);
                    idx.push_back(k + 1);
                    idx.push_back(k + s1);
                    idx.push_back(k + s1 + 1);
                }
            }
        }
        for (int e = 0; e < 2; ++e) {
            const int end = e == 0 ? 0 : count - 1;
            const auto& s = sections[(size_t)end];
            const uint32_t center = (uint32_t)v.size();
            v.push_back(v3(s[0], (s[2] + s[3]) * 0.5f, 0.0f));
            for (int j = 0; j < segs; ++j) {
                const uint32_t k = (uint32_t)(end * (segs + 1) + j);
                if (end == 0) {
                    idx.push_back(center); idx.push_back(k); idx.push_back(k + 1);
                } else {
                    idx.push_back(center); idx.push_back(k + 1); idx.push_back(k);
                }
            }
        }
        add(std::move(v), {}, std::move(idx), true);
    }

    void cone(float radius, int segs = 6, int rings = 3)
    {
        std::vector<Vec3> v;
        std::vector<V2> uv;
        std::vector<uint32_t> idx;
        for (int i = 0; i <= rings; ++i) {
            const float t = (float)i / (float)rings;
            for (int j = 0; j <= segs; ++j) {
                const float a = (float)j / (float)segs * kTau;
                v.push_back(v3(std::sin(a) * radius * (1.0f - t), t,
                               std::cos(a) * radius * (1.0f - t)));
                uv.push_back(v2((float)j / (float)segs, t));
                if (i < rings && j < segs) {
                    const uint32_t k = (uint32_t)(i * (segs + 1) + j);
                    const uint32_t s1 = (uint32_t)(segs + 1);
                    idx.push_back(k); idx.push_back(k + 1); idx.push_back(k + s1);
                    idx.push_back(k + 1); idx.push_back(k + s1 + 1);
                    idx.push_back(k + s1);
                }
            }
        }
        const uint32_t center = (uint32_t)v.size();
        v.push_back(v3(0.0f, 0.0f, 0.0f));
        uv.push_back(v2(0.5f, 0.0f));
        for (int j = 0; j < segs; ++j) {
            idx.push_back(center); idx.push_back((uint32_t)(j + 1));
            idx.push_back((uint32_t)j);
        }
        add(std::move(v), std::move(uv), std::move(idx), true);
    }
};

// ---------------------------------------------------------------------------
// Mesh / GPU resource structures
// ---------------------------------------------------------------------------

enum DragonKind {
    kKindBody = 0,
    kKindSkin = 1,
    kKindHorn = 2,
    kKindWing = 3,
    kKindFlat = 4,
    kKindGlowEye = 5,
    kKindGlowGullet = 6,
};

enum DragonOwner { kOwnerRoot = 0, kOwnerHead, kOwnerJaw, kOwnerWingR, kOwnerWingL };

struct DragonMesh {
    std::vector<labgl::ImmVertex> verts;
    std::vector<uint32_t> indices;
    GLuint vbo = 0;
    GLuint ibo = 0;
    bool dynamic = false;
    bool gpuReady = false;
};

struct DragonDrawItem {
    int mesh = -1;
    int owner = kOwnerRoot;
    int kind = kKindSkin;
    Mat4 local;
    float texScale = 1.0f;
    Vec3 flatColor{1.0f, 1.0f, 1.0f};
    float flatRough = 0.5f;
    Vec3 flatGlow{0.0f, 0.0f, 0.0f};
    float giAmount = 0.0f;
    const char* name = "";
};

void computeMeshNormals(DragonMesh& m)
{
    const size_t n = m.verts.size();
    std::vector<Vec3> acc(n, Vec3{0.0f, 0.0f, 0.0f});
    for (size_t i = 0; i + 2 < m.indices.size(); i += 3) {
        const uint32_t i0 = m.indices[i], i1 = m.indices[i + 1], i2 = m.indices[i + 2];
        if (i0 >= n || i1 >= n || i2 >= n) continue;
        const Vec3 a{m.verts[i0].pos[0], m.verts[i0].pos[1], m.verts[i0].pos[2]};
        const Vec3 b{m.verts[i1].pos[0], m.verts[i1].pos[1], m.verts[i1].pos[2]};
        const Vec3 c{m.verts[i2].pos[0], m.verts[i2].pos[1], m.verts[i2].pos[2]};
        const Vec3 fn = vcross(vsub(b, a), vsub(c, a));
        acc[i0] = vadd(acc[i0], fn);
        acc[i1] = vadd(acc[i1], fn);
        acc[i2] = vadd(acc[i2], fn);
    }
    for (size_t i = 0; i < n; ++i) {
        Vec3 nn = vnorm(acc[i]);
        m.verts[i].normal[0] = nn.x;
        m.verts[i].normal[1] = nn.y;
        m.verts[i].normal[2] = nn.z;
        m.verts[i].normal[3] = 0.0f;
    }
}

void initVertexCommon(labgl::ImmVertex& v)
{
    v.color[0] = v.color[1] = v.color[2] = v.color[3] = 1.0f;
    v.tangent[0] = v.tangent[1] = v.tangent[2] = v.tangent[3] = 0.0f;
}

DragonMesh meshFromGeo(const GeoBuilder& gb, DragonGeometryStats* stats)
{
    DragonMesh m;
    const size_t n = gb.verts.size();
    m.verts.resize(n);
    for (size_t i = 0; i < n; ++i) {
        labgl::ImmVertex& v = m.verts[i];
        initVertexCommon(v);
        v.pos[0] = gb.verts[i].x; v.pos[1] = gb.verts[i].y; v.pos[2] = gb.verts[i].z;
        v.pos[3] = 1.0f;
        if (i < gb.uvs.size()) {
            v.tc[0] = gb.uvs[i].x; v.tc[1] = gb.uvs[i].y;
        }
    }
    m.indices = gb.indices;
    computeMeshNormals(m);
    if (stats) {
        for (const auto& p : gb.pieces) {
            if (!p.closed) continue;
            ++stats->closedPieces;
            if (p.vertCount <= 0) continue;
            double align = 0.0;
            for (int k = 0; k < p.vertCount; ++k) {
                const int vi = p.firstVert + k;
                if (vi < 0 || vi >= (int)m.verts.size()) continue;
                const Vec3 vp{m.verts[vi].pos[0], m.verts[vi].pos[1], m.verts[vi].pos[2]};
                const Vec3 n{m.verts[vi].normal[0], m.verts[vi].normal[1],
                             m.verts[vi].normal[2]};
                const Vec3 d = vsub(vp, p.center);
                const float dl = vlen(d);
                if (dl > 1.0e-7f) align += (double)vdot(n, d) / (double)dl;
            }
            if (!(align > 0.0)) ++stats->outwardBad;
        }
    }
    return m;
}

bool uploadBuffer(GLuint& handle, GLuint usage, const void* data, size_t bytes)
{
    if (handle) { lglDeleteBuffer(handle); handle = 0; }
    if (bytes == 0) return false;
    handle = lglCreateBuffer(usage, (GLsizei)bytes);
    if (!handle) return false;
    void* p = lglMapBuffer(handle);
    if (!p) { lglDeleteBuffer(handle); handle = 0; return false; }
    std::memcpy(p, data, bytes);
    lglUnmapBuffer(handle);
    return true;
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

// Port of dragon.gd radius_at.
float radiusAt(float t)
{
    static constexpr float kPos[11] = {0.00f, 0.15f, 0.30f, 0.42f, 0.50f, 0.60f,
                                       0.70f, 0.77f, 0.84f, 0.93f, 1.00f};
    static constexpr float kRad[11] = {0.035f, 0.19f, 0.40f, 0.82f, 1.10f, 1.24f,
                                       1.08f, 0.68f, 0.47f, 0.38f, 0.34f};
    for (int i = 0; i < 10; ++i) {
        if (t <= kPos[i + 1]) {
            const float k = (t - kPos[i]) / (kPos[i + 1] - kPos[i]);
            return kRad[i] + (kRad[i + 1] - kRad[i]) * k * k * (3.0f - 2.0f * k);
        }
    }
    return kRad[10];
}

float fang(int i)
{
    return 0.07f + 0.08f * std::fabs(std::sin((float)i * 1.9f)) +
           ((i == 9 || i == 6) ? 0.1f : 0.0f);
}

using Section4 = std::array<float, 4>;
std::array<float, 4> interpSections(const std::vector<Section4>& sections, float x)
{
    for (size_t i = 0; i + 1 < sections.size(); ++i) {
        const auto& a = sections[i];
        const auto& b = sections[i + 1];
        if (x <= b[0]) {
            const float k = std::max(0.0f, (x - a[0]) / (b[0] - a[0]));
            std::array<float, 4> out{};
            for (int j = 0; j < 4; ++j) out[(size_t)j] = a[(size_t)j] + (b[(size_t)j] - a[(size_t)j]) * k;
            return out;
        }
    }
    return sections.back();
}

} // namespace

// ---------------------------------------------------------------------------
// Impl
// ---------------------------------------------------------------------------

struct Dragon::Impl {
    bool cpuReady = false;
    bool renderEnabled = false;
    std::vector<DragonMesh> meshes;
    std::vector<DragonDrawItem> items;
    DragonGeometryStats stats;

    // Dynamic geometry sources.
    std::vector<GLuint> spikeIndicesSource;
    std::vector<labgl::ImmVertex> coneLocal;
    int bodyMeshIndex = -1;
    int spikesMeshIndex = -1;
    int coneVertCount = 0;
    std::vector<uint32_t> coneIndices;

    // Animation state.
    std::array<Vec3, 13> spineRest{};
    std::array<Vec3, 13> spine{};
    std::array<Vec3, 201> table{};
    std::array<float, 201> lengths{};
    std::array<Vec3, kSpineN> samples{};
    DragonPose lastPose{};
    double recoil = 0.0;
    float breath = 0.0f;
    Mat4 headModel;
    Mat4 jawModel;
    Mat4 wingModel[2];
    Mat4 eyeLocal[2];
    Mat4 gulletLocal;

    // Renderer state.
    GLuint shader = 0;
    GLuint whiteTex = 0;
    GLuint scalesTex = 0;
    GLuint bellyTex = 0;
    GLuint wingTex = 0;
    int texturesLoaded = 0;
    bool texturesAttempted = false;
    bool uniformsInit = false;
    bool mapUpdateOk = true;
    uint64_t drawCalls = 0;
    int totalVerticesDrawn = 0;

    void buildGeometry();
    void finalizeStats();
    void uploadDynamicBuffers();
    void sampleSpine();
    void updateDynamicGeometry();
    Vec3 wingPos[2]{{-9.05f, 3.4f, 0.8f}, {-9.05f, 3.4f, -0.8f}};
    bool createGpuResources(std::string* error);
    void shutdownGpu();
    bool ensureTextures(Assets& assets);
    void initUniforms();
};

void Dragon::Impl::sampleSpine()
{
    std::vector<Vec3> pts(spine.begin(), spine.end());
    const auto segs = catmullSegments(pts);
    double total = 0.0;
    Vec3 prev = catmullPoint(segs, 0.0f);
    table[0] = prev;
    lengths[0] = 0.0f;
    for (int i = 1; i <= kSpineN; ++i) {
        const Vec3 p = catmullPoint(segs, (float)i / (float)kSpineN);
        total += (double)vlen(vsub(p, prev));
        table[(size_t)i] = p;
        lengths[(size_t)i] = (float)total;
        prev = p;
    }
    int k = 0;
    for (int i = 0; i < kSpineN; ++i) {
        const float target = (float)total * (float)i / (float)(kSpineN - 1);
        while (k < kSpineN - 1 && lengths[(size_t)k + 1] < target) ++k;
        const float span = lengths[(size_t)k + 1] - lengths[(size_t)k];
        const float w = span > 1.0e-9f
                            ? std::clamp((target - lengths[(size_t)k]) / span, 0.0f, 1.0f)
                            : 0.0f;
        samples[(size_t)i] = vlerp(table[(size_t)k], table[(size_t)k + 1], w);
    }
}

bool Dragon::evaluatePose(double time, float fire, double recoilIn, DragonPose* out)
{
    if (!out) return false;
    const WorldConstants& wc = worldConstants();
    const float t = (float)time;
    const double rec = recoilIn;
    DragonPose p;
    p.recoil = (float)rec;
    p.breath = 0.03f * std::sin(t * 1.3f) + 0.03f * fire;
    p.fireBreath = fire;

    Vec3 dir = wc.jetDir;
    const float shake = fire * 0.012f;
    dir.y += std::sin(t * 0.7f) * 0.012f + std::sin(t * 23.0f) * shake;
    dir.z += std::sin(t * 0.53f + 1.0f) * 0.02f + std::sin(t * 19.0f + 2.0f) * shake;
    dir = vnorm(dir);
    p.jetDir = dir;

    const Vec3 headDir = dir;
    const Vec3 headSide = vnorm(vsub(v3(0.0f, 0.0f, 1.0f),
                                     vmul(headDir, headDir.z)));
    const Vec3 headUp = vnorm(vcross(headSide, headDir));
    p.headDir = headDir;
    p.headSide = headSide;
    p.headUp = headUp;

    Vec3 mouth = wc.mouthPos;
    mouth.y += std::sin(t * 0.9f) * 0.03f;
    mouth = vadd(mouth, vmul(headDir, -(float)rec * 0.12f));
    p.mouth = mouth;
    const Vec3 headBase = vsub(vsub(mouth, vmul(headDir, 1.55f)),
                               vmul(headUp, -0.22f));
    p.headBase = headBase;
    p.jawAngle = -(0.12f + 0.52f * std::min(1.0f, fire * 1.6f) +
                   std::sin(t * 17.0f) * 0.012f * fire);
    p.flap = std::sin(t * 0.8f) * 0.035f + (float)rec * 0.13f;
    *out = p;
    return true;
}

void Dragon::Impl::updateDynamicGeometry()
{
    // Body tube (port of dragon_body.gdshader's tube_point + normal).
    if (bodyMeshIndex >= 0) {
        DragonMesh& body = meshes[(size_t)bodyMeshIndex];
        auto tubePoint = [&](float t, float ang, float cap) -> Vec3 {
            const float f = std::clamp(t, 0.0f, 1.0f) * (float)(kSpineN - 1);
            const int i0 = std::min(kSpineN - 2, (int)std::floor(f));
            const Vec3 p = vlerp(samples[(size_t)i0], samples[(size_t)i0 + 1],
                                 f - (float)i0);
            const Vec3 tangent = vnorm(
                vsub(samples[(size_t)std::min(kSpineN - 1, i0 + 2)],
                     samples[(size_t)std::max(0, i0 - 1)]));
            Vec3 side = vcross(tangent, v3(0.0f, 1.0f, 0.0f));
            if (vlen2(side) < 1.0e-5f) side = v3(0.0f, 0.0f, 1.0f);
            side = vnorm(side);
            const Vec3 up = vnorm(vcross(side, tangent));
            const float r = radiusAt(t);
            const float chest = std::exp(-std::pow((t - 0.63f) / 0.09f, 2.0f));
            const float swell = 1.0f + chest * breath;
            const float rx = r * (0.96f + chest * 0.08f) * swell;
            const float ry = r * (0.96f + chest * 0.10f) * swell;
            const float c = std::cos(ang);
            const float s = std::sin(ang);
            const float top = std::pow(std::max(c, 0.0f), 6.0f) * 0.2f;
            const float low = std::pow(std::max(-c, 0.0f), 3.0f) * chest * 0.16f;
            return vadd(vadd(p, vmul(up, c * ry * (1.0f + top + low) * cap)),
                        vmul(side, s * rx * cap));
        };
        const float dt = 1.0f / (float)(kRings - 1);
        const float da = kTau / (float)kSegs;
        for (int i = 0; i < kRings; ++i) {
            const float t = (float)i / (float)(kRings - 1);
            const float cap = (t < 0.5f / (float)kRings || t > 1.0f - 0.5f / (float)kRings)
                                  ? 0.02f : 1.0f;
            for (int j = 0; j <= kSegs; ++j) {
                const float ang = (float)j / (float)kSegs * kTau;
                const Vec3 p = tubePoint(t, ang, cap);
                const Vec3 dAng = vsub(tubePoint(t, ang + da, cap),
                                       tubePoint(t, ang - da, cap));
                const Vec3 dLen = vsub(tubePoint(std::min(t + dt, 1.0f), ang, cap),
                                       tubePoint(std::max(t - dt, 0.0f), ang, cap));
                Vec3 n = vcross(dAng, dLen);
                if (vlen2(n) > 1.0e-14f) n = vnorm(n);
                else n = v3(0.0f, 1.0f, 0.0f);
                const size_t vi = (size_t)(i * (kSegs + 1) + j);
                labgl::ImmVertex& v = body.verts[vi];
                v.pos[0] = p.x; v.pos[1] = p.y; v.pos[2] = p.z; v.pos[3] = 1.0f;
                v.normal[0] = n.x; v.normal[1] = n.y; v.normal[2] = n.z; v.normal[3] = 0.0f;
                v.tc[0] = (float)j / (float)kSegs;
                v.tc[1] = t;
            }
        }
    }

    // Dorsal spikes (58 cones oriented along the animated spine).
    if (spikesMeshIndex >= 0 && coneVertCount > 0) {
        DragonMesh& sp = meshes[(size_t)spikesMeshIndex];
        for (int i = 0; i < kSpikes; ++i) {
            const float t = 0.06f + ((float)i / (float)(kSpikes - 1)) * 0.91f;
            const float f = t * (float)(kSpineN - 1);
            const int i0 = std::min(kSpineN - 2, (int)std::floor(f));
            const Vec3 p = vlerp(samples[(size_t)i0], samples[(size_t)i0 + 1],
                                 f - (float)i0);
            const Vec3 tangent = vnorm(
                vsub(samples[(size_t)std::min(kSpineN - 1, i0 + 2)],
                     samples[(size_t)std::max(0, i0 - 1)]));
            Vec3 side = vcross(tangent, v3(0.0f, 1.0f, 0.0f));
            if (vlen2(side) < 1.0e-5f) side = v3(0.0f, 0.0f, 1.0f);
            side = vnorm(side);
            const Vec3 up = vnorm(vcross(side, tangent));
            const float r = radiusAt(t);
            const float size = (0.14f + 0.46f * r) *
                               (0.78f + 0.22f * std::sin((float)i * 2.4f));
            const Vec3 lean = vnorm(vsub(up, vmul(tangent, 0.6f)));
            const Mat4 orient = rotFromUpTo(lean);
            const Vec3 sc{size * 0.4f, size * 1.35f, size * 0.18f};
            const Mat4 model = mul4(translate4(vadd(p, vmul(up, r * 1.08f))),
                                    mul4(orient, scale4(sc)));
            const Mat4 rot = orient;
            for (int c = 0; c < coneVertCount; ++c) {
                const labgl::ImmVertex& src = coneLocal[(size_t)c];
                labgl::ImmVertex& dst = sp.verts[(size_t)(i * coneVertCount + c)];
                dst = src;
                const Vec3 lp{src.pos[0], src.pos[1], src.pos[2]};
                const Vec3 wp = transformPoint(model, lp);
                dst.pos[0] = wp.x; dst.pos[1] = wp.y; dst.pos[2] = wp.z; dst.pos[3] = 1.0f;
                // non-uniform scale: normal = R * (n / scale), normalized.
                const Vec3 ln{(src.normal[0]) / sc.x, (src.normal[1]) / sc.y,
                              (src.normal[2]) / sc.z};
                const Vec3 wn = vnorm(transformDir(rot, ln));
                dst.normal[0] = wn.x; dst.normal[1] = wn.y; dst.normal[2] = wn.z;
                dst.normal[3] = 0.0f;
            }
        }
    }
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

void Dragon::Impl::uploadDynamicBuffers()
{
    auto upload = [&](DragonMesh& m) {
        if (!m.vbo || m.verts.empty()) return;
        void* p = lglMapBuffer(m.vbo);
        if (!p) { mapUpdateOk = false; return; }
        std::memcpy(p, m.verts.data(), m.verts.size() * sizeof(labgl::ImmVertex));
        lglUnmapBuffer(m.vbo);
    };
    if (bodyMeshIndex >= 0) upload(meshes[(size_t)bodyMeshIndex]);
    if (spikesMeshIndex >= 0) upload(meshes[(size_t)spikesMeshIndex]);
}

void Dragon::Impl::initUniforms()
{
    if (uniformsInit || !shader) return;
    const Mat4 ident = identity4();
    setM4(shader, "u_model", ident);
    setF4(shader, "u_params", 0.0f, 1.0f, 0.0f, 0.0f);
    setF4(shader, "u_flag", 2.2f, 0.0f, 0.0f, 0.0f);
    setF4(shader, "u_moonDir", 0.0f, 1.0f, 0.0f, 0.0f);
    setF4(shader, "u_moonColor", 0.5f, 0.5f, 0.5f, 0.0f);
    setF4(shader, "u_cameraPos", 0.0f, 2.0f, 8.0f, 1.0f);
    setF4(shader, "u_flatParams", 0.5f, 0.0f, 0.0f, 0.0f);
    setF4(shader, "u_flatColor", 1.0f, 1.0f, 1.0f, 0.0f);
    setF4(shader, "u_flatGlow", 0.0f, 0.0f, 0.0f, 0.0f);
    setM4(shader, "u_lightVP", ident);
    setF4(shader, "u_shadowParams", 1.0f / 2048.0f, 0.0030f, 0.0f, 1.0f);
    setF4(shader, "u_impactPosRange", 0.0f, 0.0f, 0.0f, 60.0f);
    setF4(shader, "u_impactColorEnergy", 1.0f, 0.5f, 0.16f, 0.0f);
    setF4(shader, "u_impactParams", 1.8f, 0.6f, 0.08f, 1.0f);
    setF4(shader, "u_jetPosRange", 0.0f, 0.0f, 0.0f, 40.0f);
    setF4(shader, "u_jetColorEnergy", 1.0f, 0.54f, 0.23f, 0.0f);
    setF4(shader, "u_jetParams", 1.8f, 0.6f, 0.0f, 0.0f);
    setF4(shader, "u_pointShadowMeta", 1.0f / 3.0f, 0.5f, 60.0f, 0.0f);
    const GLuint white = whiteTex ? whiteTex : 0;
    setS(shader, "scales_tex", GL_SAMPLER_2D, white);
    setS(shader, "belly_tex", GL_SAMPLER_2D, white);
    setS(shader, "wing_tex", GL_SAMPLER_2D, white);
    setS(shader, "fire_light_near", GL_SAMPLER_3D, white);
    setS(shader, "fire_light_far", GL_SAMPLER_3D, white);
    setS(shader, "fire_noise", GL_SAMPLER_3D, white);
    setS(shader, "fire_lut", GL_SAMPLER_3D, white);
    setS(shader, "fire_light_vis", GL_SAMPLER_3D, white);
    setS(shader, "shadow_map", GL_SAMPLER_2D, white);
    setS(shader, "point_shadow_map", GL_SAMPLER_2D, white);
    uniformsInit = true;
}

bool Dragon::Impl::createGpuResources(std::string* error)
{
#if !defined(LABGL_BACKEND_METAL)
    (void)error;
    renderEnabled = false;
    return true;
#else
    shader = lglDefineShader("labfire_dragon", nullptr, nullptr,
                             sim_msl::kDragonMsl, nullptr);
    if (!shader || !lglWaitShader(shader)) {
        if (error) *error = "dragon shader compile/link failed";
        shutdownGpu();
        return false;
    }
    whiteTex = makeWhiteTexture();
    initUniforms();
    for (auto& m : meshes) {
        const size_t vb = m.verts.size() * sizeof(labgl::ImmVertex);
        const size_t ib = m.indices.size() * sizeof(uint32_t);
        if (!uploadBuffer(m.vbo, LGL_BUFFER_VERTEX | LGL_BUFFER_MAP_WRITE,
                          m.verts.data(), vb) ||
            !uploadBuffer(m.ibo, LGL_BUFFER_INDEX | LGL_BUFFER_MAP_WRITE,
                          m.indices.data(), ib)) {
            if (error) *error = "dragon vertex/index buffer allocation failed";
            shutdownGpu();
            return false;
        }
        m.gpuReady = true;
    }
    renderEnabled = true;
    if (error) error->clear();
    return true;
#endif
}

void Dragon::Impl::shutdownGpu()
{
#if defined(LABGL_BACKEND_METAL)
    for (auto& m : meshes) {
        if (m.vbo) { lglDeleteBuffer(m.vbo); m.vbo = 0; }
        if (m.ibo) { lglDeleteBuffer(m.ibo); m.ibo = 0; }
        m.gpuReady = false;
    }
    if (shader) { lglUseShader(0); lglDeleteShader(shader); shader = 0; }
    if (whiteTex) { glDeleteTextures(1, &whiteTex); whiteTex = 0; }
#endif
    scalesTex = bellyTex = wingTex = 0;
    texturesLoaded = 0;
    texturesAttempted = false;
    uniformsInit = false;
    renderEnabled = false;
    mapUpdateOk = true;
    drawCalls = 0;
    totalVerticesDrawn = 0;
}

bool Dragon::Impl::ensureTextures(Assets& assets)
{
#if !defined(LABGL_BACKEND_METAL)
    (void)assets;
    return false;
#else
    if (texturesAttempted) return texturesLoaded == 3;
    texturesAttempted = true;
    const GLuint white = whiteTex;
    std::string e;
    int count = 0;
    GLuint t = 0;
    if (assets.loadTexture2D("dragon.scales", t, &e) && t) { scalesTex = t; ++count; }
    else scalesTex = white;
    t = 0;
    if (assets.loadTexture2D("dragon.belly", t, &e) && t) { bellyTex = t; ++count; }
    else bellyTex = white;
    t = 0;
    if (assets.loadTexture2D("dragon.wing", t, &e) && t) { wingTex = t; ++count; }
    else wingTex = white;
    texturesLoaded = count;
    return count == 3;
#endif
}

// ---------------------------------------------------------------------------
// Geometry construction (port of dragon.gd)
// ---------------------------------------------------------------------------

void Dragon::Impl::buildGeometry()
{
    meshes.clear();
    items.clear();
    stats = DragonGeometryStats{};
    stats.bodyRings = kRings;
    stats.bodySegs = kSegs;
    stats.bodyVertices = kRings * (kSegs + 1);
    stats.bodyTriangles = (kRings - 1) * kSegs * 2;
    stats.dorsalSpikes = kSpikes;
    stats.wings = 2;
    stats.eyes = 2;

    auto addMesh = [&](DragonMesh mesh, int owner, int kind, const Mat4& local,
                       float texScale, Vec3 flatColor, float flatRough,
                       Vec3 flatGlow, float giAmount, const char* name) {
        const int meshIndex = (int)meshes.size();
        meshes.push_back(std::move(mesh));
        DragonDrawItem it;
        it.mesh = meshIndex;
        it.owner = owner;
        it.kind = kind;
        it.local = local;
        it.texScale = texScale;
        it.flatColor = flatColor;
        it.flatRough = flatRough;
        it.flatGlow = flatGlow;
        it.giAmount = giAmount;
        it.name = name;
        items.push_back(it);
    };
    auto addGeo = [&](GeoBuilder& gb, int owner, int kind, const Mat4& local,
                      float texScale, Vec3 flatColor, float flatRough,
                      Vec3 flatGlow, float giAmount, const char* name) {
        DragonMesh mesh = meshFromGeo(gb, &stats);
        addMesh(std::move(mesh), owner, kind, local, texScale, flatColor,
                flatRough, flatGlow, giAmount, name);
    };

    // Rest spine (tail -> neck); index 12 is the animated head base placeholder.
    spineRest = {v3(-19.6f, 0.3f, 3.9f), v3(-18.0f, 0.36f, 2.7f),
                 v3(-16.2f, 0.5f, 1.45f), v3(-14.4f, 0.9f, 0.45f),
                 v3(-12.8f, 1.75f, 0.0f), v3(-11.4f, 2.45f, 0.0f),
                 v3(-10.1f, 2.85f, 0.0f), v3(-9.0f, 3.2f, 0.0f),
                 v3(-8.25f, 3.9f, 0.0f), v3(-7.8f, 4.75f, 0.0f),
                 v3(-7.3f, 5.25f, 0.0f), v3(-6.65f, 5.05f, 0.0f),
                 v3(0.0f, 0.0f, 0.0f)};

    // ---- body tube mesh (UV grid; positions/normals updated per frame) ----
    {
        DragonMesh body;
        body.verts.resize((size_t)kRings * (size_t)(kSegs + 1));
        for (int i = 0; i < kRings; ++i) {
            for (int j = 0; j <= kSegs; ++j) {
                labgl::ImmVertex& v = body.verts[(size_t)(i * (kSegs + 1) + j)];
                initVertexCommon(v);
                v.pos[0] = v.pos[1] = v.pos[2] = 0.0f;
                v.pos[3] = 1.0f;
                v.tc[0] = (float)j / (float)kSegs;
                v.tc[1] = (float)i / (float)(kRings - 1);
            }
        }
        for (int i = 0; i < kRings - 1; ++i) {
            for (int j = 0; j < kSegs; ++j) {
                const uint32_t k = (uint32_t)(i * (kSegs + 1) + j);
                body.indices.push_back(k);
                body.indices.push_back(k + (uint32_t)kSegs + 1);
                body.indices.push_back(k + 1);
                body.indices.push_back(k + 1);
                body.indices.push_back(k + (uint32_t)kSegs + 1);
                body.indices.push_back(k + (uint32_t)kSegs + 2);
            }
        }
        body.dynamic = true;
        bodyMeshIndex = (int)meshes.size();
        meshes.push_back(std::move(body));
        DragonDrawItem it;
        it.mesh = bodyMeshIndex;
        it.owner = kOwnerRoot;
        it.kind = kKindBody;
        it.name = "body";
        items.push_back(it);
    }

    // ---- dorsal spikes (58 instances of the cone generator) ----
    {
        GeoBuilder coneGeo;
        coneGeo.cone(0.5f);
        DragonMesh coneMesh = meshFromGeo(coneGeo, &stats);
        coneLocal = coneMesh.verts;
        coneIndices = coneMesh.indices;
        coneVertCount = (int)coneLocal.size();
        DragonMesh spikes;
        spikes.verts.resize((size_t)kSpikes * (size_t)coneVertCount);
        for (int sp = 0; sp < kSpikes; ++sp) {
            const uint32_t base = (uint32_t)(sp * coneVertCount);
            for (uint32_t ci : coneIndices) spikes.indices.push_back(base + ci);
        }
        spikes.dynamic = true;
        spikesMeshIndex = (int)meshes.size();
        meshes.push_back(std::move(spikes));
        DragonDrawItem it;
        it.mesh = spikesMeshIndex;
        it.owner = kOwnerRoot;
        it.kind = kKindHorn;
        it.name = "dorsal_spikes";
        items.push_back(it);
    }

    const Vec3 toothColor{0.7f, 0.63f, 0.5f};
    const Vec3 toothGlow{1.3f, 0.32f, 0.03f};
    const Vec3 tongueColor{0.42f, 0.06f, 0.05f};
    const Vec3 tongueGlow{2.4f, 0.5f, 0.05f};

    // ---- head ----
    {
        const std::vector<Section4> skullS = {
            {-0.16f, 0.25f, 0.25f, -0.2f}, {0.05f, 0.37f, 0.39f, -0.18f},
            {0.28f, 0.45f, 0.45f, -0.14f}, {0.5f, 0.42f, 0.46f, -0.11f},
            {0.68f, 0.33f, 0.33f, -0.09f}, {0.9f, 0.26f, 0.23f, -0.075f},
            {1.15f, 0.23f, 0.2f, -0.07f}, {1.4f, 0.215f, 0.195f, -0.065f},
            {1.6f, 0.2f, 0.2f, -0.06f}, {1.76f, 0.15f, 0.14f, -0.05f},
            {1.86f, 0.07f, 0.06f, -0.035f}, {1.9f, 0.02f, 0.02f, -0.02f}};
        GeoBuilder skin;
        skin.loft(skullS);
        GeoBuilder horn;
        for (float s : {-1.0f, 1.0f}) {
            skin.tube({v3(0.24f, 0.4f, s * 0.31f), v3(0.5f, 0.48f, s * 0.33f),
                       v3(0.76f, 0.34f, s * 0.25f), v3(1.1f, 0.23f, s * 0.17f),
                       v3(1.5f, 0.21f, s * 0.13f)},
                      [](float t) { const float r = 0.09f * (1.0f - t * 0.55f); return V2{r, r}; },
                      12, 8);
            skin.tube({v3(1.55f, 0.2f, s * 0.1f), v3(1.72f, 0.2f, s * 0.11f),
                       v3(1.84f, 0.11f, s * 0.08f)},
                      [](float t) { const float r = 0.055f * (1.0f - t * 0.4f); return V2{r, r}; },
                      6, 7);
            skin.tube({v3(0.0f, 0.02f, s * 0.36f), v3(0.3f, -0.02f, s * 0.43f),
                       v3(0.6f, -0.04f, s * 0.34f)},
                      [](float t) { const float r = 0.13f * (1.0f - std::fabs(t - 0.4f)); return V2{r, r}; },
                      8, 8);
            horn.spike(v3(0.16f, 0.3f, s * 0.24f), v3(-0.75f, 0.74f, s * 0.46f),
                       v3(-1.7f, 0.62f, s * 0.36f), 0.125f, 18, 9);
            horn.spike(v3(0.08f, 0.14f, s * 0.37f), v3(-0.5f, 0.3f, s * 0.62f),
                       v3(-1.1f, 0.14f, s * 0.62f), 0.09f, 14, 8);
            horn.spike(v3(0.04f, -0.06f, s * 0.36f), v3(-0.32f, -0.08f, s * 0.56f),
                       v3(-0.72f, -0.2f, s * 0.56f), 0.07f, 12, 7);
            for (int i = 0; i < 4; ++i) {
                const float fi = (float)i;
                horn.straight(v3(0.3f + fi * 0.13f, 0.44f - fi * 0.03f,
                                 s * (0.3f - fi * 0.02f)),
                              v3(0.16f + fi * 0.12f, 0.66f - fi * 0.07f,
                                 s * (0.42f - fi * 0.03f)),
                              0.045f - fi * 0.005f);
            }
            for (int i = 0; i < 4; ++i) {
                const float fi = (float)i;
                horn.straight(v3(0.1f + fi * 0.16f, -0.1f, s * (0.4f - fi * 0.02f)),
                              v3(-0.1f + fi * 0.15f, -0.26f - fi * 0.01f,
                                 s * (0.58f - fi * 0.04f)), 0.045f);
            }
        }
        for (int i = 0; i < 6; ++i) {
            const float fi = (float)i;
            horn.straight(v3(0.42f - fi * 0.11f, 0.44f - fi * 0.03f, 0.0f),
                          v3(0.24f - fi * 0.13f, 0.7f - fi * 0.05f, 0.0f),
                          0.055f - fi * 0.004f);
        }
        horn.straight(v3(1.62f, 0.2f, 0.0f), v3(1.5f, 0.36f, 0.0f), 0.05f);
        addGeo(skin, kOwnerHead, kKindSkin, identity4(), 1.7f, {}, 0, {}, 0, "head_skin");
        addGeo(horn, kOwnerHead, kKindHorn, identity4(), 1.0f, {}, 0, {}, 0, "head_horns");

        // Eyes (blob local, per-eye model transform).
        {
            GeoBuilder eyeGeo;
            eyeGeo.blob(v3(0, 0, 0), 0.062f, v3(1, 1, 1));
            DragonMesh eyeMesh = meshFromGeo(eyeGeo, &stats);
            const int eyeMeshIndex = (int)meshes.size();
            meshes.push_back(std::move(eyeMesh));
            for (int ei = 0; ei < 2; ++ei) {
                const float s = ei == 0 ? -1.0f : 1.0f;
                const Mat4 local = mul4(
                    translate4(v3(0.6f, 0.27f, s * 0.31f)),
                    mul4(eulerXYZ4(-0.25f * s, (s > 0.0f ? 0.0f : kPi) + 0.35f * s, 0.0f),
                         scale4(v3(1.25f, 0.8f, 0.55f))));
                DragonDrawItem it;
                it.mesh = eyeMeshIndex;
                it.owner = kOwnerHead;
                it.kind = kKindGlowEye;
                it.local = local;
                it.name = s > 0.0f ? "eye_r" : "eye_l";
                items.push_back(it);
            }
        }

        // Upper teeth.
        {
            GeoBuilder teeth;
            for (float s : {-1.0f, 1.0f}) {
                for (int i = 0; i < 12; ++i) {
                    const float x = 0.6f + (float)i * 0.105f;
                    const auto sec = interpSections(skullS, x);
                    const float w = sec[1];
                    const float bot = sec[3];
                    teeth.straight(v3(x, bot + 0.02f, s * w * 0.86f),
                                   v3(x + 0.03f, bot - fang(i), s * w * 0.9f),
                                   0.03f, 5, 6);
                }
            }
            for (float z : {-0.06f, 0.06f}) {
                teeth.straight(v3(1.84f, -0.03f, z), v3(1.87f, -0.15f, z),
                               0.025f, 5, 6);
            }
            addGeo(teeth, kOwnerHead, kKindFlat, identity4(), 1.0f, toothColor,
                   0.32f, toothGlow, 0.6f, "teeth_upper");
        }

        // Jaw (local to jaw node; jaw node transform = head * T(0.14,-0.15,0) * Rz).
        {
            const std::vector<Section4> jawS = {
                {-0.12f, 0.3f, 0.0f, -0.2f}, {0.15f, 0.39f, 0.0f, -0.26f},
                {0.42f, 0.34f, -0.01f, -0.22f}, {0.75f, 0.25f, -0.015f, -0.15f},
                {1.1f, 0.205f, -0.02f, -0.115f}, {1.4f, 0.18f, -0.02f, -0.105f},
                {1.58f, 0.14f, -0.02f, -0.1f}, {1.68f, 0.06f, -0.03f, -0.06f}};
            GeoBuilder jawGeo;
            jawGeo.loft(jawS);
            addGeo(jawGeo, kOwnerJaw, kKindSkin, identity4(), 1.7f, {}, 0, {}, 0,
                   "jaw_bone");
            GeoBuilder teeth;
            for (float s : {-1.0f, 1.0f}) {
                for (int i = 0; i < 11; ++i) {
                    const float x = 0.48f + (float)i * 0.105f;
                    const auto sec = interpSections(jawS, x);
                    const float w = sec[1];
                    teeth.straight(v3(x, -0.03f, s * w * 0.82f),
                                   v3(x + 0.02f, 0.05f + fang(i + 3) * 0.8f,
                                      s * w * 0.86f), 0.027f, 5, 6);
                }
            }
            addGeo(teeth, kOwnerJaw, kKindFlat, identity4(), 1.0f, toothColor,
                   0.32f, toothGlow, 0.6f, "teeth_lower");
            GeoBuilder chin;
            for (int i = 0; i < 5; ++i) {
                const float fi = (float)i;
                chin.straight(v3(1.45f - fi * 0.24f, -0.11f - fi * 0.02f, 0.0f),
                              v3(1.28f - fi * 0.25f, -0.3f - fi * 0.03f, 0.0f),
                              0.045f);
            }
            addGeo(chin, kOwnerJaw, kKindHorn, identity4(), 1.0f, {}, 0, {}, 0,
                   "chin_spikes");
            GeoBuilder tongue;
            tongue.tube({v3(0.25f, -0.03f, 0.0f), v3(0.7f, 0.0f, 0.0f),
                         v3(1.1f, 0.02f, 0.0f), v3(1.42f, 0.07f, 0.0f)},
                        [](float t) {
                            return V2{0.13f * (1.0f - t * 0.8f),
                                      0.035f * (1.0f - t * 0.5f)};
                        }, 12, 10);
            addGeo(tongue, kOwnerJaw, kKindFlat, identity4(), 1.0f, tongueColor,
                   0.3f, tongueGlow, 0.3f, "tongue");
        }

        // Gullet ember.
        {
            GeoBuilder gullet;
            gullet.blob(v3(0, 0, 0), 1.0f, v3(1, 1, 1), 14, 10);
            DragonMesh mesh = meshFromGeo(gullet, &stats);
            const int mi = (int)meshes.size();
            meshes.push_back(std::move(mesh));
            DragonDrawItem it;
            it.mesh = mi;
            it.owner = kOwnerHead;
            it.kind = kKindGlowGullet;
            it.local = mul4(translate4(v3(0.5f, -0.13f, 0.0f)),
                            scale4(v3(0.5f, 0.1f, 0.24f)));
            it.name = "gullet";
            items.push_back(it);
        }
    }

    // ---- legs ----
    {
        GeoBuilder skin;
        GeoBuilder claws;
        for (float s : {-1.0f, 1.0f}) {
            const Vec3 hip = v3(-11.4f, 2.35f, s * 0.95f);
            const Vec3 knee = v3(-10.1f, 1.35f, s * 1.62f);
            const Vec3 ankle = v3(-11.3f, 0.8f, s * 1.7f);
            const Vec3 foot = v3(-10.6f, 0.18f, s * 1.75f);
            skin.blob(v3(-11.45f, 2.3f, s * 0.95f), 1.0f, v3(1.2f, 1.05f, 0.66f));
            skin.tube({hip, vadd(vlerp(hip, knee, 0.5f), v3(0.12f, 0.1f, s * 0.08f)), knee},
                      [](float t) {
                          return V2{0.64f - t * 0.28f, 0.92f - t * 0.46f};
                      }, 14, 12);
            skin.tube({knee, vadd(vlerp(knee, ankle, 0.45f), v3(-0.14f, 0.02f, 0.0f)), ankle},
                      [](float t) {
                          return V2{0.32f - t * 0.11f,
                                    0.46f - 0.22f * t + 0.12f * std::sin(t * kPi)};
                      }, 12, 10);
            skin.tube({ankle, vadd(vlerp(ankle, foot, 0.5f), v3(0.06f, 0.04f, 0.0f)), foot},
                      [](float t) { const float r = 0.23f - t * 0.04f; return V2{r, r}; },
                      10, 9);
            skin.blob(foot, 0.25f, v3(1.3f, 0.7f, 1.2f));
            claws.straight(vadd(knee, v3(0.28f, 0.1f, 0.0f)),
                           vadd(knee, v3(0.62f, 0.34f, 0.0f)), 0.08f);
            const float toes[4][2] = {{-0.5f, 0.82f}, {0.0f, 0.95f},
                                      {0.5f, 0.82f}, {kPi, 0.5f}};
            for (int ti = 0; ti < 4; ++ti) {
                const float ang = toes[ti][0];
                const float length = toes[ti][1];
                const Vec3 d = v3(std::cos(ang), 0.0f, std::sin(ang) * s);
                Vec3 tip = vadd(foot, vmul(d, length));
                tip.y = 0.09f;
                Vec3 mid = vadd(foot, vmul(d, length * 0.5f));
                mid.y = 0.2f;
                skin.tube({foot, mid, tip}, [](float t) {
                    const float r = 0.135f - t * 0.045f;
                    return V2{r, r};
                }, 8, 8);
                Vec3 c1 = vadd(tip, vmul(d, 0.2f));
                c1.y = 0.17f;
                Vec3 c2 = vadd(tip, vmul(d, 0.42f));
                c2.y = 0.0f;
                claws.spike(vadd(tip, v3(0.0f, 0.03f, 0.0f)), c1, c2, 0.09f, 8, 7);
            }
        }
        addGeo(skin, kOwnerRoot, kKindSkin, identity4(), 0.85f, {}, 0, {}, 0,
               "legs_skin");
        addGeo(claws, kOwnerRoot, kKindHorn, identity4(), 1.0f, {}, 0, {}, 0,
               "leg_claws");
    }

    // ---- wings ----
    auto panel = [](GeoBuilder& geo, const Vec3& apex, const Vec3& a, const Vec3& b,
                    float scallop, float u0, float u1) {
        const int N = 16, M = 10;
        std::vector<Vec3> v;
        std::vector<V2> uv;
        std::vector<uint32_t> idx;
        const Vec3 mid = vlerp(a, b, 0.5f);
        for (int i = 0; i <= N; ++i) {
            const float st = (float)i / (float)N;
            const Vec3 edge = vadd(vlerp(a, b, st),
                                   vmul(vsub(apex, mid), scallop * std::sin(kPi * st)));
            for (int j = 0; j <= M; ++j) {
                Vec3 p = vlerp(apex, edge, (float)j / (float)M);
                p.x -= std::sin(kPi * st) * std::sin(kPi * (float)j / (float)M) * 0.3f;
                v.push_back(p);
                uv.push_back(v2(u0 + (u1 - u0) * st, (float)j / (float)M));
                if (i < N && j < M) {
                    const uint32_t k = (uint32_t)(i * (M + 1) + j);
                    idx.push_back(k);
                    idx.push_back(k + (uint32_t)M + 1);
                    idx.push_back(k + 1);
                    idx.push_back(k + 1);
                    idx.push_back(k + (uint32_t)M + 1);
                    idx.push_back(k + (uint32_t)M + 2);
                }
            }
        }
        geo.add(std::move(v), std::move(uv), std::move(idx), false);
    };

    for (int wi = 0; wi < 2; ++wi) {
        const float s = wi == 0 ? 1.0f : -1.0f; // right (z+), left (z-)
        const Vec3 E = v3(-1.7f, 2.5f, s * 2.0f);
        const Vec3 W = v3(0.6f, 5.0f, s * 3.7f);
        const Vec3 F[5] = {
            vadd(W, v3(1.5f, 0.9f, s * 0.7f)),
            vadd(W, v3(0.6f, 3.9f, s * 3.4f)),
            vadd(W, v3(-2.7f, 2.9f, s * 5.0f)),
            vadd(W, v3(-5.4f, -0.1f, s * 4.6f)),
            vadd(W, v3(-6.2f, -3.9f, s * 1.9f))};
        const Vec3 A = v3(-3.3f, -1.1f, s * 0.1f);
        const Vec3 zero{0, 0, 0};

        GeoBuilder bones;
        GeoBuilder horn;
        bones.blob(v3(-0.1f, 0.0f, -s * 0.12f), 0.6f, v3(1.35f, 1.1f, 0.5f));
        bones.tube({zero, vadd(vmul(E, 0.5f), v3(0.0f, 0.2f, 0.0f)), E},
                   [](float t) {
                       return V2{0.3f - t * 0.12f, 0.42f - t * 0.2f};
                   }, 12, 10);
        bones.blob(E, 0.24f, v3(1, 1, 1));
        bones.tube({E, vadd(vlerp(E, W, 0.5f), v3(-0.15f, 0.0f, 0.0f)), W},
                   [](float t) {
                       const float r = 0.2f - t * 0.07f + 0.04f * std::sin(t * kPi);
                       return V2{r, r};
                   }, 12, 9);
        bones.blob(W, 0.2f, v3(1.1f, 1.0f, 1.0f));
        for (int i = 1; i < 5; ++i) {
            const Vec3 mid = vadd(vlerp(W, F[i], 0.5f), v3(0.0f, 0.3f, 0.0f));
            const std::vector<Vec3> finger = {W, mid, F[i]};
            bones.tube(finger, [](float t) {
                const float r = 0.085f * (1.0f - t * 0.8f) + 0.012f;
                return V2{r, r};
            }, 18, 7);
            const auto segs = catmullSegments(finger);
            for (float k : {0.36f, 0.7f}) {
                bones.blob(catmullPoint(segs, k),
                           0.085f * (1.0f - k * 0.6f) + 0.02f, v3(1, 1, 1));
            }
            const Vec3 dir = vnorm(vsub(F[i], mid));
            horn.spike(F[i],
                       vadd(vadd(F[i], vmul(dir, 0.25f)), v3(0.0f, -0.06f, 0.0f)),
                       vadd(vadd(F[i], vmul(dir, 0.45f)), v3(0.0f, -0.26f, 0.0f)),
                       0.05f, 8, 6);
        }
        bones.tube({W, vlerp(W, F[0], 0.6f), F[0]}, [](float t) {
            const float r = 0.1f * (1.0f - t * 0.6f) + 0.01f;
            return V2{r, r};
        }, 8, 7);
        horn.spike(F[0], vadd(F[0], v3(0.4f, 0.05f, s * 0.05f)),
                   vadd(F[0], v3(0.62f, -0.36f, s * 0.05f)), 0.1f, 10, 8);

        GeoBuilder membrane;
        panel(membrane, W, F[1], F[2], 0.34f, 0.0f, 0.2f);
        panel(membrane, W, F[2], F[3], 0.34f, 0.2f, 0.4f);
        panel(membrane, W, F[3], F[4], 0.34f, 0.4f, 0.6f);
        panel(membrane, W, F[4], A, 0.26f, 0.6f, 0.8f);
        panel(membrane, A, W, E, 0.0f, 0.8f, 0.9f);
        panel(membrane, A, E, zero, 0.0f, 0.9f, 1.0f);

        const int owner = wi == 0 ? kOwnerWingR : kOwnerWingL;
        const char* suffix = wi == 0 ? "r" : "l";
        addGeo(bones, owner, kKindSkin, identity4(), 0.85f, {}, 0, {}, 0,
               wi == 0 ? "wing_r_bones" : "wing_l_bones");
        addGeo(horn, owner, kKindHorn, identity4(), 1.0f, {}, 0, {}, 0,
               wi == 0 ? "wing_r_claws" : "wing_l_claws");
        addGeo(membrane, owner, kKindWing, identity4(), 1.0f, {}, 0, {}, 0,
               wi == 0 ? "wing_r_membrane" : "wing_l_membrane");
        (void)suffix;
    }

    stats.drawItems = (int)items.size();
    stats.meshes = (int)meshes.size();
}

void Dragon::Impl::finalizeStats()
{
    int totalVerts = 0;
    int totalTris = 0;
    float mn[3] = {1.0e30f, 1.0e30f, 1.0e30f};
    float mx[3] = {-1.0e30f, -1.0e30f, -1.0e30f};
    bool finite = true, uvFinite = true, indicesValid = true, normalsUnit = true;
    for (const auto& m : meshes) {
        totalVerts += (int)m.verts.size();
        if (m.indices.size() % 3 != 0) indicesValid = false;
        totalTris += (int)(m.indices.size() / 3);
        for (uint32_t i : m.indices) {
            if ((size_t)i >= m.verts.size()) { indicesValid = false; break; }
        }
        for (const auto& v : m.verts) {
            const float p[3] = {v.pos[0], v.pos[1], v.pos[2]};
            const float n[3] = {v.normal[0], v.normal[1], v.normal[2]};
            for (int k = 0; k < 3; ++k) {
                if (!std::isfinite(p[k]) || !std::isfinite(n[k])) finite = false;
                if (!std::isfinite(v.tc[0]) || !std::isfinite(v.tc[1])) uvFinite = false;
                mn[k] = std::min(mn[k], p[k]);
                mx[k] = std::max(mx[k], p[k]);
            }
            const float nl = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
            if (!(std::fabs(nl - 1.0f) <= 0.05f)) normalsUnit = false;
        }
    }
    stats.vertices = totalVerts;
    stats.triangles = totalTris;
    stats.drawItems = (int)items.size();
    stats.meshes = (int)meshes.size();
    stats.dorsalSpikes = kSpikes;
    stats.wings = 2;
    stats.eyes = 2;
    stats.finite = finite;
    stats.uvFinite = uvFinite;
    stats.indicesValid = indicesValid;
    stats.normalsUnit = normalsUnit;
    for (int k = 0; k < 3; ++k) {
        stats.minBounds[k] = mn[k];
        stats.maxBounds[k] = mx[k];
    }
    stats.valid = finite && uvFinite && indicesValid && normalsUnit &&
                  stats.outwardBad == 0 && stats.drawItems > 0;
}

// ---------------------------------------------------------------------------
// Dragon public API
// ---------------------------------------------------------------------------

Dragon::Dragon() = default;
Dragon::~Dragon() = default;

bool Dragon::init(std::string* error)
{
    shutdown();
    if (!impl_) impl_ = std::make_unique<Impl>();
    impl_->cpuReady = false;
    impl_->stats = DragonGeometryStats{};
    impl_->recoil = 0.0;
    impl_->buildGeometry();
    impl_->recoil = 0.0;
    update(0.0f, 0.0, 0.0f);
    impl_->finalizeStats();
    if (!impl_->stats.valid) {
        if (error) *error = "dragon geometry validation failed";
        return false;
    }
    if (!impl_->createGpuResources(error)) {
        return false;
    }
    impl_->cpuReady = true;
    if (error) error->clear();
    return true;
}

void Dragon::shutdown()
{
    if (!impl_) return;
    impl_->shutdownGpu();
    impl_->meshes.clear();
    impl_->items.clear();
    impl_->cpuReady = false;
}

bool Dragon::ready() const
{
    return impl_ && impl_->cpuReady;
}

void Dragon::update(float dt, double time, float fire)
{
    if (!impl_) return;
    Impl& x = *impl_;
    x.recoil += ((double)fire - x.recoil) * std::min(1.0, (double)std::max(0.0f, dt) * 3.0);
    DragonPose p;
    evaluatePose(time, fire, x.recoil, &p);
    x.lastPose = p;
    x.breath = p.breath;

    const float rec = p.recoil;
    for (int i = 0; i < 12; ++i) {
        const Vec3 r = x.spineRest[(size_t)i];
        const float fi = (float)i;
        const float tail = std::max(0.0f, 1.0f - fi / 4.5f);
        const float neck = std::max(0.0f, (fi - 7.0f) / 4.0f);
        const float t = (float)time;
        x.spine[(size_t)i] = v3(
            r.x - neck * rec * 0.1f,
            r.y + neck * std::sin(t * 0.9f - fi * 0.5f) * 0.05f +
                tail * std::sin(t * 0.8f + fi) * 0.05f,
            r.z + tail * std::sin(t * 0.6f + fi * 0.9f) * 0.5f +
                neck * std::sin(t * 0.53f + 1.0f) * 0.06f);
    }
    x.spine[12] = vadd(p.headBase, vmul(p.headDir, 0.04f));
    x.spine[11] = vadd(vsub(p.headBase, vmul(p.headDir, 0.78f)),
                       vmul(p.headUp, 0.24f));
    x.sampleSpine();

    x.headModel = basisCols4(p.headDir, p.headUp, p.headSide, p.headBase);
    x.jawModel = mul4(x.headModel,
                      mul4(translate4(v3(0.14f, -0.15f, 0.0f)),
                           rotZ4(p.jawAngle)));
    x.wingModel[0] = mul4(translate4(x.wingPos[0]),
                          eulerXYZ4(p.flap, -p.recoil * 0.06f, 0.0f));
    x.wingModel[1] = mul4(translate4(x.wingPos[1]),
                          eulerXYZ4(-p.flap, p.recoil * 0.06f, 0.0f));
    x.updateDynamicGeometry();
}

void Dragon::resetAnimation()
{
    if (!impl_) return;
    impl_->recoil = 0.0;
    update(0.0f, 0.0, 0.0f);
}

const Vec3& Dragon::mouthPosition() const
{
    static const Vec3 fallback{};
    return impl_ ? impl_->lastPose.mouth : fallback;
}

const Vec3& Dragon::jetDirection() const
{
    static const Vec3 fallback{};
    return impl_ ? impl_->lastPose.jetDir : fallback;
}

const DragonPose& Dragon::pose() const
{
    static const DragonPose fallback{};
    return impl_ ? impl_->lastPose : fallback;
}

const Vec3& Dragon::spineSample(int index) const
{
    static const Vec3 fallback{};
    if (!impl_ || index < 0 || index >= kSpineN) return fallback;
    return impl_->samples[(size_t)index];
}

int Dragon::spineSampleCount() const
{
    return kSpineN;
}

bool Dragon::renderEnabled() const
{
    return impl_ && impl_->renderEnabled;
}

void Dragon::draw(const Config& cfg, FireSim& sim, const NoiseLut& noise,
                  Assets& assets, const float cameraEye[3], double simTime,
                  const ShadowBinding& shadow, const ScenePointLights& lights,
                  const PointShadowBinding& pointShadow)
{
    if (!impl_) return;
    Impl& x = *impl_;
    if (!x.renderEnabled || !x.uniformsInit || !x.shader) return;
    x.ensureTextures(assets);
    x.uploadDynamicBuffers();

    const GLuint white = x.whiteTex;
    const GLuint scales = x.scalesTex ? x.scalesTex : white;
    const GLuint belly = x.bellyTex ? x.bellyTex : white;
    const GLuint wingTex = x.wingTex ? x.wingTex : white;
    const GLuint nearLight = sim.light(0).valid() ? sim.light(0).texture : white;
    const GLuint farLight = sim.lightFar(0).valid() ? sim.lightFar(0).texture : white;
    const GLuint noiseTex = noise.noise.valid() ? noise.noise.texture : white;
    const GLuint lutTex = noise.lut.valid() ? noise.lut.texture : white;
    const GLuint visTex = sim.vis(0).valid() ? sim.vis(0).texture : white;
    const WorldConstants& wc = worldConstants();
    const float moonColor[3] = {0.6157f * (2.2f / kPi),
                                0.7059f * (2.2f / kPi),
                                1.0f * (2.2f / kPi)};
    const float studio = cfg.opts.studio ? 1.0f : 0.0f;

    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glDepthMask(GL_TRUE);
    lglUseShader(x.shader);

    setF4(x.shader, "u_flag", cfg.env.giGain, cfg.env.rtStrength,
          (float)simTime, x.lastPose.fireBreath);
    setF4(x.shader, "u_moonDir", wc.moonDir.x, wc.moonDir.y, wc.moonDir.z, 0.0f);
    setF4(x.shader, "u_moonColor", moonColor[0], moonColor[1], moonColor[2], 0.0f);
    setF4(x.shader, "u_cameraPos", cameraEye[0], cameraEye[1], cameraEye[2], 1.0f);
    setS(x.shader, "scales_tex", GL_SAMPLER_2D, scales);
    setS(x.shader, "belly_tex", GL_SAMPLER_2D, belly);
    setS(x.shader, "wing_tex", GL_SAMPLER_2D, wingTex);
    setS(x.shader, "fire_light_near", GL_SAMPLER_3D, nearLight);
    setS(x.shader, "fire_light_far", GL_SAMPLER_3D, farLight);
    setS(x.shader, "fire_noise", GL_SAMPLER_3D, noiseTex);
    setS(x.shader, "fire_lut", GL_SAMPLER_3D, lutTex);
    setS(x.shader, "fire_light_vis", GL_SAMPLER_3D, visTex);
    {
        Mat4 lightVP;
        std::memcpy(lightVP.m, shadow.lightVP, sizeof(lightVP.m));
        float sp[4] = {shadow.params[0], shadow.params[1], shadow.params[2],
                       shadow.params[3]};
        const GLuint shadowTex = (shadow.texture && shadow.params[2] > 0.5f)
                                     ? shadow.texture : white;
        if (shadowTex == white) sp[2] = 0.0f;
        setM4(x.shader, "u_lightVP", lightVP);
        setF4(x.shader, "u_shadowParams", sp[0], sp[1], sp[2], sp[3]);
        setS(x.shader, "shadow_map", GL_SAMPLER_2D, shadowTex);
    }
    {
        const GLuint pointShadowTex =
            (pointShadow.texture && pointShadow.meta[3] > 0.5f) ? pointShadow.texture : white;
        const float pmeta[4] = {
            pointShadow.meta[0], pointShadow.meta[1], pointShadow.meta[2],
            pointShadowTex == white ? 0.0f : 1.0f};
        const ScenePointLight& il = lights.impact;
        const ScenePointLight& jl = lights.jet;
        setF4(x.shader, "u_impactPosRange", il.position.x, il.position.y,
              il.position.z, il.range);
        setF4(x.shader, "u_impactColorEnergy", il.color.x * il.energy,
              il.color.y * il.energy, il.color.z * il.energy, 0.0f);
        setF4(x.shader, "u_impactParams", il.attenuation, il.specular,
              il.shadowBias, il.shadow ? 1.0f : 0.0f);
        setF4(x.shader, "u_jetPosRange", jl.position.x, jl.position.y,
              jl.position.z, jl.range);
        setF4(x.shader, "u_jetColorEnergy", jl.color.x * jl.energy,
              jl.color.y * jl.energy, jl.color.z * jl.energy, 0.0f);
        setF4(x.shader, "u_jetParams", jl.attenuation, jl.specular, 0.0f, 0.0f);
        setF4(x.shader, "u_pointShadowMeta", pmeta[0], pmeta[1], pmeta[2], pmeta[3]);
        setS(x.shader, "point_shadow_map", GL_SAMPLER_2D, pointShadowTex);
    }

    for (const auto& item : x.items) {
        if (item.mesh < 0 || item.mesh >= (int)x.meshes.size()) continue;
        const DragonMesh& m = x.meshes[(size_t)item.mesh];
        if (!m.vbo || !m.ibo || m.indices.empty()) continue;
        Mat4 model = item.local;
        switch (item.owner) {
            case kOwnerHead: model = mul4(x.headModel, item.local); break;
            case kOwnerJaw: model = mul4(x.jawModel, item.local); break;
            case kOwnerWingR: model = mul4(x.wingModel[0], item.local); break;
            case kOwnerWingL: model = mul4(x.wingModel[1], item.local); break;
            default: break;
        }
        setM4(x.shader, "u_model", model);
        setF4(x.shader, "u_params", (float)item.kind, item.texScale, x.breath,
              studio);
        setF4(x.shader, "u_flatParams", item.flatRough, item.giAmount, 0.0f, 0.0f);
        setF4(x.shader, "u_flatColor", item.flatColor.x, item.flatColor.y,
              item.flatColor.z, 0.0f);
        setF4(x.shader, "u_flatGlow", item.flatGlow.x, item.flatGlow.y,
              item.flatGlow.z, 0.0f);

        glBindBuffer(GL_ARRAY_BUFFER, m.vbo);
        glEnableClientState(GL_VERTEX_ARRAY);
        glEnableClientState(GL_TEXTURE_COORD_ARRAY);
        glEnableClientState(GL_NORMAL_ARRAY);
        glVertexPointer(4, GL_FLOAT, (GLsizei)sizeof(labgl::ImmVertex),
                        (const void*)offsetof(labgl::ImmVertex, pos));
        glTexCoordPointer(2, GL_FLOAT, (GLsizei)sizeof(labgl::ImmVertex),
                          (const void*)offsetof(labgl::ImmVertex, tc));
        glNormalPointer(GL_FLOAT, (GLsizei)sizeof(labgl::ImmVertex),
                        (const void*)offsetof(labgl::ImmVertex, normal));
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m.ibo);
        glDrawElements(GL_TRIANGLES, (GLsizei)m.indices.size(), GL_UNSIGNED_INT,
                       (const void*)0);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
        glDisableClientState(GL_VERTEX_ARRAY);
        glDisableClientState(GL_TEXTURE_COORD_ARRAY);
        glDisableClientState(GL_NORMAL_ARRAY);
        ++x.drawCalls;
        x.totalVerticesDrawn += (int)m.verts.size();
    }
    lglUseShader(0);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
}

void Dragon::drawShadow(GLuint shadowShader)
{
    if (!impl_) return;
    Impl& x = *impl_;
    if (!x.renderEnabled || !shadowShader) return;
    x.uploadDynamicBuffers();
    for (const auto& item : x.items) {
        if (item.mesh < 0 || item.mesh >= (int)x.meshes.size()) continue;
        const DragonMesh& m = x.meshes[(size_t)item.mesh];
        if (!m.vbo || !m.ibo || m.indices.empty()) continue;
        Mat4 model = item.local;
        switch (item.owner) {
            case kOwnerHead: model = mul4(x.headModel, item.local); break;
            case kOwnerJaw: model = mul4(x.jawModel, item.local); break;
            case kOwnerWingR: model = mul4(x.wingModel[0], item.local); break;
            case kOwnerWingL: model = mul4(x.wingModel[1], item.local); break;
            default: break;
        }
        setM4(shadowShader, "u_model", model);
        glBindBuffer(GL_ARRAY_BUFFER, m.vbo);
        glEnableClientState(GL_VERTEX_ARRAY);
        glVertexPointer(4, GL_FLOAT, (GLsizei)sizeof(labgl::ImmVertex),
                        (const void*)offsetof(labgl::ImmVertex, pos));
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m.ibo);
        glDrawElements(GL_TRIANGLES, (GLsizei)m.indices.size(), GL_UNSIGNED_INT,
                       (const void*)0);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
        glDisableClientState(GL_VERTEX_ARRAY);
    }
    glDepthMask(GL_TRUE);
}

bool Dragon::probeGeometry(DragonGeometryStats* out, std::string* error) const
{
    if (!out) return false;
    if (!impl_ || !impl_->cpuReady) {
        if (error) *error = "dragon not initialized";
        return false;
    }
    *out = impl_->stats;
    if (error) error->clear();
    return out->valid;
}

bool Dragon::probeRender(DragonRenderProbe* out, std::string* error) const
{
    if (!out) return false;
    *out = DragonRenderProbe{};
    if (!impl_) return false;
    out->ready = impl_->cpuReady;
    out->renderEnabled = impl_->renderEnabled;
    out->shader = impl_->shader != 0;
    out->texturesLoaded = impl_->texturesLoaded;
    out->drawCalls = (int)impl_->drawCalls;
    out->totalDrawItems = (int)impl_->items.size();
    out->totalVerticesDrawn = impl_->totalVerticesDrawn;
    out->mapUpdateOk = impl_->mapUpdateOk;
    if (error) error->clear();
    return true;
}

} // namespace labfire

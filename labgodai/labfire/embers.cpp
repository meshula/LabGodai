#include "embers.h"

#include "burnable.h"
#include "labfire_sim_msl_embedded.h"
#include "noise_lut.h"
#include "sim.h"

#include <labgl/labgl_buffer.h>
#include <labgl/labgl_mesh.h>
#include <labgl/labgl_dispatch.h>
#include <labgl/labgl_redefine.h>
#include <labgl/gl.h>
#include <labgl/labgl_pipeline.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>

namespace labfire {

namespace {

void setF4(GLuint sh, const char* name, float x, float y, float z, float w)
{
    const float v[4] = {x, y, z, w};
    lglShaderUniform(sh, name, GL_FLOAT_VEC4, v);
}

uint64_t embersFnv1a64(const void* data, size_t bytes, uint64_t h)
{
    const uint8_t* p = (const uint8_t*)data;
    for (size_t i = 0; i < bytes; ++i) {
        h ^= (uint64_t)p[i];
        h *= 1099511628211ull;
    }
    return h;
}

} // namespace

uint32_t Embers::pcg(uint32_t v)
{
    const uint32_t state = v * 747796405u + 2891336453u;
    const uint32_t word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}

bool Embers::init(GpuContext& gpu, const Config& cfg, std::string* error)
{
    destroy(gpu);
    if (!gpu.computeAvailable()) {
        if (error) *error = "embers require a compute backend";
        return false;
    }
    gpu_ = &gpu;

    // Compute kernel: particle step (port of embers.gdshader).
    {
        KernelSpec spec;
        spec.name = "labfire_embers_step";
        spec.msl = sim_msl::kEmbersStepMsl;
        spec.paramBlockBytes = (int)sizeof(EmbersBlock);
        spec.bindings = {requireSsbo(1), requireSampler(2, 2),
                         requireSampler(3, 3), requireSampler(4, 4)};
        std::string e;
        stepKernel_ = gpu.createKernel(spec, &e);
        if (!stepKernel_.valid()) {
            if (error) *error = "embers step kernel: " +
                                (e.empty() ? stepKernel_.lastError : e);
            destroy(gpu);
            return false;
        }
        gpu.setThreadgroup(stepKernel_, 64, 1, 1);
    }

    // Draw shader: instanced billboard (port of ember_draw.gdshader).
    drawShader_ = lglDefineShader("labfire_embers_draw", nullptr, nullptr,
                                  sim_msl::kEmbersDrawMsl, nullptr);
    if (!drawShader_ || !lglWaitShader(drawShader_)) {
        if (error) *error = "embers draw shader compile/link failed";
        destroy(gpu);
        return false;
    }
    // Uniform order must match EmbersDrawUniforms (u_camRight, u_camUp).
    setF4(drawShader_, "u_camRight", 1.0f, 0.0f, 0.0f, 0.0f);
    setF4(drawShader_, "u_camUp", 0.0f, 1.0f, 0.0f, 0.0f);
    uniformsInit_ = true;

    // Unit billboard quad (LabGL ImmVertex layout; pos/tc used by the shader).
    {
        labgl::ImmVertex q[4];
        std::memset(q, 0, sizeof(q));
        const float xy[4][2] = {{-0.5f, -0.5f}, {0.5f, -0.5f},
                                {0.5f, 0.5f}, {-0.5f, 0.5f}};
        const float uv[4][2] = {{0.0f, 0.0f}, {1.0f, 0.0f},
                                {1.0f, 1.0f}, {0.0f, 1.0f}};
        for (int i = 0; i < 4; ++i) {
            q[i].pos[0] = xy[i][0];
            q[i].pos[1] = xy[i][1];
            q[i].pos[2] = 0.0f;
            q[i].pos[3] = 1.0f;
            q[i].tc[0] = uv[i][0];
            q[i].tc[1] = uv[i][1];
            q[i].color[3] = 1.0f;
        }
        const uint32_t idx[6] = {0, 1, 2, 0, 2, 3};
        std::string e;
        quadVbo_ = gpu.createBuffer("embers_quad_vb", sizeof(q),
                                    LGL_BUFFER_VERTEX | LGL_BUFFER_MAP_WRITE, &e);
        if (!quadVbo_.valid() || !gpu.updateBuffer(quadVbo_, q, sizeof(q), 0, &e)) {
            if (error) *error = "embers quad vertex buffer: " + e;
            destroy(gpu);
            return false;
        }
        quadIbo_ = gpu.createBuffer("embers_quad_ib", sizeof(idx),
                                    LGL_BUFFER_INDEX | LGL_BUFFER_MAP_WRITE, &e);
        if (!quadIbo_.valid() || !gpu.updateBuffer(quadIbo_, idx, sizeof(idx), 0, &e)) {
            if (error) *error = "embers quad index buffer: " + e;
            destroy(gpu);
            return false;
        }
    }

    // Instance-transform handle: its buffer is re-pointed at the particle
    // state SSBO, so glInstancedDrawElements binds the particles at buffer(1).
    instHandle_ = glGenInstanceTransforms(1);
    if (!instHandle_) {
        if (error) *error = "embers instance transform handle allocation failed";
        destroy(gpu);
        return false;
    }

    if (!syncCount(gpu, cfg.preset.embers, cfg.env.emitterVolume, error)) {
        destroy(gpu);
        return false;
    }
    seed_ = 0;
    updates_ = 0;
    ready_ = true;
    if (error) error->clear();
    return true;
}

void Embers::destroy(GpuContext& gpu)
{
    if (instHandle_) {
        glDeleteInstanceTransforms(1, &instHandle_);
        instHandle_ = 0;
    }
    if (stepKernel_.valid()) gpu.destroyKernel(stepKernel_);
    if (drawShader_) {
        lglUseShader(0);
        lglDeleteShader(drawShader_);
        drawShader_ = 0;
    }
    if (stateBuf_.valid()) gpu.destroyBuffer(stateBuf_);
    if (quadVbo_.valid()) gpu.destroyBuffer(quadVbo_);
    if (quadIbo_.valid()) gpu.destroyBuffer(quadIbo_);
    capacity_ = 0;
    activeCount_ = 0;
    baseEmbers_ = -1;
    emitterVolume_ = kDefaultVolume;
    seed_ = 0;
    updates_ = 0;
    uniformsInit_ = false;
    ready_ = false;
    gpu_ = nullptr;
}

bool Embers::syncCount(GpuContext& gpu, int baseEmbers, float emitterVolume,
                       std::string* error)
{
    const float v = std::clamp(emitterVolume, kMinVolume, kMaxVolume);
    const int base = std::max(0, baseEmbers);
    const int count = std::max(0, (int)std::lround((double)base * (double)v));
    const int cap = std::max(1, (int)std::lround((double)base * (double)kMaxVolume));
    bool needReset = false;
    if (base != baseEmbers_ || cap != capacity_ || !stateBuf_.valid()) {
        if (stateBuf_.valid()) gpu.destroyBuffer(stateBuf_);
        std::string e;
        stateBuf_ = gpu.createBuffer("embers_state",
                                     (size_t)cap * sizeof(EmberParticle),
                                     GpuContext::kDefaultBufferUsage | LGL_BUFFER_VERTEX,
                                     &e);
        if (!stateBuf_.valid()) {
            if (error) *error = "embers state buffer: " + e;
            capacity_ = 0;
            baseEmbers_ = -1;
            return false;
        }
        capacity_ = cap;
        baseEmbers_ = base;
        if (instHandle_) lglInstanceTransformsBuffer(instHandle_, stateBuf_.handle);
        needReset = true;
    }
    if (count != activeCount_ || v != emitterVolume_) {
        activeCount_ = count;
        emitterVolume_ = v;
        needReset = true;
    }
    if (needReset && !resetState(gpu, error)) return false;
    if (error) error->clear();
    return true;
}

bool Embers::resetState(GpuContext& gpu, std::string* error)
{
    if (!stateBuf_.valid() || capacity_ <= 0) {
        if (error) *error = "embers resetState: no state buffer";
        return false;
    }
    std::vector<EmberParticle> p((size_t)capacity_);
    for (int i = 0; i < capacity_; ++i) {
        EmberParticle& e = p[(size_t)i];
        e.pos[0] = 0.0f; e.pos[1] = -100.0f; e.pos[2] = 0.0f;
        e.life = 0.0f;
        e.vel[0] = e.vel[1] = e.vel[2] = 0.0f;
        e.total = 1.0f;
        e.sizeRnd = (float)pcg((uint32_t)i + 7u) / 4294967295.0f;
        e.pad[0] = e.pad[1] = e.pad[2] = 0.0f;
    }
    const size_t bytes = p.size() * sizeof(EmberParticle);
    if (!gpu.updateBuffer(stateBuf_, p.data(), bytes, 0, error)) return false;
    if (error) error->clear();
    return true;
}

bool Embers::update(GpuContext& gpu, const Config& cfg, FireSim& sim,
                    NoiseLut& noise, const Burnable* body, float simDt,
                    float fire, float impact, const Vec3& mouth,
                    const Vec3& jetDir, float jetSpeed, std::string* error)
{
    if (!ready_ || !stateBuf_.valid()) {
        if (error) error->clear();
        return true;
    }
    if (!syncCount(gpu, cfg.preset.embers, cfg.env.emitterVolume, error)) return false;

    // Deterministic frame seed advances once per update call, even at dt 0.
    seed_ = (seed_ + 7919u) % 1000003u;

    const WorldConstants& wc = worldConstants();
    Vec3 rockCenter = body ? body->obstacleCenter() : wc.rockCenter;
    float rockRadius = body ? std::max(0.25f, body->obstacleRadius()) : wc.rockRadius;
    Vec3 bodyExtent = body ? body->extent() : Vec3{wc.rockRadius, wc.rockRadius, wc.rockRadius};
    const bool bodyDone = body && body->done();
    if (bodyDone) {
        rockRadius = 1.4f;
        bodyExtent = Vec3{1.4f, 1.4f, 1.4f};
    }
    Vec3 bodyMin = body ? body->volumeMin() : Vec3{0.0f, 0.0f, 0.0f};
    Vec3 bodySize = body ? body->volumeSize() : Vec3{1.0f, 1.0f, 1.0f};
    const BurnableMaterial* mat = body ? body->bodyMaterial() : nullptr;
    const float glowEmbers = mat ? mat->glowEmbers : 1.0f;
    const float solidMargin = mat ? mat->solidMargin : 0.0f;
    const float emberBounce = mat ? mat->emberBounce : 0.25f;
    const float emberFriction = mat ? mat->emberFriction : 0.5f;
    const float glow = body ? std::min(1.5f, body->glow() * 2.0f * glowEmbers) : 0.0f;
    const bool bodyActive = body && body->active() && !body->done();
    // Reference embers.gd passes impact = 0 once the body is done (no impact
    // sparks from a target that already melted/burned away). With no body
    // (--no-rock isolation) impact is left untouched, matching the documented
    // isolation behavior.
    const float emberImpact = bodyDone ? 0.0f : impact;

    EmbersBlock b;
    b.clear();
    b.v[0] = Vec4{wc.boxMin.x, wc.boxMin.y, wc.boxMin.z, simDt};
    b.v[1] = Vec4{wc.boxSize.x, wc.boxSize.y, wc.boxSize.z, (float)seed_};
    b.v[2] = Vec4{mouth.x, mouth.y, mouth.z, fire};
    b.v[3] = Vec4{jetDir.x, jetDir.y, jetDir.z, emberImpact};
    b.v[4] = Vec4{rockCenter.x, rockCenter.y, rockCenter.z, glow};
    b.v[5] = Vec4{bodyExtent.x, bodyExtent.y, bodyExtent.z, jetSpeed};
    b.v[6] = Vec4{bodyMin.x, bodyMin.y, bodyMin.z, emitterVolume_};
    b.v[7] = Vec4{bodySize.x, bodySize.y, bodySize.z, bodyActive ? 1.0f : 0.0f};
    b.v[8] = Vec4{rockRadius, solidMargin, emberBounce, emberFriction};
    b.v[9] = Vec4{(float)activeCount_, 0.0f, 0.0f, 0.0f};

    if (activeCount_ > 0) {
        Field3D& velField = (cfg.preset.solver == "mac")
            ? sim.centered(0) : sim.vel(0);
        std::string e;
        Pass p(gpu, stepKernel_);
        p.label("embers");
        p.params(b)
            .ssbo(1, stateBuf_)
            .sampler(2, velField, 2)
            .sampler(3, noise.noise, 3)
            .sampler(4, sim.bodyTex(), 4);
        p.threadgroup(64, 1, 1);
        const unsigned groups = (unsigned)((activeCount_ + 63) / 64);
        if (!p.dispatch(groups, 1, 1, &e)) {
            if (error) *error = "embers step dispatch: " + e;
            return false;
        }
    }
    ++updates_;
    if (error) error->clear();
    return true;
}

void Embers::draw(const NoiseLut& noise, const float camRight[3], const float camUp[3])
{
    if (!ready_ || !drawEnabled() || !stateBuf_.valid()) return;
    if (!uniformsInit_ || !drawShader_) return;

    lglUseShader(drawShader_);
    setF4(drawShader_, "u_camRight", camRight[0], camRight[1], camRight[2], 0.0f);
    setF4(drawShader_, "u_camUp", camUp[0], camUp[1], camUp[2], 0.0f);
    const GLuint lut = noise.lut.valid() ? noise.lut.texture : 0;
    lglShaderUniform(drawShader_, "fire_lut", GL_SAMPLER_3D, &lut);

    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glDepthMask(GL_FALSE);
    glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE);

    glBindBuffer(GL_ARRAY_BUFFER, quadVbo_.handle);
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_TEXTURE_COORD_ARRAY);
    glVertexPointer(4, GL_FLOAT, (GLsizei)sizeof(labgl::ImmVertex),
                    (const void*)offsetof(labgl::ImmVertex, pos));
    glTexCoordPointer(2, GL_FLOAT, (GLsizei)sizeof(labgl::ImmVertex),
                      (const void*)offsetof(labgl::ImmVertex, tc));
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, quadIbo_.handle);
    glInstancedDrawElements(instHandle_, GL_TRIANGLES, 6, GL_UNSIGNED_INT,
                            (const void*)0, activeCount_);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    glDisableClientState(GL_VERTEX_ARRAY);
    glDisableClientState(GL_TEXTURE_COORD_ARRAY);

    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    lglUseShader(0);
}

bool Embers::probe(GpuContext& gpu, EmberProbeData* out, std::string* error,
                   const float* bodyField, const Vec3& bodyMin,
                   const Vec3& bodySize, float bodyMargin)
{
    if (!out) return false;
    *out = EmberProbeData{};
    out->count = activeCount_;
    out->capacity = capacity_;
    out->emitterVolume = emitterVolume_;
    if (!ready_ || !stateBuf_.valid()) {
        out->valid = false;
        if (error) error->clear();
        return false;
    }
    out->valid = true;
    if (activeCount_ <= 0) {
        out->hash = 0;
        out->finite = true;
        if (error) error->clear();
        return true;
    }
    std::vector<EmberParticle> raw((size_t)activeCount_);
    const size_t bytes = raw.size() * sizeof(EmberParticle);
    if (!gpu.readBufferSync(stateBuf_, raw.data(), bytes, 0, error)) {
        out->valid = false;
        return false;
    }
    uint64_t h = 14695981039346656037ull;
    h = embersFnv1a64(raw.data(), bytes, h);
    out->hash = h;
    int emitted = 0;
    float maxSpeed = 0.0f;
    bool finite = true;
    for (const EmberParticle& p : raw) {
        const float vals[9] = {p.pos[0], p.pos[1], p.pos[2], p.life,
                               p.vel[0], p.vel[1], p.vel[2], p.total, p.sizeRnd};
        for (float v : vals) if (!std::isfinite(v)) finite = false;
        const float speed = std::sqrt(p.vel[0] * p.vel[0] + p.vel[1] * p.vel[1] +
                                      p.vel[2] * p.vel[2]);
        if (speed > maxSpeed) maxSpeed = speed;
        if (p.life > 0.0f) ++emitted;
    }
    out->emitted = emitted;
    out->maxSpeed = maxSpeed;
    out->finite = finite;

    if (bodyField && bodySize.x > 1.0e-6f && bodySize.y > 1.0e-6f && bodySize.z > 1.0e-6f) {
        constexpr int kRes = 64;
        auto sdAt = [&](float x, float y, float z) -> float {
            const float u = (x - bodyMin.x) / bodySize.x;
            const float v = (y - bodyMin.y) / bodySize.y;
            const float w = (z - bodyMin.z) / bodySize.z;
            if (!(u > 0.0f && u < 1.0f && v > 0.0f && v < 1.0f && w > 0.0f && w < 1.0f))
                return 1.0e9f;
            const float fx = u * (float)kRes - 0.5f;
            const float fy = v * (float)kRes - 0.5f;
            const float fz = w * (float)kRes - 0.5f;
            const int x0 = std::clamp((int)std::floor(fx), 0, kRes - 2);
            const int y0 = std::clamp((int)std::floor(fy), 0, kRes - 2);
            const int z0 = std::clamp((int)std::floor(fz), 0, kRes - 2);
            const float tx = std::clamp(fx - (float)x0, 0.0f, 1.0f);
            const float ty = std::clamp(fy - (float)y0, 0.0f, 1.0f);
            const float tz = std::clamp(fz - (float)z0, 0.0f, 1.0f);
            auto at = [&](int x, int y, int z) {
                return bodyField[(((size_t)z * kRes + (size_t)y) * kRes + (size_t)x) * 4u];
            };
            const float c00 = at(x0, y0, z0) * (1.0f - tx) + at(x0 + 1, y0, z0) * tx;
            const float c10 = at(x0, y0 + 1, z0) * (1.0f - tx) + at(x0 + 1, y0 + 1, z0) * tx;
            const float c01 = at(x0, y0, z0 + 1) * (1.0f - tx) + at(x0 + 1, y0, z0 + 1) * tx;
            const float c11 = at(x0, y0 + 1, z0 + 1) * (1.0f - tx) + at(x0 + 1, y0 + 1, z0 + 1) * tx;
            const float c0 = c00 * (1.0f - ty) + c10 * ty;
            const float c1 = c01 * (1.0f - ty) + c11 * ty;
            return c0 * (1.0f - tz) + c1 * tz;
        };
        EmberCollisionStats cs;
        cs.ran = true;
        cs.minSd = 1.0e9f;
        for (const EmberParticle& p : raw) {
            if (p.life <= 0.0f) continue;
            const float sd = sdAt(p.pos[0], p.pos[1], p.pos[2]);
            if (sd > 1.0e8f) continue;
            const float s = sd - bodyMargin * 0.5f;
            ++cs.insideVolume;
            if (s >= 0.0f && s < 0.08f) ++cs.nearSurface;
            if (s < -0.02f) ++cs.insideSolid;
            if (s < cs.minSd) cs.minSd = s;
        }
        if (cs.insideVolume == 0) cs.minSd = 0.0f;
        out->collision = cs;
    }

    if (error) error->clear();
    return true;
}

} // namespace labfire

#include "burnable_look.h"

#include "assets.h"
#include "burnable.h"
#include "labfire_sim_msl_embedded.h"
#include "noise_lut.h"
#include "sim.h"
#include "scenes/world.h"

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

void setF4v(GLuint sh, const char* name, const Vec3& v, float w = 0.0f)
{
    setF4(sh, name, v.x, v.y, v.z, w);
}

void setM4(GLuint sh, const char* name, const float m[16])
{
    lglShaderUniform(sh, name, GL_FLOAT_MAT4, m);
}

void setS(GLuint sh, const char* name, GLenum type, GLuint tex)
{
    lglShaderUniform(sh, name, type, &tex);
}

struct TexKeys {
    const char* albedo = nullptr;
    const char* normal = nullptr;
    const char* orm = nullptr;
};

TexKeys keysForMaterial(const BurnableMaterial* m)
{
    if (!m || !m->key) return {};
    const char* k = m->key;
    if (std::strcmp(k, "rocha") == 0) return {"rock.albedo", nullptr, nullptr};
    if (std::strcmp(k, "tora") == 0) return {"tora.albedo", "tora.normal", "tora.orm"};
    if (std::strcmp(k, "escudo") == 0) return {"escudo.albedo", "escudo.normal", "escudo.orm"};
    if (std::strcmp(k, "boneco_escudo_madeira") == 0)
        return {"boneco.escudo_madeira.albedo", nullptr, "boneco.escudo_madeira.orm"};
    if (std::strcmp(k, "boneco_escudo_ferro") == 0)
        return {"boneco.escudo_ferro.albedo", nullptr, "boneco.escudo_ferro.orm"};
    if (std::strcmp(k, "tocha") == 0)
        return {"tocha.ponta.albedo", "tocha.ponta.normal", "tocha.ponta.orm"};
    return {};
}

} // namespace

bool BurnableLook::init(std::string* error)
{
    shutdown();
#if !defined(LABGL_BACKEND_METAL)
    (void)error;
    enabled_ = false;
    return true;
#else
    burnShader_ = lglDefineShader("labfire_burnable", nullptr, nullptr,
                                  sim_msl::kBurnableMsl, nullptr);
    if (!burnShader_ || !lglWaitShader(burnShader_)) {
        if (error) *error = "burnable look shader compile/link failed";
        shutdown();
        return false;
    }
    poolShader_ = lglDefineShader("labfire_lava_pool", nullptr, nullptr,
                                  sim_msl::kLavaPoolMsl, nullptr);
    if (!poolShader_ || !lglWaitShader(poolShader_)) {
        if (error) *error = "lava pool shader compile/link failed";
        shutdown();
        return false;
    }
    dripShader_ = lglDefineShader("labfire_burnable_drip", nullptr, nullptr,
                                  sim_msl::kBurnableDripMsl, nullptr);
    if (!dripShader_ || !lglWaitShader(dripShader_)) {
        if (error) *error = "burnable drip shader compile/link failed";
        shutdown();
        return false;
    }
    if (!initUniforms(error)) {
        shutdown();
        return false;
    }
    // Low-poly unit sphere for drip instances (positions only, 3 floats).
    {
        const int slices = 8, stacks = 5;
        auto point = [](int iy, int ix, int ns, int nst) -> Vec3 {
            const float pi = 3.14159265358979323846f;
            const float th = pi * (float)iy / (float)nst;
            const float ph = 2.0f * pi * (float)ix / (float)ns;
            const float st = std::sin(th);
            return Vec3{st * std::cos(ph), std::cos(th), st * std::sin(ph)};
        };
        for (int iy = 0; iy < stacks; ++iy) {
            for (int ix = 0; ix < slices; ++ix) {
                const Vec3 a = point(iy, ix, slices, stacks);
                const Vec3 b = point(iy + 1, ix, slices, stacks);
                const Vec3 c = point(iy + 1, ix + 1, slices, stacks);
                const Vec3 d = point(iy, ix + 1, slices, stacks);
                const Vec3 tri[6] = {a, b, c, a, c, d};
                for (const Vec3& v : tri) {
                    dripSphere_.push_back(v.x);
                    dripSphere_.push_back(v.y);
                    dripSphere_.push_back(v.z);
                }
            }
        }
    }
    enabled_ = true;
    if (error) error->clear();
    return true;
#endif
}

void BurnableLook::shutdownBodyMesh()
{
    if (bodyMesh_.vbo) { lglDeleteBuffer(bodyMesh_.vbo); bodyMesh_.vbo = 0; }
    if (bodyMesh_.ibo) { lglDeleteBuffer(bodyMesh_.ibo); bodyMesh_.ibo = 0; }
    bodyMesh_.ranges.clear();
    bodyMesh_.body = nullptr;
    bodyMesh_.geometryHash = 0;
}

void BurnableLook::shutdown()
{
    shutdownBodyMesh();
    if (burnShader_) { lglUseShader(0); lglDeleteShader(burnShader_); burnShader_ = 0; }
    if (poolShader_) { lglUseShader(0); lglDeleteShader(poolShader_); poolShader_ = 0; }
    if (dripShader_) { lglUseShader(0); lglDeleteShader(dripShader_); dripShader_ = 0; }
    if (whiteTex_) { glDeleteTextures(1, &whiteTex_); whiteTex_ = 0; }
    matCache_.clear();
    dripSphere_.clear();
    uniformsInit_ = false;
    enabled_ = false;
}

// Upload the rest mesh once per body/geometry revision into raw ImmVertex
// buffers. Raw client arrays/vertex buffers are required here: glColor* is
// color-space transformed by LabGL (sRGB -> linear), while the burnable
// shader expects raw integer part codes and texel-center UV2 in a_color.
bool BurnableLook::ensureBodyMesh(const Burnable& body)
{
    if (bodyMesh_.body == &body &&
        bodyMesh_.geometryHash == body.geometryHash() &&
        bodyMesh_.vbo && bodyMesh_.ibo &&
        bodyMesh_.ranges.size() == body.renderSurfaces().size()) {
        return true;
    }
    shutdownBodyMesh();
    const int nv = body.renderVertexCount();
    const auto& rp = body.renderPositions();
    const auto& rn = body.renderNormals();
    const auto& ruv = body.renderUvs();
    const auto& ruv2 = body.renderUv2();
    const auto& rpart = body.renderPart();
    if (nv <= 0 || (int)rp.size() < nv || (int)rn.size() < nv || (int)ruv.size() < nv ||
        (int)ruv2.size() < nv || (int)rpart.size() < nv) {
        return false;
    }
    const size_t vbytes = (size_t)nv * sizeof(labgl::ImmVertex);
    bodyMesh_.vbo = lglCreateBuffer(LGL_BUFFER_VERTEX | LGL_BUFFER_MAP_WRITE, (GLsizei)vbytes);
    if (!bodyMesh_.vbo) return false;
    labgl::ImmVertex* verts = (labgl::ImmVertex*)lglMapBuffer(bodyMesh_.vbo);
    if (!verts) { shutdownBodyMesh(); return false; }
    for (int i = 0; i < nv; ++i) {
        labgl::ImmVertex& v = verts[i];
        v.pos[0] = rp[i].x; v.pos[1] = rp[i].y; v.pos[2] = rp[i].z; v.pos[3] = 1.0f;
        v.normal[0] = rn[i].x; v.normal[1] = rn[i].y; v.normal[2] = rn[i].z; v.normal[3] = 0.0f;
        v.tc[0] = ruv[i].x; v.tc[1] = ruv[i].y;
        v.color[0] = ((float)rpart[i] + 0.5f) / 24.0f; // MAX_PARTS
        v.color[1] = ruv2[i].x;
        v.color[2] = ruv2[i].y;
        v.color[3] = 1.0f;
        v.tangent[0] = v.tangent[1] = v.tangent[2] = v.tangent[3] = 0.0f;
    }
    lglUnmapBuffer(bodyMesh_.vbo);

    size_t nidx = 0;
    for (const auto& s : body.renderSurfaces()) nidx += s.indices.size();
    if (nidx == 0) { shutdownBodyMesh(); return false; }
    const size_t ibytes = nidx * sizeof(uint32_t);
    bodyMesh_.ibo = lglCreateBuffer(LGL_BUFFER_INDEX | LGL_BUFFER_MAP_WRITE, (GLsizei)ibytes);
    if (!bodyMesh_.ibo) { shutdownBodyMesh(); return false; }
    uint32_t* idx = (uint32_t*)lglMapBuffer(bodyMesh_.ibo);
    if (!idx) { shutdownBodyMesh(); return false; }
    int cursor = 0;
    for (const auto& s : body.renderSurfaces()) {
        BodyMesh::Range r;
        r.first = cursor;
        r.count = (int)s.indices.size();
        if (r.count > 0) {
            std::memcpy(idx + cursor, s.indices.data(), (size_t)r.count * sizeof(uint32_t));
            cursor += r.count;
        }
        bodyMesh_.ranges.push_back(r);
    }
    lglUnmapBuffer(bodyMesh_.ibo);
    bodyMesh_.body = &body;
    bodyMesh_.geometryHash = body.geometryHash();
    return true;
}

bool BurnableLook::initUniforms(std::string* error)
{
    if (uniformsInit_) return true;
    // Exact MSL BurnUniforms field order (first call fixes packed offsets).
    const float identity[16] = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    setM4(burnShader_, "u_model", identity);
    setM4(burnShader_, "u_poseInv", identity);
    setF4(burnShader_, "u_tint", 1, 1, 1, 0);
    setF4(burnShader_, "u_basePoint", 2.4f, 0, 0, 0);
    setF4(burnShader_, "u_lookParams", 0, 1, 1, 1380);
    setF4(burnShader_, "u_deformParams", 0, 0, 1, 0);
    setF4(burnShader_, "u_flagParams", 0, 0, 2.2f, 0);
    setF4(burnShader_, "u_fireParams", 0, 0.72f, 0, 0);
    setF4(burnShader_, "u_ignition", 0, 0, 0, 0);
    setF4(burnShader_, "u_moonDir", 0, 1, 0, 0);
    setF4(burnShader_, "u_moonColor", 0.5f, 0.5f, 0.5f, 0);
    setF4(burnShader_, "u_cameraPos", 0, 2, 8, 1);
    setM4(burnShader_, "u_lightVP", identity);
    setF4(burnShader_, "u_shadowParams", 1.0f / 2048.0f, 0.0030f, 0.0f, 1.0f);
    setF4(burnShader_, "u_impactPosRange", 0.0f, 0.0f, 0.0f, 60.0f);
    setF4(burnShader_, "u_impactColorEnergy", 1.0f, 0.5f, 0.16f, 0.0f);
    setF4(burnShader_, "u_impactParams", 1.8f, 0.6f, 0.08f, 1.0f);
    setF4(burnShader_, "u_jetPosRange", 0.0f, 0.0f, 0.0f, 40.0f);
    setF4(burnShader_, "u_jetColorEnergy", 1.0f, 0.54f, 0.23f, 0.0f);
    setF4(burnShader_, "u_jetParams", 1.8f, 0.6f, 0.0f, 0.0f);
    setF4(burnShader_, "u_pointShadowMeta", 1.0f / 3.0f, 0.5f, 60.0f, 0.0f);
    // Sampler allocation order 0..11 (MSL texture/sampler indices).
    const GLuint white = whiteTexture();
    const char* names[12] = {
        "state_tex", "normal_tex", "base_normal_tex", "parts_tex",
        "albedo_tex", "normal_map", "orm_tex", "fire_light_near",
        "fire_light_far", "fire_noise", "fire_lut", "fire_light_vis"};
    const GLenum types[12] = {
        GL_SAMPLER_2D, GL_SAMPLER_2D, GL_SAMPLER_2D, GL_SAMPLER_2D,
        GL_SAMPLER_2D, GL_SAMPLER_2D, GL_SAMPLER_2D, GL_SAMPLER_3D,
        GL_SAMPLER_3D, GL_SAMPLER_3D, GL_SAMPLER_3D, GL_SAMPLER_3D};
    for (int i = 0; i < 12; ++i) setS(burnShader_, names[i], types[i], white);
    setS(burnShader_, "shadow_map", GL_SAMPLER_2D, white);
    setS(burnShader_, "point_shadow_map", GL_SAMPLER_2D, white);
    // Pool shader: uniform + sampler slots 0 (noise 3D), 1 (LUT 3D).
    setF4(poolShader_, "u_poolParams", 0, 0, 0, 0);
    setS(poolShader_, "fire_noise", GL_SAMPLER_3D, white);
    setS(poolShader_, "fire_lut", GL_SAMPLER_3D, white);
    // Drip shader.
    setF4(dripShader_, "u_dripColor", 5, 1.5f, 0.2f, 1);
    uniformsInit_ = true;
    if (error) error->clear();
    return true;
}

GLuint BurnableLook::whiteTexture()
{
    if (whiteTex_) return whiteTex_;
    glGenTextures(1, &whiteTex_);
    if (!whiteTex_) return 0;
    const unsigned char px[4] = {255, 255, 255, 255};
    glBindTexture(GL_TEXTURE_2D, whiteTex_);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);
    return whiteTex_;
}

const BurnableLook::MatTextures& BurnableLook::materialTextures(
    const BurnableMaterial* material, Assets& assets)
{
    for (const auto& m : matCache_)
        if (m.material == material) return m;
    MatTextures mt;
    mt.material = material;
    const GLuint white = whiteTexture();
    mt.albedo = white;
    mt.normal = white;
    mt.orm = white;
    const TexKeys keys = keysForMaterial(material);
    std::string e;
    if (keys.albedo && material && material->look != 3) {
        GLuint t = 0;
        if (assets.loadTexture2D(keys.albedo, t, &e) && t) mt.albedo = t;
    }
    if (keys.normal) {
        GLuint t = 0;
        if (assets.loadTexture2D(keys.normal, t, &e) && t) { mt.normal = t; mt.useNormal = true; }
    }
    if (keys.orm) {
        GLuint t = 0;
        if (assets.loadTexture2D(keys.orm, t, &e) && t) { mt.orm = t; mt.useOrm = true; }
    }
    matCache_.push_back(mt);
    return matCache_.back();
}

void BurnableLook::draw(const Config& cfg, const Burnable& body, FireSim& sim,
                        const NoiseLut& noise, Assets& assets, double simTime,
                        const float cameraEye[3], const ShadowBinding& shadow,
                        const ScenePointLights& lights,
                        const PointShadowBinding& pointShadow)
{
    if (!enabled_ || !uniformsInit_) return;
    drawBody(cfg, body, sim, noise, assets, simTime, cameraEye, shadow, lights,
             pointShadow);
    drawDrips(body);
    drawPool(cfg, body, noise, simTime);
    lglUseShader(0);
    glDisable(GL_BLEND);
    glDepthMask(GL_TRUE);
    glDisable(GL_CULL_FACE);
    ++drawCount_;
}

void BurnableLook::drawBody(const Config& cfg, const Burnable& body, FireSim& sim,
                            const NoiseLut& noise, Assets& assets, double simTime,
                            const float eye[3], const ShadowBinding& shadow,
                            const ScenePointLights& lights,
                            const PointShadowBinding& pointShadow)
{
    if (body.done() || body.renderSurfaces().empty()) return;
    if (!ensureBodyMesh(body)) return;
    float pose[16], poseInv[16];
    body.poseMatrix(pose);
    body.poseInverseMatrix(poseInv);
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glDepthMask(GL_TRUE);
    glDisable(GL_CULL_FACE);
    lglUseShader(burnShader_);

    glMatrixMode(GL_MODELVIEW);
    glPushMatrix();
    glMultMatrixf(pose);

    const BurnableMaterial* bodyMat = body.bodyMaterial();
    const BurnableMaterial& dm = bodyMat ? *bodyMat : defaultBurnableMaterial();
    const WorldConstants& wc = worldConstants();
    const float moonColor[3] = {0.6157f * (2.2f / 3.14159265f),
                                0.7059f * (2.2f / 3.14159265f),
                                1.0f * (2.2f / 3.14159265f)};
    const GLuint white = whiteTexture();
    const GLuint stateTex = body.stateTexture(0) ? body.stateTexture(0) : white;
    const GLuint normalTex = body.normalTexture() ? body.normalTexture() : white;
    const GLuint baseNormalTex = body.baseNormalTexture() ? body.baseNormalTexture() : white;
    const GLuint partsTex = body.partsTexture() ? body.partsTexture() : white;
    const GLuint nearLight = sim.light(0).valid() ? sim.light(0).texture : white;
    const GLuint farLight = sim.lightFar(0).valid() ? sim.lightFar(0).texture : white;
    const GLuint noiseTex = noise.noise.valid() ? noise.noise.texture : white;
    const GLuint lutTex = noise.lut.valid() ? noise.lut.texture : white;
    const GLuint visTex = sim.vis(0).valid() ? sim.vis(0).texture : white;
    const GLuint pointShadowTex =
        (pointShadow.texture && pointShadow.meta[3] > 0.5f) ? pointShadow.texture : white;
    const float pointShadowMeta[4] = {
        pointShadow.meta[0], pointShadow.meta[1], pointShadow.meta[2],
        pointShadowTex == white ? 0.0f : 1.0f};
    const float studio = cfg.opts.studio ? 1.0f : 0.0f;

    // Raw ImmVertex stream from the GPU-resident mesh buffers (see
    // ensureBodyMesh: client arrays avoid the glColor* color-space transform).
    glBindBuffer(GL_ARRAY_BUFFER, bodyMesh_.vbo);
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_COLOR_ARRAY);
    glEnableClientState(GL_TEXTURE_COORD_ARRAY);
    glEnableClientState(GL_NORMAL_ARRAY);
    glVertexPointer(4, GL_FLOAT, (GLsizei)sizeof(labgl::ImmVertex),
                    (const void*)offsetof(labgl::ImmVertex, pos));
    glColorPointer(4, GL_FLOAT, (GLsizei)sizeof(labgl::ImmVertex),
                   (const void*)offsetof(labgl::ImmVertex, color));
    glTexCoordPointer(2, GL_FLOAT, (GLsizei)sizeof(labgl::ImmVertex),
                      (const void*)offsetof(labgl::ImmVertex, tc));
    glNormalPointer(GL_FLOAT, (GLsizei)sizeof(labgl::ImmVertex),
                    (const void*)offsetof(labgl::ImmVertex, normal));
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, bodyMesh_.ibo);

    const auto& surfaces = body.renderSurfaces();
    for (size_t si = 0; si < surfaces.size() && si < bodyMesh_.ranges.size(); ++si) {
        const BurnRenderSurface& surf = surfaces[si];
        const BodyMesh::Range r = bodyMesh_.ranges[si];
        if (r.count <= 0) continue;
        const BurnableMaterial* mat = surf.material ? surf.material : &dm;
        const MatTextures& mt = materialTextures(mat, assets);
        setM4(burnShader_, "u_model", pose);
        setM4(burnShader_, "u_poseInv", poseInv);
        setF4v(burnShader_, "u_tint", mat->tint, 0.0f);
        setF4v(burnShader_, "u_basePoint", body.basePoint(), 0.0f);
        setF4(burnShader_, "u_lookParams", (float)mat->look, mat->uvScale,
              mat->charScale, mat->hudCelsius);
        setF4(burnShader_, "u_deformParams", (float)mat->deform, mat->erodeDepth,
              body.kind() == BurnableKind::Rock ? 0.0f : 1.0f, (float)simTime);
        setF4(burnShader_, "u_flagParams", mt.useNormal ? 1.0f : 0.0f,
              mt.useOrm ? 1.0f : 0.0f, cfg.env.giGain, studio);
        setF4(burnShader_, "u_fireParams", cfg.env.rtStrength, mat->meltPoint, 0, 0);
        setF4(burnShader_, "u_ignition", mat->ignitionPoint, 0, 0, 0);
        setF4v(burnShader_, "u_moonDir", wc.moonDir, 0.0f);
        setF4(burnShader_, "u_moonColor", moonColor[0], moonColor[1], moonColor[2], 0.0f);
        setF4(burnShader_, "u_cameraPos", eye[0], eye[1], eye[2], 1.0f);
        // Sampler updates (slots fixed by initUniforms order).
        setS(burnShader_, "state_tex", GL_SAMPLER_2D, stateTex);
        setS(burnShader_, "normal_tex", GL_SAMPLER_2D, normalTex);
        setS(burnShader_, "base_normal_tex", GL_SAMPLER_2D, baseNormalTex);
        setS(burnShader_, "parts_tex", GL_SAMPLER_2D, partsTex);
        setS(burnShader_, "albedo_tex", GL_SAMPLER_2D, mt.albedo);
        setS(burnShader_, "normal_map", GL_SAMPLER_2D, mt.normal);
        setS(burnShader_, "orm_tex", GL_SAMPLER_2D, mt.orm);
        setS(burnShader_, "fire_light_near", GL_SAMPLER_3D, nearLight);
        setS(burnShader_, "fire_light_far", GL_SAMPLER_3D, farLight);
        setS(burnShader_, "fire_noise", GL_SAMPLER_3D, noiseTex);
        setS(burnShader_, "fire_lut", GL_SAMPLER_3D, lutTex);
        setS(burnShader_, "fire_light_vis", GL_SAMPLER_3D, visTex);
        {
            float lvp[16];
            std::memcpy(lvp, shadow.lightVP, sizeof(lvp));
            setM4(burnShader_, "u_lightVP", lvp);
            float sp[4] = {shadow.params[0], shadow.params[1], shadow.params[2],
                           shadow.params[3]};
            const GLuint shadowTex = (shadow.texture && shadow.params[2] > 0.5f)
                                         ? shadow.texture : white;
            if (shadowTex == white) sp[2] = 0.0f;
            setF4(burnShader_, "u_shadowParams", sp[0], sp[1], sp[2], sp[3]);
            setS(burnShader_, "shadow_map", GL_SAMPLER_2D, shadowTex);
        }
        {
            const ScenePointLight& il = lights.impact;
            const ScenePointLight& jl = lights.jet;
            setF4(burnShader_, "u_impactPosRange", il.position.x, il.position.y,
                  il.position.z, il.range);
            setF4(burnShader_, "u_impactColorEnergy", il.color.x * il.energy,
                  il.color.y * il.energy, il.color.z * il.energy, 0.0f);
            setF4(burnShader_, "u_impactParams", il.attenuation, il.specular,
                  il.shadowBias, il.shadow ? 1.0f : 0.0f);
            setF4(burnShader_, "u_jetPosRange", jl.position.x, jl.position.y,
                  jl.position.z, jl.range);
            setF4(burnShader_, "u_jetColorEnergy", jl.color.x * jl.energy,
                  jl.color.y * jl.energy, jl.color.z * jl.energy, 0.0f);
            setF4(burnShader_, "u_jetParams", jl.attenuation, jl.specular, 0.0f, 0.0f);
            setF4(burnShader_, "u_pointShadowMeta", pointShadowMeta[0],
                  pointShadowMeta[1], pointShadowMeta[2], pointShadowMeta[3]);
            setS(burnShader_, "point_shadow_map", GL_SAMPLER_2D, pointShadowTex);
        }
        glDrawElements(GL_TRIANGLES, r.count, GL_UNSIGNED_INT,
                       (const void*)(uintptr_t)((size_t)r.first * sizeof(uint32_t)));
        ++bodyDrawCount_;
    }

    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    glDisableClientState(GL_VERTEX_ARRAY);
    glDisableClientState(GL_COLOR_ARRAY);
    glDisableClientState(GL_TEXTURE_COORD_ARRAY);
    glDisableClientState(GL_NORMAL_ARRAY);
    glPopMatrix();
}

void BurnableLook::drawShadow(GLuint shadowShader, const Burnable& body)
{
    if (!shadowShader || body.done() || body.renderSurfaces().empty()) return;
    if (!ensureBodyMesh(body)) return;
    float pose[16];
    body.poseMatrix(pose);
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glDepthMask(GL_TRUE);
    glDisable(GL_CULL_FACE);
    setM4(shadowShader, "u_model", pose);
    glBindBuffer(GL_ARRAY_BUFFER, bodyMesh_.vbo);
    glEnableClientState(GL_VERTEX_ARRAY);
    glVertexPointer(4, GL_FLOAT, (GLsizei)sizeof(labgl::ImmVertex),
                    (const void*)offsetof(labgl::ImmVertex, pos));
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, bodyMesh_.ibo);
    const auto& surfaces = body.renderSurfaces();
    for (size_t si = 0; si < surfaces.size() && si < bodyMesh_.ranges.size(); ++si) {
        const BodyMesh::Range r = bodyMesh_.ranges[si];
        if (r.count <= 0) continue;
        glDrawElements(GL_TRIANGLES, r.count, GL_UNSIGNED_INT,
                       (const void*)(uintptr_t)((size_t)r.first * sizeof(uint32_t)));
    }
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    glDisableClientState(GL_VERTEX_ARRAY);
}

void BurnableLook::drawDrips(const Burnable& body)
{
    if (!body.active()) return;
    const auto& drips = body.drips();
    int live = 0;
    for (const auto& d : drips) if (d.life > 0.0f) ++live;
    if (live == 0 || dripSphere_.empty()) return;
    const BurnableMaterial* m = body.bodyMaterial();
    const Vec3 col = m ? m->dripColor : defaultBurnableMaterial().dripColor;
    lglUseShader(dripShader_);
    setF4(dripShader_, "u_dripColor", col.x, col.y, col.z, 1.0f);
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glDisable(GL_CULL_FACE);
    glMatrixMode(GL_MODELVIEW);
    for (const auto& d : drips) {
        if (d.life <= 0.0f) continue;
        const float speed = std::sqrt(d.vel.x * d.vel.x + d.vel.y * d.vel.y +
                                      d.vel.z * d.vel.z);
        Vec3 dir{0, 1, 0};
        if (speed > 1.0e-5f) {
            dir = Vec3{d.vel.x / speed, d.vel.y / speed, d.vel.z / speed};
        }
        const Vec3 ref = std::fabs(dir.y) < 0.99f ? Vec3{0, 1, 0} : Vec3{1, 0, 0};
        auto norm = [](const Vec3& v) {
            const float l = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
            if (l < 1.0e-8f) return Vec3{0, 1, 0};
            return Vec3{v.x / l, v.y / l, v.z / l};
        };
        auto cross = [](const Vec3& a, const Vec3& b) {
            return Vec3{a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z,
                        a.x * b.y - a.y * b.x};
        };
        Vec3 X = norm(cross(dir, ref));
        Vec3 Z = norm(cross(X, dir));
        const float sx = d.size;
        const float sy = d.size * (1.0f + speed * 0.35f);
        const float sz = d.size;
        const float mat[16] = {
            X.x * sx, X.y * sx, X.z * sx, 0.0f,
            dir.x * sy, dir.y * sy, dir.z * sy, 0.0f,
            Z.x * sz, Z.y * sz, Z.z * sz, 0.0f,
            d.pos.x, d.pos.y, d.pos.z, 1.0f};
        glPushMatrix();
        glMultMatrixf(mat);
        glBegin(GL_TRIANGLES);
        for (size_t i = 0; i + 2 < dripSphere_.size(); i += 3)
            glVertex3f(dripSphere_[i], dripSphere_[i + 1], dripSphere_[i + 2]);
        glEnd();
        glPopMatrix();
    }
}

void BurnableLook::drawPool(const Config& cfg, const Burnable& body,
                            const NoiseLut& noise, double simTime)
{
    (void)cfg;
    if (!body.poolVisible()) return;
    const BurnableMaterial* m = body.bodyMaterial();
    if (!m || m->poolHeat <= 0.0f) return;
    const float pr = std::max(0.001f, body.poolRadius());
    const float ex = pr * 1.12f;
    const float ez = pr;
    const float cx = body.basePoint().x;
    const float cz = body.basePoint().z;
    const float y = 0.025f;
    const GLuint white = whiteTexture();
    const GLuint noiseTex = noise.noise.valid() ? noise.noise.texture : white;
    const GLuint lutTex = noise.lut.valid() ? noise.lut.texture : white;
    lglUseShader(poolShader_);
    setF4(poolShader_, "u_poolParams", body.poolTemp(), (float)simTime, 0, 0);
    setS(poolShader_, "fire_noise", GL_SAMPLER_3D, noiseTex);
    setS(poolShader_, "fire_lut", GL_SAMPLER_3D, lutTex);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDisable(GL_CULL_FACE);
    glMatrixMode(GL_MODELVIEW);
    glBegin(GL_TRIANGLES);
    auto v = [&](float x, float z, float u, float w) {
        glTexCoord2f(u, w);
        glVertex3f(x, y, z);
    };
    v(cx - ex, cz - ez, 0.0f, 0.0f);
    v(cx + ex, cz - ez, 1.0f, 0.0f);
    v(cx + ex, cz + ez, 1.0f, 1.0f);
    v(cx - ex, cz - ez, 0.0f, 0.0f);
    v(cx + ex, cz + ez, 1.0f, 1.0f);
    v(cx - ex, cz + ez, 0.0f, 1.0f);
    glEnd();
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
}

bool BurnableLook::probe(const Burnable* body, LookProbeData* out,
                         std::string* error) const
{
    if (!out) return false;
    *out = LookProbeData{};
    out->valid = enabled_ && burnShader_ != 0 && poolShader_ != 0 && dripShader_ != 0;
    out->hasBurnShader = burnShader_ != 0;
    out->hasPoolShader = poolShader_ != 0;
    out->hasDripShader = dripShader_ != 0;
    out->shaders = (burnShader_ ? 1 : 0) + (poolShader_ ? 1 : 0) + (dripShader_ ? 1 : 0);
    out->materials = (int)matCache_.size();
    int texCount = 0;
    for (const auto& m : matCache_) {
        if (m.albedo && m.albedo != whiteTex_) ++texCount;
        if (m.normal && m.normal != whiteTex_) ++texCount;
        if (m.orm && m.orm != whiteTex_) ++texCount;
    }
    out->texturesLoaded = texCount;
    if (body) {
        out->surfaces = (int)body->renderSurfaces().size();
        out->vertices = body->renderVertexCount();
        out->indices = (int)body->renderIndices().size();
        std::string summary;
        for (const auto& s : body->renderSurfaces()) {
            const BurnableMaterial* mat = s.material;
            const MatTextures* mt = nullptr;
            for (const auto& c : matCache_)
                if (c.material == mat) { mt = &c; break; }
            if (!summary.empty()) summary += ",";
            char buf[160];
            std::snprintf(buf, sizeof buf, "%s:s%d:look%d:alb%d:nrm%d:orm%d",
                          mat && mat->key ? mat->key : "?",
                          (int)s.indices.size() / 3,
                          mat ? mat->look : 0,
                          (mt && mt->albedo && mt->albedo != whiteTex_) ? 1 : 0,
                          (mt && mt->useNormal) ? 1 : 0,
                          (mt && mt->useOrm) ? 1 : 0);
            summary += buf;
        }
        out->surfaceSummary = summary;
    }
    if (error) error->clear();
    return out->valid;
}

} // namespace labfire

#include "volume.h"

#include "labfire_sim_msl_embedded.h"

#include <labgl/labgl_dispatch.h>
#include <labgl/labgl_redefine.h>
#include <labgl/gl.h>
#include <labgl/labgl_rendertarget.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <vector>

namespace labfire {

namespace {

const char* kVolumeClearMsl = R"MSL(#include <metal_stdlib>
using namespace metal;

kernel void compute_main(texture2d<float, access::write> dst [[texture(0)]],
                         uint3 gid [[thread_position_in_grid]])
{
    if (gid.x >= dst.get_width() || gid.y >= dst.get_height() || gid.z != 0) return;
    dst.write(float4(0.0f), uint2(gid.x, gid.y));
}
)MSL";

std::string composeMsl(const char* body)
{
    std::string s = "#include <metal_stdlib>\nusing namespace metal;\n\n";
    s += sim_msl::kVolumeCommonMsl;
    s += "\n";
    s += body;
    return s;
}

} // namespace

void VolumeRenderer::computeTargetSizes(const Preset& preset, int fullW, int fullH,
                                        int* volW, int* volH)
{
    const float s = std::min(preset.scale, (float)preset.maxWidth / (float)std::max(fullW, 1));
    const int w = (int)std::ceil((float)fullW * s / 8.0f) * 8;
    const int h = (int)std::ceil((float)fullH * s / 8.0f) * 8;
    if (volW) *volW = std::max(w, 8);
    if (volH) *volH = std::max(h, 8);
}

VolumeBlock VolumeRenderer::packParams(const Config& cfg, const SceneCameraFrame& frame,
                                       const FireSim& sim, int volW, int volH,
                                       int fullW, int fullH, uint64_t frameCounter)
{
    const WorldConstants& wc = worldConstants();
    const LookParams& lk = cfg.look;
    const LensParams& ln = cfg.lens;
    const PostParams& po = cfg.post;
    VolumeBlock b{};
    b.clear();
    b.v[0] = Vec4{frame.eye[0], frame.eye[1], frame.eye[2], frame.nearPlane};
    b.v[1] = Vec4{frame.right[0] * frame.tanX, frame.right[1] * frame.tanX,
                  frame.right[2] * frame.tanX, frame.farPlane};
    b.v[2] = Vec4{frame.up[0] * frame.tanY, frame.up[1] * frame.tanY,
                  frame.up[2] * frame.tanY, (float)(frameCounter % 64u)};
    b.v[3] = Vec4{frame.forward[0], frame.forward[1], frame.forward[2],
                  (float)std::max(4, cfg.preset.steps)};
    b.v[4] = Vec4{wc.boxMin.x, wc.boxMin.y, wc.boxMin.z, wc.lutTmax};
    b.v[5] = Vec4{wc.boxSize.x, wc.boxSize.y, wc.boxSize.z, cfg.env.rtStrength};
    b.v[6] = Vec4{lk.thickness, lk.edge, lk.flame_body, lk.emit_gain};
    b.v[7] = Vec4{lk.front_boost, lk.smoke_albedo, lk.relief, lk.fire_on_smoke};
    b.v[8] = Vec4{lk.far_on_smoke, lk.moon_on_smoke, lk.hold_hue, lk.history};
    b.v[9] = Vec4{wc.moonDir.x, wc.moonDir.y, wc.moonDir.z, 0.0f};
    b.v[10] = Vec4{po.haze, po.vignette, po.grain,
                   (float)std::fmod(std::max(sim.simTime(), 0.0), 100.0)};
    b.v[11] = Vec4{(float)volW, (float)volH, (float)fullW, (float)fullH};
    b.v[12] = Vec4{ln.chroma, ln.streak, ln.soot_tint, ln.phase_g};
    return b;
}

InstancesBlock VolumeRenderer::packInstances(const WorldConstants& wc,
                                              const std::vector<VolumeInstance>& instances)
{
    InstancesBlock b{};
    b.clear();
    const float tile[3] = {wc.boxSize.x, wc.boxSize.y, wc.boxSize.z};
    // Empty list = the reference dragon single identity box.
    const VolumeInstance identity{};
    const int n = instances.empty() ? 1 : std::min((int)instances.size(), 16);
    b.v[0] = Vec4{(float)n, tile[0], tile[1], tile[2]};
    for (int k = 0; k < n; ++k) {
        const VolumeInstance& inst = instances.empty() ? identity : instances[k];
        const float* M = inst.worldToSim.m; // column-major
        const int o = 1 + k * 4;
        b.v[o + 0] = Vec4{M[0], M[4], M[8], M[12]};
        b.v[o + 1] = Vec4{M[1], M[5], M[9], M[13]};
        b.v[o + 2] = Vec4{M[2], M[6], M[10], M[14]};
        b.v[o + 3] = Vec4{wc.boxMin.x + tile[0] * (float)inst.tileIndex,
                          wc.boxMin.y, wc.boxMin.z, 0.0f};
    }
    return b;
}

bool VolumeRenderer::ensureKernels(GpuContext& gpu, std::string* error)
{
    if (kMarch_.valid() && kResolve_.valid() && kCopy_.valid() &&
        kComposite_.valid() && kLensBright_.valid() && kClear_.valid() &&
        kLensBlur_[0].valid() && kLensBlur_[1].valid() &&
        kLensBlur_[2].valid() && kLensBlur_[3].valid())
        return true;
    auto make = [&](Kernel& out, const char* name, const char* body,
                    int paramBytes, std::vector<BindingRequirement> reqs,
                    const char* errLabel) -> bool {
        KernelSpec spec;
        spec.name = name;
        spec.msl = composeMsl(body);
        spec.paramBlockBytes = paramBytes;
        spec.bindings = std::move(reqs);
        std::string e;
        out = gpu.createKernel(spec, &e);
        if (!out.valid()) {
            if (error) *error = std::string(errLabel) + ": " + (e.empty() ? out.lastError : e);
            return false;
        }
        return true;
    };
    if (!make(kMarch_, "labfire_volume_march", sim_msl::kVolumeMarchMsl,
              (int)sizeof(VolumeBlock),
              {requireSampler(1, 1), requireSampler(2, 2), requireSampler(3, 3),
               requireSampler(4, 4), requireSampler(5, 5), requireSampler(6, 6),
               requireSampler(7, 7), requireImage(8), requireSsbo(9)},
              "volume march kernel")) return false;
    if (!make(kResolve_, "labfire_volume_resolve", sim_msl::kVolumeResolveMsl,
              (int)sizeof(VolumeBlock),
              {requireSampler(0, 0), requireSampler(1, 1), requireImage(2)},
              "volume resolve kernel")) return false;
    if (!make(kCopy_, "labfire_volume_scene_copy", sim_msl::kVolumeSceneCopyMsl,
              0, {requireSampler(0, 0), requireImage(1)},
              "volume scene copy kernel")) return false;
    if (!make(kComposite_, "labfire_volume_composite",
              sim_msl::kVolumeCompositeMsl, (int)sizeof(VolumeBlock),
              {requireSampler(0, 0), requireSampler(1, 1), requireSampler(2, 2),
               requireSampler(3, 3), requireImage(4)},
              "volume composite kernel")) return false;
    if (!make(kLensBright_, "labfire_lens_bright", sim_msl::kLensBrightMsl, 0,
              {requireSampler(0, 0), requireSampler(1, 1), requireImage(2)},
              "lens bright kernel")) return false;
    {
        const int steps[4] = {1, 3, 9, 27};
        for (int i = 0; i < 4; ++i) {
            KernelSpec spec;
            char nm[64];
            std::snprintf(nm, sizeof nm, "labfire_lens_blur_%d", steps[i]);
            spec.name = nm;
            spec.msl = "#include <metal_stdlib>\nusing namespace metal;\n#define LENS_STEP " +
                       std::to_string(steps[i]) + "\n" + sim_msl::kLensBlurMsl;
            spec.bindings = {requireSampler(0, 0), requireImage(1)};
            std::string e;
            kLensBlur_[i] = gpu.createKernel(spec, &e);
            if (!kLensBlur_[i].valid()) {
                if (error) *error = std::string("lens blur kernel: ") +
                                    (e.empty() ? kLensBlur_[i].lastError : e);
                return false;
            }
        }
    }
    {
        KernelSpec spec;
        spec.name = "labfire_volume_clear";
        spec.msl = kVolumeClearMsl;
        spec.bindings = {requireImage(0)};
        std::string e;
        kClear_ = gpu.createKernel(spec, &e);
        if (!kClear_.valid()) {
            if (error) *error = std::string("volume clear kernel: ") +
                                (e.empty() ? kClear_.lastError : e);
            return false;
        }
    }
    return true;
}

bool VolumeRenderer::init(GpuContext& gpu, std::string* error)
{
    if (ready_) return true;
    if (!gpu.computeAvailable()) {
        if (error) *error = "volume renderer requires a compute backend";
        return false;
    }
    gpu_ = &gpu;
    if (!ensureKernels(gpu, error)) {
        shutdown(gpu);
        return false;
    }
    std::string e;
    instancesBuf_ = gpu.createBuffer("volume_instances", sizeof(InstancesBlock),
                                     GpuContext::kDefaultBufferUsage, &e);
    if (!instancesBuf_.valid()) {
        if (error) *error = "volume instances buffer: " + e;
        shutdown(gpu);
        return false;
    }
    const InstancesBlock ib = packInstances(worldConstants(), instances_);
    if (!gpu.updateBuffer(instancesBuf_, &ib, sizeof(ib), 0, &e)) {
        if (error) *error = "volume instances upload: " + e;
        shutdown(gpu);
        return false;
    }
    ready_ = true;
    if (error) error->clear();
    return true;
}

bool VolumeRenderer::createColorTarget(const char* name, int w, int h, bool linear,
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
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, w, h, 0, GL_RGBA, GL_FLOAT, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, linear ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, linear ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);
    const GLenum err = glGetError();
    if (err != GL_NO_ERROR) {
        glDeleteTextures(1, &tex);
        if (error) {
            char buf[128];
            std::snprintf(buf, sizeof buf, "%s: glTexImage2D %dx%d error 0x%x",
                          name, w, h, err);
            *error = buf;
        }
        return false;
    }
    *out = tex;
    return true;
}

bool VolumeRenderer::readColorTarget(GLuint tex, int w, int h, float* out,
                                     std::string* error)
{
    if (!tex || !out || w <= 0 || h <= 0) return false;
    GLuint rt = 0;
    glGenRenderTarget(GL_FALSE, &rt);
    if (!rt) return false;
    glRenderTargetTexture(rt, GL_COLOR_ATTACHMENT0, tex);
    while (glGetError() != GL_NO_ERROR) {}
    lglReadTarget(rt, 0, 0, w, h, GL_RGBA, GL_FLOAT, out);
    const GLenum err = glGetError();
    glDeleteRenderTarget(rt);
    if (err != GL_NO_ERROR) {
        if (error) {
            char buf[128];
            std::snprintf(buf, sizeof buf, "2D target readback error 0x%x", err);
            *error = buf;
        }
        return false;
    }
    return true;
}

bool VolumeRenderer::clearColorTarget(GLuint tex, int w, int h, std::string* error)
{
    if (!kClear_.valid() || !tex) return false;
    Pass p(*gpu_, kClear_);
    p.label("march");
    p.imageTexture(0, tex, GL_RGBA16F);
    p.threadgroup(8, 8, 1);
    std::string e;
    const bool ok = p.dispatchForGrid(w, h, 1, &e);
    if (!ok && error) *error = "volume clear: " + e;
    return ok;
}

void VolumeRenderer::releaseTargets(GpuContext& gpu)
{
    (void)gpu;
    if (rawTex_) { glDeleteTextures(1, &rawTex_); rawTex_ = 0; }
    if (historyTex_[0] || historyTex_[1]) {
        GLuint t[2] = {historyTex_[0], historyTex_[1]};
        glDeleteTextures(2, t);
        historyTex_[0] = historyTex_[1] = 0;
    }
    if (sceneCopyTex_) { glDeleteTextures(1, &sceneCopyTex_); sceneCopyTex_ = 0; }
    if (streakTex_[0] || streakTex_[1]) {
        GLuint t[2] = {streakTex_[0], streakTex_[1]};
        glDeleteTextures(2, t);
        streakTex_[0] = streakTex_[1] = 0;
    }
    if (compositeTex_) { glDeleteTextures(1, &compositeTex_); compositeTex_ = 0; }
    volW_ = 0;
    volH_ = 0;
    fullW_ = 0;
    fullH_ = 0;
    streakW_ = 0;
    streakH_ = 0;
    streakDirty_ = false;
    historyPrimed_ = false;
}

void VolumeRenderer::shutdown(GpuContext& gpu)
{
    gpu.destroyKernel(kMarch_);
    gpu.destroyKernel(kResolve_);
    gpu.destroyKernel(kCopy_);
    gpu.destroyKernel(kComposite_);
    gpu.destroyKernel(kLensBright_);
    for (int i = 0; i < 4; ++i) gpu.destroyKernel(kLensBlur_[i]);
    gpu.destroyKernel(kClear_);
    releaseTargets(gpu);
    gpu.destroyBuffer(instancesBuf_);
    instances_.clear();
    frame_ = 0;
    generation_ = 0;
    lastCameraRevision_ = ~uint64_t(0);
    currentHistory_ = 0;
    ready_ = false;
    gpu_ = nullptr;
}

bool VolumeRenderer::ensureTargets(GpuContext& gpu, const Config& cfg, int fullW, int fullH,
                                   std::string* error)
{
    int nw = 0, nh = 0;
    computeTargetSizes(cfg.preset, fullW, fullH, &nw, &nh);
    const int sw = std::max(8, (fullW + 3) / 4);
    const int sh = std::max(8, (fullH + 3) / 4);
    if (rawTex_ && historyTex_[0] && historyTex_[1] && sceneCopyTex_ &&
        streakTex_[0] && streakTex_[1] && compositeTex_ &&
        volW_ == nw && volH_ == nh && fullW_ == fullW && fullH_ == fullH &&
        streakW_ == sw && streakH_ == sh) {
        return true;
    }
    releaseTargets(gpu);
    while (glGetError() != GL_NO_ERROR) {}
    std::string e;
    if (!createColorTarget("volumeRaw", nw, nh, false, &rawTex_, &e) ||
        // History is sampled at texel centres (exact under linear filtering)
        // by resolve, and linearly by lens_bright/composite like the reference.
        !createColorTarget("volumeA", nw, nh, true, &historyTex_[0], &e) ||
        !createColorTarget("volumeB", nw, nh, true, &historyTex_[1], &e) ||
        !createColorTarget("sceneCopy", fullW, fullH, true, &sceneCopyTex_, &e) ||
        !createColorTarget("streakA", sw, sh, true, &streakTex_[0], &e) ||
        !createColorTarget("streakB", sw, sh, true, &streakTex_[1], &e) ||
        !createColorTarget("volumeComposite", fullW, fullH, true, &compositeTex_, &e)) {
        if (error) *error = "volume targets: " + e;
        releaseTargets(gpu);
        return false;
    }
    volW_ = nw;
    volH_ = nh;
    fullW_ = fullW;
    fullH_ = fullH;
    streakW_ = sw;
    streakH_ = sh;
    ++generation_;
    historyPrimed_ = false;
    streakDirty_ = false;
    if (!clearColorTarget(rawTex_, nw, nh, &e) ||
        !clearColorTarget(historyTex_[0], nw, nh, &e) ||
        !clearColorTarget(historyTex_[1], nw, nh, &e) ||
        !clearColorTarget(sceneCopyTex_, fullW, fullH, &e) ||
        !clearColorTarget(streakTex_[0], sw, sh, &e) ||
        !clearColorTarget(streakTex_[1], sw, sh, &e) ||
        !clearColorTarget(compositeTex_, fullW, fullH, &e)) {
        if (error) *error = "volume target clear: " + e;
        releaseTargets(gpu);
        return false;
    }
    if (error) error->clear();
    return true;
}

void VolumeRenderer::resetHistory(GpuContext& gpu)
{
    (void)gpu;
    if (!historyTex_[0] || !historyTex_[1]) return;
    std::string e;
    clearColorTarget(historyTex_[0], volW_, volH_, &e);
    clearColorTarget(historyTex_[1], volW_, volH_, &e);
    historyPrimed_ = false;
}

bool VolumeRenderer::render(const Config& cfg, const SceneCameraFrame& frame,
                            FireSim& sim, NoiseLut& noise, int fullW, int fullH,
                            GLuint sceneColorTex, GLuint sceneDepthTex,
                            uint64_t cameraRevision, std::string* error)
{
    if (!ready_ || !gpu_) {
        if (error) *error = "volume renderer is not initialized";
        return false;
    }
    if (!sim.ready() || !noise.lut.valid() || !sceneColorTex || !sceneDepthTex) {
        if (error) *error = "volume render: missing scene/sim/noise inputs";
        return false;
    }
    if (fullW < 16 || fullH < 16) return true;
    GpuContext& gpu = *gpu_;
    if (!ensureTargets(gpu, cfg, fullW, fullH, error)) return false;

    // Reset history on camera/scene discontinuity and on first use.
    if (!historyPrimed_ || cameraRevision != lastCameraRevision_) {
        resetHistory(gpu);
        lastCameraRevision_ = cameraRevision;
        historyPrimed_ = true;
    }

    const VolumeBlock params = packParams(cfg, frame, sim, volW_, volH_, fullW_, fullH_, frame_);
    const InstancesBlock ib = packInstances(worldConstants(), instances_);
    std::string e;
    if (!gpu.updateBuffer(instancesBuf_, &ib, sizeof(ib), 0, &e)) {
        if (error) *error = "volume instances update: " + e;
        return false;
    }

    const int idx = (int)(frame_ & 1ull);
    bool ok = true;
    // 1) raymarch -> raw
    {
        Pass p(gpu, kMarch_);
        p.label("march");
        p.params(params)
            .sampler(1, sim.gas(0), 1)
            .sampler(2, sim.light(0), 2)
            .sampler(3, sim.lightFar(0), 3)
            .sampler(4, sim.moon(), 4)
            .sampler(5, noise.lut, 5)
            .samplerTexture(6, sceneDepthTex, 6)
            .sampler(7, sim.vis(0), 7)
            .imageTexture(8, rawTex_, GL_RGBA16F)
            .ssbo(9, instancesBuf_)
            .threadgroup(8, 8, 1);
        std::string pe;
        ok = p.dispatchForGrid(volW_, volH_, 1, &pe);
        if (!ok && error) *error = "volume_march dispatch: " + pe;
    }
    // 2) temporal resolve -> history[frame&1] reading history[1-(frame&1)]
    if (ok) {
        Pass p(gpu, kResolve_);
        p.label("march");
        p.params(params)
            .samplerTexture(0, rawTex_, 0)
            .samplerTexture(1, historyTex_[1 - idx], 1)
            .imageTexture(2, historyTex_[idx], GL_RGBA16F)
            .threadgroup(8, 8, 1);
        std::string pe;
        ok = p.dispatchForGrid(volW_, volH_, 1, &pe);
        if (!ok && error) *error = "volume_resolve dispatch: " + pe;
    }
    // 3) scene color copy (full resolution)
    if (ok) {
        Pass p(gpu, kCopy_);
        p.label("march");
        p.samplerTexture(0, sceneColorTex, 0)
            .imageTexture(1, sceneCopyTex_, GL_RGBA16F)
            .threadgroup(8, 8, 1);
        std::string pe;
        ok = p.dispatchForGrid(fullW_, fullH_, 1, &pe);
        if (!ok && error) *error = "volume_scene_copy dispatch: " + pe;
    }
    // 4) lens streak: one bright extraction from the current resolved history
    // + four horizontal blur passes (STEP 1,3,9,27), streak[0]->[1]->[0].
    if (ok) {
        if (cfg.lens.streak > 0.0f) {
            {
                Pass p(gpu, kLensBright_);
                p.label("composite");
                p.samplerTexture(0, sceneCopyTex_, 0)
                    .samplerTexture(1, historyTex_[idx], 1)
                    .imageTexture(2, streakTex_[0], GL_RGBA16F)
                    .threadgroup(8, 8, 1);
                std::string pe;
                ok = p.dispatchForGrid(streakW_, streakH_, 1, &pe);
                if (!ok && error) *error = "lens_bright dispatch: " + pe;
            }
            for (int i = 0; i < 4 && ok; ++i) {
                Pass p(gpu, kLensBlur_[i]);
                p.label("composite");
                p.samplerTexture(0, streakTex_[i % 2], 0)
                    .imageTexture(1, streakTex_[(i + 1) % 2], GL_RGBA16F)
                    .threadgroup(8, 8, 1);
                std::string pe;
                ok = p.dispatchForGrid(streakW_, streakH_, 1, &pe);
                if (!ok && error) *error = "lens_blur dispatch: " + pe;
            }
            streakDirty_ = ok;
        } else if (streakDirty_) {
            std::string ce;
            ok = clearColorTarget(streakTex_[0], streakW_, streakH_, &ce);
            if (ok) streakDirty_ = false;
            else if (error) *error = "lens streak clear: " + ce;
        }
    }
    // 5) full reference volume_composite into the HDR composite target.
    if (ok) {
        Pass p(gpu, kComposite_);
        p.label("composite");
        p.params(params)
            .samplerTexture(0, sceneCopyTex_, 0)
            .samplerTexture(1, historyTex_[idx], 1)
            .sampler(2, noise.noise, 2)
            .samplerTexture(3, streakTex_[0], 3)
            .imageTexture(4, compositeTex_, GL_RGBA16F)
            .threadgroup(8, 8, 1);
        std::string pe;
        ok = p.dispatchForGrid(fullW_, fullH_, 1, &pe);
        if (!ok && error) *error = "volume_composite dispatch: " + pe;
    }
    if (!ok) return false;
    currentHistory_ = idx;
    ++frame_;
    if (error) error->clear();
    return true;
}

bool VolumeRenderer::measure(GpuContext& gpu, VolumeProbeData* out, std::string* error)
{
    if (!out) return false;
    *out = VolumeProbeData{};
    if (!ready_ || !rawTex_ || !historyTex_[0] || !historyTex_[1]) {
        if (error) *error = "volume measure: targets not ready";
        return false;
    }
    GpuContext::SyncScope allowSync(gpu);
    auto readStats = [&](GLuint tex, int w, int h, uint64_t* hash, float* mn, float* mx,
                         float* rgbMax, float* aMin, float* aMax, int* lit,
                         bool* finite, std::string* errOut) -> bool {
        const size_t n = (size_t)w * (size_t)h * 4u;
        std::vector<float> data(n, 0.0f);
        if (!readColorTarget(tex, w, h, data.data(), errOut))
            return false;
        float lo = std::numeric_limits<float>::infinity();
        float hi = -std::numeric_limits<float>::infinity();
        float rgbM = 0.0f;
        float alo = std::numeric_limits<float>::infinity();
        float ahi = -std::numeric_limits<float>::infinity();
        int litN = 0;
        bool fin = true;
        for (size_t i = 0; i + 3 < n; i += 4) {
            const float r = data[i], g = data[i + 1], b = data[i + 2], a = data[i + 3];
            if (!std::isfinite(r) || !std::isfinite(g) || !std::isfinite(b) || !std::isfinite(a))
                fin = false;
            lo = std::min(lo, std::min(std::min(r, g), std::min(b, a)));
            hi = std::max(hi, std::max(std::max(r, g), std::max(b, a)));
            rgbM = std::max(rgbM, std::max(std::max(r, g), b));
            alo = std::min(alo, a);
            ahi = std::max(ahi, a);
            if (std::max(std::max(r, g), b) > 0.001f) ++litN;
        }
        *hash = fnv1a64(data.data(), data.size() * sizeof(float));
        *mn = lo;
        *mx = hi;
        *rgbMax = rgbM;
        *aMin = alo;
        *aMax = ahi;
        *lit = litN;
        *finite = fin;
        return true;
    };
    std::string e;
    VolumeProbeData d;
    d.volumeWidth = volW_;
    d.volumeHeight = volH_;
    d.fullWidth = fullW_;
    d.fullHeight = fullH_;
    d.currentHistory = currentHistory_;
    d.generation = generation_;
    d.frame = frame_;
    if (!readStats(rawTex_, volW_, volH_, &d.rawHash, &d.rawMin, &d.rawMax, &d.rawRgbMax,
                   &d.rawAlphaMin, &d.rawAlphaMax, &d.rawLitPixels, &d.rawFinite, &e) ||
        !readStats(historyTex_[currentHistory_], volW_, volH_, &d.histHash, &d.histMin,
                   &d.histMax, &d.histRgbMax, &d.histAlphaMin, &d.histAlphaMax,
                   &d.histLitPixels, &d.histFinite, &e)) {
        if (error) *error = "volume measure readback: " + e;
        return false;
    }
    d.valid = true;
    *out = d;
    if (error) error->clear();
    return true;
}

bool VolumeRenderer::selfTest(GpuContext& gpu, NoiseLut& noise,
                              VolumeSelfTestReport* out, std::string* error)
{
    if (!out) return false;
    *out = VolumeSelfTestReport{};
    out->ran = true;
    (void)noise;
    auto add = [&](const char* id, bool pass, const std::string& detail) {
        out->cases.push_back(VolumeSelfTestCase{id, pass, detail});
    };
    if (!ready_) {
        add("volume.copy", false, "volume renderer not ready");
        return true;
    }

    // Synthetic 16x16 scene copy: CPU-uploaded RGBA32F 2D source -> RGBA16F
    // 3D field, verifying the scene-copy pass and readback path.
    const int W = 16, H = 16;
    std::vector<float> srcPix((size_t)W * H * 4u);
    for (int y = 0; y < H; ++y) {
        for (int x = 0; x < W; ++x) {
            float* p = &srcPix[((size_t)y * W + x) * 4u];
            p[0] = (float)x / 15.0f;
            p[1] = (float)y / 15.0f;
            p[2] = 0.25f;
            p[3] = 1.0f;
        }
    }
    GLuint srcTex = 0;
    glGenTextures(1, &srcTex);
    glBindTexture(GL_TEXTURE_2D, srcTex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, W, H, 0, GL_RGBA, GL_FLOAT, srcPix.data());
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);

    std::string e;
    GLuint dst = 0;
    bool pass = srcTex != 0 && createColorTarget("vol_selftest_copy", W, H, false, &dst, &e);
    float maxErr = 0.0f;
    int copied = 0;
    if (pass) {
        Pass p(gpu, kCopy_);
        p.label("march");
        p.samplerTexture(0, srcTex, 0)
            .imageTexture(1, dst, GL_RGBA16F)
            .threadgroup(8, 8, 1);
        std::string pe;
        pass = p.dispatchForGrid(W, H, 1, &pe);
        if (!pass && error) *error = "volume.selfTest copy dispatch: " + pe;
        if (pass) {
            std::vector<float> back((size_t)W * H * 4u, 0.0f);
            GpuContext::SyncScope allowSync(gpu);
            pass = readColorTarget(dst, W, H, back.data(), &e);
            if (pass) {
                for (size_t i = 0; i < back.size() && pass; ++i) {
                    if (!std::isfinite(back[i])) pass = false;
                    const float err = std::fabs(back[i] - srcPix[i]);
                    maxErr = std::max(maxErr, err);
                    if (err > 0.01f) pass = false;
                }
                copied = (int)(back.size() / 4u);
            } else if (error) {
                *error = "volume.selfTest copy readback: " + e;
            }
        }
    }
    if (dst) glDeleteTextures(1, &dst);
    if (srcTex) glDeleteTextures(1, &srcTex);
    char buf[256];
    std::snprintf(buf, sizeof buf,
                  "size=%dx%d src=RGBA32F dst=RGBA16F copied=%d max_err=%.5f",
                  W, H, copied, maxErr);
    add("volume.copy", pass, buf);

    // Synthetic temporal resolve: 8x8 raw pattern + history 0.25, blend 0.5;
    // expected = mix(raw, clamp(hist, min3x3(raw), max3x3(raw)), 0.5).
    {
        const int RW = 8, RH = 8;
        std::vector<float> rawPix((size_t)RW * RH * 4u, 0.0f);
        std::vector<float> histPix((size_t)RW * RH * 4u, 0.0f);
        for (int y = 0; y < RH; ++y) {
            for (int x = 0; x < RW; ++x) {
                float* r = &rawPix[((size_t)y * RW + x) * 4u];
                const float v = 0.2f + 0.1f * (float)((x + y) & 3);
                r[0] = v; r[1] = v; r[2] = v; r[3] = 0.25f;
                float* h = &histPix[((size_t)y * RW + x) * 4u];
                h[0] = 0.25f; h[1] = 0.25f; h[2] = 0.25f; h[3] = 0.25f;
            }
        }
        auto makeUploadTex = [&](const std::vector<float>& px) -> GLuint {
            GLuint t = 0;
            glGenTextures(1, &t);
            glBindTexture(GL_TEXTURE_2D, t);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, RW, RH, 0, GL_RGBA, GL_FLOAT, px.data());
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glBindTexture(GL_TEXTURE_2D, 0);
            return t;
        };
        GLuint rawT = makeUploadTex(rawPix);
        GLuint histT = makeUploadTex(histPix);
        GLuint outT = 0;
        std::string re;
        bool rpass = rawT && histT &&
            createColorTarget("vol_selftest_resolve", RW, RH, false, &outT, &re);
        float rMaxErr = 0.0f;
        if (rpass) {
            VolumeBlock vb{};
            vb.clear();
            vb.v[8].w = 0.5f; // history blend
            Pass p(gpu, kResolve_);
            p.label("march");
            p.params(vb)
                .samplerTexture(0, rawT, 0)
                .samplerTexture(1, histT, 1)
                .imageTexture(2, outT, GL_RGBA16F)
                .threadgroup(8, 8, 1);
            rpass = p.dispatchForGrid(RW, RH, 1, &re);
            if (rpass) {
                std::vector<float> back((size_t)RW * RH * 4u, 0.0f);
                GpuContext::SyncScope allowSync(gpu);
                rpass = readColorTarget(outT, RW, RH, back.data(), &re);
                if (rpass) {
                    for (int y = 0; y < RH; ++y) {
                        for (int x = 0; x < RW; ++x) {
                            const size_t ci = ((size_t)y * RW + x) * 4u;
                            float mn = 1e30f, mx = -1e30f;
                            for (int dy = -1; dy <= 1; ++dy) {
                                for (int dx = -1; dx <= 1; ++dx) {
                                    const int nx = std::clamp(x + dx, 0, RW - 1);
                                    const int ny = std::clamp(y + dy, 0, RH - 1);
                                    const float v = rawPix[((size_t)ny * RW + nx) * 4u];
                                    mn = std::min(mn, v);
                                    mx = std::max(mx, v);
                                }
                            }
                            const float cur = rawPix[ci];
                            const float hist = histPix[ci];
                            const float clamped = std::clamp(hist, mn, mx);
                            const float expected = cur * 0.5f + clamped * 0.5f;
                            const float got = back[ci];
                            if (!std::isfinite(got)) rpass = false;
                            rMaxErr = std::max(rMaxErr, std::fabs(got - expected));
                            if (std::fabs(got - expected) > 0.02f) rpass = false;
                        }
                    }
                }
            }
        }
        if (rawT) glDeleteTextures(1, &rawT);
        if (histT) glDeleteTextures(1, &histT);
        if (outT) glDeleteTextures(1, &outT);
        char rbuf[192];
        std::snprintf(rbuf, sizeof rbuf,
                      "size=%dx%d blend=0.5 history_tex=0 clamped=1 max_err=%.5f",
                      RW, RH, rMaxErr);
        add("volume.resolve.unit", rpass, rbuf);
    }

    if (error) error->clear();
    return true;
}

} // namespace labfire

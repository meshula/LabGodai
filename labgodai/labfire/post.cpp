#include "post.h"

#include <labgl/labgl_dispatch.h>
#include <labgl/labgl_redefine.h>
#include <labgl/labgl_rendertarget.h>
#include <labgl_paths.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace labfire {

namespace {

bool setF(labfx_runtime_t* rt, const char* name, float v)
{
    return labfx_runtime_set_uniform(rt, name, GL_FLOAT, &v) == LabFxOK;
}

bool setI(labfx_runtime_t* rt, const char* name, int v)
{
    return labfx_runtime_set_uniform(rt, name, GL_INT, &v) == LabFxOK;
}

int findBufferIndex(labfx_runtime_t* rt, const char* name)
{
    for (int i = 0, n = labfx_runtime_buffer_count(rt); i < n; ++i) {
        const char* bn = labfx_runtime_buffer_name(rt, i);
        if (bn && std::strcmp(bn, name) == 0) return i;
    }
    return -1;
}

} // namespace

bool PostChain::init(const char* graphPath, int fbW, int fbH, std::string* error)
{
    shutdown();
    if (!graphPath || !*graphPath) {
        if (error) *error = "post chain: empty graph path";
        return false;
    }
    fbW_ = std::max(fbW, 1);
    fbH_ = std::max(fbH, 1);
    frameIndex_ = 0;
    tonemap_ = GL_TONEMAP_AGX;
    LabFxParseResult pr = labfx_parse_file(graphPath);
    if (!pr.fx || pr.result != LabFxOK) {
        if (error) *error = std::string("post chain: cannot parse ") + graphPath;
        if (pr.fx) labfx_free(pr.fx);
        return false;
    }
    fx_ = pr.fx;
    LabFxRuntimeResult rr = labfx_runtime_build(fx_, LabFxFrameBufferSize{fbW_, fbH_});
    if (!rr.fx || rr.result != LabFxOK) {
        if (error) *error = std::string("post chain: cannot build runtime for ") + graphPath;
        labfx_free(fx_);
        fx_ = nullptr;
        return false;
    }
    rt_ = rr.fx;
    if (error) error->clear();
    return true;
}

void PostChain::shutdown()
{
    if (rt_) {
        labfx_runtime_t* r = rt_;
        labfx_free_runtime(&r);
        rt_ = nullptr;
    }
    if (fx_) {
        labfx_free(fx_);
        fx_ = nullptr;
    }
    fbW_ = fbH_ = 0;
    frameIndex_ = 0;
}

bool PostChain::resize(int fbW, int fbH, std::string* error)
{
    if (!rt_) {
        if (error) *error = "post chain: not initialized";
        return false;
    }
    fbW_ = std::max(fbW, 1);
    fbH_ = std::max(fbH, 1);
    frameIndex_ = 0;
    const LabFxResultCode rc = labfx_runtime_resize(rt_, LabFxFrameBufferSize{fbW_, fbH_});
    if (rc != LabFxOK) {
        if (error) *error = "post chain: resize failed";
        return false;
    }
    if (error) error->clear();
    return true;
}

bool PostChain::render(const Config& cfg, GLuint hdrTex, int fbW, int fbH,
                       float frameDelta, std::string* error)
{
    if (!ready() || !hdrTex) {
        if (error) *error = "post chain: not ready or no HDR input";
        return false;
    }
    if (fbW != fbW_ || fbH != fbH_) {
        if (!resize(fbW, fbH, error)) return false;
    }
    labfx_runtime_t* rt = rt_;
    const EnvParams& env = cfg.env;
    bool ok = true;
    ok = ok && labfx_runtime_set_uniform(rt, "u_hdr_texture", GL_SAMPLER_2D, &hdrTex) == LabFxOK;

    // Canonical tonemap builtins use EV exposure (pow(2, exposure)); LabFire
    // stores the reference linear tonemap_exposure (AgX 0.5 / ACES 0.833), so
    // convert to EV here.
    const float linearExposure = std::max(env.tonemapExposure, 1.0e-4f);
    const float exposureEv = std::log2(linearExposure);
    ok = ok && setF(rt, "gamma", 2.2f);
    ok = ok && setF(rt, "exposure", exposureEv);
    ok = ok && setF(rt, "exposureCompensation", 0.0f);
    ok = ok && setF(rt, "autoExposure", std::clamp(env.autoExposure, 0.0f, 1.0f));
    ok = ok && setF(rt, "autoExposureSpeed", EnvParams::kAutoExposureSpeed);
    ok = ok && setF(rt, "frameDelta", frameDelta);
    // Night-world calibration (t-fire-world-night): the canonical processor
    // uses a 16x16 log average while Godot's WorldEnv auto exposure averages
    // linear max-channel luminance with a tight sensitivity clamp. On the
    // outdoor night scene the log average is dominated by dark sky/ground, so
    // the old 8x upper clamp washed the sky/ridge pale grey. Cap the upper
    // boost at 1.0 (AgX 0.5 exposure) to match the reference media; lower
    // exposure still kicks in for very bright frames (>~middleGray).
    ok = ok && setF(rt, "exposureMin", 0.1f);
    ok = ok && setF(rt, "exposureMax", 1.0f);
    ok = ok && setF(rt, "luminanceMin", 0.001f);
    // Reference Godot auto-exposure applies AUTO_EXPOSURE_SCALE (0.22) on top
    // of the middle-gray target; the canonical processor has no scale input,
    // so fold it into middleGray (0.25 * 0.22 = 0.055).
    ok = ok && setF(rt, "middleGray",
                    EnvParams::kAutoExposureMid * EnvParams::kAutoExposureScale);
    ok = ok && setI(rt, "frameIndex", (int)std::min<uint32_t>(frameIndex_, 0x7fffffffu));

    const float threshold = env.glowThreshold;
    ok = ok && setF(rt, "bloomThreshold", threshold);
    ok = ok && setF(rt, "bloomKnee", 0.25f * threshold);
    ok = ok && setF(rt, "bloomBlurRadius", 1.0f);
    ok = ok && setF(rt, "bloomLevelWeight", 0.6f);
    ok = ok && setF(rt, "bloomIntensity", env.glowIntensity);

    const GLenum tm = env.tonemap == EnvParams::Tonemap::AgX ? GL_TONEMAP_AGX : GL_TONEMAP_ACES;
    if (tm != tonemap_) {
        labfx_runtime_set_pass_tonemap(rt, "post_tonemap", tm);
        tonemap_ = tm;
    }
    LabFxResultCode rc = labfx_runtime_render(rt);
    // post_exposure is a latency-2 ring buffer; compose reads the previous
    // slot, so the first frame needs one priming render to fill it
    // deterministically (frameIndex still 0: both renders compute the same
    // non-adaptive target).
    if (rc == LabFxOK && frameIndex_ == 0) rc = labfx_runtime_render(rt);
    ++frameIndex_;
    if (!ok || rc != LabFxOK) {
        if (error) *error = "post chain: render/uniform update failed";
        return false;
    }
    if (error) error->clear();
    return true;
}

GLuint PostChain::tonemapTexture() const
{
    if (!rt_) return 0;
    LabFxRuntimeTexture t = labfx_get_buffer_texture(rt_, "post_output", "tonemap");
    return t.result == LabFxOK ? t.texture : 0;
}

bool PostChain::probe(PostProbeData* out, std::string* error) const
{
    if (!out) return false;
    *out = PostProbeData{};
    if (!rt_) {
        if (error) *error = "post chain: not ready";
        return false;
    }
    labfx_runtime_t* rt = rt_;
    PostProbeData d;
    d.programs = labfx_runtime_program_count(rt);
    d.buffers = labfx_runtime_buffer_count(rt);
    d.tonemapAgx = tonemap_ == GL_TONEMAP_AGX;
    LabFxRuntimeTexture tm = labfx_get_buffer_texture(rt, "post_output", "tonemap");
    LabFxRuntimeTexture ex = labfx_get_buffer_texture(rt, "post_exposure", "exposure");
    d.tonemapTex = tm.result == LabFxOK ? tm.texture : 0;
    d.exposureTex = ex.result == LabFxOK ? ex.texture : 0;
    const int oi = findBufferIndex(rt, "post_output");
    const int ei = findBufferIndex(rt, "post_exposure");
    if (oi >= 0) {
        d.tonemapW = labfx_runtime_buffer_width(rt, oi);
        d.tonemapH = labfx_runtime_buffer_height(rt, oi);
    }
    if (ei >= 0) {
        d.exposureW = labfx_runtime_buffer_width(rt, ei);
        d.exposureH = labfx_runtime_buffer_height(rt, ei);
    }
    if (d.exposureTex) {
        GLuint rtName = 0;
        glGenRenderTarget(GL_FALSE, &rtName);
        glRenderTargetTexture(rtName, GL_COLOR_ATTACHMENT0, d.exposureTex);
        float px[4] = {0, 0, 0, 0};
        if (rtName) {
            while (glGetError() != GL_NO_ERROR) {}
            lglReadTarget(rtName, 0, 0, 1, 1, GL_RGBA, GL_FLOAT, px);
            glDeleteRenderTarget(rtName);
        }
        d.exposureValue = px[0];
        d.exposureTarget = px[1];
        d.exposureAvgLum = px[2];
        d.exposureFinite = std::isfinite(px[0]) && std::isfinite(px[1]) &&
                           std::isfinite(px[2]) && px[0] > 0.0f;
    }
    d.valid = d.tonemapTex != 0 && d.tonemapW > 0 && d.tonemapH > 0;
    *out = d;
    if (error) error->clear();
    return d.valid;
}

} // namespace labfire

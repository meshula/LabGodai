#pragma once

// Canonical post chain for LabFire (t-fire-volume-composite).
//
// Wraps the LabFx runtime with assets/labfx/labfire-post.labfx, which bridges
// the LabFire HDR composite texture into the canonical post-processors module
// (bloom/glow, auto exposure, compose, AgX/ACES tonemap). Final LDR output is
// post_output.tonemap (u8x4), presented to the sRGB root by the scene hook.

#include "config.h"

#include <labgl/gl.h>
#include <labfx/labfx.h>

#include <string>

namespace labfire {

struct PostProbeData {
    bool valid = false;
    int programs = 0;
    int buffers = 0;
    GLuint tonemapTex = 0;
    int tonemapW = 0;
    int tonemapH = 0;
    GLuint exposureTex = 0;
    int exposureW = 0;
    int exposureH = 0;
    float exposureValue = 0.0f;
    float exposureTarget = 0.0f;
    float exposureAvgLum = 0.0f;
    bool exposureFinite = false;
    bool tonemapAgx = true;
};

class PostChain {
public:
    PostChain() = default;
    ~PostChain() = default;
    PostChain(const PostChain&) = delete;
    PostChain& operator=(const PostChain&) = delete;

    bool init(const char* graphPath, int fbW, int fbH, std::string* error = nullptr);
    void shutdown();
    bool ready() const { return rt_ != nullptr && fx_ != nullptr; }
    bool resize(int fbW, int fbH, std::string* error = nullptr);
    void resetTimeline() { frameIndex_ = 0; }

    // Renders the full LabFx post graph for one frame from hdrTex.
    bool render(const Config& cfg, GLuint hdrTex, int fbW, int fbH,
                float frameDelta, std::string* error = nullptr);

    GLuint tonemapTexture() const;
    bool probe(PostProbeData* out, std::string* error = nullptr) const;

private:
    labfx_desc_t* fx_ = nullptr;
    labfx_runtime_t* rt_ = nullptr;
    int fbW_ = 0;
    int fbH_ = 0;
    uint32_t frameIndex_ = 0;
    GLenum tonemap_ = GL_TONEMAP_AGX;
};

} // namespace labfire

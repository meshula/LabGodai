#pragma once

// Fire volume raymarch pipeline (t-fire-volume-march).
//
// Ports shaders/compute/volume_march.comp, volume_resolve.comp and
// volume_scene_copy.comp with the pass setup from FireVolumeEffect:
//   reduced volumeRaw (rgba16f) -> temporal resolve into history[frame&1]
//   from history[1-(frame&1)] -> full-res sceneCopy (rgba16f) -> a temporary
//   preview composite (scene * trans + volume rgb) into a full-res 2D HDR
//   texture consumed by the presentation hook. The final reference
//   volume_composite/lens/post chain is t-fire-volume-composite.
//
// Target size rule (contract §5.2): s = min(render_scale, max_width/full.x),
// volume_size = (ceil(full.x*s/8)*8, ceil(full.y*s/8)*8).
// Instances block (contract §6.3): single identity box by default; up to 16
// rigid world->simulation transforms can be supplied with setInstances().

#include "config.h"
#include "gpu.h"
#include "noise_lut.h"
#include "scene_target.h"
#include "sim.h"

#include <cstdint>
#include <string>
#include <vector>

namespace labfire {

struct VolumeInstance {
    Mat4f worldToSim;   // affine inverse of sim->world; identity by default
    int tileIndex = 0;  // simulation grid tile column
};

struct VolumeProbeData {
    int volumeWidth = 0;
    int volumeHeight = 0;
    int fullWidth = 0;
    int fullHeight = 0;
    int currentHistory = 0;
    uint64_t generation = 0;
    uint64_t frame = 0;
    float rawMin = 0.0f;
    float rawMax = 0.0f;
    float rawRgbMax = 0.0f;
    float rawAlphaMin = 0.0f;
    float rawAlphaMax = 0.0f;
    int rawLitPixels = 0;
    uint64_t rawHash = 0;
    bool rawFinite = false;
    float histMin = 0.0f;
    float histMax = 0.0f;
    float histRgbMax = 0.0f;
    float histAlphaMin = 0.0f;
    float histAlphaMax = 0.0f;
    int histLitPixels = 0;
    uint64_t histHash = 0;
    bool histFinite = false;
    bool valid = false;
};

struct VolumeSelfTestCase {
    std::string id;
    bool pass = false;
    std::string detail;
};

struct VolumeSelfTestReport {
    bool ran = false;
    std::vector<VolumeSelfTestCase> cases;
};

class VolumeRenderer {
public:
    VolumeRenderer() = default;
    ~VolumeRenderer() = default;
    VolumeRenderer(const VolumeRenderer&) = delete;
    VolumeRenderer& operator=(const VolumeRenderer&) = delete;

    bool init(GpuContext& gpu, std::string* error = nullptr);
    void shutdown(GpuContext& gpu);
    bool ready() const { return ready_; }

    // Renders one volume frame. Requires scene color/depth textures, the current
    // camera frame, sim fields and noise LUT. cameraRevision triggers history
    // clear on camera/scene discontinuities.
    bool render(const Config& cfg, const SceneCameraFrame& frame,
                FireSim& sim, NoiseLut& noise, int fullW, int fullH,
                GLuint sceneColorTex, GLuint sceneDepthTex,
                uint64_t cameraRevision, std::string* error = nullptr);

    void resetHistory(GpuContext& gpu);
    void setInstances(const std::vector<VolumeInstance>& instances) { instances_ = instances; }

    int volumeWidth() const { return volW_; }
    int volumeHeight() const { return volH_; }
    int fullWidth() const { return fullW_; }
    int fullHeight() const { return fullH_; }
    uint64_t generation() const { return generation_; }
    uint64_t frameCounter() const { return frame_; }
    int currentHistoryIndex() const { return currentHistory_; }
    GLuint compositeTexture() const { return compositeTex_; }
    GLuint streakTexture() const { return streakTex_[0]; }
    int streakWidth() const { return streakW_; }
    int streakHeight() const { return streakH_; }
    GLuint rawTexture() const { return rawTex_; }
    GLuint historyTexture(int i) const { return historyTex_[i & 1]; }
    GLuint sceneCopyTexture() const { return sceneCopyTex_; }

    bool measure(GpuContext& gpu, VolumeProbeData* out, std::string* error = nullptr);
    bool selfTest(GpuContext& gpu, NoiseLut& noise, VolumeSelfTestReport* out,
                  std::string* error = nullptr);

    static void computeTargetSizes(const Preset& preset, int fullW, int fullH,
                                   int* volW, int* volH);
    static VolumeBlock packParams(const Config& cfg, const SceneCameraFrame& frame,
                                  const FireSim& sim, int volW, int volH,
                                  int fullW, int fullH, uint64_t frameCounter);
    static InstancesBlock packInstances(const WorldConstants& wc,
                                        const std::vector<VolumeInstance>& instances);

private:
    bool ensureKernels(GpuContext& gpu, std::string* error);
    bool ensureTargets(GpuContext& gpu, const Config& cfg, int fullW, int fullH,
                       std::string* error);
    void releaseTargets(GpuContext& gpu);
    bool createColorTarget(const char* name, int w, int h, bool linear, GLuint* out,
                           std::string* error);
    bool readColorTarget(GLuint tex, int w, int h, float* out, std::string* error);
    bool clearColorTarget(GLuint tex, int w, int h, std::string* error);

    GpuContext* gpu_ = nullptr;
    Kernel kMarch_;
    Kernel kResolve_;
    Kernel kCopy_;
    Kernel kComposite_;
    Kernel kLensBright_;
    Kernel kLensBlur_[4];
    Kernel kClear_;
    Buffer instancesBuf_;
    std::vector<VolumeInstance> instances_;
    GLuint rawTex_ = 0;
    GLuint historyTex_[2] = {0, 0};
    GLuint sceneCopyTex_ = 0;
    GLuint streakTex_[2] = {0, 0};
    GLuint compositeTex_ = 0;
    int volW_ = 0;
    int volH_ = 0;
    int fullW_ = 0;
    int fullH_ = 0;
    int streakW_ = 0;
    int streakH_ = 0;
    bool streakDirty_ = false;
    uint64_t generation_ = 0;
    uint64_t frame_ = 0;
    uint64_t lastCameraRevision_ = ~uint64_t(0);
    int currentHistory_ = 0;
    bool historyPrimed_ = false;
    bool ready_ = false;
};

} // namespace labfire

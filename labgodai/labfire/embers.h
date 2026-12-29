#pragma once

// GPU embers: compute simulation over an SSBO of particles + instanced
// additive billboard draw (t-fire-embers; port of scripts/sim/embers.gd,
// shaders/particles/embers.gdshader and shaders/spatial/ember_draw.gdshader).
//
// - State: EmberParticle (48 B: position + remaining life, velocity + total
//   life, size random). Count = round(preset.embers * emitter_volume) with
//   emitter_volume in 0.5..2.0 (default 1.05). Capacity is allocated once at
//   round(preset.embers * 2.0) for the current preset base; count changes
//   rebuild the dead initial state deterministically (no sync readbacks).
// - Update: one compute dispatch per simulation frame (step 0 -> dt 0) with
//   sim_dt = steps*SIM_DT, frame_seed = (seed + 7919) % 1000003, sampling the
//   live velocity/noise/body fields (linear clamp / linear repeat as in the
//   reference), Port of the reference emission (impact/jet/glow weights),
//   gas drag + noise flutter + gravity, signed-distance body collision with
//   gradient normal + bounce/friction, and ground bounce.
// - Draw: alien shader with vert_instanced_main; LabGL's glInstancedDrawElements
//   reads the particle buffer as the instance source (lglInstanceTransformsBuffer
//   points the handle at the state SSBO; the unit-quad VBO supplies position/
//   texcoord), camera-facing billboard built from camera right/up uniforms,
//   depth-tested/additive (SRC_ALPHA, ONE), camera-facing blackbody LUT colour.
// - Probe: synchronous state readback only in --probe (EMBERS record: count,
//   emitter_volume, emitted, max_speed, finite, FNV-1a hash of the raw bytes).
// - --no-embers leaves the module uninitialized (count 0, no draw); GL has no
//   compute stage and skips the module.

#include "config.h"
#include "gpu.h"

#include <cstdint>
#include <string>
#include <vector>

namespace labfire {

class Burnable;
class FireSim;
class NoiseLut;

// EmbersParams (10 vec4 = 160 B); see shaders/embers_step.msl field map.
using EmbersBlock = ParamBlock<10>;
static_assert(sizeof(EmbersBlock) == 160, "EmbersParams must be 160 bytes");

// Per-particle state (3 vec4 = 48 B). Keep in sync with embers_step.msl /
// embers_draw.msl EmberParticle.
struct EmberParticle {
    float pos[3] = {0.0f, -100.0f, 0.0f};
    float life = 0.0f;
    float vel[3] = {0.0f, 0.0f, 0.0f};
    float total = 1.0f;
    float sizeRnd = 0.0f;
    float pad[3] = {0.0f, 0.0f, 0.0f};
};
static_assert(sizeof(EmberParticle) == 48, "EmberParticle must be 48 bytes");

struct EmberCollisionStats {
    bool ran = false;
    int insideVolume = 0;
    int nearSurface = 0;   // 0 <= sd - margin*0.5 < 0.08
    int insideSolid = 0;   // sd - margin*0.5 < -0.02
    float minSd = 0.0f;    // minimum (sd - margin*0.5) of live particles in volume
};

struct EmberProbeData {
    int count = 0;
    int capacity = 0;
    float emitterVolume = 0.0f;
    int emitted = 0;
    float maxSpeed = 0.0f;
    bool finite = true;
    uint64_t hash = 0;
    bool valid = false;
    EmberCollisionStats collision;
};

class Embers {
public:
    static constexpr float kMinVolume = 0.5f;
    static constexpr float kMaxVolume = 2.0f;
    static constexpr float kDefaultVolume = 1.05f;

    Embers() = default;
    ~Embers() = default;
    Embers(const Embers&) = delete;
    Embers& operator=(const Embers&) = delete;

    bool init(GpuContext& gpu, const Config& cfg, std::string* error = nullptr);
    void destroy(GpuContext& gpu);
    bool ready() const { return ready_; }
    bool drawEnabled() const { return ready_ && activeCount_ > 0 && drawShader_ != 0; }
    int count() const { return activeCount_; }
    int capacity() const { return capacity_; }
    float emitterVolume() const { return emitterVolume_; }
    uint32_t seed() const { return seed_; }

    // Process step: increments frame_seed once per call and dispatches the
    // particle update when count > 0. `simDt` is steps*SIM_DT (may be 0).
    bool update(GpuContext& gpu, const Config& cfg, FireSim& sim,
                NoiseLut& noise, const Burnable* body, float simDt,
                float fire, float impact, const Vec3& mouth, const Vec3& jetDir,
                float jetSpeed, std::string* error = nullptr);

    // Draw additive instanced billboards into the currently bound scene target
    // (after opaque target/ground, before volume/post). Camera right/up are
    // world-space unit vectors from SceneCameraFrame.
    void draw(const NoiseLut& noise, const float camRight[3], const float camUp[3]);

    // Synchronous state readback (probe/still end only). If `bodyField` (64^3
    // RGBA float body SDF readback) is supplied, also gathers near-body
    // collision statistics for the live particles.
    bool probe(GpuContext& gpu, EmberProbeData* out, std::string* error = nullptr,
               const float* bodyField = nullptr, const Vec3& bodyMin = Vec3{},
               const Vec3& bodySize = Vec3{}, float bodyMargin = 0.0f);

private:
    bool syncCount(GpuContext& gpu, int baseEmbers, float emitterVolume,
                   std::string* error);
    bool resetState(GpuContext& gpu, std::string* error);
    static uint32_t pcg(uint32_t v);

    bool ready_ = false;
    GpuContext* gpu_ = nullptr;
    Kernel stepKernel_;
    GLuint drawShader_ = 0;
    GLuint instHandle_ = 0;
    Buffer stateBuf_;
    Buffer quadVbo_;
    Buffer quadIbo_;
    int capacity_ = 0;
    int activeCount_ = 0;
    int baseEmbers_ = -1;
    float emitterVolume_ = kDefaultVolume;
    uint32_t seed_ = 0;
    uint64_t updates_ = 0;
    bool uniformsInit_ = false;
};

} // namespace labfire

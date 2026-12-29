#pragma once

// LabFire GPU helper layer (t-fire-gpu-layer).
//
// Thin compute plumbing over LabGL's public dispatch APIs:
//   - lglCreateTexture3D / glTexParameteri for 3D fields (contract §4),
//   - lglPrecompileComputeShader / lglWaitComputeShader for authored MSL
//     kernels (entry point compute_main; Metal acceptance target),
//   - lglCreateBuffer / lglMapBuffer for SSBOs and parameter blocks,
//   - lglDispatchCompute and lglComputeShaderReadback for passes,
//   - lglCreateComputeReadback / lglComputeReadbackLatest for async rings,
//   - glGetTexImage / glFinish only in allowed sync phases (probe/pre-roll/
//     still), tracked by the sync-readback counter.
//
// Nothing here is a general engine abstraction: no backend-specific headers,
// no GLSL translation, no hidden pass state. Callers own their fields,
// kernels, buffers and readback rings and release them through this context.
//
// Backend assumptions and limits are documented in docs/gpu-layer.md (LabFire
// repository) and in include/labgl/labgl_texture.h / labgl_compute.h.

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <labgl/labgl_types.h>
#include <labgl/gl.h>
#include <labgl/labgl_texture.h>
#include <labgl/labgl_buffer.h>

namespace labfire {

// ---------------------------------------------------------------------------
// vec4 parameter blocks (contract §6)
// ---------------------------------------------------------------------------

// std140-compatible 16-byte vector. All contract blocks are vec4-only so the
// C++ layout matches the MSL `struct Blk { float4 v[N]; }` layout exactly.
struct Vec4 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float w = 0.0f;
};
static_assert(sizeof(Vec4) == 16, "Vec4 must be 16 bytes (std140 vec4)");

template <int N>
struct ParamBlock {
    static constexpr int kVec4s = N;
    static constexpr size_t kBytes = static_cast<size_t>(N) * 16u;

    Vec4 v[N];

    Vec4& operator[](int i) { return v[i]; }
    const Vec4& operator[](int i) const { return v[i]; }
    void clear() {
        for (int i = 0; i < N; ++i) v[i] = Vec4{};
    }
};

// Contract §6 block aliases and byte sizes. The static_asserts are the
// compile-time half of the probe's data.blocks check.
using SimBlock       = ParamBlock<17>;   // 272
using VolumeBlock    = ParamBlock<13>;   // 208
using InstancesBlock = ParamBlock<65>;   // 1040
using BodyBlock      = ParamBlock<108>;  // 1728
using WavesBlock     = ParamBlock<209>;  // 3344

static_assert(sizeof(SimBlock) == 272, "SimParams must be 272 bytes");
static_assert(sizeof(VolumeBlock) == 208, "VolumeParams must be 208 bytes");
static_assert(sizeof(InstancesBlock) == 1040, "Instances must be 1040 bytes");
static_assert(sizeof(BodyBlock) == 1728, "BodyParams must be 1728 bytes");
static_assert(sizeof(WavesBlock) == 3344, "Waves must be 3344 bytes");

// Runtime mirror of the static assertions for the --probe data.blocks check.
struct ParamBlockInfo {
    const char* name;
    size_t bytes;
    int vec4s;
};

const ParamBlockInfo* paramBlockInfos(size_t& count);
bool validateParamBlocks(std::string* error = nullptr);

// Bytes per texel for the 3D field formats accepted by lglCreateTexture3D.
size_t textureFormatBytesPerTexel(GLenum format);
size_t fieldByteSize(const struct Field3D& field);

// ---------------------------------------------------------------------------
// Kernel descriptions and bindings
// ---------------------------------------------------------------------------

enum class BindingKind { Ssbo, Image, Sampler };

// One required binding a kernel expects to be supplied on every dispatch.
//   Ssbo:    slot = LabGL bindingIndex (0 maps to Metal buffer(1))
//   Image:   slot = writable texture index (Metal texture(slot), GL image unit)
//   Sampler: slot = sampled texture index; samplerSlot = Metal [[sampler(N)]]
struct BindingRequirement {
    BindingKind kind = BindingKind::Ssbo;
    uint32_t slot = 0;
    uint32_t samplerSlot = 0;
};

inline BindingRequirement requireSsbo(uint32_t bindingIndex)
{
    return BindingRequirement{BindingKind::Ssbo, bindingIndex, 0};
}
inline BindingRequirement requireImage(uint32_t textureIndex)
{
    return BindingRequirement{BindingKind::Image, textureIndex, 0};
}
inline BindingRequirement requireSampler(uint32_t textureIndex, uint32_t samplerIndex = 0)
{
    return BindingRequirement{BindingKind::Sampler, textureIndex, samplerIndex};
}

// Kernel declaration. `msl` is complete MSL source (with #include
// <metal_stdlib>, using namespace metal; and kernel void compute_main).
// If paramBlockBytes > 0, the kernel must declare a `constant Blk&` at
// [[buffer(1)]] (LabGL bindingIndex 0) of exactly that byte size; the helper
// adds that expected binding automatically.
struct KernelSpec {
    std::string name;
    std::string msl;
    int paramBlockBytes = 0;
    std::vector<BindingRequirement> bindings;
};

// ---------------------------------------------------------------------------
// Resource handles (move-only; release through GpuContext)
// ---------------------------------------------------------------------------

// 3D field backed by a level-0 LabGL texture created with lglCreateTexture3D.
struct Field3D {
    std::string name;
    GLuint texture = 0;
    int width = 0;
    int height = 0;
    int depth = 0;
    GLenum format = 0;
    GLuint usage = 0;

    Field3D() = default;
    Field3D(const Field3D&) = delete;
    Field3D& operator=(const Field3D&) = delete;
    Field3D(Field3D&& other) noexcept { *this = std::move(other); }
    Field3D& operator=(Field3D&& other) noexcept;
    bool valid() const { return texture != 0; }
};

// Managed buffer (SSBO / parameter / indirect args). Memory is CPU-visible
// through lglMapBuffer on Metal (shared storage) and the GL backend.
struct Buffer {
    std::string name;
    GLuint handle = 0;
    size_t bytes = 0;
    GLuint usage = 0;

    Buffer() = default;
    Buffer(const Buffer&) = delete;
    Buffer& operator=(const Buffer&) = delete;
    Buffer(Buffer&& other) noexcept { *this = std::move(other); }
    Buffer& operator=(Buffer&& other) noexcept;
    bool valid() const { return handle != 0; }
};

// Async compute readback ring (lglCreateComputeReadback).
struct ReadbackRing {
    std::string name;
    GLuint handle = 0;
    size_t bytes = 0;
    unsigned ringSize = 0;

    ReadbackRing() = default;
    ReadbackRing(const ReadbackRing&) = delete;
    ReadbackRing& operator=(const ReadbackRing&) = delete;
    ReadbackRing(ReadbackRing&& other) noexcept { *this = std::move(other); }
    ReadbackRing& operator=(ReadbackRing&& other) noexcept;
    bool valid() const { return handle != 0; }
};

// Compiled MSL compute kernel. Default threadgroup is 4x4x4 (3D fields); pass
// an explicit threadgroup or call setThreadgroup for linear kernels.
struct Kernel {
    std::string name;
    GLuint handle = 0;
    int paramBlockBytes = 0;
    std::vector<BindingRequirement> requirements;
    unsigned threadgroup[3] = {4, 4, 4};
    std::string lastError;

    Kernel() = default;
    Kernel(const Kernel&) = delete;
    Kernel& operator=(const Kernel&) = delete;
    Kernel(Kernel&& other) noexcept { *this = std::move(other); }
    Kernel& operator=(Kernel&& other) noexcept;
    bool valid() const { return handle != 0; }
};

// Two-field ping-pong pair. Chains should end at index 0 (contract §5/§12);
// chainEndsAtZero() lets callers assert that before publishing read().
struct PingPongField {
    Field3D fields[2];
    int current = 0;

    bool valid() const { return fields[0].valid() && fields[1].valid(); }
    Field3D& read() { return fields[current]; }
    Field3D& write() { return fields[current ^ 1]; }
    const Field3D& read() const { return fields[current]; }
    const Field3D& write() const { return fields[current ^ 1]; }
    void flip() { current ^= 1; }
    bool chainEndsAtZero() const { return current == 0; }
};

// ---------------------------------------------------------------------------
// Self-test report
// ---------------------------------------------------------------------------

struct GpuSelfTestCase {
    std::string id;       // e.g. "gpu.fields"
    bool pass = false;
    std::string detail;   // key=value diagnostics
};

struct GpuSelfTestReport {
    bool ran = false;     // false when compute is unavailable (SKIP)
    std::vector<GpuSelfTestCase> cases;
};

// ---------------------------------------------------------------------------
// GpuContext
// ---------------------------------------------------------------------------

struct ResourceCounts {
    int kernels = 0;
    int fields = 0;
    int buffers = 0;
    int readbacks = 0;
    int total() const { return kernels + fields + buffers + readbacks; }
    bool operator==(const ResourceCounts& o) const {
        return kernels == o.kernels && fields == o.fields &&
               buffers == o.buffers && readbacks == o.readbacks;
    }
};

class GpuContext {
public:
    GpuContext();
    ~GpuContext();

    GpuContext(const GpuContext&) = delete;
    GpuContext& operator=(const GpuContext&) = delete;

    // Call after the window/backend context is current. Never fails for a
    // missing compute stage: computeAvailable() reports it and selfTest()
    // returns ran=false so --probe emits SKIP. Returns false only when the
    // context itself is not usable (e.g. called before backend init).
    bool init(std::string* error = nullptr);
    bool ready() const { return ready_; }
    bool computeAvailable() const { return computeAvailable_; }

    // Pass timing hook (labgl_setPassTiming / pushPassName / popPassName).
    void setPassTiming(bool enabled);

    // Synchronous readback policy. Allowed during init/pre-roll/probe/still
    // capture; forbidden (and counted as a violation) in normal frames.
    void setSyncAllowed(bool allowed) { syncAllowed_ = allowed; }
    bool syncAllowed() const { return syncAllowed_; }
    class SyncScope {
    public:
        explicit SyncScope(GpuContext& ctx) : ctx_(ctx), prev_(ctx.syncAllowed()) { ctx_.setSyncAllowed(true); }
        ~SyncScope() { ctx_.setSyncAllowed(prev_); }
        SyncScope(const SyncScope&) = delete;
        SyncScope& operator=(const SyncScope&) = delete;
    private:
        GpuContext& ctx_;
        bool prev_;
    };

    uint64_t syncReadbacksTotal() const { return syncTotal_; }
    uint64_t syncViolations() const { return syncViolations_; }
    uint64_t takeSyncViolations() { uint64_t v = syncViolations_; syncViolations_ = 0; return v; }

    // Frame boundary for parameter buffer lifetime. Call once at the start of
    // each interactive frame (before simulation dispatches) and endFrame()
    // when the frame's dispatches are done. Slots rotate over 3 frames in
    // flight, matching LabGL's present pacing, so param buffers are never
    // overwritten while the GPU may still read them. Outside a frame, param
    // buffers are kept until finishOfflineWork() (pre-roll end / shutdown).
    void beginFrame();
    void endFrame();
    void finishOfflineWork();   // glFinish + release offline param buffers (allowed sync point)

    // ---- fields ----
    Field3D createField3D(const char* name, int width, int height, int depth,
                          GLenum format, GLuint usage = LGL_TEX3D_USAGE_DEFAULT,
                          std::string* error = nullptr);
    void destroyField3D(Field3D& field);
    // Sets the 3D sampler filter (GL_LINEAR/GL_NEAREST) and wrap on all axes
    // (GL_REPEAT/GL_CLAMP_TO_EDGE) for sampled 3D fields (noise = linear
    // repeat; LUT/fields = linear clamp), preserving the current 3D binding.
    bool setFieldSampler(Field3D& field, bool repeat, bool linear,
                         std::string* error = nullptr);
    // Zero-fill through a built-in MSL compute clear (image index 0). Async;
    // the dispatch is ordered before later work in the frame / command queue.
    bool clearField3D(Field3D& field, std::string* error = nullptr);
    // Synchronous field readback (glFinish + glGetTexImage). Counts as a sync
    // readback; use only in allowed phases. `format`/`type` follow GL pairs
    // supported by Metal's staged readback (e.g. RGBA/FLOAT for RGBA16F/RGBA32F,
    // RED/FLOAT for R32F, RG/FLOAT for RG32F, RGBA/UNSIGNED_BYTE for RGBA8).
    bool readFieldSync(Field3D& field, void* dst, size_t dstBytes,
                       GLenum format, GLenum type, std::string* error = nullptr);

    // ---- buffers ----
    static constexpr GLuint kDefaultBufferUsage =
        LGL_BUFFER_COMPUTE_READ | LGL_BUFFER_COMPUTE_WRITE |
        LGL_BUFFER_MAP_READ | LGL_BUFFER_MAP_WRITE;
    Buffer createBuffer(const char* name, size_t bytes,
                        GLuint usage = kDefaultBufferUsage,
                        std::string* error = nullptr);
    void destroyBuffer(Buffer& buffer);
    bool updateBuffer(Buffer& buffer, const void* data, size_t bytes,
                      size_t offset = 0, std::string* error = nullptr);
    // Synchronous buffer readback (glFinish + lglMapBuffer). Counts as a sync
    // readback; allowed only in probe/pre-roll/still phases.
    bool readBufferSync(Buffer& buffer, void* dst, size_t bytes,
                        size_t offset = 0, std::string* error = nullptr);

    // ---- kernels ----
    Kernel createKernel(const KernelSpec& spec, std::string* error = nullptr);
    Kernel createKernelFromFile(const char* name, const char* path,
                                const std::vector<BindingRequirement>& bindings = {},
                                int paramBlockBytes = 0,
                                std::string* error = nullptr);
    void destroyKernel(Kernel& kernel);
    void setThreadgroup(Kernel& kernel, unsigned x, unsigned y, unsigned z);

    // ---- readback rings ----
    ReadbackRing createReadback(const char* name, size_t bytes, unsigned ringSize = 3,
                                std::string* error = nullptr);
    void destroyReadback(ReadbackRing& ring);
    // Non-blocking: copies the most recently completed slot into dst if one
    // exists. Safe in the normal loop (lglComputeReadbackLatest does not wait).
    bool pollReadback(ReadbackRing& ring, void* dst, size_t dstBytes, size_t* outBytes = nullptr);
    // Blocking: glFinish + copy latest completed value. Counts as a sync
    // readback (violation outside allowed phases).
    bool syncReadback(ReadbackRing& ring, void* dst, size_t dstBytes, std::string* error = nullptr);

    // ---- introspection / teardown ----
    ResourceCounts liveResources() const;
    // Destroys every remaining resource in deterministic order:
    // kernels -> readbacks -> buffers -> textures. Returns the number of live
    // user resources it had to release (0 when callers released everything).
    int shutdown();

    const std::string& lastError() const { return lastError_; }
    GpuSelfTestReport selfTest();

private:
    friend class Pass;

    bool stageParamBlock(const void* data, size_t bytes, GLuint* outHandle, std::string* error);
    void recordSync(const char* what);
    bool waitForQueue(std::string* error = nullptr);
    void setError(const std::string& msg, std::string* out = nullptr);
    static void logError(const std::string& msg);

    struct FrameSlot {
        struct Entry {
            GLuint handle = 0;
            size_t size = 0;
        };
        std::vector<Entry> entries;
        size_t cursor = 0;
    };
    static constexpr int kFrameSlots = 3;

    bool ready_ = false;
    bool computeAvailable_ = false;
    bool passTiming_ = false;
    bool inFrame_ = false;
    int frameSlot_ = -1;
    bool syncAllowed_ = true;

    GLuint clearKernel_ = 0;
    unsigned clearThreadgroup_[3] = {4, 4, 4};
    GLuint fenceTexture_ = 0;      // internal 1x1x1 R32F texture for queue fences

    FrameSlot frameSlots_[kFrameSlots];
    std::vector<FrameSlot::Entry> offlineParams_;

    std::vector<std::pair<GLuint, std::string>> kernels_;
    std::vector<std::pair<GLuint, std::string>> fields_;
    std::vector<std::pair<GLuint, std::string>> buffers_;
    std::vector<std::pair<GLuint, std::string>> readbacks_;

    bool quietErrors_ = false;

    uint64_t syncTotal_ = 0;
    uint64_t syncViolations_ = 0;
    std::string lastError_;
};

// ---------------------------------------------------------------------------
// Pass: explicit per-dispatch binding builder
// ---------------------------------------------------------------------------

class Pass {
public:
    Pass(GpuContext& ctx, Kernel& kernel);
    ~Pass() = default;
    Pass(const Pass&) = delete;
    Pass& operator=(const Pass&) = delete;

    // Optional LabGL pass label for GPU timing (--profile stage names).
    Pass& label(const char* name);
    // Override the kernel's threadgroup size for this dispatch.
    Pass& threadgroup(unsigned x, unsigned y, unsigned z);

    // Bind a vec4 parameter block at LabGL bindingIndex 0. Validates the byte
    // size against the kernel's declared paramBlockBytes.
    template <int N>
    Pass& params(const ParamBlock<N>& block) {
        return paramsRaw(block.v, ParamBlock<N>::kBytes, 0);
    }
    Pass& paramsRaw(const void* data, size_t bytes, unsigned bindingIndex = 0);

    Pass& ssbo(unsigned bindingIndex, Buffer& buffer);
    Pass& readback(unsigned bindingIndex, ReadbackRing& ring);

    Pass& image(unsigned textureIndex, Field3D& field, unsigned level = 0);
    Pass& sampler(unsigned textureIndex, Field3D& field, unsigned samplerIndex = 0);
    Pass& imageTexture(unsigned textureIndex, GLuint texture, GLenum format, unsigned level = 0);
    Pass& samplerTexture(unsigned textureIndex, GLuint texture, unsigned samplerIndex = 0);

    bool dispatch(unsigned groupsX, unsigned groupsY, unsigned groupsZ,
                  std::string* error = nullptr);
    bool dispatchForGrid(int width, int height, int depth,
                         std::string* error = nullptr);
    bool dispatchIndirect(Buffer& args, size_t offsetBytes = 0,
                          std::string* error = nullptr);

    const std::string& error() const { return error_; }

private:
    struct Bind {
        BindingKind kind = BindingKind::Ssbo;
        uint32_t slot = 0;
        uint32_t samplerSlot = 0;
        GLuint handle = 0;      // buffer / texture handle
        GLenum format = 0;
        GLuint level = 0;
        bool isReadback = false;
        bool isParam = false;
        size_t bytes = 0;
    };
    static constexpr int kMaxBinds = 24;

    void addBind(const Bind& b);
    void fail(const std::string& msg);
    bool validate(std::string* error);
    bool apply(std::string* error);
    bool finishDispatch(std::string* error);

    GpuContext& ctx_;
    Kernel& kernel_;
    std::string label_;
    unsigned threadgroup_[3] = {0, 0, 0};
    bool hasThreadgroup_ = false;
    Bind binds_[kMaxBinds];
    int bindCount_ = 0;
    bool failed_ = false;
    std::string error_;
};

} // namespace labfire

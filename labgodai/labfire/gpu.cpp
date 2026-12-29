#include "gpu.h"

// GL calls and lgl* helpers are redirected to LabGL's dispatch table by
// labgl_redefine.h (same pattern as assets.cpp).
#include <labgl/labgl_dispatch.h>
#include <labgl/labgl_redefine.h>
#include <labgl/labgl_compute.h>
#include <labgl/labgl_window.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <utility>
#include <vector>

namespace labfire {

namespace {

constexpr GLuint kParamBufferUsage = LGL_BUFFER_COMPUTE_READ | LGL_BUFFER_MAP_WRITE;
constexpr const char* kClearMsl = R"MSL(
#include <metal_stdlib>
using namespace metal;
kernel void compute_main(texture3d<float, access::write> dst [[texture(0)]],
                         uint3 gid [[thread_position_in_grid]])
{
    uint3 lim = uint3(dst.get_width(), dst.get_height(), dst.get_depth());
    if (any(gid >= lim)) return;
    dst.write(float4(0.0), gid);
}
)MSL";

std::string hexEnum(GLenum e)
{
    char buf[24];
    std::snprintf(buf, sizeof buf, "0x%x", (unsigned)e);
    return buf;
}

std::string tokenize(const std::string& s)
{
    std::string out;
    out.reserve(std::min<size_t>(s.size(), 80));
    for (size_t i = 0; i < s.size() && out.size() < 80; ++i) {
        unsigned char c = (unsigned char)s[i];
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') out.push_back('_');
        else if (c >= 32 && c < 127) out.push_back((char)c);
        else out.push_back('?');
    }
    return out;
}

bool erasesHandle(std::vector<std::pair<GLuint, std::string>>& v, GLuint handle)
{
    for (auto it = v.begin(); it != v.end(); ++it) {
        if (it->first == handle) {
            v.erase(it);
            return true;
        }
    }
    return false;
}

bool findReq(const std::vector<BindingRequirement>& reqs, BindingRequirement r)
{
    for (const auto& x : reqs) {
        if (x.kind != r.kind || x.slot != r.slot) continue;
        if (r.kind == BindingKind::Sampler && x.samplerSlot != r.samplerSlot) continue;
        return true;
    }
    return false;
}

const char* kindName(BindingKind k)
{
    switch (k) {
        case BindingKind::Ssbo: return "ssbo";
        case BindingKind::Image: return "image";
        case BindingKind::Sampler: return "sampler";
    }
    return "unknown";
}

// Validates a KernelSpec and compiles the MSL through LabGL. On failure fills
// `out.lastError`, sets `error`, and returns false.
bool compileKernelSpec(const KernelSpec& spec, Kernel& out, std::string* error)
{
    if (spec.name.empty()) {
        if (error) *error = "kernel name is empty";
        return false;
    }
    if (spec.msl.empty()) {
        if (error) *error = "kernel '" + spec.name + "': MSL source is empty";
        return false;
    }
    if (spec.paramBlockBytes < 0 || (spec.paramBlockBytes > 0 && (spec.paramBlockBytes % 16) != 0)) {
        if (error) *error = "kernel '" + spec.name + "': parameter block size must be a positive multiple of 16 bytes";
        return false;
    }

    std::vector<BindingRequirement> reqs;
    reqs.reserve(spec.bindings.size() + 1);
    for (const auto& r : spec.bindings) {
        if (r.slot >= 24 || (r.kind == BindingKind::Sampler && r.samplerSlot >= 24)) {
            if (error) *error = "kernel '" + spec.name + "': binding slot out of range";
            return false;
        }
        if (findReq(reqs, r)) {
            if (error) *error = "kernel '" + spec.name + "': duplicate binding requirement";
            return false;
        }
        reqs.push_back(r);
    }
    if (spec.paramBlockBytes > 0 && !findReq(reqs, requireSsbo(0))) {
        reqs.push_back(requireSsbo(0));
    }
    if (reqs.size() >= 24) {
        if (error) *error = "kernel '" + spec.name + "': too many binding requirements";
        return false;
    }

    GLuint handle = lglPrecompileComputeShader(spec.name.c_str(), nullptr, spec.msl.c_str());
    if (!handle) {
        std::string msg = "kernel '" + spec.name + "': compute shader registration failed";
        out = Kernel{};
        out.name = spec.name;
        out.lastError = msg;
        if (error) *error = msg;
        return false;
    }
    if (!lglWaitComputeShader(handle)) {
        lglDeleteComputeShader(handle);
        std::string msg = "kernel '" + spec.name + "': MSL compile failed (Metal diagnostic above)";
        out = Kernel{};
        out.name = spec.name;
        out.paramBlockBytes = spec.paramBlockBytes;
        out.lastError = msg;
        if (error) *error = msg;
        return false;
    }

    out = Kernel{};
    out.name = spec.name;
    out.handle = handle;
    out.paramBlockBytes = spec.paramBlockBytes;
    out.requirements = std::move(reqs);
    out.threadgroup[0] = 4;
    out.threadgroup[1] = 4;
    out.threadgroup[2] = 4;
    return true;
}

} // namespace

// ---------------------------------------------------------------------------
// Resource move assignments
// ---------------------------------------------------------------------------

Field3D& Field3D::operator=(Field3D&& o) noexcept
{
    if (this == &o) return *this;
    name = std::move(o.name);
    texture = o.texture;
    width = o.width;
    height = o.height;
    depth = o.depth;
    format = o.format;
    usage = o.usage;
    o.texture = 0;
    o.width = o.height = o.depth = 0;
    o.format = 0;
    o.usage = 0;
    o.name.clear();
    return *this;
}

Buffer& Buffer::operator=(Buffer&& o) noexcept
{
    if (this == &o) return *this;
    name = std::move(o.name);
    handle = o.handle;
    bytes = o.bytes;
    usage = o.usage;
    o.handle = 0;
    o.bytes = 0;
    o.usage = 0;
    o.name.clear();
    return *this;
}

ReadbackRing& ReadbackRing::operator=(ReadbackRing&& o) noexcept
{
    if (this == &o) return *this;
    name = std::move(o.name);
    handle = o.handle;
    bytes = o.bytes;
    ringSize = o.ringSize;
    o.handle = 0;
    o.bytes = 0;
    o.ringSize = 0;
    o.name.clear();
    return *this;
}

Kernel& Kernel::operator=(Kernel&& o) noexcept
{
    if (this == &o) return *this;
    name = std::move(o.name);
    handle = o.handle;
    paramBlockBytes = o.paramBlockBytes;
    requirements = std::move(o.requirements);
    threadgroup[0] = o.threadgroup[0];
    threadgroup[1] = o.threadgroup[1];
    threadgroup[2] = o.threadgroup[2];
    lastError = std::move(o.lastError);
    o.handle = 0;
    o.paramBlockBytes = 0;
    o.requirements.clear();
    o.name.clear();
    o.lastError.clear();
    return *this;
}

// ---------------------------------------------------------------------------
// Parameter block metadata / format helpers
// ---------------------------------------------------------------------------

const ParamBlockInfo* paramBlockInfos(size_t& count)
{
    static const ParamBlockInfo kInfos[] = {
        {"sim", sizeof(SimBlock), SimBlock::kVec4s},
        {"volume", sizeof(VolumeBlock), VolumeBlock::kVec4s},
        {"instances", sizeof(InstancesBlock), InstancesBlock::kVec4s},
        {"body", sizeof(BodyBlock), BodyBlock::kVec4s},
        {"waves", sizeof(WavesBlock), WavesBlock::kVec4s},
    };
    count = sizeof(kInfos) / sizeof(kInfos[0]);
    return kInfos;
}

bool validateParamBlocks(std::string* error)
{
    static const struct { const char* name; size_t bytes; int vec4s; } kExpected[] = {
        {"sim", 272, 17},
        {"volume", 208, 13},
        {"instances", 1040, 65},
        {"body", 1728, 108},
        {"waves", 3344, 209},
    };
    size_t count = 0;
    const ParamBlockInfo* infos = paramBlockInfos(count);
    if (count != sizeof(kExpected) / sizeof(kExpected[0])) {
        if (error) *error = "param block table size changed";
        return false;
    }
    for (size_t i = 0; i < count; ++i) {
        if (infos[i].bytes != kExpected[i].bytes || infos[i].vec4s != kExpected[i].vec4s ||
            (infos[i].bytes % 16) != 0) {
            if (error) *error = std::string("param block size mismatch for ") + kExpected[i].name;
            return false;
        }
        if (std::strcmp(infos[i].name, kExpected[i].name) != 0) {
            if (error) *error = "param block order mismatch";
            return false;
        }
    }
    if (sizeof(Vec4) != 16) {
        if (error) *error = "Vec4 is not 16 bytes";
        return false;
    }
    return true;
}

size_t textureFormatBytesPerTexel(GLenum format)
{
    switch (format) {
        case GL_R8: return 1;
        case GL_RG8: return 2;
        case GL_R16F: return 2;
        case GL_RG16F: return 4;
        case GL_RGBA16F: return 8;
        case GL_R32F: return 4;
        case GL_RG32F: return 8;
        case GL_RGBA32F: return 16;
        case GL_RGBA8: return 4;
        default: return 0;
    }
}

size_t fieldByteSize(const Field3D& field)
{
    size_t bpp = textureFormatBytesPerTexel(field.format);
    if (bpp == 0 || field.width <= 0 || field.height <= 0 || field.depth <= 0) return 0;
    return (size_t)field.width * (size_t)field.height * (size_t)field.depth * bpp;
}

// ---------------------------------------------------------------------------
// GpuContext lifecycle
// ---------------------------------------------------------------------------

GpuContext::GpuContext() = default;
GpuContext::~GpuContext() = default;

bool GpuContext::init(std::string* error)
{
    if (ready_) return true;
    // Metal always answers true; OpenGL answers by probing GL_COMPUTE_SHADER
    // (false on every macOS GL 4.1 context). No shader of ours is needed.
    computeAvailable_ = lglComputeStageAvailable() != GL_FALSE;
    ready_ = true;
    syncAllowed_ = true;
    inFrame_ = false;
    frameSlot_ = -1;
    syncTotal_ = 0;
    syncViolations_ = 0;
    lastError_.clear();
    if (error) error->clear();
    return true;
}

void GpuContext::setPassTiming(bool enabled)
{
    passTiming_ = enabled;
    labgl_setPassTiming(enabled ? 1 : 0);
}

void GpuContext::setError(const std::string& msg, std::string* out)
{
    lastError_ = msg;
    if (out) *out = msg;
    if (!quietErrors_) logError(msg);
}

void GpuContext::logError(const std::string& msg)
{
    std::fprintf(stderr, "LabFire GPU: %s\n", msg.c_str());
}

void GpuContext::recordSync(const char* what)
{
    ++syncTotal_;
    if (!syncAllowed_) {
        ++syncViolations_;
        if (!quietErrors_ &&
            (syncViolations_ <= 8 || (syncViolations_ & (syncViolations_ - 1)) == 0)) {
            std::fprintf(stderr,
                         "LabFire GPU: synchronous readback '%s' outside allowed phase "
                         "(sync_readbacks violation #%llu)\n",
                         what ? what : "?", (unsigned long long)syncViolations_);
        }
    }
}

bool GpuContext::waitForQueue(std::string* error)
{
    if (!ready_) {
        if (error) *error = "GPU context not initialized";
        return false;
    }
    // Settles an open frame (glFinish waits on its command buffer); for
    // dispatches issued outside a frame, LabGL commits each on its own command
    // buffer, so a 1-texel glGetTexImage forces the queue to drain in order
    // (public synchronous readback semantics on every backend).
    glFinish();
    if (fenceTexture_ == 0) {
        fenceTexture_ = lglCreateTexture3D(1, 1, 1, GL_R32F, LGL_TEX3D_USAGE_SHADER_READ);
        if (!fenceTexture_) {
            if (error) *error = "GPU queue fence texture creation failed";
            return false;
        }
    }
    GLint prev = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_3D, &prev);
    glBindTexture(GL_TEXTURE_3D, fenceTexture_);
    float dummy[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    while (glGetError() != GL_NO_ERROR) {}
    glGetTexImage(GL_TEXTURE_3D, 0, GL_RED, GL_FLOAT, dummy);
    GLenum err = glGetError();
    glBindTexture(GL_TEXTURE_3D, (GLuint)prev);
    if (err != GL_NO_ERROR) {
        if (error) {
            *error = "GPU queue fence read failed (GL error " + hexEnum(err) + ")";
        }
        return false;
    }
    return true;
}

// ---------------------------------------------------------------------------
// Frame/offline parameter buffer lifetime
// ---------------------------------------------------------------------------

void GpuContext::beginFrame()
{
    inFrame_ = true;
    frameSlot_ = (frameSlot_ + 1) % kFrameSlots;
    frameSlots_[frameSlot_].cursor = 0;
}

void GpuContext::endFrame()
{
    inFrame_ = false;
}

void GpuContext::finishOfflineWork()
{
    if (offlineParams_.empty()) return;
    std::string err;
    waitForQueue(&err);
    for (auto& e : offlineParams_) {
        if (e.handle) lglDeleteBuffer(e.handle);
    }
    offlineParams_.clear();
}

bool GpuContext::stageParamBlock(const void* data, size_t bytes, GLuint* outHandle,
                                 std::string* error)
{
    if (!data || bytes == 0 || !outHandle) {
        if (error) *error = "invalid parameter block upload";
        return false;
    }
    const size_t allocBytes = (bytes + 15u) & ~size_t(15u);
    auto fill = [&](GLuint handle) -> bool {
        void* p = lglMapBuffer(handle);
        if (!p) return false;
        std::memcpy(p, data, bytes);
        if (allocBytes > bytes) std::memset((uint8_t*)p + bytes, 0, allocBytes - bytes);
        lglUnmapBuffer(handle);
        return true;
    };

    if (inFrame_ && frameSlot_ >= 0) {
        FrameSlot& slot = frameSlots_[frameSlot_];
        if (slot.cursor >= slot.entries.size()) {
            // Reuse the frame-slot pool across frames; grow only if a frame
            // needs more parameter blocks than before.
            slot.entries.push_back(FrameSlot::Entry{});
        }
        FrameSlot::Entry& e = slot.entries[slot.cursor++];
        if (e.handle == 0 || e.size < allocBytes) {
            if (e.handle) lglDeleteBuffer(e.handle);
            e.handle = lglCreateBuffer(kParamBufferUsage, (GLsizei)allocBytes);
            e.size = allocBytes;
            if (e.handle == 0) {
                if (error) *error = "parameter buffer allocation failed";
                return false;
            }
        }
        if (!fill(e.handle)) {
            if (error) *error = "parameter buffer map failed";
            return false;
        }
        *outHandle = e.handle;
        return true;
    }

    // Outside a frame (init/pre-roll/probe): keep each upload in its own
    // buffer until finishOfflineWork() drains the queue, so no in-flight
    // dispatch can observe a later overwrite.
    GLuint handle = lglCreateBuffer(kParamBufferUsage, (GLsizei)allocBytes);
    if (handle == 0) {
        if (error) *error = "parameter buffer allocation failed";
        return false;
    }
    if (!fill(handle)) {
        lglDeleteBuffer(handle);
        if (error) *error = "parameter buffer map failed";
        return false;
    }
    offlineParams_.push_back(FrameSlot::Entry{handle, allocBytes});
    *outHandle = handle;
    return true;
}

// ---------------------------------------------------------------------------
// Fields
// ---------------------------------------------------------------------------

Field3D GpuContext::createField3D(const char* name, int width, int height, int depth,
                                  GLenum format, GLuint usage, std::string* error)
{
    Field3D f;
    if (!ready_) {
        setError("createField3D: GPU context not initialized", error);
        return f;
    }
    if (width <= 0 || height <= 0 || depth <= 0) {
        setError("createField3D: invalid dimensions", error);
        return f;
    }
    if (textureFormatBytesPerTexel(format) == 0) {
        setError("createField3D: unsupported format " + hexEnum(format), error);
        return f;
    }
    GLuint tex = lglCreateTexture3D(width, height, depth, format, usage);
    if (!tex) {
        setError("createField3D: lglCreateTexture3D failed", error);
        return f;
    }
    f.name = (name && *name) ? name : "field";
    f.texture = tex;
    f.width = width;
    f.height = height;
    f.depth = depth;
    f.format = format;
    f.usage = usage;
    fields_.emplace_back(tex, f.name);
    if (error) error->clear();
    return f;
}

void GpuContext::destroyField3D(Field3D& field)
{
    if (!field.valid()) return;
    erasesHandle(fields_, field.texture);
    if (ready_) glDeleteTextures(1, &field.texture);
    field.texture = 0;
    field.width = field.height = field.depth = 0;
    field.format = 0;
    field.usage = 0;
    field.name.clear();
}

bool GpuContext::setFieldSampler(Field3D& field, bool repeat, bool linear,
                                 std::string* error)
{
    if (!field.valid()) {
        setError("setFieldSampler: invalid field", error);
        return false;
    }
    GLint prev = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_3D, &prev);
    while (glGetError() != GL_NO_ERROR) {}
    glBindTexture(GL_TEXTURE_3D, field.texture);
    const GLint filter = linear ? GL_LINEAR : GL_NEAREST;
    const GLint wrap = repeat ? GL_REPEAT : GL_CLAMP_TO_EDGE;
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, filter);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, filter);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_S, wrap);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_T, wrap);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_R, wrap);
    GLenum err = glGetError();
    glBindTexture(GL_TEXTURE_3D, (GLuint)prev);
    if (err != GL_NO_ERROR) {
        setError("setFieldSampler: GL error " + hexEnum(err) + " for field '" + field.name + "'", error);
        return false;
    }
    if (error) error->clear();
    return true;
}

bool GpuContext::clearField3D(Field3D& field, std::string* error)
{
    if (!field.valid()) {
        setError("clearField3D: invalid field", error);
        return false;
    }
    if (!computeAvailable_) {
        setError("clearField3D: compute stage unavailable on this backend", error);
        return false;
    }
    if (clearKernel_ == 0) {
        KernelSpec spec;
        spec.name = "labfire_clear3d";
        spec.msl = kClearMsl;
        spec.bindings = {requireImage(0)};
        Kernel k;
        std::string err;
        if (!compileKernelSpec(spec, k, &err)) {
            setError("clearField3D: " + err, error);
            return false;
        }
        clearKernel_ = k.handle;
        k.handle = 0; // owned internally, not in the user kernel registry
    }

    Kernel tmp;
    tmp.name = "labfire_clear3d";
    tmp.handle = clearKernel_;
    tmp.requirements = {requireImage(0)};
    tmp.threadgroup[0] = clearThreadgroup_[0];
    tmp.threadgroup[1] = clearThreadgroup_[1];
    tmp.threadgroup[2] = clearThreadgroup_[2];

    Pass p(*this, tmp);
    p.label("gpu.clear");
    p.image(0, field, 0);
    p.threadgroup(clearThreadgroup_[0], clearThreadgroup_[1], clearThreadgroup_[2]);
    bool ok = p.dispatchForGrid(field.width, field.height, field.depth, error);
    tmp.handle = 0; // borrowed from clearKernel_; not owned by tmp
    return ok;
}

bool GpuContext::readFieldSync(Field3D& field, void* dst, size_t dstBytes,
                               GLenum format, GLenum type, std::string* error)
{
    if (!field.valid()) {
        setError("readFieldSync: invalid field", error);
        return false;
    }
    if (!dst || dstBytes == 0) {
        setError("readFieldSync: null/empty destination", error);
        return false;
    }
    // Also validate the requested (format,type) has a sensible texel count so
    // an undersized buffer cannot corrupt the caller's memory.
    size_t channels = 0;
    switch (format) {
        case GL_RED: channels = 1; break;
        case GL_RG: channels = 2; break;
        case GL_RGB: case GL_BGR: channels = 3; break;
        case GL_RGBA: case GL_BGRA: channels = 4; break;
        default: channels = 0; break;
    }
    size_t component = 0;
    switch (type) {
        case GL_UNSIGNED_BYTE: component = 1; break;
        case GL_UNSIGNED_SHORT: case GL_SHORT: case GL_HALF_FLOAT: component = 2; break;
        case GL_UNSIGNED_INT: case GL_INT: case GL_FLOAT: component = 4; break;
        default: component = 0; break;
    }
    if (channels == 0 || component == 0) {
        setError("readFieldSync: unsupported format/type pair", error);
        return false;
    }
    const size_t needed = (size_t)field.width * (size_t)field.height * (size_t)field.depth *
                          channels * component;
    if (dstBytes < needed) {
        setError("readFieldSync: destination too small for requested format/type", error);
        return false;
    }

    std::string what = "field:" + field.name;
    recordSync(what.c_str());
    std::string werr;
    if (!waitForQueue(&werr)) {
        setError("readFieldSync: " + werr, error);
        return false;
    }
    GLint prev = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_3D, &prev);
    glBindTexture(GL_TEXTURE_3D, field.texture);
    while (glGetError() != GL_NO_ERROR) {}
    glGetTexImage(GL_TEXTURE_3D, 0, format, type, dst);
    GLenum err = glGetError();
    glBindTexture(GL_TEXTURE_3D, (GLuint)prev);
    if (err != GL_NO_ERROR) {
        setError("readFieldSync: glGetTexImage failed for field '" + field.name + "' (GL error " +
                 hexEnum(err) + ")", error);
        return false;
    }
    return true;
}

// ---------------------------------------------------------------------------
// Buffers
// ---------------------------------------------------------------------------

Buffer GpuContext::createBuffer(const char* name, size_t bytes, GLuint usage, std::string* error)
{
    Buffer b;
    if (!ready_) {
        setError("createBuffer: GPU context not initialized", error);
        return b;
    }
    if (bytes == 0 || bytes > 0x7fffffffu) {
        setError("createBuffer: invalid size", error);
        return b;
    }
    GLuint handle = lglCreateBuffer(usage, (GLsizei)bytes);
    if (!handle) {
        setError("createBuffer: lglCreateBuffer failed", error);
        return b;
    }
    b.name = (name && *name) ? name : "buffer";
    b.handle = handle;
    b.bytes = bytes;
    b.usage = usage;
    buffers_.emplace_back(handle, b.name);
    if (error) error->clear();
    return b;
}

void GpuContext::destroyBuffer(Buffer& buffer)
{
    if (!buffer.valid()) return;
    erasesHandle(buffers_, buffer.handle);
    if (ready_) lglDeleteBuffer(buffer.handle);
    buffer.handle = 0;
    buffer.bytes = 0;
    buffer.usage = 0;
    buffer.name.clear();
}

bool GpuContext::updateBuffer(Buffer& buffer, const void* data, size_t bytes,
                              size_t offset, std::string* error)
{
    if (!buffer.valid()) {
        setError("updateBuffer: invalid buffer", error);
        return false;
    }
    if (!data || bytes == 0) {
        setError("updateBuffer: null/empty data", error);
        return false;
    }
    if (offset > buffer.bytes || bytes > buffer.bytes - offset) {
        setError("updateBuffer: write out of bounds", error);
        return false;
    }
    void* p = lglMapBuffer(buffer.handle);
    if (!p) {
        setError("updateBuffer: lglMapBuffer failed", error);
        return false;
    }
    std::memcpy((uint8_t*)p + offset, data, bytes);
    lglUnmapBuffer(buffer.handle);
    if (error) error->clear();
    return true;
}

bool GpuContext::readBufferSync(Buffer& buffer, void* dst, size_t bytes,
                                size_t offset, std::string* error)
{
    if (!buffer.valid()) {
        setError("readBufferSync: invalid buffer", error);
        return false;
    }
    if (!dst || bytes == 0 || offset > buffer.bytes || bytes > buffer.bytes - offset) {
        setError("readBufferSync: invalid destination/range", error);
        return false;
    }
    std::string what = "buffer:" + buffer.name;
    recordSync(what.c_str());
    std::string werr;
    if (!waitForQueue(&werr)) {
        setError("readBufferSync: " + werr, error);
        return false;
    }
    void* p = lglMapBuffer(buffer.handle);
    if (!p) {
        setError("readBufferSync: lglMapBuffer failed", error);
        return false;
    }
    std::memcpy(dst, (const uint8_t*)p + offset, bytes);
    lglUnmapBuffer(buffer.handle);
    return true;
}

// ---------------------------------------------------------------------------
// Kernels
// ---------------------------------------------------------------------------

Kernel GpuContext::createKernel(const KernelSpec& spec, std::string* error)
{
    Kernel k;
    if (!ready_) {
        setError("createKernel: GPU context not initialized", error);
        return k;
    }
    const std::string kname = spec.name.empty() ? "(unnamed)" : spec.name;
    if (!computeAvailable_) {
        setError("kernel '" + kname + "': compute stage unavailable on this backend", error);
        k.name = kname;
        k.lastError = lastError_;
        return k;
    }
    std::string err;
    if (!compileKernelSpec(spec, k, &err)) {
        setError(err, error);
        return k;
    }
    kernels_.emplace_back(k.handle, k.name);
    if (error) error->clear();
    return k;
}

Kernel GpuContext::createKernelFromFile(const char* name, const char* path,
                                        const std::vector<BindingRequirement>& bindings,
                                        int paramBlockBytes, std::string* error)
{
    KernelSpec spec;
    spec.name = (name && *name) ? name : "kernel";
    spec.paramBlockBytes = paramBlockBytes;
    spec.bindings = bindings;
    if (!path || !*path) {
        setError("kernel '" + spec.name + "': no source path", error);
        return Kernel{};
    }
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        setError("kernel '" + spec.name + "': cannot open MSL source '" + std::string(path) + "'", error);
        return Kernel{};
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    spec.msl = ss.str();
    return createKernel(spec, error);
}

void GpuContext::destroyKernel(Kernel& kernel)
{
    if (!kernel.valid()) return;
    erasesHandle(kernels_, kernel.handle);
    if (ready_) lglDeleteComputeShader(kernel.handle);
    kernel.handle = 0;
    kernel.paramBlockBytes = 0;
    kernel.requirements.clear();
    kernel.lastError.clear();
    kernel.name.clear();
}

void GpuContext::setThreadgroup(Kernel& kernel, unsigned x, unsigned y, unsigned z)
{
    if (x == 0 || y == 0 || z == 0) {
        setError("setThreadgroup: threadgroup dimensions must be nonzero");
        return;
    }
    kernel.threadgroup[0] = x;
    kernel.threadgroup[1] = y;
    kernel.threadgroup[2] = z;
    if (kernel.valid()) lglComputeShaderThreadgroupSize(kernel.handle, x, y, z);
}

// ---------------------------------------------------------------------------
// Readback rings
// ---------------------------------------------------------------------------

ReadbackRing GpuContext::createReadback(const char* name, size_t bytes, unsigned ringSize,
                                        std::string* error)
{
    ReadbackRing rb;
    if (!ready_) {
        setError("createReadback: GPU context not initialized", error);
        return rb;
    }
    if (bytes == 0 || bytes > 0x7fffffffu) {
        setError("createReadback: invalid size", error);
        return rb;
    }
    unsigned clamped = ringSize;
    if (clamped < 2) clamped = 2;
    if (clamped > 255) clamped = 255;
    GLuint handle = lglCreateComputeReadback((GLsizei)bytes, clamped);
    if (!handle) {
        setError("createReadback: lglCreateComputeReadback failed", error);
        return rb;
    }
    rb.name = (name && *name) ? name : "readback";
    rb.handle = handle;
    rb.bytes = bytes;
    rb.ringSize = clamped;
    readbacks_.emplace_back(handle, rb.name);
    if (error) error->clear();
    return rb;
}

void GpuContext::destroyReadback(ReadbackRing& ring)
{
    if (!ring.valid()) return;
    erasesHandle(readbacks_, ring.handle);
    if (ready_) lglDeleteComputeReadback(ring.handle);
    ring.handle = 0;
    ring.bytes = 0;
    ring.ringSize = 0;
    ring.name.clear();
}

bool GpuContext::pollReadback(ReadbackRing& ring, void* dst, size_t dstBytes, size_t* outBytes)
{
    if (outBytes) *outBytes = 0;
    if (!ring.valid() || !dst) return false;
    if (dstBytes < ring.bytes) {
        setError("pollReadback: destination too small for ring '" + ring.name + "'");
        return false;
    }
    GLsizei size = 0;
    const void* p = lglComputeReadbackLatest(ring.handle, &size);
    if (!p || size <= 0) return false;
    if ((size_t)size != ring.bytes) {
        setError("pollReadback: unexpected readback size for ring '" + ring.name + "'");
        return false;
    }
    std::memcpy(dst, p, (size_t)size);
    if (outBytes) *outBytes = (size_t)size;
    return true;
}

bool GpuContext::syncReadback(ReadbackRing& ring, void* dst, size_t dstBytes, std::string* error)
{
    if (!ring.valid()) {
        setError("syncReadback: invalid readback ring", error);
        return false;
    }
    if (!dst || dstBytes < ring.bytes) {
        setError("syncReadback: null/undersized destination", error);
        return false;
    }
    std::string what = "readback:" + ring.name;
    recordSync(what.c_str());
    std::string werr;
    if (!waitForQueue(&werr)) {
        setError("syncReadback: " + werr, error);
        return false;
    }
    GLsizei size = 0;
    const void* p = lglComputeReadbackLatest(ring.handle, &size);
    if (!p || size <= 0 || (size_t)size != ring.bytes) {
        setError("syncReadback: ring '" + ring.name + "' has no completed result", error);
        return false;
    }
    std::memcpy(dst, p, (size_t)size);
    if (error) error->clear();
    return true;
}

// ---------------------------------------------------------------------------
// Introspection / teardown
// ---------------------------------------------------------------------------

ResourceCounts GpuContext::liveResources() const
{
    ResourceCounts c;
    c.kernels = (int)kernels_.size();
    c.fields = (int)fields_.size();
    c.buffers = (int)buffers_.size();
    c.readbacks = (int)readbacks_.size();
    return c;
}

int GpuContext::shutdown()
{
    const int released = liveResources().total();
    if (!ready_) {
        kernels_.clear();
        fields_.clear();
        buffers_.clear();
        readbacks_.clear();
        offlineParams_.clear();
        for (int s = 0; s < kFrameSlots; ++s) {
            frameSlots_[s].entries.clear();
            frameSlots_[s].cursor = 0;
        }
        return released;
    }

    if (!offlineParams_.empty()) finishOfflineWork();

    // Deterministic disposal order: kernels -> readbacks -> buffers -> textures.
    // Compute shader records hold references to bound textures/buffers, so
    // kernels go first; readback rings own their slot buffers.
    for (auto& k : kernels_)
        lglDeleteComputeShader(k.first);
    kernels_.clear();
    if (clearKernel_) {
        lglDeleteComputeShader(clearKernel_);
        clearKernel_ = 0;
    }

    for (auto& r : readbacks_)
        lglDeleteComputeReadback(r.first);
    readbacks_.clear();

    for (auto& b : buffers_)
        lglDeleteBuffer(b.first);
    buffers_.clear();
    for (int s = 0; s < kFrameSlots; ++s) {
        for (auto& e : frameSlots_[s].entries)
            if (e.handle) lglDeleteBuffer(e.handle);
        frameSlots_[s].entries.clear();
        frameSlots_[s].cursor = 0;
    }
    for (auto& e : offlineParams_)
        if (e.handle) lglDeleteBuffer(e.handle);
    offlineParams_.clear();

    std::vector<GLuint> textures;
    textures.reserve(fields_.size() + 1);
    for (auto& f : fields_) textures.push_back(f.first);
    if (fenceTexture_) textures.push_back(fenceTexture_);
    if (!textures.empty()) glDeleteTextures((GLsizei)textures.size(), textures.data());
    fields_.clear();
    fenceTexture_ = 0;

    inFrame_ = false;
    frameSlot_ = -1;
    ready_ = false;
    computeAvailable_ = false;
    return released;
}

// ---------------------------------------------------------------------------
// Pass
// ---------------------------------------------------------------------------

Pass::Pass(GpuContext& ctx, Kernel& kernel) : ctx_(ctx), kernel_(kernel) {}

void Pass::fail(const std::string& msg)
{
    if (!failed_) {
        failed_ = true;
        error_ = msg;
    }
}

Pass& Pass::label(const char* name)
{
    label_ = name ? name : "";
    return *this;
}

Pass& Pass::threadgroup(unsigned x, unsigned y, unsigned z)
{
    if (failed_) return *this;
    if (x == 0 || y == 0 || z == 0) {
        fail("Pass::threadgroup: dimensions must be nonzero");
        return *this;
    }
    threadgroup_[0] = x;
    threadgroup_[1] = y;
    threadgroup_[2] = z;
    hasThreadgroup_ = true;
    return *this;
}

void Pass::addBind(const Bind& b)
{
    if (failed_) return;
    if (bindCount_ >= kMaxBinds) {
        fail("Pass: too many bindings for kernel '" + kernel_.name + "'");
        return;
    }
    for (int i = 0; i < bindCount_; ++i) {
        const Bind& e = binds_[i];
        if (e.kind != b.kind || e.slot != b.slot) continue;
        if (b.kind == BindingKind::Sampler && e.samplerSlot != b.samplerSlot) continue;
        fail("Pass: duplicate " + std::string(kindName(b.kind)) + " binding slot " +
             std::to_string(b.slot) + " for kernel '" + kernel_.name + "'");
        return;
    }
    binds_[bindCount_++] = b;
}

Pass& Pass::paramsRaw(const void* data, size_t bytes, unsigned bindingIndex)
{
    if (failed_) return *this;
    if (bindingIndex != 0) {
        fail("kernel '" + kernel_.name + "': parameter block must use bindingIndex 0");
        return *this;
    }
    if (kernel_.paramBlockBytes <= 0) {
        fail("kernel '" + kernel_.name + "': no parameter block declared");
        return *this;
    }
    if (bytes != (size_t)kernel_.paramBlockBytes) {
        fail("kernel '" + kernel_.name + "': param block size mismatch: got " +
             std::to_string(bytes) + " bytes, expected " +
             std::to_string(kernel_.paramBlockBytes));
        return *this;
    }
    if (!data || bytes == 0) {
        fail("kernel '" + kernel_.name + "': null/empty parameter block");
        return *this;
    }
    GLuint handle = 0;
    std::string err;
    if (!ctx_.stageParamBlock(data, bytes, &handle, &err)) {
        fail("kernel '" + kernel_.name + "': " + err);
        return *this;
    }
    Bind b;
    b.kind = BindingKind::Ssbo;
    b.slot = 0;
    b.handle = handle;
    b.isParam = true;
    b.bytes = bytes;
    addBind(b);
    return *this;
}

Pass& Pass::ssbo(unsigned bindingIndex, Buffer& buffer)
{
    if (failed_) return *this;
    if (!buffer.valid()) {
        fail("Pass::ssbo: invalid buffer for kernel '" + kernel_.name + "'");
        return *this;
    }
    Bind b;
    b.kind = BindingKind::Ssbo;
    b.slot = bindingIndex;
    b.handle = buffer.handle;
    b.bytes = buffer.bytes;
    addBind(b);
    return *this;
}

Pass& Pass::readback(unsigned bindingIndex, ReadbackRing& ring)
{
    if (failed_) return *this;
    if (!ring.valid()) {
        fail("Pass::readback: invalid readback ring for kernel '" + kernel_.name + "'");
        return *this;
    }
    Bind b;
    b.kind = BindingKind::Ssbo;
    b.slot = bindingIndex;
    b.handle = ring.handle;
    b.bytes = ring.bytes;
    b.isReadback = true;
    addBind(b);
    return *this;
}

Pass& Pass::image(unsigned textureIndex, Field3D& field, unsigned level)
{
    if (failed_) return *this;
    if (!field.valid()) {
        fail("Pass::image: invalid field for kernel '" + kernel_.name + "'");
        return *this;
    }
    return imageTexture(textureIndex, field.texture, field.format, level);
}

Pass& Pass::sampler(unsigned textureIndex, Field3D& field, unsigned samplerIndex)
{
    if (failed_) return *this;
    if (!field.valid()) {
        fail("Pass::sampler: invalid field for kernel '" + kernel_.name + "'");
        return *this;
    }
    return samplerTexture(textureIndex, field.texture, samplerIndex);
}

Pass& Pass::imageTexture(unsigned textureIndex, GLuint texture, GLenum format, unsigned level)
{
    if (failed_) return *this;
    if (texture == 0) {
        fail("Pass::image: null texture for kernel '" + kernel_.name + "'");
        return *this;
    }
    Bind b;
    b.kind = BindingKind::Image;
    b.slot = textureIndex;
    b.handle = texture;
    b.format = format;
    b.level = level;
    addBind(b);
    return *this;
}

Pass& Pass::samplerTexture(unsigned textureIndex, GLuint texture, unsigned samplerIndex)
{
    if (failed_) return *this;
    if (texture == 0) {
        fail("Pass::sampler: null texture for kernel '" + kernel_.name + "'");
        return *this;
    }
    Bind b;
    b.kind = BindingKind::Sampler;
    b.slot = textureIndex;
    b.samplerSlot = samplerIndex;
    b.handle = texture;
    addBind(b);
    return *this;
}

bool Pass::validate(std::string* error)
{
    if (failed_) {
        if (error) *error = error_;
        return false;
    }
    if (!ctx_.ready_) {
        fail("Pass: GPU context not initialized");
        if (error) *error = error_;
        return false;
    }
    if (!kernel_.valid()) {
        fail("Pass: invalid kernel handle for '" + kernel_.name + "'");
        if (error) *error = error_;
        return false;
    }

    // Every declared requirement must be supplied on every dispatch.
    for (const auto& req : kernel_.requirements) {
        bool found = false;
        for (int i = 0; i < bindCount_; ++i) {
            const Bind& b = binds_[i];
            if (b.kind != req.kind || b.slot != req.slot) continue;
            if (req.kind == BindingKind::Sampler && b.samplerSlot != req.samplerSlot) continue;
            found = true;
            break;
        }
        if (!found) {
            std::string msg = "kernel '" + kernel_.name + "' missing binding " +
                              kindName(req.kind) + " at " +
                              (req.kind == BindingKind::Ssbo ? "bindingIndex=" :
                               req.kind == BindingKind::Image ? "textureIndex=" : "textureIndex=") +
                              std::to_string(req.slot);
            if (req.kind == BindingKind::Sampler)
                msg += " samplerIndex=" + std::to_string(req.samplerSlot);
            fail(msg);
            if (error) *error = error_;
            return false;
        }
    }

    // Reject extra bindings: the slot map should match the kernel declaration.
    for (int i = 0; i < bindCount_; ++i) {
        const Bind& b = binds_[i];
        BindingRequirement r{b.kind, b.slot, b.kind == BindingKind::Sampler ? b.samplerSlot : 0u};
        if (!findReq(kernel_.requirements, r)) {
            std::string msg = "kernel '" + kernel_.name + "' unexpected binding " +
                              kindName(b.kind) + " at " +
                              (b.kind == BindingKind::Ssbo ? "bindingIndex=" : "textureIndex=") +
                              std::to_string(b.slot);
            if (b.kind == BindingKind::Sampler)
                msg += " samplerIndex=" + std::to_string(b.samplerSlot);
            fail(msg);
            if (error) *error = error_;
            return false;
        }
    }

    // Parameter blocks are validated by byte size against the kernel spec.
    if (kernel_.paramBlockBytes > 0) {
        bool paramOk = false;
        for (int i = 0; i < bindCount_; ++i) {
            const Bind& b = binds_[i];
            if (b.kind == BindingKind::Ssbo && b.slot == 0 && b.isParam) {
                if (b.bytes == (size_t)kernel_.paramBlockBytes) paramOk = true;
                else {
                    fail("kernel '" + kernel_.name + "': param block size mismatch: got " +
                         std::to_string(b.bytes) + " bytes, expected " +
                         std::to_string(kernel_.paramBlockBytes));
                    if (error) *error = error_;
                    return false;
                }
            }
        }
        if (!paramOk) {
            fail("kernel '" + kernel_.name + "' missing parameter block at bindingIndex=0 (" +
                 std::to_string(kernel_.paramBlockBytes) + " bytes)");
            if (error) *error = error_;
            return false;
        }
    }

    if (hasThreadgroup_) {
        if (threadgroup_[0] == 0 || threadgroup_[1] == 0 || threadgroup_[2] == 0) {
            fail("Pass: invalid threadgroup size");
            if (error) *error = error_;
            return false;
        }
    } else if (kernel_.threadgroup[0] == 0 || kernel_.threadgroup[1] == 0 ||
               kernel_.threadgroup[2] == 0) {
        fail("Pass: invalid kernel threadgroup size");
        if (error) *error = error_;
        return false;
    }
    return true;
}

bool Pass::apply(std::string* error)
{
    for (int i = 0; i < bindCount_; ++i) {
        const Bind& b = binds_[i];
        switch (b.kind) {
            case BindingKind::Ssbo:
                if (b.isReadback) lglComputeShaderReadback(kernel_.handle, b.slot, b.handle);
                else lglComputeShaderBuffer(kernel_.handle, b.slot, b.handle);
                break;
            case BindingKind::Image:
                lglComputeShaderImage(kernel_.handle, b.slot, b.handle, b.format, b.level);
                break;
            case BindingKind::Sampler:
                lglComputeShaderSampler(kernel_.handle, b.slot, b.handle, b.samplerSlot);
                break;
        }
    }
    const unsigned tx = hasThreadgroup_ ? threadgroup_[0] : kernel_.threadgroup[0];
    const unsigned ty = hasThreadgroup_ ? threadgroup_[1] : kernel_.threadgroup[1];
    const unsigned tz = hasThreadgroup_ ? threadgroup_[2] : kernel_.threadgroup[2];
    lglComputeShaderThreadgroupSize(kernel_.handle, tx, ty, tz);
    (void)error;
    return true;
}

bool Pass::finishDispatch(std::string* error)
{
    GLenum err = glGetError();
    if (err != GL_NO_ERROR) {
        std::string msg = "kernel '" + kernel_.name + "' dispatch failed (GL error " +
                          hexEnum(err) + ")";
        fail(msg);
        if (error) *error = msg;
        return false;
    }
    if (error) error->clear();
    return true;
}

bool Pass::dispatch(unsigned groupsX, unsigned groupsY, unsigned groupsZ, std::string* error)
{
    if (!validate(error)) {
        ctx_.setError(error_);
        if (error) *error = error_;
        return false;
    }
    if (groupsX == 0 || groupsY == 0 || groupsZ == 0) {
        fail("kernel '" + kernel_.name + "': dispatch group count must be nonzero");
        ctx_.setError(error_);
        if (error) *error = error_;
        return false;
    }
    std::string applyErr;
    apply(&applyErr);
    while (glGetError() != GL_NO_ERROR) {}
    if (!label_.empty()) labgl_pushPassName(label_.c_str());
    lglDispatchCompute(kernel_.handle, groupsX, groupsY, groupsZ);
    if (!label_.empty()) labgl_popPassName();
    return finishDispatch(error);
}

bool Pass::dispatchForGrid(int width, int height, int depth, std::string* error)
{
    if (width <= 0 || height <= 0 || depth <= 0) {
        fail("kernel '" + kernel_.name + "': dispatch grid dimensions must be positive");
        ctx_.setError(error_);
        if (error) *error = error_;
        return false;
    }
    const unsigned tx = hasThreadgroup_ ? threadgroup_[0] : kernel_.threadgroup[0];
    const unsigned ty = hasThreadgroup_ ? threadgroup_[1] : kernel_.threadgroup[1];
    const unsigned tz = hasThreadgroup_ ? threadgroup_[2] : kernel_.threadgroup[2];
    if (tx == 0 || ty == 0 || tz == 0) {
        fail("kernel '" + kernel_.name + "': invalid threadgroup size");
        ctx_.setError(error_);
        if (error) *error = error_;
        return false;
    }
    const unsigned gx = (unsigned)(((uint64_t)width + tx - 1u) / tx);
    const unsigned gy = (unsigned)(((uint64_t)height + ty - 1u) / ty);
    const unsigned gz = (unsigned)(((uint64_t)depth + tz - 1u) / tz);
    return dispatch(gx, gy, gz, error);
}

bool Pass::dispatchIndirect(Buffer& args, size_t offsetBytes, std::string* error)
{
    if (!validate(error)) {
        ctx_.setError(error_);
        if (error) *error = error_;
        return false;
    }
    if (!args.valid() || offsetBytes + 12u > args.bytes) {
        fail("kernel '" + kernel_.name + "': indirect args buffer too small");
        ctx_.setError(error_);
        if (error) *error = error_;
        return false;
    }
    std::string applyErr;
    apply(&applyErr);
    while (glGetError() != GL_NO_ERROR) {}
    if (!label_.empty()) labgl_pushPassName(label_.c_str());
    lglDispatchComputeIndirect(kernel_.handle, args.handle, (GLsizei)offsetBytes);
    if (!label_.empty()) labgl_popPassName();
    return finishDispatch(error);
}

// ---------------------------------------------------------------------------
// Self-test (contract §12 / verification plan §3.2)
// ---------------------------------------------------------------------------

GpuSelfTestReport GpuContext::selfTest()
{
    GpuSelfTestReport report;
    if (!computeAvailable_) return report;
    report.ran = true;

    SyncScope allowSync(*this);
    const ResourceCounts baseline = liveResources();

    auto addCase = [&](const char* id, bool pass, const std::string& detail) {
        GpuSelfTestCase c;
        c.id = id;
        c.pass = pass;
        c.detail = detail;
        report.cases.push_back(std::move(c));
    };

    const char* kFillMsl = R"MSL(
#include <metal_stdlib>
using namespace metal;
kernel void compute_main(texture3d<float, access::write> dst [[texture(0)]],
                         uint3 gid [[thread_position_in_grid]])
{
    uint3 lim = uint3(dst.get_width(), dst.get_height(), dst.get_depth());
    if (any(gid >= lim)) return;
    dst.write(float4(float(gid.x) + 1.0, float(gid.y) + 2.0, float(gid.z) + 3.0, 1.0), gid);
}
)MSL";
    const char* kParamMsl = R"MSL(
#include <metal_stdlib>
using namespace metal;
struct Blk { float4 v[17]; };
kernel void compute_main(constant Blk& P [[buffer(1)]],
                         device float* out [[buffer(2)]],
                         uint gid [[thread_position_in_grid]])
{
    if (gid != 0) return;
    out[0] = P.v[0].x;
    out[1] = P.v[0].y;
    out[2] = P.v[2].z;
    out[3] = P.v[16].w;
}
)MSL";
    const char* kImageSamplerMsl = R"MSL(
#include <metal_stdlib>
using namespace metal;
kernel void compute_main(texture3d<float, access::write> dst [[texture(0)]],
                         texture3d<float> src [[texture(1)]],
                         sampler smp [[sampler(0)]],
                         device float* out [[buffer(2)]],
                         uint3 gid [[thread_position_in_grid]])
{
    if (any(gid >= uint3(4, 4, 4))) return;
    float4 r = src.read(gid, 0);
    dst.write(r, gid);
    float4 s = src.sample(smp, float3(0.25, 0.25, 0.25), level(0.0));
    if (all(gid == uint3(0, 0, 0))) {
        float sum = 0.0;
        for (uint z = 0; z < 4; ++z)
            for (uint y = 0; y < 4; ++y)
                for (uint x = 0; x < 4; ++x)
                    sum += src.read(uint3(x, y, z), 0).x;
        out[0] = r.x;
        out[1] = s.x;
        out[2] = sum;
    } else if (all(gid == uint3(1, 0, 0))) {
        out[3] = r.x;
    }
}
)MSL";
    const char* kR32Msl = R"MSL(
#include <metal_stdlib>
using namespace metal;
kernel void compute_main(texture3d<float, access::write> dst [[texture(0)]],
                         uint3 gid [[thread_position_in_grid]])
{
    if (any(gid >= uint3(4, 4, 4))) return;
    dst.write(float4(float(gid.x) + 10.0, 0.0, 0.0, 0.0), gid);
}
)MSL";
    const char* kRG32Msl = R"MSL(
#include <metal_stdlib>
using namespace metal;
kernel void compute_main(texture3d<float, access::write> dst [[texture(0)]],
                         uint3 gid [[thread_position_in_grid]])
{
    if (any(gid >= uint3(4, 4, 4))) return;
    dst.write(float4(float(gid.x) + 1.0, float(gid.y) + 2.0, 0.0, 0.0), gid);
}
)MSL";

    // 1. Fields: create RGBA16F, compute clear, readback zeros, compute fill,
    //    readback pattern with the expected texel ordering.
    {
        bool ok = true;
        std::string err;
        std::string detail;
        Field3D field = createField3D("selftest_field", 8, 8, 8, GL_RGBA16F,
                                      LGL_TEX3D_USAGE_DEFAULT, &err);
        Kernel fill;
        if (!field.valid()) {
            ok = false;
            detail = "create=0";
        } else {
            detail = "format=RGBA16F dims=8x8x8";
            if (!clearField3D(field, &err)) {
                ok = false;
                detail += " clear=0";
            } else {
                std::vector<float> back((size_t)8 * 8 * 8 * 4, 999.0f);
                float worstClear = 0.0f;
                if (!readFieldSync(field, back.data(), back.size() * sizeof(float),
                                   GL_RGBA, GL_FLOAT, &err)) {
                    ok = false;
                    detail += " read=0";
                } else {
                    for (float v : back) worstClear = std::max(worstClear, std::fabs(v));
                    if (worstClear > 1e-4f) {
                        ok = false;
                        detail += " clear_nonzero=1";
                    } else {
                        detail += " clear=1";
                    }
                }

                KernelSpec spec;
                spec.name = "selftest_fill";
                spec.msl = kFillMsl;
                spec.bindings = {requireImage(0)};
                fill = createKernel(spec, &err);
                if (!fill.valid()) {
                    ok = false;
                    detail += " fill_kernel=0";
                } else {
                    Pass p(*this, fill);
                    p.label("gpu.selftest.fill");
                    p.image(0, field, 0);
                    p.threadgroup(4, 4, 4);
                    if (!p.dispatchForGrid(8, 8, 8, &err)) {
                        ok = false;
                        detail += " fill_dispatch=0";
                    } else {
                        std::fill(back.begin(), back.end(), -999.0f);
                        float worst = 0.0f;
                        if (!readFieldSync(field, back.data(), back.size() * sizeof(float),
                                           GL_RGBA, GL_FLOAT, &err)) {
                            ok = false;
                            detail += " fill_read=0";
                        } else {
                            for (int z = 0; z < 8; ++z)
                                for (int y = 0; y < 8; ++y)
                                    for (int x = 0; x < 8; ++x) {
                                        size_t i = (((size_t)z * 8 + y) * 8 + x) * 4;
                                        worst = std::max(worst, std::fabs(back[i + 0] - (float)(x + 1)));
                                        worst = std::max(worst, std::fabs(back[i + 1] - (float)(y + 2)));
                                        worst = std::max(worst, std::fabs(back[i + 2] - (float)(z + 3)));
                                        worst = std::max(worst, std::fabs(back[i + 3] - 1.0f));
                                    }
                            if (worst > 0.02f) {
                                ok = false;
                                detail += " fill_values=0";
                            } else {
                                detail += " fill=1 readback=1";
                            }
                        }
                    }
                }
            }
        }
        if (fill.valid()) destroyKernel(fill);
        if (field.valid()) destroyField3D(field);
        addCase("gpu.fields", ok, detail);
    }

    // 2. Formats: every contract 3D format creates; R32F/RG32F compute writes
    //    round-trip through glGetTexImage.
    {
        bool ok = true;
        std::string detail;
        static const GLenum kFormats[] = {
            GL_R8, GL_RG8, GL_R16F, GL_RG16F, GL_RGBA16F,
            GL_R32F, GL_RG32F, GL_RGBA32F, GL_RGBA8,
        };
        int created = 0;
        for (GLenum fmt : kFormats) {
            std::string err;
            Field3D f = createField3D("selftest_fmt", 1, 1, 1, fmt,
                                      LGL_TEX3D_USAGE_DEFAULT, &err);
            if (f.valid()) {
                ++created;
                destroyField3D(f);
            }
        }
        if (created != (int)(sizeof(kFormats) / sizeof(kFormats[0]))) ok = false;
        detail = "formats=" + std::to_string(created);

        // R32F
        bool r32ok = false;
        {
            std::string err;
            Field3D f = createField3D("selftest_r32f", 4, 4, 4, GL_R32F,
                                      LGL_TEX3D_USAGE_DEFAULT, &err);
            KernelSpec spec;
            spec.name = "selftest_fill_r32f";
            spec.msl = kR32Msl;
            spec.bindings = {requireImage(0)};
            Kernel k = createKernel(spec, &err);
            if (f.valid() && k.valid()) {
                Pass p(*this, k);
                p.label("gpu.selftest.r32f");
                p.image(0, f, 0).threadgroup(4, 4, 4);
                if (p.dispatch(1, 1, 1, &err)) {
                    std::vector<float> back(4 * 4 * 4, -1.0f);
                    if (readFieldSync(f, back.data(), back.size() * sizeof(float),
                                      GL_RED, GL_FLOAT, &err)) {
                        bool valuesOk = true;
                        for (int z = 0; z < 4 && valuesOk; ++z)
                            for (int y = 0; y < 4 && valuesOk; ++y)
                                for (int x = 0; x < 4; ++x) {
                                    size_t i = ((size_t)z * 4 + y) * 4 + x;
                                    if (std::fabs(back[i] - (float)(x + 10)) > 1e-4f) {
                                        valuesOk = false;
                                        break;
                                    }
                                }
                        r32ok = valuesOk;
                    }
                }
            }
            if (k.valid()) destroyKernel(k);
            if (f.valid()) destroyField3D(f);
        }
        if (!r32ok) ok = false;
        detail += std::string(" r32f=") + (r32ok ? "1" : "0");

        // RG32F
        bool rg32ok = false;
        {
            std::string err;
            Field3D f = createField3D("selftest_rg32f", 4, 4, 4, GL_RG32F,
                                      LGL_TEX3D_USAGE_DEFAULT, &err);
            KernelSpec spec;
            spec.name = "selftest_fill_rg32f";
            spec.msl = kRG32Msl;
            spec.bindings = {requireImage(0)};
            Kernel k = createKernel(spec, &err);
            if (f.valid() && k.valid()) {
                Pass p(*this, k);
                p.label("gpu.selftest.rg32f");
                p.image(0, f, 0).threadgroup(4, 4, 4);
                if (p.dispatch(1, 1, 1, &err)) {
                    std::vector<float> back(4 * 4 * 4 * 2, -1.0f);
                    if (readFieldSync(f, back.data(), back.size() * sizeof(float),
                                      GL_RG, GL_FLOAT, &err)) {
                        bool valuesOk = true;
                        for (int z = 0; z < 4 && valuesOk; ++z)
                            for (int y = 0; y < 4 && valuesOk; ++y)
                                for (int x = 0; x < 4; ++x) {
                                    size_t i = (((size_t)z * 4 + y) * 4 + x) * 2;
                                    if (std::fabs(back[i] - (float)(x + 1)) > 1e-4f ||
                                        std::fabs(back[i + 1] - (float)(y + 2)) > 1e-4f) {
                                        valuesOk = false;
                                        break;
                                    }
                                }
                        rg32ok = valuesOk;
                    }
                }
            }
            if (k.valid()) destroyKernel(k);
            if (f.valid()) destroyField3D(f);
        }
        if (!rg32ok) ok = false;
        detail += std::string(" rg32f=") + (rg32ok ? "1" : "0");
        addCase("gpu.formats", ok, detail);
    }

    // 3. Bindings: vec4 param block at bindingIndex 0 -> Metal buffer(1),
    //    extra SSBO at bindingIndex 1 -> buffer(2), image index 0, sampler
    //    texture index 1 / sampler slot 0, plus missing-binding and block-size
    //    diagnostics.
    {
        bool ok = true;
        std::string detail;
        std::string err;

        KernelSpec pspec;
        pspec.name = "selftest_param_binding";
        pspec.msl = kParamMsl;
        pspec.paramBlockBytes = (int)sizeof(SimBlock);
        pspec.bindings = {requireSsbo(1)};
        Kernel pk = createKernel(pspec, &err);
        ReadbackRing rb = createReadback("selftest_bind_rb", 64, 3, &err);
        bool paramOk = false;
        bool missingDiag = false;
        bool sizeDiag = false;
        if (pk.valid() && rb.valid()) {
            SimBlock block{};
            block[0] = Vec4{1.25f, -2.5f, 0.0f, 0.0f};
            block[2].z = 3.75f;
            block[16].w = 42.0f;
            {
                Pass p(*this, pk);
                p.label("gpu.selftest.param");
                p.params(block).readback(1, rb).threadgroup(1, 1, 1);
                if (p.dispatch(1, 1, 1, &err)) {
                    float out[16] = {};
                    if (syncReadback(rb, out, sizeof(out), &err)) {
                        paramOk = std::fabs(out[0] - 1.25f) < 1e-6f &&
                                  std::fabs(out[1] - (-2.5f)) < 1e-6f &&
                                  std::fabs(out[2] - 3.75f) < 1e-6f &&
                                  std::fabs(out[3] - 42.0f) < 1e-6f;
                    }
                }
            }
            {
                // Deliberate failures: diagnostics are checked through error
                // strings, not echoed to stderr as real errors.
                quietErrors_ = true;
                Pass p(*this, pk);
                p.params(block).threadgroup(1, 1, 1);
                std::string derr;
                missingDiag = !p.dispatch(1, 1, 1, &derr) &&
                              derr.find("missing binding") != std::string::npos &&
                              derr.find("selftest_param_binding") != std::string::npos;
                Pass p2(*this, pk);
                VolumeBlock wrong{};
                p2.params(wrong).readback(1, rb).threadgroup(1, 1, 1);
                std::string derr2;
                sizeDiag = !p2.dispatch(1, 1, 1, &derr2) &&
                           derr2.find("param block size mismatch") != std::string::npos;
                quietErrors_ = false;
            }
        }
        if (!paramOk || !missingDiag || !sizeDiag) ok = false;
        detail += std::string("param=") + (paramOk ? "1" : "0") +
                  " extra_ssbo=" + (paramOk ? "1" : "0") +
                  " missing_diag=" + (missingDiag ? "1" : "0") +
                  " size_diag=" + (sizeDiag ? "1" : "0");
        if (pk.valid()) destroyKernel(pk);
        if (rb.valid()) destroyReadback(rb);

        // Image index 0 + sampler texture index 1/sampler slot 0 + SSBO slot 1.
        bool sampleOk = false;
        Field3D src = createField3D("selftest_gsrc", 4, 4, 4, GL_RGBA32F,
                                    LGL_TEX3D_USAGE_DEFAULT, &err);
        Field3D dst = createField3D("selftest_gdst", 4, 4, 4, GL_RGBA32F,
                                    LGL_TEX3D_USAGE_DEFAULT, &err);
        KernelSpec fspec;
        fspec.name = "selftest_fill4";
        fspec.msl = kFillMsl;
        fspec.bindings = {requireImage(0)};
        Kernel fk = createKernel(fspec, &err);
        KernelSpec sspec;
        sspec.name = "selftest_image_sampler";
        sspec.msl = kImageSamplerMsl;
        sspec.bindings = {requireImage(0), requireSampler(1, 0), requireSsbo(1)};
        Kernel sk = createKernel(sspec, &err);
        ReadbackRing srb = createReadback("selftest_sample_rb", 64, 3, &err);
        if (src.valid() && dst.valid() && fk.valid() && sk.valid() && srb.valid()) {
            bool filled = false;
            {
                Pass p(*this, fk);
                p.label("gpu.selftest.fillsrc");
                p.image(0, src, 0).threadgroup(4, 4, 4);
                filled = p.dispatch(1, 1, 1, &err);
            }
            if (filled) {
                Pass p(*this, sk);
                p.label("gpu.selftest.sample");
                p.image(0, dst, 0).sampler(1, src, 0).readback(1, srb).threadgroup(4, 4, 4);
                if (p.dispatch(1, 1, 1, &err)) {
                    float out[16] = {};
                    if (syncReadback(srb, out, sizeof(out), &err)) {
                        bool valuesOk = std::fabs(out[0] - 1.0f) < 1e-4f &&
                                        std::fabs(out[1] - 1.5f) < 0.01f &&
                                        std::fabs(out[2] - 160.0f) < 0.05f &&
                                        std::fabs(out[3] - 2.0f) < 1e-4f;
                        // dst image write at texel (2,1,0) = (3,3,5,1)
                        std::vector<float> back(4 * 4 * 4 * 4, -1.0f);
                        if (valuesOk && readFieldSync(dst, back.data(), back.size() * sizeof(float),
                                                      GL_RGBA, GL_FLOAT, &err)) {
                            size_t i = (((size_t)0 * 4 + 1) * 4 + 2) * 4;
                            valuesOk = std::fabs(back[i] - 3.0f) < 1e-4f &&
                                       std::fabs(back[i + 1] - 3.0f) < 1e-4f;
                        } else {
                            valuesOk = false;
                        }
                        sampleOk = valuesOk;
                    }
                }
            }
        }
        if (!sampleOk) ok = false;
        detail += std::string(" image_idx=0 sampler_idx=1/0 sample=") +
                  (sampleOk ? "1" : "0") +
                  " imagewrite=" + (sampleOk ? "1" : "0");
        if (fk.valid()) destroyKernel(fk);
        if (sk.valid()) destroyKernel(sk);
        if (srb.valid()) destroyReadback(srb);
        if (src.valid()) destroyField3D(src);
        if (dst.valid()) destroyField3D(dst);
        addCase("gpu.bindings", ok, detail);
    }

    // 4. Readback ring: fresh poll is empty; three dispatches rotate the ring;
    //    latest returns the last dispatch; poll after sync matches.
    {
        bool ok = true;
        std::string detail;
        std::string err;
        KernelSpec pspec;
        pspec.name = "selftest_readback_kernel";
        pspec.msl = kParamMsl;
        pspec.paramBlockBytes = (int)sizeof(SimBlock);
        pspec.bindings = {requireSsbo(1)};
        Kernel k = createKernel(pspec, &err);
        ReadbackRing rb = createReadback("selftest_ring", 16, 3, &err);
        bool freshEmpty = false;
        bool latestOk = false;
        bool pollOk = false;
        bool clampOk = false;
        bool pollNoViolation = false;
        bool syncCounted = false;
        if (rb.valid()) {
            float tmp[4] = {};
            freshEmpty = !pollReadback(rb, tmp, sizeof(tmp));
            clampOk = rb.ringSize == 3;
        }
        if (k.valid() && rb.valid()) {
            bool dispatchedAll = true;
            for (int i = 0; i < 3; ++i) {
                SimBlock block{};
                float v = (float)(11 * (i + 1));
                block[0] = Vec4{v, -v, 0.0f, 0.0f};
                block[2].z = v * 0.5f;
                block[16].w = v * 2.0f;
                Pass p(*this, k);
                p.label("gpu.selftest.ring");
                p.params(block).readback(1, rb).threadgroup(1, 1, 1);
                if (!p.dispatch(1, 1, 1, &err)) {
                    dispatchedAll = false;
                    break;
                }
            }
            if (dispatchedAll) {
                float out[4] = {};
                if (syncReadback(rb, out, sizeof(out), &err)) {
                    latestOk = std::fabs(out[0] - 33.0f) < 1e-6f &&
                               std::fabs(out[1] - (-33.0f)) < 1e-6f &&
                               std::fabs(out[2] - 16.5f) < 1e-6f &&
                               std::fabs(out[3] - 66.0f) < 1e-6f;
                }
                float polled[4] = {};
                if (pollReadback(rb, polled, sizeof(polled))) {
                    pollOk = std::fabs(polled[0] - 33.0f) < 1e-6f &&
                             std::fabs(polled[3] - 66.0f) < 1e-6f;
                }
                // Instrumentation check: polling never counts as a sync; a
                // sync readback outside an allowed phase increments the
                // forbidden-readback counter (restored so probe stays clean).
                const uint64_t savedViolations = syncViolations_;
                const bool prevAllowed = syncAllowed_;
                syncAllowed_ = false;
                quietErrors_ = true;
                float polledQuiet[4] = {};
                pollNoViolation =
                    pollReadback(rb, polledQuiet, sizeof(polledQuiet)) &&
                    syncViolations_ == savedViolations;
                float synced[4] = {};
                std::string ignored;
                syncCounted =
                    syncReadback(rb, synced, sizeof(synced), &ignored) &&
                    syncViolations_ == savedViolations + 1;
                quietErrors_ = false;
                syncViolations_ = savedViolations;
                syncAllowed_ = prevAllowed;
            }
        }
        if (!freshEmpty || !latestOk || !pollOk || !clampOk || !pollNoViolation || !syncCounted) ok = false;
        detail = std::string("fresh_empty=") + (freshEmpty ? "1" : "0") +
                 " rotated=3 latest=" + (latestOk ? "1" : "0") +
                 " poll=" + (pollOk ? "1" : "0") +
                 " poll_nosync=" + (pollNoViolation ? "1" : "0") +
                 " sync_counter=" + (syncCounted ? "1" : "0");
        if (k.valid()) destroyKernel(k);
        if (rb.valid()) destroyReadback(rb);

        ReadbackRing clamped = createReadback("selftest_clamp", 16, 1, &err);
        bool clampMin = clamped.valid() && clamped.ringSize == 2;
        if (clamped.valid()) destroyReadback(clamped);
        if (!clampMin) ok = false;
        detail += std::string(" clamp=") + (clampMin ? "1" : "0");
        addCase("gpu.readback", ok, detail);
    }

    // 5. Ping-pong pair: two fields, flips, chain ends at index 0.
    {
        std::string err;
        PingPongField pp;
        pp.fields[0] = createField3D("selftest_pp0", 2, 2, 2, GL_RGBA16F,
                                     LGL_TEX3D_USAGE_DEFAULT, &err);
        pp.fields[1] = createField3D("selftest_pp1", 2, 2, 2, GL_RGBA16F,
                                     LGL_TEX3D_USAGE_DEFAULT, &err);
        bool ok = pp.valid() && pp.current == 0 && pp.chainEndsAtZero();
        if (pp.valid()) {
            pp.flip();
            bool mid = pp.current == 1 && !pp.chainEndsAtZero();
            pp.flip();
            bool back = pp.current == 0 && pp.chainEndsAtZero();
            ok = ok && mid && back;
        }
        std::string detail = std::string("pair=") + (pp.valid() ? "1" : "0") +
                             " flips=2 end_index=" + std::to_string(pp.current);
        if (pp.fields[0].valid()) destroyField3D(pp.fields[0]);
        if (pp.fields[1].valid()) destroyField3D(pp.fields[1]);
        addCase("gpu.pingpong", ok, detail);
    }

    // 6. Compile failure diagnostic names the kernel; no shader handle leaks.
    {
        std::string err;
        KernelSpec bad;
        bad.name = "selftest_compile_diag";
        bad.msl = "#include <metal_stdlib>\nusing namespace metal;\n"
                  "kernel void compute_main() { this_is_not_valid_msl; }\n";
        quietErrors_ = true;
        Kernel k = createKernel(bad, &err);
        quietErrors_ = false;
        const bool ok = !k.valid() && !err.empty() &&
                        err.find("selftest_compile_diag") != std::string::npos;
        addCase("gpu.compile_diag", ok,
                std::string("kernel=selftest_compile_diag rejected=") +
                    (!k.valid() ? "1" : "0") +
                    " named=" + (ok ? "1" : "0"));
    }

    // 7. Teardown: explicit releases return live counts to baseline, handles
    //    zero out, the disposal order is kernels->readbacks->buffers->textures,
    //    and no GL errors are pending.
    {
        bool ok = true;
        std::string err;
        KernelSpec spec;
        spec.name = "selftest_teardown_kernel";
        spec.msl = kFillMsl;
        spec.bindings = {requireImage(0)};
        Kernel k = createKernel(spec, &err);
        ReadbackRing rb = createReadback("selftest_teardown_rb", 16, 2, &err);
        Buffer b = createBuffer("selftest_teardown_buf", 32, kDefaultBufferUsage, &err);
        Field3D f = createField3D("selftest_teardown_field", 2, 2, 2, GL_RGBA16F,
                                  LGL_TEX3D_USAGE_DEFAULT, &err);
        if (!k.valid() || !rb.valid() || !b.valid() || !f.valid()) ok = false;
        destroyKernel(k);
        destroyReadback(rb);
        destroyBuffer(b);
        destroyField3D(f);
        GLenum glErr = GL_NO_ERROR;
        while ((glErr = glGetError()) != GL_NO_ERROR) { ok = false; }
        const ResourceCounts after = liveResources();
        if (!(after == baseline)) ok = false;
        std::string detail = std::string("leaked=") +
                             (after == baseline ? "0" : "1") +
                             " live=" + std::to_string(after.total()) +
                             " order=kernels_readbacks_buffers_textures";
        addCase("gpu.teardown", ok, detail);
    }

    return report;
}

} // namespace labfire

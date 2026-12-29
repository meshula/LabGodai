#include "assets.h"
#include "sha256.h"

#include <labgl/labgl_dispatch.h>
#include <labgl/labgl_redefine.h>
#include <labgl/gl.h>
#include <labgl/labgl_pbr_material.h>
#include <labgl_paths.h>
#include <stb_image.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <set>
#include <vector>

namespace labfire {

namespace fs = std::filesystem;

namespace {

const std::vector<TextureAssetInfo> kTextureAssets = {
#include "assets_manifest_textures.inc"
};

const std::vector<ModelAssetInfo> kModelAssets = {
#include "assets_manifest_models.inc"
};

bool regularFile(const std::string& path)
{
    std::error_code ec;
    return fs::is_regular_file(fs::path(path), ec);
}

void appendFailure(std::string& failures, const std::string& message)
{
    if (!failures.empty()) failures += "; ";
    failures += message;
}

void collectMaterialImages(const labgl::PBRMaterial& mat, std::set<const labgl::Image*>& out)
{
    auto add = [&](const labgl::TextureView& tv) {
        if (tv.texture && tv.texture->image) out.insert(tv.texture->image.get());
    };
    add(mat.pbr_metallic_roughness.base_color_texture);
    add(mat.pbr_metallic_roughness.metallic_roughness_texture);
    add(mat.normal_texture);
    add(mat.occlusion_texture);
    add(mat.emissive_texture);
    add(mat.pbr_specular_glossiness.diffuse_texture);
    add(mat.pbr_specular_glossiness.specular_glossiness_texture);
    add(mat.clearcoat.clearcoat_texture);
    add(mat.clearcoat.clearcoat_roughness_texture);
    add(mat.clearcoat.clearcoat_normal_texture);
    add(mat.sheen.sheen_color_texture);
    add(mat.sheen.sheen_roughness_texture);
}

} // namespace

std::string resolveAssetPath(const char* relative)
{
    if (!relative) return {};
    std::string rel = "assets/labfire/";
    rel += relative;
    return labgl_resolvePath(rel.c_str());
}

const std::vector<TextureAssetInfo>& Assets::textures() const { return kTextureAssets; }
const std::vector<ModelAssetInfo>& Assets::models() const { return kModelAssets; }

const TextureAssetInfo* Assets::findTexture(const char* key)
{
    if (!key) return nullptr;
    for (const auto& t : kTextureAssets)
        if (std::string(t.key) == key) return &t;
    return nullptr;
}

const ModelAssetInfo* Assets::findModel(const char* key)
{
    if (!key) return nullptr;
    for (const auto& m : kModelAssets)
        if (std::string(m.key) == key) return &m;
    return nullptr;
}

Assets::Assets() = default;
Assets::~Assets() = default;

bool Assets::init(std::string* error)
{
    std::string failures;
    auto require = [&](const char* relative, const char* what) {
        std::string resolved = resolveAssetPath(relative);
        if (!regularFile(resolved)) {
            if (!failures.empty()) failures += "; ";
            failures += "missing asset assets/labfire/";
            failures += relative;
            failures += " (";
            failures += what;
            failures += "; resolved as '";
            failures += resolved;
            failures += "'; build target labfire_assets)";
        }
    };
    for (const auto& t : kTextureAssets)
        if (t.tier == AssetTier::Core) require(t.relative, t.key);
    for (const auto& m : kModelAssets)
        if (m.tier == AssetTier::Core) require(m.relative, m.key);
    if (!failures.empty()) {
        if (error) *error = failures;
        return false;
    }
    return true;
}

bool Assets::loadTexture2D(const char* key, unsigned& textureOut, std::string* error)
{
    textureOut = 0;
    const TextureAssetInfo* info = findTexture(key);
    if (!info) {
        if (error) *error = std::string("unknown texture asset key: ") + (key ? key : "(null)");
        return false;
    }
    auto cached = textureCache_.find(info->key);
    if (cached != textureCache_.end()) {
        textureOut = cached->second;
        return true;
    }
    const std::string resolved = resolveAssetPath(info->relative);
    if (!regularFile(resolved)) {
        if (error) {
            *error = "missing asset assets/labfire/" + std::string(info->relative) +
                     " (resolved as '" + resolved + "'; build target labfire_assets)";
        }
        return false;
    }

    int w = 0, h = 0, comp = 0;
    unsigned char* rgba = stbi_load(resolved.c_str(), &w, &h, &comp, 4);
    if (!rgba) {
        if (error) {
            *error = "stb_image failed to decode assets/labfire/" + std::string(info->relative) +
                     ": " + (stbi_failure_reason() ? stbi_failure_reason() : "unknown error");
        }
        return false;
    }
    if (w != info->width || h != info->height) {
        if (error) {
            *error = "dimension mismatch for assets/labfire/" + std::string(info->relative) +
                     ": decoded " + std::to_string(w) + "x" + std::to_string(h) +
                     ", expected " + std::to_string(info->width) + "x" + std::to_string(info->height);
        }
        stbi_image_free(rgba);
        return false;
    }

    while (glGetError() != GL_NO_ERROR) {}
    GLuint tex = 0;
    glGenTextures(1, &tex);
    if (!tex) {
        if (error) *error = "glGenTextures failed for " + std::string(info->key);
        stbi_image_free(rgba);
        return false;
    }
    glBindTexture(GL_TEXTURE_2D, tex);
    const GLenum internal = (info->color == TextureColor::SRGB) ? GL_SRGB8_ALPHA8 : GL_RGBA8;
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, (GLint)internal, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    glGenerateMipmap(GL_TEXTURE_2D);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    const GLint wrap = info->repeat ? GL_REPEAT : GL_CLAMP_TO_EDGE;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, wrap);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wrap);
    glBindTexture(GL_TEXTURE_2D, 0);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    stbi_image_free(rgba);

    const GLenum err = glGetError();
    if (err != GL_NO_ERROR) {
        glDeleteTextures(1, &tex);
        if (error) {
            char buf[160];
            std::snprintf(buf, sizeof buf, "GL error 0x%x uploading texture %s",
                          (unsigned)err, info->key);
            *error = buf;
        }
        return false;
    }
    textureCache_.emplace(info->key, (unsigned)tex);
    textureOut = (unsigned)tex;
    return true;
}

bool Assets::loadRig(const char* key, std::unique_ptr<labgl::Rig>& rigOut, std::string* error)
{
    rigOut.reset();
    const ModelAssetInfo* info = findModel(key);
    if (!info) {
        if (error) *error = std::string("unknown model asset key: ") + (key ? key : "(null)");
        return false;
    }
    const std::string resolved = resolveAssetPath(info->relative);
    if (!regularFile(resolved)) {
        if (error) {
            *error = "missing asset assets/labfire/" + std::string(info->relative) +
                     " (resolved as '" + resolved + "'; build target labfire_assets)";
        }
        return false;
    }
    std::string gltfError;
    rigOut = labgl::loadGLTF(resolved, &gltfError);
    if (!rigOut) {
        if (error) *error = "loadGLTF failed for assets/labfire/" + std::string(info->relative) +
                            ": " + gltfError;
        return false;
    }
    return true;
}

bool Assets::decodeEmbeddedPng(const labgl::Image& image, int& width, int& height,
                               std::vector<uint8_t>& rgba, std::string* error)
{
    width = height = 0;
    rgba.clear();
    if (image.bytes.empty() || image.bytes.size() > (size_t)0x7fffffff) {
        if (error) *error = "embedded image '" + image.name + "' has no usable encoded bytes";
        return false;
    }
    int comp = 0;
    unsigned char* px = stbi_load_from_memory(image.bytes.data(), (int)image.bytes.size(),
                                               &width, &height, &comp, 4);
    if (!px) {
        if (error) {
            *error = "stb_image failed to decode embedded image '" + image.name + "': " +
                     (stbi_failure_reason() ? stbi_failure_reason() : "unknown error");
        }
        return false;
    }
    rgba.assign(px, px + (size_t)width * (size_t)height * 4u);
    stbi_image_free(px);
    return true;
}

void Assets::releaseTextures()
{
    if (textureCache_.empty()) return;
    std::vector<GLuint> names;
    names.reserve(textureCache_.size());
    for (const auto& kv : textureCache_) names.push_back((GLuint)kv.second);
    glDeleteTextures((GLsizei)names.size(), names.data());
    textureCache_.clear();
}

bool Assets::verify(VerifyReport& report, bool checkHashes, std::string* error)
{
    report = VerifyReport{};
    std::string failures;

    auto checkFile = [&](const char* relative, AssetTier tier, const char* bytesStr,
                         const char* expectedSha, const char* kind) -> std::string {
        const std::string resolved = resolveAssetPath(relative);
        if (!regularFile(resolved)) {
            if (tier == AssetTier::Core) {
                ++report.missingCore;
                appendFailure(failures, std::string("missing core asset assets/labfire/") + relative);
            } else {
                ++report.missingStretch;
            }
            return {};
        }
        ++report.files;
        if (tier == AssetTier::Core) ++report.coreFiles; else ++report.stretchFiles;
        const uintmax_t actualSize = fs::file_size(resolved);
        if (bytesStr && std::to_string(actualSize) != bytesStr) {
            appendFailure(failures, std::string("size mismatch assets/labfire/") + relative +
                          " (" + std::to_string(actualSize) + " vs " + bytesStr + ")");
        }
        if (checkHashes) {
            std::string hashErr;
            const std::string hash = sha256File(resolved, &hashErr);
            if (hash.empty()) {
                appendFailure(failures, hashErr);
            } else if (expectedSha && hash != expectedSha) {
                appendFailure(failures, std::string("sha256 mismatch assets/labfire/") + relative);
            } else {
                ++report.hashesChecked;
            }
        }
        (void)kind;
        return resolved;
    };

    for (const auto& t : kTextureAssets) {
        const std::string resolved = checkFile(t.relative, t.tier, t.bytes, t.sha256, "texture");
        if (resolved.empty()) continue;
        int w = 0, h = 0, comp = 0;
        if (!stbi_info(resolved.c_str(), &w, &h, &comp)) {
            appendFailure(failures, "stbi_info failed for assets/labfire/" + std::string(t.relative));
        } else if (w != t.width || h != t.height) {
            appendFailure(failures, "dimension mismatch for assets/labfire/" + std::string(t.relative) +
                          " (" + std::to_string(w) + "x" + std::to_string(h) + " vs " +
                          std::to_string(t.width) + "x" + std::to_string(t.height) + ")");
        } else {
            ++report.dimsChecked;
        }
    }

    for (const auto& m : kModelAssets) {
        const std::string resolved = checkFile(m.relative, m.tier, m.bytes, m.sha256, "model");
        if (resolved.empty()) continue;
        std::string gltfErr;
        std::unique_ptr<labgl::Rig> rig = labgl::loadGLTF(resolved, &gltfErr);
        if (!rig) {
            appendFailure(failures, "loadGLTF failed for assets/labfire/" + std::string(m.relative) +
                          ": " + gltfErr);
            continue;
        }
        int meshNodes = 0, vertices = 0, triangles = 0;
        bool geometryOk = true;
        std::set<const labgl::Image*> images;
        auto visit = [&](const auto& self, const labgl::RigNode& node) -> void {
            if (node.mesh) {
                const labgl::Mesh& mesh = *node.mesh;
                ++meshNodes;
                if (mesh.frames.empty()) {
                    geometryOk = false;
                } else {
                    const auto& frame = mesh.frames[0].frame;
                    vertices += (int)frame.size();
                    triangles += (int)(mesh.topology.indices.size() / 3u);
                    for (const auto& v : frame) {
                        for (int c = 0; c < 3; ++c) {
                            if (!std::isfinite(v.pos[c]) || !std::isfinite(v.normal[c]) ||
                                !std::isfinite(v.tangent[c])) geometryOk = false;
                        }
                        const float tx = v.tangent[0], ty = v.tangent[1], tz = v.tangent[2];
                        const float len2 = tx * tx + ty * ty + tz * tz;
                        if (!(len2 > 0.25f) || !std::isfinite(len2)) geometryOk = false;
                    }
                }
                for (const auto& mat : mesh.materials)
                    if (mat) collectMaterialImages(*mat, images);
            }
            for (const auto& child : node.children)
                if (child) self(self, *child);
        };
        for (const auto& root : rig->roots)
            if (root) visit(visit, *root);

        if (meshNodes != m.meshNodes || vertices != m.vertices || triangles != m.triangles) {
            appendFailure(failures, "mesh count mismatch for " + std::string(m.key) +
                          " (nodes/verts/tris " + std::to_string(meshNodes) + "/" +
                          std::to_string(vertices) + "/" + std::to_string(triangles) +
                          ", expected " + std::to_string(m.meshNodes) + "/" +
                          std::to_string(m.vertices) + "/" + std::to_string(m.triangles) + ")");
        }
        if (!geometryOk) {
            appendFailure(failures, "invalid/non-unit tangent or non-finite geometry in " +
                          std::string(m.key));
        }
        labgl::aabb bounds{};
        if (!rig->computeWorldBounds(bounds)) {
            appendFailure(failures, "missing/empty bounds for " + std::string(m.key));
        } else {
            bool boundsFinite = true;
            for (int c = 0; c < 3; ++c) {
                if (!std::isfinite(bounds.min.v[c]) || !std::isfinite(bounds.max.v[c]) ||
                    !(bounds.max.v[c] > bounds.min.v[c])) boundsFinite = false;
            }
            if (!boundsFinite)
                appendFailure(failures, "invalid bounds for " + std::string(m.key));
        }

        int decodedImages = 0;
        for (const labgl::Image* img : images) {
            if (!img) continue;
            int iw = 0, ih = 0;
            std::vector<uint8_t> pixels;
            std::string decodeErr;
            if (!decodeEmbeddedPng(*img, iw, ih, pixels, &decodeErr)) {
                appendFailure(failures, std::string(m.key) + ": " + decodeErr);
                continue;
            }
            if (m.embeddedImageDim > 0 && (iw != m.embeddedImageDim || ih != m.embeddedImageDim)) {
                appendFailure(failures, "embedded image dimension mismatch in " + std::string(m.key) +
                              " (" + std::to_string(iw) + "x" + std::to_string(ih) + ")");
                continue;
            }
            ++decodedImages;
            ++report.embeddedImages;
        }
        if (decodedImages != m.embeddedImages) {
            appendFailure(failures, "embedded image count mismatch in " + std::string(m.key) +
                          " (" + std::to_string(decodedImages) + " vs " +
                          std::to_string(m.embeddedImages) + ")");
        }
        ++report.modelsChecked;
        if (!report.modelSummary.empty()) report.modelSummary += " ";
        report.modelSummary += std::string(m.key) + "=" + std::to_string(meshNodes) + "/" +
                               std::to_string(vertices) + "/" + std::to_string(triangles) +
                               " images=" + std::to_string(decodedImages);
    }

    report.failures = failures;
    if (!failures.empty()) {
        if (error) *error = failures;
        return false;
    }
    return true;
}

bool Assets::smokeUploadCore(VerifyReport& report, std::string* error)
{
    for (const auto& t : kTextureAssets) {
        if (t.tier != AssetTier::Core) continue;
        unsigned tex = 0;
        std::string err;
        if (!loadTexture2D(t.key, tex, &err)) {
            if (error) *error = std::string("asset upload failed for ") + t.key + ": " + err;
            return false;
        }
        ++report.uploadedCore;
    }
    return true;
}

} // namespace labfire

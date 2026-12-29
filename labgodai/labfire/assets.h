#pragma once

// LabFire runtime asset manifest + loader (t-fire-scaffold).
//
// Runtime files live in this repository's assets/labfire/ and are mirrored into
// the build tree by the labfire_assets target; resolution uses labgl_resolvePath. PNGs
// decode with vendored stb_image declarations (the STB_IMAGE_IMPLEMENTATION
// symbols come from labgl/labgl_metal, never defined here). GLBs load through
// labgl::loadGLTF. Upload/colour/sampler rules follow docs/assets-plan.md.

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include <labgl/labgl_mesh.h>

namespace labfire {

enum class AssetTier { Core, Stretch };
enum class TextureColor { SRGB, Linear };

struct TextureAssetInfo {
    const char* key;
    const char* relative;
    int width;
    int height;
    TextureColor color;
    bool repeat;
    AssetTier tier;
    const char* bytes;
    const char* sha256;
};

struct ModelAssetInfo {
    const char* key;
    const char* relative;
    AssetTier tier;
    int meshNodes;
    int vertices;
    int triangles;
    int embeddedImages;
    int embeddedImageDim;
    const char* bytes;
    const char* sha256;
};

struct VerifyReport {
    int files = 0;
    int coreFiles = 0;
    int stretchFiles = 0;
    int hashesChecked = 0;
    int dimsChecked = 0;
    int modelsChecked = 0;
    int embeddedImages = 0;
    int missingCore = 0;
    int missingStretch = 0;
    int uploadedCore = 0;
    std::string modelSummary;
    std::string failures;
};

class Assets {
public:
    Assets();
    ~Assets();
    Assets(const Assets&) = delete;
    Assets& operator=(const Assets&) = delete;

    // Validate that all Core manifest files resolve/exist. Stretch entries are
    // optional for P0/P1; missing required files return false with a message
    // naming the unresolved assets/labfire/<relative> path.
    bool init(std::string* error);

    // Decode + upload (cached) a 2D texture. internal format is GL_SRGB8_ALPHA8
    // or GL_RGBA8 per manifest; mipmaps generated; repeat/clamp per manifest.
    bool loadTexture2D(const char* key, unsigned& textureOut, std::string* error);

    // CPU-only GLB load via labgl::loadGLTF.
    bool loadRig(const char* key, std::unique_ptr<labgl::Rig>& rigOut, std::string* error);

    // Decode encoded PNG bytes from a loaded GLB image to RGBA8 (for tocha.glb).
    bool decodeEmbeddedPng(const labgl::Image& image, int& width, int& height,
                           std::vector<uint8_t>& rgba, std::string* error);

    // Delete all uploaded textures (call before backend/window teardown).
    void releaseTextures();

    const std::vector<TextureAssetInfo>& textures() const;
    const std::vector<ModelAssetInfo>& models() const;
    static const TextureAssetInfo* findTexture(const char* key);
    static const ModelAssetInfo* findModel(const char* key);

    // Scaffold verification: existence, SHA-256, PNG dimensions, GLB mesh
    // counts/bounds/tangents and embedded image decode. Core entries missing
    // fail; missing stretch entries are counted and skipped. When checkHashes
    // is false only structure/dimensions/models are checked.
    bool verify(VerifyReport& report, bool checkHashes, std::string* error);

    // Upload every Core texture through loadTexture2D to smoke-test decode,
    // upload and mip generation on the live context.
    bool smokeUploadCore(VerifyReport& report, std::string* error);

private:
    std::unordered_map<std::string, unsigned> textureCache_;
};

// Resolve assets/labfire/<relative> through labgl_resolvePath.
std::string resolveAssetPath(const char* relative);

} // namespace labfire

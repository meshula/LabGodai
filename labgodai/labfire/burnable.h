#pragma once

// Burnable geometry + body-field module (t-fire-burnable-mesh).
//
// CPU preprocessing ports scripts/burn/burnable.gd: collect meshes/parts and
// materials, weld duplicate seam vertices (0.5 mm + part), build render and
// simulation buffers, per-vertex jitter/part encoding, adjacency rings, contact
// pairs within CONTACT_DIST, pose transforms, measured bounds/front/volume.
// Procedural rock and dummy (boneco + wooden/iron shield) generators port
// rock_body.gd and tools/modelos/boneco.gd.
//
// GPU distance volume ports body_seed, body_jfa (STEP 32,16,8,4,2,1,1),
// body_resolve -> 64^3 FireSim.body_tex and body_pose. No ray-tracing path
// exists in LabFire (rt_strength=0), so body_rt is an explicit no-op fallback.
//
// Heat/appearance shading is intentionally out of scope here
// (t-fire-burnable-physics / t-fire-burnable-look consume this module).

#include "config.h"
#include "gpu.h"

#include <cstdint>
#include <string>
#include <vector>

namespace labfire {

class Assets;
class FireSim;
struct BurnableMaterial;

struct Vec2 {
    float x = 0.0f;
    float y = 0.0f;
};
inline Vec2 operator*(Vec2 a, float s) { return Vec2{a.x * s, a.y * s}; }

// Contract constants (docs/simulation-contract.md §4/§5.3, burnable.gd).
inline constexpr int kBodyTexWidth = 256;
inline constexpr int kBodyMaxParts = 24;
inline constexpr int kBodyAdjStride = 12;
inline constexpr int kBodyAdjMax = 10;
inline constexpr float kBodyContactDist = 0.035f;
inline constexpr int kBodyVolumeRes = 64;
inline constexpr int kBodyVolumeRefreshEvery = 3;
inline constexpr int kBodyParamVec4s = 12 + kBodyMaxParts * 4;
inline constexpr int kJfaSteps[7] = {32, 16, 8, 4, 2, 1, 1};
inline constexpr int kBodyDrips = 220;
inline constexpr int kBodyStatThreads = 64;
inline constexpr int kBodyPartFloats = 12;
inline constexpr float kBodyHitGas = 0.15f;
inline constexpr float kBodyHitJet = 0.1f;
inline constexpr float kBodyHitTouch = 0.08f;
inline constexpr float kBodyHitRelease = 0.4f;
inline constexpr float kBodyGasCelsius = 1600.0f;
inline constexpr float kBodyDripGravity = 9.8f;

// BurnablePart.HeatState names / thresholds (docs/simulation-contract.md).
inline constexpr const char* kHeatStateNames[6] = {
    "frio", "morno", "quente", "muito quente", "pelando", "em chamas"};

struct BurnablePartReport {
    int index = 0;
    std::string label;
    int celsius = 20;
    int maxCelsius = 20;
    float heat = 0.0f;
    float maxHeat = 0.0f;
    float burning = 0.0f;
    int fireCelsius = 20;
    int fireMaxCelsius = 20;
    float jet = 0.0f;
    float jetMax = 0.0f;
    float touch = 0.0f;
    int state = 0;
    std::string stateName = "frio";
    bool hit = false;
};

struct BurnablePartEvent {
    double time = 0.0;
    std::string text;
};

class Burnable;

// Receiver hooks (port of scripts/burn/fire_receiver.gd): Burnable calls these
// alongside its generic EVENTO log lines, with the same per-part report info
// and ordering as the reference signals (fire_hit / ended, state changed,
// ignited / extinguished, then parts_heated with the listed-part report).
struct BurnableReceiver {
    virtual ~BurnableReceiver() = default;
    virtual void onFireHit(double time, Burnable& body, int part,
                           const BurnablePartReport& info) {}
    virtual void onFireHitEnded(double time, Burnable& body, int part,
                                const BurnablePartReport& info) {}
    virtual void onPartStateChanged(double time, Burnable& body, int part,
                                    int oldState, int newState,
                                    const BurnablePartReport& info) {}
    virtual void onPartIgnited(double time, Burnable& body, int part,
                               const BurnablePartReport& info) {}
    virtual void onPartExtinguished(double time, Burnable& body, int part,
                                    const BurnablePartReport& info) {}
    virtual void onPartsHeated(double time, double dt, Burnable& body,
                               const std::vector<BurnablePartReport>& report) {}
};

struct BurnableDrip {
    Vec3 pos{};
    Vec3 vel{};
    float life = 0.0f;
    float size = 0.0f;
};

struct BurnRenderSurface {
    const BurnableMaterial* material = nullptr;
    std::vector<uint32_t> indices; // triples into renderPos_/renderNrm_/...
};

// BurnableMaterial record (assets-plan §6.1; reference burnable_material.gd
// defaults with per-.tres overrides). Physics/look tasks consume the same
// table; this task uses material identity/contact conductance and body
// params geometry fields (deform/erode_depth).
struct BurnableMaterial {
    const char* key = "";
    const char* hudName = "ROCHA";
    const char* doneMessage = "A ROCHA VIROU LAVA";
    float hudCelsius = 1380.0f;
    float conductivity = 2.2f;
    int substeps = 1;
    float absorption = 0.62f;
    float jetGain = 1.0f;
    float jetReach = 100.0f;
    float gasHeating = 0.0f;
    float contactConductance = 0.0f;
    float cooling = 0.035f;
    float radiativeCooling = 0.11f;
    float maxHeat = 1.45f;
    float meltPoint = 0.72f;
    float meltRate = 0.16f;
    int deform = 0;
    float ignitionPoint = 0.0f;
    float burnHeat = 0.0f;
    float burnRate = 0.0f;
    float erodeDepth = 0.0f;
    float releasedFuel = 0.0f;
    float releasedSoot = 0.0f;
    float startHeat = 0.0f;
    float solidMargin = 0.0f;
    float flowBounce = 0.0f;
    float wrapGain = 1.0f;
    float shellSmoke = 1.0f;
    float emberBounce = 0.25f;
    float emberFriction = 0.5f;
    float glowEmbers = 1.0f;
    Vec3 dripColor{5.0f, 1.5f, 0.2f};
    float dripRate = 34.0f;
    float poolHeat = 1.05f;
    int look = 0;
    Vec3 tint{1.0f, 1.0f, 1.0f};
    float uvScale = 1.0f;
    float charScale = 1.0f;
    const char* albedo = nullptr;
    const char* normalMap = nullptr;
    const char* orm = nullptr;
};

const BurnableMaterial* findBurnableMaterial(const char* key);
const BurnableMaterial& defaultBurnableMaterial();

enum class BurnableKind { Rock, Tora, Escudo, Boneco, TochaPonta };

const char* burnableKindKey(BurnableKind kind);
bool parseBurnableKind(const char* key, BurnableKind* out);

struct BurnablePart {
    std::string nodeName;
    std::string label;
    const BurnableMaterial* material = nullptr;
    int vertexCount = 0;
    int triangleCount = 0;
    bool listed = false;
};

struct BurnableBuildOptions {
    // World-space point where the Burnable root sits (reference main.gd uses
    // ROCK_CENTER.xz with y=0). All vertices are stored in world coordinates.
    Vec3 basePoint{2.4f, 0.0f, 0.0f};
    float volPad = 0.5f;
    bool rotatable = false;
    double rockSeed = 3.7;   // first rock shape seed; reset advances +11.31
};

BurnableBuildOptions defaultBurnableBuildOptions(BurnableKind kind);

// Shared body-field compute kernels (compiled once per context). body_rt is
// not compiled: LabFire has no ray path (rt_strength=0), explicit fallback.
class BodyKernels {
public:
    BodyKernels() = default;
    ~BodyKernels() = default;
    BodyKernels(const BodyKernels&) = delete;
    BodyKernels& operator=(const BodyKernels&) = delete;

    bool init(GpuContext& gpu, std::string* error = nullptr);
    void destroy(GpuContext& gpu);
    bool valid() const;

    // Explicit body_rt fallback policy (no LabScene/Metal RT path exists).
    static constexpr bool rtFallback() { return true; }

    Kernel& seed(int mode) { return mode == 0 ? kSeed0_ : kSeed1_; }
    Kernel& jfa(int i) { return kJfa_[i]; }
    Kernel& resolve() { return kResolve_; }
    Kernel& pose() { return kPose_; }
    Kernel& stepA() { return kStepA_; }
    Kernel& stepB() { return kStepB_; }
    Kernel& finalize() { return kFinalize_; }
    Kernel& finalizeBase() { return kFinalizeBase_; }
    Kernel& parts() { return kParts_; }
    Kernel& stats() { return kStats_; }

private:
    friend class Burnable;
    Kernel kSeed0_;
    Kernel kSeed1_;
    Kernel kJfa_[7];
    Kernel kResolve_;
    Kernel kPose_;
    Kernel kStepA_;
    Kernel kStepB_;
    Kernel kFinalize_;
    Kernel kFinalizeBase_;
    Kernel kParts_;
    Kernel kStats_;
};

struct BodyFieldProbe {
    int inside = 0;
    int nearSurface = 0;
    int empty = 0;
    int burning = 0;
    float minSd = 0.0f;
    float maxSd = 0.0f;
    float maxHeat = 0.0f;
    float maxBurn = 0.0f;
    bool finite = false;
    uint64_t hash = 0;
    int dim = 0;
};

struct BodySelfTestCase {
    std::string id;
    bool pass = false;
    std::string detail;
};

struct BodySelfTestReport {
    bool ran = false;
    std::vector<BodySelfTestCase> cases;
};

class Burnable {
public:
    Burnable() = default;
    ~Burnable() = default;
    Burnable(const Burnable&) = delete;
    Burnable& operator=(const Burnable&) = delete;

    // ---- CPU preprocessing (no GPU required) ----
    // Builds all CPU topology/measurements for a target and deterministic
    // geometry checksum. Calling again rebuilds/reset shape (release GPU
    // resources first if initialized).
    bool buildGeometry(BurnableKind kind, const BurnableBuildOptions& options,
                       Assets& assets, std::string* error = nullptr);

    // ---- GPU resources ----
    bool initGpu(GpuContext& gpu, BodyKernels& kernels, std::string* error = nullptr);
    void releaseGpu(GpuContext& gpu);
    bool gpuReady() const { return gpu_ != nullptr; }

    // Applies yaw around the vertical base axis (only rotatable bodies),
    // updates BodyParams, reruns body_pose, rebuilds base/current normals and
    // uploads them. Caller refreshes the volume if the body is active.
    bool setYaw(double angleRad, GpuContext& gpu, BodyKernels& kernels,
                std::string* error = nullptr);

    // Refresh the 64^3 distance field into sim.bodyTex():
    // body_seed(0), body_seed(1), 7x body_jfa, body_resolve.
    bool refreshVolume(GpuContext& gpu, BodyKernels& kernels, FireSim& sim,
                       std::string* error = nullptr);

    // Reference cadence helper: body update increments the tick; volume is
    // refreshed when tick % 3 == 0. Returns true when refreshVolume ran.
    bool advanceTickAndRefresh(GpuContext& gpu, BodyKernels& kernels, FireSim& sim,
                               std::string* error = nullptr);

    // Mirror of Burnable._pack_params (BodyParams block, 108 vec4).
    BodyBlock packParams(float dt, float impact, const Vec3& jetDir, float time) const;

    // ---- Physics / thermal update (t-fire-burnable-physics) ----
    // Reference Burnable.update(dt, time, impact, jet_dir): called by the
    // scene at 30 Hz (dt=2*SIM_DT). Launches body_step substeps, finalize,
    // parts, optional JFA volume (tick%3==0), stats/parts readbacks, drips,
    // pool, part state transitions/events and obstacle updates.
    // syncReadbacks=true is used only in deterministic pre-roll/offline
    // phases; interactive frames use async rings with non-blocking polling.
    bool update(GpuContext& gpu, BodyKernels& kernels, FireSim& sim,
                double dt, double time, float impact, const Vec3& jetDir,
                bool syncReadbacks, std::string* error = nullptr);

    // Non-blocking async readback poll (interactive frames; no waits).
    void pollReadbacks(GpuContext& gpu);
    // Blocking drain for deterministic pre-roll end / probe / reset.
    bool drainReadbacks(GpuContext& gpu, std::string* error = nullptr);

    // Reset thermal state, drips/pool, events and volume; rock advances its
    // shape seed by +11.31 (reference reset/_new_shape) and retains yaw.
    // syncReadbacks=true drains pending async readbacks (pre-roll/probe);
    // false (interactive R) defers discarding them to the next non-blocking
    // poll so no synchronous wait occurs in a normal frame.
    bool resetAll(GpuContext& gpu, BodyKernels& kernels, Assets& assets,
                  FireSim& sim, std::string* error = nullptr,
                  bool syncReadbacks = true);

    // Feed FireSim.body fields (min/size/margin/bounce/fuel/soot/wrap/active)
    // and the active obstacle override (center/radius/smoke).
    void applyToSim(FireSim& sim, bool enabled) const;
    void setActive(bool on) { active_ = on; }
    bool active() const { return active_; }

    // CPU thermal / presentation state (reference Burnable fields).
    bool done() const { return done_; }
    bool finite() const { return finite_; }
    float melted() const { return melted_; }
    float avgHeat() const { return avgHeat_; }
    float peakHeat() const { return peakHeat_; }
    float burning() const { return burning_; }
    float smoke() const { return smoke_; }
    float glow() const { return glow_; }
    float exposure() const { return exposure_; }
    float finish() const { return finish_; }
    float peakCelsius() const;
    float poolTemp() const { return poolTemp_; }
    float poolRadius() const { return poolRadius_; }
    bool poolVisible() const { return poolVisible_; }
    const Vec3& hotPoint() const { return hotPoint_; }
    const Vec3& hotNormal() const { return hotNormal_; }
    bool hotValid() const { return hotValid_; }
    const std::vector<BurnableDrip>& drips() const { return drips_; }
    int dripCursor() const { return dripCursor_; }
    std::vector<BurnablePartReport> partReport() const;
    std::vector<BurnablePartEvent> takeEvents();
    uint64_t eventCount() const { return eventCount_; }
    // Receiver attachment (targets module): hooks are called from
    // emitPartEvents; receiver logs append to the same EVENTO stream.
    void setReceiver(BurnableReceiver* receiver) { receiver_ = receiver; }
    BurnableReceiver* receiver() const { return receiver_; }
    void logReceiverEvent(double time, const std::string& text) {
        logEvent(time, text);
    }
    bool partListed(int k) const;
    float maxPartHeatCap() const;

    // Probe helpers (synchronous; allowed only in probe/still/test phases).
    bool measureField(GpuContext& gpu, FireSim& sim, BodyFieldProbe* out,
                      std::string* error = nullptr) const;
    bool verifyPoseBuffer(GpuContext& gpu, float* maxError,
                          std::string* error = nullptr);
    std::string resourceSummary() const;

    // ---- CPU data accessors ----
    BurnableKind kind() const { return kind_; }
    const BurnableMaterial* bodyMaterial() const { return bodyMaterial_; }
    int vertexCount() const { return (int)positions_.size(); }
    int renderVertexCount() const { return (int)renderPos_.size(); }
    int simTriangleCount() const { return (int)(simTris_.size() / 3); }
    int renderTriangleCount() const { return (int)(renderIndices_.size() / 3); }
    int partCount() const { return (int)parts_.size(); }
    int listedPartCount() const;
    const std::vector<BurnablePart>& parts() const { return parts_; }
    const std::vector<int>& vertexPart() const { return vertexPart_; }
    const std::vector<int>& renderPart() const { return renderPart_; }
    const std::vector<Vec3>& positions() const { return positions_; }
    const std::vector<Vec3>& renderPositions() const { return renderPos_; }
    const std::vector<Vec3>& renderNormals() const { return renderNrm_; }
    const std::vector<int>& renderSimIndex() const { return renderSimIndex_; }
    const std::vector<int>& adjacency() const { return adjacency_; }
    const std::vector<int>& simTriangles() const { return simTris_; }
    const std::vector<uint32_t>& renderIndices() const { return renderIndices_; }
    const std::vector<Vec2>& renderUvs() const { return renderUv_; }
    const std::vector<Vec2>& renderUv2() const { return renderUv2_; }
    const std::vector<BurnRenderSurface>& renderSurfaces() const { return renderSurfaces_; }
    void poseMatrix(float out[16]) const;        // column-major GL order
    void poseInverseMatrix(float out[16]) const; // column-major GL order
    const std::vector<float>& jitter() const { return jitter_; }
    const std::vector<Vec3>& baseNormals() const { return baseNormals_; }
    const std::vector<int>& simTrianglesRef() const { return simTris_; }

    int texWidth() const { return texW_; }
    int texHeight() const { return texH_; }
    int brokenVertices() const { return brokenVertices_; }
    bool closedSurface() const { return brokenVertices_ == 0; }
    int contactVertices() const { return contactVertices_; }
    int pairedContacts() const { return contactPairs_; }
    int totalAdjacencyLinks() const { return adjacencyLinks_; }

    const Vec3& boundsMin() const { return boundsMin_; }
    const Vec3& boundsMax() const { return boundsMax_; }
    const Vec3& extent() const { return extent_; }
    const Vec3& center0() const { return center0_; }
    const Vec3& volumeMin() const { return volumeMin_; }
    const Vec3& volumeSize() const { return volumeSize_; }
    const Vec3& obstacleCenter() const { return obstacleCenter_; }
    float obstacleRadius() const { return obstacleRadius_; }
    float front0() const { return front0_; }
    const Vec3& basePoint() const { return basePoint_; }
    float volPad() const { return volPad_; }
    bool rotatable() const { return rotatable_; }
    double yaw() const { return yaw_; }
    double rockSeed() const { return rockSeed_; }
    uint32_t tick() const { return tick_; }
    uint64_t refreshCount() const { return refreshCount_; }
    uint64_t geometryHash() const { return geometryHash_; }

    // Exposed GPU resource handles (for simulator/emitter/look modules).
    GLuint stateTexture(int i) const { return stateTex_[i & 1]; }
    GLuint normalTexture() const { return normalTex_; }
    GLuint baseNormalTexture() const { return baseNormalTex_; }
    GLuint partsTexture() const { return partsTex_; }
    Buffer& restBuffer() { return restBuf_; }
    Buffer& staticBuffer() { return staticBuf_; }
    Buffer& adjacencyBuffer() { return adjacencyBuf_; }
    Buffer& seedsBuffer(int i) { return seedsBuf_[i & 1]; }
    Buffer& positionsBuffer() { return curPosBuf_; }

private:
    struct RawSource {
        std::vector<Vec3> pos;
        std::vector<Vec3> nrm;
        std::vector<Vec2> uv;
        std::vector<uint32_t> idx;
        std::vector<int> part;
        std::vector<int> materialSlot;
        bool ccwOutward = false;
    };
    struct GeneratedMesh {
        std::vector<Vec3> pos;
        std::vector<Vec3> nrm;
        std::vector<Vec2> uv;
        std::vector<uint32_t> idx;
    };
    struct RawMeshList {
        std::vector<GeneratedMesh> meshes;
        std::vector<int> meshPart; // part index per mesh
    };

    bool buildFromSource(const RawSource& src, bool weld, const BurnableBuildOptions& options,
                         std::string* error);
    bool buildBoneco(BurnableBuildOptions options, RawSource* out, std::string* error);
    bool buildRock(BurnableBuildOptions options, BurnableKind kind, Assets& assets,
                   std::string* error);
    bool loadGlbSource(const char* assetKey, BurnableKind kind,
                       const BurnableBuildOptions& options, Assets& assets,
                       RawSource* out, std::string* error);
    void buildAdjacency();
    void buildContacts();
    void measureShape();
    void measureFront();
    void computeGeometryHash();
    void computeBaseNormals();
    void buildRenderSurfaces();
    bool createTexture2D(const char* name, int w, int h, GLenum internalFormat,
                         GLuint* out, std::string* error);
    void releaseTextures();
    bool uploadStateTextures(std::string* error);
    bool uploadNormalTextures(std::string* error);
    bool runPoseKernel(GpuContext& gpu, BodyKernels& kernels, std::string* error);
    bool runFinalizeBaseKernel(GpuContext& gpu, BodyKernels& kernels, std::string* error);
    bool runFinalizeKernel(GpuContext& gpu, BodyKernels& kernels, std::string* error);
    bool gpuUpdate(GpuContext& gpu, BodyKernels& kernels, FireSim& sim,
                   const BodyBlock& params, bool writeVolume, int substeps,
                   bool syncReadbacks, std::string* error);
    void applyStatsBytes(const float* f);
    void applyPartsBytes(const float* f);
    void emitPartEvents(double dt, double time);
    void updatePartArraysSize();
    void logEvent(double time, const std::string& text);
    void updateDrips(double dt);
    void computePool(double dt, float impact);
    void updateObstacle();
    bool updateDoneState(GpuContext& gpu, BodyKernels& kernels, FireSim& sim,
                         std::string* error);
    float nextRand();
    static int heatStateOf(float celsius, bool lit, int previous);
    static float gasCelsius(float t);
    void updatePoseFromYaw();

    BurnableKind kind_ = BurnableKind::Rock;
    const BurnableMaterial* bodyMaterial_ = nullptr;
    std::vector<std::string> materialKeys_;
    std::vector<BurnablePart> parts_;
    std::vector<Vec3> positions_;       // welded simulation positions (world)
    std::vector<float> jitter_;
    std::vector<int> vertexPart_;
    std::vector<int> simTris_;          // Godot-clockwise outward triples
    std::vector<Vec3> renderPos_;
    std::vector<Vec3> renderNrm_;
    std::vector<Vec2> renderUv_;
    std::vector<int> renderSimIndex_;
    std::vector<int> renderPart_;
    std::vector<uint32_t> renderIndices_;
    std::vector<Vec2> renderUv2_;
    std::vector<BurnRenderSurface> renderSurfaces_;
    std::vector<int> adjacency_;
    int texW_ = kBodyTexWidth;
    int texH_ = 1;
    int brokenVertices_ = 0;
    int adjacencyLinks_ = 0;
    int contactVertices_ = 0;
    int contactPairs_ = 0;

    Vec3 basePoint_{2.4f, 0.0f, 0.0f};
    Vec3 boundsMin_{};
    Vec3 boundsMax_{};
    Vec3 extent_{};
    Vec3 center0_{};
    Vec3 volumeMin_{};
    Vec3 volumeSize_{};
    Vec3 obstacleCenter_{};
    float obstacleRadius_ = 1.0f;
    float front0_ = 1.0f;
    float volPad_ = 0.5f;
    bool rotatable_ = false;
    double yaw_ = 0.0;
    double rockSeed_ = 3.7;
    // Pose rows: [row][col0..2] basis, [row][3] translation.
    float pose_[3][4] = {{1,0,0,0},{0,1,0,0},{0,0,1,0}};

    std::vector<Vec3> posedPositions_;
    std::vector<Vec3> baseNormals_;
    uint64_t geometryHash_ = 0;
    uint32_t tick_ = 0;
    uint64_t refreshCount_ = 0;

    // Stored build options for reset (rock shape re-seeding).
    BurnableBuildOptions buildOptions_{};

    // Thermal / presentation state (reference Burnable fields).
    bool active_ = true;
    bool done_ = false;
    bool finite_ = true;
    float melted_ = 0.0f;
    float avgHeat_ = 0.0f;
    float peakHeat_ = 0.0f;
    float burning_ = 0.0f;
    float finish_ = 0.0f;
    float exposure_ = 0.0f;
    float smoke_ = 0.0f;
    float glow_ = 0.0f;
    float poolTemp_ = 0.0f;
    float poolRadius_ = 0.0f;
    bool poolVisible_ = false;
    Vec3 hotPoint_{};
    Vec3 hotNormal_{0.0f, 1.0f, 0.0f};
    bool hotValid_ = false;
    float frontDirty_ = 0.0f;
    std::vector<float> partHeat_, partMax_, partBurn_, partPeak_;
    std::vector<float> partGas_, partGasMax_, partJet_, partJetMax_, partTouch_;
    std::vector<float> partCalm_;
    std::vector<int> partState_, partHit_, partLit_;
    std::vector<BurnablePartEvent> events_;
    uint64_t eventCount_ = 0;
    BurnableReceiver* receiver_ = nullptr;
    double lastPartEventTime_ = -1.0;
    uint64_t partsSeq_ = 0;
    uint64_t partsSeen_ = 0;
    bool statsPending_ = false;
    bool partsPending_ = false;
    bool statsDiscard_ = false;
    bool partsDiscard_ = false;
    std::vector<BurnableDrip> drips_;
    int dripCursor_ = 0;
    uint32_t rngState_ = 1337u;

    // GPU resources.
    GpuContext* gpu_ = nullptr;
    Buffer restBuf_;
    Buffer staticBuf_;
    Buffer adjacencyBuf_;
    Buffer seedsBuf_[2];
    Buffer curPosBuf_;
    GLuint stateTex_[2] = {0, 0};
    GLuint normalTex_ = 0;
    GLuint baseNormalTex_ = 0;
    GLuint partsTex_ = 0;
    ReadbackRing statsRing_;
    ReadbackRing partsRing_;
};

// CPU-only deterministic geometry self-tests for the reference targets
// (rock, tora, escudo, boneco + stretch tocha_ponta). No GPU needed.
BodySelfTestReport runBurnableGeometrySelfTests(Assets& assets);

} // namespace labfire

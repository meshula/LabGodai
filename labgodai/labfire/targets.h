#pragma once

// Target assemblies, lifecycle, controls and HUD/probe state (t-fire-targets).
//
// The four reference targets (rock, wooden post, iron shield, dummy + wooden/
// iron shield) are cached Burnable instances: lazily built/initialised on
// first selection, kept alive with their heat/melt/health state across
// switches, and only one is active at a time (only the active body writes
// sim.bodyTex()/obstacle/SimBodyState). Rotation (Q/E + --giro-vel) spins the
// rotatable dummy around its base and refreshes its pose/normals/volume;
// reset (R) restores the active target cold, advances the rock seed by 11.31
// and restores the dummy's BonecoFireReceiver health/down state. The module
// also exposes HUD state for t-fire-hud and deterministic lifecycle/receiver
// probes.
//
// Reference sources: scripts/main.gd (_switch_body/_next_body/_reset_body,
// _scene_process_early spin), scripts/burn/rock_body.gd, fire_receiver.gd,
// boneco_fire_receiver.gd, scenes/burnables/*.tscn, assets/burnables/*.tres.

#include "burnable.h"
#include "config.h"
#include "gpu.h"

#include <map>
#include <memory>
#include <string>
#include <vector>

namespace labfire {

class Assets;
class FireSim;

// Static target prefab table (order = T cycle order / reference BURNABLES
// dictionary order): key, kind, node name, body material key, rotatability,
// volume padding, initial rock seed and reference geometry expectations.
struct TargetPrefab {
    const char* key;
    BurnableKind kind;
    const char* nodeName;
    const char* materialKey;
    bool rotatable;
    float volPad;
    double initialSeed;
    int expectedVertices;
    int expectedListedParts;
    int expectedContacts;
    int expectedContactPairs;
};

const TargetPrefab* targetPrefabs(size_t* count = nullptr);
const TargetPrefab* findTargetPrefab(const char* key);
int targetPrefabIndex(const char* key);

// HUD-facing state (name, done message, melt/peak, parts) consumed by
// t-fire-hud later.
struct TargetHudState {
    std::string key;
    std::string title;       // material.hudName
    std::string doneMessage; // material.doneMessage
    bool loaded = false;
    bool done = false;
    bool rotatable = false;
    float melted = 0.0f;
    float peakHeat = 0.0f;
    float peakCelsius = 20.0f;
    float avgHeat = 0.0f;
    float burning = 0.0f;
    double yawDegrees = 0.0;
    int listedParts = 0;
    std::vector<BurnablePartReport> parts;

    float meltedPercent() const { return melted * 100.0f; }
};

// Port of scripts/burn/boneco_fire_receiver.gd: example game receiver with
// per-segment health, damage from heat/burning, down state and extra EVENTO
// lines on top of the generic FireReceiver logs in Burnable. The wooden/iron
// shield parts have no health (only fire-hint lines) and cabeça/tronco are
// vital (their loss knocks the dummy down). restore() is called on R reset.
class BonecoReceiver : public BurnableReceiver {
public:
    static constexpr float kMaxHealth = 100.0f;
    static constexpr float kDamageFromCelsius = 60.0f;
    static constexpr float kDamagePerDegree = 0.05f;
    static constexpr float kBurningDamage = 6.0f;

    void onFireHit(double time, Burnable& body, int part,
                   const BurnablePartReport& info) override;
    void onPartStateChanged(double time, Burnable& body, int part,
                            int oldState, int newState,
                            const BurnablePartReport& info) override;
    void onPartIgnited(double time, Burnable& body, int part,
                       const BurnablePartReport& info) override;
    void onPartsHeated(double time, double dt, Burnable& body,
                       const std::vector<BurnablePartReport>& report) override;

    void restore();
    bool down() const { return down_; }
    float healthFor(const std::string& label) const;

private:
    static bool noHealth(const std::string& label);
    static bool vital(const std::string& label);
    std::map<std::string, float> health_;
    bool down_ = false;
};

struct TargetPrefabProbe {
    bool ok = false;
    std::string detail;
};

struct TargetLifecycleProbe {
    bool ran = false;
    bool lifecycleOk = false;
    bool hudOk = false;
    std::string lifecycleDetail;
    std::string hudDetail;
};

struct TargetReceiverProbe {
    bool ran = false;
    bool ok = false;
    std::string detail;
};

TargetPrefabProbe runTargetPrefabProbe();

class Targets {
public:
    static constexpr int kCount = 4;

    Targets() = default;
    ~Targets() = default;
    Targets(const Targets&) = delete;
    Targets& operator=(const Targets&) = delete;

    // Store initial yaw/auto-spin from cfg and lazily load+activate the
    // initial target (cfg.opts.target). Only that target is loaded at init.
    bool init(GpuContext& gpu, Assets& assets, BodyKernels& kernels, FireSim& sim,
              const Config& cfg, std::string* error = nullptr);
    void destroy(GpuContext& gpu);

    int loadedCount() const;
    int activeIndex() const { return active_; }
    const char* activeKey() const;
    Burnable* active();
    const Burnable* active() const;
    Burnable* find(const char* key);
    const Burnable* find(const char* key) const;

    // Lazy-load `key` if needed (keeping cached bodies), activate it, refresh
    // sim.bodyTex() and feed sim obstacle/body state. Previous active body is
    // deactivated but cached. No-op when already active.
    bool select(const char* key, GpuContext& gpu, Assets& assets,
                BodyKernels& kernels, FireSim& sim, std::string* error = nullptr);
    // Cycle to the next target in prefab order (T).
    bool next(GpuContext& gpu, Assets& assets, BodyKernels& kernels, FireSim& sim,
              std::string* error = nullptr);
    // Reset active target cold (R): Burnable::resetAll + BonecoReceiver::
    // restore; rock seed +11.31; yaw kept; sim state refreshed.
    bool resetActive(GpuContext& gpu, Assets& assets, BodyKernels& kernels,
                     FireSim& sim, std::string* error = nullptr,
                     bool syncReadbacks = true);
    // App fixed-step call: applyToSim on every step, update active body at
    // 30 Hz (even sim frames) exactly like the previous single-body path.
    bool stepActive(GpuContext& gpu, BodyKernels& kernels, FireSim& sim,
                    double updateDt, double time, float impact,
                    const Vec3& jetDir, bool syncReadbacks,
                    std::string* error = nullptr);
    // Q/E (+ auto --giro-vel) spin: rotates only when the active body is
    // rotatable; applies setYaw and refreshes the active body volume/field.
    bool spinStep(float dt, bool qHeld, bool eHeld, GpuContext& gpu,
                  BodyKernels& kernels, FireSim& sim,
                  std::string* error = nullptr);
    void setAutoSpinDeg(double degPerSec) { autoSpinDeg_ = degPerSec; }
    double autoSpinDeg() const { return autoSpinDeg_; }
    double spinRateDeg(bool qHeld, bool eHeld) const;
    bool drainReadbacks(GpuContext& gpu, std::string* error = nullptr);
    TargetHudState hudState() const;

    BonecoReceiver* bonecoReceiver() { return bonecoReceiver_.get(); }

    // Probe helpers (synchronous readbacks allowed in probe phase).
    bool probeLifecycle(GpuContext& gpu, Assets& assets, BodyKernels& kernels,
                        FireSim& sim, TargetLifecycleProbe* out,
                        std::string* error = nullptr);
    bool probeReceiver(TargetReceiverProbe* out, std::string* error = nullptr);

private:
    struct Entry {
        const TargetPrefab* prefab = nullptr;
        bool loaded = false;
        bool gpuReady = false;
        Burnable body;
    };

    bool loadEntry(int idx, GpuContext& gpu, Assets& assets, BodyKernels& kernels,
                   std::string* error);
    static double wrapYaw(double yaw);

    Entry entries_[kCount];
    int active_ = -1;
    double initialYawRad_ = 0.0;
    double autoSpinDeg_ = 0.0;
    std::unique_ptr<BonecoReceiver> bonecoReceiver_;
};

} // namespace labfire

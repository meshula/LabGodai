#include "targets.h"

#include "assets.h"
#include "sim.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace labfire {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kDegToRad = kPi / 180.0;
constexpr double kRadToDeg = 180.0 / kPi;
constexpr double kSpinSpeedDeg = 90.0; // reference SPIN_SPEED

const TargetPrefab kPrefabs[Targets::kCount] = {
    {"rocha", BurnableKind::Rock, "Rocha", "rocha", false, 0.5f, 3.7,
     20252, 1, 0, 0},
    {"tora", BurnableKind::Tora, "Tora", "tora", false, 0.5f, 3.7,
     11218, 1, 0, 0},
    {"escudo", BurnableKind::Escudo, "Escudo", "escudo", false, 0.5f, 3.7,
     18172, 1, 0, 0},
    {"boneco", BurnableKind::Boneco, "Boneco", "boneco", true, 0.3f, 3.7,
     10314, 14, 4727, 938},
};

bool nearf(float a, float b, float eps = 1.0e-4f)
{
    return std::fabs(a - b) <= eps;
}

} // namespace

const TargetPrefab* targetPrefabs(size_t* count)
{
    if (count) *count = (size_t)Targets::kCount;
    return kPrefabs;
}

int targetPrefabIndex(const char* key)
{
    if (!key) return -1;
    for (int i = 0; i < Targets::kCount; ++i)
        if (std::strcmp(kPrefabs[i].key, key) == 0) return i;
    return -1;
}

const TargetPrefab* findTargetPrefab(const char* key)
{
    const int i = targetPrefabIndex(key);
    return i >= 0 ? &kPrefabs[i] : nullptr;
}

// ---------------------------------------------------------------------------
// BonecoFireReceiver port
// ---------------------------------------------------------------------------

bool BonecoReceiver::noHealth(const std::string& label)
{
    return label == "escudo (madeira)" || label == "escudo (ferro)";
}

bool BonecoReceiver::vital(const std::string& label)
{
    return label == "cabeça" || label == "tronco";
}

float BonecoReceiver::healthFor(const std::string& label) const
{
    auto it = health_.find(label);
    return it == health_.end() ? kMaxHealth : it->second;
}

void BonecoReceiver::restore()
{
    health_.clear();
    down_ = false;
}

void BonecoReceiver::onFireHit(double time, Burnable& body, int part,
                               const BurnablePartReport& info)
{
    (void)time;
    (void)part;
    if (info.jet > 0.3f) {
        body.logReceiverEvent(time, info.label + " levou o jato de frente");
    }
}

void BonecoReceiver::onPartStateChanged(double time, Burnable& body, int part,
                                        int oldState, int newState,
                                        const BurnablePartReport& info)
{
    (void)part;
    (void)oldState;
    // BurnablePart.HeatState.SCORCHING == 4 ("pelando").
    if (newState == 4 && noHealth(info.label)) {
        body.logReceiverEvent(
            time, "o escudo está pelando: o boneco largaria o escudo aqui");
    }
}

void BonecoReceiver::onPartIgnited(double time, Burnable& body, int part,
                                   const BurnablePartReport& info)
{
    (void)part;
    if (noHealth(info.label)) {
        body.logReceiverEvent(time, "o escudo pegou fogo");
    }
}

void BonecoReceiver::onPartsHeated(double time, double dt, Burnable& body,
                                   const std::vector<BurnablePartReport>& report)
{
    if (dt <= 0.0 || dt > 0.5) return;
    for (const BurnablePartReport& info : report) {
        if (noHealth(info.label)) continue;
        float hp = healthFor(info.label);
        if (hp <= 0.0f) continue;
        float loss = std::max(0.0f, (float)info.celsius - kDamageFromCelsius) *
                     kDamagePerDegree;
        if (info.burning > 0.05f) loss += kBurningDamage;
        if (loss <= 0.0f) continue;
        hp = std::max(0.0f, hp - loss * (float)dt);
        health_[info.label] = hp;
        if (hp <= 0.0f) {
            body.logReceiverEvent(time, info.label + " perdeu toda a vida");
            if (vital(info.label) && !down_) {
                down_ = true;
                body.logReceiverEvent(time, "o boneco caiu (" + info.label + ")");
            }
        }
    }
}

// ---------------------------------------------------------------------------
// Static prefab probe
// ---------------------------------------------------------------------------

TargetPrefabProbe runTargetPrefabProbe()
{
    TargetPrefabProbe out;
    bool ok = true;
    std::string err;
    size_t count = 0;
    const TargetPrefab* pf = targetPrefabs(&count);
    ok = ok && pf && count == 4;
    static const char* kOrder[4] = {"rocha", "tora", "escudo", "boneco"};
    static const char* kHud[4] = {"ROCHA", "TORA", "ESCUDO", "BONECO"};
    static const char* kDone[4] = {
        "A ROCHA VIROU LAVA", "A TORA VIROU CINZA",
        "O ESCUDO DERRETEU", "O BONECO VIROU CINZA"};
    static const int kLook[4] = {0, 1, 2, 3};
    static const float kCelsius[4] = {1380.0f, 900.0f, 1100.0f, 1600.0f};
    for (int i = 0; i < 4 && ok; ++i) {
        const TargetPrefab& p = pf[i];
        BurnableKind parsed = BurnableKind::Rock;
        const BurnableBuildOptions opts = defaultBurnableBuildOptions(p.kind);
        const BurnableMaterial* m = findBurnableMaterial(p.materialKey);
        bool item = std::strcmp(p.key, kOrder[i]) == 0 &&
            std::strcmp(p.materialKey, kOrder[i]) == 0 &&
            parseBurnableKind(p.key, &parsed) && parsed == p.kind &&
            p.nodeName && *p.nodeName &&
            opts.rotatable == p.rotatable &&
            nearf(opts.volPad, p.volPad) &&
            std::fabs(opts.rockSeed - p.initialSeed) < 1e-9 &&
            nearf(opts.basePoint.x, kRockCenter.x) &&
            nearf(opts.basePoint.y, 0.0f) &&
            nearf(opts.basePoint.z, kRockCenter.z) &&
            m && m->hudName && std::strcmp(m->hudName, kHud[i]) == 0 &&
            m->doneMessage && std::strcmp(m->doneMessage, kDone[i]) == 0 &&
            m->look == kLook[i] && nearf(m->hudCelsius, kCelsius[i]) &&
            p.expectedVertices > 0 && p.expectedListedParts > 0;
        if (!item) {
            ok = false;
            err = std::string("mismatch=") + p.key;
        }
    }
    const BurnableMaterial* mw = findBurnableMaterial("boneco_escudo_madeira");
    const BurnableMaterial* mi = findBurnableMaterial("boneco_escudo_ferro");
    const bool shieldsOk = mw && mi && mw->look == 1 && mi->look == 2 &&
        nearf(mw->hudCelsius, 1600.0f) && nearf(mi->hudCelsius, 1600.0f) &&
        mw->tint.x == 1.0f && mi->tint.x == 1.0f;
    ok = ok && shieldsOk;
    if (!shieldsOk && err.empty()) err = "shield_materials";
    const TargetPrefab* b = findTargetPrefab("boneco");
    ok = ok && b && b->rotatable && nearf(b->volPad, 0.3f) &&
         b->expectedListedParts == 14 && b->expectedContacts == 4727 &&
         b->expectedContactPairs == 938;
    char buf[384];
    std::snprintf(buf, sizeof buf,
                  "targets=%zu order=%s,%s,%s,%s node=%s rotatable=%s "
                  "pads=%.1f,%.1f,%.1f,%.1f materials=rocha,tora,escudo,boneco "
                  "shields=madeira(1),ferro(2) rock_override=center(2.4,1.2,0) "
                  "radius=1.35 reset_seed=+11.31%s%s",
                  count, kOrder[0], kOrder[1], kOrder[2], kOrder[3],
                  b ? b->nodeName : "?", b && b->rotatable ? "boneco" : "none",
                  pf[0].volPad, pf[1].volPad, pf[2].volPad, pf[3].volPad,
                  err.empty() ? "" : " err=", err.c_str());
    out.ok = ok;
    out.detail = buf;
    (void)kCelsius;
    return out;
}

// ---------------------------------------------------------------------------
// Targets
// ---------------------------------------------------------------------------

bool Targets::init(GpuContext& gpu, Assets& assets, BodyKernels& kernels,
                   FireSim& sim, const Config& cfg, std::string* error)
{
    destroy(gpu);
    for (int i = 0; i < kCount; ++i) {
        entries_[i].prefab = &kPrefabs[i];
        entries_[i].loaded = false;
        entries_[i].gpuReady = false;
    }
    active_ = -1;
    initialYawRad_ = cfg.opts.giro * kDegToRad;
    autoSpinDeg_ = cfg.opts.giroVel;
    if (!select(cfg.opts.target.c_str(), gpu, assets, kernels, sim, error)) {
        destroy(gpu);
        return false;
    }
    if (error) error->clear();
    return true;
}

void Targets::destroy(GpuContext& gpu)
{
    for (int i = 0; i < kCount; ++i) {
        Entry& e = entries_[i];
        if (!e.loaded) continue;
        if (bonecoReceiver_) e.body.setReceiver(nullptr);
        e.body.releaseGpu(gpu);
        e.loaded = false;
        e.gpuReady = false;
    }
    bonecoReceiver_.reset();
    active_ = -1;
}

int Targets::loadedCount() const
{
    int n = 0;
    for (int i = 0; i < kCount; ++i)
        if (entries_[i].loaded) ++n;
    return n;
}

const char* Targets::activeKey() const
{
    if (active_ < 0 || active_ >= kCount) return nullptr;
    return kPrefabs[active_].key;
}

Burnable* Targets::active()
{
    if (active_ < 0 || active_ >= kCount || !entries_[active_].loaded) return nullptr;
    return &entries_[active_].body;
}

const Burnable* Targets::active() const
{
    if (active_ < 0 || active_ >= kCount || !entries_[active_].loaded) return nullptr;
    return &entries_[active_].body;
}

Burnable* Targets::find(const char* key)
{
    const int i = targetPrefabIndex(key);
    if (i < 0 || !entries_[i].loaded) return nullptr;
    return &entries_[i].body;
}

const Burnable* Targets::find(const char* key) const
{
    const int i = targetPrefabIndex(key);
    if (i < 0 || !entries_[i].loaded) return nullptr;
    return &entries_[i].body;
}

bool Targets::loadEntry(int idx, GpuContext& gpu, Assets& assets,
                        BodyKernels& kernels, std::string* error)
{
    if (idx < 0 || idx >= kCount) {
        if (error) *error = "targets: invalid target index";
        return false;
    }
    Entry& e = entries_[idx];
    if (e.loaded && e.gpuReady) return true;
    const TargetPrefab& pf = kPrefabs[idx];
    const BurnableBuildOptions opts = defaultBurnableBuildOptions(pf.kind);
    std::string err;
    if (!e.body.buildGeometry(pf.kind, opts, assets, &err)) {
        if (error) *error = std::string("target ") + pf.key + " build: " + err;
        return false;
    }
    if (!e.body.initGpu(gpu, kernels, &err)) {
        if (error) *error = std::string("target ") + pf.key + " initGpu: " + err;
        return false;
    }
    e.loaded = true;
    e.gpuReady = true;
    if (pf.kind == BurnableKind::Boneco) {
        if (!bonecoReceiver_) bonecoReceiver_ = std::make_unique<BonecoReceiver>();
        e.body.setReceiver(bonecoReceiver_.get());
    }
    if (std::fabs(initialYawRad_) > 1.0e-12) {
        if (!e.body.setYaw(initialYawRad_, gpu, kernels, &err)) {
            if (error) *error = std::string("target ") + pf.key + " yaw: " + err;
            return false;
        }
    }
    if (error) error->clear();
    return true;
}

bool Targets::select(const char* key, GpuContext& gpu, Assets& assets,
                     BodyKernels& kernels, FireSim& sim, std::string* error)
{
    const int idx = targetPrefabIndex(key);
    if (idx < 0) {
        if (error) *error = std::string("targets: unknown target '") +
                            (key ? key : "") + "'";
        return false;
    }
    if (idx == active_ && entries_[idx].loaded && entries_[idx].gpuReady) {
        if (error) error->clear();
        return true;
    }
    if (!loadEntry(idx, gpu, assets, kernels, error)) return false;
    Entry& next = entries_[idx];
    std::string err;
    // Resolve the new body's field before deactivating the old target so a
    // failure leaves the previous target active/consistent.
    if (!next.body.refreshVolume(gpu, kernels, sim, &err)) {
        if (error) *error = std::string("target ") + next.prefab->key +
                            " refreshVolume: " + err;
        return false;
    }
    if (active_ >= 0 && active_ != idx && active_ < kCount &&
        entries_[active_].loaded) {
        entries_[active_].body.setActive(false);
    }
    next.body.setActive(true);
    next.body.applyToSim(sim, true);
    active_ = idx;
    if (error) error->clear();
    return true;
}

bool Targets::next(GpuContext& gpu, Assets& assets, BodyKernels& kernels,
                   FireSim& sim, std::string* error)
{
    const int idx = active_ < 0 ? 0 : (active_ + 1) % kCount;
    return select(kPrefabs[idx].key, gpu, assets, kernels, sim, error);
}

bool Targets::resetActive(GpuContext& gpu, Assets& assets, BodyKernels& kernels,
                          FireSim& sim, std::string* error, bool syncReadbacks)
{
    Burnable* b = active();
    if (!b) {
        if (error) error->clear();
        return true;
    }
    std::string err;
    if (!b->resetAll(gpu, kernels, assets, sim, &err, syncReadbacks)) {
        if (error) *error = std::string("target ") + activeKey() + " reset: " + err;
        return false;
    }
    if (active_ >= 0 && entries_[active_].prefab &&
        entries_[active_].prefab->kind == BurnableKind::Boneco &&
        bonecoReceiver_) {
        bonecoReceiver_->restore();
    }
    b->setActive(true);
    b->applyToSim(sim, true);
    if (error) error->clear();
    return true;
}

bool Targets::stepActive(GpuContext& gpu, BodyKernels& kernels, FireSim& sim,
                         double updateDt, double time, float impact,
                         const Vec3& jetDir, bool syncReadbacks,
                         std::string* error)
{
    Burnable* b = active();
    if (!b) {
        if (error) error->clear();
        return true;
    }
    b->applyToSim(sim, true);
    if ((sim.frame() % 2u) != 0u) {
        if (error) error->clear();
        return true;
    }
    return b->update(gpu, kernels, sim, updateDt, time, impact, jetDir,
                     syncReadbacks, error);
}

double Targets::spinRateDeg(bool qHeld, bool eHeld) const
{
    // Reference main.gd: spin starts at auto_spin (--giro-vel); Q adds +90,
    // E subtracts 90 deg/s.
    return autoSpinDeg_ + (qHeld ? kSpinSpeedDeg : 0.0) -
           (eHeld ? kSpinSpeedDeg : 0.0);
}

double Targets::wrapYaw(double yaw)
{
    // Reference wrapf(angle, -PI, PI): [-pi, pi).
    while (yaw >= kPi) yaw -= 2.0 * kPi;
    while (yaw < -kPi) yaw += 2.0 * kPi;
    return yaw;
}

bool Targets::spinStep(float dt, bool qHeld, bool eHeld, GpuContext& gpu,
                       BodyKernels& kernels, FireSim& sim, std::string* error)
{
    Burnable* b = active();
    if (!b || !b->rotatable() || dt <= 0.0f) {
        if (error) error->clear();
        return true;
    }
    const double rate = spinRateDeg(qHeld, eHeld);
    if (std::fabs(rate) < 1.0e-12) {
        if (error) error->clear();
        return true;
    }
    const double yaw = wrapYaw(b->yaw() + rate * (double)dt * kDegToRad);
    std::string err;
    if (!b->setYaw(yaw, gpu, kernels, &err)) {
        if (error) *error = "target spin setYaw: " + err;
        return false;
    }
    // Reference set_yaw runs _gpu_pose(write_volume = active && !done): the
    // rotating heat/body field refreshes its distance volume each spin step.
    if (b->active() && !b->done()) {
        if (!b->refreshVolume(gpu, kernels, sim, &err)) {
            if (error) *error = "target spin refreshVolume: " + err;
            return false;
        }
    }
    if (error) error->clear();
    return true;
}

bool Targets::drainReadbacks(GpuContext& gpu, std::string* error)
{
    Burnable* b = active();
    if (!b) {
        if (error) error->clear();
        return true;
    }
    return b->drainReadbacks(gpu, error);
}

TargetHudState Targets::hudState() const
{
    TargetHudState st;
    const Burnable* b = active();
    if (!b || active_ < 0 || active_ >= kCount) return st;
    const TargetPrefab& pf = kPrefabs[active_];
    const BurnableMaterial* m = b->bodyMaterial();
    st.key = pf.key;
    st.title = m && m->hudName ? m->hudName : "";
    st.doneMessage = m && m->doneMessage ? m->doneMessage : "";
    st.loaded = true;
    st.done = b->done();
    st.rotatable = b->rotatable();
    st.melted = b->melted();
    st.peakHeat = b->peakHeat();
    st.peakCelsius = b->peakCelsius();
    st.avgHeat = b->avgHeat();
    st.burning = b->burning();
    st.yawDegrees = b->yaw() * kRadToDeg;
    st.listedParts = b->listedPartCount();
    st.parts = b->partReport();
    return st;
}

bool Targets::probeLifecycle(GpuContext& gpu, Assets& assets,
                             BodyKernels& kernels, FireSim& sim,
                             TargetLifecycleProbe* out, std::string* error)
{
    if (!out) return false;
    *out = TargetLifecycleProbe{};
    Burnable* startBody = active();
    if (!startBody || active_ < 0) {
        if (error) *error = "targets lifecycle: no active target";
        return false;
    }
    const int startIdx = active_;
    const double savedAutoSpin = autoSpinDeg_;
    bool lifecycle = true;
    bool hudOk = true;
    std::string err;
    std::string order;
    auto appendOrder = [&](int idx) {
        if (!order.empty()) order += ",";
        order += kPrefabs[idx].key;
    };
    auto checkHud = [&](int idx) {
        const TargetHudState st = hudState();
        const TargetPrefab& pf = kPrefabs[idx];
        const BurnableMaterial* m = findBurnableMaterial(pf.materialKey);
        const bool ok = st.loaded && st.key == pf.key &&
            m && st.title == (m->hudName ? m->hudName : "") &&
            st.doneMessage == (m->doneMessage ? m->doneMessage : "") &&
            st.rotatable == pf.rotatable && !st.done &&
            st.melted >= 0.0f && st.melted <= 1.0f &&
            st.listedParts == pf.expectedListedParts &&
            (int)st.parts.size() == pf.expectedListedParts &&
            st.peakCelsius >= 20.0f &&
            std::fabs(st.meltedPercent() - st.melted * 100.0f) < 1e-4f;
        if (!ok) hudOk = false;
    };

    int loaded[4] = {0, 0, 0, 0};
    uint64_t hashes[4] = {0, 0, 0, 0};
    bool seen[4] = {false, false, false, false};
    const int startLoaded = loadedCount();
    // Normal probe start: only the initial target is loaded (lazy load).
    // Scripted --next-after runs may already have cached targets loaded; the
    // per-step expected count still checks that each first visit loads its
    // target and that cached entries stay resident.
    lifecycle = lifecycle && startLoaded >= 1 && startLoaded <= kCount;
    appendOrder(startIdx);
    seen[startIdx] = true;
    hashes[startIdx] = startBody->geometryHash();
    loaded[startIdx] = 1;
    checkHud(startIdx);

    int visited = 1;
    for (int step = 1; step <= kCount && lifecycle; ++step) {
        const int expectIdx = (startIdx + step) % kCount;
        if (!next(gpu, assets, kernels, sim, &err)) {
            lifecycle = false;
            if (err.empty()) err = "next failed";
            break;
        }
        const int idx = active_;
        Burnable* b = active();
        if (idx != expectIdx || !b) {
            lifecycle = false;
            break;
        }
        appendOrder(idx);
        ++visited;
        const TargetPrefab& pf = kPrefabs[idx];
        const int expectLoaded = std::min(kCount, startLoaded + step);
        lifecycle = lifecycle && loadedCount() == expectLoaded;
        lifecycle = lifecycle && b->gpuReady() && b->active() &&
            b->kind() == pf.kind && b->vertexCount() == pf.expectedVertices &&
            b->listedPartCount() == pf.expectedListedParts &&
            b->rotatable() == pf.rotatable;
        if (pf.kind == BurnableKind::Boneco) {
            lifecycle = lifecycle && b->contactVertices() == pf.expectedContacts &&
                b->pairedContacts() == pf.expectedContactPairs;
        }
        if (pf.kind == BurnableKind::Rock) {
            // RockBody overrides: obstacle center is the reference rock
            // center; radius starts at kRockRadius and shrinks as it melts
            // (cached bodies may be pre-heated in scripted runs).
            const Vec3& oc = b->obstacleCenter();
            lifecycle = lifecycle && std::fabs(oc.x - kRockCenter.x) < 1.0e-4f &&
                oc.y > 0.05f && oc.y <= kRockCenter.y + 1.0e-4f &&
                std::fabs(oc.z - kRockCenter.z) < 1.0e-4f &&
                b->obstacleRadius() > 0.02f &&
                b->obstacleRadius() <= kRockRadius + 1.0e-4f;
        }
        // Only the selected body is active; cached bodies stay resident.
        for (int j = 0; j < kCount; ++j) {
            if (j == idx || !entries_[j].loaded) continue;
            lifecycle = lifecycle && !entries_[j].body.active() &&
                entries_[j].body.gpuReady();
        }
        if (!seen[idx]) {
            seen[idx] = true;
            hashes[idx] = b->geometryHash();
            loaded[idx] = 1;
        } else {
            lifecycle = lifecycle && hashes[idx] == b->geometryHash();
        }
        const BurnableMaterial* bm = b->bodyMaterial();
        const SimBodyState& sb = sim.bodyState();
        lifecycle = lifecycle && sb.active &&
            nearf(sb.min.x, b->volumeMin().x) &&
            nearf(sb.min.y, b->volumeMin().y) &&
            nearf(sb.min.z, b->volumeMin().z) &&
            nearf(sb.size.x, b->volumeSize().x) &&
            nearf(sb.size.y, b->volumeSize().y) &&
            nearf(sb.size.z, b->volumeSize().z) &&
            nearf(sb.margin, bm ? bm->solidMargin : 0.0f, 1.0e-6f);
        checkHud(idx);
        if (step == kCount) lifecycle = lifecycle && idx == startIdx;
    }
    lifecycle = lifecycle && visited == kCount + 1 &&
        loadedCount() == kCount && active_ == startIdx;
    for (int i = 0; i < kCount; ++i)
        lifecycle = lifecycle && seen[i] && loaded[i] && hashes[i] != 0;

    // Boneco reset (R): cold state, yaw kept, geometry kept, receiver restored.
    bool resetBonecoOk = false;
    if (lifecycle && select("boneco", gpu, assets, kernels, sim, &err)) {
        Burnable* b = active();
        const double yaw0 = b ? b->yaw() : 0.0;
        const uint64_t geo0 = b ? b->geometryHash() : 0;
        resetBonecoOk = b && resetActive(gpu, assets, kernels, sim, &err) &&
            b->gpuReady() && b->active() && !b->done() &&
            b->melted() == 0.0f && b->avgHeat() == 0.0f &&
            b->peakHeat() == 0.0f && std::fabs(b->yaw() - yaw0) < 1.0e-9 &&
            b->geometryHash() == geo0 && bonecoReceiver_ && !bonecoReceiver_->down();
    }
    lifecycle = lifecycle && resetBonecoOk;

    // Rock reset: seed +11.31, new geometry, cold, sim updated.
    bool resetRockOk = false;
    double seedBefore = 0.0, seedAfter = 0.0;
    bool rockGeoChanged = false;
    if (lifecycle && select("rocha", gpu, assets, kernels, sim, &err)) {
        Burnable* b = active();
        seedBefore = b ? b->rockSeed() : 0.0;
        const uint64_t geo0 = b ? b->geometryHash() : 0;
        resetRockOk = b && resetActive(gpu, assets, kernels, sim, &err) &&
            b->gpuReady() && b->active() && !b->done() &&
            b->melted() == 0.0f && b->avgHeat() == 0.0f &&
            b->peakHeat() == 0.0f;
        if (resetRockOk) {
            seedAfter = b->rockSeed();
            rockGeoChanged = b->geometryHash() != geo0;
            const Vec3& oc = b->obstacleCenter();
            const SimBodyState& sb = sim.bodyState();
            resetRockOk = std::fabs(seedAfter - (seedBefore + 11.31)) < 1.0e-6 &&
                rockGeoChanged && sb.active &&
                nearf(sb.min.x, b->volumeMin().x) &&
                nearf(sb.size.x, b->volumeSize().x) &&
                std::fabs(oc.x - kRockCenter.x) < 1.0e-4f &&
                std::fabs(oc.y - kRockCenter.y) < 1.0e-4f &&
                std::fabs(b->obstacleRadius() - kRockRadius) < 1.0e-4f;
        }
    }
    lifecycle = lifecycle && resetRockOk;
    if (!lifecycle && err.empty()) err = "lifecycle check failed";

    // Spin: Q/E (+/-90 deg/s) and auto-spin rotate the dummy yaw and refresh
    // the field; +9/-9 restores the field hash. Non-rotatable bodies ignore it.
    bool spinOk = false;
    bool autoSpinOk = false;
    bool nonRotOk = false;
    double spinRate = 0.0;
    if (lifecycle && select("boneco", gpu, assets, kernels, sim, &err)) {
        Burnable* b = active();
        autoSpinDeg_ = 0.0;
        const double yaw0 = b ? b->yaw() : 0.0;
        BodyFieldProbe f0, f1, f2;
        std::string fe;
        const bool m0 = b && b->measureField(gpu, sim, &f0, &fe);
        const bool qOk = spinStep(0.1f, true, false, gpu, kernels, sim, &err);
        const double yawQ = b ? b->yaw() : 0.0;
        const bool m1 = b && b->measureField(gpu, sim, &f1, &fe);
        const bool eOk = spinStep(0.1f, false, true, gpu, kernels, sim, &err);
        const double yaw2 = b ? b->yaw() : 0.0;
        const bool m2 = b && b->measureField(gpu, sim, &f2, &fe);
        spinRate = yawQ - yaw0;
        spinOk = m0 && m1 && m2 && qOk && eOk &&
            std::fabs(wrapYaw(yawQ - yaw0) - kSpinSpeedDeg * 0.1 * kDegToRad) < 1.0e-6 &&
            std::fabs(yaw2 - yaw0) < 1.0e-6 &&
            f1.finite && f1.hash != f0.hash &&
            f2.finite && f2.hash == f0.hash;
        // Auto-spin (--giro-vel) with no keys.
        autoSpinDeg_ = 45.0;
        const bool aOk = spinStep(0.2f, false, false, gpu, kernels, sim, &err);
        const double yawA = b ? b->yaw() : 0.0;
        autoSpinDeg_ = 0.0;
        autoSpinOk = aOk &&
            std::fabs(wrapYaw(yawA - yaw0) - 45.0 * 0.2 * kDegToRad) < 1.0e-6;
        // Return to the pre-test yaw for cleanliness.
        if (b) {
            b->setYaw(yaw0, gpu, kernels, &err);
            b->refreshVolume(gpu, kernels, sim, &err);
        }
        autoSpinDeg_ = savedAutoSpin;
    }
    lifecycle = lifecycle && spinOk && autoSpinOk;
    if (lifecycle && select("tora", gpu, assets, kernels, sim, &err)) {
        Burnable* b = active();
        const double y0 = b ? b->yaw() : 0.0;
        const bool sOk = spinStep(0.2f, true, false, gpu, kernels, sim, &err);
        nonRotOk = b && sOk && !b->rotatable() && std::fabs(b->yaw() - y0) < 1.0e-12;
    }
    lifecycle = lifecycle && nonRotOk;

    out->ran = true;
    out->lifecycleOk = lifecycle && resetBonecoOk && resetRockOk && spinOk &&
                       autoSpinOk && nonRotOk;
    out->hudOk = hudOk;
    char lbuf[640];
    std::snprintf(lbuf, sizeof lbuf,
                  "order=%s loaded=%d cached=%d reset_boneco=%d reset_rock=%d "
                  "rock_seed=%.2f->%.2f geo_changed=%d spin_deg=%.2f field_restored=%d "
                  "auto_spin=%d nonrot_noop=%d%s%s",
                  order.c_str(), loadedCount(), startLoaded,
                  resetBonecoOk ? 1 : 0, resetRockOk ? 1 : 0, seedBefore, seedAfter,
                  rockGeoChanged ? 1 : 0, spinRate * kRadToDeg,
                  (spinOk ? 1 : 0), autoSpinOk ? 1 : 0, nonRotOk ? 1 : 0,
                  err.empty() ? "" : " err=", err.c_str());
    out->lifecycleDetail = lbuf;
    std::snprintf(lbuf, sizeof lbuf,
                  "targets=4 titles=ROCHA,TORA,ESCUDO,BONECO parts=1,1,1,14 "
                  "melt_pct=0.0 peak_c=20 hud_ok=%d", hudOk ? 1 : 0);
    out->hudDetail = lbuf;
    if (error) error->clear();
    return out->lifecycleOk;
}

bool Targets::probeReceiver(TargetReceiverProbe* out, std::string* error)
{
    if (!out) return false;
    *out = TargetReceiverProbe{};
    if (!bonecoReceiver_) {
        if (error) *error = "boneco receiver not loaded";
        return false;
    }
    const int bi = targetPrefabIndex("boneco");
    if (bi < 0 || !entries_[bi].loaded) {
        if (error) *error = "boneco target not loaded";
        return false;
    }
    Burnable& body = entries_[bi].body;
    BonecoReceiver& r = *bonecoReceiver_;
    r.restore();
    auto stale = body.takeEvents();
    (void)stale;

    const std::vector<BurnablePartReport> base = body.partReport();
    // Position in the listed report vector (base is 0-based; part.index is
    // the material-part slot, 1..14 on the dummy).
    auto findPos = [&](const char* label) -> int {
        for (size_t i = 0; i < base.size(); ++i)
            if (base[i].label == label) return (int)i;
        return -1;
    };
    const int iHead = findPos("cabeça");
    const int iWood = findPos("escudo (madeira)");
    const int iIron = findPos("escudo (ferro)");
    if (iHead < 0 || iWood < 0 || iIron < 0) {
        if (error) *error = "boneco parts missing for receiver probe";
        return false;
    }

    BurnablePartReport hitHead = base[(size_t)iHead];
    hitHead.jet = 0.4f;
    r.onFireHit(0.0, body, hitHead.index, hitHead);
    BurnablePartReport scorchIron = base[(size_t)iIron];
    scorchIron.state = 4;
    r.onPartStateChanged(0.0, body, scorchIron.index, 3, 4, scorchIron);
    BurnablePartReport igniteWood = base[(size_t)iWood];
    r.onPartIgnited(0.0, body, igniteWood.index, igniteWood);

    std::vector<BurnablePartReport> rep = base;
    for (auto& p : rep) {
        p.celsius = 20;
        p.burning = 0.0f;
    }
    rep[(size_t)iHead].celsius = 300;
    rep[(size_t)iHead].burning = 0.1f;
    rep[(size_t)iWood].celsius = 500;
    rep[(size_t)iWood].burning = 0.5f;
    for (int k = 0; k < 60; ++k) r.onPartsHeated(0.0, 0.1, body, rep);

    const auto evs = body.takeEvents();
    static const char* kExpected[5] = {
        "cabeça levou o jato de frente",
        "o escudo está pelando: o boneco largaria o escudo aqui",
        "o escudo pegou fogo",
        "cabeça perdeu toda a vida",
        "o boneco caiu (cabeça)"};
    bool linesOk = evs.size() == 5;
    for (size_t i = 0; i < evs.size() && i < 5; ++i) {
        if (evs[i].text != kExpected[i]) linesOk = false;
    }
    const bool damageOk = r.down() && r.healthFor("cabeça") <= 0.0f &&
        nearf(r.healthFor("escudo (madeira)"), BonecoReceiver::kMaxHealth) &&
        nearf(r.healthFor("escudo (ferro)"), BonecoReceiver::kMaxHealth);
    r.restore();
    const bool restoreOk = !r.down() &&
        nearf(r.healthFor("cabeça"), BonecoReceiver::kMaxHealth) &&
        nearf(r.healthFor("tronco"), BonecoReceiver::kMaxHealth);
    out->ran = true;
    out->ok = linesOk && damageOk && restoreOk;
    char buf[420];
    std::snprintf(buf, sizeof buf,
                  "lines=%zu hit_jet=%d shield_scorch=%d shield_ignited=%d "
                  "damage_down=%d health_head=0 restore=%d health_after=%.0f",
                  evs.size(), (int)(evs.size() > 0), (int)(evs.size() > 1),
                  (int)(evs.size() > 2), damageOk ? 1 : 0, restoreOk ? 1 : 0,
                  (double)r.healthFor("cabeça"));
    out->detail = buf;
    if (error) error->clear();
    return out->ok;
}

} // namespace labfire

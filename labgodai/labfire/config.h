#pragma once

// LabFire configuration: world constants, quality presets, tunables schemas,
// live parameter stores, structured CLI options/precedence, fixed-step clock
// and deterministic firing schedule.
//
// Single source of truth for all modules: no other module parses argv or the
// environment. Tables and precedence follow docs/simulation-contract.md §2,
// §8, §9 and reference scripts/core/fire_config.gd, scripts/sim/fire_sim.gd,
// scripts/sim/fire_volume_effect.gd, scripts/fire_app.gd and
// scripts/scene/world_env.gd. Notes/deviations: docs/config.md in LabFire.

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace labfire {

inline constexpr double kSimDt = 1.0 / 60.0;

// ---------------------------------------------------------------------------
// World constants (contract §2)
// ---------------------------------------------------------------------------

struct Vec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

inline constexpr Vec3 kBoxMin{-6.0f, 0.0f, -4.0f};
inline constexpr Vec3 kBoxSize{16.0f, 8.0f, 8.0f};
inline constexpr Vec3 kMouthPos{-4.7f, 3.15f, 0.0f};
inline constexpr Vec3 kRockCenter{2.4f, 1.2f, 0.0f};
inline constexpr float kRockRadius = 1.35f;
inline constexpr float kLutTmax = 2.0f;
inline constexpr int kBodyRes = 64;

struct WorldConstants {
    Vec3 boxMin = kBoxMin;
    Vec3 boxSize = kBoxSize;
    Vec3 mouthPos = kMouthPos;
    Vec3 rockCenter = kRockCenter;
    float rockRadius = kRockRadius;
    float lutTmax = kLutTmax;
    double simDt = kSimDt;
    Vec3 jetDir{};        // normalize(rockCenter + (0,0.15,0) - mouthPos)
    float jetReach = 0.0f; // distance(mouthPos, rockCenter)
    Vec3 moonDir{};       // normalize(-0.55, 0.5, -0.67)
    Vec3 windDir{1.0f, 0.0f, 0.0f}; // dragon default normalize(jetDir.x,0,jetDir.z)
    int bodyRes[3] = {kBodyRes, kBodyRes, kBodyRes};
};

const WorldConstants& worldConstants();

// ---------------------------------------------------------------------------
// Quality presets (contract §2)
// ---------------------------------------------------------------------------

struct Preset {
    const char* name = "high";
    int grid[3] = {256, 128, 128};
    int steps = 96;
    float scale = 0.6f;
    int maxWidth = 1152;
    int jacobi = 20;
    bool mac = true;
    int embers = 24000;
    int shadow = 2048;
    // Effective solver overrides (CLI/optional solver flags).
    std::string solver = "mac";
    std::string gasVelocity = "centro";
    bool stepsForced = false;
    // Derived grid dimensions and cell count (filled by Config, zero on table).
    int half[3] = {0, 0, 0};
    int quarter[3] = {0, 0, 0};
    int eighth[3] = {0, 0, 0};
    int cells = 0;
};

const char* defaultPresetName();
const char* const* presetOrder(size_t* count = nullptr);
const Preset* allPresets(size_t* count = nullptr);
const Preset* findPreset(const char* name);
int presetIndex(const char* name);

// ---------------------------------------------------------------------------
// Tunables descriptors (contract §8.4; UI section order per ui-design §4.2)
// ---------------------------------------------------------------------------

struct TunableDesc {
    const char* key;
    const char* label;
    float lo;
    float hi;
    float defaultValue;
    bool enabled = true;
};

struct TunableSectionDesc {
    const char* title;
    const TunableDesc* items;
    size_t count;
};

const TunableDesc* fluidTunables(size_t* count = nullptr);       // 19 (FireSim.TUNABLES)
const TunableDesc* lookTunables(size_t* count = nullptr);        // 12 (FireVolumeEffect.TUNABLES)
const TunableDesc* lensTunables(size_t* count = nullptr);        // 4 (LENS_TUNABLES)
const TunableDesc* lensColorTunables(size_t* count = nullptr);   // 6 (lens + tonemap + auto exposure)
const TunableDesc* sceneTunables(size_t* count = nullptr);       // 6 ("Cena")
const TunableDesc* embersTunables(size_t* count = nullptr);      // 1 ("Brasas")
const TunableDesc* findTunableDesc(const char* key);
// Dragon P0/P1 panel sections in reference order: Fluido, Aparência do gás,
// Brasas, Lente e cor, Cena. Corridor "Tochas" is stretch/deferred.
const TunableSectionDesc* dragonTunableSections(size_t* count = nullptr);

bool isSetOverrideKey(const char* key);
bool isLookKey(const char* key);

// ---------------------------------------------------------------------------
// Live parameter stores
// ---------------------------------------------------------------------------

struct SimParams {
    // blow / jet
    float jet_front = 0.0f;
    float jet_tail = 0.0f;
    float jet_speed = 34.0f;
    float jet_r0 = 0.4f;
    float jet_r1 = 1.05f;
    float impact = 0.0f;
    float fuel_rich = 0.7f;
    // combustion
    float burn_rate = 2.2f;
    float heat = 0.9f;
    float soot_yield = 1.5f;
    float expansion = 1.6f;
    float cool = 1.6f;
    float soot_fade = 0.42f;
    // forces
    float buoyancy = 3.4f;
    float weight = 0.05f;
    float drag = 0.6f;
    float wind = 4.0f;
    float push = 4.0f;
    float confine = 26.0f;
    float subgrid = 8.0f;
    float viscosity = 0.03f;
    float turbulence = 55.0f;
    float wrap = 22.0f;
    // rock / mouth
    float rock_radius = kRockRadius;
    float rock_smoke = 0.0f;
    float mouth_smoke = 0.0f;
    float mouth_smoke_gain = 1.0f;
    // scene extras (--set keys; not in FireSim.u)
    float body_scale = 1.0f;
    float noise_freq = 1.0f;
    float noise_rate = 1.0f;

    void resetDefaults();
    void applyMacDefaults(); // expansion=0.8, turbulence=38, confine=18
    bool set(const char* key, float value);
    bool get(const char* key, float& out) const;
    static bool hasKey(const char* key);
};

struct LookParams {
    // FireVolumeEffect.look (12)
    float emit_gain = 2.2f;
    float flame_body = 4.5f;
    float front_boost = 0.12f;
    float thickness = 0.9f;
    float edge = 0.35f;
    float smoke_albedo = 0.34f;
    float relief = 0.7f;
    float fire_on_smoke = 2.0f;
    float far_on_smoke = 1.5f;
    float moon_on_smoke = 0.5f;
    float hold_hue = 0.2f;
    float history = 0.55f;

    void resetDefaults();
    bool set(const char* key, float value);
    bool get(const char* key, float& out) const;
    static bool hasKey(const char* key);
};

struct LensParams {
    float chroma = 0.008f;
    float streak = 0.035f;
    float soot_tint = 1.0f;
    float phase_g = 0.35f;

    void resetDefaults();
    void disable();
    bool set(const char* key, float value);
    bool get(const char* key, float& out) const;
};

struct PostParams {
    float haze = 0.012f;
    float vignette = 0.55f;
    float grain = 0.035f;
    float post_time = 0.0f;

    void resetDefaults();
    bool set(const char* key, float value);
    bool get(const char* key, float& out) const;
};

struct EnvParams {
    enum class Tonemap { AgX, ACES };

    Tonemap tonemap = Tonemap::AgX;
    float autoExposure = 1.0f;
    float agxExposure = 0.5f;
    float agxContrast = 1.45f;
    // Current environment tonemap_exposure (AgX = agxExposure; ACES = 0.9/0.6/1.8).
    float tonemapExposure = 0.5f;
    float glowIntensity = 0.32f;
    float glowThreshold = 1.1f;
    float giGain = 2.2f;
    float rtStrength = 0.0f; // always 0 (no hardware RT in LabFire)
    float emitterVolume = 1.05f;

    static constexpr float kAcesExposure = 0.9f / 0.6f / 1.8f; // 0.833333...
    static constexpr float kExposureScale = 0.6f * 1.8f;       // 1.08
    static constexpr float kAutoExposureMid = 0.25f;
    static constexpr float kAutoExposureScale = 0.22f;
    static constexpr float kAutoExposureSpeed = 0.9f;

    void resetDefaults();
    void setTonemap(Tonemap t);
    bool setTonemapName(const char* name);
    const char* tonemapName() const;
    void setAutoExposure(float value);
    void setAgxExposure(float value);
    void setAgxContrast(float value);
    float sceneExposure() const;
    void setSceneExposure(float value);
    float autoExposureMinSensitivity() const;
    float autoExposureMaxSensitivity() const;
};

// ---------------------------------------------------------------------------
// Structured CLI options + parsed effective Config
// ---------------------------------------------------------------------------

struct FloatOverride {
    std::string key;
    float value = 0.0f;
};

struct Options {
    // quality / solver overrides
    std::string preset = "high";
    bool hasSteps = false;
    int steps = 0;
    bool hasJacobi = false;
    int jacobi = 0;
    bool macCormack = true;
    std::string solver = "mac";
    std::string gasVelocity = "centro";

    // --set / --look (ordered; later assignments override earlier ones)
    std::vector<FloatOverride> setOverrides;
    std::vector<FloatOverride> lookOverrides;
    std::vector<FloatOverride> postOverrides; // --post=haze=..,vignette=..,grain=..
    bool lensEnabled = true;

    // color / post / GI
    std::string tonemap = "agx";
    float autoExposure = 1.0f;
    float agxExposure = 0.5f;
    float agxContrast = 1.45f;
    float gi = 2.2f;

    // timing / capture / profile
    double time = 0.0;
    std::string stillPath;
    std::string simViewPath; // validation-only single-box simulation raymarch PNG
    bool probe = false;
    bool profile = false;
    double profileSeconds = 1.0;
    double quitAfter = -1.0;

    // dragon / UI
    bool hud = true;
    bool panel = false;
    std::string language = "pt";     // pt|en|es UI display language
    bool studio = false;
    bool eventos = false;
    std::string cam;                 // validated dragon preset name or empty
    std::string target = "rocha";    // validated rocha|tora|escudo|boneco
    double giro = 0.0;               // degrees (CLI surface)
    double giroVel = 0.0;            // degrees/s (CLI surface)
    double resetAfter = -1.0;        // scripted reset on sim clock (<0 = none)
    double nextAfter = -1.0;         // scripted target switch on sim clock
    bool autofireSet = false;
    double autofire = 0.0;
    double fireFor = 1.0e9;
    bool noDragon = false;
    bool noRock = false;
    bool noEmbers = false;
    bool noVolume = false;
    bool noSim = false;
    bool rtRequested = false;        // accepted parity flag; RT is always off

    // optional / deferred flags parsed for later tasks
    bool diag = false;
    bool fullscreen = false;
    int vsync = -1;
    int maxFps = 0;
    bool hasImpactLight = false;
    float impactLight = 0.0f;
    bool hasSwitchTo = false;
    std::string switchTo;
    double switchAfter = 4.0;
    int windowWidth = 0;             // 0 = default 1600
    int windowHeight = 0;            // 0 = default 900
    std::string scene = "dragao";    // corridor stretch not implemented yet
};

struct Config {
    Options opts;
    Preset preset;
    SimParams sim;
    LookParams look;
    LensParams lens;
    PostParams post;
    EnvParams env;
    double yawRadians = 0.0;
    double yawVelocityRadiansPerSecond = 0.0;

    // Built-in defaults -> preset -> solver overrides -> --set -> --look ->
    // lens/color -> scene flags. Rebuilds all live stores from options.
    void build(const Options& options);

    // Validated runtime preset switch (HUD chip / --switch-to hook): exact
    // preset name required; on success replaces opts.preset and rebuilds the
    // effective preset/stores reapplying CLI overrides. Unknown names leave the
    // current configuration untouched and fill `error` (optionally logs).
    bool selectPreset(const char* name, std::string* error = nullptr);

    // Invariants for probe/runtime diagnostics.
    bool validate(std::string* error = nullptr) const;

    // Live tunables binding (all descriptor keys + panel extras).
    bool getTunable(const char* key, float& out) const;
    bool setTunable(const char* key, float value);

    // Deterministic firing schedule evaluated on a clock time (sim time during
    // pre-roll/deterministic modes; wall time in interactive frames).
    bool firingAtTime(double time) const;
    bool firingAtSimTime(double simTime) const { return firingAtTime(simTime); }
    bool firingAtWallTime(double wallTime) const { return firingAtTime(wallTime); }
    // Interactive firing: holding Space breathes fire manually; releasing it
    // falls back to the scripted --autofire/--fire-for window (if any).
    bool firingAtInteractiveTime(double wallTime, bool spaceHeld) const {
        return spaceHeld || firingAtWallTime(wallTime);
    }
};

// Fixed 1/60 simulation clock (contract §9). Wall dt is clamped to 0.1 s,
// accumulator capped at 3*SIM_DT, maxSteps = 2 when raw dt < 0.022 s else 1,
// step taken while acc >= 0.9*SIM_DT. `dueSteps` only prepares the count and
// subtracts the accumulator; call `stepOnce()` per executed step to advance
// simTime/frame (reference: step, then sim_time += SIM_DT).
struct FixedStepClock {
    double accumulator = 0.0;
    double simTime = 0.0;
    uint64_t frame = 0;

    void reset();
    int dueSteps(double rawWallDt, bool allowSteps = true);
    void stepOnce();
    int advance(double rawWallDt, bool allowSteps = true); // dueSteps + stepOnce loop
    static int maxStepsFor(double rawWallDt) { return rawWallDt < 0.022 ? 2 : 1; }
};

int preRollSteps(double seconds); // llround(seconds*60), non-negative

enum class ParseStatus { Ok, Help, Error };

// Parses argv into Options (single parser). Warnings go to stderr unless a
// warnings vector is supplied (used by unit tests). Never aborts on bad
// values: unknown/malformed entries warn and are ignored/clamped per §8.1.
ParseStatus parseCli(int argc, char** argv, Options& out, std::string& error,
                     std::vector<std::string>* warnings = nullptr);

void printUsage(std::FILE* out, const char* argv0);

// Backward-compatible schedule helper (same rule as Config::firingAtTime).
bool deterministicFiring(const Options& o, double simTime);

struct ConfigSelfTestCase {
    std::string id;
    bool pass = false;
    std::string detail;
};

struct ConfigSelfTestReport {
    bool ran = true;
    std::vector<ConfigSelfTestCase> cases;
};

// Unit-style checks for presets/world/tunables/CLI precedence/clock/firing/
// runtime preset switch/live tunable bindings.
ConfigSelfTestReport configSelfTest();

} // namespace labfire

#include "config.h"

#include <algorithm>
#include <cerrno>
#include <cfloat>
#include <cmath>
#include <cstdarg>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <unordered_set>

namespace labfire {

// ---------------------------------------------------------------------------
// World constants
// ---------------------------------------------------------------------------

const WorldConstants& worldConstants()
{
    static const WorldConstants wc = [] {
        WorldConstants c;
        const float dx = c.rockCenter.x - c.mouthPos.x;
        const float dy = c.rockCenter.y - c.mouthPos.y;
        const float dz = c.rockCenter.z - c.mouthPos.z;
        c.jetReach = static_cast<float>(std::sqrt(double(dx) * dx + double(dy) * dy + double(dz) * dz));

        const float aimX = c.rockCenter.x - c.mouthPos.x;
        const float aimY = (c.rockCenter.y + 0.15f) - c.mouthPos.y;
        const float aimZ = c.rockCenter.z - c.mouthPos.z;
        const double aimLen = std::sqrt(double(aimX) * aimX + double(aimY) * aimY + double(aimZ) * aimZ);
        if (aimLen > 0.0) {
            c.jetDir = Vec3{static_cast<float>(aimX / aimLen),
                            static_cast<float>(aimY / aimLen),
                            static_cast<float>(aimZ / aimLen)};
        }
        const double moonLen = std::sqrt(0.55 * 0.55 + 0.5 * 0.5 + 0.67 * 0.67);
        c.moonDir = Vec3{static_cast<float>(-0.55 / moonLen),
                         static_cast<float>(0.5 / moonLen),
                         static_cast<float>(-0.67 / moonLen)};
        const double windLen = std::sqrt(double(c.jetDir.x) * c.jetDir.x +
                                         double(c.jetDir.z) * c.jetDir.z);
        if (windLen > 1e-6) {
            c.windDir = Vec3{static_cast<float>(c.jetDir.x / windLen), 0.0f,
                             static_cast<float>(c.jetDir.z / windLen)};
        } else {
            c.windDir = Vec3{1.0f, 0.0f, 0.0f};
        }
        c.bodyRes[0] = c.bodyRes[1] = c.bodyRes[2] = kBodyRes;
        return c;
    }();
    return wc;
}

// ---------------------------------------------------------------------------
// Quality presets
// ---------------------------------------------------------------------------

namespace {

const Preset kPresetTable[] = {
    // name, grid, steps, scale, max_width, jacobi, mac, embers, shadow
    {"potato",     {96, 48, 48},    40,  0.4f, 640,  8,  false, 2000,   1024},
    {"low",        {128, 64, 64},   56,  0.5f, 800,  12, false, 6000,   1024},
    {"medium",     {192, 96, 96},   72,  0.5f, 960,  16, true,  12000,  2048},
    {"high",       {256, 128, 128}, 96,  0.6f, 1152, 20, true,  24000,  2048},
    {"ultra",      {320, 160, 160}, 128, 0.8f, 1600, 28, true,  40000,  4096},
    {"inferno",    {384, 192, 192}, 176, 1.0f, 4096, 40, true,  80000,  4096},
    {"cataclismo", {512, 256, 256}, 224, 1.0f, 4096, 48, true,  120000, 8192},
};

const char* const kPresetOrder[] = {
    "potato", "low", "medium", "high", "ultra", "inferno", "cataclismo",
};

constexpr size_t kPresetCount = sizeof(kPresetTable) / sizeof(kPresetTable[0]);

// ---------------------------------------------------------------------------
// Tunables descriptors (reference labels, contract §8.4 defaults/ranges)
// ---------------------------------------------------------------------------

const TunableDesc kFluidTunables[] = {
    {"jet_speed", "velocidade do jato", 5.0f, 70.0f, 34.0f},
    {"jet_r0", "raio na boca", 0.1f, 1.0f, 0.4f},
    {"jet_r1", "raio no alvo", 0.3f, 2.5f, 1.05f},
    {"fuel_rich", "combustível do sopro", 0.1f, 1.5f, 0.7f},
    {"burn_rate", "taxa de queima", 0.3f, 8.0f, 2.2f},
    {"heat", "calor liberado", 0.2f, 3.0f, 0.9f},
    {"expansion", "expansão do gás", 0.0f, 6.0f, 1.6f},
    {"cool", "resfriamento", 0.1f, 5.0f, 1.6f},
    {"soot_yield", "fumaça do fogo", 0.0f, 5.0f, 1.5f},
    {"soot_fade", "dissipação da fumaça", 0.0f, 2.0f, 0.42f},
    {"buoyancy", "empuxo", 0.0f, 12.0f, 3.4f},
    {"wind", "vento", 0.0f, 20.0f, 4.0f},
    {"push", "empurrão pós-impacto", 0.0f, 20.0f, 4.0f},
    {"confine", "redemoinhos", 0.0f, 80.0f, 26.0f},
    {"turbulence", "turbulência", 0.0f, 150.0f, 55.0f},
    {"subgrid", "rasgo fino", 0.0f, 20.0f, 8.0f},
    {"viscosity", "viscosidade", 0.0f, 0.3f, 0.03f},
    {"wrap", "abraço na pedra", 0.0f, 60.0f, 22.0f},
    {"mouth_smoke_gain", "fumaça na boca ao parar", 0.0f, 4.0f, 1.0f},
};

const TunableDesc kLookTunables[] = {
    {"emit_gain", "brilho da chama", 0.0f, 10.0f, 2.2f},
    {"flame_body", "corpo da chama", 0.0f, 12.0f, 4.5f},
    {"front_boost", "frente de chama", 0.0f, 1.0f, 0.12f},
    {"thickness", "espessura da fumaça", 0.0f, 4.0f, 0.9f},
    {"edge", "borda da fumaça", 0.02f, 2.0f, 0.35f},
    {"smoke_albedo", "claridade da fumaça", 0.0f, 1.0f, 0.34f},
    {"relief", "relevo das dobras", 0.0f, 1.0f, 0.7f},
    {"fire_on_smoke", "fogo na fumaça (perto)", 0.0f, 6.0f, 2.0f},
    {"far_on_smoke", "fogo na fumaça (longe)", 0.0f, 6.0f, 1.5f},
    {"moon_on_smoke", "luar na fumaça", 0.0f, 3.0f, 0.5f},
    {"hold_hue", "teto de brilho", 0.0f, 1.0f, 0.2f},
    {"history", "filtro temporal", 0.0f, 0.9f, 0.55f},
};

const TunableDesc kLensTunables[] = {
    {"chroma", "aberração cromática", 0.0f, 0.06f, 0.008f},
    {"streak", "risco anamórfico", 0.0f, 0.4f, 0.035f},
    {"soot_tint", "cor da fuligem no fundo", 0.0f, 2.0f, 1.0f},
    {"phase_g", "espalhamento da fumaça", 0.0f, 0.8f, 0.35f},
};

const TunableDesc kLensColorTunables[] = {
    {"chroma", "aberração cromática", 0.0f, 0.06f, 0.008f},
    {"streak", "risco anamórfico", 0.0f, 0.4f, 0.035f},
    {"soot_tint", "cor da fuligem no fundo", 0.0f, 2.0f, 1.0f},
    {"phase_g", "espalhamento da fumaça", 0.0f, 0.8f, 0.35f},
    {"tonemap", "tone mapping (0 ACES · 1 AgX)", 0.0f, 1.0f, 1.0f},
    {"auto_exposure", "exposição automática", 0.0f, 1.0f, 1.0f},
};

const TunableDesc kSceneTunables[] = {
    {"gi", "luz do fogo na cena", 0.0f, 8.0f, 2.2f},
    {"fire_rt_shadow", "sombra do fogo (ray tracing)", 0.0f, 1.0f, 0.0f, false},
    {"exposure", "exposição", 0.2f, 3.0f, 0.54f},
    {"haze", "miragem de calor", 0.0f, 0.05f, 0.012f},
    {"bloom", "bloom", 0.0f, 2.0f, 0.32f},
    {"bloom_threshold", "bloom limiar", 0.0f, 3.0f, 1.1f},
};

const TunableDesc kEmbersTunables[] = {
    {"emitter_volume", "volume dos emissores", 0.5f, 2.0f, 1.05f},
};

const TunableSectionDesc kDragonSections[] = {
    {"Fluido", kFluidTunables, sizeof(kFluidTunables) / sizeof(kFluidTunables[0])},
    {"Aparência do gás", kLookTunables, sizeof(kLookTunables) / sizeof(kLookTunables[0])},
    {"Brasas", kEmbersTunables, sizeof(kEmbersTunables) / sizeof(kEmbersTunables[0])},
    {"Lente e cor", kLensColorTunables, sizeof(kLensColorTunables) / sizeof(kLensColorTunables[0])},
    {"Cena", kSceneTunables, sizeof(kSceneTunables) / sizeof(kSceneTunables[0])},
};

const char* const kSimKeys[] = {
    "jet_front", "jet_tail", "jet_speed", "jet_r0", "jet_r1", "impact", "fuel_rich",
    "burn_rate", "heat", "soot_yield", "expansion", "cool", "soot_fade",
    "buoyancy", "weight", "drag", "wind", "push", "confine", "subgrid",
    "viscosity", "turbulence", "wrap", "rock_radius", "rock_smoke",
    "mouth_smoke", "mouth_smoke_gain", "body_scale", "noise_freq", "noise_rate",
};

const char* const kLookKeys[] = {
    "emit_gain", "flame_body", "front_boost", "thickness", "edge",
    "smoke_albedo", "relief", "fire_on_smoke", "far_on_smoke",
    "moon_on_smoke", "hold_hue", "history",
};

bool keyIn(const char* key, const char* const* keys, size_t count)
{
    if (!key) return false;
    for (size_t i = 0; i < count; ++i)
        if (std::strcmp(key, keys[i]) == 0) return true;
    return false;
}

bool termEq(const char* a, const char* b)
{
    return a && b && std::strcmp(a, b) == 0;
}

} // namespace

const char* defaultPresetName() { return "high"; }

const char* const* presetOrder(size_t* count)
{
    if (count) *count = kPresetCount;
    return kPresetOrder;
}

const Preset* allPresets(size_t* count)
{
    if (count) *count = kPresetCount;
    return kPresetTable;
}

int presetIndex(const char* name)
{
    if (!name) return -1;
    for (size_t i = 0; i < kPresetCount; ++i)
        if (std::strcmp(kPresetTable[i].name, name) == 0) return (int)i;
    return -1;
}

const Preset* findPreset(const char* name)
{
    const int idx = presetIndex(name);
    return idx >= 0 ? &kPresetTable[idx] : nullptr;
}

const TunableDesc* fluidTunables(size_t* count)
{
    if (count) *count = sizeof(kFluidTunables) / sizeof(kFluidTunables[0]);
    return kFluidTunables;
}
const TunableDesc* lookTunables(size_t* count)
{
    if (count) *count = sizeof(kLookTunables) / sizeof(kLookTunables[0]);
    return kLookTunables;
}
const TunableDesc* lensTunables(size_t* count)
{
    if (count) *count = sizeof(kLensTunables) / sizeof(kLensTunables[0]);
    return kLensTunables;
}
const TunableDesc* lensColorTunables(size_t* count)
{
    if (count) *count = sizeof(kLensColorTunables) / sizeof(kLensColorTunables[0]);
    return kLensColorTunables;
}
const TunableDesc* sceneTunables(size_t* count)
{
    if (count) *count = sizeof(kSceneTunables) / sizeof(kSceneTunables[0]);
    return kSceneTunables;
}
const TunableDesc* embersTunables(size_t* count)
{
    if (count) *count = sizeof(kEmbersTunables) / sizeof(kEmbersTunables[0]);
    return kEmbersTunables;
}

const TunableDesc* findTunableDesc(const char* key)
{
    if (!key) return nullptr;
    auto search = [&](const TunableDesc* table, size_t count) -> const TunableDesc* {
        for (size_t i = 0; i < count; ++i)
            if (std::strcmp(table[i].key, key) == 0) return &table[i];
        return nullptr;
    };
    if (const TunableDesc* d = search(kFluidTunables, sizeof(kFluidTunables) / sizeof(kFluidTunables[0]))) return d;
    if (const TunableDesc* d = search(kLookTunables, sizeof(kLookTunables) / sizeof(kLookTunables[0]))) return d;
    if (const TunableDesc* d = search(kLensTunables, sizeof(kLensTunables) / sizeof(kLensTunables[0]))) return d;
    if (const TunableDesc* d = search(kLensColorTunables, sizeof(kLensColorTunables) / sizeof(kLensColorTunables[0]))) return d;
    if (const TunableDesc* d = search(kSceneTunables, sizeof(kSceneTunables) / sizeof(kSceneTunables[0]))) return d;
    if (const TunableDesc* d = search(kEmbersTunables, sizeof(kEmbersTunables) / sizeof(kEmbersTunables[0]))) return d;
    return nullptr;
}

const TunableSectionDesc* dragonTunableSections(size_t* count)
{
    if (count) *count = sizeof(kDragonSections) / sizeof(kDragonSections[0]);
    return kDragonSections;
}

// ---------------------------------------------------------------------------
// Live parameter stores
// ---------------------------------------------------------------------------

bool isSetOverrideKey(const char* key)
{
    // embers live store ("Brasas": emitter_volume) is configurable through the
    // same ordered --set store as solver parameters.
    return SimParams::hasKey(key) || (key && std::strcmp(key, "emitter_volume") == 0);
}
bool isLookKey(const char* key) { return LookParams::hasKey(key); }

void SimParams::resetDefaults()
{
    *this = SimParams{};
}

void SimParams::applyMacDefaults()
{
    expansion = 0.8f;
    turbulence = 38.0f;
    confine = 18.0f;
}

bool SimParams::hasKey(const char* key)
{
    return keyIn(key, kSimKeys, sizeof(kSimKeys) / sizeof(kSimKeys[0]));
}

bool SimParams::set(const char* key, float v)
{
    if (!key) return false;
    if (std::strcmp(key, "jet_front") == 0) { jet_front = v; return true; }
    if (std::strcmp(key, "jet_tail") == 0) { jet_tail = v; return true; }
    if (std::strcmp(key, "jet_speed") == 0) { jet_speed = v; return true; }
    if (std::strcmp(key, "jet_r0") == 0) { jet_r0 = v; return true; }
    if (std::strcmp(key, "jet_r1") == 0) { jet_r1 = v; return true; }
    if (std::strcmp(key, "impact") == 0) { impact = v; return true; }
    if (std::strcmp(key, "fuel_rich") == 0) { fuel_rich = v; return true; }
    if (std::strcmp(key, "burn_rate") == 0) { burn_rate = v; return true; }
    if (std::strcmp(key, "heat") == 0) { heat = v; return true; }
    if (std::strcmp(key, "soot_yield") == 0) { soot_yield = v; return true; }
    if (std::strcmp(key, "expansion") == 0) { expansion = v; return true; }
    if (std::strcmp(key, "cool") == 0) { cool = v; return true; }
    if (std::strcmp(key, "soot_fade") == 0) { soot_fade = v; return true; }
    if (std::strcmp(key, "buoyancy") == 0) { buoyancy = v; return true; }
    if (std::strcmp(key, "weight") == 0) { weight = v; return true; }
    if (std::strcmp(key, "drag") == 0) { drag = v; return true; }
    if (std::strcmp(key, "wind") == 0) { wind = v; return true; }
    if (std::strcmp(key, "push") == 0) { push = v; return true; }
    if (std::strcmp(key, "confine") == 0) { confine = v; return true; }
    if (std::strcmp(key, "subgrid") == 0) { subgrid = v; return true; }
    if (std::strcmp(key, "viscosity") == 0) { viscosity = v; return true; }
    if (std::strcmp(key, "turbulence") == 0) { turbulence = v; return true; }
    if (std::strcmp(key, "wrap") == 0) { wrap = v; return true; }
    if (std::strcmp(key, "rock_radius") == 0) { rock_radius = v; return true; }
    if (std::strcmp(key, "rock_smoke") == 0) { rock_smoke = v; return true; }
    if (std::strcmp(key, "mouth_smoke") == 0) { mouth_smoke = v; return true; }
    if (std::strcmp(key, "mouth_smoke_gain") == 0) { mouth_smoke_gain = v; return true; }
    if (std::strcmp(key, "body_scale") == 0) { body_scale = v; return true; }
    if (std::strcmp(key, "noise_freq") == 0) { noise_freq = v; return true; }
    if (std::strcmp(key, "noise_rate") == 0) { noise_rate = v; return true; }
    return false;
}

bool SimParams::get(const char* key, float& out) const
{
    if (!key) return false;
    if (std::strcmp(key, "jet_front") == 0) { out = jet_front; return true; }
    if (std::strcmp(key, "jet_tail") == 0) { out = jet_tail; return true; }
    if (std::strcmp(key, "jet_speed") == 0) { out = jet_speed; return true; }
    if (std::strcmp(key, "jet_r0") == 0) { out = jet_r0; return true; }
    if (std::strcmp(key, "jet_r1") == 0) { out = jet_r1; return true; }
    if (std::strcmp(key, "impact") == 0) { out = impact; return true; }
    if (std::strcmp(key, "fuel_rich") == 0) { out = fuel_rich; return true; }
    if (std::strcmp(key, "burn_rate") == 0) { out = burn_rate; return true; }
    if (std::strcmp(key, "heat") == 0) { out = heat; return true; }
    if (std::strcmp(key, "soot_yield") == 0) { out = soot_yield; return true; }
    if (std::strcmp(key, "expansion") == 0) { out = expansion; return true; }
    if (std::strcmp(key, "cool") == 0) { out = cool; return true; }
    if (std::strcmp(key, "soot_fade") == 0) { out = soot_fade; return true; }
    if (std::strcmp(key, "buoyancy") == 0) { out = buoyancy; return true; }
    if (std::strcmp(key, "weight") == 0) { out = weight; return true; }
    if (std::strcmp(key, "drag") == 0) { out = drag; return true; }
    if (std::strcmp(key, "wind") == 0) { out = wind; return true; }
    if (std::strcmp(key, "push") == 0) { out = push; return true; }
    if (std::strcmp(key, "confine") == 0) { out = confine; return true; }
    if (std::strcmp(key, "subgrid") == 0) { out = subgrid; return true; }
    if (std::strcmp(key, "viscosity") == 0) { out = viscosity; return true; }
    if (std::strcmp(key, "turbulence") == 0) { out = turbulence; return true; }
    if (std::strcmp(key, "wrap") == 0) { out = wrap; return true; }
    if (std::strcmp(key, "rock_radius") == 0) { out = rock_radius; return true; }
    if (std::strcmp(key, "rock_smoke") == 0) { out = rock_smoke; return true; }
    if (std::strcmp(key, "mouth_smoke") == 0) { out = mouth_smoke; return true; }
    if (std::strcmp(key, "mouth_smoke_gain") == 0) { out = mouth_smoke_gain; return true; }
    if (std::strcmp(key, "body_scale") == 0) { out = body_scale; return true; }
    if (std::strcmp(key, "noise_freq") == 0) { out = noise_freq; return true; }
    if (std::strcmp(key, "noise_rate") == 0) { out = noise_rate; return true; }
    return false;
}

void LookParams::resetDefaults() { *this = LookParams{}; }

bool LookParams::hasKey(const char* key)
{
    return keyIn(key, kLookKeys, sizeof(kLookKeys) / sizeof(kLookKeys[0]));
}

bool LookParams::set(const char* key, float v)
{
    if (!key) return false;
    if (std::strcmp(key, "emit_gain") == 0) { emit_gain = v; return true; }
    if (std::strcmp(key, "flame_body") == 0) { flame_body = v; return true; }
    if (std::strcmp(key, "front_boost") == 0) { front_boost = v; return true; }
    if (std::strcmp(key, "thickness") == 0) { thickness = v; return true; }
    if (std::strcmp(key, "edge") == 0) { edge = v; return true; }
    if (std::strcmp(key, "smoke_albedo") == 0) { smoke_albedo = v; return true; }
    if (std::strcmp(key, "relief") == 0) { relief = v; return true; }
    if (std::strcmp(key, "fire_on_smoke") == 0) { fire_on_smoke = v; return true; }
    if (std::strcmp(key, "far_on_smoke") == 0) { far_on_smoke = v; return true; }
    if (std::strcmp(key, "moon_on_smoke") == 0) { moon_on_smoke = v; return true; }
    if (std::strcmp(key, "hold_hue") == 0) { hold_hue = v; return true; }
    if (std::strcmp(key, "history") == 0) { history = v; return true; }
    return false;
}

bool LookParams::get(const char* key, float& out) const
{
    if (!key) return false;
    if (std::strcmp(key, "emit_gain") == 0) { out = emit_gain; return true; }
    if (std::strcmp(key, "flame_body") == 0) { out = flame_body; return true; }
    if (std::strcmp(key, "front_boost") == 0) { out = front_boost; return true; }
    if (std::strcmp(key, "thickness") == 0) { out = thickness; return true; }
    if (std::strcmp(key, "edge") == 0) { out = edge; return true; }
    if (std::strcmp(key, "smoke_albedo") == 0) { out = smoke_albedo; return true; }
    if (std::strcmp(key, "relief") == 0) { out = relief; return true; }
    if (std::strcmp(key, "fire_on_smoke") == 0) { out = fire_on_smoke; return true; }
    if (std::strcmp(key, "far_on_smoke") == 0) { out = far_on_smoke; return true; }
    if (std::strcmp(key, "moon_on_smoke") == 0) { out = moon_on_smoke; return true; }
    if (std::strcmp(key, "hold_hue") == 0) { out = hold_hue; return true; }
    if (std::strcmp(key, "history") == 0) { out = history; return true; }
    return false;
}

void LensParams::resetDefaults() { *this = LensParams{}; }

void LensParams::disable()
{
    chroma = 0.0f;
    streak = 0.0f;
    soot_tint = 0.0f;
    phase_g = 0.0f;
}

bool LensParams::set(const char* key, float v)
{
    if (!key) return false;
    if (std::strcmp(key, "chroma") == 0) { chroma = v; return true; }
    if (std::strcmp(key, "streak") == 0) { streak = v; return true; }
    if (std::strcmp(key, "soot_tint") == 0) { soot_tint = v; return true; }
    if (std::strcmp(key, "phase_g") == 0) { phase_g = v; return true; }
    return false;
}

bool LensParams::get(const char* key, float& out) const
{
    if (!key) return false;
    if (std::strcmp(key, "chroma") == 0) { out = chroma; return true; }
    if (std::strcmp(key, "streak") == 0) { out = streak; return true; }
    if (std::strcmp(key, "soot_tint") == 0) { out = soot_tint; return true; }
    if (std::strcmp(key, "phase_g") == 0) { out = phase_g; return true; }
    return false;
}

void PostParams::resetDefaults() { *this = PostParams{}; }

bool PostParams::set(const char* key, float v)
{
    if (!key) return false;
    if (std::strcmp(key, "haze") == 0) { haze = v; return true; }
    if (std::strcmp(key, "vignette") == 0) { vignette = v; return true; }
    if (std::strcmp(key, "grain") == 0) { grain = v; return true; }
    return false;
}

bool PostParams::get(const char* key, float& out) const
{
    if (!key) return false;
    if (std::strcmp(key, "haze") == 0) { out = haze; return true; }
    if (std::strcmp(key, "vignette") == 0) { out = vignette; return true; }
    if (std::strcmp(key, "grain") == 0) { out = grain; return true; }
    return false;
}

void EnvParams::resetDefaults() { *this = EnvParams{}; }

void EnvParams::setTonemap(Tonemap t)
{
    tonemap = t;
    tonemapExposure = (t == Tonemap::AgX) ? agxExposure : kAcesExposure;
}

bool EnvParams::setTonemapName(const char* name)
{
    if (!name) return false;
    if (std::strcmp(name, "agx") == 0) { setTonemap(Tonemap::AgX); return true; }
    if (std::strcmp(name, "aces") == 0) { setTonemap(Tonemap::ACES); return true; }
    return false;
}

const char* EnvParams::tonemapName() const
{
    return tonemap == Tonemap::AgX ? "agx" : "aces";
}

void EnvParams::setAutoExposure(float value) { autoExposure = std::clamp(value, 0.0f, 1.0f); }

void EnvParams::setAgxExposure(float value)
{
    agxExposure = value;
    if (tonemap == Tonemap::AgX) tonemapExposure = value;
}

void EnvParams::setAgxContrast(float value) { agxContrast = value; }

float EnvParams::sceneExposure() const { return tonemapExposure * kExposureScale; }

void EnvParams::setSceneExposure(float value) { tonemapExposure = value / kExposureScale; }

float EnvParams::autoExposureMinSensitivity() const
{
    return 100.0f * kAutoExposureMid * std::pow(2.0f, -0.7f * autoExposure);
}

float EnvParams::autoExposureMaxSensitivity() const
{
    return 100.0f * kAutoExposureMid * std::pow(2.0f, 2.2f * autoExposure);
}

// ---------------------------------------------------------------------------
// Config
// ---------------------------------------------------------------------------

namespace {

void fillDerivedPreset(Preset& p)
{
    for (int i = 0; i < 3; ++i) {
        p.half[i] = std::max(1, p.grid[i] / 2);
        p.quarter[i] = std::max(1, p.grid[i] / 4);
        p.eighth[i] = std::max(1, p.grid[i] / 8);
    }
    const int64_t cells = int64_t(p.grid[0]) * int64_t(p.grid[1]) * int64_t(p.grid[2]);
    p.cells = (int)std::min<int64_t>(cells, 0x7fffffff);
}

bool finiteAll(const float* values, size_t count)
{
    for (size_t i = 0; i < count; ++i)
        if (!std::isfinite(values[i])) return false;
    return true;
}

} // namespace

void Config::build(const Options& options)
{
    opts = options;

    const Preset* base = findPreset(opts.preset.c_str());
    if (!base) base = findPreset(defaultPresetName());
    preset = *base;
    preset.solver = (opts.solver == "colocada") ? "colocada" : "mac";
    preset.gasVelocity = (opts.gasVelocity == "faces") ? "faces" : "centro";
    if (opts.hasSteps) {
        preset.steps = std::max(4, opts.steps);
        preset.stepsForced = true;
    }
    if (opts.hasJacobi) {
        preset.jacobi = std::max(2, opts.jacobi & ~1);
    }
    preset.mac = base->mac && opts.macCormack;
    fillDerivedPreset(preset);

    sim.resetDefaults();
    if (preset.solver == "mac") sim.applyMacDefaults();
    for (const auto& ov : opts.setOverrides) sim.set(ov.key.c_str(), ov.value);

    look.resetDefaults();
    for (const auto& ov : opts.lookOverrides) look.set(ov.key.c_str(), ov.value);

    lens.resetDefaults();
    if (!opts.lensEnabled) lens.disable();

    post.resetDefaults();
    for (const auto& ov : opts.postOverrides) post.set(ov.key.c_str(), ov.value);

    env.resetDefaults();
    env.setAgxExposure(opts.agxExposure);
    env.setAgxContrast(opts.agxContrast);
    env.setTonemapName(opts.tonemap.c_str());
    env.setAutoExposure(opts.autoExposure);
    env.giGain = opts.gi;
    env.rtStrength = 0.0f; // no hardware ray tracing in LabFire
    env.emitterVolume = 1.05f;
    for (const auto& ov : opts.setOverrides) {
        if (ov.key == "emitter_volume") {
            env.emitterVolume = ov.value < 0.5f ? 0.5f : (ov.value > 2.0f ? 2.0f : ov.value);
        }
    }

    constexpr double kDegToRad = 3.14159265358979323846 / 180.0;
    yawRadians = opts.giro * kDegToRad;
    yawVelocityRadiansPerSecond = opts.giroVel * kDegToRad;
}

bool Config::selectPreset(const char* name, std::string* error)
{
    const Preset* p = findPreset(name);
    if (!p) {
        if (error) *error = std::string("unknown preset '") + (name ? name : "") + "'";
        return false;
    }
    Options next = opts;
    next.preset = p->name;
    build(next);
    if (error) error->clear();
    return true;
}

bool Config::validate(std::string* error) const
{
    auto fail = [&](const std::string& msg) {
        if (error) *error = msg;
        return false;
    };
    const Preset* base = findPreset(preset.name);
    if (!base) return fail("unknown active preset name");
    if (preset.grid[0] <= 0 || preset.grid[1] <= 0 || preset.grid[2] <= 0)
        return fail("non-positive preset grid");
    Preset derived = preset;
    fillDerivedPreset(derived);
    for (int i = 0; i < 3; ++i) {
        if (preset.half[i] != derived.half[i] || preset.quarter[i] != derived.quarter[i] ||
            preset.eighth[i] != derived.eighth[i] ||
            preset.half[i] < 1 || preset.quarter[i] < 1 || preset.eighth[i] < 1)
            return fail("derived grid dimensions mismatch");
    }
    if (preset.cells != derived.cells || preset.cells <= 0) return fail("cell count mismatch");
    if (preset.steps < 4) return fail("steps below minimum");
    if (preset.jacobi < 2 || (preset.jacobi & 1) != 0) return fail("jacobi must be even >= 2");
    if (!(preset.scale > 0.0f) || preset.maxWidth <= 0) return fail("invalid render scale/max width");
    if (preset.embers < 0 || preset.shadow <= 0) return fail("invalid embers/shadow");
    if (preset.solver != "mac" && preset.solver != "colocada") return fail("invalid solver");
    if (preset.gasVelocity != "faces" && preset.gasVelocity != "centro")
        return fail("invalid gas velocity mode");
    for (size_t i = 0; i < sizeof(kSimKeys) / sizeof(kSimKeys[0]); ++i) {
        float v = 0.0f;
        sim.get(kSimKeys[i], v);
        if (!std::isfinite(v)) return fail(std::string("non-finite sim parameter ") + kSimKeys[i]);
    }
    for (size_t i = 0; i < sizeof(kLookKeys) / sizeof(kLookKeys[0]); ++i) {
        float v = 0.0f;
        look.get(kLookKeys[i], v);
        if (!std::isfinite(v)) return fail(std::string("non-finite look parameter ") + kLookKeys[i]);
    }
    const float floats[] = {
        lens.chroma, lens.streak, lens.soot_tint, lens.phase_g,
        post.haze, post.vignette, post.grain, env.agxExposure, env.agxContrast,
        env.tonemapExposure, env.glowIntensity, env.glowThreshold, env.giGain,
        env.emitterVolume, static_cast<float>(yawRadians),
        static_cast<float>(yawVelocityRadiansPerSecond),
    };
    if (!finiteAll(floats, sizeof(floats) / sizeof(floats[0])))
        return fail("non-finite derived/color parameter");
    if (env.autoExposure < 0.0f || env.autoExposure > 1.0f) return fail("auto exposure out of range");
    if (env.rtStrength != 0.0f) return fail("ray tracing strength must stay 0");
    if (error) error->clear();
    return true;
}

bool Config::getTunable(const char* key, float& out) const
{
    if (!key) return false;
    if (sim.get(key, out)) return true;
    if (look.get(key, out)) return true;
    if (lens.get(key, out)) return true;
    if (post.get(key, out)) return true;
    if (std::strcmp(key, "emitter_volume") == 0) { out = env.emitterVolume; return true; }
    if (std::strcmp(key, "tonemap") == 0) {
        out = env.tonemap == EnvParams::Tonemap::AgX ? 1.0f : 0.0f;
        return true;
    }
    if (std::strcmp(key, "auto_exposure") == 0) { out = env.autoExposure; return true; }
    if (std::strcmp(key, "gi") == 0) { out = env.giGain; return true; }
    if (std::strcmp(key, "fire_rt_shadow") == 0) { out = env.rtStrength; return true; }
    if (std::strcmp(key, "exposure") == 0) { out = env.sceneExposure(); return true; }
    if (std::strcmp(key, "bloom") == 0) { out = env.glowIntensity; return true; }
    if (std::strcmp(key, "bloom_threshold") == 0) { out = env.glowThreshold; return true; }
    return false;
}

bool Config::setTunable(const char* key, float value)
{
    if (!key) return false;
    if (sim.set(key, value)) return true;
    if (look.set(key, value)) return true;
    if (lens.set(key, value)) return true;
    if (post.set(key, value)) return true;
    if (std::strcmp(key, "emitter_volume") == 0) {
        env.emitterVolume = value < 0.5f ? 0.5f : (value > 2.0f ? 2.0f : value);
        return true;
    }
    if (std::strcmp(key, "tonemap") == 0) {
        env.setTonemap(value >= 0.5f ? EnvParams::Tonemap::AgX : EnvParams::Tonemap::ACES);
        return true;
    }
    if (std::strcmp(key, "auto_exposure") == 0) { env.setAutoExposure(value); return true; }
    if (std::strcmp(key, "gi") == 0) { env.giGain = value; return true; }
    if (std::strcmp(key, "fire_rt_shadow") == 0) {
        env.rtStrength = 0.0f; // unsupported/no-op in LabFire
        return true;
    }
    if (std::strcmp(key, "exposure") == 0) { env.setSceneExposure(value); return true; }
    if (std::strcmp(key, "bloom") == 0) { env.glowIntensity = value; return true; }
    if (std::strcmp(key, "bloom_threshold") == 0) { env.glowThreshold = value; return true; }
    return false;
}

bool Config::firingAtTime(double time) const
{
    if (!opts.autofireSet) return false;
    if (!std::isfinite(time)) return false;
    return time + 1e-9 >= opts.autofire && time + 1e-9 < opts.autofire + opts.fireFor;
}

// ---------------------------------------------------------------------------
// Fixed-step clock
// ---------------------------------------------------------------------------

void FixedStepClock::reset()
{
    accumulator = 0.0;
    simTime = 0.0;
    frame = 0;
}

int FixedStepClock::dueSteps(double rawWallDt, bool allowSteps)
{
    if (!std::isfinite(rawWallDt) || rawWallDt < 0.0) rawWallDt = 0.0;
    const double realDt = std::min(rawWallDt, 0.1);
    accumulator = std::min(accumulator + realDt, 3.0 * kSimDt);
    const int maxSteps = maxStepsFor(rawWallDt);
    int steps = 0;
    double acc = accumulator;
    while (allowSteps && steps < maxSteps && acc >= kSimDt * 0.9) {
        acc -= kSimDt;
        ++steps;
    }
    accumulator = acc;
    return steps;
}

void FixedStepClock::stepOnce()
{
    simTime += kSimDt;
    ++frame;
}

int FixedStepClock::advance(double rawWallDt, bool allowSteps)
{
    const int n = dueSteps(rawWallDt, allowSteps);
    for (int i = 0; i < n; ++i) stepOnce();
    return n;
}

int preRollSteps(double seconds)
{
    if (!std::isfinite(seconds) || seconds <= 0.0) return 0;
    const double n = std::round(seconds * 60.0);
    if (n <= 0.0) return 0;
    if (n > 1.0e9) return 1000000000;
    return (int)n;
}

bool deterministicFiring(const Options& o, double simTime)
{
    if (!o.autofireSet) return false;
    if (!std::isfinite(simTime)) return false;
    return simTime + 1e-9 >= o.autofire && simTime + 1e-9 < o.autofire + o.fireFor;
}

// ---------------------------------------------------------------------------
// CLI parser
// ---------------------------------------------------------------------------

namespace {

std::string trimCopy(const std::string& s)
{
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t')) --b;
    return s.substr(a, b - a);
}

bool parseDoubleStrict(const std::string& s, double& out)
{
    if (s.empty()) return false;
    char* end = nullptr;
    errno = 0;
    const double v = std::strtod(s.c_str(), &end);
    if (errno == ERANGE || end == s.c_str() || *end != '\0' || !std::isfinite(v)) return false;
    out = v;
    return true;
}

bool parseFloatStrict(const std::string& s, float& out)
{
    double v = 0.0;
    if (!parseDoubleStrict(s, v)) return false;
    if (v < -double(FLT_MAX) || v > double(FLT_MAX)) return false;
    out = static_cast<float>(v);
    return std::isfinite(out);
}

bool parseIntStrict(const std::string& s, int& out)
{
    if (s.empty()) return false;
    char* end = nullptr;
    errno = 0;
    const long v = std::strtol(s.c_str(), &end, 10);
    if (errno == ERANGE || end == s.c_str() || *end != '\0' || v < -2147483647L || v > 2147483647L)
        return false;
    out = static_cast<int>(v);
    return true;
}

bool validTargetName(const char* name)
{
    return termEq(name, "rocha") || termEq(name, "tora") ||
           termEq(name, "escudo") || termEq(name, "boneco");
}

bool validDragonCamera(const char* name)
{
    static const char* const kCameras[] = {
        "front", "side", "rock", "alvo", "atras", "perfil", "boneco",
        "top", "ref", "behind", "dragon", "head", "cinema",
    };
    return keyIn(name, kCameras, sizeof(kCameras) / sizeof(kCameras[0]));
}

std::string vformat(const char* fmt, va_list ap)
{
    char buf[512];
    std::vsnprintf(buf, sizeof(buf), fmt, ap);
    return std::string(buf);
}

std::string fmtMsg(const char* fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    std::string s = vformat(fmt, ap);
    va_end(ap);
    return s;
}

void parseOverrideList(const std::string& list, int mode, std::vector<FloatOverride>& out,
                       const std::function<void(const std::string&)>& warn)
{
    const char* flag = mode == 1 ? "--look" : (mode == 2 ? "--post" : "--set");
    if (list.empty()) {
        warn(fmtMsg("%s: empty value ignored", flag));
        return;
    }
    size_t pos = 0;
    while (pos <= list.size()) {
        const size_t comma = list.find(',', pos);
        const std::string tok = trimCopy(list.substr(pos, comma == std::string::npos
                                                             ? std::string::npos
                                                             : comma - pos));
        if (!tok.empty()) {
            const size_t eq = tok.find('=');
            if (eq == std::string::npos || eq == 0 || eq + 1 >= tok.size()) {
                warn(fmtMsg("%s: malformed entry '%s' (ignored)", flag, tok.c_str()));
            } else {
                const std::string key = trimCopy(tok.substr(0, eq));
                const std::string valStr = trimCopy(tok.substr(eq + 1));
                float value = 0.0f;
                if (key.empty() || !parseFloatStrict(valStr, value)) {
                    warn(fmtMsg("%s: malformed entry '%s' (ignored)", flag, tok.c_str()));
                } else {
                    bool valid = false;
                    if (mode == 1) valid = isLookKey(key.c_str());
                    else if (mode == 2) {
                        PostParams tmp;
                        float tmpv = 0.0f;
                        valid = tmp.get(key.c_str(), tmpv);
                    } else valid = isSetOverrideKey(key.c_str());
                    if (!valid) {
                        warn(fmtMsg("%s: unknown parameter '%s' (ignored)", flag, tok.c_str()));
                    } else {
                        out.push_back(FloatOverride{key, value});
                    }
                }
            }
        }
        if (comma == std::string::npos) break;
        pos = comma + 1;
    }
}

} // namespace

ParseStatus parseCli(int argc, char** argv, Options& out, std::string& error,
                     std::vector<std::string>* warnings)
{
    out = Options{};
    error.clear();
    auto warn = [&](const std::string& msg) {
        if (warnings) warnings->push_back(msg);
        else std::fprintf(stderr, "LabFire: warning: %s\n", msg.c_str());
    };
    std::unordered_set<std::string> unknownSeen;
    std::unordered_set<std::string> deferredSeen;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i] ? argv[i] : "";
        if (arg == "--help" || arg == "-h") return ParseStatus::Help;
        if (arg.rfind("--", 0) != 0) {
            warn(fmtMsg("ignoring positional argument '%s'", arg.c_str()));
            continue;
        }
        std::string body = arg.substr(2);
        std::string key, value;
        bool hasValue = false;
        const size_t eq = body.find('=');
        if (eq != std::string::npos) {
            key = body.substr(0, eq);
            value = body.substr(eq + 1);
            hasValue = true;
        } else {
            key = body;
        }

        auto takeValue = [&](std::string& dst) -> bool {
            if (hasValue) { dst = value; return true; }
            if (i + 1 < argc) {
                const std::string next = argv[i + 1] ? argv[i + 1] : "";
                if (next.rfind("--", 0) != 0) {
                    dst = next;
                    ++i;
                    return true;
                }
            }
            return false;
        };
        auto boolValue = [&]() -> bool {
            if (!hasValue) return true;
            return value != "0";
        };
        auto takeNonNegativeDouble = [&](double& dst) -> bool {
            std::string s;
            if (!takeValue(s)) return false;
            double v = 0.0;
            if (!parseDoubleStrict(s, v) || v < 0.0) return false;
            dst = v;
            return true;
        };
        auto takeSignedDouble = [&](double& dst) -> bool {
            std::string s;
            if (!takeValue(s)) return false;
            double v = 0.0;
            if (!parseDoubleStrict(s, v)) return false;
            dst = v;
            return true;
        };
        auto takeFloat = [&](float& dst, bool clamp01) -> bool {
            std::string s;
            if (!takeValue(s)) return false;
            float v = 0.0f;
            if (!parseFloatStrict(s, v)) return false;
            if (clamp01) v = std::clamp(v, 0.0f, 1.0f);
            dst = v;
            return true;
        };

        if (key == "q") {
            std::string s;
            if (!takeValue(s) || s.empty()) {
                warn("--q needs a preset name; ignored");
            } else if (findPreset(s.c_str())) {
                out.preset = s;
            } else {
                warn(fmtMsg("unknown preset '%s' (using %s)", s.c_str(), defaultPresetName()));
                out.preset = defaultPresetName();
            }
        } else if (key == "steps") {
            std::string s;
            int v = 0;
            if (!takeValue(s) || !parseIntStrict(s, v)) {
                warn("invalid --steps value; ignored");
            } else {
                const int clamped = std::max(4, v);
                if (clamped != v) warn(fmtMsg("--steps=%d clamped to %d", v, clamped));
                out.hasSteps = true;
                out.steps = clamped;
            }
        } else if (key == "jacobi") {
            std::string s;
            int v = 0;
            if (!takeValue(s) || !parseIntStrict(s, v)) {
                warn("invalid --jacobi value; ignored");
            } else {
                out.hasJacobi = true;
                out.jacobi = std::max(2, v & ~1);
            }
        } else if (key == "maccormack") {
            std::string s = "1";
            if (hasValue) s = value;
            else {
                std::string next;
                if (takeValue(next)) s = next;
            }
            int v = 0;
            if (!parseIntStrict(s, v) || (v != 0 && v != 1)) {
                warn("invalid --maccormack value; ignored");
            } else {
                out.macCormack = (v != 0);
            }
        } else if (key == "solver") {
            std::string s;
            if (!takeValue(s)) warn("--solver needs mac|colocada; ignored");
            else if (s == "mac" || s == "colocada") out.solver = s;
            else warn(fmtMsg("invalid --solver '%s' (ignored)", s.c_str()));
        } else if (key == "gasvel") {
            std::string s;
            if (!takeValue(s)) warn("--gasvel needs faces|centro; ignored");
            else if (s == "faces" || s == "centro") out.gasVelocity = s;
            else warn(fmtMsg("invalid --gasvel '%s' (ignored)", s.c_str()));
        } else if (key == "look") {
            std::string s;
            if (!takeValue(s)) warn("--look needs k=v list; ignored");
            else parseOverrideList(s, 1, out.lookOverrides, warn);
        } else if (key == "post") {
            std::string s;
            if (!takeValue(s)) warn("--post needs k=v list; ignored");
            else parseOverrideList(s, 2, out.postOverrides, warn);
        } else if (key == "set") {
            std::string s;
            if (!takeValue(s)) warn("--set needs k=v list; ignored");
            else parseOverrideList(s, 0, out.setOverrides, warn);
        } else if (key == "lens") {
            std::string s;
            if (takeValue(s)) {
                if (s == "0") out.lensEnabled = false;
                else if (s == "1") out.lensEnabled = true;
                else warn(fmtMsg("invalid --lens '%s' (expected 0); ignored", s.c_str()));
            } else {
                out.lensEnabled = true;
            }
        } else if (key == "tonemap") {
            std::string s;
            if (!takeValue(s)) warn("--tonemap needs agx|aces; ignored");
            else if (s == "agx" || s == "aces") out.tonemap = s;
            else warn(fmtMsg("invalid --tonemap '%s' (ignored)", s.c_str()));
        } else if (key == "auto-exposure") {
            if (!takeFloat(out.autoExposure, true))
                warn("invalid --auto-exposure value; ignored");
        } else if (key == "agx-exposure") {
            if (!takeFloat(out.agxExposure, false))
                warn("invalid --agx-exposure value; ignored");
        } else if (key == "agx-contrast") {
            if (!takeFloat(out.agxContrast, false))
                warn("invalid --agx-contrast value; ignored");
        } else if (key == "gi") {
            if (!takeFloat(out.gi, false))
                warn("invalid --gi value; ignored");
        } else if (key == "time") {
            if (!takeNonNegativeDouble(out.time))
                warn("invalid --time value; ignored");
        } else if (key == "still" || key == "shot") {
            std::string s;
            if (takeValue(s) && !s.empty()) out.stillPath = s;
            else warn(fmtMsg("--%s needs a path; ignored", key.c_str()));
        } else if (key == "sim-view") {
            std::string s;
            if (takeValue(s) && !s.empty()) out.simViewPath = s;
            else warn("--sim-view needs a path; ignored");
        } else if (key == "probe") {
            out.probe = boolValue();
        } else if (key == "profile") {
            out.profile = true;
            if (hasValue) {
                double sec = 1.0;
                if (parseDoubleStrict(value, sec) && sec > 0.0) {
                    out.profileSeconds = sec;
                } else {
                    warn("invalid --profile interval; using 1s");
                    out.profileSeconds = 1.0;
                }
            }
        } else if (key == "quit-after") {
            if (!takeNonNegativeDouble(out.quitAfter))
                warn("invalid --quit-after value; ignored");
        } else if (key == "hud") {
            out.hud = hasValue ? (value != "0") : true;
        } else if (key == "panel") {
            out.panel = boolValue();
        } else if (key == "lang") {
            std::string s;
            if (!takeValue(s) || (s != "pt" && s != "en" && s != "es"))
                warn("invalid --lang value (use pt|en|es); ignored");
            else
                out.language = s;
        } else if (key == "studio") {
            out.studio = boolValue();
        } else if (key == "eventos") {
            out.eventos = boolValue();
        } else if (key == "cam") {
            std::string s;
            if (!takeValue(s)) warn("--cam needs a camera preset name; ignored");
            else if (validDragonCamera(s.c_str())) out.cam = s;
            else warn(fmtMsg("invalid --cam '%s' (ignored)", s.c_str()));
        } else if (key == "alvo") {
            std::string s;
            if (!takeValue(s)) warn("--alvo needs rocha|tora|escudo|boneco; ignored");
            else if (validTargetName(s.c_str())) out.target = s;
            else warn(fmtMsg("invalid --alvo '%s' (ignored)", s.c_str()));
        } else if (key == "giro") {
            if (!takeSignedDouble(out.giro))
                warn("invalid --giro value; ignored");
        } else if (key == "giro-vel") {
            if (!takeSignedDouble(out.giroVel))
                warn("invalid --giro-vel value; ignored");
        } else if (key == "reset-after") {
            double sec = 0.0;
            if (takeNonNegativeDouble(sec)) out.resetAfter = sec;
            else warn("invalid --reset-after value; ignored");
        } else if (key == "next-after") {
            double sec = 0.0;
            if (takeNonNegativeDouble(sec)) out.nextAfter = sec;
            else warn("invalid --next-after value; ignored");
        } else if (key == "autofire") {
            double sec = 0.0;
            if (takeNonNegativeDouble(sec)) {
                out.autofireSet = true;
                out.autofire = sec;
            } else {
                warn("invalid --autofire value; ignored");
            }
        } else if (key == "fire-for") {
            if (!takeNonNegativeDouble(out.fireFor))
                warn("invalid --fire-for value; ignored");
        } else if (key == "no-dragon") {
            out.noDragon = boolValue();
        } else if (key == "no-rock") {
            out.noRock = boolValue();
        } else if (key == "no-embers") {
            out.noEmbers = boolValue();
        } else if (key == "no-volume") {
            out.noVolume = boolValue();
        } else if (key == "no-sim") {
            out.noSim = boolValue();
        } else if (key == "rt") {
            std::string s = "1";
            if (hasValue) s = value;
            else {
                std::string next;
                if (takeValue(next)) s = next;
            }
            if (s == "0" || s == "1") out.rtRequested = (s == "0");
            else warn(fmtMsg("invalid --rt '%s' (ignored)", s.c_str()));
        } else if (key == "diag") {
            out.diag = boolValue();
        } else if (key == "fullscreen") {
            out.fullscreen = boolValue();
        } else if (key == "vsync") {
            std::string s;
            int v = 0;
            if (!takeValue(s) || !parseIntStrict(s, v) || v < 0 || v > 3)
                warn("invalid --vsync value; ignored");
            else out.vsync = v;
        } else if (key == "max-fps") {
            std::string s;
            int v = 0;
            if (!takeValue(s) || !parseIntStrict(s, v) || v < 0)
                warn("invalid --max-fps value; ignored");
            else out.maxFps = v;
        } else if (key == "impact-light") {
            float v = 0.0f;
            if (!takeFloat(v, false)) warn("invalid --impact-light value; ignored");
            else { out.hasImpactLight = true; out.impactLight = v; }
        } else if (key == "window") {
            std::string s;
            int w = 0, h = 0;
            bool ok = false;
            if (takeValue(s)) {
                const size_t x = s.find_first_of("xX");
                if (x != std::string::npos && parseIntStrict(s.substr(0, x), w) &&
                    parseIntStrict(s.substr(x + 1), h) && w > 0 && h > 0 &&
                    w <= 16384 && h <= 16384) {
                    ok = true;
                }
            }
            if (ok) { out.windowWidth = w; out.windowHeight = h; }
            else warn("invalid --window value (expected WxH); ignored");
        } else if (key == "switch-to") {
            std::string s;
            if (!takeValue(s)) warn("--switch-to needs a preset name; ignored");
            else if (findPreset(s.c_str())) { out.hasSwitchTo = true; out.switchTo = s; }
            else warn(fmtMsg("invalid --switch-to preset '%s' (ignored)", s.c_str()));
        } else if (key == "switch-after") {
            if (!takeNonNegativeDouble(out.switchAfter))
                warn("invalid --switch-after value; ignored");
        } else if (key == "cena") {
            std::string s;
            if (!takeValue(s)) warn("--cena needs dragao|corredor; ignored");
            else if (s == "dragao") out.scene = "dragao";
            else if (s == "corredor") warn("--cena=corredor ignored (corridor stretch not implemented)");
            else warn(fmtMsg("invalid --cena '%s' (ignored)", s.c_str()));
        } else if (key == "shot-after" || key == "shot-times" || key == "quit-after-shot" ||
                   key == "window-after" ||
                   key == "cena-after" || key == "passeio" || key == "tochas" || key == "luz" ||
                   key == "luz-segue" || key == "nevoa" || key == "ssao" || key == "ssil" ||
                   key == "ssr" || key == "sondas" || key == "sonda-sempre" || key == "escudos" ||
                   key == "escudo" || key == "reflexo" || key == "reflexo-passos") {
            if (deferredSeen.insert(key).second) {
                warn(fmtMsg("unsupported option --%s (ignored)", key.c_str()));
            }
            if (!hasValue) {
                std::string ignored;
                takeValue(ignored); // consume optional following value if present
            }
        } else {
            if (unknownSeen.insert(key).second) {
                warn(fmtMsg("unknown option --%s (ignored)", key.c_str()));
            }
        }
    }
    return ParseStatus::Ok;
}

void printUsage(std::FILE* out, const char* argv0)
{
    const char* p = argv0 ? argv0 : "labfire_demo";
    std::fprintf(out,
        "LabFire (Project Dracarys port) showcase\n"
        "Usage: %s [options]\n"
        "\n"
        "Quality / solver / look:\n"
        "  --q=<preset>           potato|low|medium|high|ultra|inferno|cataclismo (default high)\n"
        "  --steps=<n>            raymarch steps override (min 4)\n"
        "  --jacobi=<n>           pressure Jacobi iterations override (even, min 2)\n"
        "  --maccormack=0|1       disable/enable gas MacCormack correction\n"
        "  --solver=mac|colocada  velocity grid solver (default mac)\n"
        "  --gasvel=faces|centro  MAC gas velocity source (default centro)\n"
        "  --set=k=v,...          solver/body/noise parameters (FireSim.u + body_scale/noise_freq/noise_rate)\n"
        "  --look=k=v,...         gas look parameters (FireVolumeEffect.look)\n"
        "  --post=k=v,...         post haze/vignette/grain (haze, vignette, grain)\n"
        "  --lens=0|1             disable/enable lens model (default on)\n"
        "  --tonemap=agx|aces --auto-exposure=<0..1> --agx-exposure=<f> --agx-contrast=<f> --gi=<f>\n"
        "  --rt=0                 accepted parity flag (ray tracing always off)\n"
        "\n"
        "Deterministic runs / capture:\n"
        "  --time=<sec>           deterministic fixed 1/60 pre-roll steps before first frame\n"
        "  --still=<path>         render one frame after pre-roll, write PNG, exit (--shot alias)\n"
        "  --sim-view=<path>      validation-only single-box simulation raymarch PNG, exit\n"
        "  --probe                run structured probes after init+pre-roll, exit 0/2\n"
        "  --profile[=<sec>]      print PERF lines every <sec> wall seconds (default 1)\n"
        "  --quit-after=<sec>     exit after wall seconds from first frame\n"
        "  --eventos              print deterministic target events (when scene exists)\n"
        "  --window=<WxH>         initial logical window size (default 1600x900)\n"
        "\n"
        "Dragon / UI:\n"
        "  --cam=<front|side|rock|alvo|atras|perfil|boneco|top|ref|behind|dragon|head|cinema>\n"
        "  --alvo=<rocha|tora|escudo|boneco> (default rocha)\n"
        "  --giro=<deg> --giro-vel=<deg/s> --next-after=<s> --reset-after=<s>\n"
        "  --autofire=<sec> --fire-for=<sec>   scripted fire schedule (sim clock in pre-roll)\n"
        "  --studio --panel --hud=0 --lang=pt|en|es\n"
        "  Space fire, drag orbit, wheel zoom, T target, Q/E rotate, R reset, L studio,\n"
        "  C cinematic, G panel, H hide HUD, F11 fullscreen, Esc quit (scene tasks)\n"
        "\n"
        "Isolation toggles:\n"
        "  --no-dragon --no-rock --no-embers --no-volume --no-sim\n"
        "\n"
        "Other:\n"
        "  --diag --switch-to=<preset> --switch-after=<sec> --fullscreen --impact-light=<f>\n"
        "  --vsync=<0..3> (accepted no-op on this host) --max-fps=<n>\n"
        "  --help, -h             print this help and exit 0\n"
        "\n"
        "Deferred flags (scripted shots, corridor stretch scene) warn and are ignored.\n"
        "Precedence: defaults -> preset -> solver overrides -> --set -> --look -> lens/color\n"
        "-> scene/target/camera flags -> runtime UI edits.\n",
        p);
}

// ---------------------------------------------------------------------------
// Self-tests
// ---------------------------------------------------------------------------

ConfigSelfTestReport configSelfTest()
{
    ConfigSelfTestReport report;
    auto add = [&](const char* id, bool pass, const std::string& detail) {
        ConfigSelfTestCase c;
        c.id = id;
        c.pass = pass;
        c.detail = detail;
        report.cases.push_back(std::move(c));
    };
    auto near = [](double a, double b, double tol = 1e-4) { return std::fabs(a - b) <= tol; };

    // Presets + default Config + world constants.
    {
        bool ok = true;
        size_t orderCount = 0;
        const char* const* order = presetOrder(&orderCount);
        static const char* const kExpectedOrder[] = {
            "potato", "low", "medium", "high", "ultra", "inferno", "cataclismo",
        };
        ok = ok && orderCount == 7 && order != nullptr;
        for (size_t i = 0; i < 7 && ok; ++i)
            ok = ok && std::strcmp(order[i], kExpectedOrder[i]) == 0;

        struct Exp { const char* name; int gx, gy, gz, steps, jacobi, embers, shadow; float scale; int maxW; bool mac; };
        static const Exp kExp[] = {
            {"potato", 96, 48, 48, 40, 8, 2000, 1024, 0.4f, 640, false},
            {"low", 128, 64, 64, 56, 12, 6000, 1024, 0.5f, 800, false},
            {"medium", 192, 96, 96, 72, 16, 12000, 2048, 0.5f, 960, true},
            {"high", 256, 128, 128, 96, 20, 24000, 2048, 0.6f, 1152, true},
            {"ultra", 320, 160, 160, 128, 28, 40000, 4096, 0.8f, 1600, true},
            {"inferno", 384, 192, 192, 176, 40, 80000, 4096, 1.0f, 4096, true},
            {"cataclismo", 512, 256, 256, 224, 48, 120000, 8192, 1.0f, 4096, true},
        };
        for (const Exp& e : kExp) {
            const Preset* p = findPreset(e.name);
            ok = ok && p != nullptr;
            if (!p) break;
            ok = ok && p->grid[0] == e.gx && p->grid[1] == e.gy && p->grid[2] == e.gz &&
                 p->steps == e.steps && p->jacobi == e.jacobi && p->embers == e.embers &&
                 p->shadow == e.shadow && near(p->scale, e.scale) && p->maxWidth == e.maxW &&
                 p->mac == e.mac;
        }
        Config c;
        Options o;
        c.build(o);
        ok = ok && std::strcmp(c.preset.name, "high") == 0 && c.opts.preset == "high";
        ok = ok && c.preset.grid[0] == 256 && c.preset.grid[1] == 128 && c.preset.grid[2] == 128;
        ok = ok && c.preset.half[0] == 128 && c.preset.half[1] == 64 && c.preset.half[2] == 64;
        ok = ok && c.preset.quarter[0] == 64 && c.preset.quarter[1] == 32 && c.preset.quarter[2] == 32;
        ok = ok && c.preset.eighth[0] == 32 && c.preset.eighth[1] == 16 && c.preset.eighth[2] == 16;
        ok = ok && c.preset.cells == 256 * 128 * 128;
        ok = ok && c.preset.steps == 96 && c.preset.jacobi == 20 && c.preset.mac;
        ok = ok && c.preset.embers == 24000 && c.preset.shadow == 2048;
        ok = ok && near(c.sim.jet_speed, 34.0) && near(c.sim.expansion, 0.8) &&
             near(c.sim.turbulence, 38.0) && near(c.sim.confine, 18.0);
        ok = ok && near(c.look.emit_gain, 2.2) && near(c.look.history, 0.55);
        ok = ok && near(c.lens.chroma, 0.008) && near(c.lens.streak, 0.035) &&
             near(c.lens.soot_tint, 1.0) && near(c.lens.phase_g, 0.35);
        ok = ok && near(c.post.haze, 0.012) && near(c.post.vignette, 0.55) &&
             near(c.post.grain, 0.035);
        ok = ok && std::strcmp(c.env.tonemapName(), "agx") == 0 &&
             near(c.env.sceneExposure(), 0.54, 1e-4) && near(c.env.autoExposure, 1.0) &&
             near(c.env.agxExposure, 0.5) && near(c.env.agxContrast, 1.45) &&
             near(c.env.giGain, 2.2) && near(c.env.rtStrength, 0.0) &&
             near(c.env.emitterVolume, 1.05);
        ok = ok && c.validate();
        add("config.presets", ok, "presets=7 default=high grid=256x128x128 cells=4194304 steps=96 jacobi=20 embers=24000 shadow=2048");

        // World constants.
        bool wok = true;
        const WorldConstants& wc = worldConstants();
        wok = wok && near(wc.boxMin.x, -6.0) && near(wc.boxMin.y, 0.0) && near(wc.boxMin.z, -4.0);
        wok = wok && near(wc.boxSize.x, 16.0) && near(wc.boxSize.y, 8.0) && near(wc.boxSize.z, 8.0);
        wok = wok && near(wc.mouthPos.x, -4.7) && near(wc.mouthPos.y, 3.15) && near(wc.mouthPos.z, 0.0);
        wok = wok && near(wc.rockCenter.x, 2.4) && near(wc.rockCenter.y, 1.2) && near(wc.rockCenter.z, 0.0);
        wok = wok && near(wc.rockRadius, 1.35) && near(wc.lutTmax, 2.0) && near(wc.simDt, kSimDt, 1e-12);
        wok = wok && wc.bodyRes[0] == 64 && wc.bodyRes[1] == 64 && wc.bodyRes[2] == 64;
        wok = wok && near(wc.jetReach, std::sqrt(7.1 * 7.1 + 1.95 * 1.95), 1e-4);
        wok = wok && near(wc.jetDir.x, 0.969334, 1e-4) && near(wc.jetDir.y, -0.245747, 1e-4) &&
              near(wc.jetDir.z, 0.0, 1e-6);
        wok = wok && near(wc.moonDir.x, -0.549615, 1e-4) && near(wc.moonDir.y, 0.499650, 1e-4) &&
              near(wc.moonDir.z, -0.669531, 1e-4);
        wok = wok && near(wc.windDir.x, 1.0, 1e-5) && near(wc.windDir.y, 0.0, 1e-6) &&
              near(wc.windDir.z, 0.0, 1e-6);
        add("config.world", wok, "box=16x8x8 mouth=-4.7,3.15,0 rock=2.4,1.2,0 r=1.35 reach=7.3629 moon=unit body=64");
    }

    // Tunables tables, section order and store defaults.
    {
        bool ok = true;
        size_t fc = 0, lc = 0, lensC = 0, lensColorC = 0, sc = 0, ec = 0, secC = 0;
        const TunableDesc* fluid = fluidTunables(&fc);
        const TunableDesc* look = lookTunables(&lc);
        const TunableDesc* lens = lensTunables(&lensC);
        const TunableDesc* lensColor = lensColorTunables(&lensColorC);
        const TunableDesc* scene = sceneTunables(&sc);
        const TunableDesc* embers = embersTunables(&ec);
        const TunableSectionDesc* sections = dragonTunableSections(&secC);
        ok = ok && fc == 19 && lc == 12 && lensC == 4 && lensColorC == 6 && sc == 6 && ec == 1;
        ok = ok && secC == 5 && std::strcmp(sections[0].title, "Fluido") == 0 &&
             std::strcmp(sections[1].title, "Aparência do gás") == 0 &&
             std::strcmp(sections[2].title, "Brasas") == 0 &&
             std::strcmp(sections[3].title, "Lente e cor") == 0 &&
             std::strcmp(sections[4].title, "Cena") == 0;
        ok = ok && std::strcmp(fluid[0].key, "jet_speed") == 0 &&
             std::strcmp(fluid[0].label, "velocidade do jato") == 0 &&
             fluid[0].lo == 5.0f && fluid[0].hi == 70.0f && fluid[0].defaultValue == 34.0f;
        ok = ok && std::strcmp(fluid[18].key, "mouth_smoke_gain") == 0 &&
             std::strcmp(look[0].key, "emit_gain") == 0 &&
             std::strcmp(look[11].key, "history") == 0 &&
             std::strcmp(lensColor[4].key, "tonemap") == 0 &&
             std::strcmp(lensColor[4].label, "tone mapping (0 ACES · 1 AgX)") == 0 &&
             std::strcmp(lensColor[5].key, "auto_exposure") == 0 &&
             lensColor[5].defaultValue == 1.0f;
        ok = ok && std::strcmp(scene[1].key, "fire_rt_shadow") == 0 && !scene[1].enabled &&
             scene[1].defaultValue == 0.0f &&
             std::strcmp(scene[3].key, "haze") == 0 && scene[3].defaultValue == 0.012f;
        ok = ok && std::strcmp(embers[0].key, "emitter_volume") == 0 &&
             embers[0].lo == 0.5f && embers[0].hi == 2.0f && embers[0].defaultValue == 1.05f;
        ok = ok && findTunableDesc("jet_speed") == &fluid[0] &&
             findTunableDesc("history") != nullptr && findTunableDesc("nope") == nullptr;
        ok = ok && isSetOverrideKey("body_scale") && isSetOverrideKey("noise_freq") &&
             isSetOverrideKey("noise_rate") && !isSetOverrideKey("fire_on_smoke") &&
             isLookKey("fire_on_smoke") && !isLookKey("jet_speed");
        // Descriptor base defaults match fresh store defaults (before MAC override).
        SimParams baseSim;
        for (size_t i = 0; i < fc && ok; ++i) {
            float v = 0.0f;
            ok = ok && baseSim.get(fluid[i].key, v) && near(v, fluid[i].defaultValue, 1e-5);
        }
        LookParams baseLook;
        for (size_t i = 0; i < lc && ok; ++i) {
            float v = 0.0f;
            ok = ok && baseLook.get(look[i].key, v) && near(v, look[i].defaultValue, 1e-5);
        }
        LensParams baseLens;
        for (size_t i = 0; i < lensC && ok; ++i) {
            float v = 0.0f;
            ok = ok && baseLens.get(lens[i].key, v) && near(v, lens[i].defaultValue, 1e-5);
        }
        add("config.tunables", ok, "fluid=19 look=12 lens=4 lens_color=6 scene=6 embers=1 sections=5 labels=utf8");
    }

    // Valid CLI parse, precedence and overrides.
    {
        bool ok = true;
        std::vector<const char*> args = {
            "labfire", "--q=low", "--steps=32", "--jacobi=7", "--maccormack=0",
            "--solver=mac", "--gasvel=faces",
            "--look=fire_on_smoke=3,far_on_smoke=2.5", "--look=fire_on_smoke=4",
            "--set=jet_speed=20,expansion=2.0", "--set=jet_speed=21,body_scale=1.2",
            "--lens=0", "--tonemap=aces", "--auto-exposure=0.5", "--agx-exposure=0.7",
            "--agx-contrast=1.2", "--gi=3.5", "--time=2", "--still=/tmp/x.png",
            "--probe", "--profile=0.5", "--quit-after=1.5", "--hud=0", "--panel",
            "--lang=en", "--studio", "--eventos", "--cam=rock", "--alvo=boneco", "--giro=90",
            "--giro-vel=-45", "--autofire=0", "--fire-for=3", "--no-embers",
            "--rt=0", "--window=1024x768", "--fullscreen", "--vsync=0",
            "--max-fps=120", "--impact-light=1.5", "--diag",
            "--switch-to=medium", "--switch-after=6",
        };
        std::vector<char*> argv;
        for (const char* s : args) argv.push_back(const_cast<char*>(s));
        Options o;
        std::string err;
        std::vector<std::string> warns;
        const ParseStatus st = parseCli((int)argv.size(), argv.data(), o, err, &warns);
        ok = ok && st == ParseStatus::Ok && err.empty() && warns.empty();
        Config c;
        c.build(o);
        ok = ok && std::strcmp(c.preset.name, "low") == 0 && c.opts.preset == "low";
        ok = ok && c.preset.grid[0] == 128 && c.preset.grid[1] == 64 && c.preset.grid[2] == 64;
        ok = ok && c.preset.steps == 32 && c.preset.stepsForced;
        ok = ok && c.preset.jacobi == 6 && !c.preset.mac;
        ok = ok && c.preset.solver == "mac" && c.preset.gasVelocity == "faces";
        ok = ok && near(c.sim.jet_speed, 21.0) && near(c.sim.expansion, 2.0) &&
             near(c.sim.body_scale, 1.2);
        ok = ok && near(c.look.fire_on_smoke, 4.0) && near(c.look.far_on_smoke, 2.5);
        ok = ok && near(c.lens.chroma, 0.0) && near(c.lens.streak, 0.0) &&
             near(c.lens.soot_tint, 0.0) && near(c.lens.phase_g, 0.0);
        ok = ok && std::strcmp(c.env.tonemapName(), "aces") == 0 &&
             near(c.env.autoExposure, 0.5) && near(c.env.agxExposure, 0.7) &&
             near(c.env.agxContrast, 1.2) && near(c.env.giGain, 3.5);
        ok = ok && near(c.env.tonemapExposure, EnvParams::kAcesExposure) &&
             near(c.env.sceneExposure(), 0.9, 1e-4);
        ok = ok && c.opts.cam == "rock" && c.opts.target == "boneco";
        ok = ok && near(c.yawRadians, 3.14159265358979323846 / 2.0, 1e-6) &&
             near(c.yawVelocityRadiansPerSecond, -3.14159265358979323846 / 4.0, 1e-6);
        ok = ok && c.opts.autofireSet && near(c.opts.autofire, 0.0) && near(c.opts.fireFor, 3.0);
        ok = ok && c.opts.hud == false && c.opts.panel && c.opts.language == "en" &&
             c.opts.studio && c.opts.eventos;
        ok = ok && c.opts.profile && near(c.opts.profileSeconds, 0.5) &&
             near(c.opts.quitAfter, 1.5) && c.opts.probe && c.opts.noEmbers &&
             c.opts.rtRequested;
        ok = ok && c.opts.windowWidth == 1024 && c.opts.windowHeight == 768 &&
             c.opts.fullscreen && c.opts.vsync == 0 && c.opts.maxFps == 120 &&
             c.opts.hasImpactLight && near(c.opts.impactLight, 1.5) && c.opts.diag;
        ok = ok && c.opts.hasSwitchTo && c.opts.switchTo == "medium" &&
             near(c.opts.switchAfter, 6.0);
        ok = ok && c.validate();
        add("config.cli", ok, "precedence=1 steps=32 jacobi=6 mac=0 set_last=21 look_last=4 lens_off=1 tonemap=aces gi=3.5");
    }

    // Bad values, unknown/malformed entries, defaults retained, warnings.
    {
        bool ok = true;
        std::vector<const char*> args = {
            "labfire", "--q=nonexistent", "--steps=1", "--jacobi=3",
            "--look=bogus=1,fire_on_smoke=notnum,far_on_smoke=2.5",
            "--set=bogus=1,jetspeed=2,jet_speed=20,jet_speed=21",
            "--still", "--tonemap=bad", "--solver=bad", "--gasvel=bad",
            "--cam=nope", "--alvo=nope", "--window=bad", "--unknown-flag",
            "--unknown-flag", "--cena=corredor", "--passeio=3",
            "--lens=0", "--maccormack=0", "--rt=0", "--hud=0", "--profile",
        };
        std::vector<char*> argv;
        for (const char* s : args) argv.push_back(const_cast<char*>(s));
        Options o;
        std::string err;
        std::vector<std::string> warns;
        const ParseStatus st = parseCli((int)argv.size(), argv.data(), o, err, &warns);
        ok = ok && st == ParseStatus::Ok && err.empty();
        Config c;
        c.build(o);
        ok = ok && std::strcmp(c.preset.name, "high") == 0; // unknown preset -> high
        ok = ok && c.preset.steps == 4;                    // --steps=1 clamped to 4
        ok = ok && c.preset.jacobi == 2;                   // 3 & ~1 = 2
        ok = ok && !c.preset.mac;                          // --maccormack=0
        ok = ok && near(c.look.far_on_smoke, 2.5) &&
             near(c.look.fire_on_smoke, 2.0);              // malformed ignored, default kept
        ok = ok && near(c.sim.jet_speed, 21.0);            // last valid --set wins
        ok = ok && c.opts.stillPath.empty();
        ok = ok && std::strcmp(c.env.tonemapName(), "agx") == 0; // bad tonemap ignored
        ok = ok && c.preset.solver == "mac" && c.preset.gasVelocity == "centro";
        ok = ok && c.opts.cam.empty() && c.opts.target == "rocha";
        ok = ok && c.opts.windowWidth == 0 && c.opts.windowHeight == 0;
        ok = ok && c.opts.scene == "dragao" && c.opts.rtRequested && !c.opts.hud;
        ok = ok && c.opts.lensEnabled == false;
        ok = ok && c.opts.profile && near(c.opts.profileSeconds, 1.0);
        auto hasWarn = [&](const char* needle) {
            for (const auto& w : warns)
                if (w.find(needle) != std::string::npos) return true;
            return false;
        };
        ok = ok && hasWarn("unknown preset 'nonexistent'") && hasWarn("--steps=1 clamped to 4") &&
             hasWarn("--look: unknown parameter 'bogus=1'") &&
             hasWarn("--look: malformed entry 'fire_on_smoke=notnum'") &&
             hasWarn("--set: unknown parameter 'bogus=1'") &&
             hasWarn("--still needs a path") && hasWarn("--tonemap") &&
             hasWarn("--solver") && hasWarn("--gasvel") && hasWarn("--cam") &&
             hasWarn("--alvo") && hasWarn("--window") && hasWarn("--cena=corredor") &&
             hasWarn("unsupported option --passeio");
        int unknownCount = 0;
        for (const auto& w : warns)
            if (w.find("unknown option --unknown-flag") != std::string::npos) ++unknownCount;
        ok = ok && unknownCount == 1; // unknown top-level warns once per key
        // Repeated scalar flags: last wins (valid parse path).
        std::vector<const char*> rep = {
            "labfire", "--q=potato", "--q=inferno", "--steps=10", "--steps=20",
            "--alvo=tora", "--alvo=escudo", "--giro=10", "--giro=-25",
            "--look=fire_on_smoke=1,fire_on_smoke=3", "--hud=0", "--hud=1",
        };
        std::vector<char*> rargv;
        for (const char* s : rep) rargv.push_back(const_cast<char*>(s));
        Options ro;
        std::vector<std::string> rw;
        parseCli((int)rargv.size(), rargv.data(), ro, err, &rw);
        Config rc;
        rc.build(ro);
        ok = ok && rw.empty() && std::strcmp(rc.preset.name, "inferno") == 0 &&
             rc.preset.steps == 20 && rc.opts.target == "escudo" &&
             near(rc.opts.giro, -25.0) && near(rc.look.fire_on_smoke, 3.0) && rc.opts.hud;
        add("config.cli_bad", ok, "fallback=high steps_clamp=4 jacobi=2 unknown_warn_once=1 defaults_kept=1 repeated_last=1");
    }

    // Fixed-step clock accumulation and clamping.
    {
        bool ok = true;
        FixedStepClock clk;
        ok = ok && clk.accumulator == 0.0 && clk.simTime == 0.0 && clk.frame == 0;
        int n = clk.dueSteps(1.0 / 60.0);
        ok = ok && n == 1 && near(clk.accumulator, 0.0, 1e-9);
        clk.stepOnce();
        ok = ok && near(clk.simTime, 1.0 / 60.0, 1e-9) && clk.frame == 1;
        ok = ok && FixedStepClock::maxStepsFor(0.021) == 2 &&
             FixedStepClock::maxStepsFor(0.022) == 1;
        clk.reset();
        n = clk.dueSteps(0.5); // raw >= .022 => maxSteps 1, realDt capped 0.1 => acc capped 3dt
        ok = ok && n == 1 && near(clk.accumulator, 3.0 / 60.0 - 1.0 / 60.0, 1e-9);
        clk.stepOnce();
        n = clk.dueSteps(0.016); // raw < .022 => up to 2 steps
        ok = ok && n == 2 && near(clk.accumulator, 0.016, 1e-6);
        clk.stepOnce();
        clk.stepOnce();
        ok = ok && clk.frame == 3 && near(clk.simTime, 3.0 / 60.0, 1e-9);
        n = clk.dueSteps(0.001);
        ok = ok && n == 1;
        clk.stepOnce();
        clk.reset();
        n = clk.advance(1.0, false); // no-sim: no steps, clock unchanged, acc capped
        ok = ok && n == 0 && clk.frame == 0 && clk.simTime == 0.0 &&
             near(clk.accumulator, 3.0 / 60.0, 1e-9);
        n = clk.advance(0.001, true);
        ok = ok && n == 2; // accumulated backlog runs at most 2 steps for raw < .022
        clk.reset();
        n = clk.advance(0.1);
        ok = ok && n == 1 && clk.frame == 1 && near(clk.simTime, 1.0 / 60.0, 1e-9);
        ok = ok && preRollSteps(0.0) == 0 && preRollSteps(2.0) == 120 &&
             preRollSteps(0.5) == 30 && preRollSteps(6.0) == 360 &&
             preRollSteps(1.0 / 60.0) == 1 && preRollSteps(-1.0) == 0;
        add("config.clock", ok, "step=1/60 max=2/1 acc_cap=3dt clamp=0.1 preroll=llround(s*60)");
    }

    // Deterministic pre-roll firing schedule.
    {
        bool ok = true;
        Options o;
        o.autofireSet = true;
        o.autofire = 0.0;
        o.fireFor = 3.0;
        Config c;
        c.build(o);
        ok = ok && c.firingAtTime(0.0) && c.firingAtTime(1.5) && c.firingAtTime(2.999) &&
             !c.firingAtTime(3.0) && !c.firingAtTime(3.5) && !c.firingAtTime(-0.01);
        o.autofire = 1.0;
        o.fireFor = 2.0;
        c.build(o);
        ok = ok && !c.firingAtTime(0.999) && c.firingAtTime(1.0) &&
             c.firingAtTime(2.999) && !c.firingAtTime(3.0);
        o.autofireSet = false;
        c.build(o);
        ok = ok && !c.firingAtTime(0.0) && !c.firingAtTime(5.0);
        o.autofireSet = true;
        o.autofire = 2.0;
        o.fireFor = 1.0e9;
        c.build(o);
        ok = ok && !c.firingAtTime(1.99) && c.firingAtTime(2.0) && c.firingAtTime(100.0);
        // Pre-roll schedule: autofire=0, fire-for=2 over --time=2 holds all
        // pre-roll steps (t=0..1.983) and releases at t=2.0.
        Options p;
        p.autofireSet = true;
        p.autofire = 0.0;
        p.fireFor = 2.0;
        Config pc;
        pc.build(p);
        FixedStepClock clk;
        int firedSteps = 0;
        const int total = preRollSteps(2.0);
        for (int i = 0; i < total; ++i) {
            if (pc.firingAtSimTime(clk.simTime)) ++firedSteps;
            clk.stepOnce();
        }
        ok = ok && total == 120 && firedSteps == 120 &&
             near(clk.simTime, 2.0, 1e-9) && !pc.firingAtSimTime(clk.simTime);
        p.fireFor = 3.0;
        pc.build(p);
        ok = ok && pc.firingAtSimTime(2.0) == true;
        // Interactive Space hold: manual held fire works with or without a
        // scripted --autofire window; release returns to the schedule.
        Config manual;
        Options mo; // no --autofire
        manual.build(mo);
        ok = ok && !manual.firingAtInteractiveTime(5.0, false) &&
             manual.firingAtInteractiveTime(5.0, true);
        Config autoCfg;
        Options ao;
        ao.autofireSet = true;
        ao.autofire = 1.0;
        ao.fireFor = 2.0;
        autoCfg.build(ao);
        ok = ok && !autoCfg.firingAtInteractiveTime(0.5, false) &&
             autoCfg.firingAtInteractiveTime(0.5, true) &&
             autoCfg.firingAtInteractiveTime(1.5, false) &&
             !autoCfg.firingAtInteractiveTime(3.5, false) &&
             autoCfg.firingAtInteractiveTime(3.5, true);
        add("config.firing", ok, "autofire=0 fire_for=2 preroll120=held release_at_2=1 window=1 manual_space=1");
    }

    // Runtime preset switch API.
    {
        bool ok = true;
        Options o;
        o.setOverrides.push_back(FloatOverride{"jet_speed", 20.0f});
        Config c;
        c.build(o);
        std::string err;
        ok = ok && c.selectPreset("inferno", &err) && err.empty();
        ok = ok && std::strcmp(c.preset.name, "inferno") == 0 && c.opts.preset == "inferno";
        ok = ok && c.preset.grid[0] == 384 && c.preset.grid[1] == 192 && c.preset.grid[2] == 192;
        ok = ok && c.preset.steps == 176 && c.preset.jacobi == 40 &&
             c.preset.embers == 80000 && c.preset.shadow == 4096 && c.preset.mac;
        ok = ok && near(c.sim.jet_speed, 20.0) && near(c.sim.expansion, 0.8);
        ok = ok && c.validate();
        ok = ok && c.selectPreset("potato", &err) &&
             c.preset.grid[0] == 96 && c.preset.grid[1] == 48 && c.preset.grid[2] == 48 &&
             c.preset.steps == 40 && c.preset.jacobi == 8 && !c.preset.mac &&
             c.preset.embers == 2000;
        ok = ok && c.setTunable("jet_speed", 12.5f);
        err.clear();
        ok = ok && !c.selectPreset("nope", &err) && err.find("nope") != std::string::npos;
        ok = ok && std::strcmp(c.preset.name, "potato") == 0 &&
             near(c.sim.jet_speed, 12.5); // failed switch leaves state untouched
        ok = ok && c.selectPreset("low", &err) && near(c.sim.jet_speed, 20.0); // CLI override reapplied
        add("config.preset_switch", ok, "select=inferno_potato_low unknown_rejected=1 cli_override_reapplied=1");
    }

    // Live tunables binding across all sections.
    {
        bool ok = true;
        Config c;
        c.build(Options{});
        float v = 0.0f;
        ok = ok && c.getTunable("jet_speed", v) && near(v, 34.0);
        ok = ok && c.setTunable("jet_speed", 12.5f) && c.getTunable("jet_speed", v) && near(v, 12.5);
        ok = ok && c.setTunable("fire_on_smoke", 3.0f) && c.getTunable("fire_on_smoke", v) && near(v, 3.0);
        ok = ok && c.setTunable("emitter_volume", 1.5f) && c.getTunable("emitter_volume", v) && near(v, 1.5);
        ok = ok && c.setTunable("chroma", 0.02f) && c.getTunable("chroma", v) && near(v, 0.02);
        ok = ok && c.setTunable("tonemap", 0.0f) && c.getTunable("tonemap", v) && near(v, 0.0) &&
             near(c.env.sceneExposure(), 0.9, 1e-4);
        ok = ok && c.setTunable("exposure", 1.0f) && c.getTunable("exposure", v) && near(v, 1.0, 1e-4);
        ok = ok && c.setTunable("tonemap", 1.0f) && c.getTunable("tonemap", v) && near(v, 1.0) &&
             near(c.env.sceneExposure(), 0.54, 1e-4); // switching back restores agxExposure
        ok = ok && c.setTunable("auto_exposure", 5.0f) && c.getTunable("auto_exposure", v) && near(v, 1.0) &&
             near(c.env.autoExposureMaxSensitivity(), 100.0 * 0.25 * std::pow(2.0, 2.2), 1e-3);
        ok = ok && c.setTunable("auto_exposure", -2.0f) && c.getTunable("auto_exposure", v) && near(v, 0.0);
        ok = ok && c.setTunable("gi", 4.2f) && c.getTunable("gi", v) && near(v, 4.2);
        ok = ok && c.setTunable("fire_rt_shadow", 1.0f) && c.getTunable("fire_rt_shadow", v) && near(v, 0.0);
        ok = ok && c.setTunable("haze", 0.02f) && c.getTunable("haze", v) && near(v, 0.02);
        ok = ok && c.setTunable("bloom", 0.8f) && c.getTunable("bloom", v) && near(v, 0.8);
        ok = ok && c.setTunable("bloom_threshold", 2.0f) && c.getTunable("bloom_threshold", v) && near(v, 2.0);
        ok = ok && !c.setTunable("nope", 1.0f) && !c.getTunable("nope", v);
        ok = ok && c.validate();
        add("config.tunables_live", ok, "fluid=1 look=1 embers=1 lens=1 tonemap=1 exposure=1 auto_clamp=1 rt_noop=1 scene=1");
    }
    return report;
}

} // namespace labfire

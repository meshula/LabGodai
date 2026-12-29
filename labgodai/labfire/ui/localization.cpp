#include "ui/localization.h"

#include <cctype>
#include <cstring>

namespace labfire::ui {

namespace {

struct Translation {
    const char* pt;
    const char* en;
    const char* es;
};

// Portuguese keys are the reference/source-of-truth strings; EN/ES are UI
// translations. Keep labels short enough for the panel/slider/HUD columns.
const Translation kTranslations[] = {
    // HUD chrome / legend
    {"simulação de fluido 3D · compute shaders · LabGL Metal",
     "3D fluid simulation · compute shaders · LabGL Metal",
     "simulación de fluido 3D · compute shaders · LabGL Metal"},
    {"qualidade", "quality", "calidad"},
    {"ESPAÇO", "SPACE", "ESPACIO"},
    {"cuspir fogo", "breathe fire", "escupir fuego"},
    {"arrastar", "drag", "arrastrar"},
    {"orbitar", "orbit", "orbitar"},
    {"scroll", "scroll", "rueda"},
    {"zoom", "zoom", "zoom"},
    {"câmera cinema", "cinematic camera", "cámara cine"},
    {"trocar alvo", "next target", "cambiar objetivo"},
    {"girar alvo", "rotate target", "girar objetivo"},
    {"recomeçar", "reset", "reiniciar"},
    {"luz de estúdio", "studio light", "luz de estudio"},
    {"ajustes", "settings", "ajustes"},
    {"ocultar", "hide", "ocultar"},
    {"R recomeça · T troca o alvo", "R reset · T next target",
     "R reiniciar · T cambiar objetivo"},
    {"Compilando shaders de fluido na GPU…",
     "Compiling fluid shaders on the GPU…",
     "Compilando shaders de fluido en la GPU…"},
    {"CALOR POR PARTE", "HEAT PER PART", "CALOR POR PARTE"},
    {"FOGO NA PELE", "FIRE ON SKIN", "FUEGO EN LA PIEL"},

    // Target names / done messages (raw reference strings in HudState)
    {"ROCHA", "ROCK", "ROCA"},
    {"TORA", "LOG", "TRONCO"},
    {"ESCUDO", "SHIELD", "ESCUDO"},
    {"BONECO", "DUMMY", "MUÑECO"},
    {"A ROCHA VIROU LAVA", "THE ROCK TURNED TO LAVA", "LA ROCA SE VOLVIÓ LAVA"},
    {"A TORA VIROU CINZA", "THE LOG TURNED TO ASH", "EL TRONCO SE VOLVIÓ CENIZA"},
    {"O ESCUDO DERRETEU", "THE SHIELD MELTED", "EL ESCUDO SE DERRITIÓ"},
    {"O BONECO VIROU CINZA", "THE DUMMY TURNED TO ASH", "EL MUÑECO SE VOLVIÓ CENIZA"},
    {"O ESCUDO VIROU CINZA", "THE SHIELD TURNED TO ASH", "EL ESCUDO SE VOLVIÓ CENIZA"},
    {"A TOCHA APAGOU", "THE TORCH WENT OUT", "LA ANTORCHA SE APAGÓ"},

    // Part labels (burnable part_report labels)
    {"cabeça", "head", "cabeza"},
    {"tronco", "torso", "tronco"},
    {"braço esquerdo", "left arm", "brazo izquierdo"},
    {"antebraço esquerdo", "left forearm", "antebrazo izquierdo"},
    {"braço direito", "right arm", "brazo derecho"},
    {"antebraço direito", "right forearm", "antebrazo derecho"},
    {"coxa esquerda", "left thigh", "muslo izquierdo"},
    {"coxa direita", "right thigh", "muslo derecho"},
    {"panturrilha esquerda", "left calf", "pantorrilla izquierda"},
    {"panturrilha direita", "right calf", "pantorrilla derecha"},
    {"pé esquerdo", "left foot", "pie izquierdo"},
    {"pé direito", "right foot", "pie derecho"},
    {"escudo (madeira)", "wood shield", "escudo (madera)"},
    {"escudo (ferro)", "iron shield", "escudo (hierro)"},

    // Part heat states
    {"frio", "cold", "frío"},
    {"morno", "warm", "tibio"},
    {"quente", "hot", "caliente"},
    {"muito quente", "very hot", "muy caliente"},
    {"pelando", "scorching", "abrasador"},
    {"em chamas", "on fire", "en llamas"},

    // Tunables panel chrome / sections
    {"Ajustes do fogo", "Fire settings", "Ajustes del fuego"},
    {"Fluido", "Fluid", "Fluido"},
    {"Aparência do gás", "Gas appearance", "Apariencia del gas"},
    {"Brasas", "Embers", "Brasas"},
    {"Lente e cor", "Lens & color", "Lente y color"},
    {"Cena", "Scene", "Escena"},

    // Fluid rows
    {"velocidade do jato", "jet speed", "velocidad del chorro"},
    {"raio na boca", "nozzle radius", "radio en la boca"},
    {"raio no alvo", "target radius", "radio en el objetivo"},
    {"combustível do sopro", "breath fuel", "combustible del sopro"},
    {"taxa de queima", "burn rate", "tasa de combustión"},
    {"calor liberado", "heat release", "calor liberado"},
    {"expansão do gás", "gas expansion", "expansión del gas"},
    {"resfriamento", "cooling", "enfriamiento"},
    {"fumaça do fogo", "smoke yield", "humo del fuego"},
    {"dissipação da fumaça", "smoke fade", "disipación del humo"},
    {"empuxo", "buoyancy", "empuje"},
    {"vento", "wind", "viento"},
    {"empurrão pós-impacto", "impact push", "empuje tras impacto"},
    {"redemoinhos", "confinement", "remolinos"},
    {"turbulência", "turbulence", "turbulencia"},
    {"rasgo fino", "subgrid", "subred"},
    {"viscosidade", "viscosity", "viscosidad"},
    {"abraço na pedra", "wraps the rock", "abrazo en la roca"},
    {"fumaça na boca ao parar", "mouth smoke on stop", "humo en la boca al parar"},

    // Gas appearance rows
    {"brilho da chama", "flame brightness", "brillo de la llama"},
    {"corpo da chama", "flame body", "cuerpo de la llama"},
    {"frente de chama", "flame front", "frente de llama"},
    {"espessura da fumaça", "smoke thickness", "grosor del humo"},
    {"borda da fumaça", "smoke edge", "borde del humo"},
    {"claridade da fumaça", "smoke brightness", "claridad del humo"},
    {"relevo das dobras", "fold relief", "relieve de pliegues"},
    {"fogo na fumaça (perto)", "fire on smoke (near)", "fuego en humo (cerca)"},
    {"fogo na fumaça (longe)", "fire on smoke (far)", "fuego en humo (lejos)"},
    {"luar na fumaça", "moonlight on smoke", "luz lunar en humo"},
    {"teto de brilho", "brightness cap", "tope de brillo"},
    {"filtro temporal", "temporal filter", "filtro temporal"},

    // Brasas row
    {"volume dos emissores", "emitter volume", "volumen de emisores"},

    // Lens & color rows
    {"aberração cromática", "chromatic aberration", "aberración cromática"},
    {"risco anamórfico", "anamorphic streak", "destello anamórfico"},
    {"cor da fuligem no fundo", "soot tint on background", "tinte de hollín en el fondo"},
    {"espalhamento da fumaça", "smoke scattering", "dispersión del humo"},
    {"tone mapping (0 ACES · 1 AgX)", "tone mapping (0 ACES · 1 AgX)",
     "mapeo de tonos (0 ACES · 1 AgX)"},
    {"exposição automática", "auto exposure", "exposición automática"},

    // Scene rows
    {"luz do fogo na cena", "fire light in scene", "luz del fuego en la escena"},
    {"sombra do fogo (ray tracing)", "fire shadow (ray tracing)",
     "sombra del fuego (ray tracing)"},
    {"exposição", "exposure", "exposición"},
    {"miragem de calor", "heat haze", "espejismo de calor"},
    {"bloom", "bloom", "bloom"},
    {"bloom limiar", "bloom threshold", "umbral de bloom"},
};

} // namespace

const char* languageCode(Language lang)
{
    switch (lang) {
        case Language::En: return "en";
        case Language::Es: return "es";
        case Language::Pt:
        default: return "pt";
    }
}

const char* languageTag(Language lang)
{
    switch (lang) {
        case Language::En: return "EN";
        case Language::Es: return "ES";
        case Language::Pt:
        default: return "PT";
    }
}

bool parseLanguage(const char* text, Language* out)
{
    if (!text || !out) return false;
    while (*text && std::isspace((unsigned char)*text)) ++text;
    std::string s;
    while (*text && !std::isspace((unsigned char)*text)) {
        s.push_back((char)std::tolower((unsigned char)*text));
        ++text;
    }
    if (s == "pt" || s == "portuguese" || s == "português") { *out = Language::Pt; return true; }
    if (s == "en" || s == "english") { *out = Language::En; return true; }
    if (s == "es" || s == "spanish" || s == "español" || s == "espanol") {
        *out = Language::Es;
        return true;
    }
    return false;
}

const char* localize(Language lang, const char* pt)
{
    if (!pt || lang == Language::Pt) return pt;
    const int idx = (lang == Language::En) ? 1 : 2;
    for (const Translation& t : kTranslations) {
        if (std::strcmp(t.pt, pt) == 0) return idx == 1 ? t.en : t.es;
    }
    return pt;
}

std::string localize(Language lang, const std::string& pt)
{
    return std::string(localize(lang, pt.c_str()));
}

} // namespace labfire::ui

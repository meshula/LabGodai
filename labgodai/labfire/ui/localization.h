#pragma once

// LabFire UI localization (pt default, EN/ES toggle).
//
// Reference-derived data/probe strings stay in Portuguese (Burnable labels,
// state names, done messages, tunables descriptors) so numeric/reference
// probes remain stable. The UI keeps those strings as keys and translates
// only at draw time through this table. English and Spanish are selectable
// with the HUD language control (PT | EN | ES) or `--lang=pt|en|es`.

#include <string>

namespace labfire::ui {

enum class Language {
    Pt = 0,
    En = 1,
    Es = 2,
};

constexpr int kLanguageCount = 3;

inline Language languageFromIndex(int index)
{
    if (index <= 0) return Language::Pt;
    if (index == 1) return Language::En;
    return Language::Es;
}

inline int languageIndex(Language lang)
{
    return static_cast<int>(lang);
}

const char* languageCode(Language lang);  // "pt" | "en" | "es"
const char* languageTag(Language lang);   // "PT" | "EN" | "ES"

// Parses "pt" / "en" / "es" (case-insensitive, surrounding whitespace
// ignored). Returns false and leaves *out untouched for invalid input.
bool parseLanguage(const char* text, Language* out);

// Returns the translation of a Portuguese key for the selected language.
// Unknown keys fall back to the original Portuguese pointer unchanged.
const char* localize(Language lang, const char* pt);
std::string localize(Language lang, const std::string& pt);

} // namespace labfire::ui

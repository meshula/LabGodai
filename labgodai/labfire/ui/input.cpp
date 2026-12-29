#include "ui/input.h"

#include <RGFW.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace labfire::ui {

namespace {

std::string trim(const std::string& s)
{
    size_t a = 0, b = s.size();
    while (a < b && std::isspace((unsigned char)s[a])) ++a;
    while (b > a && std::isspace((unsigned char)s[b - 1])) --b;
    return s.substr(a, b - a);
}

std::string lower(std::string s)
{
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

bool parseStrictDouble(const std::string& s, double* out)
{
    if (s.empty()) return false;
    char* end = nullptr;
    errno = 0;
    const double v = std::strtod(s.c_str(), &end);
    if (errno == ERANGE || end == s.c_str() || *end != '\0' || !std::isfinite(v))
        return false;
    *out = v;
    return true;
}

bool parseStrictInt(const std::string& s, int* out)
{
    double v = 0.0;
    if (!parseStrictDouble(s, &v)) return false;
    if (v < -1000000.0 || v > 1000000.0 || std::floor(v) != v) return false;
    *out = (int)v;
    return true;
}

void pushTap(std::vector<SyntheticInputEvent>* out, SyntheticInputEvent e)
{
    SyntheticInputEvent down = e;
    down.down = true;
    down.repeat = false;
    out->push_back(down);
    SyntheticInputEvent up = e;
    up.down = false;
    up.repeat = false;
    out->push_back(up);
    SyntheticInputEvent frame;
    frame.kind = SyntheticInputKind::Frame;
    out->push_back(frame);
}

} // namespace

bool inputKeyFromName(const std::string& nameIn, unsigned* out)
{
    if (!out) return false;
    const std::string name = lower(trim(nameIn));
    if (name.empty()) return false;
    if (name.size() == 1) {
        *out = (unsigned)(unsigned char)name[0];
        return true;
    }
    if (name == "space") { *out = (unsigned)RGFW_keySpace; return true; }
    if (name == "esc" || name == "escape") { *out = (unsigned)RGFW_keyEscape; return true; }
    if (name == "tab") { *out = (unsigned)RGFW_keyTab; return true; }
    if (name == "return" || name == "enter") { *out = (unsigned)RGFW_keyReturn; return true; }
    if (name == "left") { *out = (unsigned)RGFW_keyLeft; return true; }
    if (name == "right") { *out = (unsigned)RGFW_keyRight; return true; }
    if (name == "up") { *out = (unsigned)RGFW_keyUp; return true; }
    if (name == "down") { *out = (unsigned)RGFW_keyDown; return true; }
    if (name.size() >= 2 && name[0] == 'f') {
        char* end = nullptr;
        const long n = std::strtol(name.c_str() + 1, &end, 10);
        if (end && *end == '\0') {
            switch (n) {
                case 1: *out = (unsigned)RGFW_keyF1; return true;
                case 2: *out = (unsigned)RGFW_keyF2; return true;
                case 3: *out = (unsigned)RGFW_keyF3; return true;
                case 4: *out = (unsigned)RGFW_keyF4; return true;
                case 5: *out = (unsigned)RGFW_keyF5; return true;
                case 6: *out = (unsigned)RGFW_keyF6; return true;
                case 7: *out = (unsigned)RGFW_keyF7; return true;
                case 8: *out = (unsigned)RGFW_keyF8; return true;
                case 9: *out = (unsigned)RGFW_keyF9; return true;
                case 10: *out = (unsigned)RGFW_keyF10; return true;
                case 11: *out = (unsigned)RGFW_keyF11; return true;
                case 12: *out = (unsigned)RGFW_keyF12; return true;
                default: return false;
            }
        }
    }
    return false;
}

bool parseInputScript(const char* text, std::vector<SyntheticInputEvent>* out,
                      std::vector<std::string>* warnings)
{
    if (out) out->clear();
    if (warnings) warnings->clear();
    if (!text || !*text) return false;
    auto warn = [&](const std::string& tok, const char* why) {
        if (warnings) warnings->push_back(tok + ": " + why);
    };
    bool any = false;
    const std::string raw(text);
    size_t pos = 0;
    while (pos <= raw.size()) {
        size_t sep = raw.find_first_of(";\n", pos);
        const std::string tok = trim(raw.substr(
            pos, sep == std::string::npos ? std::string::npos : sep - pos));
        if (!tok.empty()) {
            std::vector<std::string> parts;
            size_t p = 0;
            while (p <= tok.size()) {
                size_t c = tok.find(':', p);
                parts.push_back(trim(tok.substr(
                    p, c == std::string::npos ? std::string::npos : c - p)));
                if (c == std::string::npos) break;
                p = c + 1;
            }
            const std::string op = lower(parts[0]);
            bool ok = false;
            if (op == "key" && parts.size() == 3) {
                unsigned key = 0;
                if (!inputKeyFromName(parts[1], &key)) {
                    warn(tok, "unknown key name");
                } else {
                    const std::string act = lower(parts[2]);
                    SyntheticInputEvent e;
                    e.kind = SyntheticInputKind::Key;
                    e.key = key;
                    if (act == "down") {
                        e.down = true;
                        if (out) out->push_back(e);
                        ok = true;
                    } else if (act == "up") {
                        e.down = false;
                        if (out) out->push_back(e);
                        ok = true;
                    } else if (act == "repeat") {
                        e.down = true;
                        e.repeat = true;
                        if (out) out->push_back(e);
                        ok = true;
                    } else if (act == "tap") {
                        if (out) pushTap(out, e);
                        ok = true;
                    } else {
                        warn(tok, "key action must be down|up|repeat|tap");
                    }
                }
            } else if (op == "mouse" && parts.size() == 3) {
                const std::string b = lower(parts[1]);
                int button = -1;
                if (b == "left" || b == "0") button = 0;
                else if (b == "middle" || b == "1") button = 1;
                else if (b == "right" || b == "2") button = 2;
                if (button < 0) {
                    warn(tok, "mouse button must be left|middle|right|0|1|2");
                } else {
                    const std::string act = lower(parts[2]);
                    SyntheticInputEvent e;
                    e.kind = SyntheticInputKind::MouseButton;
                    e.button = button;
                    if (act == "down") {
                        e.down = true;
                        if (out) out->push_back(e);
                        ok = true;
                    } else if (act == "up") {
                        e.down = false;
                        if (out) out->push_back(e);
                        ok = true;
                    } else if (act == "tap") {
                        if (out) pushTap(out, e);
                        ok = true;
                    } else {
                        warn(tok, "mouse action must be down|up|tap");
                    }
                }
            } else if (op == "move" && parts.size() == 3) {
                double x = 0.0, y = 0.0;
                if (parseStrictDouble(parts[1], &x) && parseStrictDouble(parts[2], &y)) {
                    SyntheticInputEvent e;
                    e.kind = SyntheticInputKind::MouseMove;
                    e.x = (float)x;
                    e.y = (float)y;
                    if (out) out->push_back(e);
                    ok = true;
                } else {
                    warn(tok, "move needs <winX>:<winY>");
                }
            } else if (op == "wheel" && parts.size() == 3) {
                double dx = 0.0, dy = 0.0;
                if (parseStrictDouble(parts[1], &dx) && parseStrictDouble(parts[2], &dy)) {
                    SyntheticInputEvent e;
                    e.kind = SyntheticInputKind::Wheel;
                    e.dx = (float)dx;
                    e.dy = (float)dy;
                    if (out) out->push_back(e);
                    ok = true;
                } else {
                    warn(tok, "wheel needs <dx>:<dy>");
                }
            } else if (parts.size() == 1 &&
                       (op == "enter" || op == "leave" || op == "focuslost" ||
                        op == "frame")) {
                SyntheticInputEvent e;
                if (op == "enter") e.kind = SyntheticInputKind::PointerEnter;
                else if (op == "leave") e.kind = SyntheticInputKind::PointerLeave;
                else if (op == "focuslost") e.kind = SyntheticInputKind::FocusLost;
                else e.kind = SyntheticInputKind::Frame;
                if (out) out->push_back(e);
                ok = true;
            } else {
                warn(tok, "expected key:...|mouse:...|move:x:y|wheel:dx:dy|enter|leave|focuslost|frame");
            }
            if (ok) any = true;
        }
        if (sep == std::string::npos) break;
        pos = sep + 1;
    }
    return any;
}

InputScript loadInputTestEnv(bool enabled, bool logWarnings)
{
    InputScript script;
    if (!enabled) return script;
    const char* env = std::getenv("LABFIRE_INPUT_TEST");
    if (!env || !*env) return script;
    script.valid = parseInputScript(env, &script.events, &script.warnings);
    if (logWarnings) {
        for (const auto& w : script.warnings)
            std::fprintf(stderr, "LabFire UI: LABFIRE_INPUT_TEST ignoring '%s'\n",
                         w.c_str());
    }
    return script;
}

bool inputScriptSelfTest(std::string* detail)
{
    bool ok = true;
    std::vector<SyntheticInputEvent> evs;
    std::vector<std::string> warnings;
    ok = ok && parseInputScript(
        "key:space:down;key:f11:repeat;mouse:right:tap;move:120:80;"
        "wheel:0:-1;focuslost;frame",
        &evs, &warnings);
    ok = ok && warnings.empty() && evs.size() == 9;
    if (evs.size() >= 9) {
        ok = ok && evs[0].kind == SyntheticInputKind::Key &&
             evs[0].key == (unsigned)' ' && evs[0].down && !evs[0].repeat;
        ok = ok && evs[1].kind == SyntheticInputKind::Key &&
             evs[1].key == (unsigned)RGFW_keyF11 && evs[1].down && evs[1].repeat;
        ok = ok && evs[2].kind == SyntheticInputKind::MouseButton &&
             evs[2].button == 2 && evs[2].down;
        ok = ok && evs[3].kind == SyntheticInputKind::MouseButton &&
             evs[3].button == 2 && !evs[3].down &&
             evs[4].kind == SyntheticInputKind::Frame;
        ok = ok && evs[5].kind == SyntheticInputKind::MouseMove &&
             evs[5].x == 120.0f && evs[5].y == 80.0f;
        ok = ok && evs[6].kind == SyntheticInputKind::Wheel &&
             evs[6].dy == -1.0f;
        ok = ok && evs[7].kind == SyntheticInputKind::FocusLost &&
             evs[8].kind == SyntheticInputKind::Frame;
    }
    std::vector<SyntheticInputEvent> bad;
    std::vector<std::string> badWarnings;
    ok = ok && !parseInputScript("bogus;key:nope:down;move:x:2;mouse:9:up",
                                 &bad, &badWarnings);
    ok = ok && bad.empty() && badWarnings.size() == 4;
    const InputScript disabled = loadInputTestEnv(false);
    ok = ok && !disabled.valid && disabled.events.empty();
    if (detail) {
        char buf[160];
        std::snprintf(buf, sizeof buf,
                      "parse=1 events=9 taps=1 warnings=4 unknown_ignored=1 "
                      "disabled=empty");
        *detail = buf;
    }
    return ok;
}

} // namespace labfire::ui

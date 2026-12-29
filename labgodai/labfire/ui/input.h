#pragma once

// Scripted synthetic input (t-fire-input-camera, verification-plan §4.6/F13).
//
// Test-only seam analogous to LABFIRE_UI_TEST: LABFIRE_INPUT_TEST may carry a
// semicolon/newline-separated script of synthetic RGFW events, honored only
// in deterministic --still/--probe runs (never in normal interactive runs).
// Events are dispatched through the same App::handleEvent routing as real
// host events, so tests/captures exercise the real UI > camera > scene claim
// path rather than a parallel implementation.
//
// Script grammar (whitespace trimmed; unknown/malformed entries warn+ignore):
//   key:<name>:<down|up|repeat|tap>   key names: single char, space, esc,
//                                     tab, f1..f12
//   mouse:<left|middle|right|0|1|2>:<down|up|tap>
//   move:<winX>:<winY>                window points (converted by the app)
//   wheel:<dx>:<dy>
//   enter | leave | focuslost | frame   (frame clears one-shot edge state)
// `tap` expands to down followed by up (plus a frame boundary).
//
// Fullscreen (F11) is dry-run when synthetic input is injected in
// deterministic modes: the App tracks the requested fullscreen state/count
// without changing the OS window during a probe/still.

#include <cstddef>
#include <string>
#include <vector>

namespace labfire::ui {

enum class SyntheticInputKind {
    Key,
    MouseButton,
    MouseMove,
    Wheel,
    PointerEnter,
    PointerLeave,
    FocusLost,
    Frame,
};

struct SyntheticInputEvent {
    SyntheticInputKind kind = SyntheticInputKind::Key;
    unsigned key = 0;
    bool down = false;
    bool repeat = false;
    int button = 0; // 0 left, 1 middle, 2 right
    float x = 0.0f; // window points
    float y = 0.0f;
    float dx = 0.0f;
    float dy = 0.0f;
};

struct InputScript {
    bool valid = false;
    std::vector<SyntheticInputEvent> events;
    std::vector<std::string> warnings;
};

// Parses `text` into events. Returns true when at least one event was parsed.
// `warnings` (optional) receives "token: reason" strings for bad entries.
bool parseInputScript(const char* text, std::vector<SyntheticInputEvent>* out,
                      std::vector<std::string>* warnings = nullptr);

// Reads LABFIRE_INPUT_TEST only when enabled (--still/--probe); returns an
// empty script otherwise. Logs warnings to stderr when logWarnings is true.
InputScript loadInputTestEnv(bool enabled, bool logWarnings = true);

// Maps a script key name to an RGFW key code (ASCII for letters/space/esc,
// RGFW_keyF1..F12 etc.). Exposed for unit tests.
bool inputKeyFromName(const std::string& name, unsigned* out);

// Pure parser self-test for --probe (`input.script`).
bool inputScriptSelfTest(std::string* detail);

} // namespace labfire::ui

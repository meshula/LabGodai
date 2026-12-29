#pragma once

// Validation-facing simulation preview (t-fire-sim-view): renders the real
// FireSim fields through a single-box raymarch kernel (no scene geometry,
// depth, temporal history, lens or UI) and writes a deterministic PNG plus a
// SIMVIEW summary line. Offline/diagnostic only; never used in the normal loop.

#include "config.h"
#include "gpu.h"
#include "noise_lut.h"
#include "sim.h"

#include <string>

namespace labfire {

constexpr int kSimViewWidth = 800;
constexpr int kSimViewHeight = 450;

bool renderSimView(GpuContext& gpu, FireSim& sim, NoiseLut& noise,
                   const Config& cfg, const char* path, std::string* outLine,
                   std::string* error = nullptr);

} // namespace labfire

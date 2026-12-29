# LabGodai - 五大研

LabGodai is an umbrella project for simulators of each of the five elements. First up is **LabFire**.


## LabFire

![LabFire — dragon breathing fire on the rock target](docs/images/labfire.jpg)

LabFire is a Metal port of **AnyFire** ([AnyFire](https://github.com/alan-araya/AnyFire), MIT, Copyright (c) 2026 Alan Araya) to [LabGL](https://codeberg.org/meshula/LabGL). The port recreates the real-time 3D fire simulation in cpp, labfx, and native Metal compute and redner shaders. Included are the GPU fluid/combustion solver, volumetric raymarch, canonical LabFx post-processing, GPU embers, burnable targets, procedural dragon and night world, informational HUD and live tunables panel.

The acceptance target is **`labfire_demo`** (Metal, authored MSL compute/render shaders). The OpenGL target `labfire_demo_opengl` is an opt-in debug/CPU-probe build (`-DLABFIRE_BUILD_OPENGL=ON`, default OFF): it compiles on macOS for asset/CPU/UI probes, but GL 4.1 has no compute stage and is not functional or acceptance-gated.

The `labfire_demo` program has on screen documentation for controls; a full control/CLI/tunables reference is here: `labgodai/labfire/README.md`.

---

## Structure

Dependencies are resolved by local CMake helpers and will automatically fetch if the packages are not in the cmake prefix path indicated via `-DCMAKE_PREFIX_PATH="/path/to/install"`.

- LabGL, LabText, LabCamera.

Runtime asset resolution: `labfire_assets` mirrors `assets/labfire/` to `<build>/assets/labfire/`; `labfire_post_assets` publishes `assets/labfx/labfire-post.labfx` to `<build>/assets/labfx/`; LabGL's build publishes `fonts/` and `assets/labfx/modules/` into the same build root. `labgl_resolvePath("assets/labfire/...")`, `assets/labfx/labfire-post.labfx` and `fonts/CascadiaMono.ttf` then resolve from the build tree. Missing required assets fail at startup with exit code 1.

## Build

Requirements: macOS with Metal (tested on Apple M5 Max / macOS 27.4), Xcode command-line/Metal toolchain, and CMake.

```sh
cd ~/lab/LabFire
cmake -S . -B build-opt -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH="$HOME/lab/install"
cmake --build build-opt --target labfire_demo -j
./build-opt/labgodai/labfire_demo --help

# optional non-gating OpenGL debug/CPU-probe build (disabled by default)
cmake -S . -B build-opt -DLABFIRE_BUILD_OPENGL=ON -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH="$HOME/lab/install"
cmake --build build-opt --target labfire_demo_opengl -j

# full deterministic smoke suite (expensive; reserve for integration/final proof)
cmake --build build-opt --target labfire_smoke
# or: ./labgodai/labfire/smoke.sh
```

## Run and verify

```sh
# Interactive dragon scene (default high preset, HUD shown, panel closed)
./build-opt/labgodai/labfire_demo

# Deterministic still after 2 s of scripted fire
./build-opt/labgodai/labfire_demo --q=high --time=2 --autofire=0 --fire-for=2 \
  --still=/tmp/labfire.png

# Structured probe suite (exit 0/2)
./build-opt/labgodai/labfire_demo --probe --time=0

# Interactive profile line every 0.5 s for 1.2 s
./build-opt/labgodai/labfire_demo --q=low --profile=0.5 --quit-after=1.2
```

Current targeted baseline: Metal `--probe --time=0` reports `PROBE SUMMARY total=128 pass=120 fail=0 skip=8 exit=0`; GL (`labfire_demo_opengl`, when built with `LABFIRE_BUILD_OPENGL=ON`) reports `98/63/0/35`. See `labgodai/labfire/README.md` for the complete CLI, controls, tunables/default tables, module notes and known approximations. Acceptance/verification instructions live in `~/lab/crucible/LabFire/docs/verification-plan.md`; numeric results/evidence in `~/lab/crucible/LabFire/docs/verification-numeric.md` and `docs/evidence/numeric/`.

---

## License

LabGodai is MIT, Copyright (c) 2026 **Nick Porcino**.

## Provenance

```
IETF RFC-PENDING Provenance Boundary Header
┌──────────────────────────────────────────────────────────────────────────┐
│      ▓▓▓▒▒▒ PROVENANCE NODE GODAI // ZONE: HMN_REMIXABLE ▒▒▒▓▓▓          │
├──────────────────────────────────────────────────────────────────────────┤
│ SRC_AUTH : HMN                    │ SIG_STAT : UNSIGNED                  │
│ AUTH_ID  : NICK PORCINO           │ TYPE     : SOURCE CODE               │
│ INCEPT   : 2026-12-21             │ GEN_TOOL  : BYPASS // NONE           │
│ SRC_ROOT : $/                     │                                      │
├──────────────────────────────────────────────────────────────────────────┤
│ INDEX_ALLOW : YES                 │ CORP_TRAIN: NO                       │
│ DERIV_ALLOW : YES                 │ GOV_SPDX  : MIT                      │
└──────────────────────────────────────────────────────────────────────────┘

IETF RFC-PENDING Provenance Boundary Header
┌──────────────────────────────────────────────────────────────────────────┐
│      ▓▓▓▒▒▒ PROVENANCE NODE FIRE  // ZONE: ANY_REMIXABLE ▒▒▒▓▓▓          │
├──────────────────────────────────────────────────────────────────────────┤
│ SRC_AUTH : HMN/LLM                │ SIG_STAT : UNSIGNED                  │
│ AUTH_ID  : NICK PORCINO           │ TYPE     : SOURCE CODE/ART ASSETS    │
│ INCEPT   : 2026-12-21             │ GEN_TOOL : OPENWEIGHTS ASSISTANCE    │
│ PARENT_NODE : GODAI               │                                      │
│ SRC_ROOT : $/labgodai/labfire     │                                      │
├──────────────────────────────────────────────────────────────────────────┤
│ INDEX_ALLOW : YES                 │ CORP_TRAIN: NO                       │
│ DERIV_ALLOW : YES                 │ GOV_SPDX  : MIT                      │
└──────────────────────────────────────────────────────────────────────────┘
```

- **AnyFire** — MIT, Copyright (c) 2026 **Alan Araya**; copied runtime assets (32 files: 17 P0/P1 + 15 stretch, no third-party assets) live in `assets/labfire/` with verbatim `LICENSE`, `PROVENANCE.md` and `SHA256SUMS`. The port was written from the reference scripts/shaders/constants; Godot engine code and reference GDScript are not bundled.
- **LabAvatar UI kit** — adapted immediate-mode overlay, MIT, Copyright (c) 2026 **Nick Porcino** (attribution retained in `labgodai/labfire/ui/ui_kit.*` and `ui_sample.*`).
- **LabGL / LabFx / LabCamera** — showcase host, backends, canonical LabFx post processors, camera and font runtime; see LabGL's own documentation/licences.
- **Cascadia Mono** — SIL OFL, shipped by LabGL `fonts/` and resolved at runtime, not copied into `assets/labfire/`.
- **stb_image / RGFW** — vendored LabGL dependencies; see their upstream licences.

Full provenance, exclusions and redistribution requirements: `PROVENANCE.md`.

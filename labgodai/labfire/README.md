# LabFire — Project Dracarys ported to LabGL Metal

LabFire is the LabGL port of [AnyFire](https://github.com/alan-araya/AnyFire), MIT, Copyright (c) 2026 Alan Araya: a real-time 3D fire simulation with procedural dragon, burnable targets, GPU embers, volumetric raymarch, canonical LabFx post-processing, an informational HUD and a live tunables panel. 

The demo is **`labfire_demo`** (Metal, authored MSL compute/render shaders).

## Feature matrix and status

| Area | Status | Notes |
|---|---|---|
| P0 fluid/combustion solver | **Implemented** | MacCormack gas advection + sources/combustion, MAC velocity advection/forces/vorticity/confinement, Jacobi pressure/projection, optional colocada/faces paths; deterministic probe matrix potato→cataclismo. |
| P0 fire light | **Implemented** | Moon shadow raymarch, quarter-res gather/diffuse ×6, eighth-res far ×6, occupancy mask; `sim.light` + live `LIGHT` probes. |
| P0 volume + post | **Implemented** | Raymarch, temporal resolve, scene copy, chroma/streak/haze/soot composite, lens passes, canonical LabFx post chain (auto exposure, bloom, AgX/ACES), display-decode present. |
| P1 burnable targets | **Implemented** | `rocha`, `tora`, `escudo`, `boneco` (14 listed parts/wood+iron shields); JFA 64³ body field, 30 Hz heat/burn/melt/deform, part reports/events, `BonecoReceiver`, drips/pool, lazy cache, `T`/`R`/`Q`/`E` and scripted equivalents. |
| P1 embers | **Implemented** | GPU particle SSBO + compute step + instanced additive billboards; live `emitter_volume` 0.5..2.0; `--no-embers`; deterministic seed/probe hash. |
| P1 dragon + night world | **Implemented** | Procedural dragon geometry/animation/materials, mouth/jet tracking, breath envelope, impact/jet point lights + 3×2 point-shadow atlas, night sky/moon/studio/ground/ridge, 13 camera presets, orbit/cinematic camera. |
| P1 UI + controls | **Implemented** | HUD (stats/chips/target bar/legend/parts/done/boot), live tunables panel (5 sections/44 rows), PT/EN/ES language selector (`--lang=pt|en|es`), all required dragon keyboard/mouse controls, panel > chip > camera claims, focus-loss clearing, F11/`--fullscreen`, `--max-fps`, synthetic test seams. |
| Corridor + steel shields (stretch) | **Deferred** | No castle corridor geometry/tiled torches/free camera/steel mirror reflections in this build; `--cena=corredor` and corridor flags warn and are ignored (tracked in `p-labfire-stretch`). |
| Hardware ray tracing | **Not implemented** | `rt_strength=0`; `fire_rt_shadow` row is present/disabled; `--rt=0` accepted for parity; follow-up `t-fire-followup-labscene-rt`. |
| OpenGL backend (`labfire_demo_opengl`) | **Non-gating debug build** | Compiles/launches asset and CPU probes on macOS but GL 4.1 has no compute stage; renders the debug scene without the compute/volume/world path. Metal is the acceptance target. |
| Vulkan backend | **Not implemented** | LabGL Vulkan compute/3D-texture paths are stubs; not built/targeted by LabFire. |

### Known approximations and current residuals

- **No hardware RT**: no ray-traced fire shadows/reflections; volume and material shading use the reference non-RT fallback.
- **Reference visual parity is approximate**: Godot vs LabGL post/exposure, derivative bump, trilinear vs anisotropic filtering, embers billboard/pool look, HUD font (CascadiaMono display face, no Cinzel/Georgia serif), glow/melt-bar 32-slice approximation, `GPU Metal` name fallback, and drag/pool approximations are documented in the module docs under `~/lab/crucible/LabFire/docs/`.
- **Cataclismo shadow size**: config declares `shadow=8192`; `World` clamps the effective moon shadow target to 4096 on this LabGL path. The optional cataclismo world probe currently flags this mismatch (`t-fire-cataclismo-shadow-cap` follow-up).
- **Embers collision probe**: canonical P0 fire with rock at high t2/t12/inferno t2 reports transient deep rock-SDF particles (`embers.collision` `min_sd < -0.12`); particle update matches the reference spawn/collision path. Tracked as `t-fire-embers-collision-check` (no threshold was silently relaxed).
- **Deterministic readbacks**: synchronous readbacks happen only in `--probe`/`--still`/deterministic pre-roll; normal interactive frames keep `sync_readbacks=0`.
- **`--vsync`** is accepted/parsed as a no-op on the current RGFW/Metal host; **`--max-fps`** uses wall-clock pacing with ~1 ms sleep overshoot; **`--diag`** is parsed/stored (diagnostics are emitted by `--probe`/`--profile`).
- **`--hud=0`** hides the whole UI layer at startup (clean stills); interactive `H` restores the layer while preserving panel state. There are no text-entry widgets; hotkeys remain active while the panel is open.
- **Synthetic seams** (`LABFIRE_UI_TEST`, `LABFIRE_INPUT_TEST`) are honored only in `--still`/`--probe`; F11 is dry-run there to keep captures deterministic. No gamepad/touch input.
- **Localization** defaults to Portuguese (reference UI); the PT/EN/ES selector translates HUD/panel/part/target/done strings at draw time. Simulation/probe `PART`/`EVENTO` records and descriptor keys remain the reference Portuguese strings so numeric/reference evidence stays stable.

## Prerequisites and build

Requirements: macOS with Metal (tested on Apple M5 Max / macOS 27.4), Xcode command-line/Metal toolchain, CMake, and a configured LabGL dependency prefix (`~/lab/install` in the commands below). LabGL vendors RGFW/stb_image and ships the CascadiaMono font and LabFx/LabScene/LabCamera components; no reference Godot runtime is needed.

```sh
cd ~/lab/LabFire
cmake -S . -B build-opt -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH="$HOME/lab/install"
cmake --build build-opt --target labfire_demo -j
./build-opt/labgodai/labfire_demo --help
```

The OpenGL debug target is not built by default; configure with
`-DLABFIRE_BUILD_OPENGL=ON` only when you need `labfire_demo_opengl` for
asset/CPU-probe checks.

The project resolves LabText and LabCamera via `cmake/labtext.cmake` and `cmake/labcamera.cmake` (installed package, local `LABTEXT_SOURCE_DIR`/`LABCAMERA_SOURCE_DIR` checkout, or FetchContent), and LabGL from `LABGL_SOURCE_DIR` (default: sibling `../LabGL`), an installed `LabGLConfig.cmake` (`LABGL_DIR`), or FetchContent; LabGL supplies the showcase host, graphics/Metal libraries, LabFx runtime, fonts and canonical post-processor module.

- **Runtime assets**: copied reference assets live in this repo at `assets/labfire/` (32 files: 17 P0/P1 + 15 stretch, with `LICENSE`, `PROVENANCE.md`, `SHA256SUMS`). The `labfire_assets` target mirrors them to `<build>/assets/labfire`; `labgl_resolvePath("assets/labfire/...")` resolves them, and the font is `fonts/CascadiaMono.ttf` via `labgl_resolvePath("fonts/CascadiaMono.ttf")` (published into the build tree by the LabGL dependency). The demo-specific LabFx post bridge `assets/labfx/labfire-post.labfx` is published to `<build>/assets/labfx/labfire-post.labfx` alongside LabGL's canonical `assets/labfx/modules/post-processors.labfx`. Missing required assets fail at startup with exit 1; no reference tree is used at runtime.
- **Targets**: `labfire_demo` is the acceptance binary. `labfire_demo_opengl` is an optional debug/CPU-probe target, disabled by default via `-DLABFIRE_BUILD_OPENGL=OFF` (enable with `-DLABFIRE_BUILD_OPENGL=ON`); macOS GL 4.1 has no compute stage, so it is not functional for the simulation and is not acceptance-gated.
- **Exit codes**: `0` success / `--help` / passing probes, `1` init/asset/shader/write/parse failure, `2` hard `--probe` failure. Interactive `Esc` closes cleanly.

### Run

```sh
# Interactive dragon scene (default high preset, HUD shown, panel closed)
./build-opt/labgodai/labfire_demo

# Deterministic still after 2 s of scripted fire (pre-roll, no wall clock)
./build-opt/labgodai/labfire_demo --q=high --time=2 --autofire=0 --fire-for=2 \
  --still=/tmp/labfire.png

# Structured probe suite (exit 0/2)
./build-opt/labgodai/labfire_demo --probe --time=0

# Interactive profile line every 0.5 s for 1.2 s
./build-opt/labgodai/labfire_demo --q=low --profile=0.5 --quit-after=1.2

# Isolated validation raymarch PNG (single box, no scene/UI)
./build-opt/labgodai/labfire_demo --q=low --time=1 --autofire=0 --fire-for=1 \
  --sim-view=/tmp/labfire_simview.png

# Full smoke suite (builds, assets, config/probes, stills, UI, targets, scene, input)
cmake --build build-opt --target labfire_smoke
# or: ./labgodai/labfire/smoke.sh
```

## Controls reference (implemented dragon scene)

All pointer/keyboard events route through `App::handleEvent` with claim priority **tunables panel > HUD preset chip > scene/camera**. One-shot hotkeys ignore key repeat; held keys are cleared on focus loss together with active pointer/UI/camera drags and pending target actions.

| Input | Action |
|---|---|
| **Space** (hold) | Hold to breathe fire; release stops. Space overrides `--autofire` while held and returns to the scripted schedule on release. |
| **Left drag on scene** | Orbit camera (damped; height = full turn). |
| **Right or middle drag** | Pan camera target (target y clamped ≥ 0.2). |
| **Mouse wheel** | Zoom camera (0.92 step, distance 3..46) when over scene; scrolls the tunables panel when over the panel. |
| **T** | Switch to next target: `rocha → tora → escudo → boneco → rocha` (cached target states preserved). `--alvo=<key>` sets the initial target. |
| **Q** / **E** (hold) | Rotate the active rotatable target (`boneco`) at −90°/s / +90°/s; other targets ignore rotation. `--giro=<deg>` initial yaw, `--giro-vel=<deg/s>` auto-spin. |
| **R** | Reset active target cold (clears heat/burn/melt/events/pool/scorch; rock rebuilds with seed +11.31; yaw is kept). |
| **L** | Toggle studio key light (`--studio` starts on). |
| **C** | Toggle cinematic camera; manual camera input interrupts and preserves the current pose. |
| **G** | Toggle tunables panel (only while the UI layer is visible; after `--hud=0`, press `H` first). |
| **H** | Toggle HUD chrome only (panel is independent); after interactive `--hud=0`, restores the UI layer. |
| **F11** | Toggle fullscreen/windowed via RGFW (`--fullscreen` starts fullscreen). |
| **Esc** | Close the app (host exit key and explicit `s.stop`). |
| **HUD preset chips** | Click a quality chip (`potato`…`cataclismo`) to rebuild the scene cold at t=0 for that preset; panel open/fold/scroll state and HUD layer visibility survive. |
| **Panel** | Click headers (`[+]`/`[-]`) to fold/unfold, drag slider rows (value updates live, clamps to range), wheel to scroll; disabled RT row is inert. |
| **Language selector** | Click **PT**, **EN** or **ES** at the top-left (beside the subtitle) to switch all HUD/panel display text immediately; default is PT (`--lang=pt\|en\|es` also sets it at startup). Reference/probe data strings stay Portuguese internally. |
| **`--autofire` / `--fire-for`** | Scripted firing schedule on sim clock during pre-roll/still/probe, wall clock in interactive mode. |
| **`--next-after=<s>` / `--reset-after=<s>`** | One-shot target switch/reset on simulation time during pre-roll. |

Not implemented (stretch): `Tab` scene switch, WASD/arrows corridor movement, corridor `Q`/`E` vertical, Shift/Ctrl speed, hold-mouse look, wheel speed, `--passeio`, `--cena=corredor` (warns/ignored), steel-shield controls. `--cena=dragao` is accepted.

### Test seams (deterministic modes only)

- `LABFIRE_UI_TEST=unfold=<idx>[,unfold=<idx>...][,scroll=<px>][,active=<sec>:<row>]` sets panel view state in `--still`/`--probe` only; unknown tokens warn and are ignored.
- `LABFIRE_INPUT_TEST` carries a `;`/newline-separated synthetic event script (`key:<name>:down|up|repeat|tap`, `mouse:<left|middle|right>:down|up|tap`, `move:<winX>:<winY>`, `wheel:<dx>:<dy>`, `enter`, `leave`, `focuslost`, `frame`), honored only in `--still`/`--probe` and dispatched through the real `App::handleEvent`. F11 is a dry-run there; coordinates are window points converted through the actual DPI path. Both seams are ignored in interactive runs.

## CLI reference (implemented flags)

`--key=value` is canonical; bare boolean flags mean true. Precedence: built-in defaults → preset (`--q`) → solver overrides → `--set` → `--look` → lens/color → scene/target/camera/UI flags → runtime panel edits. Invalid values warn and retain the default/previous valid value; unknown flags warn once and are ignored.

| Flag | Values/default | Effect |
|---|---|---|
| `--q=<preset>` | `potato\|low\|medium\|high\|ultra\|inferno\|cataclismo`; default `high` | Select quality preset (grid, steps, Jacobi, MacCormack, embers, shadow, render scale/max width). |
| `--steps=<n>` | int ≥ 4; default preset steps | Raymarch step-count override. |
| `--jacobi=<n>` | even int ≥ 2; default preset | Pressure Jacobi iteration override. |
| `--maccormack=0\|1` | `1` default | Enable/disable gas MacCormack correction (`0` forces plain semi-Lagrangian advection). |
| `--solver=mac\|colocada` | `mac` default | Velocity grid solver; `colocada` is optional/non-gating. |
| `--gasvel=faces\|centro` | `centro` default | MAC gas velocity source. |
| `--set=k=v,...` | solver/body/noise keys; repeatable/comma-separated | Set live `SimParams`/body/noise values before first frame (`emitter_volume` also accepted; values not clamped by `--set`). |
| `--look=k=v,...` | 12 gas-look keys; repeatable/comma-separated | Set `LookParams` before first frame. |
| `--post=k=v,...` | `haze`, `vignette`, `grain` | Set post/composite parameters. |
| `--lens=0\|1` | `1` default | `0` zeros chroma/streak/soot_tint/phase_g; `1` keeps defaults/look values. |
| `--tonemap=agx\|aces` | `agx` default | Select tonemap curve; also resets tonemap exposure to curve default. |
| `--auto-exposure=<0..1>` | `1.0` | Auto-exposure adaptation strength (clamped 0..1). |
| `--agx-exposure=<f>` / `--agx-contrast=<f>` | `0.5` / `1.45` | AgX exposure/contrast parameters. |
| `--gi=<f>` | `2.2` | Fire GI gain for materials. |
| `--rt=0` | accepted parity flag | Ray tracing is always off (`rt_strength=0`). |
| `--time=<sec>` | float ≥ 0; default `0` | Deterministic fixed-step pre-roll (`llround(sec*60)` steps) before first frame/probe/still. |
| `--still=<path>` (alias `--shot=<path>`) | PNG path | Render one deterministic frame after pre-roll, write PNG, print `SHOT`, exit. |
| `--sim-view=<path>` | PNG path | Validation-only single-box simulation raymarch render, exit. |
| `--probe` | bool | Run structured probe suite after init/pre-roll; exit 0 pass / 2 hard failure. |
| `--profile[=<sec>]` | default `1` s when bare | Print periodic `PERF` lines (fps/sim/stage timings/`sync_readbacks`). |
| `--quit-after=<sec>` | float; default off | Stop interactive loop after wall seconds from first frame. |
| `--eventos` | bool | Print deterministic `EVENTO <sim_t> <text>` target events. |
| `--window=<WxH>` | default `1600x900` | Initial logical window size (framebuffer follows DPI). |
| `--diag` | bool | Parsed/stored diagnostic toggle (probes/`--profile` emit the diagnostics). |
| `--cam=<name>` | `front\|side\|rock\|alvo\|atras\|perfil\|boneco\|top\|ref\|behind\|dragon\|head\|cinema` | Place dragon/orbit camera preset. |
| `--alvo=<key>` | `rocha\|tora\|escudo\|boneco`; default `rocha` | Initial burnable target. |
| `--giro=<deg>` / `--giro-vel=<deg/s>` | default `0` / `0` | Initial target yaw and automatic spin rate. |
| `--next-after=<s>` / `--reset-after=<s>` | non-negative seconds; default off | One-shot switch/reset on the simulation clock (ignored with `--no-rock`). |
| `--autofire=<sec>` / `--fire-for=<sec>` | default off / hold when autofire set | Scripted fire schedule (sim time during pre-roll/still/probe, wall time interactive). |
| `--lang=pt\|en\|es` | `pt` default | Initial UI display language (also switchable in the HUD language selector). |
| `--studio` | bool | Start with studio key light enabled. |
| `--panel` | bool | Open tunables panel at startup (unless `--hud=0`). |
| `--hud=0\|1` | shown by default | `--hud=0` starts the whole UI layer hidden (HUD + panel; clean stills). |
| `--fullscreen` | bool | Start fullscreen; `F11` toggles at runtime. |
| `--max-fps=<n>` | int ≥ 0; default off | Interactive frame pacing cap (`0` = off); deterministic still/probe frames never sleep. |
| `--vsync=<0..3>` | parsed/accepted | No behavioral effect on current LabGL Metal/RGFW host (no swap-interval hook). |
| `--impact-light=<f>` | override energy | Override impact light energy for scene/probe comparison. |
| `--switch-to=<preset>` / `--switch-after=<sec>` | interactive only | One-shot runtime preset rebuild at wall time (same path as HUD chip clicks; ignored in still/probe). |
| `--cena=dragao\|corredor` | default `dragao` | `dragao` accepted; `corredor` warns and is ignored (stretch). |
| `--no-dragon` / `--no-rock` / `--no-embers` / `--no-volume` / `--no-sim` | isolation bools | Suppress that module's init/draw/pass without invalidating others. |
| `--help`, `-h` | — | Print usage and exit 0 without creating a window. |

**Recognized deferred flags** (one warning `unsupported option --… (ignored)`, no effect): `--shot-after`, `--shot-times`, `--quit-after-shot`, `--window-after`, `--cena-after`, `--passeio`, `--tochas`, `--luz`, `--luz-segue`, `--nevoa`, `--ssao`, `--ssil`, `--ssr`, `--sondas`, `--sonda-sempre`, `--escudos`, `--escudo`, `--reflexo`, `--reflexo-passos`. Unknown flags also warn once and are ignored.

## Tunables panel guide and defaults

Open with `G` or start open with `--panel`; the right-anchored panel is `348×640` logical px at 1600×900 (title **Ajustes do fogo** in PT/ES, **Fire settings** in EN). The HUD language selector (`PT`/`EN`/`ES`, top-left) or `--lang=` switches panel section/row labels live while keeping the same live values and reference descriptor keys. Sections start folded; click a `[+]`/`[-]` header to fold/unfold, drag a slider row to update the live store immediately (clamped to its range; drag continues outside the row), wheel over the panel to scroll (~40 logical px/notch), and use the scrollbar when content overflows. Labels use ellipsis when too long. `--hud=0` hides the entire layer and preserves panel open/fold/scroll state; interactive `H` toggles chrome only and `G` toggles the panel. `LABFIRE_UI_TEST=...` applies deterministic view state only in `--still`/`--probe`.

Values are read from the live `Config` stores every frame and formatted like the reference (`span ≤ 0.5 → 3 decimals`, `≤ 20 → 2 decimals`, else `1 decimal`). `--set`/`--look`/`--post`/`--tonemap`/`--gi`/`--auto-exposure` initialise the same stores; preset chips switch resets values to the new preset + CLI overrides while preserving panel state. `fire_rt_shadow` is disabled/dimmed and inert (no hardware RT). The **Fluido** defaults below are the base table; with the default MAC solver, `expansion=0.8`, `turbulence=38`, `confine=18` are applied at init.

| Section | Rows | Keys (default / range; labels are Portuguese as in the reference panel) |
|---|---:|---|
| **Fluido** | 19 | `jet_speed` 34 (5..70) `velocidade do jato`; `jet_r0` 0.4 (0.1..1) `raio na boca`; `jet_r1` 1.05 (0.3..2.5) `raio no alvo`; `fuel_rich` 0.7 (0.1..1.5) `combustível do sopro`; `burn_rate` 2.2 (0.3..8) `taxa de queima`; `heat` 0.9 (0.2..3) `calor liberado`; `expansion` 1.6 (0..6) `expansão do gás`; `cool` 1.6 (0.1..5) `resfriamento`; `soot_yield` 1.5 (0..5) `fumaça do fogo`; `soot_fade` 0.42 (0..2) `dissipação da fumaça`; `buoyancy` 3.4 (0..12) `empuxo`; `wind` 4 (0..20) `vento`; `push` 4 (0..20) `empurrão pós-impacto`; `confine` 26/18 (0..80) `redemoinhos`; `turbulence` 55/38 (0..150) `turbulência`; `subgrid` 8 (0..20) `rasgo fino`; `viscosity` 0.03 (0..0.3) `viscosidade`; `wrap` 22 (0..60) `abraço na pedra`; `mouth_smoke_gain` 1 (0..4) `fumaça na boca ao parar` |
| **Aparência do gás** | 12 | `emit_gain` 2.2 (0..10) `brilho da chama`; `flame_body` 4.5 (0..12) `corpo da chama`; `front_boost` 0.12 (0..1) `frente de chama`; `thickness` 0.9 (0..4) `espessura da fumaça`; `edge` 0.35 (0.02..2) `borda da fumaça`; `smoke_albedo` 0.34 (0..1) `claridade da fumaça`; `relief` 0.7 (0..1) `relevo das dobras`; `fire_on_smoke` 2 (0..6) `fogo na fumaça (perto)`; `far_on_smoke` 1.5 (0..6) `fogo na fumaça (longe)`; `moon_on_smoke` 0.5 (0..3) `luar na fumaça`; `hold_hue` 0.2 (0..1) `teto de brilho`; `history` 0.55 (0..0.9) `filtro temporal` |
| **Brasas** | 1 | `emitter_volume` 1.05 (0.5..2.0) `volume dos emissores` |
| **Lente e cor** | 6 | `chroma` 0.008 (0..0.06) `aberração cromática`; `streak` 0.035 (0..0.4) `risco anamórfico`; `soot_tint` 1.0 (0..2) `cor da fuligem no fundo`; `phase_g` 0.35 (0..0.8) `espalhamento da fumaça`; `tonemap` 1 (0..1) `tone mapping (0 ACES · 1 AgX)`; `auto_exposure` 1 (0..1) `exposição automática` |
| **Cena** | 6 | `gi` 2.2 (0..8) `luz do fogo na cena`; `fire_rt_shadow` 0 (0..1, disabled) `sombra do fogo (ray tracing)`; `exposure` 0.54 (0.2..3) `exposição` (AgX; ACES default 0.90); `haze` 0.012 (0..0.05) `miragem de calor`; `bloom` 0.32 (0..2) `bloom`; `bloom_threshold` 1.1 (0..3) `bloom limiar` |

## Verification and evidence

Canonical probe/capture/perf acceptance instructions are in `~/lab/crucible/LabFire/docs/verification-plan.md`. Reports and artifacts:

- **`docs/verification-numeric.md`** (complete) and **`docs/evidence/numeric/`**: numeric verification report, actual-vs-expected tables, commands (`sh docs/evidence/numeric/run_numeric.sh`, `python3 docs/evidence/numeric/analyze_numeric.py`) and per-probe logs (solver/light/burnables/embers/determinism; open follow-ups `t-fire-embers-collision-check`, `t-fire-cataclismo-shadow-cap`).
- **`docs/verification-captures.md`** + **`docs/captures/`**: deterministic capture matrix and visual checklist report (owned by pending `t-fire-verify-captures`; `docs/captures/validation/` currently holds the simulator preview captures, and the full matrix lands in `docs/captures/`).
- **`docs/verification-perf.md`**: workload/profile/soak/stage timing report (owned by pending `t-fire-verify-perf`; raw `PERF` logs under `docs/evidence/*/`).
- **`docs/verification-integration.md`**: final clean-build/smoke/integration evidence (owned by pending `t-fire-integration`).
- Per-subsystem documents/evidence: `docs/{dragon,world-night,scene-dragon,burnable-mesh,burnable-physics,burnable-look,targets,embers,volume-march,volume-composite,scene-pipeline,hud,tunables,input-camera,ui-kit,config,noise-lut,gpu-layer}.md` with raw logs/captures under `docs/evidence/`.

Quick verification commands:

```sh
cd ~/lab/LabFire
./labgodai/labfire/smoke.sh                       # full deterministic smoke suite
./build-opt/labgodai/labfire_demo --probe --time=0
MTL_DEBUG_LAYER=1 ./build-opt/labgodai/labfire_demo --probe --time=0
./build-opt/labgodai/labfire_demo --q=low --time=2 --autofire=0 --fire-for=2 \
  --still=/tmp/a.png
./build-opt/labgodai/labfire_demo --q=low --time=2 --autofire=0 --fire-for=2 \
  --still=/tmp/b.png
python3 labgodai/labfire/image_compare.py /tmp/a.png /tmp/b.png
./build-opt/labgodai/labfire_demo --q=low --profile=0.5 --quit-after=1.6
# numeric suite (7.5 min incl. cataclismo + inferno smoke):
sh ~/lab/crucible/LabFire/docs/evidence/numeric/run_numeric.sh
```

`--probe` currently reports 128 checks on Metal high (`pass=120 fail=0 skip=8` at `--time=0`) and 98 checks on GL (CPU checks pass; no-compute stages skip); some active-fire/target probes require the corresponding non-`--no-*` module. `image_compare.py` tolerance for stills is PSNR ≥ 48 dB, ≤ 1% differing pixels, max channel diff ≤ 128; probes/state records are exact.

## Architecture and provenance

Module map, pass order, texture/field list, shared parameter blocks, frame order, resource lifetime and backend notes live in `~/lab/crucible/LabFire/docs/architecture.md` (also summarized in the module notes below). Licensing/attribution and asset exclusions are in `~/lab/crucible/LabFire/docs/provenance.md` and `assets/labfire/{LICENSE,PROVENANCE.md,SHA256SUMS}`:

- **Project Dracarys / reference**: MIT, Copyright (c) 2026 Alan Araya; reference project path `~/lab/crucible/LabFire/reference/game.godot-fire-simulation`; verbatim licence copied to `assets/labfire/LICENSE`. Reference scripts/docs/Godot engine are not bundled in the demo.
- **Copied runtime assets**: 32 files / 93,860,117 bytes (17 P0/P1 + 15 stretch), all authored/generated for Project Dracarys and MIT (textures generated by author/Codex; GLBs/textures procedurally generated per `ASSETS_LICENSES.md`); no third-party assets. 57 reference files excluded (`.blend`, previews, `ref/` inputs, loose duplicate embedded `tocha_mesh_*` PNGs, `.res`/`.tres`/`.import`/`.uid` metadata). SHA-256 list in `SHA256SUMS`; origins in `assets/labfire/PROVENANCE.md`.
- **LabAvatar UI kit**: adapted in `ui/ui_kit.{h,cpp}` and `ui/ui_sample.{h,cpp}` from LabAvatar `examples/ui_kit.*`, MIT, Copyright (c) 2026 Nick Porcino (retained in source headers).
- **LabGL/third-party**: CascadiaMono font (SIL OFL) is shipped by LabGL under `fonts/` and resolved at runtime, not copied into `assets/labfire/`; stb_image and RGFW are vendored by LabGL; LabFx/LabScene/LabCamera/labgl_assets are LabGL components. No reference system fonts are redistributed.

## Module notes (implementation details)

## Noise volume + blackbody LUT (`noise_lut.h/.cpp`)

Startup deterministic assets generated through `GpuContext`: 64³ RGBA8 periodic
noise (Mulberry32(1337) 64 Kolmogorov + 40 fBm waves in a 3344-byte
`WavesBlock`, raw RGBA32F compute pass, CPU max readback, normalized RGBA8
pass, linear-repeat sampler) and a 256×1×1 RGBA16F blackbody LUT (Planck ×
CIE 1931 Wyman fit, linear sRGB, Draper shaping, packed-half raw
`glTexSubImage3D`, linear-clamp sampler). `--probe` emits `DATA noise_hash=...`,
`DATA lut_hash=...`, checks `data.noise`/`data.lut`/`data.bind_smoke`, and
`data.timing` under `--profile`; `--probe --time=0` currently reports
`noise_hash=9a7ed683a4f0ed79` and `lut_hash=9117068ea563d97a` (repeat-identical;
Metal validation clean). Notes, hash definitions and the verification-plan
sample-value discrepancy: `~/lab/crucible/LabFire/docs/noise-lut.md`.

## Configuration / presets / clock (`config.h/.cpp`)

`Config`/`Options` is the single source of truth for world constants, the seven
quality presets (`potato..cataclismo`, default `high`), tunables descriptors
(Fluido 19, Aparência do gás 12, Brasas 1, Lente e cor 6, Cena 6), live stores
(`SimParams`, `LookParams`, `LensParams`, `PostParams`, `EnvParams`), the
structured CLI parser/precedence (required P0/P1 flags, optional solver/look
overrides, validation warnings), the validated runtime preset switch
`Config::selectPreset`, and `FixedStepClock` (wall dt clamp 0.1 s, 3-dt
accumulator cap, 1–2 steps/frame, 1/60 step). `--probe` prints the authoritative
`CONFIG preset=... grid=... cells=... steps=... jacobi=... mac=... solver=...
embers=... shadow=... tonemap=... gi=...` line and `config.*` unit checks.
Full tables, precedence, deviations and evidence: `~/lab/crucible/LabFire/docs/config.md`.

## UI kit and sample screen (`ui/`)

`ui/ui_kit.{h,cpp}` is LabFire's adaptation of LabAvatar's MIT `ui_kit`
(attribution in source/docs): logical 1600×900 top-left stage, CascadiaMono
Slug text warmed from `fonts/CascadiaMono.ttf`, rounded/rect/circle/line
primitives, clipping via scissor, slider rows/buttons/chips/checkboxes,
section headers, scroll helpers, claim priority and pointer/key state.
`ui/ui_sample.{h,cpp}` is the deterministic sample/test screen used to prove
text, scaling, clipping, hit/drag and the test-only
`LABFIRE_UI_TEST=unfold=...,scroll=...,active=s:r` seam with `--still`/`--probe`
(ignored in interactive runs; no product CLI flag). `App` now uses the real
`ui/hud.{h,cpp}` + `ui/tunables.{h,cpp}`; `SampleUi` remains only as kit
regression fixtures (`ui.sample_*` checks). `--probe` adds `ui.metrics`,
`ui.slider`, `ui.widgets`, `ui.view_state`, `ui.input`, `ui.claims`,
`ui.sample_layout`, `ui.sample_panel`, `ui.sample_drag`, and `ui.font` checks
(font missing becomes a `PROBE SKIP` while shapes/sliders still render). Full
notes and event contract: `~/lab/crucible/LabFire/docs/ui-kit.md`.

## Informational HUD (`ui/hud.h/.cpp`)

`ui/hud.{h,cpp}` ports `scripts/ui/hud.gd` using `ui_kit`: tracked title +
subtitle, right-aligned stats (`%d fps · sim %d Hz · grade %dx%dx%d · %.1fM
voxels`), `GPU Metal`, seven flat clickable quality preset chips (active
EMBER + underline; click emits `HudActions.presetRequested`), bottom-center
target bar (name, peak °C · remaining %, 3-stop melt gradient), dragon
shortcut legend (10 entries, Space chip highlighted while firing, drops `C`
then `L` on narrow logical widths), left-middle per-part heat card for the
dummy (14 colored rows, header `CALOR POR PARTE` / `FOGO NA PELE`, fire °C or
`·`), centred done banner (`done_message` + `R recomeça · T troca o alvo`,
fade 1.2/0.3 s; deterministic alpha in still/probe) and the interactive boot
overlay (`#050608`, 0.9 s fade, skipped in `--still`/`--probe`/`--hud=0`).
`HudState` (docs/ui-design §6.1) is filled each frame by App from Config,
`Targets::hudState()`, firing state and measured fps/sim rate (fixed 60/60 in
deterministic captures). Preset chip clicks and `--switch-to=<preset>
--switch-after=<s>` (interactive wall clock) drive the same pending preset
rebuild next frame start: `Config::selectPreset`, panel rebind preserving
open/fold/scroll, teardown/reinit of sim/volume/targets/body kernels/embers,
clock/breath/camera/post-timeline reset and HUD refresh (cold t=0; no sync
readbacks). `G` toggles the panel, `H` toggles HUD chrome only (panel
independent), `--hud=0` hides the entire layer (clean stills identical with
`--panel`), `--panel` opens the panel with HUD shown. `--probe` adds
`hud.chips/layers/layout/parts/format/claims` and actual-state `ui.hud`;
details, captures and residuals (GPU name fallback `Metal`, glow
approximations, rebuild semantics): `~/lab/crucible/LabFire/docs/hud.md`;
evidence `docs/evidence/hud/`.

## Live tunables panel (`ui/tunables.h/.cpp`)

`ui/tunables.{h,cpp}` ports `scripts/ui/tunables_panel.gd` +
`fire_app.gd::_build_panel`: `TunableItem{key,label,lo,hi,getter,setter,
enabled}` / `TunableSection` / `TunablesModel` descriptors bound to the live
`Config` stores (`Config::getTunable/setTunable`), and `TunablesPanel`
(geometry 348 wide right-anchored, title `Ajustes do fogo`, foldable headers,
clipped 590 px content viewport, ~40 px wheel scroll, slider click-drag,
disabled dimmed RT row, hover/active highlights, scrollbar). Dragon sections:
`Fluido` 19, `Aparência do gás` 12, `Brasas` 1 (`emitter_volume`), `Lente e
cor` 6 (incl. tone-mapping 0 ACES/1 AgX + auto exposure), `Cena` 6
(`gi`, disabled `fire_rt_shadow`, `exposure` inverse-scaled, `haze`, `bloom`,
`bloom_threshold`); scene hooks can append descriptor/custom sections
(corridor `Tochas` is stretch-only). Values are read live each frame via
getters and formatted like the reference (`span<=0.5 → %.3f`, `<=20 → %.2f`,
else `%.1f`), so `--set`/`--look`/`--tonemap`/`--gi` and panel edits stay in
sync and take effect next step/frame. Panel state (`visible`, `scroll_y`,
active slider, hover, drag capture, folds) survives descriptor rebinds/preset
rebuilds (`Config::selectPreset`); `--panel` opens, `G` toggles, `--hud=0`
hides the entire layer (panel included, identical to clean capture) while
preserving panel state; `H` toggles chrome only (panel independent; after
interactive `--hud=0`, `H` restores the layer). `LABFIRE_UI_TEST=unfold=...,
scroll=...,active=s:r` applies to the panel in `--still`/`--probe` only.
`App` routes panel pointer/wheel before HUD preset-chip claims
(`t-fire-hud`)/scene hooks and clears drags on focus loss. `--probe` adds `tunables.model/panel/drag/seam/state`
(CPU self-tests; also on GL) and `ui.tunables` (actual App instance vs
`--panel`/`--hud`/seam). Details, mappings/omissions and captures:
`~/lab/crucible/LabFire/docs/tunables.md`; evidence
`docs/evidence/tunables/`.

## GPU helper layer (`gpu.h/.cpp`)

`GpuContext` wraps the public LabGL compute/texture/buffer APIs with authored
MSL kernels, vec4 parameter blocks (`SimBlock`/`VolumeBlock`/`InstancesBlock`/
`BodyBlock`/`WavesBlock` = 272/208/1040/1728/3344 bytes), 3D fields via
`lglCreateTexture3D`, compute clear, ping-pong pairs, managed buffers,
async/sync readback rings, explicit per-dispatch bindings (`Pass`) with
missing-binding/size diagnostics, pass timing labels and deterministic
disposal (kernels -> readbacks -> buffers -> textures).

`--probe` emits `DATA block_sizes ...` and GPU self-test checks
(`gpu.fields`, `gpu.formats`, `gpu.bindings`, `gpu.readback`,
`gpu.pingpong`, `gpu.compile_diag`, `gpu.teardown`). On the macOS OpenGL
variant the compute stage is unavailable, so `gpu.selftest` is a `PROBE SKIP`
rather than a failure. Full backend assumptions/limits are in
`~/lab/crucible/LabFire/docs/gpu-layer.md`.

## Scene pipeline (`scene_target.h/.cpp`)

Offscreen drawable-sized scene target: linear RGBA16F HDR color + sampleable
depth texture (`GL_DEPTH_COMPONENT24` → Metal Depth32Float), rebuilt on
resize with a generation counter. `OrbitCamera` wraps `LabCamera` with the
reference spawn/default target, 13 dragon `--cam` presets and deterministic
cinema path, exposing view/projection plus ray reconstruction inputs (`eye`,
right/up/forward, tan half-FOV tangents, near/far) for the volume pass.
`SceneRenderer::renderSceneWithExtras` renders the Metal night world, sky,
ground/ridge, dragon, active burnable target, lava pool/drips and embers (with
moon and impact point-shadow passes) into the target; on GL/no-world it falls
back to the forward metallic-roughness debug scene (`scene_forward.msl`, GGX +
Schlick, two directional lights + hemisphere ambient). `scene_present.msl`
displays the final image; when post is available `PostChain` feeds
`presentDisplayTexture` for the display-decoded tonemap output. `--probe` adds
`scene.camera`, `scene.shader`, `scene.target`, `scene.depth`,
`scene.depth_readback` (Metal), `scene.present` and `scene.main` checks.
Full conventions, evidence hashes and residuals:
`~/lab/crucible/LabFire/docs/scene-pipeline.md`.

## Volume raymarch (`volume.h/.cpp`)

Ported `volume_march`, `volume_resolve`, `volume_scene_copy`,
`lens_bright`/`lens_blur` and the full `volume_composite` (heat haze, soot
transmission, chroma, streak, vignette, grain) driven from the scene HDR
color/depth target into the HDR composite texture consumed by `PostChain`.
Reduced target sizing follows the contract `scale`/`max_width` rule; temporal
history ping-pongs by frame parity with 3×3 neighborhood clamping and resets on
rebuild/camera revision; the 65-vec4 instances block supports the single-box
identity default and up to 16 rigid instances. `--no-volume`, `--steps`,
`--look` and `--no-sim` behave cleanly; `--probe` adds `volume.targets`,
`volume.instances`, `volume.march`, `volume.resolve`, `volume.preview`,
`volume.copy` and `volume.resolve.unit`. Full pass details, captures and
residuals: `~/lab/crucible/LabFire/docs/volume-march.md` and
`~/lab/crucible/LabFire/docs/volume-composite.md`.

## Volume composite + canonical post chain (`post.h/.cpp`)

`volume_composite.msl` ports the reference HDR composite (heat-haze
refraction, soot transmission, chroma, anamorphic streak, vignette, grain)
and `lens_bright`/`lens_blur` (quarter-res bright extraction + four
horizontal blur passes with steps 1/3/9/27, streak ends at index 0).
`assets/labfx/labfire-post.labfx` bridges the LabFire HDR composite texture
into the canonical `post-processors.labfx` module (auto exposure, 3-level
bloom, compose, AgX/ACES tonemap) via a host sampler uniform; the final
`post_output.tonemap` is presented to the sRGB root through a display-decode
present mode. `frameIndex=0` primes the latency-2 exposure ring
deterministically for stills/probes. `--lens=0`, `--tonemap`, `--auto-exposure`,
`--agx-exposure`, `--agx-contrast`, `--look` and `--post=haze=..,vignette=..,grain=..`
drive the chain; `--probe` adds `post.chain`. Details, captures and residuals:
`~/lab/crucible/LabFire/docs/volume-composite.md`.

## Burnable geometry + body distance field (`burnable.h/.cpp`)

CPU preprocessing ports `burnable.gd`: GLB targets (`tora`, `escudo`,
`tocha_ponta`) load through `Assets::loadRig`; procedural rock (`DETAIL=44`,
20,252 verts, exact FastNoiseLite Perlin port) and boneco (18 generated
meshes, 14 listed parts + root slot, wood/iron shield labels/materials) are
built in C++. Seam vertices weld per part at 0.5 mm; render/sim buffers,
jitter/part encoding (`part*2+jitter`), adjacency rings (10 neighbours + count
+ contact partner) and `CONTACT_DIST=0.035` contact pairs are built, plus
pose/front/obstacle/extent/rotatable volume bounds. GPU kernels `body_seed`
(clear/positions+seed), `body_jfa` (`STEP=32,16,8,4,2,1,1`), `body_resolve`
(64³ `RGBA16F` signed distance -> `sim.bodyTex()`) and `body_pose` share
`BodyKernels` and `BodyBlock` (108 vec4 = 1728 B); `body_rt` is an explicit
fallback (no ray path). `--probe` adds `body.mesh.{rock,tora,escudo,boneco,tocha}`,
`body.contract`, and active `body.resources/pose/field/refresh/rotate`
(`body.rotate` only for rotatable boneco; `--giro=90` initial yaw verified).
The field/physics/look/target stages are implemented downstream (see following
sections); `body_rt` remains an explicit no-ray fallback. Details, baseline
hashes, evidence and residuals: `~/lab/crucible/LabFire/docs/burnable-mesh.md`.

## Burnable physics: heat/burn/melt, parts, events, drips/pool (`burnable.h/.cpp`)

`body_heat.msl`, `body_step.msl` (conduction, contact, jet/gas heating,
ignition/burn/erode, cooling, melt/finish), `body_finalize.msl` (state copy +
deformed normals + base-normal variant), `body_parts.msl` (per-part
reductions + parts_tex) and `body_stats.msl` (64 partials/hot-drip vertex)
are shared in `BodyKernels`. App updates active selected targets at 30 Hz
(`sim.frame % 2 == 0`) before `sim.step` with `dt=2*SIM_DT`, volume JFA
every third body tick, `BodyParams` state (`wrap`, `finish`, `done`, `tick`,
mats), SimBody/obstacle overrides (`SimBodyState` + rock center/radius/smoke),
deterministic prefetch/sync readbacks in pre-roll and non-blocking async
polling in interactive frames (`sync_readbacks=0`). Part reports/events
(`--eventos` deterministic `EVENTO <sim_t> <text>` lines), 220 CPU drips,
ground pool, `resetAll` (rock seed +11.31, cold state) and `setYaw` rotation
are exposed; `--probe` emits `BODY`/`PART` records and adds
`body.startup/state/heat/pool/...`, `body.reset`; `body.heat` uses active
fire time and boneco part/event criteria. Details, timelines/events evidence
and residuals: `~/lab/crucible/LabFire/docs/burnable-physics.md`.

## Burnable looks: deformation, modes 0–3, lava pool/drips (`burnable_look.h/.cpp`)

`burnable_look.h/.cpp` + embedded `shaders/burnable.msl`, `lava_pool.msl` and
`burnable_drip.msl` port `burnable.gdshader`/`inc/burnable_deform.gdshaderinc`/
`surface.gdshaderinc`/`fire_gi.gdshaderinc` and `lava_pool.gdshader`. The
scene pass receives `SceneExtras` (body/sim/noise/assets/simTime) through
`SceneRenderer::renderSceneWithExtras`, draws the Metal night/world path when
available (debug fallback only on GL/no-world), and draws the body with raw
`ImmVertex` buffers (rest
position/normal, surface UV, part code + UV2 in `color`), vertex-stage
deformation from the GPU state/normal/parts textures, look modes 0 stone
(triplanar + bump + lava cracks), 1 wood (Voronoi char cells + ember cracks,
ash), 2 iron (paint loss, oxide temper ramp, molten glow), 3 dummy (per-part
tint/heat colours), fire GI from the light fields/blackbody LUT, plus the
alpha-blended lava pool quad and 8×5 unit-sphere drip instances. The Metal
alien pipeline binds sampler uniforms on the vertex stage too
(`src/backend/metal/metal_pipeline.mm`). `--probe` adds `look.material`
(shader/surface/vertex/index/material/texture counts and per-surface look/
texture summary); GL skips it (`no_compute`) and still renders the debug
scene. Details, captures/hashes and residuals:
`~/lab/crucible/LabFire/docs/burnable-look.md`; evidence
`docs/evidence/burnable-look/`.

## GPU embers (`embers.h/.cpp`)

`embers.h/.cpp` + embedded `shaders/embers_step.msl` / `embers_draw.msl` port
`scripts/sim/embers.gd`, `embers.gdshader` and `ember_draw.gdshader`: count
`round(preset.embers * emitter_volume)` (live volume 0.5..2.0, default 1.05;
`--no-embers` disables), SSBO particle state (48 B/particle, capacity
`round(base*2.0)`), one compute step labelled `embers` per frame/pre-roll
step with deterministic `frame_seed=(seed+7919)%1000003` and `sim_dt`, gas
drag + noise flutter + gravity, impact/jet/glow emitters, signed-distance
body collision (gradient normal, material bounce/friction) and ground bounce.
Draw uses LabGL `glInstancedDrawElements` with the state SSBO as the instance
source (unit-quad VBO/IBO, `vert_instanced_main`, camera-facing billboards,
blackbody-LUT additive HDR, depth-tested no depth write) inside the scene
pass after target/drips/pool and before volume/post. `--probe` emits
`EMBERS count=... emitter_volume=... emitted=... max_speed=... finite=...
hash=...` and checks `embers.count`, `embers.active`, `embers.disabled`,
`embers.collision` (+ `EMBERS_COLLISION` surface stats); state readback is
probe-only. `--set=emitter_volume=...` and `Config::setTunable` clamp live
volume. `labgl_vfx` was re-evaluated (CPU-only backend, `glVfxGroupDraw`
no-op stub, CPU-grid vector field) and remains not used per D8. Details,
captures/hashes, `labgl_vfx` rationale and residuals:
`~/lab/crucible/LabFire/docs/embers.md`; evidence `docs/evidence/embers/`.

## Targets: prefabs, lazy cache, switch/spin/reset, BonecoFireReceiver (`targets.h/.cpp`)

`targets.h/.cpp` ports the four target prefabs/materials (`rocha`, `tora`,
`escudo`, `boneco` + `boneco_escudo_madeira`/`boneco_escudo_ferro` shields) as
cached `Burnable` entries. Only the initial `--alvo` target is built at init;
others load lazily on first selection (`T`, `--next-after`) and stay
GPU-resident with their heat/melt/health state. Only the active body writes
`sim.bodyTex()`, the obstacle override and `SimBodyState`; inactive entries
keep their GPU state untouched. `T`/`R` raw keys schedule pending switch/reset
actions consumed in the next frame; `--next-after=<s>`/`--reset-after=<s>`
are one-shot scripted actions on the simulation clock (implemented, no longer
deferred). `Q`/`E` (held) and `--giro-vel=<deg/s>` spin the rotatable boneco
at ±90°/s (wrapped `[−π,π)`), applying `setYaw` + volume refresh each fixed
step; `--giro=<deg>` sets the initial yaw on first creation. `R` resets the
active target cold, advances the rock seed by `+11.31` (geometry rebuilt),
keeps yaw and restores `BonecoReceiver`; interactive resets keep pending
async readbacks for discard (`sync_readbacks=0`). `BonecoReceiver` ports
`boneco_fire_receiver.gd` (100 health, `max(0,°C−60)*0.05` + 6/s burning,
shields no-health, vital `cabeça`/`tronco` knock-down) and appends its lines
to the `EVENTO` stream (`-`/`jato de frente`/`escudo ...`/`perdeu toda a
vida`/`o boneco caiu (...)`); `BurnableReceiver` hooks are called inside
`emitPartEvents` after each part's generic lines, then `onPartsHeated` with
`eventDt = time - lastPartEventTime_`. `Targets::hudState()` exports
key/title/doneMessage/done/rotatable/melted/peak/avg/burning/yaw/parts for
the HUD. `--probe` adds `targets.prefabs` (CPU, runs on GL too),
`targets.lifecycle` (lazy cache/cycle/resets/spin), `targets.hud` and
`targets.receiver`; lifecycle/HUD/receiver skip on GL or `--no-rock`. HUD
drawing/tunables/input routing are implemented by `t-fire-hud`,
`t-fire-tunables` and `t-fire-input-camera`. Details,
evidence hashes and residuals (first-switch ~149 ms lazy-load hitch,
interactive rock-reset frame cost): `~/lab/crucible/LabFire/docs/targets.md`;
evidence `docs/evidence/targets/`.

## Interactive fire: Space hold + scripted schedule

`App::updateInteractiveFiring()` combines the scripted `--autofire/--fire-for`
window (wall time after pre-roll) with manual Space control:
`firing_ = config_.firingAtInteractiveTime(wallClock_, keys_.isHeld(' '))`.
Holding Space sets `firing_` true immediately (breath attack envelope, dragon
jaw/recoil/throat glow, jet/embers/volume, HUD `ESPAÇO` chip highlight);
releasing it returns to the scripted autofire window (or off when
`--autofire` is absent). Holding Space also overrides `--autofire` while held
so the same interactive launch stays manually controllable; focus loss clears
held keys (`keys_.focusLost()`), so Space cannot stick. Still/probe/pre-roll
modes never read input and keep deterministic `firingAtSimTime` schedules.
`config.firing` probe covers the helper (`manual_space=1`).

Interactive controls wired (`t-fire-input-camera`, `docs/input-camera.md`):
Space hold fire, mouse left drag orbit, right/middle drag pan, wheel zoom
(panel scroll wins over panel), `T` target, `Q`/`E` target spin, `R` reset,
`L` studio light, `C` cinematic camera toggle/interrupt, `G` tunables panel,
`H` HUD chrome toggle, `F11` fullscreen, `Esc` quit, HUD preset chips,
`--fullscreen` startup and `--max-fps` pacing. `handleEvent` routes panel >
HUD chip > scene/camera claims and focus loss clears held Space/Q/E plus UI and
camera drags. Test-only `LABFIRE_INPUT_TEST` scripts are honored only in
`--still`/`--probe` and dispatch through the same handler; `input.script` and
`input.routing` probes cover keyboard/mouse/slider/wheel/DPI/focus-loss
routing. Corridor controls (`Tab`, `--cena`, WASD, etc.) remain stretch-only.

## Dragon: procedural wyvern, materials, animation, mouth/jet (`scenes/dragon.*`, `shaders/dragon.msl`)

`scenes/dragon.h/.cpp` ports `scripts/scene/dragon.gd` + `geo_builder.gd`:
centripetal Catmull-Rom splines, tubes/spikes/blobs/lofts/cones/panels,
Catmull-Rom spine/body tube, lofted skull+jaw, horn crown, teeth, tongue, eyes,
gullet ember, digitigrade legs/claws, wing bones/membranes (double-sided) and
58 dorsal spikes. Geometry is validated (`dragon.geometry`: 19 meshes / 20
draw items, 23,532 verts, 38,596 tris, body 150×28 = 4,350 verts / 8,344 tris,
closed pieces 168, outward_bad=0, bounds (-19.6,-1.1,-9.1)..(2.7,9.0,9.1)).
The body tube and 58 spikes are rebuilt on CPU from 200 spine samples each
frame (equivalent to the reference `dragon_body.gdshader` vertex stage, since
LabGL has no uniform-array upload), while the other meshes are static.

`shaders/dragon.msl` (embedded as `kDragonMsl`) is one kind-dispatched MSL
material for body scales/belly scutes/throat glow (0), triplanar skin (1),
keratin horns (2), double-sided wing membrane with fire backlight (3), flat
teeth/tongue with breath glow (4), amber slit eye glow (5) and gullet ember
(6). It samples `dragon.scales/belly/wing`, FireSim light/far/vis fields,
NoiseLut noise/LUT, and mirrors `surface/fire_gi` lighting (emissive GI,
moon/studio direct, hemisphere/studio ambient, derivatives bump). The
reference RT body piece list (`RT_BODY_RINGS=56/SEGS=12`) stays dormant — no
hardware RT (`rt_strength=0`).

Animation ports `dragon.gd::update`: recoil easing, breath envelope, head
sway/shake, jaw opening, 13-point spine deformation + 200 arc-length samples,
58 spikes, wing flap and `mouth_position`/`jet_direction` tracking (`mouth0`
at `(-4.7,3.15,0)`, firing/recoil offset ~0.13 m; `dragon.pose` probe checks
orthogonality, jaw/breath formulas and mouth reconstruction). `app.cpp` updates
the dragon per fixed step, feeds `sim_.setMouthJet` (SimBlock mouth/jet slots),
uses the dragon mouth/jet for target/embers, re-syncs at sim time for
deterministic still/probe frames and resets animation on preset rebuild.
`--no-dragon` skips dragon init/probes/draw and mouth/jet injection (isolation;
pre-dragon baseline events reproduce under `--no-dragon`). The outdoor night
world and scene orchestration are implemented by `t-fire-world-night` /
`t-fire-scene-dragon` (see below).

`--probe` adds `dragon.geometry`/`dragon.pose` (CPU, also on GL) and
`dragon.render` (`ready=1 enabled=1 shader=1 textures=3 draws=20 items=20
verts_drawn=23753 map_ok=1`; GL skips `no_compute`); `--no-dragon` yields three
`reason=disabled` skips. Still repeats use interval tolerance
(`labgodai/labfire/image_compare.py`: PSNR ≥ 48 dB, ≤ 1% pixels differing,
max channel diff ≤ 128) rather than exact pixel SHA because separate Metal
processes can drift by a few LSBs on rough surfaces/auto-exposure; exact hashes
are still recorded. Details, evidence hashes, captures and residuals (CPU vs
shader body tube, world-space derivative bump, `--no-dragon` semantics, GL
render disabled, dormant RT): `~/lab/crucible/LabFire/docs/dragon.md`;
evidence `docs/evidence/dragon/`.

## Night world: sky, moon/studio light, ground, ridge, orbit camera (`scenes/world.*`)

`scenes/world.h/.cpp` + embedded `shaders/{sky,ground,ridge,shadow}.msl` port
the outdoor path of `world_env.gd`:

- **Sky**: fullscreen clip-space quad first in the scene pass (depth off)
  reconstructing view rays from `SceneCameraFrame`; reference horizon/zenith
  gradient, ember horizon glow, hashed star field, moon disc + two halos
  driven by `WorldConstants.moonDir`.
- **Lights**: moon `#9db4ff` energy `2.2/π`, direction `(-0.5496,0.4997,
  -0.6695)`; studio `#fff4e6` energy `5/π` direction `(6,12,14)` toggled by
  `--studio` and `L`; direct diffuse uses the reference Godot light-energy
  convention (no extra 1/π). Directional moon shadow map sized by
  `config.preset.shadow` (1024/2048/4096), orthographic 70 m height box from
  `moonDir*60`, RGBA16F depth (plus depth attachment), 4-tap PCF, bias
  0.003 + slope factor; dragon + active target are casters (`dragon.drawShadow`,
  `BurnableLook::drawShadow`), ground/dragon/burnable shaders are receivers
  via `shadow_map`/`u_lightVP`/`u_shadowParams`. The same shaders also
  receive the scene-dragon impact/jet point-light terms and the impact
  point-shadow atlas (`point_shadow_map`, `shadow_point.msl`).
- **Ground**: 600×600 y=0 plane sampling `world.ground` at two scales,
  radial scorch mask around `ROCK_CENTER` driven by active body
  `exposure*0.06` (monotonic, `R`/preset rebuild resets), bump normal, fire
  GI + scene ambient, moon/studio direct with moon shadow, `FOG_COLOR/
  FOG_DENSITY` squared-distance fog mix.
- **Ridge**: `Mulberry32(77)` two-ring height field (170/260 radii, 220
  segments, y=-2 base → 3..52 m), 880 triangles/2640 vertices, unshaded dark
  gradient silhouette.
- **Orbit camera**: `OrbitCamera` starts at the reference `main.tscn` spawn
  eye `(1.2,3.6,15.5)` looking at target `(-2.6,2.6,0)` (via `_ready()`'s
  `_from_position`, distance 15.9903, polar 1.508218, yaw 0.240419; the
  exported 16/1.2/0 defaults are pre-`_ready`), and adds left-drag orbit
  (height = full turn), right/middle-drag pan (target y ≥ 0.2), wheel zoom
  (0.92 step, distance 3..46), eye y ≥ 0.08, damping, `C`/toggle cinematic +
  any input interrupts keeping current pose, focus-loss drag cancellation;
  camera motion bumps `revision()` so volume history resets. App resolves UI
  claims before camera (`tunables panel > HUD chip > scene`), ignores camera
  motion while a UI drag is active, and routes wheel over the panel to panel
  scroll.
- `SceneRenderer` owns the `World`, runs `beginShadowPass`/`endShadowPass`
  around `dragon.drawShadow`/`burnable_look.drawShadow` before the scene
  pass, and (from `t-fire-scene-dragon`) runs the 6-face impact point-shadow
  atlas (`beginPointShadowPass`/`setPointShadowFace`/`endPointShadowPass`,
  gated by impact energy > 1e-4) when needed; it draws world sky/ground/ridge
  + actors on Metal, and falls back to the debug scene on GL (world shaders
  are Metal-only).
- `PostChain` auto-exposure upper clamp calibrated from 8.0 to **1.0** for
  the dark outdoor scene (canonical log average vs Godot linear average);
  reference-media comparison and residual in `docs/world-night.md`.
- `--probe` adds `world.geometry`, `world.lights`, `world.camera`,
  `world.shadow` (map size/coverage/depth range + rock projected depth
  sample `rock_ok=1`), `world.render`; `world.shadow`/`world.render` skip
  `metal_only` on GL. `--studio` reports `studio=1`; `--no-dragon --no-rock`
  still renders an all-lit map (`casters=0`).
- Details, captures/hashes, probe table and residuals (moon disc above
  preset framing, shadow box limits/rest-mesh target casters, world-space
  derivative bump, fog ground-only, GL debug fallback, stretch-only corridor
  controls):
  `~/lab/crucible/LabFire/docs/world-night.md`; evidence
  `docs/evidence/world-night/`.

## Dragon scene: breath envelope, impact/jet point lights, point shadows (`scenes/dragon_scene.*`)

`scenes/dragon_scene.h/.cpp` + `app.*`/`scene_target.*` port the reference
`scripts/main.gd` scene orchestration:

- **Breath/jet state machine**: pure `SceneEnvelopeState` +
  `advanceSceneEnvelopes` compute `fire_level` (7/s attack, 4/s release),
  `fire_mid` (5/s follower), `jet_front`/`jet_tail` (`jet_speed·0.6·dt`,
  reach+1.5 cap/tail close), `impact` contact easing, `throat_heat` (1.5 s
  build, 1.3 s decay) and `mouth_smoke` (tail-gated smoothstep). App advances
  it every fixed 1/60 s step, feeds FireSim (`jet_front/jet_tail/mouth_smoke`),
  target/embers and the dragon; `scene.breath` checks the reference
  timeline (`t1=(0.999415,0.983956,0.969207,8.862914,0,0.666667,0)`,
  `t2=(0.015920,0.054410,0.033426,0,0,0.308913,0.308913)`,
  `t3=(0.000254,0.001076,0.000181,0,0,0.143141,0.143141)`,
  `allfire_t2=(1.000000,0.999907,0.999834,8.862914,0,1,0)`) plus a live replay
  of the configured schedule (`live_match=1`).
- **Impact/jet lights**: `computeScenePointLights` uses reference constants
  `#ff7a2a` range 60 attenuation 1.8 specular 0.6 shadow bias 0.08 at
  `ROCK_CENTER - jet_dir·1.9 + y0.9`, energy
  `(impact·90 + body.glow·14)/π · flicker(t,0)` (`--impact-light` exact
  override), and `#ff8a3a` range 40 attenuation 1.8 specular 0.6 at
  `mouth + jet_dir·3 + y0.5`, energy `fire_mid·55/π · flicker(t,2.3)`.
  Shaders use Godot's `get_omni_attenuation` and forward diffuse/specular on
  ground/dragon/burnable; probe `scene.lights` checks constants, formulas,
  synthetic positions/energies, override and live values.
- **Point shadows**: 3×2 RGBA16F atlas (`faceSize=clamp(preset.shadow/4,256,
  1024)`) renders six 90° LabCamera faces of dragon + active burnable into
  linear `distance/range` (`shaders/shadow_point.msl`), sampled by ground/
  dragon/burnable with dominant-axis face mapping, bias 0.08 + slope and hard
  compare; atlas skipped when impact energy ≤1e-4 or no casters. `scene.lights`
  verifies atlas readback (`ps_rendered/ready/faces/face/cov/rock_ok`).
- **Shared params**: `fire_breath` = `fire_level` now reaches the dragon
  shader separately from chest-swell `breath` (dragon `u_flag.w`; throat gap
  glow, flat teeth/tongue, eye/gullet; `dragon.pose` checks
  `breath=0.0455 fire_breath=1.0000`); `fire_time` remains wired to
  dragon/burnable/lava-pool.
- **Orchestration**: Space hold / autofire schedule, `T`/`--alvo` target
  switch, `Q`/`E`/`--giro`/`--giro-vel` rotation, `R`/`--reset-after` reset,
  `--next-after`, runtime preset rebuild, `--eventos`, and `--no-dragon/
  --no-rock/--no-embers/--no-volume/--no-sim/--studio` toggles are exercised
  by the scene-dragon probes and captures.
- Details, formulas, probe table, residuals:
  `~/lab/crucible/LabFire/docs/scene-dragon.md`; evidence
  `docs/evidence/scene-dragon/` (17 probes + repeat/GL/MTL-debug outputs, 26
  deterministic captures, perf idle/firing logs, `smoke.log`).

## Input/camera routing, synthetic input and fullscreen (`ui/input.*`, `app.*`)

- `ui/input.{h,cpp}` parses the test-only `LABFIRE_INPUT_TEST` script grammar
  (`key:<name>:down|up|repeat|tap`, `mouse:<left|middle|right>:...`,
  `move:<winX>:<winY>`, `wheel:<dx>:<dy>`, `enter`, `leave`, `focuslost`,
  `frame`); enabled only in deterministic `--still`/`--probe` runs and
  dispatched through the real `App::handleEvent` (never interactive).
- `App::handleEvent` owns all dragon controls (Space hold/Q/E/T/R/L/G/H/C/F11/
  Esc, mouse orbit/pan/wheel), panel > HUD chip > scene/camera priority,
  slider/wheel claim behavior, focus-loss cleanup and F11 via
  `RGFW_window_setFullscreen`; `--fullscreen` sets the host window flag before
  creation (`main.cpp`), and `--max-fps` paces frames in `onFrame`.
- `--probe` adds `input.script` (parser self-test) and `input.routing` (live
  App routing probe covering repeat suppression, Space fire/release/focus,
  Space+Q+E clearing, UI head/slider/background claims, HUD chip click,
  slider drag 20/70/5, wheel over panel vs scene, orbit/right/middle pan,
  camera/UI focus loss, actual DPI conversion and F11 dry-run toggles, restoring
  all state afterwards).
- Scripted parity evidence (`docs/evidence/input-camera/`): L script equals
  `--studio`, H script equals `--hud=0`, T script equals `--alvo=tora`, F11
  dry-run equals base, focus-loss script equals studio CLI, C changes the view,
  R reset differs from firing base; `--max-fps=30` measures ~29.5 fps, and
  `--fullscreen` startup exits 0. Details/probe output/residuals:
  `~/lab/crucible/LabFire/docs/input-camera.md`; evidence
  `docs/evidence/input-camera/`.

## Assets

Runtime assets are copied from the LabFire reference tree into
`assets/labfire/` (32 files, 93,860,117 bytes: 17 P0/P1 + 15 stretch)
with licence/provenance (`LICENSE`, `PROVENANCE.md`, `SHA256SUMS`). The
build-time target `labfire_assets` mirrors that directory into
`<build>/assets/labfire`, and `labgl_resolvePath("assets/labfire/...")`
resolves it. See `~/lab/crucible/LabFire/docs/assets-plan.md` for the full
inventory, colour/upload rules and material tables.

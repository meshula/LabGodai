# Provenance, licensing and attribution

This document records the origins and licences of the code, runtime assets,
fonts, third-party components and reference material used by the LabFire port
of Project Dracarys. It complements the condensed provenance shipped next to
the copied assets at `assets/labfire/PROVENANCE.md` and their verbatim licence
at `assets/labfire/LICENSE`.

## 1. Project Dracarys (original project and copied assets)

- **Project:** Project Dracarys (also linked from the LabFire skeleton as
  [AnyFire](https://github.com/alan-araya/AnyFire)), a real-time 3D fire
  simulation by **Alan Araya**. The reference tree used for design/provenance
  comparison is retained separately at
  `~/lab/crucible/LabFire/reference/game.godot-fire-simulation/`.
- **Licence:** MIT, Copyright (c) 2026 **Alan Araya**. The reference `LICENSE`
  is copied verbatim to `assets/labfire/LICENSE`. The MIT permission notice
  must be retained in copies/substantial portions of the software and assets.
- **Reference tree usage:** the reference project is **not** a runtime or build
  dependency of `labfire_demo`. The build/runtime resolves only this
  repository's `assets/labfire/` (mirrored to `<build>/assets/labfire/`) and
  LabGL's own font/resource paths plus LabGL's canonical LabFx module.
- **Source port:** the C++/MSL LabFire port lives in `labgodai/labfire/` in
  this repository and was written for this port from the reference
  scripts/shaders/constants; Godot engine code and reference GDScript are not
  copied into the demo binary (Godot's MIT engine is not bundled).

### Copied runtime assets

From `assets/labfire/PROVENANCE.md` (32 files / 93,860,117 bytes; 17 P0/P1
files / 45,215,729 B + 15 stretch files / 48,644,388 B; SHA-256 list in
`assets/labfire/SHA256SUMS`):

| Assets | Origin / licence |
|---|---|
| `textures/scales.png`, `belly.png`, `wing.png`, `ground.png`, `rock.png` | Copied from the reference project's `FireDemo/public/textures`; generated for the original project by the author (Alan Araya); MIT. |
| `models/tora/tora.glb`, `tora_{albedo,normal,orm}.png` | Modeled/textured for the project (`tools/modelos/tora.py`, TextureCraft); generated for this project, MIT. |
| `models/escudo/escudo.glb`, `escudo_{albedo,normal,orm}.png` | Modeled/textured for the project (`tools/modelos/escudo.py`, TextureCraft); generated for this project, MIT. |
| `textures/boneco/escudo_{ferro,tabuas}.png`, `*_orm.png` | Generated for the project (`tools/texturas/boneco_escudo.py`) from project textures; MIT. |
| `textures/corredor/fuligem.png`, `{parede,piso,teto}_{albedo,normal,orm}.png` | Generated for the project (`tools/texturas/corredor.py`) from project references; MIT. |
| `models/tocha/tocha.glb` (6 embedded PNGs), `tocha_ponta.glb`, `tocha_ponta_{albedo,normal,orm}.png` | Modeled/textured for the project (`tools/modelos/tocha.py`, TextureCraft); generated for this project, MIT. |

- All copied assets are authored/generated for Project Dracarys and released
  under the same MIT licence as the code. Per the reference
  `ASSETS_LICENSES.md`, **no third-party assets are redistributed**. Some
  source texture fills were generated with Codex image tools for the project;
  the generated results are project assets under MIT.
- **Stretch assets:** the 15 corridor/torch files are copied into
  `assets/labfire/` and checksum-verified, but the corridor scene/steel-shield
  effects are deferred (`p-labfire-stretch`). They are not required for P0/P1
  startup/runtime; a P0/P1 build uses the 17 core files.
- **Procedural content rebuilt in C++ (not copied as asset files):** dragon,
  rock (`rocha`) and dummy (`boneco`) meshes (including the 18 dummy `.res`
  meshes and 7 `.tres` burnable material value files), ground/ridge, corridor
  hall, steel shield (`escudo_aco`), lava pool/drips, noise field and
  blackbody LUT, and the `tocha` simulation tip. Material `.tres` values were
  transcribed into C++ tables (`config.*`/`burnable.*`); no Godot resource
  parser is linked.

### Reference files explicitly not copied

From the 89-file / 159,769,395-byte reference asset tree, 57 files
(65,909,278 bytes) were excluded:

- 3 `.blend` authoring files;
- 3 `*_preview.png` preview renders;
- 15 `ref/` authoring/reference inputs;
- 6 loose `tocha_mesh_*.png` duplicates already embedded inside `tocha.glb`;
- 18 `boneco/*.res` procedural mesh resource files and 1 `escudo_aco.res`
  (rebuilt in C++);
- 11 `.tres` material resources (values transcribed to C++ tables);
- Godot `.import`/`.uid` metadata (never copied).

Also not copied into the demo or `assets/labfire/`: reference GDScript,
shaders, scenes, project file, media/screenshots, docs/devblog, `.blend` or
authoring tools, and any reference system fonts. Reference HUD serif fonts
(Cinzel/Georgia/Trajan Pro etc.) were system fonts in the reference and are
not redistributed; LabFire uses LabGL's shipped CascadiaMono for all UI text.

## 2. LabAvatar UI kit attribution

`labgodai/labfire/ui/ui_kit.{h,cpp}` and its sample/regression screen
`ui/ui_sample.{h,cpp}` adapt the immediate-mode overlay pattern, orthographic
top-left stage, primitive drawing and Slug `glFont`/`glText` path from
LabAvatar (`~/lab/LabAvatar/examples/ui_kit.h/.cpp`), **MIT License, Copyright
(c) 2026 Nick Porcino**. The header attribution is retained in the adapted
LabFire sources; LabFire adds clipping, widgets, claim/pointer/key plumbing and
the HUD/tunables modules on top. No Dear ImGui, manipula parser or LabLayout
dependency is pulled into LabFire.

## 3. LabGL components and third-party dependencies

LabFire builds as a separate CMake project against LabGL (`~/lab/LabGL` by
default, or an installed package/FetchContent) and uses these LabGL-shipped
components (their own upstream notices/licenses apply):

| Component | Origin / note |
|---|---|
| LabGL core, `showcase_host`, `labgl_assets`, `labfx` parser/shaders/runtime, `Lab::LabCamera`, `LabScene` | LabGL project dependencies; LabFire builds standalone executables and links them. |
| LabFx canonical post processors (`assets/labfx/modules/post-processors.labfx`: bloom, auto exposure, compose, AgX/ACES) | Shared LabGL/LabFx infrastructure used through the demo-specific bridge `assets/labfx/labfire-post.labfx` in this repo; the bridge is published to `<build>/assets/labfx/`. |
| **Cascadia Mono** font | Resolved at runtime from LabGL `fonts/CascadiaMono.ttf` via `labgl_resolvePath("fonts/CascadiaMono.ttf")`; SIL Open Font License as shipped by LabGL. The TTF is **not** copied into `assets/labfire/`. |
| **stb_image** | Single-header image decoder vendored by LabGL (public domain / MIT); LabFire uses the declarations and LabGL's single implementation, never defines a second `STB_IMAGE_IMPLEMENTATION`. |
| **RGFW** | Window/input library vendored under `LabGL/vendor/RGFW`; used through `showcase_host` and for fullscreen/event APIs. Its own license applies. |
| **Metal / macOS system frameworks** | Provided by the platform; not redistributed. |

The reference project's `ASSETS_LICENSES.md` also credits the study of
`lejrimostfa/force-field-vfx-threejs` (MIT) for solver structure; that
reference is a study acknowledgement and no code/assets from it are bundled in
LabFire.

## 4. Attribution summary

- **Project Dracarys** — original demo and copied runtime assets: MIT,
  Copyright (c) 2026 **Alan Araya** (`assets/labfire/LICENSE`,
  `assets/labfire/PROVENANCE.md`).
- **LabAvatar UI kit** — adapted immediate-mode overlay: MIT, Copyright (c)
  2026 **Nick Porcino** (headers in `ui/ui_kit.*` / `ui/ui_sample.*`).
- **LabGL/LabFx** — showcase host, GPU/backend, LabFx post processors,
  LabCamera and font/dependency infrastructure; see LabGL's own root
  documentation/licences.
- **Cascadia Mono** — SIL OFL, shipped in LabGL `fonts/`.
- **stb_image / RGFW** — vendored LabGL dependencies; see their upstream
  licences.

No reference file is required at runtime once `assets/labfire/` is mirrored
into the build tree. Any redistribution of the demo should keep:
`assets/labfire/LICENSE`, `assets/labfire/PROVENANCE.md`, the copied
`assets/labfire/SHA256SUMS`, this `PROVENANCE.md`, and the LabAvatar MIT
headers in the UI sources.

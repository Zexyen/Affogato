# Affogato Template Instructions

Affogato is a template repository for static recompilations of Nintendo Switch games on PC.

Whenever a new project is created from this template (or whenever working in a derived repository that still contains `standin`, `Affogato`, or `AG` template identifiers), agents and contributors **must** apply the requirements below automatically as part of project setup and feature delivery.

---

## Mandatory Project Bootstrap & Feature Checklist

Every project created from Affogato must complete all five of the following requirements:

1. **Rename all Affogato & `AG` template references** to the target project's name and prefix.
2. **Mark the Generic Launcher & Settings UI as Temporary** and schedule/perform a full UI redesign matching the target game.
3. **Add Ultrawide (UW) & Arbitrary FPS support** end-to-end (game hooks, renderer, pacing, and settings).
4. **Add Keyboard & Controller Button Remapping support**, including dynamic **in-game button prompts** for KBM, PlayStation, Xbox (and Switch).
5. **Add HDR support** tuned to the target game's tonemap/post-processing pipeline.

For games shipping with an `nnSdk` version other than 13.3.2, also follow [`docs/SDK_VERSIONING.md`](docs/SDK_VERSIONING.md) during initial bring-up.

Do not leave these as optional follow-ups unless the user explicitly opts out of one. When starting a new game repo from this template, execute **Requirement 1** and **Requirement 2 (Temporary status)** immediately during initial setup, and track **Requirements 2 (UI redesign), 3, 4, and 5** as required project milestones.

---

## 1. Rename All Affogato & `AG` Template References

Before building out game-specific features, pick consistent project identifiers and replace every Affogato / `AG` template name across the codebase:

- **Display name**: e.g. `Storybook` (replaces `Affogato`)
- **Slug / app id**: e.g. `storybook` (replaces `affogato`)
- **Launcher executable & macOS bundle**: e.g. `storybook-launcher`, `Storybook.app` (replaces `affogato-launcher`, `Affogato.app`)
- **Shared runtime library**: e.g. `libstorybook.so` / `libstorybook.dylib` (replaces `libaffogato.so` / `libaffogato.dylib`)
- **Game executable**: e.g. `storybook-game` / `storybook-game.exe` (replaces `affogato-game` / `affogato-game.exe`)
- **Shader compiler shim**: e.g. `libstorybook_glslang.so` / `storybook_glslang.dll` / `libstorybook_glslang.dylib` and exports `<prefix>_glsl_to_spirv` / `<prefix>_spirv_free` (replaces `libag_glslang.*` / `ag_glslang.dll` / `ag_glsl_to_spirv` / `ag_spirv_free`)
- **Build tool**: e.g. `tools/<slug>build` / `<slug>build` (replaces `tools/agbuild` / `agbuild`)
- **Symbol & environment prefixes**: e.g. `<PREFIX>_*` and `<prefix>_*` (replaces `AG_*`, `AGBUILD_*`, `ag_host_main`, `AGPS`)

### Required Rename Inventory

1. **Game folder & build wiring**
   - Rename `games/standin/` to `games/<slug>/`.
   - Update `#[path = ...]` in `tools/<slug>build/src/main.rs` and `NAME` in `games/<slug>/<slug>build/mod.rs`.
2. **Build tool & CI**
   - Rename `tools/agbuild/` (`Cargo.toml`, `Cargo.lock`, `README.md`) and update all emitted filenames, env vars, and error/log messages in `src/target.rs`, `src/link.rs`, `src/setup.rs`, `src/smoke.rs`, `src/compile.rs`, `src/lprof.rs`, `src/golden.rs`, etc.
   - Update `tools/lifter-check/src/main.rs` and `.gitattributes`.
   - Rename `.github/workflows/agbuild.yml` and update the workflows (`.github/workflows/release.yml`, `.github/workflows/lifter-check.yml`, build/test workflow) for the new tool, library, executable, and archive names.
   - Re-run tests and re-bless golden outputs (`<BUILDTOOL>_BLESS=1 cargo test --release`) once output strings change.
3. **Runtime binaries, libraries, symbols, and metadata**
   - `runtime/ag_main.c` -> `runtime/<prefix>_main.c` and `runtime/ag_tables.c` -> `runtime/<prefix>_tables.c` (and update `TABLE_SOURCES` / link rules).
   - `runtime/win32/affogato-game.rc` -> `runtime/win32/<slug>-game.rc`.
   - Rename `ag_host_main` in `runtime/boot.c`, `runtime/<prefix>_main.c`, and `launcher/src/game_host.cpp`.
   - Update `prctl(PR_SET_NAME, ...)` and `SDL_SetAppMetadata(...)` in `runtime/boot.c`.
   - Update Win32 window class (`affogato_window`), default window title (`"Affogato"`), executable visibility check (`affogato-game.exe`), and SDL global window property (`"affogato.window"`) in `runtime/display.c` and `launcher/src/game_host.cpp`.
   - Update Vulkan `app.pApplicationName` in `runtime/nvn_vk.c`.
   - Update `ag_glslang.dll` / `libag_glslang.*` and `ag_glsl_to_spirv` / `ag_spirv_free` in `runtime/vk_glslang_shim.c`, `runtime/nvn_vk_m4.c`, `runtime/plat_posix.c`, and the build tool's `link.rs`.
   - Update the program-switch file magic (`"AGPS"`) and env vars (`AG_PROGRAM_SWITCH`, `AG_USERDATA`, `AG_PROGRAM`) in `runtime/b3_imports.c` and `launcher/src/game_host.cpp`.
   - Rename all `AG_*` environment variables across `runtime/`, `launcher/`, `tools/`, `config/`, and `tests/`.
4. **Launcher identity & host integration**
   - Set `APP_NAME`, `APP_ID`, `UPDATE_REPO`, `LAUNCHER_NAME`, `GAME_EXE`, and the executable suffix macro (`AG_EXE`) in `launcher/src/platform.h`.
   - Update `launcher/CMakeLists.txt` (`AG_VERSION`, `AG_ORIGIN`, `Affogato.app`, executable target name) and `launcher/macos/Info.plist.in`.
   - Update `launcher/src/game_host.cpp` & `launcher/src/game_host.h` (runtime `.so` name, executable name, log file `build/run/<slug>-game.log`, SDL property name, `ag_host_main`).
   - Update `launcher/src/config.cpp`, `launcher/src/config.h`, `launcher/src/update.cpp`, `launcher/src/app.cpp`, and `launcher/ui/launcher.rml` (`data-model="ag"` -> project model name).
   - Update the `#include` of `game_options.h` in `launcher/src/app.cpp` to the renamed game folder, and set the project's own `GAME_MP_ID`, `GAME_MP_MAGIC` and `GAME_MP_CODE_PREFIX` in `games/<slug>/runtime/mp_game.h` (`docs/MULTIPLAYER.md`): two projects with the same ones see each other's rooms.
   - Fill in `recomplauncher.json` (RecompLauncher's manifest, in every release): `name`, `repo`, the dump's and update's labels, the game's Title IDs (`check.ids`, placeholders until then), the program, AppImage and `{data}` paths, and the prepare label. RecompLauncher installs and updates the game by it.
5. **Config files, docs, and final audit**
   - Update `config/graphics.ini`, `config/controllers.ini`, `README.md`, `launcher/README.md`, and `tools/<slug>build/README.md`.
   - Run a case-insensitive repo-wide search (`git grep -i "affogato\|agbuild\|ag_\|AG_"`) to confirm no stale template references remain in code, build scripts, or user-facing strings (keep historical attribution in `NOTICE.md`, `LICENSE`, and `runtime/UPSTREAM.md` intact).

---

## 2. Launcher & Settings Module: Generic Template — Game-Matched UI Redesign Required

Affogato ships a clean generic dark-slate Launcher (`launcher/`) and matching in-game PC Settings drawer (`runtime/pcmenu.c`, `runtime/nvn_vk_pcmenu.c`).

- **Mark as Temporary in derived projects**:
  - Label both the Launcher and the PC Settings module as **Temporary (UI redesign required)** in the derived project's `README.md`, `launcher/README.md`, and tracking/status docs until themed for the target game.
- **Redesign to match the target game**:
  - Replace the generic icons (`launcher/ui/img/icon.png`, `launcher/win32/launcher.ico`) and adjust typography (`launcher/ui/fonts/`, `runtime/third_party/*-pcmenu.ttf`) to fit the target game's art direction.
  - Customize `launcher/ui/launcher.rml`, `launcher/ui/launcher.rcss`, `launcher/src/ui_render.cpp`, and the matching in-game overlay in `runtime/pcmenu.c` so the color palette, layout, animations, sound cues, build-time/disk-space estimates, and iconography feel native to the target game.
  - Keep the Launcher Settings screen (`launcher/src/app.cpp`) and in-game PC Settings panel (`runtime/pcmenu.c`) synchronized, and the `settings` of `recomplauncher.json` with them, so all three expose the project's full feature set (UW, arbitrary FPS, HDR, and controls/remapping).

---

## 3. Ultrawide (UW) & Arbitrary FPS Support

Every project built on Affogato must implement full Ultrawide and Arbitrary FPS support — not leave them stubbed or limited to the console's 16:9 / 60 fps defaults.

### Ultrawide (UW) Support
- Wire `aspect_ratio` (`16:9` | `auto` | `<w>:<h>`, e.g. `21:9`, `32:9`, `16:10`) and `hud_area` (`screen` | `16:9`) from `config/graphics.ini` (`runtime/gfx_options.c`, `runtime/gfx_options.h`) into the game via `games/<slug>/runtime/game_shim_eh.c` and `games/<slug>/<slug>build/mod.rs` (`HOST_OVERRIDES` / `patches`).
- Patch the game's projection/camera aspect ratio, viewports, culling/frustum bounds, and full-screen post-process/filter passes (`runtime/nvn_vk_draw.c`: `rs_xstretch`, `rs_169_class`, `g_filter_draw`; `runtime/r2_imports.c`: render-target heap sizing if required).
- Support both screen-edge HUD anchoring (`hud_area = screen`) and centered 16:9 HUD framing (`hud_area = 16:9`), avoiding stretched UI elements or clipped menus.
- Expose `aspect_ratio` and `hud_area` in both `runtime/pcmenu.c` and `launcher/src/app.cpp`.

### Arbitrary FPS Support
- Support **arbitrary target frame rates** (not capped at 60 or hardcoded to 120): lift the `120` upper clamp in `runtime/gfx_options.c` and update `runtime/display.c` pacing (`gfx_pace_rate`, VSync modes `auto`, `display`, `clock`, `off`, `mailbox`) so arbitrary refresh rates and custom caps (e.g. 60, 90, 120, 144, 165, 240, or uncapped) pace cleanly with VRR (G-Sync / FreeSync) and fixed-refresh monitors.
- Hook the game's frame clock / delta-time step and remove hardcoded 30/60 fps caps in gameplay, menus, and cutscenes (`cutscene_fps`, `HOST_OVERRIDES` in `games/<slug>/runtime/game_shim_eh.c`; the step of a cutscene's frame: `runtime/scene_step.h`, `runtime/step_whole.h`).
- Identify and convert frame-counting timers (`games/<slug>/lifter/fps_counters.txt`, `<slug>build fps-census`; the frame clock's host override calls `fps_counters_tick`, `runtime/fps_counters.h`) so physics, animations, effects, camera movement, and input windows stay at real-time speed at any frame rate.
- Expose `frame_rate` (with common high-refresh presets plus custom INI values) and `cutscene_fps` (where applicable) in both `runtime/pcmenu.c` and `launcher/src/app.cpp`.

---

## 4. Keyboard & Controller Remapping + In-Game Button Prompts (KBM / PlayStation / Xbox)

Every project must ship full input remapping and dynamic in-game button prompt switching.

### Keyboard, Mouse & Controller Remapping
- Replace the template keyboard/mouse bindings and comments in `config/controllers.ini` and `runtime/nnpad_sdl.c` (`g_kb_default`) with sensible PC defaults for the target game's actual actions.
- Support remapping every game action for **keyboard & mouse** (`[keyboard]`, dual bindings, mouse buttons, mouse camera sensitivity/inversion) and **controllers** (`[device <GUID>]` mappings, `layout = auto | positional | labels`, `swap_confirm`, `deadzone`, `outer_zone`, `trigger_threshold`, `rumble`).
- Let the mouse turn the gameplay camera directly (`mouse_camera = on`), not through the right stick's dead zone and top speed: call `mouse_cam` (`games/<slug>/runtime/game_shim_eh.c`) at the two sites of the game's camera stick function and `mouse_cam_tick` once a frame. Until then `on` is the right stick, as `stick` is.
- Provide **UI-based remapping** in the Launcher Controls settings tab (`launcher/src/app.cpp`, `launcher/ui/launcher.rml`) and/or the in-game PC Settings panel (`runtime/pcmenu.c`) that writes back to `config/controllers.ini` and reloads live (in addition to `--pad-map` and manual INI editing).

### In-Game Dynamic Button Prompts (KBM / PlayStation / Xbox / Switch)
- Hook the target game's in-game button prompt system (HUD, menus, tutorials, QTEs) into the runtime's prompt state (`nnpad_button_prompts()`, `nnpad_prompts_by_letter()`, `nnpad_menu_swapped()`, `nnpad_kb_vk()` in `runtime/nnpad.h` / `runtime/nnpad_sdl.c`) using `runtime/prompt_art.h` or game-matched prompt textures/atlases.
- Support `button_prompts = auto | keyboard | playstation | xbox | switch`:
  - `auto` switches in-game prompts immediately based on the last used input device (keyboard/mouse -> KBM key glyphs, DualShock/DualSense -> PlayStation symbols, Xbox/XInput -> Xbox letters, Nintendo pad -> Switch).
  - Keyboard prompts must reflect the player's **currently remapped keys/mouse buttons** (not hardcoded defaults).
  - Controller prompts must respect `layout` (`positional` vs `labels`) and `swap_confirm` in menus.

---

## 5. HDR Support

Every project must ship working end-to-end HDR output on Vulkan (Windows HDR and Linux Wayland HDR):

- Keep and wire the full HDR configuration pipeline (`config/graphics.ini`: `hdr`, `hdr_format` [`hdr10` | `scrgb`], `hdr_paper_white`, `hdr_peak`, `hdr_gamma` [`2.2` | `srgb`]) in `runtime/gfx_options.c`, `runtime/nvn_vk.c`, and `runtime/nvn_vk_draw.c`.
- Identify the target game's tonemap / post-process fragment shader(s) and replace the template's shader hashes in `runtime/nvn_vk_m4.c` (`stage_fx`, `stage_hdr`, `hdr_stage_text`) and target format checks in `runtime/nvn_vk_draw.c` (`g_hdr`, `hdr_var`) so that:
  - Scene highlights extend above paper white up to `hdr_peak` (preserving the game's tone curve in the SDR range).
  - Menus, HUD, movies, and the PC Settings overlay stay cleanly at `hdr_paper_white`.
- Verify HDR controls (`hdr`, `hdr_paper_white`, `hdr_peak`, and `hdr_format` / `hdr_gamma` as needed) are exposed and live-updating in both `runtime/pcmenu.c` and `launcher/src/app.cpp`.

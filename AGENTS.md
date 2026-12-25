# Affogato Instructions

Affogato is the shared part of static recompilations of Nintendo Switch games on PC. A game's repository depends on it: a git submodule at a released version in `affogato/`, and one game folder, `games/<slug>/`, that holds everything true of that game only (`README.md` lists its files). Nothing is copied out of Affogato or renamed.

Whenever a new game is started on Affogato, agents and contributors **must** apply the requirements below automatically as part of project setup and feature delivery.

---

## Changing Affogato itself

- Nothing of one game goes into the shared folders: no address, shader hash, colour, name or default that only one game wants. It goes behind a hook in the game folder whose default (in `runtime/`, or what the code does without the hook) leaves every other game as it is.
- A new hook is optional: an existing game must build and play the same without knowing of it. A hook that changes or goes is a new middle version number while Affogato is at 0.x, and is named in the release's notes.
- The code runs from two places: on its own with `games/standin`, and as `affogato/` beside a game's `games/<slug>`. Find files with `tools/agbuild/src/layout.rs` (build tool), `AG_SHARED_DIR` (launcher) or an include path, never with a fixed `runtime/...`.
- Players' files belong to the game: names come from `project.h`, and settings keys, save paths and `<PROJECT_ENV>_*` variables keep working across versions.
- Try a change in a game before it is released: edit it in that game's `affogato/`, build and play, then commit it here.

---

## Mandatory Project Bootstrap & Feature Checklist

Every game built on Affogato must complete all five of the following requirements:

1. **Set the game's identity** in its game folder and leave `affogato/` as released.
2. **Mark the Generic Launcher & Settings UI as Temporary** and schedule/perform a full UI redesign matching the target game.
3. **Add Ultrawide (UW) & Arbitrary FPS support** end-to-end (game hooks, renderer, pacing, and settings).
4. **Add Keyboard & Controller Button Remapping support**, including dynamic **in-game button prompts** for KBM, PlayStation, Xbox (and Switch).
5. **Add HDR support** tuned to the target game's tonemap/post-processing pipeline.

For games shipping with an `nnSdk` version other than 13.3.2, also follow [`docs/SDK_VERSIONING.md`](docs/SDK_VERSIONING.md) during initial bring-up.

Do not leave these as optional follow-ups unless the user explicitly opts out of one. When starting a new game, execute **Requirement 1** and **Requirement 2 (Temporary status)** immediately during initial setup, and track **Requirements 2 (UI redesign), 3, 4, and 5** as required project milestones.

---

## 1. Set the Game's Identity

- `README.md`, "Starting a game", has the steps: the submodule, the copied `games/standin`, `recomplauncher.json` and `config/`.
- `games/<slug>/runtime/project.h`: `PROJECT_NAME`, `PROJECT_SLUG` (the programs become `<slug>-launcher` and `<slug>-game`, and the window, desktop and app ids follow; a game already released under other program names keeps them with `PROJECT_LAUNCHER` and `PROJECT_PROGRAM`), `PROJECT_ENV` (the players' variables) and `PROJECT_REPO` (where the launcher finds updates). `NAME` in `games/<slug>/agbuild/mod.rs` is the folder's name.
- With local play, the game's own `GAME_MP_ID`, `GAME_MP_MAGIC` and `GAME_MP_CODE_PREFIX` in `project.h` (`docs/MULTIPLAYER.md`): two projects with the same ones see each other's rooms.
- `recomplauncher.json` (RecompLauncher's manifest, in every release): `name`, `repo`, the dump's and update's labels, the game's Title IDs (`check.ids`, placeholders until then), the program, AppImage and `{data}` paths, and the prepare label. RecompLauncher installs and updates the game by it.
- `.github/workflows/release.yml` as in `README.md`, "Releases".
- The internal names stay: `agbuild`, `libaffogato.so`, `ag_glslang`, `AG_*`, `ag_host_main`.

---

## 2. Launcher & Settings Module: Generic Template — Game-Matched UI Redesign Required

Affogato ships a clean generic dark-slate Launcher (`launcher/`) and matching in-game PC Settings drawer (`runtime/pcmenu.c`, `runtime/nvn_vk_pcmenu.c`).

- **Mark as Temporary in the game's project**:
  - Label both the Launcher and the PC Settings module as **Temporary (UI redesign required)** in the game's `README.md` and tracking/status docs until themed for the target game.
- **Redesign to match the target game**:
  - The game's own launcher goes in `games/<slug>/launcher/`: `ui/` (start from a copy of `launcher/ui/`; the icon is `ui/img/icon.png`), `launcher.ico`, pictures drawn in code in `launcher_art.h`, what the screens do beyond the shared ones in `launcher_app.h`, and further fonts named by `LAUNCHER_FONTS` in `project.h`. The in-game panel's look goes in `games/<slug>/runtime/game_panel.h` (the comment above its include in `runtime/pcmenu.c` lists what it can define).
  - Customize both so the color palette, layout, animations, sound cues, build-time/disk-space estimates, and iconography feel native to the target game.
  - Keep the Launcher Settings screen (`launcher/src/app.cpp`) and in-game PC Settings panel (`runtime/pcmenu.c`) synchronized, and the `settings` of `recomplauncher.json` with them, so all three expose the project's full feature set (UW, arbitrary FPS, HDR, and controls/remapping).

---

## 3. Ultrawide (UW) & Arbitrary FPS Support

Every project built on Affogato must implement full Ultrawide and Arbitrary FPS support — not leave them stubbed or limited to the console's 16:9 / 60 fps defaults.

### Ultrawide (UW) Support
- Wire `aspect_ratio` (`16:9` | `auto` | `<w>:<h>`, e.g. `21:9`, `32:9`, `16:10`) and `hud_area` (`screen` | `16:9`) from `config/graphics.ini` (`runtime/gfx_options.c`, `runtime/gfx_options.h`) into the game via `games/<slug>/runtime/game_shim_eh.c` and `games/<slug>/agbuild/mod.rs` (`HOST_OVERRIDES` / `patches`).
- Patch the game's projection/camera aspect ratio, viewports, culling/frustum bounds, and full-screen post-process/filter passes (`games/<slug>/runtime/game_2d.h` for the game's flat draws; the shared part is `runtime/nvn_vk_draw.c`: `rs_xstretch`, `rs_169_class`, `g_filter_draw`; `runtime/r2_imports.c`: render-target heap sizing if required).
- Support both screen-edge HUD anchoring (`hud_area = screen`) and centered 16:9 HUD framing (`hud_area = 16:9`), avoiding stretched UI elements or clipped menus.
- Expose `aspect_ratio` and `hud_area` in both `runtime/pcmenu.c` and `launcher/src/app.cpp`.

### Arbitrary FPS Support
- Support **arbitrary target frame rates** (not capped at 60 or hardcoded to 120): lift the `120` upper clamp in `runtime/gfx_options.c` and update `runtime/display.c` pacing (`gfx_pace_rate`, VSync modes `auto`, `display`, `clock`, `off`, `mailbox`) so arbitrary refresh rates and custom caps (e.g. 60, 90, 120, 144, 165, 240, or uncapped) pace cleanly with VRR (G-Sync / FreeSync) and fixed-refresh monitors.
- Hook the game's frame clock / delta-time step and remove hardcoded 30/60 fps caps in gameplay, menus, and cutscenes (`cutscene_fps`, `HOST_OVERRIDES` in `games/<slug>/runtime/game_shim_eh.c`; the step of a cutscene's frame: `runtime/scene_step.h`, `runtime/step_whole.h`).
- Identify and convert frame-counting timers (`games/<slug>/lifter/fps_counters.txt`, `agbuild fps-census`; the frame clock's host override calls `fps_counters_tick`, `runtime/fps_counters.h`) so physics, animations, effects, camera movement, and input windows stay at real-time speed at any frame rate.
- Expose `frame_rate` (with common high-refresh presets plus custom INI values) and `cutscene_fps` (where applicable) in both `runtime/pcmenu.c` and `launcher/src/app.cpp`.

---

## 4. Keyboard & Controller Remapping + In-Game Button Prompts (KBM / PlayStation / Xbox)

Every project must ship full input remapping and dynamic in-game button prompt switching.

### Keyboard, Mouse & Controller Remapping
- Give the game sensible keyboard/mouse defaults for its actual actions in `games/<slug>/runtime/game_keys.h` (the defaults without it: `runtime/nnpad_sdl.c`).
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
- Identify the target game's tonemap / post-process fragment shader(s) and name them in `games/<slug>/runtime/game_fx.h` (`runtime/nvn_vk_game_fx.h` lists the hooks and their defaults) so that:
  - Scene highlights extend above paper white up to `hdr_peak` (preserving the game's tone curve in the SDR range).
  - Menus, HUD, movies, and the PC Settings overlay stay cleanly at `hdr_paper_white`.
- Verify HDR controls (`hdr`, `hdr_paper_white`, `hdr_peak`, and `hdr_format` / `hdr_gamma` as needed) are exposed and live-updating in both `runtime/pcmenu.c` and `launcher/src/app.cpp`.

# Affogato

<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/brand/affogato-lockup-dark.svg">
    <img src="docs/brand/affogato-lockup.svg" alt="Affogato" width="300">
  </picture>
</p>


A template for static recompilations of Nintendo Switch games on PC: the game's AArch64 code is translated to C on the
player's PC from their own dump and runs on a re-implemented system layer (threads, file system, input, audio, NVN on
Vulkan). Create a repository from it for each game and fill in the one game folder.

**No game code, game assets, Nintendo SDK code or keys are in this repository.** Everything derived from a dump is
generated locally into `targets/`, `build/`, `cache/` and `runtime/gen/`, which git ignores.

## Layout

| Folder | What |
|---|---|
| `tools/agbuild` | The build tool (Rust): checks the dump, converts NSO to ELF, lifts to C, compiles, links. [`tools/agbuild/README.md`](tools/agbuild/README.md) |
| `lifter/` | The lifter's history and licence (the code is `tools/agbuild/src/lifter`) |
| `runtime/` | The system layer the lifted code runs on: `nn::*` services, NVN on Vulkan / OpenGL, the in-game PC settings panel |
| `launcher/` | One window to set up, build and play (C++17, SDL3, RmlUi). [`launcher/README.md`](launcher/README.md) |
| `docs/` | Porting and architecture guides, including [`docs/SDK_VERSIONING.md`](docs/SDK_VERSIONING.md) |
| `tests/`, `tools/lifter-check` | Tests of the shared code (`tests/run.sh` builds and runs the C ones) |
| `games/standin/` | The game folder, empty: it accepts no dump and patches nothing |

The game folder holds everything that is true of one game only:

| In `games/<game>/` | What |
|---|---|
| `agbuild/mod.rs` | The dump it accepts (sizes, SHA-256, build IDs), the addresses the lifter sends to host functions (`HOST_OVERRIDES`), instruction patches (`patches`), its runtime sources and exports. Compiled into `agbuild` as `crate::game` |
| `lifter/` | `sdklift_roots.txt`, `sdklift_install.txt` (SDK functions lifted from the player's `sdk`; defaults written for nnSdk 13.3.2 — see [`docs/SDK_VERSIONING.md`](docs/SDK_VERSIONING.md)), `fps_counters.txt` |
| `runtime/game_shim_eh.c` | The game library's own code: the `h_<name>` host versions of game functions, and what it exports to the runtime |
| `runtime/language_pick.h` | The languages the game takes |
| `runtime/game_options.h` | What the settings menus show: languages, native heights, the rows a hook makes work (`GAME_HAS_*`), the values of the graphics presets |
| `runtime/nvn_vk_game_fx.h` | What the renderer knows of the game: its tonemap (`FX_GRAIN`) and bloom downsample (`FX_DOWN`) stages, dither, shadow maps, bloom, scene format, camera cuts, ambient occlusion, object matrices |
| `runtime/nvn_vk_game_rt.h` | Optional Vulkan hardware ray tracing / path tracing hooks (pre-pass, G-buffer normal decode, shadow maps, deferred lights, materials) |
| `runtime/nvn_vk_store.c` | How the game's shader containers get into the store that is prepared before play |
| `runtime/prompts.c` | Dynamic button prompt atlas identification and in-place RGBA8 patching |

## Starting a game

See [`AGENTS.md`](AGENTS.md) (imported by [`CLAUDE.md`](CLAUDE.md)) for the full project bootstrap and feature checklist applied when creating a new game project from this template. In summary:

1. Create a repository from this template, rename `games/standin` to `games/<yours>`, and **rename all Affogato & `AG` template identifiers** (`libaffogato.so` -> `lib<Project>.so`, `affogato-game`, `affogato-launcher`, `agbuild`, `AG_*` env vars, symbols, workflows, and metadata) to match your target project.
2. Point `tools/<buildtool>/src/main.rs` (`#[path = ...] mod game;`) at `games/<yours>` and set `NAME` in its `mod.rs`.
3. Fill in the dump identity (`EXEFS`, `REQUIRED`, `ROMFS_FILES`, `ROMFS_MANIFEST`) and `is_game`. Until then `<buildtool> setup` stops at `verify`.
4. Adapt the SDK boundary if your game uses a different `nnSdk` version than 13.3.2 (see [`docs/SDK_VERSIONING.md`](docs/SDK_VERSIONING.md)).
5. `<buildtool> smoke` builds the runtime and a stand-in program with no dump; `<buildtool> setup --dump <folder|.nup|.nsp|.xci>` builds a game (its README, "Steps").
6. Game fixes go in the game folder: an address in `HOST_OVERRIDES` and its `h_<name>` in `game_shim_eh.c`, more sources in `RUNTIME_SOURCES`, settings of its own as rows of `runtime/pcmenu.c`.
7. Complete the required PC feature set for every project derived from Affogato:
   - **Launcher & Settings UI**: Affogato ships a clean generic dark-slate launcher (`launcher/`) and matching in-game PC Settings drawer (`runtime/pcmenu.c`). Treat it as temporary template scaffolding and redesign/theme it to match the target game's art direction, typography, layout, and build estimates.
   - **Ultrawide (UW) & Arbitrary FPS**: hook `aspect_ratio`, `hud_area`, arbitrary `frame_rate` caps/pacing, and real-time timers (`fps_counters.txt`).
   - **Keyboard & Controller Remapping + Dynamic In-Game Button Prompts**: ship game-appropriate KBM/controller defaults, UI remapping backed by `config/controllers.ini`, and live in-game button prompt switching matching KBM (remapped keys), PlayStation, Xbox, and Switch.
   - **HDR Support**: wire the target game's tonemap/post-process shaders into the Vulkan HDR10/scRGB pipeline so highlights extend to `hdr_peak` while HUD/menus stay at `hdr_paper_white`.

## RecompLauncher

[`recomplauncher.json`](recomplauncher.json) is in every release for [RecompLauncher](https://recomplauncher.com): the
player picks their `.nup` (no keys), their NSP/XCI file (with their `prod.keys`) or their extracted dump folder there and it
builds the game with no window (`affogato-launcher --prepare`, with `agbuild setup`'s arguments), shows the display, graphics,
upscaling and controller settings on the game's page, and starts the game with `affogato-launcher --play`. Here it is a
template: put the project's name, repository and Title IDs in it (`check.ids`: the base game's and its update's), and keep
its `settings` the same as the launcher's rows (`setting_defs` in `launcher/src/app.cpp`).

Started by RecompLauncher (`RECOMPLAUNCHER=1`), the launcher does not look for updates, as RecompLauncher installs them,
and the settings, saves, logs (the last five runs) and shader caches are kept in the game folder's `recompdata/`
(`--data <folder>` or `AG_DATA` does the same anywhere; nothing is copied in from `config/` or `build/userdata`), while the
built game stays in `build/` and `targets/`. Big Picture mode starts the game borderless when `graphics.ini` says windowed,
and with Button prompts on Auto the prompts follow the controller RecompLauncher names until the game sees one.

## Still fitted to a game when starting out

None of this calls into a game any more, but some hooks and defaults **must be adapted or replaced** for each new project (see [`AGENTS.md`](AGENTS.md) and [`docs/SDK_VERSIONING.md`](docs/SDK_VERSIONING.md)):

- **Launcher & Settings UI (Generic Template — Customize for Your Game)**: `launcher/` and `runtime/pcmenu.c` ship with a neutral generic Affogato UI. Customize the branding, icons (`launcher/ui/img/icon.png`, `launcher/win32/launcher.ico`), styling, and game-specific build estimates for your title. Its name, app id and update address are set in `launcher/src/platform.h`; it does not update itself until `UPDATE_REPO` is set. Converted textures are switched off (`TEXTURES` in `launcher/src/app.cpp`) until a game's build tool has a `textures` command.
- **SDK Version (`docs/SDK_VERSIONING.md`)**: `sdklift_roots.txt`, `nvn_sdk.c`, `nvn_procs.rs`, and `tables.rs` default to nnSdk 13.3.2 / NVN 55.12 and must be verified against your game's `sdk.elf`.
- **Renderer (`runtime/nvn_vk_m4.c`, `nvn_vk_draw.c`, `nvn_vk_fsr.c`)**: film grain, HDR, the temporal upscalers (FSR 3.1, DLSS, FSR 4, XeSS, TAA) and frame generation find the scene by the game's tonemap and bloom stages (`game_stage_fx`) and by its camera (`game_fsr_*` in `game_shim_eh.c`). `GAME_SCENE_READER` finds the scene without shader hashes, `GAME_SCENE_LDR` is for one drawn in RGBA8. FSR 1, debanding, `color_depth = 16` and HUD upscaling work without a hook.
- **`graphics.ini` & `controllers.ini` game hooks**: `frame_rate` (arbitrary FPS), `cutscene_fps`, `model_lod`, `effects`, `film_grain`, `aspect_ratio`, `hud_area`, KBM default bindings, and in-game KBM/PlayStation/Xbox button prompts all need game-specific hooks and defaults.
- **Aspect ratio and HUD area**: the runtime sizes the window texture, the 16:9 targets, movies and the present for any shape, wider or narrower than 16:9; the game's camera, culling and HUD are its own hooks. Set `GAME_HAS_ASPECT` (and `GAME_ASPECT_TALLER`, `GAME_HAS_HUD_AREA`) in `game_options.h` to the way the game draws it, which also shows the rows. `runtime/aspect_shape.h` has the arithmetic for the hooks, `aspect_extra` in `runtime/r2_imports.c` the memory for larger targets, and `encode_bl` / `patch_word` in `agbuild/mod.rs` patch instructions.
- **Graphics presets**: Low, Medium, High and Ultra set the keys listed in `GAME_GFX_PRESETS` (`game_options.h`) together. The values are examples: measure the game's, keep Medium the file's defaults, and keep `graphics_preset` in `recomplauncher.json` the same.
- **Mouse spin, mash assist and coloured Xbox prompts**: the settings exist, the game's part does not. Their rows show once `GAME_HAS_MOUSE_SPIN`, `GAME_HAS_MASH_ASSIST` or `GAME_HAS_XBOX_COLOURED` is set in `game_options.h`; `game_shim_eh.c` says what to hook. Dead zone, camera inversion, rumble, HD rumble (a DualSense, through [RenHDrum](https://github.com/trzz1214/RenHDrum)) and gyro work without a hook.
- **Shadow resolution**: `shadow_scale` makes the shadow maps larger that `game_shadow_map` (`games/standin/runtime/nvn_vk_game_fx.h`) names; its row shows once `GAME_HAS_SHADOW_SCALE` is set in `game_options.h`.
- **Ambient occlusion**: `ambient_occlusion` (off by default) adds GTAO to a game without its own. It needs the scene and camera found as for FSR and an RGBA8 scene; `GAME_AO_UNIT` and `game_ao_opaque` (`games/standin/runtime/nvn_vk_game_fx.h`) are the game's part, `AG_AO=show` shows the result, and its rows show once `GAME_HAS_AO` is set in `game_options.h`.
- **RecompLauncher manifest (`recomplauncher.json`)**: the name, repository, Title IDs and program names in it are placeholders; add a row for each setting the game's hooks make work and give Language the game's list (`cargo test` compares the settings with the launcher's).
- **5.1 sound**: `audio_output = surround` hands the game's own 5.1 mix to the sound device. Its row shows once `GAME_HAS_SURROUND` is set in `game_options.h`, for a game that opens a 6-channel output; `volume` works without a hook.
- **Local wireless play over Steam or a LAN** (`docs/MULTIPLAYER.md`): off, with its settings hidden, until the game sets `GAME_MULTIPLAYER` in `games/standin/runtime/mp_game.h`, where its app id, packet magic, lobby code prefix and texts are too.
- **What the settings menus show of the game**: its languages, native render heights and which optional rows exist are in `games/standin/runtime/game_options.h`; the panel and the launcher both read it (after renaming the folder, update the `#include` in `launcher/src/app.cpp`).
- **Names**: `agbuild`, `affogato-game`, `affogato-launcher`, `libaffogato.so`, `libag_glslang.so`, `ag_host_main`, `affogato.window`, and the `AG_*` variables should be renamed to the target project.

## Licence and credits

GPL-3.0. The lifter and runtime come from [B2recomp](https://github.com/K0NL/B2recomp) (K0NL), which builds on
[ssbu-recomp](https://github.com/Denkishi/ssbu-recomp) (Denkishi). See [`NOTICE.md`](NOTICE.md) and [`LICENSE`](LICENSE).

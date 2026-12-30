# Affogato

<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/brand/affogato-lockup-dark.svg">
    <img src="docs/brand/affogato-lockup.svg" alt="Affogato" width="300">
  </picture>
</p>


The shared part of static recompilations of Nintendo Switch games on PC: the game's AArch64 code is translated to C on the
player's PC from their own dump and runs on a re-implemented system layer (threads, file system, input, audio, NVN on
Vulkan). A game's repository has Affogato as a git submodule at a released version, in `affogato/`, and holds one game folder
with what is true of that game only. A fix here reaches a game when its repository moves to the next version.

**No game code, game assets, Nintendo SDK code or keys are in this repository.** Everything derived from a dump is
generated locally into `targets/`, `build/`, `cache/` and `runtime/gen/`, which git ignores.

## Layout

| Folder | What |
|---|---|
| `tools/agbuild` | The build tool (Rust): checks the dump, converts NSO to ELF, lifts to C, compiles, links. [`tools/agbuild/README.md`](tools/agbuild/README.md) |
| `lifter/` | The lifter's history and licence (the code is `tools/agbuild/src/lifter`) |
| `runtime/` | The system layer the lifted code runs on: `nn::*` services, NVN on Vulkan / OpenGL, the in-game PC settings panel; and the defaults of a game's hooks |
| `launcher/` | One window to set up, build and play (C++17, SDL3, RmlUi). [`launcher/README.md`](launcher/README.md) |
| `docs/` | Porting and architecture guides, including [`docs/SDK_VERSIONING.md`](docs/SDK_VERSIONING.md) |
| `tests/`, `tools/lifter-check` | Tests of the shared code (`tests/run.sh` builds and runs the C ones) |
| `games/standin/` | The smallest game folder, built when Affogato is on its own (its tests, its releases): it accepts no dump and patches nothing |

The game folder, `games/<slug>/` in the game's repository, holds everything that is true of one game only. These are needed:

| In `games/<slug>/` | What |
|---|---|
| `runtime/project.h` | The names (`PROJECT_NAME`, `PROJECT_SLUG`, `PROJECT_ENV`, `PROJECT_REPO`; `PROJECT_LAUNCHER` and `PROJECT_PROGRAM` when the programs are not called `<slug>-launcher` and `<slug>-game`) and what the game has beyond the defaults: languages, native heights, its own frame rate (`GAME_FPS`), optional settings rows (`GAME_HAS_*`, `runtime/game_options.h`), on / off settings of its own (`GAME_SWITCHES`), local play (`GAME_MP_*`, `runtime/mp_game.h`) |
| `agbuild/mod.rs` | The dump it accepts (sizes, SHA-256, build IDs), the addresses the lifter sends to host functions (`HOST_OVERRIDES`), instruction patches (`patches`), its runtime sources and exports. Compiled into `agbuild` as `crate::game` |
| `lifter/` | Which SDK functions are lifted (`sdklift_*.txt`) and the counters scaled above 60 fps (`fps_counters.txt`) |
| `runtime/game_shim_eh.c` | The game library's own code: the `h_<name>` host versions of game functions, and what it exports to the runtime |
| `runtime/nvn_vk_store.c` | How the game's shader containers get into the store that is prepared before play |
| `runtime/prompts.c` | Dynamic button prompt atlas identification and in-place RGBA8 patching |

These are optional. A header is found when it is there, defines what it changes, and leaves the rest at the default:

| In `games/<slug>/` | What | Defaults |
|---|---|---|
| `runtime/game_fx.h` | What the renderer knows of the game: its tonemap (`FX_GRAIN`) and bloom downsample (`FX_DOWN`) stages, dither, shadow maps, bloom, scene format (`GAME_RT16_SCENE`: the scene kept in 16 bits), camera cuts, ambient occlusion, object matrices, its own HDR tonemap (`game_hdr_stage_text`), changes to its own stages (`game_stage_patch`) | `runtime/nvn_vk_game_fx.h` |
| `runtime/game_2d.h` | How the game's flat draws (HUD, full-screen passes, page and menu art) are placed in a picture that is not 16:9 | `runtime/nvn_vk_draw.c` |
| `runtime/game_rt.h` | Vulkan hardware ray tracing / path tracing hooks (pre-pass, G-buffer normal decode, shadow maps, deferred lights, materials) | `runtime/nvn_vk_game_rt.h` |
| `runtime/game_keys.h` | The actions, default keys and mouse camera of keyboard and mouse | `runtime/nnpad_sdl.c` |
| `runtime/game_panel.h` | The look of the in-game settings panel and the first-start screen; with `GAME_PANEL_ART`, pictures that move in it | `runtime/pcmenu.c` |
| `runtime/game_fs.h` | A data mod's single files laid over the game's own archives (`GAME_FS_ARCHIVES` in `project.h`) | `runtime/nnfs.c` |
| `runtime/game_hd_rumble.c` | An HD rumble backend in place of the shared DualSense and Switch Pro one, behind the functions of `runtime/nnpad_renhdrum.h` | `runtime/nnpad_renhdrum.c` |
| `runtime/runtime.prof` | A sample profile of the runtime in this game (`llvm-profgen` from `perf` branch samples, without the `.__uniq` suffixes): clang lays the runtime out and inlines by it | no profile |
| `launcher/ui/` | The launcher's own screens, once it has a `launcher.rml`; `LAUNCHER_FONTS` in `project.h` names further fonts | `launcher/ui/` |
| `launcher/launcher_art.h` | Pictures the launcher's screens draw in code (`game_picture`) | none |
| `launcher/launcher_app.h` | What those screens do beyond the shared ones (`struct GameApp`): variables, events, file dialogs | none |
| `launcher/launcher.ico` | The icon of the Windows programs | `launcher/win32/launcher.ico` |

`GAME_COMMANDS` in `project.h` names a function of the game that takes further `<slug>-game <main.elf> --command`s.

For a game that needs more than that, `project.h` also has: `GAME_NNSDK` (`docs/SDK_VERSIONING.md`), `GAME_IMPORTS` (a
function that registers the game's own SDK imports), `GAME_IMAGE_OPTIONS` (one that writes settings into the loaded program),
`GAME_PROMPT_TEXTURES` (`prompts.c` paints in the textures' own memory, `runtime/prompts.h`), `GAME_PAD_BIND_IN_PLAY`,
`GAME_SWITCHES` and `GAME_PAD_SWITCHES` (on and off settings of the game's own), `GAME_PAD_POLL`, `GAME_TEX_PACK_DIR` and
`GAME_FS_HOOKS` (calls into its sources), `GAME_TEXTURES_GB`, `GAME_SCALES`, `GAME_PAD_LAYOUTS` (button layouts of the game's
own), `GAME_STEPS` and `GAME_BUILTIN_MODS` (what the launcher shows of the game's own steps and mods), `GAME_PROGRAM_MISSING`
(what it says when another program of the application isn't built), `GAME_LIVE_ASPECT`
(`runtime/game_options.h` has all of these),
`PROJECT_APPIMAGE_DIR`, `PROJECT_APPIMAGE_NAME` and `PROJECT_PACK_EXT` (`runtime/project_names.h`). Its `agbuild/mod.rs` may
have `post_lift`, `edit_function`, `STEPS`, `command`, `verify_package`, the `texture*` functions, `native_edit` and
`RUNTIME_FLAGS` (`tools/agbuild/build.rs`, `game_hooks`, says what each is for).

## Starting a game

[`AGENTS.md`](AGENTS.md) has the whole list of what a finished port has. In short:

1. In the game's repository: `git submodule add https://github.com/Zexyen/Affogato affogato`, then `git -C affogato checkout <newest version tag>`.
2. Copy `affogato/games/standin` to `games/<slug>`, and `recomplauncher.json`, `config/`, `.gitignore` and `.gitattributes` to the top. Set the names in `runtime/project.h` and `NAME` in `agbuild/mod.rs`. Nothing inside `affogato/` is edited or renamed: the build tool, the launcher and the runtime take the names from `project.h`, and the one folder in `games/` that has one is the game.
3. Fill in the dump identity (`EXEFS`, `REQUIRED`, `ROMFS_FILES`, `ROMFS_MANIFEST`) and `is_game`. Until then `agbuild setup` stops at `verify`.
4. Adapt the SDK boundary if your game uses a different `nnSdk` version than 13.3.2 (see [`docs/SDK_VERSIONING.md`](docs/SDK_VERSIONING.md)).
5. Build the tool with `cargo build --release --manifest-path affogato/tools/agbuild/Cargo.toml` and run it from the repository's top: `agbuild smoke` builds the runtime and a stand-in program with no dump; `agbuild setup --dump <folder|.nup|.nsp|.xci>` builds a game (its README, "Steps"). `targets/`, `build/`, `cache/` and `config/` are at the repository's top, `runtime/gen/` is in `affogato/`.
6. Game fixes go in the game folder: an address in `HOST_OVERRIDES` and its `h_<name>` in `game_shim_eh.c`, more sources in `RUNTIME_SOURCES`. A fix every game needs goes into Affogato, and so does a hook the game folder lacks: with a default that keeps the other games as they are.
7. Give it the launcher and panel look, ultrawide, any frame rate, remapping, button prompts and HDR of `AGENTS.md`.

## Moving to a newer version

```
git -C affogato fetch --tags && git -C affogato checkout v0.13.1
```

Change the version in the game's `.github/workflows/release.yml` with it, build, play, and commit both. While Affogato is at
0.x, a new middle number can change a hook (the release's notes say which); a new last number does not.

## Releases

A game's `.github/workflows/release.yml` calls Affogato's ([its head comment](.github/workflows/release.yml) says what is in
the archives), so it is only this:

```yaml
name: Release
on: { push: { tags: ['v*'] }, workflow_dispatch: }
permissions: { contents: write }
jobs:
  release:
    uses: Zexyen/Affogato/.github/workflows/release.yml@v0.13.1   # the version affogato/ is at
```

A game with an Android app (its Gradle project and `build_deps.sh` in `android/`, as in
[Witch Time](https://github.com/Zexyen/Witch-Time/tree/main/android)) adds `with: { android: true }` under `uses`.

## RecompLauncher

[`recomplauncher.json`](recomplauncher.json) is in every release for [RecompLauncher](https://recomplauncher.com): the
player picks their `.nup` (no keys), their NSP/XCI file (with their `prod.keys`) or their extracted dump folder there and it
builds the game with no window (`<slug>-launcher --prepare`, with `agbuild setup`'s arguments), shows the display, graphics,
upscaling and controller settings on the game's page, and starts the game with `<slug>-launcher --play`. Here it is a
template: put the project's name, repository and Title IDs in it (`check.ids`: the base game's and its update's), and keep
its `settings` the same as the launcher's rows (`setting_defs` in `launcher/src/app.cpp`).

Started by RecompLauncher (`RECOMPLAUNCHER=1`), the launcher does not look for updates, as RecompLauncher installs them,
and the settings, saves, logs (the last five runs) and shader caches are kept in the game folder's `recompdata/`
(`--data <folder>` or `AG_DATA` does the same anywhere; nothing is copied in from `config/` or `build/userdata`), while the
built game stays in `build/` and `targets/`. Big Picture mode starts the game borderless when `graphics.ini` says windowed,
and with Button prompts on Auto the prompts follow the controller RecompLauncher names until the game sees one.

## Still fitted to a game when starting out

None of this calls into a game any more, but some hooks and defaults **must be adapted** in the game folder of each new project (see [`AGENTS.md`](AGENTS.md) and [`docs/SDK_VERSIONING.md`](docs/SDK_VERSIONING.md)):

- **Launcher & Settings UI (generic until the game has its own)**: `launcher/` and `runtime/pcmenu.c` ship with a neutral generic Affogato UI. The game's own goes in `games/<slug>/launcher/` and `games/<slug>/runtime/game_panel.h`. The launcher does not update itself until `PROJECT_REPO` is set. Converted textures are switched off until a game's `agbuild/mod.rs` finds its textures and `GAME_TEXTURES_GB` in `project.h` says how much space they take.
- **SDK Version (`docs/SDK_VERSIONING.md`)**: `sdklift_roots.txt`, `nvn_sdk.c`, `nvn_procs.rs`, and `tables.rs` default to nnSdk 13.3.2 / NVN 55.12 and must be verified against your game's `sdk.elf`.
- **Renderer (`runtime/nvn_vk_m4.c`, `nvn_vk_draw.c`, `nvn_vk_fsr.c`)**: film grain, HDR, the temporal upscalers (FSR 3.1, DLSS, FSR 4, XeSS, TAA) and frame generation find the scene by the game's tonemap and bloom stages (`game_stage_fx`) and by its camera (`game_fsr_*` in `game_shim_eh.c`). `GAME_SCENE_READER` finds the scene without shader hashes, `GAME_SCENE_LDR` is for one drawn in RGBA8. FSR 1, debanding, `color_depth = 16` and HUD upscaling work without a hook.
- **`graphics.ini` & `controllers.ini` game hooks**: `frame_rate` (arbitrary FPS), `cutscene_fps`, `model_lod`, `effects`, `film_grain`, `aspect_ratio`, `hud_area`, KBM default bindings, and in-game KBM/PlayStation/Xbox button prompts all need game-specific hooks and defaults.
- **Aspect ratio and HUD area**: the runtime sizes the window texture, the 16:9 targets, movies and the present for any shape, wider or narrower than 16:9; the game's camera, culling and HUD are its own hooks. Set `GAME_HAS_ASPECT` (and `GAME_ASPECT_TALLER`, `GAME_HAS_HUD_AREA`) in `project.h` to the way the game draws it, which also shows the rows. `runtime/aspect_shape.h` has the arithmetic for the hooks, `aspect_extra` in `runtime/r2_imports.c` the memory for larger targets, and `encode_bl` / `patch_word` in `agbuild/mod.rs` patch instructions.
- **Graphics presets**: Low, Medium, High and Ultra set the keys listed in `GAME_GFX_PRESETS` (`runtime/game_options.h`, changed in `project.h`) together. The values are examples: measure the game's, keep Medium the file's defaults, and keep `graphics_preset` in `recomplauncher.json` the same.
- **Mouse spin, mash assist and coloured Xbox prompts**: the settings exist, the game's part does not. Their rows show once `GAME_HAS_MOUSE_SPIN`, `GAME_HAS_MASH_ASSIST` or `GAME_HAS_XBOX_COLOURED` is set in `project.h`; `game_shim_eh.c` says what to hook. Dead zone, camera inversion, rumble, HD rumble (a DualSense or Switch Pro, through [RenHDrum](https://github.com/trzz1214/RenHDrum)) and gyro work without a hook.
- **Shadow resolution**: `shadow_scale` makes the shadow maps larger that `game_shadow_map` (`runtime/nvn_vk_game_fx.h`) names; its row shows once `GAME_HAS_SHADOW_SCALE` is set in `project.h`.
- **Ambient occlusion**: `ambient_occlusion` (off by default) adds GTAO to a game without its own. It needs the scene and camera found as for FSR and an RGBA8 scene; `GAME_AO_UNIT` and `game_ao_opaque` (`runtime/nvn_vk_game_fx.h`) are the game's part, `AG_AO=show` shows the result, and its rows show once `GAME_HAS_AO` is set in `project.h`.
- **RecompLauncher manifest (`recomplauncher.json`)**: the name, repository, Title IDs and program names in it are placeholders; add a row for each setting the game's hooks make work and give Language the game's list (`cargo test` compares the settings with the launcher's).
- **5.1 sound**: `audio_output = surround` hands the game's own 5.1 mix to the sound device. Its row shows once `GAME_HAS_SURROUND` is set in `project.h`, for a game that opens a 6-channel output; `volume` works without a hook.
- **Local wireless play over Steam or a LAN** (`docs/MULTIPLAYER.md`): off, with its settings hidden, until the game sets `GAME_MULTIPLAYER` in its `project.h`, with its app id, packet magic, lobby code prefix and texts (`runtime/mp_game.h` lists them).
- **What the settings menus show of the game**: its languages, native render heights and which optional rows exist come from its `project.h` over the defaults of `runtime/game_options.h`; the panel and the launcher both read them.

## Licence and credits

GPL-3.0. The lifter and runtime come from [B2recomp](https://github.com/K0NL/B2recomp) (K0NL), which builds on
[ssbu-recomp](https://github.com/Denkishi/ssbu-recomp) (Denkishi). See [`NOTICE.md`](NOTICE.md) and [`LICENSE`](LICENSE).

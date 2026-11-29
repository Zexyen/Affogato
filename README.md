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
| `tools/wtbuild` | The build tool (Rust): checks the dump, converts NSO to ELF, lifts to C, compiles, links. `tools/wtbuild/README.md` |
| `lifter/` | The lifter's history and licence (the code is `tools/wtbuild/src/lifter`) |
| `runtime/` | The system layer the lifted code runs on: nn::* services, NVN on Vulkan / OpenGL, the PC settings panel |
| `launcher/` | One window to set up, build and play (C++17, SDL3, RmlUi). `launcher/README.md` |
| `tests/`, `tools/lifter-check` | Tests of the shared code |
| `games/standin/` | The game folder, empty: it accepts no dump and patches nothing |

The game folder holds everything that is true of one game only:

| In `games/<game>/` | What |
|---|---|
| `wtbuild/mod.rs` | The dump it accepts (sizes, SHA-256, build IDs), the addresses the lifter sends to host functions (`HOST_OVERRIDES`), instruction patches (`patches`), its runtime sources and exports. Compiled into wtbuild as `crate::game` |
| `lifter/` | `sdklift_roots.txt`, `sdklift_install.txt` (SDK functions lifted from the player's sdk; written for nnSdk 13.3.2), `fps_counters.txt` |
| `runtime/game_shim_eh.c` | The game library's own code: the `h_<name>` host versions of game functions, and what it exports to the runtime |
| `runtime/language_pick.h` | The languages the game takes |
| `runtime/nvn_vk_game_fx.h` | Fragment stage hashes for the game's tonemap (`FX_GRAIN`) and bloom downsample (`FX_DOWN`) stages |
| `runtime/nvn_vk_store.c` | How the game's shader containers get into the store that is prepared before play |
| `runtime/prompts.c` | Dynamic button prompt atlas identification and in-place RGBA8 patching |

## Starting a game

See [`AGENTS.md`](AGENTS.md) (imported by [`CLAUDE.md`](CLAUDE.md)) for the full mandatory checklist applied automatically whenever a project is created from this template. In summary:

1. Create a repository from this template, rename `games/standin` to `games/<yours>`, and **rename all Witch Time & `WT` references** (`libwitchtime.so` -> `lib<Project>.so`, `witch-time-game`, `wtbuild`, `WT_*` env vars, symbols, workflows, and metadata) to match your project.
2. Point `tools/<buildtool>/src/main.rs` (`#[path = ...] mod game;`) at `games/<yours>` and set `NAME` in its `mod.rs`.
3. Fill in the dump identity (`EXEFS`, `REQUIRED`, `ROMFS_FILES`, `ROMFS_MANIFEST`) and `is_game`. Until then `<buildtool> setup` stops at `verify`.
4. `<buildtool> smoke` builds the runtime and a stand-in program with no dump; `<buildtool> setup --dump <folder>` builds a game.
5. Game fixes go in the game folder: an address in `HOST_OVERRIDES` and its `h_<name>` in `game_shim_eh.c`, more sources in `RUNTIME_SOURCES`, settings of its own as rows of `runtime/pcmenu.c`.
6. Complete the required PC feature set for every project derived from Affogato:
   - **Launcher & Settings UI (Temporary)**: mark the inherited `launcher/` and `runtime/pcmenu.c` UI as **Temporary** until redesigned to match the target game's art direction, fonts, layout, and build estimates.
   - **Ultrawide (UW) & Arbitrary FPS**: hook `aspect_ratio`, `hud_area`, arbitrary `frame_rate` caps/pacing, and real-time timers (`fps_counters.txt`).
   - **Keyboard & Controller Remapping + Dynamic In-Game Button Prompts**: ship game-appropriate KBM/controller defaults, UI remapping backed by `config/controllers.ini`, and live in-game button prompt switching matching KBM (remapped keys), PlayStation, Xbox, and Switch.
   - **HDR Support**: wire the target game's tonemap/post-process shaders into the Vulkan HDR10/scRGB pipeline so highlights extend to `hdr_peak` while HUD/menus stay at `hdr_paper_white`.

## Still fitted to the first game

None of this calls into a game any more, but it was written against one game and **must be adapted or replaced** for each new project (see [`AGENTS.md`](AGENTS.md)):

- **Launcher & Settings UI (Temporary — UI redesign required)**: `launcher/` and `runtime/pcmenu.c` still use Witch Time's clockwork/runic art (the wheel's rings spell the name in runes), fonts, and build-time / disk-space numbers. Treat them as temporary scaffolding and redesign them to match the target game. Its name, app id and update address are three defines in `launcher/src/platform.h`; it does not update itself until one is set. Converted textures are switched off (`TEXTURES` in `launcher/src/app.cpp`) until a game's build tool has a `textures` command.
- **Renderer (`runtime/nvn_vk_m4.c`, `nvn_vk_draw.c`, `nvn_vk_fsr.c`)**: film grain, the HDR tonemap shader hashes, ultrawide screen-filter handling, FSR's passes and the resolution scale find their places by that game's shaders and render-target sizes. Teach them the new game's shaders/targets for HDR, UW, and FSR (`game_fsr_*` in `game_shim_eh.c`).
- **`graphics.ini` & `controllers.ini` game hooks**: `frame_rate` (arbitrary FPS), `cutscene_fps`, `model_lod`, `film_grain`, `aspect_ratio`, `hud_area`, KBM default bindings, and in-game KBM/PlayStation/Xbox button prompts all need game-specific hooks and defaults.
- **Names**: `wtbuild`, `witch-time-game`, `libwitchtime.so`, `libwt_glslang.so`, `wt_host_main`, `witchtime.window`, and the `WT_*` variables must be renamed to the target project. The launcher is `recomp-launcher`.
- Comments say where a behaviour was found ("B3", "Bayonetta 3", `[witchtime]`): history, not conditions.

## Licence and credits

GPL-3.0. The lifter and runtime come from [B2recomp](https://github.com/K0NL/B2recomp) (K0NL), which builds on
[ssbu-recomp](https://github.com/Denkishi/ssbu-recomp) (Denkishi). See `NOTICE.md` and `LICENSE`.

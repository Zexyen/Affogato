# Affogato

A base for static recompilations of Nintendo Switch games on PC: the game's AArch64 code is translated to C on the
player's PC from their own dump and runs on a re-implemented system layer (threads, file system, input, audio, NVN on
Vulkan). It is meant to be used as a template: a new project starts from this repository and replaces the one game
folder.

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
| `games/bayonetta3/` | The one game built today: Witch Time (Bayonetta 3). Its README has the player's build instructions |

A game folder holds everything that is true of one game only:

| In `games/<game>/` | What |
|---|---|
| `wtbuild/mod.rs` | The dump it accepts (sizes, SHA-256, build IDs), the addresses the lifter patches or sends to host functions, the list of its runtime sources. Compiled into wtbuild as `crate::game` |
| `lifter/` | `sdklift_roots.txt`, `sdklift_install.txt` (SDK functions lifted from the player's sdk), `fps_counters.txt` |
| `runtime/` | Host code for this game: `game_shim_eh.c` (the `h_*` functions the lifter calls instead of game functions) and its helpers |
| `tests/`, `docs/` | Its tests, status and reverse-engineering notes |

## Starting another game

1. Create a repository from this template and copy `games/bayonetta3` to `games/<yours>`.
2. Point `tools/wtbuild/src/main.rs` (`#[path = ...] mod game;`) at it and set `NAME` in its `wtbuild/mod.rs`.
3. Replace the dump identity and empty the address tables (`HOST_OVERRIDES`, `UI_SIZE_SITES`, `UI_MARK_SITES`,
   `options_row_patches`, `lifter/fps_counters.txt`); `is_b3` decides whether they apply to a main.
4. `wtbuild smoke` builds the runtime and a stand-in game without any dump; `wtbuild setup --dump <folder>` builds a real one.

## Not split yet

The shared folders still carry Bayonetta 3 in places, and a second game will have to take these out as it meets them:

- `runtime/`: about 45 spots, mostly in `nvn_vk_m4.c` (film grain, tonemap and shader-archive handling keyed on the
  game's shader hashes), `nvn_vk_draw.c` and `nvn_vk_fsr.c` (its render-target sizes and passes), `pcmenu.c` and
  `nnpad_sdl.c` (its characters and actions), `nnfs.c` (its archives). They include the game's headers
  (`rebind.h`, `rs_pyramid.h`, `fsr_dither.h`, `language_pick.h`, `nvn_vk_store.c`) from the game folder.
- `launcher/`: the Witch Time name, art and release address, the picture-book step, and the settings rows.
- Names: `wtbuild`, `witch-time-game`, `libwitchtime.so` and the `WT_*` variables.
- `tools/wtbuild/src/setup.rs`: the `book` and `text` steps are Bayonetta 3's.

## Licence and credits

GPL-3.0. The lifter and runtime come from [B2recomp](https://github.com/K0NL/B2recomp) (K0NL), which builds on
[ssbu-recomp](https://github.com/Denkishi/ssbu-recomp) (Denkishi). See `NOTICE.md` and `LICENSE`.

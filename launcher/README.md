# The launcher

> **Generic UI:** The launcher UI (`launcher/ui/`, `launcher/ui/img/icon.png`, `launcher/win32/launcher.ico`) and matching in-game PC Settings drawer (`runtime/pcmenu.c`) ship with a neutral dark-slate Affogato baseline. A game gives them its own look from its game folder (below, and [`AGENTS.md`](../AGENTS.md)). `<slug>` and `<name>` here are `PROJECT_SLUG` and `PROJECT_NAME` of the game's `project.h`.

One window for setting up, building and playing: it checks your dump, runs the build with live progress, lists mods,
edits `config/graphics.ini` and `config/controllers.ini`, and then starts the game in the same window. C++17, SDL3 and
[RmlUi](https://github.com/mikke89/RmlUi) on SDL's GPU API. Linux and Windows; on macOS it builds (Homebrew's `sdl3`
and `freetype`), draws its screens with Metal, starts the game as `build/<slug>-game`, as on Windows, and is also
put in a bundle, `build/<name>.app` (`macos/make_app.sh`).

## A game's own launcher

The names (window title, app id, program, desktop entry, bundle) and the repository it updates itself from (`PROJECT_REPO`;
empty, it never looks) come from `games/<slug>/runtime/project.h`. In `games/<slug>/launcher/`, all of it optional:

- `ui/`: the screens, used in place of `launcher/ui` once there is a `launcher.rml`. It binds the same data model (`ag`, set
  up in `src/app.cpp`). Fonts it does not have come from `launcher/ui/fonts`; `LAUNCHER_FONTS` in `project.h` adds its own.
- `launcher_art.h`: `game_picture`, for `gen:` pictures of the game's own that are drawn in code (`src/ui_render.cpp`).
- `launcher_app.h`: `struct GameApp`, for what the screens do beyond the shared ones: its own variables, events, file dialogs
  and animation (`src/app.cpp` has the functions and what they are called for).
- `LAUNCHER_ROWS` in `project.h`: more rows of `setting_defs` (`src/app.cpp`), for settings of the launcher itself (`launcher.ini`).
- `launcher.ico`: the icon of the Windows programs.

`recomplauncher.json`, at the repository's top, has the name, the repository, the program and AppImage names and the game's
Title IDs for RecompLauncher.

## Build

Needs CMake 3.20+, a C++17 compiler, SDL3 3.2 or newer (with its CMake config) and FreeType. RmlUi 6.3 is fetched by
CMake, or pass `-DRMLUI_SOURCE_DIR=<checkout>` to build without network access.

```
cmake -S affogato/launcher -B build/launcher -G Ninja -DCMAKE_BUILD_TYPE=Release    # in Affogato itself: -S launcher
cmake --build build/launcher
./build/<slug>-launcher
```

On Windows it is cross-built with llvm-mingw (`-DCMAKE_TOOLCHAIN_FILE=<mingw toolchain>`, as the release workflow
does), statically linked but for `SDL3.dll`, and also makes the top-level `<slug>-launcher.exe`, a small program that starts
`build\<slug>-launcher.exe` (a zip cannot hold a link).

The program is written to `build/<slug>-launcher` and finds the repository from its own folder (or from `LAUNCHER_REPO`).
The screens are in `launcher/ui` or the game's `launcher/ui` (RML and RCSS) and are read at start, so they can be changed without rebuilding.

## Releases

`.github/workflows/release.yml` builds the launcher on Ubuntu 22.04 with SDL3 (`release-3.4.18`). Pushing a tag such
as `v0.1.0` publishes a release with `<name>-<tag>-linux-x86_64.tar.gz` (and `-linux-aarch64`, built the same way
on an ARM runner and never run on a device): the part of the repository a player's PC reads plus
`build/<slug>-launcher`, the `libSDL3.so.0` it uses, `build/agbuild` (the build tool, `tools/agbuild`), the runtime built
in CI (`prebuilt/`, with FFmpeg) and clang + lld (`deps/llvm`). Unpack it and run `./<slug>-launcher`. Building the game then
needs only a Vulkan driver and OpenGL from the system. The same folder is also attached as
`<name>-<tag>-<arch>.AppImage`: its first start copies it into a `<name>` folder beside the AppImage
(`~/.local/share/<name>` when that folder is read-only) and later starts play from there. Running the
workflow by hand only builds the archive and keeps it as a workflow artifact.

The same tag also publishes `<name>-<tag>-windows-x86_64.zip`, cross-built on Ubuntu with llvm-mingw and then tested
on a Windows runner (`agbuild smoke` against the runtime it ships): `<slug>-launcher.exe`, `build\<slug>-launcher.exe`, `SDL3.dll`,
`build\agbuild.exe`, the runtime (`prebuilt\`, with FFmpeg) and LLVM's Windows clang + lld (`deps\llvm`). It needs only a Vulkan
driver. `<name>-<tag>-macos-arm64.dmg` (and the same folder as a `.tar.gz`, which the launcher updates itself from) has the
launcher, its bundle and the build tool only: the Mac builds the runtime itself. Copy the folder out of the disk image first.

## How it works

- **Dump.** A folder with `exefs` and `romfs`, or the game's `.nup`, `.xci` or `.nsp` with, for the last two, `prod.keys`
  (filled in when `agbuild find-keys` finds one) and, when it is a file of its own, the update.
- **Build.** Runs `agbuild setup` (`build/agbuild` in a release, `tools/agbuild/target/release/agbuild` in a checkout,
  built with cargo first; the launcher says so when it is missing) and reads its `[i/10]` step lines and `build/logs/compile.log` for
  progress. Stop sends SIGTERM (on Windows it ends the build's job object); the next build resumes.
- **Button hints.** The footer shows the game's own prompts (`gen:glyph`, drawn by `runtime/prompt_art.h`): those of the
  device used last, or of `button_prompts` in `config/controllers.ini` when that names one (read at start).
- **Mods.** Listed with `agbuild mods-tree`; switches are written to `config/mods.ini` (the rules: `tools/agbuild/README.md`, "Mods"). Most code
  mods are built in once and then switch without a rebuild, at the next start or in the game (PC Settings, Mods); the
  others rebuild from the mods step. Data mods apply at the next start.
- **Settings.** The rows are `setting_defs` in `src/app.cpp`, the same as the in-game panel's (`runtime/pcmenu.c`) and
  `recomplauncher.json`'s. A row that needs a hook in the game stays hidden until the game's `project.h` says
  the game has it (`runtime/game_options.h`). Graphics preset (Low, Medium, High, Ultra) sets several rows at once from `GAME_GFX_PRESETS` in the same
  file and reads Custom when they match none.
- **Converted textures.** After a build that succeeds, `agbuild textures` runs on the build screen when `TEXTURES` is enabled in `src/app.cpp` unless `bc7_textures`
  is off or the drive lacks the room.
- **Play in the same window.** The runtime link step also makes `build/libaffogato.so`. The launcher loads it, hands its
  SDL window over (SDL global property `affogato.window`, which `runtime/display.c` adopts) and calls `ag_host_main`.
  When the game exits through `ExitProcess`, `plat_exit_hook` starts the launcher again (`<slug>-launcher --returned
  <code>`), unless the player closed the window or it was started with `--play`. If `libaffogato.so` is missing or fails to load, the launcher hides its
  window and runs `build/<slug>-game` instead. On Windows the game always runs that way, as
  `build\<slug>-game.exe` with its own window. Either way the game's output goes to `build/run/<slug>-game.log`, and the four runs before it stay
  beside it as `<slug>-game.1.log` to `.4.log`. Each start of the launcher itself writes `launcher.log` there (versions,
  drivers, why it stopped).
- **Data folder.** `--data <folder>`, else `AG_DATA`, else RecompLauncher's `RECOMPLAUNCHER_DATA`: the player's settings
  (`config/`), saves (`userdata/`), logs (`logs/`) and shader caches (`cache/`) go there, and the built game stays in
  `build/` and `targets/`. Nothing is copied in from `config/` or `build/userdata`.
- **Building with no window.** `<slug>-launcher --prepare <agbuild setup's arguments>` is the Build screen's build for
  RecompLauncher (`recomplauncher.json`): it prints `progress <0..1> <what>` lines, stops at SIGTERM and resumes at the
  next run, ends with the reason and a non-zero code when a step fails, and says so when the DLSS / FSR 4 / XeSS files that were
  ticked did not download.
- **Updates.** A release build (`AG_VERSION` `vX.Y.Z`) asks GitHub for the latest release at start (when `PROJECT_REPO` is set) and, if it is
  newer, offers "Update to vX.Y.Z" on the title menu. That downloads this platform's archive with the system's `curl`,
  checks it against the SHA-256 digest GitHub lists for it (`build/agbuild sha256`), unpacks it with `tar`,
  moves its files over the installed ones (keeping the player's `config/`) and starts the new launcher. Started by
  RecompLauncher (`RECOMPLAUNCHER=1`) it never looks: RecompLauncher installs the releases itself. Settings > General >
  Check for updates (`check_updates = off` in `config/launcher.ini`) turns the check off; the row shows once `PROJECT_REPO`
  is set.
- **Straight to the game.** `<slug>-launcher --play` (on Windows `<slug>-launcher.exe --play`) starts the game at once and ends
  when it does, for a Steam shortcut (Steam Deck game mode), Playnite, LaunchBox or a desktop entry.
- **Input.** Mouse, keyboard (arrows, Enter, Escape) and controllers (d-pad or stick, A/Cross select, B/Circle back;
  left and right change a setting).
- **Test aids.** `LAUNCHER_SHOT=<file.png>` writes a picture of the first screen and ends, the window never shown;
  `LAUNCHER_SCREEN` (`setup`, `build`, `mods`, `settings`) and `LAUNCHER_TAB` (a number) pick that screen,
  `LAUNCHER_SLOWMO=<n>` slows the animations, `LAUNCHER_BUILD_DEMO=<n>` shows n finished stages, and
  `LAUNCHER_NO_DIALOG` keeps a failed start from showing its message box on Windows.

Fonts in `ui/fonts` (Source Sans 3) are under the SIL Open Font License (`OFL-SourceSans3.txt`). The generic Affogato
icons (`ui/img/icon.png`, `win32/launcher.ico`) are original project assets.

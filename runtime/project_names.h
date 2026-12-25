/* The project's names, the shared code's way in: games/<slug>/runtime/project.h, and what follows from it when the game does
 * not say otherwise. The programs' names are read by tools/agbuild/build.rs, launcher/CMakeLists.txt and
 * scripts/release-env.sh too, with the same defaults. */
#ifndef PROJECT_NAMES_H
#define PROJECT_NAMES_H
#include "project.h"
#ifndef PROJECT_PROGRAM
#define PROJECT_PROGRAM PROJECT_SLUG "-game"         /* the game's program, in build/ */
#endif
#ifndef PROJECT_LAUNCHER
#define PROJECT_LAUNCHER PROJECT_SLUG "-launcher"    /* the launcher, which players start */
#endif
/* what the files of `agbuild textures` end in (index.<ext>, and the index starts with <EXT>I): a game whose players have packs of an older name keeps it */
#ifndef PROJECT_PACK_EXT
#define PROJECT_PACK_EXT "wtx"
#endif
/* PROJECT_APPIMAGE_DIR "name": only for a game whose AppImages kept the player's files in ~/.local/share/<name> before it
 * came to Affogato; the AppImage then unpacks there and not beside itself (launcher/linux/AppRun.in).
 * PROJECT_APPIMAGE_NAME "name": the folder beside the AppImage when it is not called PROJECT_NAME. */
#endif

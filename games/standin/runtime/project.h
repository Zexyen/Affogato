/* The project's identity and settings: the only header a game must have. The names are read by the runtime, the launcher (C++, resources, CMake) and agbuild (build.rs, which takes the
 * lines `#define PROJECT_X "..."` as they are). A project that depends on Affogato has its own in games/<slug>/runtime. */
#ifndef PROJECT_H
#define PROJECT_H
#define PROJECT_NAME "Affogato"          /* as the player sees it: window titles, messages, shortcuts */
#define PROJECT_SLUG "affogato"          /* the programs' names (<slug>-launcher, <slug>-game, if runtime/project_names.h is not told others), window and desktop ids */
#define PROJECT_ENV "AG"                 /* the players' variables: <PROJECT_ENV>_X is read as AG_X (project_env.h) */
#define PROJECT_REPO ""                  /* "owner/name" on GitHub whose releases the launcher updates from; empty: it never looks */

/* What the game has beyond the defaults goes here too: its languages, native heights and which optional rows it has
 * (GAME_HAS_*: runtime/game_options.h explains each), its local play (GAME_MP_*: runtime/mp_game.h). The stand-in has none. */
#endif

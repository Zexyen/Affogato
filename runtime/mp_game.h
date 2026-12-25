/* Local wireless play (nn::ldn) with other players over Steam lobbies or a LAN: all that is a game's (docs/MULTIPLAYER.md).
 * The defaults: a game sets its own in games/<slug>/runtime/project.h. The transport is mp_net.c. */
#ifndef MP_GAME_H
#define MP_GAME_H
#include "project_names.h"

/* 1 = the game's local play works over runtime/mp_net.c: the Multiplayer page and rows are there and the multiplayer option
 * counts. 0 = wireless is on and nobody is ever nearby, whatever the option or AG_MULTIPLAYER say. */
#ifndef GAME_MULTIPLAYER
#define GAME_MULTIPLAYER 0
#endif

/* What the multiplayer option is until the player changes it: "off", "steam" or "lan". */
#ifndef GAME_MP_DEFAULT
#define GAME_MP_DEFAULT "off"
#endif

/* Rooms are found by these: another game, or a version of this one that cannot play with it, needs others. */
#ifndef GAME_MP_ID
#define GAME_MP_ID           "standin_100"      /* the lobbies' "game" value: game and version */
#endif
#ifndef GAME_MP_KEYS
#define GAME_MP_KEYS         "ag_"              /* the start of every lobby data key */
#endif
#ifndef GAME_MP_MAGIC
#define GAME_MP_MAGIC        "AGMP"             /* the first 4 bytes of every packet */
#endif
#ifndef GAME_MP_CODE_PREFIX
#define GAME_MP_CODE_PREFIX  "AG-"              /* a lobby code: AG-1A2B3C..., ends in "-" */
#endif

#ifndef GAME_MP_MAX_CONSOLES
#define GAME_MP_MAX_CONSOLES 8                  /* most consoles in one room; 8 is the console's own limit */
#endif
#ifndef GAME_MP_LAN_PORT
#define GAME_MP_LAN_PORT     39886              /* first UDP port of LAN mode (it and the next 7) */
#endif
/* 480 is Valve's test app (Spacewar), which every Steam account may use. A game with a Steam app of its own puts it here. */
#ifndef GAME_MP_STEAM_APPID
#define GAME_MP_STEAM_APPID  480
#endif

#ifndef GAME_MP_WHERE
#define GAME_MP_WHERE        "local play"       /* where in the game's menus: "Open <this> to join" */
#endif
#endif

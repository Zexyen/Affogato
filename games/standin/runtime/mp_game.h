/* Local wireless play (nn::ldn) with other players over Steam lobbies or a LAN: all that is this game's, in one place
 * (docs/MULTIPLAYER.md). The transport is runtime/mp_net.c. Plain C and C++, no includes. */
#ifndef MP_GAME_H
#define MP_GAME_H

/* 1 = the game's local play works over runtime/mp_net.c: the Multiplayer page and rows are there and the multiplayer option
 * counts. 0 = wireless is on and nobody is ever nearby, whatever the option or AG_MULTIPLAYER say. */
#ifndef GAME_MULTIPLAYER
#define GAME_MULTIPLAYER 0
#endif

/* Rooms are found by these: another game, or a version of this one that cannot play with it, needs others. */
#define GAME_MP_ID           "standin_100"      /* the lobbies' "ag_game" value: game and version */
#define GAME_MP_MAGIC        "AGMP"             /* the first 4 bytes of every packet */
#define GAME_MP_CODE_PREFIX  "AG-"              /* a lobby code: AG-1A2B3C..., ends in "-" */

#define GAME_MP_MAX_CONSOLES 8                  /* most consoles in one room; 8 is the console's own limit */
#define GAME_MP_LAN_PORT     39886              /* first UDP port of LAN mode (it and the next 7) */
/* 480 is Valve's test app (Spacewar), which every Steam account may use. A game with a Steam app of its own puts it here. */
#define GAME_MP_STEAM_APPID  480

#define GAME_MP_WHERE        "local play"       /* where in the game's menus: "Open <this> to join" */
#endif

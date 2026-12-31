# Local wireless play over Steam or a LAN

A Switch game's local wireless play goes through `nn::ldn` (find, make and join a room) and UDP sockets of `nn::socket`
(usually Nintendo's Pia library on top). `runtime/mp_net.c` carries both between PCs, so a game that has local play gets
online play without any netcode of its own. It is **off by default**: until a game turns it on, wireless is on, nobody is
ever nearby, and the Multiplayer tab and rows are hidden.

A mode where everybody plays on one screen has no netcode in the game, and this does nothing for it.

## Turning it on for a game

Everything that is the game's own is in `games/<slug>/runtime/project.h`:

| Name | What it is |
|---|---|
| `GAME_MULTIPLAYER` | `1` turns it on: the `multiplayer` option counts, the tab in PC Settings and the launcher's rows are there |
| `GAME_MP_ID` | game and version (`mygame_100`): only rooms with the same value are listed |
| `GAME_MP_MAGIC` | the first 4 bytes of every packet |
| `GAME_MP_CODE_PREFIX` | how lobby codes start (`AG-`) |
| `GAME_MP_MAX_CONSOLES` | most consoles in a room, 2 to 8 |
| `GAME_MP_LAN_PORT` | first UDP port of LAN mode; two projects with different ones can run on the same PC |
| `GAME_MP_STEAM_APPID` | `480` (Valve's test app, Spacewar) or the game's own app |
| `GAME_MP_WHERE` | where in the game's menus local play is, for the texts |

Then:

1. Add the two rows of the launcher (`multiplayer`, `steam_lobby_privacy` in `setting_defs()`) to `recomplauncher.json`, with the
   same values and names.
2. Host a room and join it from a second copy on the same PC with `AG_MULTIPLAYER=lan`, then from another PC, then over Steam.
   `AG_MP_LOG=1` prints rooms, joins and packets.
3. Look for imports the game only calls in local play. The runtime answers `nn::ldn`, the sockets, and the SHA-1 and AES-128
   objects of `nn::crypto` that Pia uses. Lifted SDK code that calls through a table needs its targets as roots in
   `lifter/sdklift_roots.txt`; Luigi's Mansion 3 needed zlib's `deflate_stored`, `deflate_fast` and `deflate_slow`.
4. An option that changes the game's rules should step aside in a room: `mp_node_count()` is above 1 with others in it,
   `mp_is_host()` says whose rules hold (`runtime/mp_net.h`).

## How it works

- **Steam** (`multiplayer = steam`): a room is a Steam lobby, found by `ag_game = GAME_MP_ID`, with the game's `NetworkInfo` in its
  data. Joining, leaving and changes of the room go over `ISteamNetworkingMessages` channel 0 (reliable), the game's datagrams
  over channel 1. Valve's relay carries both, so no port has to be opened.
- **LAN** (`multiplayer = lan`): rooms are found by a UDP broadcast on `lan_port`, on this PC's next 7 ports (several copies on
  one PC) and at `lan_host` (a VPN that carries no broadcasts).
- In both, the consoles have the addresses 10.114.0.1 (the host) to 10.114.0.8, which exist only inside the runtime.
- Steam attaches when the game starts `nn::ldn`, when a lobby code is joined, or at the start with an invite waiting; not
  before, because Steam Input takes the controllers over once it does.

No Steamworks file is part of this repository, and none may go into a release: it is Valve's proprietary code and this
project is GPL-3.0. `runtime/steam_flat.h`
declares the few functions used, and the library is loaded at run time from, in this order, `AG_STEAM_API`, the game's
folders, and the player's own Steam games (64-bit, Steamworks SDK 1.50 or later; the path found is kept). `AG_STEAM_NO_SCAN=1`
skips the search. When none of those has a usable one, the game runs `agbuild runtimes --steam`, which downloads Valve's
library on the player's PC from a pinned commit of [Steamworks.NET](https://github.com/rlabrecque/Steamworks.NET) (Valve has
no public download of it), checks its SHA-256 and puts it in the install folder. It's tried once a run, only with
`multiplayer = steam`, and a copy the player put there is left alone. A build from source has no `agbuild` beside the game's
program, so run the command yourself there.

## For the player

1. Steam mode: Steam runs and is logged in. The library comes from one of your Steam games, or is downloaded the first
   time you open local play if none has it. If that fails, put `steam_api64.dll` (Linux `libsteam_api.so`, macOS
   `libsteam_api.dylib`) beside the game yourself. Spacewar doesn't help on Windows: it only has the 32-bit `steam_api.dll`. **Status** in PC Settings says what is missing, and opening local play again tries again.
2. PC Settings (F1) > Multiplayer > **Play over**: Steam or LAN.
3. Host: make a room in the game's local play. Then **Invite Steam friends** or **Copy lobby code**.
4. Join: accept the invite, or copy the code and choose **Join from clipboard**; then search for rooms in the game's local
   play. With LAN, or a public Steam room, searching is enough.

**Controllers on Windows.** With app 480, Spacewar's Steam Input profile can take the controller. If it stops responding: Steam >
Spacewar > Properties > Controller > Disable Steam Input, and the same on the game's own Steam shortcut if it has one.

The name shown to others is the Steam name while Steam is attached, else the system's user name; `AG_NICKNAME` wins.

## Options (`config/graphics.ini`)

| Key | Default | Environment | |
|---|---|---|---|
| `multiplayer` | `off` | `AG_MULTIPLAYER` | `off`, `steam`, `lan`; at once |
| `steam_lobby_privacy` | `friends` | | `friends`, `public`, `private`; at once |
| `steam_appid` | `auto` | `AG_STEAM_APPID` | next start |
| `lan_port` | `auto` | `AG_LAN_PORT` | next start |
| `lan_host` | | `AG_LAN_HOST` | `<address>[:<port>]` |
| | | `AG_JOIN_LOBBY` | a lobby code or id to join, as `+connect_lobby <id>` on the command line |

## Test

`tests/run.sh mp_net mp_off`: the codes, the room data, the SHA-1 and AES vectors and a LAN room between two processes; and that
it stays off without `GAME_MULTIPLAYER`.

/* What the settings menus show of the game: the panel (pcmenu.c) and the launcher (launcher/src/app.cpp) both read this file.
 * These are the defaults, each with what it means: a game sets its own in games/<slug>/runtime/project.h, which comes first.
 * Plain C and C++, no includes but string.h, project.h and mp_game.h.
 * A row that needs a hook in the game stays hidden in both until the game has the hook and says so here. */
#ifndef GAME_OPTIONS_H
#define GAME_OPTIONS_H
#include <string.h>
#include "project_names.h"
#include "mp_game.h"

/* The languages the game takes (its control data, or what its language tables accept): the nn::settings code and the name
 * shown, in the order of the Language row. language_pick.h chooses among them; the first is the answer for a system
 * language that is none of them. The stand-in's list is only an example. */
#ifndef GAME_LANGUAGES
#define GAME_LANGUAGES(X) \
    X("en-US", "English") X("fr", "French") X("de", "German") X("it", "Italian") X("es", "Spanish") X("ja", "Japanese") \
    X("ko", "Korean") X("zh-Hans", "Chinese (Simp.)") X("zh-Hant", "Chinese (Trad.)") X("ru", "Russian")
#endif

/* The game's own frames a second: what frame_rate is until the player changes it. Below 60 the game itself waits two or more
 * refreshes a frame (nvnWindowSetPresentInterval); a frame_rate above GAME_FPS takes that wait away, and the game must then
 * step by real time (its hooks: game_shim_eh.c, GAME_IMAGE_OPTIONS). */
#ifndef GAME_FPS
#define GAME_FPS 60
#endif
/* The rate in Hz of present interval iv (2 or more) at frame_rate `rate`, when that is not 60 (display.c). */
#ifndef GAME_INTERVAL_HZ
#define GAME_INTERVAL_HZ(iv, rate) (60 / (iv))
#endif
/* The frame rate the game is told of the movie file `name` with fps frames a second (nnmovie_mf.c), for a game that counts its
 * subtitles in frames. */
#ifndef GAME_MOVIE_FPS
#define GAME_MOVIE_FPS(name, fps) (fps)
#endif
#define GAME_STR_(x) #x
#define GAME_STR(x) GAME_STR_(x)
/* 0 = no Cutscene frame rate row, for a game that has one rate everywhere. */
#ifndef GAME_HAS_CUTSCENE_FPS
#define GAME_HAS_CUTSCENE_FPS 1
#endif

/* Things of the game the player can turn off: X(ID, "key", "Name", "the launcher's note", "the panel's help"). Each is a key of
 * graphics.ini, on by default, with a row under General in the panel and the launcher; the game's hooks ask
 * game_switch(GAME_SWITCH_ID) (gfx_options.h), which follows the player while the game runs. At most 32. */
#ifndef GAME_SWITCHES
#define GAME_SWITCHES(X)
#endif
#define GAME_SWITCH_ID_(id, key, name, note, help) GAME_SWITCH_##id,
enum { GAME_SWITCHES(GAME_SWITCH_ID_) GAME_SWITCH_COUNT };

/* The same for the controls: X(ID, "key", "Name", note, help), a key of controllers.ini's [general], off by default, with a row
 * under Controls; the game asks nnpad_game_switch(GAME_PAD_SWITCH_ID) (nnpad.h). */
#ifndef GAME_PAD_SWITCHES
#define GAME_PAD_SWITCHES(X)
#endif
#define GAME_PAD_SWITCH_ID_(id, key, name, note, help) GAME_PAD_SWITCH_##id,
enum { GAME_PAD_SWITCHES(GAME_PAD_SWITCH_ID_) GAME_PAD_SWITCH_COUNT };

/* GAME_INI "; text\r\n" "key = value\r\n" "\r\n": more keys for graphics.ini, without a row; the game reads them with gfx_ini_get. */

/* Calls into the game's own runtime sources, each there only when project.h names it:
 * GAME_PAD_POLL f        void f(void): every poll of player 1's pad, on the game's thread (nnhid.c).
 * GAME_TEX_PACK_DIR f    const char *f(void): a texture pack's folder that is tried before cache/bc7, relative to build/run; NULL
 *                        for none (nvn_gl.c).
 * GAME_FS_HOOKS 1        nnfs.c calls game_fs_prompt_mod(romfs) for the button prompt mod in use, and for every file
 *                        game_fs_opened(h, rel, path, save, write), game_fs_read(h, off, buf, n) with what was read, and
 *                        game_fs_closed(h).
 * GAME_FS_ARCHIVES 1     the game's folder has a game_fs.h, compiled as part of nnfs.c, whose game_fs_* functions (nnfs.c declares
 *                        them) read the game's archives with a data mod's single files laid over them. */

/* A pad page for a game whose remapping is its own (pcmenu.c): GAME_PAD_LAYOUTS "Name", "Name", ... one button layout each,
 * GAME_PAD_PRESETS "Name", ... what the Preset row offers. The page then shows the layout game_pad_button(who, slot) answers and
 * changes it with game_pad_bind(who, slot, button), game_pad_preset(who) and game_pad_preset_set(who, preset).
 * A settings screen of the game's own can use the panel's rows: pcmenu_key_get / _set / _hidden, pcmenu_note_for, and open the panel
 * with pcmenu_open or pcmenu_open_pad(who) (pcmenu.c). */

/* GAME_LIVE_ASPECT 1: the game library takes a new RECOMPS_ASPECT while the game runs, for a window that changes shape: a
 * foldable phone (display.c, nvn_vk_draw.c). Without it the shape stays the start's. */

/* Steps of the game's own in `agbuild setup` (STEPS in the game's agbuild/mod.rs), between link and check, for the launcher's
 * progress: X("name", weight beside the shared steps' 100 in all, "what it does, as a player reads it"). */
#ifndef GAME_STEPS
#define GAME_STEPS(X)
#endif

/* Mods that are part of the game's hooks: X("key", "Name", "the row's note"). The launcher's Mods screen lists them first; the game
 * reads config/mods.ini's [mods] key itself (mods_ini_get, nnfs.c). GAME_MODS_NOTE: a sentence after that screen's summary. */
#ifndef GAME_BUILTIN_MODS
#define GAME_BUILTIN_MODS(X)
#endif
#ifndef GAME_MODS_NOTE
#define GAME_MODS_NOTE ""
#endif

/* What the launcher's title says when the game starts another program of its application and that one isn't built. A game that
 * has one should name it here and say which dumps hold it, as the shared text can't. */
#ifndef GAME_PROGRAM_MISSING
#define GAME_PROGRAM_MISSING "This part of the game isn't built, your dump may not have it. Try another one with Change dump."
#endif

/* The disk space in GB of the textures `agbuild textures` converts (the game's agbuild/mod.rs finds them): the launcher then
 * makes them after a build and has their row under Graphics. 0: it does not. */
#ifndef GAME_TEXTURES_GB
#define GAME_TEXTURES_GB 0
#endif

/* 1 = the first start on a Steam Deck writes console_mode = handheld: the game's own picture there is 1280x720 and cheaper. */
#ifndef GAME_DECK_HANDHELD
#define GAME_DECK_HANDHELD 0
#endif

/* The height the game's 3D scene has at resolution_scale 1.0, docked and handheld: the Internal resolution row shows
 * "1.2 x (1296p)" from it. 0 = not measured yet: no height is shown. The Console mode row is there when the two differ
 * (a game that renders the same in both has nothing to choose). */
#ifndef GAME_NATIVE_H_DOCKED
#define GAME_NATIVE_H_DOCKED 0
#define GAME_NATIVE_H_HANDHELD 0
#endif

/* The picture's shape: how the game draws a screen of RECOMPS_ASPECT (aspect_ratio; ../../../runtime/aspect_shape.h).
 * 0: it does not, and the Aspect ratio and HUD area rows are not there. 1: its window texture takes the shape (2100x900), and its
 * 16:9 scene targets are made as much wider (runtime/nvn_vk_draw.c rs_xstretch). 2: it draws the shape into its own 16:9 window
 * texture, and the present shows that wider or narrower (rs_pic_xstretch): the projection must take ratios below 16:9 too, or
 * their picture is squeezed. GAME_ASPECT_TALLER 1 (with 1): narrower than 16:9 the window texture keeps its width and gets
 * taller (1600x1000), instead of keeping its height (1440x900): for a game with 16:9 views of a fixed size. */
#ifndef GAME_HAS_ASPECT
#define GAME_HAS_ASPECT 0
#endif
#ifndef GAME_ASPECT_TALLER
#define GAME_ASPECT_TALLER 0
#endif
/* 1 = the game's HUD follows hud_area (RECOMPS_HUD_CENTRE = 1: kept in 16:9; it changes while the game runs), with GAME_HAS_ASPECT */
#ifndef GAME_HAS_HUD_AREA
#define GAME_HAS_HUD_AREA 0
#endif

/* 1 = the game reads game_model_lod / game_effects (game_shim_eh.c): the Model detail and Effects rows are there. */
#ifndef GAME_HAS_MODEL_LOD
#define GAME_HAS_MODEL_LOD 0
#endif
#ifndef GAME_HAS_EFFECTS
#define GAME_HAS_EFFECTS 0
#endif

/* 1 = game_stage_fx (nvn_vk_game_fx.h) names the tone map as FX_GRAIN and its film grain is there to be left out (nvn_vk_m4.c):
 * the Film grain row is there. */
#ifndef GAME_HAS_FILM_GRAIN
#define GAME_HAS_FILM_GRAIN 0
#endif

/* What AG_VK_FLASHLOG is when it is not set (nvn_vk_flash.c): 0 = no search for white flashes, which reads a 16x9 copy of
 * every frame back. */
#ifndef GAME_FLASHLOG
#define GAME_FLASHLOG 1
#endif

/* 1 = the pad's button bindings count in play only and the game's menus keep their own buttons: the game's folder has
 * int prompts_in_play(void), 1 while no menu of the game is open (prompts.h; nnhid.c asks it at every poll). */
#ifndef GAME_PAD_BIND_IN_PLAY
#define GAME_PAD_BIND_IN_PLAY 0
#endif
/* 1 = nvn_vk_game_fx.h's game_shadow_map knows the game's shadow maps: the Shadow resolution row is there. */
#ifndef GAME_HAS_SHADOW_SCALE
#define GAME_HAS_SHADOW_SCALE 0
#endif
/* How much finer than the scene the fixed-size scene buffers (nvn_vk_draw.c rs_extra_class) are drawn at a scale of 1.0 or more.
 * 1 = the same scale as the scene. */
#ifndef GAME_RS_EXTRA_FACTOR
#define GAME_RS_EXTRA_FACTOR 1.0f
#endif

/* 1 = nvn_vk_ao.c draws on the game's scene (nvn_vk_game_fx.h GAME_AO_UNIT, game_ao_opaque): the Ambient occlusion rows are there. */
#ifndef GAME_HAS_AO
#define GAME_HAS_AO 0
#endif

/* 1 = the game takes game_mouse_spin / game_mash_assist (game_shim_eh.c), its prompts.c has coloured Xbox pictures
 * (nnpad_xbox_coloured): the Mouse spin, Mash assist and Xbox buttons rows are there. */
#ifndef GAME_HAS_MOUSE_SPIN
#define GAME_HAS_MOUSE_SPIN 0
#endif
#ifndef GAME_HAS_MASH_ASSIST
#define GAME_HAS_MASH_ASSIST 0
#endif
#ifndef GAME_HAS_XBOX_COLOURED
#define GAME_HAS_XBOX_COLOURED 0
#endif

/* 0 = the right stick turns no camera: no Invert camera rows. */
#ifndef GAME_HAS_CAMERA
#define GAME_HAS_CAMERA 1
#endif

/* 0 = no Swap confirm row, for a game that has the choice in its own options or where it does nothing useful (Storybook #17). */
#ifndef GAME_HAS_SWAP_CONFIRM
#define GAME_HAS_SWAP_CONFIRM 1
#endif

/* 1 = the game opens a 6-channel output (nn::audio::OpenDefaultAudioOut with 6 channels, "game asks ... 6 channels" in the
 * log) and mixes 5.1 itself: the Audio output row is there. A game that asks the sound settings first gets the channel count
 * from GetActiveAudioDeviceChannelCountForOutput (runtime/b3_imports.c); one that asks through another import needs its own
 * handler, which answers by audio_surround_wanted() (runtime/nnaudio.c). */
#ifndef GAME_HAS_SURROUND
#define GAME_HAS_SURROUND 0
#endif

/* The Graphics preset row (from Moon River #133): Low, Medium, High and Ultra set these keys of graphics.ini together and lock
 * nothing; a file that matches none is Custom. Medium is the file's defaults. Every value is one of its row's (runtime/pcmenu.c),
 * and a key whose row is not there is left out. The values are the stand-in's: measure the game's (its own height times the
 * scale; what model_lod and shadow_scale cost it), and keep recomplauncher.json's graphics_preset the same. */
#ifndef GAME_GFX_PRESETS
#define GAME_GFX_PRESETS(X) \
    X("resolution_scale",  "0.5",  "1.0",  "1.6",     "2.0") \
    X("shadow_scale",      "1",    "1",    "2",       "4") \
    X("hud_upscale",       "off",  "off",  "2x",      "4x") \
    X("deband",            "off",  "on",   "on",      "on") \
    X("ambient_occlusion", "off",  "off",  "on",      "on") \
    X("model_lod",         "game", "game", "highest", "highest")
#endif

/* The Internal resolution row's steps, in the panel and the launcher, times the game's own size. */
#ifndef GAME_SCALES
#define GAME_SCALES(X) X("0.4") X("0.5") X("0.6") X("0.75") X("0.8") X("1.0") X("1.2") X("1.6") X("2.0") X("2.4") X("3.0")
#endif

/* The mouse camera's default (controllers.ini [keyboard] mouse_camera): "on", "stick" or "off". */
#ifndef GAME_MOUSE_CAMERA_DEFAULT
#define GAME_MOUSE_CAMERA_DEFAULT "on"
#endif

/* 0 = no Ray tracing row, for a game whose passes nobody has named yet (runtime/nvn_vk_game_rt.h). */
#ifndef GAME_HAS_RAY_TRACING
#define GAME_HAS_RAY_TRACING 1
#endif

/* A row's name and help in the game's own words: X("key", "name", "help") for a key of runtime/pcmenu.c's k_rows, which the launcher's
 * settings share. An empty name or help keeps the row's own. */
#ifndef GAME_ROW_TEXTS
#define GAME_ROW_TEXTS(X)
#endif
static inline const char *game_row_text(const char *key, int help, const char *own) {
#define GAME_ROW_TEXT_(k, name, text) if (!strcmp(key, k)) { const char *t = help ? text : name; return t[0] ? t : own; }
    GAME_ROW_TEXTS(GAME_ROW_TEXT_)
#undef GAME_ROW_TEXT_
    (void)key; (void)help;
    return own;
}

/* 1 = the row is there. The option itself is read and written either way (runtime/gfx_options.c). */
static inline int game_row(const char *key) {
    if (!strcmp(key, "console_mode")) return GAME_NATIVE_H_DOCKED != GAME_NATIVE_H_HANDHELD;
    if (!strcmp(key, "cutscene_fps")) return GAME_HAS_CUTSCENE_FPS;
    if (!strcmp(key, "aspect_ratio")) return GAME_HAS_ASPECT != 0;
    if (!strcmp(key, "hud_area")) return GAME_HAS_ASPECT && GAME_HAS_HUD_AREA;
    if (!strcmp(key, "model_lod")) return GAME_HAS_MODEL_LOD;
    if (!strcmp(key, "effects")) return GAME_HAS_EFFECTS;
    if (!strcmp(key, "film_grain")) return GAME_HAS_FILM_GRAIN;
    if (!strcmp(key, "shadow_scale")) return GAME_HAS_SHADOW_SCALE;
    if (!strcmp(key, "ambient_occlusion")) return GAME_HAS_AO;
    if (!strcmp(key, "ambient_occlusion_strength")) return GAME_HAS_AO;
    if (!strcmp(key, "ambient_occlusion_radius")) return GAME_HAS_AO;
    if (!strcmp(key, "mouse_spin")) return GAME_HAS_MOUSE_SPIN;
    if (!strcmp(key, "mash_assist")) return GAME_HAS_MASH_ASSIST;
    if (!strcmp(key, "audio_output")) return GAME_HAS_SURROUND;
    if (!strcmp(key, "multiplayer")) return GAME_MULTIPLAYER;
    if (!strcmp(key, "steam_lobby_privacy")) return GAME_MULTIPLAYER;
    if (!strcmp(key, "xbox_buttons")) return GAME_HAS_XBOX_COLOURED;
    if (!strcmp(key, "ray_tracing")) return GAME_HAS_RAY_TRACING;
    if (!strcmp(key, "invert_camera_x")) return GAME_HAS_CAMERA;
    if (!strcmp(key, "invert_camera_y")) return GAME_HAS_CAMERA;
    if (!strcmp(key, "swap_confirm")) return GAME_HAS_SWAP_CONFIRM;
    return 1;
}
#endif

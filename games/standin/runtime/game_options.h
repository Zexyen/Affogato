/* What the settings menus show of this game: the panel (runtime/pcmenu.c) and the launcher (launcher/src/app.cpp) both
 * read this file, so a game sets it in one place. Plain C and C++, no includes but string.h.
 * A row that needs a hook in the game stays hidden in both until the game has the hook and says so here. */
#ifndef GAME_OPTIONS_H
#define GAME_OPTIONS_H
#include <string.h>

/* The languages the game takes (its control data, or what its language tables accept): the nn::settings code and the name
 * shown, in the order of the Language row. language_pick.h chooses among them; the first is the answer for a system
 * language that is none of them. The stand-in's list is only an example. */
#ifndef GAME_LANGUAGES
#define GAME_LANGUAGES(X) \
    X("en-US", "English") X("fr", "French") X("de", "German") X("it", "Italian") X("es", "Spanish") X("ja", "Japanese") \
    X("ko", "Korean") X("zh-Hans", "Chinese (Simp.)") X("zh-Hant", "Chinese (Trad.)") X("ru", "Russian")
#endif

/* The height the game's 3D scene has at resolution_scale 1.0, docked and handheld: the Internal resolution row shows
 * "1.2 x (1296p)" from it. 0 = not measured yet: no height is shown. The Console mode row is there when the two differ
 * (a game that renders the same in both has nothing to choose). */
#ifndef GAME_NATIVE_H_DOCKED
#define GAME_NATIVE_H_DOCKED 0
#define GAME_NATIVE_H_HANDHELD 0
#endif

/* 1 = the game reads game_model_lod / game_effects (game_shim_eh.c): the Model detail and Effects rows are there. */
#ifndef GAME_HAS_MODEL_LOD
#define GAME_HAS_MODEL_LOD 0
#endif
#ifndef GAME_HAS_EFFECTS
#define GAME_HAS_EFFECTS 0
#endif

/* 1 = nvn_vk_game_fx.h's game_shadow_map knows the game's shadow maps: the Shadow resolution row is there. */
#ifndef GAME_HAS_SHADOW_SCALE
#define GAME_HAS_SHADOW_SCALE 0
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

/* 1 = the game opens a 6-channel output (nn::audio::OpenDefaultAudioOut with 6 channels, "game asks ... 6 channels" in the
 * log) and mixes 5.1 itself: the Audio output row is there. A game that asks the sound settings first gets the channel count
 * from GetActiveAudioDeviceChannelCountForOutput (runtime/b3_imports.c); one that asks through another import needs its own
 * handler, which answers by audio_surround_wanted() (runtime/nnaudio.c). */
#ifndef GAME_HAS_SURROUND
#define GAME_HAS_SURROUND 0
#endif

/* 1 = the row is there. The option itself is read and written either way (runtime/gfx_options.c). */
static inline int game_row(const char *key) {
    if (!strcmp(key, "console_mode")) return GAME_NATIVE_H_DOCKED != GAME_NATIVE_H_HANDHELD;
    if (!strcmp(key, "model_lod")) return GAME_HAS_MODEL_LOD;
    if (!strcmp(key, "effects")) return GAME_HAS_EFFECTS;
    if (!strcmp(key, "shadow_scale")) return GAME_HAS_SHADOW_SCALE;
    if (!strncmp(key, "ambient_occlusion", 17)) return GAME_HAS_AO;
    if (!strcmp(key, "mouse_spin")) return GAME_HAS_MOUSE_SPIN;
    if (!strcmp(key, "mash_assist")) return GAME_HAS_MASH_ASSIST;
    if (!strcmp(key, "audio_output")) return GAME_HAS_SURROUND;
    if (!strcmp(key, "xbox_buttons")) return GAME_HAS_XBOX_COLOURED;
    return 1;
}
#endif

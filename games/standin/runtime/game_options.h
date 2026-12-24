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

/* 1 = the row is there. The option itself is read and written either way (runtime/gfx_options.c). */
static inline int game_row(const char *key) {
    if (!strcmp(key, "console_mode")) return GAME_NATIVE_H_DOCKED != GAME_NATIVE_H_HANDHELD;
    if (!strcmp(key, "model_lod")) return GAME_HAS_MODEL_LOD;
    if (!strcmp(key, "effects")) return GAME_HAS_EFFECTS;
    return 1;
}
#endif

/* Dynamic in-game button prompt icons (PlayStation / Xbox / Keyboard & Mouse / Switch).
 * Implemented per game in games/<name>/runtime/prompts.c and hooked from runtime/nvn_gl.c. */
#ifndef PROMPTS_H
#define PROMPTS_H
#include <stddef.h>
#include <stdint.h>
#include "project_names.h"

/* State key for an identified prompt atlas. Changes whenever the active prompt family,
 * face-button layout, or relevant keyboard/mouse bindings change, triggering a live re-upload. */
uint64_t prompts_state_key(int atlas_id);

/* Identify an unmodified game button-prompt texture from its NVN metadata and swizzled bytes.
 * Returns a positive atlas id if recognized, or 0 for all other textures (including user mods). */
int prompts_identify(int nvn_format, int w, int h, int levels, int layers, size_t data_size, const uint8_t *swizzled);

/* Returns non-zero if this identified atlas currently needs RGBA-level patching (used for
 * compressed atlases like ASTC4 so they skip pre-decoded caches only when patching is active). */
int prompts_needs_rgba_patch(int atlas_id);

/* Patch an identified atlas's level-0 linear RGBA8 pixel buffer in-place before GPU upload. */
void prompts_patch(int atlas_id, uint8_t *linear_rgba, int w, int h, int nvn_format);

/* 1 (project.h) = the game's prompts.c also draws into the textures' own memory, as the game writes them, and has these: for
 * pictures an upload cannot tell apart by size alone, such as the pages of a font that the game fills glyph by glyph. */
#ifndef GAME_PROMPT_TEXTURES
#define GAME_PROMPT_TEXTURES 0
#endif
#if GAME_PROMPT_TEXTURES
struct TexLayout;
void prompts_texture(uint8_t *mem, const uint8_t *limit, const struct TexLayout *L);   /* nvn_gl.c: the game made a texture here */
void prompts_texture_gone(const uint8_t *mem);         /* it is finalized */
void prompts_tick(void);                               /* nnhid.c, player 1's pad poll: repaint what the device in use or the settings changed */
#endif

int prompts_in_play(void);                              /* GAME_PAD_BIND_IN_PLAY (game_options.h): 1 while no menu of the game is open */

#endif

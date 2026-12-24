/* Game-specific fragment stage classification (included by runtime/nvn_vk_m4.c before stage_fx).
 * Return FX_GRAIN for the game's tonemap / film-grain stage(s), FX_DOWN for the bloom first downsample
 * stage(s) that read the finished scene buffer, or 0 for all other stages.
 * This is the stand-in: it recognizes no game shaders. */
static int game_stage_fx(uint64_t h) {
    (void)h;
    return 0;
}

/* The game's screen-door dither, if it has one: the fragment texture unit at which its fading objects' stages read a 64 x 64
 * pattern by pixel position (-1: none). At a resolution scale that pattern is read at the image's own pixels (nvn_vk_draw.c
 * g_fs_small), and while FSR runs it gets another phase each frame (nvn_vk_fsr.c fsr_dither_view). 14 is where PlatinumGames'
 * engine (ZMap_*) and Storybook have it. */
#define GAME_DITHER_UNIT 14
/* 0: the pattern stays on the game's pixel grid at any scale. Set it when a depth pre-pass samples the pattern alone and the colour
 * pass that follows tests for EQUAL depth and samples a screen image as well: they would discard different pixels (flicker). */
#define GAME_DITHER_OWN_PIXELS 1

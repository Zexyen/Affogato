#ifndef NVN_VK_GAME_FX_H
#define NVN_VK_GAME_FX_H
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

/* The smallest scale of the game's own size an upscaler's quality mode may draw the scene at (nvn_vk_draw.c rs_scale). Set it to
 * 1.0f when the game stores images pixel by pixel from its draws (a raster smaller than the game's leaves texels out), and
 * give the settings texts the size it then never goes below. */
#define GAME_RS_FLOOR 0.25f

/* A camera that moved further than this between two frames, in the game's units, is taken for a cut and the upscaler's history
 * starts again (nvn_vk_fsr.c fsr_cut; a turn of more than 25 degrees is one too). The log says what each guessed cut measured:
 * raise it when ordinary play trips it (one game's camera moves 5 to 11 units a frame and needed 100). */
#define GAME_CUT_DISTANCE 5.0f
#endif

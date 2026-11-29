/* Game-specific fragment stage classification (included by runtime/nvn_vk_m4.c before stage_fx).
 * Return FX_GRAIN for the game's tonemap / film-grain stage(s), FX_DOWN for the bloom first downsample
 * stage(s) that read the finished scene buffer, or 0 for all other stages.
 * This is the stand-in: it recognizes no game shaders. */
static int game_stage_fx(uint64_t h) {
    (void)h;
    return 0;
}

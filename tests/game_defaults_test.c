/* A game's own defaults and switches in graphics.ini (runtime/game_options.h GAME_FPS, GAME_SWITCHES, GAME_DECK_HANDHELD,
 * mp_game.h GAME_MP_DEFAULT), as a 30 fps game with two switches has them. Run by tests/run.sh with an empty folder. */
#define GAME_FPS 30
#define GAME_DECK_HANDHELD 1
#define GAME_MP_DEFAULT "steam"
#define GAME_SWITCHES(X) X(HUD, "hud", "HUD", "note", "Off: no HUD.") X(TIMER, "timer", "Timer", "note", "Off: it stands still.")
#include "gfx_options.c"
#include <assert.h>
int main(int argc, char **argv) {
    char p[MAX_PATH], v[32];
    assert(argc > 1);
    snprintf(p, sizeof p, "%s/graphics.ini", argv[1]);
    setenv("AG_GRAPHICS_CONFIG", p, 1); setenv("SteamDeck", "1", 1);
    const GfxOptions *o = gfx_options();
    assert(o->frame_rate == 30 && gfx_pace_rate() == 60);      /* the game's own wait makes the 30 of the 60 Hz ticks */
    assert(o->handheld && o->multiplayer == 1 && game_switch(GAME_SWITCH_HUD) && game_switch(GAME_SWITCH_TIMER));
    assert(gfx_ini_get("frame_rate", v, sizeof v) && !strcmp(v, "30") && gfx_ini_get("timer", v, sizeof v) && !strcmp(v, "on"));
    assert(gfx_option_set("timer", "off") && game_switch(GAME_SWITCH_HUD) && !game_switch(GAME_SWITCH_TIMER));
    assert(gfx_option_set("timer", "on") && gfx_option_set("hud", "off") && !game_switch(GAME_SWITCH_HUD) && game_switch(GAME_SWITCH_TIMER));
    assert(!gfx_ini_refresh(p));      /* its own text: nothing to add */
    printf("game_defaults: ok\n");
    return 0;
}

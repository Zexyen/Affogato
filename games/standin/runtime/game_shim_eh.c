/* The game's side of the shim: runtime/game_shim_eh.h has the shared part and every variable the runtime imports. */
#include "game_shim_eh.h"

/* Host versions of game functions go here: the lifter sends the direct calls of an address listed in HOST_OVERRIDES
 * (../agbuild/mod.rs) to h_<name>(Ctx *c), defined in this file. The stand-in has none.
 *
 * A game whose job system waits for its other threads in a loop of its own (not nn::os::SleepThread(0), which does it already)
 * burns a host core there: an override of the wait, or of the try-to-run that found nothing, calls
 *     void os_idle_poll(void);          (runtime/os_threads.c: yields, then sleeps 20 us a time; Linux)
 * each time round (from Hotel Luigi #182). */

/* Frame counters (fps_ci, fps_cf, fps_fs, fps_census): what the lifted code calls once ../lifter/fps_counters.txt lists a site
 * or the lift is a census build. A game's host override of its frame clock calls fps_counters_tick(c, step) after the clock's
 * own function, once per update, with the update's step (1.0 = one 60 Hz frame). Without that call every counter moves as made. */
#include "fps_counters.h"

/* Another picture shape than 16:9 (aspect_ratio; from Storybook #6, Hotel Luigi #169): runtime/aspect_shape.h has the shape asked
 * for and the arithmetic; a game's host overrides (HOST_OVERRIDES, or a patched instruction: ../agbuild/mod.rs encode_bl) put it in
 * at these places. The addresses are the game's to find:
 *   - the graphics start: the window texture's size and the pool of screen-sized targets (aspect_dims), the heap they come from
 *     (aspect_mem; tell the game of the memory in runtime/r2_imports.c aspect_extra), and the window's crop each frame;
 *   - every camera of the screen: aspect = aspect_want(), vertical angle = aspect_fov_y(). BOTH directions, 21:9 and 16:10: a
 *     hook that ignores shapes narrower than 16:9 gives a squeezed picture there. Its culling frustum takes the same values;
 *   - the 2D interface's projection (aspect_ortho), its full-screen pieces (fades, backgrounds) and its corners: hud_area is
 *     RECOMPS_HUD_CENTRE = 1 (16:9) or not (screen), and changes while the game runs: read it each time.
 * Then set GAME_HAS_ASPECT and GAME_HAS_HUD_AREA in game_options.h: the rows show. A movie in a window texture that is not 16:9 is
 * kept in a 16:9 box by the runtime (nvn_vk_draw.c g_movie_draw), as the projection above places it. */

/* [affogato] The mouse turns the game's camera itself (from Witch Time #405): as a right stick it has the camera's dead zone
 * and top speed. nnhid.c adds the mouse's movement to game_mouse_cam as an angle (microradians: right, up) while
 * game_mouse_cam_live says a camera took it in the frame before; elsewhere the mouse stays the right stick. A game calls
 * mouse_cam from two places in its camera's stick function: site 0, the stick just loaded (here a moving mouse puts a
 * resting stick just past the dead zone, so the camera knows it is being steered), and site 1, the frame's pitch and yaw
 * from the stick ready (the mouse's angle is added before the camera's own rules: lock-on, inverts, pitch limits); and
 * mouse_cam_tick once a frame from its per-frame host override. The registers below are Witch Time's (0x710063c148: s1 x,
 * s0 y, +-1000, dead zone 200; pitch s9, yaw s0): a game changes them to its own. This lifter has no per-instruction call
 * sites yet (Witch Time: tools/wtbuild/src/lifter/eh.rs FPS_EASE_SITES), only HOST_OVERRIDES. The stand-in calls
 * neither, so game_mouse_cam_live stays 0 and the mouse is the right stick. */
static int g_mouse_cam_ran;
void mouse_cam(Ctx *c, int site) {
    if (site == 0) {
        if ((game_mouse_cam[0] | game_mouse_cam[1]) && __builtin_fabsf(c->v[1].f[0]) <= 200.0f && __builtin_fabsf(c->v[0].f[0]) <= 200.0f) c->v[1].f[0] = 200.0001f;
        return;
    }
    g_mouse_cam_ran = 1;
    c->v[0].f[0] += (float)__atomic_exchange_n(&game_mouse_cam[0], 0, __ATOMIC_RELAXED) * 1e-6f;
    c->v[9].f[0] -= (float)__atomic_exchange_n(&game_mouse_cam[1], 0, __ATOMIC_RELAXED) * 1e-6f;     /* the stick's up is a negative pitch here */
}
void mouse_cam_tick(void) {                                  /* once a frame: an angle no camera took is dropped, not kept for later */
    if (!(game_mouse_cam_live = g_mouse_cam_ran)) game_mouse_cam[0] = game_mouse_cam[1] = 0;
    g_mouse_cam_ran = 0;
}

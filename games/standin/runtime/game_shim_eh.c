/* Shim of the game DLL generated WITH landing-pad resume entries (tools/agbuild/src/lifter/eh.rs).
 * Everything of game_shim.c, plus what the exception unwinder needs from main: the resume table, and the host's
 * nro_catch_call for the functions that have a catch handler. The host finds game_eh_bind with GetProcAddress
 * (nncxxrt.c), so an exe works with either kind of DLL. */
#include "game_shim.c"

typedef struct { uint64_t lp; void (*fn)(Ctx *, uint64_t); } NroResume;
extern const NroResume resume_table_main[];
extern const int resume_count_main;

static void (*host_catch_call)(Ctx *, void (*)(Ctx *, uint64_t));
void nro_catch_call(Ctx *c, void (*body)(Ctx *, uint64_t)) { host_catch_call(c, body); }

__declspec(dllexport) void game_eh_bind(void (*catch_call)(Ctx *, void (*)(Ctx *, uint64_t)), const NroResume **table, int *count) {
    host_catch_call = catch_call;
    *table = resume_table_main;
    *count = resume_count_main;
}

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

/* Cutscene frame rate override (30 or 60; runtime/pcmenu.c updates this live). A game's frame clock hook reads it: scene_step.h
 * has the step of a scene's frame at any rate, step_whole.h whole steps for a game that keeps more than one cutscene time. */
__declspec(dllexport) volatile int game_cutscene_fps;

/* The ticks a second display.c releases the game at now: frame_rate, or frame generation's cap from 60 up to it (0 = not
 * yet). A frame clock hook that gives a fixed-step scene an even step takes the rate from here, not from AG_PACE_RATE:
 *     rate > 60 && game_pace_hz >= 60 && game_pace_hz < rate ? game_pace_hz : rate
 * frame_rate is 30 .. 960 (RECOMPS_TARGET_FPS): below 60 as above it the hook makes the step the real time a frame took, else
 * a game that steps 1/60 s a frame runs slow at 40. */
__declspec(dllexport) volatile int game_pace_hz;

/* Model detail (model_lod = game | highest) and Effects (effects = game | reduced): 0 = not read yet, 1 the game's own,
 * 2 highest / reduced; runtime/pcmenu.c changes them live. A host override of the function that picks a mesh's level of
 * detail, and of the one that starts an effect, reads its variable each call and takes the first value from the environment:
 *     if (!game_model_lod) { const char *e = getenv("AG_MODEL_LOD"); game_model_lod = e && !strcmp(e, "highest") ? 2 : 1; }
 * (AG_EFFECTS = reduced the same way). Set GAME_HAS_MODEL_LOD / GAME_HAS_EFFECTS in game_options.h then: the rows show. */
__declspec(dllexport) volatile int game_model_lod, game_effects;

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

/* What the runtime's FSR pass (runtime/nvn_vk_fsr.c) tells the game while it runs: the scene image's size (0 = off) and
 * AMD's jitter phase count. A game that supports FSR shifts its projection by them, each frame, in a host override. */
__declspec(dllexport) volatile int game_fsr_w, game_fsr_h, game_fsr_phases;

/* The scale the scene is drawn at (runtime/nvn_vk_draw.c rs_scale: resolution_scale over the upscaler's ratio; 1 = the
 * game's own size). A game with temporal anti-aliasing of its own divides its projection jitter by it in a host override:
 * a jitter counted in the game's pixels is several pixels of a scaled image, and still pictures tremble. */
__declspec(dllexport) volatile float game_rs_sx = 1.0f, game_rs_sy = 1.0f;

/* Motion vectors for moving objects (runtime/nvn_vk_fsr.c fsr_mv_last): by the address of an object's constant-buffer
 * slot this frame, the slot it used last frame. A game fills it from a host override of its upload; empty, objects keep
 * the camera's vector. */
typedef struct { volatile uint64_t dst, prev; } GameMvPair;
__declspec(dllexport) GameMvPair game_mv_pairs[1 << 16];

/* Per-submission main 3D scene camera matrices in column-vector row-major order:
 * [0..15] view, [16..31] jittered projection, [32..47] view-projection, [48..63] inverse view.
 * A game's camera hook writes game_cam_ring[(game_cam_seq + 1) & 15] then increments game_cam_seq so FSR and
 * hardware ray tracing (runtime/nvn_vk_rt.c) always read the exact camera that drew each submission. */
typedef struct { float m[64]; } GameCam;
__declspec(dllexport) GameCam game_cam_ring[16];
__declspec(dllexport) volatile uint64_t game_cam_seq;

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
__declspec(dllexport) volatile int game_mouse_cam[2], game_mouse_cam_live;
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

/* [affogato] Circling the mouse as a spun left stick (from Witch Time #334, #430): nnhid.c sets game_mouse_spin (+1 clockwise,
 * -1 the other way, 0 none) and adds the angle turned to game_mouse_spin_mrad while mouse_spin.h sees circles. A game takes them
 * once a frame, before it reads its pad, and only where it wants a spin (a prompt, a wheel), so the camera is never touched:
 *     #define MOUSE_SPIN_PAD_ONLY
 *     #include "mouse_spin.h"
 *     mouse_spin_pad_step(&pad, game_mouse_spin, __atomic_exchange_n(&game_mouse_spin_mrad, 0, __ATOMIC_RELAXED), &x, &y, &held, &pressed)
 * writes that stick and its direction bits into the game's pad words. Set GAME_HAS_MOUSE_SPIN in game_options.h then. */
__declspec(dllexport) volatile int game_mouse_spin, game_mouse_spin_mrad;

/* [affogato] Mash assist (from Moon River #142): 1 while [general] mash_assist is on. A game's per-frame pad override calls
 * mash_assist_step (runtime/mash_assist.h) on its pad words while it shows a mash prompt; set GAME_HAS_MASH_ASSIST then. */
__declspec(dllexport) volatile int game_mash_assist;

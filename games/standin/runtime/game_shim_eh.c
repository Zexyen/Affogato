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
 * (../agbuild/mod.rs) to h_<name>(Ctx *c), defined in this file. The stand-in has none. */

/* Cutscene frame rate override (30 or 60; runtime/pcmenu.c updates this live). */
__declspec(dllexport) volatile int game_cutscene_fps;

/* What the runtime's FSR pass (runtime/nvn_vk_fsr.c) tells the game while it runs: the scene image's size (0 = off) and
 * AMD's jitter phase count. A game that supports FSR shifts its projection by them, each frame, in a host override. */
__declspec(dllexport) volatile int game_fsr_w, game_fsr_h, game_fsr_phases;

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

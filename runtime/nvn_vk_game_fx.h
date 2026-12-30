#ifndef NVN_VK_GAME_FX_H
#define NVN_VK_GAME_FX_H
/* What the renderer knows of the game. These are the defaults, each with what it means: a game has its own in
 * games/<slug>/runtime/game_fx.h, which comes first; it also #defines the name of a function it has (#define game_shadow_map
 * game_shadow_map), so the default here is left out. */
enum { FX_GRAIN = 1, FX_DOWN,                      /* what game_stage_fx names: the tone map (with the film grain, if any), the bloom's first step */
       FX_TAA_T0, FX_TAA_T1, FX_DOF, FX_RESOLVE };             /* for a game with these passes (from Hotel Luigi): its own temporal anti-aliasing, reading the scene at texture unit 0 / 1;
                                                    * the depth of field blended onto what that wrote (nvn_vk_fsr.c fsr_dof_target).
                                                    * FX_RESOLVE: GAME_AO_RESOLVE below */
#if __has_include("game_fx.h")
#include "game_fx.h"
#endif

/* Game-specific fragment stage classification (included by runtime/nvn_vk_m4.c before stage_fx).
 * Return FX_GRAIN for the game's tonemap / film-grain stage(s), FX_DOWN for the bloom first downsample
 * stage(s) that read the finished scene buffer, or 0 for all other stages.
 * The default recognizes no game shaders. */
#ifndef game_stage_fx
static int game_stage_fx(uint64_t h) {
    (void)h;
    return 0;
}
#endif

/* What HDR output (hdr_output) does to the tone map's GLSL: nvn_vk_m4.c's hdr_stage_text knows PlatinumGames' tone map; a game
 * with another one #defines game_hdr_stage_text and has static void game_hdr_stage_text(char **glsl, uint32_t var): var & 0xffff
 * is the display's peak over paper white in eighths. */

/* A change the game wants made to one of its own stages: game_stage_patch(fx) is 0 for none, else its number for a stage
 * game_stage_fx names, asked at every draw (it may follow an option), and game_stage_patch_text rewrites the stage's GLSL
 * (malloc'd) for that number. Hotel Luigi's temporal anti-aliasing passes the scene through while an upscaler runs. */
#ifndef game_stage_patch
static int game_stage_patch(int fx) { (void)fx; return 0; }
static void game_stage_patch_text(int patch, char **glsl) { (void)patch; (void)glsl; }
#endif

/* The game's screen-door dither, if it has one: the fragment texture unit at which its fading objects' stages read a 64 x 64
 * pattern by pixel position (-1: none). At a resolution scale that pattern is read at the image's own pixels (nvn_vk_draw.c
 * g_fs_small), and while FSR runs it gets another phase each frame (nvn_vk_fsr.c fsr_dither_view). 14 is where PlatinumGames'
 * engine (ZMap_*) and Storybook have it. */
#ifndef GAME_DITHER_UNIT
#define GAME_DITHER_UNIT 14
#endif
/* 0: the pattern stays on the game's pixel grid at any scale. Set it when a depth pre-pass samples the pattern alone and the colour
 * pass that follows tests for EQUAL depth and samples a screen image as well: they would discard different pixels (flicker). */
#ifndef GAME_DITHER_OWN_PIXELS
#define GAME_DITHER_OWN_PIXELS 1
#endif

/* The smallest scale of the game's own size an upscaler's quality mode may draw the scene at (nvn_vk_draw.c rs_scale). Set it to
 * 1.0f when the game stores images pixel by pixel from its draws (a raster smaller than the game's leaves texels out), and
 * give the settings texts the size it then never goes below. */
#ifndef GAME_RS_FLOOR
#define GAME_RS_FLOOR 0.25f
#endif

/* 1: the whole 3D scene is drawn at the window texture's size, its other buffers (normals, masks) included: at an upscaler's quality
 * mode every image of that size but the window's own is the scene's. 0: of that size, only HDR colour and depth are, and what is
 * drawn with that depth (nvn_vk_draw.c vt->post). */
#ifndef GAME_SCENE_FULL_SIZE
#define GAME_SCENE_FULL_SIZE 0
#endif

/* shadow_scale (nvn_vk_draw.c rs_wants): 1 when a depth target of this NVN format, texture target (1 2D, 4 2D array, 8 cube, 9 cube
 * array), size and layer count is a shadow map of the game, drawn without a colour target (AG_VK_RTLOG=1 lists every target). The row shows once
 * GAME_HAS_SHADOW_SCALE is set in game_options.h. */
#ifndef game_shadow_map
static int game_shadow_map(int format, int target, int w, int h, int layers) {
    (void)format; (void)target; (void)w; (void)h; (void)layers;
    return 0;
}
#endif
/* A bit per constant buffer of the fragment stage (NVN's bindings + 3) where the game's shadow filter finds the map's (w, h, 1/w,
 * 1/h): those are scaled with the map (nvn_vk_draw.c shadow_ubo_ref). 0: the filter asks the texture itself, or takes no size. */
#ifndef GAME_SHADOW_TEXEL_CBS
#define GAME_SHADOW_TEXEL_CBS 0
#endif

/* The stages (nvn_vk_draw.c stage_fnv, 208 bytes each) with which the game copies one D16 shadow map onto another by a full-screen
 * strip into an R16 view: one image copy takes the draw's place, instead of two copies through a buffer and a pass (twin_fast_copy). 0: none. */
#ifndef GAME_SHADOW_COPY_VS
#define GAME_SHADOW_COPY_VS 0u
#define GAME_SHADOW_COPY_FS 0u
#endif

/* The game's bloom at a resolution scale above 1.0, two cures; measure which one it needs (a small light far away, 2160p):
 * GAME_BLOOM_FORMAT: the NVN format of its bloom pyramid when the blur steps by fixed game texels (0x3f: R11G11B10F, 0: none). Its
 * scaled levels make the taps skip texels, a plaid halo around lights, so the levels of a quarter of the screen and smaller stay
 * at the game's size (nvn_vk_draw.c rs_bloom_keep). Needs the bright pass's stage as FX_DOWN above.
 * GAME_RS_SMALL_SOURCES 1: a target of the game's size, at most half its source's, reads the scaled source through a copy
 * reduced to the game's size: with only a few taps a small light's glow shimmers (rs_small_want). */
#ifndef GAME_BLOOM_FORMAT
#define GAME_BLOOM_FORMAT 0
#endif
/* color_depth = 16 of a game whose scene is R11G11B10F: 1 makes those targets RGBA16F and leaves the scene's RGBA8 targets alone
 * (packed data, whose rounding to 8 bits the game counts on: in 16 bits Storybook's ink outlines disappeared); 0 widens every
 * 8-bit screen target (nvn_vk_draw.c rt16_wants). */
#ifndef GAME_RT16_SCENE
#define GAME_RT16_SCENE 0
#endif
/* and color_depth = 16 also for targets of this size, which no screen class has (Moon River's bloom, 320x176) */
#ifndef GAME_RT16_ALSO
#define GAME_RT16_ALSO(w, h) 0
#endif
#ifndef GAME_RS_SMALL_SOURCES
#define GAME_RS_SMALL_SOURCES 0
#endif

/* A camera that moved further than this between two frames, in the game's units, is taken for a cut and the upscaler's history
 * starts again (nvn_vk_fsr.c fsr_cut; a turn of more than 25 degrees is one too). The log says what each guessed cut measured:
 * raise it when ordinary play trips it (one game's camera moves 5 to 11 units a frame and needed 100). */
#ifndef GAME_CUT_DISTANCE
#define GAME_CUT_DISTANCE 5.0f
#endif

/* How the upscaler finds its place in the frame (nvn_vk_fsr.c fsr_draw). 0: at the first draw game_stage_fx names (FX_DOWN or
 * FX_GRAIN) that reads the scene's colour. 1: without any shader hash, at the draw that reads the finished scene into a target of
 * another size or into the window texture; when scene draws follow such a reader (depth of field), the next frame waits for the
 * last one (Moon River #43, #102). For a game whose tonemap is not found yet or has too many stages to list. */
#ifndef GAME_SCENE_READER
#define GAME_SCENE_READER 0
#endif
/* 1: the 3D scene is drawn in RGBA8 (LDR), not in R11G11B10F or RGBA16F: that format counts as the scene's too, FSR 3.1 is
 * compiled without HDR, and the scene's alpha is put back after the upscaler (Moon River #43). Of the window's size, RGBA8 and R32F
 * targets that are not the window's own then follow the scene's scale at an upscaler's quality mode. */
#ifndef GAME_SCENE_LDR
#define GAME_SCENE_LDR 0
#endif

/* 1: the depth of field's stage (FX_DOF) draws onto the upscaler's picture when that is larger than the scene (nvn_vk_fsr.c
 * fsr_dof_target): blended onto the small scene after the upscaler ran, it would not be in the picture. */
#ifndef GAME_UPSCALED_DOF
#define GAME_UPSCALED_DOF 0
#endif

/* 1: the game places several textures over the same memory and expects a write through one to show in the others:
 * their images are kept in step, and images nothing used for a while are freed */
#ifndef GAME_TEX_ALIASES
#define GAME_TEX_ALIASES 0
#endif
/* 1: a draw that samples a target it is drawn into sees what the draws before it wrote there (a barrier, which ends the pass), and
 * one that only reads its depth buffer has it in the read-only layout. 0: such a target stays in the general layout for the pass. */
#ifndef GAME_FEEDBACK_SYNC
#define GAME_FEEDBACK_SYNC 0
#endif
/* 1: the game's fragment stages read integer textures (light grids, packed G-buffers): each is also made ahead for the integer
 * samplers its code looks like it needs (mx_infer_int_tex). 0: only when a draw binds such a texture. */
#ifndef GAME_INT_TEX_AHEAD
#define GAME_INT_TEX_AHEAD 0
#endif
/* What nvnQueueFinish waits for (vk_finish): -1 the GPU, when it still has something to bring back into the game's memory; 0 not for
 * counter reports (SAMPLES_PASSED) and what compute wrote, in a game that waits for a fence before it reads them; 1 always. */
#ifndef GAME_FINISH_WAIT
#define GAME_FINISH_WAIT -1
#endif
/* 1: the game hands over all its shader programs before its first frame and has no containers to prepare them from: the first
 * start shows the "Preparing shaders" screen while they are made. */
#ifndef GAME_BOOT_SHADERS
#define GAME_BOOT_SHADERS 0
#endif
/* GAME_WARM_PASSES, on a Mac: the passes the fragment stages are compiled for ahead (nvn_vk_m4.c warm_main), rows of {colour
 * targets the stage writes, the pass's colour formats' number, {formats}, depth format}: a stage is compiled once for each row
 * with its number of targets, integer formats only with integer outputs. The pipes.bin of a played game has what its draws use.
 * Undefined: the five passes of g_warm_pass, whatever the stage writes. */

/* Ambient occlusion (nvn_vk_ao.c, for a game without its own): drawn with FSR's scene and camera, so those have to be found first.
 * The game's units in a metre, and what of the scene's draws is opaque: AO goes onto the scene before the frame's first that is not.
 * func: NVN's depth function (3 EQUAL, on a pre-pass's depth), blend: the colours are really blended. AG_AO=1 | show tries it; the
 * rows show once GAME_HAS_AO is set in game_options.h. */
#ifndef GAME_AO_UNIT
#define GAME_AO_UNIT 1.0f
#endif
#ifndef game_ao_opaque
static int game_ao_opaque(int depth_test, unsigned func, int depth_write, int blend) {
    return depth_test && (func == 3 || (depth_write && !blend));
}
#endif

/* 1: the opaque scene is finished at one full-screen draw that reads it into a second colour target (game_stage_fx FX_RESOLVE), and
 * AO goes on right before that draw; a frame without it gets none (Witch Time: the fog is laid over there). */
#ifndef GAME_AO_RESOLVE
#define GAME_AO_RESOLVE 0
#endif
/* the visibility's power, as GLSL text: 1.5 on a display-referred scene (GAME_SCENE_LDR), 3.3 on linear light for the same look */
#ifndef GAME_AO_POWER
#define GAME_AO_POWER "1.5"
#endif

/* 1: a tessellation stage's subgroup shuffles read its own value on every GPU: a subgroup's lanes are other vertices there, not the
 * quad the game means (Witch Time #207: clouds displaced by a neighbour's noise, slivers between the patches). */
#ifndef GAME_TESS_LONE_LANE
#define GAME_TESS_LONE_LANE 0
#endif
/* 1: at a resolution scale no fragment stage works its 2 x 2 quad as one unit (MxIn.pixel_fc). That's for a game whose stages only
 * shuffle from a fixed lane to work out texture gradients: tied to the quad, they read a screen image in blocks of 2 x 2 game pixels. */
#ifndef GAME_PIXEL_FRAGCOORD
#define GAME_PIXEL_FRAGCOORD 0
#endif
/* Fragment stages with only forward jumps that run their blocks in order, without the dispatcher's loop (MxIn.seq_all): a full-screen
 * filter whose loop costs a GPU a lot. Named by the length of its code and hash (AG_VK_GLSLDUMP); 1 for each. */
#ifndef game_fs_in_order
static int game_fs_in_order(int code_len, uint64_t hash) { (void)code_len; (void)hash; return 0; }
#endif

/* Motion vectors of moving objects: the vertex stage's constant buffers (NVN's bindings + 3) that hold the camera and an object's
 * matrices or bones. GAME_MV_PAIR 0: last frame's block is the one the game library names (game_mv_pairs, game_shim_eh.c).
 * 1: no hook, the block is found by its draw's vertex streams, size and closest first matrix (mv_match.h mv_pair), and the scene's
 * colour draws that write depth of their own are replayed too: for a game that hands its matrices out of a pool (Moon River #43). */
#ifndef GAME_MV_CAM
#define GAME_MV_CAM 3
#endif
#ifndef GAME_MV_PAL
#define GAME_MV_PAL 14
#endif
/* a second buffer for the matrices, when some stages read another one (Bayonetta 2: 5 or 8); a stage that reads both is left out */
#ifndef GAME_MV_PAL2
#define GAME_MV_PAL2 GAME_MV_PAL
#endif
#ifndef GAME_MV_PAIR
#define GAME_MV_PAIR 0
#endif
/* Smallest vertex/index stream (bytes) promoted from the stream ring to its own kept GPU buffer (nvn_vk_draw.c vrc_init).
 * AG_VK_VRC_MIN overrides this at runtime. */
#ifndef GAME_VRC_MIN
#define GAME_VRC_MIN 4096
#endif
#endif

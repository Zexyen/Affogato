/* [witchtime] PC settings menu: a panel drawn by the runtime over the game, for the keys of graphics.ini.
 *
 * Open: F1 on the keyboard, or Start + Select (Plus + Minus) on player 1's controller; seen at the game's own pad reads
 * (pcmenu_gate, nnhid.c), so nothing runs while it is closed but one key and one mask test per read. While it is open:
 *   - the game is held: every guest thread stops at its next SDK call (hostrt.c g_guest_frozen, the console's suspension);
 *     its sound runs dry; the game's pad reads (none while held) get an idle pad, and after the menu
 *     closes too, until the buttons that closed it are let go;
 *   - a thread of its own reads player 1 (nnhid_menu_read: test scripts, the keyboard player's keys, the first controller),
 *     the arrow keys / Enter / Escape / F1 and the mouse, and posts a job to the render thread about 60 times a second that
 *     presents the game's last picture again with the panel over it (nvn_vk_pcmenu.c).
 * Controls: up / down choose a row, left / right (or A / Enter, B / Escape closes) change it; the mouse: point at a row,
 * click on the value (on '‹' for the one before). A change is written to graphics.ini at once (gfx_option_set: comments and
 * other keys kept) and applied while the game runs where the runtime can: cutscene_fps (the game library's switch), vsync
 * (present mode and pacing), the window (Linux), model detail, film grain, aspect,
 * resolution_scale (when the panel closes, so that going past 3.0 does not make its images; from the game's Options rows at
 * once: nvn_vk_draw.c rs_apply). The rest (frame_rate) is marked "applies at the next start". A key set by an environment
 * variable is shown and locked.
 * Rows with `optional` appear only when graphics.ini has their key (for keys of later builds; a frame-rate cap: one more row,
 * and its live field in gfx_option_set). Anisotropic filtering and the mip bias are fixed (16, -1; gfx_options.c) and have no rows since 2026-11-10.
 * The panel: drawn on the CPU (BGRA) when something changes, text with stb_truetype (third_party/, public domain / MIT) in
 * subsets of Source Sans 3 Regular and SemiBold (SIL OFL 1.1, third_party/OFL-SourceSans3.txt), embedded with #embed,
 * matching the generic dark-slate launcher theme (launcher/ui/launcher.rcss). The same drawing makes the first-start screen
 * (draw_prep) for nvn_vk_draw.c.
 * Some rows are not graphics.ini's but controllers.ini's: button_prompts, swap_confirm, layout, and k_pad_keys below.
 * The rows stand on tabs (PG_DISPLAY .. PG_GENERAL: L / R, Q / E, Tab or a click), and the two remapping pages open from Controls;
 * a page with more rows than fit scrolls, with the wheel or a bar to click or drag. A new row: one entry in k_rows with the page it goes on
 * (its place there is its place in the table), and gfx_options.c's reader and gfx_option_set for its key.
 * The Mods tab is there only when a mod in the mods folder has code mod switches (nnfs.c mod_switch_mod_count): a row a mod,
 * Off / On, On while any of its switches runs. A change switches the game's code while the panel holds the game (each thread
 * at its next SDK call: a mod works as the game next runs its code, one that sets a value once only after a reload) and
 * writes config/mods.ini, so the next start keeps it. The rows are read from nnfs.c when the panel opens and the tab is entered.
 * Test aids: AG_PCMENU_SHOT=<folder> (nvn_vk_pcmenu.c), AG_PCMENU_OPEN=<seconds> opens it that long after the first pad
 * read (for scripted runs without keys), AG_PCMENU_LOG=1 logs each input step. */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stdint.h>
#include <time.h>
#include "project_names.h"
#include "gfx_options.h"
#include "game_options.h"               /* the game's: its languages, which rows it has */
#include "nnpad.h"
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include "third_party/stb_truetype.h"

static const unsigned char k_font_ui[] = {                 /* Source Sans 3 Regular and SemiBold (SIL OFL 1.1, third_party/OFL-SourceSans3.txt) */
#embed "third_party/SourceSans3-pcmenu.ttf"
};
static const unsigned char k_font_uib[] = {
#embed "third_party/SourceSans3-SemiBold-pcmenu.ttf"
};

extern volatile LONG g_guest_frozen;                       /* hostrt.c */
extern volatile LONG g_display_close;                      /* display.c: the window is being closed (the game must run to exit) */
__declspec(dllimport) extern volatile int game_cutscene_fps, game_model_lod, game_effects; /* game_shim_eh.c (the game library) */
void nnhid_menu_read(uint64_t *buttons, int *lx, int *ly, int swap_ab);       /* nnhid.c */
int nnhid_menu_key(int vk);
volatile LONG pcmenu_rt_key;                       /* [affogato] F6 presses not yet taken by nvn_vk_rt.c (rt_present) */
volatile LONG pcmenu_rt_edit;                      /* [affogato] the light editor's keys held (nvn_vk_rt.c rt_edit: RTE_*, in pcmenu_gate's order) */
uint32_t nnhid_menu_pad(void);
int nnhid_menu_scan_vk(void);
int nvn_front_post_pcmenu(void);                           /* nvn_gl.c: 0 = not the Vulkan renderer */
int nvn_vk_hdr_on(void);                                   /* nvn_vk.c: the picture goes out as HDR now */
void display_vsync_apply(void);                            /* display.c */
int display_window_apply(void);
void display_quit(void);                                   /* the window's close, asked from here */
void display_mouse_want(int on);
int display_mouse_wheel_take(void);
int mod_switch_mod_count(void);                            /* nnfs.c: the mods with code mod switches (0: no Mods tab) */
const char *mod_switch_mod_name(int i);                    /* the mod's folder name */
int mod_switch_mod_get(int i);                             /* 1 when any of its switches runs now */
int mod_switch_mod_set(int i, int on);                     /* writes mods.ini and switches the game's code; 0: mods.ini not written; 2: written, but its blocks are off */

int display_clipboard_set(const char *text);
int display_clipboard_get(char *out, size_t cap);
void mp_apply_options(void);                               /* mp_net.c */
void mp_status_text(char *buf, size_t cap);
int  mp_lobby_code(char *buf, size_t cap);
int  mp_open_steam_invite(void);
int  mp_join_by_code(const char *code, char *msg_out, size_t msg_cap);
void mp_leave_lobby(void);

/* A_PROMPTS..A_LAYOUT, A_MCAM..A_PAD_RESET: keys of controllers.ini (A_PADKEY: one of k_pad_keys). A_PAGE_*: subpages for Keyboard & Mouse and Controller remapping. A_GFX_PRESET: sets the rows of k_presets. A_QUIT: ends the game. A_MOD: the Mods tab's rows, slot = the mod. A_MP_*: the Multiplayer tab's; from A_MP_STATUS on they are not options. */
enum {
    A_LIVE, A_CUT, A_MODEL, A_EFFECTS, A_VSYNC, A_WINDOW, A_SIZE, A_SCALE, A_RESTART, A_GFX_PRESET,
    A_PROMPTS, A_MENU_SWAP, A_LAYOUT, A_PAGE_KB, A_PAGE_PAD, A_QUIT,
    A_MCAM, A_MSENS, A_MINV, A_KB_BIND, A_KB_RESET,
    A_PAD_BIND, A_PAD_WHO, A_PAD_PRESET, A_PAD_RESET, A_PADKEY, A_MOD,
    A_MP_LIVE, A_MP_STATUS, A_MP_INVITE, A_MP_COPY, A_MP_JOIN, A_MP_LEAVE
};
enum { PG_DISPLAY, PG_GRAPHICS, PG_CONTROLS, PG_GENERAL, PG_MP, PG_MODS, PG_TABS, PG_KB = PG_TABS, PG_PAD, PG_ALL = -1 };      /* PG_TABS: how many are tabs; PG_ALL: on every tab */
static const char *const k_tabs[PG_TABS] = {"Display", "Graphics", "Controls", "General", "Multiplayer", "Mods"};
#define ROW_VALUES 32                                      /* (the values end with a NULL) */
typedef struct {
    const char *key, *label, *help, *env, *dflt;           /* dflt: the reader's value when the key is not in the file */
    int apply, optional;
    const char *val[ROW_VALUES], *name[ROW_VALUES];
    int page, slot;                                        /* page: PG_*; slot (PG_KB, PG_PAD): KB_N idx or Pro button 0..15 */
} Row;
#define KB_ROW(key, label, slot) {key, label, "Enter or click to bind a key or mouse button (swaps if used). Left / Right choose the first or second key. Del or right-click unbinds it.", NULL, NULL, A_KB_BIND, 0, {0}, {0}, PG_KB, slot}
/* the game's own button layouts, one for each of GAME_PAD_LAYOUTS (game_options.h): the page has these instead of the runtime's remap */
#ifdef GAME_PAD_LAYOUTS
#define PAD_LAYOUTS 1
#define PAD_ROW_HELP "A / Enter, then the button to use (it changes places with the one that had it). Left / Right go through them."
int game_pad_button(int who, int slot);
int game_pad_bind(int who, int slot, int button);
int game_pad_preset(int who);
int game_pad_preset_set(int who, int k);
#else
#define PAD_LAYOUTS 0
#define PAD_ROW_HELP "A / Enter to press a controller button (swaps if used), Left / Right to cycle, Del / X / right-click to unbind."
static int game_pad_button(int who, int slot) { (void)who; return nnpad_pad_prompt_button(slot); }
static int game_pad_bind(int who, int slot, int button) { (void)who; return nnpad_pad_bind(slot, button, button >= 0); }
static int game_pad_preset(int who) { (void)who; return 0; }
static int game_pad_preset_set(int who, int k) { (void)who; (void)k; return nnpad_pad_reset(); }
#endif
#define PAD_ROW(key, label, slot) {key, label, PAD_ROW_HELP, NULL, NULL, A_PAD_BIND, 0, {0}, {0}, PG_PAD, slot}
/* not keys of graphics.ini; the label is the mod's folder name (row_label) */
#define MOD_ROW(n) {"mod_" #n, "Code mod", "A code mod from the mods folder. It switches now and works as the game next runs its code (some only after a reload), and stays so at the next start (config/mods.ini).", NULL, "on", A_MOD, 0, {"off", "on"}, {"Off", "On"}, PG_MODS, n}
#define NMOD 32                                            /* shortcut: mods past the 32nd get no row; raise NMOD (and the MOD_ROWs) if players have more */
static const Row k_rows[] = {
    /* ---- Display ---- */
    {"window", "Display mode", "Windowed: a window of the size below. Borderless and fullscreen cover the monitor the window is on.", NULL, "windowed", A_WINDOW, 0,
     {"windowed", "borderless", "fullscreen"}, {"Windowed", "Borderless", "Fullscreen"}, PG_DISPLAY},
    {"size", "Window size", "The window's size in windowed mode. The game is drawn at the internal resolution and shown at this size.", "AG_WINDOW", NULL, A_SIZE, 0,
     {"1280x720", "1600x900", "1920x1080", "2560x1440", "3840x2160"}, {"1280 \xC3\x97 720", "1600 \xC3\x97 900", "1920 \xC3\x97 1080", "2560 \xC3\x97 1440", "3840 \xC3\x97 2160"}, PG_DISPLAY},
    {"vsync", "Vertical sync", "Auto: locked to a multiple of the target rate, else the program's own clock. Off: no waiting, tearing allowed. On: the swapchain's FIFO.", "AG_VK_PRESENT", "auto", A_VSYNC, 0,
     {"auto", "display", "clock", "off", "on", "mailbox"}, {"Auto", "Display", "Clock", "Off", "On", "Mailbox"}, PG_DISPLAY},
    {"frame_rate", "Frame rate", "Target frame rate (30 to 960 fps; any integer can be set in graphics.ini). Applies at the next start.", "AG_FRAME_RATE", GAME_STR(GAME_FPS), A_RESTART, 0,
     {"30", "40", "60", "90", "120", "144", "165", "180", "240", "360", "480", "720", "960"},
     {"30 fps", "40 fps", "60 fps", "90 fps", "120 fps", "144 fps", "165 fps", "180 fps", "240 fps", "360 fps", "480 fps", "720 fps", "960 fps"}, PG_DISPLAY},
    {"cutscene_fps", "Cutscene frame rate", "30 fps as on the console, or 60 fps when frame rate is 60. Above 60 fps cutscenes match the target frame rate.", "AG_CUTSCENE_FPS", "30", A_CUT, 0,
     {"30", "60"}, {"30 fps", "60 fps"}, PG_DISPLAY},
    {"hdr", "HDR", "Auto: HDR output while the desktop's HDR is on for this monitor. The scene's lights go above white, up to HDR peak; menus and the HUD stay at white.", NULL, "auto", A_LIVE, 0,
     {"auto", "off", "on"}, {"Auto", "Off", "On"}, PG_DISPLAY},
    {"hdr_format", "HDR format", "HDR10: 10-bit PQ BT.2020. scRGB: 16-bit linear float (where supported by the display driver).", NULL, "hdr10", A_LIVE, 0,
     {"hdr10", "scrgb"}, {"HDR10", "scRGB"}, PG_DISPLAY},
    {"hdr_paper_white", "HDR white", "How bright the game's white is with HDR on. Auto: the desktop's brightness of SDR programs.", NULL, "auto", A_LIVE, 0,
     {"auto", "100", "150", "200", "250", "300", "400"}, {"Auto", "100 nits", "150 nits", "200 nits", "250 nits", "300 nits", "400 nits"}, PG_DISPLAY},
    {"hdr_peak", "HDR peak", "How bright the scene's brightest parts get with HDR on: your monitor's peak brightness. Auto: what the desktop says (Linux), 1000 on Windows.", NULL, "auto", A_LIVE, 0,
     {"auto", "400", "600", "800", "1000", "1500", "2000", "4000"}, {"Auto", "400 nits", "600 nits", "800 nits", "1000 nits", "1500 nits", "2000 nits", "4000 nits"}, PG_DISPLAY},
    {"hdr_gamma", "HDR gamma", "How the game's colours are read with HDR on. Gamma 2.2: deep blacks, like an SDR monitor. sRGB: lighter dark tones.", NULL, "2.2", A_LIVE, 0,
     {"2.2", "srgb"}, {"Gamma 2.2", "sRGB"}, PG_DISPLAY},
    {"aspect", "Picture fit", "Keep shape: the picture keeps its shape, with black bars on a window of another shape. Stretch: it fills the window.", NULL, "keep", A_LIVE, 0,
     {"keep", "stretch"}, {"Keep shape", "Stretch"}, PG_DISPLAY},
    {"aspect_ratio", "Aspect ratio", "The shape of the game's picture. Auto follows your monitor's. Wider than 16:9 shows more at the sides, narrower more above and below. Applies at the next start.", "RECOMPS_ASPECT", "16:9", A_RESTART, 0,
     {"16:9", "auto", "16:10", "21:9", "32:9"}, {"16:9", "Auto", "16:10", "21:9", "32:9"}, PG_DISPLAY},
    {"hud_area", "HUD area", "With an aspect ratio other than 16:9. Screen: the corners of the HUD go to the screen's edges. 16:9: they stay in a 16:9 area in the middle.", "RECOMPS_HUD_CENTRE", "screen", A_LIVE, 0,
     {"screen", "16:9"}, {"Screen", "16:9"}, PG_DISPLAY},      /* (the row below aspect_ratio: hud_locked) */

    /* ---- Graphics ---- */
    {"graphics_preset", "Graphics preset", "Sets the resolution, HUD upscaling, debanding and other quality settings below together. Each can still be changed on its own afterwards.", NULL, "medium", A_GFX_PRESET, 0,
     {"low", "medium", "high", "ultra"}, {"Low", "Medium", "High", "Ultra"}, PG_GRAPHICS},      /* from Moon River #133 (game_options.h GAME_GFX_PRESETS); Custom when the rows match none */
    {"resolution_scale", "Internal resolution", "The size the game renders at, times its own. Applies when this panel closes. The first time away from 1.0 the game may stop for a while as its shaders are prepared.", "AG_VK_SCALE", "1.0", A_SCALE, 0,
#define SCALE_VALUE(v) v,
#define SCALE_NAME(v) v " \xC3\x97",
     {GAME_SCALES(SCALE_VALUE)}, {GAME_SCALES(SCALE_NAME)}, PG_GRAPHICS},
    {"shadow_scale", "Shadow resolution", "How large the shadow maps are, times the game's own. Higher values sharpen shadows at extra GPU and video memory cost. Applies when this panel closes.", "AG_SHADOW_SCALE", "1", A_SCALE, 0,
     {"1", "2", "4"}, {"1 \xC3\x97", "2 \xC3\x97", "4 \xC3\x97"}, PG_GRAPHICS},
    {"console_mode", "Console mode", "Docked: the game renders as on a TV. Handheld: smaller, lighter on the GPU. Internal resolution multiplies either. Applies at the next start.", NULL, "docked", A_RESTART, 0,
     {"docked", "handheld"}, {"Docked", "Handheld"}, PG_GRAPHICS},
    {"ray_tracing", "Ray tracing (Experimental)", "Experimental: Vulkan hardware ray tracing. Path tracing replaces direct lighting with ray-traced light, bounce GI and reflections; Hybrid adds RT occlusion, shadows, GI and reflections. Press F6 to cycle live. Applies at the next start.", "AG_RAY_TRACING", "off", A_RESTART, 0,
     {"off", "path_tracing", "hybrid"}, {"Off", "Path tracing", "Hybrid"}, PG_GRAPHICS},
    {"upscaler", "Upscaling", "TAA and FSR 1: built in and light, for any GPU; FSR 1 works on single frames. FSR 3.1, DLSS, FSR 4 and XeSS (experimental) smooth edges over frames and upscale a scene drawn smaller. DLAA / DLSS (Windows, Linux), FSR 4 and XeSS (Windows) need their vendor's files beside " PROJECT_LAUNCHER " (see the launcher's Upscaling settings), else FSR 3.1 runs. Applies when this panel closes.", "AG_UPSCALER", "off", A_SCALE, 0,
     {"off", "fsr3", "fsr3_quality", "fsr3_balanced", "fsr3_performance", "fsr3_ultra_performance", "dlaa", "dlss_quality", "dlss_balanced", "dlss_performance", "dlss_ultra_performance",
      "fsr4", "fsr4_quality", "fsr4_balanced", "fsr4_performance", "fsr4_ultra_performance", "xess", "xess_quality", "xess_balanced", "xess_performance", "xess_ultra_performance",
      "fsr1", "fsr1_quality", "fsr1_balanced", "fsr1_performance", "fsr1_ultra_performance",
      "taa", "taa_quality", "taa_balanced", "taa_performance", "taa_ultra_performance"},
     {"Off", "FSR 3 Native AA", "FSR 3 Quality", "FSR 3 Balanced", "FSR 3 Performance", "FSR 3 Ultra Performance", "DLAA", "DLSS Quality", "DLSS Balanced", "DLSS Performance", "DLSS Ultra Performance",
      "FSR 4 Native AA", "FSR 4 Quality", "FSR 4 Balanced", "FSR 4 Performance", "FSR 4 Ultra Performance", "XeSS Native AA", "XeSS Quality", "XeSS Balanced", "XeSS Performance", "XeSS Ultra Performance",
      "FSR 1", "FSR 1 Quality", "FSR 1 Balanced", "FSR 1 Performance", "FSR 1 Ultra Performance",
      "TAA", "TAA Quality", "TAA Balanced", "TAA Performance", "TAA Ultra Performance"}, PG_GRAPHICS},      /* [witchtime] issue 190: the DLSS values need an NVIDIA RTX GPU and the player's nvngx_dlss.dll (Linux: libnvidia-ngx-dlss.so.<version>); else FSR runs */
    {"sharpness", "Sharpness", "Sharpens the picture, after the upscaler when one is on. With Upscaling off it sharpens the HUD too. High values can show bright outlines and more noise.", "AG_SHARPNESS", "0", A_LIVE, 0,
     {"0", "20", "40", "60", "80", "100"}, {"Off", "20 %", "40 %", "60 %", "80 %", "100 %"}, PG_GRAPHICS},      /* [witchtime] issue 119 (nvn_vk_fsr.c fsr_run) */
    {"frame_generation", "Frame generation", "Experimental. Doubles the on-screen frame rate (needs 2x display refresh, e.g. 60 Hz for 30 fps / 120 Hz for 60 fps, or vsync off). Motion Warp is built in (all platforms, any upscaler, 0 added latency). FSR and DLSS (Windows) need a temporal upscaler (FSR 3, DLSS, FSR 4, XeSS or TAA) and their DLLs beside " PROJECT_LAUNCHER ".exe.", "AG_FRAMEGEN", "off", A_LIVE, 0,
     {"off", "on"}, {"Off", "On"}, PG_GRAPHICS},      /* [witchtime] issue 119 (nvn_vk_fg.c) */
    {"frame_generator", "Frame generation: type", "Motion Warp: built-in lightweight extrapolation (works on all GPUs/platforms with any upscaler, including FSR 1 and Off, no extra files). FSR / DLSS (Windows): vendor DLLs beside " PROJECT_LAUNCHER ".exe (Get FSR 4 and Get DLSS in the launcher's Upscaling settings).", NULL, "fsr", A_LIVE, 0,
     {"fsr", "dlss", "warp"}, {"FSR", "DLSS", "Motion Warp"}, PG_GRAPHICS},
    {"frame_generation_hud", "Frame generation: HUD", "On: the generator also gets each frame without the HUD, so health bars and prompts stay sharp on generated pictures. Off: the finished frame only (the HUD can smear). Try Off if the HUD flickers.", "AG_FG_HUD", "on", A_LIVE, 0,
     {"on", "off"}, {"On", "Off"}, PG_GRAPHICS},      /* [witchtime] issue 119 (nvn_vk_fg.c fg_draw) */
    {"film_grain", "Film grain", "The game's moving noise over the picture. Off: a clean picture; the vignette stays.", NULL, "on", A_LIVE, 0,
     {"on", "off"}, {"On", "Off"}, PG_GRAPHICS},
    {"deband", "Debanding", "Smooths the blocky colour bands of dark skies, fog and glows. Edges and texture are kept. Off shows the picture exactly as the game draws it.", "AG_DEBAND", "on", A_LIVE, 0,
     {"on", "off"}, {"On", "Off"}, PG_GRAPHICS},      /* [witchtime] from Moon River #75 (nvn_vk_draw.c deband_want) */
    {"color_depth", "Colour depth", "16-bit: the 8-bit pictures the game draws its scene and HUD into keep 16 bits a colour, so fog, glows and dark skies keep their fine steps (dithered once at the end). Costs some GPU time and memory. Applies at the next start.", "AG_COLOR_DEPTH", "8", A_RESTART, 0,
     {"8", "16"}, {"8-bit (Game)", "16-bit"}, PG_GRAPHICS},      /* [witchtime] from Moon River #152 (nvn_vk_draw.c rt16_on) */
    {"ambient_occlusion", "Ambient occlusion", "Soft shadows where surfaces meet: corners, creases and the ground under characters, worked out from the scene's depth. Costs some GPU time.", "AG_AO", "off", A_LIVE, 0,
     {"off", "on"}, {"Off", "On"}, PG_GRAPHICS},      /* from Moon River #91 (nvn_vk_ao.c) */
    {"ambient_occlusion_strength", "Ambient occlusion: strength", "How dark the ambient occlusion gets. 100 % is the full effect; lower is subtler.", NULL, "20", A_LIVE, 0,
     {"5", "10", "15", "20", "25", "30", "35", "40", "45", "50", "55", "60", "65", "70", "75", "80", "85", "90", "95", "100"},
     {"5 %", "10 %", "15 %", "20 %", "25 %", "30 %", "35 %", "40 %", "45 %", "50 %", "55 %", "60 %", "65 %", "70 %", "75 %", "80 %", "85 %", "90 %", "95 %", "100 %"}, PG_GRAPHICS},
    {"ambient_occlusion_radius", "Ambient occlusion: radius", "How far the shading reaches. Small keeps it to creases and contact shadows; large also darkens wide corners and the ground around characters.", NULL, "0.25", A_LIVE, 0,
     {"0.1", "0.15", "0.2", "0.25", "0.3", "0.4", "0.5", "0.75", "1", "1.5", "2", "3", "4"},
     {"0.1 m", "0.15 m", "0.2 m", "0.25 m", "0.3 m", "0.4 m", "0.5 m", "0.75 m", "1 m", "1.5 m", "2 m", "3 m", "4 m"}, PG_GRAPHICS},
    {"hud_upscale", "HUD upscaling", "Sharpens HUD and UI textures on the GPU (edge-directed + neural filter). 2\xC3\x97 uses less VRAM; 4\xC3\x97 is sharpest for 4K. Applies live.", "AG_HUD_UPSCALE", "off", A_LIVE, 0,
     {"off", "2x", "4x"}, {"Off", "2\xC3\x97", "4\xC3\x97"}, PG_GRAPHICS},
    {"model_lod", "Model detail", "Highest: models keep their finest detail at any distance and far ones stay drawn. Weaker GPUs may lose frame rate.", "AG_MODEL_LOD", "game", A_MODEL, 0,
     {"game", "highest"}, {"Game", "Highest"}, PG_GRAPHICS},
    {"effects", "Effects", "Game: every effect as on the console. Reduced: fewer of them, for a calmer picture.", "AG_EFFECTS", "game", A_EFFECTS, 0,
     {"game", "reduced"}, {"Game", "Reduced"}, PG_GRAPHICS},

    /* ---- Controls ---- */
    {"button_prompts", "Button prompts", "Which buttons the game shows. Auto follows what you use, pad, keyboard or mouse. The others always show that set.", NULL, "auto", A_PROMPTS, 0,
     {"auto", "playstation", "xbox", "switch", "keyboard"}, {"Auto", "PlayStation", "Xbox", "Switch", "Keyboard"}, PG_CONTROLS},
    {"swap_confirm", "Swap Confirm", "Menus confirm with B and go back with A, and show it. Gameplay and the keyboard stay the same. This panel follows when it next opens.", NULL, "off", A_MENU_SWAP, 0,
     {"off", "on"}, {"Off", "On"}, PG_CONTROLS},
    {"layout", "Face buttons", "Position: the right button acts as A, as on a Switch. Printed letter: the button marked A, Cross as A on PlayStation pads. Prompts follow.", NULL, "auto", A_LAYOUT, 0,
     {"auto", "positional", "labels"}, {"Auto", "Position", "Printed letter"}, PG_CONTROLS},
    {"xbox_buttons", "Xbox buttons", "How Xbox prompts look. Plain: white, as the game's own. Coloured: the green A, red B, blue X and yellow Y.", NULL, "plain", A_PADKEY, 0,
     {"plain", "coloured"}, {"Plain", "Coloured"}, PG_CONTROLS},
    {"deadzone", "Stick dead zone", "How far a controller's sticks move before they count. Raise it if the character or the camera moves on its own.", NULL, "0.10", A_PADKEY, 0,
     {"0.00", "0.05", "0.10", "0.15", "0.20", "0.25", "0.30", "0.35", "0.40", "0.45", "0.50"}, {"0 %", "5 %", "10 %", "15 %", "20 %", "25 %", "30 %", "35 %", "40 %", "45 %", "50 %"}, PG_CONTROLS},
    {"invert_camera_x", "Invert camera X", "On: a controller's right stick turns the camera the other way, left and right.", NULL, "off", A_PADKEY, 0,
     {"off", "on"}, {"Off", "On"}, PG_CONTROLS},
    {"invert_camera_y", "Invert camera Y", "On: a controller's right stick turns the camera the other way, up and down.", NULL, "off", A_PADKEY, 0,
     {"off", "on"}, {"Off", "On"}, PG_CONTROLS},
    {"rumble_strength", "Rumble", "How strongly controllers vibrate.", NULL, "1.0", A_PADKEY, 0,
     {"0.00", "0.25", "0.50", "0.75", "1.00"}, {"Off", "25 %", "50 %", "75 %", "100 %"}, PG_CONTROLS},
    {"hd_rumble", "HD rumble", "The Switch's HD rumble on a DualSense or Switch Pro, over USB or Bluetooth (RenHDrum). Off, and on other controllers: plain rumble.", NULL, "on", A_PADKEY, 0,
     {"off", "on"}, {"Off", "On"}, PG_CONTROLS},
    {"mash_assist", "Mash assist", "Hold the button instead of pressing it rapidly where the game asks for that. Everything else plays the same.", NULL, "off", A_PADKEY, 0,
     {"off", "on"}, {"Off", "On"}, PG_CONTROLS},
#define PAD_SWITCH_ROW(id, key, name, note, help) {key, name, help, NULL, "off", A_PADKEY, 0, {"off", "on"}, {"Off", "On"}, PG_CONTROLS},
    GAME_PAD_SWITCHES(PAD_SWITCH_ROW)
    {"kb_controls", "Keyboard & Mouse", "Rebind every key, mouse button and stick direction, two keys each. Saved to config/controllers.ini.", NULL, "open", A_PAGE_KB, 0,
     {"open"}, {"Configure"}, PG_CONTROLS},
    {"pad_controls", "Controller Buttons", "Remap any Switch controller button to another button or unbind it. Saved to config/controllers.ini.", NULL, "open", A_PAGE_PAD, 0,
     {"open"}, {"Configure"}, PG_CONTROLS},

    /* ---- General ---- */
#define LANG_CODE(code, name) code,
#define LANG_NAME(code, name) name,
    {"language", "Language", "The game's language. Auto follows your system's display language. Applies at the next start.", "AG_LANGUAGE", "auto", A_RESTART, 0,
     {"auto", GAME_LANGUAGES(LANG_CODE)}, {"Auto", GAME_LANGUAGES(LANG_NAME)}, PG_GENERAL},
    {"frame_time_overlay", "Performance overlay", "The frame rate and the frame time of the last second, at the top right of the picture.", NULL, "off", A_LIVE, 0,
     {"off", "on"}, {"Off", "On"}, PG_GENERAL},
    {"audio_output", "Audio output", "Stereo: the game mixes down to two channels, as a console set to stereo. Surround: the game's own 5.1 mix goes to your sound device (fewer speakers get it mixed down). Applies at the next start.", "AG_AUDIO_CHANNELS", "stereo", A_RESTART, 0,
     {"stereo", "surround"}, {"Stereo", "Surround (5.1)"}, PG_GENERAL},
    {"volume", "Volume", "The game's loudness. 100 % is the game's own level; above it the loudest passages can distort.", NULL, "100", A_LIVE, 0,
     {"0", "25", "50", "75", "100", "125", "150", "175", "200"}, {"Muted", "25 %", "50 %", "75 %", "100 %", "125 %", "150 %", "175 %", "200 %"}, PG_GENERAL},
#define SWITCH_ROW(id, key, name, note, help) {key, name, help, NULL, "on", A_LIVE, 0, {"on", "off"}, {"On", "Off"}, PG_GENERAL},
    GAME_SWITCHES(SWITCH_ROW)
    /* ---- Multiplayer: there with the game's GAME_MULTIPLAYER (games/<slug>/runtime/project.h) ---- */
    {"mp_status", "Status", "What the connection does now. Rooms are made and joined in the game itself: open its " GAME_MP_WHERE ". Steam has to be running, and its library (Windows: steam_api64.dll) comes from a 64-bit Steam game you have installed, or put it beside the game.", NULL, "", A_MP_STATUS, 0,
     {"status"}, {""}, PG_MP},
    {"multiplayer", "Play over", "The game's " GAME_MP_WHERE " with other players. Steam: rooms are Steam lobbies, no port forwarding; Steam must be running. LAN: this network. Off: nobody is nearby.", "AG_MULTIPLAYER", GAME_MP_DEFAULT, A_MP_LIVE, 0,
     {"off", "steam", "lan"}, {"Off", "Steam", "LAN"}, PG_MP},
    {"steam_lobby_privacy", "Steam lobby privacy", "Who sees and can join a room you host over Steam. A private room is joined by an invite or its lobby code.", NULL, "friends", A_MP_LIVE, 0,
     {"friends", "public", "private"}, {"Friends only", "Public", "Private"}, PG_MP},
    {"mp_invite", "Invite Steam friends", "Opens Steam's invite window for the room you are in.", NULL, "invite", A_MP_INVITE, 0,
     {"invite"}, {"Invite"}, PG_MP},
    {"mp_copy", "Copy lobby code", "Copies the room's " GAME_MP_CODE_PREFIX "... code (LAN: its address) to the clipboard, to send to a friend.", NULL, "copy", A_MP_COPY, 0,
     {"copy"}, {"Copy"}, PG_MP},
    {"mp_join", "Join from clipboard", "Takes a " GAME_MP_CODE_PREFIX "... lobby code, a steam://joinlobby link or a LAN address from the clipboard. Then open the game's " GAME_MP_WHERE ".", NULL, "join", A_MP_JOIN, 0,
     {"join"}, {"Join"}, PG_MP},
    {"mp_leave", "Leave lobby", "Leaves the room, or forgets a lobby code that waits to be joined.", NULL, "leave", A_MP_LEAVE, 0,
     {"leave"}, {"Leave"}, PG_MP},
    /* ---- Mods: a slot a mod (shown while n < mod_switch_mod_count()) ---- */
    MOD_ROW(0), MOD_ROW(1), MOD_ROW(2), MOD_ROW(3), MOD_ROW(4), MOD_ROW(5), MOD_ROW(6), MOD_ROW(7),
    MOD_ROW(8), MOD_ROW(9), MOD_ROW(10), MOD_ROW(11), MOD_ROW(12), MOD_ROW(13), MOD_ROW(14), MOD_ROW(15),
    MOD_ROW(16), MOD_ROW(17), MOD_ROW(18), MOD_ROW(19), MOD_ROW(20), MOD_ROW(21), MOD_ROW(22), MOD_ROW(23),
    MOD_ROW(24), MOD_ROW(25), MOD_ROW(26), MOD_ROW(27), MOD_ROW(28), MOD_ROW(29), MOD_ROW(30), MOD_ROW(31),
    /* ---- On every tab ---- */
    {"quit", "Quit to desktop", "Ends the game, as closing its window does. Progress since the last save is lost. A asks once more first.", NULL, "quit", A_QUIT, 0,
     {"quit"}, {"Quit"}, PG_ALL},      /* issues 212, 277: a pad-only player in fullscreen had no way out */

    /* ---- PG_KB: Keyboard & Mouse remapping ---- */
    {"mouse_camera", "Mouse camera", "The mouse turns the camera once you click the game window. Right stick: as a stick, with its dead zone and top speed.", NULL, GAME_MOUSE_CAMERA_DEFAULT, A_MCAM, 0,
     {"off", "stick", "on"}, {"Off", "Right stick", "On"}, PG_KB},
    {"mouse_sensitivity", "Mouse sensitivity", "How far the mouse turns the camera. 1.0 \xC3\x97: about 0.06 degrees a count.", NULL, "1.0", A_MSENS, 0,
     {"0.4", "0.6", "0.8", "1.0", "1.25", "1.5", "2.0", "3.0"}, {"0.4 \xC3\x97", "0.6 \xC3\x97", "0.8 \xC3\x97", "1.0 \xC3\x97", "1.25 \xC3\x97", "1.5 \xC3\x97", "2.0 \xC3\x97", "3.0 \xC3\x97"}, PG_KB},
    {"mouse_invert_y", "Mouse invert Y", "On: the mouse up turns the camera down.", NULL, "off", A_MINV, 0,
     {"off", "on"}, {"Off", "On"}, PG_KB},
    {"mouse_spin", "Mouse spin", "Circle the mouse to spin the stick where the game asks for it (with Mouse camera on).", NULL, "on", A_PADKEY, 0,
     {"off", "on"}, {"Off", "On"}, PG_KB},
    KB_ROW("kb_ls_up",    "Left Stick Up",       17),
    KB_ROW("kb_ls_down",  "Left Stick Down",     19),
    KB_ROW("kb_ls_left",  "Left Stick Left",     16),
    KB_ROW("kb_ls_right", "Left Stick Right",    18),
    KB_ROW("kb_walk",     "Walk (Slow)",         24),
    KB_ROW("kb_l",        "L",                    6),
    KB_ROW("kb_zl",       "ZL",                   8),
    KB_ROW("kb_l3",       "Left Stick Press (L3)", 4),
    KB_ROW("kb_rs_up",    "Right Stick Up",      21),
    KB_ROW("kb_rs_down",  "Right Stick Down",    23),
    KB_ROW("kb_rs_left",  "Right Stick Left",    20),
    KB_ROW("kb_rs_right", "Right Stick Right",   22),
    KB_ROW("kb_zr",       "ZR",                   9),
    KB_ROW("kb_r",        "R",                    7),
    KB_ROW("kb_r3",       "Right Stick Press (R3)", 5),
    KB_ROW("kb_a",        "A",                    0),
    KB_ROW("kb_b",        "B",                    1),
    KB_ROW("kb_x",        "X",                    2),
    KB_ROW("kb_y",        "Y",                    3),
    KB_ROW("kb_up",       "D-Pad Up",            13),
    KB_ROW("kb_down",     "D-Pad Down",          15),
    KB_ROW("kb_left",     "D-Pad Left",          12),
    KB_ROW("kb_right",    "D-Pad Right",         14),
    KB_ROW("kb_plus",     "Plus",                10),
    KB_ROW("kb_minus",    "Minus",               11),
    {"kb_reset", "Reset keyboard defaults", "Restores all keyboard & mouse bindings to their built-in defaults. Press twice to confirm.", NULL, "reset", A_KB_RESET, 0,
     {"reset"}, {"Reset"}, PG_KB},

    /* ---- PG_PAD: Controller Button remapping (all 16 Switch Pro buttons) ---- */
#ifdef GAME_PAD_LAYOUTS
    {"pad_character", "Character", "Each character keeps a layout.", NULL, "", A_PAD_WHO, 0, {GAME_PAD_LAYOUTS}, {GAME_PAD_LAYOUTS}, PG_PAD},
    {"pad_preset", "Preset", "The game's own control types, as a start. The first: no layout, what the save has.", NULL, "", A_PAD_PRESET, 0, {GAME_PAD_PRESETS}, {GAME_PAD_PRESETS}, PG_PAD},
#endif
    PAD_ROW("pad_l",      "L",                    6),
    PAD_ROW("pad_zl",     "ZL",                   8),
    PAD_ROW("pad_l3",     "Left Stick Press (L3)", 4),
    PAD_ROW("pad_zr",     "ZR",                   9),
    PAD_ROW("pad_r",      "R",                    7),
    PAD_ROW("pad_r3",     "Right Stick Press (R3)", 5),
    PAD_ROW("pad_a",      "A",                    0),
    PAD_ROW("pad_b",      "B",                    1),
    PAD_ROW("pad_x",      "X",                    2),
    PAD_ROW("pad_y",      "Y",                    3),
    PAD_ROW("pad_plus",   "Plus",                10),
    PAD_ROW("pad_minus",  "Minus",               11),
    PAD_ROW("pad_up",     "D-Pad Up",            13),
    PAD_ROW("pad_down",   "D-Pad Down",          15),
    PAD_ROW("pad_left",   "D-Pad Left",          12),
    PAD_ROW("pad_right",  "D-Pad Right",         14),
    {"pad_reset", "Reset controller defaults", PAD_LAYOUTS ? "Back to the game's own layout. Press twice to confirm." : "Restores all controller button remaps to the standard Switch layout. Press twice to confirm.", NULL, "reset", A_PAD_RESET, 0,
     {"reset"}, {"Reset"}, PG_PAD},
};
/* the A_PADKEY rows: read as controllers.ini has them; a set writes the file and counts at once */
static const char *mash_setting(void) { return nnpad_mash_assist() ? "on" : "off"; }
static const char *spin_setting(void) { return nnpad_mouse_spin() ? "on" : "off"; }
#define PAD_SWITCH_FN(id, key, name, note, help) \
    static const char *pad_switch_get_##id(void) { return nnpad_game_switch(GAME_PAD_SWITCH_##id) ? "on" : "off"; } \
    static int pad_switch_set_##id(const char *val) { return nnpad_game_switch_set(GAME_PAD_SWITCH_##id, val); }
GAME_PAD_SWITCHES(PAD_SWITCH_FN)
#define PAD_SWITCH_ENTRY(id, key, name, note, help) {key, pad_switch_get_##id, pad_switch_set_##id},
static const struct { const char *key, *(*get)(void); int (*set)(const char *); } k_pad_keys[] = {
    GAME_PAD_SWITCHES(PAD_SWITCH_ENTRY)
    {"xbox_buttons", nnpad_xbox_buttons_setting, nnpad_xbox_buttons_set},
    {"deadzone", nnpad_deadzone_setting, nnpad_deadzone_set},
    {"invert_camera_x", nnpad_invert_camera_x_setting, nnpad_invert_camera_x_set},
    {"invert_camera_y", nnpad_invert_camera_y_setting, nnpad_invert_camera_y_set},
    {"rumble_strength", nnpad_rumble_setting, nnpad_rumble_set},
    {"hd_rumble", nnpad_hd_rumble_setting, nnpad_hd_rumble_set},
    {"mash_assist", mash_setting, nnpad_mash_assist_set},
    {"mouse_spin", spin_setting, nnpad_mouse_spin_set},
};
static int pad_key(const char *key) { int k = 0; while (strcmp(k_pad_keys[k].key, key)) k++; return k; }      /* (every A_PADKEY row is in the table) */
#define NROW ((int)(sizeof k_rows / sizeof k_rows[0]))
#define PRESET_KEY(key, ...) {key, {__VA_ARGS__}},
static const struct { const char *key, *val[4]; } k_presets[] = { GAME_GFX_PRESETS(PRESET_KEY) };
#define NPRESET ((int)(sizeof k_presets / sizeof k_presets[0]))
#define PCM_MAX_VIS 11                                     /* max visible rows per page before scrolling */

static SRWLOCK g_lock = SRWLOCK_INIT;
static volatile LONG g_open, g_work, g_job;
static ULONGLONG g_open_at, g_close_at;                    /* the opening's and the closing's start (the GPU path animates them: pcmenu_gpu_scene) */
#define PCM_OPEN_MS 320                                        /* the opening: a quick start, a gradual finish (ease_out) */
#define PCM_CLOSE_MS 220                                       /* the closing: the same way back, quicker */
static volatile LONG g_release;                            /* a bit per npad id: that player still holds what was pressed in the menu */
static int g_sel, g_cur[NROW], g_start[NROW], g_shown[NROW], g_lock_why[NROW], g_inited, g_said_restart[NROW], g_nowin;
static char g_raw[NROW][32];                               /* a value of the file that is none of the row's: shown as it is */
static unsigned g_ver;
static int g_env_cut, g_env_set[NROW];
static int g_swap;                                         /* swap_confirm as this opening of the panel began: a change must not turn the press that made it into "close" */
static int g_quit_ask, g_reset_ask;                        /* two-press confirmation for Quit and Reset rows */
static int g_page, g_scroll, g_tab_sel;                    /* PG_*; the first row in view; the tab's row to go back to from PG_KB and PG_PAD */
static int g_tab_x[PG_TABS][2], g_tab_y[2];                /* where the tabs were drawn (for clicks) */
static int g_cap = -1, g_cap_armed;                        /* row index currently waiting for press-to-bind capture (-1 = none) */
static ULONGLONG g_cap_t;
static int g_mods;                                         /* the mods with switches (0: no Mods tab) */
static int g_who;                                          /* PG_PAD: whose layout is shown (GAME_PAD_LAYOUTS) */
static int g_direct;                                       /* PG_PAD was opened from the game (pcmenu_open_pad): back closes the panel */
static int g_kb_col;                                       /* the key of a binding the keyboard page's rows act on: 0 the first, 1 the second */
static char g_status[96];                                  /* transient confirmation note under the rows */
static int g_fam, g_letter;                                /* the button names of the hints */
/* 1 = no row: not this game's, or not for this platform: on Android no window, keyboard, mouse, upscaler libraries or HDR desktop,
 * and the picture takes the screen's shape (gfx_options.c). A game's own screen asks the same (game_options.h). */
int pcmenu_key_hidden(const char *key) {
#ifdef __ANDROID__
    static const char *const k[] = {"window", "size", "upscaler", "sharpness", "frame_generation", "frame_generator", "frame_generation_hud", "hdr", "hdr_format", "hdr_paper_white", "hdr_peak", "hdr_gamma", "aspect", "aspect_ratio", "kb_controls"};
    for (size_t i = 0; i < sizeof k / sizeof k[0]; i++) if (!strcmp(key, k[i])) return 1;
#endif
    return !game_row(key);
}
/* the environment as the program started (gfx_options sets AG_CUTSCENE_FPS itself, later) */
__attribute__((constructor)) static void pcmenu_env(void) {
    for (int i = 0; i < NROW; i++) g_env_set[i] = k_rows[i].env && getenv(k_rows[i].env) != NULL;
}
static int row_on(int i) { return g_shown[i] && (k_rows[i].page == g_page || (k_rows[i].page == PG_ALL && g_page < PG_TABS)) && (strncmp(k_rows[i].key, "hdr_", 4) || nvn_vk_hdr_on()); }      /* HDR's two brightness rows: while the picture goes out as HDR */
static int row_count(int i) {
    if (k_rows[i].apply == A_PAD_BIND) return 17;          /* 0 = Unbound, 1..16 = Pro button 0..15 */
    int n = 0; while (n < ROW_VALUES && k_rows[i].val[n]) n++; return n;
}
static int find_val(int i, const char *v) {
    for (int k = 0; k < row_count(i); k++) {
        if (!_stricmp(k_rows[i].val[k], v)) return k;
        char *e; double a = strtod(v, &e), b = atof(k_rows[i].val[k]);       /* numbers: 1 = 1.0, 0.50 = 0.5 */
        if (e != v && !*e && strspn(k_rows[i].val[k], "+-.0123456789") == strlen(k_rows[i].val[k]) && fabs(a - b) < 1e-6) return k;
    }
    return -1;
}
static int page_list(int out[NROW]) {
    int n = 0;
    for (int i = 0; i < NROW; i++) if (row_on(i)) out[n++] = i;
    return n;
}
static void ensure_visible(void) {
    int list[NROW], total = page_list(list), pos = 0;
    for (int k = 0; k < total; k++) if (list[k] == g_sel) { pos = k; break; }
    int vis = total <= PCM_MAX_VIS ? total : PCM_MAX_VIS;
    if (vis <= 0) { g_scroll = 0; return; }
    if (pos < g_scroll) g_scroll = pos;
    if (pos >= g_scroll + vis) g_scroll = pos - vis + 1;
    if (g_scroll > total - vis) g_scroll = total - vis;
    if (g_scroll < 0) g_scroll = 0;
}
static void controls_sync(void) {                          /* refresh the PG_KB and PG_PAD row states from nnpad_sdl.c */
    char v[64];
    for (int i = 0; i < NROW; i++) {
        const Row *r = &k_rows[i];
        if (r->apply == A_MCAM) { g_cur[i] = find_val(i, nnpad_mouse_cam_setting()); g_start[i] = g_cur[i]; }
        else if (r->apply == A_MINV) { g_cur[i] = find_val(i, nnpad_mouse_inv_setting()); g_start[i] = g_cur[i]; }
        else if (r->apply == A_MSENS) {
            nnpad_mouse_sens_setting(v, sizeof v);
            if ((g_cur[i] = find_val(i, v)) < 0) snprintf(g_raw[i], sizeof g_raw[i], "%s", v);
            g_start[i] = g_cur[i];
        } else if (r->apply == A_PADKEY && r->page == PG_KB) {      /* (the reset sets it) */
            g_start[i] = g_cur[i] = find_val(i, k_pad_keys[pad_key(r->key)].get());
        } else if (r->apply == A_PAD_BIND) {
            int pb = game_pad_button(g_who, r->slot);
            g_cur[i] = pb >= 0 ? pb + 1 : 0;
            g_start[i] = g_cur[i];
        } else if (r->apply == A_PAD_WHO) g_start[i] = g_cur[i] = g_who;
        else if (r->apply == A_PAD_PRESET && (g_start[i] = g_cur[i] = game_pad_preset(g_who)) < 0) snprintf(g_raw[i], sizeof g_raw[i], "Custom");
    }
}
static void mods_show(void) {                              /* the Mods rows from nnfs.c as it is now */
    g_mods = mod_switch_mod_count();
    if (g_mods > NMOD) g_mods = NMOD;
    for (int i = 0; i < NROW; i++)
        if (k_rows[i].apply == A_MOD) { g_shown[i] = k_rows[i].slot < g_mods; g_cur[i] = g_start[i] = g_shown[i] && mod_switch_mod_get(k_rows[i].slot) != 0; }
}
static int tab_on(int t) { return t == PG_MODS ? g_mods > 0 : t != PG_MP || GAME_MULTIPLAYER; }
static void page_switch(int page, int restore_sel) {
    if (page == PG_MODS) mods_show();
    if (g_page < PG_TABS && page >= PG_TABS) g_tab_sel = g_sel;
    g_page = page; g_cap = -1; g_kb_col = 0; g_direct = 0; g_quit_ask = 0; g_reset_ask = 0; g_status[0] = 0; g_scroll = 0;
    if (page >= PG_TABS) controls_sync();
    if (page < PG_TABS && restore_sel >= 0 && restore_sel < NROW && row_on(restore_sel)) {
        g_sel = restore_sel;
    } else {
        g_sel = 0;
        while (g_sel < NROW - 1 && !row_on(g_sel)) g_sel++;
    }
    ensure_visible();
}
static void page_go(void) { page_switch(PG_DISPLAY, -1); }          /* the first row shown on the first tab */
static void tab_go(int tab, int dir) {                     /* the tab, or the next one shown that way */
    do tab = (tab + PG_TABS) % PG_TABS; while (!tab_on(tab) && (tab += dir, 1));
    page_switch(tab, -1);
}
static int preset_row(int m) {                             /* the row of the preset's key m, -1 when this game does not have it */
    int j = 0;
    while (j < NROW && strcmp(k_rows[j].key, k_presets[m].key)) j++;
    return j < NROW && g_shown[j] ? j : -1;
}
static void preset_sync(void) {                            /* the preset row follows the rows it sets: a preset, or Custom */
    int p = -1;
    for (int k = 0; k < 4 && p < 0; k++) {
        p = k;
        for (int m = 0; m < NPRESET; m++) { int j = preset_row(m); if (j >= 0 && g_cur[j] != find_val(j, k_presets[m].val[k])) p = -1; }
    }
    for (int i = 0; i < NROW; i++) if (k_rows[i].apply == A_GFX_PRESET && (g_cur[i] = p) < 0) snprintf(g_raw[i], sizeof g_raw[i], "Custom");
}
/* from Storybook #33: the HUD area does nothing at 16:9: locked while the game runs at it and aspect_ratio (row ar, the one above) stays at it */
static int hud_locked(int ar) {
    const char *e = getenv("RECOMPS_ASPECT");
    float a = e ? (float)atof(e) : 0.0f, n, d = 1.0f;
    if (a >= 0.25f && a <= 8.0f && fabsf(a - 16.0f / 9.0f) >= 0.005f) return 0;
    if (g_cur[ar] >= 0) return !strcmp(k_rows[ar].val[g_cur[ar]], "16:9");
    if (sscanf(g_raw[ar], "%f:%f", &n, &d) < 1 || d <= 0.0f) return 1;      /* (as the reader takes it: the game's own) */
    return !(n / d >= 0.25f && n / d <= 8.0f) || fabsf(n / d - 16.0f / 9.0f) < 0.005f;
}
static void menu_init(void) {                              /* the first time: the file's values = what runs (again: ini_poll) */
    const GfxOptions *o = gfx_options();
    char v[64];
    for (int i = 0; i < NROW; i++) {
        const Row *r = &k_rows[i];
        if (r->apply == A_KB_BIND || r->apply == A_PAD_BIND || r->apply == A_PAD_WHO || r->apply == A_PAD_PRESET || r->apply == A_KB_RESET || r->apply == A_PAD_RESET || r->apply == A_PAGE_KB || r->apply == A_PAGE_PAD || r->apply == A_QUIT || r->apply >= A_MP_STATUS) {
            g_shown[i] = !pcmenu_key_hidden(r->key); g_cur[i] = 0; g_start[i] = 0; g_lock_why[i] = 0; continue;
        }
        if (r->apply == A_MOD) continue;                   /* (mods_show) */
        int have = r->apply == A_SIZE || r->apply == A_PROMPTS || r->apply == A_MENU_SWAP || r->apply == A_LAYOUT ||
                   r->apply == A_MCAM || r->apply == A_MSENS || r->apply == A_MINV || r->apply == A_PADKEY || gfx_ini_get(r->key, v, sizeof v);
        if (r->apply == A_WINDOW) { static const char *const w[3] = {"windowed", "borderless", "fullscreen"}; snprintf(v, sizeof v, "%s", w[o->window_mode]); have = 1; }      /* [affogato] what runs: Big Picture's borderless included (gfx_options.c) */
        else if (r->apply == A_SIZE) snprintf(v, sizeof v, "%dx%d", o->width, o->height);      /* AG_WINDOW included */
        else if (!strcmp(r->key, "frame_rate") && (!g_inited || g_env_set[i] || !have)) snprintf(v, sizeof v, "%d", o->frame_rate);      /* AG_FRAME_RATE and 30..960 clamp included */
        else if (!strcmp(r->key, "aspect_ratio") && g_env_set[i] && getenv("RECOMPS_ASPECT")) snprintf(v, sizeof v, "%s", getenv("RECOMPS_ASPECT"));
        else if (!strcmp(r->key, "hud_area")) snprintf(v, sizeof v, "%s", o->hud_centre ? "16:9" : "screen");      /* RECOMPS_HUD_CENTRE included */
        else if (r->apply == A_CUT) snprintf(v, sizeof v, "%d", o->cutscene_fps == 60 ? 60 : 30);
        else if (r->apply == A_PROMPTS) snprintf(v, sizeof v, "%s", nnpad_prompts_setting());
        else if (r->apply == A_MENU_SWAP) snprintf(v, sizeof v, "%s", nnpad_menu_swap_setting());
        else if (r->apply == A_LAYOUT) snprintf(v, sizeof v, "%s", nnpad_layout_setting());
        else if (r->apply == A_MCAM) snprintf(v, sizeof v, "%s", nnpad_mouse_cam_setting());
        else if (r->apply == A_MINV) snprintf(v, sizeof v, "%s", nnpad_mouse_inv_setting());
        else if (r->apply == A_MSENS) nnpad_mouse_sens_setting(v, sizeof v);
        else if (r->apply == A_PADKEY) snprintf(v, sizeof v, "%s", k_pad_keys[pad_key(r->key)].get());
        else if (!have) snprintf(v, sizeof v, "%s", r->dflt ? r->dflt : "");
        g_shown[i] = !pcmenu_key_hidden(r->key) && (!r->optional || have);
        if ((g_cur[i] = find_val(i, v)) < 0) {
            if (!strcmp(r->key, "frame_rate")) snprintf(g_raw[i], sizeof g_raw[i], "%s fps", v);
            else snprintf(g_raw[i], sizeof g_raw[i], "%s", v);
        }
        g_start[i] = g_cur[i];
        g_lock_why[i] = g_env_set[i] ? 1 : r->apply == A_SIZE && g_cur[i - 1] ? 3 : !strcmp(r->key, "hud_area") && hud_locked(i - 1) ? 4 : 0;   /* 3: not windowed (the window row is the one above); 4: at 16:9 */
    }
    preset_sync();
    for (int i = 0; i < NROW; i++) if (k_rows[i].apply == A_GFX_PRESET) g_start[i] = g_cur[i];
    controls_sync();
    if (!row_on(g_sel)) page_go();
    g_inited = 1;
}

/* ---------------------------------------------------------------- drawing (BGRA, on the CPU) */
/* Clean generic dark-slate + warm-amber styling matching launcher/ui/launcher.rcss:
 * a crisp right-side drawer (straight vertical edge) over the paused game frame, with Source Sans 3 typography,
 * a warm-amber focus accent, and a clean full-screen first-start shader-prep screen. */
static stbtt_fontinfo g_f_ui, g_f_uib;                     /* Source Sans 3 Regular and SemiBold */
static uint8_t *g_px;                                      /* the panel */
static int g_pw, g_ph, g_rect[4], g_for_w, g_for_h;
typedef struct { uint8_t *px; int n, x0, y0, x1, y1; } Layer;
static Layer *g_to;
static void layer_clear(Layer *l) {
    if (!l->px || l->n != g_pw * g_ph) { free(l->px); l->px = calloc((size_t)g_pw * g_ph, 4); l->n = g_pw * g_ph; }
    else memset(l->px, 0, (size_t)g_pw * g_ph * 4);
    l->x0 = g_pw; l->y0 = g_ph; l->x1 = l->y1 = 0;
}
static void layer_free(Layer *l) { free(l->px); l->px = NULL; l->n = 0; }
static void layer_over(const Layer *l) {
    if (!l->px) return;
    for (int j = l->y0; j < l->y1; j++) for (int i = l->x0; i < l->x1; i++) {
        const uint8_t *q = l->px + ((size_t)j * g_pw + i) * 4;
        if (!q[3]) continue;
        uint8_t *p = g_px + ((size_t)j * g_pw + i) * 4;
        float k = 1 - q[3] / 255.0f;
        p[0] = (uint8_t)(p[0] * k + q[0] + 0.5f); p[1] = (uint8_t)(p[1] * k + q[1] + 0.5f); p[2] = (uint8_t)(p[2] * k + q[2] + 0.5f);
    }
}
static void layer_blend(int x, int y, float b, float g, float r, float a) {
    Layer *l = g_to;
    uint8_t *p = l->px + ((size_t)y * g_pw + x) * 4;
    float k = 1 - a;
    p[0] = (uint8_t)(p[0] * k + b + 0.5f); p[1] = (uint8_t)(p[1] * k + g + 0.5f); p[2] = (uint8_t)(p[2] * k + r + 0.5f); p[3] = (uint8_t)(p[3] * k + a * 255 + 0.5f);
    if (x < l->x0) l->x0 = x; if (y < l->y0) l->y0 = y; if (x + 1 > l->x1) l->x1 = x + 1; if (y + 1 > l->y1) l->y1 = y + 1;
}
static unsigned g_drawn_ver = ~0u, g_gen;
static int g_row_y[NROW], g_row_h, g_row_x0[NROW], g_row_x1[NROW], g_val_x0[NROW], g_val_x1[NROW], g_close_r[4], g_sb_r[4];      /* sb_r: the scrollbar's click zone (w 0: none) */
typedef struct { uint8_t b, g, r; } Rgb;                   /* BGRA byte order */
static void put(int x, int y, Rgb c, float a) {
    if (x < 0 || y < 0 || x >= g_pw || y >= g_ph || a <= 0) return;
    if (g_to) { if (a > 1) a = 1; layer_blend(x, y, c.b * a, c.g * a, c.r * a, a); return; }
    uint8_t *p = g_px + ((size_t)y * g_pw + x) * 4;
    if (a >= 1) { p[0] = c.b; p[1] = c.g; p[2] = c.r; p[3] = 255; return; }
    p[0] = (uint8_t)(p[0] + (c.b - p[0]) * a); p[1] = (uint8_t)(p[1] + (c.g - p[1]) * a); p[2] = (uint8_t)(p[2] + (c.r - p[2]) * a);
}
static Rgb mix(Rgb a, Rgb b, float t) { Rgb c = {(uint8_t)(a.b + (b.b - a.b) * t), (uint8_t)(a.g + (b.g - a.g) * t), (uint8_t)(a.r + (b.r - a.r) * t)}; return c; }
static void rect(int x, int y, int w, int h, Rgb c, float a) { for (int j = y; j < y + h; j++) for (int i = x; i < x + w; i++) put(i, j, c, a); }
static void rrect(float x, float y, float w, float h, float r, Rgb c, float alpha) {
    if (r > h * 0.5f) r = h * 0.5f;
    if (r > w * 0.5f) r = w * 0.5f;
    int x0 = (int)floorf(x) - 1, y0 = (int)floorf(y) - 1, x1 = (int)ceilf(x + w) + 1, y1 = (int)ceilf(y + h) + 1;
    float cx = x + w * 0.5f, cy = y + h * 0.5f, hw = w * 0.5f - r, hh = h * 0.5f - r;
    for (int j = y0; j <= y1; j++) for (int i = x0; i <= x1; i++) {
        float dx = fabsf(i + 0.5f - cx) - hw, dy = fabsf(j + 0.5f - cy) - hh;
        float ox = dx > 0 ? dx : 0, oy = dy > 0 ? dy : 0, in = dx > dy ? dx : dy;
        float d = sqrtf(ox * ox + oy * oy) + (in < 0 ? in : 0) - r;
        float cov = 0.5f - d;
        if (cov > 0) put(i, j, c, (cov > 1 ? 1 : cov) * alpha);
    }
}
static void disc(float cx, float cy, float r, Rgb c, float ring) {
    for (int y = (int)(cy - r - 1); y <= (int)(cy + r + 1); y++) for (int x = (int)(cx - r - 1); x <= (int)(cx + r + 1); x++) {
        float d = sqrtf((x + 0.5f - cx) * (x + 0.5f - cx) + (y + 0.5f - cy) * (y + 0.5f - cy)), a = r - d + 0.5f;
        if (ring > 0) { float b = d - (r - ring) + 0.5f; a = a < b ? a : b; }
        put(x, y, c, a > 1 ? 1 : a);
    }
}
static void soft_disc(float cx, float cy, float r, Rgb c, float a) {
    for (int y = (int)(cy - r); y <= (int)(cy + r); y++) for (int x = (int)(cx - r); x <= (int)(cx + r); x++) {
        float d = sqrtf((x + 0.5f - cx) * (x + 0.5f - cx) + (y + 0.5f - cy) * (y + 0.5f - cy)) / r;
        if (d < 1) put(x, y, c, a * (1 - d) * (1 - d));
    }
}

#define NOCLIP (-1e9f)
typedef struct {
    int art;
    float x, y, w, h, deg, alpha, ann0, ann1;
    float clip_top; int clip_right;
    float clip2_top; int clip2_right;
    float y0, y1;
} PcmSprite;
static int g_gpu;

/* ---- text ---- */
static int utf8(const char **s) {
    const unsigned char *p = (const unsigned char *)*s;
    int c = *p++;
    if (c >= 0xF0) { c = (c & 7) << 18 | (p[0] & 63) << 12 | (p[1] & 63) << 6 | (p[2] & 63); p += 3; }
    else if (c >= 0xE0) { c = (c & 15) << 12 | (p[0] & 63) << 6 | (p[1] & 63); p += 2; }
    else if (c >= 0xC0) { c = (c & 31) << 6 | (p[0] & 63); p += 1; }
    *s = (const char *)p;
    return c;
}
static float text_w(const stbtt_fontinfo *f, const char *s, float px, float track) {
    float sc = stbtt_ScaleForPixelHeight(f, px), w = 0;
    int prev = 0, adv, lsb;
    while (*s) { int c = utf8(&s); if (prev) w += sc * stbtt_GetCodepointKernAdvance(f, prev, c); stbtt_GetCodepointHMetrics(f, c, &adv, &lsb); w += adv * sc + track; prev = c; }
    return w - (prev ? track : 0);
}
static float text_a(const stbtt_fontinfo *f, float x, int base, const char *s, float px, Rgb col, float track, float alpha) {      /* returns the pen's end */
    static uint8_t buf[256 * 256];
    float sc = stbtt_ScaleForPixelHeight(f, px);
    int prev = 0, adv, lsb;
    while (*s) {
        int c = utf8(&s), x0, y0, x1, y1;
        if (prev) x += sc * stbtt_GetCodepointKernAdvance(f, prev, c);
        float fx = x - floorf(x);
        stbtt_GetCodepointBitmapBoxSubpixel(f, c, sc, sc, fx, 0, &x0, &y0, &x1, &y1);
        int w = x1 - x0, h = y1 - y0;
        if (w > 0 && h > 0 && w <= 256 && h <= 256) {
            stbtt_MakeCodepointBitmapSubpixel(f, buf, w, h, w, sc, sc, fx, 0, c);
            for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) if (buf[j * w + i]) put((int)floorf(x) + x0 + i, base + y0 + j, col, buf[j * w + i] / 255.0f * alpha);
        }
        stbtt_GetCodepointHMetrics(f, c, &adv, &lsb);
        x += adv * sc + track;
        prev = c;
    }
    return x;
}
static float text(const stbtt_fontinfo *f, float x, int base, const char *s, float px, Rgb col, float track) { return text_a(f, x, base, s, px, col, track, 1); }
static int wrap(const stbtt_fontinfo *f, char lines[][160], int maxl, const char *s, float px, float track, float width) {      /* word wrap; track: the letter spacing it is drawn with */
    int n = 0;
    while (*s && n < maxl) {
        char line[160] = "";
        const char *best = s;
        for (const char *p = s; ; p++) {
            if (*p == ' ' || !*p) {
                char t[160]; size_t len = (size_t)(p - s) < sizeof t - 1 ? (size_t)(p - s) : sizeof t - 1;
                memcpy(t, s, len); t[len] = 0;
                if (best != s && ((size_t)(p - s) > len || text_w(f, t, px, track) > width)) break;      /* (> len: longer than a line of ours holds) */
                memcpy(line, t, len + 1); best = p;
                if (!*p) break;
            }
        }
        snprintf(lines[n++], 160, "%s", line);
        s = *best ? best + 1 : best;
    }
    return n;
}
static void alloc_panel(int pw, int ph) {
    if (pw * ph != g_pw * g_ph) { free(g_px); g_px = malloc((size_t)pw * ph * 4); }
    g_pw = pw; g_ph = ph;
}
static float scale_of(int W, int H) { float s = (float)W / 1280.0f < (float)H / 720.0f ? (float)W / 1280.0f : (float)H / 720.0f; return s < 0.45f ? 0.45f : s; }
static struct { int on, pct, eta, reading; long long done, total; char info[96]; } g_prep;
static uint8_t *g_bg; static int g_bg_w, g_bg_h;
/* The panel's look: the shared one below, or the game's (game_panel.h in its folder, which replaces all of this: the colours by
 * role, the PANEL_* sizes and fonts, and the functions panel_ground, panel_sel, panel_row, panel_foot and draw_prep). With
 * GAME_PANEL_ART it also has the pictures the GPU draws every frame over the ground (turning parts), as textures:
 *   void *panel_art_pixels(int id, int *w, int *h)    picture id (0 .. GAME_PANEL_ART - 1) as premultiplied BGRA, malloc'd; NULL: none
 *   int panel_art(int kind, int W, int H, float s, float dx, float edge, PcmSprite *out, int max)    where they are now (kind 1 the
 *       panel, its left edge at edge and moved dx to the right as it opens, 3 the first-start screen); returns how many
 * and while g_gpu is 0 (no GPU path) its panel_ground and draw_prep draw them where they stand. */
#if __has_include("game_panel.h")
#include "game_panel.h"
#else
static const Rgb C_BG       = {26, 20, 18};                /* #12141a */
static const Rgb C_BG_LO    = {22, 16, 14};                /* #0e1016 */
static const Rgb C_PANEL    = {36, 28, 24};                /* #181c24 */
static const Rgb C_PANEL_LO = {30, 23, 20};                /* #14171e */
static const Rgb C_ROW_SEL  = {58, 43, 37};                /* #252b3a */
static const Rgb C_ROW_CAP  = {66, 38, 92};                /* warm capture highlight */
static const Rgb C_BORDER   = {64, 49, 42};                /* #2a3140 */
static const Rgb C_DIVIDER  = {55, 42, 36};                /* #242a37 */
static const Rgb C_TRACK    = {27, 20, 17};                /* #11141b */
static const Rgb C_TEXT     = {248, 243, 240};             /* #f0f3f8 */
static const Rgb C_MUTED    = {169, 150, 140};             /* #8c96a9 */
static const Rgb C_ACCENT   = {78, 154, 217};              /* #d99a4e */
static const Rgb C_ACCENT_HI= {107, 176, 230};             /* #e6b06b */
static const Rgb C_WHITE    = {255, 255, 255};
static const Rgb C_RED      = {96, 82, 224};               /* #e05260 */
static const Rgb C_BAND     = {32, 23, 20};                /* #141720 */
static const Rgb C_FOOT     = {24, 18, 16};                /* #101218 */
/* the roles that are one of the colours above in this look */
#define C_TAB_ON    C_WHITE                                /* the tab shown */
#define C_SEL_TEXT  C_WHITE                                /* on the chosen row (panel_sel): its label and arrows, its value, an empty key */
#define C_SEL_VALUE C_ACCENT_HI
#define C_SEL_MUTED C_MUTED
#define C_SEL_KEY2  C_ACCENT                               /* the key of the chosen row that Enter does not act on; the line under the other one */
#define C_SEL_LINE  C_ACCENT
#define C_SEL_LINE_CAP C_RED
#define C_NOTE      C_ACCENT_HI                            /* the status line */
#define PANEL_LEFT 34                                      /* the rows' distance from the panel's edge, a label's from its row's */
#define PANEL_LABEL_X 16
#define PANEL_HEAD (&g_f_uib)                              /* the title's and the tabs' font */
#define PANEL_LABEL(sel) ((sel) ? &g_f_uib : &g_f_ui)
#define PANEL_ROWS_SLIDE 0                                 /* 1: the rows come in one after the other as the panel opens */
static int panel_fonts(void) { return 1; }
static void panel_ground(int W, int H, float s, float edge) {
    int ex = (int)edge, bw = (int)(3 * s) < 2 ? 2 : (int)(3 * s);
    for (int y = 0; y < H; y++) rect(0, y, ex, 1, mix(C_BG, C_BG_LO, (float)y / H), 1);
    for (int y = 0; y < H; y++) rect(ex, y, W - ex, 1, mix(C_PANEL, C_PANEL_LO, (float)y / H), 1);
    rect(ex, 0, bw, H, C_ACCENT, 0.9f);
    rect(ex + bw, 0, 1, H, C_BORDER, 1);
}
static void panel_sel(float left, float y, float width, float rowh, float s, int cap, int row) {      /* under the chosen row; cap: it waits for a key */
    (void)row;
    rrect(left, y + 2 * s, width, rowh - 4 * s, 6 * s, cap ? C_ROW_CAP : C_ROW_SEL, 1);
    rrect(left, y + 6 * s, 4 * s, rowh - 12 * s, 2 * s, cap ? C_RED : C_ACCENT, 1);
}
static void panel_row(float left, float y, float width, float rowh, float s) {      /* under the other rows */
    (void)s;
    rect((int)left, (int)y + (int)rowh - 1, (int)width, 1, C_DIVIDER, 0.85f);
}
static void panel_foot(int ex, int W, int H, float band_y, float s) {      /* under the help text and the button hints */
    rect(ex, (int)band_y, W - ex, (int)(54 * s), C_BAND, 1);
    rect(ex, (int)band_y, W - ex, 1, C_BORDER, 1);
    rect(ex, (int)(H - 64 * s), W - ex, (int)(64 * s), C_FOOT, 1);
    rect(ex, (int)(H - 64 * s), W - ex, 1, C_DIVIDER, 1);
}
/* The first-start screen (nvn_vk_draw.c prep_first_hold): holds the first frame while shaders are prepared */
static void draw_prep(int W, int H) {
    float s = scale_of(W, H);
    alloc_panel(W, H);
    if (!g_px) return;
    g_rect[0] = 0; g_rect[1] = 0; g_rect[2] = W; g_rect[3] = H;
    if (g_bg && (g_bg_w != W || g_bg_h != H)) { free(g_bg); g_bg = NULL; }
    if (!g_bg) {
        for (int y = 0; y < H; y++) rect(0, y, W, 1, mix(C_BG, C_BG_LO, (float)y / H), 1);
        soft_disc(W * 0.78f, H * 0.24f, H * 0.75f, C_ACCENT, 0.12f);

        float lx = 72 * s;
        int pb = (int)(56 * s);
        float x = text(&g_f_uib, lx, pb, PROJECT_NAME, 15 * s, C_ACCENT, 2 * s) + 12 * s;
        x = text(&g_f_ui, x, pb, "/", 15 * s, C_MUTED, 0) + 12 * s;
        text(&g_f_uib, x, pb, "FIRST START", 15 * s, C_TEXT, 1.5f * s);
        rect((int)lx, (int)(74 * s), (int)(W - 2 * lx), 1, C_BORDER, 0.9f);

        float ttl = 48 * s;
        text(&g_f_uib, lx, (int)(168 * s + ttl * 0.8f), "Preparing shaders", ttl, C_TEXT, 0.5f * s);
        rrect(lx, 168 * s + ttl * 1.15f, 88 * s, 3 * s, 1.5f * s, C_ACCENT, 1);
        text(&g_f_ui, lx, (int)(548 * s), "First start only  \xC2\xB7  Closing the window preserves progress", 15 * s, C_MUTED, 0.4f * s);

        rect(0, (int)(H - 64 * s), W, (int)(64 * s), C_FOOT, 1);
        rect(0, (int)(H - 64 * s), W, 1, C_DIVIDER, 1);
        text(&g_f_ui, lx, (int)(H - 26 * s), g_prep.info, 14 * s, C_MUTED, 0.4f * s);

        g_bg = malloc((size_t)W * H * 4); g_bg_w = W; g_bg_h = H;
        if (g_bg) memcpy(g_bg, g_px, (size_t)W * H * 4);
    } else memcpy(g_px, g_bg, (size_t)W * H * 4);

    char t[64];
    float lx = 72 * s, big = 76 * s;
    int pb = (int)(380 * s + big * 0.78f);
    snprintf(t, sizeof t, "%d", g_prep.pct);
    float x = text(&g_f_uib, lx, pb, t, big, C_WHITE, 0);
    x = text(&g_f_uib, x + 4 * s, pb, "%", 32 * s, C_ACCENT, 0) + 22 * s;
    if (g_prep.reading) snprintf(t, sizeof t, "Reading game shader data");
    else snprintf(t, sizeof t, "%lld of about %lld stages", g_prep.done, g_prep.total);
    text(&g_f_ui, x, pb - (int)(26 * s), t, 18 * s, C_TEXT, 0.4f * s);
    if (g_prep.eta >= 0) snprintf(t, sizeof t, "About %d:%02d remaining", g_prep.eta / 60, g_prep.eta % 60);
    else snprintf(t, sizeof t, "Estimating time remaining");
    text(&g_f_ui, x, pb, t, 16 * s, C_MUTED, 0.4f * s);

    float bar_w = (float)W - 2 * lx;
    if (bar_w > 720 * s) bar_w = 720 * s;
    rrect(lx, 496 * s, bar_w, 12 * s, 6 * s, C_TRACK, 1);
    rrect(lx, 496 * s, bar_w, 12 * s, 6 * s, C_BORDER, 0.4f);
    float f = g_prep.pct / 100.0f;
    if (f > 0.005f) rrect(lx, 496 * s, bar_w * (f > 1 ? 1 : f), 12 * s, 6 * s, C_ACCENT, 1);
}
#endif
#ifndef GAME_PANEL_ART
#define GAME_PANEL_ART 0
static void *panel_art_pixels(int id, int *w, int *h) { (void)id; (void)w; (void)h; return NULL; }
static int panel_art(int kind, int W, int H, float s, float dx, float edge, PcmSprite *out, int max) { (void)kind; (void)W; (void)H; (void)s; (void)dx; (void)edge; (void)out; (void)max; return 0; }
#endif
void *pcmenu_art_pixels(int id, int *w, int *h) { return id < GAME_PANEL_ART ? panel_art_pixels(id, w, h) : NULL; }
static int fonts_init(void) {
    return stbtt_InitFont(&g_f_ui, k_font_ui, stbtt_GetFontOffsetForIndex(k_font_ui, 0)) &&
           stbtt_InitFont(&g_f_uib, k_font_uib, stbtt_GetFontOffsetForIndex(k_font_uib, 0)) && panel_fonts();
}
static const char *pad_name(int b) {                       /* the button on a pad of the family in use: by position, its Pro name's place */
    static const char *const sw[16] = {"A", "B", "X", "Y", "L3", "R3", "L", "R", "ZL", "ZR", "Plus", "Minus", "D-Left", "D-Up", "D-Right", "D-Down"};
    static const char *const face[2][2][4] = {{{"Circle", "Cross", "Triangle", "Square"}, {"Cross", "Circle", "Square", "Triangle"}}, {{"B", "A", "Y", "X"}, {"A", "B", "X", "Y"}}};
    static const char *const ps[6] = {"L1", "R1", "L2", "R2", "Options", "Create"}, *const xb[6] = {"LB", "RB", "LT", "RT", "Menu", "View"};
    if (b < 0 || b >= 16) return "Unbound";
    if (g_fam != 2 && g_fam != 3) return sw[b];
    if (b < 4) return face[g_fam == 3][g_letter][b];
    if (b == 4) return g_fam == 3 ? "LS" : "L3";
    if (b == 5) return g_fam == 3 ? "RS" : "R3";
    if (b >= 6 && b <= 11) return (g_fam == 3 ? xb : ps)[b - 6];
    return sw[b];
}
static const char *row_label(int i) {
    const char *n = k_rows[i].apply == A_MOD ? mod_switch_mod_name(k_rows[i].slot) : "";
    return n && *n ? n : game_row_text(k_rows[i].key, 0, k_rows[i].label);
}
static const char *val_name(int i) {
    static char buf[64];
    const Row *r = &k_rows[i];
    if (r->apply == A_MP_STATUS) { mp_status_text(buf, sizeof buf); return buf; }
    if (i == g_cap) return r->apply == A_KB_BIND ? "Press a key..." : "Press a button...";
    if (r->apply == A_QUIT && g_quit_ask) return "Press again to quit";
    if ((r->apply == A_KB_RESET || r->apply == A_PAD_RESET) && g_reset_ask) return "Press again to reset";
    if (r->apply == A_KB_BIND) { nnpad_kb_format(nnpad_kb_vk(r->slot), buf, sizeof buf, 0); return buf; }
    if (r->apply == A_PAGE_KB && !nnpad_kb_is_default()) return "Custom";
    if (r->apply == A_PAD_BIND) {
        if (PAD_LAYOUTS) return pad_name(g_cur[i] - 1);
        uint16_t m = nnpad_pad_bind_mask(r->slot);
        if (!m) return "Unbound";
        buf[0] = 0;
        size_t o = 0;
        for (int b = 0; b < 16; b++) if (m & (1u << b)) o += (size_t)snprintf(buf + o, sizeof buf - o, "%s%s", o ? " / " : "", pad_name(b));
        return buf;
    }
    if (GAME_NATIVE_H_DOCKED > 0 && !strcmp(r->key, "resolution_scale") && g_cur[i] >= 0) {      /* the height the game renders at in the mode it runs in */
        snprintf(buf, sizeof buf, "%s (%.0fp)", r->name[g_cur[i]], atof(r->val[g_cur[i]]) * (gfx_options()->handheld ? GAME_NATIVE_H_HANDHELD : GAME_NATIVE_H_DOCKED));
        return buf;
    }
    return g_cur[i] >= 0 ? r->name[g_cur[i]] : g_raw[i];
}
static int row_restart(int i) {                            /* a value that is not the running one yet */
    if (k_rows[i].apply == A_GFX_PRESET) {                 /* while a row it sets waits */
        for (int m = 0; m < NPRESET; m++) { int j = preset_row(m); if (j >= 0 && row_restart(j)) return 1; }
        return 0;
    }
    if (g_cur[i] == g_start[i]) return 0;
    return k_rows[i].apply == A_RESTART || (k_rows[i].apply == A_SCALE && g_open) || ((k_rows[i].apply == A_WINDOW || k_rows[i].apply == A_SIZE) && g_nowin);
}
/* a button hint on the pale band: the button that acts as Pro button b (0 = A, 1 = B) on player 1's pad, drawn as the
 * prompts show it (g_fam: 1 Switch, 2 PlayStation, 3 Xbox, 4 the keyboard; g_letter: PlayStation and Xbox pads by printed
 * letter or by position, the Face buttons row): a letter cut pale in a dark disc, a PlayStation shape, or a key cap;
 * then the word. Returns the width used; draw = 0 measures only. */
static float hint_btn(float x, int base, float px, int b, const char *what, Rgb disc_c, Rgb mark_c, Rgb text_c, int draw) {
    float r = px * 0.6f, cx = x + r, cy = base - px * 0.33f, gw;
    if (g_fam == 4) {                                      /* the keyboard: Enter confirms, Esc leaves (menu_read) */
        const char *key = b ? "ESC" : "ENT";
        float kpx = px * 0.5f, kw = text_w(&g_f_uib, key, kpx, 1 * px / 20) + px * 0.6f, kh = 2 * r * 0.85f, rr = px * 0.15f;
        gw = kw;
        if (draw) {
            float x0 = x, y0 = cy - kh / 2;
            for (int j = (int)y0 - 1; j <= (int)(y0 + kh) + 1; j++) for (int i = (int)x0 - 1; i <= (int)(x0 + kw) + 1; i++) {      /* a rounded box */
                float dx = fabsf(i + 0.5f - (x0 + kw / 2)) - (kw / 2 - rr), dy = fabsf(j + 0.5f - (y0 + kh / 2)) - (kh / 2 - rr);
                float ox = dx > 0 ? dx : 0, oy = dy > 0 ? dy : 0, in = dx > dy ? dx : dy, d = sqrtf(ox * ox + oy * oy) + (in < 0 ? in : 0) - rr;
                float a = 0.5f - d;
                if (a > 0) put(i, j, disc_c, a > 1 ? 1 : a);
            }
            float lw = text_w(&g_f_uib, key, kpx, 1 * px / 20);
            text(&g_f_uib, x0 + (kw - lw) / 2, (int)(cy + kpx * 0.36f), key, kpx, mark_c, 1 * px / 20);
        }
    } else {
        gw = 2 * r;
        if (draw) {
            disc(cx, cy, r, disc_c, 0);
            if (g_fam == 2) {                              /* PlayStation: by position Circle acts as A, by letter Cross does */
                int cross = (b == 0) == (g_letter != 0);
                if (cross) {
                    float L = r * 0.4f, w = px * 0.07f;
                    for (int j = (int)(cy - L - 1); j <= (int)(cy + L + 1); j++) for (int i = (int)(cx - L - 1); i <= (int)(cx + L + 1); i++) {
                        float dx = i + 0.5f - cx, dy = j + 0.5f - cy, u = fabsf(dx + dy) * 0.70710678f, v = fabsf(dx - dy) * 0.70710678f;
                        float d1 = u > w ? u - w : 0, e1 = v > L ? v - L : 0, d2 = v > w ? v - w : 0, e2 = u > L ? u - L : 0;
                        float d = sqrtf(d1 * d1 + e1 * e1); float f = sqrtf(d2 * d2 + e2 * e2); if (f < d) d = f;
                        float a = 1 - d; if (a > 0) put(i, j, mark_c, a > 1 ? 1 : a);
                    }
                } else disc(cx, cy, r * 0.46f, mark_c, px * 0.085f);
            } else {
                const char *letter = pad_name(b);
                float lw = text_w(&g_f_uib, letter, px * 0.72f, 0);
                text(&g_f_uib, cx - lw / 2, (int)(cy + px * 0.26f), letter, px * 0.72f, mark_c, 0);
            }
        }
    }
    if (draw) text(&g_f_ui, x + gw + px * 0.4f, base, what, px, text_c, 0);
    return gw + px * 0.4f + text_w(&g_f_ui, what, px, 0);
}
static void draw_panel_words(int W, int H, float s);
static uint8_t *g_pbg; static int g_pbg_w, g_pbg_h; static unsigned g_pbg_ver = ~0u;
static Layer g_words;
/* straight vertical left edge of the settings drawer */
static float drawer_edge(int W, float s) {
    float dw = 640 * s;
    if (dw > W - 40 * s) dw = W - 40 * s;
    if (dw < W * 0.48f) dw = W * 0.48f;
    float e = (float)W - dw;
    return e < 0 ? 0 : floorf(e);
}
static void draw_panel(int W, int H) {
    float s = scale_of(W, H), edge = drawer_edge(W, s);
    alloc_panel(W, H);
    if (!g_px) return;
    g_rect[0] = 0; g_rect[1] = 0; g_rect[2] = W; g_rect[3] = H;
    if (g_pbg && (g_pbg_w != W || g_pbg_h != H)) { free(g_pbg); g_pbg = NULL; }
    if (g_pbg && g_pbg_ver == g_ver) {
        memcpy(g_px, g_pbg, (size_t)W * H * 4);
    } else {
        if (!g_pbg) {
            panel_ground(W, H, s, edge);
            g_pbg = malloc((size_t)W * H * 4); g_pbg_w = W; g_pbg_h = H;
            if (g_pbg) memcpy(g_pbg, g_px, (size_t)W * H * 4);
        } else memcpy(g_px, g_pbg, (size_t)W * H * 4);
        layer_clear(&g_words);
        g_to = &g_words;
        draw_panel_words(W, H, s);
        g_to = NULL;
        g_pbg_ver = g_ver;
    }
    if (g_gpu) return;
    layer_over(&g_words);
}
static void draw_panel_words(int W, int H, float s) {
    int list[NROW], total = page_list(list);
    ensure_visible();
    int vis = total <= PCM_MAX_VIS ? total : PCM_MAX_VIS;
    float edge = drawer_edge(W, s);
    float left = edge + PANEL_LEFT * s;
    float width = (float)W - left - 34 * s;
    if (width < 260 * s) width = 260 * s;

    int ty = (int)(30 * s);
    float ttl = 28 * s;
    const char *title = g_page == PG_KB ? "Keyboard & Mouse" : g_page == PG_PAD ? "Controller Buttons" : "PC Settings";
    text(PANEL_HEAD, left, ty + (int)(ttl * 0.8f), title, ttl, C_TEXT, 0.4f * s);
    if (g_page >= PG_TABS) rrect(left, ty + ttl * 1.05f, 64 * s, 3 * s, 1.5f * s, C_ACCENT, 1);
    char sub[128] = "";
    if (g_page < PG_TABS) {                                /* the tabs, the one shown underlined */
        float x = left, px = 17 * s;
        int tb = ty + (int)(ttl * 1.05f + 20 * s);
        g_tab_y[0] = tb - (int)(20 * s); g_tab_y[1] = tb + (int)(12 * s);
        for (int t = 0; t < PG_TABS; t++) {
            g_tab_x[t][0] = g_tab_x[t][1] = 0;
            if (!tab_on(t)) continue;
            float w = text_w(PANEL_HEAD, k_tabs[t], px, 0.3f * s);
            text(PANEL_HEAD, x, tb, k_tabs[t], px, t == g_page ? C_TAB_ON : C_MUTED, 0.3f * s);
            if (t == g_page) rrect(x, tb + 6 * s, w, 3 * s, 1.5f * s, C_ACCENT, 1);
            g_tab_x[t][0] = (int)(x - 12 * s); g_tab_x[t][1] = (int)(x + w + 12 * s);
            x += w + 28 * s;
        }
    }
    else if (PAD_LAYOUTS && g_page == PG_PAD) snprintf(sub, sizeof sub, "Saved to controllers.ini");
    else if (total > vis) snprintf(sub, sizeof sub, "Showing %d-%d of %d  \xC2\xB7  Del or right-click unbinds", g_scroll + 1, g_scroll + vis, total);
    else snprintf(sub, sizeof sub, "Del or right-click unbinds  \xC2\xB7  Saved to controllers.ini");
    text(&g_f_ui, left, ty + (int)(ttl * 1.05f + 22 * s), sub, 14 * s, C_MUTED, 0.3f * s);

    float band_y = H - 118 * s;
    float top = ty + ttl * 1.05f + 36 * s;
    float rowh = (band_y - 30 * s - top) / PCM_MAX_VIS;     /* one row size on every page; more rows scroll */
    float rpx = rowh * 0.44f, vpx = rowh * 0.42f;
    g_row_h = (int)rowh;
    for (int i = 0; i < NROW; i++) g_row_y[i] = -1;
    int y = (int)top;
    float vspan = 196 * s;
    for (int k = 0; k < vis; k++) {
        int i = list[g_scroll + k];
        const Row *r = &k_rows[i];
        g_row_y[i] = y;
        g_row_x0[i] = (int)left; g_row_x1[i] = (int)(left + width);
        float vx1 = left + width - 16 * s, vx0 = vx1 - vspan;
        g_val_x0[i] = (int)vx0; g_val_x1[i] = (int)vx1;
        int sel = i == g_sel, cap = i == g_cap, base = y + (int)(rowh * 0.66f);
        if (sel) panel_sel(left, (float)y, width, rowh, s, cap, i);
        else panel_row(left, (float)y, width, rowh, s);
        Rgb tc = g_lock_why[i] ? sel ? C_SEL_MUTED : C_MUTED : sel ? C_SEL_TEXT : C_TEXT;
        const stbtt_fontinfo *lf = PANEL_LABEL(sel);
        const char *lab = row_label(i);
        char cut[64];
        float lw = vx0 - 16 * s - (left + PANEL_LABEL_X * s);
        if (r->apply == A_MOD && text_w(lf, lab, rpx, 0.2f * s) > lw) {      /* a long mod folder name: cut with an ellipsis before the value */
            size_t n = strlen(lab) < sizeof cut - 4 ? strlen(lab) : sizeof cut - 4;
            for (;; n--) {
                while (n && ((unsigned char)lab[n] & 0xC0) == 0x80) n--;      /* (a whole UTF-8 character) */
                memcpy(cut, lab, n); memcpy(cut + n, "\xE2\x80\xA6", 4);
                if (!n || text_w(lf, cut, rpx, 0.2f * s) <= lw) break;
            }
            lab = cut;
        }
        text(lf, left + PANEL_LABEL_X * s, base, lab, rpx, tc, 0.2f * s);
        if (r->apply == A_KB_BIND) {                       /* the two keys side by side, the one Enter and Del act on underlined */
            int p = nnpad_kb_vk(r->slot);
            for (int c = 0; c < 2; c++) {
                char kn[24]; int vk = p >> 8 * c & 0xff, on = sel && c == g_kb_col;
                if (on && cap) snprintf(kn, sizeof kn, "Press..."); else if (vk || (!p && !c)) nnpad_vk_label(vk, kn, sizeof kn); else snprintf(kn, sizeof kn, "\xC2\xB7");
                float cw = vspan / 2, cx = vx0 + cw * (c + 0.5f), kpx = vpx, w = text_w(&g_f_uib, kn, kpx, 0);
                if (w > cw - 10 * s) { kpx *= (cw - 10 * s) / w; w = cw - 10 * s; }
                text(&g_f_uib, cx - w / 2, base, kn, kpx, on && cap ? C_SEL_TEXT : !vk ? sel ? C_SEL_MUTED : C_MUTED : on ? C_SEL_VALUE : sel ? C_SEL_KEY2 : C_ACCENT, 0);
                if (on) rrect(cx - cw / 2 + 5 * s, y + rowh - 7 * s, cw - 10 * s, 2 * s, s, cap ? C_SEL_LINE_CAP : C_SEL_LINE, 1);
            }
            y += (int)rowh;
            continue;
        }
        const char *v = val_name(i);
        float vw = text_w(&g_f_uib, v, vpx, 0);
        float dvpx = vpx;
        if (vw > vspan - 24 * s && vw > 1) { dvpx = vpx * (vspan - 24 * s) / vw; vw = text_w(&g_f_uib, v, dvpx, 0); }
        Rgb vc = g_lock_why[i] || !strcmp(v, "Unbound") ? sel ? C_SEL_MUTED : C_MUTED : cap ? C_SEL_TEXT : sel ? C_SEL_VALUE : C_ACCENT;
        text(&g_f_uib, (vx0 + vx1) / 2 - vw / 2, base, v, dvpx, vc, 0);
        int arrows = !g_lock_why[i] && !cap && r->apply != A_PAGE_KB && r->apply != A_PAGE_PAD &&
                     r->apply != A_QUIT && r->apply != A_KB_RESET && r->apply != A_PAD_RESET && r->apply < A_MP_STATUS;
        if (arrows) {
            text_a(&g_f_ui, vx0, base, "\xE2\x80\xB9", vpx * 1.2f, sel ? C_SEL_TEXT : C_MUTED, 0, sel ? 1 : 0.7f);
            text_a(&g_f_ui, vx1 - text_w(&g_f_ui, "\xE2\x80\xBA", vpx * 1.2f, 0), base, "\xE2\x80\xBA", vpx * 1.2f, sel ? C_SEL_TEXT : C_MUTED, 0, sel ? 1 : 0.7f);
        }
        if (row_restart(i)) disc(vx0 - 12 * s, base - rpx * 0.3f, 4.5f * s, C_RED, 0);
        y += (int)rowh;
    }
    memset(g_sb_r, 0, sizeof g_sb_r);
    if (total > vis) {
        int sx = (int)(W - 18 * s), sy0 = (int)top, sh = (int)(vis * rowh), sw = (int)(4 * s) > 2 ? (int)(4 * s) : 2;
        int th = sh * vis / total; if (th < (int)(20 * s)) th = (int)(20 * s);
        int ty0 = sy0 + (sh - th) * g_scroll / (total - vis);
        rect(sx, sy0, sw, sh, C_BORDER, 0.5f);
        rect(sx, ty0, sw, th, C_ACCENT, 0.9f);
        g_sb_r[0] = (int)(left + width + 6 * s); g_sb_r[1] = sy0; g_sb_r[2] = W - g_sb_r[0]; g_sb_r[3] = sh;      /* clicks: the margin right of the rows, wider than the bar */
    }
    char st_txt[160] = "";
    Rgb sc = C_MUTED; int dot = 0;
    if (g_cap >= 0) { snprintf(st_txt, sizeof st_txt, "Waiting for input... (Esc cancels)"); sc = C_NOTE; }
    else if (g_status[0]) { snprintf(st_txt, sizeof st_txt, "%s", g_status); sc = C_NOTE; }
    else if (g_lock_why[g_sel] == 1) { snprintf(st_txt, sizeof st_txt, "Set by environment variable %s", k_rows[g_sel].env); }
    else if (g_lock_why[g_sel] == 3) { snprintf(st_txt, sizeof st_txt, "Borderless and fullscreen use the monitor's size"); }
    else if (g_lock_why[g_sel] == 4) { snprintf(st_txt, sizeof st_txt, "Only with an Aspect ratio other than 16:9"); }
    else if (row_restart(g_sel)) { snprintf(st_txt, sizeof st_txt, "Saved; applies %s", k_rows[g_sel].apply == A_SCALE || k_rows[g_sel].apply == A_GFX_PRESET ? "when this panel closes" : "at the next start"); sc = C_TEXT; dot = 1; }
    else if (g_cur[g_sel] != g_start[g_sel]) { snprintf(st_txt, sizeof st_txt, "Applied and saved"); sc = C_NOTE; }
    if (st_txt[0]) {
        float px = 14 * s, w = text_w(&g_f_ui, st_txt, px, 0.2f * s);
        int sb = (int)(band_y - 10 * s);
        if (dot) disc(left + width - w - 12 * s, sb - px * 0.3f, 4.5f * s, C_RED, 0);
        text(&g_f_ui, left + width - w, sb, st_txt, px, sc, 0.2f * s);
    }

    int ex = (int)edge;
    panel_foot(ex, W, H, band_y, s);

    const char *help = g_cap >= 0
        ? (k_rows[g_cap].apply == A_KB_BIND ? "Press any key or mouse button to bind it. Press Esc to cancel." : "Press any controller button to bind it. Press Esc to cancel.")
        : game_row_text(k_rows[g_sel].apply == A_MOD ? "mods" : k_rows[g_sel].key, 1, k_rows[g_sel].help);
    float hpx = 15 * s, hw = text_w(&g_f_ui, help, hpx, 0.2f * s);
    if (hw <= width) {
        text(&g_f_ui, left, (int)(band_y + 27 * s + hpx * 0.35f), help, hpx, C_TEXT, 0.2f * s);
    } else {
        char ln[3][160];
        int n;
        for (hpx = 14 * s; (n = wrap(&g_f_ui, ln, 3, help, hpx, 0.2f * s, width)) > 2 && hpx > 11.5f * s; hpx -= 0.5f * s) {}
        for (int l = 0; l < n; l++) {
            int ly = (int)(band_y + (n == 1 ? 27 * s : n == 2 ? 18 * s + l * 19 * s : 12 * s + l * 14 * s) + hpx * 0.35f);
            text(&g_f_ui, left, ly, ln[l], hpx, C_TEXT, 0.2f * s);
        }
    }
    int fb = (int)(H - 32 * s + 6 * s);
    float fpx = 16 * s;
    char fl[64];
    if (g_page < PG_TABS) snprintf(fl, sizeof fl, "%s / %s: Tab  \xC2\xB7  F1 or Start + Select: Close", g_fam == 4 ? "Q" : pad_name(6), g_fam == 4 ? "E" : pad_name(7));
    else snprintf(fl, sizeof fl, "%s", k_rows[g_sel].apply == A_KB_BIND || (k_rows[g_sel].apply == A_PAD_BIND && !PAD_LAYOUTS) ? "Del / Right-click: Unbind" : "F1  \xC2\xB7  Start + Select");
    text(&g_f_ui, left, fb, fl, 13 * s, C_MUTED, 0.3f * s);
    const char *act = (k_rows[g_sel].apply == A_KB_BIND || k_rows[g_sel].apply == A_PAD_BIND) ? "Bind"
                    : (k_rows[g_sel].apply == A_PAGE_KB || k_rows[g_sel].apply == A_PAGE_PAD) ? "Open"
                    : k_rows[g_sel].apply >= A_MP_STATUS ? "Select" : "Change";
    const char *close = g_page >= PG_TABS && !g_direct ? "Back" : "Close";
    float wc = hint_btn(0, fb, fpx, g_swap ? 1 : 0, act, C_TEXT, C_FOOT, C_TEXT, 0);
    float wb = hint_btn(0, fb, fpx, g_swap ? 0 : 1, close, C_TEXT, C_FOOT, C_TEXT, 0);
    float x = left + width - wc - 24 * s - wb;
    hint_btn(x, fb, fpx, g_swap ? 1 : 0, act, C_TEXT, C_FOOT, C_TEXT, 1);
    x += wc + 24 * s;
    g_close_r[0] = (int)(x - 10 * s); g_close_r[1] = fb - (int)(26 * s); g_close_r[2] = (int)(wb + 20 * s); g_close_r[3] = (int)(38 * s);
    hint_btn(x, fb, fpx, g_swap ? 0 : 1, close, C_TEXT, C_FOOT, C_TEXT, 1);
}


void pcmenu_prep_show(int pct, long long done, long long total, int eta, int reading, const char *info) {
    AcquireSRWLockExclusive(&g_lock);
    if ((g_f_ui.data || fonts_init()) && !g_inited) menu_init();      /* (a game's own settings screen can have done the second part: pcmenu_key_get) */
    if (!g_prep.on || g_prep.pct != pct || g_prep.done != done || g_prep.total != total || g_prep.eta != eta || g_prep.reading != reading) g_ver++;
    g_prep.on = 1; g_prep.pct = pct; g_prep.done = done; g_prep.total = total; g_prep.eta = eta; g_prep.reading = reading;
    snprintf(g_prep.info, sizeof g_prep.info, "%s", info ? info : "");
    ReleaseSRWLockExclusive(&g_lock);
}
void pcmenu_prep_hide(void) {
    AcquireSRWLockExclusive(&g_lock);
    g_prep.on = 0; g_ver++;
    free(g_bg); g_bg = NULL;
    ReleaseSRWLockExclusive(&g_lock);
}

/* [affogato] A list shown over the running game (kind 2), for a game's debug menu or the RT light editor (nvn_vk_rt.c):
 * a title, the rows around the chosen one, and a hint line. Opaque, at the top left; the game is not held and takes its
 * own input. n < 0 hides it. Drawn again only when what it shows changed. */
#define DBG_ROWS 18
static struct { int on, n, sel; char title[64], foot[128], row[DBG_ROWS][72]; } g_dbg;
void pcmenu_debug_list(const char *title, const char *const *rows, int n, int sel, const char *foot) {
    static typeof(g_dbg) d;                                /* static (under the lock): every byte compared */
    AcquireSRWLockExclusive(&g_lock);
    memset(&d, 0, sizeof d);
    if (n >= 0) {
        int first = sel - DBG_ROWS / 2 < 0 || n <= DBG_ROWS ? 0 : sel - DBG_ROWS / 2 > n - DBG_ROWS ? n - DBG_ROWS : sel - DBG_ROWS / 2;
        d.on = 1; d.n = n < DBG_ROWS ? n : DBG_ROWS; d.sel = sel - first;
        snprintf(d.title, sizeof d.title, "%s", title ? title : ""); snprintf(d.foot, sizeof d.foot, "%s", foot ? foot : "");
        for (int i = 0; i < d.n; i++) snprintf(d.row[i], sizeof d.row[i], "%s", rows[first + i]);
    }
    if (d.on && !g_f_ui.data && !fonts_init()) d.on = 0;
    if (memcmp(&d, &g_dbg, sizeof d)) { g_dbg = d; g_ver++; }
    int on = d.on;
    ReleaseSRWLockExclusive(&g_lock);
    /* a game that waits in an applet presents nothing, so the list had no present to ride on: the job shows it then (Hotel Luigi #197) */
    if (on && !InterlockedExchange(&g_job, 1) && !nvn_front_post_pcmenu()) InterlockedExchange(&g_job, 0);
}
static void draw_debug(int W, int H) {
    float s = scale_of(W, H), px = 17 * s;
    int rh = (int)(26 * s), pad = (int)(12 * s), w = (int)(470 * s), h = rh * (g_dbg.n + 2) + 2 * pad, bt = (int)(s + 0.5f);
    if (bt < 1) bt = 1;
    for (int i = -2; i < g_dbg.n; i++) {                   /* as wide as its widest line */
        int tw = (int)text_w(i == -2 ? &g_f_uib : &g_f_ui, i == -2 ? g_dbg.title : i == -1 ? g_dbg.foot : g_dbg.row[i], i == -1 ? 14 * s : px, 0) + 2 * pad;
        if (tw > w) w = tw < W - 2 * pad ? tw : W - 2 * pad;
    }
    if (h > H - 2 * pad) h = H - 2 * pad;
    alloc_panel(w, h);
    if (!g_px) return;
    g_rect[0] = pad; g_rect[1] = pad; g_rect[2] = w; g_rect[3] = h;
    rect(0, 0, w, h, C_PANEL, 1);
    rect(0, 0, w, bt, C_BORDER, 1); rect(0, h - bt, w, bt, C_BORDER, 1);
    rect(0, 0, bt, h, C_BORDER, 1); rect(w - bt, 0, bt, h, C_BORDER, 1);
    text(&g_f_uib, (float)pad, pad + (int)(rh * 0.72f), g_dbg.title, px, C_ACCENT, 0);
    for (int i = 0; i < g_dbg.n; i++) {
        int y = pad + rh * (i + 1);
        if (i == g_dbg.sel) rect(bt, y, w - 2 * bt, rh, C_ROW_SEL, 1);
        text(&g_f_ui, (float)pad, y + (int)(rh * 0.72f), g_dbg.row[i], px, i == g_dbg.sel ? C_SEL_TEXT : C_TEXT, 0);
    }
    text(&g_f_ui, (float)pad, pad + rh * (g_dbg.n + 1) + (int)(rh * 0.72f), g_dbg.foot, 14 * s, C_MUTED, 0);
}

/* The performance overlay (frame_time_overlay = on): display.c's last second at the top right, over the running game as
 * the debug list is (kind 2), which is shown instead of it while it is on. Drawn again only when its text changed. */
static char g_perf[48];
void pcmenu_perf(int fps, double ms, int fg) {      /* fg: frame generation's pictures in that second (0: off) */
    char t[sizeof g_perf];
    if (fg > 0) snprintf(t, sizeof t, "%d(%d) fps  %.1f ms", fps + fg, fps, ms);      /* on screen (the game's own), the game's frame time: "120(60) fps  16.7 ms" */
    else snprintf(t, sizeof t, "%d fps  %.1f ms", fps, ms);
    AcquireSRWLockExclusive(&g_lock);
    if (strcmp(t, g_perf) && (g_f_ui.data || fonts_init())) { strcpy(g_perf, t); g_ver++; }
    ReleaseSRWLockExclusive(&g_lock);
}
static int perf_on(void) { return g_perf[0] && gfx_options()->overlay; }
/* A short note in the overlay's place for NOTE_MS, with or without the overlay: for what a hot key switched (a fullscreen
 * window has no title to say it in). */
#define NOTE_MS 4000
static char g_note[80]; static ULONGLONG g_note_until;
void pcmenu_note_for(const char *t, int ms) {
    AcquireSRWLockExclusive(&g_lock);
    if (g_f_ui.data || fonts_init()) { snprintf(g_note, sizeof g_note, "%s", t); g_note_until = GetTickCount64() + (ULONGLONG)ms; g_ver++; }
    ReleaseSRWLockExclusive(&g_lock);
}
void pcmenu_note(const char *t) { pcmenu_note_for(t, NOTE_MS); }
static int note_on(void) { return g_note[0] && GetTickCount64() < g_note_until; }
static void draw_perf(int W, int H, int show) {      /* show: 1 the note, 2 the overlay */
    float s = scale_of(W, H), px = 17 * s;
    char t[sizeof g_perf + sizeof g_note + 8];
    snprintf(t, sizeof t, "%s%s%s", show & 2 ? g_perf : "", show == 3 ? "  |  " : "", show & 1 ? g_note : "");
    int pad = (int)(8 * s), w = (int)ceilf(text_w(&g_f_uib, t, px, 0)) + 2 * pad, h = (int)(26 * s);
    if (w > W - 2 * pad) w = W - 2 * pad;
    alloc_panel(w, h);
    if (!g_px) return;
    g_rect[0] = W - w - pad; g_rect[1] = pad; g_rect[2] = w; g_rect[3] = h;
    rect(0, 0, w, h, C_PANEL, 1);                          /* opaque: a reused buffer holds old digits */
    text(&g_f_uib, (float)pad, (int)(h * 0.72f), t, px, C_NOTE, 0);
}

int pcmenu_is_open(void) { return g_open != 0; }
int pcmenu_kind(void) { return g_open ? 1 : g_prep.on ? 3 : g_dbg.on || perf_on() || note_on() ? 2 : 0; }      /* what is shown: the menu, the first-start screen, a debug list or the performance overlay */
int pcmenu_settled(void) { return pcmenu_kind() != 1 || (!g_close_at && GetTickCount64() - g_open_at >= (PANEL_ROWS_SLIDE ? 1000 : 500)); }
int pcmenu_visible(void) { return pcmenu_kind() != 0; }
int pcmenu_panel_size(int W, int H, int r[4], unsigned *gen) {
    static int drawn_kind = -1;
    AcquireSRWLockExclusive(&g_lock);
    int show = note_on() | perf_on() << 1, kind = pcmenu_kind();
    if (!kind || (kind == 2 && !g_dbg.on && !show)) { ReleaseSRWLockExclusive(&g_lock); return 0; }
    int draw_k = kind == 2 && !g_dbg.on ? 4 + show : kind;      /* 5 .. 7: the overlay's box and what it holds (the renderer's kind 2, its own drawing) */
    if (g_drawn_ver != g_ver || g_for_w != W || g_for_h != H || drawn_kind != draw_k) {
        if (kind == 1) draw_panel(W, H); else if (kind == 3) draw_prep(W, H); else if (draw_k == 2) draw_debug(W, H); else draw_perf(W, H, show);
        g_drawn_ver = g_ver; g_for_w = W; g_for_h = H; drawn_kind = draw_k; g_gen++;
    }
    memcpy(r, g_rect, sizeof g_rect); *gen = g_gen;
    int ok = g_px != NULL ? kind : 0;
    ReleaseSRWLockExclusive(&g_lock);
    return ok;
}
void pcmenu_panel_read(void *dst, int w, int h) {
    AcquireSRWLockExclusive(&g_lock);
    if (g_px && w == g_pw && h == g_ph) memcpy(dst, g_px, (size_t)w * h * 4);
    ReleaseSRWLockExclusive(&g_lock);
}
int pcmenu_take_work(void) { InterlockedExchange(&g_job, 0); return (int)InterlockedExchange(&g_work, 0); }
void pcmenu_gpu(int on) {
    AcquireSRWLockExclusive(&g_lock);
    if (g_gpu != (on != 0)) { g_gpu = on != 0; g_drawn_ver = ~0u; free(g_pbg); g_pbg = NULL; free(g_bg); g_bg = NULL; }
    ReleaseSRWLockExclusive(&g_lock);
}
static float ease_out(float t) { if (t <= 0) return 0; if (t >= 1) return 1; float u = 1 - t; return 1 - u * u * u; }
int pcmenu_gpu_scene(int W, int H, PcmSprite *out, int max, int *over_game) {
    int kind = pcmenu_kind(), can = *over_game;
    *over_game = 0;
    if (kind != 1 && (kind != 3 || !GAME_PANEL_ART)) return 0;
    AcquireSRWLockExclusive(&g_lock);
    float s = scale_of(W, H), edge = drawer_edge(W, s);
    ULONGLONG now = GetTickCount64();
    int n = 0;
    if (kind == 3) n = panel_art(3, W, H, s, 0, 0, out, max);
    else if (!can) {
        n = panel_art(1, W, H, s, 0, edge, out, max);
        if (n < max) { PcmSprite e = {-2, 0, 0, (float)W, (float)H, 0, 1, 0, 0, NOCLIP, 0, NOCLIP, 0, 0, 0}; out[n++] = e; }
    } else {
        *over_game = 1;
        float open = g_close_at ? 1 - ease_out((float)(now - g_close_at) / PCM_CLOSE_MS) : ease_out((float)(now - g_open_at) / PCM_OPEN_MS);
        float dx = (1 - open) * ((float)W - edge), ex = edge + dx;
        if (n < max) { PcmSprite e = {-3, dx, 0, (float)W, (float)H, 0, 1, 0, 0, ex, 1, NOCLIP, 0, 0, 0}; out[n++] = e; }
        n += panel_art(1, W, H, s, dx, edge, out + n, max - n);
        float rows_top = (float)H, rows_bot = 0;
        if (PANEL_ROWS_SLIDE && (open < 1 || g_close_at)) {      /* each row a strip of the words layer, a little later than the one above */
            int k = 0, shown = 0;
            for (int i = 0; i < NROW; i++) shown += g_row_y[i] >= 0;
            float stag = shown > 1 ? (0.18f / (shown - 1) < 0.035f ? 0.18f / (shown - 1) : 0.035f) : 0;
            for (int i = 0; i < NROW; i++) {
                if (g_row_y[i] < 0) continue;
                float y0 = (float)g_row_y[i], y1 = y0 + g_row_h;
                if (y0 < rows_top) rows_top = y0;
                if (y1 > rows_bot) rows_bot = y1;
                float p = g_close_at ? open : ease_out(((float)(now - g_open_at) / 1000 - 0.05f - k++ * stag) / 0.22f);
                if (n < max && p > 0) { PcmSprite e = {-2, dx + (1 - p) * 48 * s, 0, (float)W, (float)H, 0, p, 0, 0, ex, 1, NOCLIP, 0, y0, y1}; out[n++] = e; }
            }
        }
        if (rows_top >= rows_bot) { if (n < max) { PcmSprite e = {-2, dx, 0, (float)W, (float)H, 0, 1, 0, 0, ex, 1, NOCLIP, 0, 0, 0}; out[n++] = e; } }
        else {
            if (n < max) { PcmSprite e = {-2, dx, 0, (float)W, (float)H, 0, 1, 0, 0, ex, 1, NOCLIP, 0, 0, rows_top}; out[n++] = e; }
            if (n < max) { PcmSprite e = {-2, dx, 0, (float)W, (float)H, 0, 1, 0, 0, ex, 1, NOCLIP, 0, rows_bot, (float)H}; out[n++] = e; }
        }
    }
    ReleaseSRWLockExclusive(&g_lock);
    return n;
}
int pcmenu_layer_read(int which, void *dst, int w, int h) {
    const Layer *l = which == 2 ? &g_words : NULL;
    int ok = 0;
    AcquireSRWLockExclusive(&g_lock);
    if (l && l->px && w == g_pw && h == g_ph && l->n == w * h && l->x1 > l->x0) { memcpy(dst, l->px, (size_t)w * h * 4); ok = 1; }
    ReleaseSRWLockExclusive(&g_lock);
    return ok;
}

/* ---------------------------------------------------------------- changes */
static void add_work(LONG bit) { LONG o; do o = g_work; while (InterlockedCompareExchange(&g_work, o | bit, o) != o); }
static void row_apply(int i) {                            /* row i's value, already in gfx_options, to what does not read it there */
    const Row *r = &k_rows[i];
    const GfxOptions *o = gfx_options();
    switch (r->apply) {
    case A_CUT: game_cutscene_fps = o->cutscene_fps == 60 ? 60 : 30; break;
    case A_MODEL: game_model_lod = o->model_lod_high + 1; break;
    case A_EFFECTS: game_effects = o->effects_reduced + 1; break;
    case A_VSYNC: display_vsync_apply(); add_work(2); break;
    case A_WINDOW: if (g_lock_why[i + 1] != 1) g_lock_why[i + 1] = o->window_mode ? 3 : 0;      /* the size row below: borderless and fullscreen take the monitor's */
        /* fallthrough */
    case A_SIZE: if (!display_window_apply()) g_nowin = 1; break;
    case A_SCALE: if (!g_open) add_work(4); break;         /* (the panel: when it closes) */
    case A_RESTART: if (!strcmp(r->key, "aspect_ratio") && g_lock_why[i + 1] != 1) g_lock_why[i + 1] = hud_locked(i) ? 4 : 0; break;      /* the HUD area below */
    case A_MP_LIVE: mp_apply_options(); break;
    default: break;
    }
}
static void set_value(int i, int k) {                    /* value k of row i: written, and applied where it can be */
    const Row *r = &k_rows[i];
    if (g_lock_why[i] || k < 0 || k >= row_count(i) || k == g_cur[i]) return;
    if (r->apply == A_PAGE_KB || r->apply == A_PAGE_PAD || r->apply == A_QUIT || r->apply == A_KB_BIND || r->apply == A_KB_RESET || r->apply == A_PAD_RESET || r->apply >= A_MP_STATUS) return;
    if (r->apply == A_PAD_BIND) {
        int phys = k - 1;                                  /* 0 -> -1 (Unbound), 1..16 -> Pro button 0..15 */
        if (game_pad_bind(g_who, r->slot, phys)) {
            controls_sync();
            snprintf(g_status, sizeof g_status, "%s -> %s (saved)", row_label(i), phys < 0 ? "Unbound" : pad_name(phys));
            printf("pcmenu: controller %s = %s\n", nnpad_pro_name(r->slot), phys < 0 ? "none" : nnpad_pro_name(phys));
        }
        return;
    }
    if (r->apply == A_PAD_WHO || r->apply == A_PAD_PRESET) {
        if (r->apply == A_PAD_WHO) g_who = k; else if (!game_pad_preset_set(g_who, k)) return;
        printf("pcmenu: %s = %s\n", r->key, r->val[k]);
        controls_sync();
        return;
    }
    if (r->apply == A_GFX_PRESET) {                        /* each key through its own row: written and applied as there (one an environment variable sets stays) */
        for (int m = 0; m < NPRESET; m++) { int j = preset_row(m); if (j >= 0) set_value(j, find_val(j, k_presets[m].val[k])); }
        printf("pcmenu: graphics_preset = %s (%s)\n", r->val[k], g_cur[i] != k ? "not every key could change: Custom" : row_restart(i) ? "applies when the panel closes" : "applied");
        return;
    }
    int ok;
    if (r->apply == A_MOD) {                               /* the game's code now (the panel holds the game), mods.ini for the next start */
        ok = mod_switch_mod_set(r->slot, k);
        g_cur[i] = mod_switch_mod_get(r->slot);            /* what runs now: also when not written, or its blocks are off */
        if (ok != 1) snprintf(g_status, sizeof g_status, "%s", ok ? "Its blocks are off: turn them on in the launcher's Mods window" : "config/mods.ini could not be written; not changed");
        else g_status[0] = 0;
        g_ver++;                                           /* (the note too, when the value stays) */
        printf("pcmenu: mod %s = %s%s\n", row_label(i), r->val[k], ok == 1 ? " (applied)" : ok ? ": its blocks are off in config/mods.ini" : ": config/mods.ini could not be written");
        return;
    }
    if (r->apply == A_SIZE) { char w[16], h[16]; sscanf(r->val[k], "%15[0-9]x%15[0-9]", w, h); ok = gfx_option_set("width", w) && gfx_option_set("height", h); }
    else if (r->apply == A_PROMPTS) { ok = nnpad_prompts_set(r->val[k]); g_fam = nnpad_button_prompts(); g_letter = nnpad_prompts_by_letter(); }      /* the hints and the bind names follow */
    else if (r->apply == A_MENU_SWAP) ok = nnpad_menu_swap_set(r->val[k]);
    else if (r->apply == A_LAYOUT) { ok = nnpad_layout_set(r->val[k]); g_letter = nnpad_prompts_by_letter(); }
    else if (r->apply == A_MCAM) ok = nnpad_mouse_cam_set(r->val[k]);
    else if (r->apply == A_MSENS) ok = nnpad_mouse_sens_set(r->val[k]);
    else if (r->apply == A_MINV) ok = nnpad_mouse_inv_set(r->val[k]);
    else if (r->apply == A_PADKEY) ok = k_pad_keys[pad_key(r->key)].set(r->val[k]);
    else ok = gfx_option_set(r->key, r->val[k]);
    if (!ok) return;
    g_cur[i] = k;
    row_apply(i);
    preset_sync();                                         /* a key of a preset changed by hand: Custom, or the preset it now is */
    printf("pcmenu: %s = %s (%s)\n", r->key, r->val[k], !row_restart(i) ? "applied" : r->apply == A_SCALE ? "applies when the panel closes" : "applies at the next start");
}
/* a value's first two numbers (1.4; 1366x768; 16:10); 0 when it starts with none (auto, game) */
static int numbers2(const char *s, double *a, double *b) {
    char *e; *a = strtod(s, &e); *b = e != s && *e ? strtod(e + 1, NULL) : 0;
    return e != s;
}
static int before2(double a0, double a1, double b0, double b1) { return a0 < b0 || (a0 == b0 && a1 < b1); }
/* from a value not in the list (another version's, or the file edited by hand): the nearest one that way by its numbers
 * (1.4 -> 1.2 or 1.6, 16:10 -> 16:9 on the left); none that way: the ends when round (wrap), else -1 (stays) */
static int nearest(int i, int dir, int wrap) {
    double v0, v1, o0, o1, b0 = 0, b1 = 0;
    int n = row_count(i), best = -1, num = numbers2(g_raw[i], &v0, &v1), any = 0;      /* any: how many of the row's values are numbers */
    for (int k = 0; k < n && num && k_rows[i].apply != A_PAD_BIND; k++) {
        if (!numbers2(k_rows[i].val[k], &o0, &o1)) continue;
        any++;
        if ((dir > 0 ? before2(v0, v1, o0, o1) : before2(o0, o1, v0, v1)) &&
            (best < 0 || (dir > 0 ? before2(o0, o1, b0, b1) : before2(b0, b1, o0, o1)))) { best = k; b0 = o0; b1 = o1; }
    }
    if (any == 1) return best >= 0 ? best : numbers2(k_rows[i].val[0], &o0, &o1) ? n - 1 : 0;      /* one number among words: never stuck (Storybook #33) */
    return best >= 0 ? best : wrap || !any ? (dir > 0 ? 0 : n - 1) : -1;
}
static void change(int i, int dir, int wrap) {             /* wrap 0 (left / right): stops at the ends; 1 (A, a click): round */
    int n = row_count(i);
    if (n <= 0) return;
    if (k_rows[i].apply == A_PAD_BIND) wrap = 1;
    if (PAD_LAYOUTS && k_rows[i].apply == A_PAD_BIND) { set_value(i, (g_cur[i] - 1 + dir + 16) % 16 + 1); return; }      /* (never unbound) */
    set_value(i, g_cur[i] < 0 ? nearest(i, dir, wrap) : wrap ? (g_cur[i] + dir + n) % n : g_cur[i] + dir);
}
static int unbind_row(int i) {                             /* clears a keyboard or controller binding to none */
    const Row *r = &k_rows[i];
    if (r->apply == A_KB_BIND) {
        if (nnpad_kb_bind_slot(r->slot, g_kb_col, 0)) {
            snprintf(g_status, sizeof g_status, "%s: %s key unbound (saved)", r->label, g_kb_col ? "second" : "first");
            printf("pcmenu: keyboard %s: key %d = none\n", nnpad_kb_key_name(r->slot), g_kb_col + 1);
            return 1;
        }
    } else if (r->apply == A_PAD_BIND && !PAD_LAYOUTS) {
        if (nnpad_pad_bind(r->slot, -1, 0)) {
            controls_sync();
            snprintf(g_status, sizeof g_status, "%s unbound (saved)", r->label);
            printf("pcmenu: controller %s = none\n", nnpad_pro_name(r->slot));
            return 1;
        }
    }
    return 0;
}
static int activate(int i, int dir) {                      /* A or a click on a row; 1 = it took the press and the row's value is not what changes */
    const Row *r = &k_rows[i];
    if (r->apply == A_QUIT) {
        if (!g_quit_ask) { g_quit_ask = 1; return 1; }
        printf("pcmenu: Quit to desktop chosen\n");
        display_quit();                                    /* the window thread sets g_display_close: this panel closes, and nn::oe decides as for the window */
        return 1;
    }
    if (r->apply == A_PAGE_KB) { page_switch(PG_KB, -1); return 1; }
    if (r->apply == A_PAGE_PAD) { page_switch(PG_PAD, -1); return 1; }
    if (r->apply == A_KB_BIND || r->apply == A_PAD_BIND) {
        g_cap = i; g_cap_t = GetTickCount64(); g_cap_armed = 0; g_status[0] = 0;
        return 1;
    }
    if (r->apply == A_KB_RESET) {
        if (!g_reset_ask) { g_reset_ask = 1; return 1; }
        g_reset_ask = 0;
        if (nnpad_kb_reset()) {
            controls_sync();
            snprintf(g_status, sizeof g_status, "Keyboard & mouse defaults restored");
            printf("pcmenu: keyboard defaults restored\n");
        }
        return 1;
    }
    if (r->apply == A_PAD_RESET) {
        if (!g_reset_ask) { g_reset_ask = 1; return 1; }
        g_reset_ask = 0;
        if (game_pad_preset_set(g_who, 0)) {
            controls_sync();
            snprintf(g_status, sizeof g_status, "Controller defaults restored");
            printf("pcmenu: controller defaults restored\n");
        }
        return 1;
    }
    if (r->apply == A_MP_STATUS) return 1;
    if (r->apply == A_MP_INVITE) {
        snprintf(g_status, sizeof g_status, "%s", mp_open_steam_invite() ? "Steam's invite window is open" : "Host or join a Steam room first");
        return 1;
    }
    if (r->apply == A_MP_COPY) {
        char code[64];
        if (mp_lobby_code(code, sizeof code) && display_clipboard_set(code)) snprintf(g_status, sizeof g_status, "Copied %s", code);
        else snprintf(g_status, sizeof g_status, "No room: nothing to copy");
        return 1;
    }
    if (r->apply == A_MP_JOIN) {
        char clip[128];
        display_clipboard_get(clip, sizeof clip);
        mp_join_by_code(clip, g_status, sizeof g_status);
        return 1;
    }
    if (r->apply == A_MP_LEAVE) {
        mp_leave_lobby();
        snprintf(g_status, sizeof g_status, "Left");
        return 1;
    }
    change(i, dir, 1);
    return 0;
}

/* For a settings screen of the game's own (game_options.h): a row by its key. The value is as the panel has it (one of the
 * row's spellings, else the file's text) and pending says it waits for the next start; a set goes through set_value, so the
 * file and what applies at once are the panel's. */
static int row_of(const char *key) { for (int i = 0; i < NROW; i++) if (!strcmp(k_rows[i].key, key)) return i; return -1; }
const char *pcmenu_key_get(const char *key, int *pending) {
    int i = row_of(key);
    if (i < 0) return "";
    AcquireSRWLockExclusive(&g_lock);
    if (!g_inited) menu_init();
    const char *v = g_cur[i] >= 0 ? k_rows[i].val[g_cur[i]] : g_raw[i];
    if (pending) *pending = row_restart(i);
    ReleaseSRWLockExclusive(&g_lock);
    return v;
}
void pcmenu_key_set(const char *key, const char *val) {
    int i = row_of(key);
    if (i < 0) return;
    AcquireSRWLockExclusive(&g_lock);
    if (!g_inited) menu_init();
    int was = g_cur[i];
    set_value(i, find_val(i, val));
    if (g_cur[i] != was) g_ver++;
    else if (g_lock_why[i]) printf("pcmenu: %s is set by %s: not changed\n", key, g_lock_why[i] == 1 ? k_rows[i].env : "another setting");
    ReleaseSRWLockExclusive(&g_lock);
    if (g_work && !g_open) nvn_front_post_pcmenu();        /* (outside the lock: the job takes it, and this may wait for room in the queue) */
}

/* graphics.ini saved by another program while the game runs: each changed row as if it was changed here. Not while the panel is
 * open (pcmenu_gate returns before it): the change is taken over once it closes. */
static void ini_poll(void) {
    static int cur[NROW], start[NROW];
    static char raw[NROW][sizeof g_raw[0]];
    AcquireSRWLockExclusive(&g_lock);
    if (!g_inited) menu_init();
    if (gfx_ini_poll()) {
        memcpy(cur, g_cur, sizeof cur); memcpy(start, g_start, sizeof start); memcpy(raw, g_raw, sizeof raw);
        menu_init();
        for (int i = 0; i < NROW; i++) {
            int a = k_rows[i].apply;
            if (a == A_RESTART || a == A_WINDOW || a == A_SIZE) g_start[i] = start[i];      /* what runs is still that */
            if ((a > A_RESTART && a != A_MP_LIVE) || !g_shown[i] || g_env_set[i] || (cur[i] == g_cur[i] && (g_cur[i] >= 0 || !strcmp(raw[i], g_raw[i])))) continue;
            row_apply(i);
            printf("pcmenu: %s = %s (graphics.ini; %s)\n", k_rows[i].key, g_cur[i] >= 0 ? k_rows[i].val[g_cur[i]] : g_raw[i], row_restart(i) ? "applies at the next start" : "applied");
        }
        g_ver++;
        fflush(stdout);
    }
    ReleaseSRWLockExclusive(&g_lock);
    if (g_work) nvn_front_post_pcmenu();                   /* (as in pcmenu_key_set) */
}

/* ---------------------------------------------------------------- the menu's thread */
static int g_log = -1;
static void mouse_at(int *x, int *y, int *down, int *rdown) {          /* window pixels; -1 = not over the window */
    *x = *y = -1;
    *down = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
    if (rdown) *rdown = (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;
#ifdef _WIN32
    POINT p; HWND h = GetForegroundWindow(); DWORD pid = 0;
    if (h) GetWindowThreadProcessId(h, &pid);
    if (pid != GetCurrentProcessId()) { *down = 0; if (rdown) *rdown = 0; return; }       /* another program in front: its pointer and clicks are not ours (as nnhid.c's keyboard_ours) */
    if (GetCursorPos(&p) && ScreenToClient(h, &p)) { *x = p.x; *y = p.y; }
#else
    { extern int display_mouse_pixels(int *x, int *y); display_mouse_pixels(x, y); }
#endif
}
static DWORD WINAPI menu_thread(LPVOID arg) {
    (void)arg;
    int prev_dir = 0, prev_tab = 1, prev_ok = 1, prev_back = 1, prev_click = 1, prev_rclick = 1, prev_unbind = 1, cap_release = 0, rep_at = 0, mx0 = -2, my0 = -2, prev_hdr = nvn_vk_hdr_on();
    ULONGLONG t_dir = 0;
    float sens; int inv;
    display_mouse_wheel_take();                            /* (what turned while the game ran) */
    display_mouse_want(0);                                 /* the cursor back for the menu (the mouse camera lets it go) */
    while (g_open && !g_display_close) {
        uint64_t b; int lx, ly, mx, my, md, mrd = 0;
        nnhid_menu_read(&b, &lx, &ly, g_swap);
        enum { BA = 1 << 0, BB = 1 << 1, BX = 1 << 2, BL = 1 << 6, BR = 1 << 7, BPLUS = 1 << 10, BMINUS = 1 << 11, BLEFT = 1 << 12, BUP = 1 << 13, BRIGHT = 1 << 14, BDOWN = 1 << 15 };
        int up = (b & BUP) || ly > 16000 || nnhid_menu_key(VK_UP), down = (b & BDOWN) || ly < -16000 || nnhid_menu_key(VK_DOWN);
        int left = (b & BLEFT) || lx < -16000 || nnhid_menu_key(VK_LEFT), right = (b & BRIGHT) || lx > 16000 || nnhid_menu_key(VK_RIGHT);
        int ok = (b & BA) || nnhid_menu_key(VK_RETURN) || nnhid_menu_key(VK_SPACE);
        int back = (b & BB) || nnhid_menu_key(VK_ESCAPE) || nnhid_menu_key(VK_BACK) || nnhid_menu_key(VK_F1) || (b & (BPLUS | BMINUS)) == (BPLUS | BMINUS);
        int unbind = nnhid_menu_key(VK_DELETE) || ((b & BX) && (k_rows[g_sel].apply == A_KB_BIND || k_rows[g_sel].apply == A_PAD_BIND));
        int dir = up ? 1 : down ? 2 : left ? 3 : right ? 4 : 0;
        int tab = (b & BL) || nnhid_menu_key('Q') ? -1 : (b & BR) || nnhid_menu_key('E') || nnhid_menu_key(VK_TAB) ? 1 : 0;
        ULONGLONG now = GetTickCount64();
        mouse_at(&mx, &my, &md, &mrd);
        int wheel = display_mouse_wheel_take();
        if (g_cap >= 0) {
            int esc = nnhid_menu_key(VK_ESCAPE) || nnhid_menu_key(VK_F1);
            if (k_rows[g_cap].apply == A_KB_BIND) {
                int vk = nnhid_menu_scan_vk();
                uint32_t pad = nnhid_menu_pad();
                g_cap_armed |= (!vk && !esc && !pad && !md && !mrd);
                if (esc || now - g_cap_t > 8000 || (g_cap_armed && vk)) {
                    AcquireSRWLockExclusive(&g_lock);
                    if (!esc && vk && g_cap_armed) {
                        int slot = k_rows[g_cap].slot;
                        if (nnpad_kb_bind_slot(slot, g_kb_col, vk)) {
                            char lbl[24]; nnpad_vk_label(vk, lbl, sizeof lbl);
                            snprintf(g_status, sizeof g_status, "%s -> %s (saved)", k_rows[g_cap].label, lbl);
                            printf("pcmenu: keyboard %s: key %d = %s\n", nnpad_kb_key_name(slot), g_kb_col + 1, lbl);
                        }
                    } else {
                        snprintf(g_status, sizeof g_status, "Cancelled");
                    }
                    g_cap = -1; cap_release = 1; g_ver++;
                    ReleaseSRWLockExclusive(&g_lock);
                }
            } else {
                uint32_t p = nnhid_menu_pad();
                g_cap_armed |= (!p && !esc && !md);
                if (esc || now - g_cap_t > 8000 || (g_cap_armed && p)) {
                    AcquireSRWLockExclusive(&g_lock);
                    if (!esc && p && g_cap_armed) {
                        int k = 0; while (!(p >> k & 1)) k++;
                        set_value(g_cap, k + 1);
                    } else {
                        snprintf(g_status, sizeof g_status, "Cancelled");
                    }
                    g_cap = -1; cap_release = 1; g_ver++;
                    ReleaseSRWLockExclusive(&g_lock);
                }
            }
            dir = 0; ok = back = unbind = tab = 0;
            prev_ok = prev_back = prev_click = prev_rclick = prev_unbind = 1;
        } else if (cap_release) {                          /* wait until the key / button just bound is released before resuming menu navigation */
            if (!nnhid_menu_scan_vk() && !nnhid_menu_pad() && !nnhid_menu_key(VK_ESCAPE) && !md && !mrd) cap_release = 0;
            dir = 0; ok = back = unbind = tab = 0;
            prev_ok = prev_back = prev_click = prev_rclick = prev_unbind = 1;
        }
        int step = dir && (dir != prev_dir || (rep_at && now >= t_dir + (ULONGLONG)rep_at));
        if (dir != prev_dir) { t_dir = now; rep_at = 380; } else if (step) { t_dir = now; rep_at = 90; }
        prev_dir = dir;
        AcquireSRWLockExclusive(&g_lock);
        int was_sel = g_sel, was_cur[NROW], was_page = g_page, was_scroll = g_scroll;
        memcpy(was_cur, g_cur, sizeof g_cur);
        if (step && (dir == 1 || dir == 2)) {
            int list[NROW], total = page_list(list), pos = 0;
            for (int k = 0; k < total; k++) if (list[k] == g_sel) { pos = k; break; }
            if (total > 0) g_sel = list[(pos + (dir == 1 ? total - 1 : 1)) % total];
            ensure_visible();
        }
        if (wheel && g_cap < 0) {                          /* the wheel: a row a notch, stopping at the ends */
            int list[NROW], total = page_list(list), pos = 0;
            for (int k = 0; k < total; k++) if (list[k] == g_sel) { pos = k; break; }
            pos -= wheel;
            if (total > 0) g_sel = list[pos < 0 ? 0 : pos >= total ? total - 1 : pos];
            ensure_visible();
        }
        if (step && (dir == 3 || dir == 4) && k_rows[g_sel].apply == A_KB_BIND) { g_kb_col = dir == 4; g_ver++; }
        else if (step && (dir == 3 || dir == 4)) change(g_sel, dir == 3 ? -1 : 1, 0);
        if (tab && tab != prev_tab && g_page < PG_TABS) tab_go(g_page + tab, tab);
        prev_tab = tab;
        if (ok && !prev_ok) { activate(g_sel, 1); g_ver++; }
        if (unbind && !prev_unbind && unbind_row(g_sel)) g_ver++;
        int px = mx - g_rect[0], py = my - g_rect[1], click = md && !prev_click, rclick = mrd && !prev_rclick;
        if (g_cap < 0 && mx >= 0 && (mx != mx0 || my != my0 || click || rclick) && px >= 0 && px < g_pw && py >= 0 && py < g_ph) {      /* the mouse: hover chooses, a click changes */
            for (int i = 0; i < NROW; i++)                 /* a row's own span: the panel covers the window, its rows step down the diagonal */
                if (g_row_y[i] >= 0 && py >= g_row_y[i] && py < g_row_y[i] + g_row_h && px >= g_row_x0[i] && px < g_row_x1[i]) {
                    g_sel = i;
                    if ((click || rclick) && k_rows[i].apply == A_KB_BIND) g_kb_col = px >= (g_val_x0[i] + g_val_x1[i]) / 2;
                    if (rclick && unbind_row(i)) { g_ver++; break; }
                    if (click && px >= g_val_x0[i] - g_row_h) {
                        const Row *r = &k_rows[i];
                        if (r->apply == A_PAD_BIND && (px < g_val_x0[i] + g_row_h || px > g_val_x1[i] - g_row_h))
                            change(i, px < g_val_x0[i] + g_row_h ? -1 : 1, 1);
                        else
                            activate(i, px < g_val_x0[i] + g_row_h ? -1 : 1);
                        g_ver++; break;
                    }
                }
            for (int t = 0; t < PG_TABS && click && g_page < PG_TABS; t++)
                if (py >= g_tab_y[0] && py < g_tab_y[1] && px >= g_tab_x[t][0] && px < g_tab_x[t][1]) { tab_go(t, 1); break; }
            if (md && g_sb_r[2] > 0 && px >= g_sb_r[0] && px < g_sb_r[0] + g_sb_r[2] && py >= g_sb_r[1] && py < g_sb_r[1] + g_sb_r[3]) {
                int list[NROW], total = page_list(list), want = (py - g_sb_r[1]) * total / g_sb_r[3];      /* a click or drag on the scrollbar chooses the row at that height */
                if (total > 0) { g_sel = list[want < total ? want : total - 1]; ensure_visible(); }
            }
            if (click && px >= g_close_r[0] && px < g_close_r[0] + g_close_r[2] && py >= g_close_r[1] && py < g_close_r[1] + g_close_r[3]) back = 1, prev_back = 0;
        }
        mx0 = mx; my0 = my;
        if (g_sel != was_sel) { g_quit_ask = 0; g_reset_ask = 0; g_status[0] = 0; }      /* moved to another row: clear confirm / transient note */
        int cur_hdr = nvn_vk_hdr_on();
        if (cur_hdr != prev_hdr) {
            prev_hdr = cur_hdr;
            while (!row_on(g_sel) && g_sel > 0) g_sel--;
            if (!row_on(g_sel)) page_switch(g_page, -1);
            g_ver++;
        }
        if (g_page == PG_MP) {                             /* players come and go while the panel is open */
            static char shown[64]; char st[64];
            mp_status_text(st, sizeof st);
            if (strcmp(st, shown)) { memcpy(shown, st, sizeof shown); g_ver++; }
        }
        if (g_sel != was_sel || g_page != was_page || g_scroll != was_scroll || memcmp(was_cur, g_cur, sizeof g_cur)) g_ver++;
        ReleaseSRWLockExclusive(&g_lock);
        if (g_log && (step || (ok && !prev_ok) || (back && !prev_back) || click)) printf("pcmenu: input: %s%s%s%s -> row %d (%s)\n", step ? (dir == 1 ? "up " : dir == 2 ? "down " : dir == 3 ? "left " : "right ") : "", ok && !prev_ok ? "A " : "", back && !prev_back ? "B " : "", click ? "click " : "", g_sel, k_rows[g_sel].key);
        prev_ok = ok; prev_click = md; prev_rclick = mrd; prev_unbind = unbind;
        if (back && !prev_back && !g_close_at) {
            if (g_page >= PG_TABS && !g_direct) {
                AcquireSRWLockExclusive(&g_lock);
                page_switch(k_rows[g_tab_sel].page, g_tab_sel); g_ver++;
                ReleaseSRWLockExclusive(&g_lock);
            } else {
                g_close_at = now; g_ver++;                /* the closing plays (PCM_CLOSE_MS); the game goes on after it */
            }
        }
        prev_back = back;
        if (g_close_at && (now - g_close_at >= PCM_CLOSE_MS || !g_gpu)) break;
        if (!InterlockedExchange(&g_job, 1) && !nvn_front_post_pcmenu()) InterlockedExchange(&g_job, 0);
        Sleep(16);
    }
    InterlockedExchange(&g_release, 0xff);                 /* each player reads an idle pad until it has let go of everything */
    AcquireSRWLockExclusive(&g_lock);
    for (int i = 0; i < NROW; i++) if (k_rows[i].apply == A_SCALE || k_rows[i].apply == A_GFX_PRESET) g_start[i] = g_cur[i];
    InterlockedExchange(&g_open, 0);
    ReleaseSRWLockExclusive(&g_lock);
    if (!g_display_close) { add_work(4); nvn_front_post_pcmenu(); }      /* before the game goes on: its next commands come after the job */
    InterlockedExchange(&g_guest_frozen, 0);
    if (nnpad_mouse_cfg(&sens, &inv)) display_mouse_want(1);
    printf("pcmenu: closed; the game goes on\n");
    fflush(stdout);
    return 0;
}
static void menu_open(const char *why, int pad_who) {     /* pad_who: -1, or the controller's page with this layout */
    if (InterlockedExchange(&g_open, 1)) return;
    if (g_log < 0) g_log = getenv("AG_PCMENU_LOG") && atoi(getenv("AG_PCMENU_LOG"));
    AcquireSRWLockExclusive(&g_lock);
    if (!g_f_ui.data && !fonts_init()) { ReleaseSRWLockExclusive(&g_lock); InterlockedExchange(&g_open, 0); printf("pcmenu: the font cannot be read\n"); return; }
    if (!g_inited) menu_init();
    g_swap = nnpad_menu_swapped();
    g_fam = nnpad_button_prompts();
    g_letter = nnpad_prompts_by_letter();
    g_open_at = GetTickCount64(); g_close_at = 0;
    mods_show();
    page_go();
    if (pad_who >= 0) { g_who = pad_who; page_switch(PG_PAD, -1); g_direct = 1; }
    g_ver++;
    ReleaseSRWLockExclusive(&g_lock);
    InterlockedExchange(&g_guest_frozen, 1);               /* the game stops at its next SDK call (hostrt.c) */
    printf("pcmenu: opened (%s); the game is held\n", why);
    fflush(stdout);
    HANDLE th = CreateThread(NULL, 0, menu_thread, NULL, 0, NULL);
    if (th) CloseHandle(th); else { InterlockedExchange(&g_guest_frozen, 0); InterlockedExchange(&g_open, 0); }
}
void pcmenu_open(void) { menu_open("the game's own menu", -1); }      /* (game_options.h) */
void pcmenu_open_pad(int who) { menu_open("the game's own menu: the controller's buttons", who); }
/* nnhid.c, at every pad state the game reads: opens the menu, and says when the game gets an idle pad */
int pcmenu_gate(uint32_t id, uint64_t buttons) {
    static int prev = 1, test = -1;
    static ULONGLONG t0;
    LONG bit = id < 8 ? 1L << id : 0, o;
    if (g_open) return 1;
    if (id == 0) {
        int f1 = nnhid_menu_key(VK_F1), combo = (buttons & 0xc00) == 0xc00;      /* Start + Select (the game uses L3 and R3) */
        {   static int p6 = 1; int f6 = nnhid_menu_key(VK_F1 + 5);      /* [affogato] F6: nvn_vk_rt.c's switch (read on pad thread) */
            if (f6 && !p6) InterlockedIncrement(&pcmenu_rt_key);
            p6 = f6; }
        {   static const int ek[] = {VK_F1 + 6, 0x68, 0x62, 0x64, 0x66, 0x69, 0x63, 0x6B, 0x6D, 0x6A, 0x6F, 0x60, 0x6E, 0x65, 0x67, 0x61, 0x21, 0x22};      /* [affogato] F7, numpad 8 2 4 6 9 3 + - * / 0 . 5 7 1, PgUp, PgDn */
            LONG held = 0;
            for (int i = 0; i < (int)(sizeof ek / sizeof ek[0]); i++) if (nnhid_menu_key(ek[i])) held |= 1L << i;
            pcmenu_rt_edit = held; }
        static ULONGLONG ini_at; ULONGLONG now = GetTickCount64();
        if (now - ini_at >= 500) { ini_at = now; ini_poll(); }
        if (test < 0) { const char *e = getenv("AG_PCMENU_OPEN"); test = e ? atoi(e) : 0; t0 = GetTickCount64(); }
        if (test > 0 && GetTickCount64() - t0 >= (ULONGLONG)test * 1000) { test = 0; menu_open("AG_PCMENU_OPEN", -1); return 1; }
        if ((f1 || combo) && !prev && !(g_release & 1)) { prev = 1; menu_open(f1 ? "F1" : "Start + Select", -1); return 1; }
        prev = f1 || combo;
        if (prev && (g_release & 1)) return 1;             /* the F1 that closed it is still down */
    }
    if (!(g_release & bit)) return 0;
    if (buttons) return 1;
    do o = g_release; while (InterlockedCompareExchange(&g_release, o & ~bit, o) != o);
    if (g_log > 0) printf("pcmenu: player %u's input reaches the game again\n", id + 1);
    return 0;
}

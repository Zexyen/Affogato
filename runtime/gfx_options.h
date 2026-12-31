/* Track O (options), first set: config\graphics.ini. See gfx_options.c and plan\phases\O1_options.md. */
#ifndef GFX_OPTIONS_H
#define GFX_OPTIONS_H
typedef struct {
    char path[260];
    int renderer;            /* 0 Vulkan (default), 1 OpenGL                               env AG_RENDERER=vk|gl wins */
    int window_mode;         /* 0 windowed, 1 borderless (desktop size), 2 fullscreen (borderless, topmost, covering the monitor) */
    int width, height;       /* client size of the windowed mode */
    int present;             /* 0 clock (mailbox, else immediate, paced by our 60 Hz clock), 1 vsync on (fifo), 2 vsync off (immediate), 3 mailbox;   env AG_VK_PRESENT wins */
    char gpu[64];            /* "" = discrete first; an index of the printed list, or a part of the device name   env AG_VK_DEVICE wins */
    int system_gpu_driver;   /* [witchtime] Android: 1 = the phone's own Vulkan driver instead of the Turnip the app carries */
    float scale;             /* internal resolution scale asked for (Vulkan: nvn_vk_draw.c rs_scale, 0.25 .. 2.0 since PR #8 (stephenjayakar); env AG_VK_SCALE wins) */
    int handheld;            /* 1: the game is told it runs handheld = it makes its own 1280x720 render targets instead of 1920x1080 */
    int aniso;               /* 0 = the game's own value; 2, 4, 8, 16 = at least that on samplers that filter between mip levels */
    int overlay;             /* 1: frame rate and frame time on the picture (pcmenu.c pcmenu_perf), in the title bar and a "frame-time:" log line every second */
    int shader_skip;         /* shader_wait: 0 hold (a draw waits for its shader or pipeline: the frame is late), 1 skip (near a fight the draw is left out until they are ready; nvn_vk_m4.c skip_on; env AG_VK_NOHOLD wins) */
    int bc7_textures;       /* #54: 1 (default) = textures from `agbuild textures`' pack where it has them (nvn_gl.c pack_on); env AG_BC7_TEXTURES wins */
    int shader_prepare;     /* track V session 14: 0 first_run (the game is held at its first frame until every shader of the game's data is prepared, once per GPU + driver), 1 background (as before), 2 off;  env AG_VK_PREPARE wins */
    int aspect_stretch;     /* [Recomps#1] aspect = keep (0, default: the picture keeps its shape, black bars on a wider or taller
                               window, e.g. an ultrawide monitor) | stretch (1: it fills the window); nvn_vk_draw.c present (Vulkan) */
    int frame_rate;         /* [Recomps#1] frame_rate = 30 .. 960 (arbitrary integer): below 60 display.c paces at this rate, above 60 the game's clock measures real time and display.c paces at this rate; env AG_FRAME_RATE wins */
    int hdr;                /* [Recomps#1] hdr = auto (0: HDR output while Windows HDR is on for the window's monitor) | off (1) | on (2: always);
                               nvn_vk_draw.c hdr_* (Vulkan on Windows; finding 147) */
    int hdr_scrgb;          /* [Recomps#1] hdr_format = hdr10 (0: 10-bit PQ, BT.2020) | scrgb (1: 16-bit floating point, linear) */
    float hdr_paper_white;  /* [Recomps#1] hdr_paper_white: the game's white in nits (80 .. 1000); 0 = auto: Windows' SDR content brightness */
    int hdr_srgb;           /* [Recomps#1] hdr_gamma = 2.2 (0: the game's values read as an SDR monitor shows them) | srgb (1: as Windows shows SDR apps) */
    int cutscene_fps;       /* [witchtime] cutscene_fps = 30 (the game's 30 fps mode on the title, in menus and cutscenes, as on the console) | 60;
                             * env AG_CUTSCENE_FPS wins; read by game_shim_eh.c h_fps_mode_set through that variable */
    float texture_lod_bias; /* [witchtime] the mip bias, -1 (0 = the game's own; no key since 2026-11-10); added to every sampler that uses
                             * mip maps (nvn_vk_draw.c sampler_get); env AG_TEXTURE_LOD_BIAS wins */
    int model_lod_high;     /* [witchtime] model_lod = game (0) | highest (1); game_shim_eh.c game_model_lod, through AG_MODEL_LOD at the start */
    int no_film_grain;      /* [witchtime] film_grain = on (the game's own) | off; nvn_vk_m4.c stage_fx */
    int no_deband;          /* [witchtime] from Moon River #75: deband = on (default) | off; nvn_vk_draw.c deband_want (env AG_DEBAND wins) */
    int color_depth16;      /* [witchtime] from Moon River #152: color_depth = 8 (default) | 16: the game's 8-bit screen targets in 16 bits a colour, at the next start; nvn_vk_draw.c rt16_on (env AG_COLOR_DEPTH wins) */
    int ambient_occlusion;  /* from Moon River #91: ambient_occlusion = off (0, default) | on (1); nvn_vk_ao.c ao_want (env AG_AO wins) */
    float ao_strength, ao_radius;  /* ambient_occlusion_strength = 0 .. 100 in the file, 0 .. 1 here (default 0.2), ambient_occlusion_radius = 0.1 .. 4 m (default 0.25) */
    float aspect_ratio;     /* [witchtime] aspect_ratio = 16:9 (0: the game's own) | auto (-1: the monitor's shape, gfx_aspect_window) | <w>:<h>: the shape of the game's screen, at the next start; handed on as
                             * RECOMPS_ASPECT (aspect_shape.h, r2_imports.c, nvn_vk_draw.c rs_shape), which wins when set */
    int hud_centre;         /* [witchtime] hud_area = screen (0: at another shape than 16:9 the HUD's corners go to the screen's edges) | 16:9 (1: kept in the middle);
                             * handed on as RECOMPS_HUD_CENTRE=1 (game_shim_eh.c), live; a set variable wins */
    int upscaler;           /* [witchtime] issue 118: upscaler = off (0) | fsr3 (1: FSR 3.1 as anti-aliasing, nvn_vk_fsr.c) | fsr3_quality (2) | fsr3_balanced (3)
                               | fsr3_performance (4) | fsr3_ultra_performance (5): FSR 3.1 upscaling to the internal resolution; 6 .. 10 DLSS,
                               11 .. 15 FSR 4, 16 .. 20 XeSS, 21 .. 25 FSR 1 spatial (EASU + RCAS), 26 .. 30 TAA / TAAU (built-in lightweight
                               single-pass temporal AA/upscaling) in the same order; env AG_UPSCALER wins */
    float sharpness;        /* [witchtime] issue 119: sharpness = 0 .. 100 in the file, 0 .. 1 here; 0 = off. The upscaled picture is sharpened (nvn_vk_fsr.c fsr_run: any upscaler mode), or the finished one without an upscaler (fsr1_present); env AG_SHARPNESS wins */
    int frame_gen_no_hud;   /* [witchtime] frame_generation_hud = on | off: off = the generator is not given the picture without the HUD (nvn_vk_fg.c fg_draw) */
    int frame_gen_on, frame_gen_kind;      /* [witchtime] the file's frame_generation = off | on and frame_generator = fsr (1) | dlss (2) | warp (3) */
    int frame_gen;          /* [witchtime] what runs: 0 off | 1 fsr | 2 dlss | 3 warp (built-in Motion Warp extrapolation, all platforms) | 4 test (AG_FRAMEGEN only) (nvn_vk_fg.c); env AG_FRAMEGEN = off | on | fsr | dlss | warp | test wins */
    float hdr_peak;         /* [witchtime] hdr_peak: the scene's brightest parts in nits with HDR on (80 .. 10000); 0 = auto (nvn_vk_draw.c hdr_var) */
    int ray_tracing;        /* [affogato] ray_tracing = off (0) | path_tracing (1) | hybrid (2); Vulkan hardware RT (experimental); env AG_RAY_TRACING wins */
    float shadow_scale;     /* shadow_scale = 1 .. 4 (default 1): the game's shadow maps made this many times larger (Vulkan: nvn_vk_draw.c rs_shadow_scale; env AG_SHADOW_SCALE wins) */
    int hud_upscale;        /* [affogato] hud_upscale = off (0, default) | 2x (2) | 4x (4); nvn_vk_hudup.c (env AG_HUD_UPSCALE wins) */
    char language[16];      /* [affogato] language = auto ("") | a code: nn::oe::GetDesiredLanguage (nnmisc.c desired_language); env AG_LANGUAGE wins */
    int surround;           /* [affogato] audio_output = stereo (0) | surround (1: the game's own 5.1 mix goes to the device, nnaudio.c); at the next start; env AG_AUDIO_CHANNELS wins */
    float volume;           /* [affogato] volume = 0 .. 200 in the file, 0 .. 2 here (1 = the game's own level; above it loud passages can clip); live (nnaudio.c convert) */
    int effects_reduced;    /* [affogato] effects = game (0) | reduced (1); game_shim_eh.c game_effects, through AG_EFFECTS at the start */
    int multiplayer;        /* [affogato] multiplayer = off (0) | steam (1) | lan (2): nn::ldn's transport (mp_net.c); live; env AG_MULTIPLAYER wins; counts only with the game's GAME_MULTIPLAYER */
    int steam_lobby_privacy;/* [affogato] steam_lobby_privacy = friends (0) | public (1) | private (2); live */
    int steam_appid, lan_port;      /* [affogato] steam_appid, lan_port: 0 = auto, the game's own (games/<slug>/runtime/project.h); env AG_STEAM_APPID, AG_LAN_PORT win */
    char lan_host[128];     /* [affogato] lan_host = <address>[:<port>] asked besides the broadcast; env AG_LAN_HOST wins */
    unsigned switches_off;  /* the game's own on / off keys, bit GAME_SWITCH_x set = off (game_options.h GAME_SWITCHES); live */
} GfxOptions;
/* 1 = the game's switch (game_options.h GAME_SWITCHES) is on; any thread, live */
#define game_switch(id) (!(gfx_options()->switches_off >> (id) & 1))
const GfxOptions *gfx_options(void);      /* any thread; read at the first call (the file is written with defaults when it does not exist) */
int gfx_pace_rate(void);                  /* [Recomps#1] the rate display.c paces the game at: frame_rate (above 60 with AG_PACE_120=0: 60 and the lifted limiter) */
int gfx_ini_refresh(const char *path);                   /* [witchtime] a new version's comments and keys in the player's file, values kept; 1 = rewritten */
void gfx_aspect_window(int w, int h);     /* [witchtime] aspect_ratio = auto: the monitor's size, before the game starts (display.c) */
void gfx_window_size(int mw, int mh, int *w, int *h);      /* the windowed client size: the picture's shape, inside the screen's free area mw x mh (0: not known) */
int gfx_ini_get(const char *key, char *out, size_t n);      /* [witchtime] graphics.ini's value of a key as the reader sees it; 0 = not in the file */
int gfx_ini_poll(void);                   /* 1 = another program saved graphics.ini: its live keys are taken over (pcmenu.c ini_poll calls it) */
int gfx_option_set(const char *key, const char *val);     /* [witchtime] rewrite the key in graphics.ini (comments and other keys kept), take over the live keys; 0 = not written */
#endif

/* Self-test of the PC settings menu without the game: graphics.ini rewritten in place (gfx_option_set, gfx_ini_get) and the
 * panel drawn at two window sizes (pcmenu.c), the pictures written as BMP into the folder given (for a look).
 *   clang -D_GNU_SOURCE -D'__declspec(x)=' -Iruntime/posix -Iruntime -Iruntime/gen -Igames/standin/runtime tests/pcmenu_selftest.c runtime/gfx_options.c \
 *         runtime/plat_posix.c -lm -o /tmp/pcmenu_selftest && /tmp/pcmenu_selftest /tmp/pcmenu_test */
#define GAME_NATIVE_H_DOCKED 1080                          /* a game with every row (game_options.h) */
#define GAME_NATIVE_H_HANDHELD 720
#define GAME_HAS_MODEL_LOD 1
#define GAME_HAS_EFFECTS 1
#define GAME_HAS_MOUSE_SPIN 1
#define GAME_HAS_MASH_ASSIST 1
#define GAME_HAS_XBOX_COLOURED 1
#define GAME_HAS_SURROUND 1
#define GAME_HAS_SHADOW_SCALE 1
#define GAME_HAS_AO 1
#define GAME_HAS_ASPECT 1
#define GAME_HAS_HUD_AREA 1
#define GAME_MULTIPLAYER 1
#include "../runtime/pcmenu.c"
#include <assert.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>

volatile LONG g_guest_frozen, g_display_close;
volatile int game_cutscene_fps, game_model_lod, game_effects;
static int g_vsync_applied, g_win_applied;
static volatile uint64_t g_btn; static volatile int g_mx = -1, g_my = -1, g_mdown;      /* what the menu's thread reads */
void nnhid_menu_read(uint64_t *b, int *lx, int *ly, int swap_ab) { (void)swap_ab; *b = g_btn; *lx = *ly = 0; }
int nnhid_menu_key(int vk) { (void)vk; return 0; }
static int g_posts;
int nvn_front_post_pcmenu(void) { g_posts++; return 1; }
static int g_hdr_on;
int nvn_vk_hdr_on(void) { return g_hdr_on; }
void display_vsync_apply(void) { g_vsync_applied++; }
int display_window_apply(void) { g_win_applied++; return 1; }
static int g_quits;
void display_quit(void) { g_quits++; }
void display_mouse_want(int on) { (void)on; }
static volatile LONG g_wheel;
int display_mouse_wheel_take(void) { return (int)InterlockedExchange(&g_wheel, 0); }
int nnpad_mouse_cfg(float *s, int *i) { (void)s; (void)i; return 0; }
static const char *g_prompts = "playstation";
const char *nnpad_prompts_setting(void) { return g_prompts; }
int nnpad_prompts_set(const char *val) { g_prompts = val; return 1; }
static const char *g_menu_swap = "off";
const char *nnpad_menu_swap_setting(void) { return g_menu_swap; }
int nnpad_menu_swap_set(const char *val) { g_menu_swap = val; return 1; }
int nnpad_menu_swapped(void) { return !strcmp(g_menu_swap, "on"); }
static const char *g_layout = "auto";
const char *nnpad_layout_setting(void) { return g_layout; }
int nnpad_layout_set(const char *val) { g_layout = val; return 1; }
int nnpad_button_prompts(void) { return 3; }
int nnpad_prompts_by_letter(void) { return 1; }
static uint32_t g_pad;
static int g_scan_vk;
uint32_t nnhid_menu_pad(void) { return g_pad; }
int nnhid_menu_scan_vk(void) { return g_scan_vk; }
int display_mouse_pixels(int *x, int *y) { *x = g_mx; *y = g_my; return g_mx >= 0; }
SHORT GetAsyncKeyState(int vk) { return vk == VK_LBUTTON && g_mdown ? (SHORT)0x8000 : 0; }

/* nnfs.c's code mod switches: three mods, the third with its blocks off in mods.ini (switched on it stays off) */
static int g_mod_n, g_mod_on[3], g_mod_fail;
int mod_switch_mod_count(void) { return g_mod_n; }
const char *mod_switch_mod_name(int i) { return i == 0 ? "Infinite-Jump" : i == 1 ? "A mod folder with a name much longer than the row it is on has room for" : "Blocks-Off"; }
int mod_switch_mod_get(int i) { return g_mod_on[i]; }
int mod_switch_mod_set(int i, int on) { if (g_mod_fail) return 0; if (i == 2 && on) return 2; g_mod_on[i] = on; return 1; }

/* mp_net.c and display.c's clipboard */
static char g_clip[128], g_mp_code[32], g_mp_st[64] = "Steam ready (Guest)";
static int g_mp_applied, g_mp_left;
int display_clipboard_set(const char *t) { snprintf(g_clip, sizeof g_clip, "%s", t); return 1; }
int display_clipboard_get(char *out, size_t cap) { snprintf(out, cap, "%s", g_clip); return g_clip[0] != 0; }
void mp_apply_options(void) { g_mp_applied++; }
void mp_status_text(char *buf, size_t cap) { snprintf(buf, cap, "%s", g_mp_st); }
int mp_lobby_code(char *buf, size_t cap) { snprintf(buf, cap, "%s", g_mp_code); return g_mp_code[0] != 0; }
int mp_open_steam_invite(void) { return g_mp_code[0] != 0; }
int mp_join_by_code(const char *code, char *msg, size_t cap) { int ok = !strncmp(code, "AG-", 3); snprintf(msg, cap, ok ? "Lobby queued" : "Invalid lobby code"); return ok; }
void mp_leave_lobby(void) { g_mp_left++; }

/* In-memory stubs for nnpad remapping APIs so pcmenu_selftest runs standalone without SDL */
static int g_kb_stub[KB_N] = {
    VK_RBUTTON | (VK_RETURN << 8), VK_SPACE | (VK_BACK << 8), VK_LBUTTON, 'E',
    'C', VK_MBUTTON | ('V' << 8), 'R', 'F', 'Q' | (VK_XBUTTON1 << 8), VK_LSHIFT,
    VK_ESCAPE, VK_TAB, VK_LEFT | ('1' << 8), VK_UP | ('2' << 8), VK_RIGHT | ('3' << 8), VK_DOWN | ('T' << 8),
    'A', 'W', 'D', 'S', 'J', 'I', 'L', 'K', VK_LCONTROL
};
static uint16_t g_pad_stub[16] = {1,2,4,8,16,32,64,128,256,512,1024,2048,4096,8192,16384,32768};
static const char *g_mcam = "on", *g_minv = "off", *g_msens = "1.0";
int nnpad_kb_vk(int idx) { return idx >= 0 && idx < KB_N ? g_kb_stub[idx] : 0; }
int nnpad_kb_bind_key(int idx, int vk, int clear_conflicts) {
    if (idx < 0 || idx >= KB_N) return 0;
    if (vk && clear_conflicts) for (int j = 0; j < KB_N; j++) if (j != idx) {
        int k1 = g_kb_stub[j] & 0xff, k2 = (g_kb_stub[j] >> 8) & 0xff;
        if (k1 == vk) k1 = 0;
        if (k2 == vk) k2 = 0;
        if (!k1 && k2) { k1 = k2; k2 = 0; }
        g_kb_stub[j] = k1 | (k2 << 8);
    }
    g_kb_stub[idx] = vk & 0xff;
    return 1;
}
int nnpad_kb_bind_slot(int idx, int slot, int vk) {
    int k[2] = {g_kb_stub[idx] & 0xff, g_kb_stub[idx] >> 8 & 0xff};
    k[slot] = vk;
    if (!k[0]) { k[0] = k[1]; k[1] = 0; }
    g_kb_stub[idx] = k[0] | k[1] << 8;
    return 1;
}
static int g_kb_default_now = 1;
int nnpad_kb_is_default(void) { return g_kb_default_now; }
#define SETTING(name, var, dflt) static const char *var = dflt; const char *nnpad_##name##_setting(void) { return var; } int nnpad_##name##_set(const char *v) { var = v; return 1; }
SETTING(deadzone, g_dead, "0.12") SETTING(rumble, g_rstr, "1.00") SETTING(hd_rumble, g_hd, "on")
SETTING(invert_camera_x, g_invx, "off") SETTING(invert_camera_y, g_invy, "off") SETTING(xbox_buttons, g_xbox, "plain")
static int g_mash, g_spin = 1;
int nnpad_mash_assist(void) { return g_mash; }
int nnpad_mash_assist_set(const char *v) { g_mash = !strcmp(v, "on"); return 1; }
int nnpad_mouse_spin(void) { return g_spin; }
int nnpad_mouse_spin_set(const char *v) { g_spin = !strcmp(v, "on"); return 1; }
int nnpad_kb_reset(void) { g_kb_stub[6] = 'R'; g_kb_stub[8] = 'Q' | (VK_XBUTTON1 << 8); g_mcam = "on"; g_minv = "off"; g_msens = "1.0"; g_spin = 1; return 1; }
const char *nnpad_kb_key_name(int idx) { static char b[16]; snprintf(b, sizeof b, "KB%d", idx); return b; }
const char *nnpad_pro_name(int btn) { static const char *const n[16] = {"A","B","X","Y","STICK_L","STICK_R","L","R","ZL","ZR","PLUS","MINUS","LEFT","UP","RIGHT","DOWN"}; return btn >= 0 && btn < 16 ? n[btn] : ""; }
void nnpad_vk_label(int vk, char *out, size_t n) {
    if (!vk) snprintf(out, n, "Unbound");
    else if (vk == VK_LBUTTON) snprintf(out, n, "LMB");
    else if (vk == VK_RBUTTON) snprintf(out, n, "RMB");
    else if (vk == VK_XBUTTON1) snprintf(out, n, "Mouse4");
    else if (vk == VK_SPACE) snprintf(out, n, "Space");
    else if (vk == VK_LSHIFT) snprintf(out, n, "L-Shift");
    else if (vk == VK_LCONTROL) snprintf(out, n, "L-Ctrl");
    else if (vk >= 'A' && vk <= 'Z') snprintf(out, n, "%c", vk);
    else snprintf(out, n, "0x%02X", vk);
}
void nnpad_kb_format(int p, char *out, size_t n, int for_ini) {
    (void)for_ini;
    int k1 = p & 0xff, k2 = (p >> 8) & 0xff;
    if (!k1 && k2) { k1 = k2; k2 = 0; }
    if (!k1) { snprintf(out, n, "Unbound"); return; }
    char a[16], b[16]; nnpad_vk_label(k1, a, sizeof a);
    if (k2) { nnpad_vk_label(k2, b, sizeof b); snprintf(out, n, "%s / %s", a, b); } else snprintf(out, n, "%s", a);
}
const char *nnpad_mouse_cam_setting(void) { return g_mcam; }
int nnpad_mouse_cam_set(const char *v) { g_mcam = v; return 1; }
const char *nnpad_mouse_inv_setting(void) { return g_minv; }
int nnpad_mouse_inv_set(const char *v) { g_minv = v; return 1; }
void nnpad_mouse_sens_setting(char *o, size_t n) { snprintf(o, n, "%s", g_msens); }
int nnpad_mouse_sens_set(const char *v) { g_msens = v; return 1; }
uint16_t nnpad_pad_bind_mask(int b) { return b >= 0 && b < 16 ? g_pad_stub[b] : 0; }
int nnpad_pad_prompt_button(int b) { uint16_t m = nnpad_pad_bind_mask(b); for (int i = 0; i < 16; i++) if (m & (1u << i)) return i; return -1; }
int nnpad_pad_bind(int b, int phys, int swap) {
    if (b < 0 || b >= 16 || phys < -1 || phys >= 16) return 0;
    uint16_t old = g_pad_stub[b], nm = phys < 0 ? 0 : (uint16_t)(1u << phys);
    if (phys >= 0 && swap) for (int j = 0; j < 16; j++) if (j != b && g_pad_stub[j] == nm) g_pad_stub[j] = old;
    g_pad_stub[b] = nm;
    return 1;
}
int nnpad_pad_reset(void) { for (int i = 0; i < 16; i++) g_pad_stub[i] = (uint16_t)(1u << i); return 1; }

static char *slurp(const char *path) { FILE *f = fopen(path, "rb"); static char b[65536]; size_t n = fread(b, 1, sizeof b - 1, f); fclose(f); b[n] = 0; return strdup(b); }
static void spit(const char *path, const char *s) { FILE *f = fopen(path, "wb"); fputs(s, f); fclose(f); }
static void save_bmp(const char *path, const uint8_t *px, int w, int h) {
    FILE *f = fopen(path, "wb");
    uint8_t head[54] = {'B', 'M'};
    uint32_t row = ((uint32_t)w * 3 + 3) & ~3u, size = 54 + row * (uint32_t)h, v;
    memcpy(head + 2, &size, 4); v = 54; memcpy(head + 10, &v, 4); v = 40; memcpy(head + 14, &v, 4); memcpy(head + 18, &w, 4); memcpy(head + 22, &h, 4); head[26] = 1; head[28] = 24;
    fwrite(head, 1, 54, f);
    uint8_t *r = calloc(1, row);
    for (int y = h - 1; y >= 0; y--) { for (int x = 0; x < w; x++) memcpy(r + x * 3, px + ((size_t)y * w + x) * 4, 3); fwrite(r, 1, row, f); }
    free(r); fclose(f);
}
static void panel(const char *dir, const char *name, int W, int H) {
    int r[4]; unsigned gen;
    assert(pcmenu_panel_size(W, H, r, &gen));
    assert(r[0] >= 0 && r[1] >= 0 && r[0] + r[2] <= W && r[1] + r[3] <= H && r[2] > 100 && r[3] > 100);
    uint8_t *px = malloc((size_t)r[2] * r[3] * 4);
    pcmenu_panel_read(px, r[2], r[3]);
    char path[300]; snprintf(path, sizeof path, "%s/%s.bmp", dir, name);
    save_bmp(path, px, r[2], r[3]);
    printf("panel %dx%d in a %dx%d window: %s\n", r[2], r[3], W, H, path);
    free(px);
}

static void to_row(int i) {                                /* the tab of a row, and the row */
    AcquireSRWLockExclusive(&g_lock);
    if (k_rows[i].page != PG_ALL && k_rows[i].page != g_page) page_switch(k_rows[i].page, i);
    g_sel = i; ensure_visible(); g_ver++;
    ReleaseSRWLockExclusive(&g_lock);
    assert(row_on(i));
}
static void press(uint64_t b) { g_btn = b; Sleep(80); g_btn = 0; Sleep(80); }
static void click_at(int x, int y) { g_mx = x; g_my = y; Sleep(60); g_mdown = 1; Sleep(60); g_mdown = 0; Sleep(60); g_mx = g_my = -1; Sleep(40); }

int main(int argc, char **argv) {
    const char *dir = argc > 1 ? argv[1] : "/tmp";
    char ini[300], buf[64];
    snprintf(ini, sizeof ini, "%s/graphics_test.ini", dir);
    mkdir(dir, 0755);
    /* a file of CRLF lines with comments, an unknown key, a key twice, no newline at the end */
    spit(ini, "; comment = not a key\r\nwindow = windowed\r\nvsync   =   auto   \r\nmystery = 7\r\naspect_ratio = 21:9\r\nhud_area = 16:9\r\n[section]\r\nvsync = clock\r\nresolution_scale = 1.0");
    setenv("AG_GRAPHICS_CONFIG", ini, 1);
    setenv("AG_FRAME_RATE", "40", 1); assert(gfx_options()->frame_rate == 40 && gfx_pace_rate() == 40); unsetenv("AG_FRAME_RATE");      /* paced below 60 too */
    /* a value not in a row's list (v0.5.2's 1.4, a hand-edited 16:10): the nearest one that way; none: left / right stay */
    int rs = row_of("resolution_scale"), ws = row_of("size");
    snprintf(g_raw[rs], sizeof g_raw[rs], "1.4");
    assert(!strcmp(k_rows[rs].val[nearest(rs, 1, 0)], "1.6") && !strcmp(k_rows[rs].val[nearest(rs, -1, 0)], "1.2"));
    snprintf(g_raw[rs], sizeof g_raw[rs], "9");
    assert(nearest(rs, 1, 0) == -1 && nearest(rs, 1, 1) == 0 && !strcmp(k_rows[rs].val[nearest(rs, -1, 0)], "3.0"));
    snprintf(g_raw[ws], sizeof g_raw[ws], "1280x800");
    assert(!strcmp(k_rows[ws].val[nearest(ws, -1, 0)], "1280x720") && !strcmp(k_rows[ws].val[nearest(ws, 1, 0)], "1600x900"));
    int vs = row_of("vsync");                              /* a number in a row of words: the ends, as before */
    snprintf(g_raw[vs], sizeof g_raw[vs], "1");
    assert(nearest(vs, 1, 0) == 0 && nearest(vs, -1, 0) == row_count(vs) - 1);
    int ar = row_of("aspect_ratio"), ha = row_of("hud_area");      /* shapes by their numbers */
    snprintf(g_raw[ar], sizeof g_raw[ar], "4:3");
    assert(ar >= 0 && ha == ar + 1 && !strcmp(k_rows[ar].val[nearest(ar, 1, 0)], "16:9"));
    snprintf(g_raw[ar], sizeof g_raw[ar], "24:10");
    assert(!strcmp(k_rows[ar].val[nearest(ar, -1, 0)], "21:9") && !strcmp(k_rows[ar].val[nearest(ar, 1, 0)], "32:9"));
    g_raw[rs][0] = g_raw[ws][0] = g_raw[vs][0] = g_raw[ar][0] = 0;
    assert(gfx_options()->present == 0);                   /* the last vsync line wins: clock */
    assert(gfx_ini_get("vsync", buf, sizeof buf) && !strcmp(buf, "clock"));
    assert(fabsf(gfx_options()->aspect_ratio - 21.0f / 9.0f) < 1e-5f && fabs(atof(getenv("RECOMPS_ASPECT")) - 21.0 / 9.0) < 1e-5);      /* <w>:<h>, handed on */
    assert(gfx_options()->hud_centre == 1 && !strcmp(getenv("RECOMPS_HUD_CENTRE"), "1"));
    {   /* the windowed size: the picture's shape at the file's height, smaller to fit the screen; a test's AG_WINDOW as it is */
        int w, h;
        gfx_window_size(0, 0, &w, &h); assert(w == 1680 && h == 720);
        gfx_window_size(840, 2000, &w, &h); assert(w == 840 && h == 360);
        gfx_window_size(4000, 360, &w, &h); assert(w == 840 && h == 360);
        setenv("RECOMPS_ASPECT", "1.6", 1); gfx_window_size(0, 0, &w, &h); assert(w == 1152 && h == 720);
        setenv("AG_WINDOW", "1280x720", 1); gfx_window_size(640, 360, &w, &h); assert(w == 1280 && h == 720); unsetenv("AG_WINDOW");
        setenv("RECOMPS_ASPECT", "2.333333", 1);
    }
    assert(!gfx_ini_get("aspect", buf, sizeof buf));
    assert(gfx_option_set("vsync", "off") && gfx_options()->present == 2);
    char *s = slurp(ini);
    assert(!strcmp(s, "; comment = not a key\r\nwindow = windowed\r\nvsync   =   off   \r\nmystery = 7\r\naspect_ratio = 21:9\r\nhud_area = 16:9\r\n[section]\r\nvsync = off\r\nresolution_scale = 1.0"));
    free(s);
    assert(gfx_option_set("aspect", "stretch") && gfx_options()->aspect_stretch == 1);
    s = slurp(ini);
    assert(strstr(s, "resolution_scale = 1.0\r\naspect = stretch\r\n") && strstr(s, "mystery = 7\r\n"));
    free(s);
    assert(gfx_option_set("resolution_scale", "2.4") && gfx_options()->scale == 2.4f);
    assert(gfx_option_set("hdr", "on") && gfx_options()->hdr == 2);
    assert(gfx_option_set("hdr_format", "scrgb") && gfx_options()->hdr_scrgb == 1);
    assert(gfx_option_set("hdr_paper_white", "250") && gfx_options()->hdr_paper_white == 250.0f);
    assert(gfx_option_set("hdr_peak", "1500") && gfx_options()->hdr_peak == 1500.0f);
    assert(gfx_option_set("hdr_gamma", "srgb") && gfx_options()->hdr_srgb == 1);
    assert(gfx_option_set("hdr_format", "hdr10") && gfx_options()->hdr_scrgb == 0);
    assert(gfx_option_set("hdr_gamma", "2.2") && gfx_options()->hdr_srgb == 0);
    spit(ini, "window = windowed\nwidth = 1280\nheight = 720\nvsync = auto\nresolution_scale = 1.6\nanisotropic_filtering = 8\n");      /* LF file */
    assert(gfx_option_set("width", "1920") && gfx_option_set("height", "1080") && gfx_options()->width == 1920 && gfx_options()->height == 1080);
    s = slurp(ini);
    assert(!strcmp(s, "window = windowed\nwidth = 1920\nheight = 1080\nvsync = auto\nresolution_scale = 1.6\nanisotropic_filtering = 8\n"));
    free(s);
    /* opening from the pad: Start + Select together, not one of them and not the sticks */
    assert(pcmenu_gate(0, 0x30) == 0 && pcmenu_gate(0, 0) == 0 && pcmenu_gate(0, 1u << 10) == 0 && pcmenu_gate(0, 1u << 11) == 0 && !g_open);
    assert(pcmenu_gate(0, 0) == 0 && pcmenu_gate(0, 0xc00) == 1 && g_open);
    InterlockedExchange(&g_open, 0); Sleep(200);
    /* the menu's rows from that file; changes through the menu */
    menu_open("test", -1);                              /* (its thread runs on with the stubs' idle input) */
    int vsr = row_of("vsync");
    int hdrr = row_of("hdr"), hfmt = row_of("hdr_format"), hpw = row_of("hdr_paper_white"), hpk = row_of("hdr_peak"), hgam = row_of("hdr_gamma");
    assert(hdrr >= 0 && hfmt >= 0 && hpw >= 0 && hpk >= 0 && hgam >= 0);
    assert(row_on(hdrr) && !row_on(hfmt) && !row_on(hpw) && !row_on(hpk) && !row_on(hgam));
    g_hdr_on = 1;
    assert(row_on(hdrr) && row_on(hfmt) && row_on(hpw) && row_on(hpk) && row_on(hgam));
    g_sel = hfmt; g_ver++;
    panel(dir, "pcmenu_hdr_1280x720", 1280, 720);
    g_hdr_on = 0;
    assert(!strcmp(k_rows[rs].val[g_cur[rs]], "1.6"));
    assert(gfx_options()->aniso == 16 && gfx_options()->texture_lod_bias == -1.0f);      /* fixed: the file's anisotropic_filtering = 8 is not used */
    int up = row_of("upscaler"); assert(up >= 0);
    {   int db = row_of("deband");      /* from Moon River #75: not in the file: on */
        assert(db >= 0 && !gfx_options()->no_deband && g_cur[db] == 0);
        change(db, 1, 0); assert(gfx_options()->no_deband && !row_restart(db));
        assert(gfx_ini_get("deband", buf, sizeof buf) && !strcmp(buf, "off"));
        change(db, -1, 0); assert(!gfx_options()->no_deband);
    }
    assert(!gfx_options()->upscaler && g_cur[up] == 0);      /* issue 118: not in the file: off */
    pcmenu_take_work(); change(up, 1, 0); assert(gfx_options()->upscaler == 1 && row_restart(up) && !(g_work & 4));      /* applies when the panel closes */
    assert(gfx_ini_get("upscaler", buf, sizeof buf) && !strcmp(buf, "fsr3"));
    change(up, 1, 0); change(up, 1, 0); change(up, 1, 0); change(up, 1, 0); assert(gfx_options()->upscaler == 5 && !strcmp(val_name(up), "FSR 3 Ultra Performance"));
    assert(gfx_ini_get("upscaler", buf, sizeof buf) && !strcmp(buf, "fsr3_ultra_performance"));
    for (int i = 0; i < 10; i++) change(up, 1, 0);      /* DLSS (6 .. 10), then FSR 4 (11 .. 15) */
    assert(gfx_options()->upscaler == 15 && !strcmp(val_name(up), "FSR 4 Ultra Performance"));
    assert(gfx_ini_get("upscaler", buf, sizeof buf) && !strcmp(buf, "fsr4_ultra_performance"));
    for (int i = 0; i < 5; i++) change(up, 1, 0);      /* XeSS (16 .. 20) */
    assert(gfx_options()->upscaler == 20 && !strcmp(val_name(up), "XeSS Ultra Performance"));
    assert(gfx_ini_get("upscaler", buf, sizeof buf) && !strcmp(buf, "xess_ultra_performance"));
    change(up, 1, 0);                                  /* FSR 1 (21 .. 25) */
    assert(gfx_options()->upscaler == 21 && !strcmp(val_name(up), "FSR 1"));
    assert(gfx_ini_get("upscaler", buf, sizeof buf) && !strcmp(buf, "fsr1"));
    for (int i = 0; i < 4; i++) change(up, 1, 0);
    assert(gfx_options()->upscaler == 25 && !strcmp(val_name(up), "FSR 1 Ultra Performance"));
    assert(gfx_ini_get("upscaler", buf, sizeof buf) && !strcmp(buf, "fsr1_ultra_performance"));
    change(up, 1, 0);                                   /* TAA / TAAU (26 .. 30): the last of the 31 values */
    assert(gfx_options()->upscaler == 26 && !strcmp(val_name(up), "TAA"));
    assert(gfx_ini_get("upscaler", buf, sizeof buf) && !strcmp(buf, "taa"));
    for (int i = 0; i < 4; i++) change(up, 1, 0);
    assert(gfx_options()->upscaler == 30 && !strcmp(val_name(up), "TAA Ultra Performance"));
    assert(gfx_ini_get("upscaler", buf, sizeof buf) && !strcmp(buf, "taa_ultra_performance"));
    for (int k = 0; k < 30; k++) change(up, -1, 0);
    assert(!gfx_options()->upscaler);
    int shr = row_of("sharpness"); assert(shr >= 0);
    assert(gfx_options()->sharpness == 0.0f && g_cur[shr] == 0);      /* issue 119: not in the file: off */
    change(shr, 1, 0); change(shr, 1, 0); assert(fabsf(gfx_options()->sharpness - 0.4f) < 1e-6f && !row_restart(shr) && !strcmp(val_name(shr), "40 %"));      /* applies while the game runs */
    assert(gfx_ini_get("sharpness", buf, sizeof buf) && !strcmp(buf, "40"));
    change(shr, -1, 0); change(shr, -1, 0); assert(gfx_options()->sharpness == 0.0f);
    int fgr = row_of("frame_generation"), fgk = row_of("frame_generator"); assert(fgr >= 0 && fgk >= 0);
    assert(!gfx_options()->frame_gen && g_cur[fgr] == 0);      /* issue 119: not in the file: off */
    change(fgr, 1, 0); assert(gfx_options()->frame_gen == 1 && !row_restart(fgr) && !strcmp(val_name(fgr), "On"));      /* on: the generator's row decides which (fsr when not in the file); applies while the game runs */
    assert(gfx_ini_get("frame_generation", buf, sizeof buf) && !strcmp(buf, "on"));
    change(fgk, 1, 0); assert(gfx_options()->frame_gen == 2 && !strcmp(val_name(fgk), "DLSS"));
    change(fgk, 1, 0); assert(gfx_options()->frame_gen == 3 && !strcmp(val_name(fgk), "Motion Warp"));
    assert(gfx_ini_get("frame_generator", buf, sizeof buf) && !strcmp(buf, "warp"));
    change(fgr, -1, 0); assert(!gfx_options()->frame_gen && gfx_options()->frame_gen_kind == 3);      /* off keeps the choice */
    change(fgr, 1, 0); assert(gfx_options()->frame_gen == 3);
    change(fgr, -1, 0); change(fgk, -1, 0); change(fgk, -1, 0); assert(!gfx_options()->frame_gen);
    change(vsr, 1, 0); assert(gfx_options()->present == 4 && g_vsync_applied == 1 && (g_work & 2));      /* auto -> display */
    pcmenu_take_work(); change(rs, 1, 0); assert(row_restart(rs) && !(g_work & 4));      /* 1.6 -> 2.0: applies when the panel closes */
    change(rs, 1, 0); change(rs, 1, 0); change(rs, 1, 0); assert(g_cur[rs] == 10);      /* 3.0, the last: right stops there */
    change(rs, 1, 1); assert(g_cur[rs] == 0);              /* A goes round */
    to_row(rs);
    panel(dir, "pcmenu_1280x720", 1280, 720);
    panel(dir, "pcmenu_3840x2160", 3840, 2160);
    to_row(vsr);
    panel(dir, "pcmenu_1920x1080", 1920, 1080);
    int failed_help = 0;
    {   /* every help is shown whole: its words in the lines wrap gives, at the size the panel ends at (draw_panel_words) */
        static const int sz[][2] = {{1280, 720}, {1280, 800}, {1920, 1080}, {2560, 1440}, {3840, 2160}, {3440, 1440}};
        for (int z = 0; z < 6; z++) for (int i = 0; i < NROW; i++) {
            float s = scale_of(sz[z][0], sz[z][1]), width = sz[z][0] - drawer_edge(sz[z][0], s) - 68 * s, hpx;
            const char *h = k_rows[i].help;
            char ln[3][160];
            int n, len = 0;
            if (text_w(&g_f_ui, h, 15 * s, 0.2f * s) <= width) continue;
            for (hpx = 14 * s; (n = wrap(&g_f_ui, ln, 3, h, hpx, 0.2f * s, width)) > 2 && hpx > 11.5f * s; hpx -= 0.5f * s) {}
            for (int l = 0; l < n; l++) { len += (int)strlen(ln[l]) + (l > 0); assert(text_w(&g_f_ui, ln[l], hpx, 0.2f * s) <= width); }
            if (len != (int)strlen(h)) { printf("help cut at %dx%d: %s: %d of %d\n", sz[z][0], sz[z][1], k_rows[i].key, len, (int)strlen(h)); failed_help = 1; }
        }
        assert(!failed_help);
    }
    {   /* ray_tracing: Off / Path tracing / Hybrid, labeled Experimental, glyphs in embedded font subsets, requires restart */
        int rtr = row_of("ray_tracing");
        assert(rtr >= 0 && row_count(rtr) == 3 && k_rows[rtr].apply == A_RESTART && k_rows[rtr].page == PG_GRAPHICS);
        assert(strstr(k_rows[rtr].label, "Experimental") != NULL);
        for (const char *c = k_rows[rtr].label; *c; ) { int cp = utf8(&c); assert(cp == ' ' || stbtt_FindGlyphIndex(&g_f_uib, cp)); }
        for (int k = 0; k < row_count(rtr); k++)
            for (const char *c = k_rows[rtr].name[k]; *c; ) { int cp = utf8(&c); assert(cp == ' ' || stbtt_FindGlyphIndex(&g_f_uib, cp)); }
        for (const char *c = k_rows[rtr].help; *c; ) { int cp = utf8(&c); assert(cp == ' ' || stbtt_FindGlyphIndex(&g_f_ui, cp)); }
        assert(g_cur[rtr] == 0 && !gfx_options()->ray_tracing && !row_restart(rtr));
        change(rtr, 1, 0);
        assert(!strcmp(k_rows[rtr].val[g_cur[rtr]], "path_tracing") && row_restart(rtr));
        assert(gfx_ini_get("ray_tracing", buf, sizeof buf) && !strcmp(buf, "path_tracing"));
        change(rtr, 1, 0);
        assert(!strcmp(k_rows[rtr].val[g_cur[rtr]], "hybrid") && row_restart(rtr));
        assert(gfx_ini_get("ray_tracing", buf, sizeof buf) && !strcmp(buf, "hybrid"));
        set_value(rtr, 0);
        assert(!strcmp(k_rows[rtr].val[g_cur[rtr]], "off") && !row_restart(rtr));
        assert(gfx_ini_get("ray_tracing", buf, sizeof buf) && !strcmp(buf, "off"));
    }
    {   /* hud_upscale: off / 2x / 4x, applies live, glyphs in embedded font subsets */
        int hur = row_of("hud_upscale");
        assert(hur >= 0 && row_count(hur) == 3 && k_rows[hur].apply == A_LIVE && k_rows[hur].page == PG_GRAPHICS);
        for (const char *c = k_rows[hur].label; *c; ) { int cp = utf8(&c); assert(cp == ' ' || stbtt_FindGlyphIndex(&g_f_uib, cp)); }
        for (int k = 0; k < row_count(hur); k++)
            for (const char *c = k_rows[hur].name[k]; *c; ) { int cp = utf8(&c); assert(cp == ' ' || stbtt_FindGlyphIndex(&g_f_uib, cp)); }
        for (const char *c = k_rows[hur].help; *c; ) { int cp = utf8(&c); assert(cp == ' ' || stbtt_FindGlyphIndex(&g_f_ui, cp)); }
        assert(gfx_options()->hud_upscale == 0 && !strcmp(k_rows[hur].val[g_cur[hur]], "off") && !row_restart(hur));
        change(hur, 1, 0); assert(gfx_options()->hud_upscale == 2 && !row_restart(hur) && gfx_ini_get("hud_upscale", buf, sizeof buf) && !strcmp(buf, "2x"));
        change(hur, 1, 0); assert(gfx_options()->hud_upscale == 4 && !row_restart(hur) && gfx_ini_get("hud_upscale", buf, sizeof buf) && !strcmp(buf, "4x"));
        assert(gfx_option_set("hud_upscale", "bogus") && gfx_options()->hud_upscale == 0);
        set_value(hur, 0); assert(gfx_options()->hud_upscale == 0 && gfx_ini_get("hud_upscale", buf, sizeof buf) && !strcmp(buf, "off"));
    }
    {   /* the tabs: L / R go round, a click chooses one; every row is on a page; a page with more rows than fit scrolls, its bar takes a click and a drag */
        for (int i = 0; i < NROW; i++) assert(k_rows[i].page >= PG_ALL && k_rows[i].page <= PG_PAD);
        AcquireSRWLockExclusive(&g_lock); page_go(); g_ver++; ReleaseSRWLockExclusive(&g_lock);
        assert(g_page == PG_DISPLAY && g_sel == 0);
        press(1 << 7); assert(g_page == PG_GRAPHICS && row_on(g_sel) && k_rows[g_sel].page == PG_GRAPHICS);
        press(1 << 6); press(1 << 6); assert(g_page == PG_MP);      /* no mods with switches: no Mods tab */
        press(1 << 7); assert(g_page == PG_DISPLAY);
        int r[4]; unsigned gen;
        assert(pcmenu_panel_size(1280, 720, r, &gen));
        click_at((g_tab_x[PG_CONTROLS][0] + g_tab_x[PG_CONTROLS][1]) / 2, (g_tab_y[0] + g_tab_y[1]) / 2); assert(g_page == PG_CONTROLS);
        assert(g_tab_x[PG_MP][1] < 1280 && !g_tab_x[PG_MODS][1]);
        AcquireSRWLockExclusive(&g_lock); page_switch(PG_KB, -1); g_ver++; ReleaseSRWLockExclusive(&g_lock);
        assert(pcmenu_panel_size(1280, 720, r, &gen) && g_sb_r[2] > 0);
        int rowh = g_row_h, top = g_sb_r[1];
        click_at(g_sb_r[0] + 4, g_sb_r[1] + g_sb_r[3] - 2); assert(k_rows[g_sel].apply == A_KB_RESET && g_scroll > 0);
        g_mx = g_sb_r[0] + 4; g_my = g_sb_r[1] + g_sb_r[3] / 2; g_mdown = 1; Sleep(60); g_my = top + 1; Sleep(60); g_mdown = 0; Sleep(40); g_mx = g_my = -1; Sleep(40);
        assert(!strcmp(k_rows[g_sel].key, "mouse_camera") && g_scroll == 0);
        AcquireSRWLockExclusive(&g_lock); page_go(); g_ver++; ReleaseSRWLockExclusive(&g_lock);
        assert(pcmenu_panel_size(1280, 720, r, &gen) && g_row_h == rowh);      /* one row size on every page */
    }
    {   /* the Mods tab: there while a mod has switches; a row a mod by its folder's name; a change that did not take shows why */
        int m0 = row_of("mod_0"), m2 = row_of("mod_2"), r[4]; unsigned gen;
        assert(m0 >= 0 && !g_shown[m0]);
        AcquireSRWLockExclusive(&g_lock); g_mod_n = 3; g_mod_on[1] = 1; mods_show(); page_go(); g_ver++; ReleaseSRWLockExclusive(&g_lock);
        press(1 << 6); assert(g_page == PG_MODS && g_sel == m0 && !strcmp(row_label(m0), "Infinite-Jump") && !strcmp(val_name(m0 + 1), "On") && !row_on(m0 + 3));
        assert(pcmenu_panel_size(1280, 720, r, &gen) && g_tab_x[PG_MODS][1] < 1280);
        panel(dir, "pcmenu_mods_1280x720", 1280, 720);
        change(m0, 1, 0); assert(g_mod_on[0] && !strcmp(val_name(m0), "On") && !g_status[0]);
        change(m2, 1, 0); assert(!strcmp(val_name(m2), "Off") && strstr(g_status, "blocks are off"));
        g_mod_fail = 1; change(m0, -1, 0); assert(!strcmp(val_name(m0), "On") && strstr(g_status, "not written") == NULL && strstr(g_status, "could not be written")); g_mod_fail = 0;
        AcquireSRWLockExclusive(&g_lock); g_mod_n = 0; mods_show(); page_go(); g_ver++; ReleaseSRWLockExclusive(&g_lock);
        assert(!row_on(m0));
    }
    {   /* the Multiplayer tab: the two options go to the file and to mp_net.c, the other rows act and say what came of it */
        int mp = row_of("multiplayer"), pr = row_of("steam_lobby_privacy"), st = row_of("mp_status"), in = row_of("mp_invite"), cp = row_of("mp_copy"), jn = row_of("mp_join"), lv = row_of("mp_leave");
        AcquireSRWLockExclusive(&g_lock); page_switch(PG_MP, -1); g_ver++; ReleaseSRWLockExclusive(&g_lock);
        assert(g_sel == st && !strcmp(val_name(st), g_mp_st) && activate(st, 1) && !strcmp(val_name(mp), "Off") && !g_mp_applied);
        change(mp, 1, 0); assert(g_mp_applied == 1 && gfx_options()->multiplayer == 1);
        change(pr, 1, 0); assert(g_mp_applied == 2 && gfx_options()->steam_lobby_privacy == 1 && !row_restart(pr));
        assert(activate(in, 1) && strstr(g_status, "first") && activate(cp, 1) && strstr(g_status, "nothing to copy") && !g_clip[0]);
        strcpy(g_mp_code, "AG-TEST1234");
        assert(activate(in, 1) && strstr(g_status, "open") && activate(cp, 1) && !strcmp(g_clip, "AG-TEST1234") && activate(jn, 1) && !strcmp(g_status, "Lobby queued"));
        strcpy(g_clip, "hello"); assert(activate(jn, 1) && !strcmp(g_status, "Invalid lobby code"));
        assert(activate(lv, 1) && g_mp_left == 1);
        panel(dir, "pcmenu_mp_1280x720", 1280, 720);
        unsigned v = g_ver; strcpy(g_mp_st, "Steam host (2/4)"); Sleep(60); assert(g_ver != v);      /* somebody joined while the panel is open */
        change(mp, 1, 0); assert(gfx_options()->multiplayer == 2); set_value(mp, 0); set_value(pr, 0); assert(!gfx_options()->multiplayer && !gfx_options()->steam_lobby_privacy);
        assert(!gfx_options()->steam_appid && !gfx_options()->lan_port && !gfx_options()->lan_host[0]);      /* auto, auto, none */
        AcquireSRWLockExclusive(&g_lock); page_go(); g_ver++; ReleaseSRWLockExclusive(&g_lock);
    }
    /* Quit to desktop (issues 212, 277): the first press asks, a move away forgets it, the second press quits; left / right do nothing */
    int quit = row_of("quit");
    assert(quit >= 0 && row_on(quit) && !strcmp(val_name(quit), "Quit"));
    change(quit, 1, 0); change(quit, -1, 0); assert(!g_quits && !g_quit_ask && !row_restart(quit));
    assert(activate(quit, 1) && !g_quits && !strcmp(val_name(quit), "Press again to quit"));
    AcquireSRWLockExclusive(&g_lock); page_go(); ReleaseSRWLockExclusive(&g_lock);
    assert(!g_quit_ask && activate(quit, 1) && !g_quits && activate(quit, 1) && g_quits == 1);
    g_sel = quit; g_ver++;
    panel(dir, "quit_1280x720", 1280, 720);
    AcquireSRWLockExclusive(&g_lock); page_go(); g_ver++; ReleaseSRWLockExclusive(&g_lock);
    /* Keyboard & Mouse and Controller Buttons remapping pages */
    {
        int kb_page = row_of("kb_controls"), pad_page = row_of("pad_controls");
        assert(kb_page >= 0 && pad_page >= 0);
        to_row(kb_page); assert(row_on(pad_page));
        panel(dir, "pcmenu_controls_1280x720", 1280, 720);
        assert(activate(kb_page, 1) && g_page == PG_KB && g_tab_sel == kb_page);
        {   /* the pads' rows (controllers.ini); a value of the file that is none of the row's is shown, the next one that way chosen */
            int dz = row_of("deadzone"), ix = row_of("invert_camera_x"), iy = row_of("invert_camera_y"), ru = row_of("rumble_strength"), hd = row_of("hd_rumble"), ma = row_of("mash_assist"), xb = row_of("xbox_buttons"), ms = row_of("mouse_spin");
            assert(k_rows[dz].page == PG_CONTROLS && k_rows[ma].page == PG_CONTROLS && k_rows[ms].page == PG_KB);
            assert(!strcmp(val_name(dz), "0.12")); change(dz, 1, 0); assert(!strcmp(g_dead, "0.15") && !strcmp(val_name(dz), "15 %"));
            change(ix, 1, 0); change(iy, 1, 0); assert(!strcmp(g_invx, "on") && !strcmp(g_invy, "on"));
            assert(!strcmp(val_name(ru), "100 %")); change(ru, 1, 0); assert(!strcmp(g_rstr, "1.00")); set_value(ru, 0); assert(!strcmp(g_rstr, "0.00") && !strcmp(val_name(ru), "Off"));
            change(hd, -1, 0); assert(!strcmp(g_hd, "off")); change(xb, 1, 0); assert(!strcmp(g_xbox, "coloured"));
            change(ma, 1, 0); assert(g_mash == 1 && !row_restart(ma)); change(ms, -1, 0); assert(!g_spin);
            for (int i = 0; i < NROW; i++) if (k_rows[i].apply == A_PADKEY) assert(find_val(i, k_rows[i].dflt) >= 0 && !strcmp(k_pad_keys[pad_key(k_rows[i].key)].key, k_rows[i].key));
            g_kb_default_now = 0; assert(!strcmp(val_name(kb_page), "Custom")); g_kb_default_now = 1; assert(!strcmp(val_name(kb_page), "Configure"));
        }
        int kb_l = row_of("kb_l"), kb_zl = row_of("kb_zl"), kb_rst = row_of("kb_reset"), mcam = row_of("mouse_camera");
        assert(kb_l >= 0 && kb_zl >= 0 && kb_rst >= 0 && mcam >= 0);
        assert(g_cur[mcam] == 2); change(mcam, -1, 0); assert(!strcmp(g_mcam, "stick") && g_cur[mcam] == 1);      /* off, right stick, on (Witch Time #405) */
        change(mcam, -1, 0); assert(!strcmp(g_mcam, "off"));
        /* capture mode on L, unbind, reset */
        assert(activate(kb_l, 1) && g_cap == kb_l && !strcmp(val_name(kb_l), "Press a key..."));
        g_sel = kb_l; ensure_visible(); g_ver++;
        panel(dir, "pcmenu_kb_1280x720", 1280, 720);
        g_cap = -1;
        assert(nnpad_kb_bind_key(k_rows[kb_l].slot, 'Q', 1) && !strcmp(val_name(kb_l), "Q") && !strcmp(val_name(kb_zl), "Mouse4"));
        assert(unbind_row(kb_l) && !strcmp(val_name(kb_l), "Unbound"));
        {   /* right chooses the second key: bound and unbound alone; a click chooses the key under it; the wheel moves through the rows */
            int slot = k_rows[kb_zl].slot;
            to_row(kb_zl); g_kb_stub[slot] = 'Q';
            press(1 << 14); assert(g_kb_col == 1 && !strcmp(val_name(kb_zl), "Q"));
            press(1); assert(g_cap == kb_zl); Sleep(60); g_scan_vk = 'Z'; Sleep(60); g_scan_vk = 0; Sleep(80);
            assert(g_cap < 0 && g_kb_stub[slot] == ('Q' | 'Z' << 8));
            int r[4]; unsigned gen; assert(pcmenu_panel_size(1280, 720, r, &gen));
            panel(dir, "pcmenu_kb_slots_1280x720", 1280, 720);
            assert(unbind_row(kb_zl) && g_kb_stub[slot] == 'Q');
            press(1 << 12); assert(g_kb_col == 0);
            click_at(g_val_x1[kb_zl] - 30, g_row_y[kb_zl] + g_row_h / 2); assert(g_cap == kb_zl && g_kb_col == 1);
            Sleep(60); g_cap = -1;
            g_wheel = -2; Sleep(80); assert(g_sel == kb_zl + 2); g_wheel = 100; Sleep(80); assert(!strcmp(k_rows[g_sel].key, "mouse_camera"));
            g_kb_col = 0; unbind_row(kb_l);
        }
        assert(activate(kb_rst, 1) && g_reset_ask == 1 && !strcmp(val_name(kb_rst), "Press again to reset"));
        assert(activate(kb_rst, 1) && !g_reset_ask && !strcmp(val_name(kb_l), "R") && !strcmp(g_mcam, "on") && g_cur[row_of("mouse_spin")] == 1);
        /* scroll down to the bottom of the page */
        g_sel = kb_rst; ensure_visible(); assert(g_scroll > 0);
        /* back to the tab it came from, then Controller Buttons */
        press(1 << 1); assert(g_page == PG_CONTROLS && g_sel == kb_page && !g_close_at);
        assert(activate(pad_page, 1) && g_page == PG_PAD);
        int pad_l = row_of("pad_l"), pad_zl = row_of("pad_zl"), pad_rst = row_of("pad_reset");
        assert(pad_l >= 0 && pad_zl >= 0 && pad_rst >= 0);
        /* swap L and ZL via set_value (k = phys + 1) */
        set_value(pad_l, 8 + 1);
        assert(nnpad_pad_bind_mask(6) == (1u << 8) && nnpad_pad_bind_mask(8) == (1u << 6));
        assert(unbind_row(pad_l) && !strcmp(val_name(pad_l), "Unbound"));
        g_sel = pad_l; ensure_visible(); g_ver++;
        panel(dir, "pcmenu_pad_1280x720", 1280, 720);
        assert(activate(pad_rst, 1) && activate(pad_rst, 1) && nnpad_pad_bind_mask(6) == (1u << 6) && nnpad_pad_bind_mask(8) == (1u << 8));
        AcquireSRWLockExclusive(&g_lock); page_go(); g_ver++; ReleaseSRWLockExclusive(&g_lock);
    }
    /* closing: every player reads an idle pad until that player has let go (player 2 = a keyboard holding Esc = Plus) */
    InterlockedExchange(&g_open, 0); Sleep(200);           /* the menu's thread ends: what it does at a close */
    assert(g_release == 0xff && !g_guest_frozen && (g_work & 4) && !row_restart(rs));
    pcmenu_take_work();
    assert(pcmenu_gate(1, 1u << 10) == 1);                 /* player 2 still holds Plus: not given */
    assert(pcmenu_gate(0, 0) == 0);                        /* player 1 let go: its input is back at once */
    assert(pcmenu_gate(1, 1u << 10) == 1);                 /* player 1's release does not free player 2 */
    assert(pcmenu_gate(1, 0) == 0 && pcmenu_gate(1, 1u << 10) == 0);      /* let go, then a new press reaches the game */
    assert(pcmenu_gate(0, 1u << 0) == 0);
    {   /* debug list overlay (kind 2, used by nvn_vk_rt.c F7 light editor) */
        static const char *const rows[] = {"1 point  0.0 1.0 2.0   colour 2.00 1.70 1.30   reach 10"};
        int r[4]; unsigned gen = 0;
        pcmenu_debug_list("Light editor: room1", rows, 1, 0, "F7 save");
        assert(pcmenu_kind() == 2 && pcmenu_visible() && pcmenu_panel_size(1280, 720, r, &gen) && r[2] > 0 && r[3] > 0);
        pcmenu_debug_list("", NULL, -1, 0, NULL);
        assert(pcmenu_kind() == 0 && !pcmenu_visible());
        pcmenu_take_work(); g_posts = 0;
        pcmenu_debug_list("Light editor", rows, 1, 0, NULL); assert(g_posts == 1);      /* a job each call, one at a time: a game that presents nothing still shows the list */
        pcmenu_debug_list("Light editor", rows, 1, 0, NULL); assert(g_posts == 1);
        pcmenu_debug_list("", NULL, -1, 0, NULL); assert(g_posts == 1);
        pcmenu_take_work();
    }
    {   /* the performance overlay (kind 2): opaque at the top right, a new text drawn over an old buffer, the debug list in its place while it is on */
        int ov = row_of("frame_time_overlay"), r[4], r2[4]; unsigned g1 = 0, g2 = 0, g3 = 0;
        assert(ov >= 0 && k_rows[ov].page == PG_GENERAL && !g_open);
        pcmenu_perf(60, 16.67, 0); assert(!pcmenu_kind());      /* off: nothing */
        change(ov, 1, 0); assert(gfx_options()->overlay && !row_restart(ov) && pcmenu_kind() == 2);
        assert(pcmenu_panel_size(1280, 720, r, &g1) == 2 && r[0] > 640 && r[0] + r[2] <= 1280 && r[1] > 0 && r[3] > 0);
        memset(g_px, 0xAA, (size_t)g_pw * g_ph * 4);
        pcmenu_perf(59, 16.95, 0);
        assert(pcmenu_panel_size(1280, 720, r2, &g2) == 2 && g2 != g1);
        uint8_t *px = malloc((size_t)r2[2] * r2[3] * 4); int bright = 0;
        pcmenu_panel_read(px, r2[2], r2[3]);
        for (int i = 0; i < r2[2] * r2[3]; i++) { assert(px[i * 4 + 3] == 255 && !(px[i * 4] == 0xAA && px[i * 4 + 1] == 0xAA)); bright += px[i * 4 + 2] > 180; }
        assert(bright > 20 && px[0] == C_PANEL.b && px[1] == C_PANEL.g && px[2] == C_PANEL.r);
        free(px);
        assert(pcmenu_panel_size(1920, 1080, r2, &g3) == 2 && g3 != g2 && r2[0] > r[0] && r2[0] + r2[2] <= 1920);
        pcmenu_perf(59, 16.67, 60); assert(!strcmp(g_perf, "119(59) fps  16.7 ms"));      /* frame generation: on screen (the game's own) */
        static const char *const one[] = {"row"};
        pcmenu_debug_list("List", one, 1, 0, NULL); assert(pcmenu_panel_size(1280, 720, r2, &g3) == 2 && r2[0] < 100);
        pcmenu_debug_list("", NULL, -1, 0, NULL); assert(pcmenu_panel_size(1280, 720, r2, &g3) == 2 && r2[0] > 640);
        /* a note (F6 in nvn_vk_rt.c): beside the overlay, or alone; gone when its time is up */
        pcmenu_note("ray tracing: occlusion shadows bounce light reflections");
        int w0 = r2[2]; assert(pcmenu_panel_size(1280, 720, r2, &g3) == 2 && r2[2] > w0 && r2[0] > 0 && r2[0] + r2[2] <= 1280);
        change(ov, -1, 0); assert(!gfx_options()->overlay && pcmenu_kind() == 2 && pcmenu_panel_size(1280, 720, r2, &g3) == 2);
        g_note_until = 0; assert(!pcmenu_kind() && !pcmenu_panel_size(1280, 720, r2, &g3));
    }
    {   /* the internal resolution's value has the height rendered, in the mode the game runs in; Console mode is for the next start */
        GfxOptions *go = (GfxOptions *)gfx_options(); int cm = row_of("console_mode"), was = g_cur[rs];
        g_cur[rs] = find_val(rs, "0.75");
        assert(!go->handheld && !strcmp(val_name(rs), "0.75 \xC3\x97 (810p)")); go->handheld = 1; assert(!strcmp(val_name(rs), "0.75 \xC3\x97 (540p)")); go->handheld = 0;
        g_cur[rs] = was;
        assert(g_shown[cm] && k_rows[cm].page == PG_GRAPHICS); change(cm, 1, 0); assert(row_restart(cm) && !go->handheld); change(cm, -1, 0); assert(!row_restart(cm));
    }
    {   /* Model detail and Effects: live, through the game library's variables */
        int ml = row_of("model_lod"), ef = row_of("effects"); char ev[32];
        change(ml, 1, 0); assert(gfx_options()->model_lod_high && game_model_lod == 2 && !row_restart(ml) && !strcmp(getenv("AG_MODEL_LOD"), "highest"));
        change(ml, -1, 0); assert(!gfx_options()->model_lod_high && game_model_lod == 1);
        change(ef, 1, 0); assert(gfx_options()->effects_reduced && game_effects == 2 && !row_restart(ef) && !strcmp(getenv("AG_EFFECTS"), "reduced"));
        assert(gfx_ini_get("effects", ev, sizeof ev) && !strcmp(ev, "reduced"));
        change(ef, -1, 0); assert(!gfx_options()->effects_reduced && game_effects == 1);
    }
    {   /* shadow_scale: 1 x / 2 x / 4 x, applies when the panel closes */
        int shr = row_of("shadow_scale"), was = g_open;
        g_open = 1;
        assert(shr >= 0 && row_count(shr) == 3 && g_shown[shr] && k_rows[shr].apply == A_SCALE && gfx_options()->shadow_scale == 1.0f);
        change(shr, 1, 0); assert(gfx_options()->shadow_scale == 2.0f && !strcmp(val_name(shr), "2 \xC3\x97"));
        change(shr, 1, 0); assert(gfx_options()->shadow_scale == 4.0f);
        assert(gfx_option_set("shadow_scale", "9") && gfx_options()->shadow_scale == 4.0f && gfx_option_set("shadow_scale", "nan") && gfx_options()->shadow_scale == 1.0f);
        set_value(shr, 0); assert(gfx_options()->shadow_scale == 1.0f);
        g_open = was;
    }
    {   /* ambient_occlusion, its strength and radius: live */
        int on = row_of("ambient_occlusion"), st = row_of("ambient_occlusion_strength"), ra = row_of("ambient_occlusion_radius"); char v[32];
        assert(on >= 0 && g_shown[on] && row_count(on) == 2 && gfx_options()->ambient_occlusion == 0);
        change(on, 1, 0); assert(gfx_options()->ambient_occlusion == 1 && !row_restart(on) && gfx_ini_get("ambient_occlusion", v, sizeof v) && !strcmp(v, "on"));
        set_value(on, 0); assert(gfx_options()->ambient_occlusion == 0);
        assert(st >= 0 && g_shown[st] && row_count(st) == 20 && gfx_options()->ao_strength == 0.2f && !strcmp(k_rows[st].val[g_cur[st]], "20"));
        assert(ra >= 0 && g_shown[ra] && row_count(ra) == 13 && gfx_options()->ao_radius == 0.25f && !strcmp(k_rows[ra].val[g_cur[ra]], "0.25"));
        change(st, 1, 0); assert(gfx_options()->ao_strength == 0.25f && !row_restart(st));      /* steps of 5 % (Moon River #90) */
        set_value(st, 0); assert(gfx_options()->ao_strength == 0.05f && gfx_ini_get("ambient_occlusion_strength", v, sizeof v) && !strcmp(v, "5"));
        set_value(ra, 6); assert(gfx_options()->ao_radius == 0.5f && !row_restart(ra));
        set_value(ra, 0); assert(gfx_options()->ao_radius == 0.1f && gfx_ini_get("ambient_occlusion_radius", v, sizeof v) && !strcmp(v, "0.1"));
        assert(gfx_option_set("ambient_occlusion_strength", "nan") && gfx_options()->ao_strength == 0.0f && gfx_option_set("ambient_occlusion_radius", "nan") && gfx_options()->ao_radius == 0.1f);
        set_value(st, 3); set_value(ra, 3); assert(gfx_options()->ao_strength == 0.2f && gfx_options()->ao_radius == 0.25f);
    }
    {   /* audio_output (next start) and volume (live, 0 .. 200 %) */
        int ao = row_of("audio_output"), vo = row_of("volume");
        assert(!gfx_options()->surround && gfx_options()->volume == 1.0f);
        assert(gfx_option_set("volume", "150") && gfx_options()->volume == 1.5f && gfx_option_set("volume", "999") && gfx_options()->volume == 2.0f);
        assert(gfx_option_set("volume", "100") && gfx_options()->volume == 1.0f);
        assert(ao >= 0 && row_count(ao) == 2 && k_rows[ao].apply == A_RESTART && vo >= 0 && row_count(vo) == 9 && k_rows[vo].apply == A_LIVE);
        change(ao, 1, 0); assert(row_restart(ao) && !gfx_options()->surround);
        change(ao, -1, 0); assert(!row_restart(ao));
        change(vo, 1, 0); assert(gfx_options()->volume == 1.25f && !row_restart(vo));
        change(vo, -1, 0); assert(gfx_options()->volume == 1.0f);
    }
    {   /* graphics.ini saved by another program: taken over at the second look, with what the rows set off */
        int st = row_of("ambient_occlusion_strength"), ao = row_of("audio_output"), cf = row_of("cutscene_fps"), vr = row_of("vsync"), va = g_vsync_applied, was = g_open;
        char *before = slurp(ini), *e = malloc(strlen(before) + 200);
        struct timespec ts[2] = {{0, UTIME_OMIT}, {2000000000, 0}};      /* (a write time of its own, whatever the clock's step) */
        g_open = 0; g_work = 0;
        ini_poll(); ini_poll(); assert(g_vsync_applied == va);      /* the panel's own writes are none */
        sprintf(e, "%s\nambient_occlusion_strength = 17\naudio_output = surround\ncutscene_fps = 60\nvsync = on\nresolution_scale = 1.2\n", before);
        spit(ini, e); utimensat(AT_FDCWD, ini, ts, 0);
        ini_poll(); assert(gfx_options()->ao_strength != 0.17f);
        ini_poll(); assert(gfx_options()->ao_strength == 0.17f && g_cur[st] < 0 && !strcmp(val_name(st), "17") && !row_restart(st));
        assert(row_restart(ao) && !gfx_options()->surround);      /* the next start's */
        assert(gfx_options()->cutscene_fps == 60 && game_cutscene_fps == 60 && !strcmp(val_name(cf), "60 fps"));
        assert(gfx_options()->present == 1 && g_vsync_applied == va + 1 && !strcmp(k_rows[vr].val[g_cur[vr]], "on") && (g_work & 6) == 6);
        assert(!strcmp(slurp(ini), e));                    /* read, never written */
        spit(ini, ""); ts[1].tv_sec++; utimensat(AT_FDCWD, ini, ts, 0);
        ini_poll(); ini_poll(); assert(gfx_options()->ao_strength == 0.17f);      /* an editor's empty moment */
        remove(ini); ini_poll(); ini_poll(); assert(gfx_options()->ao_strength == 0.17f && access(ini, F_OK));
        spit(ini, e); ts[1].tv_sec++; utimensat(AT_FDCWD, ini, ts, 0);      /* another save, then a change here before it is seen: both count */
        assert(gfx_option_set("volume", "100")); set_value(st, 0); ini_poll(); ini_poll(); assert(gfx_options()->ao_strength == (float)atof(k_rows[st].val[0]) / 100.0f);
        spit(ini, before); ts[1].tv_sec++; utimensat(AT_FDCWD, ini, ts, 0);
        ini_poll(); ini_poll(); assert(!row_restart(ao) && gfx_options()->ao_strength == 0.2f);
        g_open = was; g_work = 0; free(e);
    }
    {   /* language: the game's own list, saved for the next start */
        int lr = row_of("language"); char lv[32];
        assert(lr >= 0 && k_rows[lr].page == PG_GENERAL && row_count(lr) == 11 && g_cur[lr] == 0 && !strcmp(val_name(lr), "Auto"));
        change(lr, 1, 0); assert(gfx_ini_get("language", lv, sizeof lv) && !strcmp(lv, "en-US") && row_restart(lr) && !gfx_options()->language[0]);
        change(lr, 1, 0); assert(gfx_ini_get("language", lv, sizeof lv) && !strcmp(lv, "fr") && !strcmp(val_name(lr), "French"));
        set_value(lr, 0); assert(!row_restart(lr));
    }
    {   /* aspect_ratio (next start) and hud_area (live): the HUD area is locked while the game runs at 16:9 and stays at it */
        assert(g_shown[ar] && g_shown[ha]);
        set_value(ar, 0); set_value(ar, 1); assert(row_restart(ar) && g_lock_why[ha] == 0);      /* it runs at 21:9 (RECOMPS_ASPECT) */
        set_value(ar, 0); assert(g_lock_why[ha] == 0);
        set_value(ha, 1); assert(gfx_options()->hud_centre == 1 && !strcmp(getenv("RECOMPS_HUD_CENTRE"), "1") && !row_restart(ha));
        set_value(ha, 0); assert(gfx_options()->hud_centre == 0 && !strcmp(getenv("RECOMPS_HUD_CENTRE"), "0"));
        unsetenv("RECOMPS_ASPECT");
        set_value(ar, 3); assert(row_restart(ar) && !getenv("RECOMPS_ASPECT") && g_lock_why[ha] == 0);      /* for the next start only */
        set_value(ar, 0); assert(g_lock_why[ha] == 4);
        set_value(ha, 1); assert(gfx_options()->hud_centre == 0);
        g_cur[ar] = -1; snprintf(g_raw[ar], sizeof g_raw[ar], "4:3"); assert(!hud_locked(ar));
        snprintf(g_raw[ar], sizeof g_raw[ar], "1.7778"); assert(hud_locked(ar));
        snprintf(g_raw[ar], sizeof g_raw[ar], "wide"); assert(hud_locked(ar));
        g_cur[ar] = 0; g_raw[ar][0] = 0;
    }
    {   /* the graphics preset: sets its rows, locks none, Custom when they match none, and is a preset again once they do */
        int gp = row_of("graphics_preset"), db = row_of("deband"), ml = row_of("model_lod"), hu = row_of("hud_upscale"), sh = row_of("shadow_scale"), on = row_of("ambient_occlusion"), was = g_open; char v[32];
        assert(gp >= 0 && g_shown[gp] && k_rows[gp].page == PG_GRAPHICS);
        for (int m = 0; m < NPRESET; m++) {                /* every value is one of its row's; Medium is the default */
            int j = preset_row(m); assert(j >= 0);
            for (int k = 0; k < 4; k++) assert(find_val(j, k_presets[m].val[k]) >= 0);
            assert(find_val(j, k_presets[m].val[1]) == find_val(j, k_rows[j].dflt));
        }
        g_open = 1;
        set_value(gp, 1); assert(!strcmp(val_name(gp), "Medium") && gfx_options()->scale == 1.0f && !gfx_options()->no_deband);
        change(gp, 1, 0); assert(!strcmp(val_name(gp), "High") && gfx_options()->scale == 1.6f && gfx_options()->shadow_scale == 2.0f && gfx_options()->hud_upscale == 2 && gfx_options()->ambient_occlusion && gfx_options()->model_lod_high && game_model_lod == 2);
        assert(row_restart(gp) && gfx_ini_get("model_lod", v, sizeof v) && !strcmp(v, "highest") && !gfx_ini_get("graphics_preset", v, sizeof v));
        for (int m = 0; m < NPRESET; m++) assert(!g_lock_why[preset_row(m)]);
        change(gp, 1, 0); assert(!strcmp(val_name(gp), "Ultra") && !strcmp(val_name(hu), "4\xC3\x97") && !strcmp(val_name(sh), "4 \xC3\x97"));
        change(db, 1, 0); assert(g_cur[gp] < 0 && !strcmp(val_name(gp), "Custom"));
        change(db, -1, 0); assert(!strcmp(val_name(gp), "Ultra"));
        g_lock_why[db] = 1; set_value(gp, 0); assert(!strcmp(val_name(gp), "Custom") && !gfx_options()->no_deband && gfx_options()->scale == 0.5f);      /* a row an environment variable sets stays */
        g_lock_why[db] = 0; set_value(gp, 0); assert(!strcmp(val_name(gp), "Low") && gfx_options()->no_deband);
        g_shown[ml] = g_shown[on] = 0; g_cur[ml] = 1; preset_sync(); assert(!strcmp(val_name(gp), "Low"));      /* a row the game does not have does not count */
        g_cur[ml] = 0; g_shown[ml] = g_shown[on] = 1;
        g_sel = gp; g_page = PG_GRAPHICS; g_ver++;
        panel(dir, "pcmenu_preset_1280x720", 1280, 720);
        set_value(gp, 1); assert(!strcmp(val_name(gp), "Medium"));
        g_open = was;
    }
    /* a new version over a player's file: its comments and keys, the player's values and keys, the old file kept */
    char old[320], bak[330];
    snprintf(old, sizeof old, "%s/graphics_old.ini", dir); snprintf(bak, sizeof bak, "%s.bak", old);
    const char *player = "; my note\r\n;   The small \"PC SETTINGS  F1 L3 + R3\" note\r\nvsync = off\r\nVSYNC = on\r\nmystery = 7\r\nwindow=borderless\r\nanisotropic_filtering = 8";
    remove(old);
    assert(gfx_ini_refresh(old) == 0);                     /* no file: nothing to do */
    spit(old, player);
    assert(gfx_ini_refresh(old) == 1);
    s = slurp(old);
    assert(!strstr(s, "L3 + R3") && !strstr(s, "my note"));
    assert(strstr(s, "\r\nvsync = on\r\n") && strstr(s, "\r\nwindow = borderless\r\n") && strstr(s, "\r\nanisotropic_filtering = 8\r\n"));      /* the last line with a key won */
    assert(strstr(s, "\r\nhdr = auto\r\n") && strstr(s, "\r\n\r\nmystery = 7\r\n") && !strcmp(slurp(bak), player));
    assert(gfx_ini_refresh(old) == 0 && !strcmp(slurp(old), s));      /* once */
    spit(old, "; my note\r\n"); { FILE *f = fopen(old, "ab"); fputs(s, f); fclose(f); }
    assert(gfx_ini_refresh(old) == 0 && strstr(slurp(old), "my note"));      /* the player's comment stays while the defaults stand */
    /* the old profile key goes; low becomes the Low preset (the stand-in's rows: gfx_options.c is built with game_options.h as it is) */
    spit(old, "profile = low\nresolution_scale = 2.0\ndeband = on\nshadow_scale = 2\nray_tracing = hybrid\nvsync = off\n");
    assert(gfx_ini_refresh(old) == 1);
    s = slurp(old);
    assert(!strstr(s, "profile") && strstr(s, "\nresolution_scale = 0.5\n") && strstr(s, "\ndeband = off\n") && strstr(s, "\nhud_upscale = off\n"));
    assert(strstr(s, "\nshadow_scale = 2\n") && strstr(s, "\nray_tracing = off\n") && strstr(s, "\nvsync = off\n") && gfx_ini_refresh(old) == 0);
    spit(old, "profile = custom\nresolution_scale = 2.0\n");
    assert(gfx_ini_refresh(old) == 1 && !strstr(slurp(old), "profile") && strstr(slurp(old), "\nresolution_scale = 2.0\n"));
    /* aspect = wide (Moon River up to v0.21.0) is aspect_ratio = auto now, unless that key says a shape */
    spit(old, "aspect = wide\n");
    assert(gfx_ini_refresh(old) == 1);
    s = slurp(old);
    assert(strstr(s, "\naspect = keep\n") && strstr(s, "\naspect_ratio = auto\n") && gfx_ini_refresh(old) == 0);
    spit(old, "aspect = wide\naspect_ratio = 21:9\n");
    assert(gfx_ini_refresh(old) == 1 && strstr(slurp(old), "\naspect_ratio = 21:9\n"));
    {   FILE *cf = fopen("config/graphics.ini", "rb");
        if (cf) {                                          /* the shipped file: LF, and nothing to do at a new install's first start */
            fclose(cf);
            s = slurp("config/graphics.ini");
            assert(!strstr(s, "\r\n"));
            spit(old, s);
            assert(gfx_ini_refresh(old) == 0);
            { char *d = strstr(s, "\nvsync = auto\n") + 1; memmove(d, d + 13, strlen(d + 13) + 1); }      /* a key gone: LF stays */
            spit(old, s);
            assert(gfx_ini_refresh(old) == 1 && !strstr(slurp(old), "\r\n") && strstr(slurp(old), "\nvsync = auto\n"));
            free(s);
        }
    }
    printf("pcmenu self-test: all checks passed\n");
    return 0;
}

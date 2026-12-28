/* nnpad_renhdrum.c: cross-platform DualSense and Switch Pro HD Rumble backend using dynamically loaded RenHDrum (v0.8.0+).
 *
 * Architecture & lock discipline:
 *   - Lock hierarchy is strictly acyclic: nnpad_sdl's g_cs (caller) -> g_lock -> slot->dsp_lock.
 *   - nnpad_renhdrum NEVER calls back into nnpad_sdl.
 *   - Real-time audio callback (ds_audio_cb) and Bluetooth worker (ds_bt_worker) acquire ONLY slot->dsp_lock
 *     and never touch SDL_Gamepad / SDL_Joystick handles; SDL_SendJoystickEffect, SDL_OpenAudioDeviceStream,
 *     and SDL_DestroyAudioStream run only on the caller (poll/init/shutdown) thread.
 *   - The Switch Pro worker (pro_worker) takes slot->dsp_lock, lets it go, then sends through SDL_SendJoystickEffect,
 *     as SDL's driver counts the packets and the gyro commands share them. It's joined before the pad is closed.
 *   - Silence watchdog thread acquires ONLY slot->dsp_lock (never SDL calls) to mute stuck vibrations after
 *     250 ms of silence when the game pauses or enters a loading screen.
 *   - On Windows, renhdrum.dll is loaded ONLY by full path beside the executable via LoadLibraryExW with
 *     LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32 (never bare DLL search).
 *   - Intensity scaling is applied in one place only (volume_percent in renhdrum_dualsense_dsp_create);
 *     samples are pushed raw/unscaled, and strength changes recreate only the DSP handle while keeping
 *     the USB audio stream open. */

#include "nnpad_renhdrum.h"
#if __has_include("game_hd_rumble.c")            /* the game's own backend behind the same functions (Witch Time: RenHDrum's bridge, for more pads) */
#include "game_hd_rumble.c"
#else
#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <objbase.h>
#include <mmdeviceapi.h>
#include <propsys.h>
#else
#include <dlfcn.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#endif

#include <SDL3/SDL.h>
#include "third_party/renhdrum.h"
#include "nnpad_renhdrum.h"

#define RH_MAX_SLOTS            8
#define RH_DS_CHUNK_FRAMES      256
#define RH_STALE_NS             250000000ULL   /* 250 ms silence watchdog */
#define RH_AUDIO_RETRY_NS       2000000000ULL  /* 2 s between USB audio discovery retries */
#define RH_AUDIO_CHECK_NS       5000000000ULL  /* 5 s check that USB audio device still exists */
#define RH_AUDIO_MAX_ATTEMPTS   10
#define RH_BT_FAILS_MAX         50
#define RH_BT_IDLE_TAIL_NS      2000000000ULL  /* 2 s silence tail for report 0x32 fallback */
#define RH_TRIG_STEP_NS         5000000ULL     /* 5 ms reactive trigger update cadence */

#define SONY_VID                0x054Cu
#define DUALSENSE_PID           0x0CE6u
#define DUALSENSE_EDGE_PID      0x0DF2u
#define NINTENDO_VID            0x057Eu
#define SWITCH_PRO_PID          0x2009u
#define RH_PRO_RESEND_NS        40000000ULL    /* a wired Switch Pro: a held vibration is sent again this often, as RenHDrum's own bridge does */

static int g_quiet = 0;
static void rh_say(const char *fmt, ...) {
    if (g_quiet) return;
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
}

static int str_icontains(const char *hay, const char *needle) {
    if (!hay || !needle || !*needle) return 0;
    size_t nlen = strlen(needle);
    for (const char *p = hay; *p; p++) {
        size_t i = 0;
        while (i < nlen && p[i] && tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) i++;
        if (i == nlen) return 1;
    }
    return 0;
}

static int str_ieq(const char *a, const char *b) {
    if (!a || !b) return 0;
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
        a++; b++;
    }
    return *a == *b;
}

/* ================================================================ Dynamic library loader */
typedef struct {
    int tried;
    int loaded;
    uint32_t ver;
#ifdef _WIN32
    HMODULE lib;
#else
    void *lib;
#endif
    uint32_t (*version)(void);
    void (*set_nx2_mode)(int32_t);
    int32_t (*device_classify)(uint16_t, uint16_t, RenHdcDeviceInfo *);

    RenHdcDualSenseDsp *(*ds_create)(int32_t, bool);
    void (*ds_destroy)(RenHdcDualSenseDsp *);
    int32_t (*ds_set_half_target)(RenHdcDualSenseDsp *, bool, float, float, float, float);
    int32_t (*ds_set_speaker)(RenHdcDualSenseDsp *, int32_t);
    int32_t (*ds_fill_f32)(RenHdcDualSenseDsp *, float *, size_t);
    int32_t (*ds_build_bt_report)(RenHdcDualSenseDsp *, uint8_t, uint8_t *);
    int32_t (*ds_build_bt36_report)(RenHdcDualSenseDsp *, const uint8_t *, uint8_t, uint8_t *);

    RenHdcTriTrigger *(*tri_create)(void);
    void (*tri_destroy)(RenHdcTriTrigger *);
    int32_t (*tri_update)(RenHdcTriTrigger *, uint32_t, uint8_t, float, float, float, float, bool, uint8_t *);
    void (*tri_note_action)(RenHdcTriTrigger *, uint32_t);

    RenHdcEngine *(*pro_create)(bool, bool);
    void (*pro_destroy)(RenHdcEngine *);
    int32_t (*pro_apply)(RenHdcEngine *, const RenHdcSettings *);
    int32_t (*pro_push)(RenHdcEngine *, int64_t, bool, float, float, float, float);
    int32_t (*pro_tick)(RenHdcEngine *, int64_t, uint8_t *);
    RenHdcStore *(*store_create)(void);
    void (*store_destroy)(RenHdcStore *);
    int32_t (*store_to_config)(const RenHdcStore *, RenHdcConfig *);
    int32_t (*settings_resolve)(const RenHdcConfig *, RenHdcSettings *);

    int32_t (*hd_speaker_block)(int32_t, uint8_t *);
    int32_t (*hd_trigger_block)(int32_t, const uint8_t *, uint8_t *);
} RhApi;

static RhApi g_rh;

static void rh_sym(void *dst, const char *name) {
    void *p = NULL;
#ifdef _WIN32
    FARPROC fp = g_rh.lib ? GetProcAddress(g_rh.lib, name) : NULL;
    memcpy(&p, &fp, sizeof(p));
#else
    p = g_rh.lib ? dlsym(g_rh.lib, name) : NULL;
#endif
    memcpy(dst, &p, sizeof(p));
}

static void rh_unload_lib(void) {
    if (g_rh.lib) {
#ifdef _WIN32
        FreeLibrary(g_rh.lib);
#else
        dlclose(g_rh.lib);
#endif
    }
    memset(&g_rh, 0, sizeof(g_rh));
}

static int rh_env_disabled(void) {
    const char *e = getenv("AG_RENHDRUM");
    return e && (strcmp(e, "0") == 0 || str_ieq(e, "off") || str_ieq(e, "false"));
}

#ifdef _WIN32
static HMODULE rh_open_win_path(const WCHAR *path) {
    if (!path || !path[0]) return NULL;
    return LoadLibraryExW(path, NULL, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
}

static int rh_open_lib(char *loaded_path, size_t cap) {
    loaded_path[0] = '\0';
    const char *env_lib = getenv("AG_RENHDRUM_LIB");
    if (env_lib && env_lib[0]) {
        WCHAR wpath[1024];
        if (MultiByteToWideChar(CP_UTF8, 0, env_lib, -1, wpath, 1024) > 0) {
            g_rh.lib = rh_open_win_path(wpath);
            if (g_rh.lib) { snprintf(loaded_path, cap, "%s", env_lib); return 1; }
        }
        return 0;
    }
    WCHAR exe[MAX_PATH];
    DWORD n = GetModuleFileNameW(NULL, exe, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return 0;
    WCHAR *sep = NULL;
    for (DWORD i = 0; i < n; i++) if (exe[i] == L'\\' || exe[i] == L'/') sep = &exe[i];
    if (!sep) return 0;
    size_t dlen = (size_t)(sep - exe) + 1;
    static const WCHAR fname[] = L"renhdrum.dll";
    if (dlen + sizeof(fname) / sizeof(fname[0]) > MAX_PATH) return 0;
    WCHAR dll_path[MAX_PATH];
    memcpy(dll_path, exe, dlen * sizeof(WCHAR));
    memcpy(dll_path + dlen, fname, sizeof(fname));
    g_rh.lib = rh_open_win_path(dll_path);
    if (!g_rh.lib) return 0;
    WideCharToMultiByte(CP_UTF8, 0, dll_path, -1, loaded_path, (int)cap, NULL, NULL);
    return 1;
}
#else
static void dir_of_path(const char *path, char *out, size_t cap) {
    out[0] = '\0';
    if (!path || !path[0]) return;
    const char *sl = strrchr(path, '/');
    if (!sl) return;
    size_t n = (size_t)(sl - path);
    if (n >= cap) n = cap - 1;
    memcpy(out, path, n);
    out[n] = '\0';
}

static int rh_try_dlopen(const char *path, char *loaded_path, size_t cap) {
    if (!path || !path[0]) return 0;
    void *h = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!h) return 0;
    g_rh.lib = h;
    snprintf(loaded_path, cap, "%s", path);
    return 1;
}

static int rh_open_lib(char *loaded_path, size_t cap) {
    loaded_path[0] = '\0';
    const char *env_lib = getenv("AG_RENHDRUM_LIB");
    if (env_lib && env_lib[0]) {
        return rh_try_dlopen(env_lib, loaded_path, cap);
    }

#ifdef __APPLE__
    const char *libname = "librenhdrum.dylib";
#else
    const char *libname = "librenhdrum.so";
#endif
    char dir[1024], cand[1280];

    /* 1. Beside the runtime shared library (libaffogato.so / .dylib) — covers AppImage & --data */
    Dl_info di;
    if (dladdr((void *)(uintptr_t)nnpad_rh_init, &di) && di.dli_fname && di.dli_fname[0]) {
        dir_of_path(di.dli_fname, dir, sizeof(dir));
        if (dir[0]) {
            snprintf(cand, sizeof(cand), "%s/%s", dir, libname);
            if (rh_try_dlopen(cand, loaded_path, cap)) return 1;
        }
    }

    /* 2. Beside the executable */
    char exe[1024] = "";
#ifdef __APPLE__
    uint32_t sz = (uint32_t)sizeof(exe);
    if (_NSGetExecutablePath(exe, &sz) != 0) exe[0] = '\0';
#else
    ssize_t rl = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    if (rl > 0) exe[rl] = '\0';
#endif
    if (exe[0]) {
        dir_of_path(exe, dir, sizeof(dir));
        if (dir[0]) {
            snprintf(cand, sizeof(cand), "%s/%s", dir, libname);
            if (rh_try_dlopen(cand, loaded_path, cap)) return 1;
#ifdef __APPLE__
            snprintf(cand, sizeof(cand), "%s/../Frameworks/%s", dir, libname);
            if (rh_try_dlopen(cand, loaded_path, cap)) return 1;
#endif
        }
    }

    /* 3. Standard rpath / loader search */
#ifdef __APPLE__
    if (rh_try_dlopen("@rpath/librenhdrum.dylib", loaded_path, cap)) return 1;
#endif
    return rh_try_dlopen(libname, loaded_path, cap);
}
#endif

static int rh_load_once(void) {
    if (g_rh.tried) return g_rh.loaded;
    g_rh.tried = 1;
    if (rh_env_disabled()) {
        rh_say("nn::pad: RenHDrum disabled via AG_RENHDRUM\n");
        return 0;
    }

    char path[1024];
    if (!rh_open_lib(path, sizeof(path))) {
        return 0;
    }

    rh_sym(&g_rh.version, "renhdrum_version");
    rh_sym(&g_rh.set_nx2_mode, "renhdrum_set_nx2_mode");
    rh_sym(&g_rh.device_classify, "renhdrum_device_classify");
    rh_sym(&g_rh.ds_create, "renhdrum_dualsense_dsp_create");
    rh_sym(&g_rh.ds_destroy, "renhdrum_dualsense_dsp_destroy");
    rh_sym(&g_rh.ds_set_half_target, "renhdrum_dualsense_dsp_set_half_target");
    rh_sym(&g_rh.ds_set_speaker, "renhdrum_dualsense_dsp_set_speaker");
    rh_sym(&g_rh.ds_fill_f32, "renhdrum_dualsense_dsp_fill_f32");
    rh_sym(&g_rh.ds_build_bt_report, "renhdrum_dualsense_dsp_build_bt_report");
    rh_sym(&g_rh.ds_build_bt36_report, "renhdrum_dualsense_dsp_build_bt36_report");
    rh_sym(&g_rh.tri_create, "renhdrum_tri_trigger_create");
    rh_sym(&g_rh.tri_destroy, "renhdrum_tri_trigger_destroy");
    rh_sym(&g_rh.tri_update, "renhdrum_tri_trigger_update");
    rh_sym(&g_rh.tri_note_action, "renhdrum_tri_trigger_note_action");
    rh_sym(&g_rh.pro_create, "renhdrum_engine_create");
    rh_sym(&g_rh.pro_destroy, "renhdrum_engine_destroy");
    rh_sym(&g_rh.pro_apply, "renhdrum_engine_apply_settings");
    rh_sym(&g_rh.pro_push, "renhdrum_engine_push_half_sample");
    rh_sym(&g_rh.pro_tick, "renhdrum_engine_tick");
    rh_sym(&g_rh.store_create, "renhdrum_store_create");
    rh_sym(&g_rh.store_destroy, "renhdrum_store_destroy");
    rh_sym(&g_rh.store_to_config, "renhdrum_store_to_config");
    rh_sym(&g_rh.settings_resolve, "renhdrum_settings_resolve_pure");
    rh_sym(&g_rh.hd_speaker_block, "renhdrum_hd_haptics_speaker_block");
    rh_sym(&g_rh.hd_trigger_block, "renhdrum_hd_haptics_trigger_block");

    if (!g_rh.version || !g_rh.ds_create || !g_rh.ds_destroy || !g_rh.ds_set_half_target || !g_rh.ds_fill_f32) {
        rh_say("nn::pad: RenHDrum (%s) missing required DualSense exports; falling back to SDL rumble\n", path);
        rh_unload_lib();
        g_rh.tried = 1;
        return 0;
    }

    uint32_t ver = g_rh.version();
    if (!RENHDRUM_ABI_COMPATIBLE(ver)) {
        rh_say("nn::pad: RenHDrum (%s) ABI mismatch (got 0x%06x, need compatible with 0x%06x); falling back to SDL rumble\n",
               path, ver, (unsigned)RENHDRUM_VERSION);
        rh_unload_lib();
        g_rh.tried = 1;
        return 0;
    }

    g_rh.ver = ver;
    g_rh.loaded = 1;
    if (g_rh.set_nx2_mode) g_rh.set_nx2_mode(0); /* the game is a Switch 1 title */

    rh_say("nn::pad: RenHDrum %u.%u.%u loaded (%s)\n",
           (ver >> 16) & 0xffu, (ver >> 8) & 0xffu, ver & 0xffu, path);
    return 1;
}

/* ================================================================ Windows Container ID audio matching */
#ifdef _WIN32
typedef struct { GUID fmtid; ULONG pid; } RhDevPropKey;
static const RhDevPropKey RH_DEVPKEY_CONTAINER_ID = {
    {0x8c7ed206u, 0x3f8au, 0x4827u, {0xb3u, 0xabu, 0xaeu, 0x9eu, 0x1fu, 0xaeu, 0xfcu, 0x6cu}}, 2u
};
static const RhDevPropKey RH_DEVPKEY_INSTANCE_ID = {
    {0x78c34fc8u, 0x104au, 0x4acau, {0x9eu, 0xa4u, 0x52u, 0x4du, 0x52u, 0x99u, 0x6eu, 0x57u}}, 256u
};
static const PROPERTYKEY RH_PKEY_CONTAINER_ID = {
    {0x8c7ed206u, 0x3f8au, 0x4827u, {0xb3u, 0xabu, 0xaeu, 0x9eu, 0x1fu, 0xaeu, 0xfcu, 0x6cu}}, 2u
};
static const PROPERTYKEY RH_PKEY_FRIENDLY_NAME = {
    {0xa45c254eu, 0xdf1cu, 0x4efdu, {0x80u, 0x20u, 0x67u, 0xd1u, 0x46u, 0xa8u, 0x50u, 0xe0u}}, 14u
};
static const GUID RH_CLSID_MMDEV_ENUM = {
    0xbcde0395u, 0xe52fu, 0x467cu, {0x8eu, 0x3du, 0xc4u, 0x57u, 0x92u, 0x91u, 0x69u, 0x2eu}
};
static const GUID RH_IID_IMMDEV_ENUM = {
    0xa95664d2u, 0x9614u, 0x4f35u, {0xa7u, 0x46u, 0xdeu, 0x8du, 0xb6u, 0x36u, 0x17u, 0xe6u}
};

static struct {
    int tried;
    HMODULE cfgmgr32;
    HMODULE ole32;
    DWORD (WINAPI *cm_get_iface_prop)(const WCHAR *, const RhDevPropKey *, ULONG *, PBYTE, PULONG, ULONG);
    DWORD (WINAPI *cm_locate_devnode)(DWORD *, const WCHAR *, ULONG);
    DWORD (WINAPI *cm_get_devnode_prop)(DWORD, const RhDevPropKey *, ULONG *, PBYTE, PULONG, ULONG);
    HRESULT (WINAPI *co_init_ex)(LPVOID, DWORD);
    HRESULT (WINAPI *co_create_inst)(const GUID *, LPUNKNOWN, DWORD, const GUID *, LPVOID *);
    void (WINAPI *co_uninit)(void);
    HRESULT (WINAPI *propvar_clear)(PROPVARIANT *);
} g_win_cid;

static void win_cid_sym(void *dst, HMODULE m, const char *name) {
    FARPROC fp = m ? GetProcAddress(m, name) : NULL;
    memcpy(dst, &fp, sizeof(fp));
}

static void win_cid_init(void) {
    if (g_win_cid.tried) return;
    g_win_cid.tried = 1;
    g_win_cid.cfgmgr32 = LoadLibraryExW(L"cfgmgr32.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (g_win_cid.cfgmgr32) {
        win_cid_sym(&g_win_cid.cm_get_iface_prop, g_win_cid.cfgmgr32, "CM_Get_Device_Interface_PropertyW");
        win_cid_sym(&g_win_cid.cm_locate_devnode, g_win_cid.cfgmgr32, "CM_Locate_DevNodeW");
        win_cid_sym(&g_win_cid.cm_get_devnode_prop, g_win_cid.cfgmgr32, "CM_Get_DevNode_PropertyW");
    }
    g_win_cid.ole32 = LoadLibraryExW(L"ole32.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (g_win_cid.ole32) {
        win_cid_sym(&g_win_cid.co_init_ex, g_win_cid.ole32, "CoInitializeEx");
        win_cid_sym(&g_win_cid.co_create_inst, g_win_cid.ole32, "CoCreateInstance");
        win_cid_sym(&g_win_cid.co_uninit, g_win_cid.ole32, "CoUninitialize");
        win_cid_sym(&g_win_cid.propvar_clear, g_win_cid.ole32, "PropVariantClear");
    }
}

static int win_guid_null(const GUID *g) {
    static const GUID zero = {0};
    return !g || memcmp(g, &zero, sizeof(GUID)) == 0;
}

static int win_hex(int ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    return -1;
}

static int win_hex_u32(const char *s, int n, uint32_t *out) {
    uint32_t v = 0;
    for (int i = 0; i < n; i++) {
        int d = win_hex((unsigned char)s[i]);
        if (d < 0) return 0;
        v = (v << 4) | (uint32_t)d;
    }
    *out = v;
    return 1;
}

static int win_parse_guid_wstr(const wchar_t *ws, GUID *out) {
    char s[64];
    int i = 0;
    if (!ws || !out) return 0;
    while (ws[i] != L'\0') {
        if (i >= 63 || ws[i] < 0 || ws[i] > 127) return 0;
        s[i] = (char)ws[i];
        i++;
    }
    s[i] = '\0';
    const char *p = s;
    size_t len = (size_t)i;
    if (len == 38 && p[0] == '{' && p[37] == '}') { p++; len = 36; }
    if (len != 36 || p[8] != '-' || p[13] != '-' || p[18] != '-' || p[23] != '-') return 0;
    uint32_t d1, d2, d3, b01, b27, b45;
    if (!win_hex_u32(p, 8, &d1) || !win_hex_u32(p + 9, 4, &d2) || !win_hex_u32(p + 14, 4, &d3) ||
        !win_hex_u32(p + 19, 4, &b01) || !win_hex_u32(p + 24, 6, &b27) || !win_hex_u32(p + 30, 6, &b45))
        return 0;
    GUID g;
    g.Data1 = (unsigned long)d1; g.Data2 = (unsigned short)d2; g.Data3 = (unsigned short)d3;
    g.Data4[0] = (unsigned char)((b01 >> 8) & 0xffu); g.Data4[1] = (unsigned char)(b01 & 0xffu);
    g.Data4[2] = (unsigned char)((b27 >> 16) & 0xffu); g.Data4[3] = (unsigned char)((b27 >> 8) & 0xffu);
    g.Data4[4] = (unsigned char)(b27 & 0xffu); g.Data4[5] = (unsigned char)((b45 >> 16) & 0xffu);
    g.Data4[6] = (unsigned char)((b45 >> 8) & 0xffu); g.Data4[7] = (unsigned char)(b45 & 0xffu);
    if (win_guid_null(&g)) return 0;
    *out = g;
    return 1;
}

static int win_hid_container_id(const char *hid_path, GUID *out_guid) {
    if (!hid_path || !hid_path[0] || !out_guid) return 0;
    win_cid_init();
    if (!g_win_cid.cm_get_iface_prop) return 0;
    WCHAR wpath[512];
    if (MultiByteToWideChar(CP_UTF8, 0, hid_path, -1, wpath, 512) <= 0) return 0;
    GUID g = {0};
    ULONG ptype = 0, cb = (ULONG)sizeof(g);
    if (g_win_cid.cm_get_iface_prop(wpath, &RH_DEVPKEY_CONTAINER_ID, &ptype, (PBYTE)&g, &cb, 0) == 0 &&
        ptype == 0x0000000Du && cb == sizeof(GUID) && !win_guid_null(&g)) {
        *out_guid = g;
        return 1;
    }
    if (g_win_cid.cm_locate_devnode && g_win_cid.cm_get_devnode_prop) {
        WCHAR inst_id[256];
        ULONG itype = 0, icb = (ULONG)sizeof(inst_id);
        if (g_win_cid.cm_get_iface_prop(wpath, &RH_DEVPKEY_INSTANCE_ID, &itype, (PBYTE)inst_id, &icb, 0) == 0 &&
            itype == 0x00000012u && icb >= sizeof(WCHAR)) {
            inst_id[255] = L'\0';
            DWORD devinst = 0;
            if (g_win_cid.cm_locate_devnode(&devinst, inst_id, 0) == 0) {
                memset(&g, 0, sizeof(g)); ptype = 0; cb = (ULONG)sizeof(g);
                if (g_win_cid.cm_get_devnode_prop(devinst, &RH_DEVPKEY_CONTAINER_ID, &ptype, (PBYTE)&g, &cb, 0) == 0 &&
                    ptype == 0x0000000Du && cb == sizeof(GUID) && !win_guid_null(&g)) {
                    *out_guid = g;
                    return 1;
                }
            }
        }
    }
    return 0;
}

static int win_find_audio_names_by_cid(const GUID *target_cid, char out_names[][256], int max_names) {
    if (!target_cid || win_guid_null(target_cid) || max_names <= 0) return 0;
    win_cid_init();
    if (!g_win_cid.co_init_ex || !g_win_cid.co_create_inst || !g_win_cid.co_uninit) return 0;
    HRESULT hr = g_win_cid.co_init_ex(NULL, COINIT_MULTITHREADED);
    int need_uninit = SUCCEEDED(hr) ? 1 : 0;
    if (FAILED(hr) && hr != RPC_E_CHANGED_MODE) return 0;

    IMMDeviceEnumerator *en = NULL;
    IMMDeviceCollection *col = NULL;
    int found = 0;
    if (SUCCEEDED(g_win_cid.co_create_inst(&RH_CLSID_MMDEV_ENUM, NULL, CLSCTX_ALL, &RH_IID_IMMDEV_ENUM, (void **)&en)) && en &&
        SUCCEEDED(en->lpVtbl->EnumAudioEndpoints(en, eRender, DEVICE_STATE_ACTIVE, &col)) && col) {
        UINT n = 0;
        col->lpVtbl->GetCount(col, &n);
        for (UINT i = 0; i < n && found < max_names; i++) {
            IMMDevice *dev = NULL;
            if (FAILED(col->lpVtbl->Item(col, i, &dev)) || !dev) continue;
            IPropertyStore *ps = NULL;
            if (SUCCEEDED(dev->lpVtbl->OpenPropertyStore(dev, STGM_READ, &ps)) && ps) {
                PROPVARIANT pv;
                memset(&pv, 0, sizeof(pv));
                GUID cid = {0};
                int ok_cid = 0;
                if (SUCCEEDED(ps->lpVtbl->GetValue(ps, &RH_PKEY_CONTAINER_ID, &pv))) {
                    if (pv.vt == VT_LPWSTR && pv.pwszVal) ok_cid = win_parse_guid_wstr(pv.pwszVal, &cid);
                    else if (pv.vt == VT_CLSID && pv.puuid && !win_guid_null(pv.puuid)) { cid = *pv.puuid; ok_cid = 1; }
                    if (g_win_cid.propvar_clear) g_win_cid.propvar_clear(&pv);
                }
                if (ok_cid && memcmp(&cid, target_cid, sizeof(GUID)) == 0) {
                    memset(&pv, 0, sizeof(pv));
                    if (SUCCEEDED(ps->lpVtbl->GetValue(ps, &RH_PKEY_FRIENDLY_NAME, &pv))) {
                        if (pv.vt == VT_LPWSTR && pv.pwszVal && pv.pwszVal[0]) {
                            if (WideCharToMultiByte(CP_UTF8, 0, pv.pwszVal, -1, out_names[found], 256, NULL, NULL) > 0)
                                found++;
                        }
                        if (g_win_cid.propvar_clear) g_win_cid.propvar_clear(&pv);
                    }
                }
                ps->lpVtbl->Release(ps);
            }
            dev->lpVtbl->Release(dev);
        }
    }
    if (col) col->lpVtbl->Release(col);
    if (en) en->lpVtbl->Release(en);
    if (need_uninit) g_win_cid.co_uninit();
    return found;
}
#endif

/* ================================================================ Pad slots */
typedef struct {
    int used;
    SDL_JoystickID id;
    SDL_Gamepad *gp;
    SDL_Joystick *js;
    uint16_t vid, pid;
    int wireless;
    char hid_path[512];
    char sdl_cid[128];

    /* Config mirrored from nnpad_sdl */
    int rumble_on;
    int hd_on;
    float rumble_strength;

    /* Active engine state */
    SDL_Mutex *dsp_lock;
    RenHdcDualSenseDsp *dsp;
    int dsp_vol;
    RenHdcEngine *pro;                             /* a Switch Pro's engine (then dsp stays NULL); bt_thread, bt_run and bt_failed are its worker's */

    /* USB audio stream (wired only) */
    SDL_AudioStream *audio_stream;
    SDL_AudioDeviceID audio_dev;
    int audio_attempts;
    Uint64 next_audio_retry_ns;
    Uint64 next_audio_check_ns;
    int speaker_on;

    /* Bluetooth HID worker (wireless only) */
    SDL_hid_device *bt_hid;
    SDL_Thread *bt_thread;
    SDL_AtomicInt bt_run;
    SDL_AtomicInt bt_failed;
    int bt_report36;
    uint8_t bt_effect[2][11];
    int bt_effect_set[2];

    /* Claimed state: 1 while RenHDrum is actively driving this pad */
    SDL_AtomicInt claimed;

    /* Reactive triggers (L2 = 0, R2 = 1), updated on poll thread */
    RenHdcTriTrigger *tri[2];
    float tri_sample[2][4];
    int tri_fresh[2];
    uint8_t trig_depth[2];
    int other_action[2];
    Uint64 last_trig_ns;

    /* 250 ms silence watchdog timestamps (protected by dsp_lock) */
    Uint64 last_push_ns[2];
    int active_vib[2];
} DsSlot;

static SDL_Mutex *g_lock = NULL;
static DsSlot g_slots[RH_MAX_SLOTS];
static SDL_Thread *g_wd_thread = NULL;
static SDL_AtomicInt g_wd_run;
static int g_inited = 0;

static int strength_to_vol(float strength) {
    if (strength <= 0.0f) return 0;
    int v = (int)(strength * 100.0f + 0.5f);
    if (v < 10) v = 10;
    if (v > 100) v = 100;
    return v;
}

static int is_dualsense_device(uint16_t vid, uint16_t pid) {
    if (g_rh.device_classify) {
        RenHdcDeviceInfo info;
        memset(&info, 0, sizeof(info));
        info.struct_size = (uint32_t)sizeof(info);
        if (g_rh.device_classify(vid, pid, &info) == RENHDRUM_OK) {
            if (info.flags & RENHDRUM_DEVICE_NO_HD_WRITE) return 0;
            return info.family == RENHDRUM_FAMILY_DUALSENSE || info.family == RENHDRUM_FAMILY_DUALSENSE_EDGE;
        }
    }
    return vid == SONY_VID && (pid == DUALSENSE_PID || pid == DUALSENSE_EDGE_PID);
}

static int is_switch_pro(uint16_t vid, uint16_t pid) { return vid == NINTENDO_VID && pid == SWITCH_PRO_PID; }

static int find_slot_locked(SDL_JoystickID id) {
    for (int i = 0; i < RH_MAX_SLOTS; i++)
        if (g_slots[i].used && g_slots[i].id == id) return i;
    return -1;
}

static int audio_dev_in_use_locked(SDL_AudioDeviceID dev) {
    if (!dev) return 0;
    for (int i = 0; i < RH_MAX_SLOTS; i++)
        if (g_slots[i].used && g_slots[i].audio_dev == dev) return 1;
    return 0;
}

static int bt_path_in_use_locked(const char *path, int ignore_idx) {
    if (!path || !path[0]) return 0;
    for (int i = 0; i < RH_MAX_SLOTS; i++)
        if (i != ignore_idx && g_slots[i].used && g_slots[i].bt_hid && str_ieq(g_slots[i].hid_path, path))
            return 1;
    return 0;
}

/* ---- Real-time USB 4-channel 48 kHz audio callback (acquires ONLY slot->dsp_lock) ---- */
static void SDLCALL ds_audio_cb(void *userdata, SDL_AudioStream *stream, int additional_amount, int total_amount) {
    (void)total_amount;
    if (additional_amount <= 0 || !stream) return;
    int idx = (int)(intptr_t)userdata;
    if (idx < 0 || idx >= RH_MAX_SLOTS) return;
    DsSlot *s = &g_slots[idx];

    const int bytes_per_frame = 4 * (int)sizeof(float);
    int frames = additional_amount / bytes_per_frame;
    if (frames <= 0) return;

    float chunk[RH_DS_CHUNK_FRAMES * 4];
    while (frames > 0) {
        int cur = frames < RH_DS_CHUNK_FRAMES ? frames : RH_DS_CHUNK_FRAMES;
        int rc = -1;
        if (s->dsp_lock) {
            SDL_LockMutex(s->dsp_lock);
            if (s->dsp && g_rh.ds_fill_f32)
                rc = g_rh.ds_fill_f32(s->dsp, chunk, (size_t)cur);
            SDL_UnlockMutex(s->dsp_lock);
        }
        if (rc < 0) memset(chunk, 0, (size_t)cur * 4 * sizeof(float));
        SDL_PutAudioStreamData(stream, chunk, cur * bytes_per_frame);
        frames -= cur;
    }
}

/* ---- Bluetooth HID report worker (acquires ONLY slot->dsp_lock; owns slot->bt_hid) ---- */
static int build_bt_trigger_state_locked(const DsSlot *s, uint8_t out47[RENHDRUM_DS5_EFFECTS_SIZE]) {
    if (!g_rh.hd_trigger_block || (!s->bt_effect_set[0] && !s->bt_effect_set[1])) return 0;
    memset(out47, 0, RENHDRUM_DS5_EFFECTS_SIZE);
    int any = 0;
    for (int side = 0; side < 2; side++) {
        if (!s->bt_effect_set[side]) continue;
        uint8_t one[RENHDRUM_DS5_EFFECTS_SIZE];
        if (g_rh.hd_trigger_block(side, s->bt_effect[side], one) == RENHDRUM_OK) {
            for (size_t k = 0; k < RENHDRUM_DS5_EFFECTS_SIZE; k++) out47[k] |= one[k];
            any = 1;
        }
    }
    return any;
}

static int SDLCALL ds_bt_worker(void *userdata) {
    int idx = (int)(intptr_t)userdata;
    if (idx < 0 || idx >= RH_MAX_SLOTS) return 0;
    DsSlot *s = &g_slots[idx];
    SDL_hid_device *hid = s->bt_hid;
    if (!hid) return 0;

    uint8_t report36[RENHDRUM_DS5_BT36_REPORT_SIZE];
    uint8_t report32[RENHDRUM_DS5_BT_REPORT_SIZE];
    Uint64 next = SDL_GetTicksNS();
    Uint64 last_signal = 0;
    int fails_in_row = 0;

    while (SDL_GetAtomicInt(&s->bt_run) == 1) {
        next += RENHDRUM_DS5_BT_PERIOD_NS;

        int combined = 0;
        int r = -1;
        SDL_LockMutex(s->dsp_lock);
        RenHdcDualSenseDsp *dsp = s->dsp;
        if (dsp) {
            combined = s->bt_report36 && g_rh.ds_build_bt36_report != NULL;
            if (combined) {
                uint8_t state47[RENHDRUM_DS5_EFFECTS_SIZE];
                int have_state = build_bt_trigger_state_locked(s, state47);
                r = g_rh.ds_build_bt36_report(dsp, have_state ? state47 : NULL, 0, report36);
            } else if (g_rh.ds_build_bt_report) {
                r = g_rh.ds_build_bt_report(dsp, RENHDRUM_DS5_BT_BUFFER_LENGTH_DEFAULT, report32);
            }
        }
        SDL_UnlockMutex(s->dsp_lock);

        if (!dsp) break;

        Uint64 now = SDL_GetTicksNS();
        if (r == 1) last_signal = now;

        int send_now = combined ? (r == 1) : (r >= 0 && last_signal != 0 && (now - last_signal < RH_BT_IDLE_TAIL_NS));
        if (send_now) {
            int w = combined
                ? SDL_hid_write(hid, report36, sizeof(report36))
                : SDL_hid_write(hid, report32, sizeof(report32));
            if (w < 0) {
                fails_in_row++;
                if (fails_in_row >= RH_BT_FAILS_MAX) {
                    rh_say("nn::pad: DualSense BT haptics writes failing (%s); falling back to SDL rumble\n", SDL_GetError());
                    SDL_SetAtomicInt(&s->claimed, 0);
                    SDL_SetAtomicInt(&s->bt_failed, 1);
                    break;
                }
            } else {
                fails_in_row = 0;
            }
        }

        now = SDL_GetTicksNS();
        if (next > now) {
            SDL_DelayPrecise(next - now);
        } else if (now - next > 100000000ULL) {
            next = now;
        }
    }

    SDL_SetAtomicInt(&s->bt_run, 0);
    return 0;
}

/* ---- Switch Pro: the pad plays the game's values itself, RenHDrum packs and paces them (rumble report 0x10) ---- */
static const uint8_t k_pro_rest[10] = {0x10, 0, 0x00, 0x01, 0x40, 0x40, 0x00, 0x01, 0x40, 0x40};

static RenHdcEngine *create_pro(int wireless) {
    if (!g_rh.pro_create || !g_rh.pro_destroy || !g_rh.pro_apply || !g_rh.pro_push || !g_rh.pro_tick ||
        !g_rh.store_create || !g_rh.store_destroy || !g_rh.store_to_config || !g_rh.settings_resolve)
        return NULL;
    /* the library's plain defaults are its weakest Bluetooth level, the store has the recommended ones */
    RenHdcConfig cfg;
    RenHdcSettings set;
    RenHdcStore *store = g_rh.store_create();
    int ok = store && g_rh.store_to_config(store, &cfg) == RENHDRUM_OK && g_rh.settings_resolve(&cfg, &set) == RENHDRUM_OK;
    if (store) g_rh.store_destroy(store);
    if (!ok) return NULL;
    set.usb_no_queue = set.bt_after_input = set.bt_fast = false;      /* these need RenHDrum's patched SDL */
    RenHdcEngine *e = g_rh.pro_create(wireless != 0, true);
    if (e && g_rh.pro_apply(e, &set) != RENHDRUM_OK) { g_rh.pro_destroy(e); e = NULL; }
    return e;
}

static int SDLCALL pro_worker(void *userdata) {
    DsSlot *s = &g_slots[(int)(intptr_t)userdata];
    uint8_t pkt[10], last[10];
    Uint64 last_send = 0;
    int held = 0, fails_in_row = 0;

    memcpy(last, k_pro_rest, sizeof(last));
    while (SDL_GetAtomicInt(&s->bt_run) == 1) {
        SDL_LockMutex(s->dsp_lock);
        Uint64 now = SDL_GetTicksNS();
        int64_t now_us = (int64_t)(now / 1000);
        for (int side = 0; side < 2; side++) {
            if (s->active_vib[side] && now - s->last_push_ns[side] >= RH_STALE_NS) {
                g_rh.pro_push(s->pro, now_us, side != 0, 0.0f, 160.0f, 0.0f, 320.0f);
                s->active_vib[side] = 0;
            }
        }
        int send = g_rh.pro_tick(s->pro, now_us, pkt) == 1;
        SDL_UnlockMutex(s->dsp_lock);

        if (send) {
            memcpy(last, pkt, sizeof(last));
            held = memcmp(pkt + 2, k_pro_rest + 2, 8) != 0;
        } else {
            send = held && !s->wireless && now - last_send >= RH_PRO_RESEND_NS;
        }
        if (send) {
            last_send = now;
            if (SDL_SendJoystickEffect(s->js, last, sizeof(last))) {
                fails_in_row = 0;
            } else if (++fails_in_row >= RH_BT_FAILS_MAX) {
                rh_say("nn::pad: Switch Pro HD Rumble writes failing (%s); falling back to SDL rumble\n", SDL_GetError());
                SDL_SetAtomicInt(&s->claimed, 0);
                SDL_SetAtomicInt(&s->bt_failed, 1);
                break;
            }
        }
        SDL_Delay(1);
    }
    return 0;
}

static void slot_start_pro_locked(int idx) {
    DsSlot *s = &g_slots[idx];
    if (s->pro) return;
    if (s->gp) SDL_RumbleGamepad(s->gp, 0, 0, 0);
    /* SDL without its own Switch driver (no hidraw access on Linux) takes no raw packet */
    if (!SDL_SendJoystickEffect(s->js, k_pro_rest, sizeof(k_pro_rest))) {
        rh_say("nn::pad: Switch Pro takes no HD Rumble packets (%s); using SDL rumble\n", SDL_GetError());
        return;
    }
    s->pro = create_pro(s->wireless);
    if (!s->pro) return;
    s->active_vib[0] = s->active_vib[1] = 0;
    SDL_SetAtomicInt(&s->bt_failed, 0);
    SDL_SetAtomicInt(&s->bt_run, 1);
    s->bt_thread = SDL_CreateThread(pro_worker, "ag_rh_pro", (void *)(intptr_t)idx);
    if (!s->bt_thread) {
        SDL_SetAtomicInt(&s->bt_run, 0);
        g_rh.pro_destroy(s->pro);
        s->pro = NULL;
        return;
    }
    SDL_SetAtomicInt(&s->claimed, 1);
    rh_say("nn::pad: Switch Pro HD Rumble active (%s)\n", s->wireless ? "Bluetooth" : "USB");
}

/* ---- 250 ms silence watchdog thread (acquires ONLY slot->dsp_lock; zero SDL calls) ---- */
static int SDLCALL ds_watchdog_worker(void *userdata) {
    (void)userdata;
    while (SDL_GetAtomicInt(&g_wd_run) == 1) {
        SDL_Delay(50);
        if (SDL_GetAtomicInt(&g_wd_run) != 1) break;
        Uint64 now = SDL_GetTicksNS();
        for (int i = 0; i < RH_MAX_SLOTS; i++) {
            DsSlot *s = &g_slots[i];
            if (!s->dsp_lock) continue;
            SDL_LockMutex(s->dsp_lock);
            if (s->dsp && g_rh.ds_set_half_target) {
                for (int side = 0; side < 2; side++) {
                    if (s->active_vib[side] && now >= s->last_push_ns[side] &&
                        now - s->last_push_ns[side] >= RH_STALE_NS) {
                        g_rh.ds_set_half_target(s->dsp, side != 0, 0.0f, 160.0f, 0.0f, 320.0f);
                        s->active_vib[side] = 0;
                    }
                }
            }
            SDL_UnlockMutex(s->dsp_lock);
        }
    }
    return 0;
}

static void ensure_watchdog_locked(void) {
    if (g_wd_thread) return;
    SDL_SetAtomicInt(&g_wd_run, 1);
    g_wd_thread = SDL_CreateThread(ds_watchdog_worker, "ag_rh_watchdog", NULL);
    if (!g_wd_thread) SDL_SetAtomicInt(&g_wd_run, 0);
}

/* ---- Start / stop haptics engine for a tracked DualSense slot (g_lock held) ---- */
static void send_usb_release(SDL_Joystick *js, int speaker_on, int had_tri) {
    if (!js) return;
    if (had_tri && g_rh.hd_trigger_block) {
        for (int side = 0; side < 2; side++) {
            uint8_t blk[RENHDRUM_DS5_EFFECTS_SIZE];
            if (g_rh.hd_trigger_block(side, NULL, blk) == RENHDRUM_OK)
                SDL_SendJoystickEffect(js, blk, RENHDRUM_DS5_EFFECTS_SIZE);
        }
    }
    if (speaker_on && g_rh.hd_speaker_block) {
        uint8_t blk[RENHDRUM_DS5_EFFECTS_SIZE];
        if (g_rh.hd_speaker_block(0, blk) == RENHDRUM_OK)
            SDL_SendJoystickEffect(js, blk, RENHDRUM_DS5_EFFECTS_SIZE);
    }
}

static void slot_stop_engine_locked(DsSlot *s) {
    SDL_SetAtomicInt(&s->claimed, 0);

    /* Detach DSP pointer under dsp_lock first so audio_cb / bt_worker / watchdog stop using it immediately */
    RenHdcDualSenseDsp *dsp = NULL;
    if (s->dsp_lock) {
        SDL_LockMutex(s->dsp_lock);
        dsp = s->dsp;
        s->dsp = NULL;
        s->active_vib[0] = s->active_vib[1] = 0;
        s->bt_effect_set[0] = s->bt_effect_set[1] = 0;
        SDL_UnlockMutex(s->dsp_lock);
    }

    /* Stop USB audio stream (callback only takes dsp_lock, so no deadlock) */
    if (s->audio_stream) {
        SDL_PauseAudioStreamDevice(s->audio_stream);
        SDL_ClearAudioStream(s->audio_stream);
        SDL_DestroyAudioStream(s->audio_stream);
        s->audio_stream = NULL;
    }
    s->audio_dev = 0;

    /* Stop Bluetooth worker thread */
    if (s->bt_thread) {
        SDL_SetAtomicInt(&s->bt_run, 0);
        SDL_WaitThread(s->bt_thread, NULL);
        s->bt_thread = NULL;
    }
    if (s->pro) {                                  /* only after its worker is gone, which uses it without a check */
        SDL_LockMutex(s->dsp_lock);
        RenHdcEngine *pro = s->pro;
        s->pro = NULL;
        SDL_UnlockMutex(s->dsp_lock);
        g_rh.pro_destroy(pro);
        SDL_SendJoystickEffect(s->js, k_pro_rest, sizeof(k_pro_rest));
    }
    if (s->bt_hid) {
        /* Release adaptive triggers on Bluetooth before closing HID handle */
        if (s->bt_report36 && dsp && g_rh.ds_build_bt36_report && g_rh.hd_trigger_block) {
            uint8_t st[RENHDRUM_DS5_EFFECTS_SIZE], one[RENHDRUM_DS5_EFFECTS_SIZE], rep[RENHDRUM_DS5_BT36_REPORT_SIZE];
            memset(st, 0, sizeof(st));
            for (int side = 0; side < 2; side++) {
                if (g_rh.hd_trigger_block(side, NULL, one) == RENHDRUM_OK)
                    for (size_t k = 0; k < sizeof(st); k++) st[k] |= one[k];
            }
            if (g_rh.ds_set_half_target) {
                g_rh.ds_set_half_target(dsp, false, 0.0f, 160.0f, 0.0f, 320.0f);
                g_rh.ds_set_half_target(dsp, true,  0.0f, 160.0f, 0.0f, 320.0f);
            }
            if (g_rh.ds_build_bt36_report(dsp, st, 0, rep) == 1)
                SDL_hid_write(s->bt_hid, rep, sizeof(rep));
        }
        SDL_hid_close(s->bt_hid);
        s->bt_hid = NULL;
    }

    int had_tri = s->tri[0] != NULL || s->tri[1] != NULL;
    for (int side = 0; side < 2; side++) {
        if (s->tri[side] && g_rh.tri_destroy) g_rh.tri_destroy(s->tri[side]);
        s->tri[side] = NULL;
        s->tri_fresh[side] = 0;
    }

    if (!s->wireless) send_usb_release(s->js, s->speaker_on, had_tri);
    s->speaker_on = 0;
    s->bt_report36 = 0;
    s->dsp_vol = 0;
    s->audio_attempts = 0;
    s->next_audio_retry_ns = 0;
    s->next_audio_check_ns = 0;
    SDL_SetAtomicInt(&s->bt_failed, 0);

    if (dsp && g_rh.ds_destroy) g_rh.ds_destroy(dsp);
}

static RenHdcDualSenseDsp *create_dsp(int vol, int wireless) {
    /* Per RenHDrum docs: crisp_notes = true on wired USB, false on Bluetooth */
    RenHdcDualSenseDsp *dsp = g_rh.ds_create(vol, wireless ? false : true);
    if (dsp && g_rh.ds_set_speaker)
        g_rh.ds_set_speaker(dsp, RENHDRUM_HD_HAPTICS_SPEAKER_PERCENT);
    return dsp;
}

static SDL_PropertiesID get_audio_dev_props_optional(SDL_AudioDeviceID dev) {
    typedef SDL_PropertiesID (SDLCALL *Fn)(SDL_AudioDeviceID);
    static int looked_up = 0;
    static Fn fn = NULL;
    if (!looked_up) {
        looked_up = 1;
#ifdef _WIN32
        HMODULE m = GetModuleHandleA("SDL3.dll");
        FARPROC fp = m ? GetProcAddress(m, "SDL_GetAudioDeviceProperties") : NULL;
        memcpy(&fn, &fp, sizeof(fn));
#else
        void *p = dlsym(RTLD_DEFAULT, "SDL_GetAudioDeviceProperties");
        memcpy(&fn, &p, sizeof(fn));
#endif
    }
    return fn ? fn(dev) : 0;
}

static SDL_AudioDeviceID find_dualsense_audio_dev_locked(const DsSlot *s, char *matched_name, size_t name_cap) {
    matched_name[0] = '\0';
    int count = 0;
    SDL_AudioDeviceID *devs = SDL_GetAudioPlaybackDevices(&count);
    if (!devs || count <= 0) { if (devs) SDL_free(devs); return 0; }

#ifdef _WIN32
    char win_names[8][256];
    int win_n = 0;
    if (s->hid_path[0]) {
        GUID cid = {0};
        if (win_hid_container_id(s->hid_path, &cid))
            win_n = win_find_audio_names_by_cid(&cid, win_names, 8);
    }
#endif

    SDL_AudioDeviceID picked = 0;

    /* Tier 1: SDL 3.6+ container ID property (if exposed at run time) */
    if (s->sdl_cid[0]) {
        for (int i = 0; i < count && !picked; i++) {
            if (audio_dev_in_use_locked(devs[i])) continue;
            SDL_AudioSpec spec;
            if (!SDL_GetAudioDeviceFormat(devs[i], &spec, NULL) || spec.channels < 4) continue;
            SDL_PropertiesID props = get_audio_dev_props_optional(devs[i]);
            const char *acid = props ? SDL_GetStringProperty(props, "SDL.audio.device.container_id", NULL) : NULL;
            if (acid && str_ieq(acid, s->sdl_cid)) {
                picked = devs[i];
                const char *nm = SDL_GetAudioDeviceName(devs[i]);
                snprintf(matched_name, name_cap, "%s", nm ? nm : "DualSense");
            }
        }
    }

#ifdef _WIN32
    /* Tier 2: Windows Container ID -> FriendlyName */
    if (!picked && win_n > 0) {
        for (int k = 0; k < win_n && !picked; k++) {
            for (int i = 0; i < count && !picked; i++) {
                if (audio_dev_in_use_locked(devs[i])) continue;
                SDL_AudioSpec spec;
                if (!SDL_GetAudioDeviceFormat(devs[i], &spec, NULL) || spec.channels < 4) continue;
                const char *nm = SDL_GetAudioDeviceName(devs[i]);
                if (nm && strcmp(nm, win_names[k]) == 0) {
                    picked = devs[i];
                    snprintf(matched_name, name_cap, "%s", nm);
                }
            }
        }
    }
#endif

    /* Tier 3: DualSense / Wireless Controller device name with >= 4 channels */
    if (!picked) {
        for (int i = 0; i < count && !picked; i++) {
            if (audio_dev_in_use_locked(devs[i])) continue;
            const char *nm = SDL_GetAudioDeviceName(devs[i]);
            if (!nm || (!str_icontains(nm, "DualSense") && !str_icontains(nm, "Wireless Controller"))) continue;
            SDL_AudioSpec spec;
            if (!SDL_GetAudioDeviceFormat(devs[i], &spec, NULL) || spec.channels < 4) continue;
            picked = devs[i];
            snprintf(matched_name, name_cap, "%s", nm);
        }
    }

    SDL_free(devs);
    return picked;
}

static void slot_try_open_usb_audio_locked(int idx) {
    DsSlot *s = &g_slots[idx];
    if (!s->used || s->wireless || !s->dsp || s->audio_stream) return;
    if (s->audio_attempts >= RH_AUDIO_MAX_ATTEMPTS) return;

    s->audio_attempts++;
    s->next_audio_retry_ns = SDL_GetTicksNS() + RH_AUDIO_RETRY_NS;

    bool plat_audio_init(void);                   /* plat_audio_sdl.c: on Linux PulseAudio first, as the game's sound */
    if (!SDL_WasInit(SDL_INIT_AUDIO) && !plat_audio_init()) {
        rh_say("nn::pad: DualSense USB audio init failed: %s\n", SDL_GetError());
        return;
    }
    SDL_PumpEvents();

    char dev_name[256];
    SDL_AudioDeviceID dev = find_dualsense_audio_dev_locked(s, dev_name, sizeof(dev_name));
    if (!dev) return;

    SDL_AudioSpec desired;
    SDL_zero(desired);
    desired.format = SDL_AUDIO_F32;
    desired.channels = 4;
    desired.freq = 48000;

    SDL_AudioStream *stream = SDL_OpenAudioDeviceStream(dev, &desired, ds_audio_cb, (void *)(intptr_t)idx);
    if (!stream) {
        rh_say("nn::pad: DualSense USB audio open failed (\"%s\"): %s\n", dev_name, SDL_GetError());
        return;
    }

    s->audio_stream = stream;
    s->audio_dev = dev;
    s->next_audio_check_ns = SDL_GetTicksNS() + RH_AUDIO_CHECK_NS;

    /* Silence standard HID rumble before enabling VCM audio haptics */
    if (s->gp) SDL_RumbleGamepad(s->gp, 0, 0, 0);
    SDL_ResumeAudioStreamDevice(stream);

    /* Enable speaker routing over USB for HD Haptics+ taps */
    if (s->js && g_rh.hd_speaker_block) {
        uint8_t blk[RENHDRUM_DS5_EFFECTS_SIZE];
        if (g_rh.hd_speaker_block(1, blk) == RENHDRUM_OK &&
            SDL_SendJoystickEffect(s->js, blk, RENHDRUM_DS5_EFFECTS_SIZE)) {
            s->speaker_on = 1;
        }
    }

    if (g_rh.tri_create && g_rh.tri_update && !s->tri[0]) {
        s->tri[0] = g_rh.tri_create();
        s->tri[1] = g_rh.tri_create();
    }

    SDL_SetAtomicInt(&s->claimed, 1);
    rh_say("nn::pad: DualSense USB HD Rumble active (\"%s\", 4 ch 48 kHz%s)\n",
           dev_name, s->speaker_on ? ", speaker+triggers" : "");
}

static SDL_hid_device *open_bt_hid_locked(int idx) {
    DsSlot *s = &g_slots[idx];
    if (s->hid_path[0] && !bt_path_in_use_locked(s->hid_path, idx)) {
        SDL_hid_device *h = SDL_hid_open_path(s->hid_path);
        if (h) return h;
    }
    SDL_hid_device_info *list = SDL_hid_enumerate(s->vid, s->pid);
    SDL_hid_device *found = NULL;
    for (SDL_hid_device_info *it = list; it && !found; it = it->next) {
        if (!it->path || !it->path[0] || bt_path_in_use_locked(it->path, idx)) continue;
        found = SDL_hid_open_path(it->path);
        if (found) snprintf(s->hid_path, sizeof(s->hid_path), "%s", it->path);
    }
    SDL_hid_free_enumeration(list);
    return found;
}

static void slot_start_engine_locked(int idx) {
    DsSlot *s = &g_slots[idx];
    if (!g_rh.loaded || !s->used || !s->rumble_on || !s->hd_on) return;
    int vol = strength_to_vol(s->rumble_strength);
    if (vol <= 0) return;

    if (is_switch_pro(s->vid, s->pid)) { slot_start_pro_locked(idx); return; }
    if (s->dsp) return; /* already started */

    RenHdcDualSenseDsp *dsp = create_dsp(vol, s->wireless);
    if (!dsp) return;

    SDL_LockMutex(s->dsp_lock);
    s->dsp = dsp;
    s->dsp_vol = vol;
    s->active_vib[0] = s->active_vib[1] = 0;
    s->bt_effect_set[0] = s->bt_effect_set[1] = 0;
    SDL_UnlockMutex(s->dsp_lock);

    ensure_watchdog_locked();

    if (!s->wireless) {
        s->audio_attempts = 0;
        slot_try_open_usb_audio_locked(idx);
    } else {
        if (!g_rh.ds_build_bt36_report && !g_rh.ds_build_bt_report) {
            slot_stop_engine_locked(s);
            return;
        }
        SDL_hid_device *hid = open_bt_hid_locked(idx);
        if (!hid) {
            rh_say("nn::pad: DualSense BT HID open failed (%s); falling back to SDL rumble\n", SDL_GetError());
            slot_stop_engine_locked(s);
            return;
        }
        s->bt_hid = hid;
        s->bt_report36 = g_rh.ds_build_bt36_report != NULL;
        SDL_SetAtomicInt(&s->bt_failed, 0);
        SDL_SetAtomicInt(&s->bt_run, 1);

        if (g_rh.tri_create && g_rh.tri_update && !s->tri[0]) {
            s->tri[0] = g_rh.tri_create();
            s->tri[1] = g_rh.tri_create();
        }
        if (s->gp) SDL_RumbleGamepad(s->gp, 0, 0, 0);

        s->bt_thread = SDL_CreateThread(ds_bt_worker, "ag_rh_ds5_bt", (void *)(intptr_t)idx);
        if (!s->bt_thread) {
            SDL_SetAtomicInt(&s->bt_run, 0);
            slot_stop_engine_locked(s);
            return;
        }
        SDL_SetAtomicInt(&s->claimed, 1);
        rh_say("nn::pad: DualSense Bluetooth HD Rumble active (report %s)\n",
               s->bt_report36 ? "0x36 HD Haptics+" : "0x32");
    }
}

/* ================================================================ Public API */
void nnpad_rh_init(int quiet) {
    g_quiet = quiet;
    if (!g_lock) g_lock = SDL_CreateMutex();
    if (!g_lock) return;
    SDL_LockMutex(g_lock);
    if (!g_inited) {
        g_inited = 1;
        for (int i = 0; i < RH_MAX_SLOTS; i++) {
            memset(&g_slots[i], 0, sizeof(g_slots[i]));
            g_slots[i].dsp_lock = SDL_CreateMutex();
        }
        rh_load_once();
    }
    SDL_UnlockMutex(g_lock);
}

void nnpad_rh_shutdown(void) {
    if (!g_lock) return;

    /* Stop watchdog outside slot teardown so it never races with mutex destruction */
    SDL_Thread *wd = NULL;
    SDL_LockMutex(g_lock);
    wd = g_wd_thread;
    g_wd_thread = NULL;
    SDL_SetAtomicInt(&g_wd_run, 0);
    SDL_UnlockMutex(g_lock);
    if (wd) SDL_WaitThread(wd, NULL);

    SDL_LockMutex(g_lock);
    for (int i = 0; i < RH_MAX_SLOTS; i++) {
        if (g_slots[i].used) {
            slot_stop_engine_locked(&g_slots[i]);
            g_slots[i].used = 0;
        }
        if (g_slots[i].dsp_lock) {
            SDL_DestroyMutex(g_slots[i].dsp_lock);
            g_slots[i].dsp_lock = NULL;
        }
    }
    g_inited = 0;
    rh_unload_lib();
    SDL_UnlockMutex(g_lock);
}

void nnpad_rh_attach(SDL_JoystickID id, SDL_Gamepad *gp, SDL_Joystick *js, int wireless,
                     int rumble_on, int hd_on, float rumble_strength) {
    if (!g_lock || !gp || !js || !id) return;
    if (SDL_IsJoystickVirtual(id)) return;
    if (SDL_GetGamepadSteamHandle(gp) != 0) return; /* Never claim Steam Input stand-in pads */

    uint16_t vid = SDL_GetGamepadVendor(gp);
    uint16_t pid = SDL_GetGamepadProduct(gp);

    SDL_LockMutex(g_lock);
    if (!g_inited || !g_rh.loaded || (!is_dualsense_device(vid, pid) && !is_switch_pro(vid, pid))) {
        SDL_UnlockMutex(g_lock);
        return;
    }

    int idx = find_slot_locked(id);
    if (idx < 0) {
        for (int i = 0; i < RH_MAX_SLOTS; i++) if (!g_slots[i].used) { idx = i; break; }
    }
    if (idx < 0) {
        SDL_UnlockMutex(g_lock);
        return;
    }

    DsSlot *s = &g_slots[idx];
    if (s->used) slot_stop_engine_locked(s);

    s->used = 1;
    s->id = id;
    s->gp = gp;
    s->js = js;
    s->vid = vid;
    s->pid = pid;
    s->wireless = wireless ? 1 : 0;
    s->rumble_on = rumble_on ? 1 : 0;
    s->hd_on = hd_on ? 1 : 0;
    s->rumble_strength = rumble_strength;

    const char *hp = SDL_GetGamepadPath(gp);
    if (!hp || !hp[0]) hp = SDL_GetJoystickPath(js);
    snprintf(s->hid_path, sizeof(s->hid_path), "%s", hp ? hp : "");

    s->sdl_cid[0] = '\0';
    SDL_PropertiesID props = SDL_GetGamepadProperties(gp);
    if (props) {
        const char *cid = SDL_GetStringProperty(props, "SDL.gamepad.container_id", NULL);
        if (cid && cid[0]) snprintf(s->sdl_cid, sizeof(s->sdl_cid), "%s", cid);
    }

    slot_start_engine_locked(idx);
    SDL_UnlockMutex(g_lock);
}

void nnpad_rh_detach(SDL_JoystickID id) {
    if (!g_lock || !id) return;
    SDL_LockMutex(g_lock);
    int idx = find_slot_locked(id);
    if (idx >= 0) {
        slot_stop_engine_locked(&g_slots[idx]);
        g_slots[idx].used = 0;
        g_slots[idx].id = 0;
        g_slots[idx].gp = NULL;
        g_slots[idx].js = NULL;
    }
    SDL_UnlockMutex(g_lock);
}

void nnpad_rh_set_pad_cfg(SDL_JoystickID id, int rumble_on, int hd_on, float rumble_strength) {
    if (!g_lock || !id) return;
    SDL_LockMutex(g_lock);
    int idx = find_slot_locked(id);
    if (idx < 0) { SDL_UnlockMutex(g_lock); return; }

    DsSlot *s = &g_slots[idx];
    s->rumble_on = rumble_on ? 1 : 0;
    s->hd_on = hd_on ? 1 : 0;
    s->rumble_strength = rumble_strength;

    int want_vol = (s->rumble_on && s->hd_on) ? strength_to_vol(s->rumble_strength) : 0;
    if (want_vol <= 0) {
        if (s->dsp || s->audio_stream || s->bt_thread)
            slot_stop_engine_locked(s);
    } else if (!s->dsp) {
        slot_start_engine_locked(idx);             /* a running Switch Pro stays as it is, its strength is applied in nnpad_rh_push */
    } else if (want_vol != s->dsp_vol) {
        /* Recreate ONLY the DSP handle under dsp_lock without reopening the audio stream or BT thread */
        RenHdcDualSenseDsp *fresh = create_dsp(want_vol, s->wireless);
        if (fresh) {
            RenHdcDualSenseDsp *old = NULL;
            SDL_LockMutex(s->dsp_lock);
            old = s->dsp;
            s->dsp = fresh;
            s->dsp_vol = want_vol;
            SDL_UnlockMutex(s->dsp_lock);
            if (old && g_rh.ds_destroy) g_rh.ds_destroy(old);
        }
    }
    SDL_UnlockMutex(g_lock);
}

int nnpad_rh_is_claimed(SDL_JoystickID id) {
    if (!g_lock || !id || !g_rh.loaded) return 0;
    int claimed = 0;
    SDL_LockMutex(g_lock);
    int idx = find_slot_locked(id);
    if (idx >= 0) claimed = SDL_GetAtomicInt(&g_slots[idx].claimed) != 0;
    SDL_UnlockMutex(g_lock);
    return claimed;
}

int nnpad_rh_push(SDL_JoystickID id, int dev, float amp_low, float freq_low, float amp_high, float freq_high) {
    if (!g_lock || !id || !g_rh.loaded || dev < 0 || dev > 1) return 0;
    SDL_LockMutex(g_lock);
    int idx = find_slot_locked(id);
    if (idx < 0 || SDL_GetAtomicInt(&g_slots[idx].claimed) == 0) {
        SDL_UnlockMutex(g_lock);
        return 0;
    }
    DsSlot *s = &g_slots[idx];
    Uint64 now = SDL_GetTicksNS();

    SDL_LockMutex(s->dsp_lock);
    int handled = 0;
    if (s->dsp && g_rh.ds_set_half_target) {
        g_rh.ds_set_half_target(s->dsp, dev != 0, amp_low, freq_low, amp_high, freq_high);
        s->last_push_ns[dev] = now;
        s->active_vib[dev] = (amp_low > 0.0005f || amp_high > 0.0005f) ? 1 : 0;
        handled = 1;
    } else if (s->pro) {
        float al = amp_low * s->rumble_strength, ah = amp_high * s->rumble_strength;
        now = SDL_GetTicksNS();                    /* again under the lock, so the engine's time never runs backwards */
        g_rh.pro_push(s->pro, (int64_t)(now / 1000), dev != 0, al > 1.0f ? 1.0f : al, freq_low, ah > 1.0f ? 1.0f : ah, freq_high);
        s->last_push_ns[dev] = now;
        s->active_vib[dev] = al > 0.0f || ah > 0.0f;
        handled = 1;
    }
    SDL_UnlockMutex(s->dsp_lock);

    s->tri_sample[dev][0] = amp_low;
    s->tri_sample[dev][1] = freq_low;
    s->tri_sample[dev][2] = amp_high;
    s->tri_sample[dev][3] = freq_high;
    s->tri_fresh[dev] = 1;

    SDL_UnlockMutex(g_lock);
    return handled;
}

void nnpad_rh_silence(SDL_JoystickID id) {
    if (!g_lock || !id || !g_rh.loaded) return;
    SDL_LockMutex(g_lock);
    int idx = find_slot_locked(id);
    if (idx >= 0) {
        DsSlot *s = &g_slots[idx];
        SDL_LockMutex(s->dsp_lock);
        if (s->dsp && g_rh.ds_set_half_target) {
            g_rh.ds_set_half_target(s->dsp, false, 0.0f, 160.0f, 0.0f, 320.0f);
            g_rh.ds_set_half_target(s->dsp, true,  0.0f, 160.0f, 0.0f, 320.0f);
        } else if (s->pro) {
            int64_t now_us = (int64_t)(SDL_GetTicksNS() / 1000);
            for (int side = 0; side < 2; side++) g_rh.pro_push(s->pro, now_us, side != 0, 0.0f, 160.0f, 0.0f, 320.0f);
        }
        s->active_vib[0] = s->active_vib[1] = 0;
        SDL_UnlockMutex(s->dsp_lock);
        for (int side = 0; side < 2; side++) {
            s->tri_sample[side][0] = 0.0f; s->tri_sample[side][1] = 160.0f;
            s->tri_sample[side][2] = 0.0f; s->tri_sample[side][3] = 320.0f;
            s->tri_fresh[side] = 1;
        }
    }
    SDL_UnlockMutex(g_lock);
}

void nnpad_rh_input_state(SDL_JoystickID id, uint8_t l2_depth, uint8_t r2_depth, int other_l, int other_r) {
    if (!g_lock || !id || !g_rh.loaded) return;
    SDL_LockMutex(g_lock);
    int idx = find_slot_locked(id);
    if (idx >= 0) {
        g_slots[idx].trig_depth[0] = l2_depth;
        g_slots[idx].trig_depth[1] = r2_depth;
        g_slots[idx].other_action[0] = other_l ? 1 : 0;
        g_slots[idx].other_action[1] = other_r ? 1 : 0;
    }
    SDL_UnlockMutex(g_lock);
}

static void step_triggers_locked(DsSlot *s, Uint64 now_ns) {
    if (!g_rh.tri_update || !s->tri[0] || !s->tri[1]) return;
    if (now_ns - s->last_trig_ns < RH_TRIG_STEP_NS) return;
    s->last_trig_ns = now_ns;
    uint32_t now_ms = (uint32_t)(now_ns / 1000000ULL);

    for (int side = 0; side < 2; side++) {
        if (s->other_action[side] && g_rh.tri_note_action)
            g_rh.tri_note_action(s->tri[side], now_ms);
        int fresh = s->tri_fresh[side];
        s->tri_fresh[side] = 0;
        uint8_t eff11[11];
        int changed = g_rh.tri_update(s->tri[side], now_ms, s->trig_depth[side],
                                      s->tri_sample[side][0], s->tri_sample[side][1],
                                      s->tri_sample[side][2], s->tri_sample[side][3],
                                      fresh != 0, eff11);
        if (changed == 1) {
            if (s->wireless) {
                if (s->bt_report36) {
                    SDL_LockMutex(s->dsp_lock);
                    memcpy(s->bt_effect[side], eff11, 11);
                    s->bt_effect_set[side] = 1;
                    SDL_UnlockMutex(s->dsp_lock);
                }
            } else if (s->js && g_rh.hd_trigger_block) {
                uint8_t blk[RENHDRUM_DS5_EFFECTS_SIZE];
                if (g_rh.hd_trigger_block(side, eff11, blk) == RENHDRUM_OK)
                    SDL_SendJoystickEffect(s->js, blk, RENHDRUM_DS5_EFFECTS_SIZE);
            }
        }
    }
}

static int audio_dev_exists(SDL_AudioDeviceID target) {
    int count = 0;
    SDL_AudioDeviceID *devs = SDL_GetAudioPlaybackDevices(&count);
    int found = 0;
    if (devs) {
        for (int i = 0; i < count; i++) if (devs[i] == target) { found = 1; break; }
        SDL_free(devs);
    }
    return found;
}

void nnpad_rh_poll(void) {
    if (!g_lock || !g_rh.loaded) return;
    Uint64 now = SDL_GetTicksNS();

    SDL_LockMutex(g_lock);
    for (int i = 0; i < RH_MAX_SLOTS; i++) {
        DsSlot *s = &g_slots[i];
        if (s->used && s->pro && SDL_GetAtomicInt(&s->bt_failed) != 0) slot_stop_engine_locked(s);
        if (!s->used || !s->dsp) continue;

        if (!s->wireless) {
            /* Wired USB: retry late-enumerating 4-ch audio endpoint or recover if device disappeared */
            if (!s->audio_stream) {
                if (s->audio_attempts < RH_AUDIO_MAX_ATTEMPTS && now >= s->next_audio_retry_ns)
                    slot_try_open_usb_audio_locked(i);
            } else if (now >= s->next_audio_check_ns) {
                s->next_audio_check_ns = now + RH_AUDIO_CHECK_NS;
                if (!audio_dev_exists(s->audio_dev)) {
                    rh_say("nn::pad: DualSense USB audio device disappeared; releasing stream and retrying\n");
                    SDL_SetAtomicInt(&s->claimed, 0);
                    SDL_PauseAudioStreamDevice(s->audio_stream);
                    SDL_ClearAudioStream(s->audio_stream);
                    SDL_DestroyAudioStream(s->audio_stream);
                    s->audio_stream = NULL;
                    s->audio_dev = 0;
                    s->audio_attempts = 0;
                    s->next_audio_retry_ns = now + RH_AUDIO_RETRY_NS;
                }
            }
        } else {
            /* Bluetooth: reap worker cleanly if writes failed out */
            if (SDL_GetAtomicInt(&s->bt_failed) != 0 && s->bt_thread) {
                slot_stop_engine_locked(s);
                continue;
            }
        }

        if (SDL_GetAtomicInt(&s->claimed) != 0)
            step_triggers_locked(s, now);
    }
    SDL_UnlockMutex(g_lock);
}

int nnpad_rh_loaded(void) { return g_rh.loaded; }
uint32_t nnpad_rh_version(void) { return g_rh.ver; }

/* ================================================================ Self-test (exercises live RenHDrum DSP if loaded) */
int nnpad_rh_selftest(void) {
    if (!g_rh.loaded) return 0; /* Optional library not present: clean fallback */
    int fails = 0;

    /* 1. Verify ABI & DualSense classification */
    if (!RENHDRUM_ABI_COMPATIBLE(g_rh.ver)) fails++;
    if (!is_dualsense_device(SONY_VID, DUALSENSE_PID) || !is_dualsense_device(SONY_VID, DUALSENSE_EDGE_PID)) fails++;
    if (is_dualsense_device(NINTENDO_VID, SWITCH_PRO_PID)) fails++; /* Switch Pro must not classify as DualSense */

    /* 2. Verify USB 4-channel synthesis produces real non-zero VCM output on channels 2 & 3 */
    RenHdcDualSenseDsp *dsp = create_dsp(100, 0);
    if (!dsp) return fails + 1;
    g_rh.ds_set_half_target(dsp, false, 0.8f, 160.0f, 0.4f, 320.0f);
    g_rh.ds_set_half_target(dsp, true,  0.6f, 160.0f, 0.3f, 320.0f);
    float pcm[RH_DS_CHUNK_FRAMES * 4];
    memset(pcm, 0, sizeof(pcm));
    int rc = g_rh.ds_fill_f32(dsp, pcm, RH_DS_CHUNK_FRAMES);
    float peak_l = 0.0f, peak_r = 0.0f;
    for (int i = 0; i < RH_DS_CHUNK_FRAMES; i++) {
        float al = fabsf(pcm[i * 4 + 2]), ar = fabsf(pcm[i * 4 + 3]);
        if (al > peak_l) peak_l = al;
        if (ar > peak_r) peak_r = ar;
    }
    if (rc < 0 || peak_l < 0.01f || peak_r < 0.01f) fails++;

    /* 3. Verify Bluetooth 0x36 combined report generation when available */
    if (g_rh.ds_build_bt36_report) {
        uint8_t rep36[RENHDRUM_DS5_BT36_REPORT_SIZE];
        memset(rep36, 0, sizeof(rep36));
        int r36 = g_rh.ds_build_bt36_report(dsp, NULL, 0, rep36);
        if (r36 != 1 || rep36[0] != 0x36) fails++;
    }

    /* 4. Verify speaker & trigger 47-byte blocks when available */
    if (g_rh.hd_speaker_block && g_rh.hd_trigger_block) {
        uint8_t blk[RENHDRUM_DS5_EFFECTS_SIZE];
        if (g_rh.hd_speaker_block(1, blk) != RENHDRUM_OK || g_rh.hd_speaker_block(0, blk) != RENHDRUM_OK) fails++;
        if (g_rh.hd_trigger_block(0, NULL, blk) != RENHDRUM_OK || g_rh.hd_trigger_block(1, NULL, blk) != RENHDRUM_OK) fails++;
    }

    g_rh.ds_destroy(dsp);

    /* 5. Switch Pro, wired and Bluetooth: each side gets its own packet, and the pad comes to rest */
    for (int wireless = 0; wireless < 2; wireless++) {
        RenHdcEngine *e = create_pro(wireless);
        if (!e) { fails++; continue; }
        uint8_t pkt[10], on[10] = {0}, off[10] = {0};
        for (int64_t us = 1000000; us < 1600000; us += 1000) {
            float a = us < 1300000 ? 0.5f : 0.0f;
            if (us % 5000 == 0) {
                g_rh.pro_push(e, us, false, a, 160.0f, a, 320.0f);
                g_rh.pro_push(e, us, true, 0.0f, 160.0f, a, 250.0f);
            }
            if (g_rh.pro_tick(e, us, pkt) == 1) memcpy(a > 0.0f ? on : off, pkt, sizeof(pkt));
        }
        g_rh.pro_destroy(e);
        if (on[0] != 0x10 || !memcmp(on + 2, k_pro_rest + 2, 4) || !memcmp(on + 6, k_pro_rest + 6, 4) || !memcmp(on + 2, on + 6, 4)) fails++;
        if (off[0] != 0x10 || memcmp(off + 2, k_pro_rest + 2, 8)) fails++;
    }
    return fails;
}
#endif

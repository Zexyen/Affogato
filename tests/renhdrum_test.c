/* Standalone test of runtime/nnpad_renhdrum.c (DualSense HD Rumble translation via RenHDrum).
 * Covers: missing library fallback, AG_RENHDRUM=0 kill switch, ABI-incompatible mock rejection,
 * missing-export mock rejection, and (when AG_TEST_RENHDRUM_SO is provided) live RenHDrum v0.8.0
 * dynamic loading, device classification, USB 4-ch 48 kHz VCM waveform synthesis, Bluetooth 0x36
 * combined report generation, and 47-byte speaker/trigger block encoding.
 *
 * Build & run:
 *   clang -O2 -Wall -Wextra -D_GNU_SOURCE -D'__declspec(x)=' -Iruntime/posix -Iruntime \
 *         tests/renhdrum_test.c runtime/nnpad_renhdrum.c runtime/plat_audio_sdl.c runtime/plat_posix.c -lSDL3 -lm -ldl -o /tmp/renhdrum_test
 *   AG_TEST_RENHDRUM_SO=~/.cache/renhdrum/librenhdrum.so /tmp/renhdrum_test */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <SDL3/SDL.h>
#include "third_party/renhdrum.h"
#include "nnpad_renhdrum.h"

static int compile_mock(const char *c_path, const char *so_path, const char *code) {
    FILE *f = fopen(c_path, "wb");
    assert(f != NULL);
    fputs(code, f);
    fclose(f);
    char cmd[1024];
    snprintf(cmd, sizeof(cmd), "clang -shared -fPIC -O2 %s -o %s", c_path, so_path);
    return system(cmd) == 0;
}

int main(void) {
    assert(SDL_Init(SDL_INIT_GAMEPAD | SDL_INIT_JOYSTICK | SDL_INIT_EVENTS));

    /* 1. Missing library degrades cleanly */
    setenv("AG_RENHDRUM_LIB", "/nonexistent/path/librenhdrum_missing.so", 1);
    unsetenv("AG_RENHDRUM");
    nnpad_rh_init(1);
    assert(nnpad_rh_loaded() == 0);
    assert(nnpad_rh_version() == 0);
    assert(nnpad_rh_selftest() == 0);
    assert(nnpad_rh_is_claimed(1) == 0);
    assert(nnpad_rh_push(1, 0, 0.5f, 160.0f, 0.5f, 320.0f) == 0);
    nnpad_rh_shutdown();

    /* 2. ABI-incompatible mock library (0x000700 < RENHDRUM_VERSION 0x000800) is rejected & unloaded */
    const char *bad_abi_c = "/tmp/ag_mock_rh_bad_abi.c";
    const char *bad_abi_so = "/tmp/ag_mock_rh_bad_abi.so";
    assert(compile_mock(bad_abi_c, bad_abi_so,
        "#include <stdint.h>\n#include <stdbool.h>\n#include <stddef.h>\n"
        "uint32_t renhdrum_version(void) { return 0x000700u; }\n"
        "void *renhdrum_dualsense_dsp_create(int32_t v, bool c) { (void)v; (void)c; return (void*)1; }\n"
        "void renhdrum_dualsense_dsp_destroy(void *d) { (void)d; }\n"
        "int32_t renhdrum_dualsense_dsp_set_half_target(void *d, bool r, float a, float b, float c, float e) { (void)d;(void)r;(void)a;(void)b;(void)c;(void)e; return 0; }\n"
        "int32_t renhdrum_dualsense_dsp_fill_f32(void *d, float *o, size_t n) { (void)d;(void)o;(void)n; return 0; }\n"));
    setenv("AG_RENHDRUM_LIB", bad_abi_so, 1);
    nnpad_rh_init(1);
    assert(nnpad_rh_loaded() == 0);
    nnpad_rh_shutdown();
    remove(bad_abi_c);
    remove(bad_abi_so);

    /* 3. Missing required exports mock library is rejected & unloaded */
    const char *miss_c = "/tmp/ag_mock_rh_missing.c";
    const char *miss_so = "/tmp/ag_mock_rh_missing.so";
    assert(compile_mock(miss_c, miss_so,
        "#include <stdint.h>\n"
        "uint32_t renhdrum_version(void) { return 0x000800u; }\n"));
    setenv("AG_RENHDRUM_LIB", miss_so, 1);
    nnpad_rh_init(1);
    assert(nnpad_rh_loaded() == 0);
    nnpad_rh_shutdown();
    remove(miss_c);
    remove(miss_so);

    /* 4. Real RenHDrum v0.8.0 library (if supplied via AG_TEST_RENHDRUM_SO) */
    const char *real_so = getenv("AG_TEST_RENHDRUM_SO");
    if (real_so && real_so[0]) {
        /* 4a. AG_RENHDRUM=0 kill switch must prevent loading even when library exists */
        setenv("AG_RENHDRUM_LIB", real_so, 1);
        setenv("AG_RENHDRUM", "0", 1);
        nnpad_rh_init(1);
        assert(nnpad_rh_loaded() == 0);
        nnpad_rh_shutdown();

        /* 4b. Normal load: ABI check, DualSense classification, USB 4-ch synthesis, BT 0x36 report, speaker/trigger blocks */
        unsetenv("AG_RENHDRUM");
        nnpad_rh_init(0);
        assert(nnpad_rh_loaded() == 1);
        assert(RENHDRUM_ABI_COMPATIBLE(nnpad_rh_version()));
        assert(nnpad_rh_selftest() == 0);
        nnpad_rh_poll();
        nnpad_rh_shutdown();
        assert(nnpad_rh_loaded() == 0);
        printf("renhdrum_test: PASS (including live RenHDrum 0x%06x DSP + BT 0x36 + blocks)\n", (unsigned)RENHDRUM_VERSION);
    } else {
        printf("renhdrum_test: PASS (fallback & mock ABI checks; set AG_TEST_RENHDRUM_SO for live DSP checks)\n");
    }

    SDL_Quit();
    return 0;
}

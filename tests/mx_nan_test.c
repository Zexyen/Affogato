/* runtime/mx_translate.c, [Hotel Luigi #232]: Maxwell float / NaN / FMZ / .SAT semantics on Vulkan:
 *   - FMNMX drops a single NaN operand (IEEE-754 minNum / maxNum via mx_fmin / mx_fmax) instead of GLSL min / max
 *     (SPIR-V FMin / FMax, undefined on NaN; a temporal AA resolve may feed 0.0 * (1.0 / 0.0) = NaN into FMNMX for
 *     constant YCoCg channels and skips AABB history clamping if FMax returns NaN). Constant PT / !PT predicates
 *     also emit direct mx_fmin / mx_fmax calls without dead ternary branches.
 *   - .SAT (fres, hres, F2F.SAT, IPA.SAT) flushes NaN and -0.0 to +0.0 via mx_sat / mx_sat2 instead of FClamp.
 *   - FFMA.FMZ.SAT, HMUL2.FMZ.SAT, and HFMA2.FMZ.SAT keep the FMZ 0 * x = 0 check even when .SAT is set.
 *   - MxIn.no_fc omits SPV_KHR_float_controls capability 4466 when unsupported or disabled.
 *   clang -O2 -Wall -I runtime tests/mx_nan_test.c runtime/mx_translate.c -ldl -lm -o build/mx_nan_test */
#include <dlfcn.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "mx_translate.h"

static uint32_t f2u(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
static float u2f(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }
static float c_mx_fmin(float a, float b) { return isnan(a) ? b : (isnan(b) ? a : (a < b ? a : b)); }
static float c_mx_fmax(float a, float b) { return isnan(a) ? b : (isnan(b) ? a : (a > b ? a : b)); }
static float c_mx_sat(float f) { return isnan(f) || f <= 0.0f ? 0.0f : (f >= 1.0f ? 1.0f : f); }

int main(void) {
    int ok = 1;
    uint8_t code[0x50 + 8 * 16];
    uint64_t w[16];
    for (int i = 0; i < 16; i++) w[i] = (i & 3) == 0 ? 0 : (0x50b0000000000f00ull | 7ull << 16); /* NOP */

    /* Group 1 (words 1..3): FMNMX min (PT), FMNMX max (!PT), FMNMX dynamic predicate (p0) */
    w[1] = 0x5c60000000000000ull | 7ull << 16 | 0 | 1ull << 8 | 2ull << 20 | 7ull << 39;                     /* FMNMX R0, R1, R2, PT */
    w[2] = 0x5c60000000000000ull | 7ull << 16 | 3 | 1ull << 8 | 2ull << 20 | 7ull << 39 | 1ull << 42;        /* FMNMX R3, R1, R2, !PT */
    w[3] = 0x5c60000000000000ull | 7ull << 16 | 4 | 1ull << 8 | 2ull << 20 | 0ull << 39;                     /* FMNMX R4, R1, R2, P0 */

    /* Group 2 (words 5..7): FADD.SAT, FFMA.FMZ.SAT, F2F.F32.F32.SAT */
    w[5] = 0x5c58000000000000ull | 7ull << 16 | 5 | 1ull << 8 | 2ull << 20 | 1ull << 50;                     /* FADD.SAT R5, R1, R2 */
    w[6] = 0x5980000000000000ull | 7ull << 16 | 6 | 1ull << 8 | 2ull << 20 | 3ull << 39 | 1ull << 50 | 2ull << 53; /* FFMA.FMZ.SAT R6, R1, R2, R3 */
    w[7] = 0x5ca8000000000000ull | 7ull << 16 | 7 | 2ull << 8 | 2ull << 10 | 1ull << 20 | 1ull << 50;        /* F2F.F32.F32.SAT R7, R1 */

    /* Group 3 (words 9..11): IPA.SAT, HMUL2.FMZ.SAT, HFMA2.FMZ.SAT */
    w[9]  = 0xe000000000000000ull | 7ull << 16 | 8 | 255ull << 8 | 0x20ull << 30 | 1ull << 51;               /* IPA.SAT R8, a[0x80] */
    w[10] = 0x5d08000000000000ull | 7ull << 16 | 9 | 1ull << 8 | 2ull << 20 | 1ull << 32 | 2ull << 39;       /* HMUL2.FMZ.SAT R9, R1, R2 */
    w[11] = 0x5d00000000000000ull | 7ull << 16 | 10 | 1ull << 8 | 2ull << 20 | 3ull << 39 | 1ull << 32 | 2ull << 37; /* HFMA2.FMZ.SAT R10, R1, R2, R3 */

    /* Group 4 (word 13): EXIT */
    w[13] = 0xe30000000000000full | 7ull << 16;

    memset(code, 0, sizeof code);
    uint32_t omap = 0xfu;
    memcpy(code + 0x48, &omap, 4);
    memcpy(code + 0x50, w, sizeof w);

    MxIn in; MxOut out;
    memset(&in, 0, sizeof in); memset(&out, 0, sizeof out);
    in.stage = MX_FRAGMENT; in.code = code; in.code_len = sizeof code; in.target = 1;
    mx_translate(&in, &out);
    if (!out.glsl) {
        printf("translate failed: %s %s\n", out.op, out.why);
        return 1;
    }

    int glsl_ok =
        strstr(out.glsl, "spirv_execution_mode(extensions = [\"SPV_KHR_float_controls\"], capabilities = [4466], 4461, 32);") != NULL &&
        strstr(out.glsl, "float mx_fmin(float a, float b) { return isnan(a) ? b : (isnan(b) ? a : min(a, b)); }") != NULL &&
        strstr(out.glsl, "float mx_fmax(float a, float b) { return isnan(a) ? b : (isnan(b) ? a : max(a, b)); }") != NULL &&
        strstr(out.glsl, "float mx_sat(float f) { return isnan(f) || f <= 0.0 ? 0.0 : (f >= 1.0 ? 1.0 : f); }") != NULL &&
        strstr(out.glsl, "vec2 mx_sat2(vec2 h) { return vec2(mx_sat(h.x), mx_sat(h.y)); }") != NULL &&
        /* Direct PT / !PT FMNMX without dead true ? / false ? ternary, plus predicated p0 ? mx_fmin : mx_fmax */
        strstr(out.glsl, "float f = mx_fmin((F(r1)), (F(r2))); r0 = U(f);") != NULL &&
        strstr(out.glsl, "float f = mx_fmax((F(r1)), (F(r2))); r3 = U(f);") != NULL &&
        strstr(out.glsl, "float f = p0 ? mx_fmin((F(r1)), (F(r2))) : mx_fmax((F(r1)), (F(r2))); r4 = U(f);") != NULL &&
        !strstr(out.glsl, "true ? ") && !strstr(out.glsl, "false ? ") &&
        /* FFMA.FMZ.SAT preserves FMZ check AND saturates with mx_sat */
        strstr(out.glsl, "float f = (((F(r1)) == 0.0 || (F(r2)) == 0.0) ? (F(r3)) : fma((F(r1)), (F(r2)), (F(r3)))); f = mx_sat(f); r6 = U(f);") != NULL &&
        /* HMUL2.FMZ.SAT and HFMA2.FMZ.SAT preserve mix(..., ma.x == 0.0 || mb.x == 0.0) AND saturate with mx_sat2 */
        strstr(out.glsl, "vec2 h = ma * mb; h = mix(h, vec2(0.0), bvec2(ma.x == 0.0 || mb.x == 0.0, ma.y == 0.0 || mb.y == 0.0)); h = mx_sat2(h);") != NULL &&
        strstr(out.glsl, "vec2 h = fma(ma, mb, mc); h = mix(h, mc, bvec2(ma.x == 0.0 || mb.x == 0.0, ma.y == 0.0 || mb.y == 0.0)); h = mx_sat2(h);") != NULL &&
        /* No float/half .SAT path uses clamp(..., 0.0, 1.0) */
        !strstr(out.glsl, "clamp(f, 0.0, 1.0)") && !strstr(out.glsl, "clamp(h, 0.0, 1.0)");
    if (!glsl_ok) {
        puts("GLSL check failed:");
        puts(out.glsl);
        ok = 0;
    }

    /* Optional live SPIR-V compilation check if libag_glslang.so is built */
    void *dl = dlopen("build/libag_glslang.so", RTLD_NOW);
    if (!dl) dl = dlopen("prebuilt/linux-x86_64/libag_glslang.so", RTLD_NOW);
    if (dl) {
        int (*to_spv)(int, const char *, uint32_t **, size_t *, char *, size_t) = dlsym(dl, "ag_glsl_to_spirv");
        void (*spv_free)(uint32_t *) = dlsym(dl, "ag_spirv_free");
        if (to_spv && spv_free) {
            uint32_t *words = NULL; size_t bytes = 0; char err[512] = "";
            if (!to_spv(1, out.glsl, &words, &bytes, err, sizeof err) || !words || bytes < 20) {
                printf("glslang compile failed: %s\n", err);
                ok = 0;
            } else {
                spv_free(words);
            }
        }
        dlclose(dl);
    }
    free(out.glsl);

    /* [Hotel Luigi #131] an integer colour target (MxIn.int_out) gets the registers' bits, a float one stays as it was */
    MxOut out_int;
    memset(&out_int, 0, sizeof out_int);
    in.int_out = 1;
    mx_translate(&in, &out_int);
    if (!out_int.glsl || !strstr(out_int.glsl, "out uvec4 frag0;") || !strstr(out_int.glsl, "frag0 = uvec4(r0, r1, r2, r3);")) {
        puts("int_out check failed");
        if (out_int.glsl) puts(out_int.glsl);
        ok = 0;
    }
    free(out_int.glsl);
    in.int_out = 0;

    /* MxIn.no_fc omits SPV_KHR_float_controls */
    MxOut out_np0;
    memset(&out_np0, 0, sizeof out_np0);
    in.no_fc = 1;
    mx_translate(&in, &out_np0);
    if (!out_np0.glsl || strstr(out_np0.glsl, "SPV_KHR_float_controls") || strstr(out_np0.glsl, "4466")) {
        puts("no_fc check failed");
        if (out_np0.glsl) puts(out_np0.glsl);
        ok = 0;
    }
    free(out_np0.glsl);

    /* Verify exact helper semantics on NaN, Inf, and -0.0 */
    float qnan = u2f(0x7fc00000u), pinf = u2f(0x7f800000u), nzero = u2f(0x80000000u);
    if (c_mx_fmax(498.0f, qnan) != 498.0f || c_mx_fmax(qnan, 498.0f) != 498.0f ||
        c_mx_fmin(0.25f, qnan) != 0.25f || c_mx_fmin(qnan, 0.25f) != 0.25f ||
        !isnan(c_mx_fmax(qnan, qnan)) || !isnan(c_mx_fmin(qnan, qnan)) ||
        f2u(c_mx_sat(qnan)) != 0u || f2u(c_mx_sat(nzero)) != 0u ||
        c_mx_sat(-5.0f) != 0.0f || c_mx_sat(pinf) != 1.0f || c_mx_sat(0.75f) != 0.75f) {
        puts("helper math check failed");
        ok = 0;
    }

    printf("mx_nan_test: %s\n", ok ? "ok" : "FAILED");
    return !ok;
}

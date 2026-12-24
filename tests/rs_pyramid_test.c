/* runtime/rs_pyramid.h: every size of the game's dynamic resolution keeps its depth levels, and nothing else is caught.
 * clang -O2 -Wall -I runtime tests/rs_pyramid_test.c -o build/rs_pyramid_test */
#include <stdio.h>
#include "rs_pyramid.h"

static int bad;
static void check(const char *what, int ok) { if (!ok) { printf("FAILED: %s\n", what); bad = 1; } }

int main(void) {
    enum { F = RS_PYRAMID_FORMAT, R11G11B10F = 0x3f };
    static const int half[][2] = {{800, 448}, {720, 408}, {680, 384}, {640, 360}, {512, 288}};      /* of 1600x896 .. 1024x576 */
    for (unsigned i = 0; i < sizeof half / sizeof half[0]; i++) {
        int w = half[i][0], h = half[i][1];
        check("the 1/4 level", rs_pyramid_next(F, w, h, 0, F, w / 2, h / 2));
        check("the 1/8 level", rs_pyramid_next(F, w / 2, h / 2, 0, F, w / 4, h / 4));
    }
    check("an odd size rounded down", rs_pyramid_next(F, 280, 157, 0, F, 140, 78));
    check("an odd size rounded up", rs_pyramid_next(F, 280, 157, 0, F, 140, 79));
    check("fs1727: a UV, not the pixel position", !rs_pyramid_next(F, 640, 360, 1, F, 320, 180));
    check("fs1697: the blur chain's format", !rs_pyramid_next(R11G11B10F, 720, 408, 0, R11G11B10F, 360, 204));
    check("the target's format", !rs_pyramid_next(F, 720, 408, 0, R11G11B10F, 360, 204));
    check("the clouds' target is not half the image", !rs_pyramid_next(F, 720, 408, 0, F, 520, 360));
    check("the same size", !rs_pyramid_next(F, 720, 408, 0, F, 720, 408));
    check("two levels down", !rs_pyramid_next(F, 720, 408, 0, F, 180, 102));
    {   /* from Hotel Luigi #245: the bloom pyramid above 1.0 */
        enum { B = R11G11B10F };
        static const struct { int bw, bh, l[5][2]; const char *name; } p[] = {
            {1920, 1080, {{960, 540}, {480, 270}, {240, 135}, {120, 67}, {60, 33}}, "docked bloom"},
            {1280, 720, {{640, 360}, {320, 180}, {160, 90}, {80, 45}, {40, 22}}, "handheld bloom"},
            {1920, 1080, {{864, 486}, {432, 243}, {216, 121}, {108, 60}, {54, 30}}, "dynamic resolution bloom"}};
        for (int k = 0; k < 3; k++) for (int i = 0; i < 5; i++) {
            int w = p[k].l[i][0], h = p[k].l[i][1];
            check(p[k].name, rs_bloom_target_ok(B, B, w, h, p[k].bw, p[k].bh) == (i > 0));      /* not the half-size level */
            check(p[k].name, rs_bloom_next(B, B, w, h, B, w, h, p[k].bw, p[k].bh) == (i > 0));
            if (i + 1 < 5) check(p[k].name, rs_bloom_next(B, B, w, h, B, p[k].l[i + 1][0], p[k].l[i + 1][1], p[k].bw, p[k].bh));
        }
        check("bloom: the full-size scene", !rs_bloom_target_ok(B, B, 1920, 1080, 1920, 1080));
        check("bloom: another format", !rs_bloom_target_ok(B, F, 480, 270, 1920, 1080));
        check("bloom: a 4:1 step", !rs_bloom_next(B, B, 960, 540, B, 240, 135, 1920, 1080));
        check("bloom: an upsample", !rs_bloom_next(B, B, 60, 33, B, 120, 67, 1920, 1080));
        check("bloom: another source format", !rs_bloom_next(B, F, 960, 540, B, 480, 270, 1920, 1080));
    }
    if (!bad) printf("rs_pyramid: ok\n");
    return bad;
}

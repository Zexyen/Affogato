/* Unit test for runtime/aspect_shape.h (another picture shape than 16:9). Build: tests/run.sh aspect_shape */
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include "aspect_shape.h"

static int is(float a, int taller, uint32_t w, uint32_t h, uint32_t ww, uint32_t wh) { aspect_dims(a, taller, &w, &h); return w == ww && h == wh; }
int main(void) {
    assert(is(0.0f, 0, 1600, 900, 1600, 900));
    assert(is(21.0f / 9.0f, 0, 1600, 900, 2100, 900) && is(3440.0f / 1440.0f, 1, 1280, 720, 1720, 720) && is(32.0f / 9.0f, 0, 1600, 900, 3200, 900));
    assert(is(1.6f, 0, 1600, 900, 1440, 900) && is(1.6f, 1, 1600, 900, 1600, 1000) && is(1.6f, 1, 1280, 720, 1280, 800));
    assert(aspect_mem(0.0f) == 1.0 && fabs(aspect_mem(32.0f / 9.0f) - 2.0) < 1e-6 && fabs(aspect_mem(1.6f) - 10.0 / 9.0) < 1e-6);
    for (double x = 0.0; x < 1.45; x += 0.01) assert(fabs(aspect_tan(x) - tan(x)) < 1e-9 * (1.0 + tan(x)));
    for (double x = 0.0; x < 20.0; x += 0.01) assert(fabs(aspect_atan(x) - atan(x)) < 1e-12);
    assert(aspect_fov_y(0.0f, 1.0f) == 1.0f && aspect_fov_y(2.37f, 1.0f) == 1.0f);
    float f = aspect_fov_y(1.6f, 1.0f);                    /* narrower: the same angle across as at 16:9 */
    assert(f > 1.0f && fabs(tan(f / 2) * 1.6 - tan(0.5) * 16.0 / 9.0) < 1e-6);
    float l, r, t, b;
    aspect_ortho(0.0f, 1280, 720, &l, &r, &t, &b); assert(l == 0 && r == 1280 && t == 0 && b == 720);
    aspect_ortho(32.0f / 9.0f, 1280, 720, &l, &r, &t, &b); assert(l == -640 && r == 1920 && t == 0 && b == 720);
    aspect_ortho(1.6f, 1280, 720, &l, &r, &t, &b); assert(l == 0 && r == 1280 && fabsf(t + 40) < 1e-3f && fabsf(b - 760) < 1e-3f);
    setenv("RECOMPS_ASPECT", "2.333333", 1);
    assert(fabsf(aspect_want() - 2.333333f) < 1e-6f);
    printf("aspect_shape: all checks passed\n");
    return 0;
}

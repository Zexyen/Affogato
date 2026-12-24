/* Another picture shape than 16:9, the arithmetic of it, for a game's host overrides (from Storybook #6, #33). graphics.ini's
 * aspect_ratio arrives as RECOMPS_ASPECT, the screen's width / height, before the game starts; a game that takes it says how in
 * games/<slug>/runtime/game_options.h (GAME_HAS_ASPECT). Wider than 16:9 shows more at the sides, narrower more above and below.
 * Pure functions with no libm call: the game library links none. */
#ifndef ASPECT_SHAPE_H
#define ASPECT_SHAPE_H
#include <stdint.h>
#include <stdlib.h>

/* the shape asked for, 0 = the game's own 16:9 (as nvn_vk_draw.c rs_aspect reads it) */
static inline float aspect_want(void) {
    static float a = -1.0f;
    if (a < 0.0f) {
        const char *e = getenv("RECOMPS_ASPECT");
        float v = e ? (float)atof(e) : 0.0f, d = v - 16.0f / 9.0f;
        a = !(v >= 0.25f && v <= 8.0f) || (d < 0.005f && d > -0.005f) ? 0.0f : v;
    }
    return a;
}
/* The game's 16:9 screen size *w x *h in shape a (0: left as it is), in steps of 4. Wider: the height stays (1600x900 ->
 * 2100x900 at 21:9). Narrower: the height stays too (1440x900 at 16:10), or with taller (GAME_ASPECT_TALLER) the width
 * (1600x1000). For the window texture's size and crop, and whatever pool of targets the game makes for it. */
static inline void aspect_dims(float a, int taller, uint32_t *w, uint32_t *h) {
    if (a <= 0.0f) return;
    if (a < 16.0f / 9.0f && taller) *h = (uint32_t)((double)*w / a + 2.0) & ~3u;
    else *w = (uint32_t)((double)*h * a + 2.0) & ~3u;
}
/* how many times as large a heap of screen-sized targets gets (runtime/r2_imports.c aspect_extra tells the game of the memory) */
static inline double aspect_mem(float a) { return a <= 0.0f ? 1.0 : a > 16.0f / 9.0f ? a * 9.0 / 16.0 : 16.0 / 9.0 / a; }

static inline double aspect_tan(double x) {      /* 0 .. 1.5 */
    double f = 19.0, x2 = x * x;
    for (int k = 17; k >= 1; k -= 2) f = k - x2 / f;
    return x / f;
}
static inline double aspect_atan(double x) {     /* 0 .. */
    double inv = x > 1.0 ? 1.0 : 0.0, u = inv ? 1.0 / x : x, sum = 0.0, t;
    u = u / (1.0 + __builtin_sqrt(1.0 + u * u));      /* the half angle: at most tan(pi / 8) */
    t = u;
    for (int k = 0; k < 16; k++) { sum += t / (2 * k + 1); t *= -u * u; }
    return inv ? 1.5707963267948966 - 2.0 * sum : 2.0 * sum;
}
/* A camera's vertical field of view (radians) in shape a: the game's own at 16:9 and wider, where the projection's aspect alone
 * shows more at the sides; narrower it opens until the sides show what they do at 16:9. Give the game's culling frustum the
 * same two values, and leave square cameras (shadow maps, reflections) alone. */
static inline float aspect_fov_y(float a, float fov) {
    if (a <= 0.0f || a >= 16.0f / 9.0f || !(fov > 0.01f && fov < 2.8f)) return fov;
    float f = (float)(2.0 * aspect_atan(aspect_tan(fov * 0.5) * (16.0 / 9.0) / a));
    return f > 2.95f ? 2.95f : f;
}
/* The rectangle of a 2D interface laid out on w x h (1280x720) that fills the screen in shape a, left, right, top, bottom:
 * [-pad, w + pad] x [0, h] when wider. As the ortho projection it keeps the interface and movies in a 16:9 area in the middle
 * (hud_area = 16:9); with hud_area = screen the corners' pieces are moved outwards by *r - w and *b - h. */
static inline void aspect_ortho(float a, float w, float h, float *l, float *r, float *t, float *b) {
    float px = a > 16.0f / 9.0f ? (h * a - w) * 0.5f : 0.0f, py = a > 0.0f && a < 16.0f / 9.0f ? (w / a - h) * 0.5f : 0.0f;
    *l = -px; *r = w + px; *t = -py; *b = h + py;
}
#endif

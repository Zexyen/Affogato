/* runtime/fps_counters.h: listed frame counters keep the game's time at any frame rate; before the first tick, and for a one-off
 * visit, they move as made.   clang -O2 -Wall -I runtime tests/fps_counters_test.c -o build/fps_counters_test */
#include <math.h>
#include "fps_counters.h"

static Ctx c;
static int bad;
static void check(const char *what, int ok) { if (!ok) { printf("FAILED: %s\n", what); bad = 1; } }

int main(void) {
    check("before the first tick: as made", fps_ci(&c, 1, 1, 5, 3, -1) == 3 && fps_cf(&c, 1, 2, 5.0f, 1) == 1 && fps_fs(&c, 1, 3) == 1.0f);
    static const int rates[] = {30, 45, 60, 90, 120, 144, 240, 960};
    for (int i = 0; i < 8; i++) {
        int hz = rates[i], up = 0, visits = 0;
        uint64_t f = 0x100u * (unsigned)(i + 1);          /* fields not seen before */
        uint32_t down = 120;
        float fdown = 120.0f, x = 0.0f;
        while (down || fdown > 0.0f) {                    /* two seconds of 60 Hz frames, whatever the rate */
            fps_counters_tick(&c, 60.0f / (float)hz);
            if (down) { down -= fps_ci(&c, 0x10, f, down, 1, -1); up += (int)fps_ci(&c, 0x20, f + 8, (uint32_t)up, 1, 1); }
            if (fdown > 0.0f) fdown -= (float)fps_cf(&c, 0x30, f + 16, fdown, -1);
            x += 0.5f * fps_fs(&c, 0x40, f + 24);
            float again = fps_fs(&c, 0x40, f + 24);
            check("a second visit in one update takes the same factor", visits == 0 ? again == 1.0f : again == 60.0f / (float)hz);
            if (++visits > 3000) break;
        }
        double secs = (double)visits / hz;
        printf("  %3d fps: 120 frames counted down in %.3f s, up %d, moved %.2f\n", hz, secs, up, x);
        check("a countdown of 120 frames takes 2 seconds", fabs(secs - 2.0) <= 0.07 && down == 0 && fdown == 0.0f);
        check("a motion covers the same distance", fabsf(x - 60.0f) <= 1.1f);
        check("an up-counter moves at most 1 a visit", hz < 60 ? up == visits : abs(up - 120) <= 1);
    }
    fps_counters_tick(&c, 0.25f); fps_counters_tick(&c, 0.25f);
    check("a one-off visit moves as made", fps_ci(&c, 0x50, 0x9000, 10, 2, -1) == 2 && fps_fs(&c, 0x51, 0x9000) == 1.0f);
    fps_counters_tick(&c, 4.0f);
    check("a countdown never passes 0", fps_ci(&c, 0x50, 0x9000, 2, 2, -1) == 2);
    fps_counters_tick(&c, 0.25f);
    check("at 0 the stock step", fps_ci(&c, 0x50, 0x9000, 0, 2, -1) == 2);
    if (!bad) printf("fps_counters: ok\n");
    return bad;
}

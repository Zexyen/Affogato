/* Unit test for runtime/mouse_spin.h (circular mouse motion -> a spun stick).
 *   clang -O2 -Wall -I runtime tests/mouse_spin_test.c -lm -o /tmp/mouse_spin_test && /tmp/mouse_spin_test */
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include "mouse_spin.h"

static int feed_circle(MouseSpin *s, double radius, double duration, int fps, int dir, float sens, double turns) {
    int steps = (int)round(duration * fps);
    if (steps < 4) steps = 4;
    double dt = duration / steps;
    int fired = 0;
    double prev_x = radius, prev_y = 0.0;
    for (int i = 1; i <= steps; i++) {
        double a = dir * turns * 2.0 * MOUSE_SPIN_PI * (double)i / (double)steps;
        double x = radius * cos(a), y = radius * sin(a);
        if (mouse_spin_update(s, x - prev_x, y - prev_y, dt, sens)) fired = 1;
        prev_x = x; prev_y = y;
    }
    return fired;
}

int main(void) {
    MouseSpin s;

    /* 1. CW and CCW circles work identically across 30, 60, 120, and 240 fps */
    static const int rates[] = {30, 60, 120, 240};
    for (size_t i = 0; i < sizeof rates / sizeof rates[0]; i++) {
        int fps = rates[i];
        mouse_spin_reset(&s);
        assert(feed_circle(&s, 80.0, 0.24, fps, +1, 1.0f, 1.0) == 1);
        assert(mouse_spin_active(&s));
        /* hold lasts ~MOUSE_SPIN_HOLD then expires cleanly when mouse stops */
        double dt = 1.0 / fps;
        for (int k = 0; k < (int)(fps * 0.40); k++) mouse_spin_update(&s, 0.0, 0.0, dt, 1.0f);
        assert(!mouse_spin_active(&s));

        mouse_spin_reset(&s);
        assert(feed_circle(&s, 80.0, 0.24, fps, -1, 1.0f, 1.0) == 1);
        assert(mouse_spin_active(&s));
    }

    /* 2. Tight fast wrist circle (small radius) still triggers */
    mouse_spin_reset(&s);
    assert(feed_circle(&s, 30.0, 0.20, 60, +1, 1.0f, 1.0) == 1);

    /* 3. Sloppy square-like hand circle (right, down, left, up) triggers */
    mouse_spin_reset(&s);
    assert(mouse_spin_update(&s, 50, 0, 0.04, 1.0f) == 0);
    assert(mouse_spin_update(&s, 0, 50, 0.04, 1.0f) == 0);
    assert(mouse_spin_update(&s, -50, 0, 0.04, 1.0f) == 0);
    assert(mouse_spin_update(&s, 0, -50, 0.04, 1.0f) == 1);

    /* 4. Continuous circling keeps spin active without dropping out */
    mouse_spin_reset(&s);
    int ever_dropped = 0, started = 0;
    double prev_x = 80.0, prev_y = 0.0;
    for (int i = 1; i <= 72; i++) { /* 1.2 s at 60 fps = 4 full circles */
        double a = 4.0 * 2.0 * MOUSE_SPIN_PI * (double)i / 72.0;
        double x = 80.0 * cos(a), y = 80.0 * sin(a);
        int on = mouse_spin_update(&s, x - prev_x, y - prev_y, 1.0 / 60.0, 1.0f);
        if (on) started = 1;
        else if (started) ever_dropped = 1;
        prev_x = x; prev_y = y;
    }
    assert(started && !ever_dropped);

    /* 5. Sensitivity scaling normalizes DPI */
    mouse_spin_reset(&s);
    assert(feed_circle(&s, 320.0, 0.24, 60, +1, 0.25f, 1.0) == 1);
    mouse_spin_reset(&s);
    assert(feed_circle(&s, 40.0, 0.24, 60, +1, 2.0f, 1.0) == 1);

    /* 6. Linear horizontal / vertical camera pans never trigger */
    mouse_spin_reset(&s);
    for (int i = 0; i < 60; i++) assert(mouse_spin_update(&s, 30.0, 1.0, 1.0 / 60.0, 1.0f) == 0);
    mouse_spin_reset(&s);
    for (int i = 0; i < 60; i++) assert(mouse_spin_update(&s, 0.0, -25.0, 1.0 / 60.0, 1.0f) == 0);

    /* 7. Rapid back-and-forth left-right camera flicks never trigger */
    mouse_spin_reset(&s);
    for (int i = 0; i < 20; i++) {
        double dx = (i & 1) ? -80.0 : 80.0;
        assert(mouse_spin_update(&s, dx, (i & 1) ? -5.0 : 5.0, 0.03, 1.0f) == 0);
    }

    /* 8. S-curve / figure-8 camera sweep cancels out and never triggers */
    mouse_spin_reset(&s);
    assert(feed_circle(&s, 80.0, 0.16, 60, +1, 1.0f, 0.5) == 0);
    assert(feed_circle(&s, 80.0, 0.16, 60, -1, 1.0f, 0.5) == 0);

    /* 9. Half-circle / U-turn (180 degrees) does not trigger */
    mouse_spin_reset(&s);
    assert(feed_circle(&s, 100.0, 0.20, 60, +1, 1.0f, 0.5) == 0);

    /* 10. Slow 360-degree camera look-around (1.2 s) does not trigger */
    mouse_spin_reset(&s);
    assert(feed_circle(&s, 120.0, 1.20, 60, +1, 1.0f, 1.0) == 0);

    /* 11. Micro-jitter / tiny noisy circles never trigger */
    mouse_spin_reset(&s);
    assert(feed_circle(&s, 5.0, 0.20, 60, +1, 1.0f, 2.0) == 0);

    /* 12. Stall (dt > 0.5) and explicit reset clear active hold */
    mouse_spin_reset(&s);
    assert(feed_circle(&s, 80.0, 0.24, 60, +1, 1.0f, 1.0) == 1);
    assert(mouse_spin_dir(&s) == +1);
    assert(mouse_spin_update(&s, 0.0, 0.0, 0.6, 1.0f) == 0);
    assert(!mouse_spin_active(&s) && mouse_spin_dir(&s) == 0);

    mouse_spin_reset(&s);
    assert(feed_circle(&s, 80.0, 0.24, 60, -1, 1.0f, 1.0) == 1);
    assert(mouse_spin_dir(&s) == -1);
    mouse_spin_reset(&s);
    assert(!mouse_spin_active(&s) && mouse_spin_dir(&s) == 0);

    /* 13. Exact angular winding: no double-counting, no dropout on slower large-radius circles */
    {
        mouse_spin_reset(&s);
        double total = 0.0;
        int steps = 120, started_c = 0, dropped_c = 0;
        double px = 200.0, py = 0.0;
        for (int i = 1; i <= steps; i++) { /* 2.0 s at 60 fps = 3.0 turns at 1.5 rev/s? Start fast, then steady 1.5 rev/s */
            double a = (i <= 36 ? 1.5 * (double)i / 36.0 : 1.5 + 2.1 * (double)(i - 36) / 84.0) * 2.0 * MOUSE_SPIN_PI;
            double x = 200.0 * cos(a), y = 200.0 * sin(a);
            int on = mouse_spin_update(&s, x - px, y - py, 1.0 / 60.0, 1.0f);
            if (on) { started_c = 1; assert(mouse_spin_dir(&s) == +1); }
            else if (started_c) dropped_c = 1;
            total += mouse_spin_step_rad(&s);
            px = x; py = y;
        }
        assert(started_c && !dropped_c);
        /* Expected 3.6 turns = 7.2 * pi ~= 22.62 rad; verify no double-counting or large loss */
        assert(total > 6.5 * MOUSE_SPIN_PI && total < 7.5 * MOUSE_SPIN_PI);
        /* Stopping immediately stops emitting rotation, and hold expires cleanly */
        for (int k = 0; k < 24; k++) {
            mouse_spin_update(&s, 0.0, 0.0, 1.0 / 60.0, 1.0f);
            assert(mouse_spin_step_rad(&s) == 0.0);
        }
        assert(!mouse_spin_active(&s));
    }

    /* 14. The virtual stick goes round with the mouse, one octant and one edge at a time, at any frame rate, and stops with it */
    for (size_t i = 0; i < sizeof rates / sizeof rates[0]; i++) {
        int fps = rates[i];
        for (int dir = -1; dir <= 1; dir += 2) {
            MouseSpinPad pad;
            mouse_spin_reset(&s);
            mouse_spin_pad_reset(&pad);
            int octs = 0, edges = 0, prev = -1;
            double dt = 1.0 / fps, px = 80.0, py = 0.0;
            for (int f = 1; f <= fps * 3; f++) {        /* 2 s of circling at 3 turns a second, then 1 s still */
                double a = dir * 3.0 * 2.0 * MOUSE_SPIN_PI * (double)(f < fps * 2 ? f : fps * 2) / fps;
                double x = 80.0 * cos(a), y = 80.0 * sin(a);
                int on = mouse_spin_update(&s, x - px, y - py, dt, 1.0f);
                int mrad = (int)lround(mouse_spin_step_rad(&s) * 1000.0);
                float lx = 0.0f, ly = 0.0f;
                uint32_t held = 0, pressed = 0;
                px = x; py = y;
                if (!mouse_spin_pad_step(&pad, on ? mouse_spin_dir(&s) : 0, mrad, &lx, &ly, &held, &pressed)) { prev = -1; continue; }
                assert(fabs(hypot(lx, ly) - 1000.0) < 1.0 && !(pressed & ~held));
                if (prev >= 0 && pad.oct != prev) { assert(((pad.oct - prev) & 7) == (dir > 0 ? 1 : 7)); octs++; }
                if (pressed) edges++;
                prev = pad.oct;
            }
            /* 6 turns = 48 octants and 24 edges, less the start; at 30 fps 24 octants a second still fit one a frame */
            assert(octs >= 38 && octs <= 49 && edges >= 18 && edges <= 26);
            assert(!mouse_spin_active(&s) && prev == -1);
        }
    }

    printf("mouse_spin_test: all checks passed\n");
    return 0;
}

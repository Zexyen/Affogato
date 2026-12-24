/* runtime/scene_step.h: steady frames take the even step, a hitch is paid gently, a stall in full, a slow machine keeps real
 * time within an even step, also right after a pause (Witch Time #368); below 30 fps two logic steps a frame (#421), above it
 * the two kinds take turns.   clang -O2 -Wall -I runtime tests/scene_step_test.c -o build/scene_step_test */
#include <math.h>
#include <stdio.h>
#include "scene_step.h"

static int bad;
static void check(const char *what, int ok) { if (!ok) { printf("FAILED: %s\n", what); bad = 1; } }

/* Frames alternating a and b (steady when equal) at even for n frames, from a scene's start with the mean at even (a cold
 * start: no frames before it at this rate): the most the picture is behind real time over the first half (*cold) and the last
 * half (*behind); then a pause as a game's hook makes it (owed 0, the mean kept) and n more frames at the rate (*paused); then
 * the most it runs ahead in 2000 on-time frames after. */
static void slow_run(float a, float b, float even, int n, float *cold, float *behind, float *paused, float *ahead) {
    float owed = 0.0f, avg = even;
    *cold = *behind = *paused = -1e9f; *ahead = 0.0f;
    for (int i = 0; i < n; i++) {
        scene_step(&owed, &avg, i & 1 ? b : a, even);
        float *top = i < n / 2 ? cold : behind;
        if (owed > *top) *top = owed;
    }
    owed = 0.0f;
    for (int i = 0; i < n; i++) { scene_step(&owed, &avg, i & 1 ? b : a, even); if (owed > *paused) *paused = owed; }
    for (int i = 0; i < 2000; i++) { scene_step(&owed, &avg, even, even); if (-owed > *ahead) *ahead = -owed; }
}

/* The most a single late frame of due (then on-time frames) makes the step, in even steps, from a scene's start (avg = even
 * as the hook seeds it): the mean it raises pays the debt faster for the next frames. */
static float hitch_top(float due, float even) {
    float owed = 0.0f, avg = even, top = scene_step(&owed, &avg, due, even);
    for (int i = 0; i < 200; i++) { float k = scene_step(&owed, &avg, even, even); if (k > top) top = k; }
    return top / even;
}

int main(void) {
    float owed = 0.0f, avg = 1.0f, k, top = 0.0f;
    for (int i = 0; i < 1000; i++) check("on time: the even step", scene_step(&owed, &avg, 1.0f, 1.0f) == 1.0f);
    for (int i = 0; i < 1000; i++) check("jitter within a frame: the even step", scene_step(&owed, &avg, i & 1 ? 1.2f : 0.8f, 1.0f) == 1.0f);
    printf("  hitch of 3 even steps: top step %.3f at even 1.0, %.3f at even 0.5, %.3f at even 0.25 (times even)\n", hitch_top(3.0f, 1.0f), hitch_top(1.5f, 0.5f), hitch_top(0.75f, 0.25f));
    check("a hitch is no burst", hitch_top(3.0f, 1.0f) < 1.2f && hitch_top(1.5f, 0.5f) < 1.25f && hitch_top(0.75f, 0.25f) < 1.25f);
    owed = 0.0f; avg = 1.0f;
    k = scene_step(&owed, &avg, 9.0f, 1.0f);                     /* a 300 ms stall */
    for (int i = 0; i < 200; i++) { k = scene_step(&owed, &avg, 1.0f, 1.0f); if (k > top) top = k; }
    check("a stall is paid down to a frame", owed < 1.01f && fabsf(k - 1.0f) < 0.001f && top < 2.0f);
    owed = 0.0f; avg = 0.0f;
    for (int i = 0; i < 1000; i++) k = scene_step(&owed, &avg, 1.5f, 1.0f);   /* 20 fps in a 30 fps scene */
    check("a slow machine keeps real time", fabsf(k - 1.5f) < 0.001f && owed < 6.0f);
    owed = 0.0f; avg = 0.0f;
    for (int i = 0; i < 100000; i++) k = scene_step(&owed, &avg, 100.0f, 1.0f);
    check("the debt is capped", owed <= 90.0f && k <= 2.0f);

    int two = 0, run = 0;
    for (int i = 0; i < 1000; i++) scene_two_steps(&two, &run, i % 8 == 7 ? 0.5f : i % 8 ? 3.0f : 9.0f);
    check("hitches and loads of up to 7 slow frames on a fast machine: one logic step", !two);
    for (int i = 0; i < 8; i++) scene_two_steps(&two, &run, 1.36f);
    check("8 frames at 22 fps: two logic steps", two);
    for (int i = 0; i < 1000; i++) scene_two_steps(&two, &run, i % 5 ? 1.36f : 0.5f);
    check("a lone fast frame keeps two steps", two);
    scene_two_steps(&two, &run, 0.9f); scene_two_steps(&two, &run, 0.9f);
    check("two fast frames in a row: one step again", !two);
    for (int i = 0; i < 1000; i++) scene_two_steps(&two, &run, i & 1 ? 0.9f : 1.05f);
    check("a machine around 30 fps does not flap into two steps", !two);

    int half = 0, turns = 1;
    for (int i = 0; i < 100; i++) turns &= scene_second(&half, 1) == (i & 1);
    check("a single step: the two kinds take turns", turns);
    scene_second(&half, 1);
    check("both kinds in one frame: never the second alone, and the turns start anew", !scene_second(&half, 0) && !half && !scene_second(&half, 1));

    /* Arbitrary frame rates (90, 120, 144, 165, 240, 360): even step is 30 / rate, jitter stays even, slower or faster
     * real rates keep real time and never go non-positive. */
    static const int rates[] = {75, 90, 100, 120, 144, 165, 180, 240, 360};
    for (size_t ri = 0; ri < sizeof rates / sizeof rates[0]; ri++) {
        int hz = rates[ri];
        float even = 30.0f / (float)hz;
        owed = 0.0f; avg = 0.0f;
        for (int i = 0; i < 1000; i++) {
            float jitter = (i & 1 ? 0.25f : -0.25f) * even;
            check("arbitrary fps: jitter within a frame keeps the even step", scene_step(&owed, &avg, even + jitter, even) == even);
        }
        /* GPU slower than target (e.g. 85 fps at target hz): keeps real time */
        owed = 0.0f; avg = 0.0f;
        double sum = 0.0;
        float slow_due = 30.0f / 85.0f;
        for (int i = 0; i < 2000; i++) { k = scene_step(&owed, &avg, slow_due, even); check("arbitrary fps: positive step", k > 0.0f); sum += k; }
        check("arbitrary fps: slower GPU keeps real time", fabs(sum - 2000.0 * slow_due) < 6.0);
        /* Faster than target (e.g. sudden jump to 500 fps): stays positive and keeps real time */
        owed = 0.0f; avg = 0.0f;
        sum = 0.0;
        float fast_due = 30.0f / 500.0f;
        for (int i = 0; i < 2000; i++) { k = scene_step(&owed, &avg, fast_due, even); check("arbitrary fps: fast step positive", k > 0.0f); sum += k; }
        check("arbitrary fps: faster rate keeps real time", fabs(sum - 2000.0 * fast_due) < 6.0);
    }

    /* Frame rates below 60 (30, 40, 45, 50): 30 uses native 2-pass (even = 1.0); 31..59 uses 1-pass with even = 30 / rate.
     * Both keep real time on time and when dropping down to 15 fps. */
    static const int low_rates[] = {30, 40, 45, 50};
    for (size_t ri = 0; ri < sizeof low_rates / sizeof low_rates[0]; ri++) {
        int hz = low_rates[ri];
        int one_pass = hz > 30;
        float even = one_pass ? 30.0f / (float)hz : 1.0f;
        owed = 0.0f; avg = 0.0f;
        for (int i = 0; i < 1000; i++) {
            float jitter = (i & 1 ? 0.25f : -0.25f) * even;
            check("low fps: jitter within a frame keeps the even step", scene_step(&owed, &avg, even + jitter, even) == even);
        }
        /* Dropping to 20 fps keeps real time (30/20 = 1.5 30-Hz frames per frame; steady debt is 8*due - 7*even) */
        owed = 0.0f; avg = 0.0f;
        double sum = 0.0;
        float slow_due = 30.0f / 20.0f;
        for (int i = 0; i < 2000; i++) { k = scene_step(&owed, &avg, slow_due, even); sum += k; }
        check("low fps: dropping to 20 fps keeps real time", fabsf(k - slow_due) < 0.001f && fabs(sum + owed - 2000.0 * slow_due) < 0.1 && owed < 8.5f);
        /* Dropping to 15 fps keeps real time (30/15 = 2.0 30-Hz frames per frame, ceiling) */
        owed = 0.0f; avg = 0.0f;
        sum = 0.0;
        float slow15 = 30.0f / 15.0f;
        for (int i = 0; i < 2000; i++) { k = scene_step(&owed, &avg, slow15, even); sum += k; }
        check("low fps: dropping to 15 fps keeps real time", fabsf(k - slow15) < 0.001f && fabs(sum + owed - 2000.0 * slow15) < 0.1 && owed < 13.0f);
        /* display.c next_due_tick at low rate: iv == 2 -> 30 Hz, iv == 4 -> 15 Hz */
        long long prev = 0, ticks30 = 0, ticks15 = 0;
        for (int i = 0; i < 300; i++) {
            long long next = (30 >= hz) ? prev + 1 : (((prev * 30 / hz + 1) * hz + 29) / 30);
            prev = next; ticks30++;
        }
        check("low fps: interval 2 paces at 30 Hz", fabs((double)ticks30 / ((double)prev / (double)hz) - 30.0) < 0.1);
        prev = 0;
        for (int i = 0; i < 150; i++) {
            long long next = (15 >= hz) ? prev + 1 : (((prev * 15 / hz + 1) * hz + 14) / 15);
            prev = next; ticks15++;
        }
        check("low fps: interval 4 paces at 15 Hz", fabs((double)ticks15 / ((double)prev / (double)hz) - 15.0) < 0.1);
    }
    /* Witch Time #368: below the scene's frame rate the picture stays within one even step of the sound (it was 8 times the shortfall
     * behind: 2.5 frames at 40 fps in a 60 fps scene, 4.5 at 30), and back on time it never runs ahead of it. */
    static const struct { float a, b, even; const char *what; } slow[] = {
        {0.75f, 0.75f, 0.5f, "40 fps in a 60 fps scene"}, {1.0f, 1.0f, 0.5f, "30 fps in a 60 fps scene"},
        {1.5f, 1.5f, 0.5f, "20 fps in a 60 fps scene"}, {0.55f, 0.55f, 0.5f, "55 fps in a 60 fps scene"},
        {1.5f, 1.5f, 1.0f, "20 fps in a 30 fps scene"}, {1.2f, 1.2f, 1.0f, "25 fps in a 30 fps scene"},
        {1.8f, 1.8f, 1.0f, "17 fps in a 30 fps scene"}, {1.03f, 1.03f, 1.0f, "29 fps in a 30 fps scene"},
        {0.6f, 1.0f, 0.5f, "frames of 0.6 and 1.0 in a 60 fps scene"}, {0.5f, 1.0f, 0.5f, "frames of 0.5 and 1.0 in a 60 fps scene"},
        {1.0f, 2.0f, 1.0f, "frames of 1.0 and 2.0 in a 30 fps scene"}, {0.3f, 0.45f, 0.25f, "70-100 fps in a 120 fps scene"},
    };
    for (size_t i = 0; i < sizeof slow / sizeof slow[0]; i++) {
        float cold, behind, paused, ahead;
        slow_run(slow[i].a, slow[i].b, slow[i].even, 4000, &cold, &behind, &paused, &ahead);
        printf("  %-42s behind %.3f (cold start %.3f, after a pause %.3f), ahead after %.3f (even %.2f)\n", slow[i].what, behind, cold, paused, ahead, slow[i].even);
        check("a slow frame rate: within an even step of the sound", behind <= slow[i].even * 1.01f);
        check("after a pause: within an even step of the sound at once", paused <= slow[i].even * 1.01f);
        check("back on time: never ahead of the sound", ahead <= slow[i].even * 0.01f);
    }
    if (!bad) printf("scene_step: ok\n");
    return bad;
}

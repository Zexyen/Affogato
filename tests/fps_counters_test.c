/* runtime/fps_counters.h: listed frame counters keep the game's time at any frame rate.
 * Built both in default legacy mode (FPS_COUNTERS_PER_FIELD=0) and per-field mode (FPS_COUNTERS_PER_FIELD=1).
 *   clang -O2 -Wall -I runtime tests/fps_counters_test.c -lm -o build/fps_counters_test
 *   clang -O2 -Wall -DFPS_COUNTERS_PER_FIELD=1 -I runtime tests/fps_counters_test.c -lm -lpthread -o build/fps_counters_pf */
#include <float.h>
#include <math.h>
#include <stdint.h>
#if defined(FPS_COUNTERS_PER_FIELD) && FPS_COUNTERS_PER_FIELD
#include <pthread.h>
#define TEST_OUTER_KEY 0x7001ull
static float test_site_scale(uint64_t key, float outer_scale) {
    return key == TEST_OUTER_KEY ? outer_scale : 1.0f;
}
#define FPS_SITE_SCALE(key, outer_scale) test_site_scale((key), (outer_scale))
#endif
#include "fps_counters.h"

static Ctx c;
static int bad;
static void check(const char *what, int ok) { if (!ok) { printf("FAILED: %s\n", what); bad = 1; } }

#if FPS_COUNTERS_PER_FIELD
typedef struct {
    uint64_t base_field;
    int iters;
    int saw_bad;
} MtArg;

static volatile int mt_stop;

static void *mt_clock_fn(void *arg) {
    (void)arg;
    while (!__atomic_load_n(&mt_stop, __ATOMIC_ACQUIRE)) {
        fps_counters_tick_ex(&c, 0.25f, 0.5f, 0.5f);
        fps_counters_tick_ex(&c, 0.50f, 1.0f, 1.0f);
    }
    return NULL;
}

static void *mt_worker_fn(void *arg) {
    MtArg *a = (MtArg *)arg;
    for (int i = 0; i < a->iters; i++) {
        /* coherent step/scale check on outer key: either (0.25*0.5=0.125) or (0.50*1.0=0.50), NEVER 0.25*1.0 or 0.50*0.5 */
        float f = fps_fs(&c, TEST_OUTER_KEY, a->base_field);
        if (fabsf(f - 0.125f) > 1e-5f && fabsf(f - 0.5f) > 1e-5f) a->saw_bad = 1;
        uint32_t d = fps_ci(&c, 0x100, a->base_field + (uint64_t)(i & 15) * 4ull, 10, 1, -1);
        if (d > 4) a->saw_bad = 1;
    }
    return NULL;
}

static uint32_t prng_u32(uint32_t *s) { *s = *s * 1664525u + 1013904223u; return *s; }
#endif

int main(void) {
    check("before the first tick: as made", fps_ci(&c, 1, 1, 5, 3, -1) == 3 && fps_cf(&c, 1, 2, 5.0f, 1) == 1 && fps_fs(&c, 1, 3) == 1.0f);
    static const int rates[] = {30, 45, 60, 90, 120, 144, 240, 360, 960};
    for (int i = 0; i < 9; i++) {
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
#if FPS_COUNTERS_PER_FIELD
            check("a second visit in one update takes the same factor", fabsf(again - 60.0f / (float)hz) < 1e-5f);
#else
            check("a second visit in one update takes the same factor", visits == 0 ? again == 1.0f : fabsf(again - 60.0f / (float)hz) < 1e-5f);
#endif
            if (++visits > 4000) break;
        }
        double secs = (double)visits / hz;
        printf("  %3d fps: 120 frames counted down in %.3f s, up %d, moved %.2f\n", hz, secs, up, x);
        check("a countdown of 120 frames takes 2 seconds", fabs(secs - 2.0) <= 0.04 && down == 0 && fdown == 0.0f);
        check("a motion covers the same distance", fabsf(x - 60.0f) <= 1.1f);
        check("an up-counter moves at most 1 a visit", hz < 60 ? up == visits : abs(up - 120) <= 1);
    }

#if !FPS_COUNTERS_PER_FIELD
    fps_counters_tick(&c, 0.25f); fps_counters_tick(&c, 0.25f);
    check("a one-off visit moves as made", fps_ci(&c, 0x50, 0x9000, 10, 2, -1) == 2 && fps_fs(&c, 0x51, 0x9000) == 1.0f);
    fps_counters_tick(&c, 4.0f);
    check("a countdown never passes 0", fps_ci(&c, 0x50, 0x9000, 2, 2, -1) == 2);
    fps_counters_tick(&c, 0.25f);
    check("at 0 the stock step", fps_ci(&c, 0x50, 0x9000, 0, 2, -1) == 2);
    /* Legacy numerical compatibility & extreme float safety: reset acc to 0 via a 5.0f clamp tick first */
    fps_counters_tick(&c, 5.0f);
    (void)fps_fs(&c, 0x52, 0x9100);
    (void)fps_ci(&c, 0x53, 0x9104, 10, 1, -1);
    fps_counters_tick(&c, 0.9995f);
    check("legacy 0.9995f step advances consecutive countdown by 1", fps_ci(&c, 0x53, 0x9104, 9, 1, -1) == 1);
    check("legacy 0.9995f step passes through consecutive fps_fs", fabsf(fps_fs(&c, 0x52, 0x9100) - 0.9995f) < 1e-6f);
    fps_counters_tick(&c, -1.0f);
    check("legacy negative step keeps consecutive fps_fs at 1.0", fps_fs(&c, 0x52, 0x9100) == 1.0f);
    fps_counters_tick(&c, 0.0f);
    check("legacy zero step keeps consecutive fps_fs at 1.0", fps_fs(&c, 0x52, 0x9100) == 1.0f);
    fps_counters_tick(&c, 0.0f / 0.0f);
    check("legacy NaN step keeps consecutive fps_fs at 1.0", fps_fs(&c, 0x52, 0x9100) == 1.0f);
    fps_counters_tick(&c, 5.0f);
    check("legacy step=5.0 passes through consecutive fps_fs unchanged", fps_fs(&c, 0x52, 0x9100) == 5.0f);
    fps_counters_tick(&c, FLT_MAX);
    fps_counters_tick(&c, 1.0f / 0.0f);
    fps_counters_tick(&c, 2.0f);
    (void)fps_cf(&c, 0x54, 0x9108, 10.0f, -1);
    fps_counters_tick(&c, 2.0f);
    check("legacy FLT_MAX and +Inf countdown avoid float-to-int UB",
          fps_cf(&c, 0x54, 0x9108, FLT_MAX, -1) == 2 &&
          fps_cf(&c, 0x54, 0x9108, 1.0f / 0.0f, -1) == 2);
    if (!bad) printf("fps_counters (legacy): ok\n");
#else
    /* 1. Cold 2-tick countdown at 240 FPS -> exact 8 updates (33.333 ms) */
    {
        uint32_t w = 2; int u = 0;
        while (w > 0 && u < 100) { fps_counters_tick(&c, 0.25f); w -= fps_ci(&c, 0x101, 0x10000, w, 1, -1); u++; }
        check("cold 2-tick countdown at 240 fps takes 8 updates", w == 0 && u == 8);
    }
    /* 2. Cold 2-tick countdown at 960 FPS -> exact 32 updates (33.333 ms) */
    {
        uint32_t w = 2; int u = 0;
        while (w > 0 && u < 100) { fps_counters_tick(&c, 0.0625f); w -= fps_ci(&c, 0x102, 0x10004, w, 1, -1); u++; }
        check("cold 2-tick countdown at 960 fps takes 32 updates", w == 0 && u == 32);
    }
    /* 3. Cold 2-tick countdown at 30 FPS -> exact 1 update (33.333 ms) */
    {
        fps_counters_tick(&c, 2.0f);
        uint32_t d = fps_ci(&c, 0x103, 0x10008, 2, 1, -1);
        check("cold 2-tick countdown at 30 fps consumes 2 in 1 update", d == 2);
    }
    /* 4. Cold 5-tick countdown (short reaction window) at 240 FPS -> exact 20 updates (83.333 ms) */
    {
        uint32_t w = 5; int u = 0;
        while (w > 0 && u < 100) { fps_counters_tick(&c, 0.25f); w -= fps_ci(&c, 0x104, 0x1000c, w, 1, -1); u++; }
        check("cold 5-tick countdown at 240 fps takes 20 updates", w == 0 && u == 20);
    }
    /* 5. Warm 2-tick countdown at random global phase at 240 FPS -> ALWAYS 8 updates (0% phase bias!) */
    {
        int ok = 1;
        for (int ph = 0; ph < 4; ph++) {
            for (int j = 0; j < ph; j++) { fps_counters_tick(&c, 0.25f); (void)fps_ci(&c, 0x105, 0x10010, 0, 1, -1); }
            uint32_t w = 2; int u = 0;
            while (w > 0 && u < 30) { fps_counters_tick(&c, 0.25f); w -= fps_ci(&c, 0x105, 0x10010, w, 1, -1); u++; }
            if (u != 8) ok = 0;
        }
        check("warm 2-tick countdown at 240 fps is phase-independent (8 updates)", ok);
    }
    /* 6. Idle then re-arm in SAME update at 240 FPS -> no stock 1 decrement! */
    {
        fps_counters_tick(&c, 0.25f);
        uint32_t idle_d = fps_ci(&c, 0x106, 0x10014, 0, 1, -1);
        uint32_t arm_d = fps_ci(&c, 0x106, 0x10014, 2, 1, -1);
        check("idle then re-arm in same update does not burn a full tick", idle_d == 1 && arm_d == 0);
    }
    /* 7. Expire then re-arm in SAME update -> no inherited delta/carry! */
    {
        fps_counters_tick(&c, 4.0f);
        uint32_t exp_d = fps_ci(&c, 0x107, 0x10018, 1, 1, -1);
        fps_counters_tick(&c, 0.25f);
        uint32_t next_d = fps_ci(&c, 0x107, 0x10018, 8, 1, -1);
        check("expire then re-arm next update inherits no carry", exp_d == 1 && next_d == 0);
        /* same-update expire (step=4, w=1) followed immediately by re-arm (w=8) in same update */
        fps_counters_tick(&c, 4.0f);
        int fexp = fps_cf(&c, 0x108, 0x1001c, 1.0f, -1);
        int farm = fps_cf(&c, 0x108, 0x1001c, 8.0f, -1);
        check("float expire then same-update re-arm takes fresh step, not stale carry", fexp == 1 && farm == 4);
        /* float expire at step=2 (w=1) then next update step=0.25 re-arm to 8 -> 0, not 1! */
        fps_counters_tick(&c, 2.0f);
        fexp = fps_cf(&c, 0x108, 0x10020, 1.0f, -1);
        fps_counters_tick(&c, 0.25f);
        farm = fps_cf(&c, 0x108, 0x10020, 8.0f, -1);
        check("float countdown clears carry on expiry", fexp == 1 && farm == 0);
    }
    /* 8. Same-update repeat on up-counter does not double-charge prior carry */
    {
        uint32_t up = 0;
        fps_counters_tick(&c, 4.0f);
        up += fps_ci(&c, 0x109, 0x10024, up, 1, 1); /* pass 1: new=4, returns 1, carry=3 */
        fps_counters_tick(&c, 1.0f);
        up += fps_ci(&c, 0x109, 0x10024, up, 1, 1); /* pass 1: new=1+carry 3=4, returns 1, carry=3 */
        up += fps_ci(&c, 0x109, 0x10024, up, 1, 1); /* pass 2 same update: new=1+carry 3=4, returns 1, carry=3 (NOT 6!) */
        int drained = 0;
        for (int j = 0; j < 10; j++) { fps_counters_tick(&c, 0.0f); uint32_t d = fps_ci(&c, 0x109, 0x10024, up, 1, 1); up += d; drained += (int)d; }
        check("same-update repeat does not manufacture duplicate carry", up == 6 && drained == 3);
    }
    /* 9. Same field changes mode (float <-> int, down <-> up) in same update */
    {
        fps_counters_tick(&c, 1.0f);
        int fd = fps_cf(&c, 0x10a, 0x10028, 5.0f, -1);
        uint32_t id = fps_ci(&c, 0x10b, 0x10028, 5, 1, 1);
        check("mode change on same field in same update resets cleanly", fd == 1 && id == 1);
    }
    /* 10. Alternating site keys on one field preserve exact progression */
    {
        float x = 0.0f, e = 0.0f;
        for (int j = 0; j < 240; j++) {
            fps_counters_tick(&c, 0.25f);
            x += 0.5f * fps_fs(&c, (j & 1) ? 0x6001ull : 0x6002ull, 0x1002c);
            e += (float)fps_cf(&c, (j & 1) ? 0x6003ull : 0x6004ull, 0x10030, e, 1);
        }
        check("alternating keys on same field keep exact speed", fabsf(x - 30.0f) < 1e-4f && fabsf(e - 60.0f) < 1e-4f);
    }
    /* 11. Alternating (every 2nd) and sparse (every 3rd) visits never freeze */
    {
        uint32_t w2 = 5, w3 = 5;
        for (int j = 0; j < 60; j++) {
            fps_counters_tick(&c, 0.25f);
            if ((j % 2) == 0 && w2 > 0) w2 -= fps_ci(&c, 0x10c, 0x10034, w2, 1, -1);
            if ((j % 3) == 0 && w3 > 0) w3 -= fps_ci(&c, 0x10d, 0x10038, w3, 1, -1);
        }
        check("alternating and every-3rd-update counters do not freeze", w2 == 0 && w3 == 0);
    }
    /* 12. Integer k=2, w=5 crossing, fractional float w=1.5 expiry, and extreme float safety */
    {
        fps_counters_tick(&c, 4.0f);
        uint32_t d = fps_ci(&c, 0x10e, 0x1003c, 5, 2, -1);
        int fd = fps_cf(&c, 0x10f, 0x10040, 1.5f, -1);
        int fmax = fps_cf(&c, 0x10f, 0x10042, FLT_MAX, -1);
        int finf = fps_cf(&c, 0x10f, 0x10043, 1.0f / 0.0f, -1);
        check("k=2 w=5 crosses 0 in 3 steps, w=1.5 expires in 2, FLT_MAX/+Inf safe",
              d == 6 && fd == 2 && fmax == 4 && finf == 1);
    }
    /* 13. Negative & zero countdown returns stock k */
    {
        fps_counters_tick(&c, 0.25f);
        check("zero and negative int countdown return stock k",
              fps_ci(&c, 0x110, 0x10044, 0, 2, -1) == 2 &&
              fps_ci(&c, 0x110, 0x10044, (uint32_t)-3, 2, -1) == 2 &&
              fps_cf(&c, 0x111, 0x10048, -0.5f, -1) == 1);
    }
    /* 14. Outer-frame scale hook (0.5x during one-pass) */
    {
        float x = 0.0f;
        for (int j = 0; j < 240; j++) {
            fps_counters_tick_ex(&c, 0.25f, 0.5f, 0.25f);
            x += fps_fs(&c, TEST_OUTER_KEY, 0x1004c);
        }
        check("outer-frame site scales by coherent outer_scale (30 Hz in one-pass)", fabsf(x - 30.0f) < 1e-4f);
    }
    /* 15. Step = 0.9995 long run -> zero +1e-3 clamp bias */
    {
        uint32_t w = 200000;
        int64_t total_de = 0;
        for (int j = 0; j < 100000; j++) {
            fps_counters_tick(&c, 0.9995f);
            uint32_t d = fps_ci(&c, 0x112, 0x10050, w, 1, -1);
            w -= d; total_de += d;
        }
        double err = fabs((double)total_de - 99950.0);
        check("step=0.9995 has no positive epsilon drift", err <= 1.0);
    }
    /* 16. NaN, +Inf, 0, negative steps are safe */
    {
        fps_counters_tick(&c, 0.0f / 0.0f);
        check("NaN step produces 0", fps_fs(&c, 0x113, 0x10054) == 0.0f && fps_ci(&c, 0x113, 0x10058, 5, 1, -1) == 0);
        fps_counters_tick(&c, -1.0f);
        check("negative step produces 0", fps_fs(&c, 0x113, 0x10054) == 0.0f);
        fps_counters_tick(&c, 1.0f / 0.0f);
        check("+Inf step clamps to 4.0", fps_fs(&c, 0x113, 0x10054) == 4.0f);
        fps_counters_tick(&c, 0.0f);
        check("0 step produces 0", fps_fs(&c, 0x113, 0x10054) == 0.0f);
    }
    /* 17. Adversarial collision: 20 active fields hashing to the EXACT SAME bucket -> 0 active evictions, 0 freezes! */
    {
        uint64_t same_bucket[20];
        uint32_t target = (uint32_t)(fc_hash(0x200000ull) & (FC_BUCKETS - 1u));
        int found = 0;
        for (uint64_t a = 0x200000ull; found < 20; a += 4) {
            if ((uint32_t)(fc_hash(a) & (FC_BUCKETS - 1u)) == target) same_bucket[found++] = a;
        }
        uint32_t vals[20];
        for (int i = 0; i < 20; i++) vals[i] = 5;
        uint64_t ev_before = __atomic_load_n(&fc_active_evictions, __ATOMIC_RELAXED);
        for (int u = 0; u < 20; u++) {
            fps_counters_tick(&c, 0.25f);
            for (int i = 0; i < 20; i++) vals[i] -= fps_ci(&c, 0x114, same_bucket[i], vals[i], 1, -1);
        }
        uint64_t ev_after = __atomic_load_n(&fc_active_evictions, __ATOMIC_RELAXED);
        int all_zero = 1;
        for (int i = 0; i < 20; i++) if (vals[i] != 0) all_zero = 0;
        check("20 active fields in one bucket all finish cleanly via overflow (0 active evictions)", all_zero && ev_after == ev_before);
    }
    /* 18. Random dynamic FPS (200..420 FPS) over 512 short guarded 2-frame & 5-frame windows: NO speedup! */
    {
        uint32_t rng = 0x12345678u;
        double sum2 = 0.0, sum5 = 0.0;
        for (int w = 0; w < 512; w++) {
            uint32_t c2 = 2, c5 = 5;
            double t2 = 0.0, t5 = 0.0;
            int idle = (int)(prng_u32(&rng) & 7u);
            for (int j = 0; j < idle; j++) {
                float fps = 200.0f + (float)(prng_u32(&rng) % 221u);
                fps_counters_tick(&c, 60.0f / fps);
            }
            while (c2 > 0 || c5 > 0) {
                float fps = 200.0f + (float)(prng_u32(&rng) % 221u);
                double dt = 1.0 / (double)fps;
                fps_counters_tick(&c, 60.0f / fps);
                if (c2 > 0) { t2 += dt; c2 -= fps_ci(&c, 0x120, 0x30000, c2, 1, -1); }
                if (c5 > 0) { t5 += dt; c5 -= fps_ci(&c, 0x121, 0x30004, c5, 1, -1); }
            }
            sum2 += t2; sum5 += t5;
        }
        double m2 = sum2 / 512.0, m5 = sum5 / 512.0;
        printf("  random 200..420 fps: 2-frame=%.4f s (orig 0.0333), 5-frame=%.4f s (orig 0.0833)\n", m2, m5);
        check("random 200..420 fps 2-frame guarded never speeds up", m2 >= 0.0333 && m2 <= 0.0370);
        check("random 200..420 fps 5-frame guarded never speeds up", m5 >= 0.0833 && m5 <= 0.0870);
    }
    /* 19. Multithreaded concurrent clock + workers coherence & bucket safety */
    {
        __atomic_store_n(&mt_stop, 0, __ATOMIC_RELEASE);
        fps_counters_tick_ex(&c, 0.25f, 0.5f, 0.5f);
        pthread_t clk, w1, w2;
        MtArg a1 = { 0x400000ull, 20000, 0 }, a2 = { 0x400000ull, 20000, 0 };
        pthread_create(&clk, NULL, mt_clock_fn, NULL);
        pthread_create(&w1, NULL, mt_worker_fn, &a1);
        pthread_create(&w2, NULL, mt_worker_fn, &a2);
        pthread_join(w1, NULL);
        pthread_join(w2, NULL);
        __atomic_store_n(&mt_stop, 1, __ATOMIC_RELEASE);
        pthread_join(clk, NULL);
        check("concurrent clock publication and worker bucket access are coherent", !a1.saw_bad && !a2.saw_bad);
    }
    /* 20. A field that other code or another site also moves between the visits keeps the game's time, and never stops */
    {
        static const int hzs[] = {45, 60, 75, 120, 144, 240, 960};
        for (int h = 0; h < 7; h++) {
            int hz = hzs[h];
            uint64_t f = 0x50000ull + (uint64_t)h * 0x100ull;
            int32_t other = 100000, both = 100000, two = 100000, slot[3] = {100000, 200000, 300000};
            float fother = 1000.0f;
            int m_other = 0, m_up = 0, m_down = 0, m_two = 0, m_slot = 0, m_f = 0;
            for (int u = 0; u < hz * 10; u++) {         /* 600 frames of game time */
                fps_counters_tick(&c, 60.0f / (float)hz);
                int d = (int)fps_ci(&c, 0x130, f, (uint32_t)other, 1, -1);
                m_other += d; other += 3 - d;
                d = fps_cf(&c, 0x131, f + 8, fother, -1);
                m_f += d; fother += 3.0f - (float)d;
                d = (int)fps_ci(&c, 0x132, f + 16, (uint32_t)both, 1, 1); both += d; m_up += d;
                d = (int)fps_ci(&c, 0x133, f + 16, (uint32_t)both, 1, -1); both -= d; m_down += d;
                d = (int)fps_ci(&c, 0x134, f + 24, (uint32_t)two, 1, -1); two -= d; m_two += d;
                two -= (int32_t)fps_ci(&c, 0x135, f + 24, (uint32_t)two, 2, -1);
                for (int j = 0; j < 3; j++) { d = (int)fps_ci(&c, 0x136, f + 32, (uint32_t)slot[j], 1, -1); slot[j] -= d; m_slot += d; }
            }
            check("a field other code changes keeps time", abs(m_other - 600) <= 1 && abs(m_f - 600) <= 1);
            check("a field two sites move up and down keeps time", abs(m_down - 600) <= 1 && abs(m_up - (hz < 60 ? hz * 10 : 600)) <= 1);
            check("a field two sites move by different amounts keeps time", abs(m_two - 600) <= 1);
            check("a slot three objects share keeps time", abs(m_slot - 1800) <= 3);
        }
    }
    if (!bad) printf("fps_counters (per-field): ok\n");
#endif
    return bad;
}

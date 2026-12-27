/* Frame counters at any frame rate: the functions the lifted code of a game calls when its lifter/fps_counters.txt lists
 * counter sites (fps_ci, fps_cf, fps_fs) or the lift was a census build (fps_census), from Witch Time's game_shim_eh.c. In
 * the game library: games/<game>/runtime/game_shim_eh.c includes this file, once.
 *
 * What a game does: call fps_counters_tick(c, step) (or fps_counters_tick_ex(c, step, outer_scale, ease_step)) once per
 * update of its frame clock, after the clock has set the update's step (a host override of the clock's function,
 * HOST_OVERRIDES in agbuild/mod.rs), with that step in frames of the game's own cadence: 1.0 for a 60 Hz frame of a 60 fps
 * game, 0.5 at 120 fps. Until the first call every site moves as made.
 *
 * Opt-in policy hooks (define before #include "fps_counters.h"):
 *   FPS_COUNTERS_PER_FIELD (default 0):
 *     0 = legacy shared-G / cold-visit=1 behavior (preserves existing contracts for unaudited games).
 *     1 = per-field fractional accumulator from activation, field-only identity across multi-path stores, and stateless
 *         fps_fs (eliminates cold-start acceleration, global-accumulator phase bias, and paired-key resets).
 *         Only for sites visited every update or every few: each visit moves by one update's step, so a one-off event, or a
 *         site visited less than once in FC_SPARSE_WINDOW updates, moves 0 above 60 fps where mode 0 moves it as made.
 *   FPS_SITE_SCALE(key, outer_scale) (default 1.0f):
 *     Optional per-site step multiplier using the coherent outer_scale published with each tick. */
#ifndef FPS_COUNTERS_H
#define FPS_COUNTERS_H
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "runtime.h"

#ifndef FPS_COUNTERS_PER_FIELD
#define FPS_COUNTERS_PER_FIELD 0
#endif
#ifndef FPS_SITE_SCALE
#define FPS_SITE_SCALE(key, outer_scale) ((void)(key), (void)(outer_scale), 1.0f)
#endif

/* The frame-counter census (Witch Time's docs/STATUS.md, "Frame rates above 60"): a build lifted with AGBUILD_FPS_CENSUS=1 calls
 * fps_census before the store of every counter site (tools/agbuild/src/lifter/fps.rs, the list in gen_eh/fps_sites.txt).
 * AG_FPS_CENSUS=<file>: per (site, field) the visits are counted against the game clock's updates (fps_counters_tick):
 * a visit in the update after the last one of the same field (consec: a frame counter, whatever the frame rate), in the
 * same update (a loop), or later; and visits from another guest thread than the clock's. Every 1,200 updates the file
 * gets one line per site (rewritten whole): site visits fields consec same later offthread updates_with_a_visit, then
 * what a visit adds (the value stored - the field's value: code 1 / 2 / 4 an integer of that size, 0 a float): the mean
 * of its size, its least and its largest; and a first line with the updates counted. `agbuild fps-census`
 * (tools/agbuild/src/fps_census.rs) compares a run at 60 with one above 60. */
static uint64_t g_upd;                          /* the clock's updates so far (atomic acquire/release) */
static Ctx *g_clock_ctx;                        /* the guest thread that runs the clock (atomic relaxed) */
typedef struct { uint64_t site, field, last; } FcRec;
typedef struct { uint64_t site, visits, fields, consec, same, later, off, upds, last; double dsum, dmin, dmax; } FcSite;
#define FC_RECS (1u << 21)
#define FC_SITES (1u << 16)
static FcRec *fc_rec; static FcSite *fc_site; static volatile int fc_lock; static int fc_on = -1; static const char *fc_path;
static uint64_t fc_hash(uint64_t a) {
    a ^= a >> 33; a *= 0xff51afd7ed558ccdull; a ^= a >> 33; a *= 0xc4ceb9fe1a85ec53ull; a ^= a >> 33;
    return a;
}
static void fc_dump(uint64_t upd) {
    FILE *f = fopen(fc_path, "w");
    if (!f) return;
    fprintf(f, "updates %llu\n", (unsigned long long)upd);
    for (uint32_t i = 0; i < FC_SITES; i++) {
        FcSite *t = &fc_site[i];
        if (t->site) fprintf(f, "%llx %llu %llu %llu %llu %llu %llu %llu %.6g %.6g %.6g\n", (unsigned long long)t->site, (unsigned long long)t->visits, (unsigned long long)t->fields,
                             (unsigned long long)t->consec, (unsigned long long)t->same, (unsigned long long)t->later, (unsigned long long)t->off, (unsigned long long)t->upds,
                             t->dsum / (double)(t->visits ? t->visits : 1), t->dmin, t->dmax);
    }
    fclose(f);
}
void fps_census(Ctx *c, uint64_t site, uint64_t field, uint64_t v, int code) {
    int on = __atomic_load_n(&fc_on, __ATOMIC_ACQUIRE);
    if (on == 0) return;
    if (on < 0) {
        while (__atomic_exchange_n(&fc_lock, 1, __ATOMIC_ACQUIRE)) {}
        on = __atomic_load_n(&fc_on, __ATOMIC_RELAXED);
        if (on < 0) {
            fc_path = getenv("AG_FPS_CENSUS");
            if (fc_path && *fc_path) { fc_rec = calloc(FC_RECS, sizeof *fc_rec); fc_site = calloc(FC_SITES, sizeof *fc_site); }
            on = (fc_rec && fc_site) ? 1 : 0;
            if (on) printf("fps census: counter sites recorded to %s\n", fc_path);
            __atomic_store_n(&fc_on, on, __ATOMIC_RELEASE);
        }
        __atomic_store_n(&fc_lock, 0, __ATOMIC_RELEASE);
        if (!on) return;
    }
    double d;
    if (code) {
        uint32_t o = 0; memcpy(&o, (void *)(uintptr_t)field, (size_t)code);
        int sh = 64 - 8 * code;
        d = (double)((int64_t)((v - o) << sh) >> sh);
    } else {
        float a, b; uint32_t w = (uint32_t)v; memcpy(&a, (void *)(uintptr_t)field, 4); memcpy(&b, &w, 4);
        d = (double)b - (double)a;
        if (d != d) d = 0.0;
    }
    while (__atomic_exchange_n(&fc_lock, 1, __ATOMIC_ACQUIRE)) {}
    uint64_t u = __atomic_load_n(&g_upd, __ATOMIC_ACQUIRE);
    Ctx *clk = __atomic_load_n(&g_clock_ctx, __ATOMIC_RELAXED);
    FcSite *t = 0;
    for (uint32_t i = (uint32_t)fc_hash(site) & (FC_SITES - 1), n = 0; n < FC_SITES; i = (i + 1) & (FC_SITES - 1), n++)
        if (fc_site[i].site == site || !fc_site[i].site) { t = &fc_site[i]; break; }
    FcRec *r = 0;
    for (uint32_t i = (uint32_t)fc_hash(site * 31 + field) & (FC_RECS - 1), n = 0; n < 64; i = (i + 1) & (FC_RECS - 1), n++)
        if ((fc_rec[i].site == site && fc_rec[i].field == field) || !fc_rec[i].site) { r = &fc_rec[i]; break; }
    if (t) {
        if (!t->site) { t->site = site; t->last = ~0ull; t->dmin = t->dmax = d; }
        t->visits++;
        t->dsum += d < 0 ? -d : d; if (d < t->dmin) t->dmin = d; if (d > t->dmax) t->dmax = d;
        if (t->last != u) { t->upds++; t->last = u; }
        if (c != clk) t->off++;
        if (r && !r->site) { r->site = site; r->field = field; t->fields++; }
        else if (r) { if (r->last == u) t->same++; else if (r->last + 1 == u) t->consec++; else t->later++; }
        if (r) r->last = u;
    }
    __atomic_store_n(&fc_lock, 0, __ATOMIC_RELEASE);
}

/* Frame counters at any frame rate (the game's lifter/fps_counters.txt: the sites; the lifter makes their +/-1 a call of
 * fps_ci / fps_cf / fps_fs). The game's counters move 1 a frame, made for 60 Hz frames (30 Hz in 30 fps scenes). Each clock
 * update adds its step (frames of the game's own cadence) to an accumulator; G = the whole frames due so far (at most 4
 * an update). A counter visit moves by the frames due since that field's last visit when it also ran in the previous
 * update, so it keeps the game's time at 30, 60, 90, 120, 144 fps or a rate that changes from frame to frame (at a steady
 * 60 fps, step == 1.0 gives the stock 1); a second visit in the same update moves as the first did (a counter the game
 * steps twice a frame); any other visit (the first, a one-off event) moves 1 as made. A countdown never passes 0 in one
 * visit and takes the stock step at 0 (a test of the result for 0 fires as made; hitting 0 owes nothing); an up-counter
 * moves at most 1 a visit (a test for an exact value is not passed over); what a limit holds back is owed to the next
 * visits (at most 8). The rules of B2recomp's fps_patch.py (finding 134), written again for Bayonetta 3.
 * With FPS_COUNTERS_PER_FIELD the limits are the same, but each field has an accumulator of its own in place of G, and the
 * first visit moves by the update's step like any other. */

/* AG_FPS_COUNTERS=0 keeps the stock 1 at any rate (tests: is a fault the sites'). Initialized atomically before
 * the first published tick (and safely on concurrent first use). */
static int fc_sites_on(void) {
    static int v = -1;
    int cur = __atomic_load_n(&v, __ATOMIC_ACQUIRE);
    if (cur < 0) {
        const char *e = getenv("AG_FPS_COUNTERS");
        cur = !(e && !atoi(e));
        __atomic_store_n(&v, cur, __ATOMIC_RELEASE);
    }
    return cur;
}

/* Coherent per-update tick snapshot published by a single writer (the game clock thread) via a seqlock using relaxed
 * atomic payload accesses + release/acquire fences (C11 data-race-free and immune to ring-buffer wraparound). */
typedef struct {
    uint64_t upd;
    uint64_t g;
    float step;
    float outer_scale;
    float ease_step;
} FpsTick;

static uint64_t fc_seq;
static uint64_t fc_cur_upd, fc_cur_g;
static uint32_t fc_cur_step, fc_cur_outer, fc_cur_ease;

static inline uint32_t fc_f2u(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
static inline float fc_u2f(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }

static inline int fc_read_tick(FpsTick *out) {
    for (;;) {
        uint64_t s1 = __atomic_load_n(&fc_seq, __ATOMIC_ACQUIRE);
        if (s1 & 1ull) continue;
        uint64_t upd = __atomic_load_n(&fc_cur_upd, __ATOMIC_RELAXED);
        uint64_t g = __atomic_load_n(&fc_cur_g, __ATOMIC_RELAXED);
        uint32_t st = __atomic_load_n(&fc_cur_step, __ATOMIC_RELAXED);
        uint32_t os = __atomic_load_n(&fc_cur_outer, __ATOMIC_RELAXED);
        uint32_t es = __atomic_load_n(&fc_cur_ease, __ATOMIC_RELAXED);
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        uint64_t s2 = __atomic_load_n(&fc_seq, __ATOMIC_ACQUIRE);
        if (s1 == s2) {
            out->upd = upd;
            out->g = g;
            out->step = fc_u2f(st);
            out->outer_scale = fc_u2f(os);
            out->ease_step = fc_u2f(es);
            return upd != 0;
        }
    }
}

/* Coherent easing step for game easing helpers (fps_ease / fps_ease_map): separate from counter_st if desired. */
static inline float fps_ease_step(void) {
    FpsTick tk;
    return fc_read_tick(&tk) ? tk.ease_step : 1.0f;
}

static inline uint64_t fps_counters_upd(void) {
    return __atomic_load_n(&g_upd, __ATOMIC_ACQUIRE);
}

/* Bucketed 1024 x 16 = 16,384-entry counter table + 256-entry overflow table.
 * Lock hierarchy: primary bucket lock FIRST, then (only if overflow is touched) fc_ovf_lock SECOND.
 * All record reads and mutations happen strictly under the bucket lock, and fc_read_tick() runs AFTER acquiring the
 * bucket lock so concurrent workers on the same field cannot observe stale updates out of order. */
typedef struct {
    uint64_t key, field, S, U;
    double acc;
    int64_t now, carry, pass_new;
    int32_t last_k;
    union { int32_t i; float f; } after;
    float f;
    uint8_t used, mode, active;
} FcCnt;

#define FC_BUCKETS 1024u
#define FC_WAYS 16u
#define FC_OVERFLOW 256u
#define FC_SPARSE_WINDOW 60ull

typedef struct {
    volatile int lock;
    FcCnt e[FC_WAYS];
} FcBucket;

static FcBucket fc_buckets[FC_BUCKETS];
static volatile int fc_ovf_lock;
static uint32_t fc_ovf_used;
static FcCnt fc_ovf[FC_OVERFLOW];
static uint64_t fc_evictions;
static uint64_t fc_active_evictions;

static inline void fc_lock_acq(volatile int *lk) { while (__atomic_exchange_n(lk, 1, __ATOMIC_ACQUIRE)) {} }
static inline void fc_lock_rel(volatile int *lk) { __atomic_store_n(lk, 0, __ATOMIC_RELEASE); }

static void fc_reset_entry(FcCnt *r, uint64_t key, uint64_t field) {
    memset(r, 0, sizeof *r);
    r->used = 1;
    r->key = key;
    r->field = field;
    r->U = ~0ull;
}

static int fc_match_entry(const FcCnt *r, uint64_t key, uint64_t field) {
#if FPS_COUNTERS_PER_FIELD
    (void)key;
    return r->used && r->field == field;
#else
    return r->used && r->key == key && r->field == field;
#endif
}

/* Acquire primary bucket lock (and fc_ovf_lock if *ovf_held becomes 1), read coherent tick, and locate or allocate entry. */
static FcCnt *fc_enter(uint64_t key, uint64_t field, FcBucket **bp, int *ovf_held, FpsTick *tk) {
#if FPS_COUNTERS_PER_FIELD
    uint64_t h = fc_hash(field);
#else
    uint64_t h = fc_hash(key * 0x9E3779B97F4A7C15ull ^ field);
#endif
    FcBucket *b = &fc_buckets[h & (FC_BUCKETS - 1u)];
    *bp = b;
    *ovf_held = 0;
    fc_lock_acq(&b->lock);
    if (!fc_read_tick(tk)) return NULL;

    /* 1. Fast lookup in primary 16-way bucket */
    FcCnt *free_slot = NULL, *inact_slot = NULL, *stale_slot = NULL, *lru_slot = NULL;
    for (uint32_t i = 0; i < FC_WAYS; i++) {
        FcCnt *r = &b->e[i];
        if (fc_match_entry(r, key, field)) return r;
        if (!r->used) { if (!free_slot) free_slot = r; continue; }
        if (!r->active) { if (!inact_slot || r->U < inact_slot->U) inact_slot = r; }
        else if (r->U == ~0ull || (tk->upd >= r->U && tk->upd - r->U > FC_SPARSE_WINDOW)) {
            if (!stale_slot || r->U < stale_slot->U) stale_slot = r;
        }
        if (!lru_slot || r->U < lru_slot->U) lru_slot = r;
    }

    /* 2. If overflow table has any entries, search it first so no duplicate is ever created */
    int has_ovf = __atomic_load_n(&fc_ovf_used, __ATOMIC_ACQUIRE) != 0;
    if (has_ovf) {
        fc_lock_acq(&fc_ovf_lock);
        *ovf_held = 1;
        for (uint32_t i = 0; i < FC_OVERFLOW; i++) {
            if (fc_match_entry(&fc_ovf[i], key, field)) return &fc_ovf[i];
        }
    }

    /* 3. Prefer free, inactive, or stale slot in primary bucket */
    FcCnt *pick = free_slot ? free_slot : inact_slot ? inact_slot : stale_slot;
    if (pick) {
        if (*ovf_held) { fc_lock_rel(&fc_ovf_lock); *ovf_held = 0; }
        if (pick->used) __atomic_fetch_add(&fc_evictions, 1, __ATOMIC_RELAXED);
        fc_reset_entry(pick, key, field);
        return pick;
    }

    /* 4. All 16 ways in primary bucket are active and recent: spill into overflow table */
    if (!*ovf_held) {
        fc_lock_acq(&fc_ovf_lock);
        *ovf_held = 1;
        for (uint32_t i = 0; i < FC_OVERFLOW; i++) {
            if (fc_match_entry(&fc_ovf[i], key, field)) return &fc_ovf[i];
        }
    }
    FcCnt *ov_free = NULL, *ov_inact = NULL, *ov_stale = NULL;
    for (uint32_t i = 0; i < FC_OVERFLOW; i++) {
        FcCnt *r = &fc_ovf[i];
        if (!r->used) { if (!ov_free) ov_free = r; continue; }
        if (!r->active) { if (!ov_inact || r->U < ov_inact->U) ov_inact = r; }
        else if (r->U == ~0ull || (tk->upd >= r->U && tk->upd - r->U > FC_SPARSE_WINDOW)) {
            if (!ov_stale || r->U < ov_stale->U) ov_stale = r;
        }
    }
    FcCnt *ov_pick = ov_free ? ov_free : ov_inact ? ov_inact : ov_stale;
    if (ov_pick) {
        if (!ov_pick->used) __atomic_fetch_add(&fc_ovf_used, 1, __ATOMIC_RELEASE);
        else __atomic_fetch_add(&fc_evictions, 1, __ATOMIC_RELAXED);
        fc_reset_entry(ov_pick, key, field);
        return ov_pick;
    }

    /* 5. Even all 256 overflow slots are active: evict LRU in primary bucket as last resort */
    fc_lock_rel(&fc_ovf_lock);
    *ovf_held = 0;
    __atomic_fetch_add(&fc_evictions, 1, __ATOMIC_RELAXED);
    __atomic_fetch_add(&fc_active_evictions, 1, __ATOMIC_RELAXED);
    fc_reset_entry(lru_slot, key, field);
    return lru_slot;
}

static inline void fc_leave(FcBucket *b, int ovf_held) {
    if (ovf_held) fc_lock_rel(&fc_ovf_lock);
    fc_lock_rel(&b->lock);
}

static void fc_limit(FcCnt *r, int64_t *de, int64_t keep) {
    if (*de > keep) { r->carry += *de - keep; if (r->carry > 8) r->carry = 8; *de = keep; }
}

#if FPS_COUNTERS_PER_FIELD
static int64_t fc_step_pf(FcCnt *r, const FpsTick *tk, uint64_t key, int fresh) {
    uint64_t n = tk->upd;
    int64_t de;
    if (!fresh && r->U == n) {
        de = r->pass_new + r->carry;
        r->carry = 0;
        if (de > 8) { r->carry = de - 8; de = 8; }
        return de;
    }
    if (fresh) { r->acc = 0.0; r->carry = 0; r->pass_new = 0; r->active = 1; }
    float st = tk->step * FPS_SITE_SCALE(key, tk->outer_scale);
    if (!isfinite(st) || st < 0.0f) st = 0.0f;
    else if (st > 4.0f) st = 4.0f;
    r->acc += (double)st;
    int64_t new_de = (int64_t)floor(r->acc + 1e-6);
    if (new_de < 0) new_de = 0;
    if (new_de > 4) { new_de = 4; r->acc = 0.0; }
    else r->acc -= (double)new_de;
    r->pass_new = new_de;
    de = new_de + r->carry;
    r->carry = 0;
    if (de > 8) { r->carry = de - 8; de = 8; }
    r->U = n;
    return de;
}
#else
static int64_t fc_visit_legacy(FcCnt *r, const FpsTick *tk) {
    uint64_t n = tk->upd, g = tk->g;
    int64_t de;
    if (r->U != ~0ull && n < r->U) return 0;
    if (r->U == n) de = r->now;
    else {
        if (r->U == n - 1) { de = (int64_t)(g - r->S); if (de < 0) de = 0; if (de > 4) de = 4; de += r->carry; }
        else de = 1;
        r->carry = 0;
        if (de > 8) { r->carry = de - 8; de = 8; }
        r->now = de;
    }
    r->S = g; r->U = n; r->active = 1;
    return de;
}
#endif

/* an integer counter's add / sub of k (w: its value before): what it moves by */
uint32_t fps_ci(Ctx *c, uint64_t key, uint64_t field, uint32_t wb, int k, int sign) {
    (void)c;
    if (!fc_sites_on() || k <= 0) return (uint32_t)k;
    if (!__atomic_load_n(&g_upd, __ATOMIC_ACQUIRE)) return (uint32_t)k;
    FcBucket *b; int ovf; FpsTick tk;
    FcCnt *r = fc_enter(key, field, &b, &ovf, &tk);
    if (!r) { fc_leave(b, ovf); return (uint32_t)k; }
    int32_t w = (int32_t)wb;
    uint32_t ret;
#if FPS_COUNTERS_PER_FIELD
    uint64_t n = tk.upd;
    uint8_t mode = (uint8_t)(sign > 0 ? 1 : 0);
    if (r->U != ~0ull && n < r->U) { fc_leave(b, ovf); return 0; }
    /* another site of the field, or code that is no site, moved it since: what a limit held back is not owed to this visit. The
     * fraction stays: started anew at every such visit it would never reach a whole frame above 60 fps, and the counter would stop. */
    if (r->mode != mode || r->last_k != k || w != r->after.i) { r->carry = 0; r->mode = mode; r->last_k = k; }
    if (sign < 0 && w <= 0) {
        r->acc = 0.0; r->carry = 0; r->pass_new = 0; r->active = 0; r->after.i = 0; r->U = n;
        fc_leave(b, ovf);
        return (uint32_t)k;
    }
    int fresh = !r->active || (r->U != ~0ull && n > r->U && n - r->U > FC_SPARSE_WINDOW);
    int64_t de = fc_step_pf(r, &tk, key, fresh);
    if (sign < 0) {
        int64_t keep = 1 + ((int64_t)w - 1) / (int64_t)k;
        if (de >= keep) { de = keep; r->carry = 0; r->acc = 0.0; r->pass_new = 0; r->active = 0; r->after.i = 0; }
        else r->after.i = (int32_t)((int64_t)w - (int64_t)k * de);
    } else {
        fc_limit(r, &de, 1);
        r->after.i = (int32_t)((int64_t)w + (int64_t)k * de);
    }
    ret = (uint32_t)((int64_t)k * de);
#else
    int64_t de = fc_visit_legacy(r, &tk);
    /* at 0 a countdown takes the stock step and owes nothing: frames of 2+ below 60 fps would pile up there and cut the next
     * window short (Witch Time #134); hitting 0 on this visit clears carry for the same reason */
    if (sign < 0 && w == 0) { r->carry = 0; r->active = 0; fc_leave(b, ovf); return (uint32_t)k; }
    if (sign < 0) {
        int64_t keep = w > k ? 1 + (w - k) / k : 1;
        if (de >= keep) { de = keep; r->carry = 0; r->active = 0; }
    } else fc_limit(r, &de, 1);
    ret = (uint32_t)((int64_t)k * de);
#endif
    fc_leave(b, ovf);
    return ret;
}

/* a float counter's add of +/-1.0 (w: its value before): the frames that multiply the 1.0 */
int fps_cf(Ctx *c, uint64_t key, uint64_t field, float w, int sign) {
    (void)c;
    if (!fc_sites_on()) return 1;
    if (!__atomic_load_n(&g_upd, __ATOMIC_ACQUIRE)) return 1;
    FcBucket *b; int ovf; FpsTick tk;
    FcCnt *r = fc_enter(key, field, &b, &ovf, &tk);
    if (!r) { fc_leave(b, ovf); return 1; }
    int ret;
#if FPS_COUNTERS_PER_FIELD
    uint64_t n = tk.upd;
    uint8_t mode = (uint8_t)(2u | (sign > 0 ? 1u : 0u));
    if (r->U != ~0ull && n < r->U) { fc_leave(b, ovf); return 0; }
    if (r->mode != mode || fabsf(w - r->after.f) > 1e-3f) { r->carry = 0; r->mode = mode; r->last_k = 1; }      /* as in fps_ci */
    if (sign < 0 && (!isfinite(w) || w <= 0.0f)) {
        r->acc = 0.0; r->carry = 0; r->pass_new = 0; r->active = 0; r->after.f = 0.0f; r->U = n;
        fc_leave(b, ovf);
        return 1;
    }
    int fresh = !r->active || !isfinite(w) || (r->U != ~0ull && n > r->U && n - r->U > FC_SPARSE_WINDOW);
    int64_t de = fc_step_pf(r, &tk, key, fresh);
    if (sign < 0) {
        int64_t keep = w >= 16777216.0f ? 16777216 : (int64_t)ceilf(w);
        if (keep < 1) keep = 1;
        if (de >= keep) { de = keep; r->carry = 0; r->acc = 0.0; r->pass_new = 0; r->active = 0; r->after.f = 0.0f; }
        else r->after.f = w - (float)de;
    } else {
        fc_limit(r, &de, 1);
        r->after.f = w + (float)de;
    }
    ret = (int)de;
#else
    int64_t de = fc_visit_legacy(r, &tk);
    if (sign < 0 && w <= 0.0f) { r->carry = 0; r->active = 0; fc_leave(b, ovf); return 1; }
    /* bound before float->int64 conversion so FLT_MAX / +Inf cannot overflow int64_t (de <= 8) */
    int64_t keep = sign < 0 ? (w >= 16.0f ? 16 : (w >= 2.0f ? 1 + (int64_t)(w - 1.0f) : 1)) : 1;
    fc_limit(r, &de, keep);
    ret = (int)de;
#endif
    fc_leave(b, ovf);
    return ret;
}

/* a float the game adds a per-frame amount to (x +/- a): the factor of a.
 * In FPS_COUNTERS_PER_FIELD mode: stateless coherent step * site_scale (no cold-visit jump, paired-key break, or table pressure).
 * In legacy mode (default 0): step on consecutive update, same factor on repeat in update, 1.0f on cold/one-off visit. */
float fps_fs(Ctx *c, uint64_t key, uint64_t field) {
    (void)c;
    if (!fc_sites_on()) return 1.0f;
    FpsTick tk;
    if (!fc_read_tick(&tk)) return 1.0f;
#if FPS_COUNTERS_PER_FIELD
    (void)field;
    float f = tk.step * FPS_SITE_SCALE(key, tk.outer_scale);
    if (!isfinite(f) || f < 0.0f) return 0.0f;
    return f > 4.0f ? 4.0f : f;
#else
    FcBucket *b; int ovf;
    FcCnt *r = fc_enter(key, field, &b, &ovf, &tk);
    if (!r) { fc_leave(b, ovf); return 1.0f; }
    uint64_t n = tk.upd;
    float f = r->U == n ? r->f : r->U == n - 1 ? tk.step : 1.0f;
    r->f = f; r->U = n; r->S = tk.g; r->active = 1;
    fc_leave(b, ovf);
    return f;
#endif
}

/* once per update of the game's clock, on its single clock thread: publish coherent step, outer_scale, ease_step and update count */
void fps_counters_tick_ex(Ctx *c, float step, float outer_scale, float ease_step) {
    static double acc;
    static uint64_t g;
    (void)fc_sites_on();                                    /* ensure initialized before first tick is published */
    __atomic_store_n(&g_clock_ctx, c, __ATOMIC_RELAXED);
#if FPS_COUNTERS_PER_FIELD
    float st = (!isnan(step) && step >= 0.0f) ? (step > 4.0f ? 4.0f : step) : 0.0f;
    float os = (isfinite(outer_scale) && outer_scale >= 0.0f) ? (outer_scale > 4.0f ? 4.0f : outer_scale) : 1.0f;
    float es = (!isnan(ease_step) && ease_step >= 0.0f) ? (ease_step > 4.0f ? 4.0f : ease_step) : 1.0f;
    acc += (double)st;
    int t = (int)floor(acc + 1e-6);
    if (t < 0) t = 0;
    if (t > 4) { t = 4; acc = 0.0; }
    else acc -= (double)t;
#else
    int ok = step > 0.0f && step == step;
    float st = ok ? step : 1.0f;
    float os = (isfinite(outer_scale) && outer_scale >= 0.0f) ? outer_scale : 1.0f;
    float es = (ease_step > 0.0f && ease_step == ease_step) ? ease_step : 1.0f;
    acc += ok ? (double)step : 0.0;
    int t = acc >= 5.0 ? 5 : (int)(acc + 1e-3);
    if (t > 4) { t = 4; acc = 4.0; }
    acc -= t; if (acc < 0) acc = 0;
#endif
    g += (uint64_t)t;
    uint64_t next_u = __atomic_load_n(&g_upd, __ATOMIC_RELAXED) + 1ull;
    uint64_t seq = __atomic_load_n(&fc_seq, __ATOMIC_RELAXED);
    /* seqlock writer protocol: odd seq + release fence prevents payload stores from hoisting before seq+1 */
    __atomic_store_n(&fc_seq, seq + 1ull, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_RELEASE);
    __atomic_store_n(&fc_cur_upd, next_u, __ATOMIC_RELAXED);
    __atomic_store_n(&fc_cur_g, g, __ATOMIC_RELAXED);
    __atomic_store_n(&fc_cur_step, fc_f2u(st), __ATOMIC_RELAXED);
    __atomic_store_n(&fc_cur_outer, fc_f2u(os), __ATOMIC_RELAXED);
    __atomic_store_n(&fc_cur_ease, fc_f2u(es), __ATOMIC_RELAXED);
    __atomic_store_n(&fc_seq, seq + 2ull, __ATOMIC_RELEASE);
    if (__atomic_load_n(&fc_on, __ATOMIC_ACQUIRE) > 0) {
        while (__atomic_exchange_n(&fc_lock, 1, __ATOMIC_ACQUIRE)) {}
        __atomic_store_n(&g_upd, next_u, __ATOMIC_RELEASE);
        if (next_u % 1200 == 0) fc_dump(next_u);
        __atomic_store_n(&fc_lock, 0, __ATOMIC_RELEASE);
    } else {
        __atomic_store_n(&g_upd, next_u, __ATOMIC_RELEASE);
    }
}

void fps_counters_tick(Ctx *c, float step) {
    fps_counters_tick_ex(c, step, 1.0f, step);
}
#endif

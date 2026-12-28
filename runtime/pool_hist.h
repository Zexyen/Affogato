/* Which slots of the texture and sampler pools changed last: a cached lookup stays valid while its own two slots did not
 * change. Included by nvn_gl.c and, with pool types of its own, by tests/pool_hist_test.c. Needs TexPool and SamplerPool. */
#pragma once
static SRWLOCK g_pool_lock = SRWLOCK_INIT;
static volatile LONG64 g_pool_gen;                     /* #257: counts every change of a texture or sampler pool (nvn_front_pool_gen) */
static volatile LONG64 g_pool_full_gen;                /* R2: bumped on pool finalize; selective history below avoids global cache flushes */
typedef struct { TexPool *tp; SamplerPool *sp; uint32_t id; LONG64 gen; } PoolHistEnt;
#define POOL_HIST_N 64
static PoolHistEnt g_pool_hist[POOL_HIST_N];
/* Both bumps: with g_pool_lock held exclusively */
static inline void pool_gen_bump_slot(TexPool *tp, SamplerPool *sp, uint32_t id) {
    LONG64 ng = g_pool_gen + 1;
    PoolHistEnt *h = &g_pool_hist[ng & (POOL_HIST_N - 1)];
    h->tp = tp; h->sp = sp; h->id = id; h->gen = ng;
    __atomic_store_n(&g_pool_gen, ng, __ATOMIC_RELEASE);
}
static inline void pool_gen_bump_full(void) {
    LONG64 ng = g_pool_gen + 1;
    g_pool_full_gen = ng;
    __atomic_store_n(&g_pool_gen, ng, __ATOMIC_RELEASE);
}
static inline LONG64 pool_gen_now(void) { return __atomic_load_n(&g_pool_gen, __ATOMIC_ACQUIRE); }
static int pool_unchanged(TexPool *tp, SamplerPool *sp, uint64_t nh, LONG64 old_gen, LONG64 cur_gen) {
    if (cur_gen == old_gen) return 1;
    if (old_gen < 0 || cur_gen < old_gen || cur_gen - old_gen > POOL_HIST_N) return 0;
    uint32_t tid = (uint32_t)nh & 0xfffffu, sid = (uint32_t)(nh >> 20) & 0xfffu;
    int ok = 1;
    AcquireSRWLockShared(&g_pool_lock);
    LONG64 live_gen = __atomic_load_n(&g_pool_gen, __ATOMIC_RELAXED);
    if (cur_gen > live_gen || live_gen - old_gen > POOL_HIST_N || old_gen < g_pool_full_gen) {
        ok = 0;
    } else {
        for (LONG64 g = old_gen + 1; g <= cur_gen; g++) {
            const PoolHistEnt *h = &g_pool_hist[g & (POOL_HIST_N - 1)];
            if (h->gen != g || (h->tp == tp && h->id == tid) || (h->sp == sp && h->id == sid)) {
                ok = 0;
                break;
            }
        }
    }
    ReleaseSRWLockShared(&g_pool_lock);
    return ok;
}

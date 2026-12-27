/* Concurrency and wraparound stress test for the SRWLOCK-guarded pool generation history
 * protocol used by nvn_gl.c (nvn_front_pool_gen / nvn_front_pool_unchanged).
 * Verifies:
 *  - Concurrent readers and writers across 64+ writes (full ring wrap)
 *  - Pool finalization invalidation (g_pool_full_gen)
 *  - Re-registration after finalize / overwrite of same slot vs unrelated slots
 *  - Zero false "unchanged" answers when a slot's value or pool state actually changed */
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { int id; uint64_t val[32]; int alive; } FakeTexPool;
typedef struct { int id; uint64_t val[32]; int alive; } FakeSmpPool;
typedef struct { FakeTexPool *tp; FakeSmpPool *sp; uint32_t id; LONG64 gen; } PoolHistEnt;

#define POOL_HIST_N 64
static SRWLOCK g_pool_lock = SRWLOCK_INIT;
static volatile LONG64 g_pool_gen;
static volatile LONG64 g_pool_full_gen;
static PoolHistEnt g_pool_hist[POOL_HIST_N];

static inline void pool_gen_bump_slot(FakeTexPool *tp, FakeSmpPool *sp, uint32_t id) {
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
static LONG64 pool_gen_now(void) { return __atomic_load_n(&g_pool_gen, __ATOMIC_ACQUIRE); }
static int pool_unchanged(FakeTexPool *tp, FakeSmpPool *sp, uint64_t nh, LONG64 old_gen, LONG64 cur_gen) {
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

static FakeTexPool g_tp[2];
static FakeSmpPool g_sp[2];
static volatile LONG g_stop;
static volatile LONG g_errors;

static void read_pair(FakeTexPool *tp, FakeSmpPool *sp, uint32_t tid, uint32_t sid, uint64_t *tv, uint64_t *sv, LONG64 *gen_out) {
    AcquireSRWLockShared(&g_pool_lock);
    *gen_out = __atomic_load_n(&g_pool_gen, __ATOMIC_RELAXED);
    *tv = tp->alive ? tp->val[tid] : ~0ULL;
    *sv = sp->alive ? sp->val[sid] : ~0ULL;
    ReleaseSRWLockShared(&g_pool_lock);
}

static DWORD WINAPI writer_fn(void *arg) {
    uint32_t w = (uint32_t)(uintptr_t)arg;
    uint64_t seq = 1 + (uint64_t)w * 1000000ULL;
    for (int iter = 0; iter < 4000; iter++) {
        int action = (iter + (int)w * 7) % 100;
        AcquireSRWLockExclusive(&g_pool_lock);
        if (action == 99) {
            /* Pool finalize + immediate re-init */
            g_tp[w & 1].alive = 0;
            pool_gen_bump_full();
            g_tp[w & 1].alive = 1;
            g_tp[w & 1].val[0] = ++seq;
            pool_gen_bump_slot(&g_tp[w & 1], NULL, 0);
        } else if (action < 50) {
            uint32_t slot = (uint32_t)((iter + w) % 32);
            uint64_t nv = (action % 5 == 0) ? g_tp[w & 1].val[slot] : ++seq; /* includes identical writes */
            if (g_tp[w & 1].val[slot] != nv) {
                g_tp[w & 1].val[slot] = nv;
                pool_gen_bump_slot(&g_tp[w & 1], NULL, slot);
            }
        } else {
            uint32_t slot = (uint32_t)((iter + w) % 32);
            uint64_t nv = ++seq;
            if (g_sp[w & 1].val[slot] != nv) {
                g_sp[w & 1].val[slot] = nv;
                pool_gen_bump_slot(NULL, &g_sp[w & 1], slot);
            }
        }
        ReleaseSRWLockExclusive(&g_pool_lock);
    }
    return 0;
}

static DWORD WINAPI reader_fn(void *arg) {
    uint32_t r = (uint32_t)(uintptr_t)arg;
    FakeTexPool *tp = &g_tp[r & 1];
    FakeSmpPool *sp = &g_sp[(r >> 1) & 1];
    uint32_t tid = (r * 3u) & 31u, sid = (r * 5u + 1u) & 31u;
    uint64_t nh = (uint64_t)tid | ((uint64_t)sid << 20);
    uint64_t cached_tv = 0, cached_sv = 0;
    LONG64 cached_gen = 0;
    read_pair(tp, sp, tid, sid, &cached_tv, &cached_sv, &cached_gen);

    while (!__atomic_load_n(&g_stop, __ATOMIC_ACQUIRE)) {
        LONG64 cur = pool_gen_now();
        if (pool_unchanged(tp, sp, nh, cached_gen, cur)) {
            /* Because cur might already be older than live_gen, re-verify under lock that either
             * the slot STILL matches cached_{tv,sv} OR a write strictly AFTER cur modified it! */
            AcquireSRWLockShared(&g_pool_lock);
            LONG64 live = __atomic_load_n(&g_pool_gen, __ATOMIC_RELAXED);
            uint64_t now_tv = tp->alive ? tp->val[tid] : ~0ULL;
            uint64_t now_sv = sp->alive ? sp->val[sid] : ~0ULL;
            if (now_tv != cached_tv || now_sv != cached_sv) {
                /* Only legal if live > cur and a change occurred strictly after cur (or wrapped past cur) */
                if (live == cur) {
                    fprintf(stderr, "FAIL: pool_unchanged returned 1 at cur=%lld but value changed!\n", (long long)cur);
                    InterlockedIncrement(&g_errors);
                }
            }
            ReleaseSRWLockShared(&g_pool_lock);
            cached_gen = cur;
        } else {
            read_pair(tp, sp, tid, sid, &cached_tv, &cached_sv, &cached_gen);
        }
    }
    return 0;
}

int main(void) {
    /* Deterministic edge-case checks first */
    g_tp[0].alive = g_tp[1].alive = g_sp[0].alive = g_sp[1].alive = 1;
    uint64_t nh = 3u | (7u << 20);
    LONG64 g0 = pool_gen_now();

    /* Unrelated slot writes up to 64 entries stay unchanged */
    for (int i = 0; i < 64; i++) {
        AcquireSRWLockExclusive(&g_pool_lock);
        pool_gen_bump_slot(&g_tp[0], NULL, 4u);
        ReleaseSRWLockExclusive(&g_pool_lock);
    }
    LONG64 g64 = pool_gen_now();
    if (!pool_unchanged(&g_tp[0], &g_sp[0], nh, g0, g64)) { fprintf(stderr, "FAIL: 64 unrelated writes should be unchanged\n"); return 1; }

    /* 65th write exceeds ring history -> MUST return 0 */
    AcquireSRWLockExclusive(&g_pool_lock);
    pool_gen_bump_slot(&g_tp[0], NULL, 4u);
    ReleaseSRWLockExclusive(&g_pool_lock);
    if (pool_unchanged(&g_tp[0], &g_sp[0], nh, g0, pool_gen_now())) { fprintf(stderr, "FAIL: 65 writes must invalidate\n"); return 1; }

    /* Target texture slot write -> MUST return 0 */
    LONG64 g1 = pool_gen_now();
    AcquireSRWLockExclusive(&g_pool_lock);
    pool_gen_bump_slot(&g_tp[0], NULL, 3u);
    ReleaseSRWLockExclusive(&g_pool_lock);
    if (pool_unchanged(&g_tp[0], &g_sp[0], nh, g1, pool_gen_now())) { fprintf(stderr, "FAIL: matching tid must invalidate\n"); return 1; }

    /* Target sampler slot write -> MUST return 0 */
    LONG64 g2 = pool_gen_now();
    AcquireSRWLockExclusive(&g_pool_lock);
    pool_gen_bump_slot(NULL, &g_sp[0], 7u);
    ReleaseSRWLockExclusive(&g_pool_lock);
    if (pool_unchanged(&g_tp[0], &g_sp[0], nh, g2, pool_gen_now())) { fprintf(stderr, "FAIL: matching sid must invalidate\n"); return 1; }

    /* Pool finalize -> MUST return 0 even for unrelated pool/slot */
    LONG64 g3 = pool_gen_now();
    AcquireSRWLockExclusive(&g_pool_lock);
    pool_gen_bump_full();
    ReleaseSRWLockExclusive(&g_pool_lock);
    if (pool_unchanged(&g_tp[0], &g_sp[0], nh, g3, pool_gen_now())) { fprintf(stderr, "FAIL: finalize must invalidate\n"); return 1; }

    /* Concurrent 4-writer / 4-reader stress test */
    HANDLE wr[4], rd[4];
    for (int i = 0; i < 4; i++) rd[i] = CreateThread(NULL, 0, reader_fn, (void *)(uintptr_t)i, 0, NULL);
    for (int i = 0; i < 4; i++) wr[i] = CreateThread(NULL, 0, writer_fn, (void *)(uintptr_t)i, 0, NULL);
    for (int i = 0; i < 4; i++) { WaitForSingleObject(wr[i], INFINITE); CloseHandle(wr[i]); }
    __atomic_store_n(&g_stop, 1, __ATOMIC_RELEASE);
    for (int i = 0; i < 4; i++) { WaitForSingleObject(rd[i], INFINITE); CloseHandle(rd[i]); }

    if (g_errors != 0) return 1;
    printf("pool_hist_test: ok (final gen=%lld)\n", (long long)pool_gen_now());
    return 0;
}

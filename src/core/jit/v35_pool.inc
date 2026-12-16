/* Included by jit.c only in the private V35_POOL build. One live JIT
 * context supplies all six tails. CPU writes grow upwards, loans downwards.
 * The end of each CPU prefix is read afresh on every allocation. */
#include "v35_pool.h"

enum { V35_REC, V35_BLOCK, V35_META, V35_COUNT };
static interp_ctx_t *v35_owner;
static unsigned v35_generation = 1;
static uintptr_t v35_top[2][V35_COUNT];

#ifdef V35_AUX_LAYERS
enum { V35_LAYERS = 5, V35_BYTES = 256 * 192 * 4 };
static void *v35_video_core;
static uintptr_t v35_base[V35_LAYERS], v35_limit[V35_LAYERS];
static int v35_dirty;

static void v35_video_reset(void)
{
    for (int i = 0; i < V35_LAYERS; ++i) v35_limit[i] = v35_base[i] + V35_BYTES;
}

void v35_video_fast(void *core, void *back, void *depth0, void *depth1, void *attr0, void *attr1)
{
    if (v35_video_core || !v35_owner || core != v35_owner->cpu[0].core) return;
    v35_video_core = core;
    v35_base[0] = (uintptr_t) back;
    v35_base[1] = (uintptr_t) depth0;
    v35_base[2] = (uintptr_t) depth1;
    v35_base[3] = (uintptr_t) attr0;
    v35_base[4] = (uintptr_t) attr1;
    v35_video_reset();
}

void v35_video_end(void *core, int restore)
{
    if (!v35_video_core || core != v35_video_core) return;
    v35_revoke();
    v35_video_core = 0;
    /* Exact mode can finish the preceding line and read its back layer. */
    if (restore && v35_dirty)
        for (int i = 0; i < V35_LAYERS; ++i) memset((void *) v35_base[i], 0, V35_BYTES);
    v35_dirty = 0;
}

static void *v35_video_take(unsigned n)
{
    if (!v35_video_core || n > V35_BYTES || v35_owner->cpu[0].core != v35_video_core) return 0;
    int best = 0;
    uintptr_t slack = V35_BYTES;
    for (int i = 0; i < V35_LAYERS; ++i) {
        if (v35_limit[i] - v35_base[i] < n) continue;
        uintptr_t start = (v35_limit[i] - n) & ~(uintptr_t) 7;
        if (start >= v35_base[i] && start - v35_base[i] < slack) {
            best = i;
            slack = start - v35_base[i];
        }
    }
    if (slack == V35_BYTES) return 0;
    v35_dirty = 1;
    v35_limit[best] = v35_base[best] + slack;
    return (void *) v35_limit[best];
}
#endif

unsigned v35_epoch(void)
{
    /* Until the dispatcher finishes a pending flush, the old JIT tables
     * can still refer to decoded records beyond a reset CPU cursor. */
    if (!v35_owner || v35_owner->cpu[0].jit->flush_pending || v35_owner->cpu[1].jit->flush_pending)
        return 0;
    return v35_generation;
}

void v35_revoke(void)
{
    if (!v35_owner) return;
#ifdef V35_AUX_LAYERS
    if (v35_video_core) v35_video_reset();
#endif
    if (!++v35_generation) {   /* Never recycle a generation. */
        v35_owner = 0;
        return;
    }
    for (int c = 0; c < 2; ++c) {
        interp_cpu_t *st = &v35_owner->cpu[c];
        v35_top[c][V35_REC]   = (uintptr_t) (st->recs + st->maxrecs);
        v35_top[c][V35_BLOCK] = (uintptr_t) (st->blocks + st->maxblocks);
        v35_top[c][V35_META]  = (uintptr_t) (st->jit->meta + st->jit->maxmeta);
    }
}

static void v35_attach(interp_ctx_t *x)
{
    if (!v35_generation) return;
    v35_owner = x;
    v35_revoke();
}

void v35_forget(interp_cpu_t *st)
{
    if (v35_owner && (st == &v35_owner->cpu[0] || st == &v35_owner->cpu[1])) {
        v35_revoke();
        v35_owner = 0;
    }
}

void v35_decode(interp_cpu_t *st, unsigned records)
{
    if (!v35_owner || st != &v35_owner->cpu[st->arm7]) return;
    uintptr_t *top = v35_top[st->arm7];
    if ((uintptr_t) (st->recs + st->nrecs + records) > top[V35_REC] ||
        (uintptr_t) (st->blocks + st->nblocks + 1) > top[V35_BLOCK])
        v35_revoke();
}

static void v35_metadata(struct jit_cpu *j, unsigned words)
{
    if (v35_owner && j == v35_owner->cpu[j->st->arm7].jit &&
        (uintptr_t) (j->meta + j->nmeta + words) > v35_top[j->st->arm7][V35_META])
        v35_revoke();
}

void *v35_take(unsigned n)
{
    if (!n || !v35_epoch()) return 0;
#ifdef V35_AUX_LAYERS
    void *video = v35_video_take(n);
    if (video) return video;
#endif
    /* Best fit, leaving room for further decodes. Without headroom, a
     * small allocation filling a single tail can lose the other five on
     * the next block. These are preferences only, never CPU limits. */
    static const unsigned reserve[2][V35_COUNT] = {
        { 128 * 1024, 24 * 1024, 12 * 1024 },
        {  16 * 1024,  4 * 1024,  2 * 1024 }
    };
    uintptr_t *best = 0, chosen = 0, slack = 0;
    int guarded = 0;
    for (int c = 0; c < 2; ++c) {
        interp_cpu_t *st = &v35_owner->cpu[c];
        uintptr_t lo[V35_COUNT] = {
            (uintptr_t) (st->recs + st->nrecs),
            (uintptr_t) (st->blocks + st->nblocks),
            (uintptr_t) (st->jit->meta + st->jit->nmeta)
        };
        for (int k = 0; k < V35_COUNT; ++k) {
            uintptr_t *top = &v35_top[c][k];
            if (*top < lo[k] || *top - lo[k] < n) continue;
            uintptr_t start = (*top - n) & ~(uintptr_t) 7;
            if (start < lo[k]) continue;
            uintptr_t left = start - lo[k];
            int room = left >= reserve[c][k];
            if (!best || room > guarded || (room == guarded && (room ? left < slack : left > slack))) {
                best = top;
                chosen = start;
                slack = left;
                guarded = room;
            }
        }
    }
    if (best) *best = chosen;
    return (void *) chosen;
}

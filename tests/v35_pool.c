/* Private pool pilot. Compile with -DV35_POOL -DNO_THREADS, optionally
 * -DV35_VIDEO_POOL. The synthetic contexts have no executable allocations. */
#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include "../src/core/jit/jit_int.h"
#include "../src/core/jit/v35_pool.inc"

enum { N = 64 };
static interp_ctx_t ctx;
static struct jit_cpu jit[2];
static _Alignas(8) interp_rec_t records[2][N];
static _Alignas(8) interp_blk_t blocks[2][N];
static _Alignas(8) uint32_t meta[2][N];

static void reset(void)
{
    for (int i = 0; i < 2; ++i) {
        interp_cpu_t *st = &ctx.cpu[i];
        st->core = &ctx;
        st->arm7 = i;
        st->recs = records[i];
        st->blocks = blocks[i];
        st->nblocks = st->maxblocks = st->nrecs = st->maxrecs = N;
        st->jit = &jit[i];
        jit[i].st = st;
        jit[i].meta = meta[i];
        jit[i].nmeta = jit[i].maxmeta = N;
    }
    v35_attach(&ctx);
    assert(v35_epoch() && !v35_take(1));
}

static void cpu(int c)
{
    reset();
    interp_cpu_t *st = &ctx.cpu[c];
    struct jit_cpu *j = st->jit;
    unsigned e = v35_epoch();
    st->nrecs -= 4;
    st->nblocks -= 2;
    unsigned len = 2 * sizeof(interp_rec_t);
    void *p = v35_take(len);
    assert(p == &records[c][N - 2]);
    v35_decode(st, 2);  /* END included, meeting exactly at start of loan */
    assert(v35_epoch() == e);
    v35_decode(st, 3);
    assert(v35_epoch() && v35_epoch() != e);
    e = v35_epoch();
    st->nrecs = N - 1;
    st->nblocks = N - 3;
    assert(v35_take(2 * sizeof(interp_blk_t)) == &blocks[c][N - 2]);
    v35_decode(st, 1);
    assert(v35_epoch() == e);
    st->nblocks++;
    v35_decode(st, 1);
    assert(v35_epoch() && v35_epoch() != e);
    e = v35_epoch();
    st->nrecs = st->nblocks = N;
    j->nmeta = N - 7;
    meta[c][N - 7] = 0x76543210;
    assert(!v35_take(0) && !v35_take(UINT_MAX) && !v35_take(25));
    assert(v35_take(9) == &meta[c][N - 4]);
    assert(v35_take(1) == &meta[c][N - 6]);
    assert(!v35_take(1) && meta[c][N - 7] == 0x76543210);
    j->nmeta -= 1;
    v35_metadata(j, 2);
    assert(v35_epoch() == e);
    v35_metadata(j, 4);
    assert(v35_epoch() && v35_epoch() != e);
    assert(v35_take(32) == &meta[c][N - 8]); /* whole pool reclaimed */
    j->flush_pending = 1;
    assert(!v35_epoch() && !v35_take(1));
    v35_revoke();
    j->flush_pending = 0;
    e = v35_epoch();
    v35_forget(st);
    assert(!v35_epoch() && !v35_take(1));
    v35_attach(&ctx);
    assert(v35_epoch() && v35_epoch() != e);
}

#ifdef V35_AUX_LAYERS
static _Alignas(8) unsigned char plane[5][V35_BYTES + 16];
static void video(void)
{
    reset();
    unsigned e = v35_epoch();
    ctx.cpu[0].nrecs = N - 2;
    ctx.cpu[0].nblocks = N - 1;
    memset(plane, 0x55, sizeof plane);
    v35_video_fast(&ctx, plane[0]+4, plane[1]+4, plane[2]+4, plane[3]+4, plane[4]+4);
    for (int i = 0; i < 5; i++) {
        assert(!v35_take(V35_BYTES));
        void *p = v35_take(V35_BYTES - 4);
        assert(p == plane[i] + 8);
        memset(p, 0xa5, V35_BYTES - 4);
        /* Repeated registration must not recycle live allocations. */
        v35_video_fast(&ctx, plane[0]+4, plane[1]+4, plane[2]+4, plane[3]+4, plane[4]+4);
    }
    assert(v35_take(8) == (unsigned char *)&records[0][N] - 8);
    assert(v35_epoch() == e);
    v35_decode(&ctx.cpu[0], 2);
    assert(v35_epoch() != e);
    assert(v35_take(8) == plane[0] + V35_BYTES - 8);
    e = v35_epoch();
    v35_video_end(&ctx, 1);
    assert(v35_epoch() && v35_epoch() != e && !v35_take(V35_BYTES - 4));
    for (int i = 0; i < 5; i++) {
        for (unsigned k = 0; k < sizeof plane[i]; k++)
            assert(plane[i][k] == (k < 4 || k >= V35_BYTES + 4 ? 0x55 : 0));
    }
}
#endif

int main(void)
{
    assert(!v35_epoch() && !v35_take(1));
    cpu(0);
    cpu(1);
#ifdef V35_AUX_LAYERS
    video();
#endif
    v35_generation = UINT_MAX;
    v35_revoke();
    v35_attach(&ctx);
    assert(!v35_epoch() && !v35_take(1));
    puts("v35_pool ok");
    return 0;
}

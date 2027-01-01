/* join (EXP-0102; scan_join.h): blocks that go on through `Bcc +0; B +0; X`. In a file of its own, so that
 * analyze.c and interp.c know nothing of it. */
#include <stddef.h>
#include "interp.h"
#include "scan_join.h"
#include "../jit/jit.h"

#if defined(__arm__) && !defined(__thumb__) && !defined(IP_STATS)
_Static_assert(offsetof(interp_cpu_t, rmap) == 88, "interp_cpu_t.rmap offset must match scan_join_arm.S");
#endif

/* an_join_fn: the unconditional branch buf[n - 1] ends `Bcc +0; B +0; X`: 1 when X is there to be the block's next record */
static NDS_COLD_FN __attribute__((cold, optimize("no-shrink-wrap"))) int an_join_next(const an_block_t *b, const an_rec_t *buf, int n, an_fetch_fn fetch, void *ctx)
{
    uint32_t nx = b->pc + 4u * (uint32_t) n;
    if (n < 2 || n >= AN_MAX_INSNS || ((nx ^ b->pc) & ~(AN_PAGE - 1)) || !an_join_head(buf[n - 2].word, buf[n - 1].word)) return 0;
    an_rec_t t;
    an_decode_arm(&t, fetch(ctx, nx, 4), nx, b->arm9);
    return an_join_body(&t);
}

#if defined(__arm__) && !defined(__thumb__) && !defined(IP_STATS)
/* Cold fallback for scan_join_arm.S when pc >= MAPB, unmapped, or unaligned */
__attribute__((noinline)) int interp_scan_fallback(an_block_t *b, an_rec_t *buf, uint32_t pc, int thumb, int arm9, an_fetch_fn fetch, void *ctx)
{
    const interp_cpu_t *st = (const interp_cpu_t *) ctx;
    int n = an_scan_block(b, buf, pc, thumb, arm9, fetch, ctx);
    if (__builtin_expect(n >= 2 && !thumb && buf[n - 1].word == 0xEA000000u && b->end == AN_END_BRANCH, 0) &&
        (nds_jit_sdk & JSDK_JOIN) && st->jit && st->ctx && st->ctx->slices)
        n = an_scan_block_join(b, buf, pc, 0, arm9, fetch, ctx, an_join_next);
    return n;
}

/* Cold join continuation for scan_join_arm.S when an ARM block ends with `Bcc +0; B +0` */
__attribute__((noinline)) int interp_scan_join_cold(an_rec_t *buf, uint32_t pc, int arm9, an_fetch_fn fetch, void *ctx, int n)
{
    const interp_cpu_t *st = (const interp_cpu_t *) ctx;
    if ((nds_jit_sdk & JSDK_JOIN) && st->jit && st->ctx && st->ctx->slices) {
        an_block_t b;
        return an_scan_block_join(&b, buf, pc, 0, arm9, fetch, ctx, an_join_next);
    }
    return n;
}
#else
/* interp.c interp_build_block's scan. Joined under the JIT's slices only; nearly every block needs no more than the one
 * test of its last word, so this lies with the hot code (pgo/hot_tns.ld), the rest in the cold block */
int interp_scan_block(an_block_t *b, an_rec_t *buf, uint32_t pc, int thumb, int arm9, an_fetch_fn fetch, void *ctx)
{
    const interp_cpu_t *st = (const interp_cpu_t *) ctx;
    int n = an_scan_block(b, buf, pc, thumb, arm9, fetch, ctx);
    if (__builtin_expect(n >= 2 && !thumb && buf[n - 1].word == 0xEA000000u && b->end == AN_END_BRANCH, 0) &&
        (nds_jit_sdk & JSDK_JOIN) && st->jit && st->ctx && st->ctx->slices)
        n = an_scan_block_join(b, buf, pc, 0, arm9, fetch, ctx, an_join_next);   /* (from the start: it is rare) */
    return n;
}
#endif

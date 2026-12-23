/* join (EXP-0102; scan_join.h): blocks that go on through `Bcc +0; B +0; X`. In a file of its own, so that
 * analyze.c and interp.c stay as their profile (pgo/) knows them and the hand-ordered code keeps its addresses: the
 * same code 0.1 to 1 KB further on cost 0.1 to 0.3% on NSMB and Mario Kart and 3 to 5% on nmap. */
#include "interp.h"
#include "scan_join.h"
#include "../jit/jit.h"

/* the unconditional branch buf[n - 1] ends `Bcc +0; B +0; X`: 1 when X is there to be the block's next record */
static NDS_COLD_FN int an_join_next(const an_block_t *b, const an_rec_t *buf, int n, an_fetch_fn fetch, void *ctx)
{
    uint32_t nx = b->pc + 4u * (uint32_t) n;
    if (n < 2 || n >= AN_MAX_INSNS || ((nx ^ b->pc) & ~(AN_PAGE - 1)) || !an_join_head(buf[n - 2].word, buf[n - 1].word)) return 0;
    an_rec_t t;
    an_decode_arm(&t, fetch(ctx, nx, 4), nx, b->arm9);
    return an_join_body(&t);
}

/* analyze.c an_scan's loop goes on after the unconditional branch buf[n - 1] (ARM state; no target inside the block so
 * far, or it had been cut there); returns the block's count */
static NDS_COLD_FN int an_join_on(an_block_t *b, an_rec_t *buf, int n, an_fetch_fn fetch, void *ctx)
{
    uint32_t pc = b->pc;
    int zeros = 0;
    uint32_t dist = 0xFFFFFFFFu;
    if (!an_join_next(b, buf, n, fetch, ctx)) return n;
    for (;;) {
        uint32_t addr = pc + 4u * (uint32_t) n;
        if (n == AN_MAX_INSNS) { b->end = AN_END_CAP; break; }
        if ((addr ^ pc) & ~(AN_PAGE - 1)) { b->end = AN_END_PAGE; break; }
        an_rec_t *r = &buf[n];
        an_decode_arm(r, fetch(ctx, addr, 4), addr, b->arm9);
        r->pc_value = addr + 8;
        r->hw = 0;
        if ((r->flags & (AF_DIRECT | AF_LINK)) == AF_DIRECT && !(r->target & 1)) {
            uint32_t d = r->target - pc;
            if ((int32_t) d >= 1 && r->target < r->pc && d < dist) dist = d;
        }
        zeros = r->word == 0 ? zeros + 1 : 0;
        n++;
        if (zeros == 4) { b->end = AN_END_ZEROS; break; }
        if ((r->flags & AF_BRANCH) && !(r->flags & AF_COND)) {
            if (an_join_next(b, buf, n, fetch, ctx)) continue;
            b->end = AN_END_BRANCH;
            break;
        }
        if (r->flags & AF_SYSTEM) { b->end = AN_END_SYSTEM; break; }
    }
    if (dist != 0xFFFFFFFFu) {
        n = (int) (dist / 4);
        b->end = AN_END_LOOPHEAD;
    }
    b->count = (uint16_t) n;
    b->next_pc = pc + 4u * (uint32_t) n;
    return n;
}

/* interp.c interp_build_block's scan. Joined under the JIT's slices only; nearly every block needs no more than the one
 * test of its last word, so this lies with the hot code (pgo/hot_tns.ld), the rest in the cold block */
int interp_scan_block(an_block_t *b, an_rec_t *buf, uint32_t pc, int thumb, int arm9, an_fetch_fn fetch, void *ctx)
{
    const interp_cpu_t *st = (const interp_cpu_t *) ctx;
    int n = an_scan_block(b, buf, pc, thumb, arm9, fetch, ctx);
    if (__builtin_expect(n >= 2 && !thumb && buf[n - 1].word == 0xEA000000u && b->end == AN_END_BRANCH, 0) &&
        (nds_jit_sdk & JSDK_JOIN) && st->jit && st->ctx && st->ctx->slices)
        n = an_join_on(b, buf, n, fetch, ctx);
    return n;
}

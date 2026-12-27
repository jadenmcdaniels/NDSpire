/* The NitroSDK templates (jit_tpl_arm.S, EXP-0117): which block starts one, and the copy into it. The code is all in .coldend:
 * it runs once for a block, and nothing whose place in the link is fixed lies after it */
#include <string.h>
#include "jit_int.h"
#include "jit_tpl.h"
#include "../cpu/cpu_select.h"
#include "../cpu/irq_memo.h"

#if JIT_NATIVE
#define TPL_FN __attribute__((noinline, cold, section(".coldend")))
typedef struct { uint16_t nguest, nwatch, nhost, bit, flags, pad; uint32_t w[]; } jit_tpl_t;
extern const uint32_t jit_tpl_index[];
extern const uint32_t jit_tplw_cpsr_dis[];
uint32_t jit_tpl_addr(interp_cpu_t *st, uint32_t k);
int jit_tpl_guard(interp_cpu_t *st, uint32_t *v);

static inline uint32_t tpl_dest(uint32_t pc, uint32_t w) { return pc + 8 + (uint32_t) ((int32_t) (w << 8) >> 6); }

/* 1 = OS_DisableInterrupts, which a template holds besides its own routine, is at pc, in one page, and (watch) blocks that
 * are there now watch every word of it: a write to one drops that block, and nds_memo_gen moves */
static TPL_FN int tpl_callee(interp_cpu_t *st, uint32_t pc, int watch)
{
    const jit_tpl_t *t = (const jit_tpl_t *) (const void *) jit_tplw_cpsr_dis;
    const uint8_t *h = interp_host(st, pc);
    uint32_t n = 4u * t->nguest, at = 0;
    if ((pc & 3u) || !h || memcmp(h, t->w, n)) return 0;
    uint32_t off = (uint32_t) (h - st->membase), page = off >> 12;
    if ((off & 0xFFFu) + n > 0x1000u) return 0;
    while (watch && at < n) {
        uint32_t end = at;
        for (uint32_t bi = st->page_head[page]; bi; ) {
            const interp_blk_t *b = &st->blocks[bi - 1];
            if (b->valid && b->host <= h + at) {
                uint32_t len = interp_blk_bytes(b), e;
                if (b->lit_off == 4 && b->lit_len + 4u > len) len = b->lit_len + 4u;   /* (a template's block: jit_tpl_emit) */
                e = (uint32_t) (b->host - st->membase) + len - off;
                if ((int32_t) e > (int32_t) end) end = e;
            }
            bi = b->pnext[b->page[0] == page ? 0 : 1];
        }
        if (end == at) return 0;
        at = end;
    }
    return 1;
}
/* a template's guard, when ARM9 code has been dropped or the map has changed since v[0] was written (jit_tpl_arm.S GUARD):
 * v[1] = the callee. 1 = it is as it was, and v[0] says so until the next change */
TPL_FN int jit_tpl_guard(interp_cpu_t *st, uint32_t *v)
{
    if (!tpl_callee(st, v[1], 1)) return 0;
    v[0] = nds_memo_gen + st->jit_eseen;
    return 1;
}
/* the entry whose routine starts at block b, or 0 */
static TPL_FN const jit_tpl_t *tpl_find(interp_cpu_t *st, const interp_blk_t *b, uint32_t count)
{
    uint32_t off = (uint32_t) (b->host - st->membase), room = 0x1000u - (off & 0xFFFu), page = off >> 12;
    if (count != b->count || page - st->ctx->cpu[1].jit_cwp0 < 16u) return 0;   /* (not in the WRAM the ARM7 can have) */
    const uint32_t *g = (const uint32_t *) (const void *) b->host;
    for (const uint32_t *x = jit_tpl_index; x[0]; x += 2) {
        if (x[0] != g[0]) continue;
        const jit_tpl_t *t = (const jit_tpl_t *) (const void *) (jit_tpl_index + (int32_t) x[1] / 4);
        uint32_t i = 1;
        if (!(nds_jit_sdk & t->bit) || 4u * t->nwatch > room || b->lit_off + b->lit_len > 4u * t->nwatch) continue;
        if (t->nwatch > 1 && (interp_g_rhost(st, b->pc + 4u) != b->host + 4u ||
                              interp_g_rhost(st, b->pc + 4u * t->nwatch - 4u) != b->host + 4u * t->nwatch - 4u))
            continue;
        for (; i < t->nguest; i++) {
            uint32_t w = t->w[i];
            if (w == TG_ANY) continue;
            if (w != TG_DIS ? g[i] != w : g[i] >> 24 != 0xEBu || !tpl_callee(st, tpl_dest(b->pc + 4 * i, g[i]), 0)) break;
        }
        if (i == t->nguest) return t;
    }
    return 0;
}

/* The template of the routine that starts at block b, at the block's body (o->n = 2 words of head): 0 = none; 1 = it is
 * there and the block's translation follows; 2 = it is the whole block. Every word of the routine is watched from then on as
 * folded literals are (lit_off, lit_len: a changed byte drops the block, jit_epoch checks where they lie): all in the
 * block's own 4 KB page, which maps as one with its first word */
TPL_FN int jit_tpl_emit(interp_cpu_t *st, interp_blk_t *b, uint32_t count, jit_out_t *o)
{
    const jit_tpl_t *t = tpl_find(st, b, count);
    if (!t) return 0;
    uint32_t dev = t->flags & TF_DEV;
    if (dev && (jit_sdk_slot(st->jit, (uint32_t) (b - st->blocks)) < 0 || !jit_tpl_io_ok(st, 0x04000208u))) return 0;
    const uint32_t *g = (const uint32_t *) (const void *) b->host, *h = t->w + t->nguest;
    uint32_t at = (uint32_t) (b->host - st->membase) & 0xFFFu, page = (uint32_t) (b->host - st->membase) >> 12;
    b->lit_off = 4;
    b->lit_len = (uint16_t) (4 * t->nwatch - 4);
    for (uint32_t k = (at + 4) >> 5; k <= (at + 4u * t->nwatch - 1) >> 5; k++) st->gmask[page][k >> 5] |= 1u << (k & 31);
    if (o->n + t->nhost > o->max) { o->fail = 1; return 1; }
    for (uint32_t i = 0; i < t->nhost; i++) {
        uint32_t w = h[i], n = w >> 16 & 0xFFu, here = o->addr + 4 * o->n, to = 0;
        switch (w >> 24) {
        case TH_IOX >> 24:                                     /* (TH_IND's and TH_SELF's top byte too) */
            to = w == TH_SELF ? o->addr + JB_CHECKED : st->jit->stub[w != TH_IND ? JS_IO_X : nds_jit_la0 ? JS_IND_ARM_F0 : JS_IND_ARM_F];
            w = jit_enc_b(14, w != TH_SELF, here, to);
            if (h[i] == TH_IND) {                              /* its class word follows (the 0 after the marker) */
                o->w[o->n++] = w;
                i++;
                w = JI_BX | JI_FUSED;
            }
            break;
        case TH_ADDR >> 24: w = jit_tpl_addr(st, w & 0xFFu); break;
        case TH_CALL >> 24:
            to = st->jit->stub[JS_EXIT_DIRECT];
            w = jit_enc_b(14, 1, here, to);
            o->exits[0].off = (uint16_t) (4 * o->n + 4);       /* (the block's first exit) */
            o->exits[0].flags = (uint16_t) (JE_CHECK | 14u << JE_COND_SHIFT);
            o->exits[0].target = tpl_dest(b->pc + 4 * n, g[n]);
            o->nexits = 1;
            break;
        case TH_PC >> 24: w = b->pc + (w & 0xFFFFu); break;
        case TH_WORD >> 24: w = g[n]; break;
        case TH_ZERO >> 24: w = 0; break;
        case TH_DEST >> 24: w = tpl_dest(b->pc + 4 * n, g[n]); break;
        }
        if (to && !jit_b_reach(here, to)) o->fail = 1;
        o->w[o->n++] = w;
    }
    o->native++;
    if (dev) o->sdk = 1;
    return t->flags & TF_ALL ? 2 : 1;
}

/* the direct I/O path may still serve what the listed blocks reach: the registers' page and OAM (jit_epoch) */
TPL_FN int jit_tpl_io_ok(interp_cpu_t *st, uint32_t a) { return jit_io_thunk_ok(st, a) && jit_io_thunk_ok(st, 0x07000000u); }

/* tests: the index of the template that the live block at pc starts with (its body's first words), -1 = none of them */
#if !defined(_TINSPIRE) && !defined(NDS_TNS_PARITY)
int jit_tpl_test(const uint32_t *body, uint32_t n)
{
    for (const uint32_t *x = jit_tpl_index; x[0]; x += 2) {
        const jit_tpl_t *t = (const jit_tpl_t *) (const void *) (jit_tpl_index + (int32_t) x[1] / 4);
        const uint32_t *h = t->w + t->nguest;
        uint32_t i = 0;
        while (i < n && i < t->nhost && (h[i] >> 28 == 0xFu || h[i] == body[i])) i += h[i] == TH_IND ? 2 : 1;
        if (i == t->nhost) return (int) ((x - jit_tpl_index) / 2);
    }
    return -1;
}
#endif
#else
int jit_tpl_emit(interp_cpu_t *st, interp_blk_t *b, uint32_t count, jit_out_t *o) { (void) st; (void) b; (void) count; (void) o; return 0; }
int jit_tpl_io_ok(interp_cpu_t *st, uint32_t a) { return jit_io_thunk_ok(st, a); }
int jit_tpl_test(const uint32_t *body, uint32_t n) { (void) body; (void) n; return -1; }
#endif

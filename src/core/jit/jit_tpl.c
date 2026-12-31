/* The NitroSDK templates (jit_tpl_arm.S, EXP-0117): which block starts one (matched by 128-bit hash), and the copy
 * into it. The code is all in .coldend: it runs once for a block, and nothing whose place in the link is fixed lies
 * after it */
#include "jit_int.h"
#include "jit_tpl.h"
#include "../cpu/cpu_select.h"
#include "../cpu/irq_memo.h"

#if JIT_NATIVE
#define TPL_FN __attribute__((noinline, cold, section(".coldend")))
extern const uint32_t jit_tpl_index[];
extern const uint32_t jit_tplw_cpsr_dis[];
uint32_t jit_tpl_addr(interp_cpu_t *st, uint32_t k);
int jit_tpl_guard(interp_cpu_t *st, uint32_t *v);

static inline uint32_t tpl_dest(uint32_t pc, uint32_t w) { return pc + 8 + (uint32_t) ((int32_t) (w << 8) >> 6); }

/* SplitMix64 avalanche and two independent 64-bit FNV-1a streams -> one-way 32-bit first-word hash and 128-bit digest. */
static TPL_FN uint64_t tpl_mix64(uint64_t h)
{
    h ^= h >> 30;
    h *= 0xbf58476d1ce4e5b9ULL;
    h ^= h >> 27;
    h *= 0x94d049bb133111ebULL;
    return h ^ (h >> 31);
}
static TPL_FN uint64_t tpl_fnv_u32(uint64_t h, uint32_t w, uint64_t prm)
{
    for (uint32_t k = 0; k < 4; k++) h = (h ^ ((w >> (8u * k)) & 0xFFu)) * prm;
    return h;
}
static TPL_FN uint32_t tpl_hash_first(uint32_t w)
{
    uint32_t r = (uint32_t) (tpl_mix64(tpl_fnv_u32(0xcbf29ce484222325ULL, w, 0x00000100000001b3ULL)) >> 32);
    return r ? r : 1u;
}
static TPL_FN void tpl_hash128(const uint32_t *g, uint32_t nguest, uint64_t any_mask, uint32_t dis_pos, uint32_t out[4])
{
    const uint64_t pa = 0x00000100000001b3ULL, pb = 0x0000010000000157ULL;
    uint64_t ha = 0xcbf29ce484222325ULL, hb = 0x6a09e667f3bcc908ULL;
    for (uint32_t i = 0; i < nguest; i++) {
        if ((i < 64u && ((any_mask >> i) & 1u)) || i == dis_pos) continue;
        uint32_t w = g[i];
        ha = tpl_fnv_u32((ha ^ i) * pa, w, pa);
        hb = tpl_fnv_u32((hb ^ (i ^ 0xA5u)) * pb, w, pb);
    }
    ha = tpl_mix64((ha ^ nguest) * pa);
    hb = tpl_mix64((hb ^ nguest) * pb);
    out[0] = (uint32_t) ha;
    out[1] = (uint32_t) (ha >> 32);
    out[2] = (uint32_t) hb;
    out[3] = (uint32_t) (hb >> 32);
}

/* 1 = OS_DisableInterrupts, which a template holds besides its own routine, is at pc, in one page, and (watch) blocks that
 * are there now watch every word of it: a write to one drops that block, and nds_memo_gen moves */
static TPL_FN int tpl_callee(interp_cpu_t *st, uint32_t pc, int watch)
{
    const jit_tpl_t *t = (const jit_tpl_t *) (const void *) jit_tplw_cpsr_dis;
#if !defined(_TINSPIRE) && !defined(NDS_TNS_PARITY)
    if (jit_tpl_test_callee) {
        const jit_tpl_t *ov = jit_tpl_test_callee();
        if (ov) t = ov;
    }
#endif
    const uint8_t *h = interp_host(st, pc);
    uint32_t n = 4u * t->nguest, at = 0;
    if ((pc & 3u) || !h) return 0;
    uint32_t off = (uint32_t) (h - st->membase), page = off >> 12;
    if ((off & 0xFFFu) + n > 0x1000u) return 0;
    uint32_t dig[4];
    uint64_t any = ((uint64_t) t->any_hi << 32) | t->any_lo;
    tpl_hash128((const uint32_t *) (const void *) h, t->nguest, any, t->dis_pos, dig);
    if (dig[0] != t->h0 || dig[1] != t->h1 || dig[2] != t->h2 || dig[3] != t->h3) return 0;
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
static TPL_FN int tpl_match_entry(interp_cpu_t *st, const interp_blk_t *b, const uint32_t *g, uint32_t room, const jit_tpl_t *t)
{
    if (!(nds_jit_sdk & t->bit) || t->nguest > t->nwatch || 4u * t->nwatch > room ||
        b->lit_off + b->lit_len > 4u * t->nwatch)
        return 0;
    if (t->nwatch > 1 && (interp_g_rhost(st, b->pc + 4u) != b->host + 4u ||
                          interp_g_rhost(st, b->pc + 4u * t->nwatch - 4u) != b->host + 4u * t->nwatch - 4u))
        return 0;
    uint32_t dig[4];
    uint64_t any = ((uint64_t) t->any_hi << 32) | t->any_lo;
    tpl_hash128(g, t->nguest, any, t->dis_pos, dig);
    if (dig[0] != t->h0 || dig[1] != t->h1 || dig[2] != t->h2 || dig[3] != t->h3) return 0;
    if (t->dis_pos != TPL_DIS_NONE) {
        uint32_t dp = t->dis_pos;
        if (dp >= t->nguest || (g[dp] >> 24) != 0xEBu || !tpl_callee(st, tpl_dest(b->pc + 4u * dp, g[dp]), 0))
            return 0;
    }
    return 1;
}
/* the entry whose routine starts at block b, or 0 */
static TPL_FN const jit_tpl_t *tpl_find(interp_cpu_t *st, const interp_blk_t *b, uint32_t count, int *idx_out)
{
    uint32_t off = (uint32_t) (b->host - st->membase), room = 0x1000u - (off & 0xFFFu), page = off >> 12;
    if (count != b->count || page - st->ctx->cpu[1].jit_cwp0 < 16u) return 0;   /* (not in the WRAM the ARM7 can have) */
    const uint32_t *g = (const uint32_t *) (const void *) b->host;
    uint32_t fh = tpl_hash_first(g[0]);
    for (const uint32_t *x = jit_tpl_index; x[0]; x += 2) {
        if (x[0] != fh) continue;
        const jit_tpl_t *t = (const jit_tpl_t *) (const void *) (jit_tpl_index + (int32_t) x[1] / 4);
        if (tpl_match_entry(st, b, g, room, t)) {
            if (idx_out) *idx_out = (int) ((x - jit_tpl_index) / 2);
            return t;
        }
    }
#if !defined(_TINSPIRE) && !defined(NDS_TNS_PARITY)
    if (jit_tpl_test_extra) {
        const jit_tpl_extra_t *ex = jit_tpl_test_extra();
        for (int k = 0; ex && ex[k].first_hash; k++) {
            if (ex[k].first_hash != fh) continue;
            if (tpl_match_entry(st, b, g, room, ex[k].tpl)) {
                if (idx_out) *idx_out = 100 + k;
                return ex[k].tpl;
            }
        }
    }
#endif
    return 0;
}

/* The template of the routine that starts at block b, at the block's body (o->n = 2 words of head): 0 = none; 1 = it is
 * there and the block's translation follows; 2 = it is the whole block. Every word of the routine is watched from then on as
 * folded literals are (lit_off, lit_len: a changed byte drops the block, jit_epoch checks where they lie): all in the
 * block's own 4 KB page, which maps as one with its first word */
TPL_FN int jit_tpl_emit(interp_cpu_t *st, interp_blk_t *b, uint32_t count, jit_out_t *o)
{
#if !defined(_TINSPIRE) && !defined(NDS_TNS_PARITY)
    int idx = -1;
    const jit_tpl_t *t = tpl_find(st, b, count, &idx);
#else
    const jit_tpl_t *t = tpl_find(st, b, count, 0);
#endif
    if (!t) return 0;
    uint32_t dev = t->flags & TF_DEV;
    if (dev && (jit_sdk_slot(st->jit, (uint32_t) (b - st->blocks)) < 0 || !jit_tpl_io_ok(st, 0x04000208u))) return 0;
    const uint32_t *g = (const uint32_t *) (const void *) b->host, *h = t->host;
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
#if !defined(_TINSPIRE) && !defined(NDS_TNS_PARITY)
    if (!o->fail && jit_tpl_test_on_emit) jit_tpl_test_on_emit(idx);
#endif
    return t->flags & TF_ALL ? 2 : 1;
}

/* the direct I/O path may still serve what the listed blocks reach: the registers' page and OAM (jit_epoch) */
TPL_FN int jit_tpl_io_ok(interp_cpu_t *st, uint32_t a) { return jit_io_thunk_ok(st, a) && jit_io_thunk_ok(st, 0x07000000u); }

/* tests: hash helpers and the index of the template that the live block at pc starts with (its body's first words), -1 = none */
#if !defined(_TINSPIRE) && !defined(NDS_TNS_PARITY)
uint32_t jit_tpl_hash_first(uint32_t w0) { return tpl_hash_first(w0); }
void jit_tpl_hash128(const uint32_t *g, uint32_t nguest, uint64_t any_mask, uint32_t dis_pos, uint32_t out[4])
{
    tpl_hash128(g, nguest, any_mask, dis_pos, out);
}
static int tpl_body_match(const jit_tpl_t *t, const uint32_t *body, uint32_t n)
{
    const uint32_t *h = t->host;
    uint32_t i = 0;
    while (i < n && i < t->nhost && (h[i] >> 28 == 0xFu || h[i] == body[i])) i += h[i] == TH_IND ? 2 : 1;
    return i == t->nhost;
}
int jit_tpl_test(const uint32_t *body, uint32_t n)
{
    for (const uint32_t *x = jit_tpl_index; x[0]; x += 2) {
        const jit_tpl_t *t = (const jit_tpl_t *) (const void *) (jit_tpl_index + (int32_t) x[1] / 4);
        if (tpl_body_match(t, body, n)) return (int) ((x - jit_tpl_index) / 2);
    }
    if (jit_tpl_test_extra) {
        const jit_tpl_extra_t *ex = jit_tpl_test_extra();
        for (int k = 0; ex && ex[k].first_hash; k++)
            if (tpl_body_match(ex[k].tpl, body, n)) return 100 + k;
    }
    return -1;
}
#endif
#else
int jit_tpl_emit(interp_cpu_t *st, interp_blk_t *b, uint32_t count, jit_out_t *o) { (void) st; (void) b; (void) count; (void) o; return 0; }
int jit_tpl_io_ok(interp_cpu_t *st, uint32_t a) { return jit_io_thunk_ok(st, a); }
int jit_tpl_test(const uint32_t *body, uint32_t n) { (void) body; (void) n; return -1; }
#if !defined(_TINSPIRE) && !defined(NDS_TNS_PARITY)
uint32_t jit_tpl_hash_first(uint32_t w0) { (void) w0; return 0; }
void jit_tpl_hash128(const uint32_t *g, uint32_t nguest, uint64_t any_mask, uint32_t dis_pos, uint32_t out[4])
{
    (void) g; (void) nguest; (void) any_mask; (void) dis_pos;
    out[0] = out[1] = out[2] = out[3] = 0;
}
#endif
#endif

/* jit_cpsr (EXP-0117, unit layer — zero NitroSDK instruction words). Tests hashed CPSR disable/restore templates
 * (TF_ALL and decline-to-translation with TH_IOX + TK_IRQ_CHECK) using clean-room synthetic leaves (syn_cpsr_arm.S,
 * registered via jit_tpl_test_extra) on three cores: NooDS's interpreter (A), the JIT with templates (B) and the JIT
 * without JSDK_CPSR (C). Covers modes, I, flags, r0 values, IME/IE/IF, ARM/Thumb returns, tight budgets, near misses,
 * SMC (host + guest STR + granule/page boundaries + ITCM), page-crossing, store log, DTCM overlay, ARM7 rejection,
 * arena flush, and hot-zone promotion. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "check.h"
#include "rom_flat.h"
#include "fe_api.h"
#include "bi_api.h"
#include "cpu_select.h"
#include "../jit/jit.h"
#include "../jit/jit_int.h"
#include "../jit/jit_tpl.h"

int fe_vblank(const nds_frame_t *f) { (void) f; return 0; }

#define RW NDSPIRE_TESTROMS_DIR "rockwrestler.nds"
#define X0  0x02310000u
#define RET 0x02318000u       /* the caller (never run) */
#define Y9  0x02319000u       /* a store from another block */
#define NOPR9 0xE1A09009u     /* mov r9, r9 */
#define MOVPC 0xE1A0F00Eu     /* mov pc, lr */
static void *A, *B, *C;
extern uint32_t jit_test_dl;
extern int jit_log_stores;

extern const uint32_t syn_cpsr_g0[], syn_cpsr_g0_end[], syn_cpsr_h0[], syn_cpsr_h0_end[];
extern const uint32_t syn_cpsr_g1[], syn_cpsr_g1_end[], syn_cpsr_h1[], syn_cpsr_h1_end[];

static const struct {
    const char *name;
    uint32_t n;
    uint16_t flags;
    const uint32_t *g, *g_end, *h, *h_end;
} leaf[2] = {
    { "syn_cpsr_dis", 5, TF_ALL, syn_cpsr_g0, syn_cpsr_g0_end, syn_cpsr_h0, syn_cpsr_h0_end },
    { "syn_cpsr_res", 6, 0,      syn_cpsr_g1, syn_cpsr_g1_end, syn_cpsr_h1, syn_cpsr_h1_end },
};
static jit_tpl_t *syn_tpls[2];
static jit_tpl_extra_t syn_extra[3];
const jit_tpl_extra_t *jit_tpl_test_extra(void) { return syn_extra; }

static void init_syn_leaves(void)
{
    for (int k = 0; k < 2; k++) {
        uint32_t ng = (uint32_t) (leaf[k].g_end - leaf[k].g), nh = (uint32_t) (leaf[k].h_end - leaf[k].h);
        CHECK_EQ_U32(ng, leaf[k].n);
        CHECK_EQ_U32((JIT_TPL_HASH >> (leaf[k].g[0] * JIT_TPL_MUL >> 27)) & 1u, 1u);
        jit_tpl_t *t = calloc(1, sizeof *t + 4u * nh);
        CHECK(t != NULL);
        t->nguest = (uint16_t) ng;
        t->nwatch = (uint16_t) ng;
        t->nhost = (uint16_t) nh;
        t->bit = JSDK_CPSR;
        t->flags = leaf[k].flags;
        t->dis_pos = TPL_DIS_NONE;
        uint32_t dig[4];
        jit_tpl_hash128(leaf[k].g, ng, 0ull, TPL_DIS_NONE, dig);
        t->h0 = dig[0]; t->h1 = dig[1]; t->h2 = dig[2]; t->h3 = dig[3];
        memcpy(t->host, leaf[k].h, 4u * nh);
        syn_tpls[k] = t;
        syn_extra[k].first_hash = jit_tpl_hash_first(leaf[k].g[0]);
        syn_extra[k].tpl = t;
    }
    syn_extra[2].first_hash = 0;
    syn_extra[2].tpl = NULL;
}
/* 1 = the live block at x starts with a template (leaf k's: its words are there), 0 = not, -1 = no block */
static int is_leaf(void *c, uint32_t x, int k)
{
    uint32_t made, dropped;
    (void) k;
    return blk_test_jit_sdk(c, 0, x, &made, &dropped);
}

typedef struct { uint32_t cpsr, r0, lr, ime, ie, irf; } case_t;
static void wr(uint32_t a, uint32_t v) { blk_test_write(A, 0, a, 4, v); blk_test_write(B, 0, a, 4, v); blk_test_write(C, 0, a, 4, v); }
static void put(uint32_t x, int k) { for (uint32_t i = 0; i < leaf[k].n; i++) wr(x + 4 * i, leaf[k].g[i]); }
static void drain(void)
{
    uint32_t junk[3 * 64];
    void *cs[3] = { A, B, C };
    for (int k = 0; k < 3; k++) {   /* the interrupt left scheduled runs with nothing enabled */
        blk_test_stores(cs[k], junk, 64);
        blk_test_irq_regs(cs[k], 0, 0, 0, 0);
        blk_test_advance(cs[k], 64);
    }
}
static int same_cpu(const blk_test_cpu_t *a, const blk_test_cpu_t *b)
{
    return !memcmp(a->r, b->r, sizeof a->r) && a->cpsr == b->cpsr && a->pipe[0] == b->pipe[0] && a->pipe[1] == b->pipe[1];
}
/* What a run did, in cycles from the leaf's start (blk_test_step starts every step at time 0): steps; the time the
 * events' count rose for (the interrupt's), the Core::globalCycles left by the last step that wrote it; 0 = neither */
typedef struct { uint32_t cyc, steps, irq, g; } run_t;
static void step(void *c, run_t *r)
{
    uint32_t e = blk_test_events(c), g, off = r->cyc, h;
    r->cyc += blk_test_step(c, 0);
    r->steps++;
    h = blk_test_next_event(c, &g);
    if (blk_test_events(c) != e) r->irq = off + h;
    if (g) r->g = off + g;
}
/* blocks from x until want cycles have passed */
static run_t run_jit(void *c, int sdk, uint32_t want)
{
    int keep = nds_jit_sdk;
    run_t r = { 0, 0, 0, 0 };
    nds_jit_sdk = sdk;                                            /* (read when a block is translated) */
    while (r.cyc < want && r.steps < 8) step(c, &r);
    nds_jit_sdk = keep;
    return r;
}
static uint32_t nsched, nruns, nwhole;
static int run3(uint32_t x, uint32_t n, const case_t *q)
{
    blk_test_cpu_t s, ra, rb, rc;
    memset(&s, 0, sizeof s);
    for (int i = 0; i < 13; i++) s.r[i] = 0x01010101u * (uint32_t) (i + 0x31);
    s.r[3] = 0x9000001Fu; s.r[5] = 0x6000009Fu; s.r[7] = 0x6000009Fu;   /* (what an msr of a near miss may take) */
    s.cpsr = q->cpsr; s.r[0] = q->r0; s.r[13] = 0x027FF800u; s.r[14] = q->lr; s.r[15] = x;
    void *cs[3] = { A, B, C };
    for (int k = 0; k < 3; k++) { blk_test_set(cs[k], 0, &s); blk_test_irq_regs(cs[k], 0, q->ime, q->ie, q->irf); }
    run_t a = { 0, 0, 0, 0 }, b, c;
    for (uint32_t i = 0; i < n; i++) step(A, &a);
    b = run_jit(B, JSDK_ALL, a.cyc);
    c = run_jit(C, JSDK_ALL & ~JSDK_CPSR, a.cyc);
    blk_test_get(A, 0, &ra); blk_test_get(B, 0, &rb); blk_test_get(C, 0, &rc);
    int ok = same_cpu(&ra, &rb) && same_cpu(&rb, &rc) && a.cyc == b.cyc && b.cyc == c.cyc && a.irq == b.irq && b.irq == c.irq &&
             b.g == c.g && blk_test_events(B) == blk_test_events(C) &&
             blk_test_irq_get(A, 0) == blk_test_irq_get(B, 0) && blk_test_irq_get(B, 0) == blk_test_irq_get(C, 0);
    nruns++; nsched += b.irq != 0; nwhole += b.steps == 1;
    if (!ok)
        printf("    differ at %08x: in cpsr %08x r0 %08x lr %08x irq %u %08x %08x; cycles %u %u %u, pc %08x %08x %08x, cpsr %08x %08x "
               "%08x, r0 %08x %08x %08x, r1 %08x %08x %08x, r2 %08x %08x %08x, interrupt at %u %u %u, time %u %u\n", x, q->cpsr, q->r0,
               q->lr, q->ime, q->ie, q->irf, a.cyc, b.cyc, c.cyc, ra.r[15], rb.r[15], rc.r[15], ra.cpsr, rb.cpsr, rc.cpsr, ra.r[0],
               rb.r[0], rc.r[0], ra.r[1], rb.r[1], rc.r[1], ra.r[2], rb.r[2], rc.r[2], a.irq, b.irq, c.irq, b.g, c.g);
    drain();
    return ok;
}
static const case_t plain = { 0x6000001Fu, 0, RET, 1, 0x4u, 0x4u };   /* (Restore: an interrupt due) */

static void all_cases(void)
{
    static const uint32_t mode[] = { 0x1F, 0x13, 0x12, 0x10, 0x11, 0x17, 0x1B }, flag[] = { 0, 0xF8000000u, 0x60000000u, 0x90000000u };
    static const uint32_t r0[] = { 0, 0x80, 0x40, 0xC0, 0x1F, 0x92, 0x100, 0x80000000u, 0x60000080u, 0xFFFFFF7Fu & ~0x3Fu };
    static const struct { uint32_t ime, ie, irf; } irq[] = { { 1, 0, 0 }, { 1, 4, 4 }, { 0, 4, 4 }, { 1, 0x00200001u, 0x00200000u },
                                                            { 1, 5, 0x80000002u }, { 1, 0x80000000u, 0x80000000u } };
    for (int k = 0; k < 2; k++) {
        uint32_t x = X0 + 0x100u * (uint32_t) k, bad = 0, not = 0, n0 = nruns;
        nsched = nwhole = 0;
        put(x, k);
        for (int pass = 0; pass < 2; pass++) {
            jit_test_dl = pass ? 1 : 0x40000000u;                /* (1: the budget is used up at every check point) */
            for (uint32_t m = 0; m < 7; m++) for (uint32_t i = 0; i < 2; i++) for (uint32_t f = 0; f < 4; f++)
                for (uint32_t r = 0; r < (k ? 10u : 2u); r++) for (uint32_t q = 0; q < 6; q++) {
                    case_t c = { mode[m] | i << 7 | flag[f], r0[r], (q ^ r) & 1 ? RET | 1 : RET, irq[q].ime, irq[q].ie, irq[q].irf };
                    if (mode[m] != 0x10 && (r0[r] & 0x1F)) c.r0 = (r0[r] & ~0x1Fu) | mode[m];   /* (a mode change that is one) */
                    bad += !run3(x, leaf[k].n, &c);
                    not += is_leaf(B, x, k) != 1 || is_leaf(C, x, k) == 1;
                }
        }
        jit_test_dl = 0x40000000u;
        CHECK_EQ_U32(bad, 0);
        CHECK_EQ_U32(not, 0);
        CHECK(nwhole > 0 && (k == 0 ? nwhole == nruns - n0 && nsched == 0 : nwhole < nruns - n0 && nsched > 0));
        printf("  %s: %u runs, differ %u, not a leaf %u, in one block %u, interrupts scheduled %u\n", leaf[k].name, nruns - n0, bad, not,
               nwhole, nsched);
    }
}

static void near_miss(void)
{
    uint32_t bad = 0, got = 0, n = 0;
    for (int k = 0; k < 2; k++) for (uint32_t i = 0; i < leaf[k].n; i++, n++) {
        uint32_t x = X0 + 0x1000u + 0x40u * n;
        put(x, k);
        wr(x + 4 * i, i == leaf[k].n - 1 ? MOVPC : NOPR9);
        case_t q = plain;
        for (int j = 0; j < 2; j++, q.r0 = 0x80) bad += !run3(x, leaf[k].n, &q);
        got += is_leaf(B, x, k) == 1;
    }
    CHECK_EQ_U32(bad, 0); CHECK_EQ_U32(got, 0);
    printf("  one word off: %u, differ %u, leaf %u\n", n, bad, got);
}

/* every word of a matched leaf rewritten, from outside and by a guest STR of another block, and put back */
static uint32_t smc_at(uint32_t x, int k, uint32_t *bad)
{
    uint32_t wrong = 0;
    put(x, k);
    wr(Y9, 0xE5821000u); wr(Y9 + 4, NOPR9); wr(Y9 + 8, NOPR9);   /* str r1, [r2] */
    for (uint32_t i = 0; i < 2 * leaf[k].n; i++) {
        uint32_t at = x + 4 * (i >> 1), nw = (i >> 1) == leaf[k].n - 1 ? MOVPC : NOPR9;
        *bad += !run3(x, leaf[k].n, &plain);
        wrong += is_leaf(B, x, k) != 1;
        if (i & 1) wr(at, nw);
        else {
            blk_test_cpu_t s, r;
            void *cs[3] = { A, B, C };
            memset(&s, 0, sizeof s);
            s.cpsr = 0x1F; s.r[1] = nw; s.r[2] = at; s.r[15] = Y9;
            for (int c = 0; c < 3; c++) { blk_test_set(cs[c], 0, &s); blk_test_step(cs[c], 0); blk_test_get(cs[c], 0, &r); }
            drain();
        }
        wrong += is_leaf(B, x, k) == 1;                          /* (no live block: dropped at the write) */
        *bad += !run3(x, leaf[k].n, &plain);
        wrong += is_leaf(B, x, k) == 1;
        wr(at, leaf[k].g[i >> 1]);
        /* the mrs alone does not watch the words after it: a leaf again when its block is made again */
        *bad += !run3(x, leaf[k].n, &plain);
        wr(x, NOPR9); wr(x, leaf[k].g[0]);
    }
    *bad += !run3(x, leaf[k].n, &plain);
    return wrong + (is_leaf(B, x, k) != 1);
}
static void smc(void)
{
    /* (also where the words lie in two 32-byte granules, and at a page's very end) */
    static const uint32_t at[] = { X0 + 0x2000u, X0 + 0x2018u, X0 + 0x3FE8u, X0 + 0x3FECu, 0x01FF8100u };
    uint32_t bad = 0, wrong = 0, n = 0;
    for (int k = 0; k < 2; k++) for (uint32_t i = 0; i < 5; i++) {
        if ((at[i] & 0xFFFu) + 4 * leaf[k].n > 0x1000u) continue;
        wrong += smc_at(at[i], k, &bad);
        n++;
    }
    CHECK_EQ_U32(bad, 0); CHECK_EQ_U32(wrong, 0);
    printf("  rewritten: %u leaves word by word (one in the ITCM), differ %u, leaf when it must not be or not when it must %u\n", n, bad, wrong);
}

static void declined(void)
{
    uint32_t bad = 0, base = 0, rl = 0, wl = 0;
    for (int k = 0; k < 2; k++) {
        /* across a page */
        uint32_t x = X0 + 0x5000u - 8u + 0x1000u * (uint32_t) k;
        put(x, k);
        bad += !run3(x, leaf[k].n, &plain);
        CHECK(is_leaf(B, x, k) == 0);
        /* the store log (lockstep) on when the block is made */
        x = X0 + 0x7000u + 0x100u * (uint32_t) k;
        put(x, k);
        jit_log_stores = 1;
        bad += !run3(x, leaf[k].n, &plain);
        jit_log_stores = 0;
        CHECK(is_leaf(B, x, k) == 0);
    }
    /* the DTCM moved over the leaf (NooDS fetches from it too) with the other leaf's words, then back: each time the
     * words there now are the ones that run */
    blk_test_tlb_window(B, &base, &rl, &wl);
    uint32_t x = X0 + 0xC000u;
    put(x, 1);
    bad += !run3(x, leaf[1].n, &plain);
    CHECK(is_leaf(B, x, 1) == 1);
    wr(Y9 + 0x40, 0xEE090F11u); wr(Y9 + 0x44, NOPR9); wr(Y9 + 0x48, NOPR9);   /* mcr p15, 0, r0, c9, c1, 0 */
    for (int t = 0; t < 2; t++) {
        blk_test_cpu_t s, r;
        void *cs[3] = { A, B, C };
        memset(&s, 0, sizeof s);
        s.cpsr = 0x1F; s.r[0] = (t ? base : x & ~0x3FFFu) | 0x0Au; s.r[15] = Y9 + 0x40;
        for (int c = 0; c < 3; c++) { blk_test_set(cs[c], 0, &s); blk_test_step(cs[c], 0); blk_test_get(cs[c], 0, &r); }
        drain();
        CHECK(is_leaf(B, x, 1) != 1);
        if (!t) put(x, 0);
        bad += !run3(x, leaf[t].n, &plain);
    }
    /* the ARM7 runs the same words: its own translation */
    x = X0 + 0xD000u;
    put(x, 1);
    void *cs[2] = { A, B };
    blk_test_cpu_t s, r[2];
    uint32_t cy[2] = { 0, 0 }, w[4];
    memset(&s, 0, sizeof s);
    s.cpsr = 0x9Fu; s.r[14] = RET; s.r[15] = x;
    for (int c = 0; c < 2; c++) {
        blk_test_set(cs[c], 1, &s); blk_test_irq_regs(cs[c], 1, 0, 0, 0);
        for (uint32_t i = 0; i < (c ? 8u : leaf[1].n) && (!c || cy[1] < cy[0]); i++) cy[c] += blk_test_step(cs[c], 1);
        blk_test_get(cs[c], 1, &r[c]);
    }
    CHECK(same_cpu(&r[0], &r[1]) && cy[0] == cy[1]);
    CHECK(blk_test_jit_code(B, 1, x, w, 4) == 4 && w[2] == 0xE10F0000u);   /* (emit_mrs's first word, not a budget read after it) */
    CHECK_EQ_U32(bad, 0);
    printf("  across a page, with the store log, the DTCM over it and away, on the ARM7: differ %u\n", bad);
}

/* the arena flushed; the hot zone's copy */
static void copies(void)
{
    uint32_t bad = 0, p = 0, o[9] = { 0 }, x = X0 + 0xA000u;
    uint32_t pages[2] = { nds_jit_zone_pages[0], nds_jit_zone_pages[1] };
    int always = nds_jit_heat_always;
    void *b0 = B;
    nds_jit_zone_pages[0] = 4; nds_jit_zone_pages[1] = 4; nds_jit_heat_always = 1;
    B = blk_test_open(1);
    nds_jit_zone_pages[0] = pages[0]; nds_jit_zone_pages[1] = pages[1];
    CHECK(B != 0);
    if (B) {
        for (int c = 0; c < 2; c++) blk_test_irq_regs(B, c, 0, 0, 0);
        for (int k = 0; k < 2; k++, x += 0x100u) {
            put(x, k);
            bad += !run3(x, leaf[k].n, &plain);
            blk_test_jit_flush(B, 0);
            bad += !run3(x, leaf[k].n, &plain);
            CHECK(is_leaf(B, x, k) == 1);
            blk_test_jit_heat(B, 0, 1, 0);
            bad += !run3(x, leaf[k].n, &plain);
            blk_test_jit_heat(B, 0, 0, &p);
            bad += !run3(x, leaf[k].n, &plain);
            CHECK(is_leaf(B, x, k) == 1);
            CHECK_EQ_U32((uint32_t) blk_test_jit_head(B, 0, x, -1, 0, o), 1);
            CHECK_EQ_U32(o[4], 1);                                /* (in the zone) */
            wr(x + 4 * leaf[k].n - 8, NOPR9);
            CHECK(is_leaf(B, x, k) != 1);
            bad += !run3(x, leaf[k].n, &plain);
        }
        blk_test_close(B);
    }
    B = b0;
    nds_jit_heat_always = always;
    CHECK_EQ_U32(bad, 0);
    printf("  after a flush and in the hot zone: differ %u\n", bad);
}

void suite_run(void)
{
    init_syn_leaves();
    CHECK(rom_flat_open(RW) == 0);
    A = blk_test_open(0);
    nds_cpu_slices = 1; nds_cpu_jit = 1; nds_jit_max_recs = 0; nds_jit_link = 0; nds_jit_lookaside = 0;
    B = blk_test_open(1);
    C = blk_test_open(1);
    CHECK(A && B && C);
    if (!A || !B || !C) return;
    void *cs[3] = { A, B, C };
    for (int k = 0; k < 3; k++) { blk_test_irq_regs(cs[k], 0, 0, 0, 0); blk_test_irq_regs(cs[k], 1, 0, 0, 0); }
    all_cases();
    near_miss();
    smc();
    declined();
    copies();
    for (int k = 0; k < 3; k++) blk_test_close(cs[k]);
    for (int k = 0; k < 2; k++) free(syn_tpls[k]);
    rom_flat_close();
}

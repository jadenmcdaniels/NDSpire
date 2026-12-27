/* jit_sdk: the JIT's NitroSDK leaf intrinsics (sdk-leaf; src/core/jit/jit_tpl_arm.S).
 * Every interrupt-mask leaf of the table (layouts A and B) is written into main RAM and run as one block from its entry
 * on three cores: NooDS's interpreter (A, one instruction a step), the JIT with the intrinsics (B) and the JIT without
 * them (C, sdkleaf=0: today's translation). For IME / IE / IF / mask / CPSR I combinations (an interrupt made pending
 * by the last IME store, IME off, I set, ARM9 IE bit 7, the GXFIFO bit) B must be the intrinsic and C not, and
 *   - registers, CPSR, NooDS's pipeline words, IME / IE / IF and the cycles equal A's;
 *   - the time the block ends at, the next PC, the events pending and the next event's time equal C's (the interrupt
 *     the routine made pending is taken at the same guest PC and time);
 * cold (C's sites through the C path) and warm (C's per-site thunks). Then: a routine one word away from the table
 * (each code word and literal in turn) is not an intrinsic and runs as NooDS; any word of a matched routine rewritten
 * afterwards (outside write, and a guest STR for a code word and the literal) drops the intrinsic (the block is
 * translated without it) and restoring the word brings it back; with the direct I/O path off (the store log) the
 * intrinsic block takes the routine's translation and still runs as NooDS; the IE / IF store's Core::globalCycles in B
 * and C equals NooDS's time of the `str` (link wraps of writeIe / writeIrf / writeIme); with the list of intrinsic
 * blocks full, more copies of a routine are translated without the intrinsic. ARM (translated code under qemu-arm
 * -cpu arm926); the arm-qemu objects. */
#include <stdio.h>
#include <string.h>
#include "check.h"
#include "rom_flat.h"
#include "fe_api.h"
#include "bi_api.h"
#include "cpu_select.h"
#include "../jit/jit.h"

int fe_vblank(const nds_frame_t *f) { (void) f; return 0; }

#define RW NDSPIRE_TESTROMS_DIR "rockwrestler.nds"
#define X0  0x02310000u       /* the routines, 0x100 apart */
#define RET 0x02318000u       /* the caller's return address (never run) */
#define Y9  0x02319000u       /* a store from another block */
#define NOPR9 0xE1A09009u     /* mov r9, r9: a word one away from the table's */
#define MOVPC 0xE1A0F00Eu     /* mov pc, lr: the return as another word */
static void *A, *B, *C;

/* Core::globalCycles at each call of NooDS's IE / IF / IME store functions (the link wraps them: jit_sdk.mk), for the
 * core being stepped: the time the REG store is made at is otherwise seen by nothing a test can read (IME is 0 at that
 * store, so writeIe schedules nothing; the time only reaches gxfast's drain of a running geometry FIFO DMA) */
typedef struct { uint32_t fn, step, value, g; } wrec_t;
static void *cur;
static uint32_t cur_step, wn[3];
static wrec_t wlog[3][8];
static void wlog_add(uint32_t fn, uint32_t value)
{
    if (!cur) return;
    uint32_t k = cur == A ? 0 : cur == B ? 1 : 2, g;
    blk_test_next_event(cur, &g);
    if (wn[k] < 8) { wrec_t r = { fn, cur_step, value, g }; wlog[k][wn[k]] = r; }
    wn[k]++;
}
void __real__ZN11Interpreter7writeIeEijj(void *self, int i, uint32_t mask, uint32_t value);
void __real__ZN11Interpreter8writeIrfEijj(void *self, int i, uint32_t mask, uint32_t value);
void __real__ZN11Interpreter8writeImeEh(void *self, uint8_t value);
void __wrap__ZN11Interpreter7writeIeEijj(void *self, int i, uint32_t mask, uint32_t value)
{
    wlog_add(1, value & mask); __real__ZN11Interpreter7writeIeEijj(self, i, mask, value);
}
void __wrap__ZN11Interpreter8writeIrfEijj(void *self, int i, uint32_t mask, uint32_t value)
{
    wlog_add(2, value & mask); __real__ZN11Interpreter8writeIrfEijj(self, i, mask, value);
}
void __wrap__ZN11Interpreter8writeImeEh(void *self, uint8_t value) { wlog_add(3, value); __real__ZN11Interpreter8writeImeEh(self, value); }
/* the core's first IE / IF store function call of the run, or 0 */
static const wrec_t *reg_store(uint32_t k)
{
    for (uint32_t i = 0; i < wn[k] && i < 8; i++) if (wlog[k][i].fn != 3) return &wlog[k][i];
    return 0;
}
static uint32_t treg_bad, treg_seen, treg_b, treg_c;   /* (run3's REG store times: wrong, checked, B's calls, also checked against C) */

typedef struct { const char *name; uint32_t ncode, nlit, w[18]; } sig_t;
static const sig_t sigs[] = {
    { "A OS_EnableIrqMask", 11, 1, { 0xE59F3024u, 0xE3A01000u, 0xE1D320B0u, 0xE1C310B0u, 0xE5931008u, 0xE1810000u,
      0xE5830008u, 0xE1D300B0u, 0xE1A00001u, 0xE1C320B0u, 0xE12FFF1Eu, 0x04000208u } },
    { "A OS_DisableIrqMask", 11, 1, { 0xE59FC024u, 0xE3A02000u, 0xE1DC30B0u, 0xE1E01000u, 0xE1CC20B0u, 0xE59C0008u,
      0xE0001001u, 0xE58C1008u, 0xE1DC10B0u, 0xE1CC30B0u, 0xE12FFF1Eu, 0x04000208u } },
    { "A OS_SetIrqMask", 10, 1, { 0xE59F3020u, 0xE3A01000u, 0xE1D320B0u, 0xE1C310B0u, 0xE5931008u, 0xE5830008u,
      0xE1D300B0u, 0xE1A00001u, 0xE1C320B0u, 0xE12FFF1Eu, 0x04000208u } },
    { "A OS_ResetRequestIrqMask", 10, 1, { 0xE59F3020u, 0xE3A01000u, 0xE1D320B0u, 0xE1C310B0u, 0xE593100Cu,
      0xE583000Cu, 0xE1D300B0u, 0xE1A00001u, 0xE1C320B0u, 0xE12FFF1Eu, 0x04000208u } },
    { "B OS_EnableIrqMask", 12, 2, { 0xE59FC028u, 0xE3A01000u, 0xE1DC30B0u, 0xE59F2020u, 0xE1CC10B0u, 0xE5921000u,
      0xE1810000u, 0xE5820000u, 0xE1DC00B0u, 0xE1A00001u, 0xE1CC30B0u, 0xE12FFF1Eu, 0x04000208u, 0x04000210u } },
    { "B OS_SetIrqMask", 11, 2, { 0xE59FC024u, 0xE3A01000u, 0xE1DC30B0u, 0xE59F201Cu, 0xE1CC10B0u, 0xE5921000u,
      0xE5820000u, 0xE1DC00B0u, 0xE1A00001u, 0xE1CC30B0u, 0xE12FFF1Eu, 0x04000208u, 0x04000210u } },
    { "B OS_ResetRequestIrqMask", 11, 2, { 0xE59FC024u, 0xE3A01000u, 0xE1DC30B0u, 0xE59F201Cu, 0xE1CC10B0u,
      0xE5921000u, 0xE5820000u, 0xE1DC00B0u, 0xE1A00001u, 0xE1CC30B0u, 0xE12FFF1Eu, 0x04000208u, 0x04000214u } },
    { "B OS_DisableIrqMask", 16, 2, { 0xE92D4000u, 0xE24DD004u, 0xE59FE030u, 0xE3A03000u, 0xE1DEC0B0u, 0xE59F2028u,
      0xE1E01000u, 0xE1CE30B0u, 0xE5920000u, 0xE0001001u, 0xE5821000u, 0xE1DE10B0u, 0xE1CEC0B0u, 0xE28DD004u,
      0xE8BD4000u, 0xE12FFF1Eu, 0x04000208u, 0x04000210u } },
};
#define NSIGS (sizeof sigs / sizeof sigs[0])

/* ime, ie, irf, the mask (r0), CPSR I */
typedef struct { uint32_t ime, ie, irf, m, masked; } irqc_t;
static const irqc_t cases[] = {
    { 1, 0x00000001u, 0x00000000u, 0x00000002u, 0 },   /* nothing pending */
    { 1, 0x00000000u, 0x00000004u, 0x00000004u, 0 },   /* the mask enables a request: the last IME store schedules */
    { 1, 0x00000006u, 0x00000006u, 0x00000004u, 0 },   /* pending before and after (Disable keeps bit 1) */
    { 0, 0x0000000Fu, 0x0000000Fu, 0x00000001u, 0 },   /* IME off */
    { 1, 0x0000000Fu, 0x0000000Fu, 0x00000001u, 1 },   /* I set */
    { 1, 0x00200000u, 0x00200000u, 0x00200000u, 0 },   /* GXFIFO (writeIe's / writeIrf's gx paths) */
    { 1, 0x00000080u, 0x00000080u, 0x00000081u, 0 },   /* ARM9 IE bit 7 */
    { 1, 0xFFFFFFFFu, 0x00010000u, 0xFFFF0000u, 0 },
};
#define NCASES (sizeof cases / sizeof cases[0])

static void wr(uint32_t a, int size, uint32_t v)
{
    blk_test_write(A, 0, a, size, v); blk_test_write(B, 0, a, size, v); blk_test_write(C, 0, a, size, v);
}
static void put_sig(uint32_t x, const sig_t *g) { for (uint32_t i = 0; i < g->ncode + g->nlit; i++) wr(x + 4 * i, 4, g->w[i]); }
static void base_state(blk_test_cpu_t *s, uint32_t pc, const irqc_t *q)
{
    memset(s, 0, sizeof *s);
    s->cpsr = 0x1Fu | (q->masked ? 0x80u : 0u);
    s->r[0] = q->m; s->r[1] = 0x027FF100u; s->r[2] = 0x027FF200u; s->r[3] = 0x027FF300u; s->r[4] = 0x44444444u;
    s->r[9] = 0x13579BDFu; s->r[12] = 0x027FF400u; s->r[13] = 0x027FF800u; s->r[14] = RET;
    s->r[15] = pc;
}
static uint32_t step_c(void)   /* C: the JIT without the intrinsics (read when a block is translated) */
{
    int k = nds_jit_sdk;
    nds_jit_sdk = 0;
    uint32_t c = blk_test_step(C, 0);
    nds_jit_sdk = k;
    return c;
}
static void drain(void)
{
    uint32_t junk[3 * 64];
    blk_test_stores(A, junk, 64); blk_test_stores(B, junk, 64); blk_test_stores(C, junk, 64);
}
static void irq_off(void)   /* the interrupt left scheduled runs with nothing enabled */
{
    void *cs[3] = { A, B, C };
    for (int k = 0; k < 3; k++) { blk_test_irq_regs(cs[k], 0, 0, 0, 0); blk_test_advance(cs[k], 64); }
}
static int same_cpu(const blk_test_cpu_t *a, const blk_test_cpu_t *b)
{
    return !memcmp(a->r, b->r, sizeof a->r) && a->cpsr == b->cpsr && a->pipe[0] == b->pipe[0] && a->pipe[1] == b->pipe[1];
}

/* one run of the routine at x on the three cores; *sdk_b / *sdk_c: whether B's / C's block is an intrinsic.
 * Returns 1 if B matches A (state, IRQ registers, cycles) and C (time, next PC, events) */
static int run3(uint32_t x, uint32_t n, const irqc_t *q, int *sdk_b, int *sdk_c, uint32_t *cyc)
{
    blk_test_cpu_t s, ra, rb, rc;
    base_state(&s, x, q);
    void *cs[3] = { A, B, C };
    for (int k = 0; k < 3; k++) { blk_test_set(cs[k], 0, &s); blk_test_irq_regs(cs[k], 0, q->ime, q->ie, q->irf); }
    uint32_t ca = 0, cb, cc, pre[16] = { 0 }, g0b, g0c;
    wn[0] = wn[1] = wn[2] = 0;
    blk_test_next_event(B, &g0b); blk_test_next_event(C, &g0c);
    cur = A;
    for (uint32_t i = 0; i < n; i++) { if (i < 16) pre[i] = ca; cur_step = i; ca += blk_test_step(A, 0); }
    cur = B; cb = blk_test_step(B, 0);
    cur = C; cc = step_c();
    cur = 0;
    {   /* the REG store's time: B's call at the block's start time + NooDS's cycles of the instructions before the str
         * - 1 (an access's time, as stub_io: L - budget + pend - 1); C's call, when its store took a function (the C
         * path, or its thunk's slow case), at the same time */
        const wrec_t *ra_ = reg_store(0), *rb_ = reg_store(1), *rc_ = reg_store(2);
        if (ra_ && ra_->step < 16) {
            treg_seen++;
            /* B stores into the field itself, but for GXFIFO's bit while commands wait (then at NooDS's time) */
            if (rb_) treg_b++;
            if (rb_ && (rb_->fn != ra_->fn || rb_->value != ra_->value || rb_->g - g0b != pre[ra_->step])) {
                treg_bad++;
                printf("    REG store: A step %u (+%u) fn %u; B %s at +%d\n", ra_->step, pre[ra_->step], ra_->fn,
                       rb_ ? "call" : "no call", rb_ ? (int) (rb_->g - g0b) : -1);
            }
            if (rc_) {
                treg_c++;
                if (rc_->g - g0c != pre[ra_->step]) {
                    treg_bad++;
                    printf("    REG store: C at +%d, A's +%u\n", (int) (rc_->g - g0c), pre[ra_->step]);
                }
            }
        }
    }
    blk_test_get(A, 0, &ra); blk_test_get(B, 0, &rb); blk_test_get(C, 0, &rc);
    uint32_t made, dropped, gb, gc;
    *sdk_b = blk_test_jit_sdk(B, 0, x, &made, &dropped);
    *sdk_c = blk_test_jit_sdk(C, 0, x, &made, &dropped);
    uint32_t eb = blk_test_next_event(B, &gb), ec = blk_test_next_event(C, &gc);
    int ok = same_cpu(&ra, &rb) && ca == cb && blk_test_irq_get(A, 0) == blk_test_irq_get(B, 0);
    uint32_t sp = s.r[13] - 4;                                     /* (the word layout B's OS_DisableIrqMask pushes) */
    ok &= blk_test_read(A, 0, sp, 4) == blk_test_read(B, 0, sp, 4) && blk_test_read(B, 0, sp, 4) == blk_test_read(C, 0, sp, 4);
    ok &= same_cpu(&rb, &rc) && cb == cc && blk_test_irq_get(B, 0) == blk_test_irq_get(C, 0);
    ok &= blk_test_events(B) == blk_test_events(C) && eb == ec && gb == gc;
    if (!ok)
        printf("    differ: cycles A %u B %u C %u, pc %08x %08x %08x, r0 %08x %08x %08x, r1 %08x %08x, irq %016llx %016llx "
               "%016llx, events %u %u, next %u/%u %u/%u\n", ca, cb, cc, ra.r[15], rb.r[15], rc.r[15], ra.r[0], rb.r[0],
               rc.r[0], ra.r[1], rb.r[1], (unsigned long long) blk_test_irq_get(A, 0),
               (unsigned long long) blk_test_irq_get(B, 0), (unsigned long long) blk_test_irq_get(C, 0),
               blk_test_events(B), blk_test_events(C), eb, gb, ec, gc);
    if (cyc) *cyc = cb;
    drain();
    irq_off();
    return ok;
}

static void sig_cases(void)
{
    treg_bad = treg_seen = treg_b = treg_c = 0;
    for (uint32_t k = 0; k < NSIGS; k++) {
        const sig_t *g = &sigs[k];
        uint32_t x = X0 + 0x100u * k, bad = 0, notsdk = 0, sched = 0, cyc = 0;
        put_sig(x, g);
        for (int pass = 0; pass < 2; pass++)   /* cold, then warm (C's thunks made) */
            for (uint32_t i = 0; i < NCASES; i++) {
                int sb, sc;
                uint32_t e0 = blk_test_events(B);
                bad += !run3(x, g->ncode, &cases[i], &sb, &sc, &cyc);
                (void) e0;
                notsdk += sb != 1 || sc != 0;
                sched += i == 1;
            }
        CHECK_EQ_U32(bad, 0);
        CHECK_EQ_U32(notsdk, 0);
        printf("  %-26s %u cases x 2: differ %u, not an intrinsic %u, cycles %u\n", g->name, (unsigned) NCASES, bad,
               notsdk, cyc);
    }
    CHECK_EQ_U32(treg_bad, 0);
    CHECK_EQ_U32(treg_seen, 2u * NCASES * NSIGS);
    CHECK_EQ_U32(treg_c, 2u * NCASES * NSIGS);       /* (C too: the C path cold, its thunk warm) */
    printf("  REG store times: %u runs, %u of B's through the function, %u of C's, wrong %u\n", treg_seen, treg_b, treg_c, treg_bad);
}

/* the interrupt made pending by the last IME store: B and C end the block at the same time with the same event */
static void irq_point(void)
{
    const sig_t *g = &sigs[0];   /* A OS_EnableIrqMask */
    uint32_t x = X0, gb, gc;
    blk_test_cpu_t s, rb, rc;
    const irqc_t q = { 1, 0x00000000u, 0x00000004u, 0x00000004u, 0 };
    put_sig(x, g);
    base_state(&s, x, &q);
    blk_test_set(B, 0, &s); blk_test_irq_regs(B, 0, 1, 0, 4);
    blk_test_set(C, 0, &s); blk_test_irq_regs(C, 0, 1, 0, 4);
    uint32_t n0 = blk_test_events(B), m0 = blk_test_events(C);
    uint32_t cb = blk_test_step(B, 0), cc = step_c();
    blk_test_get(B, 0, &rb); blk_test_get(C, 0, &rc);
    uint32_t eb = blk_test_next_event(B, &gb), ec = blk_test_next_event(C, &gc);
    CHECK_EQ_U32(blk_test_events(B) - n0, 1);   /* writeIme scheduled the interrupt */
    CHECK_EQ_U32(blk_test_events(C) - m0, 1);
    CHECK_EQ_U32(cb, cc); CHECK_EQ_U32(eb, ec); CHECK_EQ_U32(gb, gc); CHECK_EQ_U32(rb.r[15], RET); CHECK_EQ_U32(rc.r[15], RET);
    printf("  interrupt point: block ends at %u / %u, event at %u / %u, globalCycles %u / %u, next pc %08x\n", cb, cc,
           eb, ec, gb, gc, rb.r[15]);
    drain();
    irq_off();
}

/* a word of the table changed in the routine: translated as before (each code word, each literal) */
static void near_miss(void)
{
    const irqc_t q = { 1, 0x00000003u, 0x00000001u, 0x00000002u, 0 };
    uint32_t bad = 0, sdk = 0, n = 0;
    for (uint32_t k = 0; k < NSIGS; k++) {
        const sig_t *g = &sigs[k];
        uint32_t x = X0 + 0x1000u + 0x100u * k;
        for (uint32_t i = 0; i < g->ncode + g->nlit; i++) {
            put_sig(x, g);
            wr(x + 4 * i, 4, i < g->ncode ? (g->w[i] == 0xE12FFF1Eu ? MOVPC : NOPR9) : 0x027FF500u);
            int sb, sc;
            bad += !run3(x, g->ncode, &q, &sb, &sc, 0);
            sdk += sb != 0;
            n++;
        }
    }
    CHECK_EQ_U32(bad, 0);
    CHECK_EQ_U32(sdk, 0);
    printf("  one word off the table: %u routines, differ %u, intrinsic %u\n", n, bad, sdk);
}

/* a word of a matched routine rewritten afterwards: the intrinsic is dropped, and comes back with the word */
static void smc(void)
{
    const irqc_t q = { 1, 0x00000000u, 0x00000004u, 0x00000004u, 0 };
    uint32_t bad = 0, kept = 0, back = 0, n = 0;
    for (uint32_t k = 0; k < NSIGS; k++) {
        const sig_t *g = &sigs[k];
        uint32_t x = X0 + 0x2000u + 0x100u * k;
        put_sig(x, g);
        for (uint32_t i = 0; i < g->ncode + g->nlit; i++) {
            int sb, sc;
            bad += !run3(x, g->ncode, &q, &sb, &sc, 0);
            back += sb != 1;
            wr(x + 4 * i, 4, i < g->ncode ? (g->w[i] == 0xE12FFF1Eu ? MOVPC : NOPR9) : 0x027FF500u);
            bad += !run3(x, g->ncode, &q, &sb, &sc, 0);
            kept += sb != 0;
            wr(x + 4 * i, 4, g->w[i]);
            n++;
        }
        int sb, sc;
        bad += !run3(x, g->ncode, &q, &sb, &sc, 0);
        back += sb != 1;
    }
    /* a guest STR (another block) over a code word and over the literal of a matched routine */
    {
        const sig_t *g = &sigs[3];
        uint32_t x = X0 + 0x3000u;
        put_sig(x, g);
        wr(Y9, 4, 0xE5821000u); wr(Y9 + 4, 4, 0xE1A00000u); wr(Y9 + 8, 4, 0xE1A00000u);   /* str r1, [r2] */
        for (int t = 0; t < 2; t++) {
            uint32_t at = t ? x + 4 * g->ncode : x + 4, nw = t ? 0x027FF500u : NOPR9;
            int sb, sc;
            bad += !run3(x, g->ncode, &q, &sb, &sc, 0);
            back += sb != 1;
            blk_test_cpu_t s, r;
            void *cs[3] = { A, B, C };
            memset(&s, 0, sizeof s);
            s.cpsr = 0x1F; s.r[1] = nw; s.r[2] = at; s.r[15] = Y9;
            for (int c = 0; c < 3; c++) { blk_test_set(cs[c], 0, &s); blk_test_step(cs[c], 0); blk_test_get(cs[c], 0, &r); }
            drain();
            bad += !run3(x, g->ncode, &q, &sb, &sc, 0);
            kept += sb != 0;
            wr(at, 4, g->w[t ? g->ncode : 1]);
            n++;
        }
    }
    CHECK_EQ_U32(bad, 0);
    CHECK_EQ_U32(kept, 0);
    CHECK_EQ_U32(back, 0);
    printf("  rewritten after the match: %u words, differ %u, intrinsic kept %u, not back after the restore %u\n", n, bad,
           kept, back);
}

/* the direct I/O path off (the store log): the intrinsic block runs the routine's translation */
static void guard(void)
{
    const irqc_t q = { 1, 0x00000000u, 0x00000004u, 0x00000004u, 0 };
    const sig_t *g = &sigs[1];
    uint32_t x = X0 + 0x3800u, bad = 0, sdk = 0;
    int sb, sc;
    put_sig(x, g);
    bad += !run3(x, g->ncode, &q, &sb, &sc, 0);
    sdk += sb == 1;
    blk_test_jit_iod(B, 1);
    uint32_t logged = 0;
    {   /* the routine's translation stores through the log: IME = 0, IE, IME = old (the intrinsic would log none) */
        blk_test_cpu_t s;
        uint32_t w[3 * 64];
        base_state(&s, x, &q);
        blk_test_set(B, 0, &s); blk_test_irq_regs(B, 0, q.ime, q.ie, q.irf);
        drain();
        blk_test_step(B, 0);
        logged = blk_test_stores(B, w, 64);
        drain();
        irq_off();
    }
    for (int i = 0; i < 2; i++) { bad += !run3(x, g->ncode, &q, &sb, &sc, 0); sdk += sb == 1; }
    blk_test_jit_iod(B, 0);
    bad += !run3(x, g->ncode, &q, &sb, &sc, 0);
    CHECK_EQ_U32(bad, 0);
    CHECK_EQ_U32(sdk, 3);   /* (the block stays the intrinsic; it declines to the translation) */
    CHECK_EQ_U32(logged, 3);
    printf("  direct I/O path off: differ %u, intrinsic block kept %u of 3 runs, stores logged %u\n", bad, sdk, logged);
}

/* a map over the I/O page (the DTCM moved to 0x04000000): the direct path may no longer serve IME / IE / IF, so the
 * intrinsic blocks are dropped at the epoch and the routine runs translated (on the DTCM's bytes, as NooDS); with the
 * DTCM back, the intrinsic again once the routine's block is made again */
static void io_map(void)
{
    const irqc_t q = { 1, 0x00000000u, 0x00000004u, 0x00000004u, 0 };
    const sig_t *g = &sigs[0];
    uint32_t x = X0 + 0x3C00u, base = 0, rl = 0, wl = 0, bad = 0, d0, d1, made;
    int sb, sc, s0, s1, s2;
    blk_test_tlb_window(B, &base, &rl, &wl);
    put_sig(x, g);
    bad += !run3(x, g->ncode, &q, &s0, &sc, 0);
    blk_test_jit_sdk(B, 0, x, &made, &d0);
    wr(Y9, 4, 0xEE090F11u); wr(Y9 + 4, 4, 0xE1A00000u); wr(Y9 + 8, 4, 0xE1A00000u);   /* mcr p15, 0, r0, c9, c1, 0 */
    blk_test_cpu_t s, r;
    void *cs[3] = { A, B, C };
    memset(&s, 0, sizeof s);
    s.cpsr = 0x1F; s.r[0] = 0x04000000u | 0x0Au; s.r[15] = Y9;
    for (int c = 0; c < 3; c++) { blk_test_set(cs[c], 0, &s); blk_test_step(cs[c], 0); blk_test_get(cs[c], 0, &r); }
    drain();
    bad += !run3(x, g->ncode, &q, &s1, &sc, 0);
    blk_test_jit_sdk(B, 0, x, &made, &d1);
    s.r[0] = base | 0x0Au;
    for (int c = 0; c < 3; c++) { blk_test_set(cs[c], 0, &s); blk_test_step(cs[c], 0); blk_test_get(cs[c], 0, &r); }
    drain();
    bad += !run3(x, g->ncode, &q, &s2, &sb, 0);   /* (the block made while the DTCM was there stays as it is) */
    wr(x + 4, 4, NOPR9); wr(x + 4, 4, g->w[1]);   /* (until something invalidates it) */
    bad += !run3(x, g->ncode, &q, &s2, &sb, 0);
    CHECK_EQ_U32(bad, 0);
    CHECK_EQ_U32((uint32_t) s0, 1); CHECK_EQ_U32((uint32_t) s1, 0); CHECK_EQ_U32((uint32_t) s2, 1);
    CHECK(d1 > d0);
    printf("  dtcm over the I/O page (was at %08x): differ %u, intrinsic before / over / after %d %d %d, dropped %u\n",
           base, bad, s0, s1, s2, d1 - d0);
}

/* the list of intrinsic blocks full (JIT_SDK_N = 32 live): one more copy of a routine is translated without the
 * intrinsic (it could not be killed at an epoch), and runs as NooDS */
static void full_list(void)
{
    const irqc_t q = { 1, 0x00000000u, 0x00000004u, 0x00000004u, 0 };
    const sig_t *g = &sigs[3];
    uint32_t base = X0 + 0x4000u, bad = 0, sdk = 0, made0, made1, d;
    int sb, sc;
    blk_test_jit_sdk(B, 0, 0, &made0, &d);
    for (uint32_t i = 0; i < 40; i++) put_sig(base + 0x40u * i, g);   /* (all written first: no block killed later) */
    for (uint32_t i = 0; i < 40; i++) {
        uint32_t x = base + 0x40u * i;
        bad += !run3(x, g->ncode, &q, &sb, &sc, 0);
        sdk += sb == 1;
    }
    blk_test_jit_sdk(B, 0, 0, &made1, &d);
    CHECK_EQ_U32(bad, 0);
    CHECK(sdk >= 1 && sdk <= 32);   /* (the earlier sections' intrinsic blocks still live hold the rest of the list) */
    CHECK_EQ_U32(made1 - made0, sdk);
    int last;
    bad += !run3(base + 0x40u * 39, g->ncode, &q, &last, &sc, 0);
    CHECK_EQ_U32((uint32_t) last, 0);
    printf("  list full: 40 copies, %u made intrinsic, the rest translated; differ %u\n", sdk, bad);
}

/* integ/r3 (zone14 + sdk-leaf): an intrinsic block in the ARM7's lent zone pages. A fourth JIT core D (4 + 4 zone
 * pages, counts in normal memory: jitheat=..,..,1, as code_invalidate's zone_lend) runs the routine against NooDS (A:
 * registers, CPSR, pipeline, cycles, IME / IE / IF). The zone room test with the intrinsic's longer body: with the
 * ARM9's own zone only, a count whose room is the block's bytes exactly promotes it (still an intrinsic, the same
 * length as its arena copy), 4 bytes less leaves it in the arena. Then lent: a count with the ARM9's own zone's room
 * taken away promotes the intrinsic into the lent segment; the epoch's kill of the listed intrinsic blocks (a map over
 * the I/O page) reaches it there (its entry changes, dropped + 1, the routine translated); promoted there again, the
 * return of the lend kills it (its entry changes) and it comes back an intrinsic outside the segment; 40 lend / count /
 * return cycles (more than JIT_SDK_N) keep it an intrinsic every time: the list reuses the block's own slot after the
 * zone's teardown (jit_zone_empty leaves the killed block dead, jit_sdk_slot). */
static void *D;
static void wr_ad(uint32_t a, uint32_t v) { blk_test_write(A, 0, a, 4, v); blk_test_write(D, 0, a, 4, v); }
static int run_ad(uint32_t x, uint32_t n, const irqc_t *q)
{
    blk_test_cpu_t s, ra, rd;
    base_state(&s, x, q);
    blk_test_set(A, 0, &s); blk_test_irq_regs(A, 0, q->ime, q->ie, q->irf);
    blk_test_set(D, 0, &s); blk_test_irq_regs(D, 0, q->ime, q->ie, q->irf);
    uint32_t ca = 0, cd;
    for (uint32_t i = 0; i < n; i++) ca += blk_test_step(A, 0);
    cd = blk_test_step(D, 0);
    blk_test_get(A, 0, &ra); blk_test_get(D, 0, &rd);
    int ok = same_cpu(&ra, &rd) && ca == cd && blk_test_irq_get(A, 0) == blk_test_irq_get(D, 0) && rd.r[15] == RET;
    if (!ok)
        printf("    D differs: cycles %u %u, pc %08x %08x, r0 %08x %08x\n", ca, cd, ra.r[15], rd.r[15], ra.r[0], rd.r[0]);
    uint32_t junk[3 * 64];
    blk_test_stores(A, junk, 64); blk_test_stores(D, junk, 64);
    void *cs[2] = { A, D };
    for (int k = 0; k < 2; k++) { blk_test_irq_regs(cs[k], 0, 0, 0, 0); blk_test_advance(cs[k], 64); }
    return ok;
}
static uint32_t run_all(uint32_t x, uint32_t n)
{
    uint32_t bad = 0;
    for (uint32_t i = 0; i < NCASES; i++) bad += !run_ad(x, n, &cases[i]);
    return bad;
}
static int d_sdk(uint32_t x, uint32_t *dropped)
{
    uint32_t made, dr;
    int r = blk_test_jit_sdk(D, 0, x, &made, &dr);
    if (dropped) *dropped = dr;
    return r;
}
static void lent_zone(void)
{
    const sig_t *g = &sigs[4];   /* B OS_EnableIrqMask (the longest) */
    const irqc_t q = { 1, 0x00000000u, 0x00000004u, 0x00000004u, 0 };
    const uint32_t x = X0 + 0x6000u;
    uint32_t pages[2] = { nds_jit_zone_pages[0], nds_jit_zone_pages[1] };
    int always = nds_jit_heat_always;
    nds_jit_zone_pages[0] = 4; nds_jit_zone_pages[1] = 4; nds_jit_heat_always = 1;
    D = blk_test_open(1);
    nds_jit_zone_pages[0] = pages[0]; nds_jit_zone_pages[1] = pages[1];
    CHECK(D != 0);
    if (!D) { nds_jit_heat_always = always; return; }
    blk_test_irq_regs(D, 0, 0, 0, 0); blk_test_irq_regs(D, 1, 0, 0, 0);
    blk_test_jit_iod(D, 0);
    for (uint32_t i = 0; i < g->ncode + g->nlit; i++) wr_ad(x + 4 * i, g->w[i]);
    uint32_t bad = 0, o[9] = { 0 }, L[8] = { 0 }, w[512], p = 0, d0, d1;
    bad += run_all(x, g->ncode);
    CHECK_EQ_U32((uint32_t) d_sdk(x, 0), 1);
    CHECK_EQ_U32((uint32_t) blk_test_jit_head(D, 0, x, -1, 0, o), 1);
    CHECK_EQ_U32(o[4], 0);                                        /* in the arena */
    uint32_t len = 4u * blk_test_jit_code(D, 0, x, w, 512);
    CHECK(len >= 4u * 60u);                                       /* (the intrinsic, then the routine's translation) */
    /* the zone room test, own zone only: the block's bytes exactly, then 4 less */
    uint32_t promoted_at[2] = { 0, 0 };
    for (int t = 0; t < 2; t++) {
        blk_test_jit_heat(D, 0, 1, 0);
        uint32_t room = blk_test_jit_zone_room(D, 0, t ? len - 4u : len);
        bad += !run_ad(x, g->ncode, &q);
        blk_test_jit_heat(D, 0, 0, &p);
        blk_test_jit_zone_room(D, 0, room);
        bad += run_all(x, g->ncode);
        CHECK_EQ_U32((uint32_t) d_sdk(x, 0), 1);
        CHECK_EQ_U32((uint32_t) blk_test_jit_head(D, 0, x, -1, 0, o), 1);
        promoted_at[t] = o[4];
        if (o[4] == 1) CHECK_EQ_U32(4u * blk_test_jit_code(D, 0, x, w, 512), len);
    }
    CHECK_EQ_U32(promoted_at[0], 1); CHECK_EQ_U32(promoted_at[1], 0);
    /* lent; promoted into the lent segment */
    CHECK_EQ_U32((uint32_t) blk_test_jit_lend(D, 1, L), 1);
    uint32_t zlo = L[0], zhi = L[1];
    CHECK(zhi - zlo == 16384u);
    #define PROMOTE_LENT() do { \
        blk_test_jit_heat(D, 0, 1, 0); \
        uint32_t room_ = blk_test_jit_zone_room(D, 0, 4); \
        bad += !run_ad(x, g->ncode, &q); \
        blk_test_jit_heat(D, 0, 0, &p); \
        blk_test_jit_zone_room(D, 0, room_); \
    } while (0)
    PROMOTE_LENT();
    bad += run_all(x, g->ncode);
    CHECK_EQ_U32((uint32_t) d_sdk(x, &d0), 1);
    CHECK_EQ_U32((uint32_t) blk_test_jit_head(D, 0, x, -1, 0, o), 1);
    uint32_t y = o[3];
    CHECK_EQ_U32(o[4], 2);
    CHECK(y >= zlo && y + len <= zhi);
    CHECK_EQ_U32(4u * blk_test_jit_code(D, 0, x, w, 512), len);
    uint32_t live = blk_test_jit_word(D, 0, y + 4, 0), live1 = live, y1 = y;
    /* the epoch's kill of the listed intrinsics reaches the lent segment */
    uint32_t base = 0, rl = 0, wl = 0;
    blk_test_tlb_window(D, &base, &rl, &wl);
    wr_ad(Y9, 0xEE090F11u); wr_ad(Y9 + 4, 0xE1A00000u); wr_ad(Y9 + 8, 0xE1A00000u);   /* mcr p15, 0, r0, c9, c1, 0 */
    blk_test_cpu_t s, r;
    void *cs[2] = { A, D };
    memset(&s, 0, sizeof s);
    s.cpsr = 0x1F; s.r[0] = 0x04000000u | 0x0Au; s.r[15] = Y9;
    for (int c = 0; c < 2; c++) { blk_test_set(cs[c], 0, &s); blk_test_step(cs[c], 0); blk_test_get(cs[c], 0, &r); }
    for (uint32_t a = 0x04000200u; a < 0x04000218u; a += 4) wr_ad(a, 0);   /* (the DTCM's bytes there: equal in A and D) */
    uint32_t k1 = blk_test_jit_word(D, 0, y + 4, 0);
    bad += !run_ad(x, g->ncode, &q);
    CHECK_EQ_U32((uint32_t) d_sdk(x, &d1), 0);
    CHECK_EQ_U32(d1 - d0, 1);
    CHECK(k1 != live);                                            /* (its entry: bl stub_inval_*) */
    s.r[0] = base | 0x0Au;
    for (int c = 0; c < 2; c++) { blk_test_set(cs[c], 0, &s); blk_test_step(cs[c], 0); blk_test_get(cs[c], 0, &r); }
    wr_ad(x + 4, NOPR9); wr_ad(x + 4, g->w[1]);                   /* (the block made over the DTCM: invalidated) */
    bad += run_all(x, g->ncode);
    CHECK_EQ_U32((uint32_t) d_sdk(x, 0), 1);
    /* promoted into the lent segment again; the return of the lend kills it */
    PROMOTE_LENT();
    CHECK_EQ_U32((uint32_t) blk_test_jit_head(D, 0, x, -1, 0, o), 1);
    CHECK_EQ_U32(o[4], 2);
    y = o[3];
    live = blk_test_jit_word(D, 0, y + 4, 0);
    CHECK_EQ_U32((uint32_t) blk_test_jit_lend(D, 0, L), 0);
    uint32_t k2 = blk_test_jit_word(D, 1, y + 4, 0);              /* (the ARM7's bytes again) */
    CHECK(k2 != live);
    bad += run_all(x, g->ncode);
    CHECK_EQ_U32((uint32_t) d_sdk(x, 0), 1);
    CHECK_EQ_U32((uint32_t) blk_test_jit_head(D, 0, x, -1, 0, o), 1);
    CHECK(o[4] != 2 && (o[3] < zlo || o[3] >= zhi));
    /* 40 cycles: lent, promoted there, returned; an intrinsic each time, in the segment and after */
    uint32_t cyc_bad = 0, made0, made1, dd;
    blk_test_jit_sdk(D, 0, 0, &made0, &dd);
    for (int c = 0; c < 40; c++) {
        cyc_bad += blk_test_jit_lend(D, 1, L) != 1;
        PROMOTE_LENT();
        cyc_bad += blk_test_jit_head(D, 0, x, -1, 0, o) != 1 || o[4] != 2 || d_sdk(x, 0) != 1;
        cyc_bad += blk_test_jit_lend(D, 0, L) != 0;
        bad += !run_ad(x, g->ncode, &q);
        cyc_bad += d_sdk(x, 0) != 1;
    }
    #undef PROMOTE_LENT
    blk_test_jit_sdk(D, 0, 0, &made1, &dd);
    CHECK_EQ_U32(cyc_bad, 0);
    CHECK(made1 - made0 >= 80u);                                  /* (each cycle: the zone copy and the copy after) */
    CHECK_EQ_U32(bad, 0);
    printf("  lent zone: intrinsic %u B; own-zone room %u B promotes, %u B not; in the lent segment %08x-%08x at %08x: "
           "epoch kill (%08x -> %08x, dropped %u), again at %08x, return kill (%08x -> %08x); 40 lend cycles intrinsic, %u made; "
           "differ %u\n", len, len, len - 4u, zlo, zhi, y1, live1, k1, d1 - d0, y, live, k2, made1 - made0, bad);
    nds_jit_heat_always = always;
    blk_test_close(D);
    D = 0;
}

void suite_run(void)
{
    CHECK(rom_flat_open(RW) == 0);
    A = blk_test_open(0);
    nds_cpu_slices = 1; nds_cpu_jit = 1; nds_jit_max_recs = 0; nds_jit_link = 0; nds_jit_lookaside = 0;
    B = blk_test_open(1);
    C = blk_test_open(1);
    CHECK(A && B && C);
    if (!A || !B || !C) return;
    void *cs[3] = { A, B, C };
    for (int k = 0; k < 3; k++) { blk_test_irq_regs(cs[k], 0, 0, 0, 0); blk_test_irq_regs(cs[k], 1, 0, 0, 0); }
    blk_test_jit_iod(B, 0); blk_test_jit_iod(C, 0);   /* (the direct I/O path as a slice-loop entry sets it) */
    sig_cases();
    irq_point();
    near_miss();
    smc();
    guard();
    io_map();
    full_list();
    lent_zone();
    uint32_t made, dropped;
    blk_test_jit_sdk(B, 0, 0, &made, &dropped);
    printf("  B made %u intrinsic blocks (dropped %u)\n", made, dropped);
    CHECK(made > 0);
    blk_test_jit_sdk(C, 0, 0, &made, &dropped);
    CHECK_EQ_U32(made, 0);
    blk_test_close(A);
    blk_test_close(B);
    blk_test_close(C);
    rom_flat_close();
}

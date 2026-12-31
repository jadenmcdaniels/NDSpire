/* jit_send (EXP-0102).
 * join: `Bcc +0; B +0; X` for all 14 conditions, all 16 NZCV values and 14 instructions X (ALU with and without S, an
 * unpinned register, multiplies, loads and stores of each size with writeback, LDM / STM, a literal): registers, CPSR,
 * memory and cycles equal NooDS's interpreter's, the block is one block to its bx lr; two triples in a row; X a branch or
 * a system instruction is not joined; X rewritten after the translation.
 * runs: MIi_CpuSend32's loop as Platinum's SDK has it (joined triples) and with conditional instructions, on two JIT cores,
 * E with runs and F without (sdkleaf=5). Each case is run from the loop's head until it returns or the budget is used up,
 * both by the same rule. Registers, CPSR, cycles, the PC and the stage (its pointer and words) must be equal, and E must
 * have needed fewer block entries exactly where a run is allowed. Cases: 0 to 70 words, the end between two words, a
 * source at a 16 KB page's end or unaligned, the stage from empty to full or closed, budgets from 1 to all, IF bit 21
 * clear, IE & IF set, another port than GXFIFO, the direct path off. */
#include <stdio.h>
#include <string.h>
#include "check.h"
#include "rom_flat.h"
#include "fe_api.h"
#include "bi_api.h"
#include "cpu_select.h"
#include "../jit/jit.h"

int fe_vblank(const nds_frame_t *f) { (void) f; return 0; }
extern int nds_gx_fast;

#define RW NDSPIRE_TESTROMS_DIR "rockwrestler.nds"
#define X0  0x02310000u
#define RET 0x02318000u
#define DAT 0x02320000u
#define BXLR 0xE12FFF1Eu
static void *A, *B, *E, *F;
static uint32_t rnd_s = 0x2545F491u;
static uint32_t rnd(void) { rnd_s ^= rnd_s << 13; rnd_s ^= rnd_s >> 17; rnd_s ^= rnd_s << 5; return rnd_s; }
static int same_cpu(const blk_test_cpu_t *a, const blk_test_cpu_t *b)
{
    return !memcmp(a->r, b->r, sizeof a->r) && a->cpsr == b->cpsr;
}
static void wr_ab(uint32_t a, uint32_t v) { blk_test_write(A, 0, a, 4, v); blk_test_write(B, 0, a, 4, v); }

/* ---- join ---- */
static const struct { const char *name; uint32_t w; } xs[] = {
    { "add r0, r0, #1", 0xE2800001u }, { "adds r1, r2, r3", 0xE0921003u }, { "mov r8, r1", 0xE1A08001u },
    { "movs r12, r8, lsr #3", 0xE1B0C1A8u }, { "mul r3, r1, r2", 0xE0030291u }, { "muls r9, r1, r2", 0xE0190291u },
    { "ldr r2, [r6], #4", 0xE4962004u }, { "str r3, [r6, #8]!", 0xE5A63008u }, { "ldrh r8, [r6, #2]", 0xE1D680B2u },
    { "strb r1, [r6, #1]", 0xE5C61001u }, { "ldmia r6!, {r2}", 0xE8B60004u }, { "stmia r6!, {r0, r1, r8}", 0xE8A60103u },
    { "ldmia r6, {r3, r4, r12, lr}", 0xE8965018u }, { "ldr r2, [pc, #0x40]", 0xE59F2040u },
};
#define NXS (sizeof xs / sizeof xs[0])
/* the code at x on A (n instructions) and B (one block): 1 = equal */
static int run_ab(uint32_t x, uint32_t nzcv, uint32_t n)
{
    blk_test_cpu_t s, a, b;
    memset(&s, 0, sizeof s);
    s.cpsr = 0x1Fu | nzcv << 28;
    for (int i = 0; i < 13; i++) s.r[i] = rnd();
    s.r[6] = DAT + 0x20; s.r[13] = 0x027FF800u; s.r[14] = RET; s.r[15] = x;
    for (uint32_t i = 0; i < 24; i++) wr_ab(DAT + 4 * i, rnd());
    blk_test_set(A, 0, &s); blk_test_set(B, 0, &s);
    uint32_t ca = 0, cb = 0, k;
    for (uint32_t i = 0; i < n; i++) ca += blk_test_step(A, 0);
    for (k = 0; k < 4 && cb < ca; k++) cb += blk_test_step(B, 0);
    blk_test_get(A, 0, &a); blk_test_get(B, 0, &b);
    int ok = same_cpu(&a, &b) && ca == cb;
    for (uint32_t i = 0; i < 24; i++) ok &= blk_test_read(A, 0, DAT + 4 * i, 4) == blk_test_read(B, 0, DAT + 4 * i, 4);
    if (!ok) printf("    differ at %08x nzcv %x: cycles %u %u, pc %08x %08x, cpsr %08x %08x\n", x, nzcv, ca, cb, a.r[15], b.r[15], a.cpsr, b.cpsr);
    uint32_t junk[3 * 64];
    blk_test_stores(A, junk, 64); blk_test_stores(B, junk, 64);
    return ok ? (int) k : 0;
}
static int cond_ok(uint32_t c, uint32_t f)
{
    int n = f >> 3 & 1, z = f >> 2 & 1, cy = f >> 1 & 1, v = f & 1, r = 0;
    switch (c >> 1) {
    case 0: r = z; break; case 1: r = cy; break; case 2: r = n; break; case 3: r = v; break;
    case 4: r = cy && !z; break; case 5: r = n == v; break; case 6: r = !z && n == v; break;
    }
    return r ^ (int) (c & 1);
}
static void join(void)
{
    uint32_t bad = 0, blocks = 0, runs = 0;
    for (uint32_t k = 0; k < NXS; k++)
        for (uint32_t c = 0; c < 14; c++) {
            uint32_t x = X0 + 0x100u * k + 0x10u * c;
            wr_ab(x, c << 28 | 0x0A000000u); wr_ab(x + 4, 0xEA000000u); wr_ab(x + 8, xs[k].w); wr_ab(x + 12, BXLR);
        }
    for (int pass = 0; pass < 2; pass++)   /* cold, then warm */
        for (uint32_t k = 0; k < NXS; k++)
            for (uint32_t c = 0; c < 14; c++)
                for (uint32_t f = 0; f < 16; f++, runs++) {
                    int r = run_ab(X0 + 0x100u * k + 0x10u * c, f, 3);
                    if (!r) { bad++; printf("    cond %u, %s\n", c, xs[k].name); }
                    blocks += r != 1;
                }
    CHECK_EQ_U32(bad, 0);
    CHECK_EQ_U32(blocks, 0);   /* one block to the bx lr, whichever way the condition went */
    printf("  join: %u runs, differ %u, more than one block %u\n", runs, bad, blocks);
    /* two triples in a row, the first changing the flags of the second */
    uint32_t y = X0 + 0x2000u, bad2 = 0;
    for (uint32_t c = 0; c < 14; c++) {
        uint32_t x = y + 0x40u * c, d = (c * 5 + 3) % 14;
        const uint32_t w[7] = { c << 28 | 0x0A000000u, 0xEA000000u, 0xE0921003u, d << 28 | 0x0A000000u, 0xEA000000u, 0xE2800001u, BXLR };
        for (uint32_t i = 0; i < 7; i++) wr_ab(x + 4 * i, w[i]);
        for (uint32_t f = 0; f < 16; f++) bad2 += run_ab(x, f, 5) != 1;
    }
    CHECK_EQ_U32(bad2, 0);
    /* X not one to join: a branch (bx lr, taken or not) and msr cpsr_f */
    uint32_t bad3 = 0;
    static const uint32_t no[2] = { BXLR, 0xE128F001u };
    for (uint32_t k = 0; k < 2; k++) {
        uint32_t x = X0 + 0x3000u + 0x40u * k;
        const uint32_t w[4] = { 0xBA000000u, 0xEA000000u, no[k], BXLR };
        for (uint32_t i = 0; i < 4; i++) wr_ab(x + 4 * i, w[i]);
        for (uint32_t f = 0; f < 16; f++) bad3 += run_ab(x, f, k == 0 && cond_ok(11, f) ? 2 : 3) < 2;
    }
    CHECK_EQ_U32(bad3, 0);
    /* X rewritten after the translation */
    uint32_t x = X0 + 0x3100u, bad4 = 0;
    wr_ab(x, 0x1A000000u); wr_ab(x + 4, 0xEA000000u); wr_ab(x + 12, BXLR);
    for (uint32_t k = 0; k < 2 * NXS; k++) { wr_ab(x + 8, xs[k % NXS].w); bad4 += run_ab(x, 0, 3) != 1; bad4 += run_ab(x, 4, 3) != 1; }
    for (uint32_t c = 0; c < 14; c++) { wr_ab(x, c << 28 | 0x0A000000u); bad4 += run_ab(x, c, 3) != 1; }   /* the Bcc */
    wr_ab(x, 0xEA000000u); bad4 += run_ab(x, 0, 3) < 1;            /* (no condition: not joined) */
    wr_ab(x, 0x1A000000u); bad4 += run_ab(x, 0, 3) != 1;
    CHECK_EQ_U32(bad4, 0);
    printf("  two in a row differ %u, not joined differ %u, X rewritten differ %u\n", bad2, bad3, bad4);
}

/* ---- runs ---- */
/* A loop that sends words, put together from the ARM manual's fields: while r0 < r12, a word from r0 (stepped) to where r1
 * points. In the two shapes compilers give it (the SDK's MIi_CpuSend32 is one such loop): cnd with the load and the store under
 * LT, plat with each behind a branch around it (joined triples) */
enum { LT = 11, AW = 14 };
#define B_(cond, words) ((uint32_t) (cond) << 28 | 5u << 25 | ((uint32_t) (words) & 0xFFFFFFu))   /* target: 2 + words on */
#define CMP_(n, m)      ((uint32_t) AW << 28 | 10u << 21 | 1u << 20 | (uint32_t) (n) << 16 | (uint32_t) (m))
#define LDMIA1_(cond, n, t) ((uint32_t) (cond) << 28 | 4u << 25 | 11u << 20 | (uint32_t) (n) << 16 | 1u << (t))
#define STR0_(cond, t, n)   ((uint32_t) (cond) << 28 | 2u << 25 | 24u << 20 | (uint32_t) (n) << 16 | (uint32_t) (t) << 12)
static const uint32_t plat[9] = { CMP_(0, 12), B_(LT, 0), B_(AW, 0), LDMIA1_(AW, 0, 2), B_(LT, 0), B_(AW, 0), STR0_(AW, 2, 1), B_(LT, -9), BXLR };
static const uint32_t cnd[5] = { CMP_(0, 12), LDMIA1_(LT, 0, 2), STR0_(LT, 2, 1), B_(LT, -5), BXLR };
typedef struct { uint32_t src, bytes, dst, fill, budget, ie, irf; int closed; } send_t;
typedef struct { blk_test_cpu_t cpu; uint32_t cycles, entries, at, gc, w[63]; } sent_t;   /* gc: every step's Core::globalCycles */
static void wr_ef(uint32_t a, uint32_t v) { blk_test_write(E, 0, a, 4, v); blk_test_write(F, 0, a, 4, v); }
static void send_on(void *c, int runs, uint32_t x, const send_t *q, sent_t *o)
{
    blk_test_cpu_t s;
    int k = nds_jit_sdk;
    memset(&s, 0, sizeof s);
    s.cpsr = 0x0800001Fu;                                          /* (Q set: it must stay) */
    for (int i = 0; i < 13; i++) s.r[i] = 0x01010101u * (uint32_t) i;
    s.r[0] = q->src; s.r[1] = q->dst; s.r[12] = q->src + q->bytes; s.r[13] = 0x027FF800u; s.r[14] = RET; s.r[15] = x;
    blk_test_set(c, 0, &s);
    blk_test_irq_regs(c, 0, 0, q->ie, q->irf);
    uint32_t *buf = blk_test_gxq(c, 63);
    memset(buf, 0xEE, 63 * 4);
    blk_test_gxq(c, q->closed ? 63 : (int) q->fill);
    memset(o, 0, sizeof *o);
    int32_t left = (int32_t) q->budget;
    if (!runs) nds_jit_sdk = JSDK_IRQ | JSDK_JOIN;
    do {
        jit_test_dl = (uint32_t) left + 1u;                        /* (the budget at the block's entry is `left`) */
        uint32_t n = blk_test_step(c, 0);
        uint32_t g; blk_test_next_event(c, &g);
        o->gc = o->gc * 31u + g;
        o->cycles += n; left -= (int32_t) n; o->entries++;
        blk_test_get(c, 0, &o->cpu);
    } while (left >= 0 && o->cpu.r[15] != RET && o->entries < 200);
    jit_test_dl = 0x40000000u;
    nds_jit_sdk = k;
    o->at = (uint32_t) (blk_test_gxq(c, -1) - buf);
    memcpy(o->w, buf, sizeof o->w);
}
static sent_t oe, of;
static int linked;   /* E and F link their blocks: a step goes round the loop, so the entries tell nothing */
/* 1 = E and F agree; *ran = E took fewer entries */
static int send_case(uint32_t x, const send_t *q, int *ran)
{
    send_on(E, 1, x, q, &oe);
    send_on(F, 0, x, q, &of);
    int ok = same_cpu(&oe.cpu, &of.cpu) && oe.cycles == of.cycles && oe.at == of.at && (oe.gc != 0) == (of.gc != 0) &&
             (oe.entries != of.entries || oe.gc == of.gc) && !memcmp(oe.w, of.w, sizeof oe.w);
    if (!ok)
        printf("    differ: src %08x bytes %u dst %08x fill %u budget %u ie %x if %x closed %d: cycles %u %u, r0 %08x %08x, r2 %08x %08x, "
               "pc %08x %08x, cpsr %08x %08x, at %u %u, entries %u %u, time %x %x\n", q->src, q->bytes, q->dst, q->fill, q->budget, q->ie, q->irf, q->closed,
               oe.cycles, of.cycles, oe.cpu.r[0], of.cpu.r[0], oe.cpu.r[2], of.cpu.r[2], oe.cpu.r[15], of.cpu.r[15], oe.cpu.cpsr,
               of.cpu.cpsr, oe.at, of.at, oe.entries, of.entries, oe.gc, of.gc);
    *ran = oe.entries < of.entries;
    return ok;
}
#define GXIF 0x00200000u
static void runs(int link)
{
    int gx = nds_gx_fast, ran;
    nds_gx_fast = 2; nds_jit_link = nds_jit_lookaside = link;
    E = blk_test_open(1); F = blk_test_open(1);
    nds_gx_fast = gx;
    CHECK(E && F);
    linked = link;
    if (!E || !F) return;
    void *cs[2] = { E, F };
    for (int k = 0; k < 2; k++) {
        blk_test_irq_regs(cs[k], 0, 0, 0, 0); blk_test_irq_regs(cs[k], 1, 0, 0, 0);
        blk_test_jit_iod(cs[k], 0);
    }
    /* before the engine has recorded there is no stage: the loop is translated plain, and listed once there is one */
    uint32_t made, dropped, x0 = X0 + 0x5300u;
    blk_test_cpu_t s0;
    memset(&s0, 0, sizeof s0);
    s0.cpsr = 0x1F; s0.r[0] = s0.r[12] = DAT; s0.r[1] = 0x04000400u; s0.r[14] = RET;
    for (uint32_t i = 0; i < 9; i++) { wr_ef(x0 + 4 * i, plat[i]); wr_ef(x0 + 0x40 + 4 * i, plat[i]); }
    s0.r[15] = x0; blk_test_set(E, 0, &s0); blk_test_step(E, 0);
    blk_test_jit_sdk(E, 0, x0, &made, &dropped);
    CHECK_EQ_U32(made, 0);
    for (int k = 0; k < 2; k++) CHECK(blk_test_gxq(cs[k], 0) != 0);
    s0.r[15] = x0 + 0x40; blk_test_set(E, 0, &s0); blk_test_step(E, 0);
    blk_test_jit_sdk(E, 0, x0 + 0x40, &made, &dropped);
    CHECK_EQ_U32(made, 1);
    static const uint32_t loop[2] = { X0 + 0x5000u, X0 + 0x5100u };
    for (uint32_t i = 0; i < 9; i++) wr_ef(loop[0] + 4 * i, plat[i]);
    for (uint32_t i = 0; i < 5; i++) wr_ef(loop[1] + 4 * i, cnd[i]);
    for (uint32_t i = 0; i < 160; i++) wr_ef(DAT + 0x3F00u + 4 * i, 0x5A000000u + i);   /* (across a 16 KB page's end) */
    const send_t base = { DAT + 0x3F00u, 40, 0x04000400u, 0, 100000, 0, GXIF, 0 };
    for (int l = 0; l < 2; l++) {
        uint32_t x = loop[l], bad = 0, n = 0, wrong = 0;
        send_t q = base;
#define RUN(want) do { n++; bad += !send_case(x, &q, &ran); if ((want) >= 0 && !linked && ran != (want)) { wrong++; \
            printf("    run %d, expected %d: bytes %u fill %u budget %u entries %u %u\n", ran, (int) (want), q.bytes, q.fill, q.budget, oe.entries, of.entries); } } while (0)
        /* a site without its thunk, the stage open (another site's words): the first word goes through C, which writes
         * Core::globalCycles, so no run there (jit.c jit_send_gate); the thunk is made and the next pass runs. The same
         * after the block is made again (a word of it rewritten) */
        for (int k = 0; k < 4; k++) {
            RUN(0); CHECK(of.gc != 0);
            RUN(1); if (!link) CHECK_EQ_U32(of.gc, 0);
            wr_ef(x, 0xE1A00000u); wr_ef(x, l ? cnd[0] : plat[0]);
        }
        RUN(0); RUN(1);
        for (uint32_t w = 0; w <= 62; w++)                         /* the words and where the end falls */
            for (uint32_t t = 0; t < 4; t++) { q.bytes = 4 * w + t; RUN(w + (t != 0) >= 1); }
        q = base;
        for (uint32_t f = 0; f < 62; f++) {                        /* the stage's fill: up to full */
            q.fill = f; q.bytes = 4 * (63 - f); RUN(1);
            CHECK_EQ_U32(oe.at, 63);
        }
        q = base;
        for (uint32_t b = 1; b < 260; b++) { q.budget = b; RUN(-1); }   /* a stop at every point of the loop */
        q = base; q.bytes = 200;
        for (uint32_t s = 0; s < 64; s++) { q.src = DAT + 0x4000u - 4 * s; RUN(1); }   /* the page's end at every word */
        q = base; q.closed = 1; q.bytes = 0; RUN(0);
        q = base; q.irf = 0; q.bytes = 0; RUN(0);
        q = base; q.dst = 0x027FF100u; RUN(0);                     /* another address: main RAM */
        q = base; q.dst = 0x02300400u; RUN(0);
        q = base; q.bytes = (uint32_t) -64; RUN(0);                /* the end before the start: no word */
        static const uint32_t far[] = { 0x7D000000u, 0x7E000000u, 0x7FFFFFFFu, 0x80000000u, 0x80000001u, 0xFFFFFFFCu, 0xFFFFFFFFu };
        for (uint32_t i = 0; i < sizeof far / sizeof far[0]; i++)  /* the signed compare's wrap, stopped by the budget */
            for (uint32_t b = 0; b < 4; b++) { q = base; q.bytes = far[i]; q.budget = 90 + 57 * b; RUN(-1); }
        for (int i = 0; i < 400; i++) {                            /* any of it together */
            q = base; q.src = DAT + 0x3F00u + 4 * (rnd() % 80); q.fill = rnd() % 40; q.bytes = rnd() % (4 * (63 - q.fill) + 1);
            q.budget = rnd() % 3 ? 1 + rnd() % 900 : 100000; RUN(-1);
        }
        CHECK_EQ_U32(bad, 0);
        CHECK_EQ_U32(wrong, 0);
        printf("  runs, %s, links %d: %u cases, differ %u, a run where none belongs or the reverse %u\n", l ? "conditional" : "Platinum's", link, n, bad, wrong);
    }
    /* another store to GXFIFO after the loop, in its block: its thunk alone must not switch the run on */
    {
        uint32_t x = X0 + 0x5200u, bad = 0, n = 0, wrong = 0;
        send_t q = base;
        for (uint32_t i = 0; i < 4; i++) wr_ef(x + 4 * i, cnd[i]);
        wr_ef(x + 16, 0xE5813000u); wr_ef(x + 20, BXLR);           /* str r3, [r1] */
        q.bytes = 0; RUN(0); CHECK(of.gc != 0);                    /* (no word: the last store alone gets its thunk) */
        RUN(0); if (!link) CHECK_EQ_U32(of.gc, 0);
        q = base; RUN(0); CHECK(of.gc != 0);
        RUN(1); if (!link) CHECK_EQ_U32(of.gc, 0);
        blk_test_jit_iod(E, 1); blk_test_jit_iod(F, 1); RUN(0);    /* the direct path off and on: the run comes back */
        blk_test_jit_iod(E, 0); blk_test_jit_iod(F, 0); RUN(-1); RUN(1);
        CHECK_EQ_U32(bad, 0); CHECK_EQ_U32(wrong, 0);
        printf("  a second store after the loop: %u cases, differ %u\n", n, bad);
    }
    /* the stage full or shut, or a word's interrupt not nothing: every word goes to the engine. NOPs (0), so that the
     * engine's state does not depend on what the stage's earlier words (never delivered here) would have been */
    for (uint32_t i = 0; i < 160; i++) wr_ef(DAT + 0x3F00u + 4 * i, 0);
    uint32_t bad = 0, n = 0;
    for (int l = 0; l < 2; l++) {
        uint32_t x = loop[l], wrong = 0;
        send_t q = base;
        q.irf = 0; RUN(0);
        q = base; q.ie = GXIF; RUN(0);
        q = base; q.closed = 1; RUN(-1);
        for (uint32_t f = 50; f < 63; f++) { q = base; q.fill = f; q.bytes = 200; RUN(-1); }   /* filled up on the way */
        q = base; q.src += 2; RUN(0);                              /* unaligned */
        blk_test_jit_iod(E, 1); blk_test_jit_iod(F, 1);            /* the direct path off (the store log) */
        q = base; RUN(0);
        blk_test_jit_iod(E, 0); blk_test_jit_iod(F, 0);
        CHECK_EQ_U32(wrong, 0);
    }
    CHECK_EQ_U32(bad, 0);
    printf("  the words not for the stage: %u cases, differ %u\n", n, bad);
    blk_test_close(E); blk_test_close(F);
}

void suite_run(void)
{
    CHECK(rom_flat_open(RW) == 0);
    A = blk_test_open(0);
    nds_cpu_slices = 1; nds_cpu_jit = 1; nds_jit_max_recs = 0; nds_jit_link = 0; nds_jit_lookaside = 0;
    B = blk_test_open(1);
    CHECK(A && B);
    if (!A || !B) return;
    void *cs[2] = { A, B };
    for (int k = 0; k < 2; k++) { blk_test_irq_regs(cs[k], 0, 0, 0, 0); blk_test_irq_regs(cs[k], 1, 0, 0, 0); }
    join();
    blk_test_close(A); blk_test_close(B);
    runs(0);
    runs(1);
    rom_flat_close();
}

/* code_invalidate: code rewritten through each write path is re-decoded by the block interpreter, identical
 * rewrites are not, and stores into the two words NooDS has already fetched (its pipeline) run the old words, as on
 * NooDS. Every step runs on a NooDS core and a block core (rockwrestler.nds direct-booted) and their states are
 * compared; the block core's decode/invalidation/snapshot counters are checked. */
#include <stdio.h>
#include <string.h>
#include "check.h"
#include "rom_flat.h"
#include "fe_api.h"
#include "bi_api.h"
#ifdef CI_JIT
/* jit_smc (ARM, tests/suites/jit_smc): the same cases with the JIT as the block side (translated code under qemu-arm
 * -cpu arm926, one record per block unless a case says otherwise), plus a block that rewrites itself */
#include "cpu_select.h"
#include "../jit/jit.h"   /* dec06 jitfmt: JF_*, jit_test_dl */
#endif

int fe_vblank(const nds_frame_t *f) { (void) f; return 0; }

#define RW NDSPIRE_TESTROMS_DIR "rockwrestler.nds"
#define X9   0x02310000u      /* rewritten code */
#define Y9   0x02310400u      /* the code that stores */
#define SRC  0x02320000u
#define MOV0(n) (0xE3A00000u | (n))     /* mov r0, #n */
static void *A, *B;

static void wr(uint32_t a, int size, uint32_t v) { blk_test_write(A, 0, a, size, v); blk_test_write(B, 0, a, size, v); }
static void base_state(blk_test_cpu_t *s, uint32_t pc, int thumb)
{
    memset(s, 0, sizeof *s);
    s->cpsr = 0x1Fu | (thumb ? 0x20u : 0);
    s->r[15] = pc;
}
/* run n instructions from s on both cores; returns 1 if both end equal; *out = block core's state */
static int run(int cpu, blk_test_cpu_t *s, int n, blk_test_cpu_t *out)
{
    blk_test_set(A, cpu, s);
    blk_test_set(B, cpu, s);
    int ok = 1;
    for (int i = 0; i < n; i++) ok &= blk_test_step(A, cpu) == blk_test_step(B, cpu);
    blk_test_cpu_t a;
    blk_test_get(A, cpu, &a);
    blk_test_get(B, cpu, out);
    ok &= !memcmp(a.r, out->r, sizeof a.r) && a.cpsr == out->cpsr && a.pipe[0] == out->pipe[0] && a.pipe[1] == out->pipe[1];
    uint32_t junk[3 * 64];
    blk_test_stores(A, junk, 64);
    blk_test_stores(B, junk, 64);
    return ok;
}
/* execute X once (decode it), run the store sequence at Y with r1 = new word, r2 = X, then X again: r0 must be want */
static void sm_case(const char *name, uint32_t old, uint32_t store_insn, uint32_t neww, uint32_t want, int identical)
{
    uint64_t d0, i0, s0, d1, i1, s1;
    blk_test_cpu_t s, r;
    wr(X9, 4, old); wr(X9 + 4, 4, 0xE1A00000u); wr(X9 + 8, 4, 0xE1A00000u);
    wr(Y9, 4, store_insn); wr(Y9 + 4, 4, 0xE1A00000u); wr(Y9 + 8, 4, 0xE1A00000u);
    base_state(&s, X9, 0);
    CHECK(run(0, &s, 1, &r));
    blk_test_counters(B, 0, &d0, &i0, &s0);
    base_state(&s, Y9, 0);
    s.r[1] = neww; s.r[2] = X9; s.r[3] = 0xE1A00000u; s.r[13] = SRC + 0x100;
    CHECK(run(0, &s, 1, &r));
    uint64_t dmid, imid, smid;
    blk_test_counters(B, 0, &dmid, &imid, &smid);   /* X re-decoded or not: counted from here */
    d0 = dmid;
    base_state(&s, X9, 0);
    s.r[0] = 0xDEAD;
    int ok = run(0, &s, 1, &r);
    CHECK(ok);
    blk_test_counters(B, 0, &d1, &i1, &s1);
    CHECK_EQ_U32(r.r[0], want);
    if (identical) { CHECK_EQ_U32((uint32_t) (i1 - i0), 0); CHECK_EQ_U32((uint32_t) (d1 - d0), 0); }
    else { CHECK(i1 > i0); CHECK(d1 > d0); }
    printf("  %-26s r0=%u invalidated %u re-decoded %u\n", name, r.r[0], (unsigned) (i1 - i0), (unsigned) (d1 - d0));
}

#ifdef CI_JIT
/* cpu4: literal folding (slice mode: interp.c interp_fold_literals; the JIT emits the constant). `ldr r0, =literal` is
 * decoded and run (r0 = the literal), the literal's bytes are changed through a write path, and the load runs again:
 * r0 must be what NooDS reads, and the block that held the constant must have been invalidated (or kept, for an
 * identical rewrite). Every path the code cases above take, the literal on the block's page and on the next one, a
 * Thumb load, the other CPU in main RAM and in shared WRAM across WRAMCNT, a block that rewrites its own literal, and
 * a DTCM moved over the literal (the load then reads the DTCM, the fetch still main RAM: the block's literals no
 * longer map where they were read). */
#define NOPW 0xE1A00000u
#define LDR0(x, lit) (0xE59F0000u | ((lit) - (x) - 8u))   /* ldr r0, [pc, #lit - x - 8] */
static uint32_t lit_inval(int cpu) { uint64_t d, i, sn; blk_test_counters(B, cpu, &d, &i, &sn); return (uint32_t) i; }
static const char *lit_who;
static void lit_begin(int cpu, uint32_t x, uint32_t lit, uint32_t old)
{
    blk_test_cpu_t s, r;
    wr(x, 4, LDR0(x, lit)); wr(x + 4, 4, NOPW); wr(x + 8, 4, NOPW); wr(lit, 4, old);
    base_state(&s, x, 0); s.r[0] = 0xDEAD;
    CHECK(run(cpu, &s, 1, &r));
    CHECK_EQ_U32(r.r[0], old);
}
static void lit_end(const char *name, int cpu, uint32_t x, int thumb, uint32_t want, uint32_t i0, int identical)
{
    blk_test_cpu_t s, r;
    base_state(&s, x, thumb); s.r[0] = 0xDEAD;
    CHECK(run(cpu, &s, 1, &r));
    CHECK_EQ_U32(r.r[0], want);
    uint32_t i1 = lit_inval(cpu);
    if (identical) CHECK_EQ_U32(i1 - i0, 0); else CHECK(i1 > i0);
    printf("  literal, %s: %-28s r0=%08x invalidated %u\n", lit_who, name, (unsigned) r.r[0], (unsigned) (i1 - i0));
}
static void lit_store(const char *name, uint32_t x, uint32_t lit, uint32_t store_insn, uint32_t r1, uint32_t want, int identical)
{
    blk_test_cpu_t s, r;
    wr(Y9, 4, store_insn); wr(Y9 + 4, 4, NOPW); wr(Y9 + 8, 4, NOPW);   /* (before the count: Y's old block goes too) */
    lit_begin(0, x, lit, 0x11223344u);
    uint32_t i0 = lit_inval(0);
    base_state(&s, Y9, 0); s.r[1] = r1; s.r[2] = lit; s.r[3] = 0x55667788u; s.r[13] = SRC + 0x100;
    CHECK(run(0, &s, 1, &r));
    lit_end(name, 0, x, 0, want, i0, identical);
}
static void lit_cases(const char *who)
{
    uint32_t L = X9 + 0x40, i0;
    blk_test_cpu_t s, r;
    lit_who = who;
    /* CPU stores from another block, the literal on the block's page */
    lit_store("str", X9, L, 0xE5821000u, 0xA1B2C3D4u, 0xA1B2C3D4u, 0);
    lit_store("strh (low half)", X9, L, 0xE1C210B0u, 0xBEEFu, 0x1122BEEFu, 0);
    lit_store("strb", X9, L, 0xE5C21000u, 0x99u, 0x11223399u, 0);
    lit_store("stmia", X9, L, 0xE882000Au, 0x0BADF00Du, 0x0BADF00Du, 0);
    lit_store("swp", X9, L, 0xE1020091u, 0x31415926u, 0x31415926u, 0);
    lit_store("identical str", X9, L, 0xE5821000u, 0x11223344u, 0x11223344u, 1);
    /* the literal on the page after the block's (the block's second page slot) */
    lit_store("str, next page", X9 + 0xFF0, X9 + 0x1004, 0xE5821000u, 0xCAFE0001u, 0xCAFE0001u, 0);
    /* the literal 4 bytes from the end of the page after the block's, and one whose word would straddle nothing else */
    lit_store("str, far in the page", X9 + 0x800, X9 + 0x800 + 8 + 0x7F0, 0xE5821000u, 0xCAFE0002u, 0xCAFE0002u, 0);
    /* a Thumb load: ldr r0, [pc, #4] at a 4-aligned address reads x + 8 */
    {
        uint32_t x = X9 + 0x100;
        wr(x, 2, 0x4801u); wr(x + 2, 2, 0x46C0u); wr(x + 4, 2, 0x46C0u); wr(x + 6, 2, 0x46C0u); wr(x + 8, 4, 0x0F0F1234u);
        base_state(&s, x, 1); s.r[0] = 0xDEAD; CHECK(run(0, &s, 1, &r)); CHECK_EQ_U32(r.r[0], 0x0F0F1234u);
        i0 = lit_inval(0);
        wr(Y9, 4, 0xE5821000u); wr(Y9 + 4, 4, NOPW); wr(Y9 + 8, 4, NOPW);
        base_state(&s, Y9, 0); s.r[1] = 0x0F0F5678u; s.r[2] = x + 8; CHECK(run(0, &s, 1, &r));
        lit_end("thumb ldr, arm str", 0, x, 1, 0x0F0F5678u, i0, 0);
    }
    /* an outside write on the ARM7 bus (cheats) */
    lit_begin(0, X9, L, 0x11223344u); i0 = lit_inval(0);
    blk_test_write(A, 1, L, 4, 0x77770001u); blk_test_write(B, 1, L, 4, 0x77770001u);
    lit_end("arm7-bus write (cheats)", 0, X9, 0, 0x77770001u, i0, 0);
    /* the other CPU: the ARM9 stores into the literal of ARM7 code in main RAM */
    {
        uint32_t X7 = 0x02330000u;
        lit_begin(1, X7, X7 + 0x40, 0x11223344u); i0 = lit_inval(1);
        wr(Y9, 4, 0xE5821000u); wr(Y9 + 4, 4, NOPW); wr(Y9 + 8, 4, NOPW);
        base_state(&s, Y9, 0); s.r[1] = 0x77770002u; s.r[2] = X7 + 0x40; CHECK(run(0, &s, 1, &r));
        lit_end("arm9 store, arm7 literal", 1, X7, 0, 0x77770002u, i0, 0);
    }
    /* shared WRAM: ARM7 code and its literal there, given to the ARM9 (WRAMCNT 0), stored into by the ARM9, given
     * back (WRAMCNT 3): the ARM7's block is found through the host page, whatever maps it. (The ARM9 uses the
     * second 32 KB mirror: the suite's DTCM lies over the first.) */
    {
        uint32_t W7 = 0x03000100u, W9 = 0x03008100u, wc = blk_test_read(A, 0, 0x04000247u, 1);
        wr(0x04000247u, 1, 0);
        wr(W9, 4, LDR0(W7, W7 + 0x40)); wr(W9 + 4, 4, NOPW); wr(W9 + 8, 4, NOPW); wr(W9 + 0x40, 4, 0x5A5A0001u);
        wr(0x04000247u, 1, 3);
        base_state(&s, W7, 0); s.r[0] = 0xDEAD; CHECK(run(1, &s, 1, &r)); CHECK_EQ_U32(r.r[0], 0x5A5A0001u);
        i0 = lit_inval(1);
        wr(0x04000247u, 1, 0);
        wr(Y9, 4, 0xE5821000u); wr(Y9 + 4, 4, NOPW); wr(Y9 + 8, 4, NOPW);
        base_state(&s, Y9, 0); s.r[1] = 0x5A5A0002u; s.r[2] = W9 + 0x40; CHECK(run(0, &s, 1, &r));
        wr(0x04000247u, 1, 3);
        lit_end("shared wram across WRAMCNT", 1, W7, 0, 0x5A5A0002u, i0, 0);
        wr(0x04000247u, 1, wc);
    }
    /* HLE BIOS CpuSet and a DMA write the literal */
    lit_begin(0, X9, L, 0x11223344u); i0 = lit_inval(0);
    wr(SRC, 4, 0x77770003u); wr(Y9, 4, 0xEF0B0000u);
    base_state(&s, Y9, 0); s.r[0] = SRC; s.r[1] = L; s.r[2] = 1u | 1u << 26; CHECK(run(0, &s, 1, &r));
    lit_end("hle cpuset", 0, X9, 0, 0x77770003u, i0, 0);
    lit_begin(0, X9, L, 0x11223344u); i0 = lit_inval(0);
    wr(SRC, 4, 0x77770004u);
    wr(0x040000D4u, 4, SRC); wr(0x040000D8u, 4, L); wr(0x040000DCu, 4, 0x84000001u);
    blk_test_task(A, 7); blk_test_task(B, 7);
    lit_end("dma", 0, X9, 0, 0x77770004u, i0, 0);
    /* a state load brings the old literal back */
    lit_begin(0, X9, L, 0x0D0D0D0Du);
    CHECK(blk_test_state_save(A, "build/tests/code_invalidate_la.state") == 0);
    CHECK(blk_test_state_save(B, "build/tests/code_invalidate_lb.state") == 0);
    wr(L, 4, 0x0E0E0E0Eu);
    base_state(&s, X9, 0); CHECK(run(0, &s, 1, &r)); CHECK_EQ_U32(r.r[0], 0x0E0E0E0Eu);
    CHECK(blk_test_state_load(A, "build/tests/code_invalidate_la.state") == 0);
    CHECK(blk_test_state_load(B, "build/tests/code_invalidate_lb.state") == 0);
    base_state(&s, X9, 0); CHECK(run(0, &s, 1, &r)); CHECK_EQ_U32(r.r[0], 0x0D0D0D0Du);
    printf("  literal, %s: %-28s r0=%08x\n", lit_who, "state load", (unsigned) r.r[0]);
    /* a block that rewrites its own literal and loads it four instructions later (whole blocks, links on): the store
     * ends the block (its constant is stale), the rest is decoded again; NooDS runs the 7 instructions one by one */
    for (int pass = 0; pass < 2; pass++) {
        uint32_t Z = X9 + 0x200, ca = 0, cb = 0;
        blk_test_cpu_t a;
        int jit = nds_cpu_jit;   /* (the slice-interpreter core steps a record at a time either way) */
        nds_jit_max_recs = 0; nds_jit_link = 1; nds_jit_lookaside = 1;
        if (!pass) {
            wr(Z, 4, 0xE5821000u); wr(Z + 4, 4, NOPW); wr(Z + 8, 4, NOPW); wr(Z + 12, 4, NOPW);
            wr(Z + 16, 4, LDR0(Z + 16, Z + 0x60)); wr(Z + 20, 4, NOPW); wr(Z + 24, 4, 0xE12FFF1Eu);
            wr(Z + 0x60, 4, 0x01010101u);
            wr(X9, 4, NOPW); wr(X9 + 4, 4, NOPW);
        }
        base_state(&s, Z, 0); s.r[1] = 0x02020202u + (uint32_t) pass; s.r[2] = Z + 0x60; s.r[14] = X9;
        blk_test_set(A, 0, &s); blk_test_set(B, 0, &s);
        i0 = lit_inval(0);
        for (int i = 0; i < 7; i++) ca += blk_test_step(A, 0);
        for (int i = 0; i < 8; i++) { blk_test_get(B, 0, &r); if (r.r[15] == X9) break; cb += blk_test_step(B, 0); }
        blk_test_get(A, 0, &a); blk_test_get(B, 0, &r);
        CHECK_EQ_U32(a.r[0], 0x02020202u + (uint32_t) pass); CHECK_EQ_U32(r.r[0], a.r[0]);
        CHECK_EQ_U32(r.r[15], X9); CHECK_EQ_U32(cb, ca);
        CHECK(lit_inval(0) > i0);
        printf("  literal, %s: %-28s r0=%08x cycles %u/%u invalidated %u\n", lit_who, "block rewrites its literal",
               (unsigned) r.r[0], ca, cb, (unsigned) (lit_inval(0) - i0));
        uint32_t junk[3 * 64];
        blk_test_stores(A, junk, 64); blk_test_stores(B, junk, 64);
        nds_jit_max_recs = 1; nds_jit_link = 0; nds_jit_lookaside = 0;
        (void) jit;
    }
    /* the DTCM moved over the literal's page and not over the code's (the code ends a page, its literal starts the
     * next): the block's code maps as before, its literal does not. The load must read the DTCM, as NooDS does */
    {
        uint32_t base = 0, rl = 0, wl = 0, M = 0x02344000u, x = M + 0xFF0, lit = M + 0x1004;
        blk_test_tlb_window(B, &base, &rl, &wl);
        lit_begin(0, x, lit, 0x4D41494Eu);                  /* "MAIN" */
        i0 = lit_inval(0);
        wr(Y9, 4, 0xEE090F11u); wr(Y9 + 4, 4, NOPW); wr(Y9 + 8, 4, NOPW);   /* mcr p15, 0, r0, c9, c1, 0 */
        base_state(&s, Y9, 0); s.r[0] = (M + 0x1000) | 0x0Au; CHECK(run(0, &s, 1, &r));
        wr(lit, 4, 0x4454434Du);                            /* "DTCM": the bus write lands in the DTCM now */
        base_state(&s, x, 0); s.r[0] = 0xDEAD; CHECK(run(0, &s, 1, &r));
        CHECK_EQ_U32(r.r[0], 0x4454434Du);
        printf("  literal, %s: %-28s r0=%08x (dtcm was at %08x) invalidated %u\n", lit_who, "dtcm moved over the literal",
               (unsigned) r.r[0], (unsigned) base, (unsigned) (lit_inval(0) - i0));
        base_state(&s, Y9, 0); s.r[0] = base | 0x0Au; CHECK(run(0, &s, 1, &r));
        base_state(&s, x, 0); s.r[0] = 0xDEAD; CHECK(run(0, &s, 1, &r));
        CHECK_EQ_U32(r.r[0], 0x4D41494Eu);
    }
}
#endif

#ifdef CI_JIT
/* The conditional backward B first calls the dispatcher, then links to its target,
 * then becomes a call again when a hot-zone count unlinks it. BX LR ends both paths. */
static void backward_exit(void)
{
    const uint32_t from = Y9 + 0x200, to = X9 + 0x200, done = SRC + 0x200;
    wr(from, 4, 0xE3500000u);                                    /* cmp r0, #0 */
    wr(from + 4, 4, 0x1A000000u | (((to - (from + 12)) >> 2) & 0xFFFFFFu)); /* bne to */
    wr(from + 8, 4, 0xE3A02007u);                                /* mov r2, #7 */
    wr(from + 12, 4, 0xE12FFF1Eu);                               /* bx lr */
    wr(to, 4, 0xE3A02003u);                                      /* mov r2, #3 */
    wr(to + 4, 4, 0xE12FFF1Eu);
    nds_jit_max_recs = 0;
    nds_jit_link = 1;
    /* Cold miss, link, linked fallthrough, heat unlink, relink, target rewrite. */
    const int taken[] = { 0, 1, 0, 1, 1, 1 };
    for (unsigned pass = 0; pass < sizeof taken / sizeof taken[0]; pass++) {
        int take = taken[pass];
        if (pass == 3) blk_test_jit_heat(B, 0, 1, 0);
        if (pass == 5) wr(to, 4, 0xE3A02005u);                   /* the linked target is rewritten */
        blk_test_cpu_t s, a, b;
        base_state(&s, from, 0);
        s.r[0] = (uint32_t) take;
        s.r[14] = done;
        blk_test_set(A, 0, &s);
        blk_test_set(B, 0, &s);
        uint32_t ca = 0, cb = 0;
        for (int i = 0; i < 4; i++) ca += blk_test_step(A, 0);
        for (int i = 0; i < 4; i++) {
            cb += blk_test_step(B, 0);
            blk_test_get(B, 0, &b);
            if (b.r[15] == done) break;
        }
        blk_test_get(A, 0, &a);
        CHECK_EQ_U32(b.r[15], done);
        CHECK_EQ_U32(b.r[2], take ? (pass == 5 ? 5u : 3u) : 7u);
        CHECK(!memcmp(a.r, b.r, sizeof a.r) && a.cpsr == b.cpsr && !memcmp(a.pipe, b.pipe, sizeof a.pipe));
        CHECK_EQ_U32(cb, ca);

        if (pass <= 4) {
            uint32_t code[64], n = blk_test_jit_code(B, 0, from, code, 64);
            /* BLNE when cold or unlinked, BNE once linked. Skip the four entry words. */
            uint32_t branch = pass == 0 || pass == 3 ? 0x1Bu : 0x1Au;
            uint32_t i = 4;
            while (i < n && (code[i] >> 24) != branch) i++;
            CHECK(i < n);
            if (pass == 1) {
                n = blk_test_jit_code(B, 0, to, code, 64);
                /* The BX stub reads its kind word after its call. That word ends this block. */
                CHECK(n >= 6 && (code[n - 2] >> 24) == 0xEB && (code[n - 1] & ~0x3FFu) == 0);   /* (0x200: JI_FUSED) */
            }
        }
        if (pass == 3) blk_test_jit_heat(B, 0, 0, 0);
    }
    nds_jit_max_recs = 1;
    nds_jit_link = 0;
}
#endif

#ifdef CI_JIT
/* dec06 jitfmt (nds_jit_fmt, src/core/jit/jit.h JF_*): one loop under each mask, its blocks compiled afresh, cold and
 * then linked, with the budget never used up and with it used up at every check point (jit_test_dl 1: each step ends at
 * the first check point, through the checked entry's hit from a linked direct exit, from a fused probe or from its
 * miss path). Registers, flags, pipeline and cycles against NooDS. The returns are BX LR (after a CMP whose flags the
 * caller's ADDEQ reads), LDR PC and LDM PC; the loop has a forward and a backward BNE. The code's shape: JF_ICHK, the
 * BX LR's probe is a fused one (JI_FUSED in its kind word); JF_FWD, the forward BNE's SUBNE r12 is in line. */
static uint32_t fmt_count(uint32_t pc, int fused)
{
    uint32_t code[96], n = blk_test_jit_code(B, 0, pc, code, 96), k = 0;
    for (uint32_t i = 0; i + 1 < n; i++)
        k += fused ? (code[i] >> 24) == 0xEB && (code[i + 1] & ~0x3FFu) == 0 && (code[i + 1] & 0x200u)
                   : (code[i] & 0xFFFFF000u) == 0x124CC000u && ((code[i + 1] >> 24) == 0x1Bu || (code[i + 1] >> 24) == 0x1Au);
    return k;
}
/* jit-dense2: the target of the block's last bl (the probe's call; its P from blk_test_jit_head, which leaves at the
 * checked entry with the budget used up): with JF_NOKIND there is no kind word to tell a fused probe */
static uint32_t fmt_probe(uint32_t pc)
{
    uint32_t code[96], o[9] = { 0 }, n = blk_test_jit_code(B, 0, pc, code, 96), t = 0;
    if (blk_test_jit_head(B, 0, pc, -1, 0, o) != 1) return 0;
    for (uint32_t i = 0; i < n; i++)
        if ((code[i] >> 24) == 0xEBu) t = o[3] + 4u * i + 8u + (uint32_t) ((int32_t) (code[i] << 8) >> 6);
    return t;
}
/* ALU and memory records can forward an unpinned result in r0 until
 * a clobber. Check the conditional kill, source aliases, register shifts
 * and the shape of a single block against the interpreter. */
static void memreg_cases(void)
{
    const uint32_t pc = 0x0231C000u, done = pc + 0x100;
    static const uint32_t prog[] = {
        0xE590C000u, 0xE08C200Cu, 0xE08CC002u,   /* ldr ip,[r0]; add r2,ip,ip; add ip,ip,r2 */
        0xE0813C11u, 0xE3510000u, 0x11A0C004u,   /* add r3,r1,r1,lsl ip; cmp r1,#0; movne ip,r4 */
        0xE1A0500Cu, 0xE2808004u, 0xE4986004u,   /* mov r5,ip; add r8,r0,#4; ldr r6,[r8],#4 */
        0xE0867006u, 0xE1A09007u, 0xE12FFF1Eu    /* add r7,r6,r6; mov r9,r7; bx lr */
    };
    int saved = nds_jit_memreg;
    uint32_t limit = nds_jit_max_recs;
    nds_jit_max_recs = 0;
    for (unsigned i = 0; i < sizeof prog / sizeof *prog; i++) wr(pc + 4 * i, 4, prog[i]);
    wr(done, 4, 0xEAFFFFFEu);
    wr(SRC, 4, 3);
    wr(SRC + 4, 4, 0xA5508501u);
    uint32_t old_words = 0;
    for (int mask = 0; mask <= 63; mask += 63) {
        nds_jit_memreg = mask;
        blk_test_jit_flush(B, 0);
        for (int t = 0; t < 2; t++) {
            blk_test_cpu_t s, a, b;
            base_state(&s, pc, 0);
            s.r[0] = SRC; s.r[1] = (uint32_t) t; s.r[4] = 73; s.r[14] = done;
            blk_test_set(A, 0, &s);
            blk_test_set(B, 0, &s);
            uint32_t ca = 0, cb = 0;
            for (int i = 0; i < 32; i++) { blk_test_get(A, 0, &a); if (a.r[15] == done) break; ca += blk_test_step(A, 0); }
            for (int i = 0; i < 32; i++) { blk_test_get(B, 0, &b); if (b.r[15] == done) break; cb += blk_test_step(B, 0); }
            CHECK_EQ_U32(a.r[15], done);
            CHECK_EQ_U32(b.r[5], t ? 73u : 9u);
            CHECK(!memcmp(a.r, b.r, sizeof a.r) && a.cpsr == b.cpsr && !memcmp(a.pipe, b.pipe, sizeof a.pipe));
            CHECK_EQ_U32(cb, ca);
            uint32_t code[96], n = blk_test_jit_code(B, 0, pc, code, 96);
            CHECK(n > 0 && n < 96);
            if (mask) CHECK(n + 7 <= old_words);
            else old_words = n;
        }
    }
    nds_jit_memreg = saved;
    nds_jit_max_recs = limit;
}

static void fmt_cases(void)
{
    const uint32_t F = 0x02314000u, done = F + 0x100;
    static const uint32_t prog[] = {
        0xE3A01006u, 0xE3A00000u, 0xE1A0500Eu,   /* 00 mov r1, #6; mov r0, #0; mov r5, lr */
        0xEB00000Bu,                             /* 0C bl 0x40 */
        0x02800A01u,                             /* 10 addeq r0, r0, #0x1000 (the flags of 0x40's cmp) */
        0xEB000011u, 0xEB000018u,                /* 14 bl 0x60; bl 0x80 */
        0xE3110001u, 0x1A000001u,                /* 1C tst r1, #1; bne 0x2C (forward) */
        0xE2800C01u, 0xE2800010u,                /* 24 add r0, r0, #0x100; add r0, r0, #0x10 */
        0xE2511001u, 0x1AFFFFF5u,                /* 2C subs r1, r1, #1; bne 0x0C (backward) */
        0xE12FFF15u,                             /* 34 bx r5 */
    };
    static const uint32_t subs[3][3] = {
        { 0xE3510003u, 0xE12FFF1Eu, 0xE1A00000u },   /* 40 cmp r1, #3; bx lr */
        { 0xE52DE004u, 0xE2800002u, 0xE49DF004u },   /* 60 str lr, [sp, #-4]!; add r0, r0, #2; ldr pc, [sp], #4 */
        { 0xE92D4010u, 0xE2800004u, 0xE8BD8010u },   /* 80 stmdb sp!, {r4, lr}; add r0, r0, #4; ldmia sp!, {r4, pc} */
    };
    for (uint32_t i = 0; i < sizeof prog / 4; i++) wr(F + 4 * i, 4, prog[i]);
    for (uint32_t k = 0; k < 3; k++)
        for (uint32_t i = 0; i < 3; i++) wr(F + 0x40 + 0x20 * k + 4 * i, 4, subs[k][i]);
    wr(done, 4, 0xEAFFFFFEu);
    /* (the harness's event head is at time 1, which ends every step at its first check point: the events due in the
     * next 20,000 cycles run on both cores first, so jit_test_dl alone sets the budget) */
    for (int k = 0; k < 40; k++) { blk_test_advance(A, 500); blk_test_advance(B, 500); }
    uint32_t g, head = blk_test_next_event(B, &g);
    CHECK(head > 10000u);
    nds_jit_max_recs = 0; nds_jit_link = 1; nds_jit_lookaside = 1;
    int saved = nds_jit_fmt;
    uint32_t probe[JF_ALL + 1];
    for (int fmt = 0; fmt <= JF_ALL; fmt++) {
        nds_jit_fmt = fmt;
        blk_test_jit_flush(B, 0);
        uint32_t steps[4] = { 0 };
        for (int pass = 0; pass < 4; pass++) {   /* cold, linked; then both with the budget used up at once */
            jit_test_dl = pass < 2 ? 0x40000000u : 1u;
            blk_test_cpu_t s, a, b;
            base_state(&s, F, 0);
            s.r[14] = done; s.r[13] = SRC + 0x400; s.cpsr |= 0x20000000u;   /* (C set: no record may lose it) */
            blk_test_set(A, 0, &s);
            blk_test_set(B, 0, &s);
            uint32_t ca = 0, cb = 0;
            for (int i = 0; i < 400; i++) { blk_test_get(A, 0, &a); if (a.r[15] == done) break; ca += blk_test_step(A, 0); }
            for (int i = 0; i < 400; i++) { blk_test_get(B, 0, &b); if (b.r[15] == done) break; cb += blk_test_step(B, 0); steps[pass]++; }
            blk_test_get(A, 0, &a); blk_test_get(B, 0, &b);
            CHECK_EQ_U32(a.r[15], done); CHECK_EQ_U32(b.r[15], done);
            CHECK_EQ_U32(b.r[0], 0x1354u);
            CHECK(!memcmp(a.r, b.r, sizeof a.r) && a.cpsr == b.cpsr && !memcmp(a.pipe, b.pipe, sizeof a.pipe));
            CHECK_EQ_U32(cb, ca);
            uint32_t junk[3 * 64];
            blk_test_stores(A, junk, 64); blk_test_stores(B, junk, 64);
        }
        CHECK(steps[1] < 8 && steps[3] >= 42);   /* (linked: on through the check points; used up: a step each) */
        /* the BX LR's probe; the block from 0x1C runs on past the forward BNE to the backward one, in line in any case */
        /* (jit-dense2: with JF_NOKIND no kind word marks the fused probe: its call's target is the one of the same mask
         * without JF_NOKIND, and of the two kinds of probe each mask pair agrees) */
        CHECK_EQ_U32(fmt_count(F + 0x40, 1), (fmt & JF_ICHK) && !(fmt & JF_NOKIND) ? 1u : 0u);
        probe[fmt] = fmt_probe(F + 0x40);
        CHECK(probe[fmt] != 0);
        if (fmt & JF_NOKIND) CHECK_EQ_U32(probe[fmt], probe[fmt & ~JF_NOKIND]);
        if (fmt & JF_ICHK) CHECK(probe[fmt] != probe[fmt & ~JF_ICHK]);
        CHECK_EQ_U32(fmt_count(F + 0x1C, 0), (fmt & JF_FWD) ? 2u : 1u);
        printf("  jitfmt=%d: equal, steps %u/%u/%u/%u (event head %u), fused probes in the bx lr block %u, in-line exits %u\n",
               fmt, steps[0], steps[1], steps[2], steps[3], head, fmt_count(F + 0x40, 1), fmt_count(F + 0x1C, 0));
    }
    nds_jit_fmt = saved; jit_test_dl = 0x40000000u;
    nds_jit_max_recs = 1; nds_jit_link = 0; nds_jit_lookaside = 0;
}

/* jit-dense (JF_SPBLK, JF_BLPFX): an ARM loop that calls a Thumb routine (BLX imm) which pushes {r4, r6, r7, lr},
 * calls Thumb (a BL pair) and ARM (a BLX pair) and pops {r4, r6, r7, pc}; the ARM routine pushes and pops {r4-r6, lr}
 * with its return through the LDM's pc (to Thumb). Under every mask, cold, linked and with the budget used up at every
 * check point, whole blocks and one record a block (each BL prefix then ends its block: its suffix reads lr, so the prefix
 * must keep its constant): registers, flags, pipeline, cycles and the stack's words against NooDS. The shape (whole
 * blocks): with JF_SPBLK
 * no push or pop reads the guest r13 in line (ldr r0, [r11, #52]) and each passes 4 * its count in r1; with JF_BLPFX
 * no lr constant for a prefix (the Thumb block's mov r10 words: the suffixes' two, not four). */
static uint32_t dense_count(uint32_t pc_t, uint32_t mask, uint32_t val)
{
    uint32_t code[128], n = blk_test_jit_code(B, 0, pc_t, code, 128), k = 0;
    for (uint32_t i = 2; i < n; i++) k += (code[i] & mask) == val;
    return k;
}
static void dense_cases(void)
{
    const uint32_t G = 0x02318000u, done = G + 0x100;
    static const uint32_t arm[] = {
        0xE3A01003u, 0xE3A00000u, 0xE1A0500Eu,   /* 00 mov r1, #3; mov r0, #0; mov r5, lr */
        0xFA00000Bu,                             /* 0C blx 0x40 (Thumb) */
        0xE2511001u, 0x1AFFFFFCu,                /* 10 subs r1, r1, #1; bne 0x0C */
        0xE12FFF15u,                             /* 18 bx r5 */
    };
    static const uint16_t thumb[] = {
        0xB5D0u, 0x2401u, 0x2605u, 0x2707u,      /* 40 push {r4, r6, r7, lr}; movs r4, #1; movs r6, #5; movs r7, #7 */
        0xF000u, 0xF808u,                        /* 48 bl 0x5C */
        0x1900u,                                 /* 4C adds r0, r0, r4 */
        0xF000u, 0xE818u,                        /* 4E blx 0x80 (ARM) */
        0x19C0u,                                 /* 52 adds r0, r0, r7 */
        0xBDD0u,                                 /* 54 pop {r4, r6, r7, pc} */
        0x46C0u, 0x46C0u, 0x46C0u,               /* 56 nop (mov r8, r8) */
        0x3002u, 0x4770u,                        /* 5C adds r0, #2; bx lr */
    };
    static const uint32_t sub[] = { 0xE92D4070u, 0xE2800010u, 0xE0800006u, 0xE8BD8070u };
        /* 80 stmdb sp!, {r4-r6, lr}; add r0, r0, #0x10; add r0, r0, r6; ldmia sp!, {r4-r6, pc} */
    for (uint32_t i = 0; i < sizeof arm / 4; i++) wr(G + 4 * i, 4, arm[i]);
    for (uint32_t i = 0; i < sizeof thumb / 2; i++) wr(G + 0x40 + 2 * i, 2, thumb[i]);
    for (uint32_t i = 0; i < sizeof sub / 4; i++) wr(G + 0x80 + 4 * i, 4, sub[i]);
    wr(done, 4, 0xEAFFFFFEu);
    for (int k = 0; k < 40; k++) { blk_test_advance(A, 500); blk_test_advance(B, 500); }
    nds_jit_link = 1; nds_jit_lookaside = 1;
    int saved = nds_jit_fmt;
    for (int cut = 0; cut < 2; cut++)   /* whole blocks; then one record each (a prefix's block ends before its suffix) */
    for (int fmt = 0; fmt <= JF_ALL; fmt++) {
        nds_jit_fmt = fmt;
        nds_jit_max_recs = (uint32_t) cut;
        blk_test_jit_flush(B, 0);
        uint32_t steps[4] = { 0 };
        for (int pass = 0; pass < 4; pass++) {   /* cold, linked; then both with the budget used up at once */
            jit_test_dl = pass < 2 ? 0x40000000u : 1u;
            blk_test_cpu_t s, a, b;
            base_state(&s, G, 0);
            s.r[14] = done; s.r[13] = SRC + 0x600; s.r[6] = 0x66u; s.cpsr |= 0x20000000u;
            blk_test_set(A, 0, &s);
            blk_test_set(B, 0, &s);
            uint32_t ca = 0, cb = 0;
            for (int i = 0; i < 400; i++) { blk_test_get(A, 0, &a); if (a.r[15] == done) break; ca += blk_test_step(A, 0); }
            for (int i = 0; i < 400; i++) { blk_test_get(B, 0, &b); if (b.r[15] == done) break; cb += blk_test_step(B, 0); steps[pass]++; }
            blk_test_get(A, 0, &a); blk_test_get(B, 0, &b);
            CHECK_EQ_U32(a.r[15], done); CHECK_EQ_U32(b.r[15], done);
            CHECK_EQ_U32(b.r[0], 3u * (2u + 1u + 0x10u + 5u + 7u));
            CHECK_EQ_U32(b.r[13], SRC + 0x600); CHECK_EQ_U32(b.r[6], 0x66u);
            CHECK(!memcmp(a.r, b.r, sizeof a.r) && a.cpsr == b.cpsr && !memcmp(a.pipe, b.pipe, sizeof a.pipe));
            CHECK_EQ_U32(cb, ca);
            for (uint32_t o = 0x5E0; o < 0x600; o += 4)   /* the pushed words below the stack's top */
                CHECK_EQ_U32(blk_test_read(B, 0, SRC + o, 4), blk_test_read(A, 0, SRC + o, 4));
            uint32_t junk[3 * 64];
            blk_test_stores(A, junk, 64); blk_test_stores(B, junk, 64);
        }
        if (cut) { printf("  jitfmt=%d, one record a block: equal, steps %u/%u/%u/%u\n", fmt, steps[0], steps[1], steps[2], steps[3]); continue; }
        CHECK(steps[3] > steps[1]);
        /* (blocks: Thumb 0x40 push .. the BL pair, 0x4C .. the BLX pair, 0x52 .. the pop; ARM 0x80 push .. pop) */
        uint32_t sp_ld = 0, sp_r1 = 0, lr_k = 0, kw = 0;
        static const uint32_t at[4] = { 0x41, 0x4D, 0x53, 0x80 };
        for (int k = 0; k < 4; k++) {
            sp_ld += dense_count(G + at[k], 0xFFFFFFFFu, 0xE59B0034u);   /* ldr r0, [r11, #52] */
            sp_r1 += dense_count(G + at[k], 0xFFFFFFFFu, 0xE3A01010u);   /* mov r1, #16 */
            lr_k += k < 2 ? dense_count(G + at[k], 0xFFFFF000u, 0xE3A0A000u) : 0;   /* mov r10, #imm */
            uint32_t code[128], n = blk_test_jit_code(B, 0, G + at[k], code, 128);   /* jit-dense2: kind words */
            for (uint32_t i = 2; i < n; i++) kw += (code[i - 1] >> 24) == 0xEBu && code[i] < 0x400u;
        }
        CHECK_EQ_U32(sp_ld, (fmt & JF_SPBLK) ? 0u : 4u);
        CHECK_EQ_U32(sp_r1, (fmt & JF_SPBLK) ? 4u : 0u);
        CHECK_EQ_U32(lr_k, (fmt & JF_BLPFX) ? 2u : 4u);
        CHECK_EQ_U32(kw, (fmt & JF_NOKIND) ? 0u : 2u);   /* (the Thumb POP PC and the ARM LDM PC) */
        printf("  jitfmt=%d: equal, steps %u/%u/%u/%u, in-line r13 reads %u, mov r1 #16 %u, mov r10 #imm %u, kind words %u\n",
               fmt, steps[0], steps[1], steps[2], steps[3], sp_ld, sp_r1, lr_k, kw);
    }
    nds_jit_fmt = saved; jit_test_dl = 0x40000000u;
    nds_jit_max_recs = 1; nds_jit_link = 0; nds_jit_lookaside = 0;
}

/* jit-dense2 (JF_NOKIND): a lookaside miss takes its class from the probe (jit_stubs.S stub_ind_miss: jit_hflags) and
 * its pc and T by JI_BX's rule, not from a kind word after the call. One record a block, cold (the arena flushed), the
 * budget used up at once (jit_test_dl 1), one step from each indirect branch: the state after it against NooDS (pc, T,
 * registers, pipeline) and whether the slice ended there (jit_test_hit): it does, every one being a check point in
 * slice mode (interp.c interp_slice_op: ARM BX, LDR PC (JI_LOAD9), MOV PC (JI_KEEP), Thumb POP PC, MOV PC (JI_KEEP), BLX
 * reg), also for target 0, an empty entry's key (stub_ind_empty: a check point); with the budget left it never does
 * (a fused probe then enters the empty entry's code + 4, stub_ind_miss: JI_NOCHECK). Every mask; the shape: a word
 * below 0x400 after a bl (the kind word) without JF_NOKIND, none with it. */
static void kind_cases(void)
{
    const uint32_t H = 0x02319000u, TT = H + 0x100, TA = H + 0x200, M = SRC + 0x700;
    static const struct { uint32_t word; int thumb; uint32_t r1, mem, hit; const char *name; } k[] = {
        { 0xE12FFF11u, 0, H + 0x101, 0, 1, "arm bx r1 (to thumb)" },
        { 0xE592F000u, 0, 0, H + 0x101, 1, "arm ldr pc, [r2] (load9)" },
        { 0xE1A0F001u, 0, H + 0x201, 0, 1, "arm mov pc, r1 (keep, odd)" },
        { 0xBD00u, 1, 0, H + 0x200, 1, "thumb pop {pc} (to arm)" },
        { 0x468Fu, 1, H + 0x101, 0, 1, "thumb mov pc, r1 (keep)" },
        { 0x4788u, 1, H + 0x200, 0, 1, "thumb blx r1 (to arm)" },
        { 0xE12FFF11u, 0, 0, 0, 1, "arm bx r1 (empty entry)" },
        { 0x4788u, 1, 0, 0, 1, "thumb blx r1 (empty entry)" },
    };
    wr(TT, 2, 0x2005u); wr(TT + 2, 2, 0xE7FEu);                  /* movs r0, #5; b . */
    wr(TA, 4, MOV0(6)); wr(TA + 4, 4, 0xEAFFFFFEu);               /* mov r0, #6; b . */
    for (int q = 0; q < 40; q++) { blk_test_advance(A, 500); blk_test_advance(B, 500); }
    nds_jit_max_recs = 1; nds_jit_link = 1; nds_jit_lookaside = 1;
    int saved = nds_jit_fmt;
    uint32_t bad = 0, kinds[2] = { 0, 0 };
    for (int fmt = 0; fmt <= JF_ALL; fmt++) {
        nds_jit_fmt = fmt;
        for (uint32_t c = 0; c < sizeof k / sizeof k[0]; c++)
            for (int left = 0; left < 2; left++) {   /* the budget used up, then left */
                if (k[c].thumb) { wr(H, 2, k[c].word); wr(H + 2, 2, 0x46C0u); wr(H + 4, 2, 0x46C0u); }
                else { wr(H, 4, k[c].word); wr(H + 4, 4, 0xE1A00000u); wr(H + 8, 4, 0xE1A00000u); }
                wr(M, 4, k[c].mem);
                blk_test_jit_flush(B, 0);
                jit_test_dl = left ? 0x40000000u : 1u;
                blk_test_cpu_t s, r;
                base_state(&s, H, k[c].thumb);
                s.r[1] = k[c].r1; s.r[2] = M; s.r[13] = M;
                jit_test_hit = 2;
                int same = run(0, &s, 1, &r);
                uint32_t want = left ? 0u : k[c].hit;
                CHECK(same); CHECK_EQ_U32(jit_test_hit, want);
                bad += !same || jit_test_hit != want;
                if (!left) {
                    uint32_t code[32], n = blk_test_jit_code(B, 0, H | (uint32_t) k[c].thumb, code, 32), kw = 0;
                    for (uint32_t i = 1; i < n; i++) kw += (code[i - 1] >> 24) == 0xEBu && code[i] < 0x400u;
                    CHECK_EQ_U32(kw, (fmt & JF_NOKIND) ? 0u : 1u);
                    kinds[(fmt & JF_NOKIND) != 0] += kw;
                    if (fmt == JF_ALL || fmt == (JF_ALL & ~JF_NOKIND))
                        printf("  jitfmt=%d %-28s pc %08x T %u, slice ended %u, kind words %u\n", fmt, k[c].name,
                               r.r[15], (r.cpsr >> 5) & 1u, jit_test_hit, kw);
                }
            }
    }
    CHECK_EQ_U32(bad, 0);
    printf("  kind cases: %u masks x %u branches x 2 budgets, %u differ; kind words without / with JF_NOKIND %u / %u\n",
           (unsigned) JF_ALL + 1u, (unsigned) (sizeof k / sizeof k[0]), bad, kinds[0], kinds[1]);
    nds_jit_fmt = saved; jit_test_dl = 0x40000000u;
    nds_jit_max_recs = 1; nds_jit_link = 0; nds_jit_lookaside = 0;
}
#endif

#ifdef CI_JIT
/* integ/r1 (review of the boot-heat + block-head merge): a heat count's start over two-word-head blocks with a forward
 * in place. jit_heat_start (jit.c) kills the zone's live blocks, then decodes the word at P + JB_CHECKED of every
 * arena copy that is not live and takes only a `b` (0x0A) for a forward into the zone; with the two-word head a live
 * block's P + 4 is `bl stub_hit` and a killed one's `bl stub_inval_c` (both 0x0B). A loop X -> Y -> X whose two blocks
 * a count promoted (their arena copies killed: bl stub_inval_*) runs linked in the zone; Y is rewritten (its zone copy
 * Y1 killed), X's linked exit enters Y1's head, the dispatcher compiles Y again into the zone (Y2: a promoted key) and
 * forwards Y1 to it (P + 4 and P + 8 become `b`). At the next count's start Y2 is killed like every live zone block,
 * so Y1's forward leads to Y2's `bl stub_inval_c` / `bl stub_inval_u` (Y1 is a zone copy: the arena loop does not
 * re-kill it, and nothing links to it once every link is undone). Every run against NooDS (registers, flags,
 * pipeline, cycles), before and after both counts. The arena-copy-forwarded-into-the-zone case the loop re-kills is
 * not constructed here (no path in this harness enters a promoted block's killed arena copy). */
static int zf_loop(uint32_t G, uint32_t n)
{
    blk_test_cpu_t s, a, b;
    base_state(&s, G, 0);
    s.r[2] = n;
    blk_test_set(A, 0, &s);
    blk_test_set(B, 0, &s);
    uint32_t ca = 0, cb = 0;
    for (int i = 0; i < 4000; i++) { blk_test_get(A, 0, &a); if (a.r[15] == G + 0x100) break; ca += blk_test_step(A, 0); }
    for (int i = 0; i < 4000; i++) { blk_test_get(B, 0, &b); if (b.r[15] == G + 0x100) break; cb += blk_test_step(B, 0); }
    blk_test_get(A, 0, &a); blk_test_get(B, 0, &b);
    uint32_t junk[3 * 64];
    blk_test_stores(A, junk, 64); blk_test_stores(B, junk, 64);
    return a.r[15] == G + 0x100 && b.r[15] == G + 0x100 && !memcmp(a.r, b.r, sizeof a.r) && a.cpsr == b.cpsr &&
           !memcmp(a.pipe, b.pipe, sizeof a.pipe) && ca == cb;
}
static uint32_t zf_target(uint32_t at, uint32_t w) { return at + 8u + (uint32_t) ((int32_t) (w << 8) >> 6); }
static void zone_forward_rekill(void)
{
    const uint32_t G = 0x02317000u, X = G, Y = G + 0x20;
    wr(X, 4, 0xE2800001u); wr(X + 4, 4, 0xEA000005u);                         /* add r0, r0, #1; b Y */
    wr(Y, 4, 0xE2811001u); wr(Y + 4, 4, 0xE2522001u);                         /* add r1, r1, #1; subs r2, r2, #1 */
    wr(Y + 8, 4, 0x1AFFFFF4u); wr(Y + 12, 4, 0xEA000033u);                    /* bne X; b G + 0x100 */
    wr(G + 0x100, 4, 0xEAFFFFFEu);
    for (int k = 0; k < 40; k++) { blk_test_advance(A, 500); blk_test_advance(B, 500); }
    nds_jit_max_recs = 0; nds_jit_link = 1; nds_jit_lookaside = 1;
    jit_test_dl = 0x40000000u;
    blk_test_jit_flush(B, 0);
    uint32_t bad = 0, p0 = 0, p1 = 0, o[9] = { 0 }, f0 = 0, f1 = 0, f2 = 0;
    bad += !zf_loop(G, 20);                                     /* compiled, linked */
    blk_test_jit_heat(B, 0, -1, &p0);
    blk_test_jit_heat(B, 0, 1, 0);
    bad += !zf_loop(G, 20);                                     /* counted */
    blk_test_jit_heat(B, 0, 0, &p1);
    CHECK(p1 - p0 >= 2);
    bad += !zf_loop(G, 20);                                     /* the zone copies, linked */
    CHECK_EQ_U32((uint32_t) blk_test_jit_head(B, 0, Y, -1, 0, o), 1);  /* (budget used up: leaves at the checked entry) */
    uint32_t y1 = o[3];
    CHECK_EQ_U32(o[4], 1);                                      /* Y1 in the zone */
    blk_test_jit_word(B, 0, y1, &f0);
    CHECK_EQ_U32(blk_test_jit_word(B, 0, y1 + 4, 0) >> 24, 0xEBu);   /* live: bl stub_hit */
    wr(Y, 4, 0xE2811002u);                                      /* add r1, r1, #2: Y1 killed */
    bad += !zf_loop(G, 20);                                     /* X's linked exit enters Y1: forwarded */
    CHECK_EQ_U32((uint32_t) blk_test_jit_head(B, 0, Y, -1, 0, o), 1);
    uint32_t y2 = o[3], w4 = blk_test_jit_word(B, 0, y1 + 4, &f1), w8 = blk_test_jit_word(B, 0, y1 + 8, 0);
    CHECK_EQ_U32(o[4], 1);                                      /* Y2 in the zone too (a promoted key) */
    CHECK(y2 != y1);
    CHECK(f1 > f0);
    CHECK_EQ_U32(w4 >> 24, 0xEAu); CHECK_EQ_U32(zf_target(y1 + 4, w4), y2 + 4);   /* the forward: b Y2 + 4, b Y2 + 8 */
    CHECK_EQ_U32(w8 >> 24, 0xEAu); CHECK_EQ_U32(zf_target(y1 + 8, w8), y2 + 8);
    uint32_t live4 = blk_test_jit_word(B, 0, y2 + 4, 0);        /* Y2 live: bl stub_hit */
    CHECK_EQ_U32(live4 >> 24, 0xEBu);
    blk_test_jit_heat(B, 0, 1, 0);                              /* the next count's start: the zone emptied */
    uint32_t k4 = blk_test_jit_word(B, 0, y2 + 4, &f2), k8 = blk_test_jit_word(B, 0, y2 + 8, 0);
    CHECK_EQ_U32(k4 >> 24, 0xEBu); CHECK_EQ_U32(k8 >> 24, 0xEBu);   /* Y2 killed: bl stub_inval_c / bl stub_inval_u */
    CHECK(zf_target(y2 + 4, k4) != zf_target(y2 + 4, live4));   /* (no longer stub_hit) */
    CHECK_EQ_U32(f2, f1);                                       /* (the start makes no forward) */
    bad += !zf_loop(G, 20);                                     /* counted again */
    blk_test_jit_heat(B, 0, 0, 0);
    bad += !zf_loop(G, 20);
    CHECK_EQ_U32(bad, 0);
    printf("  zone forward re-kill: Y1 %08x forwarded to Y2 %08x (forwards %u -> %u), head words after the count's "
           "start: Y2's head %08x %08x; %u runs differ\n", y1, y2, f0, f1, k4, k8, bad);
    nds_jit_max_recs = 1; nds_jit_link = 0; nds_jit_lookaside = 0;
}
#endif

#ifdef CI_JIT
/* zone14 (jit.c "lent zone pages"): the ARM7 zone's bytes change owner while blocks of both CPUs run around them. A
 * third JIT core C (4 + 4 zone pages, counts in normal memory: jitheat=..,..,1) and NooDS's core A run a loop X -> Y -> X
 * on each CPU (main RAM: G7 for the ARM7, G9 for the ARM9). The ARM7 counts (its loop's copies in its zone); the
 * sound HLE's wish 1 lends the zone: the ARM7's zone copies are dead (bl stub_inval_*), its zone empty, the ARM9's
 * second segment exactly those bytes, the regions the mover is given unchanged; the ARM9 counts with its own zone's
 * room taken away, so its copies go over the bytes the ARM7's were in; the wish 0 gives them back: the ARM9's copies
 * there are dead; the ARM7 counts again over them. After every step both loops run against NooDS (registers, flags,
 * pipeline, cycles): no block of either CPU runs the other's code. Then: no lending while counts are off (the zone
 * not moved), lending and its return when the pages' state changes under a wish of 1, a wish deferred while a count is
 * on, a flush while lent (the segment stays, emptied). */
static void *C;
static void zl_wr(uint32_t a, uint32_t v) { blk_test_write(A, 0, a, 4, v); blk_test_write(C, 0, a, 4, v); }
static void zl_prog(uint32_t G)
{
    zl_wr(G, 0xE2800001u); zl_wr(G + 4, 0xEA000005u);                         /* add r0, r0, #1; b G + 0x20 */
    zl_wr(G + 0x20, 0xE2811001u); zl_wr(G + 0x24, 0xE2522001u);               /* add r1, r1, #1; subs r2, r2, #1 */
    zl_wr(G + 0x28, 0x1AFFFFF4u); zl_wr(G + 0x2C, 0xEA000033u);               /* bne G; b G + 0x100 */
    zl_wr(G + 0x100, 0xEAFFFFFEu);
}
static int zl_loop(int cpu, uint32_t G, uint32_t n)
{
    blk_test_cpu_t s, a, b;
    base_state(&s, G, 0);
    s.r[2] = n;
    blk_test_set(A, cpu, &s);
    blk_test_set(C, cpu, &s);
    uint32_t ca = 0, cb = 0;
    for (int i = 0; i < 4000; i++) { blk_test_get(A, cpu, &a); if (a.r[15] == G + 0x100) break; ca += blk_test_step(A, cpu); }
    for (int i = 0; i < 4000; i++) { blk_test_get(C, cpu, &b); if (b.r[15] == G + 0x100) break; cb += blk_test_step(C, cpu); }
    blk_test_get(A, cpu, &a); blk_test_get(C, cpu, &b);
    uint32_t junk[3 * 64];
    blk_test_stores(A, junk, 64); blk_test_stores(C, junk, 64);
    return a.r[15] == G + 0x100 && b.r[15] == G + 0x100 && !memcmp(a.r, b.r, sizeof a.r) && a.cpsr == b.cpsr &&
           !memcmp(a.pipe, b.pipe, sizeof a.pipe) && ca == cb;
}
static void zone_lend(void)
{
    const uint32_t G7 = 0x02318000u, G9 = 0x02319000u, Q7 = G7 + 0x20, Q9 = G9 + 0x20;
    uint32_t pages[2] = { nds_jit_zone_pages[0], nds_jit_zone_pages[1] };
    int always = nds_jit_heat_always;
    nds_jit_zone_pages[0] = 4; nds_jit_zone_pages[1] = 4; nds_jit_heat_always = 1;
    C = blk_test_open(1);
    nds_jit_zone_pages[0] = pages[0]; nds_jit_zone_pages[1] = pages[1];
    CHECK(C != 0);
    if (!C) { nds_jit_heat_always = always; return; }
    blk_test_irq_regs(C, 0, 0, 0, 0); blk_test_irq_regs(C, 1, 0, 0, 0);
    for (int k = 0; k < 40; k++) { blk_test_advance(A, 500); blk_test_advance(C, 500); }
    nds_jit_max_recs = 0; nds_jit_link = 1; nds_jit_lookaside = 1;
    jit_test_dl = 0x40000000u;
    zl_prog(G7); zl_prog(G9);
    uint32_t bad = 0, o[9] = { 0 }, L[8] = { 0 }, rg0[8] = { 0 }, rg1[8] = { 0 }, p = 0;
    int nrg = blk_test_jit_regions(C, rg0, 2);
    CHECK(nrg >= 1);
    bad += !zl_loop(1, G7, 20); bad += !zl_loop(0, G9, 20);
    blk_test_jit_heat(C, 1, 1, 0); bad += !zl_loop(1, G7, 20); blk_test_jit_heat(C, 1, 0, &p);
    CHECK(p >= 2);                                              /* the ARM7's loop promoted */
    bad += !zl_loop(1, G7, 20);
    CHECK_EQ_U32((uint32_t) blk_test_jit_head(C, 1, Q7, -1, 0, o), 1);
    uint32_t y7 = o[3];
    CHECK_EQ_U32(o[4], 1);                                      /* Q7 in the ARM7's zone */
    uint32_t live7 = blk_test_jit_word(C, 1, y7 + 4, 0);
    CHECK_EQ_U32(live7 >> 24, 0xEBu);                           /* (bl stub_hit) */
    /* no wish: nothing lent */
    CHECK_EQ_U32((uint32_t) blk_test_jit_lend(C, -1, L), 0);
    CHECK_EQ_U32(L[1] - L[0], 0);
    uint32_t z7lo = L[3], z7hi = L[4];
    CHECK(z7hi > z7lo && y7 >= z7lo && y7 < z7hi);
    CHECK_EQ_U32(z7hi - z7lo, 16384);                           /* (4 pages: the ARM7's stubs are the ARM9's copy) */
    /* the wish 1: lent */
    CHECK_EQ_U32((uint32_t) blk_test_jit_lend(C, 1, L), 1);
    CHECK_EQ_U32(L[0], z7lo); CHECK_EQ_U32(L[1], z7hi);         /* the ARM9's second segment: the ARM7's zone, exactly */
    CHECK_EQ_U32(L[2], 0);
    CHECK_EQ_U32(L[4], L[3]);                                   /* the ARM7's zone empty */
    CHECK_EQ_U32(L[5], z7hi - z7lo);
    CHECK_EQ_U32(L[6], 1); CHECK_EQ_U32(L[7], 0);
    CHECK_EQ_U32((uint32_t) blk_test_jit_regions(C, rg1, 2), (uint32_t) nrg);
    CHECK(!memcmp(rg0, rg1, sizeof rg0));                       /* the mover's regions: the same */
    uint32_t k7 = blk_test_jit_word(C, 0, y7 + 4, 0);           /* (the bytes are the ARM9's now) */
    CHECK_EQ_U32(k7 >> 24, 0xEBu);
    CHECK(zf_target(y7 + 4, k7) != zf_target(y7 + 4, live7));   /* the ARM7's zone copy dead: bl stub_inval_c */
    bad += !zl_loop(1, G7, 20);                                 /* the ARM7 from its arena */
    CHECK_EQ_U32((uint32_t) blk_test_jit_head(C, 1, Q7, -1, 0, o), 1);
    CHECK_EQ_U32(o[4], 0);
    CHECK(o[3] < z7lo || o[3] >= z7hi);
    /* the ARM9 counts, its own zone's room taken away (4 bytes left: jit_test_heat ends no count in an empty zone): its
     * copies go over the ARM7's old ones */
    blk_test_jit_heat(C, 0, 1, 0);
    uint32_t room = blk_test_jit_zone_room(C, 0, 4);
    bad += !zl_loop(0, G9, 20);
    blk_test_jit_heat(C, 0, 0, &p);
    blk_test_jit_zone_room(C, 0, room);
    bad += !zl_loop(0, G9, 20);                                 /* linked, in the lent bytes */
    CHECK_EQ_U32((uint32_t) blk_test_jit_head(C, 0, Q9, -1, 0, o), 1);
    uint32_t y9 = o[3];
    CHECK_EQ_U32(o[4], 2);
    CHECK(y9 >= z7lo && y9 < z7hi);
    blk_test_jit_lend(C, -1, L);
    CHECK(L[2] >= 16);                                          /* (its two blocks) */
    CHECK(z7lo <= y7 && y7 < z7lo + L[2]);                      /* over the ARM7's old copy's bytes */
    uint32_t live9 = blk_test_jit_word(C, 0, y9 + 4, 0);
    CHECK_EQ_U32(live9 >> 24, 0xEBu);
    bad += !zl_loop(1, G7, 20);
    /* the wish 0 (a handoff): back */
    CHECK_EQ_U32((uint32_t) blk_test_jit_lend(C, 0, L), 0);
    CHECK_EQ_U32(L[1] - L[0], 0); CHECK_EQ_U32(L[3], z7lo); CHECK_EQ_U32(L[4], z7hi); CHECK_EQ_U32(L[5], 0); CHECK_EQ_U32(L[7], 1);
    uint32_t k9 = blk_test_jit_word(C, 1, y9 + 4, 0);           /* (the ARM7's bytes again) */
    CHECK_EQ_U32(k9 >> 24, 0xEBu);
    CHECK(zf_target(y9 + 4, k9) != zf_target(y9 + 4, live9));   /* the ARM9's copy there dead */
    bad += !zl_loop(0, G9, 20);
    CHECK_EQ_U32((uint32_t) blk_test_jit_head(C, 0, Q9, -1, 0, o), 1);
    CHECK(o[4] != 2 && (o[3] < z7lo || o[3] >= z7hi));          /* (its own zone or its arena: a promoted key refills) */
    blk_test_jit_heat(C, 1, 1, 0); bad += !zl_loop(1, G7, 20); blk_test_jit_heat(C, 1, 0, 0);
    CHECK_EQ_U32((uint32_t) blk_test_jit_head(C, 1, Q7, -1, 0, o), 1);
    CHECK_EQ_U32(o[4], 1);
    CHECK(o[3] >= z7lo && o[3] < z7hi);                          /* the ARM7's copies over the ARM9's old ones */
    bad += !zl_loop(0, G9, 20); bad += !zl_loop(1, G7, 20);
    bad += !zl_loop(0, G9, 20); bad += !zl_loop(1, G7, 20);
    /* no counts (the zones not moved): a wish of 1 lends nothing; once they are, it lends; when they are not, back */
    nds_jit_heat_always = 0;
    CHECK_EQ_U32((uint32_t) blk_test_jit_lend(C, 1, L), 0);
    nds_jit_heat_always = 1;
    CHECK_EQ_U32((uint32_t) blk_test_jit_lend(C, -1, L), 1);
    bad += !zl_loop(0, G9, 20); bad += !zl_loop(1, G7, 20);
    nds_jit_heat_always = 0;
    CHECK_EQ_U32((uint32_t) blk_test_jit_lend(C, -1, L), 0);
    CHECK_EQ_U32(L[6], 2); CHECK_EQ_U32(L[7], 2);
    bad += !zl_loop(0, G9, 20); bad += !zl_loop(1, G7, 20);
    /* a count on: the change waits for its end */
    nds_jit_heat_always = 1;
    blk_test_jit_heat(C, 1, 1, 0);
    CHECK_EQ_U32((uint32_t) blk_test_jit_lend(C, -1, L), 0);
    bad += !zl_loop(1, G7, 20);
    blk_test_jit_heat(C, 1, 0, 0);
    CHECK_EQ_U32((uint32_t) blk_test_jit_lend(C, -1, L), 1);
    CHECK_EQ_U32(L[6], 3);
    /* a flush while lent: the segment stays, empty, and fills again */
    blk_test_jit_heat(C, 0, 1, 0);
    room = blk_test_jit_zone_room(C, 0, 4);
    bad += !zl_loop(0, G9, 20);
    blk_test_jit_heat(C, 0, 0, 0);
    blk_test_jit_zone_room(C, 0, room);
    blk_test_jit_lend(C, -1, L);
    CHECK(L[2] >= 16);
    blk_test_jit_flush(C, 0);
    bad += !zl_loop(0, G9, 20);
    blk_test_jit_lend(C, -1, L);
    CHECK_EQ_U32(L[1] - L[0], z7hi - z7lo);
    CHECK_EQ_U32((uint32_t) blk_test_jit_head(C, 0, Q9, -1, 0, o), 1);
    CHECK(o[4] == 1 || o[4] == 2);                              /* (refilled from the promoted keys: the lower segment) */
    CHECK(o[4] == 1 || (L[2] >= 16 && o[3] >= z7lo && o[3] < z7hi));
    bad += !zl_loop(0, G9, 20); bad += !zl_loop(1, G7, 20);
    CHECK_EQ_U32((uint32_t) blk_test_jit_lend(C, 0, L), 0);
    bad += !zl_loop(0, G9, 20); bad += !zl_loop(1, G7, 20);
    CHECK_EQ_U32(bad, 0);
    printf("  lent zone: the ARM7's zone %08x-%08x; its copy %08x killed (%08x -> %08x), the ARM9's copy %08x there, killed "
           "at the return (%08x -> %08x); lends %u returns %u; %u runs differ\n", z7lo, z7hi, y7, live7, k7, y9, live9, k9,
           L[6], L[7], bad);
    nds_jit_heat_always = always;
    nds_jit_max_recs = 1; nds_jit_link = 0; nds_jit_lookaside = 0;
    blk_test_jit_summary(C);
    blk_test_close(C);
    C = 0;
}
#endif

void suite_run(void)
{
    CHECK(rom_flat_open(RW) == 0);
    A = blk_test_open(0);
#ifdef CI_JIT
    nds_cpu_slices = 1; nds_cpu_jit = 1; nds_jit_max_recs = 1; nds_jit_link = 0; nds_jit_lookaside = 0;
#endif
    B = blk_test_open(1);
    CHECK(A && B);
    if (!A || !B) return;
    for (int c = 0; c < 2; c++) { blk_test_irq_regs(c ? B : A, 0, 0, 0, 0); blk_test_irq_regs(c ? B : A, 1, 0, 0, 0); }
#ifdef CI_JIT
    backward_exit();
    /* a block that rewrites itself (whole blocks, links and the lookaside on): the str at Y changes the mov four
     * instructions later, past the two words NooDS has already fetched. The JIT leaves the block after the store
     * (its own code is dead) and compiles the rest again; NooDS runs the 7 instructions one by one. Twice: the
     * second time the rewritten word is rewritten again by code that was linked. */
    for (int pass = 0; pass < 2; pass++) {
        uint64_t d0, i0, s0, d1, i1, s1;
        blk_test_cpu_t s, a, r;
        nds_jit_max_recs = 0; nds_jit_link = 1; nds_jit_lookaside = 1;
        if (!pass) {
            wr(Y9, 4, 0xE5821000u); wr(Y9 + 4, 4, 0xE1A00000u); wr(Y9 + 8, 4, 0xE1A00000u); wr(Y9 + 12, 4, 0xE1A00000u);
            wr(Y9 + 16, 4, MOV0(1)); wr(Y9 + 20, 4, 0xE1A00000u); wr(Y9 + 24, 4, 0xE12FFF1Eu);   /* bx lr */
            wr(X9, 4, 0xE1A00000u); wr(X9 + 4, 4, 0xE1A00000u);
        }
        base_state(&s, Y9, 0); s.r[1] = MOV0(13 + pass); s.r[2] = Y9 + 16; s.r[14] = X9;
        blk_test_set(A, 0, &s); blk_test_set(B, 0, &s);
        blk_test_counters(B, 0, &d0, &i0, &s0);
        uint32_t ca = 0, cb = 0;
        for (int i = 0; i < 7; i++) ca += blk_test_step(A, 0);
        for (int i = 0; i < 8; i++) { blk_test_get(B, 0, &r); if (r.r[15] == X9) break; cb += blk_test_step(B, 0); }
        blk_test_get(A, 0, &a); blk_test_get(B, 0, &r);
        blk_test_counters(B, 0, &d1, &i1, &s1);
        CHECK_EQ_U32(a.r[0], 13 + (uint32_t) pass); CHECK_EQ_U32(r.r[0], 13 + (uint32_t) pass);
        CHECK_EQ_U32(r.r[15], X9); CHECK_EQ_U32(a.r[15], X9);
        CHECK_EQ_U32(cb, ca);
        CHECK(i1 > i0); CHECK(d1 > d0);
        printf("  %-26s r0=%u cycles %u/%u invalidated %u re-decoded %u\n", "block rewrites itself", r.r[0], ca, cb,
               (unsigned) (i1 - i0), (unsigned) (d1 - d0));
        uint32_t junk[3 * 64];
        blk_test_stores(A, junk, 64); blk_test_stores(B, junk, 64);
        nds_jit_max_recs = 1; nds_jit_link = 0; nds_jit_lookaside = 0;
    }
#endif
    /* CPU stores (ARM): str, strh, strb, stm, swp */
    sm_case("str", MOV0(1), 0xE5821000u, MOV0(2), 2, 0);                        /* str r1,[r2] */
    sm_case("strh (low half)", MOV0(1), 0xE1C210B0u, MOV0(3) & 0xFFFF, 3, 0);   /* strh r1,[r2] */
    sm_case("strb (imm byte)", MOV0(1), 0xE5C21000u, 4, 4, 0);                  /* strb r1,[r2] */
    sm_case("stmia", MOV0(1), 0xE882000Au, MOV0(5), 5, 0);                      /* stmia r2,{r1,r3} */
    sm_case("swp", MOV0(1), 0xE1020091u, MOV0(6), 6, 0);                        /* swp r0,r1,[r2] */
    sm_case("identical str", MOV0(7), 0xE5821000u, MOV0(7), 7, 1);
    /* Thumb store from Thumb code into ARM code */
    {
        uint64_t d0, i0, s0, d1, i1, s1;
        blk_test_cpu_t s, r;
        wr(X9, 4, MOV0(1)); wr(X9 + 4, 4, 0xE1A00000u);
        wr(Y9, 2, 0x6011u); wr(Y9 + 2, 2, 0x46C0u); wr(Y9 + 4, 2, 0x46C0u);   /* str r1,[r2] */
        base_state(&s, X9, 0); CHECK(run(0, &s, 1, &r));
        blk_test_counters(B, 0, &d0, &i0, &s0);
        base_state(&s, Y9, 1); s.r[1] = MOV0(8); s.r[2] = X9; CHECK(run(0, &s, 1, &r));
        base_state(&s, X9, 0); CHECK(run(0, &s, 1, &r));
        blk_test_counters(B, 0, &d1, &i1, &s1);
        CHECK_EQ_U32(r.r[0], 8); CHECK(i1 > i0);
        printf("  %-26s r0=%u invalidated %u\n", "thumb str", r.r[0], (unsigned) (i1 - i0));
    }
    /* an outside write on the ARM7 bus (the path NooDS's cheats take: memory.write(1, ...), action_replay.cpp) */
    {
        uint64_t d0, i0, s0, d1, i1, s1;
        blk_test_cpu_t s, r;
        wr(X9, 4, MOV0(1));
        base_state(&s, X9, 0); CHECK(run(0, &s, 1, &r));
        blk_test_counters(B, 0, &d0, &i0, &s0);
        blk_test_write(A, 1, X9, 4, MOV0(9)); blk_test_write(B, 1, X9, 4, MOV0(9));
        base_state(&s, X9, 0); CHECK(run(0, &s, 1, &r));
        blk_test_counters(B, 0, &d1, &i1, &s1);
        CHECK_EQ_U32(r.r[0], 9); CHECK(i1 > i0);
        printf("  %-26s r0=%u invalidated %u\n", "arm7-bus write (cheats)", r.r[0], (unsigned) (i1 - i0));
    }
    /* the other CPU: the ARM9 rewrites ARM7 code in main RAM */
    {
        uint64_t d0, i0, s0, d1, i1, s1;
        blk_test_cpu_t s, r;
        uint32_t X7 = 0x02330000u;
        wr(X7, 4, MOV0(1)); wr(X7 + 4, 4, 0xE1A00000u);
        base_state(&s, X7, 0); CHECK(run(1, &s, 1, &r));
        blk_test_counters(B, 1, &d0, &i0, &s0);
        wr(Y9, 4, 0xE5821000u);
        base_state(&s, Y9, 0); s.r[1] = MOV0(10); s.r[2] = X7; CHECK(run(0, &s, 1, &r));
        base_state(&s, X7, 0); CHECK(run(1, &s, 1, &r));
        blk_test_counters(B, 1, &d1, &i1, &s1);
        CHECK_EQ_U32(r.r[0], 10); CHECK(i1 > i0);
        printf("  %-26s r0=%u invalidated %u\n", "arm9 store into arm7 code", r.r[0], (unsigned) (i1 - i0));
    }
    /* HLE BIOS: SWI CpuSet copies the new word over the code (hle_bios.cpp swiCpuSet) */
    {
        blk_test_cpu_t s, r;
        wr(X9, 4, MOV0(1)); wr(SRC, 4, MOV0(11));
        base_state(&s, X9, 0); CHECK(run(0, &s, 1, &r));
        wr(Y9, 4, 0xEF0B0000u);                                  /* swi 0x0B */
        base_state(&s, Y9, 0); s.r[0] = SRC; s.r[1] = X9; s.r[2] = 1u | 1u << 26; CHECK(run(0, &s, 1, &r));
        base_state(&s, X9, 0); CHECK(run(0, &s, 1, &r));
        CHECK_EQ_U32(r.r[0], 11);
        printf("  %-26s r0=%u\n", "hle cpuset", r.r[0]);
    }
    /* DMA: channel 3, one word, immediate start; the transfer task runs it (dma.cpp transfer) */
    {
        blk_test_cpu_t s, r;
        wr(X9, 4, MOV0(1)); wr(SRC, 4, MOV0(12));
        base_state(&s, X9, 0); CHECK(run(0, &s, 1, &r));
        wr(0x040000D4u, 4, SRC); wr(0x040000D8u, 4, X9); wr(0x040000DCu, 4, 0x84000001u);
        blk_test_task(A, 7); blk_test_task(B, 7);                /* DMA9_TRANSFER3 */
        base_state(&s, X9, 0); CHECK(run(0, &s, 1, &r));
        CHECK_EQ_U32(r.r[0], 12);
        printf("  %-26s r0=%u\n", "dma", r.r[0]);
    }
    /* state load brings the old code back */
    {
        blk_test_cpu_t s, r;
        wr(X9, 4, MOV0(13));
        base_state(&s, X9, 0); CHECK(run(0, &s, 1, &r));
        CHECK(blk_test_state_save(A, "build/tests/code_invalidate_a.state") == 0);
        CHECK(blk_test_state_save(B, "build/tests/code_invalidate_b.state") == 0);
        wr(X9, 4, MOV0(14));
        base_state(&s, X9, 0); CHECK(run(0, &s, 1, &r)); CHECK_EQ_U32(r.r[0], 14);
        CHECK(blk_test_state_load(A, "build/tests/code_invalidate_a.state") == 0);
        CHECK(blk_test_state_load(B, "build/tests/code_invalidate_b.state") == 0);
        base_state(&s, X9, 0); CHECK(run(0, &s, 1, &r));
        CHECK_EQ_U32(r.r[0], 13);
        printf("  %-26s r0=%u\n", "state load", r.r[0]);
    }
    /* NooDS's pipeline: a store into the next instruction runs the old word, the one after next too; the third
     * one is fetched after the store (interpreter.cpp:200-214) */
    {
        uint64_t d0, i0, s0, d1, i1, s1;
        blk_test_cpu_t s, r;
        uint32_t P = 0x02311000u;
        wr(P, 4, 0xE8820006u);            /* stmia r2,{r1,r2}: rewrites P+4 and P+8 */
        wr(P + 4, 4, MOV0(1)); wr(P + 8, 4, 0xE2800010u); wr(P + 12, 4, 0xE1A00000u);   /* mov r0,#1; add r0,#16 */
        wr(P + 16, 4, 0xE1A00000u);
        base_state(&s, P, 0); s.r[1] = MOV0(20); s.r[2] = P + 4;
        CHECK(run(0, &s, 0, &r));
        blk_test_counters(B, 0, &d0, &i0, &s0);
        CHECK(run(0, &s, 3, &r));          /* stm, then the two pipelined words */
        blk_test_counters(B, 0, &d1, &i1, &s1);
        CHECK_EQ_U32(r.r[0], 17);          /* old: mov r0,#1; add r0,r0,#16 (not mov r0,#20) */
        CHECK(s1 > s0);
        printf("  %-26s r0=%u snapshots %u\n", "store into the pipeline", r.r[0], (unsigned) (s1 - s0));
    }
#ifdef CI_JIT
    lit_cases("jit");
    {   /* the same on a slice-interpreter core (the rule is the oracle's too; no JIT) */
        void *jitcore = B;
        nds_cpu_jit = 0;
        B = blk_test_open(1);
        nds_cpu_jit = 1;
        CHECK(B != 0);
        if (B) {
            blk_test_irq_regs(B, 0, 0, 0, 0); blk_test_irq_regs(B, 1, 0, 0, 0);
            lit_cases("slice interpreter");
            blk_test_close(B);
        }
        B = jitcore;
    }
    zone_forward_rekill();   /* (runs both cores' events, as fmt_cases) */
    dense_cases();           /* (runs both cores' events, as fmt_cases) */
    kind_cases();            /* (jit-dense2; runs both cores' events, as fmt_cases) */
    zone_lend();
    memreg_cases();
    fmt_cases();   /* (last: it runs both cores' events) */
    blk_test_jit_summary(B);
#endif
    blk_test_close(A);
    blk_test_close(B);
    rom_flat_close();
}

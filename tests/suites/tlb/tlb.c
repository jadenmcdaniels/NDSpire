/* tlb: the M3b software TLB of the block interpreter (interp.h, interp_glue.cpp tlb_fill) against NooDS's
 * Memory::read/write. A NooDS core (A) and a block core (B) are direct-booted on rockwrestler.nds; every check runs
 * the same guest instruction on both and compares registers, CPSR, cycles, the stores of the instruction and memory.
 *  1. every filled entry of both CPUs (2^18 + 2^14) is what a fill gives now (blk_test_tlb_check), after every step;
 *  2. a sweep of the whole address space: every read-fast entry reads what Memory::read returns (page start, middle,
 *     end), every write-fast entry writes where Memory::write writes;
 *  3. per region (ITCM, main RAM and mirrors, DTCM, shared WRAM, ARM7 WRAM, I/O, palette, VRAM LCDC / overlapping /
 *     unmapped / ARM7, OAM, GBA slot, BIOS9 / BIOS7, above 256 MB): the slow bits are exactly where NooDS falls back
 *     (I/O, palette, OAM, overlapping or unmapped VRAM, GBA slot, read-only BIOS writes) and the slow-path counter
 *     moves only there; LDR LDRH LDRSH LDRB LDRSB STR STRH STRB LDM STM SWP (+ LDRD STRD on the ARM9) at every
 *     alignment equal NooDS;
 *  4. remaps: VRAMCNT (per-slot remap), WRAMCNT 0-3, CP15 DTCM base / size / high base / 4 KB base, ITCM size,
 *     control (TCM off, DTCM load mode), state load, nds_core_reset: coherent (1.) and equal to NooDS (3.);
 *  5. self-modifying code through a fast page: the page turns write-slow when code is decoded in it, a CPU store
 *     into it re-decodes, the page is write-fast again when its code is gone; ARM7 code written by the ARM9; code in
 *     the DTCM (the window closes for stores) and in the ITCM. */
#include <stdio.h>
#include <string.h>
#include "check.h"
#include "rom_flat.h"
#include "fe_api.h"
#include "bi_api.h"

int fe_vblank(const nds_frame_t *f) { (void) f; return 0; }

#define RW NDSPIRE_TESTROMS_DIR "rockwrestler.nds"
#define CODE9 0x02310000u    /* the test instruction (its 16 KB page holds code; the data pages are elsewhere) */
#define CODE7 0x02314000u
#define RSLOW 1u
#define WSLOW 2u
static void *A, *B;
static int verbose;

static void wr(uint32_t a, int size, uint32_t v) { blk_test_write(A, 0, a, size, v); blk_test_write(B, 0, a, size, v); }
static void wr7(uint32_t a, int size, uint32_t v) { blk_test_write(A, 1, a, size, v); blk_test_write(B, 1, a, size, v); }

/* run insn at the CPU's code address with r1 = a, r2, r3 given; compare both cores; returns the slow-path count */
static uint32_t g_r0;
static int exec(int cpu, uint32_t pc, uint32_t r0, uint32_t r1, uint32_t r2, uint32_t r3, uint64_t *slow)
{
    blk_test_cpu_t s, a, b;
    memset(&s, 0, sizeof s);
    s.cpsr = 0x1F;
    s.r[0] = r0; s.r[1] = r1; s.r[2] = r2; s.r[3] = r3; s.r[4] = 0x5A5A5A5Au; s.r[5] = 0xA5A5A5A5u;
    s.r[15] = pc;
    blk_test_set(A, cpu, &s);
    blk_test_set(B, cpu, &s);
    uint32_t junk[3 * 64];
    blk_test_stores(A, junk, 64);    /* only this instruction's stores are compared */
    blk_test_stores(B, junk, 64);
    uint64_t s0 = blk_test_slow(B, cpu);
    uint32_t ca = blk_test_step(A, cpu), cb = blk_test_step(B, cpu);
    if (slow) *slow = blk_test_slow(B, cpu) - s0;
    blk_test_get(A, cpu, &a);
    blk_test_get(B, cpu, &b);
    uint32_t sa[3 * 16], sb[3 * 16];
    uint32_t na = blk_test_stores(A, sa, 16), nb = blk_test_stores(B, sb, 16);
    int ok = ca == cb && !memcmp(a.r, b.r, sizeof a.r) && a.cpsr == b.cpsr && na == nb &&
             !memcmp(sa, sb, 3 * 4 * (na < 16 ? na : 16));
    g_r0 = b.r[0];
    if (!ok && verbose < 8) {
        verbose++;
        fprintf(stderr, "  differ: ARM%d pc %08x r1 %08x: cycles %u/%u r0 %08x/%08x r4 %08x/%08x stores %u/%u\n", cpu ? 7 : 9,
                pc, r1, ca, cb, a.r[0], b.r[0], a.r[4], b.r[4], na, nb);
    }
    return ok;
}
/* one instruction at the CPU's code address */
static int run1(int cpu, uint32_t insn, uint32_t r1, uint32_t r2, uint32_t r3, uint64_t *slow)
{
    uint32_t pc = cpu ? CODE7 : CODE9;
    if (cpu) wr7(pc, 4, insn); else wr(pc, 4, insn);
    return exec(cpu, pc, 0xDEADBEEFu, r1, r2, r3, slow);
}

static const uint32_t loads[] = {
    0xE5910000u,   /* ldr r0,[r1] */
    0xE1D100B0u,   /* ldrh r0,[r1] */
    0xE1D100F0u,   /* ldrsh r0,[r1] */
    0xE5D10000u,   /* ldrb r0,[r1] */
    0xE1D100D0u,   /* ldrsb r0,[r1] */
    0xE8910009u,   /* ldmia r1,{r0,r3} */
    0xE1C140D0u,   /* ldrd r4,[r1] (ARM9) */
};
static const uint32_t stores[] = {
    0xE5812000u,   /* str r2,[r1] */
    0xE1C120B0u,   /* strh r2,[r1] */
    0xE5C12000u,   /* strb r2,[r1] */
    0xE881000Cu,   /* stmia r1,{r2,r3} */
    0xE1010092u,   /* swp r0,r2,[r1] */
    0xE1C120F0u,   /* strd r2,[r1] (ARM9) */
};

/* every size and alignment at a on both cores; expect_rf/wf: the fast paths (no slow-path call) */
static void region(const char *name, int cpu, uint32_t a, int rf, int wf)
{
    uintptr_t e = blk_test_tlb_entry(B, cpu, a, 1);
    uint32_t wb, wrl, wwl;
    blk_test_tlb_window(B, &wb, &wrl, &wwl);
    int inl = blk_test_dtcm_inline();   /* the interpreter tries the DTCM window first (IP_DTCM_INLINE) */
    int inwin_r = inl && !cpu && a - wb < wrl, inwin_w = inl && !cpu && a - wb < wwl;
    int erf = !(e & RSLOW) || inwin_r, ewf = !(e & WSLOW) || inwin_w;
    CHECK_EQ_U32((uint32_t) erf, (uint32_t) rf);
    CHECK_EQ_U32((uint32_t) ewf, (uint32_t) wf);
    int nok = 0, n = 0, slow_mis = 0;
    for (uint32_t k = 0; k < 4; k++) {
        for (unsigned j = 0; j < sizeof loads / sizeof loads[0]; j++) {
            if (cpu && j == 6) continue;
            uint64_t sl;
            int ok = run1(cpu, loads[j], a + k, 0, 0, &sl);
            n++; nok += ok;
            if ((sl == 0) != rf) slow_mis++;
        }
        for (unsigned j = 0; j < sizeof stores / sizeof stores[0]; j++) {
            if (cpu && j == 5) continue;
            uint64_t sl;
            uint32_t v = 0x11223344u ^ (k * 0x01010101u) ^ (j << 28);
            int ok = run1(cpu, stores[j], a + k, v, ~v, &sl);
            n++; nok += ok;
            /* swp reads first: fast only when both ways are */
            int fast = j == 4 ? (rf && wf) : wf;
            if ((sl == 0) != fast) slow_mis++;
            /* memory afterwards, through Memory::read on both cores */
            if (blk_test_read(A, cpu, a & ~3u, 4) != blk_test_read(B, cpu, a & ~3u, 4)) nok--;
        }
    }
    CHECK_EQ_U32((uint32_t) nok, (uint32_t) n);
    CHECK_EQ_U32((uint32_t) slow_mis, 0);
    printf("  %-30s ARM%d %08x entry %s%s %u cases\n", name, cpu ? 7 : 9, a, erf ? "R" : "r", ewf ? "W" : "w", (unsigned) n);
}

/* the bias of every fast entry against Memory::read/write (whole address space, both CPUs) */
static void sweep(const char *when)
{
    uint32_t nr = 0, nw = 0, bad = 0;
    for (int cpu = 0; cpu < 2; cpu++) {
        uint32_t n = cpu ? (1u << 14) : (1u << 18);
        for (uint32_t i = 0; i < n; i++) {
            uint32_t g = i << 14;
            uintptr_t e = blk_test_tlb_entry(B, cpu, g, 1);
            if (e == 3 || e == 7) continue;
            if (!(e & RSLOW)) {
                static const uint32_t offs[3] = { 0, 0x1FFC, 0x3FFC };
                for (int k = 0; k < 3; k++) {
                    uint32_t a = g + offs[k];
                    uint32_t v = *(const uint32_t *) blk_test_tlb_host(B, cpu, a);
                    if (v != blk_test_read(B, cpu, a, 4)) bad++;
                }
                nr++;
            }
            if (!(e & WSLOW)) {
                uint32_t a = g + 0x2000, *h = (uint32_t *) blk_test_tlb_host(B, cpu, a), old = *h;
                *h = old ^ 0x5AA5F00Fu;
                if (blk_test_read(B, cpu, a, 4) != (old ^ 0x5AA5F00Fu)) bad++;
                blk_test_write(B, cpu, a, 4, old ^ 0x0FF0u);
                if (*h != (old ^ 0x0FF0u)) bad++;
                *h = old;
                nw++;
            }
        }
    }
    CHECK_EQ_U32(bad, 0);
    CHECK(nr > 100);
    printf("  sweep %-22s read-fast %u write-fast %u pages, %u differ\n", when, nr, nw, bad);
}

static void coherent(const char *when)
{
    uint32_t bad = blk_test_tlb_check(B);
    CHECK_EQ_U32(bad, 0);
    if (bad) printf("  incoherent after %s: %u entries\n", when, bad);
}

static uint32_t mrc_ctrl(void)
{
    CHECK(run1(0, 0xEE110F10u, 0, 0, 0, 0));          /* mrc p15,0,r0,c1,c0,0 */
    return g_r0;
}
static void mcr(uint32_t insn, uint32_t v)          /* mcr p15 with r0 = v, both cores */
{
    wr(CODE9, 4, insn);
    CHECK(exec(0, CODE9, v, 0, 0, 0, 0));
}
#define MCR_DTCM 0xEE090F11u   /* mcr p15,0,r0,c9,c1,0 */
#define MCR_ITCM 0xEE090F31u   /* mcr p15,0,r0,c9,c1,1 */
#define MCR_CTRL 0xEE010F10u   /* mcr p15,0,r0,c1,c0,0 */

static void regions(const char *when)
{
    region("ITCM", 0, 0x00007F00u, 1, 1);
    region("main RAM", 0, 0x02300100u, 1, 1);
    region("main RAM mirror", 0, 0x02B00100u, 1, 1);
    region("I/O", 0, 0x04000000u, 0, 0);
    region("palette", 0, 0x05000000u, 0, 0);
    region("OAM", 0, 0x07000000u, 0, 0);
    region("GBA slot", 0, 0x08000000u, 0, 0);
    region("BIOS9", 0, 0xFFFF0100u, 1, 0);
    region("BIOS9 upper half", 0, 0xFFFF8100u, 0, 0);
    region("above 256 MB", 0, 0x20000000u, 0, 0);
    region("ARM7 BIOS", 1, 0x00000100u, 1, 0);
    region("ARM7 main RAM", 1, 0x02300100u, 1, 1);
    region("ARM7 WRAM", 1, 0x03800100u, 1, 1);
    region("ARM7 I/O", 1, 0x04000504u, 0, 0);
    region("ARM7 WiFi RAM (8 KB)", 1, 0x04804000u, 0, 0);
    region("ARM7 GBA slot", 1, 0x08000000u, 0, 0);
    region("ARM7 above 256 MB", 1, 0x10000000u, 0, 0);
    coherent(when);
}

void suite_run(void)
{
    CHECK(rom_flat_open(RW) == 0);
    A = blk_test_open(0);
    B = blk_test_open(1);
    CHECK(A && B);
    if (!A || !B) return;
    for (int c = 0; c < 2; c++) { blk_test_irq_regs(c ? B : A, 0, 0, 0, 0); blk_test_irq_regs(c ? B : A, 1, 0, 0, 0); }
    coherent("attach");
    uint32_t wb, wrl, wwl;
    blk_test_tlb_window(B, &wb, &wrl, &wwl);
    printf("  DTCM window %08x read %x write %x (direct boot: 0x03000000, 16 KB)\n", wb, wrl, wwl);
    CHECK_EQ_U32(wb, 0x03000000u); CHECK_EQ_U32(wrl, 0x4000); CHECK_EQ_U32(wwl, 0x4000);

    /* 3. regions as direct boot leaves them; VRAM A in LCDC, C at the ARM7 */
    wr(0x04000240u, 1, 0x80); wr(0x04000242u, 1, 0x82);
    regions("direct boot");
    region("DTCM", 0, 0x03000100u, 1, 1);
    region("VRAM A in LCDC", 0, 0x06800100u, 1, 1);
    region("VRAM unmapped (LCDC of B)", 0, 0x06820100u, 0, 0);
    region("ARM7 VRAM (bank C)", 1, 0x06000100u, 1, 1);
    region("ARM7 VRAM unmapped", 1, 0x06020100u, 0, 0);
    region("shared WRAM, WRAMCNT 3 (ARM7's)", 1, 0x03000100u, 1, 1);
    region("ARM9 WRAM, WRAMCNT 3 (none)", 0, 0x03100100u, 0, 0);
    sweep("direct boot");

    /* 4. VRAMCNT: A and B both on BG slot 0 (overlap: slow), then B back to LCDC */
    wr(0x04000240u, 1, 0x81); wr(0x04000241u, 1, 0x81);
    coherent("VRAMCNT overlap");
    region("VRAM A+B overlapping on BG", 0, 0x06000100u, 0, 0);
    wr(0x04000241u, 1, 0x80);
    coherent("VRAMCNT B to LCDC");
    region("VRAM A alone on BG", 0, 0x06000100u, 1, 1);
    region("VRAM B in LCDC", 0, 0x06820100u, 1, 1);
    wr(0x04000242u, 1, 0x00);
    coherent("VRAMCNT C off");
    region("ARM7 VRAM after C off", 1, 0x06000100u, 0, 0);
    /* WRAMCNT 0..3 */
    for (uint32_t w = 0; w < 4; w++) {
        char nm[48];
        wr(0x04000247u, 1, w);
        snprintf(nm, sizeof nm, "WRAMCNT %u", w);
        coherent(nm);
        snprintf(nm, sizeof nm, "ARM9 WRAM, WRAMCNT %u", w);
        region(nm, 0, 0x03104100u, w != 3, w != 3);
        snprintf(nm, sizeof nm, "ARM7 0x03000000, WRAMCNT %u", w);
        region(nm, 1, 0x03004100u, 1, 1);
    }
    sweep("VRAMCNT, WRAMCNT");

    /* CP15: DTCM to main RAM, above 256 MB, a 4 KB-aligned base, 32 KB; ITCM size; control bits */
    uint32_t ctrl = mrc_ctrl();
    mcr(MCR_DTCM, 0x02C0000Au);
    coherent("DTCM 0x02C00000");
    region("DTCM at 0x02C00000", 0, 0x02C00100u, 1, 1);
    region("old DTCM place (WRAMCNT 3: none)", 0, 0x03000100u, 0, 0);
    mcr(MCR_DTCM, 0x2000000Au);
    coherent("DTCM 0x20000000");
    region("DTCM above 256 MB", 0, 0x20000100u, 1, 1);
    region("main RAM after DTCM left", 0, 0x02C00100u, 1, 1);
    mcr(MCR_DTCM, 0x02C0100Au);
    coherent("DTCM 0x02C01000");
    region("DTCM at a 4 KB base", 0, 0x02C01100u, blk_test_dtcm_inline(), blk_test_dtcm_inline());   /* 16 KB page mixed */
    blk_test_tlb_window(B, &wb, &wrl, &wwl);
    CHECK_EQ_U32(wb, 0x02C01000u); CHECK_EQ_U32(wrl, 0x4000); CHECK_EQ_U32(wwl, 0x4000);
    region("main RAM beside it (16 KB page mixed)", 0, 0x02C00100u, 0, 0);
    mcr(MCR_DTCM, 0x02C0000Cu);
    coherent("DTCM 32 KB");
    region("DTCM 32 KB, mirror half", 0, 0x02C04100u, 1, 1);
    mcr(MCR_ITCM, 0x0000000Cu);
    coherent("ITCM 32 KB");
    region("ITCM 32 KB", 0, 0x00004100u, 1, 1);
    region("beyond a 32 KB ITCM", 0, 0x00008100u, 0, 0);
    mcr(MCR_ITCM, 0x00000020u);
    coherent("ITCM 32 MB");
    region("ITCM mirror (32 MB)", 0, 0x01000100u, 1, 1);
    mcr(MCR_CTRL, ctrl | (1u << 17));                     /* DTCM load mode: reads RAM, writes DTCM */
    coherent("DTCM load mode");
    region("DTCM load mode", 0, 0x02C00100u, 1, blk_test_dtcm_inline());   /* reads RAM, writes the DTCM */
    blk_test_tlb_window(B, &wb, &wrl, &wwl);
    CHECK_EQ_U32(wrl, 0); CHECK_EQ_U32(wwl, 0x8000);   /* (32 KB since the size change) */
    mcr(MCR_CTRL, ctrl & ~(1u << 16));                    /* DTCM off */
    coherent("DTCM off");
    region("DTCM off: main RAM", 0, 0x02C00100u, 1, 1);
    mcr(MCR_CTRL, ctrl & ~(1u << 18));                    /* ITCM off */
    coherent("ITCM off");
    region("ITCM off", 0, 0x00000100u, 0, 0);
    mcr(MCR_CTRL, ctrl);
    mcr(MCR_DTCM, 0x0300000Au);
    coherent("CP15 back");
    sweep("CP15");

    /* 5. self-modifying code through a fast page */
    {
        const uint32_t X = 0x02350000u, Y = 0x02360000u;
        CHECK(!(blk_test_tlb_entry(B, 0, X, 1) & WSLOW));
        wr(X, 4, 0xE3A00001u); wr(X + 4, 4, 0xE1A00000u);              /* mov r0,#1 */
        CHECK(exec(0, X, 0, 0, 0, 0, 0)); CHECK_EQ_U32(g_r0, 1);
        uintptr_t e = blk_test_tlb_entry(B, 0, X, 1);
        CHECK(e & WSLOW);                                              /* code in it: stores go slow */
        CHECK(!(e & RSLOW));
        CHECK(blk_test_tlb_entry(B, 1, X, 1) & WSLOW);                /* the ARM7's entry too */
        coherent("code decoded");
        wr(Y, 4, 0xE5821000u);                                         /* str r1,[r2] */
        uint64_t sl;
        CHECK(exec(0, Y, 0, 0xE3A00002u, X, 0, &sl));                 /* the CPU rewrites mov r0,#2 */
        CHECK(sl > 0);
        coherent("code rewritten");
        CHECK(!(blk_test_tlb_entry(B, 0, X, 1) & WSLOW));             /* its code is gone: fast again */
        CHECK(exec(0, X, 0, 0, 0, 0, 0)); CHECK_EQ_U32(g_r0, 2);       /* re-decoded */
        CHECK(blk_test_tlb_entry(B, 0, X, 1) & WSLOW);
        printf("  %-30s r0=%u\n", "SMC through a fast page", g_r0);
        /* ARM7 code in main RAM, written by the ARM9 */
        const uint32_t X7 = 0x02370000u;
        wr(X7, 4, 0xE3A00003u); wr(X7 + 4, 4, 0xE1A00000u);
        CHECK(exec(1, X7, 0, 0, 0, 0, 0)); CHECK_EQ_U32(g_r0, 3);
        CHECK(blk_test_tlb_entry(B, 0, X7, 1) & WSLOW);
        CHECK(exec(0, Y, 0, 0xE3A00004u, X7, 0, 0));
        CHECK(exec(1, X7, 0, 0, 0, 0, 0)); CHECK_EQ_U32(g_r0, 4);
        coherent("ARM7 code");
        printf("  %-30s r0=%u\n", "ARM9 store into ARM7 code", g_r0);
        /* code in the DTCM (NooDS fetches from it): the window closes for stores */
        const uint32_t D = 0x03000200u;
        wr(D, 4, 0xE3A00005u); wr(D + 4, 4, 0xE1A00000u);
        CHECK(exec(0, D, 0, 0, 0, 0, 0)); CHECK_EQ_U32(g_r0, 5);
        blk_test_tlb_window(B, &wb, &wrl, &wwl);
        CHECK_EQ_U32(wrl, 0x4000); CHECK_EQ_U32(wwl, 0);
        coherent("DTCM code");
        CHECK(exec(0, Y, 0, 0xE3A00006u, D, 0, &sl)); CHECK(sl > 0);
        CHECK(exec(0, D, 0, 0, 0, 0, 0)); CHECK_EQ_U32(g_r0, 6);
        printf("  %-30s r0=%u\n", "code in the DTCM", g_r0);
        /* code in the ITCM */
        const uint32_t I = 0x00001000u;
        wr(I, 4, 0xE3A00007u); wr(I + 4, 4, 0xE1A00000u);
        CHECK(exec(0, I, 0, 0, 0, 0, 0)); CHECK_EQ_U32(g_r0, 7);
        CHECK(blk_test_tlb_entry(B, 0, I, 1) & WSLOW);
        CHECK(blk_test_tlb_entry(B, 0, I + 0x8000, 1) & WSLOW);       /* its mirror */
        CHECK(exec(0, Y, 0, 0xE3A00008u, I + 0x8000, 0, &sl)); CHECK(sl > 0);   /* through the mirror */
        CHECK(exec(0, I, 0, 0, 0, 0, 0)); CHECK_EQ_U32(g_r0, 8);
        coherent("ITCM code");
        printf("  %-30s r0=%u\n", "code in the ITCM (mirror store)", g_r0);
    }

    /* v2d3: while 2D lines are due the ARM9's VRAM pages are write-slow (reads stay fast), and the first store into
     * one goes through Memory::write, which draws the due lines (g2dFlushAll clears g2dDue) and lets the page refill
     * write-fast; the ARM7's VRAM and the ARM9's other pages are untouched */
    {
        const uint32_t V = 0x06000100u, R = 0x02380000u, Y = 0x02360000u;   /* VRAM A on BG slot 0 here */
        CHECK(!(blk_test_tlb_entry(B, 0, V, 1) & WSLOW));
        CHECK(!(blk_test_tlb_entry(B, 0, R, 1) & WSLOW));
        blk_test_g2d_due(B, 1);
        uintptr_t e = blk_test_tlb_entry(B, 0, V, 1);
        CHECK(e & WSLOW); CHECK(!(e & RSLOW));
        CHECK(!(blk_test_tlb_entry(B, 0, R, 1) & WSLOW));
        coherent("2D lines due");
        wr(Y, 4, 0xE5821000u);                                         /* str r1,[r2] */
        uint64_t sl;
        CHECK(exec(0, Y, 0, 0x12345678u, V, 0, &sl));                  /* (both cores: equal to NooDS) */
        CHECK(sl > 0);                                                 /* the store took the slow path */
        CHECK_EQ_U32(blk_test_g2d_due_get(B), 0);                       /* ... which flushed the due lines */
        CHECK(!(blk_test_tlb_entry(B, 0, V, 1) & WSLOW));             /* write-fast again */
        CHECK_EQ_U32(blk_test_read(B, 0, V, 4), 0x12345678u);
        coherent("2D lines drawn");
        CHECK(exec(0, Y, 0, 0x9ABCDEF0u, V, 0, &sl));
        CHECK_EQ_U32(sl, 0);                                           /* nothing due: the fast path */
        printf("  %-30s ok\n", "VRAM guard while 2D lines due");
    }

    /* state load: the maps of the saved state, coherent */
    CHECK(blk_test_state_save(A, "build/tests/tlb_a.state") == 0);
    CHECK(blk_test_state_save(B, "build/tests/tlb_b.state") == 0);
    wr(0x04000240u, 1, 0x00); wr(0x04000247u, 1, 0);
    mcr(MCR_DTCM, 0x02C0000Au);
    region("before the load: VRAM A off", 0, 0x06000100u, 0, 0);
    CHECK(blk_test_state_load(A, "build/tests/tlb_a.state") == 0);
    CHECK(blk_test_state_load(B, "build/tests/tlb_b.state") == 0);
    coherent("state load");
    blk_test_tlb_window(B, &wb, &wrl, &wwl);
    CHECK_EQ_U32(wb, 0x03000000u);
    region("after the load: VRAM A on BG", 0, 0x06000100u, 1, 1);
    regions("state load");
    sweep("state load");
    blk_test_close(A);
    blk_test_close(B);

    /* nds_core_reset: the new machine's tables are coherent after running */
    {
        nds_options_t opt = { FE_API_VERSION, 0, 0, 0 };
        CHECK(nds_core_open(&opt) == 0);
        CHECK_EQ_U32(nds_core_run(20), 20);
        void *c = blk_test_current();
        CHECK(c != 0);
        if (c) CHECK_EQ_U32(blk_test_tlb_check(c), 0);
        CHECK(nds_core_reset() == 0);
        c = blk_test_current();
        if (c) CHECK_EQ_U32(blk_test_tlb_check(c), 0);
        CHECK_EQ_U32(nds_core_run(20), 20);
        c = blk_test_current();
        if (c) CHECK_EQ_U32(blk_test_tlb_check(c), 0);
        printf("  reset: coherent before, after, and 20 frames after\n");
        nds_core_close();
    }
    rom_flat_close();
}

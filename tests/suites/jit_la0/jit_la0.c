/* Adapted from the dec05-ind trial (df1f660) for the ARM9 fused probe's front cache
 * (jit_stubs.S stub_ind_arm_f0, jitla0). A guest loop calls sixteen targets through `bx` and `blx`
 * and they return through `bx lr`, `ldr pc`, `ldm pc`, Thumb `bx lr` and `pop {pc}`:
 *   - two ARM targets 0x400 apart (the same front pair), alternating;
 *   - one address entered as ARM code (raw target X) and as Thumb code (raw target X | 1): the same pair index, keys
 *     that differ only in the state bit;
 *   - a recursive function, a callee that rewrites its return address, a Thumb function that calls a Thumb function
 *     through `blx reg` and returns to ARM with `pop {pc}`;
 *   - code the loop rewrites while its pair is in the front cache (the recursive function's return address, whose
 *     pair no other target shares: the next return there finds the pair and the dead block behind it).
 * Every run is compared with NooDS's interpreter on a second core (registers and CPSR at the same end address). The
 * runs: front cache on; after a target's block is killed; after a flush; during and after a zone count; front cache
 * off (no pair may be filled); on again. blk_test_jit_la0 counts the filled front pairs. */
#include <stdio.h>
#include <string.h>
#include "check.h"
#include "rom_flat.h"
#include "fe_api.h"
#include "bi_api.h"
#include "cpu_select.h"
#include "jit.h"

int fe_vblank(const nds_frame_t *f) { (void) f; return 0; }

#define RW   NDSPIRE_TESTROMS_DIR "rockwrestler.nds"
#define LOOP 0x02310400u
#define END  (LOOP + 13 * 4)     /* bx r12 */
#define TAB  0x02310800u
#define F0   0x02311000u         /* add r7, r7, #1; bx lr */
#define F1   (F0 + 0x400u)       /* add r7, r7, #2; bx lr */
#define F2   0x02311800u         /* Thumb: adds r7, #3; bx lr */
#define F3   0x02311900u         /* push lr; add r7, r7, #0x10; ldr pc, [sp], #4 */
#define F4   0x02311A00u         /* recursive, r8 levels: add r7, r7, #7 each (rewritten by the loop: #0x1000); ldm sp!, {r8, pc} */
#define X    0x02311B00u         /* ARM: (never-taken word); add r7, r7, #9; bx lr. Thumb: adds r7, #5; bx lr */
#define F5   0x02311C00u         /* rewrites its return: mov r3, lr; mov lr, r9; bx lr */
#define ALT  0x02311C40u         /* add r7, r7, #0x100; bx r3 */
#define F6   0x02311D00u         /* Thumb: push {lr}; blx r2 (F2); adds r7, #1; pop {pc} */
#define END2 0x02312000u         /* never run: the loop's last branch always leaves translated code */
#define STK  0x02321000u
static void *A, *B;

static void wr(uint32_t a, int size, uint32_t v) { blk_test_write(A, 0, a, size, v); blk_test_write(B, 0, a, size, v); }
static void program(void)
{
    static const uint32_t loop[14] = {
        0xE7950106u,   /* loop: ldr r0, [r5, r6, lsl #2] */
        0xE3A08003u,   /*       mov r8, #3 */
        0xE1A0E00Fu,   /*       mov lr, pc */
        0xE12FFF10u,   /*       bx r0 */
        0xE2866001u,   /*       add r6, r6, #1 */
        0xE206600Fu,   /*       and r6, r6, #15 */
        0xE7950106u,   /*       ldr r0, [r5, r6, lsl #2] */
        0xE3A08002u,   /*       mov r8, #2 */
        0xE12FFF30u,   /*       blx r0 */
        0xE3540028u,   /*       cmp r4, #40 */
        0x058AB000u,   /*       streq r11, [r10]      (the rewrite of the word at F4 + 12) */
        0xE2544001u,   /*       subs r4, r4, #1 */
        0x1AFFFFF2u,   /*       bne loop */
        0xE12FFF1Cu }; /* END:  bx r12 */
    static const uint32_t tab[16] = { F0, F1, F2 | 1, F3, F4, X, X | 1, F5, F6 | 1, F0, X | 1, X, F1, F3, F4, F2 | 1 };
    for (int i = 0; i < 14; i++) wr(LOOP + 4u * (uint32_t) i, 4, loop[i]);
    for (int i = 0; i < 16; i++) wr(TAB + 4u * (uint32_t) i, 4, tab[i]);
    wr(F0, 4, 0xE2877001u); wr(F0 + 4, 4, 0xE12FFF1Eu);
    wr(F1, 4, 0xE2877002u); wr(F1 + 4, 4, 0xE12FFF1Eu);
    wr(F2, 2, 0x3703u); wr(F2 + 2, 2, 0x4770u);
    wr(F3, 4, 0xE52DE004u); wr(F3 + 4, 4, 0xE2877010u); wr(F3 + 8, 4, 0xE49DF004u);
    wr(F4, 4, 0xE92D4100u); wr(F4 + 4, 4, 0xE2588001u); wr(F4 + 8, 4, 0xCBFFFFFCu); wr(F4 + 12, 4, 0xE2877007u);
    wr(F4 + 16, 4, 0xE8BD8100u);
    wr(X, 4, 0x47703705u); wr(X + 4, 4, 0xE2877009u); wr(X + 8, 4, 0xE12FFF1Eu);   /* (ldrbmi ...: N is clear at every call) */
    wr(F5, 4, 0xE1A0300Eu); wr(F5 + 4, 4, 0xE1A0E009u); wr(F5 + 8, 4, 0xE12FFF1Eu);
    wr(ALT, 4, 0xE2877C01u); wr(ALT + 4, 4, 0xE12FFF13u);
    wr(F6, 2, 0xB500u); wr(F6 + 2, 2, 0x4790u); wr(F6 + 4, 2, 0x3701u); wr(F6 + 6, 2, 0xBD00u);
    wr(END2, 4, 0xEAFFFFFEu);
}
/* n iterations of the loop from its start on both cores; 1 = both end at END2 with equal registers and CPSR */
static int run_loop(const char *name, uint32_t n, uint32_t *r7)
{
    blk_test_cpu_t s, a, b;
    memset(&s, 0, sizeof s);
    s.cpsr = 0x1Fu; s.r[15] = LOOP;
    s.r[2] = F2 | 1; s.r[4] = n; s.r[5] = TAB; s.r[9] = ALT; s.r[10] = F4 + 12; s.r[11] = 0xE2877A01u; s.r[12] = END2; s.r[13] = STK;
    blk_test_set(A, 0, &s); blk_test_set(B, 0, &s);
    uint32_t na = 0, nb = 0, junk[3 * 64];
    for (; na < 200000; na++) { blk_test_get(A, 0, &a); if (a.r[15] == END2) break; blk_test_step(A, 0); }
    for (; nb < 200000; nb++) {
        blk_test_get(B, 0, &b);
        if (b.r[15] == END2) break;
        blk_test_step(B, 0);
        if (!(nb & 15)) blk_test_stores(B, junk, 64);
    }
    blk_test_stores(A, junk, 64); blk_test_stores(B, junk, 64);
    int ok = a.r[15] == END2 && b.r[15] == END2 && !memcmp(a.r, b.r, sizeof a.r) && a.cpsr == b.cpsr;
    printf("  %-34s %s: r7 %08x / %08x, %u instructions, %u dispatcher rounds, %u front pairs filled\n", name, ok ? "same" : "DIFFERENT",
           (unsigned) a.r[7], (unsigned) b.r[7], (unsigned) na, (unsigned) nb, (unsigned) blk_test_jit_la0(B, 0));
    if (r7) *r7 = b.r[7];
    return ok;
}
/* one dispatcher round at END (the branch out): what a flush or a count asked for at the next block happens */
static void settle(void)
{
    blk_test_cpu_t s;
    memset(&s, 0, sizeof s);
    s.cpsr = 0x1Fu; s.r[15] = END; s.r[12] = END2; s.r[13] = STK;
    blk_test_set(B, 0, &s);
    blk_test_step(B, 0);
}

void suite_run(void)
{
    CHECK(rom_flat_open(RW) == 0);
    A = blk_test_open(0);
    nds_cpu_slices = 1; nds_cpu_jit = 1; nds_jit_max_recs = 0; nds_jit_link = 1; nds_jit_lookaside = 1;
    B = blk_test_open(1);
    CHECK(A && B);
    if (!A || !B) return;
    for (int c = 0; c < 2; c++) { blk_test_irq_regs(c ? B : A, 0, 0, 0, 0); blk_test_irq_regs(c ? B : A, 1, 0, 0, 0); }
    CHECK(nds_jit_la0 == 1);
    uint32_t r7 = 0, r7b = 0;

    /* 1. front cache on: 80 iterations, the add at F4 + 12 rewritten at the 41st */
    program();
    CHECK_EQ_U32(blk_test_jit_la0(B, 0), 0);
    CHECK(run_loop("front cache on, F4 rewritten", 80, &r7));
    CHECK(r7 >= 0x1000u);                                      /* the rewritten add ran */
    uint32_t filled = blk_test_jit_la0(B, 0);
    CHECK(filled >= 4);                                        /* the ARM-source targets and return addresses */
    /* 2. the same without the rewrite (the add stays rewritten: no store when r4 never is 40) */
    CHECK(run_loop("again, 30 iterations", 30, 0));
    /* 3. kill the colliding targets and the cached recursive return at F4 + 12 */
    CHECK_EQ_U32((uint32_t) blk_test_jit_kill_entries(B, 0, F1), 1);
    CHECK(run_loop("after F1's block was killed", 30, 0));
    CHECK_EQ_U32((uint32_t) blk_test_jit_kill_entries(B, 0, X | 1), 1);
    CHECK_EQ_U32((uint32_t) blk_test_jit_kill_entries(B, 0, X), 1);
    CHECK_EQ_U32((uint32_t) blk_test_jit_kill_entries(B, 0, F4), 1);
    CHECK_EQ_U32((uint32_t) blk_test_jit_kill_entries(B, 0, F4 + 12), 1);
    CHECK(run_loop("after X, X|1, F4, F4+12 were killed", 30, 0));
    /* 4. the add rewritten back from outside, then by the loop again */
    wr(F4 + 12, 4, 0xE2877007u);
    CHECK(run_loop("F4 restored, rewritten again", 80, &r7b));
    CHECK_EQ_U32(r7b, r7);
    /* 5. a flush empties the front cache with the sets */
    blk_test_jit_flush(B, 0);
    settle();
    CHECK_EQ_U32(blk_test_jit_la0(B, 0), 0);
    CHECK(run_loop("after a flush", 30, 0));
    CHECK(blk_test_jit_la0(B, 0) >= 4);
    /* 6. a zone count: emptied at its start, nothing filled while it runs, filled again after it */
    blk_test_jit_heat(B, 0, 1, 0);
    CHECK_EQ_U32(blk_test_jit_la0(B, 0), 0);
    CHECK(run_loop("during a zone count", 30, 0));
    CHECK_EQ_U32(blk_test_jit_la0(B, 0), 0);
    blk_test_jit_heat(B, 0, 0, 0);
    CHECK(run_loop("after the count", 30, 0));
    CHECK(blk_test_jit_la0(B, 0) >= 4);
    /* 7. front cache off: after a flush no pair is ever filled; the results are the same */
    nds_jit_la0 = 0;
    blk_test_jit_flush(B, 0);
    settle();
    wr(F4 + 12, 4, 0xE2877007u);
    CHECK(run_loop("front cache off, F4 rewritten", 80, &r7b));
    CHECK_EQ_U32(r7b, r7);
    CHECK_EQ_U32(blk_test_jit_la0(B, 0), 0);
    /* 8. enabling the cache affects newly emitted probes only. */
    nds_jit_la0 = 1;
    blk_test_jit_flush(B, 0);
    settle();
    CHECK(run_loop("front cache on again", 30, 0));
    CHECK(blk_test_jit_la0(B, 0) >= 4);
    /* 9. the lookaside off: nothing filled anywhere */
    nds_jit_lookaside = 0;
    blk_test_jit_flush(B, 0);
    settle();
    CHECK(run_loop("lookaside off", 30, 0));
    CHECK_EQ_U32(blk_test_jit_la0(B, 0), 0);
    nds_jit_lookaside = 1;
    blk_test_close(A); blk_test_close(B);
}

/* memprobe: what the CPU pays for its memory, one kind of access at a time, by the same machine code on the calculator
 * and under the speed model (a job, or the model's program, with the ROM named "memprobe"; tools/calib/memprobe.py
 * compares the two). The kernels are written into a buffer as words, so that no compiler and no link order is in them.
 *   i_*  code that is never in the instruction cache: 2,048 lines of 32 bytes (64 KB) run in a mixed order, each
 *        N instructions, the last a branch to the next line; i_seq: the 64 KB straight on
 *   d_*  loads, s_* stores, over data that is never in the data cache, from a loop that always is in its own
 * A line of the result: "probe NAME ops N cyc100 M": M hundredths of a cycle per op (a line, or an access), the least of
 * the rounds; "med" the median. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "autotest.h"

#define LINES   2048u
#define CODE    (LINES * 32u)
#define CHASE   8192u          /* lines of the pointer chase (256 KB) */
#define ROUNDS  7
#define NOP     0xE1A00000u    /* mov r0, r0 */
#define BXLR    0xE12FFF1Eu
#define PUSH    0xE92D4FF0u    /* push {r4-r11, lr} */
#define POP     0xE8BD8FF0u    /* pop {r4-r11, pc} */
#define LDR32   0xE4913020u    /* ldr r3, [r1], #32 */
#define STR32   0xE4813020u    /* str r3, [r1], #32 */

typedef void (*kernel)(uint32_t n, void *a, void *b);
static uint32_t *code;
static uint8_t *data;

static void code_ready(void)
{
#ifdef _TINSPIRE
    for (uint32_t a = (uint32_t) code; a < (uint32_t) code + CODE + 4096; a += 32)
        __asm__ volatile ("mcr p15, 0, %0, c7, c10, 1" : : "r" (a) : "memory");
    __asm__ volatile ("mcr p15, 0, %0, c7, c10, 4\n\tmcr p15, 0, %0, c7, c5, 0" : : "r" (0) : "memory");
#else
    __builtin___clear_cache((char *) code, (char *) code + CODE + 4096);
#endif
}

static int up(const void *a, const void *b)
{
    uint32_t x = *(const uint32_t *) a, y = *(const uint32_t *) b;
    return x < y ? -1 : x > y;
}
static void time_it(const char *name, uint32_t ops, uint32_t n, void *a, void *b)
{
    uint32_t t[ROUNDS];
    kernel k = (kernel) (uintptr_t) code;
    k(n, a, b);
    for (int i = 0; i < ROUNDS; i++) {
        uint32_t t0 = autotest_clock();
        k(n, a, b);
        t[i] = (uint32_t) (autotest_cycles(autotest_clock() - t0) * 100u / ops);
    }
    qsort(t, ROUNDS, sizeof t[0], up);
    printf("probe %s ops %lu cyc100 %lu med %lu\n", name, (unsigned long) ops, (unsigned long) t[0], (unsigned long) t[ROUNDS / 2]);
}

/* lines in a mixed order, each: the n words of ins, a branch to the next line */
static void hop(const char *name, const uint32_t *ins, uint32_t n)
{
    uint32_t at = 0;
    for (uint32_t i = 0; i < CODE / 4; i++) code[i] = NOP;
    for (uint32_t k = 0; k < LINES; k++) {
        uint32_t next = (at * 1021u + 331u) & (LINES - 1), w = at * 8;
        for (uint32_t i = 0; i < n; i++) code[w++] = ins[i];
        code[w] = k == LINES - 1 ? BXLR : 0xEA000000u | ((next * 8 - (w + 2)) & 0xFFFFFFu);
        at = next;
    }
    code_ready();
    time_it(name, LINES, 0, data, 0);
}
/* a loop of `times` copies of body, n times; r1 = a, r2 = b, r11 = c */
static void loop(const char *name, const uint32_t *body, uint32_t len, uint32_t times, uint32_t n, uint32_t ops, void *a, void *b)
{
    uint32_t w = 0, top;
    code[w++] = PUSH;
    code[w++] = 0xE3A0C000u;                    /* mov r12, #0 */
    code[w++] = 0xE59FB000u;                    /* ldr r11, [pc]: the word after the branch */
    code[w++] = 0xEA000000u;                    /* b over it */
    code[w++] = CHASE * 32u - 1;
    while (w % 8) code[w++] = NOP;
    top = w;
    for (uint32_t t = 0; t < times; t++)
        for (uint32_t i = 0; i < len; i++) code[w++] = body[i];
    code[w++] = 0xE2500001u;                    /* subs r0, r0, #1 */
    code[w] = 0x1A000000u | ((top - (w + 2)) & 0xFFFFFFu);
    w++;
    code[w++] = POP;
    code_ready();
    time_it(name, ops, n, a, b);
}
#define LOOP(name, times, n, per, a, b, ...) do { static const uint32_t bd[] = { __VA_ARGS__ }; \
        loop(name, bd, sizeof bd / 4, times, n, (times) * (n) * (per), a, b); } while (0)
#define HOP(name, ...) do { static const uint32_t bd[] = { __VA_ARGS__ }; hop(name, bd, sizeof bd / 4); } while (0)

int autotest_probe(void)
{
    void *raw = malloc(CODE + 4096 + 64), *raw2 = malloc(CHASE * 64u + 64);   /* data: 512 KB */
    if (!raw || !raw2) { free(raw); free(raw2); printf("status no_memory\n"); return 3; }
    code = (uint32_t *) (((uintptr_t) raw + 63) & ~(uintptr_t) 63);
    data = (uint8_t *) (((uintptr_t) raw2 + 63) & ~(uintptr_t) 63);
    memset(data, 0, CHASE * 64u);
    if (!autotest_clock_begin()) { printf("status no_clock\n"); free(raw); free(raw2); return 4; }
    headless_timing = 1;

    /* the cached loop itself: is a cycle a cycle */
    LOOP("base_nop", 64, 512, 1, data, 0, NOP);
    LOOP("base_load_hit", 64, 512, 1, data, 0, 0xE5913000u);                     /* ldr r3, [r1] */
    LOOP("base_load_use", 32, 512, 1, data, 0, 0xE5913000u, 0xE2833001u);         /* ..., add r3, r3, #1 */

    for (uint32_t i = 0; i < CODE / 4; i++) code[i] = NOP;
    code[CODE / 4] = BXLR;
    code_ready();
    time_it("i_seq", LINES, 0, 0, 0);
    hop("i_hop_1", NULL, 0);
    HOP("i_hop_2", NOP);
    HOP("i_hop_4", NOP, NOP, NOP);
    HOP("i_hop_8", NOP, NOP, NOP, NOP, NOP, NOP, NOP);
    HOP("i_hop_4_load_hit", NOP, 0xE5913000u, NOP);
    HOP("i_hop_4_load_miss", NOP, LDR32, NOP);
    HOP("i_hop_4_store_miss", NOP, STR32, NOP);
    HOP("i_hop_8_store2", NOP, STR32, NOP, NOP, STR32, NOP, NOP);

    LOOP("d_line", 16, 128, 1, data, 0, LDR32);
    LOOP("d_line_use", 16, 128, 1, data, 0, LDR32, 0xE2833001u);
    LOOP("d_line_last", 16, 128, 1, data + 28, 0, LDR32);
    LOOP("d_line_work16", 16, 128, 1, data, 0, LDR32, NOP, NOP, NOP, NOP, NOP, NOP, NOP, NOP, NOP, NOP, NOP, NOP, NOP, NOP, NOP, NOP);
    LOOP("d_words", 32, 512, 1, data, 0, 0xE4913004u);                           /* ldr r3, [r1], #4 */
    LOOP("d_ldm8", 16, 128, 1, data, 0, 0xE8B107F8u);                            /* ldmia r1!, {r3-r10} */
    {
        uint32_t at = 0;
        for (uint32_t k = 0; k < CHASE; k++) {
            uint32_t next = (at * 1021u + 331u) & (CHASE - 1);
            *(uint32_t *) (data + at * 32) = (uint32_t) (uintptr_t) (data + next * 32);
            at = next;
        }
    }
    LOOP("d_chase", 32, 256, 1, data, 0, 0xE5911000u);                           /* ldr r1, [r1] */

    LOOP("s_words", 32, 512, 1, data, 0, 0xE4813004u);                           /* str r3, [r1], #4 */
    LOOP("s_line", 16, 128, 1, data, 0, STR32);
    LOOP("s_line_work8", 16, 128, 1, data, 0, STR32, NOP, NOP, NOP, NOP, NOP, NOP, NOP, NOP);
    LOOP("s_line_work32", 16, 128, 1, data, 0, STR32, NOP, NOP, NOP, NOP, NOP, NOP, NOP, NOP, NOP, NOP, NOP, NOP, NOP, NOP, NOP, NOP,
         NOP, NOP, NOP, NOP, NOP, NOP, NOP, NOP, NOP, NOP, NOP, NOP, NOP, NOP, NOP, NOP);
    LOOP("s_stm4", 16, 256, 1, data, 0, 0xE8A10078u);                            /* stmia r1!, {r3-r6} */
    LOOP("s_stm8", 16, 128, 1, data, 0, 0xE8A107F8u);                            /* stmia r1!, {r3-r10} */
    /* r12 += r2, kept under 256 KB: 65 lines apart */
    LOOP("s_far", 16, 256, 1, data, (void *) 2080, 0xE08CC002u, 0xE00CC00Bu, 0xE781300Cu);
    LOOP("s_far2", 16, 256, 1, data, (void *) 2080, 0xE08CC002u, 0xE00CC00Bu, 0xE781300Cu, NOP, NOP, NOP, NOP, NOP, NOP, NOP, NOP,
         NOP, NOP, NOP, NOP, NOP, NOP, NOP, NOP);
    LOOP("ds_dirty_line", 16, 128, 1, data, 0, 0xE5913000u, STR32);              /* ldr r3, [r1]; str r3, [r1], #32 */
    LOOP("ds_far", 16, 256, 1, data, (void *) 2080, 0xE08CC002u, 0xE00CC00Bu, 0xE791300Cu);   /* ldr r3, [r1, r12] */
    LOOP("ds_copy32", 16, 128, 1, data, data + CHASE * 32u, 0xE8B107F8u, 0xE8A207F8u);         /* ldmia r1!; stmia r2! */
    /* where in its line the branch is: the words after it are fetched too, from the next line when it is near the end */
    HOP("i_hop_5", NOP, NOP, NOP, NOP);
    HOP("i_hop_6", NOP, NOP, NOP, NOP, NOP);
    HOP("i_hop_7", NOP, NOP, NOP, NOP, NOP, NOP);
    HOP("i_hop_5_slow", 0xE5913000u, 0xE2833001u, 0xE5913000u, 0xE2833001u);   /* (load, use: is the line awaited whole?) */
    /* what runs while a line comes in */
    LOOP("d_line_work4", 16, 128, 1, data, 0, LDR32, NOP, NOP, NOP, NOP);
    LOOP("d_line_work32", 16, 128, 1, data, 0, LDR32, NOP, NOP, NOP, NOP, NOP, NOP, NOP, NOP, NOP, NOP, NOP, NOP, NOP, NOP, NOP, NOP,
         NOP, NOP, NOP, NOP, NOP, NOP, NOP, NOP, NOP, NOP, NOP, NOP, NOP, NOP, NOP, NOP);
    LOOP("d_line_then_hit", 16, 128, 1, data, 0, LDR32, 0xE59D4000u);            /* ldr r4, [sp] */
    LOOP("d_line_then_hit_work16", 16, 128, 1, data, 0, LDR32, 0xE59D4000u, NOP, NOP, NOP, NOP, NOP, NOP, NOP, NOP, NOP, NOP, NOP, NOP,
         NOP, NOP, NOP, NOP);
    LOOP("d_line_then_last", 16, 128, 1, data, 0, LDR32, 0xE5115004u);           /* ldr r5, [r1, #-4] */
    LOOP("d_line_then_last_work16", 16, 128, 1, data, 0, LDR32, 0xE5115004u, NOP, NOP, NOP, NOP, NOP, NOP, NOP, NOP, NOP, NOP, NOP, NOP,
         NOP, NOP, NOP, NOP);
    /* the distance between one access and the next, to the SDRAM's rows and banks */
    static const uint32_t strides[] = { 64, 288, 1056, 4128, 8224, 16416, 32800, 65568 };
    for (unsigned i = 0; i < sizeof strides / 4; i++) {
        char name[32];
        static const uint32_t st[] = { 0xE08CC002u, 0xE00CC00Bu, 0xE781300Cu }, ld[] = { 0xE08CC002u, 0xE00CC00Bu, 0xE791300Cu };
        snprintf(name, sizeof name, "s_stride_%lu", (unsigned long) strides[i]);
        loop(name, st, 3, 16, 256, 4096, data, (void *) (uintptr_t) strides[i]);
        snprintf(name, sizeof name, "d_stride_%lu", (unsigned long) strides[i]);
        loop(name, ld, 3, 16, 256, 4096, data, (void *) (uintptr_t) strides[i]);
    }
    LOOP("s_two_streams", 16, 512, 2, data, data + CHASE * 32u, 0xE4813004u, 0xE4823004u);
    LOOP("s_two_streams_8k", 16, 512, 2, data, data + 32768 + 8192, 0xE4813004u, 0xE4823004u);
    /* is the line fetched for nothing kept? A (branch at word E), X, the line after A, ... : ops are the three */
    for (uint32_t e = 4; e <= 7; e += 3) {
        for (uint32_t i = 0; i < CODE / 4; i++) code[i] = NOP;
        uint32_t at = 0;
        for (uint32_t k = 0; k < 512; k++) {
            uint32_t next = (at * 237u + 91u) & 511u, a = at * 16, x = (1024 + at) * 8;
            code[a + e] = 0xEA000000u | ((x - (a + e + 2)) & 0xFFFFFFu);
            code[x] = 0xEA000000u | ((a + 8 - (x + 2)) & 0xFFFFFFu);
            code[a + 8] = k == 511 ? BXLR : 0xEA000000u | ((next * 16 - (a + 10)) & 0xFFFFFFu);
            at = next;
        }
        code_ready();
        time_it(e == 4 ? "i_pair_5" : "i_pair_8", 512, 0, 0, 0);
    }
    /* instructions, their code and data in the caches (r3 to r7 are free, r1 the data) */
    LOOP("again_nop", 64, 512, 1, data, 0, NOP);
    LOOP("again_nop_256", 256, 128, 1, data, 0, NOP);
    LOOP("again_nop_1024", 1024, 32, 1, data, 0, NOP);
    LOOP("c_branch_next", 32, 512, 1, data, 0, 0xEAFFFFFFu);                     /* b to the next instruction */
    LOOP("c_not_taken", 32, 512, 1, data, 0, 0xE1500000u, 0x1AFFFFFFu);          /* cmp r0, r0; bne */
    LOOP("c_mul", 32, 512, 1, data, 0, 0xE0030594u);                             /* mul r3, r4, r5 */
    LOOP("c_mul_use", 32, 512, 1, data, 0, 0xE0030594u, 0xE0836003u);            /* ..., add r6, r3, r3 */
    LOOP("c_mla", 32, 512, 1, data, 0, 0xE0236594u);                             /* mla r3, r4, r5, r6 */
    LOOP("c_smull", 32, 512, 1, data, 0, 0xE0C76594u);                           /* smull r6, r7, r4, r5 */
    LOOP("c_smull_use", 32, 512, 1, data, 0, 0xE0C76594u, 0xE0873006u);          /* ..., add r3, r7, r6 */
    LOOP("c_smlal", 32, 512, 1, data, 0, 0xE0E76594u);
    LOOP("c_smulbb", 32, 512, 1, data, 0, 0xE1630584u);
    LOOP("c_shift_reg", 32, 512, 1, data, 0, 0xE1A03514u);                       /* mov r3, r4, lsl r5 */
    LOOP("c_ldrb_use", 32, 512, 1, data, 0, 0xE5D13000u, 0xE0834003u);
    LOOP("c_ldrh_use", 32, 512, 1, data, 0, 0xE1D130B0u, 0xE0834003u);
    LOOP("c_ldrb_1_use", 32, 512, 1, data, 0, 0xE5D13000u, NOP, 0xE0834003u);
    LOOP("c_ldr_hit_last", 32, 512, 1, data, 0, 0xE591301Cu);                    /* word 7 of the line */
    LOOP("c_ldm4_hit", 32, 512, 1, data, 0, 0xE8910078u);                        /* ldmia r1, {r3-r6} */
    LOOP("c_str_hit", 32, 512, 1, data, 0, 0xE5913000u, 0xE5813000u);            /* ldr r3, [r1]; str r3, [r1] */
    LOOP("c_str_ldr_hit", 32, 512, 1, data, 0, 0xE5813000u, 0xE5914004u);
    LOOP("c_str_hit_twice", 32, 512, 1, data, 0, 0xE5914000u, 0xE5813000u, 0xE5813004u);
    LOOP("c_strh_hit", 32, 512, 1, data, 0, 0xE5914000u, 0xE1C130B0u, 0xE1C130B2u);
    LOOP("c_stm4_hit", 32, 512, 1, data, 0, 0xE5913000u, 0xE8810078u);
    /* jumps to the next instruction, the flags, addresses with a shift, short LDM and STM */
    LOOP("j_bx_lr", 32, 512, 1, data, 0, 0xE28FE000u, 0xE12FFF1Eu);   /* add lr, pc, #0; bx lr */
    LOOP("j_mov_pc", 32, 512, 1, data, 0, 0xE28FE000u, 0xE1A0F00Eu);   /* ..., mov pc, lr */
    LOOP("j_ldr_pc", 32, 512, 1, data, 0, 0xE28F3004u, 0xE5813000u, 0xE591F000u);   /* add r3, pc, #4; str r3, [r1]; ldr pc, [r1] */
    LOOP("j_ldm_pc", 32, 512, 1, data, 0, 0xE28F3004u, 0xE5813000u, 0xE8918000u);   /* ..., ldmia r1, {pc} */
    LOOP("j_add_str", 32, 512, 1, data, 0, 0xE28F3004u, 0xE5813000u);   /* (those two alone) */
    LOOP("f_mrs", 32, 512, 1, data, 0, 0xE10F3000u);   /* mrs r3, cpsr */
    LOOP("f_mrs_msr_f", 32, 512, 1, data, 0, 0xE10F3000u, 0xE128F003u);   /* ..., msr cpsr_f, r3 */
    LOOP("f_mrs_msr_c", 32, 512, 1, data, 0, 0xE10F3000u, 0xE121F003u);   /* ..., msr cpsr_c, r3 */
    LOOP("f_mrs_use", 32, 512, 1, data, 0, 0xE10F3000u, 0xE0856003u);   /* mrs r3; add r6, r5, r3 */
    LOOP("a_shift_use", 32, 512, 1, data, 0, 0xE0833103u);   /* add r3, r3, r3, lsl #2 */
    LOOP("a_adcs", 32, 512, 1, data, 0, 0xE0B33004u);   /* adcs r3, r3, r4 */
    LOOP("a_clz", 32, 512, 1, data, 0, 0xE16F3F14u);   /* clz r3, r4 */
    LOOP("m_ldr_reg", 32, 512, 1, data, 0, 0xE3A05000u, 0xE7913005u);   /* mov r5, #0; ldr r3, [r1, r5] */
    LOOP("m_ldr_lsl2", 32, 512, 1, data, 0, 0xE3A05000u, 0xE7913105u);   /* ... lsl #2] */
    LOOP("m_ldr_lsl2_use", 32, 512, 1, data, 0, 0xE3A05000u, 0xE7913105u, 0xE0834003u);   /* ..., add r4, r3, r3 */
    LOOP("m_ldrb_reg", 32, 512, 1, data, 0, 0xE3A05000u, 0xE7D13005u);   /* ldrb */
    LOOP("m_ldrb_lsr3", 32, 512, 1, data, 0, 0xE3A05000u, 0xE7D131A5u);   /* ldrb, lsr #3 */
    LOOP("m_ldrh_reg", 32, 512, 1, data, 0, 0xE3A05000u, 0xE19130B5u);   /* ldrh */
    LOOP("m_str_lsl2", 32, 512, 1, data, 0, 0xE3A05000u, 0xE7813105u);   /* str, lsl #2 */
    LOOP("m_ldm1", 32, 512, 1, data, 0, 0xE8910008u);   /* ldmia r1, {r3} */
    LOOP("m_ldm2", 32, 512, 1, data, 0, 0xE8910018u);   /* {r3, r4} */
    LOOP("m_ldm2_use", 32, 512, 1, data, 0, 0xE8910018u, 0xE0835004u);   /* ..., add r5, r3, r4 */
    LOOP("m_ldrd", 32, 512, 1, data, 0, 0xE1C140D0u);   /* ldrd r4, [r1] */
    LOOP("m_strd", 32, 512, 1, data, 0, 0xE1C140F0u);   /* strd */
    LOOP("m_stm1", 32, 512, 1, data, 0, 0xE8810008u);   /* stmia r1, {r3} */
    LOOP("m_stm2", 32, 512, 1, data, 0, 0xE8810018u);   /* {r3, r4} */
#ifdef _TINSPIRE
    LOOP("tlb_flush_nops", 16, 256, 1, data, 0, 0xEE083F17u, NOP, NOP, NOP, NOP, NOP, NOP, NOP);   /* mcr p15, 0, r3, c8, c7, 0 */
    LOOP("tlb_flush_load", 16, 256, 1, data, 0, 0xEE083F17u, NOP, NOP, 0xE5913000u, NOP, NOP, NOP, NOP);
    /* the on-chip memory, read only: the boot loader's pages, 64 KB (EXP-0050) */
    LOOP("sram_d_line", 16, 128, 1, (void *) 0xA4008000u, 0, LDR32);
    LOOP("sram_d_ldm8", 16, 128, 1, (void *) 0xA4008000u, 0, 0xE8B107F8u);
#endif
    const char *why = autotest_clock_end();
    headless_timing = 0;
    free(raw);
    free(raw2);
    if (why) { printf("status %s\n", why); return 4; }
    printf("done probes\n");
    return 0;
}

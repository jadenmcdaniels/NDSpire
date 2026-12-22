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
#ifdef _TINSPIRE
#include "../core/sram/sram.h"
#endif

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

#ifdef _TINSPIRE
/* The TLB. Reads only, of memory that is always there: the megabytes the OS maps as sections (its first-level table, at
 * 0xA4004000 as sram.c checks, says which), and the program's own first 64 KB, which the mover (src/core/sram) maps with 4 KB pages, the
 * rest of that megabyte with 64 KB ones. tlb2_*: each round empties the TLB, then loads one word that is in the cache:
 * the walk of its kind. tlb_rot_*: no flush, N words of N places in turn: what a set holds. */
static const volatile uint32_t *const mmu = (const volatile uint32_t *) 0xA4004000u;
extern void nds_hot_begin(void);   /* where the mover's first mapping starts (sram.c) */
static int section(uint32_t mb) { return (mmu[mb] & 3) == 2 && (mmu[mb] & 0xFFF00000u) == mb << 20; }
static void rot(const char *name, const uint32_t *at, uint32_t n)
{
    static uint32_t body[2 * 64 + 1];
    uint32_t w = 0;
    body[w++] = 0xE1A01002u;                    /* mov r1, r2 */
    for (uint32_t i = 0; i < n; i++) {
        ((uint32_t *) data)[i] = at[i];
        body[w++] = 0xE4913004u;                /* ldr r3, [r1], #4 */
        body[w++] = 0xE5934000u;                /* ldr r4, [r3] */
    }
    loop(name, body, w, 1, 512, 512 * n, data, data);
}
/* tlb_code_*: the loop calls N branches, each in another megabyte (blocks of the heap), or all in one; the same count of
 * instructions. both: with a load from each of M other megabytes after it (one TLB for the two, or one each). */
static void ring(const char *name, uint8_t *const *blk, uint32_t places, uint32_t n, const uint32_t *at, uint32_t loads)
{
    uint32_t *stub[24], body[80], w = 0;
    for (uint32_t i = 0; i < n; i++)
        stub[i] = (uint32_t *) (void *) (blk[places == 1 ? 0 : i] + 1024 + i * 32 + (places == 1 ? i * 4096 : 0));
    for (uint32_t i = 0; i < n; i++) {
        *stub[i] = i == n - 1 ? BXLR : 0xEA000000u | (((uint32_t) (stub[i + 1] - stub[i]) - 2) & 0xFFFFFFu);
        __asm__ volatile ("mcr p15, 0, %0, c7, c10, 1" : : "r" (stub[i]) : "memory");
    }
    body[w++] = 0xE59F3008u;                    /* ldr r3, [pc, #8]: the first one's address */
    body[w++] = 0xE28FE008u;                    /* add lr, pc, #8 */
    body[w++] = 0xE12FFF13u;                    /* bx r3 */
    body[w++] = NOP;
    body[w++] = (uint32_t) (uintptr_t) stub[0];
    body[w++] = 0xE1A01002u;                    /* mov r1, r2 */
    for (uint32_t i = 0; i < loads; i++) {
        ((uint32_t *) data)[i] = at[i];
        body[w++] = 0xE4913004u;
        body[w++] = 0xE5934000u;
    }
    loop(name, body, w, 1, 512, 512, data, data);   /* (a round, not an op) */
}
static void probe_tlb_code(const uint32_t *at)
{
    static const uint32_t ns[] = { 2, 4, 5, 6, 7, 8, 9, 10, 12 };
    uint8_t *raw[12], *blk[12];
    uint32_t got = 0, last = 0;
    char name[32];
    /* a block a megabyte: 1 MB apart in the heap, or less when it gives them so */
    while (got < 12 && (raw[got] = malloc(0x100000 - 64)) != NULL) {
        blk[got] = (uint8_t *) (((uintptr_t) raw[got] + 0xFFFFF) & ~(uintptr_t) 0xFFFFF);
        if (blk[got] + 4096 > raw[got] + 0x100000 - 64) blk[got] = raw[got];
        blk[got] = (uint8_t *) (((uintptr_t) blk[got] + 31) & ~(uintptr_t) 31);
        got++;
    }
    uint32_t different = 1;
    for (uint32_t i = 0; i < got; i++)
        for (uint32_t j = 0; j < i; j++) if ((uintptr_t) blk[i] >> 20 == (uintptr_t) blk[j] >> 20) different = 0;
    printf("note tlb code: %lu blocks, each its megabyte: %lu\n", (unsigned long) got, (unsigned long) different);
    for (uint32_t i = 0; i < sizeof ns / sizeof ns[0] && ns[i] <= got; i++) {
        snprintf(name, sizeof name, "tlb_code_%lu", (unsigned long) ns[i]);
        ring(name, blk, 12, ns[i], at, 0);
        snprintf(name, sizeof name, "tlb_code_one_%lu", (unsigned long) ns[i]);
        ring(name, blk, 1, ns[i], at, 0);
        last = ns[i];
    }
    if (last >= 4) {
        ring("tlb_both_4_4", blk, 12, 4, at, 4);
        ring("tlb_both_one_4", blk, 1, 4, at, 4);
        ring("tlb_both_4_6", blk, 12, 4, at, 6);
        ring("tlb_both_one_6", blk, 1, 4, at, 6);
    }
    while (got) free(raw[--got]);
}
static void probe_tlb(void)
{
    uint32_t at[64], n = 0, mb;
    static const uint32_t sizes[] = { 2, 4, 8, 16, 32, 48 };
    /* each word in a data-cache set of its own (128 sets of 32 bytes; the table in data[] is in the first eight) */
    for (mb = 0x100; mb < 0x140 && n < 48; mb++)
        if (section(mb)) { at[n] = (mb << 20) + 512 + n * 32; n++; }
    for (uint32_t i = 0; i < sizeof sizes / sizeof sizes[0]; i++) {
        char name[32];
        snprintf(name, sizeof name, "tlb_rot_sec_%lu", (unsigned long) sizes[i]);
        if (sizes[i] <= n) rot(name, at, sizes[i]);
    }
    /* what picks the set: N megabytes in turn at the same place in each, or each at another 4 KB, 64 KB page of its own */
    static const uint32_t few[] = { 5, 6, 7, 8, 12, 16, 24, 32 };
    for (uint32_t k = 0; k < 3; k++)
        for (uint32_t i = 0; i < sizeof few / sizeof few[0]; i++) {
            static const char *const kind[] = { "same", "by4k", "by64k" };
            char name[32];
            uint32_t to[64];
            if (few[i] > n) continue;
            for (uint32_t j = 0; j < few[i]; j++)
                to[j] = at[j] + (k == 1 ? (j & 31) * 4096 : k == 2 ? (j & 15) * 65536 : 0);
            snprintf(name, sizeof name, "tlb_sec_%s_%lu", kind[k], (unsigned long) few[i]);
            rot(name, to, few[i]);
        }
    /* and one megabyte's section at many places: one entry, or one a place */
    {
        uint32_t to[64];
        for (uint32_t j = 0; j < 16; j++) to[j] = (at[4] & 0xFFF00000u) + j * 4096 + 512 + j * 32;
        rot("tlb_one_sec_16x4k", to, 16);
        for (uint32_t j = 0; j < 16; j++) to[j] = (at[4] & 0xFFF00000u) + j * 65536 + 512 + j * 32;
        rot("tlb_one_sec_16x64k", to, 16);
    }
    probe_tlb_code(at);
    nds_sram = 2;
    if (sram_start() || sram_level() != 2) { printf("note tlb: %s\n", sram_state()); sram_quit(); return; }
    printf("note %s\n", sram_state());
    uint32_t small = (uint32_t) (uintptr_t) nds_hot_begin & ~0xFFFu, big = 0;
    mb = small >> 20;
    for (uint32_t a = mb << 20; a >> 20 == mb; a += 0x10000)
        if (a + 0x10000 <= small || a >= small + 0x10000) big = a;   /* (a 64 KB piece with none of its pages) */
    LOOP("tlb2_flush_nops", 16, 256, 1, data, 0, 0xEE083F17u, NOP, NOP, NOP, NOP, NOP, NOP, NOP);
    LOOP("tlb2_flush_sec", 16, 256, 1, data, 0, 0xEE083F17u, NOP, NOP, 0xE5913000u, NOP, NOP, NOP, NOP);
    LOOP("tlb2_flush_4k", 16, 256, 1, (void *) small, 0, 0xEE083F17u, NOP, NOP, 0xE5913000u, NOP, NOP, NOP, NOP);
    if (big) LOOP("tlb2_flush_64k", 16, 256, 1, (void *) big, 0, 0xEE083F17u, NOP, NOP, 0xE5913000u, NOP, NOP, NOP, NOP);
    /* the 16 4 KB pages (16 sets); then one of them with the two sections of its number modulo 32, as the model has a
     * set, and the same three with the sections of the next numbers */
    for (n = 0; n < 16; n++) at[n] = small + n * 4096 + 512 + n * 32;
    rot("tlb_rot_4k_16", at, 16);
    rot("tlb_rot_4k_2", at, 2);
    rot("tlb_rot_4k_4", at, 4);
    rot("tlb_rot_4k_6", at, 6);
    rot("tlb_rot_4k_8", at, 8);
    rot("tlb_rot_4k_10", at, 10);
    rot("tlb_rot_4k_12", at, 12);
    rot("tlb_rot_4k_14", at, 14);
    for (n = 0; n < 16; n++) {
        uint32_t set = (at[0] = small + n * 4096 + 512) >> 12 & 31, a = 0x100 + set, b = 0x120 + set;
        uint32_t c = 0x100 + ((set + 8) & 31), d = 0x120 + ((set + 16) & 31);
        if (!section(a) || !section(b) || !section(c) || !section(d)) continue;
        at[1] = (a << 20) + 544; at[2] = (b << 20) + 576;
        rot("tlb_rot_set3", at, 3);
        rot("tlb_rot_set2", at, 2);
        at[1] = (c << 20) + 544; at[2] = (d << 20) + 576;
        rot("tlb_rot_apart3", at, 3);
        printf("note tlb: set %lu, pages %08lx, megabytes %03lx %03lx\n", (unsigned long) set, (unsigned long) at[0], (unsigned long) a, (unsigned long) b);
        break;
    }
    sram_quit();
}
#endif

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
    probe_tlb();
#endif
    const char *why = autotest_clock_end();
    headless_timing = 0;
    free(raw);
    free(raw2);
    if (why) { printf("status %s\n", why); return 4; }
    printf("done probes\n");
    return 0;
}

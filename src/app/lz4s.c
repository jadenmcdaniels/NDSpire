/* lz4s.h. Written from scratch for NDSpire from the public LZ4 frame and block format descriptions and the XXH32 one. */
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include "lz4s.h"

static inline uint32_t rd32(const uint8_t *p)
{
    return p[0] | (uint32_t) p[1] << 8 | (uint32_t) p[2] << 16 | (uint32_t) p[3] << 24;
}

static inline void wr32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t) v;
    p[1] = (uint8_t) (v >> 8);
    p[2] = (uint8_t) (v >> 16);
    p[3] = (uint8_t) (v >> 24);
}

#define FRAME_MAGIC 0x184D2204u
#define SKIP_MAGIC  0x184D2A50u
/* version 1, blocks independent of each other, a checksum of the contents; blocks of 64 KB at most; then the second
 * byte of the XXH32 of these two */
static const uint8_t descriptor[2] = { 0x64, 0x40 };
#define DESCRIPTOR_CHECK ((uint8_t) (lz4s_xxh32(descriptor, 2) >> 8))

/* ---- XXH32, seed 0 ---- */

#define P1 2654435761u
#define P2 2246822519u
#define P3 3266489917u
#define P4 668265263u
#define P5 374761393u
#define ROL(x, r) ((x) << (r) | (x) >> (32 - (r)))

typedef struct {
    uint32_t v[4];
    uint32_t n;
    uint32_t rest_n;
    uint8_t rest[16];
} xxh;

static void xxh_start(xxh *x)
{
    x->v[0] = P1 + P2;
    x->v[1] = P2;
    x->v[2] = 0;
    x->v[3] = 0u - P1;
    x->n = 0;
    x->rest_n = 0;
}

/* ---- one block ----
 * Word-aligned (4-byte stride) probe with a 2 KB tagged hash table (512 x uint32_t: top 16 bits carry hash tag bits
 * [23:8] of w * P1, low 16 bits carry the aligned offset in [0, LZ4S_BLOCK)), sized for the CX II's 8 KB data cache
 * and ARMv5TE aligned 32-bit loads. Collisions are rejected in registers without reading cold source lines; matches
 * still extend backward by bytes so unaligned match starts are captured. XXH32 is tiled in 2 KB chunks so input/output
 * lines stay warm in D-cache across hashing and packing/unpacking. */

#define HASH_BITS 9u
#define HASH_SIZE (1u << HASH_BITS)
#define ACC_SHIFT 5u
#define TILE_BYTES 2048u
#define MIN_MATCH 4u
#define LAST_LITERALS 5u        /* (the format: a block ends in 5 literals or more, its last match starts 12 before it) */
#define MATCH_LIMIT 12u

#if defined(__arm__) && !defined(__thumb__)

extern void lz4s_xxh_arm(uint32_t v[4], const uint32_t *p, uint32_t n16);
extern void lz4s_xxh_zero_arm(uint32_t v[4], uint32_t n16);
extern void lz4s_copy_arm(uint8_t *dst, const uint8_t *src, uint32_t n);
extern uint32_t lz4s_all_zero_arm(const uint32_t *p, uint32_t n16);
extern uint32_t lz4s_pack_block_arm(const uint8_t *s, uint32_t n, uint8_t *d, uint32_t *table, xxh *sum);
extern int32_t lz4s_unpack_block_arm(const uint8_t *s, uint32_t n, uint8_t *d, uint32_t cap, xxh *sum);

__asm__(
"    .text\n"
"    .arm\n"
"    .syntax unified\n"

/* void lz4s_xxh_arm(uint32_t v[4], const uint32_t *p, uint32_t n16) */
"    .global lz4s_xxh_arm\n"
"    .type lz4s_xxh_arm, %function\n"
"    .p2align 5\n"
"lz4s_xxh_arm:\n"
"    push    {r4-r11}\n"
"    ldmia   r0, {r4-r7}\n"
"    ldr     r10, .Lxxh_p1\n"
"    ldr     r11, .Lxxh_p2\n"
"    .p2align 5\n"
"1:\n"
"    ldmia   r1!, {r3, r8, r9, ip}\n"
"    mla     r4, r11, r3, r4\n"
"    mla     r5, r11, r8, r5\n"
"    mla     r6, r11, r9, r6\n"
"    mla     r7, r11, ip, r7\n"
"    mov     r3, r4, ror #19\n"
"    mov     r8, r5, ror #19\n"
"    mov     r9, r6, ror #19\n"
"    mov     ip, r7, ror #19\n"
"    mul     r4, r10, r3\n"
"    mul     r5, r10, r8\n"
"    mul     r6, r10, r9\n"
"    subs    r2, r2, #1\n"
"    mul     r7, r10, ip\n"
"    bne     1b\n"
"    stmia   r0, {r4-r7}\n"
"    pop     {r4-r11}\n"
"    bx      lr\n"

/* void lz4s_xxh_zero_arm(uint32_t v[4], uint32_t n16) */
"    .global lz4s_xxh_zero_arm\n"
"    .type lz4s_xxh_zero_arm, %function\n"
"    .p2align 5\n"
"lz4s_xxh_zero_arm:\n"
"    push    {r4-r10}\n"
"    ldmia   r0, {r4-r7}\n"
"    ldr     r10, .Lxxh_p1\n"
"    .p2align 5\n"
"1:\n"
"    mov     r2, r4, ror #19\n"
"    mov     r3, r5, ror #19\n"
"    mov     r8, r6, ror #19\n"
"    mov     r9, r7, ror #19\n"
"    mul     r4, r10, r2\n"
"    mul     r5, r10, r3\n"
"    mul     r6, r10, r8\n"
"    subs    r1, r1, #1\n"
"    mul     r7, r10, r9\n"
"    bne     1b\n"
"    stmia   r0, {r4-r7}\n"
"    pop     {r4-r10}\n"
"    bx      lr\n"
"    .p2align 2\n"
".Lxxh_p1: .word 0x9E3779B1\n"
".Lxxh_p2: .word 0x85EBCA77\n"

/* uint32_t lz4s_all_zero_arm(const uint32_t *p, uint32_t n16) */
"    .global lz4s_all_zero_arm\n"
"    .type lz4s_all_zero_arm, %function\n"
"    .p2align 5\n"
"lz4s_all_zero_arm:\n"
"    push    {r4-r5}\n"
"1:\n"
"    ldmia   r0!, {r2, r3, r4, r5}\n"
"    orr     r2, r2, r3\n"
"    orr     r4, r4, r5\n"
"    orrs    r2, r2, r4\n"
"    bne     2f\n"
"    subs    r1, r1, #1\n"
"    bne     1b\n"
"    mov     r0, #1\n"
"    pop     {r4-r5}\n"
"    bx      lr\n"
"2:\n"
"    mov     r0, #0\n"
"    pop     {r4-r5}\n"
"    bx      lr\n"

/* void lz4s_copy_arm(uint8_t *dst, const uint8_t *src, uint32_t n)
 * Non-overlapping copy: 4-word ldmia/stmia for both aligned and unaligned sources (never reads past src + n). */
"    .global lz4s_copy_arm\n"
"    .type lz4s_copy_arm, %function\n"
"    .p2align 5\n"
"lz4s_copy_arm:\n"
"    cmp     r2, #16\n"
"    blo     .Lcp_small\n"
"    push    {r4-r9}\n"
"    ands    r3, r0, #3\n"
"    beq     .Lcp_aligned_dst\n"
"    rsb     r3, r3, #4\n"
"    sub     r2, r2, r3\n"
"1:\n"
"    ldrb    r4, [r1], #1\n"
"    subs    r3, r3, #1\n"
"    strb    r4, [r0], #1\n"
"    bne     1b\n"
".Lcp_aligned_dst:\n"
"    ands    r3, r1, #3\n"
"    bne     .Lcp_unaligned_src\n"
"    subs    r2, r2, #16\n"
"    blo     2f\n"
"    .p2align 5\n"
"1:\n"
"    ldmia   r1!, {r4, r5, r6, r7}\n"
"    subs    r2, r2, #16\n"
"    stmia   r0!, {r4, r5, r6, r7}\n"
"    bhs     1b\n"
"2:\n"
"    adds    r2, r2, #16\n"
"    beq     .Lcp_pop_done\n"
"    cmp     r2, #4\n"
"    blo     .Lcp_pop_tail\n"
"3:\n"
"    ldr     r4, [r1], #4\n"
"    subs    r2, r2, #4\n"
"    str     r4, [r0], #4\n"
"    cmp     r2, #4\n"
"    bhs     3b\n"
"    cmp     r2, #0\n"
"    beq     .Lcp_pop_done\n"
".Lcp_pop_tail:\n"
"    ldrb    r4, [r1], #1\n"
"    subs    r2, r2, #1\n"
"    strb    r4, [r0], #1\n"
"    bne     .Lcp_pop_tail\n"
".Lcp_pop_done:\n"
"    pop     {r4-r9}\n"
"    bx      lr\n"

".Lcp_unaligned_src:\n"
"    cmp     r2, #20\n"
"    blo     .Lcp_pop_tail\n"
"    bic     r1, r1, #3\n"
"    lsl     r8, r3, #3\n"
"    rsb     r9, r8, #32\n"
"    ldr     r4, [r1], #4\n"
"    sub     r2, r2, #20\n"
"    .p2align 5\n"
"1:\n"
"    ldmia   r1!, {r5, r6, r7, ip}\n"
"    lsr     r4, r4, r8\n"
"    orr     r4, r4, r5, lsl r9\n"
"    lsr     r5, r5, r8\n"
"    orr     r5, r5, r6, lsl r9\n"
"    lsr     r6, r6, r8\n"
"    orr     r6, r6, r7, lsl r9\n"
"    lsr     r7, r7, r8\n"
"    orr     r7, r7, ip, lsl r9\n"
"    stmia   r0!, {r4, r5, r6, r7}\n"
"    mov     r4, ip\n"
"    subs    r2, r2, #16\n"
"    bhs     1b\n"
"    add     r2, r2, #20\n"
"    sub     r1, r1, #4\n"
"    add     r1, r1, r3\n"
"    cmp     r2, #0\n"
"    bne     .Lcp_pop_tail\n"
"    pop     {r4-r9}\n"
"    bx      lr\n"

".Lcp_small:\n"
"    subs    r2, r2, #4\n"
"    blo     2f\n"
"1:\n"
"    ldrb    r3, [r1], #1\n"
"    ldrb    ip, [r1], #1\n"
"    strb    r3, [r0], #1\n"
"    ldrb    r3, [r1], #1\n"
"    strb    ip, [r0], #1\n"
"    ldrb    ip, [r1], #1\n"
"    strb    r3, [r0], #1\n"
"    subs    r2, r2, #4\n"
"    strb    ip, [r0], #1\n"
"    bhs     1b\n"
"2:\n"
"    adds    r2, r2, #4\n"
"    bxeq    lr\n"
"3:\n"
"    ldrb    r3, [r1], #1\n"
"    subs    r2, r2, #1\n"
"    strb    r3, [r0], #1\n"
"    bne     3b\n"
"    bx      lr\n"

/* int32_t lz4s_unpack_block_arm(const uint8_t *s, uint32_t n, uint8_t *d, uint32_t cap, xxh *sum)
 * Stack frame (8-byte aligned): push {r4-r11, ip, lr} (40 B) + sub sp, #16 => arg5 at [sp+56].
 * Locals: [sp+0]=sum, [sp+4]=hashed_ptr, [sp+8]=next_tile_ptr. */
"    .global lz4s_unpack_block_arm\n"
"    .type lz4s_unpack_block_arm, %function\n"
"    .p2align 5\n"
"lz4s_unpack_block_arm:\n"
"    push    {r4-r11, ip, lr}\n"
"    ldr     ip, [sp, #40]\n"
"    sub     sp, sp, #16\n"
"    str     ip, [sp, #0]\n"
"    str     r2, [sp, #4]\n"
"    add     ip, r2, #2048\n"
"    str     ip, [sp, #8]\n"
"    mov     r4, r0\n"                 /* s */
"    add     r5, r0, r1\n"             /* se */
"    mov     r6, r2\n"                 /* d */
"    add     r7, r2, r3\n"             /* de */
"    mov     r8, r2\n"                 /* d_start */
"    mov     r9, r3\n"                 /* cap */
"    .p2align 5\n"
".Lu_seq:\n"
"    ldr     r0, [sp, #8]\n"
"    cmp     r6, r0\n"
"    bhs     .Lu_hash_tile\n"
".Lu_seq_go:\n"
"    cmp     r4, r5\n"
"    bhs     .Lu_err\n"
"    ldrb    r10, [r4], #1\n"          /* tok (lat 2) */
"    sub     r2, r5, r4\n"             /* s_rem (slot 1) */
"    sub     r3, r7, r6\n"             /* d_rem (slot 2) */
"    mov     r1, r10, lsr #4\n"        /* lit_len */
"    cmp     r1, #15\n"
"    beq     .Lu_lit_ext\n"
".Lu_lit_have:\n"
"    cmp     r1, r2\n"
"    cmpls   r1, r3\n"
"    bhi     .Lu_err\n"
"    cmp     r1, #0\n"
"    beq     .Lu_lit_done\n"
"    cmp     r1, #16\n"
"    bhs     .Lu_lit_long\n"
"    subs    r1, r1, #4\n"
"    blo     2f\n"
"1:\n"
"    ldrb    r0, [r4], #1\n"
"    ldrb    ip, [r4], #1\n"
"    strb    r0, [r6], #1\n"
"    ldrb    r0, [r4], #1\n"
"    strb    ip, [r6], #1\n"
"    ldrb    ip, [r4], #1\n"
"    strb    r0, [r6], #1\n"
"    subs    r1, r1, #4\n"
"    strb    ip, [r6], #1\n"
"    bhs     1b\n"
"2:\n"
"    adds    r1, r1, #4\n"
"    beq     .Lu_lit_done\n"
"3:\n"
"    ldrb    r0, [r4], #1\n"
"    subs    r1, r1, #1\n"
"    strb    r0, [r6], #1\n"
"    bne     3b\n"
".Lu_lit_done:\n"
"    cmp     r4, r5\n"
"    beq     .Lu_done\n"
"    sub     r2, r5, r4\n"
"    cmp     r2, #2\n"
"    blo     .Lu_err\n"
"    ldrb    r0, [r4], #1\n"
"    ldrb    r3, [r4], #1\n"
"    and     r1, r10, #15\n"
"    sub     r11, r6, r8\n"
"    orr     r2, r0, r3, lsl #8\n"
"    cmp     r2, #0\n"
"    beq     .Lu_err\n"
"    cmp     r2, r11\n"
"    bhi     .Lu_err\n"
"    cmp     r1, #15\n"
"    beq     .Lu_mat_ext\n"
".Lu_mat_have:\n"
"    add     r1, r1, #4\n"
"    sub     r3, r7, r6\n"
"    cmp     r1, r3\n"
"    bhi     .Lu_err\n"
"    sub     r11, r6, r2\n"
"    cmp     r2, #1\n"
"    beq     .Lu_mat_rle1\n"
"    cmp     r2, #4\n"
"    blo     .Lu_mat_short_back\n"
"    cmp     r1, #16\n"
"    bhs     .Lu_mat_long\n"
".Lu_mat_4b:\n"
"    subs    r1, r1, #4\n"
"    blo     2f\n"
"1:\n"
"    ldrb    r0, [r11], #1\n"
"    ldrb    ip, [r11], #1\n"
"    strb    r0, [r6], #1\n"
"    ldrb    r0, [r11], #1\n"
"    strb    ip, [r6], #1\n"
"    ldrb    ip, [r11], #1\n"
"    strb    r0, [r6], #1\n"
"    subs    r1, r1, #4\n"
"    strb    ip, [r6], #1\n"
"    bhs     1b\n"
"2:\n"
"    adds    r1, r1, #4\n"
"    beq     .Lu_seq\n"
"3:\n"
"    ldrb    r0, [r11], #1\n"
"    subs    r1, r1, #1\n"
"    strb    r0, [r6], #1\n"
"    bne     3b\n"
"    b       .Lu_seq\n"

".Lu_hash_tile:\n"
"    ldr     r0, [sp, #0]\n"
"    cmp     r0, #0\n"
"    beq     1f\n"
"    ldr     r1, [sp, #4]\n"
"    sub     r2, r6, r1\n"
"    bic     r2, r2, #15\n"
"    cmp     r2, #0\n"
"    beq     1f\n"
"    add     r3, r1, r2\n"
"    str     r3, [sp, #4]\n"
"    add     r3, r3, #2048\n"
"    str     r3, [sp, #8]\n"
"    mov     r2, r2, lsr #4\n"
"    bl      lz4s_xxh_arm\n"
"    b       .Lu_seq_go\n"
"1:\n"
"    add     r3, r6, #2048\n"
"    str     r3, [sp, #8]\n"
"    b       .Lu_seq_go\n"

".Lu_lit_long:\n"
"    mov     r0, r6\n"
"    mov     r2, r1\n"
"    mov     r1, r4\n"
"    add     r4, r4, r2\n"
"    add     r6, r6, r2\n"
"    bl      lz4s_copy_arm\n"
"    b       .Lu_lit_done\n"

".Lu_lit_ext:\n"
"    cmp     r4, r5\n"
"    bhs     .Lu_err\n"
"    cmp     r1, r9\n"
"    bhi     .Lu_err\n"
"    ldrb    r0, [r4], #1\n"
"    sub     r2, r5, r4\n"
"    add     r1, r1, r0\n"
"    cmp     r0, #255\n"
"    beq     .Lu_lit_ext\n"
"    b       .Lu_lit_have\n"

".Lu_mat_ext:\n"
"    cmp     r4, r5\n"
"    bhs     .Lu_err\n"
"    cmp     r1, r9\n"
"    bhi     .Lu_err\n"
"    ldrb    r0, [r4], #1\n"
"    add     r1, r1, r0\n"
"    cmp     r0, #255\n"
"    beq     .Lu_mat_ext\n"
"    b       .Lu_mat_have\n"

".Lu_mat_rle1:\n"
"    ldrb    r0, [r11]\n"
"    cmp     r1, #16\n"
"    blo     .Lu_rle1_small\n"
"    cmp     r0, #0\n"
"    bne     .Lu_rle1_fill\n"
"    cmp     r1, #64\n"
"    blo     .Lu_rle1_fill\n"
"    ldr     r3, [sp, #0]\n"
"    cmp     r3, #0\n"
"    bne     .Lu_rle1_zero_fast\n"
".Lu_rle1_fill:\n"
"    orr     r0, r0, r0, lsl #8\n"
"    orr     r0, r0, r0, lsl #16\n"
"    ands    r3, r6, #3\n"
"    beq     1f\n"
"    rsb     r3, r3, #4\n"
"    sub     r1, r1, r3\n"
"0:\n"
"    strb    r0, [r6], #1\n"
"    subs    r3, r3, #1\n"
"    bne     0b\n"
"1:\n"
"    mov     r2, r0\n"
"    mov     r3, r0\n"
"    mov     ip, r0\n"
"    subs    r1, r1, #16\n"
"    blo     3f\n"
"    .p2align 5\n"
"2:\n"
"    subs    r1, r1, #16\n"
"    stmia   r6!, {r0, r2, r3, ip}\n"
"    bhs     2b\n"
"3:\n"
"    adds    r1, r1, #16\n"
"    beq     .Lu_seq\n"
"    cmp     r1, #4\n"
"    blo     .Lu_rle1_small\n"
"4:\n"
"    str     r0, [r6], #4\n"
"    subs    r1, r1, #4\n"
"    cmp     r1, #4\n"
"    bhs     4b\n"
"    cmp     r1, #0\n"
"    beq     .Lu_seq\n"
".Lu_rle1_small:\n"
"    strb    r0, [r6], #1\n"
"    subs    r1, r1, #1\n"
"    bne     .Lu_rle1_small\n"
"    b       .Lu_seq\n"

/* Long zero fill (>= 64 B) with tiled XXH active: store zeros via stmia and hash in registers with lz4s_xxh_zero_arm,
 * avoiding cold RAM read-back on ARM926EJ-S's no-write-allocate data cache. */
".Lu_rle1_zero_fast:\n"
"    sub     r3, r6, r8\n"
"    ands    r3, r3, #15\n"
"    beq     1f\n"
"    rsb     r3, r3, #16\n"
"    sub     r1, r1, r3\n"
"0:\n"
"    strb    r0, [r6], #1\n"
"    subs    r3, r3, #1\n"
"    bne     0b\n"
"1:\n"
"    and     r10, r1, #15\n"
"    mov     r11, r1, lsr #4\n"
"    ldr     r1, [sp, #4]\n"
"    subs    r2, r6, r1\n"
"    bls     2f\n"
"    ldr     r0, [sp, #0]\n"
"    mov     r2, r2, lsr #4\n"
"    bl      lz4s_xxh_arm\n"
"2:\n"
"    mov     r0, #0\n"
"    mov     r2, #0\n"
"    mov     r3, #0\n"
"    mov     ip, #0\n"
"    mov     r1, r11\n"
"    .p2align 5\n"
"3:\n"
"    subs    r1, r1, #1\n"
"    stmia   r6!, {r0, r2, r3, ip}\n"
"    bne     3b\n"
"    ldr     r0, [sp, #0]\n"
"    mov     r1, r11\n"
"    bl      lz4s_xxh_zero_arm\n"
"    str     r6, [sp, #4]\n"
"    add     r3, r6, #2048\n"
"    str     r3, [sp, #8]\n"
"    movs    r1, r10\n"
"    beq     .Lu_seq\n"
"    mov     r0, #0\n"
"4:\n"
"    strb    r0, [r6], #1\n"
"    subs    r1, r1, #1\n"
"    bne     4b\n"
"    b       .Lu_seq\n"

".Lu_mat_short_back:\n"
"    cmp     r2, #2\n"
"    bne     .Lu_mat_byte\n"
"    cmp     r1, #16\n"
"    blo     .Lu_mat_byte\n"
"    ldrb    r0, [r11]\n"
"    ldrb    r3, [r11, #1]\n"
"    tst     r6, #1\n"
"    beq     1f\n"
"    strb    r0, [r6], #1\n"
"    sub     r1, r1, #1\n"
"    mov     ip, r0\n"
"    mov     r0, r3\n"
"    mov     r3, ip\n"
"1:\n"
"    orr     r0, r0, r3, lsl #8\n"
"    orr     r0, r0, r0, lsl #16\n"
"    tst     r6, #2\n"
"    beq     2f\n"
"    strh    r0, [r6], #2\n"
"    sub     r1, r1, #2\n"
"2:\n"
"    mov     r2, r0\n"
"    mov     r3, r0\n"
"    mov     ip, r0\n"
"    subs    r1, r1, #16\n"
"    blo     4f\n"
"3:\n"
"    subs    r1, r1, #16\n"
"    stmia   r6!, {r0, r2, r3, ip}\n"
"    bhs     3b\n"
"4:\n"
"    adds    r1, r1, #16\n"
"    beq     .Lu_seq\n"
"    sub     r11, r6, #2\n"
".Lu_mat_byte:\n"
"    ldrb    r0, [r11], #1\n"
"    subs    r1, r1, #1\n"
"    strb    r0, [r6], #1\n"
"    bne     .Lu_mat_byte\n"
"    b       .Lu_seq\n"

".Lu_mat_long:\n"
"    cmp     r2, #4\n"
"    beq     .Lu_mat_rle4\n"
"    cmp     r2, r1\n"
"    blo     .Lu_mat_ovl\n"
"    mov     r0, r6\n"
"    mov     r2, r1\n"
"    mov     r1, r11\n"
"    add     r6, r6, r2\n"
"    bl      lz4s_copy_arm\n"
"    b       .Lu_seq\n"

".Lu_mat_rle4:\n"
"    ldrb    r0, [r11]\n"
"    ldrb    r2, [r11, #1]\n"
"    ldrb    r3, [r11, #2]\n"
"    ldrb    ip, [r11, #3]\n"
"    orr     r0, r0, r2, lsl #8\n"
"    orr     r0, r0, r3, lsl #16\n"
"    orr     r0, r0, ip, lsl #24\n"
"    ands    r3, r6, #3\n"
"    beq     1f\n"
"    rsb     r3, r3, #4\n"
"    sub     r1, r1, r3\n"
"0:\n"
"    strb    r0, [r6], #1\n"
"    mov     r0, r0, ror #8\n"
"    subs    r3, r3, #1\n"
"    bne     0b\n"
"1:\n"
"    mov     r2, r0\n"
"    mov     r3, r0\n"
"    mov     ip, r0\n"
"    subs    r1, r1, #16\n"
"    blo     3f\n"
"2:\n"
"    subs    r1, r1, #16\n"
"    stmia   r6!, {r0, r2, r3, ip}\n"
"    bhs     2b\n"
"3:\n"
"    adds    r1, r1, #16\n"
"    beq     .Lu_seq\n"
"    sub     r11, r6, #4\n"
"    b       .Lu_mat_4b\n"

".Lu_mat_ovl:\n"
"    eor     r0, r6, r11\n"
"    tst     r0, #3\n"
"    bne     .Lu_mat_4b\n"
"    ands    r3, r6, #3\n"
"    beq     1f\n"
"    rsb     r3, r3, #4\n"
"    sub     r1, r1, r3\n"
"0:\n"
"    ldrb    r0, [r11], #1\n"
"    subs    r3, r3, #1\n"
"    strb    r0, [r6], #1\n"
"    bne     0b\n"
"1:\n"
"    subs    r1, r1, #4\n"
"    blo     3f\n"
"2:\n"
"    ldr     r0, [r11], #4\n"
"    subs    r1, r1, #4\n"
"    str     r0, [r6], #4\n"
"    bhs     2b\n"
"3:\n"
"    adds    r1, r1, #4\n"
"    beq     .Lu_seq\n"
"    b       .Lu_mat_byte\n"

".Lu_done:\n"
"    ldr     r0, [sp, #0]\n"
"    cmp     r0, #0\n"
"    beq     1f\n"
"    ldr     r1, [sp, #4]\n"
"    sub     r2, r6, r1\n"
"    bic     r2, r2, #15\n"
"    cmp     r2, #0\n"
"    beq     1f\n"
"    mov     r2, r2, lsr #4\n"
"    bl      lz4s_xxh_arm\n"
"1:\n"
"    sub     r0, r6, r8\n"
"    add     sp, sp, #16\n"
"    pop     {r4-r11, ip, pc}\n"
".Lu_err:\n"
"    mvn     r0, #0\n"
"    add     sp, sp, #16\n"
"    pop     {r4-r11, ip, pc}\n"

/* uint32_t lz4s_pack_block_arm(const uint8_t *s, uint32_t n, uint8_t *d, uint32_t *table, xxh *sum)
 * Stack frame (8-byte aligned): push {r4-r11, ip, lr} (40 B) + sub sp, #32 => arg5 at [sp+40] before sub.
 * Locals: [sp+0]=n, [sp+4]=d, [sp+8]=limit, [sp+12]=hashed, [sp+16]=oe, [sp+20]=sum, [sp+24]=mlimit. */
"    .global lz4s_pack_block_arm\n"
"    .type lz4s_pack_block_arm, %function\n"
"    .p2align 5\n"
"lz4s_pack_block_arm:\n"
"    push    {r4-r11, ip, lr}\n"
"    ldr     ip, [sp, #40]\n"
"    sub     sp, sp, #32\n"
"    str     r1, [sp, #0]\n"
"    str     r2, [sp, #4]\n"
"    add     r4, r2, r1\n"
"    str     r4, [sp, #16]\n"
"    str     ip, [sp, #20]\n"
"    mov     r4, #0\n"
"    str     r4, [sp, #12]\n"
/* Zero uint32_t table[512] (2048 B) via 4-word stmia */
"    mov     r4, r3\n"
"    mov     r5, #0\n"
"    mov     r6, #0\n"
"    mov     r7, #0\n"
"    mov     r8, #0\n"
"    mov     r9, #2048\n"
"1:\n"
"    subs    r9, r9, #16\n"
"    stmia   r4!, {r5-r8}\n"
"    bne     1b\n"
"    ldr     r4, [sp, #0]\n"
"    mov     r9, r2\n"                   /* o = d */
"    mov     r2, r3\n"                   /* table */
"    ldr     r3, .Lxxh_p1\n"             /* P1 */
"    mov     r10, #0\n"                  /* anchor = 0 */
"    sub     r11, r4, #5\n"
"    str     r11, [sp, #24]\n"           /* mlimit */
"    sub     r4, r4, #12\n"
"    bic     r4, r4, #3\n"
"    str     r4, [sp, #8]\n"             /* limit */
"    mov     r1, #4\n"                   /* i = 4 */

".Lp_tile:\n"
"    ldr     r6, [sp, #12]\n"
"    ldr     r7, [sp, #0]\n"
"    add     r8, r6, #2048\n"
"    cmp     r8, r7\n"
"    movhi   r8, r7\n"
"    bic     r8, r8, #15\n"
"    subs    ip, r8, r6\n"
"    bls     .Lp_tile_set\n"
"    str     r8, [sp, #12]\n"
"    push    {r0-r3}\n"
"    ldr     r4, [sp, #36]\n"            /* sum (sp+20+16) */
"    add     r1, r0, r6\n"
"    mov     r0, r4\n"
"    mov     r2, ip, lsr #4\n"
"    bl      lz4s_xxh_arm\n"
"    pop     {r0-r3}\n"
".Lp_tile_set:\n"
"    ldr     r6, [sp, #12]\n"
"    ldr     r7, [sp, #0]\n"
"    ldr     r4, [sp, #8]\n"
"    bic     r8, r7, #15\n"
"    cmp     r6, r8\n"
"    beq     1f\n"
"    subs    r6, r6, #16\n"
"    movlo   r6, #0\n"
"    cmp     r6, r4\n"
"    movlo   r4, r6\n"
"1:\n"
"    mov     r5, #32\n"
"    cmp     r1, r4\n"
"    bhi     .Lp_tile_next\n"

/* Tagged 4-byte-stride probe loop: 0 load-use stalls, 0 s[h] loads on tag misses. */
"    .p2align 5\n"
".Lp_probe:\n"
"    ldr     r6, [r0, r1]\n"
"    mov     ip, r5, lsr #5\n"
"    cmp     r6, #0\n"
"    beq     .Lp_zero\n"
"    mul     r7, r3, r6\n"
"    mov     r8, r7, lsr #23\n"
"    ldr     r11, [r2, r8, lsl #2]\n"
"    bic     r7, r7, #0xFF\n"
"    orr     r7, r1, r7, lsl #8\n"
"    str     r7, [r2, r8, lsl #2]\n"
"    eor     r8, r11, r7\n"
"    movs    r8, r8, lsr #16\n"
"    beq     .Lp_tag_hit\n"
"    add     r5, r5, #1\n"
"    add     r1, r1, ip, lsl #2\n"
"    cmp     r1, r4\n"
"    bls     .Lp_probe\n"

".Lp_tile_next:\n"
"    ldr     r6, [sp, #12]\n"
"    ldr     r7, [sp, #0]\n"
"    bic     r8, r7, #15\n"
"    cmp     r6, r8\n"
"    blo     .Lp_tile\n"
"    ldr     r8, [sp, #8]\n"
"    cmp     r1, r8\n"
"    bls     .Lp_tile_set\n"
"    b       .Lp_finish\n"

".Lp_tag_hit:\n"
"    mov     r7, r11, lsl #16\n"
"    mov     r7, r7, lsr #16\n"
"    ldr     r8, [r0, r7]\n"
"    add     r5, r5, #1\n"
"    cmp     r8, r6\n"
"    beq     .Lp_match\n"
"    add     r1, r1, ip, lsl #2\n"
"    cmp     r1, r4\n"
"    bls     .Lp_probe\n"
"    b       .Lp_tile_next\n"

".Lp_zero:\n"
"    ldr     r11, [sp, #24]\n"
"    sub     r7, r1, #1\n"
"    ldrb    r8, [r0, r7]\n"
"    add     r6, r1, #4\n"
"    cmp     r8, #0\n"
"    bne     .Lp_zero_aligned\n"
".Lp_zero_scan:\n"
"    add     ip, r6, #16\n"
"    cmp     ip, r11\n"
"    bhi     2f\n"
"    push    {r2, r3, r4, r5}\n"
"    add     r2, r0, r6\n"
"    sub     r3, r11, #16\n"
"    add     r3, r0, r3\n"
"1:\n"
"    ldmia   r2!, {r4, r5, r8, ip}\n"
"    orr     r4, r4, r5\n"
"    orr     r8, r8, ip\n"
"    orrs    r4, r4, r8\n"
"    bne     11f\n"
"    cmp     r2, r3\n"
"    bls     1b\n"
"    sub     r6, r2, r0\n"
"    pop     {r2, r3, r4, r5}\n"
"    b       2f\n"
"11:\n"
"    sub     r2, r2, #16\n"
"    sub     r6, r2, r0\n"
"    pop     {r2, r3, r4, r5}\n"
"2:\n"
"    add     ip, r6, #4\n"
"    cmp     ip, r11\n"
"    bhi     3f\n"
"    ldr     r8, [r0, r6]\n"
"    cmp     r8, #0\n"
"    addeq   r6, r6, #4\n"
"    beq     2b\n"
"3:\n"
"    cmp     r6, r11\n"
"    bhs     4f\n"
"    ldrb    r8, [r0, r6]\n"
"    cmp     r8, #0\n"
"    addeq   r6, r6, #1\n"
"    beq     3b\n"
"4:\n"
"    sub     r8, r6, r1\n"
"    b       .Lp_emit\n"

".Lp_zero_aligned:\n"
"    add     ip, r1, #8\n"
"    cmp     ip, r11\n"
"    bhi     .Lp_zero_hash\n"
"    ldr     r8, [r0, r6]\n"
"    cmp     r8, #0\n"
"    bne     .Lp_zero_hash\n"
"    mov     r7, r1\n"
"    add     r1, r1, #1\n"
"    add     r6, r7, #8\n"
"    b       .Lp_zero_scan\n"

".Lp_zero_hash:\n"
"    ldr     r11, [r2]\n"
"    str     r1, [r2]\n"
"    movs    r8, r11, lsr #16\n"
"    bne     1f\n"
"    ldr     r8, [r0, r11]\n"
"    cmp     r8, #0\n"
"    moveq   r7, r11\n"
"    beq     .Lp_match\n"
"1:\n"
"    mov     ip, r5, lsr #5\n"
"    add     r5, r5, #1\n"
"    add     r1, r1, ip, lsl #2\n"
"    cmp     r1, r4\n"
"    bls     .Lp_probe\n"
"    b       .Lp_tile_next\n"

".Lp_match:\n"
"    ldr     r11, [sp, #24]\n"
"1:\n"
"    cmp     r1, r10\n"
"    cmpne   r7, #0\n"
"    beq     2f\n"
"    sub     r6, r1, #1\n"
"    sub     r8, r7, #1\n"
"    ldrb    r6, [r0, r6]\n"
"    ldrb    r8, [r0, r8]\n"
"    cmp     r6, r8\n"
"    subeq   r1, r1, #1\n"
"    subeq   r7, r7, #1\n"
"    beq     1b\n"
"2:\n"
"    add     r6, r1, #4\n"
"    add     r8, r7, #4\n"
"3:\n"
"    tst     r6, #3\n"
"    beq     4f\n"
"    cmp     r6, r11\n"
"    bhs     6f\n"
"    ldrb    r5, [r0, r6]\n"
"    ldrb    ip, [r0, r8]\n"
"    cmp     r5, ip\n"
"    bne     6f\n"
"    add     r6, r6, #1\n"
"    add     r8, r8, #1\n"
"    b       3b\n"
"4:\n"
"    add     ip, r6, #4\n"
"    cmp     ip, r11\n"
"    bhi     5f\n"
"    ldr     r5, [r0, r6]\n"
"    ldr     ip, [r0, r8]\n"
"    cmp     r5, ip\n"
"    bne     5f\n"
"    add     r6, r6, #4\n"
"    add     r8, r8, #4\n"
"    b       4b\n"
"5:\n"
"    cmp     r6, r11\n"
"    bhs     6f\n"
"    ldrb    r5, [r0, r6]\n"
"    ldrb    ip, [r0, r8]\n"
"    cmp     r5, ip\n"
"    bne     6f\n"
"    add     r6, r6, #1\n"
"    add     r8, r8, #1\n"
"    b       5b\n"
"6:\n"
"    sub     r8, r6, r1\n"

".Lp_emit:\n"
"    ldr     r5, [sp, #12]\n"
"    cmp     r6, r5\n"
"    bls     .Lp_emit_go\n"
"    sub     ip, r6, #1\n"
"    mov     ip, ip, lsr #11\n"
"    add     ip, ip, #1\n"
"    mov     ip, ip, lsl #11\n"
"    ldr     r4, [sp, #0]\n"
"    cmp     ip, r4\n"
"    movhi   ip, r4\n"
"    bic     ip, ip, #15\n"
"    subs    r4, ip, r5\n"
"    bls     .Lp_emit_go\n"
"    str     ip, [sp, #12]\n"
"    push    {r0-r3, r6-r8, ip}\n"       /* 8 regs = 32 B, keeps SP 8-byte aligned */
"    ldr     r0, [sp, #52]\n"            /* sum (sp+20+32) */
"    ldr     r1, [sp, #0]\n"
"    add     r1, r1, r5\n"
"    mov     r2, r4, lsr #4\n"
"    bl      lz4s_xxh_arm\n"
"    pop     {r0-r3, r6-r8, ip}\n"
".Lp_emit_go:\n"
"    sub     r5, r1, r10\n"
"    add     ip, r9, r5\n"
"    add     ip, ip, r5, lsr #8\n"
"    add     ip, ip, r8, lsr #8\n"
"    add     ip, ip, #10\n"
"    ldr     r4, [sp, #16]\n"
"    cmp     ip, r4\n"
"    bhs     .Lp_overflow\n"
"    cmp     r5, #15\n"
"    movlo   r4, r5\n"
"    movhs   r4, #15\n"
"    sub     ip, r8, #4\n"
"    cmp     ip, #15\n"
"    movlo   r11, ip\n"
"    movhs   r11, #15\n"
"    orr     r4, r11, r4, lsl #4\n"
"    strb    r4, [r9], #1\n"
"    cmp     r5, #15\n"
"    blo     2f\n"
"    sub     r4, r5, #15\n"
"    mov     r11, #255\n"
"1:\n"
"    cmp     r4, #255\n"
"    blo     11f\n"
"    strb    r11, [r9], #1\n"
"    sub     r4, r4, #255\n"
"    b       1b\n"
"11:\n"
"    strb    r4, [r9], #1\n"
"2:\n"
"    cmp     r5, #0\n"
"    beq     4f\n"
"    cmp     r5, #16\n"
"    bhs     3f\n"
"    add     r4, r0, r10\n"
"    subs    r5, r5, #4\n"
"    blo     22f\n"
"21:\n"
"    ldrb    r11, [r4], #1\n"
"    ldrb    ip, [r4], #1\n"
"    strb    r11, [r9], #1\n"
"    ldrb    r11, [r4], #1\n"
"    strb    ip, [r9], #1\n"
"    ldrb    ip, [r4], #1\n"
"    strb    r11, [r9], #1\n"
"    subs    r5, r5, #4\n"
"    strb    ip, [r9], #1\n"
"    bhs     21b\n"
"22:\n"
"    adds    r5, r5, #4\n"
"    beq     4f\n"
"23:\n"
"    ldrb    r11, [r4], #1\n"
"    subs    r5, r5, #1\n"
"    strb    r11, [r9], #1\n"
"    bne     23b\n"
"    b       4f\n"
"3:\n"
"    push    {r0-r3, r6-r8, ip}\n"
"    add     r1, r0, r10\n"
"    mov     r0, r9\n"
"    mov     r2, r5\n"
"    add     r9, r9, r5\n"
"    bl      lz4s_copy_arm\n"
"    pop     {r0-r3, r6-r8, ip}\n"
"4:\n"
"    sub     r4, r1, r7\n"
"    strb    r4, [r9], #1\n"
"    mov     r4, r4, lsr #8\n"
"    strb    r4, [r9], #1\n"
"    sub     r4, r8, #4\n"
"    cmp     r4, #15\n"
"    blo     6f\n"
"    sub     r4, r4, #15\n"
"    mov     r11, #255\n"
"5:\n"
"    cmp     r4, #255\n"
"    blo     55f\n"
"    strb    r11, [r9], #1\n"
"    sub     r4, r4, #255\n"
"    b       5b\n"
"55:\n"
"    strb    r4, [r9], #1\n"
"6:\n"
"    mov     r10, r6\n"
"    add     r1, r6, #3\n"
"    bic     r1, r1, #3\n"
"    ldr     r4, [sp, #8]\n"
"    cmp     r1, r4\n"
"    bhi     .Lp_tile_next\n"
"    sub     r6, r1, #4\n"
"    ldr     r7, [r0, r6]\n"
"    mul     r8, r3, r7\n"
"    mov     r7, r8, lsr #23\n"
"    bic     r8, r8, #0xFF\n"
"    orr     r8, r6, r8, lsl #8\n"
"    str     r8, [r2, r7, lsl #2]\n"
"    b       .Lp_tile_set\n"

".Lp_overflow:\n"
"    ldr     r6, [sp, #12]\n"
"    ldr     r7, [sp, #0]\n"
"    bic     r8, r7, #15\n"
"    subs    ip, r8, r6\n"
"    bls     1f\n"
"    ldr     r4, [sp, #20]\n"
"    add     r1, r0, r6\n"
"    mov     r0, r4\n"
"    mov     r2, ip, lsr #4\n"
"    bl      lz4s_xxh_arm\n"
"1:\n"
"    mov     r0, #0\n"
"    add     sp, sp, #32\n"
"    pop     {r4-r11, ip, pc}\n"

".Lp_finish:\n"
"    ldr     r7, [sp, #0]\n"
"    sub     r5, r7, r10\n"
"    add     ip, r9, r5\n"
"    add     ip, ip, r5, lsr #8\n"
"    add     ip, ip, #4\n"
"    ldr     r4, [sp, #16]\n"
"    cmp     ip, r4\n"
"    bhs     1f\n"
"    cmp     r5, #15\n"
"    movlo   r4, r5\n"
"    movhs   r4, #15\n"
"    lsl     r4, r4, #4\n"
"    strb    r4, [r9], #1\n"
"    cmp     r5, #15\n"
"    blo     3f\n"
"    sub     r4, r5, #15\n"
"    mov     r11, #255\n"
"2:\n"
"    cmp     r4, #255\n"
"    blo     22f\n"
"    strb    r11, [r9], #1\n"
"    sub     r4, r4, #255\n"
"    b       2b\n"
"22:\n"
"    strb    r4, [r9], #1\n"
"3:\n"
"    add     r1, r0, r10\n"
"    mov     r0, r9\n"
"    mov     r2, r5\n"
"    add     r9, r9, r5\n"
"    bl      lz4s_copy_arm\n"
"    ldr     r4, [sp, #4]\n"
"    sub     r0, r9, r4\n"
"    add     sp, sp, #32\n"
"    pop     {r4-r11, ip, pc}\n"
"1:\n"
"    mov     r0, #0\n"
"    add     sp, sp, #32\n"
"    pop     {r4-r11, ip, pc}\n"
);

#endif /* __arm__ && !__thumb__ */

static void xxh_add(xxh *x, const uint8_t *p, uint32_t n)
{
    x->n += n;
    if (x->rest_n) {
        uint32_t take = 16u - x->rest_n;
        if (n < take) {
            memcpy(x->rest + x->rest_n, p, n);
            x->rest_n += n;
            return;
        }
        memcpy(x->rest + x->rest_n, p, take);
        p += take;
        n -= take;
        x->rest_n = 0;
#if defined(__arm__) && !defined(__thumb__)
        lz4s_xxh_arm(x->v, (const uint32_t *) (const void *) x->rest, 1u);
#else
        uint32_t w0 = rd32(x->rest), w1 = rd32(x->rest + 4), w2 = rd32(x->rest + 8), w3 = rd32(x->rest + 12);
        x->v[0] = ROL(x->v[0] + w0 * P2, 13) * P1;
        x->v[1] = ROL(x->v[1] + w1 * P2, 13) * P1;
        x->v[2] = ROL(x->v[2] + w2 * P2, 13) * P1;
        x->v[3] = ROL(x->v[3] + w3 * P2, 13) * P1;
#endif
    }
    if (n >= 16u) {
        if (((uintptr_t) p & 3u) == 0) {
#if defined(__arm__) && !defined(__thumb__)
            uint32_t n16 = n >> 4;
            lz4s_xxh_arm(x->v, (const uint32_t *) (const void *) p, n16);
            p += n16 << 4;
            n &= 15u;
#else
            uint32_t a = x->v[0], b = x->v[1], c = x->v[2], d = x->v[3];
            for (; n >= 16u; n -= 16u, p += 16) {
                uint32_t w[4];
                memcpy(w, __builtin_assume_aligned(p, 4), 16);   /* (little-endian, as everything NDSpire runs on) */
                a = ROL(a + w[0] * P2, 13) * P1;
                b = ROL(b + w[1] * P2, 13) * P1;
                c = ROL(c + w[2] * P2, 13) * P1;
                d = ROL(d + w[3] * P2, 13) * P1;
            }
            x->v[0] = a; x->v[1] = b; x->v[2] = c; x->v[3] = d;
#endif
        } else {
            uint32_t a = x->v[0], b = x->v[1], c = x->v[2], d = x->v[3];
            for (; n >= 16u; n -= 16u, p += 16) {
                a = ROL(a + rd32(p) * P2, 13) * P1;
                b = ROL(b + rd32(p + 4) * P2, 13) * P1;
                c = ROL(c + rd32(p + 8) * P2, 13) * P1;
                d = ROL(d + rd32(p + 12) * P2, 13) * P1;
            }
            x->v[0] = a; x->v[1] = b; x->v[2] = c; x->v[3] = d;
        }
    }
    if (n) {
        memcpy(x->rest, p, n);
        x->rest_n = n;
    }
}

static uint32_t xxh_end(const xxh *x)
{
    const uint8_t *p = x->rest;
    uint32_t h = x->n >= 16 ? ROL(x->v[0], 1) + ROL(x->v[1], 7) + ROL(x->v[2], 12) + ROL(x->v[3], 18) : P5, n = x->rest_n;
    h += x->n;
    for (; n >= 4; n -= 4, p += 4) h = ROL(h + rd32(p) * P3, 17) * P4;
    for (; n; n--, p++) h = ROL(h + *p * P5, 11) * P1;
    h = (h ^ h >> 15) * P2;
    h = (h ^ h >> 13) * P3;
    return h ^ h >> 16;
}

uint32_t lz4s_xxh32(const void *data, uint32_t n)
{
    xxh x;
    xxh_start(&x);
    xxh_add(&x, data, n);
    return xxh_end(&x);
}

static uint8_t *put_length(uint8_t *o, uint32_t v)
{
    for (; v >= 255; v -= 255) *o++ = 255;
    *o++ = (uint8_t) v;
    return o;
}

/* All-zero block (n >= 32, n <= LZ4S_BLOCK): 1 literal zero + (n - 6) match at back=1 + 5 trailing literal zeros. */
static uint32_t pack_all_zero(uint32_t n, uint8_t *d)
{
    uint8_t *o = d;
    uint32_t ml = n - 6u;
    *o++ = (1u << 4) | 15u;
    *o++ = 0;
    *o++ = 1;
    *o++ = 0;
    o = put_length(o, ml - (MIN_MATCH + 15u));
    *o++ = (5u << 4);
    o[0] = o[1] = o[2] = o[3] = o[4] = 0;
    return (uint32_t) (o + 5 - d);
}

/* s (4-byte aligned, n <= LZ4S_BLOCK, sum->rest_n == 0) packed into d; 0 when >= n. Also updates sum. */
static uint32_t pack_block(const uint8_t *s, uint32_t n, uint8_t *d, uint32_t *table, xxh *sum)
{
    if (n <= 24u) {
        xxh_add(sum, s, n);
        return 0;
    }
    const uint32_t *sw = (const uint32_t *) (const void *) s;
    if (n >= 32u && sw[0] == 0 && sw[1] == 0 && (n & 15u) == 0) {
#if defined(__arm__) && !defined(__thumb__)
        if (lz4s_all_zero_arm(sw, n >> 4)) {
            sum->n += n;
            lz4s_xxh_zero_arm(sum->v, n >> 4);
            return pack_all_zero(n, d);
        }
#else
        uint32_t words = n >> 2, j = 2;
        while (j < words && sw[j] == 0) j++;
        if (j == words) {
            uint32_t n16 = n >> 4;
            uint32_t a = sum->v[0], b = sum->v[1], c = sum->v[2], dv = sum->v[3];
            sum->n += n;
            while (n16--) {
                a = ROL(a, 13) * P1;
                b = ROL(b, 13) * P1;
                c = ROL(c, 13) * P1;
                dv = ROL(dv, 13) * P1;
            }
            sum->v[0] = a; sum->v[1] = b; sum->v[2] = c; sum->v[3] = dv;
            return pack_all_zero(n, d);
        }
#endif
    }

#if defined(__arm__) && !defined(__thumb__)
    uint32_t k = lz4s_pack_block_arm(s, n, d, table, sum);
    sum->n += n & ~15u;
    if (n & 15u) xxh_add(sum, s + (n & ~15u), n & 15u);
    return k;
#else
    xxh_add(sum, s, n);
    uint8_t *o = d, *const end = d + n;
    uint32_t lit = 0, i = 4;
    memset(table, 0, HASH_SIZE * sizeof *table);
    const uint32_t last = (n - MATCH_LIMIT) & ~3u, tail = n - LAST_LITERALS;
    uint32_t tries = 0;
    while (i <= last) {
        uint32_t w;
        memcpy(&w, s + i, 4);
        uint32_t from, len;
        if (w == 0 && (s[i - 1] == 0 || (i + 8u <= tail && rd32(s + i + 4) == 0))) {
            uint32_t e;
            if (s[i - 1] == 0) { from = i - 1; e = i + 4; }
            else { from = i; i++; e = from + 8; }
            while (e + 4 <= tail) {
                uint32_t z;
                memcpy(&z, s + e, 4);
                if (z) break;
                e += 4;
            }
            while (e < tail && !s[e]) e++;
            len = e - i;
        } else {
            uint32_t hv = w * P1;
            uint32_t slot = hv >> (32 - HASH_BITS);
            uint32_t ent = table[slot];
            uint32_t nent = ((hv & ~0xFFu) << 8) | i;
            table[slot] = nent;
            if (((ent ^ nent) >> 16) != 0) {
                i += 4u + ((tries++ >> ACC_SHIFT) << 2);
                continue;
            }
            from = ent & 0xFFFFu;
            uint32_t wf;
            memcpy(&wf, s + from, 4);
            if (wf != w) {
                i += 4u + ((tries++ >> ACC_SHIFT) << 2);
                continue;
            }
            while (i > lit && from && s[i - 1] == s[from - 1]) { i--; from--; }
            uint32_t p = i + 4, q = from + 4;
            while ((p & 3u) && p < tail && s[p] == s[q]) { p++; q++; }
            while (p + 4 <= tail) {
                uint32_t wp, wq;
                memcpy(&wp, s + p, 4);
                memcpy(&wq, s + q, 4);
                if (wp != wq) break;
                p += 4; q += 4;
            }
            while (p < tail && s[p] == s[q]) { p++; q++; }
            len = p - i;
        }
        tries = 0;
        uint32_t nl = i - lit, ml = len - MIN_MATCH;
        if (o + nl + (nl >> 8) + (ml >> 8) + 10u >= end) return 0;
        *o++ = (uint8_t) ((nl < 15 ? nl : 15) << 4 | (ml < 15 ? ml : 15));
        if (nl >= 15) o = put_length(o, nl - 15);
        memcpy(o, s + lit, nl);
        o += nl;
        *o++ = (uint8_t) (i - from);
        *o++ = (uint8_t) ((i - from) >> 8);
        if (ml >= 15) o = put_length(o, ml - 15);
        i += len;
        lit = i;
        i = (i + 3u) & ~3u;
        if (i <= last) {
            uint32_t p = i - 4u, wp;
            memcpy(&wp, s + p, 4);
            uint32_t hv = wp * P1;
            table[hv >> (32 - HASH_BITS)] = ((hv & ~0xFFu) << 8) | p;
        }
    }
    uint32_t nl = n - lit;
    if (o + nl + (nl >> 8) + 4u >= end) return 0;
    *o++ = (uint8_t) ((nl < 15 ? nl : 15) << 4);
    if (nl >= 15) o = put_length(o, nl - 15);
    memcpy(o, s + lit, nl);
    return (uint32_t) (o + nl - d);
#endif
}

/* s (n bytes) unpacked into d; the length, or -1: not a block, or one of more than cap bytes. Also updates sum on success. */
static int32_t unpack_block(const uint8_t *s, uint32_t n, uint8_t *d, uint32_t cap, xxh *sum)
{
#if defined(__arm__) && !defined(__thumb__)
    xxh *tsum = (sum && sum->rest_n == 0 && (((uintptr_t) d & 3u) == 0)) ? sum : NULL;
    int32_t got = lz4s_unpack_block_arm(s, n, d, cap, tsum);
    if (got > 0 && sum) {
        if (tsum) {
            uint32_t u = (uint32_t) got;
            sum->n += u & ~15u;
            if (u & 15u) xxh_add(sum, d + (u & ~15u), u & 15u);
        } else {
            xxh_add(sum, d, (uint32_t) got);
        }
    }
    return got;
#else
    const uint8_t *const se = s + n;
    uint32_t at = 0;
    for (;;) {
        if (s >= se) return -1;
        uint32_t tok = *s++, len = tok >> 4, c;
        if (len == 15)
            do { if (s >= se || len > cap) return -1; c = *s++; len += c; } while (c == 255);
        if (len > (uint32_t) (se - s) || len > cap - at) return -1;
        memcpy(d + at, s, len);
        s += len;
        at += len;
        if (s == se) {
            if (sum) xxh_add(sum, d, at);
            return (int32_t) at;                 /* (the last one has no match) */
        }
        if (se - s < 2) return -1;
        uint32_t back = s[0] | (uint32_t) s[1] << 8;
        s += 2;
        if (!back || back > at) return -1;
        len = tok & 15u;
        if (len == 15)
            do { if (s >= se || len > cap) return -1; c = *s++; len += c; } while (c == 255);
        len += MIN_MATCH;
        if (len > cap - at) return -1;
        if (back == 1) memset(d + at, d[at - 1], len);
        else if (back >= len) memcpy(d + at, d + at - back, len);
        else for (uint32_t k = 0; k < len; k++) d[at + k] = d[at + k - back];
        at += len;
    }
#endif
}

/* ---- the file ---- */

struct lz4s_pack {
    lz4s_out out;
    void *ctx;
    xxh sum;
    uint32_t fill;              /* bytes waiting in `in` */
    uint32_t out_n;             /* partial sector (0..511) waiting in `packed` */
    uint8_t last[8];
    int begun, failed;
    uint32_t in[LZ4S_BLOCK / 4];                /* (aligned) */
    uint8_t packed[516 + LZ4S_BLOCK];           /* (4-byte aligned: follows uint32_t in[]) */
    uint32_t table[HASH_SIZE];
};

lz4s_pack *lz4s_pack_new(lz4s_out out, void *ctx)
{
    lz4s_pack *p = malloc(sizeof *p);
    if (!p) return NULL;
    memset(p, 0, offsetof(struct lz4s_pack, in));
    p->out = out;
    p->ctx = ctx;
    xxh_start(&p->sum);
    return p;
}

void lz4s_pack_free(lz4s_pack *p) { free(p); }

static int emit(lz4s_pack *p, const void *d, uint32_t n)
{
    if (!p->failed && p->out(p->ctx, d, n)) p->failed = 1;
    return p->failed ? -1 : 0;
}

/* Flush all complete 512-byte sectors from p->packed, keeping only the <512-byte tail.
 * Guarantees every downstream write (until lz4s_pack_end) is 4-byte aligned and sector-sized. */
static int flush_sectors(lz4s_pack *p, uint32_t total)
{
    uint32_t whole = total & ~511u, rem = total & 511u;
    if (whole) {
        if (emit(p, p->packed, whole)) return -1;
        if (rem) {
#if defined(__arm__) && !defined(__thumb__)
            lz4s_copy_arm(p->packed, p->packed + whole, rem);
#else
            memcpy(p->packed, p->packed + whole, rem);
#endif
        }
    }
    p->out_n = rem;
    return 0;
}

static int emit_buf(lz4s_pack *p, const uint8_t *in, uint32_t n)
{
    if (!p->begun) {
        wr32(p->packed, FRAME_MAGIC);
        p->packed[4] = descriptor[0];
        p->packed[5] = descriptor[1];
        p->packed[6] = DESCRIPTOR_CHECK;
        p->out_n = 7u;
        p->begun = 1;
    }
    if (!n) return 0;
    if (n >= 8) memcpy(p->last, in + n - 8, 8);
    else { memmove(p->last, p->last + n, 8 - n); memcpy(p->last + 8 - n, in, n); }
    uint32_t k = pack_block(in, n, p->packed + p->out_n + 4u, p->table, &p->sum);
    if (k) {
        wr32(p->packed + p->out_n, k);
        return flush_sectors(p, p->out_n + 4u + k);
    }
    wr32(p->packed + p->out_n, n | 0x80000000u);  /* (one that does not get smaller goes as it is) */
    uint32_t pos = p->out_n + 4u;
#if defined(__arm__) && !defined(__thumb__)
    lz4s_copy_arm(p->packed + pos, in, n);
#else
    memcpy(p->packed + pos, in, n);
#endif
    return flush_sectors(p, pos + n);
}

int lz4s_pack_add(lz4s_pack *p, const void *data, uint32_t n)
{
    const uint8_t *s = data;
    while (n && !p->failed) {
        if (!p->fill && n >= LZ4S_BLOCK && (((uintptr_t) s & 3u) == 0)) {
            (void) emit_buf(p, s, LZ4S_BLOCK);
            s += LZ4S_BLOCK;
            n -= LZ4S_BLOCK;
            continue;
        }
        uint32_t k = LZ4S_BLOCK - p->fill;
        if (k > n) k = n;
        memcpy((uint8_t *) p->in + p->fill, s, k);
        p->fill += k;
        s += k;
        n -= k;
        if (p->fill == LZ4S_BLOCK) {
            p->fill = 0;
            (void) emit_buf(p, (const uint8_t *) p->in, LZ4S_BLOCK);
        }
    }
    return p->failed ? -1 : 0;
}

int lz4s_pack_end(lz4s_pack *p)
{
    uint32_t n = p->fill;
    p->fill = 0;
    (void) emit_buf(p, (const uint8_t *) p->in, n);
    if (p->failed) return -1;
    uint8_t *t = p->packed + p->out_n;
    wr32(t, 0);                                  /* no more blocks */
    wr32(t + 4, xxh_end(&p->sum));
    wr32(t + 8, SKIP_MAGIC);
    wr32(t + 12, LZ4S_TAIL - 8);
    wr32(t + 16, p->sum.n);
    wr32(t + 20, 0);
    memcpy(t + 24, p->last, 8);
    uint32_t total = p->out_n + 8u + LZ4S_TAIL;
    p->out_n = 0;
    return emit(p, p->packed, total);
}

int lz4s_is_packed(const uint8_t *head, uint32_t n)
{
    return n >= 7 && rd32(head) == FRAME_MAGIC && head[4] == descriptor[0] && head[5] == descriptor[1] && head[6] == DESCRIPTOR_CHECK;
}

uint32_t lz4s_size(const uint8_t tail[LZ4S_TAIL])
{
    return rd32(tail) == SKIP_MAGIC && rd32(tail + 4) == LZ4S_TAIL - 8 && !rd32(tail + 12) ? rd32(tail + 8) : 0;
}

/* The packed file read in pieces of 64 KB (a command each): at least n bytes from its place on, in memory. */
#define WINDOW 65536u
typedef struct { lz4s_in in; void *ctx; uint32_t size, off, have, at; uint8_t *b; } rdr;

static const uint8_t *need(rdr *r, uint32_t n)
{
    if (r->have - r->at < n) {
        uint32_t keep = r->have - r->at;
        /* Keep r->b + r->have 16-byte aligned so r->in() (usbms cached_read memcpy) takes its word-aligned path. */
        uint32_t pad = (16u - (keep & 15u)) & 15u;
        if (keep && r->at != pad) {
#if defined(__arm__) && !defined(__thumb__)
            if (r->at > pad && keep <= r->at - pad) lz4s_copy_arm(r->b + pad, r->b + r->at, keep);
            else memmove(r->b + pad, r->b + r->at, keep);
#else
            memmove(r->b + pad, r->b + r->at, keep);
#endif
        }
        r->at = pad;
        r->have = pad + keep;
        uint32_t k = WINDOW;
        if (k > r->size - r->off) k = r->size - r->off;
        if (keep + k < n || r->in(r->ctx, r->off, r->b + r->have, k)) return NULL;
        r->off += k;
        r->have += k;
    }
    const uint8_t *p = r->b + r->at;
    r->at += n;
    return p;
}

int lz4s_unpack(lz4s_in in, void *in_ctx, uint32_t file_size, uint8_t *mem, uint32_t size, lz4s_out out, void *out_ctx)
{
    /* (what is kept when a piece is read: less than one block and its length, plus 16 B alignment pad) */
    uint8_t *b = malloc(16u + 4u + LZ4S_BLOCK + WINDOW), *piece = mem ? NULL : malloc(LZ4S_BLOCK);
    rdr r = { in, in_ctx, file_size, 0, 0, 0, b };
    const uint8_t *p;
    uint32_t at = 0;
    if (!b || (!mem && !piece)) { free(b); free(piece); return LZ4S_NO_MEMORY; }
    int ok = (p = need(&r, 7)) && lz4s_is_packed(p, 7);
    xxh sum;
    xxh_start(&sum);
    while (ok) {
        if (!(p = need(&r, 4))) { ok = 0; break; }
        uint32_t k = rd32(p), raw = k >> 31;
        k &= 0x7FFFFFFFu;
        if (!k && !raw) break;
        uint32_t cap = size - at < LZ4S_BLOCK ? size - at : LZ4S_BLOCK;
        uint8_t *d = mem ? mem + at : piece;
        /* (every block but the last is a whole LZ4S_BLOCK: the checksum goes on in words) */
        if (!cap || (at & (LZ4S_BLOCK - 1u)) || k > LZ4S_BLOCK || !(p = need(&r, k))) { ok = 0; break; }
        int32_t got;
        if (raw) {
            got = k <= cap ? (int32_t) k : -1;
            if (got > 0) {
#if defined(__arm__) && !defined(__thumb__)
                /* Tile 2 KB copy+hash so p stays hot in L1 D-cache and cold d is never read back from RAM. */
                for (uint32_t off = 0; off < k; ) {
                    uint32_t chunk = k - off < TILE_BYTES ? k - off : TILE_BYTES;
                    lz4s_copy_arm(d + off, p + off, chunk);
                    xxh_add(&sum, p + off, chunk);
                    off += chunk;
                }
#else
                memcpy(d, p, k);
                xxh_add(&sum, d, (uint32_t) got);
#endif
            }
        } else {
            got = unpack_block(p, k, d, cap, &sum);
        }
        if (got <= 0) { ok = 0; break; }
        at += (uint32_t) got;
        if (!mem && out(out_ctx, d, (uint32_t) got)) ok = 0;
    }
    ok = ok && at == size && (p = need(&r, 4)) && rd32(p) == xxh_end(&sum);
    free(b);
    free(piece);
    return ok ? 0 : -1;
}

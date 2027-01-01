/* Written from the ARM926EJ-S Technical Reference Manual, revision r0p5 (ARM DDI 0198E): 2.3.8 "Cache Operations Register c7"
 * (Tables 2-17, 2-18), 4.1 (the caches), 7.1.2 (self-modifying code), chapter 9 "Instruction Memory Barrier". */
#include <stdint.h>
#include "jit.h"
#include "jit_int.h"

#if defined(_TINSPIRE)
/* Code is written as data: it is in the D-cache, or the write buffer, while the instruction side fetches from memory and may
 * hold the old words. What the manual asks for before the new words may run (9.2), for the 32-byte lines (4.1) of
 * [start, start + len):
 *   1. clean each D-cache line, by address (c7, c10, 1);
 *   2. drain the write buffer (c7, c10, 4), so that the lines are in memory before anything fetches them;
 *   3. synchronize a level two memory system: none is known in the calculator (the start-up self-test would show one);
 *   4. invalidate each I-cache line, by address (c7, c5, 1);
 *   5. flush the prefetch buffer: every branch does (7.1.2), and new code is only reached by one (the return first of all).
 * It is the manual's own example for a changed instruction (9.3), over a range.
 * Out of line, in one asm block, so that the invalidate by address is in the program once: suite tns_link looks for it, and
 * the start-up self-test runs the same instructions as everything else. */
__attribute__((noinline, noclone))
void jit_write_code(void *start, unsigned len)
{
    if (!len)
        return;
    uintptr_t base = (uintptr_t)start & ~(uintptr_t)31u;
    uintptr_t end = (uintptr_t)start + len;
    uintptr_t p;
    __asm__ volatile (
        "mov %[p], %[base]\n\t"
        "1:\n\t"
        "mcr p15, 0, %[p], c7, c10, 1\n\t"
        "add %[p], %[p], #32\n\t"
        "cmp %[p], %[end]\n\t"
        "blo 1b\n\t"
        "mov %[p], #0\n\t"
        "mcr p15, 0, %[p], c7, c10, 4\n\t"
        "2:\n\t"
        "mcr p15, 0, %[base], c7, c5, 1\n\t"
        "add %[base], %[base], #32\n\t"
        "cmp %[base], %[end]\n\t"
        "blo 2b\n\t"
        : [base] "+&r" (base), [p] "=&r" (p)
        : [end] "r" (end)
        : "cc", "memory"
    );
}

/* The same for all of memory (9.3, the first example): test and clean the D-cache until it says that no line is dirty (2.3.8,
 * "Test and clean operations": the flags come from the coprocessor, Z set at the end), drain the write buffer, invalidate the
 * whole I-cache (c7, c5, 0). */
__attribute__((noinline, noclone))
void jit_flush_caches(void)
{
    uint32_t zero = 0;
    __asm__ volatile (
        "1:\n\t"
        "mrc p15, 0, r15, c7, c10, 3\n\t"   /* (r15: into the flags) */
        "bne 1b\n\t"
        "mcr p15, 0, %[z], c7, c10, 4\n\t"
        "mcr p15, 0, %[z], c7, c5, 0\n\t"
        :
        : [z] "r" (zero)
        : "cc", "memory"
    );
}
#elif JIT_NATIVE
/* arm-qemu: a user-mode qemu stops at these instructions and keeps its own translations right. A plain function that the
 * ARM926 plugin watches instead (inval=: r0 the start, r1 the length at its first instruction): a fetch from a line that was
 * written and has not come through here counts as stale (tools/calc_speed/arm926.c). */
__attribute__((noinline, noclone, noipa))
void jit_write_code(void *start, unsigned len)
{
    __asm__ volatile ("" : : "r" (start), "r" (len) : "memory");
}

void jit_flush_caches(void)
{
}
#else
void jit_write_code(void *start, unsigned len)
{
    (void)start;
    (void)len;
}

void jit_flush_caches(void)
{
}
#endif

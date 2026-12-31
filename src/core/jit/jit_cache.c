/* Written from the ARM926EJ-S Technical Reference Manual (ARM DDI 0198E, sections 2.3.13 & 4.2). */
#include <stdint.h>
#include "jit.h"
#include "jit_int.h"

#if defined(_TINSPIRE)
/* ARM926EJ-S Harvard caches: 32-byte line length (TRM 4.2).
 * Clean each D-cache line covering [start, start + len) by MVA, drain the write buffer
 * so cleaned lines reach memory before any instruction fetch refills the I-cache, then
 * invalidate each corresponding I-cache line by MVA (TRM 2.3.13, Table 2-15).
 * Kept out of line inside a single asm block so the per-line I-cache invalidate
 * (mcr p15, 0, Rd, c7, c5, 1) appears exactly once in the binary (tns_link). */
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

/* Whole-cache maintenance (TRM 2.3.13 "Test and clean entire DCache"):
 * loop MRC p15, 0, r15, c7, c10, 3 until Z=1, drain the write buffer,
 * then invalidate the entire I-cache. */
__attribute__((noinline, noclone))
void jit_flush_caches(void)
{
    uint32_t zero = 0;
    __asm__ volatile (
        "1:\n\t"
        "mrc p15, 0, r15, c7, c10, 3\n\t"
        "bne 1b\n\t"
        "mcr p15, 0, %[z], c7, c10, 4\n\t"
        "mcr p15, 0, %[z], c7, c5, 0\n\t"
        :
        : [z] "r" (zero)
        : "cc", "memory"
    );
}
#elif JIT_NATIVE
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

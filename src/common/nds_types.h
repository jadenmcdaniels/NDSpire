/* Platform helpers shared by every build (host, arm-qemu, calculator).
 * Fixed-width types only; the ARM builds define __INT32_TYPE__ as int (mk/arm-qemu.mk). */
#ifndef NDS_TYPES_H
#define NDS_TYPES_H
#include <stdint.h>

/* Word load with the ARM9 rule for a misaligned address: the aligned word, rotated right by
 * 8 * (addr & 3). On the calculator (ARM926, U=0) one LDR does exactly that; on the host it is spelled
 * out. Under qemu-arm -cpu arm926 (linux-user) a misaligned LDR is NOT rotated (FINDINGS.md): only
 * aligned addresses agree between arm-qemu and the calculator, so core code must not depend on it there. */
static inline uint32_t nds_ld32_rot(const void *p)
{
#if defined(__arm__) && !defined(__thumb__) && __ARM_ARCH <= 5
    uint32_t v;
    __asm__ ("ldr %0, [%1]" : "=r" (v) : "r" (p) : "memory");
    return v;
#else
    uintptr_t a = (uintptr_t) p;
    uint32_t v = *(const uint32_t *) (a & ~(uintptr_t) 3);
    unsigned r = (unsigned) (a & 3) * 8;
    return r ? (v >> r) | (v << (32 - r)) : v;
#endif
}
#endif

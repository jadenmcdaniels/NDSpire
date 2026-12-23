/* join (EXP-0102): blocks that go on through the triple `Bcc +0; B +0; X`, one instruction X under the condition cc, as
 * some SDK builds expand `Xcc` (Platinum's MIi_Cpu* loops). */
#ifndef NDSPIRE_SCAN_JOIN_H
#define NDSPIRE_SCAN_JOIN_H
#include "analyze.h"
/* Code in the spare room of the fixed cold block (src/core/sram/cold_tail_*.ld): added there, it moves nothing else */
#if defined(__arm__)
#define NDS_COLD_FN __attribute__((noinline, section(".jitcold")))
#else
#define NDS_COLD_FN __attribute__((noinline))
#endif
#ifdef __cplusplus
extern "C" {
#endif
/* interp_scan_block (interp.h): as an_scan_block, but the triple's B is not the block's last record. X is any
 * instruction without a condition that neither writes the PC nor is a system record. The records are the guest's own: an
 * interpreter runs them as they are, the JIT emits X under cc (jit_emit.c jit_join_at). ARM state only. */
static inline int an_join_head(uint32_t w0, uint32_t w1) { return (w0 >> 28) < 14 && (w0 & 0x0FFFFFFFu) == 0x0A000000u && w1 == 0xEA000000u; }
static inline int an_join_body(const an_rec_t *r) { return !(r->flags & (AF_COND | AF_BRANCH | AF_SYSTEM)) && r->kind != AK_UNDEF; }
#ifdef __cplusplus
}
#endif
#endif

/* Offsets of interp_cpu_t for jit_stubs.S, generated from the struct: this file is compiled to assembly only
 * (never assembled or linked) and the build turns its "JITDEF name value" lines into $(BUILD)/gen/jit_offsets.h
 * (mk/arm-qemu.mk). The layout the stubs rely on is asserted here. */
#include <stddef.h>
#include "../cpu/interp.h"
#include "jit.h"
#include "jit_int.h"

#define D(name, val) __asm__("\nJITDEF " #name " %c0" : : "i" ((int) (val)))
#define O(f) offsetof(interp_cpu_t, f)

_Static_assert(O(r) == 0, "guest registers at [r11, #4*n]");
/* For a large Thumb table, add its size before the ARM probe. The default 2 KB
 * Thumb table fits directly in the LDR offsets alongside the CPU hot fields. */
#define ARM_LA_EXTRA (O(jit_la) + 16 * JIT_LA_TSETS + 12 < 4096 ? 0 : 16 * JIT_LA_TSETS)
_Static_assert(O(jit_la0) + sizeof(((interp_cpu_t *) 0)->jit_la0) <= 4096 && JIT_LA0_N == 128,
               "the 128 front pairs must fit the ARM9 register page");
_Static_assert(O(jit_la) + 12 < 4096, "lookaside ways must fit an LDR offset");
_Static_assert(sizeof(((interp_cpu_t *) 0)->jit_la) == 16 * JIT_LA_TOT && JIT_LA_TOT * 2 == JIT_LA_N &&
               (JIT_LA_ASETS & (JIT_LA_ASETS - 1)) == 0 && JIT_LA_ASETS >= 64 && JIT_LA_ASETS <= 1024 &&
               (JIT_LA_TSETS & (JIT_LA_TSETS - 1)) == 0 && JIT_LA_TSETS >= 64 && JIT_LA_TSETS <= 1024,
               "each lookaside set holds two pairs, with power-of-two set counts");
_Static_assert(O(jit_la) % 32 == 0, "each pair of lookaside sets shares one D-cache line");
_Static_assert(O(hit) < 256 && O(shorten) < 256 && O(tlb) < 4096 && O(jit_tail) < 4096 && O(jit_nenter) < 4096 &&
               O(dl) < 4096 && O(ev) < 4096 && O(gcycles) < 4096 && O(jit_cw) + 256 <= 4096 && O(jit_cwbase) < 4096 && O(jit_iep) < 4096 && O(noods_cpsr) < 4096 && O(refetch) < 4096 && O(snap_n) < 4096 && O(c) < 4096, "hot fields in reach");

/* step 5: the banks, reached from usr[] (beyond ldr reach of r11: the stubs add O(usr) in two parts) */
#define U(f) (O(f) - O(usr))
_Static_assert(O(usr) < 65536 && O(bank) < 4096, "the banks' base in two adds");
_Static_assert(U(und) + 8 < 256 && U(spsr_und) + 4 < 256 && U(usr) == 0, "the bank tables' byte offsets");

/* step 7: the interpreter's block hash and blocks for stub_ind_miss_0 / _1 (interp.c interp_find) */
#define IBLK(f) offsetof(interp_blk_t, f)
_Static_assert(O(htab) < 65536 && (IP_HASH & (IP_HASH - 1)) == 0 && IP_HASH <= 32768, "the hash in two adds, a power of 2");
_Static_assert(sizeof(interp_blk_t) == 44 && IBLK(key) == 0, "stub_ind_miss_0 / _1 divide by 44 (x 0xBA2E8BA3 after >> 2)");
_Static_assert(sizeof(jit_blk_t) == 16 && offsetof(jit_blk_t, code) == 0, "jit_blk_t: 16 bytes, code first");
_Static_assert(O(insns) < 4096 && O(jit_runp) < 4096 && O(jit_modep) < 4096 && O(jit_exitp) < 4096 &&
               O(jit) < 4096 && O(jit_lafast) < 4096 && O(jit_blocks) < 4096 && O(jit_nlafast) < 4096, "in reach");
/* cpu-stubs P4: stub_ind_walk's second-level lookaside */
_Static_assert(O(jit_la2) < 4096 && O(jit_nla2) < 4096 && JIT_LA2_BITS >= 8 && JIT_LA2_BITS <= 16, "the second level's fields");
/* stage 5: stub_hleret's fields */
_Static_assert(O(jit_irqok) < 4096 && O(jit_cfn[10]) < 4096 && O(jit_hlewait) < 4096 && O(tlb_n) < 4096 && O(resume) < 4096 && O(jumped) < 256 &&
               O(next_pc) < 4096 && O(jit_nhle) < 4096, "stub_hleret's fields in reach");
_Static_assert(O(arm7) / 32 == O(bank) / 32, "stub_hleret reads arm7 on the bank's line");
_Static_assert(O(jit_iobuf) < 1020 && !(O(jit_iobuf) & 3), "the LDM thunk's buffer: an add immediate from r11");
_Static_assert(O(jit_gxq) < 4096, "jit_emit.c JIO_W_GXQ's stage pointer in reach");
_Static_assert(O(jit_iod) < 4096 && O(jit_imep) < 4096 && O(jit_iep) < 4096 && O(jit_lim) < 4096 && O(gcycles) < 4096 &&
               O(noods_cpsr) < 4096, "jit_tpl_arm.S's fields in reach");
_Static_assert(O(r[12]) == 48 && O(r[13]) == 52 && O(r[14]) == 56, "guest r12-r14 at 48-56");

void jit_offsets(void)
{
    D(JO_CPSR, O(cpsr));
    D(JO_NEXT_PC, O(next_pc));
    D(JO_TLB, O(tlb));
    D(JO_LIM, O(jit_lim));
    D(JO_BUDGET, O(jit_budget));
    D(JO_SITE, O(jit_site));
    D(JO_ARG, O(jit_arg));
    D(JO_HFLAGS, O(jit_hflags));
    D(JO_GCYCLES, O(gcycles));
    D(JO_CWBASE, O(jit_cwbase));
    D(JO_CW, O(jit_cw));
    D(JO_IMEP, O(jit_imep));
    D(JO_IEP, O(jit_iep));
    D(JO_IOD, O(jit_iod));
    D(JO_GXQ, O(jit_gxq));
    D(JO_TAIL, O(jit_tail));
    D(JO_CFN_MEM, O(jit_cfn[0]));
    D(JO_CFN_FALLBACK, O(jit_cfn[1]));
    D(JO_CFN_BLOCK, O(jit_cfn[2]));
    D(JO_CFN_RUNNING, O(jit_cfn[3]));
    D(JO_CFN_TASKS, O(jit_cfn[4]));
    D(JO_CFN_SLICE, O(jit_cfn[5]));
    D(JO_CFN_AFTER, O(jit_cfn[6]));
    D(JO_CFN_MSR, O(jit_cfn[7]));
    D(JO_CFN_IOBLK, O(jit_cfn[8]));
    D(JO_CFN_IRQ, O(jit_cfn[9]));
    D(JO_CFN_HLELA, O(jit_cfn[10]));
    D(JO_IRQOK, O(jit_irqok));
    D(JO_TASK_IRQ9, INTERP_TASK_ARM9_IRQ);
    D(JO_HLEWAIT, O(jit_hlewait));
    D(JO_TLBN, O(tlb_n));
    D(JO_IRESUME, O(resume));
    D(JO_HIT, O(hit));
    D(JO_JUMPED, O(jumped));
    D(JO_NHLE, O(jit_nhle));
#ifdef IP_COUNT_INSNS
    D(JO_COUNT_INSNS, 1);   /* stage 5 step 3: the interpreter counts guest instructions (stub_run's fold test) */
#else
    D(JO_COUNT_INSNS, 0);
#endif
    D(JO_BANK, O(bank));
    D(JO_ARM7, O(arm7));   /* (stage 6: stub_hleret's 3 << arm7, on the bank's line) */
    D(JO_JIT, O(jit));
    D(JO_J_BLK, offsetof(struct jit_cpu, blk));
    D(JO_LAFAST, O(jit_lafast));
    D(JO_BLOCKS, O(jit_blocks));
    D(JO_NLAFAST, O(jit_nlafast));
    D(JO_LA2, O(jit_la2));
    D(JO_NLA2, O(jit_nla2));
    D(JO_LA2_BITS, JIT_LA2_BITS);
    D(JO_HTAB, O(htab));
    D(JO_HASH_BITS, __builtin_ctz(IP_HASH));
    D(JO_B_VALID, IBLK(valid));
    D(JO_B_EPOCH, IBLK(epoch));
    D(JO_JB_DEAD, offsetof(jit_blk_t, dead));
    D(JO_USR, O(usr));
    D(JO_U_SVC, U(svc)); D(JO_U_ABT, U(abt)); D(JO_U_IRQ, U(irq)); D(JO_U_UND, U(und));
    D(JO_U_SPSR_FIQ, U(spsr_fiq)); D(JO_U_SPSR_SVC, U(spsr_svc)); D(JO_U_SPSR_ABT, U(spsr_abt));
    D(JO_U_SPSR_IRQ, U(spsr_irq)); D(JO_U_SPSR_UND, U(spsr_und));
    D(JO_RESUME, O(jit_resume));
    D(JO_ESEEN, O(jit_eseen));
    D(JO_GP, O(jit_gp));
    D(JO_CYCP, O(jit_cycp));
    D(JO_QUANTUM, O(jit_quantum));
    D(JO_SLG, O(jit_slg));
    D(JO_OTHER, O(jit_other));
    D(JO_NHIT, O(jit_nhit));
    D(JO_NENTER, O(jit_nenter));
    D(JO_EVN, O(jit_evn));
    D(JO_MEMO_EV, O(memo_ev));
    D(JO_TASK_SPU, INTERP_TASK_SPU_SAMPLE);
    D(JO_EVDATA, O(jit_evdata));
    D(JO_TASKS, O(jit_tasks));
    D(JO_RUNP, O(jit_runp));
    D(JO_MODEP, O(jit_modep));
    D(JO_EXITP, O(jit_exitp));
    D(JO_INSNS, O(insns));
    D(JO_C, O(c));
    D(JO_DL, O(dl));
    D(JO_EV, O(ev));
    D(JO_EPOCHP, O(jit_epochp));
    D(JO_REFETCH, O(refetch));
    D(JO_SNAP_N, O(snap_n));
    D(JO_LA0, O(jit_la0));
    D(JO_LA0_N, JIT_LA0_N);
    D(JO_LA_ARM_EXTRA, ARM_LA_EXTRA);
    D(JO_LA_ARM, O(jit_la) + 16 * JIT_LA_TSETS - ARM_LA_EXTRA);
    D(JO_LA_THUMB, O(jit_la));
    D(JO_LA_ABITS, __builtin_ctz(JIT_LA_ASETS));
    D(JO_LA_TBITS, __builtin_ctz(JIT_LA_TSETS));
    D(JO_NOODS_CPSR, O(noods_cpsr));
    D(JO_DTCM_BASE, O(dtcm_base));
    D(JO_DTCM_RLEN, O(dtcm_rlen));
    D(JO_DTCM_WLEN, O(dtcm_wlen));
    D(JO_DTCM_HOST, O(dtcm_host));
}

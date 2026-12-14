/* The JIT's profiling counters (JITPROF=1 builds only: make arm-qemu JITPROF=1 -> build/jitprof; TESTING.md section
 * 19). Everything here compiles to nothing in the shipped builds. Counted only inside the measured window: the
 * first JITPROF_SKIP frames of a run (environment, default 10) are skipped, then every frame counts; the "jitprof:"
 * lines at exit give per-frame means over the window. Block entries and indirect branches are counted by the
 * translated code itself (a flag-free increment at every block's body and before every lookaside probe); the rest
 * in the C paths. */
#ifndef NDS4_JIT_PROF_H
#define NDS4_JIT_PROF_H
#ifndef JIT_PROF
#define JIT_PROF 0
#endif

enum {
    JP_SLICES, JP_SLICE_CYC,                                  /* jit_slice calls, guest cycles they ran */
    JP_END_HIT, JP_END_DIRECT, JP_END_IND, JP_END_INVAL,      /* why a slice ended: a checked entry, a checked */
    JP_END_CHIT, JP_END_SHORTEN, JP_END_INTERP,               /* direct/indirect/invalidated exit in C, a C path's hit, */
                                                              /* a store/halt/MCR (shorten), the interpreter */
    JP_STEPS, JP_STEP_RESUME, JP_STEP_STAY, JP_STEP_INTERP,   /* dispatcher turns: all, the resume fast path, */
    JP_STEP_COMPILE, JP_STEP_ENTER,                           /* T change, interpreter records, compiles, block entries */
    JP_X_HIT, JP_X_DIRECT, JP_X_INDIRECT, JP_X_RESUME, JP_X_INVAL,   /* how translated code came back */
    JP_RES_SLOW, JP_RES_SYS, JP_RES_FALL, JP_RES_BLK,         /* JX_RESUME from: a memory slow path, a C case, */
                                                              /* the interpreter, a block transfer */
    JP_LA_TFLIP, JP_LA_EMPTY, JP_LA_CONFLICT, JP_LA_OFF, JP_LA_UNALIGNED,   /* lookaside misses by reason */
    JP_SLOW_R, JP_SLOW_W, JP_SLOW_EXIT, JP_SITE_MISS,         /* slow accesses, of them leaving the block, site misses */
    JP_C_MEM, JP_C_BLOCK, JP_C_BLOCK_IO, JP_SYS, JP_FALLBACK, /* C entries: jit_c_mem, jit_c_block, C cases, interpreter */
    JP_RUN_NDS, JP_RUN_SINGLE, JP_RUN_RET,                    /* slice-loop entries, both CPUs / one */
    JP_TASKS, JP_DRV_ITER,                                    /* interp_g_tasks calls, driver iterations */
    JP_WS_BLOCKS, JP_WS_BYTES, JP_WS_LINES, JP_WS_HOT_BLOCKS, JP_WS_HOT_BYTES,   /* per-frame working set */
    JP_ENTRIES, JP_ENTRY_RECS, JP_IND_EXEC,                   /* block entries, their records, indirect branches */
    JP_THUNK,                                                 /* stage 3: I/O accesses a per-site thunk served */
    JP_HLE_RET, JP_IRQ_FAST, JP_IRQ_C,                        /* stage 5: HLE IRQ returns reaching stub_hleret (counted by
                                                               * the translated code), IRQ entries by jit_hle_irq_enter /
                                                               * by the C path */
    JP_N
};

#if JIT_PROF
#include <stdint.h>
extern int jit_prof_on;
extern uint64_t jit_prof[2][JP_N];
extern uint32_t jit_prof_ind[2];             /* incremented by the translated code before each lookaside probe */
extern uint32_t jit_prof_hle[2];             /* stage 5: ... before each stub_hleret call */
extern uint32_t *jit_prof_cnt[2];            /* [block index]: incremented at each block's body */
#define JPROF(cpu, k) do { if (jit_prof_on) jit_prof[(cpu) & 1][k]++; } while (0)
#define JPROF_ADD(cpu, k, v) do { if (jit_prof_on) jit_prof[(cpu) & 1][k] += (v); } while (0)
enum { JPT_IO, JPT_SYS, JPT_FALL, JPT_THK, JPT_BLK, JPT_N };   /* (io: the C path's accesses; thk: those per-site thunks
                                                                  * served; blk: block transfers to I/O in C) */
void jit_prof_key(int table, uint32_t key);  /* a per-key counter (I/O register, C case, fallback op) */
#define JIT_PROF_CLS 40          /* (stage 5: 32 -> 40, JC_HLERET is class 31; the block heads are class 39) */
extern uint32_t jit_prof_thk[2][1024], jit_prof_thk_key[2][1024];   /* per thunk slot: accesses (the thunk counts), io key */
extern uint64_t jit_prof_words[2][JIT_PROF_CLS][2];   /* compiled records by emitter class: count, host words */
#define JPROF_KEY(t, key) do { if (jit_prof_on) jit_prof_key(t, key); } while (0)
#else
#define JPROF(cpu, k) do { } while (0)
#define JPROF_ADD(cpu, k, v) do { } while (0)
#define JPROF_KEY(t, key) do { } while (0)
#endif
#endif

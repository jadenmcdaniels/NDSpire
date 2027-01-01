/* Sizes of the JIT's code arenas. They are heap memory, allocated by jit_attach only when the JIT is on, each
 * starting with a copy of the stubs, so `bl` from translated code always reaches them (review-jit-hw finding 2:
 * until stage 2 a .jit section of the image held them, JIT on or off). One arena per CPU: the lean profile of the
 * design (ARM9 2 MB main RAM + 256 KB other + 32 KB ITCM, ARM7 512 KB) with the three ARM9 arenas as one
 * (invalidation is per block here, never per region). */
#ifndef NDS4_JIT_CONFIG_H
#define NDS4_JIT_CONFIG_H
#ifndef JIT_ARENA9_KB
#define JIT_ARENA9_KB 2048
#endif
#ifndef JIT_ARENA7_KB
#define JIT_ARENA7_KB 512
#endif
/* ARM9 fused ARM probes first check a direct-mapped table on the hot register page. */
#define JIT_LA0_N 128
/* Two {raw PC, checked code} pairs per set. Thumb goes first so its entire table
 * and the lowest ARM sets share the SRAM pages with the ARM9 hot registers. */
#ifndef JIT_LA_ASETS
#define JIT_LA_ASETS 1024
#endif
#ifndef JIT_LA_TSETS
#define JIT_LA_TSETS 128
#endif
#define JIT_LA_TOT (JIT_LA_ASETS + JIT_LA_TSETS)
/* cpu-stubs P4: the second-level lookaside (jit.c jit_la2_slot, jit_stubs.S stub_ind_walk): 1 << JIT_LA2_BITS {raw
 * target, checked entry} pairs for the ARM9 (the ARM7 has none), direct-mapped, heap memory beside the block tables; a lookaside miss whose
 * target keeps the source state probes it (one D-cache line) before the interpreter's hash and the block tables */
#ifndef JIT_LA2_BITS
#define JIT_LA2_BITS 12
#endif
#define JIT_LA2_N (1u << JIT_LA2_BITS)
/* each arena's allocation beyond its size: 4 KB to start it on a page, and (M7) 4 KB more so that the first two pages,
 * the ones the on-chip SRAM mover takes (src/core/jit/jit.c jit_arena_start), never cross a megabyte: the frontend's
 * memory check (src/app/heapneed.c) probes these exact sizes */
#define JIT_ARENA_EXTRA (2u * 4096u)
/* st->jit_iep points at Interpreter::ie; irf lies this many bytes behind it (interp_glue.cpp irq_ptrs checks) */
#define JIT_IEP_IF 4
/* the largest block the emitter can make (bytes): the free-space check before every compile */
#define JIT_WORST_BLOCK 0x3000
#endif

/* CPU interpreter selection for builds with the M3a block interpreter (make CPU=block, -DNDS_CPU_BLOCK). The
 * headless runner sets these before nds_core_open (cpu=noods|block, lockstep=1); fe_api.h is unchanged. */
#ifndef NDS4_CPU_SELECT_H
#define NDS4_CPU_SELECT_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
extern int nds_cpu_block;      /* 1 = block interpreter (default in CPU=block builds), 0 = NooDS's interpreter */
extern int nds_lockstep;       /* 1 = run a NooDS shadow core and compare after every guest instruction */
extern int nds_lockstep_quiet; /* 1 = print only the summary and the first divergence */
/* M3c-2 (read at nds_core_open / reset): 1 = block slices (DraStic-style interleave, timing differs from NooDS),
 * 0 = NooDS's exact interleave (the default); the slice length in ARM9 cycles while both CPUs run; a block cache
 * of at most this many blocks per CPU (0 = the standard 16384 / 4096; the determinism suite uses 64) */
extern int nds_cpu_slices;
extern uint32_t nds_cpu_quantum;
extern uint32_t nds_cpu_cache_blocks;
extern int nds_cpu_litfold;         /* cpu4: 1 (default) = slice mode decodes pc-relative literal loads as constants (interp.h) */
extern int nds_cpu_cache_jit;   /* fe/polish1 (tests): -1 the block cache's sizes follow nds_cpu_jit, 0 / 1 force them */
/* M4 JIT (src/core/jit/jit.h; read at nds_core_open / reset): jit=1 runs the slices with translated code (needs
 * slices=1); the others are for the tests: an arena cap in KB, lookaside and linking off, blocks cut to N records,
 * a mask of the record classes that are translated (0 = every record through the interpreter), lockstep against a
 * shadow core running the slice interpreter */
extern int nds_cpu_jit;
extern uint32_t nds_jit_arena_kb;
extern int nds_jit_lookaside;
extern int nds_jit_la0;          /* ARM9 front cache (jitla0=0: none) */
extern int nds_jit_la2;          /* cpu-stubs P4: the second-level lookaside (jitla2=0: none) */
extern int nds_jit_link;
extern uint32_t nds_jit_max_recs;
extern int nds_jit_native;
extern int nds_jit_lockstep;
extern int nds_jit_drv;          /* M4 stage 2: 1 = the slice loops in assembler (jitdrv=0: in C) */
extern int nds_jit_x;            /* M4 stage 3: the excursion paths on (jitx=MASK; src/core/jit/jit.h JX3_*) */
extern int nds_jit_sdk;          /* sdk-leaf: NitroSDK leaves done whole (sdkleaf=MASK; src/core/jit/jit.h JSDK_*) */
extern int nds_jit_swi7;         /* dec05 arm7: the ARM7's table SWIs 0x1B / 0x1C in line (jitswi7=0: the C case) */
/* dec06 cpucuts (notes brief-dec06-cuts.md, lane cpucuts): one bit an item, default all on (headless jitcut=MASK; the
 * core's value is the calculator's: only headless_main changes it). Read when a block is translated: change it only
 * before nds_core_open. */
extern int nds_jit_cut;
#define JCUT_HALT 1      /* item 1: the ARM9's wait for interrupt (MCR c7,c0,4 / c7,c8,2) and the ARM7's HLE halt SWI in
                          * translated code (jit_emit.c emit_halt), not through jit_c_fallback */
extern int nds_jit_memreg;       /* scalar transfer optimizations (jit.h JMR_*) */
extern int nds_jit_fmt;          /* dec06 jitfmt: the block format's cuts (jitfmt=MASK; src/core/jit/jit.h JF_*); set before
                                  * nds_core_open (blocks compiled meanwhile keep their form) */
/* dec05 arm7-io (src/core/cpu/interp_glue.cpp jit_io7_*, notes brief-arm7-io.md): the ARM7's I/O register families
 * served without the C path (a direct case in jit_g_read / jit_g_write, then a per-site or family thunk), one bit a
 * family (headless jitio7=MASK; default JIO7_ALL, the core's value: only headless_main changes it). A clear bit sends
 * the family's accesses down the C path as before. Read at every access and every thunk's creation: change it only
 * before nds_core_open (a thunk made while a bit was set stays). */
extern int nds_jit_io7;
#define JIO7_SND_R   1   /* stage 1: SOUNDxCNT r8 / r16 / r32 (a family thunk), SNDCAPxCNT r8, SOUNDCNT r8 / r16 / r32 */
#define JIO7_SND_W   2   /* stage 2: the sound channels' writes w8 / w16 / w32 (a family thunk), SOUNDCNT w8 / w16 / w32,
                          * SNDCAPxCNT w8 */
#define JIO7_TMR_W   4   /* stage 3: TMxCNT_L / _H writes w16, TMxCNT w32 (a family thunk) */
#define JIO7_SPI     8   /* stage 4: SPICNT r16 / w16, SPIDATA r8 / r16 / w8 / w16 (single-register thunks) */
#define JIO7_KEYRTC 16   /* stage 5: RCNT (no register: loads 0, stores nothing) r / w any width, EXTKEYIN r8 / r16 (its
                          * stores: nothing), RTC r / w any width (single-register thunks) */
#define JIO7_DISP_W 32   /* stage 5: DISPSTAT w8 / w16 / w32 (single-register thunks) */
#define JIO7_FIFO_R 64   /* stage 5: IPCFIFORECV r32 (a single-register thunk, class 1) */
#define JIO7_AUX   128   /* issue #79: the card's save chip, AUXSPICNT r16 / w16, AUXSPIDATA r8 / r16 / w8 / w16 (single-register
                          * thunks) */
#define JIO7_ALL   255
#ifdef JIT_IO7_BISECT
/* the bisect build only (make pc|arm-qemu IO7BISECT=1, under build/io7bisect; headless jitio7skip=A[,B,C,D]): an
 * ARM7 access of any width that touches one of these addresses is not served by the lane's cases (nor by any other
 * direct case), and a family any of them falls in gets no family thunk (0 = unused) */
extern uint32_t nds_jit_io7_skip[4];
#endif
extern const char *nds_jit_map_path;   /* M4 stage 6 (qemu builds, measurement): jitmap=FILE, the arenas' blocks at detach */
/* M4 stage 6, the hot zone (src/core/jit/jit.c): pages from each arena's start for the stubs' copy and the zone after it
 * (the pages the on-chip SRAM mover is given: jit_sram_regions; jitzone=N9,N7), the plugin's model told they fill as
 * SRAM (qemu builds, measurement: jitzonefast=1), and the counts' schedule in frames (jitheat=FIRST,MAXGAP: the first
 * count FIRST frames after an attach or a flush, then gaps of 480, 960, ... up to MAXGAP (at least 60); FIRST 0: no
 * counts; MAXGAP 0: only the first) */
extern uint32_t nds_jit_zone_pages[2];
extern int nds_jit_zone_model;
extern uint32_t nds_jit_heat_first, nds_jit_heat_maxgap;
extern int nds_jit_heat_always;   /* jitheat=..,..,1: counts also with the zone's pages in normal memory */
/* zone14 (jit.c "lent zone pages"): jitlend=0 keeps the ARM7's zone its own while the audible sound HLE answers (default
 * 1: lent to the ARM9's zone); jitheattop=N: the most blocks a count ranks (default 0: JIT_HEAT_TOP 512 for a zone of its own,
 * JIT_HEAT_TOP_MAX 768 with lent pages; at most 768) */
extern int nds_jit_lend;
extern uint32_t nds_jit_heat_top;
extern uint32_t nds_jit_heat_visit;   /* cpu-census, jitheatvisit=D: a count's heat by visits (> D entries apart), 0 = entries */
extern uint32_t nds_jit_heat_lines;   /* jitheatlines=0|1: a count ranks by entries per byte, or x I-cache lines (jit_int.h jit_heat_score) */
/* debug (PC builds): evlog=FILE, the device event log (interp_glue.cpp); slicedbg=MASK slicelo= slicehi=: in slice
 * mode an access to [lo, hi) also ends the slice (MASK bit0 ARM9 stores, bit1 ARM7 stores, bit2 ARM9 loads, bit3
 * ARM7 loads) */
extern const char *nds_cpu_evlog_path;
extern uint32_t nds_cpu_slice_dbg, nds_cpu_slice_lo, nds_cpu_slice_hi;
/* per-run counters for the headless runner's summary line */
typedef struct {
    uint64_t insns[2], blocks_decoded[2], invalidations[2], invalidated_blocks[2], flushes[2], snapshots[2];
    uint64_t lockstep_compared, lockstep_divergences;
} nds_cpu_counters_t;
void nds_cpu_counters(nds_cpu_counters_t *out);
extern const char *nds_cpu_stats_path;      /* cpustats=FILE: counters written at close (IP_STATS builds: all) */
void nds_cpu_stats_dump(const char *path, uint32_t frames);
#ifdef __cplusplus
}
#endif
#endif

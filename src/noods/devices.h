/* The NooDS core's C API beyond fe_api.h (WI-2): hooks and probes the frontend, the tests and later work items
 * use. Plain C; fixed-width fields only. fe_api.h stays the only core <-> frontend contract. */
#ifndef NOODS_DEVICES_H
#define NOODS_DEVICES_H
#include <stddef.h>
#include "fe_api.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Save-type database hook (WI-5 plugs the gamedb in). Called once after the ROM is loaded, only when
 * nds_options_t.flags has NDS_OPT_SAVE_DB (off by default: M1 hash runs must match NooDS's own detection, which
 * guesses the type from the game's first save command). header: the first 0x200 ROM bytes. Returns the backup
 * memory size in bytes (0, 0x200, 0x2000, 0x8000, 0x10000, 0x20000, 0x40000, 0x80000, 0x100000, 0x800000) or -1
 * for "unknown, let NooDS detect it". The stub in place until WI-5 returns -1. */
typedef nds_save_db_fn noods_save_db_fn;
void noods_set_save_db(noods_save_db_fn fn);
int32_t noods_save_db_lookup(const uint8_t *header, uint32_t rom_size);

/* Probes. sizeof(Core) as built (bytes); the largest heap use so far (the ARM shim's arena top, 0 on PC). */
uint32_t noods_sizeof_core(void);
/* M7 level 2: the machine's allocation has a page after it (its last members, the scheduler's, are among the hottest
 * lines: the page that holds them goes to the on-chip SRAM whole, so it must lie inside the allocation);
 * noods_sizeof_core() counts it */
/* raster-mem: and after that the 3D raster's rows block (r3df.h r3df_set_rows), NOODS_ROWS_BYTES at the first 4 KB page
 * boundary after the Core (noods_rows_block): the page the old 4 KB tail guaranteed still lies inside the allocation
 * (it ends at or before the block), and the block, wherever sizeof(Core) ends in its page, does too:
 * 4096 - 1 + NOODS_ROWS_BYTES <= NOODS_CORE_TAIL */
#define NOODS_ROWS_BYTES 8192u
/* perf/core-stack: and after the rows block the core's own stack (src/core/sram/core_stack.h; DEVNOTES "core-stack"):
 * NOODS_STACK_BYTES from the block's end (a 4 KB page boundary), its top page a level-2 data page of the on-chip SRAM
 * mover (interp_glue.cpp sram_regions2, bit 1024). Its size: the deepest use measured on every scene (4,764 bytes,
 * FINDINGS Part 74, DEVNOTES "Integration r7"), with a margin and the 1 KB guard. integ/r7: 12 KB, not perf/core-stack's
 * 16 KB: the calculator's open with a 4 MB ROM cache must leave 512 KB of the player's free memory (heap_probe tj2) */
#ifndef NOODS_STACK_BYTES
#define NOODS_STACK_BYTES 12288u
#endif
/* the most a tail takes, wherever the Core ends in its page; g_core's own tail is less since integ/r7 (noods_core.cpp
 * kCoreTail: its `events` starts a page, so where it ends in its page is known when it is built) */
#define NOODS_CORE_TAIL (4096u + NOODS_ROWS_BYTES + NOODS_STACK_BYTES)
/* perf/core-stack (after perf/sram-rank a67b2a9): the open machine (the Core with the tail) lies in its allocation so
 * that its member `events` starts a 4 KB page; the allocation is this much longer (noods_core.cpp new_core) and
 * noods_sizeof_core() counts it */
#define NOODS_CORE_ALIGN 4096u
#if defined(__cplusplus)
static_assert(NOODS_ROWS_BYTES % 4096u == 0 && 4095u + NOODS_ROWS_BYTES <= NOODS_CORE_TAIL && NOODS_CORE_TAIL >= 4096u,
              "the rows block, page-aligned, and the old tail page fit in the tail");
static_assert(NOODS_STACK_BYTES % 4096u == 0 && NOODS_STACK_BYTES >= 8192u &&
              4095u + NOODS_ROWS_BYTES + NOODS_STACK_BYTES <= NOODS_CORE_TAIL, "perf/core-stack: the stack fits in the tail");
#else
_Static_assert(NOODS_ROWS_BYTES % 4096u == 0 && 4095u + NOODS_ROWS_BYTES <= NOODS_CORE_TAIL && NOODS_CORE_TAIL >= 4096u,
               "the rows block, page-aligned, and the old tail page fit in the tail");
_Static_assert(NOODS_STACK_BYTES % 4096u == 0 && NOODS_STACK_BYTES >= 8192u &&
               4095u + NOODS_ROWS_BYTES + NOODS_STACK_BYTES <= NOODS_CORE_TAIL, "perf/core-stack: the stack fits in the tail");
#endif
/* the rows block of a Core of core_bytes (sizeof(Core)) at core: its first 4 KB page boundary after the machine */
static inline uintptr_t noods_rows_block(const void *core, size_t core_bytes)
{
    return ((uintptr_t) core + core_bytes + 4095u) & ~(uintptr_t) 4095u;
}
/* perf/core-stack: the core's stack in the same tail, [noods_core_stack, + NOODS_STACK_BYTES), page-aligned; it ends
 * inside the allocation: 4095 + NOODS_ROWS_BYTES + NOODS_STACK_BYTES <= NOODS_CORE_TAIL */
static inline uintptr_t noods_core_stack(const void *core, size_t core_bytes)
{
    return noods_rows_block(core, core_bytes) + NOODS_ROWS_BYTES;
}
/* integ/r4 (raster-mem review note 1): the bytes after the machine in this Core's allocation, as noods_core.cpp new_core
 * made it: NOODS_CORE_TAIL for the open machine (g_core), 0 for every other Core (the lockstep shadows, a Core made
 * elsewhere). Level 2's region list (interp_glue.cpp sram_regions2) bounds the Core's pages by sizeof(Core) + this, never
 * by NOODS_CORE_TAIL, so a tail-less Core's scheduler page or rows block (past its allocation) never reaches the mover. */
uint32_t noods_core_tail(const void *core);
/* Bytes the M3a block interpreter allocates when a core opens (CPU=block builds; 0 otherwise): add it to
 * noods_sizeof_core() in "enough memory?" probes. nds_core_open/nds_core_reset return -3 if it cannot be had. */
uint32_t blk_heap_bytes(void);
/* fe/polish1: the interpreter's part of blk_heap_bytes for an open with the JIT on (jit = 1: the ARM9's cache is smaller,
 * interp_glue.cpp blk_maxrecs_jit9) or off, whatever nds_cpu_jit is now; without the JIT's tables (nds_jit_heap_bytes) */
uint32_t blk_heap_bytes_for(int jit);
/* M4 JIT: nds_jit_selftest_mask, NDS_JIT_NOT_BUILT, nds_log_fn, nds_core_set_log, nds_jit_info_t, nds_jit_info,
 * nds_jit_zone, nds_jit_fatal_text are now in fe_api.h (FE_API 9). Keep NooDS/test wrappers below. */
int nds_jit_selftest(void);
uint32_t nds_jit_heap_bytes(void);
uint32_t noods_heap_highwater(void);

/* Debug: read one value as the CPU would (arm7 0/1) through the real memory maps and fallbacks; tcm 1 = ARM9 data
 * access with TCM, 0 = without. size 1, 2 or 4. Used by the noods_memmap suite on a core opened without a ROM
 * game state. Returns 0xFFFFFFFF for a bad size. */
uint32_t noods_dbg_read(int arm7, uint32_t address, int size, int tcm);
void noods_dbg_write(int arm7, uint32_t address, int size, uint32_t value, int tcm);

/* Debug: write an ARM9 CP15 register (cn, cm, cp as in MCR). Used to move the TCMs in tests. */
void noods_dbg_cp15(int cn, int cm, int cp, uint32_t value);

/* Video, profiler-task and geometry stats/sizes: canonical definitions live in fe_api.h (FE_API 9). */
typedef nds_video_stats_t noods_video_stats_t;
void noods_video_stats(noods_video_stats_t *out);
int noods_prof_tasks(int on);

uint32_t nds_geom_skip_heap_bytes(void);
uint32_t nds_dl_cache_heap_bytes(void);
typedef nds_geom_stats_t noods_geom_stats_t;
void noods_geom_stats(noods_geom_stats_t *out);

#ifdef __cplusplus
}
#endif
#endif

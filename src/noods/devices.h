/* The NooDS core's C API beyond fe_api.h (WI-2): hooks and probes the frontend, the tests and later work items
 * use. Plain C; fixed-width fields only. fe_api.h stays the only core <-> frontend contract. */
#ifndef NOODS_DEVICES_H
#define NOODS_DEVICES_H
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Save-type database hook (WI-5 plugs the gamedb in). Called once after the ROM is loaded, only when
 * nds_options_t.flags has NDS_OPT_SAVE_DB (off by default: M1 hash runs must match NooDS's own detection, which
 * guesses the type from the game's first save command). header: the first 0x200 ROM bytes. Returns the backup
 * memory size in bytes (0, 0x200, 0x2000, 0x8000, 0x10000, 0x20000, 0x40000, 0x80000, 0x100000, 0x800000) or -1
 * for "unknown, let NooDS detect it". The stub in place until WI-5 returns -1. */
typedef int32_t (*noods_save_db_fn)(const uint8_t *header, uint32_t rom_size);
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
/* M4 JIT: the start-up self-test for the calculator (src/core/jit/jit.c jit_selftest_mask; review-jit-hw finding 3).
 * nds_jit_selftest_mask: 0 = code runs from heap memory as the arenas do, a word rewritten through jit_write_code
 * and through the whole-cache flush is the one that runs next, and a block entered through the stubs reaches a
 * memory stub and leaves with the guest registers and flags kept; else a mask of JST_* bits (src/core/jit/jit.h:
 * 0x001 no heap, 0x002/0x004 per-line rewrite wrong/stale, 0x008/0x010 whole-cache rewrite wrong/stale, 0x020 reach,
 * 0x040-0x400 the stub round trip). Logs "jit: self-test mask M" through the log (below). Takes under a millisecond
 * and about 170 KB of heap for that moment; needs no core and must run before a core opens with the JIT.
 * nds_jit_selftest: 1 = the mask is 0. (CPU=noods builds: mask NDS_JIT_NOT_BUILT, 0; and nds_jit_heap_bytes() 0, which
 * the frontend reads first so that such a build writes no marker: review-fejit2 N4.) */
#define NDS_JIT_NOT_BUILT 0x80000000u   /* no JIT in this build: not a JST_* bit (those are 0x001-0x800, src/core/jit/jit.h) */
uint32_t nds_jit_selftest_mask(void);
int nds_jit_selftest(void);
/* M4 JIT for the frontend's "enough memory?" probe: the heap a core's open takes for the JIT with jit=1 and
 * slices=1 (the arenas, ARM9 2 MB + ARM7 512 KB, and their tables). blk_heap_bytes() includes it only while
 * nds_cpu_jit is set, so set the switches before probing, or add this. (CPU=noods: 0.) */
uint32_t nds_jit_heap_bytes(void);
/* The core's log: each call gets one line of text without a newline. NULL (the default) = stderr. The JIT's fatal
 * error (before its abort()), its attach line (the arenas' addresses) and the self-test's result go through it
 * (review-jit-hw finding 5). */
typedef void (*nds_log_fn)(const char *line);
void nds_core_set_log(nds_log_fn fn);
/* M4 JIT state of the open core, for the frontend's log at game close (review-jit-hw "what to log"). 0 = filled; -1
 * = no core open or no JIT (fatal still filled). Counters are since the core opened (32-bit, wrapping). */
typedef struct nds_jit_info_t {
    uint32_t on;                         /* 1 = the JIT runs this core's slices */
    uint32_t arena[2], arena_bytes[2];   /* host address and size of the ARM9 / ARM7 arena (heap) */
    uint32_t arena_used[2];              /* bytes in use now */
    uint32_t stub_bytes;                 /* the stubs' copy at each arena's start */
    uint32_t image_stubs;                /* the stubs' original in the program image (never run) */
    uint32_t reach_margin;               /* bytes of the +-32 MB bl reach left over the widest branch in an arena */
    uint32_t heap_bytes;                 /* the JIT's part of the heap */
    uint32_t blocks[2], flushes[2], fallbacks[2], helpers[2], interp[2], compiles_failed[2], invals[2];
    char fatal[160];                     /* the last jit fatal error's text, "" = none */
} nds_jit_info_t;
int nds_jit_info(nds_jit_info_t *out);
/* logger-off part B: the open core's JIT hot zones (jit.c "the hot zone"): bytes filled and the zone's size, [0] ARM9
 * [1] ARM7; 0 = filled, -1 = no core open or no JIT (all 0). */
int nds_jit_zone(uint32_t *used, uint32_t *size);
/* the last jit fatal error's text ("" = none): for an abort() wrapper, which runs after it */
const char *nds_jit_fatal_text(void);
uint32_t noods_heap_highwater(void);

/* Debug: read one value as the CPU would (arm7 0/1) through the real memory maps and fallbacks; tcm 1 = ARM9 data
 * access with TCM, 0 = without. size 1, 2 or 4. Used by the noods_memmap suite on a core opened without a ROM
 * game state. Returns 0xFFFFFFFF for a bad size. */
uint32_t noods_dbg_read(int arm7, uint32_t address, int size, int tcm);
void noods_dbg_write(int arm7, uint32_t address, int size, uint32_t value, int tcm);

/* Debug: write an ARM9 CP15 register (cn, cm, cp as in MCR). Used to move the TCMs in tests. */
void noods_dbg_cp15(int cn, int cm, int cp, uint32_t value);

/* Video counters since nds_core_open (hidden-screen skip / frameskip, M2): frames completed; frames and lines with
 * an effective display capture (DISPCAPCNT on and the destination block LCDC-mapped: the captures that keep a
 * hidden engine or skipped 3D drawn); 3D lines drawn late because the line-215 prediction skipped them; 2D lines
 * drawn by engine A and B; 3D lines drawn; shown screens handed out NULL because their engine skipped lines. */
typedef struct noods_video_stats_t {
    uint32_t frames, capture_frames, capture_lines, late_3d_lines;
    uint32_t lines_2d[2], lines_3d, partial;
} noods_video_stats_t;
void noods_video_stats(noods_video_stats_t *out);
/* logger-off: the open core's scheduler tasks wrapped in the logger's buckets (1) or back (0) (src/prof prof_core.cpp
 * prof_tasks_wrap/unwrap; the speed test with the buckets off at the open). Returns the entries wrapped now; -1 = no
 * core open. */
int noods_prof_tasks(int on);

/* geom2: the geometry skip's switch is fe_api.h's nds_core_set_render_ahead (FE_API 6). nds_geom_skip_heap_bytes: what
 * the core allocates (malloc) at the first skipped frame: two command recordings, the matrix and state logs, 456 KB; no skip if
 * it cannot. */
uint32_t nds_geom_skip_heap_bytes(void);
/* the 3D engine's display-list cache (gpu_3d.cpp dlAlloc): one block taken at the first display list, 443 KB; off until
 * the next open when it is not there (about 2 ms a Platinum frame slower, EXP-0099), counted in nds_dl_nomem */
uint32_t nds_dl_cache_heap_bytes(void);
/* geom2 counters since the core opened: swaps; swaps of lists left unbuilt; leaving skip mode (in: the frame being
 * built, also when nothing was recorded yet: no work) and replays of swapped-out lists (out); commands replayed;
 * RAM_COUNT reads and those that built a skipped list; recordings that filled up; snapshots taken; allocations that
 * failed (no skip then); the most FIFO entries a recording held at a swap; replays: the ones that ran commands (in with
 * a recording, and out): what a wrong guess cost. geom3: tests run in skip mode, CLIPMTX/VECMTX reads in it; matrix
 * catch-ups that applied commands, the commands applied; skipped swaps compacted, the commands the compactions ran,
 * those done by a full state replay; GXSTAT bit-15 writes recorded. */
typedef struct noods_geom_stats_t {
    uint32_t swaps, skipped_swaps, replays_in, replays_out, replay_cmds, ramcount_reads, ramcount_replays;
    uint32_t record_full, snapshots, record_fail, record_max, replays;
    uint32_t skip_tests, skip_mtx_reads, catch_ups, catch_up_ops, compactions, compact_run, compact_full, stat_clears;
} noods_geom_stats_t;
void noods_geom_stats(noods_geom_stats_t *out);

/* Monotonic generation counter for the RGB565 framebuffer of screen (0=top, 1=bottom). Unchanged between frames
 * only when the screen's RGB565 pixels are bit-identical and untouched; 0 means unknown/always redraw. */
uint32_t nds_core_frame_gen(int screen);

/* dec05 twod (DEVNOTES "The picture turned straight into the LCD buffer"): with NDS_OPT_RGB565 and no strip sink, in a
 * frame that shows this screen only (nds_core_set_shown with it alone), its picture is written by the core straight into
 * the frontend's LCD buffer while its lines are drawn, turned for a panel that scans in portrait (the CX II's): pixel
 * (x, y) of screen (0 top, 1 bottom) goes to dst[x * pitch - y] (uint16_t units: dst is pixel (0, 0)'s place, pitch
 * the panel line's length in pixels), two lines at a time as one 32-bit store, so pitch must be even and dst - 1
 * 4-byte aligned. No 256 x 192 picture is made then: nds_core_turned says where the frame's picture is. dst NULL: off
 * (the default; an open, a reset and a close put it off). Call between frames (from fe_vblank): it takes effect at the
 * next frame's first line, as nds_core_set_strips does, which it yields to. The core writes nothing but the 256 x 192
 * rectangle, and only while frames run after the call. Returns 0, or -1 (no core, a bad screen, a misaligned dst or an
 * odd pitch: off then). */
int nds_core_set_turn(int screen, uint16_t *dst, uint32_t pitch);
/* For the frame just handed to fe_vblank: NDS_TURNED = all 192 lines of the screen's picture are in the target this
 * frame ran with; NDS_TURN_SAME = nothing was written: the picture is the one last handed out turned for the screen (a
 * frame earlier or more, NDS_TURNED); 0 = not turned: the frame's rgb565[] for the screen as without a target (the
 * last picture again, when the core still holds it as a 256 x 192 picture), or NULL (not drawn or not complete: what
 * was written into the target must not be shown). nds_core_frame_gen changes with each new picture as for rgb565[]. */
enum { NDS_TURN_SAME = 1, NDS_TURNED = 2 };
int nds_core_turned(int screen);

#ifdef __cplusplus
}
#endif
#endif

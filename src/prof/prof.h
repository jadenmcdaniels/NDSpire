/* Time buckets (branch fe/prof1, DEVNOTES "The logger"): where a game frame's time goes, measured by the hardware
 * timer. When b differs from the current bucket, prof_switch(b) samples the clock, charges the time to the old bucket
 * and makes b the running one. It returns the old bucket, so a nested switch goes back with prof_switch(old) (or
 * PROF_SCOPE, which does that at every return of the enclosing block). Every moment between prof_start and now is
 * charged to exactly one bucket, so the buckets add up to the wall time by construction.
 *
 * Off (prof_clock NULL: the headless runner, the bench, every core test) a switch is one load and a branch and changes
 * nothing else. On the calculator, platform_ticks scales the calibrated SP804 (about 12 MHz) to 32,768 logical
 * ticks per second. The PC program uses its monotonic clock in microseconds.
 * Plain C, usable from the C++ core. */
#ifndef PROF_PROF_H
#define PROF_PROF_H
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    PB_CPU,        /* everything not claimed below: the interpreter / JIT running guest code, its helpers, I/O */
    PB_EVENTS,     /* scheduler tasks not listed below: timers, IRQ entry, run/halt updates, wifi, the rest */
    PB_VLINE,      /* the scanline tasks (Gpu::scanline256/355) without the drawing below */
    PB_2D,         /* g2d_draw_line: one 2D line of either engine */
    PB_3DRAST,     /* Gpu3DRenderer::drawScanline: the 3D rasteriser (exact or fast) */
    PB_GEOM,       /* the geometry engine: GPU3D_COMMANDS, runCommands, swapBuffers, GXFIFO input (CPU and DMA) */
    PB_SPU,        /* the SPU sample task (the mixer) */
    PB_DMA,        /* the DMA / NDMA tasks (without a GXFIFO run: geometry) */
    PB_CART,       /* the cartridge's word tasks and the core's ROM reads (rom_cache_read) without the fills below */
    PB_ROMFILE,    /* a ROM page cache miss: the page's file read */
    PB_INFLATE,    /* a ROM page cache miss in a .ndz: the page's inflate */
    PB_PRESENT,    /* the frontend's picture: convert, scale, HUD, rotate, LCD copy */
    PB_AUDIO,      /* the frontend's sound: the core's samples out, volume, resample, the device queue */
    PB_INPUT,      /* keys, touch, hotkeys, battery save tick, the frame's bookkeeping */
    PB_PACE,       /* time given away on purpose: the pacer's wait, the OS's USB time */
    PB_MENU,       /* the menus, the open and close of a game, everything outside the game loop */
    PB_COUNT
};
/* Counters beside the times (incremented only while profiling is on) */
enum {
    PC_SWITCHES,   /* clock samples for actual bucket switches and snapshots */
    PC_TASKS,      /* scheduler tasks run */
    PC_ROM_READS,  /* rom_cache_read calls (the core's ROM reads) */
    PC_ROM_MISS,   /* page fills (cache misses incl. prefetches) */
    PC_ROM_KB,     /* KB read from the ROM file (raw or .ndz) */
    PC_NDZ_PAGES,  /* pages inflated */
    PC_GX_WORDS,   /* GXFIFO input calls (CPU words and DMA runs) */
    PC_COUNT
};

typedef uint32_t (*prof_clock_fn)(void);
extern prof_clock_fn prof_clock;   /* NULL = off */
extern uint32_t prof_n[PC_COUNT];
/* Game mode folds non-audio scheduler tasks and CPU FIFO words into the
 * calling bucket. Their counters, bulk geometry, raster and frontend stay live.
 * prof_start starts detailed, the app requests it during its speed test only. */
extern int prof_detail;
void prof_set_detail(int enable);
int prof_switch_on(int bucket);

static inline int prof_switch(int bucket)
{
    if (__builtin_expect(prof_clock != 0, 0)) return prof_switch_on(bucket);
    return 0;
}
static inline void prof_count(int c, uint32_t n)
{
    if (__builtin_expect(prof_clock != 0, 0)) prof_n[c] += n;
}
static inline void prof_scope_end_(int *old) { if (__builtin_expect(prof_clock != 0, 0)) prof_switch_on(*old); }
/* the enclosing block runs in bucket b; the bucket before it again at every way out of the block */
#define PROF_SCOPE(b) int prof_scope_ __attribute__((cleanup(prof_scope_end_), unused)) = prof_switch(b)

/* Count every CPU FIFO word. Avoid a pair of clock reads for each word in
 * game mode. The negative sentinel means no switch at entry or exit. */
static inline int prof_fifo_enter_(void)
{
    if (__builtin_expect(prof_clock != 0, 0)) {
        prof_n[PC_GX_WORDS]++;
        if (prof_detail) return prof_switch_on(PB_GEOM);
    }
    return -1;
}
static inline void prof_fifo_exit_(int *old) { if (*old >= 0) prof_switch_on(*old); }
#define PROF_FIFO_WORD() int prof_fifo_ __attribute__((cleanup(prof_fifo_exit_), unused)) = prof_fifo_enter_()

/* Starts the buckets (bucket b running from now) with this clock of hz counts a second. NULL stops them. */
void prof_start(prof_clock_fn clock, uint32_t hz, int bucket);
uint32_t prof_hz(void);
int prof_current(void);
/* Charges the running bucket up to now, then copies the times (clock counts) and counters since the last take into
 * t[PB_COUNT] / n[PC_COUNT] (either may be NULL) and zeroes them; returns the clock now. */
uint32_t prof_take(uint32_t *t, uint32_t *n);
/* Each counted clock sample's two ends by bucket: a switch adds one to the bucket left and one to the bucket entered,
 * a snapshot two to the running one (so they add up to 2 x PC_SWITCHES). A sample's own time falls partly in each
 * end's bucket: tools/calib/drift.py takes from the buckets it compares only their share of the switches' cost. */
extern uint32_t prof_ends[PB_COUNT];
/* (Declared here, below the inline functions above, and not beside prof_n: pgo/'s profile holds their source lines,
 * and a line added above them makes it stale for every module that uses them; README "Building from source".) */
/* prof_ends since the last call (copied to e, then zeroed); call it right after prof_take to keep them in step */
void prof_take_ends(uint32_t *e);
/* The clock's counts taken by one prof_switch, in 1/1000 counts (the cost the log's header states), measured with
 * reps switch pairs; 0 when off. Leaves the buckets as they were (the time it takes is charged to the running one). */
uint32_t prof_measure_switch(uint32_t reps);
extern const char *const prof_bucket_names[PB_COUNT];   /* short column names, at most 5 characters */
extern const char *const prof_counter_names[PC_COUNT];

#ifdef __cplusplus
}
/* The core's task table wrapped so that every scheduler task runs in its bucket (prof_core.cpp; nothing when off).
 * Called once per new Core (noods_core.cpp new_core). */
class Core;
void prof_wrap_tasks(Core *core);
int prof_task_bucket(int task);   /* the bucket of a SchedTask */
/* logger-off: the open core's tasks wrapped (whatever prof_clock is) and back (the speed test with the buckets off at
 * the open); entries a hook replaced stay as they are (prof_core.cpp). prof_tasks_wrapped: the entries wrapped now. */
void prof_tasks_wrap(Core *core);
void prof_tasks_unwrap(Core *core);
int prof_tasks_wrapped(const Core *core);
#endif
#endif

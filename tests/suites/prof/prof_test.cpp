/* prof (fe/prof1, DEVNOTES "The logger"): the time buckets (src/prof). With a fake clock: off costs nothing and
 * charges nothing; nesting (prof_switch's returned bucket, PROF_SCOPE at every way out); prof_take; the task table's
 * wrappers put every task type in its bucket and keep obj/arg; the ROM cache's read and fill buckets and counters.
 * Then a real core (rockwrestler.nds, free homebrew, direct boot) 240 frames with the buckets on and off: the same
 * frames (hash of both screens every frame), and the buckets the core fills are the ones its work is in. */
extern "C" {
#include "check.h"
#include "rom_flat.h"
#include "fe_api.h"
#include "../../../src/rom/rom_cache.h"
}
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include "core/core.h"
#include "../../../src/prof/prof.h"

#define RW NDSPIRE_TESTROMS_DIR "rockwrestler.nds"

static uint32_t fake_now, fake_step;
static uint32_t fake_clock(void) { uint32_t t = fake_now; fake_now += fake_step; return t; }

/* ---- the frame hook for the real core ---- */
static uint32_t frame_hash, frames_seen;
extern "C" int fe_vblank(const nds_frame_t *f)
{
    for (int s = 0; s < 2; s++)
        for (int i = 0; f->fb[s] && i < 256 * 192; i++) frame_hash = (frame_hash ^ f->fb[s][i]) * 16777619u;
    frames_seen++;
    return 0;
}

static int scoped(int b)
{
    PROF_SCOPE(b);
    fake_now += 4;
    if (b == PB_2D) return prof_current();   /* an early return leaves the scope too */
    fake_now += 100;
    return prof_current();
}

/* Use the same word scope as the FIFO writers. The caller of a word, including a nested
 * graphics task, must keep its own bucket when the detailed clocks are disabled. */
static int word_bucket(void)
{
    PROF_FIFO_WORD();
    fake_now += 3;
    return prof_current();
}

static void test_off(void)
{
    prof_start(nullptr, 0, PB_MENU);
    CHECK(prof_clock == nullptr);
    prof_set_detail(1);
    CHECK(!prof_detail);
    CHECK_EQ_U32(word_bucket(), PB_MENU);
    CHECK_EQ_U32(prof_switch(PB_GEOM), 0);
    CHECK_EQ_U32(prof_current(), PB_MENU);   /* off: nothing changes */
    prof_count(PC_TASKS, 5);
    uint32_t t[PB_COUNT], n[PC_COUNT];
    CHECK_EQ_U32(prof_take(t, n), 0);
    uint32_t sum = 0;
    for (int i = 0; i < PB_COUNT; i++) sum += t[i];
    CHECK_EQ_U32(sum, 0);
    CHECK_EQ_U32(n[PC_TASKS], 0);
    CHECK_EQ_U32(prof_measure_switch(100), 0);
}

static void test_nesting(void)
{
    fake_now = 1000;
    fake_step = 0;
    prof_start(fake_clock, 1000, PB_MENU);
    fake_now = 1010;
    CHECK_EQ_U32(prof_switch(PB_CPU), PB_MENU);   /* MENU 10 */
    fake_now = 1025;
    int old = prof_switch(PB_GEOM);               /* CPU 15 */
    CHECK_EQ_U32(old, PB_CPU);
    fake_now = 1030;                              /* GEOM 5 */
    CHECK_EQ_U32(scoped(PB_2D), PB_2D);           /* 2D 4 */
    CHECK_EQ_U32(prof_current(), PB_GEOM);
    CHECK_EQ_U32(scoped(PB_SPU), PB_SPU);         /* SPU 104 */
    CHECK_EQ_U32(prof_current(), PB_GEOM);
    fake_now += 6;                                /* GEOM 6 */
    CHECK_EQ_U32(prof_switch(old), PB_GEOM);
    fake_now += 50;                               /* CPU 50 */
    uint32_t t[PB_COUNT], n[PC_COUNT];
    uint32_t now = prof_take(t, n);
    CHECK_EQ_U32(now, fake_now);
    CHECK_EQ_U32(t[PB_MENU], 10);
    CHECK_EQ_U32(t[PB_CPU], 65);
    CHECK_EQ_U32(t[PB_GEOM], 11);
    CHECK_EQ_U32(t[PB_2D], 4);
    CHECK_EQ_U32(t[PB_SPU], 104);
    uint32_t sum = 0;
    for (int i = 0; i < PB_COUNT; i++) sum += t[i];
    CHECK_EQ_U32(sum, now - 1000);   /* every count in exactly one bucket */
    CHECK_EQ_U32(n[PC_SWITCHES], 8);  /* 3 switches + 2 scopes x 2 + prof_take's own */
    /* Same-bucket scopes can nest; a snapshot inside still charges exactly the elapsed time. */
    fake_now += 2;
    CHECK_EQ_U32(prof_switch(PB_CPU), PB_CPU);
    {
        PROF_SCOPE(PB_CPU);
        fake_now += 5;
        CHECK_EQ_U32(prof_take(t, n), fake_now);
        CHECK_EQ_U32(t[PB_CPU], 7);
        CHECK_EQ_U32(n[PC_SWITCHES], 1);
    }
    /* take zeroes */
    fake_now += 3;
    prof_take(t, n);
    CHECK_EQ_U32(t[PB_CPU], 3);
    CHECK_EQ_U32(t[PB_MENU], 0);
    /* the switch's cost: a clock that moves 2 a read */
    fake_step = 2;
    uint32_t c = prof_measure_switch(1000);
    CHECK(c >= 2000 && c <= 2010);   /* x1000: ~2 counts a switch */
    fake_step = 0;
    // Calibration in the menu must time real transitions and charge all of them back to the menu.
    prof_start(fake_clock, 1000, PB_MENU);
    fake_step = 3;
    c = prof_measure_switch(100);
    CHECK(c >= 3000 && c <= 3020);
    prof_take(t, n);
    CHECK_EQ_U32(t[PB_CPU], 0);
    CHECK_EQ_U32(n[PC_SWITCHES], 201);
    fake_step = 0;
}

/* ---- the task table ---- */
struct Rec { int bucket, arg, calls; };
static Rec rec[MAX_TASKS];
static void probe(void *o, int arg)
{
    Rec *r = (Rec *) o;
    r->bucket = prof_current();
    r->arg = arg;
    r->calls++;
}

static void test_tasks(void)
{
    Core *c = (Core *) calloc(1, sizeof(Core));   /* only its task table is used */
    CHECK(c != nullptr);
    if (!c) return;
    for (int t = 0; t < MAX_TASKS; t++) { c->tasks[t].fn = probe; c->tasks[t].obj = &rec[t]; c->tasks[t].arg = 1000 + t; }
    prof_start(nullptr, 0, PB_CPU);
    prof_wrap_tasks(c);                            /* off: the table stays as it is */
    CHECK(c->tasks[NDS_SCANLINE256].fn == probe);
    fake_now = 0;
    fake_step = 1;
    prof_start(fake_clock, 1000, PB_CPU);
    prof_wrap_tasks(c);
    prof_wrap_tasks(c);                            /* twice: wrapped once */
    CHECK(c->tasks[NDS_SCANLINE256].fn != probe);
    prof_take(nullptr, nullptr);
    for (int t = 0; t < MAX_TASKS; t++) {
        c->tasks[t]();
        CHECK_EQ_U32(rec[t].calls, 1);
        CHECK_EQ_U32(rec[t].arg, 1000 + t);
        CHECK_EQ_U32(rec[t].bucket, prof_task_bucket(t));
        CHECK_EQ_U32(prof_current(), PB_CPU);
    }
    CHECK_EQ_U32(prof_task_bucket(NDS_SCANLINE256), PB_VLINE);
    CHECK_EQ_U32(prof_task_bucket(NDS_SCANLINE355), PB_VLINE);
    CHECK_EQ_U32(prof_task_bucket(GPU3D_COMMANDS), PB_GEOM);
    CHECK_EQ_U32(prof_task_bucket(NDS_SPU_SAMPLE), PB_SPU);
    CHECK_EQ_U32(prof_task_bucket(DMA9_TRANSFER2), PB_DMA);
    CHECK_EQ_U32(prof_task_bucket(DMA7_TRANSFER0), PB_DMA);
    CHECK_EQ_U32(prof_task_bucket(CART7_WORD_READY), PB_CART);
    CHECK_EQ_U32(prof_task_bucket(TIMER9_OVERFLOW0), PB_EVENTS);
    CHECK_EQ_U32(prof_task_bucket(ARM9_INTERRUPT), PB_EVENTS);
    CHECK_EQ_U32(prof_task_bucket(UPDATE_RUN), PB_EVENTS);
    uint32_t n[PC_COUNT];
    prof_take(nullptr, n);
    CHECK_EQ_U32(n[PC_TASKS], MAX_TASKS);
    /* No rewrapping at a mode change: ARM7 HLE and IRQ memoization save task entries. */
    fake_step = 0;
    prof_set_detail(0);
    prof_take(nullptr, nullptr);
    for (int task = 0; task < MAX_TASKS; task++) {
        c->tasks[task]();
        CHECK_EQ_U32(rec[task].bucket, prof_task_bucket(task) == PB_SPU ? PB_SPU : PB_CPU);
        CHECK_EQ_U32(rec[task].calls, 2);
        CHECK_EQ_U32(rec[task].arg, 1000 + task);
    }
    CHECK_EQ_U32(word_bucket(), PB_CPU);
    CHECK_EQ_U32(scoped(PB_2D), PB_2D);
    uint32_t t[PB_COUNT];
    prof_take(t, n);
    CHECK_EQ_U32(t[PB_CPU], 3);
    CHECK_EQ_U32(t[PB_2D], 4);
    CHECK_EQ_U32(n[PC_TASKS], MAX_TASKS);
    CHECK_EQ_U32(n[PC_GX_WORDS], 1);
    CHECK_EQ_U32(n[PC_SWITCHES], 7);  /* GBA SPU, NDS SPU, 2D and prof_take */
    prof_set_detail(1);
    c->tasks[NDS_SCANLINE256]();
    CHECK_EQ_U32(rec[NDS_SCANLINE256].bucket, PB_VLINE);
    CHECK_EQ_U32(word_bucket(), PB_GEOM);
    prof_take(t, n);
    CHECK_EQ_U32(t[PB_GEOM], 3);
    CHECK_EQ_U32(n[PC_GX_WORDS], 1);
    CHECK_EQ_U32(n[PC_SWITCHES], 5);
    free(c);
    prof_start(nullptr, 0, PB_CPU);
}

/* ---- logger-off: the speed test wraps the open core and unwraps it; hooks keep their copies ---- */
static int hook_calls;
static void hook(void *, int) { hook_calls++; }

static void test_rewrap(void)
{
    Core *c = (Core *) calloc(1, sizeof(Core));
    CHECK(c != nullptr);
    if (!c) return;
    memset(rec, 0, sizeof rec);
    for (int t = 0; t < MAX_TASKS; t++) { c->tasks[t].fn = probe; c->tasks[t].obj = &rec[t]; c->tasks[t].arg = 1000 + t; }
    prof_start(nullptr, 0, PB_MENU);
    prof_wrap_tasks(c);                            /* the open with the buckets off: nothing wrapped */
    CHECK_EQ_U32(prof_tasks_wrapped(c), 0);
    prof_tasks_wrap(c);                            /* the speed test's start */
    CHECK_EQ_U32(prof_tasks_wrapped(c), MAX_TASKS);
    const int A = ARM7_INTERRUPT;
    SchedTaskFn kept = c->tasks[A];                /* a hook keeps the entry (hle_arm7.cpp:86) and replaces it */
    c->tasks[A].fn = hook; c->tasks[A].obj = c; c->tasks[A].arg = 0;
    prof_tasks_unwrap(c);                          /* the test's end */
    CHECK_EQ_U32(prof_tasks_wrapped(c), 0);
    CHECK(c->tasks[NDS_SCANLINE256].fn == probe && c->tasks[NDS_SCANLINE256].obj == &rec[NDS_SCANLINE256]);
    CHECK_EQ_U32(c->tasks[NDS_SCANLINE256].arg, 1000 + NDS_SCANLINE256);
    CHECK(c->tasks[A].fn == hook);                 /* the hook in place stays */
    prof_tasks_wrap(c);                            /* a second test: the hook is not the slot's original: left alone */
    CHECK(c->tasks[A].fn == hook);
    CHECK_EQ_U32(prof_tasks_wrapped(c), MAX_TASKS - 1);
    c->tasks[A] = kept;                            /* the hook puts its copy back: it still calls the original */
    c->tasks[A]();
    CHECK_EQ_U32(rec[A].calls, 1);
    CHECK_EQ_U32(rec[A].arg, 1000 + A);
    CHECK_EQ_U32(hook_calls, 0);
    prof_tasks_unwrap(c);
    CHECK_EQ_U32(prof_tasks_wrapped(c), 0);
    CHECK(c->tasks[A].fn == probe && c->tasks[A].obj == &rec[A]);
    /* a new core (its open) forgets the last one's originals */
    Core *d = (Core *) calloc(1, sizeof(Core));
    CHECK(d != nullptr);
    if (d) {
        for (int t = 0; t < MAX_TASKS; t++) { d->tasks[t].fn = hook; d->tasks[t].obj = d; d->tasks[t].arg = t; }
        prof_wrap_tasks(d);
        prof_tasks_wrap(d);
        CHECK_EQ_U32(prof_tasks_wrapped(d), MAX_TASKS);
        d->tasks[A]();
        CHECK_EQ_U32(hook_calls, 1);
        prof_tasks_unwrap(c);                      /* (not the wrapped core: nothing) */
        CHECK(c->tasks[A].fn == probe);
        free(d);
    }
    free(c);
}

/* ---- the ROM cache's buckets ---- */
static int fill_bucket = -1;
static int fill(void *ctx, uint32_t page, uint8_t *dst)
{
    (void) ctx;
    fill_bucket = prof_current();
    memset(dst, (int) page, ROMC_PAGE);
    return 0;
}

static void test_rom(void)
{
    fake_now = 0;
    fake_step = 1;
    prof_start(fake_clock, 1000, PB_CPU);
    rom_cache *rc = rom_cache_new(4 * ROMC_PAGE, 2 * ROMC_PAGE, fill, nullptr);
    CHECK(rc != nullptr);
    if (!rc) return;
    uint8_t b[16];
    prof_take(nullptr, nullptr);
    rom_cache_read(rc, ROMC_PAGE + 5, b, sizeof b);
    CHECK_EQ_U32(fill_bucket, PB_ROMFILE);
    CHECK_EQ_U32(b[0], 1);
    rom_cache_read(rc, ROMC_PAGE + 64, b, sizeof b);   /* a hit */
    CHECK_EQ_U32(prof_current(), PB_CPU);
    uint32_t t[PB_COUNT], n[PC_COUNT];
    prof_take(t, n);
    CHECK_EQ_U32(n[PC_ROM_READS], 2);
    CHECK_EQ_U32(n[PC_ROM_MISS], 1);
    CHECK_EQ_U32(n[PC_ROM_KB], ROMC_PAGE >> 10);
    CHECK(t[PB_CART] > 0 && t[PB_ROMFILE] > 0);
    rom_cache_free(rc);
    prof_start(nullptr, 0, PB_CPU);
}

/* ---- a real core: on and off give the same frames; the buckets it fills ---- */
static uint32_t run_core(int on, uint32_t *t, uint32_t *n)
{
    fake_now = 0;
    fake_step = 1;   /* each read one count: the buckets count switches out of them */
    prof_start(on ? fake_clock : nullptr, 1000, PB_CPU);
    if (on == 2) prof_set_detail(0);
    nds_options_t o;
    memset(&o, 0, sizeof o);
    o.version = FE_API_VERSION;
    frame_hash = 2166136261u;
    frames_seen = 0;
    if (nds_core_open(&o)) { CHECK(!"nds_core_open"); return 0; }
    nds_core_run(240);
    prof_take(t, n);
    nds_core_close();
    prof_start(nullptr, 0, PB_CPU);
    return frame_hash;
}

static void test_core(void)
{
    CHECK(rom_flat_open(RW) == 0);
    uint32_t t_off[PB_COUNT], n_off[PC_COUNT], t_on[PB_COUNT], n_on[PC_COUNT];
    uint32_t h_off = run_core(0, t_off, n_off);
    uint32_t h_on = run_core(1, t_on, n_on);
    CHECK_EQ_U32(frames_seen, 240);
    CHECK_EQ_U32(h_on, h_off);                      /* the buckets change nothing the core computes */
    CHECK(h_on != 2166136261u);
    CHECK(t_on[PB_VLINE] > 240 * 263);              /* every scanline task left its bucket at least once */
    CHECK(t_on[PB_2D] >= 240 * 192);                /* a line of 2D drawn per visible line */
    CHECK(t_on[PB_SPU] > 0);
    CHECK(t_on[PB_CPU] > 0);
    CHECK(n_on[PC_TASKS] > 240 * 263 * 2);
    CHECK_EQ_U32(n_off[PC_TASKS], 0);
    uint32_t t_play[PB_COUNT], n_play[PC_COUNT];
    CHECK_EQ_U32(run_core(2, t_play, n_play), h_on);
    CHECK_EQ_U32(frames_seen, 240);
    CHECK_EQ_U32(n_play[PC_TASKS], n_on[PC_TASKS]);
    CHECK_EQ_U32(t_play[PB_VLINE], 0);
    CHECK_EQ_U32(t_play[PB_2D], t_on[PB_2D]);
    CHECK(n_play[PC_SWITCHES] + 240 * 263 * 2 < n_on[PC_SWITCHES]);
    rom_flat_close();
}

void suite_run(void)
{
    test_off();
    test_nesting();
    test_tasks();
    test_rewrap();
    test_rom();
    test_core();
}

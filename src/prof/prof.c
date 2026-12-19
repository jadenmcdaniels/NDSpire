/* Time buckets (prof.h). */
#include <string.h>
#include "prof.h"
#include "../core/sram/core_stack.h"   /* perf/core-stack: the frontend's clock on the OS's stack */

prof_clock_fn prof_clock;
int prof_detail;
void prof_set_detail(int enable) { prof_detail = prof_clock && enable; }
uint32_t prof_n[PC_COUNT];
uint32_t prof_ends[PB_COUNT];
static uint32_t t_acc[PB_COUNT];
static uint32_t last, hz;
static int cur;

const char *const prof_bucket_names[PB_COUNT] = {
    "cpu", "evt", "vline", "2d", "3d", "geom", "spu", "dma", "cart", "romf", "ndz",
    "pres", "aud", "input", "pace", "menu",
};
const char *const prof_counter_names[PC_COUNT] = { "swch", "tasks", "romrd", "rommis", "romkb", "ndzpg", "gxin" };

/* A snapshot also samples the clock when the current bucket has stayed the same. */
static inline void sample_current(void)
{
    uint32_t now = CS_OS0(uint32_t, prof_clock);   /* (perf/core-stack: a frontend callback) */
    t_acc[cur] += now - last;
    prof_n[PC_SWITCHES]++;
    last = now;
}

int prof_switch_on(int bucket)
{
    int old = cur;
    if (bucket != old) {
        sample_current();
        prof_ends[old]++;
        prof_ends[bucket]++;
        cur = bucket;
    }
    return old;
}

void prof_start(prof_clock_fn clock, uint32_t clock_hz, int bucket)
{
    memset(t_acc, 0, sizeof t_acc);
    memset(prof_n, 0, sizeof prof_n);
    memset(prof_ends, 0, sizeof prof_ends);
    hz = clock ? clock_hz : 0;
    cur = bucket;
    last = clock ? clock() : 0;
    prof_clock = clock;
    prof_set_detail(1);
}

uint32_t prof_hz(void) { return hz; }
int prof_current(void) { return cur; }

uint32_t prof_take(uint32_t *t, uint32_t *n)
{
    if (!prof_clock) {
        if (t) memset(t, 0, sizeof(uint32_t) * PB_COUNT);
        if (n) memset(n, 0, sizeof(uint32_t) * PC_COUNT);
        return 0;
    }
    sample_current();
    prof_ends[cur] += 2;
    if (t) memcpy(t, t_acc, sizeof t_acc);
    if (n) memcpy(n, prof_n, sizeof prof_n);
    memset(t_acc, 0, sizeof t_acc);
    memset(prof_n, 0, sizeof prof_n);
    return last;
}

void prof_take_ends(uint32_t *e)
{
    if (e) memcpy(e, prof_ends, sizeof prof_ends);
    memset(prof_ends, 0, sizeof prof_ends);
}

uint32_t prof_measure_switch(uint32_t reps)
{
    if (!prof_clock || !reps) return 0;
    uint32_t ends[PB_COUNT];
    memcpy(ends, prof_ends, sizeof ends);   /* (the pairs below are no game's switches) */
    /* Time actual transitions even when calibration starts in the menu bucket. */
    int original = cur, other = original == PB_MENU ? PB_CPU : PB_MENU;
    uint32_t before = t_acc[other];
    uint32_t t0 = prof_clock();
    for (uint32_t i = 0; i < reps; i++) {
        prof_switch_on(other);
        prof_switch_on(original);
    }
    uint32_t d = prof_clock() - t0;
    t_acc[original] += t_acc[other] - before;
    t_acc[other] = before;
    memcpy(prof_ends, ends, sizeof ends);
    return (uint32_t) ((uint64_t) d * 1000u / (2u * reps));
}

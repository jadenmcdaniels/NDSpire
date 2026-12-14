/* The scheduler's tasks in their buckets (prof.h prof_wrap_tasks). When profiling is on, every entry of the Core's
 * task table {fn, obj, arg} is replaced by {wrapped, &wrap[t], t}: wrapped switches to the task's bucket, calls the
 * original and switches back. Every caller goes through the table (NooDS's loop interpreter.cpp:127/151, the block
 * interpreter interp_glue.cpp:185/192, the JIT's stub_run jit_stubs.S:1099 from assembler), so none of them
 * changes. One Core at a time (the lockstep shadow is never wrapped).
 * logger-off: the app's default runs without the buckets (prof_clock NULL at the open: nothing wrapped). The speed
 * test then wraps the open core (prof_tasks_wrap) and unwraps it at its end (prof_tasks_unwrap). ARM7 HLE
 * (hle_arm7.cpp:86) and IRQ memoization (irq_memo_glue.h:964) keep a copy of an entry and put it back later, so a
 * slot's original, once recorded for a core, never changes: a copy of {wrapped, &wraps[t]} kept by them stays right
 * after any unwrap and rewrap, and an entry that is not that original at a rewrap (a hook in place) is left alone. */
#include <string.h>
#include "core/core.h"
#include "prof.h"

namespace {
struct Wrap {
    void (*fn)(void *, int);
    void *obj;
    int arg;
    int bucket;
};
Wrap wraps[MAX_TASKS];
uint8_t wrap_set[MAX_TASKS];   /* wraps[t] holds this core's original of slot t */
Core *wrap_core;

void wrapped(void *o, int)
{
    Wrap *w = (Wrap *) o;
    prof_n[PC_TASKS]++;
    /* Keep each entry stable. ARM7 HLE and IRQ memoization can retain the
     * original task while the player enters or leaves the speed test. */
    if (!prof_detail && w->bucket != PB_SPU) return w->fn(w->obj, w->arg);
    int old = prof_switch(w->bucket);
    w->fn(w->obj, w->arg);
    prof_switch(old);
}
}

int prof_task_bucket(int t)
{
    switch (t) {
    case CART9_WORD_READY: case CART7_WORD_READY: return PB_CART;
    case DMA9_TRANSFER0: case DMA9_TRANSFER1: case DMA9_TRANSFER2: case DMA9_TRANSFER3:
    case DMA7_TRANSFER0: case DMA7_TRANSFER1: case DMA7_TRANSFER2: case DMA7_TRANSFER3:
    case NDMA9_UPDATE: case NDMA7_UPDATE: return PB_DMA;
    case NDS_SCANLINE256: case NDS_SCANLINE355: case GBA_SCANLINE240: case GBA_SCANLINE308: return PB_VLINE;
    case GPU3D_COMMANDS: return PB_GEOM;
    case NDS_SPU_SAMPLE: case GBA_SPU_SAMPLE: return PB_SPU;
    default: return PB_EVENTS;
    }
}

void prof_tasks_wrap(Core *core)
{
    if (!core) return;
    if (core != wrap_core) {   /* (prof_wrap_tasks forgets the last core at every new one) */
        memset(wrap_set, 0, sizeof wrap_set);
        wrap_core = core;
    }
    for (int t = 0; t < MAX_TASKS; t++) {
        SchedTaskFn &e = core->tasks[t];
        if (!e.fn || e.fn == wrapped) continue;
        if (wrap_set[t]) {
            if (wraps[t].fn != e.fn || wraps[t].obj != e.obj || wraps[t].arg != e.arg) continue;   /* a hook in place */
        } else {
            wraps[t].fn = e.fn;
            wraps[t].obj = e.obj;
            wraps[t].arg = e.arg;
            wraps[t].bucket = prof_task_bucket(t);
            wrap_set[t] = 1;
        }
        e.fn = wrapped;
        e.obj = &wraps[t];
        e.arg = t;
    }
}

void prof_tasks_unwrap(Core *core)
{
    if (!core || core != wrap_core) return;
    for (int t = 0; t < MAX_TASKS; t++) {
        SchedTaskFn &e = core->tasks[t];
        if (e.fn != wrapped || e.obj != &wraps[t]) continue;
        e.fn = wraps[t].fn;
        e.obj = wraps[t].obj;
        e.arg = wraps[t].arg;
    }
}

int prof_tasks_wrapped(const Core *core)
{
    int n = 0;
    for (int t = 0; core && t < MAX_TASKS; t++) n += core->tasks[t].fn == wrapped;
    return n;
}

void prof_wrap_tasks(Core *core)
{
    if (!core) return;
    wrap_core = core;   /* a new core: no original recorded for it yet */
    memset(wrap_set, 0, sizeof wrap_set);
    if (prof_clock) prof_tasks_wrap(core);
}

/* perf/core-stack: the emulator core's own stack and the gate back to the OS's (core_stack.h; DEVNOTES "core-stack"). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "core_stack.h"

uintptr_t cs_lo, cs_len, cs_os_sp;
int nds_core_stack = 1;   /* (integ/r7: headless corestack=0|1, core_stack.h) */
uint32_t cs_runs, cs_os_calls, cs_guard_trips;
int cs_test_abort = 1;

/* the core's log (src/core/jit/jit.c; absent from builds without the JIT: stderr then) */
extern void jit_logf(const char *fmt, ...) __attribute__((weak));

#if CS_SWITCH
extern uint32_t cs_run_on(uint32_t (*fn)(void *), void *arg, uintptr_t top);
extern void cs_leave_on(void (*fn)(void), uintptr_t sp) __attribute__((noreturn));
#endif

void cs_set(void *lo, size_t len)
{
    uint32_t *w = (uint32_t *) lo;
    size_t i;
    cs_lo = (uintptr_t) lo;
    cs_len = lo ? len : 0;
    for (i = 0; lo && i < len / 4; i++)
        w[i] = CS_PAINT;
}

/* four words spread over the guard (the calculator's build) or every word of it (the others) */
int cs_guard_ok(void)
{
    const volatile uint32_t *g = (const volatile uint32_t *) cs_lo;
    uint32_t i;
    if (!cs_len)
        return 1;
#ifdef _TINSPIRE
    for (i = 0; i < CS_GUARD / 4; i += CS_GUARD / 16)
        if (g[i] != CS_PAINT)
            return 0;
    return g[CS_GUARD / 4 - 1] == CS_PAINT;
#else
    for (i = 0; i < CS_GUARD / 4; i++)
        if (g[i] != CS_PAINT)
            return 0;
    return 1;
#endif
}

uint32_t cs_deepest(void)
{
    const uint32_t *w = (const uint32_t *) cs_lo;
    uint32_t i, n = (uint32_t) (cs_len / 4);
    if (!cs_len)
        return 0;
    for (i = 0; i < n && w[i] == CS_PAINT; i++)
        ;
    return (n - i) * 4u;
}

#if CS_SWITCH
__attribute__((noinline, cold)) static void cs_trip(void)
{
    cs_guard_trips++;
    if (jit_logf)
        jit_logf("core stack: fatal: its guard was written (the core went deeper than %u of its %u bytes)",
                 (unsigned) (cs_len - CS_GUARD), (unsigned) cs_len);
    else
        fprintf(stderr, "core stack: fatal: its guard was written (deeper than %u of %u bytes)\n",
                (unsigned) (cs_len - CS_GUARD), (unsigned) cs_len);
    if (cs_test_abort)
        abort();
}
#endif

uint32_t cs_run(uint32_t (*fn)(void *), void *arg)
{
#if CS_SWITCH
    if (cs_len && !cs_os_sp && !cs_on())
    {
        uint32_t r = cs_run_on(fn, arg, cs_lo + cs_len);
        cs_runs++;
        if (!cs_guard_ok())
            cs_trip();
        return r;
    }
#endif
    return fn(arg);
}

#if !CS_SWITCH
/* (the builds that do not switch: a plain call; AAPCS / SysV: four word arguments in registers whatever the callee's
 * own count, its result in r0 / r0:r1 / rax) */
typedef uint64_t (*cs_fn4)(uintptr_t, uintptr_t, uintptr_t, uintptr_t);
uint64_t cs_os_call64(const void *fn, uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3)
{
    return ((cs_fn4) (uintptr_t) fn)(a0, a1, a2, a3);
}
uint32_t cs_os_call(const void *fn, uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3)
{
    return (uint32_t) cs_os_call64(fn, a0, a1, a2, a3);
}
#endif

void cs_leave(void (*fn)(void))
{
#if CS_SWITCH
    if (cs_os_sp && cs_on())
        cs_leave_on(fn, cs_os_sp);
#endif
    fn();
    abort();   /* (fn does not return) */
}

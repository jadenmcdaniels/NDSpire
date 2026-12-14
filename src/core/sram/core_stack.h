/* perf/core-stack: the emulator core's own stack (DEVNOTES "core-stack"). nds_core_run runs each frame's scheduler loop
 * (Core::runCore and everything it calls, the JIT's translated code included) on a stack in the open machine's
 * allocation (devices.h noods_core_stack), whose top 4 KB page the on-chip SRAM mover may take as a level-2 data page
 * (interp_glue.cpp sram_regions2, bit 1024). The OS's stack stays the program's: every OS call and every frontend
 * callback made from inside the core goes back to it first (review-sram1 L2-1: no OS call ever runs on, or is handed,
 * a moved page):
 * - the frontend's functions the core calls (rom_read, rom_size, the log hook, the strip sink, the save-type lookup, the
 *   profiler's clock) and the C library's time and localtime (rtc.cpp) through the gate at their call sites;
 * - the C library's calls that reach the OS (the malloc family, and so C++'s new and delete; stdio; mkdir; snprintf
 *   and vsnprintf) through the link's --wrap (core_stack_wrap.c, sram_iowrap.c), on every ARM build;
 * - abort() (the calculator's __wrap_abort, platform_nspire.c) leaves the core's stack for good before its first step.
 * Only the ARM builds switch (the calculator's program, the arm-qemu and calib builds, the ARM unit suites); elsewhere
 * cs_run calls the function on the stack it is on and cs_os_call calls through. Plain C. */
#ifndef NDS4_CORE_STACK_H
#define NDS4_CORE_STACK_H
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* (integ/r7) the ARM unit tests that link prof.c without the core or this module (the standalone geometry engine's,
 * GEOM_STANDALONE: dl_cache, geom, geom_sa, gx_direct; and -DCS_NO_SWITCH: ndz, rom_cache) have no core stack: there
 * the call sites are plain calls */
#if defined(__arm__) && !defined(GEOM_STANDALONE) && !defined(CS_NO_SWITCH)
#define CS_SWITCH 1
#else
#define CS_SWITCH 0
#endif

/* the registered stack [cs_lo, cs_lo + cs_len) (0, 0: none) and the OS's sp saved by cs_run while a function runs on it
 * (0: nothing does) */
extern uintptr_t cs_lo, cs_len, cs_os_sp;
/* integ/r7: the switch (headless corestack=0|1, measurements; default 1, read at the open: noods_core.cpp new_core).
 * 0: g_core's stack is not registered, so every frame runs on the OS's stack (cs_run calls in place, the gates are tail
 * calls) and level 2's data list leaves the stack's page out (interp_glue.cpp sram_regions2, bit 1024). The Core's
 * layout (the packing, the tail) is the same either way. */
extern int nds_core_stack;

/* the CPU's sp */
static inline uintptr_t cs_sp(void)
{
#if CS_SWITCH
    uintptr_t sp;
    __asm__ volatile ("mov %0, sp" : "=r" (sp));
    return sp;
#else
    return 0;
#endif
}
/* 1 while the CPU runs on the core's stack */
static inline int cs_on(void)
{
#if CS_SWITCH
    return cs_sp() - cs_lo < cs_len;
#else
    return 0;
#endif
}

/* The stack: [lo, lo + len), len a multiple of 4 KB, lo 4 KB-aligned (noods_core.cpp new_core, for g_core). Paints it
 * (the depth measurement and the guard below). cs_set(0, 0): none (del_core, before the allocation is freed). Never
 * while a function runs on it (cs_run's caller is gone by then: open, reset and close run between frames). */
void cs_set(void *lo, size_t len);
/* fn(arg) on the core's stack (its top), back on the caller's stack after; fn's return value. Without a stack, inside
 * another cs_run (a frontend callback that ran the core again: none does) or on a non-ARM build: fn(arg) where it is.
 * After the return the guard words are checked (cs_guard_ok); a stack that went into them aborts with a log line. */
uint32_t cs_run(uint32_t (*fn)(void *), void *arg);
/* The gate (core_stack_arm.S cs_gate): fn(a0, a1, a2, a3) on the OS's stack when the caller runs on the core's stack
 * (below cs_os_sp: the frames cs_run's caller left there stay whole; cs_os_calls counts it), else a plain call where it
 * is. Word arguments only, at most four (nothing passed in memory); fn's r0, or r0:r1 for cs_os_call64. The ARM
 * builds; elsewhere (core_stack.c) a plain call. */
uint32_t cs_os_call(const void *fn, uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3);
uint64_t cs_os_call64(const void *fn, uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3);
/* The call sites' form: T f(a...) through the gate on the ARM builds (word-sized arguments and results only), a plain
 * call elsewhere. T may be void. */
#if CS_SWITCH
#define CS_OS0(T, f)             ((T) cs_os_call((const void *) (f), 0, 0, 0, 0))
#define CS_OS1(T, f, a)          ((T) cs_os_call((const void *) (f), (uintptr_t) (a), 0, 0, 0))
#define CS_OS2(T, f, a, b)       ((T) cs_os_call((const void *) (f), (uintptr_t) (a), (uintptr_t) (b), 0, 0))
#define CS_OS3(T, f, a, b, c)    ((T) cs_os_call((const void *) (f), (uintptr_t) (a), (uintptr_t) (b), (uintptr_t) (c), 0))
#define CS_OS4(T, f, a, b, c, d) ((T) cs_os_call((const void *) (f), (uintptr_t) (a), (uintptr_t) (b), (uintptr_t) (c), \
                                                 (uintptr_t) (d)))
#else
#define CS_OS0(T, f)             ((T) (f)())
#define CS_OS1(T, f, a)          ((T) (f)(a))
#define CS_OS2(T, f, a, b)       ((T) (f)(a, b))
#define CS_OS3(T, f, a, b, c)    ((T) (f)(a, b, c))
#define CS_OS4(T, f, a, b, c, d) ((T) (f)(a, b, c, d))
#endif
/* abort()'s first step on the calculator (platform_nspire.c __wrap_abort): fn() on the OS's stack for good when the CPU
 * is on the core's stack (the core's frames are given up: sram_abort then takes the mappings down, the stack's page
 * among them, from below them), else fn() here. fn does not return. */
void cs_leave(void (*fn)(void)) __attribute__((noreturn));

/* The guard: the stack's lowest CS_GUARD bytes are never meant to be reached (painted at cs_set; cs_run checks four of
 * their words after each run, every build). The deepest use so far (non-calculator builds: the painted words left,
 * read at cs_report) and the frames' count. */
#define CS_GUARD 1024u
#define CS_PAINT 0x5CA1AB1Eu
int cs_guard_ok(void);
uint32_t cs_deepest(void);     /* bytes from the top touched since cs_set (0 without a stack) */
extern uint32_t cs_runs, cs_os_calls, cs_guard_trips;
/* tests: the hooks a test puts behind the gate (core_stack suite) */
extern int cs_test_abort;      /* 0: a guard trip counts in cs_guard_trips and logs, no abort (tests) */

#ifdef __cplusplus
}
#endif
#endif

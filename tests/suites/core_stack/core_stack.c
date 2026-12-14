/* core_stack (perf/core-stack; DEVNOTES "core-stack"): the emulator core's own stack (src/core/sram/core_stack.h) under
 * qemu-arm -cpu arm926: the switch, the gate back to the OS's stack and the guard.
 * - cs_run: the function runs on the registered stack (its sp inside it, cs_on), the caller's sp comes back, the OS's
 *   sp is kept for the time of the call only; nested and stack-less calls run where they are.
 * - the gate (cs_os_call, the CS_OS macros): the callee runs on the OS's stack, below the frames cs_run's caller left,
 *   with its four arguments and its 32- or 64-bit result; off the core's stack a plain call.
 * - the C library's calls that reach the OS (core_stack_wrap.c with Makefile CS_WRAP_LD, sram_iowrap.c): each one made
 *   on the core's stack goes through the gate once (cs_os_calls), none made off it.
 * - the core's callbacks into the frontend, from real frames of the core on a made-up ROM: the strip sink, the
 *   profiler's clock and fe_vblank never run on the core's stack; the log hook and the save-type lookup called from it
 *   neither, and the log hook is never handed a line on it.
 * - the guard: a run that writes into the stack's lowest CS_GUARD bytes is counted (cs_test_abort 0) and aborts
 *   (probe "guard": exit 134, newlib_shim.c abort); the deepest use (cs_deepest) follows the painted words.
 * - cs_leave (the calculator's abort path): the function runs on the OS's stack with cs_os_sp cleared (probe "leave").
 * - integ/r7: the switch nds_core_stack (headless corestack=0): off, the open registers no stack, every frame runs on
 *   the OS's stack (cs_runs unchanged), and level 2's data list (default 0x5c6) leaves the stack's page out; on, that
 *   page is the list's first region.
 * A wrong switch fails here: a callback on the core's stack, a wrapper missing from the link, a guard not looked at. */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "check.h"
#include "fe_api.h"
#include "devices.h"
#include "core_stack.h"
#include "sram.h"
#include "prof.h"

void jit_logf(const char *fmt, ...);
int32_t noods_save_db_lookup(const uint8_t *header, uint32_t rom_size);
void noods_set_save_db(int32_t (*fn)(const uint8_t *header, uint32_t rom_size));

/* the test's own stack: 16 KB, page-aligned, like the Core's tail gives (devices.h noods_core_stack) */
#define LEN 16384u
static uint32_t stack_mem[LEN / 4] __attribute__((aligned(4096)));

static uintptr_t sp_now(void)
{
    uintptr_t sp;
    __asm__ volatile ("mov %0, sp" : "=r" (sp));
    return sp;
}
static int in_stack(uintptr_t a) { return a - (uintptr_t) stack_mem < LEN; }

/* ---- cs_run and the gate ---- */
static uintptr_t probe_sp, probe_os_sp;
static uint32_t probe_args[4], first_args[4];
static int probe_on;
static uint32_t probe(uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
    probe_sp = sp_now();
    probe_on = cs_on();
    probe_args[0] = a; probe_args[1] = b; probe_args[2] = c; probe_args[3] = d;
    return a ^ b ^ c ^ d;
}
static uint64_t probe64(uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
    probe_sp = sp_now();
    probe_on = cs_on();
    return ((uint64_t) (a + b) << 32) | (c + d);
}
static uint32_t nested_ran;
static uint32_t nested(void *arg)
{
    (void) arg;
    nested_ran = in_stack(sp_now()) ? 1 : 2;
    return 7;
}
static uint32_t on_core(void *arg)
{
    uint32_t *out = (uint32_t *) arg;
    volatile uint8_t local[64];
    local[0] = 1;
    out[0] = in_stack(sp_now()) && in_stack((uintptr_t) local);
    out[1] = cs_on();
    probe_os_sp = cs_os_sp;
    out[2] = cs_os_sp != 0 && !in_stack(cs_os_sp);
    /* the gate: the callee on the OS's stack, below what cs_run's caller left there */
    out[3] = cs_os_call((const void *) probe, 0x11, 0x2200, 0x330000, 0x44000000u);
    memcpy(first_args, probe_args, sizeof first_args);
    out[4] = !probe_on && !in_stack(probe_sp) && probe_sp < cs_os_sp && cs_os_sp - probe_sp < 256;
    uint64_t r64 = cs_os_call64((const void *) probe64, 1, 2, 3, 4);
    out[5] = (uint32_t) (r64 >> 32) == 3 && (uint32_t) r64 == 7 && !probe_on;
    out[6] = CS_OS4(uint32_t, probe, 1, 2, 4, 8) == 15 && !probe_on && !in_stack(probe_sp);
    /* (a cs_run inside a run: where it is) */
    out[7] = cs_run(nested, NULL) == 7 && nested_ran == 1;
    return 0x5A;
}
static void test_switch(void)
{
    uint32_t out[8] = { 0 };
    uintptr_t sp0 = sp_now();
    uint32_t runs = cs_runs, calls = cs_os_calls;
    cs_set(stack_mem, LEN);
    CHECK_EQ_U32(cs_deepest(), 0);
    CHECK(!cs_on());
    CHECK_EQ_U32(cs_run(on_core, out), 0x5A);
    CHECK(out[0]);                         /* ran on the core's stack, its locals there */
    CHECK(out[1]);                         /* cs_on */
    CHECK(out[2]);                         /* the OS's sp kept, not on the core's stack */
    CHECK_EQ_U32(out[3], 0x11 ^ 0x2200 ^ 0x330000 ^ 0x44000000u);
    CHECK_EQ_U32(first_args[0], 0x11);
    CHECK_EQ_U32(first_args[1], 0x2200);
    CHECK_EQ_U32(first_args[2], 0x330000);
    CHECK_EQ_U32(first_args[3], 0x44000000u);
    CHECK(out[4]);                         /* the callee on the OS's stack, just below the kept sp */
    CHECK(out[5]);                         /* the 64-bit result */
    CHECK(out[6]);                         /* the call sites' macro */
    CHECK(out[7]);                         /* nested: where it is */
    CHECK(probe_os_sp < sp0 && sp0 - probe_os_sp < 256);   /* the kept sp: cs_run's caller's, just below this frame */
    CHECK_EQ_U32(sp_now(), sp0);
    CHECK_EQ_U32(cs_os_sp, 0);
    CHECK(!cs_on());
    CHECK_EQ_U32(cs_runs, runs + 1);
    CHECK_EQ_U32(cs_os_calls, calls + 3);
    CHECK(cs_deepest() > 0 && cs_deepest() < 1024);
    CHECK(cs_guard_ok());
    /* off the core's stack the gate is a plain call */
    CHECK_EQ_U32(cs_os_call((const void *) probe, 1, 2, 4, 8), 15);
    CHECK(!probe_on && probe_sp < sp0);
    CHECK_EQ_U32(cs_os_calls, calls + 3);
    /* without a stack cs_run calls where it is */
    cs_set(NULL, 0);
    nested_ran = 0;
    CHECK_EQ_U32(cs_run(nested, NULL), 7);
    CHECK_EQ_U32(nested_ran, 2);
    CHECK_EQ_U32(cs_runs, runs + 1);
}

/* ---- the C library's OS calls through the gate ---- */
#define TMPF "build/tests/core_stack.tmp"
static int vsn(char *s, size_t n, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int r = vsnprintf(s, n, fmt, ap);
    va_end(ap);
    return r;
}
typedef struct { const char *name; uint32_t gated; int ok; } lib_t;
static lib_t libs[24];
static int nlibs;
/* (cs_os_calls read through a volatile pointer with a compiler barrier: GCC takes malloc and free for calls that
 * write no global of the program, and kept the counter in a register across them) */
#define CALLS (*(volatile uint32_t *) &cs_os_calls)
#define L(nm, expr) do { __asm__ volatile ("" ::: "memory"); uint32_t c0 = CALLS; int ok_ = (expr);   \
                         __asm__ volatile ("" ::: "memory"); libs[nlibs].name = nm;                    \
                         libs[nlibs].gated = CALLS - c0; libs[nlibs++].ok = ok_; } while (0)
static uint32_t lib_calls(void *arg)
{
    (void) arg;
    char buf[64];
    void *p = NULL, *q = NULL;
    FILE *f = NULL;
    nlibs = 0;
    L("malloc", (p = malloc(100)) != NULL);
    L("realloc", (p = realloc(p, 300)) != NULL);
    L("free", (free(p), 1));
    L("calloc", (q = calloc(4, 8)) != NULL && !((uint32_t *) q)[7]);
    L("free", (free(q), 1));
    L("fopen", (f = fopen(TMPF, "w+b")) != NULL);
    if (!f) return 1;
    L("setvbuf", setvbuf(f, NULL, _IOFBF, 256) == 0);
    L("fputs", fputs("ab", f) >= 0);
    L("fputc", fputc('c', f) == 'c');
    L("fprintf", fprintf(f, "%d\n", 42) == 3);
    L("fwrite", fwrite("xyz\n", 1, 4, f) == 4);
    L("fflush", fflush(f) == 0);
    L("ftell", ftell(f) == 10);
    L("fseek", fseek(f, 0, SEEK_SET) == 0);
    L("fgets", fgets(buf, sizeof buf, f) != NULL && !strcmp(buf, "abc42\n"));
    L("fread", fread(buf, 1, 4, f) == 4 && !memcmp(buf, "xyz\n", 4));
    L("fclose", fclose(f) == 0);
    L("snprintf", snprintf(buf, sizeof buf, "%u-%s", 7u, "q") == 3 && !strcmp(buf, "7-q"));
    L("vsnprintf", vsn(buf, sizeof buf, "%x", 0xabu) == 2 && !strcmp(buf, "ab"));
    L("printf", printf("%s", "") == 0);
    /* (mkdir: wrapped for the calculator, where Ndless has it; qemu's semihosting library has none) */
    return 0;
}
static void test_wraps(void)
{
    cs_set(stack_mem, LEN);
    CHECK_EQ_U32(cs_run(lib_calls, NULL), 0);
    CHECK(nlibs == 20);
    for (int k = 0; k < nlibs; k++) {
        if (libs[k].gated != 1 || !libs[k].ok)
            printf("  %s: gated %u ok %d\n", libs[k].name, (unsigned) libs[k].gated, libs[k].ok);
        CHECK_EQ_U32(libs[k].gated, 1);
        CHECK(libs[k].ok);
    }
    /* off the core's stack: no gate */
    uint32_t c0 = CALLS;
    void *p = malloc(10);
    free(p);
    char b[8];
    snprintf(b, sizeof b, "%d", 1);
    __asm__ volatile ("" ::: "memory");
    CHECK_EQ_U32(CALLS, c0);
    cs_set(NULL, 0);
}

/* ---- the core's callbacks from real frames (a made-up ROM, both CPUs in a loop) ---- */
static uint8_t rom[0x8000];
static uint32_t rom_on_core, rom_calls;
uint32_t rom_size(void) { rom_calls++; rom_on_core += cs_on(); return sizeof rom; }
int32_t rom_read(uint32_t off, void *dst, uint32_t len)
{
    rom_calls++;
    rom_on_core += cs_on() || in_stack((uintptr_t) dst);
    if (off >= sizeof rom) return 0;
    if (len > sizeof rom - off) len = sizeof rom - off;
    memcpy(dst, rom + off, len);
    return (int32_t) len;
}
static uint32_t vb_calls, vb_on_core;
int fe_vblank(const nds_frame_t *f)
{
    (void) f;
    vb_calls++;
    vb_on_core += cs_on();
    return 0;
}
static uint32_t strip_calls, strip_on_core;
static void strip_sink(int screen, int y, int lines, const uint16_t *pix)
{
    (void) screen; (void) y; (void) lines;
    strip_calls++;
    strip_on_core += cs_on() || in_stack((uintptr_t) pix);
}
static uint32_t clock_calls, clock_on_core, clock_t0;
static uint32_t test_clock(void)
{
    clock_calls++;
    clock_on_core += cs_on();
    return clock_t0 += 100;
}
static uint32_t log_calls, log_on_core;
static char log_last[200];
static void log_hook(const char *line)
{
    log_calls++;
    log_on_core += cs_on() || (cs_lo && (uintptr_t) line - cs_lo < cs_len);
    snprintf(log_last, sizeof log_last, "%s", line);
}
static uint32_t db_calls, db_on_core;
static int32_t save_db(const uint8_t *header, uint32_t size)
{
    (void) header; (void) size;
    db_calls++;
    db_on_core += cs_on();
    return 512;
}
static uint32_t from_core(void *arg)
{
    (void) arg;
    jit_logf("core stack test %d", 5);
    return (uint32_t) noods_save_db_lookup(rom, sizeof rom);
}
static void put32(uint32_t off, uint32_t v) { for (int k = 0; k < 4; k++) rom[off + k] = (uint8_t) (v >> (8 * k)); }
static void test_core(void)
{
    memset(rom, 0, sizeof rom);
    memcpy(rom, "CORESTACK   ", 12);
    memcpy(rom + 0x0C, "CSTK", 4);
    put32(0x20, 0x200); put32(0x24, 0x02000000u); put32(0x28, 0x02000000u); put32(0x2C, 4);
    put32(0x30, 0x1000); put32(0x34, 0x02380000u); put32(0x38, 0x02380000u); put32(0x3C, 4);
    put32(0x80, sizeof rom); put32(0x84, 0x4000);
    put32(0x200, 0xEAFFFFFEu);   /* b . */
    put32(0x1000, 0xEAFFFFFEu);
    noods_set_save_db(save_db);
    nds_core_set_strips(strip_sink);
    nds_options_t opt = { FE_API_VERSION, NDS_OPT_ROM_STREAM | NDS_OPT_JIT | NDS_OPT_RGB565 | NDS_OPT_SAVE_DB, 0, 0 };
    if (nds_core_open(&opt)) { CHECK(0); return; }
    CHECK(cs_len == NOODS_STACK_BYTES && cs_lo % 4096u == 0);   /* the Core's tail's stack registered (new_core) */
    nds_core_set_log(log_hook);
    uint32_t runs = cs_runs;
    prof_start(test_clock, 1000000, 1);
    CHECK_EQ_U32(nds_core_run(4), 4);
    prof_start(NULL, 0, 0);
    CHECK_EQ_U32(cs_runs - runs, 4);       /* every frame on the core's stack */
    CHECK(vb_calls >= 4);
    CHECK_EQ_U32(vb_on_core, 0);
    CHECK(strip_calls > 0);
    CHECK_EQ_U32(strip_on_core, 0);
    CHECK(clock_calls > 0);
    CHECK_EQ_U32(clock_on_core, 0);
    /* the log hook and the save-type lookup from the core's stack */
    cs_set((void *) cs_lo, cs_len);   /* (repainted: the depth of the next run alone) */
    db_calls = 0;
    CHECK_EQ_U32(cs_run(from_core, NULL), 512);
    CHECK(log_calls >= 1 && strstr(log_last, "core stack test 5") != NULL);
    CHECK_EQ_U32(log_on_core, 0);
    CHECK_EQ_U32(db_calls, 1);
    CHECK_EQ_U32(db_on_core, 0);
    CHECK(rom_calls > 0);
    CHECK_EQ_U32(rom_on_core, 0);
    CHECK(cs_deepest() > 0 && cs_guard_ok());
    nds_core_set_log(NULL);
    nds_core_close();
    CHECK(cs_len == 0);                    /* unregistered with the Core (del_core) */
    nds_core_set_strips(NULL);
    noods_set_save_db(NULL);
}

/* ---- integ/r7: the switch (corestack=0|1) and the stack's page in level 2's data list ---- */
void *blk_test_current(void);
int blk_test_sram_regions2(void *p, sram_region_t *out, int max);
uintptr_t blk_test_rows_block(void *p);
extern uint32_t nds_sram_data;
static void test_switch_off(void)
{
    nds_options_t opt = { FE_API_VERSION, NDS_OPT_ROM_STREAM | NDS_OPT_JIT | NDS_OPT_RGB565, 0, 0 };
    CHECK_EQ_U32(nds_core_stack, 1);           /* (the default) */
    CHECK_EQ_U32(nds_sram_data, 0x5c6u);
    for (int on = 1; on >= 0; on--) {
        nds_core_stack = on;
        if (nds_core_open(&opt)) { CHECK(0); return; }
        void *ctx = blk_test_current();
        uintptr_t stk = blk_test_rows_block(ctx) + NOODS_ROWS_BYTES;   /* (devices.h noods_core_stack) */
        CHECK(on ? cs_lo == stk && cs_len == NOODS_STACK_BYTES : cs_lo == 0 && cs_len == 0);
        sram_region_t rg[12];
        int n = blk_test_sram_regions2(ctx, rg, 12), has = 0;
        for (int i = 0; i < n; i++) has += rg[i].va == (uint32_t) (stk + NOODS_STACK_BYTES - 4096u);
        CHECK_EQ_U32(n, on ? 6u : 5u);
        CHECK_EQ_U32(has, (uint32_t) on);
        CHECK(!on || (rg[0].va == (uint32_t) (stk + NOODS_STACK_BYTES - 4096u) && rg[0].len == 4096u && rg[0].max_pages == 1));
        uint32_t runs = cs_runs, vb = vb_calls, vbc = vb_on_core;
        const uint32_t f0 = nds_core_frame_count();
        CHECK_EQ_U32(nds_core_run(f0 + 3), f0 + 3);
        CHECK_EQ_U32(cs_runs - runs, on ? 3u : 0u);   /* (off: every frame where nds_core_run is) */
        CHECK(vb_calls - vb >= 3 && vb_on_core == vbc);
        CHECK(!cs_on() && cs_os_sp == 0);
        nds_core_close();
        CHECK(cs_len == 0);
    }
    nds_core_stack = 1;
}

/* ---- the guard ---- */
static uint32_t deep(void *arg)
{
    uint32_t n = *(uint32_t *) arg;
    volatile uint8_t *b = __builtin_alloca(n);
    for (uint32_t k = 0; k < n; k += 64) b[k] = (uint8_t) k;
    return b[0];
}
static void test_guard(void)
{
    cs_set(stack_mem, LEN);
    cs_test_abort = 0;
    uint32_t trips = cs_guard_trips, n = 8192;
    cs_run(deep, &n);
    CHECK(cs_deepest() >= 8192 && cs_deepest() < 8192 + 512);
    CHECK(cs_guard_ok());
    CHECK_EQ_U32(cs_guard_trips, trips);
    n = LEN - CS_GUARD + 256;   /* into the guard, not past the stack's end */
    cs_run(deep, &n);
    CHECK(!cs_guard_ok());
    CHECK_EQ_U32(cs_guard_trips, trips + 1);
    cs_test_abort = 1;
    cs_set(NULL, 0);
}

/* ---- the probes: the guard's abort, cs_leave ---- */
static void left(void)
{
    /* on the OS's stack, for good: 42 says so */
    _exit(!cs_on() && !in_stack(sp_now()) && cs_os_sp == 0 ? 42 : 1);
}
static uint32_t leave(void *arg)
{
    (void) arg;
    cs_leave(left);
}
int suite_probe(int argc, char **argv)
{
    if (argc < 2) return -1;
    cs_set(stack_mem, LEN);
    if (!strcmp(argv[1], "guard")) {
        uint32_t n = LEN - CS_GUARD + 256;
        cs_run(deep, &n);   /* (aborts: 134) */
        return 0;
    }
    if (!strcmp(argv[1], "leave")) {
        cs_run(leave, NULL);
        return 1;
    }
    return -1;
}

void suite_run(void)
{
    test_switch();
    test_wraps();
    test_guard();
    test_core();
    test_switch_off();
}

/* What the headless runner (headless_main.c compiled with -DNDS_AUTOTEST) and the calculator autotest's server
 * (tns_autotest.c) ask of each other. The same runner is built for the speed model too (make arm-autotest), so that a
 * job's times and the model's are taken by the same code round the same frames. */
#ifndef AUTOTEST_H
#define AUTOTEST_H
#include <stdint.h>

/* ---- the clock of a timed job (profclock=0|1|2) ----
 * autotest_clock: counts, going up, wrapping at 2^32 (the calculator: its SP804 as it runs; the model: CPU cycles).
 * autotest_clock_begin / _end: measure the counts in 16M CPU cycles, before and after the job's frames. begin: 0 when
 * there is no such clock. end: NULL, or why the times cannot be used (the CPU's clock changed on the way).
 * autotest_cycles: counts as CPU cycles by that measure, whatever the CPU's clock is. */
uint32_t autotest_clock(void);
int autotest_clock_begin(void);
const char *autotest_clock_end(void);
uint64_t autotest_cycles(uint64_t counts);

/* 1 from a timed job's first mark on: the server then leaves the screen alone (its drawing would be in the times) */
extern int headless_timing;

/* The core's switches a job's arguments set, which nothing puts back: copied into store (save 1: at the server's
 * start) or from it (save 0: before every job). Returns the bytes used; store NULL: only counts them. */
/* The memory a run took for its arguments, given back (after it; the arguments are gone then) */
void headless_free(void);

#define HEADLESS_SWITCHES_MOST 512u
uint32_t headless_switches(uint8_t *store, int save);

/* ---- memprobe (autotest_probe.c): the memory's costs, instead of a game; the runner's exit ---- */
int autotest_probe(void);

/* ---- sram3probe: the hardware check of the on-chip SRAM's level 3 (tools/sram_probe/sram3_probe.c), instead of a game;
 * only in a server made with SRAM_PROBE=1. The job "sram3probe 1", with cable=1 the cable by hand; "sram3probe 0": 1000
 * bytes of the log of the run before, from=N on. What it asks of the server: one OS sleep with what the server does after each, 0 when refused;
 * the watchdog fed; a line on the screen; the USB bus (1 on, 0 off; 0 when the controller is no device's); the OS's
 * events so far ---- */
int sram3_probe_job(const char *folder, int show, int cable, long from);
int autotest_nap(void);
void autotest_feed(void);
void autotest_show(const char *text);
int autotest_bus(int on);
uint32_t autotest_events(void);

/* ---- the ROM (autotest_rom.c): the frontend's reader (src/app/romsrc.c), so packed games (.ndz) open too ---- */
int autotest_rom_open(const char *path, uint32_t cache_kb);
void autotest_rom_close(void);
#endif

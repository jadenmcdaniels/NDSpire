/* ON-CHIP MEMORY (M7: the hot code on the CX II's on-chip SRAM, src/core/sram/sram.h) in the program: the setting, the
 * crash marker and the status lines (DEVNOTES "M7 on-chip SRAM": the frontend; notes/review-sram1.md "What the frontend
 * must do"). gpSP r19's protocol (nspire_sram.c): a marker file that is not a .tns (gpsp_sram.run there,
 * nds4nspire_sram.run here, in the files folder), written and closed before the first SRAM write and removed when all
 * is back; found at a start: the setting is turned off and saved, and the player told once. The setting is kept in the
 * settings text (config.h sram, sram_seen). Since fe/trim (2026-12-13) there is no tile: On 2 at every start
 * that finds nothing (sram_mode_boot), off for a start that finds the marker, a mapping left or ESC held, and for the
 * rest of a run that found a page changed. CX II only (tns_main.c refuses any other model before). */
#ifndef APP_SRAMMODE_H
#define APP_SRAMMODE_H
#include <stddef.h>

#define SRAM_MARKER_FILE "nds4nspire_sram.run"

/* At the program's start (app_main, after jit_boot, before devices_start: no USB yet, the writes are direct): a mapping
 * a run left behind undone (sram_boot), the marker checked, the marker hook set; esc_held switches it off for this start
 * as it does the fast CPU; when none of these turned it off, On 2 (fe/trim; Test and Test 2 kept as they are); with the
 * setting on the hot code mapped now (sram_start: once a run, as gpSP does). */
void sram_mode_boot(int esc_held);
/* the message sram_mode_boot left for app.c (then 0): the title and the text, or NULL */
const char *sram_mode_boot_notice(const char **text);
/* Before every nds_core_open (and so nds_core_reset): the switch as the setting says, unless the run turned it off
 * (the setting takes effect at the next game open). */
void sram_mode_before_open(void);
/* After every nds_core_open, nds_core_reset and nds_core_close: the state into the log; a page found changed turns the
 * setting off and saves it (once). */
void sram_mode_after(const char *when);
/* The quit (app_main's end, before the last settings write and the USB shutdowns, gpSP's quit order): every mapping
 * off, the marker removed when all is back. */
void sram_mode_quit(void);
/* __wrap_abort (calculator, right after devices_abort) and the PC's SIGABRT: the mappings off, no file calls. */
void sram_mode_abort(void);
const char *sram_mode_value(void);                    /* "Off" / "On" / "Test" / "On 2" / "Test 2" (the log's line) */
void sram_mode_about_line(char *out, size_t n);       /* ABOUT's ON-CHIP line */
/* the logger's header line (proflog.c's hook): on or off and how many pages, for the speed test's on/off comparison */
const char *sram_mode_log_line(void);
/* tests: the USB-quiet wait before the marker's write (default: dev_quiet_wait_skip(QW_SETTINGS)); 0 = busy, skip */
extern int (*sram_mode_quiet_try)(void);
#endif

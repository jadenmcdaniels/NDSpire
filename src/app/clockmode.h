/* CPU SPEED (the CX II's clock raised while a game runs) in the program: the setting, the calls into gpSP r19's
 * nspire_clock.c (src/app/dev, copied; DEVNOTES "Frontend: the CPU speed") at gpSP's places, the marker's file-write
 * rules and the status lines. gpSP's protocol: a marker file that is not a .tns (gpsp_clock.run there,
 * nds4nspire_clock.run here, in the files folder) names the speed and the game; it is written and closed before the
 * clock is raised (no marker, no raise) and removed when the speed is normal again; found at a start, the setting goes
 * back to normal and is saved at once, and the next game says so once. Default normal; the settings text keeps
 * cpu_speed (gpSP's index: 0 normal, 1 408, 2 420, 3 432 MHz) and cpu_seen (what a start found).
 * After the second hostile review (notes/review-clock1.md): no raise while anything is on the USB port; no file write
 * while raised (dev_quiet_note_write's hook); a watch of the ticks against the real-time clock while raised; the OS left raised put back at the start.
 * 2026-12-12: the replay check and the real-time-clock second at a game's start are gone; a raised
 * speed applies at the start as gpSP's does, confirmed by gpSP's own timer measure, with the marker as the safety. */
#ifndef APP_CLOCKMODE_H
#define APP_CLOCKMODE_H
#include <stddef.h>

#define CLOCK_MARKER_FILE "nds4nspire_clock.run"   /* = nspire_clock.c's CLOCK_MARKER */
#define CLOCK_SPEEDS 4                              /* the choices offered: gpSP's indices 0-3 (review 2, 8: no 444) */

/* At the program's start (app_main, after sram_mode_boot, before devices_start: no USB yet, files written directly):
 * gpSP's nspire_clock_check_crash (the marker of a raised speed that did not end: normal, saved at once), then ESC held
 * forces normal as it does the other two risky settings. Registers the exit's put-back (atexit). */
void clock_mode_boot(int esc_held);
/* the message clock_mode_boot left for app.c (then NULL): ESC held, or the settings could not be written */
const char *clock_mode_boot_notice(const char **text);
/* gpSP's nspire_clock_game: at a game's open and at each return to it (the menu's end, after a state's write): the
 * setting's speed (the marker first), confirmed by gpSP's timer measure, or normal. path: the game's file. */
void clock_mode_game(const char *path);
/* gpSP's nspire_clock_normal: the menus, the game's close, a state's file write. The marker stays (as gpSP's). */
void clock_mode_normal(void);
/* around a state's file write in a game (gpSP's save_job_frame): normal for the write, raised again after; hold
 * returns whether it lowered */
int clock_mode_hold(void);
void clock_mode_release(int held);
/* the program's quit (gpSP's quit(): before the on-chip memory's stop, the last settings write and the USB
 * shutdowns): normal, then gpSP's nspire_clock_left_game (the marker removed, or kept with why when still raised) */
void clock_mode_quit(void);
/* 1 while the clock is counted as raised (after clock_mode_quit: gpSP's two tries at each call all failed) */
int clock_mode_raised(void);
/* __wrap_abort (calculator, after the devices' and the on-chip memory's stop, before the LCD and timer go back) and the
 * PC's SIGABRT: normal, no file call (the marker stays: the next start puts the setting to normal) */
void clock_mode_abort(void);
/* the tile (SETTINGS > MORE > CPU SPEED): Normal -> 408 -> 420 -> 432 -> Normal; returns the band's sentence */
const char *clock_mode_switch(void);
const char *clock_mode_value(void);                 /* "Normal" / "408 MHz" ... */
void clock_mode_help_line(char *out, size_t n);     /* the tile's band line */
void clock_mode_about_line(char *out, size_t n);    /* ABOUT's CPU SPEED line */
/* the HUD's clock part: NULL at the OS's own 396 MHz; "432 MHZ" raised; "USB CABLE: 288 MHZ" (the OS lowers the clock
 * while a USB cable is in) */
const char *clock_mode_hud(void);
int clock_mode_cable(void);                         /* the clock register at the OS's USB-cable x24 */
const char *clock_mode_log_line(void);              /* the logger's header line (proflog.c's hook) */
const char *clock_mode_last_message(void);          /* the last of gpSP's messages (tests) */
unsigned clock_mode_register_mhz(void);             /* the clock register's MHz now (0: none; logger-off part B) */
/* each frame of a game (fe_vblank, after devices_poll): something on the USB port -> the OS's speed now; the watch */
void clock_mode_frame(void);
/* 1 once after any switch (the pacer starts over) */
int clock_mode_switched(void);
const char *clock_mode_usb_in(void);                /* why no raise now ("USB IN" ...), NULL when nothing is in */
int clock_mode_marker_found(void);                  /* this start found the marker (app.c's combined message) */
unsigned clock_mode_raised_writes(void);            /* writes made while raised (tests: must stay 0) */
extern int clock_mode_test_usb, clock_mode_writes_abort;   /* tests: pretend a USB device; the PC aborts on a raised write */
/* tests: the USB-quiet wait before the marker's write (default dev_quiet_wait_skip(QW_SETTINGS)); 0 = busy, skip */
extern int (*clock_mode_quiet_try)(void);
extern int clock_mode_fail_write;                   /* tests: the marker's fopen("w") fails (1) or its fclose (2) */
/* the PC program's --clock-fake SPEC (comma-separated: cable, refuse=N, stuck=M, nolower, follows, freeze=M): the fake's knobs */
void clock_mode_fake(const char *spec);
/* tns_main.c, before nspire_exit_start (S2-3): a multiplier above x33 left by an earlier run put back with gpSP's
 * switch before any file of ours is written (the timer not set up yet: gpSP's measure reads 0 and its "a switch went
 * through" rule decides); clock_mode_boot says what it found. os_lcd: the LCD's base now (the OS's buffer) */
void clock_mode_early(unsigned short *os_lcd);
#endif

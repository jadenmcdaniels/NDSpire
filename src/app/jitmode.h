/* The fast CPU (the M4 JIT, FE_API 4 NDS_OPT_JIT) in the program: the self-test, the crash marker and the status lines
 * the player can read (notes/review-jit-hw.md "Recommended enabling protocol"; DEVNOTES "Frontend: the fast CPU
 * switch"). Everything lives in the settings text inside the program file (config.h: cpu_jit, jit_mask, jit_state,
 * jit_seen, jit_fatal, jit_info); there is no log file. Since fe/trim (2026-12-13) there is no tile: it is
 * on at every start (jit_boot), and off only for a run whose start found the marker not OK or ESC held, for the rest
 * of a run after a failed self-test, and for a game that does not fit with it (app.c: the open without it).
 *
 * The marker (cfg.jit_state), written to the program file before the step it guards and never held back for a later
 * frame:
 *   OK                   nothing risky under way
 *   TESTING              the self-test runs (before the first game with the JIT in a run)
 *   RUNNING <game file>  a game is open with the JIT (from just before nds_core_open to after nds_core_close)
 * A start that finds anything but OK (the last start froze, reset or aborted in one of those steps) switches the fast
 * CPU off for that start, keeps what it found in jit_seen, writes OK and tells the player once. So does ESC held at
 * the start. The start after is on again. */
#ifndef APP_JITMODE_H
#define APP_JITMODE_H
#include <stddef.h>
#include <stdint.h>

/* PC tests: a self-test mask to report instead of the core's (0 = the core's); the host's --jit-mask */
extern uint32_t jit_opt_fake_mask;
/* PC tests about other things (the host's --exact-cpu): jit_boot leaves the fast CPU off in this run, said in the log
 * only (their frames, memory and timing as before fe/trim's always-on) */
extern int jit_opt_exact;

/* At the program's start (app_main, after platform_init and nspire_exit_start, before USB): the core's log hooked, the
 * fast CPU on (fe/trim), the marker checked; esc_held (ESC down at the start) switches it off for this start. No
 * self-test here (review-fejit 1): it runs lazily, once a run, just before the first game opened with the JIT. No USB
 * yet: the writes are made directly. */
void jit_boot(int esc_held);
/* The message jit_boot left for app.c (then 0): bits (JIT_NOTICE_NOWRITE: the switch-off could not be written, so
 * this start only) */
enum { JIT_NOTICE_NONE, JIT_NOTICE_UNFINISHED = 1, JIT_NOTICE_ESC = 2, JIT_NOTICE_NOWRITE = 4 };
int jit_boot_notice(void);
/* Would a game open now try the JIT? (on, and the self-test passed or not yet run in this run; no side effect: Restart
 * game compares it with the running core's mode) */
int jit_ready(void);
/* A game's open: use the JIT? Runs the self-test first when it has not run in this run. 0 with *why set: the toast
 * that says why not (no silent switch-off, review-fejit 9); 0 with *why NULL: it is off in this run (told already). */
int jit_wanted(const char **why);
/* The toasts in the game (the HUD's place, 3 s) */
#define JIT_TOAST_MEMORY  "NOT ENOUGH MEMORY FOR THE FAST CPU"
#define JIT_TOAST_BUSY    "USB BUSY: FAST CPU NOT USED"
#define JIT_TOAST_NOWRITE "SETTINGS NOT WRITTEN: FAST CPU NOT USED"
#define JIT_TOAST_NOJIT   "FAST CPU NOT AVAILABLE IN THIS BUILD"
/* Around a game's open and close (app.c run_game_body): the marker RUNNING <game> written before an open with the
 * flag (0 + *why: not written, open without the flag); after the open, on = the core runs the JIT (0: the fallback,
 * marker OK again). jit_closing before nds_core_close keeps nds_jit_info's numbers; jit_closed sets the marker OK (the
 * caller writes the settings). */
int jit_opening(const char *game_file, const char **why);
void jit_opened(int on);
void jit_closing(void);
void jit_closed(void);
/* __wrap_abort (calculator, right after devices_abort) and the PC's SIGABRT: the JIT's fatal text into the settings,
 * the marker left as it is */
void jit_on_abort(void);
/* The core's log lines (nds_core_set_log): to platform_log, and the fatal one kept in memory for the abort */
void jit_core_log(const char *line);

/* What the player reads: the ABOUT page's lines (status, then up to two detail lines; "" = none). */
void jit_about_lines(char *status, size_t ns, char *d1, char *d2, size_t nd);

/* The settings written now, 1 when the program file has them (app.c settings_save: waits in place while the USB tree
 * is busy, at most 10 s, then writes, as every menu's write; the fakes: config_save). app_settings_try: the same, but
 * -1 and nothing written when that wait would end in a forced write. */
int app_settings_now(void);
int app_settings_try(void);
#endif

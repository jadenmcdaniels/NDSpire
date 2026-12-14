/* The logger (branch fe/prof1, DEVNOTES "The logger"): where a game frame's time goes, on the calculator.
 * src/prof/prof.h's buckets, read every 2 s of wall time into one line of a ring in memory (the last 10 minutes), with
 * a header at each game open and a summary at its close; written whole (never appended: gpSP r19 DEVNOTES "Writing
 * files by appending has garbled them on the calculator") to PROFLOG_FILE in the files folder, beside the device log,
 * only at safe points (a menu opens, a game closes, the quit) and only when the USB tree is quiet (dev_quiet.h). The
 * file keeps older runs in front, the oldest dropped first, under PROFLOG_CAP bytes. */
#ifndef APP_PROFLOG_H
#define APP_PROFLOG_H
#include "state_timing.h"
#include <stdint.h>
#include "fe_api.h"
#include "../prof/prof.h"

#define PROFLOG_FILE      "nds4nspire_log.txt.tns"
#define PROFLOG_CAP       (256u * 1024u - 1u)   /* the file stays under 256 KB */
#define PROFLOG_INTERVAL  2000u                 /* ms of wall time a line */
#define PROFLOG_LINES     400                   /* the ring: 300 interval lines (10 minutes) + headers, summaries */
#define PROFLOG_LINE_LEN  288   /* (geom2: 256 -> 288, the two geometry columns; an interval line is about 270) */

/* The platform's start (platform_init): the clock (NULL = off: nothing is measured, nothing written), its rate,
 * the measured CPU clock (0 = not known) and a line about the machine (OS version). */
void proflog_platform(prof_clock_fn clock, uint32_t hz, uint32_t mhz, const char *system);
/* logger-off: the time buckets in a game: off by default (the intervals' wall from one clock read a frame; nothing
 * wrapped, no bucket switch), on with the hidden settings key proflog=1 (as before: the buckets, the core's tasks
 * wrapped at the open) and during the speed test. Before nds_core_open. _on: the buckets run now. */
void proflog_buckets(int on);
int proflog_buckets_on(void);
/* logger-off part B: the diagnostic D lines after each interval (diag.h; app.c: the same key proflog=1). Before the
 * game's open. */
void proflog_diag(int on);
/* app.c's hooks */
void proflog_memory(uint32_t need_kb, uint32_t cache_kb, int ok);      /* memory_for: the "enough memory?" check */
/* geom2: the geometry skip for the next game's header (before proflog_game_open): on (kb: its heap), or off and why */
enum { PROFLOG_GEOM_NONE, PROFLOG_GEOM_ON, PROFLOG_GEOM_NO_HEAP, PROFLOG_GEOM_NOT_ASKED };
void proflog_geomskip(int state, uint32_t kb);
void proflog_game_open(const char *path, const char *title, const nds_options_t *opt, int jit_on);
void proflog_input_frame(uint32_t frame);   /* fe_vblank's input, before a load can change the core counter */
/* fe_vblank's end; last: the game ends after this frame (its interval closed, the menu bucket from here) */
void proflog_frame(const nds_frame_t *f, int drawn, int n, int layout, int sound_playing, int last);
int  proflog_menu_open(void);        /* closes the interval, writes the file (a safe point); returns the bucket before */
void proflog_menu_close(int old);
/* Use the same clock as the intervals. State records are buffered until a normal flush. */
state_timing proflog_state_begin(void);
void proflog_state(int saving, int slot, int result, int reason, int drive, const state_timing *timing);
void proflog_game_close(uint32_t frames);   /* the summary, then the file */
void proflog_quit(void);                    /* after the USB shutdowns: the file */
/* M7 (srammode.c): one more header line at each game open (ON-CHIP MEMORY's state), NULL = none */
extern const char *(*proflog_header_hook)(void);
extern const char *(*proflog_clock_hook)(void);   /* clock1: CPU SPEED's header line (clockmode.c) */

/* The speed test (SETTINGS > MORE > SPEED TEST): the open game unpaced for PROFLOG_ST_FRAMES game frames in each of
 * three ways (every frame drawn, both screens; the layout's screens, one frame in six drawn; nothing drawn), a T line
 * per way in the log. start: from the menu (the shown-screen mask in force). In fe_vblank: _unpaced (no wait), _render
 * (the render flag for the next frame: the test's, or the pacer's when no test runs) before proflog_frame; _result
 * once after the last way: the result page's text (NULL otherwise). A menu opened during the test ends it. */
#define PROFLOG_ST_FRAMES 600
void proflog_speedtest_start(uint32_t shown_mask);
int proflog_speedtest_unpaced(void);
int proflog_speedtest_render(int render);
uint32_t proflog_speedtest_ahead(uint32_t mask);   /* geom2: the ahead mask (FE_API 6) with the test's own frames */
const char *proflog_speedtest_result(void);

/* tests (fe_units) */
int  proflog_flush(const char *why);   /* why: "menu", "close", "quit"; 1 written, 0 nothing new or held (USB busy), -1 error */
unsigned proflog_lines(void);       /* lines made so far (the ring keeps the last PROFLOG_LINES) */
const char *proflog_line(unsigned k);   /* the k-th line made, NULL when dropped or not made */
void proflog_reset(void);
#endif

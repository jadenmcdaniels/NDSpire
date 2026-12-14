/* Pacing and frameskip: gpSP r19's rule (r19/gpsp nspire_frameskip.c, its top comment), the decision of
 * 2026-12-12 (gpSP's game logic: 60 pictures when there is headroom; in fast forward 60 pictures come before
 * extra game fps over 60; under 60 game fps a smooth picture, not a choppy one
 * and not a slideshow; match gpSP). DEVNOTES "dec12-pace".
 *
 * Frames are paced against a schedule of one per DS period (59.83 a second): ahead of it, wait for the deadline;
 * behind, never wait, and the next deadline is still the previous one plus a period, so frames that end early pay
 * back the time late ones took. The debt is bounded (PACER_DEBT_FP, dec05-pacer). Times in 32768 Hz ticks.
 *
 * Which frames are drawn (automatic, the default; gpSP's rule 1-3):
 *  1. Below 60 game frames a second the game's speed comes first, but a picture is left out only when its frame
 *     starts half a frame or more behind the schedule (PACER_LATE_SKIP), one at a time, so only as many as the
 *     shortfall needs; never more than the floor in a row (p->floor, the setting frameskip_max: one picture in
 *     floor + 1 at the least). (gpSP's lcd_picture_misses needs its LCD timed to the frame rate (nspire.c lcd_tune);
 *     ndspire's LCD keeps the OS's timing, about 60 Hz, so this is gpSP's rule without the lock: LATE_SKIP alone.)
 *  2. From 60 up the pictures come first: normal play draws every frame (nothing is late); fast forward draws a
 *     picture each period (a slot, about 60 a second, never more: the present waits for the LCD to take the last
 *     one, platform_flip_wait) and runs as many game frames between them as the rest of the time holds.
 *  3. Where 60 pictures would hold the game under 60, fast forward keeps a clock at full speed (the schedule, at most
 *     a frame ahead of now) and leaves a picture out by rule 1 against it.
 * Off (manual 1) draws every frame (the game slows if it must), but while USB sound plays it is automatic with a
 * floor of 1 (gpSP skip_for_sound: a late frame is a gap in the sound, a picture left out is not heard). Manual N
 * (2..10) draws one frame in N. (Until dec12-pace automatic chose a fixed 1 in n every 16 frames from the measured
 * costs, the largest n that kept 5 pictures a second (pacer_choose_h, PACER_PICS): NSMB World 1-1 at 47 game frames a
 * second showed 5 pictures a second. Gone.) */
#ifndef APP_PACER_H
#define APP_PACER_H
#include <stdint.h>

#define PACER_MAX_SKIP 10   /* manual: one frame in 10 at most (the setting frameskip 0..10) */
/* One DS frame in ticks, 16.16: 32768 / 59.82610 Hz (33,513,982 / (6 * 355 * 263)) = 547.72 ticks. */
#define PACER_FRAME_TICKS_FP 35895432u
#define PACER_FRAME_TICKS (PACER_FRAME_TICKS_FP >> 16)   /* 547 */
/* gpSP LATE_SKIP (FRAME_TICKS / 2): a picture is left out when its frame starts this far behind its time (8.3 ms) */
#define PACER_LATE_SKIP (PACER_FRAME_TICKS / 2)
/* dec05-pacer: the most the pacer stays behind its schedule, 16.16 ticks: two periods (1095.44 ticks, 33.43 ms).
 * Two because (1) the pacer before kept a debt up to 1093 ticks and forgave it whole at 1094, so the longest run of
 * frames back to back that sound and game timing can see stays what it was (1095 ticks against 1093); (2) a game
 * whose picture takes n frames, one heavy
 * and n - 1 light, fits its cycle when the heavy frame's overrun (at most (n - 1) periods) is carried: one period
 * for a 30 Hz game, two for a 20 Hz one; (3) the USB sound ring takes it (primed to 60 ms, dropping past 200 ms:
 * 33.4 ms more fits). A game slower than full speed stays two periods behind, so rule 1 holds it at its floor. */
#define PACER_DEBT_FP (2u * PACER_FRAME_TICKS_FP)
/* The floor's default and range (cfg.skip_max, settings key frameskip_max). gpSP's default Frameskip value is 4 (one
 * picture in 5); gpSP's usual setting is 1 (gpSP pace_test.c case "c1"), and on the calculator today
 * NSMB World 1-1 is slower than full speed even with nothing drawn, so the floor is what it shows: 1 in 5 there is
 * 8.5 pictures a second (a slideshow), 1 in 2 is 15.6 (DEVNOTES "dec12-pace"). */
#define PACER_FLOOR_DEFAULT 1
#define PACER_FLOOR_MAX 9
/* gpSP FF_MARGIN: 2 ms to spare before a fast forward picture's slot */
#define PACER_FF_MARGIN 66u

typedef struct {
    int manual;              /* the setting: 0 auto, 1 off (every frame drawn), 2..10 draw 1 of n */
    int floor;               /* auto: the most pictures left out in a row (1..PACER_FLOOR_MAX) */
    int sound;               /* USB sound plays (app.c, each frame): off is then auto with a floor of 1 */
    int ff;                  /* fast forward (pacer_set_ff) */
    int n;                   /* the 1/n in force, for the HUD and the log: manual's n (off: 1); 0 when automatic */
    int draw;                /* the decision for the next frame (pacer_draw_next) */
    int skipped;             /* frames not drawn since the last drawn one */
    int32_t late;            /* the next frame's start against its time at the last pacer_frame (ticks; > 0 behind) */
    uint32_t last_tick;      /* the frame's release (its cost is measured from here) */
    uint32_t deadline, deadline_frac;   /* when the next frame is due: ticks + 16-bit fraction */
    int started;
    /* measured costs (ticks 8.8, the mean of the first 8, then an eighth of each new one): a frame not drawn, a drawn one, and how far
     * frames fall from them (the mean distance); for the lookahead and fast forward's slots */
    uint32_t cost_skip, cost_drawn, spread;
    uint8_t n_skip, n_drawn, n_spread;   /* how many measured (up to 8: the mean until then) */
    /* fast forward: the next picture's slot, more to spare after a late one (gpSP ff_late_margin, 8.8), frames left
     * out since the last picture, the wait for the LCD before this frame's picture (not the frame's cost) */
    uint32_t ff_slot, ff_late_margin, ff_waited;
    int ff_slot_known, ff_skips;
    /* totals since pacer_init (the log at the game's end): frames, drawn ones, their ticks (pauses resync covered left
     * out) */
    uint32_t tot_frames, tot_drawn;
    uint64_t tot_ticks;
    /* HUD counters over the last second */
    uint32_t hud_t0, hud_frames, hud_drawn;
    int hud_speed, hud_fps10;   /* emulated speed in %, shown pictures a second x 10 */
} pacer_t;

void pacer_init(pacer_t *p, int manual);
/* Called once per emulated frame at vblank, after it was presented (drawn = 1) or not. now = ticks after the
 * frame's work. Returns the tick to wait until (equal to now = no wait; always now in fast forward). Decides the next
 * frame (pacer_draw_next). */
uint32_t pacer_frame(pacer_t *p, int drawn, uint32_t now);
/* 1 when the next frame should be drawn (call after pacer_frame). */
int pacer_draw_next(const pacer_t *p);
/* geom2 (FE_API 6 nds_core_set_render_ahead): the draw decisions of the 8 frames after the next one, bit k = frame
 * next + 1 + k, given next_drawn (what the frontend decided for the next frame: pacer_draw_next, or a forced draw).
 * Predicted by running the rule on a copy with the measured costs: exact for off and manual N (but for a forced
 * draw), for automatic at full speed (every frame) and at its floor (the floor's pattern); in between, where the
 * lateness decides, foreseen as drawn (a wrong guess costs the geometry a skip would have saved, never a pixel). */
uint32_t pacer_draw_ahead(const pacer_t *p, int next_drawn);
/* After a pause (menu, list): forget the deadline so no wait or burst follows. */
void pacer_resync(pacer_t *p, uint32_t now);
/* Fast forward on or off (the key): a new count, as gpSP's nspire_reset_timing after the toggle. */
void pacer_set_ff(pacer_t *p, int on, uint32_t now);
/* Fast forward: the ticks the present waited for the LCD to take the last picture (platform_flip_wait), before this
 * frame's pacer_frame: idle time, not the frame's cost. */
void pacer_ff_waited(pacer_t *p, uint32_t ticks);
#endif

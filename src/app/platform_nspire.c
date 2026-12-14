/* CX II back end of platform.h. From PocketSNES frontend/platform_nspire.cpp (f166d34), cut down to the CX II's
 * "flip" output and the keypad/touchpad reads:
 *   - the LCD: lcd_init(SCR_320x240_565) puts the CX II panel in its portrait scan (320 lines of 240 pixels);
 *     landscape pixel (x, y) belongs at column 239 - y of line x (PocketSNES platform_nspire.cpp:32-50). Each
 *     presented frame is turned (rotate.c, PocketSNES rotate.cpp) into the next of three portrait buffers and the
 *     LCD is pointed at it (LCD_BASE 0xC0000010), so it switches at its next refresh: no tearing
 *     (platform_nspire.cpp:878-942). Only the changed rectangles are turned, except into a buffer that has not yet
 *     had the current full generation (layout change, menu): that one gets the whole frame once.
 *   - keys: the four keypad words at 0x900E0010..1C, the touchpad's arrows folded into word 3 as PocketSNES does
 *     (platform_nspire.cpp:2414-2454), on_key_pressed() as bit 9 of word 0.
 *   - the touchpad: touchpad_scan() once per poll, touchpad_getinfo() once at start (DESIGN.md 2.5).
 *   - the timer: see timer_* below (a simplified form of PocketSNES timer_nspire.cpp's CX II "own"/"borrowed" modes,
 *     R12: 0x900C0080, the clock select shared with the OS's USB timer, is never written).
 * No DMA output or SRAM here; the clock switch is gpSP's (src/app/dev/nspire_clock.c), this file gives it the timer, the
 * OS's LCD buffer and a re-timing after each switch (clock1, below the timer). USB devices (SOUND=1): the waits sleep in the OS while a device wants it,
 * and the device layer's timer/key names are defined here (dev_compat.h); the timer is handed back by the exit's
 * hand-back (nspire_exit.c), not by platform_shutdown. */
#include <os.h>
#include <libndls.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include "platform.h"
#include "diag.h"   /* logger-off part B: the present's and the touchpad's spans with proflog=1 */
#ifdef APP_SOUND
void nspire_exit_step(const char *name);   /* nspire_exit.h (fe/polish1: the exit's step lines) */
#endif
#include "proflog.h"
#include "ptimer.h"
#include "rotate.h"
#include "../core/sram/core_stack.h"   /* perf/core-stack: abort() leaves the core's stack first */
#ifdef APP_SOUND
#include "nspire_os.h"
#endif

#define LCD_BASE    (*(volatile uint32_t *) 0xC0000010)
#define LCD_CURRENT (*(volatile uint32_t *) 0xC000002C)   /* the address the LCD reads now */
#define LCD_TIMING1 (*(volatile uint32_t *) 0xC0000004)
#define SCREEN_PIXELS (SCREEN_W * SCREEN_H)
#define PORTRAITS 3

static uint16_t screen[SCREEN_PIXELS] __attribute__((aligned(32)));
/* review-fe-hw 6: the program image is loaded at the OS malloc's alignment, not 32, so aligned(32) says nothing
 * about the cache lines: the buffers start at the first line boundary inside portrait_mem (16 pixels of slack), so
 * no cached variable shares a line with a pixel the LCD reads (their size is a multiple of 32 bytes: the line after
 * the last pixel is someone else's whole). */
static uint16_t portrait_mem[PORTRAITS * SCREEN_PIXELS + 16];
static uint16_t *portrait[PORTRAITS];
static uint32_t portrait_gen[PORTRAITS] = { ~0u, ~0u, ~0u };
static int current, portrait_ok;
static uint32_t os_lcd_base;

/* the rectangles of the last PORTRAITS presents: a buffer written PORTRAITS presents ago needs all of them */
#define MAX_RECTS 6
static app_rect hist[PORTRAITS][MAX_RECTS];
static int hist_n[PORTRAITS];
static uint32_t portrait_extra[PORTRAITS];
static uint32_t present_extra;

static uint32_t keys_now[4], keys_old[4];
static int has_pad, pad_w, pad_h;
static touchpad_report_t pad_report;
static char exe_dir[256], program_path[256], files_dir[256];

uint32_t nspire_cpu_mhz;   /* tns_main.c's measured clock */

/* ---------------------------------------------------------------- the timer ----
 * Timer block 0x900C0000 (SP804), first timer. If the OS does not run it (control bit 7 clear): "own", started free
 * running from 0xFFFFFFFF, 32-bit, undivided (control 0x82), at whatever clock the OS selected, and put back at
 * exit with its raw interrupt cleared (QUIT6, timer_nspire.cpp:30-37). If the OS runs it 32-bit, not one-shot, free
 * running or periodic with a period of 4 s or more: "borrowed", its count is followed and nothing is written (gpSP
 * r19 R12); in any other mode of the OS's: no timer (review-fe-hw 2: a one-shot or 16-bit count would stop the
 * ticks and hang the first wait). Its speed is timed once against the
 * CPU clock (a loop of known cycles at the clock tns_main measured). If it does not move, the ticks only move by
 * waiting (PocketSNES's fallback): no pacing, the game runs as fast as it can. */
#define T(off) (*(volatile uint32_t *) (0x900C0000 + (off)))
static int timer_mode;          /* 0 none, 1 own, 2 borrowed */
static uint32_t saved_load, saved_control, raw_last, timer_rate;
static uint64_t scale32;        /* 32.32: ticks a count (ptimer.h) */
static uint32_t ticks_acc, frac_acc, fallback_ticks;

static uint32_t timer_read(void) { return T(0x04); }

/* review-fe-hw 2: borrowed only in a mode it can follow (32-bit, not one-shot; periodic: 4 s or more), a scale
 * that is never 0; review 7: the 32.32 scale (the 16.16 one truncated 178.96 to 178 at 12 MHz: 0.54% fast). */
static void timer_init(void)
{
    saved_load = T(0x00);
    saved_control = T(0x08);
    int os_runs = (saved_control & SP804_ENABLE) != 0;
    if (os_runs && (!(saved_control & SP804_32BIT) || (saved_control & SP804_ONESHOT))) {
        timer_mode = 0;   /* one-shot or 16-bit: the OS's; not followed, not taken */
        return;
    }
    if (os_runs) timer_mode = 2;
    else {
        T(0x08) = 0;
        T(0x00) = 0xFFFFFFFFu;
        T(0x08) = 0x82;
        timer_mode = 1;
    }
    /* time it: 4,000,000 turns of SUBS + taken branch = 16M CPU cycles (tns_main.c's clock) */
    uint32_t mhz = nspire_cpu_mhz ? nspire_cpu_mhz : 396, loops = 4000000;
    uint32_t a = timer_read();
    __asm__ volatile ("1: subs %0, %0, #1\n\tbne 1b" : "+r" (loops) : : "cc");
    uint32_t b = timer_read();
    uint32_t moved = a - b;   /* counts down */
    if (timer_mode == 2 && (saved_control & SP804_PERIODIC) && b > a) moved = a + (saved_load - b) + 1;
    scale32 = ptimer_scale(moved, mhz, &timer_rate);
    /* the period now that the rate is known: periodic under 4 s can lose wraps between two reads */
    if (!scale32 || (timer_mode == 2 && !ptimer_borrowable(saved_control, saved_load, timer_rate))) {
        if (timer_mode == 1) { T(0x08) = 0; T(0x0C) = 1; T(0x00) = saved_load; T(0x08) = saved_control; }
        timer_mode = 0;
        return;
    }
    raw_last = timer_read();
}

static void timer_restore(void)
{
    if (timer_mode) (void) platform_ticks();
    fallback_ticks = ticks_acc;   /* from here the ticks move only by waiting, on from where they were */
    if (timer_mode == 1) {
        T(0x08) = 0;
        T(0x0C) = 1;   /* clear its raw interrupt */
        T(0x00) = saved_load;
        T(0x08) = saved_control;
    }
    timer_mode = 0;
}

uint32_t platform_ticks(void)
{
    if (!timer_mode) return fallback_ticks;
    return ptimer_follow(timer_read(), &raw_last, timer_mode == 2 && (saved_control & SP804_PERIODIC), saved_load,
                         scale32, &frac_acc, &ticks_acc);
}

/* clock1: what gpSP's nspire_clock.c reads of the platform (src/app/dev/nspire_clock_compat.h's names).
 * gpSP's nspire_timer_recheck after each switch: here only counted. (The re-timing against the CPU that was here
 * was circular, review 2 of clock1, 3: the count timed by the CPU at the register's MHz, the register just corrected
 * from that count. What is independent of the PLL is the real-time clock, which clockmode.c's watch reads.) One CX II counted 12,000,062 a second (FINDINGS Part 26), timed against the CPU at x33. */
uint16_t *nspire_clock_os_screen;
int nspire_clock_lcd_portrait;
static uint32_t switches;
uint32_t nspire_clock_ticks(void) { return platform_ticks(); }
int nspire_clock_timer_runs(void) { return timer_mode != 0; }
void nspire_clock_timer_recheck(void) { switches++; }
void nspire_clock_timer_info(uint32_t *rate, uint32_t *n)
{
    *rate = timer_rate;
    *n = switches;
}
#define RTC_SECONDS (*(volatile uint32_t *) 0x90090000)   /* the real-time clock: seconds, its own 32 kHz crystal */
uint32_t nspire_clock_rtc_seconds(void) { return RTC_SECONDS; }

/* review-fe-hw 2 and 12: every wait bounded (a timer that stops mid-run: at most ~2 s of polls), and without a
 * timer a CPU loop of the asked length (the menus' 1/60 s, a message's 10 s), not nothing. */
#define WAIT_POLLS 20000000u
/* review-fe2 N8: without a timer only the menus' and messages' waits spin (platform_wait_ui); a game frame's wait
 * just moves the ticks (the finding-12 fix had put a 1/60 s spin into every game frame) */
static void spin_ticks(uint32_t tick)
{
    int32_t d = (int32_t) (tick - fallback_ticks);
    if (d <= 0) return;
    if (d > (int32_t) TICK_HZ) d = (int32_t) TICK_HZ;
    uint32_t turns = ptimer_spin_turns((uint32_t) d, nspire_cpu_mhz ? nspire_cpu_mhz : 396);
    if (turns) __asm__ volatile ("1: subs %0, %0, #1\n\tbne 1b" : "+r" (turns) : : "cc");
    fallback_ticks = tick;
}

void platform_wait_ui(uint32_t tick)
{
    if (!timer_mode) spin_ticks(tick);
    else platform_wait_until(tick);
}

void platform_wait_until(uint32_t tick)
{
    if (!timer_mode) {
        if ((int32_t) (tick - fallback_ticks) > 0) fallback_ticks = tick;
        return;
    }
    if ((int32_t) (tick - platform_ticks()) > (int32_t) TICK_HZ) return;
#ifdef APP_SOUND
    /* gpSP's rule (r18 nspire/nspire.c:1118-1122, PocketSNES platform_nspire.cpp:2554-2565): while a device wants
     * the OS (nspire_os_wanted: the sound's bit), its tasks get the spare time, a tick's sleep whenever the OS's
     * tick comes before 'tick'. With nothing wanting it, the same spin as before. */
    nspire_os_idle = 1;
    for (uint32_t i = 0; i < WAIT_POLLS && (int32_t) (tick - platform_ticks()) > 0; i++)
        if (nspire_os_wanted) nspire_os_sleep_before(tick);
    nspire_os_idle = 0;
#else
    for (uint32_t i = 0; i < WAIT_POLLS && (int32_t) (tick - platform_ticks()) > 0; i++) {}
#endif
}

#ifdef APP_SOUND
/* dev_compat.h's timer, keys and hardware names for the device layer (src/app/dev) */
uint32_t nspire_ticks(void) { return platform_ticks(); }
int nspire_timer_runs(void) { return timer_mode != 0; }
void nspire_wait_until(uint32_t t) { platform_wait_until(t); }
uint32_t nspire_rtc_seconds(void) { return *(volatile uint32_t *) 0x90090000; }
void nspire_timer_log_text(char *t, uint32_t n)
{
    snprintf(t, n, "timer: mode %d (0 none, 1 own, 2 borrowed), saved load %08lx control %08lx, rate %lu Hz",
             timer_mode, (unsigned long) saved_load, (unsigned long) saved_control, (unsigned long) timer_rate);
}
int nspire_timer_clock_text(char *t, uint32_t n)
{
    snprintf(t, n, "clock select 900C0080: %08lx (read only)", (unsigned long) T(0x80));
    return 1;
}
/* nspire_exit.c's hand-back (and dev_exit_wraps.c's abort): the timer as the OS had it, once */
void nspire_timer_hand_back(void) { timer_restore(); }
int keys_raw_down(void)
{
    volatile uint32_t *kp = (volatile uint32_t *) 0x900E0010;
    if (kp[0] | kp[1] | kp[2] | kp[3] | (on_key_pressed() ? 1 : 0)) return 1;
    if (has_pad) {
        touchpad_report_t r;
        touchpad_scan(&r);
        return r.contact || r.pressed;
    }
    return 0;
}
#endif

/* ---------------------------------------------------------------- the screen ---- */
static int lcd_is_portrait(void)
{
    uint32_t clocks_per_line = ((*(volatile uint32_t *) 0xC0000008 >> 16) & 0x3FF) + 1;
    uint32_t lines = (LCD_TIMING1 & 0x3FF) + 1;
    /* review-fe-hw 11: and RGB565 (bpp code 6 in LCDControl bits 3:1), as PocketSNES platform_nspire.cpp:459-470 */
    uint32_t bpp = (*(volatile uint32_t *) 0xC0000018 >> 1) & 7;
    return clocks_per_line == SCREEN_H && lines == SCREEN_W && bpp == 6;
}

static void flush_dcache(const void *start, size_t size)
{
    uintptr_t a = (uintptr_t) start & ~31u, end = (uintptr_t) start + size;
    for (; a < end; a += 32) __asm__ volatile ("mcr p15, 0, %0, c7, c14, 1" : : "r" (a));
    __asm__ volatile ("mcr p15, 0, %0, c7, c10, 4" : : "r" (0));
}

uint16_t *platform_screen(void) { return screen; }

static void turn_rects(uint16_t *dst, const app_rect *r, int n)
{
    for (int i = 0; i < n; i++) {
        int x = r[i].x, y = r[i].y, w = r[i].w, h = r[i].h;
        if (x < 0) { w += x; x = 0; }
        if (y < 0) { h += y; y = 0; }
        if (x + w > SCREEN_W) w = SCREEN_W - x;
        if (y + h > SCREEN_H) h = SCREEN_H - y;
        if (w > 0 && h > 0) rotate_block(screen + y * SCREEN_W + x, SCREEN_W, x, y, w, h, dst);
    }
}

/* dec12-pace: the buffer last flipped to, and whether the LCD was seen reading it (platform_flip_wait) */
static uint32_t flipped;
static int flip_taken = 1;
static void flip_note(uint32_t start) { flipped = start; flip_taken = 0; }

/* gpSP nspire_flip_taken (nspire/nspire.c:1426): the LCD reads the buffer last flipped to, or has just read it (its
 * address at the buffer's end: the porches after it). Bounded at two DS periods (1094 ticks): an LCD stopped or slow
 * costs a fast forward frame 33 ms, never a hang. */
void platform_flip_wait(void)
{
    if (!portrait_ok || !timer_mode) return;
    uint32_t t0 = platform_ticks(), end = flipped + SCREEN_PIXELS * 2;
    while (!flip_taken && platform_ticks() - t0 < 1094) {
        uint32_t at = LCD_CURRENT;
        flip_taken = at > flipped && at <= end;
    }
}

void platform_present(const app_rect *dirty, int n, uint32_t full_gen)
{
    if (dirty && n == 0) return;
    if (!portrait_ok) {
        lcd_blit(screen, SCR_320x240_565);
        return;
    }
    /* this present's rectangles into the history; none given (or too many): a full frame for every buffer */
    if (!dirty || n > MAX_RECTS) { present_extra++; n = 0; }
    hist_n[current] = n;
    if (n) memcpy(hist[current], dirty, (size_t) n * sizeof *dirty);

    uint16_t *dst = portrait[current];
    /* the LCD reads this buffer only when frames come faster than it refreshes: wait for it to move on */
    uint32_t start = (uint32_t) dst, end = start + SCREEN_PIXELS * 2;
    uint32_t dt = DIAG_T0();
    for (int polls = 0; polls < 1000000; polls++) {
        uint32_t at = LCD_CURRENT;
        if (at < start || at >= end) break;
    }
    DIAG_ADD(flip_t, dt);
    if (portrait_gen[current] != full_gen || portrait_extra[current] != present_extra) {
        rotate_frame(screen, dst, ROTATE_FLIP_COLUMNS);
        portrait_gen[current] = full_gen;
        portrait_extra[current] = present_extra;
    } else {
        /* this frame's rectangles and the 2 presents' before (this buffer was written 3 presents ago); fe/polish1: each
         * place once (in a game the same screen rectangle three times: 2 x 1.4 ms of rotation a drawn frame saved) */
        app_rect all[PORTRAITS * MAX_RECTS], once[PORTRAITS * MAX_RECTS];
        int na = 0;
        for (int k = 0; k < PORTRAITS; k++)
            for (int i = 0; i < hist_n[k]; i++) all[na++] = hist[k][i];
        turn_rects(dst, once, platform_rects_cover(all, na, once));
    }
    dt = DIAG_T0();
    __asm__ volatile ("mcr p15, 0, %0, c7, c10, 4" : : "r" (0) : "memory");   /* drain the write buffer */
    DIAG_ADD(drain_t, dt);
    LCD_BASE = start;
    flip_note(start);
    current = (current + 1) % PORTRAITS;
}

int platform_present_direct(const uint16_t *src256, app_rect r, const app_rect *extra, int n_extra, uint32_t full_gen)
{
    if (!portrait_ok || n_extra < 0 || n_extra > MAX_RECTS) return 0;
    if (r.x < 0 || r.y < 0 || r.w != 256 || r.h != 192 || r.x + r.w > SCREEN_W || r.y + r.h > SCREEN_H) return 0;
    if (portrait_gen[current] != full_gen || portrait_extra[current] != present_extra) return 0;

    hist_n[current] = n_extra;
    if (n_extra) memcpy(hist[current], extra, (size_t) n_extra * sizeof *extra);

    uint16_t *dst = portrait[current];
    uint32_t start = (uint32_t) dst, end = start + SCREEN_PIXELS * 2;
    uint32_t dt = DIAG_T0();
    for (int polls = 0; polls < 1000000; polls++) {
        uint32_t at = LCD_CURRENT;
        if (at < start || at >= end) break;
    }
    DIAG_ADD(flip_t, dt);
    rotate_block(src256, 256, r.x, r.y, r.w, r.h, dst);
    app_rect all[PORTRAITS * MAX_RECTS], once[PORTRAITS * MAX_RECTS];
    int na = 0;
    for (int k = 0; k < PORTRAITS; k++)
        for (int i = 0; i < hist_n[k]; i++) {
            app_rect q = hist[k][i];
            if (q.x >= r.x && q.y >= r.y && q.x + q.w <= r.x + r.w && q.y + q.h <= r.y + r.h) continue;
            all[na++] = q;
        }
    dt = DIAG_T0();
    if (na) turn_rects(dst, once, platform_rects_cover(all, na, once));
    DIAG_ADD(rects_t, dt);
    dt = DIAG_T0();
    __asm__ volatile ("mcr p15, 0, %0, c7, c10, 4" : : "r" (0) : "memory");
    DIAG_ADD(drain_t, dt);
    LCD_BASE = start;
    flip_note(start);
    current = (current + 1) % PORTRAITS;
    return 1;
}

/* dec05 twod (platform.h; DEVNOTES "The picture turned straight into the LCD buffer"): the core writes the game's
 * picture into the next buffer itself while the frame runs; the present then turns only the other rectangles. */
static int turn_rect_ok(app_rect r)
{
    return r.x >= 0 && r.y >= 0 && r.w == 256 && r.h == 192 && r.x + r.w <= SCREEN_W && r.y + r.h <= SCREEN_H;
}
/* where DS pixel (0, 0) of rectangle r goes in buffer b: landscape (x, y) is column 239 - y of LCD line x */
static uint16_t *turn_place(int b, app_rect r) { return portrait[b] + r.x * SCREEN_H + (SCREEN_H - 1 - r.y); }
static void lcd_leave(const uint16_t *dst)
{
    uint32_t start = (uint32_t) dst, end = start + SCREEN_PIXELS * 2;
    for (int polls = 0; polls < 1000000; polls++) {
        uint32_t at = LCD_CURRENT;
        if (at < start || at >= end) break;
    }
}

uint16_t *platform_turn_target(app_rect r, uint32_t full_gen, uint32_t *pitch)
{
    if (!portrait_ok || !turn_rect_ok(r)) return NULL;
    if (portrait_gen[current] != full_gen || portrait_extra[current] != present_extra) return NULL;
    /* the core writes it during the next frame. review-dec05-B F3: no wait here, before the frame's work (the direct
     * path waits at the present, after it): when the LCD still scans this buffer (two flips less than a refresh apart)
     * the frame has no target and takes the rgb565 path. LCD_BASE names another buffer, so the scan cannot enter this
     * one before the next flip */
    uint32_t scan = LCD_CURRENT, start = (uint32_t) portrait[current];
    if (scan >= start && scan < start + SCREEN_PIXELS * 2) return NULL;
    *pitch = SCREEN_H;
    return turn_place(current, r);
}

/* the history rectangles outside r into buffer current, the drain, the flip (platform_present_direct's end) */
static void present_rest(app_rect r, const app_rect *extra, int n_extra)
{
    uint16_t *dst = portrait[current];
    hist_n[current] = n_extra;
    if (n_extra) memcpy(hist[current], extra, (size_t) n_extra * sizeof *extra);
    app_rect all[PORTRAITS * MAX_RECTS], once[PORTRAITS * MAX_RECTS];
    int na = 0;
    for (int k = 0; k < PORTRAITS; k++)
        for (int i = 0; i < hist_n[k]; i++) {
            app_rect q = hist[k][i];
            if (q.x >= r.x && q.y >= r.y && q.x + q.w <= r.x + r.w && q.y + q.h <= r.y + r.h) continue;
            all[na++] = q;
        }
    uint32_t dt = DIAG_T0();
    if (na) turn_rects(dst, once, platform_rects_cover(all, na, once));
    DIAG_ADD(rects_t, dt);
    dt = DIAG_T0();
    __asm__ volatile ("mcr p15, 0, %0, c7, c10, 4" : : "r" (0) : "memory");   /* drain the write buffer */
    DIAG_ADD(drain_t, dt);
    LCD_BASE = (uint32_t) dst;
    flip_note((uint32_t) dst);
    current = (current + 1) % PORTRAITS;
}

int platform_present_turned(const uint16_t *p, app_rect r, const app_rect *extra, int n_extra, uint32_t full_gen)
{
    if (!portrait_ok || !turn_rect_ok(r) || n_extra < 0 || n_extra > MAX_RECTS) return 0;
    if (portrait_gen[current] != full_gen || portrait_extra[current] != present_extra) return 0;
    if (p != turn_place(current, r)) return 0;
    present_rest(r, extra, n_extra);
    return 1;
}

/* p's lines are read: the data cache keeps them afterwards unless dropped (the LCD reads memory) */
const uint16_t *platform_present_again(const uint16_t *p, app_rect r, const app_rect *extra, int n_extra,
                                       uint32_t full_gen)
{
    if (!portrait_ok || !turn_rect_ok(r) || n_extra < 0 || n_extra > MAX_RECTS) return NULL;
    if (portrait_gen[current] != full_gen || portrait_extra[current] != present_extra) return NULL;
    uint16_t *d = turn_place(current, r);
    if (p == d) return NULL;
    uint32_t dt = DIAG_T0();
    lcd_leave(portrait[current]);
    DIAG_ADD(flip_t, dt);
    for (int x = 0; x < 256; x++) memcpy(d + x * SCREEN_H - 191, p + x * SCREEN_H - 191, 192 * sizeof(uint16_t));
    flush_dcache(p - 191, (size_t) (255 * SCREEN_H + 192) * sizeof(uint16_t));
    present_rest(r, extra, n_extra);
    return d;
}

void platform_turn_read(const uint16_t *p, uint16_t *pic256)
{
    for (int y = 0; y < 192; y++)
        for (int x = 0; x < 256; x++) pic256[y * 256 + x] = p[x * SCREEN_H - y];
    flush_dcache(p - 191, (size_t) (255 * SCREEN_H + 192) * sizeof(uint16_t));
}

void platform_turn_abandon(void) { portrait_gen[current] = ~0u; }

/* ---------------------------------------------------------------- input ---- */
void platform_poll(void)
{
    volatile uint32_t *kp = (volatile uint32_t *) 0x900E0010;
    memcpy(keys_old, keys_now, sizeof keys_now);
    keys_now[0] = kp[0] | (on_key_pressed() ? 0x200 : 0);
    keys_now[1] = kp[1];
    keys_now[2] = kp[2];
    keys_now[3] = kp[3];
    if (has_pad) {
        uint32_t arrows = 0;
        uint32_t dt = DIAG_T0();   /* logger-off part B: the I2C scan's time (its rate unchanged: once a poll) */
        touchpad_scan(&pad_report);
        DIAG_ADD(pad_t, dt);
        DIAG_COUNT(pad_n);
        switch ((tpad_arrow_t) pad_report.arrow) {
        case TPAD_ARROW_UP: arrows = 0x00010000; break;
        case TPAD_ARROW_UPRIGHT: arrows = 0x00050000; break;
        case TPAD_ARROW_RIGHT: arrows = 0x00040000; break;
        case TPAD_ARROW_RIGHTDOWN: arrows = 0x00140000; break;
        case TPAD_ARROW_DOWN: arrows = 0x00100000; break;
        case TPAD_ARROW_DOWNLEFT: arrows = 0x00500000; break;
        case TPAD_ARROW_LEFT: arrows = 0x00400000; break;
        case TPAD_ARROW_LEFTUP: arrows = 0x00410000; break;
        case TPAD_ARROW_CLICK: arrows = 0x00000002; break;
        default: break;
        }
        keys_now[3] = (keys_now[3] & 0xFF00FFFD) | arrows;
    }
}

int platform_key_down(int key)
{
    if (key <= 0 || key > NUM_KEYS) return 0;
    return (keys_now[(key - 1) >> 5] >> ((key - 1) & 31)) & 1;
}

int platform_key_pressed(int key)
{
    if (key <= 0 || key > NUM_KEYS) return 0;
    return ((keys_now[(key - 1) >> 5] & ~keys_old[(key - 1) >> 5]) >> ((key - 1) & 31)) & 1;
}

int platform_any_key_down(void) { return (keys_now[0] | keys_now[1] | keys_now[2] | keys_now[3]) != 0; }

void platform_touchpad(pad_state *out)
{
    memset(out, 0, sizeof *out);
    if (!has_pad) return;
    out->contact = pad_report.contact != 0;
    out->click = pad_report.pressed != 0;
    out->x = pad_report.x;
    out->y = pad_report.y;
    out->width = pad_w;
    out->height = pad_h;
}

/* ---------------------------------------------------------------- the rest ---- */
const char *platform_games_dir(void) { return exe_dir; }
const char *platform_files_dir(void) { return files_dir; }
const char *platform_program_path(void) { return program_path[0] ? program_path : NULL; }
int platform_quit_requested(void) { return 0; }
void platform_log(const char *fmt, ...) { (void) fmt; }
void platform_note_screen(const char *name, const char *selected) { (void) name; (void) selected; }
void platform_note_frame(uint32_t f) { (void) f; }
int platform_script_ds_input(uint32_t n, uint32_t *k, int *t, uint32_t *x, uint32_t *y)
{
    (void) n; (void) k; (void) t; (void) x; (void) y;
    return 0;
}

/* platform_ticks expresses the calibrated SP804 count (about 12 MHz) as 32,768 logical ticks per second.
 * Log the physical rate and the OS version from its id word (gpSP r19 nspire_os.c nspire_os_diag_system). */
static void prof_platform_start(void)
{
    static const struct { uint32_t id; const char *name; } os_ids[] = {
        { 0x1040e4d0u, "5.2.0.771 CX II" }, { 0x1040eae0u, "5.2.0.771 CX II-T" }, { 0x1040f3b0u, "5.2.0.771 CAS CX II" },
        { 0x10416cc0u, "5.3.0.564 CX II" }, { 0x10417460u, "5.3.0.564 CX II-T" }, { 0x10417da0u, "5.3.0.564 CAS CX II" },
        { 0x10429e10u, "6.2.0.333 CX II" }, { 0x1042a580u, "6.2.0.333 CX II-T" }, { 0x1042ae10u, "6.2.0.333 CAS CX II" },
        { 0x10429ec0u, "6.4.0.74 CX II" }, { 0x1042a600u, "6.4.0.74 CX II-T" }, { 0x1042aee0u, "6.4.0.74 CAS CX II" },
    };
    uint32_t id = *(volatile uint32_t *) 0x10000020u;
    const char *name = "not in gpSP's list";
    char sys[160];
    for (unsigned i = 0; i < sizeof os_ids / sizeof os_ids[0]; i++)
        if (os_ids[i].id == id) name = os_ids[i].name;
    snprintf(sys, sizeof sys, "OS %s (id %08lx), Ndless r%u, timer mode %d rate %lu Hz", name, (unsigned long) id,
             (unsigned) nl_ndless_rev(), timer_mode, (unsigned long) timer_rate);
    proflog_platform(timer_mode ? platform_ticks : NULL, TICK_HZ, nspire_cpu_mhz, sys);
}

int platform_init(int *argc, char **argv)
{
    snprintf(program_path, sizeof program_path, "%s", *argc > 0 ? argv[0] : "");
    snprintf(exe_dir, sizeof exe_dir, "%s", program_path);
    char *slash = strrchr(exe_dir, '/');
    if (slash) *slash = 0;
    else snprintf(exe_dir, sizeof exe_dir, "/documents/nds");
    /* the files folder in My Documents (HANDOFF-files-layout.md: zgpSP_files, zPocketSNES_files) */
    const char *docs = get_documents_dir();   /* "/documents/" */
    snprintf(files_dir, sizeof files_dir, "%sznds4nspire_files", docs ? docs : "/documents/");
    if (mkdir(files_dir, 0777) == 0) platform_files_changed = 1;

    has_pad = is_touchpad;
    if (has_pad) {
        touchpad_info_t *info = touchpad_getinfo();   /* once: it switches the pad's I2C page with IRQs off */
        if (info && info->width && info->height) { pad_w = info->width; pad_h = info->height; }
        else has_pad = 0;
    }
    timer_init();
    if (!lcd_init(SCR_320x240_565)) {
        timer_restore();
        show_msgbox("ndspire", "Could not set up the screen.");
        return 0;
    }
    os_lcd_base = LCD_BASE;
    uint16_t *base = (uint16_t *) (((uintptr_t) portrait_mem + 31) & ~(uintptr_t) 31);
    for (int k = 0; k < PORTRAITS; k++) portrait[k] = base + k * SCREEN_PIXELS;
    memset(portrait_mem, 0, sizeof portrait_mem);
    flush_dcache(portrait_mem, sizeof portrait_mem);   /* never read afterwards: the data cache only fills on reads */
    portrait_ok = lcd_is_portrait();
    nspire_clock_os_screen = (uint16_t *) os_lcd_base;   /* clock1: gpSP's os_screen and nspire_lcd_portrait */
    nspire_clock_lcd_portrait = portrait_ok;
    prof_platform_start();
    return 1;
}

/* review-fe-hw 1: one restore for every way out (the normal quit and abort()): the LCD on the OS's buffer and the
 * timer as the OS had it, each once. Ndless's abort() (an uncaught bad_alloc in the core: spi.cpp:94,
 * cartridge.cpp:148) only sets the LCD mode bits and leaves with _exit (no atexit handler), so the LCD kept
 * scanning the freed program; it is linked as __wrap_abort (mk/tns.mk -Wl,--wrap=abort), as PocketSNES's
 * dev_exit_wraps.c:95-110. With SOUND=1 the timer is handed back by the exit's hand-back (nspire_exit.c's atexit,
 * after the USB shutdowns, whose bounds are timed by it: gpSP's order), and on abort by __wrap_abort below after
 * devices_abort. */
static int restored;
void devices_abort(void) __attribute__((weak));   /* the USB drivers' bounded stop (SOUND=1) */
void app_on_abort(void) __attribute__((weak));    /* app.c: the JIT's fatal text into the settings (jitmode.c) */
void sram_mode_abort(void) __attribute__((weak)); /* srammode.c: the on-chip SRAM's mappings and bytes back */
void clock_mode_abort(void) __attribute__((weak)); /* clockmode.c: the CPU clock back to the OS's */
static void platform_restore(int timer_too)
{
    if (!restored) {
        restored = 1;
        if (os_lcd_base) LCD_BASE = os_lcd_base;
        lcd_init(SCR_TYPE_INVALID);
    }
    if (timer_too) timer_restore();
}

void __real_abort(void) __attribute__((noreturn));
static void abort_steps(void) __attribute__((noreturn));
/* perf/core-stack: an abort() from inside a frame (the JIT's fatal error, a failed allocation in the core, the core
 * stack's guard: core_stack.c) comes on the core's own stack, whose top page the on-chip SRAM mover may hold. Every
 * step below (the clock switch, the USB stop, the SRAM's mappings and bytes put back, the settings write) then runs on
 * the OS's stack, below the frames nds_core_run's caller left there: the core's frames are given up first
 * (core_stack.h cs_leave), before the mappings are taken down from under them. */
void __wrap_abort(void)
{
    cs_leave(abort_steps);
}
static void abort_steps(void)
{
    static int in;
    if (!in) {
        in = 1;
        /* clock1: the OS's clock back first (review-clock1 S2-6: a USB stop that times out writes the exit trail and
         * restarts: not at a raised clock), no file call (the marker stays). A raised clock means nothing was on the
         * USB port (no raise with anything in; an arrival lowers in its frame), so no host controller is live for this
         * switch. Before the timer and the LCD go back: the switch times against the one, uses the other's buffer. */
        if (clock_mode_abort) clock_mode_abort();
        if (devices_abort) devices_abort();   /* its bounds are timed by the timer */
        if (sram_mode_abort) sram_mode_abort();   /* M7 (review-sram1 finding 2): the SRAM mappings off, no file call */
        /* the OS's LCD and timer back (review-fejit2 N1: before the write below, so a crash inside that write on a
         * damaged heap returns to the OS with its own screen and tick) */
        platform_restore(1);
        /* then, with USB stopped and the OS's keypad line still off (gpSP R6: no file call after the hand-back,
         * nspire_exit.c:507-517; review-fejit 2): one settings write, only for the JIT's own fatal error
         * (jit_on_abort; never for a bad_alloc, whose heap may be what failed). A second abort inside it finds `in`
         * set and goes straight to Ndless's abort. */
        if (app_on_abort) app_on_abort();
#ifdef APP_SOUND
        nspire_os_hand_back();               /* the keypad line and the LCD cursor (nspire_exit.c's last step) */
#endif
    }
    __real_abort();
}

void platform_shutdown(void)
{
#ifdef APP_SOUND
    platform_restore(0);
#else
    platform_restore(1);
#endif
    /* review-fe-hw 9: the OS's file list is a cached copy that never re-reads a folder after a program's renames
     * (PocketSNES platform_nspire.cpp:668-676). fe/polish1 item 4: read again only when it would show a name that is
     * gone (platform_common.c; gpSP r19 nspire.c:1290-1300): a CX II's exits took 10.3 and 12.0 s here after a
     * battery save's replace, which leaves every name there. The steps go into the device log's exit line. */
    const char *why = platform_file_list_stale();
#ifdef APP_SOUND
    nspire_exit_step(why ? "the program's last steps" : "the program's last steps (the OS's file list kept: no name it shows went)");
#endif
    if (why) {
        refresh_osscr();
#ifdef APP_SOUND
        static char line[400];
        snprintf(line, sizeof line, "the OS's file list read again (%s)", why);
        nspire_exit_step(line);
#endif
    }
}

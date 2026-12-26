/* Calculator autotest server (make tns-autotest): the headless runner (src/fe/headless_main.c, the same source as the
 * PC and arm-qemu builds) on the calculator, run job after job from files a PC sends over USB (tools/calc_run.sh), so
 * after one start by hand no one has to touch the calculator.
 *
 * Between jobs the program sleeps in the OS (nspire_os_sleep, gpSP's and ND Screen Mirror's TCC_Sleep), so the OS's
 * own USB link keeps working: nspire-link can list the folder and put files while it waits (not get them: the OS
 * never finishes sending a file while a program has its main task, see result_names). During a job the OS gets no time:
 * the calculator does not answer USB until the job ends. Each job runs under the SP805 watchdog
 * (measured against the real-time clock; see wd_calibrate): a job that hangs restarts the calculator.
 *
 * Files, all in the folder the program is in (the OS adds .tns to every name):
 *   ndspire_autotest_job.txt.tns      sent by the PC: the headless runner's arguments, ROM first, then FRAMES, then
 *                                     key=value (headless_main.c's list). White space separates them; a line starting
 *                                     with # is a comment. Relative paths (the ROM, args=, out=, loadstate=,
 *                                     savestate=N:, wav=, cpustats=, jitmap=, evlog=, also inside an args= file,
 *                                     and dump='s pictures when there is no out=) are taken from this folder.
 *                                     timeout=SECONDS (1 or more) is the program's own (the watchdog's time,
 *                                     default 600), not passed on, and so is job_id=NAME (the result's second line
 *                                     is then "job_id NAME": the PC knows the result is this job's); neither may
 *                                     be in an args= file. The last line must be "job_end" (calc_run.sh
 *                                     adds it): the server takes the file, and deletes it, only when that line is
 *                                     there, so never a half-arrived one; without it after 10 s the answer is
 *                                     "status job_incomplete", over 2046 bytes "status job_too_long", arguments it
 *                                     cannot use (fewer than ROM FRAMES, a bad timeout=, an args= file it cannot
 *                                     read, too many) "status bad_job".
 *   ndspire_autotest_oSEQ_NNN_HEX.tns the result again as the names of empty files (result_names): the way the PC
 *                                     reads it while the server runs, when the OS sends no file. A result over
 *                                     1536 bytes goes out as its first lines, "note truncated N of M bytes left
 *                                     out", and its last lines (with "exit N"); all of it is in the result file.
 *                                     SEQ starts at the clock's seconds, so it grows over restarts too. When the
 *                                     result file cannot be written the job is not run: "status no_result_file";
 *                                     nor when the job file cannot be deleted: "status job_file_stuck".
 *   ndspire_autotest_result.txt.tns   written whole when the job ends (written as ..._part first, then renamed, so a
 *                                     PC never reads half of one): "autotest_begin", "mhz N", the runner's standard
 *                                     output, "exit N", "autotest_end".
 *   ndspire_autotest_err.txt.tns      the runner's standard error, written before the result appears.
 *   ndspire_autotest_ping.tns         sent by the PC; deleted by the server within about a second: it is up.
 *   ndspire_autotest_quit.tns         sent by the PC: the server quits (as does the Esc key).
 *   ndspire_autotest_cmd.txt.tns      sent by the PC: a test of the wait itself (run_cmd), one line ending in a
 *                                     newline (taken only when that is there), answered by
 *   ndspire_autotest_say_TEXT.tns     an empty file whose name is the answer (a listing shows it: no download).
 *                                     A job, a command and the quit sent over the data channel make none of these
 *                                     (each file a PC sends or deletes is a message box on the calculator when no
 *                                     program runs, and one more thing for the OS's link while one does).
 *   (no file)                         the data channel: a service of the server's own in the OS's link, over which
 *                                     tools/calc_nn.c reads the result whole and sends a job (DATA CHANNEL below,
 *                                     nn_proto.h, docs/CALC-CHANNEL.md). Up from the start; cmd "nn" says if it is.
 *   ndspire_autotest_sram.tns         marker present while a job has the on-chip SRAM mapped (sram_marker). Found at start:
 *                                     no job of that server gets the SRAM
 *   ndspire_autotest_running.tns      marker holding the job, present while a job runs. Found at start (the job hung
 *                                     and the watchdog restarted the calculator, or it crashed): a result
 *                                     "status previous_run_did_not_end" with the job is written, the marker removed,
 *                                     and the server goes on. A job file found at start is run as the first job.
 *
 * Between jobs the runner's own globals (headless_main.c's statics) are put back as loaded: its .data and .bss are
 * renamed hl_data and hl_bss when it is compiled (mk/tns.mk) and copied back before each job. The core's switches
 * that the runner sets from arguments (nds_r3d_mode and the like) are not: a job that depends on one names it.
 *
 * The screen says what the server is doing (WAITING, RUNNING with the frame and the seconds, the last result), redrawn
 * once a second. No message box on the way (a box waits for a key). Speed numbers are not printed: USB power caps the clock at
 * 288 MHz; use the frontend's Speed test on battery for those. */
#include <os.h>
#include <nucleus.h>
#include <libndls.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ptimer.h"
#include "nspire_os.h"
#include "draw.h"
#include "fe_api.h"
#include "autotest.h"
#include "autotest_clock.h"
#include "heap_track.h"
#include "autotest_loop.h"
#include "build_id.h"
#include "nn_proto.h"
#include "../core/cpu/cpu_select.h"   /* the core's paths set from a job's arguments (run_job) */
#include "../core/sram/core_stack.h"  /* cs_leave (__wrap_abort) */

int headless_main(int argc, char **argv);   /* headless_main.c, compiled with -Dmain=headless_main */
extern int nds_sram __attribute__((weak));   /* the on-chip SRAM's quit, as headless_main.c's end (src/core/sram/sram.c) */
int sram_active(void) __attribute__((weak));
void sram_quit(void) __attribute__((weak));
int sram_boot(void) __attribute__((weak));
void sram_set_marker(int (*fn)(int on)) __attribute__((weak));
const char *sram_state(void) __attribute__((weak));

#define REG(a) (*(volatile uint32_t *) (a))
#define STR_(x) #x
#define STR(x) STR_(x)
#define JOB_NAME    "ndspire_autotest_job.txt.tns"
#define RESULT_NAME "ndspire_autotest_result.txt.tns"
#define PART_NAME   "ndspire_autotest_result_part.txt.tns"
#define IDLE_NAME   "ndspire_autotest_idle.txt.tns"
#define IDLE2_NAME  "ndspire_autotest_idle2.txt.tns"
#define ERR_NAME    "ndspire_autotest_err.txt.tns"
#define MARK_NAME   "ndspire_autotest_running.tns"
#define SRAM_NAME   "ndspire_autotest_sram.tns"
#define PING_NAME   "ndspire_autotest_ping.tns"
#define QUIT_NAME   "ndspire_autotest_quit.tns"
#define CMD_NAME    "ndspire_autotest_cmd.txt.tns"
#define SAY_PREFIX  "ndspire_autotest_say_"
#define OUT_PREFIX  "ndspire_autotest_o"
#define OUT_BYTES   24            /* of the result in one file's name (as hex) */
#define OUT_MOST    1536          /* bytes of a result sent this way (a longer one: its head and tail, result_names) */
#define OUT_TAIL    320           /* of them the result's end, when it is longer */
#define OUT_NOTE    64            /* room for the "note truncated" line */
#define JOB_END     "job_end"     /* the job file's last line */
#define JOB_WAIT_S  10u           /* a job file without that line is given this long to finish arriving */
#define MAX_ARGS    128
#define DEFAULT_TIMEOUT_S 600
#define SLEEPS_PER_CHECK  50          /* OS ticks (10 ms) between looks at the files */

static char dir[256];
static char p_job[300], p_result[300], p_part[300], p_idle[300], p_idle2[300], p_err[300], p_mark[300], p_sram[300], p_ping[300], p_quit[300], p_cmd[300], p_say[360];
static int in_job;

/* ---- the screen: what the server is doing, so someone looking at the calculator can tell waiting from running from
 * stuck. Drawn with the frontend's draw.c into our own 320x240 picture and copied to the LCD (lcd_blit); once a
 * second while waiting and during a job (the count of seconds moving says it is alive). ---- */
static uint16_t fb[SCREEN_W * SCREEN_H];
uint16_t *platform_screen(void) { return fb; }
static int scr_on;
/* Shown from a buffer of our own, the LCD controller pointed at it (the music player's display_begin, keep_display
 * and display_present, ~/nspire/musicplayer platform/calc_main.c): lcd_blit copies into the buffer the OS draws its
 * own screen in, and the OS, which runs while the server waits, drew over it (the two screens flashed in turn). The
 * OS goes on drawing into its buffer, unseen; when it points the controller back there, scr_keep points it here. */
#define LCD_UPBASE  0xC0000010u
static uint16_t lcd_native[SCREEN_W * SCREEN_H] __attribute__((aligned(32)));
static uint32_t lcd_os_base;
static int lcd_owned, lcd_portrait, lcd_shown;

static void scr_begin(void)
{
    unsigned cols = ((REG(0xC0000008u) >> 16) & 0x3FFu) + 1, rows = (REG(0xC0000004u) & 0x3FFu) + 1;
    unsigned bpp = (REG(0xC0000018u) >> 1) & 7u;
    lcd_os_base = REG(LCD_UPBASE);
    if (bpp == 6 && cols == 240 && rows == 320) { lcd_portrait = 1; lcd_owned = 1; }        /* the CX II's panel */
    else if (bpp == 6 && cols == 320 && rows == 240) { lcd_portrait = 0; lcd_owned = 1; }
    scr_on = lcd_owned ? 1 : (lcd_init(SCR_320x240_565) ? 1 : 0);
}

static void scr_keep(void)   /* after the OS's time */
{
    if (lcd_owned && lcd_shown && REG(LCD_UPBASE) != (uint32_t) (uintptr_t) lcd_native)
        REG(LCD_UPBASE) = (uint32_t) (uintptr_t) lcd_native;
}

static void scr_end(void)
{
    if (!scr_on) return;
    scr_on = 0;
    if (lcd_owned) { if (lcd_shown) REG(LCD_UPBASE) = lcd_os_base; lcd_shown = 0; }
    else lcd_init(SCR_TYPE_INVALID);
}

static void scr_present(void)
{
    if (!lcd_owned) { lcd_blit(fb, SCR_320x240_565); return; }
    if (lcd_portrait)   /* landscape (x, y) at pixel 239 - y of LCD line x */
        for (int x = 0; x < SCREEN_W; x++) {
            uint16_t *d = lcd_native + x * SCREEN_H + SCREEN_H - 1;
            const uint16_t *src = fb + x;
            for (int y = 0; y < SCREEN_H; y++, src += SCREEN_W) *d-- = *src;
        }
    else memcpy(lcd_native, fb, sizeof fb);
    for (uintptr_t a = (uintptr_t) lcd_native; a < (uintptr_t) (lcd_native + SCREEN_W * SCREEN_H); a += 32)
        __asm__ volatile ("mcr p15, 0, %0, c7, c10, 1" : : "r" (a) : "memory");   /* out of the data cache */
    __asm__ volatile ("mcr p15, 0, %0, c7, c10, 4" : : "r" (0) : "memory");
    lcd_shown = 1;
    REG(LCD_UPBASE) = (uint32_t) (uintptr_t) lcd_native;
}
/* ---- left alone: the server must not sit on the calculator for hours (2026-12-19: jammed and unseen overnight, the
 * screen lit, the battery flat by morning).
 * - No word from the PC (a job, a ping, a command) for idle_quit_s and the battery low (low_pct), or not charging and
 *   IDLE_FALL points under its highest since that word (the cable out): it quits, and the OS has the calculator again
 *   (its own dimming and standby). With the battery holding it stays, for the next job. With no reading of the battery
 *   the time alone counts. cmd "idle N" changes the seconds, 0: never. While the OS's events are not taken (drain_on 0)
 *   it quits after IDLE_JAM_S even so: the link may have jammed, and only the quit frees it (idle_limit).
 * - The backlight (a CX II's 0x90130014: 0 brightest, 225 darkest, nspire_os.c; BL_OFF: past the OS's darkest). While
 *   waiting: CARE_DIM_S after the last key or job at its darkest step that still reads, CARE_OFF_S after it off. The PC
 *   asking something does not light it (but cmd "bright N" does). A key lights it again, and does nothing else then (Esc
 *   would quit). + and -: gpSP's 20 steps, and 0, off at once: then a key other than these shows the screen for
 *   BL_PEEK_S. The OS's own value back at the exit.
 * - The battery: a CX II's ADC at 900B0000 (12-bit data at +4 n, clock gate bit 20 of 90140060), channel 1: it falls
 *   with the battery, a little with the backlight on, and is some 10 higher while it charges. Its scale is two looks at the
 *   OS's own percentage on one calculator (2026-12-22): 814 at 10%, 846 at 50%. So "about". The OS itself shows
 *   only 100, 75, 50, 25, 10 and 2, by the voltage (falling: under 3.9, 3.8, 3.74, 3.65 and 3.5 V; some 4.43 mV a count).
 *   Its charger setting is the same for a PC and a wall charger: the one CHG_ON is. A job is refused (status battery_low)
 *   under low_pct; cmd "lowbat N", 0: never. */
#define CARE_DIM_S   60u
#define BL_REG       0x90130014u
#define CARE_OFF_S   300u
#define BL_DIM       215u
#define BL_DARKEST   225u
#define BL_OFF       255u
#define BL_STEPS     20
#define BL_PEEK_S    10u
#define IDLE_FALL    10
#define IDLE_LOW     15u   /* left alone, never under this, whatever low_pct is */
#define IDLE_JAM_S   1800u
#define BAT_SETTLE_S 6u    /* no reading counts so long after the charger goes on or off: the voltage follows slowly */
#define BAT_WAIT_S   8u    /* a job's wait for the first reading (the OS measures about once a second) */
#define BAT_CH       1
#define BAT_CHARGING 10   /* what the charging adds to the reading */
static uint32_t idle_quit_s = 300, low_pct = 15, contact_s, bl_os;
static int bl_ok, bl_dimmed, bl_level = -1;   /* bl_level: + and -'s, 0 off to BL_STEPS; -1: the OS's own */
static uint32_t lit_s, peek_s;                /* the last key or job; the last key that shows the screen at level 0 */
static int bat_pct = -1, bat_top = -1;   /* bat_top: the highest since the PC's last word */
static uint32_t bat_sum, bat_n;   /* the readings of a mean */
static int bat_mean;              /* there was a mean of 8 */
static uint16_t bat_raw[8];
#define BAT_LOG 256u
static uint16_t bat_log[BAT_LOG];   /* channel 1 of the last readings, one a second; 0x1000: off the bus */
static uint32_t bat_logged;
static int usb_detached;

static void care_begin(void)
{
    bl_os = REG(BL_REG);
    bl_ok = bl_os <= 255;   /* (else not what it seems: left alone) */
}
static void care_bright(void) { if (bl_dimmed) { REG(BL_REG) = bl_os; bl_dimmed = 0; } }
static uint32_t bl_want(uint32_t now)
{
    uint32_t quiet = now - lit_s, at = bl_level < 0 ? bl_os : (uint32_t) (BL_STEPS - bl_level) * BL_DARKEST / (BL_STEPS - 1);
    if (bl_level == 0) return now - peek_s < BL_PEEK_S ? BL_DARKEST / 2 : BL_OFF;
    if (quiet >= CARE_OFF_S) return BL_OFF;
    return quiet >= CARE_DIM_S && at < BL_DIM ? BL_DIM : at;
}
static void care_light(uint32_t now)   /* the backlight as it is to be now; again each second: the OS writes it too */
{
    if (!bl_ok) return;
    if (!bl_dimmed && REG(BL_REG) <= BL_DARKEST) bl_os = REG(BL_REG);   /* (the OS's own, as it is now) */
    uint32_t want = bl_want(now);
    if (want == bl_os && bl_level < 0) { care_bright(); return; }
    REG(BL_REG) = want;
    bl_dimmed = 1;
}
static int bl_dark(void) { return bl_ok && bl_dimmed && REG(BL_REG) == BL_OFF; }
static int charging(void);
static void bat_poll(void)   /* only reads, and only while the OS has the ADC on: it measures, its last values are taken */
{
    if (!(REG(0x90140060u) & (1u << 20))) return;
    for (int n = 0; n < 8; n++) bat_raw[n] = (uint16_t) (REG(0x900B0000u + 4u * n) & 0xFFF);
    static int was = -1;
    static uint32_t since;
    int on = charging();
    if (on != was) {
        if (was >= 0) { since = REG(0x90090000u); bat_sum = bat_n = 0; }
        was = on;
    }
    if (since && REG(0x90090000u) - since < BAT_SETTLE_S) return;
    since = 0;
    int v = bat_raw[BAT_CH] - (on ? BAT_CHARGING : 0);
    if (v < 700 || v > 1000) return;   /* (not a battery's: another model's channel) */
    bat_sum += (uint32_t) v;
    bat_n++;
    if (bat_n < 8 && bat_mean) return;   /* (before the first mean of 8: the mean of what there is) */
    int pct = 10 + ((int) (bat_sum / bat_n) - 814) * 40 / 32;
    bat_pct = pct < 0 ? 0 : pct > 100 ? 100 : pct;
    if (bat_n < 8) return;
    bat_mean = 1;
    if (bat_pct > bat_top) bat_top = bat_pct;
    bat_sum = bat_n = 0;
}
static int bat_low(void) { return low_pct && bat_pct >= 0 && (uint32_t) bat_pct < low_pct; }
/* left alone, may it stay? Only while the battery is known and not low ("lowbat 0" is for jobs, not for this), and it
 * charges or holds. (With the charger on the level can still fall slowly: a night of that had it quit, and the PC could
 * reach no server in the morning.) */
static int bat_holds(void) { return bat_pct >= (int) IDLE_LOW && !bat_low() && (charging() || bat_pct + IDLE_FALL > bat_top); }

/* Every OS tick of the wait: the OS has the ADC's clock on only while it measures, which a look a second misses. */
static void bat_catch(void)
{
    if (!(REG(0x90140060u) & (1u << 20))) return;
    bat_poll();
    bat_log[bat_logged++ % BAT_LOG] = (uint16_t) (bat_raw[1] | (usb_detached ? 0x1000 : 0));
}

static char scr_state[40] = "STARTING", scr_job[80], scr_last[80], scr_say[80];
static uint16_t scr_color = COLOR_VALUE;
static uint32_t scr_start_s, jobs_done, job_frames;   /* job_frames: the job's FRAMES (0: none shown) */
static uint32_t frames_now(void);

static char *put_u(char *p, uint32_t v)   /* decimal, no library call (also used on the core's stack) */
{
    char t[10];
    int n = 0;
    do t[n++] = (char) ('0' + v % 10); while (v /= 10);
    while (n) *p++ = t[--n];
    *p = 0;
    return p;
}
static char *put_s(char *p, const char *s) { while (*s) *p++ = *s++; *p = 0; return p; }

static void scr_draw(const char *progress)
{
    if (!scr_on) return;
    char t[96], *q;
    draw_fill(COLOR_BG);
    draw_string(FONT_MEDIUM, "NDSpire autotest", 8, 6, COLOR_DIM);
    q = put_s(t, AUTOTEST_VERSION "  " __DATE__ " " __TIME__);   /* (this file is built again with every change) */
    q[-3] = 0;   /* (without the seconds) */
    draw_string_right(FONT_SMALL, t, 312, 9, COLOR_FAINT);
    draw_rect(8, 26, 304, 1, COLOR_CARD_EDGE);
    draw_string(FONT_LARGE, scr_state, 8, 34, scr_color);
    if (progress) draw_string_fit(FONT_MEDIUM, progress, 8, 64, 304, COLOR_TEXT);
    if (scr_job[0]) {
        draw_string(FONT_SMALL, "job", 8, 92, COLOR_DIM);
        if (job_frames) {   /* how far it is: a bar beside the word, filling to the right */
            uint32_t f = frames_now() > job_frames ? job_frames : frames_now();
            draw_rect(36, 93, 276, 10, COLOR_CARD_EDGE);
            draw_rect(37, 94, 274, 8, COLOR_BG);
            draw_rect(37, 94, (int) (274u * f / job_frames), 8, in_job ? COLOR_ACCENT : COLOR_GOOD);
        }
        draw_string_fit(FONT_MEDIUM, scr_job, 8, 105, 304, COLOR_TEXT);
    }
    if (scr_last[0]) {
        draw_string(FONT_SMALL, "last result", 8, 132, COLOR_DIM);
        draw_string_fit(FONT_MEDIUM, scr_last, 8, 145, 304, COLOR_TEXT);
    }
    if (scr_say[0]) {
        draw_string(FONT_SMALL, "note", 8, 172, COLOR_DIM);
        draw_string_fit(FONT_SMALL, scr_say, 8, 185, 304, COLOR_TEXT);
    }
    draw_rect(8, 214, 304, 1, COLOR_CARD_EDGE);
    q = put_s(t, "up "); q = put_u(q, *(volatile uint32_t *) 0x90090000 - scr_start_s);
    q = put_s(q, " s   jobs done "); q = put_u(q, jobs_done);
    draw_string(FONT_SMALL, t, 8, 221, COLOR_DIM);
    /* (a job gives the OS no time: whether the battery charges in one is not known, and not said) */
    q = put_s(t, in_job ? "battery" : charging() ? "CHARGING" : "NOT CHARGING");
    if (bat_pct >= 0) { q = put_s(q, "  about "); q = put_u(q, (uint32_t) bat_pct); put_s(q, "%"); }
    draw_string_right(FONT_SMALL, t, 312, 40, in_job ? COLOR_DIM : bat_low() ? COLOR_BAD : charging() ? COLOR_GOOD : COLOR_VALUE);
    draw_string_right(FONT_SMALL, in_job ? "busy: no keys" : "+ - brightness   Esc quits", 312, 221, COLOR_DIM);
    scr_present();
}

static void scr_set(const char *state, uint16_t color)
{
    snprintf(scr_state, sizeof scr_state, "%s", state);
    scr_color = color;
}

/* A short word to the PC that needs no download (a file's name shows in a folder listing): an empty file
 * ndspire_autotest_say_TEXT.tns, the one before it removed. Also shown on the screen. */
static void say(const char *text)
{
    if (p_say[0]) remove(p_say);
    snprintf(p_say, sizeof p_say, "%s" SAY_PREFIX "%s.tns", dir, text);
    FILE *f = fopen(p_say, "wb");
    if (f) fclose(f);
    snprintf(scr_say, sizeof scr_say, "%s", text);
}

/* The watchdog during a job (the SP805 at 0x90060000; nspire_os.c's names). Its speed is measured once, at start,
 * against the real-time clock's seconds (0x90090000, its own 32 kHz crystal): the SP804 timer nspire_ticks follows
 * may not be ours to read (then its ticks only count calls, and nspire_os_backstop_arm's measure against them made a
 * "60 s" watchdog fire within a frame, restarting the calculator in a healthy job). Armed for WATCHDOG_S (reset at the
 * second time-out, so the load is half of it), fed at every frame (headless_frame_hook) while the job is inside its
 * timeout by the same clock. A job that makes no frame for WATCHDOG_S, or runs past its timeout, restarts the
 * calculator. */
#define WATCHDOG_S 60u
#define RTC_S      (*(volatile uint32_t *) 0x90090000)
#define WD_LOAD    0x90060000u
#define WD_VALUE   0x90060004u
#define WD_CONTROL 0x90060008u
#define WD_INTCLR  0x9006000Cu
#define WD_LOCK    0x90060C00u
#define WD_KEY     0x1ACCE551u
static uint32_t wd_per_s, job_s0, job_timeout_s, frames_seen, wd_load0, wd_control0, wd_seen, draw_s;
static int wd_calibrated;

static int rtc_next_second(void)   /* waits for the RTC's next second (bounded); 1 when it came */
{
    uint32_t s0 = RTC_S;
    for (uint32_t i = 0; i < 400000000u; i++)
        if (RTC_S != s0) return 1;
    return 0;
}

static uint32_t frames_now(void) { return frames_seen; }
static uint32_t cpu_mhz(void) { return ((REG(0x90140030) >> 24) & 0x3F) * 12; }   /* as tns_main.c's measure_mhz */
static uint32_t job_mhz;                    /* the clock the job started at */
static int job_mhz_moved, timing_said;      /* another one seen at a frame since; the "stands still" word drawn */

static void wd_calibrate(void)
{
    if (!wd_seen) { wd_load0 = REG(WD_LOAD); wd_control0 = REG(WD_CONTROL); wd_seen = 1; }   /* as the OS left them */
    wd_calibrated = 1;
    REG(WD_LOCK) = WD_KEY;
    REG(WD_CONTROL) = 0;
    REG(WD_LOAD) = 0xFFFFFFFFu;
    REG(WD_INTCLR) = 1;
    REG(WD_CONTROL) = 1;   /* counting, no reset */
    uint32_t v0 = 0, v1 = 0;
    if (rtc_next_second()) { v0 = REG(WD_VALUE); if (rtc_next_second()) v1 = REG(WD_VALUE); }
    REG(WD_CONTROL) = 0;
    REG(WD_LOAD) = wd_load0;
    REG(WD_INTCLR) = 1;
    REG(WD_LOCK) = 0;
    wd_per_s = v0 > v1 && v1 ? v0 - v1 : 0;
}

static void wd_arm(void)
{
    if (!wd_per_s) return;
    uint64_t load = (uint64_t) wd_per_s * WATCHDOG_S / 2;
    REG(WD_LOCK) = WD_KEY;
    REG(WD_CONTROL) = 0;
    REG(WD_LOAD) = load > 0xFFFFFFF0u ? 0xFFFFFFF0u : (uint32_t) load;
    REG(WD_INTCLR) = 1;
    REG(WD_CONTROL) = 3;   /* interrupt at the first time-out, reset at the second */
    REG(WD_LOCK) = 0;
}

static void wd_off(void)
{
    REG(WD_LOCK) = WD_KEY;
    REG(WD_CONTROL) = 0;
    if (wd_seen) REG(WD_LOAD) = wd_load0;
    REG(WD_INTCLR) = 1;
    REG(WD_LOCK) = 0;
}

void headless_frame_hook(uint32_t frame)
{
    frames_seen = frame + 1;
    uint32_t now = RTC_S;
    if (cpu_mhz() != job_mhz) job_mhz_moved = 1;
    if (headless_timing) {   /* the screen stands still: drawing it takes milliseconds (before the first mark: not timed) */
        if (!timing_said) { timing_said = 1; scr_draw("timing: this screen stands still"); }
    } else if (now != draw_s) {   /* once a second: the frame and the time on the screen */
        char t[64], *q;
        draw_s = now;
        q = put_s(t, "frame "); q = put_u(q, frames_seen);
        if (job_frames) {
            q = put_s(q, " of "); q = put_u(q, job_frames); q = put_s(q, "  ");
            q = put_u(q, frames_seen >= job_frames ? 100 : frames_seen * 100u / job_frames); q = put_s(q, "%");
        }
        q = put_s(q, "   "); q = put_u(q, now - job_s0);
        q = put_s(q, " s of "); q = put_u(q, job_timeout_s);
        scr_draw(t);
    }
    if (now - job_s0 >= job_timeout_s) return;   /* past its time: no more feeding */
    REG(WD_LOCK) = WD_KEY;   /* a write to the interrupt clear reloads the count */
    REG(WD_INTCLR) = 1;
    REG(WD_LOCK) = 0;
}

/* ---- the timer nspire_os.c times its sleeps by: platform_nspire.c's timer_init, timer_restore and platform_ticks
 * (the SP804 at 0x900C0000: borrowed when the OS runs it in a mode that can be followed, else run free by us and put
 * back at the end; without one the ticks only move when asked) ---- */
#define T(off) (*(volatile uint32_t *) (0x900C0000 + (off)))
static int timer_mode;          /* 0 none, 1 own, 2 borrowed */
static uint32_t saved_load, saved_control, raw_last, timer_rate, ticks_acc, frac_acc, fallback_ticks;
static uint64_t scale32;

uint32_t nspire_ticks(void)
{
    if (!timer_mode) return ++fallback_ticks;
    return ptimer_follow(T(0x04), &raw_last, timer_mode == 2 && (saved_control & SP804_PERIODIC), saved_load, scale32,
                         &frac_acc, &ticks_acc);
}

static void timer_init(void)
{
    saved_load = T(0x00);
    saved_control = T(0x08);
    int os_runs = (saved_control & SP804_ENABLE) != 0;
    if (os_runs && (!(saved_control & SP804_32BIT) || (saved_control & SP804_ONESHOT))) return;
    if (os_runs) timer_mode = 2;
    else {
        T(0x08) = 0;
        T(0x00) = 0xFFFFFFFFu;
        T(0x08) = 0x82;
        timer_mode = 1;
    }
    uint32_t loops = 4000000, a = T(0x04);   /* 16M CPU cycles */
    __asm__ volatile ("1: subs %0, %0, #1\n\tbne 1b" : "+r" (loops) : : "cc");
    uint32_t b = T(0x04), moved = a - b;
    if (timer_mode == 2 && (saved_control & SP804_PERIODIC) && b > a) moved = a + (saved_load - b) + 1;
    scale32 = ptimer_scale(moved, cpu_mhz(), &timer_rate);
    if (!scale32 || (timer_mode == 2 && !ptimer_borrowable(saved_control, saved_load, timer_rate))) {
        if (timer_mode == 1) { T(0x08) = 0; T(0x0C) = 1; T(0x00) = saved_load; T(0x08) = saved_control; }
        timer_mode = 0;
        return;
    }
    raw_last = T(0x04);
}

static void timer_restore(void)
{
    if (timer_mode == 1) { T(0x08) = 0; T(0x0C) = 1; T(0x00) = saved_load; T(0x08) = saved_control; }
    timer_mode = 0;
}

/* ---- the clock of a timed job (autotest.h): the same SP804's raw counts. Only when it runs free over all 32 bits
 * (ours, or an OS timer that does), so that a difference of two reads is right across its wrap. ---- */
static uint32_t clock_16m;   /* its counts in 16M CPU cycles, at the job's start */

uint32_t autotest_clock(void) { return ~T(0x04); }
static uint32_t clock_measure(void)   /* the least of three: whatever comes between only adds */
{
    uint32_t least = 0xFFFFFFFFu;
    for (int i = 0; i < 3; i++) {
        uint32_t loops = 4000000, a = T(0x04);
        __asm__ volatile ("1: subs %0, %0, #1\n\tbne 1b" : "+r" (loops) : : "cc");
        uint32_t d = a - T(0x04);
        if (d < least) least = d;
    }
    return least;
}
int autotest_clock_begin(void)
{
    uint32_t mhz = cpu_mhz();
    if (!timer_mode || (timer_mode == 2 && (saved_control & SP804_PERIODIC) && saved_load != 0xFFFFFFFFu)) return 0;
    if (mhz != 288 && mhz != 396) return 0;
    clock_16m = clock_measure();
    return clock_16m >= 10000 && clock_16m < 0x80000000u;   /* (0.01% or better) */
}
const char *autotest_clock_end(void)
{
    uint32_t now = clock_measure(), d = now > clock_16m ? now - clock_16m : clock_16m - now;
    printf("note clock mhz %lu %lu counts_16m %lu %lu\n", (unsigned long) job_mhz, (unsigned long) cpu_mhz(),
           (unsigned long) clock_16m, (unsigned long) now);
    return job_mhz_moved || cpu_mhz() != job_mhz || d > clock_16m / 200 ? "clock_changed" : NULL;
}
uint64_t autotest_cycles(uint64_t counts) { return counts * 16000000u / clock_16m; }

/* ---- the runner's globals put back between jobs (hl_data, hl_bss: mk/tns.mk renames headless_main.o's sections;
 * ld makes __start_ and __stop_ symbols for them) ---- */
/* (not weak: a build whose rename did not happen must not link, rather than run jobs with the last one's globals) */
extern char __start_hl_data[], __stop_hl_data[], __start_hl_bss[], __stop_hl_bss[];
static char *hl_data_copy;

static void runner_snapshot(void)
{
    size_t n = (size_t) (__stop_hl_data - __start_hl_data);
    if (n && (hl_data_copy = malloc(n))) memcpy(hl_data_copy, __start_hl_data, n);
}

static void runner_reset(void)
{
    if (hl_data_copy) memcpy(__start_hl_data, hl_data_copy, (size_t) (__stop_hl_data - __start_hl_data));
    memset(__start_hl_bss, 0, (size_t) (__stop_hl_bss - __start_hl_bss));
}

/* the core's switches too, as they were at the server's start: a job's sram=0 is not the next one's */
static uint8_t switches[HEADLESS_SWITCHES_MOST];
static int switches_kept;
static void switches_snapshot(void)
{
    if (headless_switches(NULL, 0) > sizeof switches) return;
    headless_switches(switches, 1);
    switches_kept = 1;
}
static void switches_reset(void) { if (switches_kept) headless_switches(switches, 0); }

/* ---- off the USB bus for a job ----
 * During a job the OS gets no time and the calculator answers nothing on USB: a PC that asks meanwhile waits on dead
 * transfers, and one that resets the port then loses the calculator for good ("unable to enumerate USB device",
 * 2026-12-19: only pulling the cable brought it back); after the job the old connection stayed dead until a reset.
 * So the server takes the calculator off the bus itself before a job and puts it back when the result is ready: the
 * CX II's FOTG210 device side has a soft detach (PHY test mode selector, +0x114 bit 0: U-Boot's fotg210.h
 * PHYTMSR_UNPLUG). To the PC and to the OS it is the cable pulled and put back: the PC sees the calculator go (the
 * job has started) and come back (its result is there), with a new connection, and sends nothing in between. Only on
 * a controller that reads as a FOTG210 acting as the device. */
#define FOTG_CAP_AT    0xB0000000u
#define FOTG_OTGCSR_AT 0xB0000080u
#define FOTG_PHYTMSR   0xB0000114u
static int usb_is_device(void)
{
    return (REG(FOTG_CAP_AT) & 0xFFFF00FFu) == 0x01000010u && (REG(FOTG_OTGCSR_AT) & (1u << 20));
}
/* Charging. The OS has the charger on three outputs of GPIO port 0 (seen on a CX II, OS 6.4, 2026-12-22, beside the
 * battery's ADC channel): bits 7-5 are 001 while it charges and 110 while it does not. A cable put in by hand: 110, 100,
 * and 001 a second later. Our soft detach and attach: the OS goes to 110 and stays there, the cable in and the battery
 * falling. So after our own attach the server does what the OS does for a cable: only when it charged before our
 * detach (the OS may have a reason not to: a full battery), only from 110, once. */
#define CHG_OUT    0x90000014u
#define CHG_BITS   0xE0u
#define CHG_ON     0x20u
#define CHG_OFF    0xC0u
#define CHG_BEGIN  0x80u
static int chg_was, chg_due;       /* it charged before our detach; chg_due 1: to be looked at, 2: CHG_BEGIN is set */
static uint32_t chg_s, chg_back;   /* since when; how often it was put back */
/* After a clock=396 job the cable is out: nothing is done to the charger until the PC asks something, which it can only
 * do with the cable in. (chg_look would else give the repair up for good at its first look without a cable.) */
static int chg_hold;
static uint32_t chg_hold_reqs;     /* the PC's requests when the hold began */
/* (The OS's setting stays on when the cable is pulled with us off the bus, so the cable is asked for too: a clock=396 job
 * read usb_is_device() as 0 with the cable out, a clock=set396 one as 1 with it in and the soft detach on. 2026-12-23) */
static int charging(void) { return usb_is_device() && (REG(CHG_OUT) & CHG_BITS) == CHG_ON; }
/* The cable is in: the repair's 5 s from here. (For what is no request over the data channel: a file may have come before
 * the cable was pulled, so the cable is asked for.) */
static void chg_release(void) { if (chg_hold && usb_is_device()) { chg_hold = 0; chg_s = RTC_S; } }
static int chg_step(uint32_t from, uint32_t to)   /* 1 when the bits were from and are now to; the other bits untouched */
{
    uint32_t cpsr, v;
    __asm__ volatile ("mrs %0, cpsr" : "=r" (cpsr));
    __asm__ volatile ("msr cpsr_c, %0" : : "r" (cpsr | 0xC0) : "memory");
    v = REG(CHG_OUT);
    if ((v & CHG_BITS) == from) REG(CHG_OUT) = (v & ~CHG_BITS) | to;
    __asm__ volatile ("msr cpsr_c, %0" : : "r" (cpsr) : "memory");
    return (v & CHG_BITS) == from;
}
static void chg_look(void)   /* each OS tick of the wait */
{
    if (!chg_due || chg_hold || usb_detached) return;
    uint32_t s = RTC_S - chg_s, now = REG(CHG_OUT) & CHG_BITS;
    if (chg_due == 2) {
        if (s < 1) return;
        if (chg_step(CHG_BEGIN, CHG_ON)) chg_back++;
        chg_due = chg_was = 0;
    } else if (s >= 30 || !usb_is_device()) {
        chg_due = chg_was = 0;
        if (now != CHG_ON) snprintf(scr_say, sizeof scr_say, "charging did not come back: pull the cable and put it back");
    } else if (s >= 5) {   /* (the OS is done with the attach by then: it took 2 s) */
        if (now == CHG_ON) chg_due = chg_was = 0;
        else if (now == CHG_BEGIN) { chg_due = 2; chg_s = RTC_S; }   /* (left there by a detach in between) */
        else if (now == CHG_OFF && chg_step(CHG_OFF, CHG_BEGIN)) { chg_due = 2; chg_s = RTC_S; }
    }
}
/* At the exit: what is due is done first. The next server would find the charger off and take that for the OS's wish. */
static void chg_finish(void)
{
    uint32_t s0 = RTC_S;
    for (uint32_t n = 0; chg_due && !chg_hold && !usb_detached && RTC_S - s0 < 10 && n < 200000000u; n++) {
        nspire_os_sleep();
        chg_look();
    }
    if (chg_due == 2 && !chg_hold && chg_step(CHG_BEGIN, CHG_ON)) chg_back++;   /* (never left half way) */
    chg_due = 0;
}
static int usb_detach(void)
{
    if (!usb_is_device()) return 0;
    if (!usb_detached && (REG(CHG_OUT) & CHG_BITS) == CHG_ON) chg_was = 1;
    REG(FOTG_PHYTMSR) |= 1u;
    usb_detached = 1;
    return 1;
}
static void usb_attach(void)
{
    if (!usb_detached) return;
    REG(FOTG_PHYTMSR) &= ~1u;
    usb_detached = 0;
    if (chg_was) { chg_due = 1; chg_s = RTC_S; }
}

/* ---- files ---- */
static int file_exists(const char *p)
{
    FILE *f = fopen(p, "rb");
    if (!f) return 0;
    fclose(f);
    return 1;
}

/* A copy of s with a relative path made absolute against dir (Ndless's fopen wants absolute paths). */
static char *abs_path(const char *s)
{
    size_t n = strlen(dir) + strlen(s) + 1;
    char *p = malloc(n);
    if (p) { strcpy(p, s[0] == '/' ? "" : dir); strcat(p, s); }
    return p;
}

static char *with_abs(const char *a, size_t k)   /* a's first k characters kept, the rest made absolute */
{
    char *v = abs_path(a + k), *r = v ? malloc(k + strlen(v) + 1) : NULL;
    if (r) { memcpy(r, a, k); strcpy(r + k, v); }
    free(v);
    return r;
}

/* key=value arguments whose value is a path, and savestate=N:PATH */
static char *resolve_arg(const char *a)
{
    static const char *const keys[] = { "out=", "loadstate=", "wav=", "cpustats=", "jitmap=", "evlog=", NULL };
    for (int i = 0; keys[i]; i++)
        if (!strncmp(a, keys[i], strlen(keys[i]))) return with_abs(a, strlen(keys[i]));
    if (!strncmp(a, "savestate=", 10)) {
        const char *c = strchr(a + 10, ':');
        if (c && c[1]) return with_abs(a, (size_t) (c + 1 - a));
    }
    return strdup(a);
}

/* A text file (at most size - 1 bytes; NUL-terminated); 0 if it can't be read. */
static int read_text(const char *path, char *text, size_t size)
{
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    size_t n = fread(text, 1, size - 1, f);
    fclose(f);
    text[n] = 0;
    return 1;
}

/* ---- the job's arguments: jargv[0] = "headless", the rest allocated (job_free) ---- */
static char *jargv[MAX_ARGS + 1];   /* (one more: job_once's profclock= after a full list, then the NULL) */
static int jargc, job_has_out;
static int job_clock_set;                 /* clock=set396: the server switches to it itself (autotest_clock.c) */
static uint32_t job_timeout, job_clock;   /* job_clock: clock=MHZ, 0: whatever it is */
static char job_runs[17];                 /* profruns=0,1,0 as "010": the job run once with each profclock= */
static char job_id[33];   /* job_id=: the PC's name for the job, said again in its result */

static void job_free(void)
{
    for (int i = 1; i < jargc; i++) free(jargv[i]);
    jargc = 0;
}

static int job_word(const char *t, int depth);

/* args=FILE: the file's words in its place, as the runner's own expand_push reads them (a # ends the file; nested up
 * to 8 deep). Done here, not left to the runner, so the paths among those words are made absolute like the job's. */
static int job_args_file(const char *name, int depth)
{
    if (depth >= 8) return -1;
    char *path = abs_path(name), *buf = NULL;
    FILE *f = path ? fopen(path, "rb") : NULL;
    free(path);
    if (!f) return -1;
    long len = fseek(f, 0, SEEK_END) ? -1 : ftell(f);
    rewind(f);
    if (len >= 0 && (buf = malloc((size_t) len + 1))) buf[fread(buf, 1, (size_t) len, f)] = 0;
    fclose(f);
    if (!buf) return -1;
    int rc = 0;
    for (char *q = buf; !rc && *q;) {
        while (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n') q++;
        if (!*q || *q == '#') break;
        char *w = q;
        while (*q && *q != ' ' && *q != '\t' && *q != '\r' && *q != '\n') q++;
        if (*q) *q++ = 0;
        rc = job_word(w, depth + 1);
    }
    free(buf);
    return rc;
}

static int job_push(char *owned)
{
    if (!owned) return -1;
    if (jargc >= MAX_ARGS - 1) { free(owned); return -1; }
    jargv[jargc++] = owned;
    return 0;
}

static int job_word(const char *t, int depth)
{
    if (!strncmp(t, "args=", 5)) return job_args_file(t + 5, depth);
    if (!strncmp(t, "job_id=", 7)) {
        if (depth || !t[7] || strlen(t + 7) >= sizeof job_id) return -1;
        strcpy(job_id, t + 7);
        return 0;
    }
    /* whole seconds, not 0: with 0 (or a word strtoul reads as 0) the watchdog is never fed. Only in the job file
     * itself: the PC waits by the same number, and does not see an args= file that is on the calculator. */
    if (!strncmp(t, "timeout=", 8)) {
        char *end;
        unsigned long v = strtoul(t + 8, &end, 10);
        if (depth || t[8] < '0' || t[8] > '9' || *end || !v || v > 0xFFFFFFFFul) return -1;
        job_timeout = (uint32_t) v;
        return 0;
    }
    /* clock=396|288: the job waits for that clock (clock_wait). profruns=0,1,0: run once with each, one result */
    if (!strncmp(t, "clock=", 6)) {
        job_clock_set = !strcmp(t + 6, "set396");
        if (job_clock_set && !depth) { job_clock = 396; return 0; }
        if (depth || (strcmp(t + 6, "396") && strcmp(t + 6, "288"))) return -1;
        job_clock = (uint32_t) strtoul(t + 6, NULL, 10);
        return 0;
    }
    if (!strncmp(t, "profruns=", 9)) {
        size_t n = 0;
        for (const char *c = t + 9; ; c += 2) {
            if (depth || *c < '0' || *c > '2' || n >= sizeof job_runs - 1) return -1;
            job_runs[n++] = *c;
            if (!c[1]) break;
            if (c[1] != ',') return -1;
        }
        job_runs[n] = 0;
        return 0;
    }
    if (!strncmp(t, "out=", 4)) job_has_out = 1;
    return job_push(jargc == 1 ? abs_path(t) : resolve_arg(t));   /* argv[1] is the ROM */
}

/* The job's arguments into jargv (job_timeout from timeout=); jargc, or -1. */
static int parse_job(char *text)
{
    jargc = 0;
    jargv[jargc++] = "headless";
    job_has_out = 0;
    job_timeout = DEFAULT_TIMEOUT_S;
    job_id[0] = 0;
    job_clock = 0;
    job_clock_set = 0;
    job_runs[0] = 0;
    for (char *line = strtok(text, "\n"); line; line = strtok(NULL, "\n")) {
        while (*line == ' ' || *line == '\t') line++;
        if (*line == '#') continue;
        char *save = NULL;
        for (char *t = strtok_r(line, " \t\r", &save); t; t = strtok_r(NULL, " \t\r", &save))
            if (job_word(t, 0)) return -1;
    }
    /* the runner's own out prefix ("headless", for dump=) is relative: an absolute one unless the job names its own */
    if (jargc >= 3 && !job_has_out && job_push(with_abs("out=headless", 4))) return -1;
    jargv[jargc] = NULL;
    return jargc;
}

/* The result made visible whole: stdout and stderr moved off the files (closing them, not the streams: closing
 * stdout itself hung the quit on the calculator), the part renamed. */
static uint32_t out_seq;
static nn_proto_t nn;   /* the data channel's (DATA CHANNEL, below) */
static int nn_on;

/* The result to the PC without a download: while the server runs, the OS never finishes sending a file (any file:
 * the transfer hangs, and uploads after it too, until the server quits), but folder listings and uploads work. So
 * the result's bytes go out as the names of empty files, OUT_BYTES of them in each:
 * ndspire_autotest_oSEQ_NNN_HEX.tns, then ndspire_autotest_oSEQ_end_COUNT.tns. The PC reads a listing, puts the
 * pieces together and deletes them (tools/calc_run.sh). The whole result stays in the result file as before. */
static char names_text[OUT_MOST];   /* what the last names hold, to make them again (names_drop) */
static size_t names_n;
static uint32_t names_nn;           /* the data channel's seq of the same result; 0: not held there */

/* The name of the piece at byte at; at names_n or past it: the end's */
static const char *names_name(size_t at)
{
    static char name[420];
    static const char hex[] = "0123456789abcdef";
    if (at >= names_n) {
        snprintf(name, sizeof name, "%s" OUT_PREFIX "%lu_end_%u.tns", dir, (unsigned long) out_seq,
                 (unsigned) ((names_n + OUT_BYTES - 1) / OUT_BYTES));
        return name;
    }
    char h[2 * OUT_BYTES + 1];
    size_t k = names_n - at < OUT_BYTES ? names_n - at : OUT_BYTES;
    for (size_t i = 0; i < k; i++) {
        h[2 * i] = hex[(unsigned char) names_text[at + i] >> 4];
        h[2 * i + 1] = hex[names_text[at + i] & 15];
    }
    h[2 * k] = 0;
    snprintf(name, sizeof name, "%s" OUT_PREFIX "%lu_%03u_%s.tns", dir, (unsigned long) out_seq, (unsigned) (at / OUT_BYTES), h);
    return name;
}

static void names_put(const char *text, size_t n)
{
    names_n = n < OUT_MOST ? n : OUT_MOST;   /* (never more: result_names and status_text keep to it) */
    memcpy(names_text, text, names_n);
    names_nn = nn_on ? nn.seq : 0;
    /* SEQ is the clock's seconds (the one before + 1 if that is not past it), not a count from 1: pieces a PC did
     * not delete before a restart of the server are then never mixed with, or taken for newer than, the ones after */
    out_seq = out_seq + 1 > RTC_S ? out_seq + 1 : RTC_S;
    for (size_t at = 0; at < names_n; at += OUT_BYTES) {
        FILE *f = fopen(names_name(at), "wb");
        if (f) fclose(f);
    }
    FILE *f = fopen(names_name(names_n), "wb");   /* the end's, last */
    if (f) fclose(f);
}

/* The last result's names deleted here, when the PC has said it has that result over the data channel ('D'). Left
 * to the PC each is a session of its own, up to 65 for one result, and the calculator's link stops after some 60
 * (docs/CALC-CHANNEL.md, "The link's limit"). The end's first: the PC takes no result without it. */
static void names_drop(void)
{
    remove(names_name(names_n));
    for (size_t at = 0; at < names_n; at += OUT_BYTES) remove(names_name(at));
    names_n = 0;
    names_nn = 0;
}

/* Whether a result also goes out as file names: not when its job came over the data channel (the PC reads it there).
 * A PC that then finds the channel dead asks for them (cmd "names"): the result held now, and every one after it. */
static int names_always, from_nn;

static void result_names(void)
{
    static char text[OUT_MOST + 1], tail[OUT_TAIL];
    FILE *r = fopen(p_result, "rb");
    if (!r) return;
    long size = fseek(r, 0, SEEK_END) ? -1 : ftell(r);
    size_t n = 0;
    if (size < 0) { fclose(r); return; }
    rewind(r);
    if (size <= OUT_MOST) n = fread(text, 1, (size_t) size, r);
    else {
        /* Longer than goes out this way: its first whole lines, a "note truncated" line, and its last whole lines
         * (the runner's "exit N" and "autotest_end" are there: the PC still sees how the job ended, and from the note
         * that what it has is not all of it). */
        size_t t = 0, skip = 0, head;
        if (!fseek(r, size - OUT_TAIL, SEEK_SET)) t = fread(tail, 1, OUT_TAIL, r);
        char *nl = memchr(tail, '\n', t);
        if (nl) skip = (size_t) (nl + 1 - tail);   /* (the tail from a line's start) */
        t -= skip;
        rewind(r);
        head = fread(text, 1, OUT_MOST - OUT_NOTE - t, r);
        while (head && text[head - 1] != '\n') head--;
        n = head + (size_t) snprintf(text + head, OUT_NOTE, "note truncated %lu of %lu bytes left out\n",
                                     (unsigned long) ((size_t) size - head - t), (unsigned long) size);
        memcpy(text + n, tail + skip, t);
        n += t;
    }
    fclose(r);
    names_put(text, n);
}

/* ---- DATA CHANNEL: a service of our own inside the OS's link ----
 * The result goes to the PC as file names because the OS never finishes sending a file while the server has its main
 * task; that caps a result at OUT_MOST bytes. The OS's link (NavNet) is a set of services, each with a number, that a
 * PC connects to (files are 0x4060, the screenshot 0x4021), and a program may start one of its own
 * (TI_NN_StartService). Service NN_SID answers the requests in nn_proto.h (tools/calc_nn.c asks them, through
 * libnspire): a ping, the server's state, the last result whole, and a job's text in place of the job file.
 *
 * What is known of the OS's side, and from where (docs/CALC-CHANNEL.md has it at length): gpSP's link between two
 * calculators runs such a service on this CX II and OS (its nspire_link_usb.c and its logs, 2026-11), after ND
 * Screen Mirror's on OS 6.2; and the OS's code read in a CX's 4.5.0 (the functions named below).
 * - The OS's calls answer 1 for done and a negative number for an error (StartService, StopService, the read, the
 *   write): never 0 for done. A read whose wait ends with nothing is done with no bytes.
 * - The callback is run by the OS in a task of its own, from the connection's first data on (not from the connect),
 *   and only while the server's task sleeps in the OS. When it returns the OS takes the channel down itself.
 * - Ndless's syscall gateway keeps the caller's return in one place: two tasks inside syscalls that wait can each
 *   return into the other's code. So the callback makes no syscall: the read and the write are called at their OS
 *   addresses, asked of Ndless once before the service starts (nn_resolve), and nn_proto_request is memory only.
 * - TI_NN_Read's entry makes any wait of 1 to 61,999 ms 62 s and jumps to the channel's read, which takes short
 *   ones. The callback must leave soon when the server asks (a job, the exit), so the service starts only where
 *   the entry is that wrapper, and reads NN_READ_MS at a time at its target.
 * - TI_NN_StopService waits, with no end, for a callback that is still on a channel: it is called only once the
 *   callback has left (nn_quiet), and two more OS sleeps after that (the OS's wrapper round the callback lets go
 *   of it then).
 * Run on a CX II with OS 6.4.0.74 only (docs/CALC-CHANNEL.md's log). It is started with the server where nn_resolve
 * finds what it needs; the file names and the job file work as before with it on, and are all there is without it.
 * One connection is served at a time: a newer one makes the older one's callback leave (nn_gen, as gpSP's; the PC's
 * tools connect one after another, and what the OS does to a callback's read when the PC disconnects is not known).
 * The callbacks' buffers are static (their stack is the OS's, of unknown size), two pairs for the moment both run; a
 * third connection then is turned away. */
#define NN_SID       0x4E44u   /* "ND" (the OS takes 0x4000 to 0x7FFF; its own are 0x40xx and 0x5000) */
#define NN_READ_MS   100u      /* one read's wait: how soon the callback sees nn_leave */
#define NN_IDLE_MS   3000u     /* a connection with no request this long is left */
#define NN_LEAVE_S   5u        /* the main task's wait for the callback to leave (70 s if it is inside a write: a */
#define NN_WRITE_S   70u       /* write nobody takes ends by itself after about a minute) */
typedef int16_t (*nn_read_fn)(nn_ch_t ch, uint32_t timeout_ms, void *buf, uint32_t size, uintptr_t got);
typedef int16_t (*nn_write_fn)(nn_ch_t ch, void *buf, uint32_t size);
static nn_read_fn nn_read;     /* the channel's read (the entry's target) */
static nn_write_fn nn_write;
static uint8_t nn_req[2][NN_REQUEST_MOST + 2], nn_out[2][NN_ANSWER_MOST];   /* the callbacks': one pair a connection */
static volatile uint32_t nn_tasks, nn_gen, nn_conns, nn_refused, nn_in_write;   /* nn_tasks: a bit for each pair in use */
static volatile int nn_leave, nn_last_rc;
static int nn_start_rc;

/* A syscall's OS address (Ndless's "address of" form of the swi): called at it, a call skips the gateway. */
#define SYSCALL_ADDRESS(number)                                                          \
    ({                                                                                   \
        register uintptr_t address_ __asm__("r0");                                       \
        __asm__ volatile ("swi %[nr]" : "=r" (address_) : [nr] "i" (__SYSCALLS_ISVAR | (number)) \
                          : "r1", "r2", "r3", "r12", "lr", "memory", "cc");              \
        address_;                                                                        \
    })

static uint32_t nn_irq_off(void)
{
    uint32_t old, off;
    __asm__ volatile ("mrs %0, cpsr\n\torr %1, %0, #0x80\n\tmsr cpsr_c, %1" : "=r" (old), "=r" (off) : : "memory");
    return old;
}
static void nn_irq_back(uint32_t old) { __asm__ volatile ("msr cpsr_c, %0" : : "r" (old) : "memory"); }

/* The channel's read behind TI_NN_Read's entry, when the entry is exactly the 62 s wrapper: push {r4, r5};
 * ldr r4, =61998; ldr r12, =62000; sub r5, r1, #1; cmp r5, r4; movls r1, r12; pop {r4, r5}; b <the read>;
 * .word 61998, 62000. Anything else: NULL (gpSP's unwrap_read). */
static nn_read_fn nn_unwrap_read(uintptr_t entry)
{
    static const uint32_t want[7] = { 0xe92d0030, 0xe59f4014, 0xe59fc014, 0xe2415001, 0xe1550004, 0x91a0100c, 0xe8bd0030 };
    const volatile uint32_t *w = (const volatile uint32_t *) entry;
    if (!entry || (entry & 3) || entry < 0x10000000 || entry >= 0x14000000) return NULL;
    for (int i = 0; i < 7; i++) if (w[i] != want[i]) return NULL;
    if ((w[7] & 0xff000000) != 0xea000000 || w[8] != 61998 || w[9] != 62000) return NULL;
    return (nn_read_fn) (entry + 36 + (uint32_t) ((int32_t) (w[7] << 8) >> 6));
}

/* 0 when this OS has the calls and the read is the known wrapper; else why not (said in the "nn" answer) */
static const char *nn_resolve(void)
{
    if (nn_read && nn_write) return NULL;
    if (!nl_hassyscall(TI_NN_StartService) || !nl_hassyscall(TI_NN_StopService) || !nl_hassyscall(TI_NN_Read)
        || !nl_hassyscall(TI_NN_Write)) return "no_calls";
    uintptr_t read_at = SYSCALL_ADDRESS(e_TI_NN_Read), write_at = SYSCALL_ADDRESS(e_TI_NN_Write);
    if (!write_at || (write_at & 3) || write_at < 0x10000000 || write_at >= 0x14000000) return "write_address";
    nn_read_fn r = nn_unwrap_read(read_at);
    if (!r) return "read_not_the_wrapper";
    nn_read = r;
    nn_write = (nn_write_fn) write_at;
    return NULL;
}

/* The OS's task for a connection. No syscall, no library state: memory, and the OS's read and write at their
 * addresses. Leaves when the PC has asked nothing for NN_IDLE_MS, on an error, or when the main task says so. */
static void nn_serve(nn_ch_t ch, void *data)
{
    (void) data;
    uint32_t irqs = nn_irq_off();
    if (nn_leave || nn_tasks == 3) { nn_refused++; nn_irq_back(irqs); return; }
    uint32_t slot = nn_tasks & 1, gen = ++nn_gen;   /* (the newer connection: an older callback leaves at its next look) */
    nn_tasks |= 1u << slot;
    nn_irq_back(irqs);
    uint8_t *req = nn_req[slot], *out = nn_out[slot];
    nn_conns++;
    for (uint32_t idle = 0; !nn_leave && gen == nn_gen && idle < NN_IDLE_MS;) {
        uint32_t got = 0;
        int16_t rc = nn_read(ch, NN_READ_MS, req, NN_REQUEST_MOST, (uintptr_t) &got);
        if (rc < 0) { nn_last_rc = rc; break; }
        if (!got) { idle += NN_READ_MS; continue; }
        idle = 0;
        if (got > NN_REQUEST_MOST) got = NN_REQUEST_MOST;
        uint32_t n = (uint32_t) nn_proto_request(&nn, req, got, out);
        irqs = nn_irq_off(); nn_in_write++; nn_irq_back(irqs);
        rc = nn_write(ch, out, n);
        irqs = nn_irq_off(); nn_in_write--; nn_irq_back(irqs);
        if (rc < 0) { nn_last_rc = rc; break; }
    }
    irqs = nn_irq_off();
    nn_tasks &= ~(1u << slot);
    nn_irq_back(irqs);
}

/* The callback out of its connection, waited for in OS sleeps (it runs only in them): 1 when none is left. Before
 * a job (which gives the OS no time and takes the calculator off the bus) and before the service is stopped. */
static int nn_quiet(void)
{
    if (!nn_on) return 1;
    nn_leave = 1;
    for (uint32_t s0 = RTC_S; nn_tasks && RTC_S - s0 < (nn_in_write ? NN_WRITE_S : NN_LEAVE_S);)
        if (!nspire_os_sleep()) break;
    return !nn_tasks;
}

static void nn_resume(void) { nn_leave = 0; }   /* connections are served again */

static void nn_take_result(void);
static int nn_start(void)   /* the OS's answer (1: started); 0 when it was not asked (nn_resolve says why) */
{
    if (nn_on) return nn_start_rc;
    if (nn_resolve()) return 0;
    nn_leave = 0;
    nn_start_rc = (int16_t) TI_NN_StartService(NN_SID, NULL, nn_serve);
    nn_on = nn_start_rc > 0;   /* (1: started. Negative: refused; -6 is "there already", a service this run did not start) */
    if (nn_on && !nn.seq) {   /* (the last result there is; the PC tells an old one by its seq) */
        nn_seq_start(&nn, RTC_S);
        nn_take_result();
    }
    return nn_start_rc;
}

/* At the exit: no call into this program after it. nn_on stays 1 when the service was not stopped (at_exit then
 * keeps the program in memory): the OS did not do it, or a callback did not leave. The OS's stop waits for that
 * one with no end, and at the exit nothing would end the wait (no watchdog, no keys), so it is not asked then. */
static void nn_end(void)
{
    if (!nn_on) return;
    if (!nn_quiet()) return;
    nspire_os_sleep();
    nspire_os_sleep();
    for (int tries = 0; nn_on && tries < 4; tries++) {
        if ((int16_t) TI_NN_StopService(NN_SID) > 0) nn_on = 0;
        else for (int i = 0; i < 4; i++) nspire_os_sleep();
    }
}

/* The main task's: the result file into the callbacks' buffer, under a new seq. A file over NN_RESULT_MOST goes in
 * as result_names cuts one for the file names: its first whole lines, a "note truncated" line, and its last whole
 * lines (the runner's "exit N" is there), so the PC sees how the job ended and that it does not have all of it. */
#define NN_TAIL 4096u
static void nn_take_result(void)
{
    static char tail[NN_TAIL];
    nn_result_begin(&nn);
    uint32_t held = 0, all = 0;
    FILE *f = fopen(p_result, "rb");
    if (f) {
        long size = fseek(f, 0, SEEK_END) ? -1 : ftell(f);
        rewind(f);
        if (size >= 0 && (unsigned long) size <= NN_RESULT_MOST) {
            held = (uint32_t) fread(nn.result, 1, (size_t) size, f);
            all = held;
        } else if (size > 0) {
            size_t t = 0, skip = 0, head;
            if (!fseek(f, size - (long) NN_TAIL, SEEK_SET)) t = fread(tail, 1, NN_TAIL, f);
            char *nl = memchr(tail, '\n', t);
            if (nl) skip = (size_t) (nl + 1 - tail);   /* (the tail from a line's start) */
            t -= skip;
            rewind(f);
            head = fread(nn.result, 1, NN_RESULT_MOST - OUT_NOTE - t, f);
            while (head && nn.result[head - 1] != '\n') head--;
            head += (size_t) snprintf(nn.result + head, OUT_NOTE, "note truncated %lu of %lu bytes left out\n",
                                      (unsigned long) ((size_t) size - head - t), (unsigned long) size);
            memcpy(nn.result + head, tail + skip, t);
            held = (uint32_t) (head + t);
            all = (uint32_t) size;
        }
        fclose(f);
    }
    nn_result_end(&nn, held, all);
}

static void result_publish(void)
{
    fflush(stdout);
    fflush(stderr);
    freopen(p_idle, "wb", stdout);
    freopen(p_idle2, "wb", stderr);
    remove(p_result);
    rename(p_part, p_result);
    if (nn_on) nn_take_result();
    if (!from_nn || names_always) result_names();
}

/* 1 when the result's file can be written. Asked before stdout is moved onto it: a freopen that fails closes the
 * stream, and every later job writes to stdout. */
static int part_ok(void)
{
    FILE *t = fopen(p_part, "wb");
    if (!t) return 0;
    fclose(t);
    return 1;
}

/* A status for the PC when no result file can be written (the folder full, the file held): as file names only, so
 * the PC is told at once and does not wait out the job's time. */
/* A status result's text: the job's job_id on a line of its own (taken from the job's text: a status may come
 * before the arguments are read) and STATUS_JOB_MOST characters of the job, so the whole is always short enough to
 * reach the PC uncut (OUT_MOST) and the PC can tell whose it is. */
#define STATUS_JOB_MOST 900
static size_t status_text(char *t, size_t size, const char *status, const char *job)
{
    int n = snprintf(t, size, "autotest_begin\nstatus %s\n", status);
    for (const char *w = job; w && *w;) {   /* the job's words */
        while (*w == ' ') w++;
        if (!strncmp(w, "job_id=", 7)) {
            n += snprintf(t + n, size - (size_t) n, "job_id %.*s\n", (int) strcspn(w + 7, " ") > 32 ? 32 : (int) strcspn(w + 7, " "), w + 7);
            break;
        }
        w += strcspn(w, " ");
    }
    if (job && *job) n += snprintf(t + n, size - (size_t) n, "job %." STR(STATUS_JOB_MOST) "s\n", job);
    n += snprintf(t + n, size - (size_t) n, "autotest_end\n");
    return (size_t) n;
}

static void result_direct(const char *status, const char *job)
{
    static char t[STATUS_JOB_MOST + 200];
    size_t n = status_text(t, sizeof t, status, job);
    if (nn_on) {   /* (no result file this time: the data channel's copy from the text) */
        nn_result_begin(&nn);
        memcpy(nn.result, t, n);
        nn_result_end(&nn, (uint32_t) n, (uint32_t) n);
    }
    names_put(t, n);
    snprintf(scr_last, sizeof scr_last, "%s", status);
}

static void result_status(const char *status, const char *job)
{
    static char t[STATUS_JOB_MOST + 200];
    if (!part_ok() || !freopen(p_part, "wb", stdout)) { result_direct("no_result_file", job); return; }
    fwrite(t, 1, status_text(t, sizeof t, status, job), stdout);
    result_publish();
}

/* The OS's keypad interrupt, off at its controller while the server has the calculator (nspire_os.h R6, as the
 * frontend's nspire_exit_start): the server waits in OS sleeps, where the OS would queue an event for every key
 * pressed (one to light the screen, Esc), and nothing takes them in its main task, which the server has: the file
 * browser got them all after the quit and acted on the file under its cursor. The server's own key reads are of the
 * keypad's words, not events. Back on at the exit, with every key up (3 s at most), so the release is not an event. */
static int keys_taken, keys_was;
static void keys_take(void)
{
    keys_was = nspire_os_keypad_irq(0);
    keys_taken = 1;
}
static void clock_lower(void);
static void keys_back(void)
{
    if (!keys_taken) return;
    keys_taken = 0;
    for (uint32_t s0 = RTC_S, n = 0; any_key_pressed() && RTC_S - s0 < 3 && n < 200000000u; n++) { }
    if (keys_was) nspire_os_keypad_irq(1);
}

/* the runner's exit() on a few errors, and abort(): the result still ends, the marker goes, the server is over */
static void at_exit(void)
{
    if (in_job) {
        wd_off();
        clock_lower();
        printf("exit via_exit\nnote frames %lu\nautotest_end\n", (unsigned long) frames_seen);
        names_always = 1;   /* (no server to ask after this) */
        result_publish();
        remove(p_mark);
        wd_off();
    }
    usb_attach();
    nn_end();
    /* The service was not stopped, so the OS still has nn_serve's address: Ndless is told not to free the program,
     * and a connection finds the callback there (it leaves at once: nn_leave) and not freed memory. The next start's
     * "nn" then answers rc-6 (a service of that number is there) until the calculator is restarted. */
    if (nn_on) { nl_set_resident(); heap_track_keep = 1; }
    chg_finish();   /* (up to 7 s after a job; the service is stopped, so no job is taken and lost meanwhile) */
    care_bright();
    keys_back();
    timer_restore();
    scr_end();
}

/* make tns links with --wrap=abort (the frontend's own puts the LCD and timer back): here exit() runs at_exit. An
 * abort() from inside a frame comes on the core's own stack (the JIT's fatal error, a failed allocation in the core):
 * its frames are given up first (cs_leave, as platform_nspire.c's __wrap_abort), so the exit handlers, sram.c's that
 * takes that stack's mappings down and at_exit's file calls among them, run on the OS's stack. */
static void abort_steps(void) __attribute__((noreturn));
static void abort_steps(void)
{
    printf("status abort\n");
    exit(1);
}
void __wrap_abort(void) { cs_leave(abort_steps); }

/* make tns links with --wrap=nspire_os_backstop_arm (the frontend's dev_exit_wraps.c logs the arming): passed on
 * (nspire_os.c's own exit paths may call it; the server does not) */
uint32_t __real_nspire_os_backstop_arm(uint32_t ms);
uint32_t __wrap_nspire_os_backstop_arm(uint32_t ms) { return __real_nspire_os_backstop_arm(ms); }

/* 1 when the job file's text ends with the JOB_END line (cut off here): all of it has arrived */
static int job_whole(char *text)
{
    size_t n = strlen(text), k = strlen(JOB_END);
    while (n && (text[n - 1] == ' ' || text[n - 1] == '\t' || text[n - 1] == '\r' || text[n - 1] == '\n')) n--;
    if (n < k || memcmp(text + n - k, JOB_END, k)) return 0;
    if (n > k && text[n - k - 1] != '\n') return 0;
    text[n - k] = 0;
    return 1;
}

static void job_run(char *text, const char *copy);

/* clock=MHZ: 1 when the CPU runs at it. The OS sets 288 MHz with the cable in and 396 on battery, in its own time: so
 * the server leaves the bus as for a job, and sleeps in the OS until the clock is right. Whether the soft detach is
 * enough for the OS is not known: after a few seconds the screen asks for the cable. Esc, or CLOCK_WAIT_S: 0. The screen
 * is lit meanwhile, at brightness 0 too: it says what to do. */
#define CLOCK_WAIT_S 300u
static int clock_wait_lit(uint32_t mhz)
{
    if (cpu_mhz() == mhz) return 1;
    usb_detach();
    scr_set("CLOCK", COLOR_VALUE);
    uint32_t s0 = RTC_S, shown = 0;
    while (RTC_S - s0 < CLOCK_WAIT_S) {
        if (!nspire_os_sleep()) return cpu_mhz() == mhz;
        scr_keep();
        if (cpu_mhz() == mhz) {   /* (and still a second later: not one of the OS's own short changes) */
            uint32_t s1 = RTC_S;
            while (RTC_S - s1 < 2 && nspire_os_sleep()) scr_keep();
            if (cpu_mhz() == mhz) return 1;
        }
        if (isKeyPressed(KEY_NSPIRE_ESC)) return 0;
        if (RTC_S != shown) {
            char t[80], *q;
            shown = lit_s = peek_s = RTC_S;
            care_light(shown);
            q = put_u(put_s(t, RTC_S - s0 < 5 ? "waiting for " : mhz == 396 ? "UNPLUG THE CABLE for " : "PLUG THE CABLE IN for "), mhz);
            q = put_u(put_s(q, " MHz, now "), cpu_mhz());
            scr_draw(t);
        }
    }
    return 0;
}
static int clock_wait(uint32_t mhz)
{
    int ok = clock_wait_lit(mhz);
    peek_s = RTC_S - BL_PEEK_S;   /* (brightness 0 is off again) */
    care_light(RTC_S);
    return ok;
}
/* clock=set396. The marker is on flash before the switch: a calculator that freezes in it says so at the next start. */
static char clock_said[200];
static uint32_t clock_timed(void) { uint32_t c = clock_measure(); return c ? (192000000u + c / 2) / c : 0; }   /* (12 MHz counts) */
static const char *clock_raise(const char *copy)
{
    clock_said[0] = 0;
    if (cpu_mhz() == 396) return NULL;   /* (on battery) */
    if (!is_cx2 || !timer_mode || (timer_mode == 2 && (saved_control & SP804_PERIODIC) && saved_load != 0xFFFFFFFFu))
        return "no timer to check it by";
    FILE *m = fopen(p_mark, "wb");
    if (!m) return "no marker file";
    int ok = fprintf(m, "AT THE CLOCK SWITCH %s", copy) > 0;
    if (fclose(m) || !ok) { remove(p_mark); return "no marker file"; }
    usb_detach();
    const char *why = autotest_clock_396(lcd_os_base, clock_timed, clock_said, sizeof clock_said);
    if (why) remove(p_mark);
    else wd_calibrated = 0;   /* (its count follows the CPU's clock) */
    return why;
}
static void clock_lower(void)
{
    if (!job_clock_set) return;
    if (!autotest_clock_back(lcd_os_base, clock_timed)) printf("note clock NOT put back: %lu MHz\n", (unsigned long) cpu_mhz());
    wd_calibrated = 0;
}
static uint32_t replug_s;   /* a clock=396 job's result waits for the cable since then (0: none) */

/* The last job that ran, when it came over the data channel: tools/calc_run.sh sends a job as a file too when the
 * service's answer to it was lost. That copy is dropped, once, whether whole (by its job_id, in job_run) or cut off
 * by the calculator leaving the bus for the job (left_copy: a job file was there when the job was over). */
static char last_id[sizeof job_id], last_text[NN_JOB_MOST + 1];
static int last_nn, left_copy;

/* last_chance: a job file without its JOB_END line is not waited for (there is no next look) */
static uint32_t partial_s;
static int partial;   /* a job file seen without its last line, since partial_s (main: 0 again when the file is gone) */

static void run_job(int last_chance)
{
    static char text[2048], copy[2048];

    if (!read_text(p_job, text, sizeof text)) { partial = 0; return; }
    /* The file is there as soon as the OS has made it, before its bytes are: only a text that ends with the JOB_END
     * line is taken. Without it the file is left for the next look, JOB_WAIT_S at most; then, and when it fills the
     * buffer (it would be cut), it is answered and not run. */
    int too_long = strlen(text) == sizeof text - 1;
    int whole = !too_long && job_whole(text);
    if (!whole && !too_long && !last_chance) {
        if (!partial) { partial = 1; partial_s = RTC_S; }
        if (RTC_S - partial_s < JOB_WAIT_S) return;
    }
    partial = 0;
    memcpy(copy, text, sizeof copy);
    for (char *c = copy; *c; c++) if (*c == '\n' || *c == '\r') *c = ' ';
    int again = left_copy && !strncmp(last_text, text, strlen(text));   /* (cut anywhere, or empty) */
    /* Never run with its file still there: the next look would run it again, and so on, off the bus each time. The
     * OS may hold the file a moment yet (nspire-link's check after the upload): tried again at each look; after
     * JOB_WAIT_S the PC is told once (job_file_stuck), and the job is dropped, not run, when the file does go. */
    static uint32_t stuck_s;
    static int stuck;
    if (remove(p_job) && file_exists(p_job)) {
        if (!stuck) { stuck = 1; stuck_s = RTC_S; }
        if (stuck == 1 && RTC_S - stuck_s >= JOB_WAIT_S) { stuck = 2; if (!again) result_direct("job_file_stuck", copy); }
        return;
    }
    if (stuck == 2) { stuck = 0; return; }
    stuck = 0;
    left_copy = 0;
    if (!whole && again) { snprintf(scr_last, sizeof scr_last, "the rest of a job sent twice: dropped"); return; }
    if (!whole) { result_status(too_long ? "job_too_long" : "job_incomplete", copy); return; }
    job_run(text, copy);
}

/* A job that came over the data channel (nn_proto.h's 'J'), whole by its own count: run as one from the file. */
static void run_job_nn(void)
{
    static char text[NN_JOB_MOST + 1], copy[NN_JOB_MOST + 1];
    if (!nn_job_take(&nn, text, sizeof text)) return;
    memcpy(last_text, text, sizeof last_text);
    last_nn = 0;   /* (1 again when it runs) */
    job_whole(text);   /* (calc_run.sh's last line, when it is there, is not an argument) */
    memcpy(copy, text, sizeof copy);
    for (char *c = copy; *c; c++) if (*c == '\n' || *c == '\r') *c = ' ';
    from_nn = 1;
    job_run(text, copy);
    from_nn = 0;
    left_copy = last_nn && file_exists(p_job);
}

/* The on-chip SRAM (sram=N), as the frontend's start has it (src/app/srammode.c): the core maps nothing on the calculator
 * unless a marker file is on flash first, and removes it when all is put back. A marker found at the start, or a mapping
 * a dead program left, means a run with it did not end: this server refuses it (the job ends in sram_off), and the next
 * start may have it again. */
static const char *sram_no;   /* why this server refuses */
static int sram_marker(int on)
{
    if (!on) { remove(p_sram); return 1; }
    if (sram_no) { printf("note sram refused: %s\n", sram_no); return 0; }
    FILE *f = fopen(p_sram, "wb");
    if (!f) return 0;
    int ok = fputs("A job has the on-chip memory mapped. Found at the server's start: that job did not end.\n", f) >= 0;
    return fclose(f) == 0 && ok;
}
/* once, before anything of the core */
static void sram_begin(void)
{
    if (!&nds_sram || !sram_boot || !sram_set_marker) return;
    int b = sram_boot();   /* (1 ours undone, 2 gpSP's undone, 4 one left on) */
    if (b & 4) sram_no = "a mapping was left on (restart the calculator)";
    else if (b & 1) sram_no = "a run with it did not end (undone; start the server again)";
    else if (file_exists(p_sram)) sram_no = "a job with it did not end (start the server again)";
    remove(p_sram);
    sram_set_marker(sram_marker);
}

/* One run of the runner with the job's arguments: everything a run before it left set is put back first */
static int run_once(void)
{
    runner_reset();
    switches_reset();
    /* (what no argument puts back) */
    nds_core_set_strips(NULL);
    nds_core_set_shown(NDS_SHOW_BOTH);
    nds_core_set_render(1);   /* (render=N leaves it as its last frame had it) */
    nds_core_set_render_ahead(NDS_RENDER_AHEAD_OFF);
    job_mhz = cpu_mhz();
    job_mhz_moved = timing_said = 0;
    int rc = headless_main(jargc, jargv);
    /* The runner's early returns (a state that does not load, a wav it cannot write) leave the core and the ROM open,
     * and romsrc.c's and the core's globals are not among those runner_reset puts back: closed here whatever the
     * end was, in the runner's own order (all three do nothing after an end that closed them). */
    nds_core_close();
    if (&nds_sram && sram_active()) sram_quit();
    autotest_rom_close();
    headless_timing = 0;
    /* the core's paths that point into this job's arguments, which are freed after it */
    nds_cpu_stats_path = NULL;
    nds_jit_map_path = NULL;
    nds_cpu_evlog_path = NULL;
    headless_free();
    return rc;
}

#ifdef AUTOTEST_SRAM_PROBE
/* The job sram3probe (autotest.h). The probe gives the OS its time, so this is the server's wait (main) without its keys and
 * its files, the calculator's place on the bus the probe's to say. No connection of the data channel is served in it
 * (nn_quiet, job_run). The watchdog as for a game: fed until the job's timeout, a probe that hangs restarts the calculator
 * (its OS's sleep turns the watchdog off, so it is armed again each time). */
static int drain_on;   /* (below) */
static uint32_t drained;
static void drain(void);
void autotest_feed(void) { if (RTC_S - job_s0 < job_timeout_s) wd_arm(); }
int autotest_nap(void)
{
    static uint32_t s;
    int ok = nspire_os_sleep();
    bat_catch();
    chg_look();
    scr_keep();
    if (RTC_S != s) { s = RTC_S; if (drain_on) drain(); }
    autotest_feed();
    return ok;
}
void autotest_show(const char *text) { scr_draw(text); }
int autotest_bus(int on) { if (on) { usb_attach(); return usb_is_device(); } return usb_detach(); }
uint32_t autotest_events(void) { return drained; }
static int job_is_probe(void)
{
    const char *slash = strrchr(jargv[1], '/');
    return !strcmp(slash ? slash + 1 : jargv[1], "sram3probe");
}
static int job_probe(void)
{
    int cable = 0;
    long from = 0;
    for (int i = 3; i < jargc; i++) {
        cable |= !strcmp(jargv[i], "cable=1");
        if (!strncmp(jargv[i], "from=", 5)) from = strtol(jargv[i] + 5, NULL, 10);
    }
    return sram3_probe_job(dir, !strcmp(jargv[2], "0"), cable, from);
}
#endif

/* The job: one run, or one for each of profruns= (its profclock= after the job's own words: the last one wins). The
 * first exit that is not 0 ends it. */
static int job_once(void)
{
    static char word[] = "profclock=0";
#ifdef AUTOTEST_SRAM_PROBE
    if (job_is_probe()) return job_probe();
#endif
    if (!job_runs[0]) return run_once();
    int rc = 0;
    char *kept = jargv[jargc];
    jargv[jargc++] = word;
    jargv[jargc] = NULL;
    for (int i = 0; job_runs[i] && !rc; i++) {
        word[sizeof word - 2] = job_runs[i];
        printf("note run %d profclock %c\n", i + 1, job_runs[i]);
        rc = run_once();
    }
    jargv[--jargc] = kept;   /* (job_free must not free the word) */
    return rc;
}

/* text: the job's words (cut up here); copy: the same on one line, for the marker and a status */
static void job_run(char *text, const char *copy)
{
    if (parse_job(text) < 3) { job_free(); result_status("bad_job", copy); return; }
    /* The file copy of a job that ran over the data channel (last_nn above): the same job must not run, and go off
     * the bus, twice. A job that was refused did not run, and one sent again on purpose as it was sent before runs. */
    if (!from_nn && last_nn && job_id[0] && !strcmp(job_id, last_id)) {
        last_nn = 0;
        snprintf(scr_last, sizeof scr_last, "a job sent twice (%.32s): run once", job_id);
        job_free();
        return;
    }
    bat_poll();
    for (uint32_t s0 = RTC_S; low_pct && bat_pct < 0 && RTC_S - s0 < BAT_WAIT_S; bat_catch()) if (!nspire_os_sleep()) break;
    if (bat_low()) {   /* (the screen stays as it is: calc_run.sh sends the job again every few minutes) */
        snprintf(scr_last, sizeof scr_last, "refused: battery about %d%%, under %lu%%", bat_pct, (unsigned long) low_pct);
        job_free();
        result_status("battery_low", copy);
        return;
    }
    lit_s = RTC_S;
    care_light(lit_s);

    /* The data channel's callbacks out of their connections first, and none served till the job is over: the job
     * gives the OS no time. Before the job's clock starts (a callback inside a write nobody takes is waited for up
     * to NN_WRITE_S). One that does not leave: the job is refused, not run with the OS's task left inside our code. */
    if (!nn_quiet()) {
        nn_resume();
        job_free();
        /* (the PC sent it again as a file meanwhile: that one is run at the next look, and its result is the answer) */
        if (!file_exists(p_job)) result_status("link_busy", copy);
        return;
    }
    snprintf(scr_job, sizeof scr_job, "%.79s", copy);
    chg_hold = job_clock == 396 && !job_clock_set;   /* (the cable is asked out) */
    chg_hold_reqs = nn.reqs;
    if (job_clock_set) {
        const char *why = clock_raise(copy);
        if (why) {
            static char st[300];
            snprintf(st, sizeof st, "clock_set %s (%s)", why, clock_said);
            job_free();
            result_status(st, copy);
            usb_attach();
            nn_resume();
            return;
        }
    } else if (job_clock && !clock_wait(job_clock)) {
        job_free();
        result_status("clock_wait", copy);
        usb_attach();
        chg_release();   /* (it was never pulled) */
        nn_resume();
        return;
    }
    job_frames = (uint32_t) strtoul(jargv[2], NULL, 10);
    frames_seen = 0;
    scr_set("RUNNING", COLOR_ACCENT);
    scr_draw("starting");
    if (!wd_calibrated) wd_calibrate();   /* (2 s, once; at the first job, not at start: the wait before it untouched) */
    FILE *m = fopen(p_mark, "wb");
    if (m) { fputs(copy, m); fclose(m); }
    if (!part_ok() || !freopen(p_part, "wb", stdout)) {   /* no result file: said to the PC, the job not run */
        clock_lower();
        usb_attach();
        remove(p_mark);
        job_free();
        result_direct("no_result_file", copy);
        nn_resume();
        return;
    }
    memcpy(last_id, job_id, sizeof last_id);   /* it runs from here */
    last_nn = from_nn;
    freopen(p_err, "wb", stderr);
    printf("autotest_begin\n");
    if (job_id[0]) printf("job_id %s\n", job_id);
    printf("mhz %u\nnote build %s\n", (unsigned) cpu_mhz(), AUTOTEST_BUILD);
    printf("note memory timing 74 %02lx 1c %03lx\n", (unsigned long) REG(0x90120074), (unsigned long) REG(0x9012001C));
    if (job_clock_set && clock_said[0]) printf("note %s\n", clock_said);
    fflush(stdout);
    job_timeout_s = job_timeout;
    frames_seen = 0;
    job_s0 = RTC_S;
    nn.state = NN_RUNNING;
    int off = usb_detach();   /* (the marker and the result's first lines are written: nothing more for the PC till the end) */
    wd_arm();
    in_job = 1;
    int rc = job_once();
    in_job = 0;
    wd_off();
    clock_lower();
    printf("exit %d\n", rc);
    printf(wd_per_s ? "note watchdog_counts_per_s %lu\n" : "note watchdog_not_armed\n", (unsigned long) wd_per_s);
    printf("note seconds %lu timer_mode %d usb_off %d\n", (unsigned long) (RTC_S - job_s0), timer_mode, off);
    printf("autotest_end\n");
    jobs_done++;
    nn.jobs = jobs_done;
    nn.state = NN_WAITING;
    result_publish();
    remove(p_mark);
    usb_attach();   /* the result is all there: back on the bus */
    if (job_clock == 396 && !job_clock_set) { replug_s = RTC_S; snprintf(scr_say, sizeof scr_say, "done: plug the cable in for the result"); }
    nn_resume();
    snprintf(scr_last, sizeof scr_last, "exit %d, %lu frames, %lu s", rc, (unsigned long) frames_seen, (unsigned long) (RTC_S - job_s0));
    job_free();
    lit_s = RTC_S;
}

/* Tests from the PC (ndspire_autotest_cmd.txt.tns, one word), answered with say(): what the wait is like after each
 * thing the server does, one at a time. diag: the CPU's interrupt mask, the watchdog's words, the timer's mode.
 * quit: as the quit file. names: results as file names too, from now on (the PC cannot use the data channel).
 * cal: the watchdog's measure now. spin: two seconds without the OS (as cal waits) and nothing else. */
static uint32_t cmd_count;

/* The OS's events taken and dropped, once a second while waiting (from the start; cmd "drain 0": off, "drain": on
 * again, and the answer says why not on an OS that is not in the table: "refused"). The server has the
 * OS's main task, the one that handles its events; nothing takes them while it waits, and after some 60 sessions of
 * the PC the calculator's link stopped answering until the server quit. With them taken it answered 154 sessions
 * (2026-12-21, docs/CALC-CHANNEL.md). That run used Ndless's get_event, which waits when there is no event: the
 * server stood in it and took no command and no job. So now the OS's get_internal_event(wait, event) with wait 0:
 * 1 and an event, or 0 at once (read in a CX CAS's 4.5.0 code, where get_event is a call of it with wait 1).
 * It is no syscall: its address is Ndless's table's (MakeSyscalls/idc), taken only when get_event's own code leads
 * to the same one. */
typedef int (*event_fn)(int wait, struct s_ns_event *ev);
static int drain_on;
static uint32_t drained, drain_calls;
static event_fn event_take;

/* Where the ARM "bl" at w goes; 0: not one */
static uintptr_t bl_target(const volatile uint32_t *w)
{
    if ((*w & 0xff000000) != 0xeb000000) return 0;
    return (uintptr_t) w + 8 + (uintptr_t) (intptr_t) ((int32_t) (*w << 8) >> 6);
}
static int in_os_code(uintptr_t at) { return !(at & 3) && at >= 0x10000000 && at < 0x14000000; }

/* get_event's inner call is "mov r0, #1; bl X", and X's first call is get_internal_event: its address, or 0 */
static uintptr_t event_find(uintptr_t get_event_at)
{
    if (!in_os_code(get_event_at)) return 0;
    const volatile uint32_t *w = (const volatile uint32_t *) get_event_at;
    for (int i = 0; i < 24; i++) {
        uintptr_t x = w[i] == 0xe3a00001 ? bl_target(w + i + 1) : 0;
        if (!in_os_code(x)) continue;
        const volatile uint32_t *v = (const volatile uint32_t *) x;
        for (int k = 0; k < 8; k++) {
            uintptr_t t = bl_target(v + k);
            if (t) return in_os_code(t) ? t : 0;
        }
        return 0;
    }
    return 0;
}

static const struct { uintptr_t get_event, get_internal_event; } event_table[] = {
    { 0x102ff938, 0x1042bf54 },   /* 6.4.0.74 CX II */
    { 0x102ffea8, 0x1042c694 },   /* 6.4.0.74 CX II-T */
    { 0x10300708, 0x1042cf74 },   /* 6.4.0.74 CAS CX II */
};

/* 1 when events can be taken without waiting; *found: where get_event's code led (said in the answer) */
static int drain_resolve(uintptr_t *found)
{
    uintptr_t at = SYSCALL_ADDRESS(e_get_event);
    *found = event_find(at);
    for (unsigned i = 0; i < sizeof event_table / sizeof event_table[0]; i++)
        if (event_table[i].get_event == at && event_table[i].get_internal_event == *found) event_take = (event_fn) *found;
    return event_take != NULL;
}

static void drain(void)
{
    struct s_ns_event ev;
    for (int i = 0; i < 64; i++) {
        memset(&ev, 0, sizeof ev);
        drain_calls++;
        if (!event_take(0, &ev)) break;
        drained++;
    }
}

/* Seconds without the PC after which it quits, as things are now; 0: it stays */
static uint32_t idle_limit(void)
{
    if (!idle_quit_s || !bat_holds()) return idle_quit_s;
    return drain_on ? 0 : idle_quit_s > IDLE_JAM_S ? idle_quit_s : IDLE_JAM_S;
}

static uint32_t cmd_partial_s;
static int cmd_partial;   /* as run_job's: a command file seen without its line's end */

/* s seconds off the bus in OS sleeps; by the clock's seconds if the OS's sleep is refused (it then returns at once) */
static void detach_wait(uint32_t s)
{
    uint32_t s0 = RTC_S;
    for (uint32_t i = 0; i < s * 100 && RTC_S - s0 < s + 1; i++) {
        if (!nspire_os_sleep()) { for (uint32_t n = 0; RTC_S - s0 < s && n < 2000000000u; n++) { } break; }
        bat_catch();
        scr_keep();
    }
}

static int quit_asked, in_loop, again;   /* in_loop: autotest_loop.c started this; again: it is to start the next */

/* a command's answer: over the data channel when it came there, else as a file's name */
static void cmd_run(const char *text, int nn_cmd);
static void cmd_answer(const char *out, int nn_cmd)
{
    if (!nn_cmd) { say(out); return; }
    nn_cmd_reply(&nn, out);
    snprintf(scr_say, sizeof scr_say, "%s", out);
}

static void run_cmd(void)
{
    char text[64], out[64];
    if (!read_text(p_cmd, text, sizeof text)) { cmd_partial = 0; return; }
    /* as a job: the file is there before its bytes are, and "idle 600" read as "idle" means never. Taken when its
     * line has its end (the newline); without one for JOB_WAIT_S it is answered N_incomplete and not run. */
    int whole = strchr(text, '\n') != NULL;
    if (!whole) {
        if (!cmd_partial) { cmd_partial = 1; cmd_partial_s = RTC_S; }
        if (RTC_S - cmd_partial_s < JOB_WAIT_S) return;
    }
    cmd_partial = 0;
    remove(p_cmd);
    cmd_count++;
    if (!whole) {
        snprintf(out, sizeof out, "%lu_incomplete", (unsigned long) cmd_count);
        say(out);
        scr_draw(NULL);
        return;
    }
    cmd_run(text, 0);
}

static void run_cmd_nn(void)
{
    char text[NN_CMD_MOST + 1];
    if (!nn_cmd_take(&nn, text)) return;
    cmd_count++;
    cmd_run(text, 1);
}

/* A command's number: 1 and *v, or 0 when there is none ("idle" alone must not read as "idle 0", never) */
static int cmd_number(const char *t, uint32_t *v)
{
    char *end;
    while (*t == ' ') t++;
    if (*t < '0' || *t > '9') return 0;
    unsigned long n = strtoul(t, &end, 10);
    if (*end && !strchr(" \r\n", *end)) return 0;
    *v = (uint32_t) n;
    return 1;
}

static void cmd_run(const char *text, int nn_cmd)
{
    char out[64];
    if (!strncmp(text, "quit", 4)) {
        quit_asked = 1;
        snprintf(out, sizeof out, "%lu_quit", (unsigned long) cmd_count);
    } else if (!strncmp(text, "restart", 7)) {   /* the program again, as its file is now; not without the loop to do it */
        if (in_loop) quit_asked = again = 1;
        snprintf(out, sizeof out, "%lu_restart_%s", (unsigned long) cmd_count, in_loop ? "now" : "needs_the_loop");
    } else if (!strncmp(text, "names", 5)) {   /* the PC cannot use the data channel: results as file names from here on */
        names_always = 1;
        /* (names of an earlier result say nothing of this one. Asked twice for the same result, they are made once) */
        if (!names_n || names_nn != nn.seq) result_names();
        snprintf(out, sizeof out, "%lu_names", (unsigned long) cmd_count);
    } else if (!strncmp(text, "diag", 4)) {
        uint32_t cpsr;
        __asm__ volatile ("mrs %0, cpsr" : "=r" (cpsr));
        snprintf(out, sizeof out, "%lu_diag_cpsr%02lx_wc%lx_wl%lx_wc0%lx_wl0%lx_tm%d_os%d", (unsigned long) cmd_count,
                 (unsigned long) (cpsr & 0xFF), (unsigned long) REG(WD_CONTROL), (unsigned long) REG(WD_LOAD),
                 (unsigned long) wd_control0, (unsigned long) wd_load0, timer_mode, nspire_os_ready());
    } else if (!strncmp(text, "build", 5)) {   /* (tools/calc_run.sh: is it the program just built?) */
        snprintf(out, sizeof out, "%lu_build_%s", (unsigned long) cmd_count, AUTOTEST_BUILD);
    } else if (!strncmp(text, "cal", 3)) {
        wd_calibrate();
        snprintf(out, sizeof out, "%lu_cal_%lu", (unsigned long) cmd_count, (unsigned long) wd_per_s);
    } else if (!strncmp(text, "detach", 6)) {   /* off the bus for 5 s of OS sleeps, then back: the PC watches it go and come */
        const char *how = "not_a_device";
        int answered = 0;
        if (usb_is_device()) {
            if (nn_cmd) {   /* the connection that asked ends with the bus: answered first, and given time to read it and go */
                snprintf(out, sizeof out, "%lu_detach_starts", (unsigned long) cmd_count);
                cmd_answer(out, 1);
                answered = 1;
                for (uint32_t s0 = RTC_S; nn_tasks && RTC_S - s0 < NN_LEAVE_S; scr_keep()) if (!nspire_os_sleep()) break;
            }
            how = "link_busy";
            if (nn_quiet()) {   /* (as before a job: no callback on a connection when the bus goes) */
                if (usb_detach()) { detach_wait(5); how = "done"; }
                usb_attach();
            }
            nn_resume();
        }
        snprintf(out, sizeof out, "%lu_detach_%s_phy%lx_otg%lx", (unsigned long) cmd_count, how,
                 (unsigned long) REG(FOTG_PHYTMSR), (unsigned long) REG(FOTG_OTGCSR_AT));
        if (answered) {   /* (on the screen only: a second reply could be taken for the next command's) */
            snprintf(scr_say, sizeof scr_say, "%s", out);
            scr_draw(NULL);
            return;
        }
    } else if (!strncmp(text, "drain", 5)) {
        uintptr_t found = 0;
        int off = text[5] == ' ' && text[6] == '0';
        drain_on = !off && drain_resolve(&found);
        snprintf(out, sizeof out, "%lu_drain_%s_%lx", (unsigned long) cmd_count, off ? "off" : drain_on ? "on" : "refused", (unsigned long) found);
    } else if (!strncmp(text, "count", 5)) {
        snprintf(out, sizeof out, "%lu_count_events%lu_calls%lu", (unsigned long) cmd_count, (unsigned long) drained, (unsigned long) drain_calls);
    } else if (!strncmp(text, "idle", 4)) {
        if (cmd_number(text + 4, &idle_quit_s)) snprintf(out, sizeof out, "%lu_idle_%lu", (unsigned long) cmd_count, (unsigned long) idle_quit_s);
        else snprintf(out, sizeof out, "%lu_idle_needs_a_number", (unsigned long) cmd_count);
    } else if (!strncmp(text, "lowbat", 6)) {
        if (cmd_number(text + 6, &low_pct)) snprintf(out, sizeof out, "%lu_lowbat_%lu", (unsigned long) cmd_count, (unsigned long) low_pct);
        else snprintf(out, sizeof out, "%lu_lowbat_needs_a_number", (unsigned long) cmd_count);
    } else if (!strncmp(text, "bright", 6)) {   /* bright N: as + and - (0 to 20); the level (-1: the OS's) and the register */
        uint32_t v;
        if (cmd_number(text + 6, &v) && v <= BL_STEPS) { bl_level = (int) v; lit_s = RTC_S; peek_s = lit_s - BL_PEEK_S; care_light(lit_s); }
        snprintf(out, sizeof out, "%lu_bright_%d_reg%lu", (unsigned long) cmd_count, bl_level, (unsigned long) REG(BL_REG));
    } else if (!strncmp(text, "settings", 8)) {   /* what commands and keys set: tools/calc_run.sh sets it again after its restart */
        snprintf(out, sizeof out, "%lu_settings_i%lu_l%lu_b%d_n%d_d%d", (unsigned long) cmd_count, (unsigned long) idle_quit_s,
                 (unsigned long) low_pct, bl_level, names_always, drain_on);
    } else if (!strncmp(text, "charge", 6)) {   /* the charger's bits as the OS has them, and how often we put them back */
        uint32_t v = REG(CHG_OUT) & CHG_BITS;
        snprintf(out, sizeof out, "%lu_charge_%s_%lx_back%lu", (unsigned long) cmd_count, v == CHG_ON ? "on" : v == CHG_OFF ? "off" : "other",
                 (unsigned long) v, (unsigned long) chg_back);
    } else if (!strncmp(text, "batlog", 6)) {   /* batlog N: 8 readings of bat_log from the Nth on; the count first */
        uint32_t at = (uint32_t) strtoul(text + 6, NULL, 10);
        int n = snprintf(out, sizeof out, "%lu_batlog_%lu", (unsigned long) cmd_count, (unsigned long) bat_logged);
        for (int i = 0; i < 8 && at < bat_logged && n < (int) sizeof out - 6; i++, at++)
            n += snprintf(out + n, sizeof out - n, "_%x", bat_log[at % BAT_LOG]);
    } else if (!strncmp(text, "batt", 4)) {   /* the level, the charger, every channel's raw value (hex) */
        bat_poll();
        int n = snprintf(out, sizeof out, "%lu_batt_pct%d_%s", (unsigned long) cmd_count, bat_pct, charging() ? "charging" : "not");
        for (int i = 0; i < 8 && n < (int) sizeof out - 5; i++) n += snprintf(out + n, sizeof out - n, "_%x", bat_raw[i]);
    } else if (!strncmp(text, "mem", 3)) {   /* KB free: the largest block, all; the server's own blocks */
        uint32_t big, all, n, kb;
        heap_track_free_kb(&big, &all);
        heap_track_now(&n, &kb);
        snprintf(out, sizeof out, "%lu_mem_largest%lu_free%lu_own%lu_in%lu", (unsigned long) cmd_count, (unsigned long) big,
                 (unsigned long) all, (unsigned long) kb, (unsigned long) n);
    } else if (!strncmp(text, "nncount", 7)) {   /* (before "nn": the same first letters) */
        snprintf(out, sizeof out, "%lu_nn_on%d_c%lu_q%lu_b%lu_y%lu_x%lu_t%lu_rc%d_s%lu", (unsigned long) cmd_count, nn_on,
                 (unsigned long) nn_conns, (unsigned long) nn.reqs, (unsigned long) nn.bad, (unsigned long) nn.busy,
                 (unsigned long) nn_refused, (unsigned long) nn_tasks, nn_last_rc, (unsigned long) nn.seq);
    } else if (!strncmp(text, "nn", 2)) {   /* the data channel's service: on already, or tried again; the answer is the OS's return */
        const char *why = nn_resolve();
        int rc = why ? 0 : nn_start();
        if (why) snprintf(out, sizeof out, "%lu_nn_not_started_%s", (unsigned long) cmd_count, why);
        else snprintf(out, sizeof out, "%lu_nn_start_rc%d_on%d", (unsigned long) cmd_count, rc, nn_on);
    } else if (!strncmp(text, "spin", 4)) {
        rtc_next_second(); rtc_next_second();
        snprintf(out, sizeof out, "%lu_spin_done", (unsigned long) cmd_count);
    } else snprintf(out, sizeof out, "%lu_unknown", (unsigned long) cmd_count);
    cmd_answer(out, nn_cmd);
    scr_draw(NULL);
}

/* The keys of the wait, each OS tick; 1: quit. */
static int keys_look(void)
{
    static int woke, plus_minus;
    static uint32_t held;
    uint32_t now = RTC_S;
    int plus = isKeyPressed(KEY_NSPIRE_PLUS), minus = isKeyPressed(KEY_NSPIRE_MINUS);
    if (!any_key_pressed()) { woke = plus_minus = 0; held = 0; return 0; }
    if (bl_dark() && !plus) woke = 1;   /* (this press lights the screen, until it is let go) */
    lit_s = now;
    if (plus != minus && !(woke && minus)) {
        /* at the press, then after 0.4 s ten times a second */
        if (!plus_minus || (held >= 40 && held % 10 == 0)) {
            if (bl_level < 0) {
                uint32_t v = bl_os > BL_DARKEST ? BL_DARKEST : bl_os;
                bl_level = BL_STEPS - (int) ((v * (BL_STEPS - 1) + BL_DARKEST / 2) / BL_DARKEST);
            }
            bl_level += plus ? 1 : -1;
            if (bl_level < 0) bl_level = 0;
            if (bl_level > BL_STEPS) bl_level = BL_STEPS;
            snprintf(scr_say, sizeof scr_say, "Brightness %d/%d", bl_level, BL_STEPS);
            peek_s = now - BL_PEEK_S;
        }
        plus_minus = 1;
        held++;
    } else if (!plus_minus) peek_s = now;
    care_light(now);
    return !woke && isKeyPressed(KEY_NSPIRE_ESC);
}

int main(int argc, char **argv)
{
    snprintf(dir, sizeof dir, "%s", argc > 0 ? argv[0] : "");
    char *slash = strrchr(dir, '/');
    if (slash) slash[1] = 0; else dir[0] = 0;
#define P(var, name) snprintf(var, sizeof var, "%s%s", dir, name)
    P(p_job, JOB_NAME); P(p_result, RESULT_NAME); P(p_part, PART_NAME); P(p_idle, IDLE_NAME); P(p_idle2, IDLE2_NAME); P(p_err, ERR_NAME);
    P(p_mark, MARK_NAME); P(p_sram, SRAM_NAME); P(p_ping, PING_NAME); P(p_quit, QUIT_NAME); P(p_cmd, CMD_NAME);

    in_loop = argc > 1 && !strcmp(argv[1], AUTOTEST_LOOP_ARG);
    if (!is_cx2) { show_msgbox("ndspire autotest", "This needs a TI-Nspire CX II."); return 0; }
    freopen(p_idle, "wb", stdout);
    freopen(p_idle2, "wb", stderr);
    sram_begin();
    runner_snapshot();
    switches_snapshot();
    timer_init();
    atexit(at_exit);
    keys_take();
    scr_start_s = contact_s = RTC_S;
    care_begin();
    lit_s = RTC_S;
    peek_s = lit_s - BL_PEEK_S;
    bat_poll();
    scr_begin();
    scr_draw("looking for the OS's sleep");
    remove(p_quit);
    remove(p_ping);
    remove(p_cmd);

    char hung[2048];
    if (read_text(p_mark, hung, sizeof hung)) {
        remove(p_mark);
        result_status("previous_run_did_not_end", hung);
    }

    if (!nspire_os_ready()) {   /* no OS sleep: no USB while waiting; one job (if there is one), then quit */
        if (file_exists(p_job)) run_job(1);
        else result_status("no_os_sleep", NULL);
        return 0;
    }
    uintptr_t event_at;
    drain_on = drain_resolve(&event_at);   /* (without it the link stops answering after some 60 of the PC's sessions) */
    nn_start();
    /* Off the bus for 2 s and back, as round a job: a PC that waits for the server sees that on its own side of the
     * cable, and need not ask the calculator again and again (each ping file was a message box on it). */
    if (usb_detach()) detach_wait(2);
    usb_attach();
    uint32_t looks = 0, top_s = contact_s;
    uint32_t pings = 0, shown_s = 0, nn_reqs_seen = 0;
    for (;;) {
        /* With the data channel up the files are the way for a PC without it: looked at every eighth time (4 s), and
         * each time while one of them is half there. */
        int files = !nn_on || !(looks++ % 8) || partial || cmd_partial;
        if (files) { if (file_exists(p_job)) { chg_release(); run_job(0); contact_s = RTC_S; } else partial = 0; }
        if (nn_on && nn.job_ready) { run_job_nn(); contact_s = RTC_S; }
        if (chg_hold && nn.reqs != chg_hold_reqs) { chg_hold = 0; chg_s = RTC_S; }   /* the cable is in: the 5 s from here */
        if (nn.reqs != nn_reqs_seen) { nn_reqs_seen = nn.reqs; contact_s = RTC_S; }   /* (a request is the PC being there) */
        if (nn.done) { replug_s = 0; if (nn.done == names_nn) names_drop(); nn.done = 0; }   /* the PC has the result: its names go */
        if (nn_on && nn.cmd_ready) { run_cmd_nn(); contact_s = RTC_S; }
        if (files) {
            if (file_exists(p_ping)) { remove(p_ping); chg_release(); pings++; contact_s = RTC_S; }
            if (file_exists(p_cmd)) { chg_release(); run_cmd(); contact_s = RTC_S; } else cmd_partial = 0;
            if (file_exists(p_quit)) { remove(p_quit); chg_release(); break; }
        }
        if (quit_asked) break;
        if (replug_s && RTC_S - replug_s >= 1800) replug_s = chg_due = chg_was = 0;
        if (contact_s != top_s) { top_s = contact_s; bat_top = bat_pct; }
        uint32_t limit = idle_limit();
        if (limit && !replug_s && RTC_S - contact_s >= limit) { say("idle_quit"); break; }
        scr_set("WAITING", COLOR_GOOD);
        int quit = 0, refused = 0;
        for (int i = 0; i < SLEEPS_PER_CHECK && !quit; i++) {
            if (!nspire_os_sleep()) refused++;
            bat_catch();
            chg_look();
            scr_keep();
            quit = keys_look();
            if (RTC_S != shown_s) {   /* once a second */
                char t[80], *q;
                uint32_t quiet = RTC_S - contact_s;
                bat_poll();
                care_light(RTC_S);
                if (drain_on) drain();
                q = put_s(t, "for a job over USB   asked ");
                q = put_u(q, pings + nn.reqs);
                if (drain_on) { q = put_s(q, "   events "); q = put_u(q, drained); }
                uint32_t left = idle_limit();
                if (left) { q = put_s(q, "   quits in "); q = put_u(q, left > quiet ? left - quiet : 0); q = put_s(q, " s"); }
                else if (idle_quit_s) q = put_s(q, "   stays");
                shown_s = RTC_S;
                scr_draw(t);
            }
        }
        if (quit) break;
        /* The OS's sleep refused every time (it then returns at once): this loop would spin through the files and
         * give the OS, and so USB, no time. The server quits; the OS has the calculator again. */
        if (refused == SLEEPS_PER_CHECK) { say("os_sleep_refused"); break; }
    }
    scr_set("QUITTING", COLOR_VALUE);
    scr_draw(NULL);
    return again ? AUTOTEST_AGAIN : 0;
}

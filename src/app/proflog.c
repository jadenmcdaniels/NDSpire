/* The logger (proflog.h). Line kinds, each line starting with its kind and a blank (tools/proflog.py reads them):
 *   ==== nds4nspire run ...   a program start (the file's run delimiter)
 *   H <text>                  a game's header (at its open)
 *   C <names>                 the interval lines' column names (once per header)
 *   I <numbers>               one interval (closes on time, a load, a menu, or game end)
 *   D <text>                  state I/O and its frame (input records precede their interval)
 *   M <text>                  a menu: its time (not in any interval)
 *   S <text>                  the game's summary (at its close)
 *   T <text>                  the speed test: its start, each way's start and its block (ms per game frame by bucket)
 *   ! <text>                  lines dropped from the ring, and the like
 * logger-off part B: with the settings key proflog=1 each I line is followed by the diagnostic lines (diag.h), all
 * "D <topic> <key> <integer> ...": usb, pace, pres, pad, chg, held, clock (TESTING.md "Diagnostic D lines").
 * Times: the buckets in ms per game frame with one decimal (".1" = 0.1 ms), wall in ms. */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "proflog.h"
#include "audio.h"
#include "clockmode.h"
#include "config.h"
#include "diag.h"
#include "usbsound.h"
#include "dev_quiet.h"
#include "devices.h"   /* src/noods/devices.h: video stats, JIT info, heap high-water */
#include "platform.h"
#include "romsrc.h"
#include "usbdev.h"
#if defined(__has_include)
#if __has_include("build_id.h")
#include "build_id.h"   /* build/gen/build_id.h (mk/app.mk): NDS_BUILD_GIT */
#endif
#endif
#ifndef NDS_BUILD_GIT
#define NDS_BUILD_GIT "unknown"
#endif

const char *app_r3d_text(void);   /* app.c */
uint32_t app_core_flags(void);     /* app.c: the options the core runs with now (its sound mode follows the setting) */

#define HDR_MAX 12
static char ring[PROFLOG_LINES][PROFLOG_LINE_LEN];
static unsigned n_made, n_flushed_mark;   /* lines made; n_made at the last write */
static char hdr[HDR_MAX][PROFLOG_LINE_LEN];   /* the open game's header lines, again in front when the ring dropped them */
static unsigned n_hdr, hdr_first;         /* hdr_first: the line number of the header's first line */
static unsigned run_line;                 /* the run line's number (0 = none yet) */
static char run_text[PROFLOG_LINE_LEN];
static uint32_t clock_hz, cpu_mhz, switch_cost_milli;
/* logger-off: the logger's own clock (the intervals' wall, the state timings: one read a frame in a game) beside the
 * buckets' (prof_clock), which runs only with buckets_wanted (the settings' proflog=1, proflog_buckets) or during the
 * speed test; buckets_test: the speed test turned them on (off again at its end) */
static prof_clock_fn log_clock;
static int buckets_wanted, buckets_test, in_menu;
/* logger-off part B (diag.h): the counters the platform, the devices and app.c fill with the key on */
app_diag diag;
int diag_on;
static char system_text[160];
static long keep_len = -1;                /* bytes of older runs at the file's start; -1 = not decided yet */
static int pending;

/* the open game */
static int in_game;
static uint32_t mem_need_kb, mem_cache_kb, mem_free_kb;
static int mem_ok = -1;
static uint32_t iv_frames, iv_drawn, iv_top, iv_bottom, iv_first, iv_last_frame, iv_t0, iv_3dlines0;
/* geom2: the geometry skip (FE_API 6) for the header, and its counters at the interval's start */
static int geom_state;          /* PROFLOG_GEOM_* */
static uint32_t geom_kb;
static uint32_t iv_gskip0, iv_grepl0;
static uint32_t iv_index;
static int iv_n, iv_layout, iv_sound;
/* the speed test: armed (started in the menu: the next frame is its first), active (way 0..2), its totals */
static int st_armed, st_active, st_way, st_frames;
static uint32_t st_mask, st_t0;
static uint32_t st_ends[PB_COUNT];   /* the way's switch ends by bucket (prof.h prof_ends) */
static uint64_t st_t[PB_COUNT];
static uint32_t st_ms100[3];
static int st_top[3];
static char st_text[200];
static int st_text_ready;
static const char *const st_names[3] = { "all frames drawn, both screens", "the layout, 1 frame in 6 drawn", "nothing drawn" };
static uint32_t input_frame;
static int input_active, input_loaded;
static int frame_counted;   /* the menu's frame: counted in the interval closed at the menu */
/* the game's totals (intervals only) and its slowest interval */
static uint64_t tot_t[PB_COUNT];
static uint64_t tot_wall;
static uint32_t tot_frames, tot_drawn, tot_n[PC_COUNT];
static uint32_t slow_ms10, slow_index, slow_f0, slow_f1;

static void add_line(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void add_line(const char *fmt, ...)
{
    char *l = ring[n_made % PROFLOG_LINES];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(l, PROFLOG_LINE_LEN, fmt, ap);
    va_end(ap);
    n_made++;
}

static void add_hdr(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void add_hdr(const char *fmt, ...)
{
    char t[PROFLOG_LINE_LEN];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(t, sizeof t, fmt, ap);
    va_end(ap);
    if (!n_hdr) hdr_first = n_made;
    if (n_hdr < HDR_MAX) snprintf(hdr[n_hdr++], PROFLOG_LINE_LEN, "%s", t);
    add_line("%s", t);
}

unsigned proflog_lines(void) { return n_made; }
const char *proflog_line(unsigned k)
{
    if (k >= n_made || n_made - k > PROFLOG_LINES) return NULL;
    return ring[k % PROFLOG_LINES];
}

void proflog_input_frame(uint32_t frame)
{
    input_frame = frame;
    input_active = 1;
    input_loaded = 0;
}

state_timing proflog_state_begin(void)
{
    return (state_timing) { .clock = clock_hz && in_game ? log_clock : NULL };
}

static unsigned state_ms(uint32_t ticks)
{
    return (unsigned) ((uint64_t) ticks * 1000 / clock_hz);
}

static int phase_ms(const state_timing *timing, enum state_phase phase)
{
    return timing->ran & (1u << phase) ? (int) state_ms(timing->ticks[phase]) : -1;
}

void proflog_state(int saving, int slot, int result, int reason, int drive, const state_timing *timing)
{
    if (!clock_hz || !in_game) return;
    const char *context = !input_active ? "exit" : frame_counted ? "menu" : "input";
    add_line("D state %s slot %d result %d io_ms %u extra_ms %u frame %u context %s wait_ms %u"
             " medium %s reason %d defer_ms %u claim_ms %d stage_ms %d payload_ms %d commit_ms %d thumb_ms %d",
             saving ? "save" : "load", slot, result, state_ms(timing->io), state_ms(timing->extra),
             (unsigned) input_frame, context, state_ms(timing->ticks[STATE_WAIT]), drive ? "usb" : "calc", reason,
             state_ms(timing->deferred), phase_ms(timing, STATE_CLAIM), phase_ms(timing, STATE_STAGE),
             phase_ms(timing, STATE_PAYLOAD), phase_ms(timing, STATE_COMMIT), phase_ms(timing, STATE_THUMB));
    if (input_active && !frame_counted && !saving && result == 0) input_loaded = 1;
}

/* x10 of a / b, rounded */
static uint32_t tenths(uint64_t a, uint64_t b) { return b ? (uint32_t) ((a * 10 + b / 2) / b) : 0; }
/* ms x10 per frame of t clock counts over frames */
/* ms x100 per frame */
static uint32_t ms100_per_frame(uint64_t t, uint32_t frames)
{
    return clock_hz && frames ? (uint32_t) ((t * 100000u + (uint64_t) clock_hz * frames / 2) / ((uint64_t) clock_hz * frames)) : 0;
}
static uint32_t ms10_per_frame(uint64_t t, uint32_t frames)
{
    return clock_hz && frames ? (uint32_t) ((t * 10000u + (uint64_t) clock_hz * frames / 2) / ((uint64_t) clock_hz * frames)) : 0;
}
static uint32_t to_ms(uint64_t t) { return clock_hz ? (uint32_t) (t * 1000u / clock_hz) : 0; }
/* the speed in tenths of a percent: frames a second / 59.8261 (geom3: was ten times too small, 100000 for 10^6; the
 * frames a second times 1000 first, so frames x hz x 1000 stays in 64 bits for 10^7 frames at 10^8 Hz) */
static uint32_t speed10(uint64_t frames, uint64_t wall)
{
    if (!clock_hz || !wall) return 0;
    uint64_t fps1000 = frames * clock_hz * 1000u / wall;
    return (uint32_t) (fps1000 * 1000u / 59826u);
}

/* "2026-11-29 18:00:00" from seconds since 1970 (UTC on the PC; the calculator's own clock) */
static void date_text(char *out, size_t n, uint32_t secs)
{
    uint32_t days = secs / 86400u, s = secs % 86400u;
    /* civil from days (H. Hinnant) */
    int32_t z = (int32_t) days + 719468, era = z / 146097;
    uint32_t doe = (uint32_t) (z - era * 146097), yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int32_t y = (int32_t) yoe + era * 400;
    uint32_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153, d = doy - (153 * mp + 2) / 5 + 1;
    uint32_t m = mp < 10 ? mp + 3 : mp - 9;
    if (m <= 2) y++;
    snprintf(out, n, "%04d-%02u-%02u %02u:%02u:%02u", (int) y, (unsigned) m, (unsigned) d, (unsigned) (s / 3600),
             (unsigned) (s / 60 % 60), (unsigned) (s % 60));
}

static uint32_t free_heap_kb(uint32_t limit_kb);
void proflog_platform(prof_clock_fn clock, uint32_t hz, uint32_t mhz, const char *system)
{
    prof_start(clock, hz, PB_MENU);
    prof_set_detail(0);
    clock_hz = clock ? hz : 0;
    log_clock = clock;
    cpu_mhz = mhz;
    snprintf(system_text, sizeof system_text, "%s", system ? system : "");
    switch_cost_milli = prof_measure_switch(20000);
    /* logger-off: the buckets stay off until proflog_buckets(1) (the settings' proflog=1) or the speed test */
    buckets_test = 0;
    if (!buckets_wanted) prof_start(NULL, 0, PB_MENU);
    char d[32];
    date_text(d, sizeof d, platform_time());
    snprintf(run_text, sizeof run_text, "==== nds4nspire run: build %s, %s, %s ====", NDS_BUILD_GIT, d,
             clock ? "the time buckets on" : "no timer: nothing measured");
    if (!clock) return;
    run_line = n_made + 1;
    add_line("%s", run_text);
    /* the switch's cost: counts x1000 a switch -> ns */
    add_line("H clock %u Hz (one count %u ns); a bucket switch takes %u.%03u counts = %u ns (20000 pairs at the start)",
             (unsigned) hz, (unsigned) (1000000000u / hz), (unsigned) (switch_cost_milli / 1000),
             (unsigned) (switch_cost_milli % 1000), (unsigned) ((uint64_t) switch_cost_milli * 1000000u / hz));
    add_line("H system: %s; cpu %u MHz", system_text, (unsigned) mhz);
    /* fe/polish1 item 6: what the program found free before its own allocations (the calculator's ~8 MB between the
     * OS's 32 MB free and the game's 23.8 MB: the image, Ndless, the sound layer, holes; FINDINGS Part 31) */
    add_line("H heap at the program's start: %u KB free (256 KB pieces, probed up to 64 MB)", (unsigned) free_heap_kb(65536));
}

/* free heap in 256 KB pieces, all freed again at once; at most limit_kb (never the whole heap when there is more:
 * the OS's USB callbacks may allocate meanwhile), so the figure is "at least" when it reaches the limit. heapneed.c's
 * heap_free_kb when it is linked (the program: it also follows the PC's --free-kb model; weak for the unit suites) */
uint32_t heap_free_kb(uint32_t limit_kb) __attribute__((weak));
static uint32_t free_heap_kb(uint32_t limit_kb)
{
    if (heap_free_kb) return heap_free_kb(limit_kb);
    enum { PIECE = 256 * 1024, MAXP = 256 };
    static void *p[MAXP];
    unsigned n = 0, max = limit_kb / (PIECE / 1024) + 1;
    if (max > MAXP) max = MAXP;
    while (n < max && (p[n] = malloc(PIECE))) n++;
    for (unsigned i = n; i-- > 0;) free(p[i]);
    return n * (PIECE / 1024);
}

void proflog_memory(uint32_t need_kb, uint32_t cache_kb, int ok)
{
    if (!clock_hz) return;
    mem_need_kb = need_kb;
    mem_cache_kb = cache_kb;
    mem_ok = ok;
    mem_free_kb = free_heap_kb(need_kb + 4096);
}

/* logger-off: the buckets on (prof_clock running, detail as in a game: the open's core wraps its tasks) or off (one
 * clock read a frame: proflog_frame's). Before nds_core_open (new_core wraps the tasks only when they run). */
void proflog_buckets(int on)
{
    buckets_wanted = on != 0;
    if (!log_clock || buckets_test) return;
    if (buckets_wanted && !prof_clock) {
        prof_start(log_clock, clock_hz, prof_current());
        prof_set_detail(0);
    } else if (!buckets_wanted && prof_clock) prof_start(NULL, 0, PB_MENU);
}
int proflog_buckets_on(void) { return prof_clock != NULL; }
/* part B: the diagnostic lines (diag.h) on or off (app.c: the same settings key); only with a clock */
void proflog_diag(int on) { diag_on = on && log_clock; }

/* the clock now; with the buckets on, also their take (t, n zeroed when off) and the switch ends (take_ends) */
static uint32_t take_ends[PB_COUNT];
static uint32_t take_now(uint32_t *t, uint32_t *n)
{
    if (prof_clock) {
        uint32_t now = prof_take(t, n);
        prof_take_ends(take_ends);
        return now;
    }
    memset(take_ends, 0, sizeof take_ends);
    if (t) memset(t, 0, sizeof(uint32_t) * PB_COUNT);
    if (n) memset(n, 0, sizeof(uint32_t) * PC_COUNT);
    return log_clock ? log_clock() : 0;
}

/* fe/usbdrive: the interval's ROM reads from the USB drive (romsrc.c's counters: their count and time) */
static uint32_t iv_usb_reads0, iv_usb_ticks0;
static void iv_usb_mark(void)
{
    romsrc_drive_stats ds;
    romsrc_drive_stats_get(&ds);
    iv_usb_reads0 = ds.reads;
    iv_usb_ticks0 = ds.ticks;
}

void noods_geom_stats(noods_geom_stats_t *out) __attribute__((weak));   /* (a core without the geometry skip) */
static void iv_geom_mark(uint32_t *skipped, uint32_t *replays)
{
    noods_geom_stats_t g;
    memset(&g, 0, sizeof g);
    if (noods_geom_stats) noods_geom_stats(&g);
    *skipped = g.skipped_swaps;
    *replays = g.replays;
}

void proflog_geomskip(int state, uint32_t kb)
{
    geom_state = state;
    geom_kb = kb;
}

/* ---- logger-off part B: the diagnostic lines after each interval (diag_on) ---- */
void usbsound_stats(struct usbsound_stats *s) __attribute__((weak));   /* (SOUND=0 builds and the unit suites: none) */
uint32_t usbsound_ring_min_take(void) __attribute__((weak));
uint32_t usbsound_rate(void) __attribute__((weak));
int nds_jit_zone(uint32_t *used, uint32_t *size) __attribute__((weak));
static struct usbsound_stats dg_usb0;
static audio_counts dg_aud0;
typedef struct { uint32_t n, us, min, max; } frame_row;
static frame_row dg_chg, dg_held;
static uint32_t dg_last;
static int dg_have;   /* dg_last is the previous frame's end (not across an open or a menu) */

static uint32_t ticks_us(uint64_t t) { return clock_hz ? (uint32_t) (t * 1000000u / clock_hz) : 0; }

static void dg_usb_now(struct usbsound_stats *u)
{
    memset(u, 0, sizeof *u);
    if (usbsound_stats) usbsound_stats(u);
}

/* the counters from now (an open, a menu's end, each interval's close) */
static void dg_mark(void)
{
    dg_usb_now(&dg_usb0);
    audio_get_counts(&dg_aud0);
    if (usbsound_ring_min_take) (void) usbsound_ring_min_take();
    memset(&diag, 0, sizeof diag);
    memset(&dg_chg, 0, sizeof dg_chg);
    memset(&dg_held, 0, sizeof dg_held);
}

static void dg_frame(uint32_t now)
{
    if (dg_have) {
        uint32_t us = ticks_us((uint32_t) (now - dg_last));
        frame_row *r = diag.frame_kind == 1 ? &dg_chg : &dg_held;
        if (!r->n || us < r->min) r->min = us;
        if (us > r->max) r->max = us;
        r->n++;
        r->us += us;
    }
    diag.frame_kind = 0;
    dg_last = now;
    dg_have = 1;
}

static void dg_lines(void)
{
    struct usbsound_stats u;
    dg_usb_now(&u);
    audio_counts a;
    audio_get_counts(&a);
    uint32_t ring_min = usbsound_ring_min_take ? usbsound_ring_min_take() : ~0u;
    add_line("D usb win %u served %u spin_us %u sleeps %u sleep_us %u comp %u stalls %u starve %u core %u res %u "
             "taken %u dev_ms %u ringmin %d rate %u",
             (unsigned) (u.windows - dg_usb0.windows), (unsigned) (u.windows_served - dg_usb0.windows_served),
             (unsigned) ticks_us(u.spin_ticks - dg_usb0.spin_ticks), (unsigned) (u.sleeps - dg_usb0.sleeps),
             (unsigned) ticks_us(u.sleep_ticks - dg_usb0.sleep_ticks), (unsigned) (u.completions - dg_usb0.completions),
             (unsigned) (u.stalls - dg_usb0.stalls), (unsigned) (u.starved - dg_usb0.starved),
             (unsigned) (a.core_frames - dg_aud0.core_frames), (unsigned) (a.out_frames - dg_aud0.out_frames),
             (unsigned) (a.taken_frames - dg_aud0.taken_frames), (unsigned) (u.frames_ok - dg_usb0.frames_ok),
             ring_min == ~0u ? -1 : (int) ring_min, (unsigned) (usbsound_rate ? usbsound_rate() : 0));
    add_line("D pace poll_us %u snd_us %u hub_us %u hub_n %u wait_us %u", (unsigned) ticks_us(diag.poll_t),
             (unsigned) ticks_us(diag.snd_os_t), (unsigned) ticks_us(diag.hub_t), (unsigned) diag.hub_n,
             (unsigned) ticks_us(diag.wait_t));
    add_line("D pres hud_us %u hud_n %u rects_us %u drain_us %u flip_us %u turned %u same %u direct %u full %u "
             "fallback %u refused %u", (unsigned) ticks_us(diag.hud_t), (unsigned) diag.hud_n,
             (unsigned) ticks_us(diag.rects_t), (unsigned) ticks_us(diag.drain_t), (unsigned) ticks_us(diag.flip_t),
             (unsigned) diag.p_turned, (unsigned) diag.p_same, (unsigned) diag.p_direct, (unsigned) diag.p_full,
             (unsigned) diag.p_fallback, (unsigned) diag.turn_refused);
    add_line("D pad scan_us %u scans %u", (unsigned) ticks_us(diag.pad_t), (unsigned) diag.pad_n);
    add_line("D chg frames %u us %u min_us %u max_us %u", (unsigned) dg_chg.n, (unsigned) dg_chg.us,
             (unsigned) dg_chg.min, (unsigned) dg_chg.max);
    add_line("D held frames %u us %u min_us %u max_us %u", (unsigned) dg_held.n, (unsigned) dg_held.us,
             (unsigned) dg_held.min, (unsigned) dg_held.max);
    uint32_t zu[2] = { 0, 0 }, zs[2] = { 0, 0 };
    if (nds_jit_zone) (void) nds_jit_zone(zu, zs);
    add_line("D clock mhz %u a7zone %u a7zone_size %u", clock_mode_register_mhz(), (unsigned) zu[1], (unsigned) zs[1]);
    dg_mark();
}

/* sound/resume: which ARM7 sound driver plays and why: one "D sound" line after the interval line of each change (the
 * core's nds_snd_hle_why: an engage, a give-up, a load's wait), with the buckets and proflog=1 on or off. Its kinds
 * are snd_hle.h's SND_WHY_* in order; w = {kind, frame (~0: inside a state's load), two numbers} */
uint32_t nds_snd_hle_why(uint32_t out[4]) __attribute__((weak));   /* (a core without the sound HLE: none) */
extern int nds_snd_hle __attribute__((weak));
static uint32_t snd_why_seq;
static void snd_why_line(void)
{
    uint32_t w[4];
    if (!nds_snd_hle_why || nds_snd_hle_why(w) == snd_why_seq) return;
    snd_why_seq = nds_snd_hle_why(NULL);
    char at[32], d[96];
    int key = &nds_snd_hle ? nds_snd_hle : -1;
    if (w[1] == ~0u) snprintf(at, sizeof at, "at the state load");
    else snprintf(at, sizeof at, "frame %u", (unsigned) w[1]);
    snprintf(d, sizeof d, "driver %08x, key sndhle %d", (unsigned) w[2], key);
    switch (w[0]) {
    case 1: add_line("D sound %s: the new driver (sound HLE) plays, from the game's SND_Init (%s)", at, d); break;
    case 2: add_line("D sound %s: the new driver plays from here: the state loaded had no A7S3 trailer and the game's own "
                     "driver was idle here (no player, track or channel on, every list run) (%s)", at, d); break;
    case 3: add_line("D sound %s: the new driver plays: taken from the state's A7S3 trailer (%s)", at, d); break;
    case 4: add_line("D sound %s: the game's own driver plays until its sound is idle (no player, track or channel on): "
                     "the state has no A7S3 trailer of the new driver (key sndhle %d)", at, key); break;
    case 5:
        if (w[2]) add_line("D sound %s: the game's own driver plays: the new driver does not take this one (%s)", at, d);
        else add_line("D sound %s: the game's own driver plays: no SDK sound driver in the ARM7's memory (a state before "
                      "it: the game's SND_Init decides) (key sndhle %d)", at, key);
        break;
    case 6: add_line("D sound %s: the game's own driver plays for this session: %s (%u, %d; key sndhle %d)", at,
                     w[2] == 1 ? "the state's silent HLE was answering (handed back)" : w[2] == 2 ?
                     "its shared work was not found" : "a master pan out of range at the idle point", (unsigned) w[2],
                     (int) w[3], key); break;
    case 7: add_line("D sound %s: the new driver stopped (fail %u, %08x): the game's own driver plays", at, (unsigned) w[2],
                     (unsigned) w[3]); break;
    case 8: add_line("D sound %s: the new driver handed the sound back to the game's own driver (%u, %08x)", at,
                     (unsigned) w[2], (unsigned) w[3]); break;
    case 9: add_line("D sound %s: the game's own driver plays: the ARM7 fast path is off (key sndhle %d)", at, key); break;
    default: add_line("D sound %s: kind %u (%u, %u; key sndhle %d)", at, (unsigned) w[0], (unsigned) w[2], (unsigned) w[3], key);
    }
}

static void iv_start(void)
{
    iv_usb_mark();
    iv_geom_mark(&iv_gskip0, &iv_grepl0);
    noods_video_stats_t vs;
    noods_video_stats(&vs);
    iv_3dlines0 = vs.lines_3d;
    iv_frames = iv_drawn = iv_top = iv_bottom = 0;
    iv_t0 = take_now(NULL, NULL);
    dg_have = 0;
    if (diag_on) dg_mark();
}

static const char *const layout_names[] = { "L1", "L2", "L3", "L4" };

const char *(*proflog_header_hook)(void);
const char *(*proflog_clock_hook)(void);
void proflog_game_open(const char *path, const char *title, const nds_options_t *opt, int jit_on)
{
    if (!clock_hz) return;
    prof_switch(PB_MENU);
    char d[32], code[5] = "----", hname[13];
    const uint8_t *h = romsrc_header();
    const char *file = strrchr(path, '/');
    file = file ? file + 1 : path;
    if (h) {
        for (int i = 0; i < 4; i++) code[i] = h[0x0C + i] >= 0x20 && h[0x0C + i] < 0x7F ? (char) h[0x0C + i] : '?';
        for (int i = 0; i < 12; i++) hname[i] = h[i] >= 0x20 && h[i] < 0x7F ? (char) h[i] : ' ';
        hname[12] = 0;
        for (int i = 11; i >= 0 && hname[i] == ' '; i--) hname[i] = 0;
    } else snprintf(hname, sizeof hname, "?");
    date_text(d, sizeof d, platform_time());
    n_hdr = 0;
    add_hdr("H game %s \"%s\" (%s), file %s, %u bytes; opened %s; build %s", code, hname, title, file,
            (unsigned) rom_size(), d, NDS_BUILD_GIT);
    add_hdr("H machine: %s; cpu %u MHz; clock %u Hz; switch %u ns", system_text, (unsigned) cpu_mhz, (unsigned) clock_hz,
            (unsigned) ((uint64_t) switch_cost_milli * 1000000u / clock_hz));
    if (proflog_clock_hook) add_hdr("H %s", proflog_clock_hook());   /* clock1: the clock at this open, measured */
    add_hdr("H memory: free after the ROM cache was taken %u KB (in 256 KB pieces, probed up to the need + 4 MB); the open needs %u KB more; ROM cache %u KB "
            "(asked %u); check %s", (unsigned) mem_free_kb, (unsigned) mem_need_kb, (unsigned) (romsrc_cache_bytes() >> 10),
            (unsigned) opt->rom_cache_kb, mem_ok < 0 ? "not run" : mem_ok ? "ok" : "failed");
    nds_jit_info_t ji;
    memset(&ji, 0, sizeof ji);
    int ji_ok = nds_jit_info(&ji) == 0;
    char fs[24];   /* (dec12-pace: automatic's floor, the most left out in a row; the I lines' n is then 0) */
    if (cfg.frameskip) snprintf(fs, sizeof fs, "1/%d", cfg.frameskip);
    else snprintf(fs, sizeof fs, "auto (max %d)", cfg.skip_max);
    add_hdr("H settings: layout %s swap %d, frameskip %s, hud %d, sound %d (%s) volume %d, cpu %s, 3d %s, "
            "flags %#x", layout_names[cfg.layout & 3], cfg.swap, fs,
            cfg.hud, cfg.sound, devices_sound_text(), cfg.volume, jit_on && ji_ok && ji.on ? "FAST (JIT)" : cfg.cpu_jit ? "exact (fast cpu wanted, not running)" : "exact",
            app_r3d_text(), (unsigned) opt->flags);
    add_hdr("H sound: %s", (opt->flags & NDS_OPT_AUDIO) ? "mixing" : (opt->flags & NDS_OPT_SPU_SILENT) ?
            "silent mode (nothing decoded or mixed; FE_API 7)" : "not mixed");   /* spu3 */
    /* geom2: the geometry skip; gskip/grepl in the interval lines are its 3D frames left unbuilt and its replays */
    if (geom_state == PROFLOG_GEOM_ON)
        add_hdr("H geometry skip: on (the 3D of frames not drawn is not built; %u KB at the first such frame)", (unsigned) geom_kb);
    else
        add_hdr("H geometry skip: off (%s)", geom_state == PROFLOG_GEOM_NO_HEAP ? "no room for its heap" :
                geom_state == PROFLOG_GEOM_NOT_ASKED ? "not asked" : "not in this core");
    if (proflog_header_hook) add_hdr("H %s", proflog_header_hook());   /* M7: ON-CHIP MEMORY (srammode.c) */
    if (prof_clock)
        add_hdr("H profiling: CPU includes non-audio tasks and individual GX writes during play. Speed test times them separately.");
    else   /* logger-off: tools/proflog.py reads this line (no bucket check for the run) */
        add_hdr("H profiling: buckets off (one clock read a frame; bucket and counter columns 0 except usbrd usbms gskip grepl; "
                "settings key proflog=1 or the speed test turns them on)");
    if (diag_on)
        add_hdr("H diagnostics: on (settings key proflog=1): D usb, pace, pres, pad, chg, held and clock lines after each I line");
    add_hdr("C   wall  frame0 frms drwn  top  bot  3d spd%% |  %6s %7s %7s %7s %7s %7s %7s %7s %7s %7s %7s %7s %7s %7s %7s %7s"
            " | swch tasks romrd rommis romkb ndzpg gxin usbrd usbms gskip grepl | n lay snd",
            prof_bucket_names[0], prof_bucket_names[1], prof_bucket_names[2], prof_bucket_names[3], prof_bucket_names[4],
            prof_bucket_names[5], prof_bucket_names[6], prof_bucket_names[7], prof_bucket_names[8], prof_bucket_names[9],
            prof_bucket_names[10], prof_bucket_names[11], prof_bucket_names[12], prof_bucket_names[13], prof_bucket_names[14],
            prof_bucket_names[15]);
    memset(tot_t, 0, sizeof tot_t);
    memset(tot_n, 0, sizeof tot_n);
    tot_wall = 0;
    tot_frames = tot_drawn = 0;
    slow_ms10 = slow_index = slow_f0 = slow_f1 = 0;
    iv_index = 0;
    iv_first = 0;
    in_game = 1;
    mem_ok = -1;
    frame_counted = 0;
    iv_last_frame = nds_core_frame_count() - 1u;
    input_frame = iv_last_frame;
    input_active = input_loaded = 0;
    iv_start();
    prof_switch(PB_CPU);   /* the core's run (nds_core_run) from here */
}

/* the interval so far as one I line (nothing when it has no frame: its time goes to the next one) */
static void iv_close(void)
{
    if (!iv_frames) return;
    uint32_t t[PB_COUNT], n[PC_COUNT];
    uint32_t now = take_now(t, n);
    uint64_t wall = (uint32_t) (now - iv_t0);
    noods_video_stats_t vs;
    noods_video_stats(&vs);
    uint32_t r3d = (vs.lines_3d - iv_3dlines0 + 191) / 192;
    char b[PB_COUNT * 12 + 8];
    int k = 0;
    for (int i = 0; i < PB_COUNT; i++) {
        uint32_t v = ms100_per_frame(t[i], iv_frames);
        k += snprintf(b + k, sizeof b - (size_t) k, " %4u.%02u", (unsigned) (v / 100), (unsigned) (v % 100));
        tot_t[i] += t[i];
    }
    for (int i = 0; i < PC_COUNT; i++) tot_n[i] += n[i];
    if (st_active)
        for (int i = 0; i < PB_COUNT; i++) {
            st_t[i] += t[i];
            st_ends[i] += take_ends[i];
        }
    uint32_t spd10 = speed10(iv_frames, wall);
    romsrc_drive_stats ds;
    romsrc_drive_stats_get(&ds);
    uint32_t usb_reads = ds.reads - iv_usb_reads0, usb_ms = (uint32_t) ((uint64_t) (ds.ticks - iv_usb_ticks0) * 1000u / TICK_HZ);
    iv_usb_mark();
    uint32_t gskip, grepl;
    iv_geom_mark(&gskip, &grepl);
    uint32_t iv_gskip = gskip - iv_gskip0, iv_grepl = grepl - iv_grepl0;
    iv_gskip0 = gskip;
    iv_grepl0 = grepl;
    add_line("I %6u %7u %4u %4u %4u %4u %3u %3u.%u |%s | %4u %5u %5u %6u %5u %5u %4u %5u %5u %5u %5u | %u %s %d", (unsigned) to_ms(wall),
             (unsigned) iv_first, (unsigned) iv_frames, (unsigned) iv_drawn, (unsigned) iv_top, (unsigned) iv_bottom,
             (unsigned) r3d, (unsigned) (spd10 / 10), (unsigned) (spd10 % 10), b, (unsigned) n[PC_SWITCHES], (unsigned) n[PC_TASKS],
             (unsigned) n[PC_ROM_READS], (unsigned) n[PC_ROM_MISS], (unsigned) n[PC_ROM_KB], (unsigned) n[PC_NDZ_PAGES],
             (unsigned) n[PC_GX_WORDS], (unsigned) usb_reads, (unsigned) usb_ms, (unsigned) iv_gskip, (unsigned) iv_grepl,
             (unsigned) iv_n, layout_names[iv_layout & 3], iv_sound);
    if (diag_on) dg_lines();
    snd_why_line();
    uint32_t ms10 = ms10_per_frame(wall, iv_frames);
    if (ms10 > slow_ms10 && iv_frames >= 2) {
        slow_ms10 = ms10;
        slow_index = iv_index;
        slow_f0 = iv_first;
        slow_f1 = iv_first + iv_frames - 1;
    }
    iv_index++;
    tot_wall += wall;
    tot_frames += iv_frames;
    tot_drawn += iv_drawn;
    iv_frames = iv_drawn = iv_top = iv_bottom = 0;
    iv_t0 = now;
    iv_3dlines0 = vs.lines_3d;
}

/* what the core runs now: a setting changed after the game opened (Sound, an adapter, a JIT that gave up) is not in
 * the H lines. At each way's start and end, so tools/calib/drift.py can tell a way that ran one way throughout */
static void st_settings(void)
{
    nds_jit_info_t ji;
    memset(&ji, 0, sizeof ji);
    int ji_ok = nds_jit_info(&ji) == 0;
    uint32_t f = app_core_flags();
    add_line("T settings: cpu %s, 3d %s, sound %s, clock %u MHz", ji_ok && ji.on ? "FAST (JIT)" : "exact", app_r3d_text(),
             (f & NDS_OPT_AUDIO) ? "mixing" : (f & NDS_OPT_SPU_SILENT) ? "silent mode" : "not mixed",
             clock_mode_register_mhz());
}

static void st_way_start(int w)
{
    st_way = w;
    st_frames = 0;
    memset(st_t, 0, sizeof st_t);
    memset(st_ends, 0, sizeof st_ends);
    st_t0 = iv_t0;
    add_line("T speed test way %d (%s): from frame %u", w + 1, st_names[w], (unsigned) (iv_last_frame + 1));
    st_settings();
}

static void st_way_end(void)
{
    uint32_t wall = (uint32_t) (iv_t0 - st_t0);
    char b[PB_COUNT * 12 + 8];
    int k = 0, top = 0;
    for (int i = 0; i < PB_COUNT; i++) {
        uint32_t v = ms100_per_frame(st_t[i], (uint32_t) st_frames);
        k += snprintf(b + k, sizeof b - (size_t) k, " %4u.%02u", (unsigned) (v / 100), (unsigned) (v % 100));
        if (st_t[i] > st_t[top]) top = i;
    }
    uint32_t ms = ms100_per_frame(wall, (uint32_t) st_frames);
    st_ms100[st_way] = ms;
    st_top[st_way] = top;
    add_line("T way %d: %d frames, %u ms, %u.%02u ms per game frame, largest %s |%s |", st_way + 1, st_frames,
             (unsigned) to_ms(wall), (unsigned) (ms / 100), (unsigned) (ms % 100), prof_bucket_names[top], b);
    k = 0;
    for (int i = 0; i < PB_COUNT; i++) k += snprintf(b + k, sizeof b - (size_t) k, " %u", (unsigned) st_ends[i]);
    add_line("T switch ends:%s", b);   /* (prof.h prof_ends, by bucket in the I lines' order) */
    st_settings();
}

/* logger-off: the speed test's buckets when the game runs without them: on (the clock, the core's tasks wrapped) at
 * its start, off again at its end (called after the interval it ended was closed: nothing of it is lost) */
int noods_prof_tasks(int on) __attribute__((weak));   /* (devices.h: the unit suites' fake core has none) */
static void st_buckets(int on)
{
    if (on && !prof_clock && log_clock) {
        prof_start(log_clock, clock_hz, in_menu ? PB_MENU : PB_CPU);   /* (a game's frame runs in cpu) */
        buckets_test = 1;
        if (noods_prof_tasks) noods_prof_tasks(1);
    } else if (!on && buckets_test) {
        buckets_test = 0;
        if (noods_prof_tasks) noods_prof_tasks(0);
        if (!buckets_wanted) prof_start(NULL, 0, PB_MENU);
    }
}

static void st_stop(const char *why)
{
    if (!st_armed && !st_active) return;
    if (why) add_line("T speed test stopped: %s", why);
    st_armed = st_active = 0;
    prof_set_detail(0);
    st_buckets(0);
    nds_core_set_shown(st_mask);
}

void proflog_speedtest_start(uint32_t shown_mask)
{
    if (!in_game) return;
    st_buckets(1);
    prof_set_detail(1);
    st_mask = shown_mask;
    st_armed = 1;
    st_active = 0;
    st_text_ready = 0;
    add_line("T speed test: %d game frames in each of 3 ways, unpaced", PROFLOG_ST_FRAMES);
}

int proflog_speedtest_unpaced(void) { return st_armed || st_active; }

/* the way and place of the frame k frames after the next one (way 3: after the test) */
static void st_pos(int k, int *w, int *p)
{
    *w = st_armed ? 0 : st_way;
    *p = (st_armed ? 0 : st_frames + 1) + k;
    while (*p >= PROFLOG_ST_FRAMES && *w < 3) { (*w)++; *p -= PROFLOG_ST_FRAMES; }
}
static int st_draws(int w, int p) { return w == 0 ? 1 : w == 1 ? p % 6 == 0 : 0; }

int proflog_speedtest_render(int render)
{
    if (!st_armed && !st_active) return render;
    int w, p;
    st_pos(0, &w, &p);
    if (w >= 3) return render;
    nds_core_set_shown(w == 0 ? NDS_SHOW_BOTH : st_mask);
    return st_draws(w, p);
}

uint32_t proflog_speedtest_ahead(uint32_t mask)
{
    if (!st_armed && !st_active) return mask;
    for (int k = 0; k < 8; k++) {
        int w, p;
        st_pos(k + 1, &w, &p);
        if (w < 3) mask = (mask & ~(1u << k)) | (uint32_t) st_draws(w, p) << k;
    }
    return mask;
}

const char *proflog_speedtest_result(void)
{
    if (!st_text_ready) return NULL;
    st_text_ready = 0;
    return st_text;
}

void proflog_frame(const nds_frame_t *f, int drawn, int n, int layout, int sound_playing, int last)
{
    input_active = 0;
    if (!clock_hz || !in_game) return;

    if (frame_counted) {
        frame_counted = 0;
        if (last) { prof_switch(PB_MENU); st_stop("the game ended"); }
        else if (st_armed) {   /* the menu that started the test closed in this frame: its frames follow */
            st_armed = 0;
            st_active = 1;
            st_way_start(0);
        }
        return;
    }
    uint32_t now = log_clock();   /* logger-off: the frame's one clock read (the interval's end, part B's frame time) */
    if (diag_on) dg_frame(now);
    if (!iv_frames) iv_first = f->frame_no;
    iv_frames++;
    iv_drawn += drawn != 0;
    iv_top += f->fb[0] != NULL || f->rgb565[0] != NULL;
    iv_bottom += f->fb[1] != NULL || f->rgb565[1] != NULL;
    iv_last_frame = f->frame_no;
    iv_n = n;
    iv_layout = layout;
    iv_sound = sound_playing;
    if (last) {
        prof_switch(PB_MENU);
        iv_close();
        st_stop("the game ended");
        return;
    }
    if (st_active && ++st_frames >= PROFLOG_ST_FRAMES) {
        iv_close();
        st_way_end();
        if (st_way < 2) st_way_start(st_way + 1);
        else {
            st_stop(NULL);
            uint32_t m10[3];
            for (int i = 0; i < 3; i++) m10[i] = (st_ms100[i] + 5) / 10;
            snprintf(st_text, sizeof st_text, "ALL DRAWN, BOTH SCREENS: %u.%u MS A GAME FRAME (MOST: %s). 1 IN 6 DRAWN: %u.%u MS (%s). "
                     "NOTHING DRAWN: %u.%u MS (%s). IN THE LOG.", (unsigned) (m10[0] / 10), (unsigned) (m10[0] % 10),
                     prof_bucket_names[st_top[0]], (unsigned) (m10[1] / 10), (unsigned) (m10[1] % 10),
                     prof_bucket_names[st_top[1]], (unsigned) (m10[2] / 10), (unsigned) (m10[2] % 10),
                     prof_bucket_names[st_top[2]]);
            for (char *c = st_text; *c; c++) if (*c >= 'a' && *c <= 'z') *c = (char) (*c - 32);
            add_line("T result: %s", st_text);
            st_text_ready = 1;
        }
        return;
    }
    /* The next frame may be from another part of the game. Keep this load's time with the triggering frame. */
    if (input_loaded || (uint32_t) (now - iv_t0) >= (uint64_t) clock_hz * PROFLOG_INTERVAL / 1000u) iv_close();
}

static uint32_t menu_t0;
int proflog_menu_open(void)
{
    if (!clock_hz) return 0;
    in_menu = 1;
    int old = prof_switch(PB_MENU);
    if (in_game) {
        /* the menu opens inside a frame's fe_vblank, after the core ran it: that frame belongs here */
        iv_last_frame = input_frame;
        if (!iv_frames) iv_first = iv_last_frame;
        iv_frames++;
        frame_counted = 1;
        iv_close();
    }
    st_stop("a menu opened");   /* (logger-off: after the close: the interval keeps the test's buckets) */
    menu_t0 = take_now(NULL, NULL);
    proflog_flush("menu");
    return old;
}

void proflog_menu_close(int old)
{
    if (!clock_hz) return;
    in_menu = 0;
    uint32_t now = take_now(NULL, NULL);
    if (in_game) add_line("M menu %u ms after frame %u", (unsigned) to_ms((uint32_t) (now - menu_t0)), (unsigned) iv_last_frame);
    iv_t0 = now;
    if (in_game) {
        noods_video_stats_t vs;
        noods_video_stats(&vs);
        iv_3dlines0 = vs.lines_3d;
        dg_have = 0;   /* part B: the menu's time is no frame's; its presents and USB time are not the game's */
        if (diag_on) dg_mark();
    }
    prof_switch(old);
}

void proflog_game_close(uint32_t frames)
{
    if (!clock_hz || !in_game) return;
    prof_switch(PB_MENU);   /* outside the game loop from here */
    iv_close();
    st_stop("the game ended");
    in_game = 0;
    if (tot_frames) {
        uint32_t spd10 = speed10(tot_frames, tot_wall);
        uint32_t ms10 = ms10_per_frame(tot_wall, tot_frames);
        add_line("S total: %u game frames (to frame %u), %u drawn, %u ms in the game, %u.%u ms per game frame, speed %u.%u%%",
                 (unsigned) tot_frames, (unsigned) frames, (unsigned) tot_drawn, (unsigned) to_ms(tot_wall),
                 (unsigned) (ms10 / 10), (unsigned) (ms10 % 10), (unsigned) (spd10 / 10), (unsigned) (spd10 % 10));
        char b[PB_COUNT * 18];
        int k = 0;
        for (int i = 0; i < PB_COUNT; i++) {
            uint32_t v = ms100_per_frame(tot_t[i], tot_frames);
            k += snprintf(b + k, sizeof b - (size_t) k, " %s %u.%02u", prof_bucket_names[i], (unsigned) (v / 100), (unsigned) (v % 100));
        }
        add_line("S ms per game frame:%s", b);
        int top[3] = { -1, -1, -1 };
        for (int j = 0; j < 3; j++)
            for (int i = 0; i < PB_COUNT; i++) {
                if (i == top[0] || i == top[1]) continue;
                if (top[j] < 0 || tot_t[i] > tot_t[top[j]]) top[j] = i;
            }
        uint32_t s[3];
        for (int j = 0; j < 3; j++) s[j] = tot_wall ? tenths(tot_t[top[j]] * 100u, tot_wall) : 0;
        add_line("S largest: %s %u.%u%%, %s %u.%u%%, %s %u.%u%%", prof_bucket_names[top[0]], (unsigned) (s[0] / 10), (unsigned) (s[0] % 10),
                 prof_bucket_names[top[1]], (unsigned) (s[1] / 10), (unsigned) (s[1] % 10), prof_bucket_names[top[2]],
                 (unsigned) (s[2] / 10), (unsigned) (s[2] % 10));
        add_line("S slowest interval: #%u, frames %u-%u, %u.%u ms per game frame", (unsigned) slow_index, (unsigned) slow_f0,
                 (unsigned) slow_f1, (unsigned) (slow_ms10 / 10), (unsigned) (slow_ms10 % 10));
        add_line("S counters: tasks %u, rom reads %u, rom misses %u (%u KB), ndz pages %u, gxfifo inputs %u",
                 (unsigned) tot_n[PC_TASKS], (unsigned) tot_n[PC_ROM_READS], (unsigned) tot_n[PC_ROM_MISS],
                 (unsigned) tot_n[PC_ROM_KB], (unsigned) tot_n[PC_NDZ_PAGES], (unsigned) tot_n[PC_GX_WORDS]);
    } else add_line("S total: no game frame measured");
    nds_jit_info_t ji;
    memset(&ji, 0, sizeof ji);
    int ji_ok = nds_jit_info(&ji) == 0;
    const char *fatal = nds_jit_fatal_text();
    /* item 6: the high-water is the ARM shim's (arm-qemu; 0 on the calculator and the PC): there, the heap still free
     * with the game open (the margin the memory check left) */
    char hw[64];
    if (noods_heap_highwater()) snprintf(hw, sizeof hw, "heap high-water %u KB", (unsigned) (noods_heap_highwater() >> 10));
    else snprintf(hw, sizeof hw, "free heap with the game open %u KB", (unsigned) free_heap_kb(65536));
    add_line("S state: 3d %s; jit %s%s%s; %s; sound %d (%s)", app_r3d_text(),
             ji_ok && ji.on ? "on" : "off", fatal && fatal[0] ? ", fatal: " : "", fatal && fatal[0] ? fatal : "",
             hw, cfg.sound, devices_sound_text());
    proflog_flush("close");
}

void proflog_quit(void)
{
    if (!clock_hz) return;
    proflog_flush("quit");
}

/* ---------------------------------------------------------------- the file ---- */

#define CHUNK 4096
#define RUN_MARK "\n==== nds4nspire run"
#define KEEP_MAX ((long) PROFLOG_CAP - (long) ((PROFLOG_LINES + HDR_MAX + 4) * PROFLOG_LINE_LEN))

/* the first run delimiter at or after 'from' (the offset of its "===="), -1 none */
static long find_run(FILE *f, long from)
{
    static char b[CHUNK + 32];
    const size_t ml = sizeof RUN_MARK - 1;
    long base = from > 0 ? from - 1 : 0;   /* the newline before it */
    if (fseek(f, base, SEEK_SET)) return -1;
    size_t have = 0;
    for (;;) {
        size_t got = fread(b + have, 1, CHUNK, f);
        if (!got) return -1;
        have += got;
        for (size_t i = 0; i + ml <= have; i++)
            if (!memcmp(b + i, RUN_MARK, ml)) return base + (long) i + 1;
        size_t keep = have < ml ? have : ml - 1;
        memmove(b, b + have - keep, keep);
        base += (long) (have - keep);
        have = keep;
    }
}

static int copy_part(FILE *from, long off, long len, FILE *to)
{
    static char b[CHUNK];
    if (len <= 0) return 0;
    if (fseek(from, off, SEEK_SET)) return -1;
    while (len > 0) {
        size_t k = len > CHUNK ? CHUNK : (size_t) len;
        if (fread(b, 1, k, from) != k || fwrite(b, 1, k, to) != k) return -1;
        len -= (long) k;
    }
    return 0;
}

int proflog_flush(const char *why)
{
    if (!clock_hz || (n_made == n_flushed_mark && !pending)) return 0;
    if (!dev_quiet_for_writes()) {   /* held for the next safe point (dev_log.c's rule) */
        pending = 1;
        platform_log("proflog: held (%s: %s)", why, dev_quiet_why() ? dev_quiet_why() : "busy");
        return 0;
    }
    char path[600], tmp[620];
    snprintf(path, sizeof path, "%s/%s", platform_files_dir(), PROFLOG_FILE);
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    dev_quiet_note_write();
    FILE *old = fopen(path, "rb"), *out = fopen(tmp, "wb");
    if (!out) { if (old) fclose(old); return -1; }
    int bad = 0;
    long off = 0, len = 0;
    if (old) {
        if (keep_len < 0) {   /* the first write of this run: the older runs, the oldest dropped to fit */
            long size = fseek(old, 0, SEEK_END) ? 0 : ftell(old);
            off = size > KEEP_MAX ? find_run(old, size - KEEP_MAX) : 0;
            if (off < 0) off = size;
            len = size - off;
        } else len = keep_len;
        bad = copy_part(old, off, len, out);
        fclose(old);
    }
    /* this run: its line, the open game's header when the ring dropped it, the ring */
    unsigned first = n_made > PROFLOG_LINES ? n_made - PROFLOG_LINES : 0;
    if (run_line && run_line - 1 < first) fprintf(out, "%s\n", run_text);
    if (first) fprintf(out, "! %u older lines of this run dropped from the ring\n", first);
    if (n_hdr && hdr_first < first)
        for (unsigned i = 0; i < n_hdr; i++) fprintf(out, "%s\n", hdr[i]);
    for (unsigned k = first; k < n_made; k++) fprintf(out, "%s\n", ring[k % PROFLOG_LINES]);
    if (fclose(out)) bad = 1;
    if (bad || platform_replace_file(tmp, path)) { remove(tmp); return -1; }
    if (keep_len < 0) keep_len = len;
    n_flushed_mark = n_made;
    pending = 0;
    platform_log("proflog: written at the %s, %u lines of this run", why, n_made);
    return 1;
}

void proflog_reset(void)
{
    n_made = n_flushed_mark = n_hdr = hdr_first = run_line = 0;
    keep_len = -1;
    pending = in_game = st_armed = st_active = 0;
    clock_hz = 0;
    log_clock = NULL;
    buckets_wanted = buckets_test = diag_on = in_menu = 0;
    prof_start(NULL, 0, PB_MENU);
}


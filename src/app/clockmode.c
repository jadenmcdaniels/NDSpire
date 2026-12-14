/* CPU SPEED: the setting, gpSP r19's calls at gpSP's places, the marker's write rules and the status lines
 * (clockmode.h). The clock switch, the marker protocol and its checks are gpSP's nspire_clock.c, unchanged
 * (src/app/dev); this file is nds4nspire's: what gpSP's nspire_host_main.c / nspire_config.c / gui.c do around it.
 * The settings-write rules are srammode.c's (direct at the start, before USB; later the USB-quiet wait, an optional
 * write skipped when the USB tree stays busy, a must write going ahead after the wait). */
#include "nspire_clock_compat.h"
#include "nspire_clock.h"
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#ifndef _TINSPIRE
#include <unistd.h>
#endif
#include "clockmode.h"
#include "app.h"
#include "config.h"
#include "platform.h"
#include "proflog.h"
#include "dev_quiet.h"
#include "usbdev.h"
#include "nspire_usbport.h"

void app_osd(const char *text);   /* app.c: the HUD's place in a game, the band in a menu */
int app_settings_now(void);       /* app.c: the settings written now (the USB-quiet wait, then written) */
/* the port observer (SOUND=1 builds only; gpSP's nspire_usbport.c): what is on the USB port */
enum port_state nspire_usbport_state(void) __attribute__((weak));
uint32_t nspire_usbport_bits(void) __attribute__((weak));
/* the controller read live (nspire_os.c; the PC's dev_host.c): > 0 something is plugged (S2-1) */
int nspire_usb_plugged(void) __attribute__((weak));

/* gpSP's globals (nspire_frontend.h, nspire_config.c, nspire_host_main.c), under nspire_clock_compat.h's names */
u32 nspire_cpu_speed;           /* the setting: an index of gpSP's multipliers[] (0 normal, 1-4: 408-444 MHz) */
char gamepak_filename[512];     /* the game the marker names */

static int booting;             /* in clock_mode_boot: no USB yet, files written directly */
static int quiet_skipped, write_failed, close_failed, writing, writing_w, told_timer;
static const char *refuse_why;      /* no raise for the rest of the run (the watch disagreed, the OS left raised) */
static const char *usb_said;        /* the USB reason last told (said once per reason) */
static int marker_found_boot;
static unsigned raised_writes;      /* writes made while raised (the rule says none: dev_quiet_note_write's hook) */
static int early_from, early_ok;    /* S2-3: the program's start found x<early_from> and put it back (early_ok) */
#ifndef NSPIRE_CLOCK_FAKE_HW
static u16 *screen_kept;   /* os_screen while a failed close blocks the switch */
#endif
static const char *notice_title, *notice_text;
static char last_message[96];

static int quiet_try_default(void) { return dev_quiet_wait_skip(QW_SETTINGS); }
int (*clock_mode_quiet_try)(void) = quiet_try_default;
int clock_mode_fail_write;

static unsigned speed_mhz(int i) { return i > 0 && i < CLOCK_SPEEDS ? (unsigned) (33 + i) * 12 : 0; }   /* gpSP's table */

/* ---- what nspire_clock.c calls (nspire_clock_compat.h) ---- */
void nspire_osd_message(const char *format, ...)
{
    va_list ap;
    va_start(ap, format);
    vsnprintf(last_message, sizeof last_message, format, ap);
    va_end(ap);
    platform_log("clock: message: %s", last_message);
    app_osd(last_message);
}

static void say(const char *t)   /* our own toasts, as gpSP's */
{
    snprintf(last_message, sizeof last_message, "%s", t);
    platform_log("clock: message: %s", t);
    app_osd(t);
}

void nspire_save_file(char *out, size_t size, const char *name) { snprintf(out, size, "%s/%s", platform_files_dir(), name); }

int nspire_save_folder_had(const char *name)
{
    char p[600];
    nspire_save_file(p, sizeof p, name);
    FILE *f = fopen(p, "r");
    if (!f) return 0;
    fclose(f);
    return 1;
}

/* The marker's write (gpSP: fopen "w", then its two lines, fclose, then the switch; "a" adds why it stayed). In the
 * start, direct; later after the USB-quiet wait, and nothing when the tree stays busy (gpSP's "no marker, no raised
 * speed" then keeps the clock normal). */
FILE *nspire_clock_fopen(const char *path, const char *mode)
{
    if (mode[0] == 'r') return fopen(path, mode);
    if (clock_mode_fail_write == 1) {
        write_failed = 1;
        platform_log("clock: the marker could not be opened (test)");
        return NULL;
    }
    if (!booting && !clock_mode_quiet_try()) {
        quiet_skipped = 1;
        platform_log("clock: the USB tree stayed busy: the marker not written");
        return NULL;
    }
    if (mode[0] == 'a') {
        /* review of clock1, 2: no write while raised; gpSP appends why only when the lowering failed (still raised):
         * the marker is there already, its reason line is left out (logged) */
        nspire_clock_state st;
        nspire_clock_get(&st);
        if (st.raised) {
            platform_log("clock: still raised: the marker's reason line not written (no write while raised)");
            return NULL;
        }
    }
    if (!booting) { dev_quiet_note_write(); writing = 1; }
    writing_w = mode[0] == 'w';
    FILE *f = fopen(path, mode);
    if (!f) {
        write_failed = 1;
        if (writing) { dev_quiet_done(QW_SETTINGS); writing = 0; }
    }
    platform_log("clock: the marker %s (%s)", f ? "opened" : "could not be opened", mode);
    return f;
}

int nspire_clock_fclose(FILE *f)
{
    int r = fclose(f);
    if (clock_mode_fail_write == 2) r = EOF;
    if (writing) { dev_quiet_done(QW_SETTINGS); writing = 0; }
    int was_w = writing_w;
    writing_w = 0;
    if (r && was_w) {
        /* (review 2 of clock1, 9: only the "w" before a raise; a failed "r" or "a" close changes nothing) */
        /* review of clock1, 2: the marker may not be on flash, and gpSP raises right after this close: the switch is
         * made to refuse (os_screen out of the on-chip range: gpSP's own check "LCD reads normal memory"), so gpSP's
         * "not raised" path puts it back, keeps the speed from being tried again and removes the marker */
        close_failed = 1;
        platform_log("clock: the marker's close failed: the switch refuses this time");
#ifdef NSPIRE_CLOCK_FAKE_HW
        nspire_clock_fake.lcd_refused = 1;
#else
        if (os_screen) screen_kept = os_screen;
        os_screen = NULL;
#endif
    }
    return r;
}

/* a must write (srammode.c's rule): a marker left behind would turn the setting to normal at the next start */
int nspire_clock_remove(const char *path)
{
    if (!booting) { dev_quiet_wait(QW_SETTINGS); dev_quiet_note_write(); }
    int r = remove(path);
    if (!booting) dev_quiet_done(QW_SETTINGS);
    platform_log("clock: the marker removed");
    return r;
}

/* ---- the rules ---- */
/* review 2 of clock1, 1: no raise while anything is on the USB port (a USB host controller reading normal memory while
 * the switch puts it to sleep: never tried by anyone; gpSP's switch checks only the LCD). NULL when nothing is. */
int clock_mode_test_usb;
int clock_mode_writes_abort = 1;
static const char *usb_why(void)
{
    nspire_clock_state s;
    nspire_clock_get(&s);
    if (clock_mode_test_usb) return "USB IN";
    if (((s.control >> 24) & 0x3F) == 24 && !s.raised) return "USB CABLE";
    /* review-clock1 S2-1: the port read live, as the sound driver reads it every frame (usbsound.c service_wanted)
     * before it asks the OS for time; the observer below samples only every 8th poll */
    if (nspire_usb_plugged && nspire_usb_plugged() > 0) return "USB IN";
    if (nspire_usbport_state) {
        enum port_state p = nspire_usbport_state();
        /* (UNKNOWN with no bits: the controller powered down, nothing to read: fe/usbfix) */
        if (p == PORT_DEVICE_END || p == PORT_HOST_END || (p == PORT_UNKNOWN && nspire_usbport_bits && nspire_usbport_bits()))
            return "USB IN";
    }
    int snd = devices_sound_state(), drv = devices_drive_state();
    if (snd != DEV_SOUND_OFF && snd != DEV_SOUND_NONE) return "USB SOUND IN";
    if (drv != DEV_DRIVE_OFF && drv != DEV_DRIVE_NONE) return "USB DRIVE IN";
    return NULL;
}
const char *clock_mode_usb_in(void) { return usb_why(); }

/* review 2 of clock1, 2: no file write of ours while raised: every writer calls dev_quiet_note_write first
 * (dev_quiet.h); this is its hook. On the PC (gpSP's fake) a write while raised is a bug of ours: logged and aborted.
 * On the calculator the safety net: the OS's speed back before the write, logged. */
static void write_check(void)
{
    nspire_clock_state s;
    nspire_clock_get(&s);
    if (!s.raised) return;
    if (s.lower_failed) {   /* (gpSP's four tries could not put it back: the writes go ahead; the quit says to reset) */
        platform_log("clock: a write while raised: the speed could not be put back");
        return;
    }
    raised_writes++;
    platform_log("clock: WRITE WHILE RAISED (%u)", raised_writes);
#ifdef NSPIRE_CLOCK_FAKE_HW
    if (clock_mode_writes_abort) {   /* (fe_units counts instead) */
        fflush(NULL);
        abort();
    }
#endif
    nspire_clock_normal();
}
unsigned clock_mode_raised_writes(void) { return raised_writes; }

/* review 2 of clock1, 5: the OS changed the multiplier itself (a cable plugged or pulled, in its own time): the speed
 * is the OS's now; counted as not raised without a switch, so the lowering never puts back what the OS had before */
static void os_took_over(void)
{
    if (nspire_clock_os_took_over()) {
        platform_log("clock: the OS changed the clock itself: not raised any more, nothing switched");
        say("CPU speed: the calculator changed it itself");
    }
}

/* ---- the status ---- */
int clock_mode_cable(void)
{
    nspire_clock_state s;
    nspire_clock_get(&s);
    return !s.raised && ((s.control >> 24) & 0x3F) == 24;
}

const char *clock_mode_hud(void)
{
    static char t[24];
    nspire_clock_state s;
    nspire_clock_get(&s);
    unsigned m = (s.control >> 24) & 0x3F;
    if (!m) return NULL;   /* (not a CX II's register) */
    if (s.raised) snprintf(t, sizeof t, "%u MHZ", (unsigned) (s.mhz ? s.mhz : m * 12));
    else if (m == 24) snprintf(t, sizeof t, "USB CABLE: 288 MHZ");
    else if (m == 33) return NULL;
    else snprintf(t, sizeof t, "%u MHZ", m * 12);
    return t;
}

const char *clock_mode_value(void)
{
    static const char *const names[CLOCK_SPEEDS] = { "Normal", "408 MHz", "420 MHz", "432 MHz" };
    return names[cfg.cpu_speed >= 0 && cfg.cpu_speed < CLOCK_SPEEDS ? cfg.cpu_speed : 0];
}

void clock_mode_help_line(char *out, size_t n)
{
    nspire_clock_state s;
    nspire_clock_get(&s);
    int m = cfg.cpu_speed ? 33 + cfg.cpu_speed : 0;
    const char *usb = usb_why();
    if (clock_mode_cable()) snprintf(out, n, "USB CABLE: 288 MHZ. UNPLUG IT TO TIME GAMES.");
    else if (m && usb) snprintf(out, n, "USB IN: CPU SPEED STAYS NORMAL.");
    else if (refuse_why) snprintf(out, n, "%s", refuse_why);
    else if (s.lower_failed) snprintf(out, n, "NOT PUT BACK: THE NEXT START SETS NORMAL.");
    else if (m && s.failed == m) snprintf(out, n, "NOT RAISED: THE CLOCK DID NOT GET THERE.");
    else if (!m && !strcmp(cfg.cpu_seen, "ESC")) snprintf(out, n, "SET TO NORMAL: ESC WAS HELD AT THE START.");
    else if (!m && !strcmp(cfg.cpu_seen, "RAISED")) snprintf(out, n, "BACK TO NORMAL: A RAISED SPEED FROZE IT.");
    else if (!m && cfg.cpu_seen[0]) snprintf(out, n, "BACK TO NORMAL: %s MHZ FROZE IT LAST TIME.", cfg.cpu_seen);
    else if (m) snprintf(out, n, "%u MHZ IN GAMES. FREEZE: NORMAL NEXT START.", speed_mhz(cfg.cpu_speed));
    else snprintf(out, n, "NORMAL. TOO FAST FREEZES IT; IT THEN RESETS.");
}

void clock_mode_about_line(char *out, size_t n)
{
    nspire_clock_state s;
    nspire_clock_get(&s);
    int m = cfg.cpu_speed ? 33 + cfg.cpu_speed : 0;
    if (s.lower_failed) snprintf(out, n, "NOT PUT BACK");
    else if (m && refuse_why) snprintf(out, n, "%u: NOT ALLOWED NOW", speed_mhz(cfg.cpu_speed));
    else if (m && s.failed == m) snprintf(out, n, "%u: NOT REACHED", speed_mhz(cfg.cpu_speed));
    else if (m) snprintf(out, n, "%u MHZ IN GAMES", speed_mhz(cfg.cpu_speed));
    else if (!strcmp(cfg.cpu_seen, "ESC")) snprintf(out, n, "NORMAL: ESC HELD");
    else if (!strcmp(cfg.cpu_seen, "RAISED")) snprintf(out, n, "NORMAL: A RAISED ONE FROZE");
    else if (cfg.cpu_seen[0]) snprintf(out, n, "NORMAL: %s FROZE", cfg.cpu_seen);
    else snprintf(out, n, "NORMAL");
}

/* the passive watch (review 2 of clock1, 3): while raised, the 32768 Hz ticks (the 12 MHz count) against the real-time
 * clock's seconds (its own 32 kHz crystal, running with the calculator off: independent of the PLL), from one second's
 * change to one CLOCK_WATCH_S or more later; each change is seen at a frame's end, so a window carries up to two frames'
 * error (at 4% speed ~0.4 s each: 1.3% over 60 s). Off by more than 4%: the count follows the PLL after all, so nothing
 * gpSP measured holds: the clock put back (from what the real-time clock measures), no raise for the run. */
#define CLOCK_WATCH_S 60
static int w_state;
static u32 w_rtc_last, w_rtc0, w_ticks0, w_rate, w_windows;
static void force_lower(const char *why_band, const char *why_toast)
{
    nspire_clock_state s;
    nspire_clock_get(&s);
    int reg = (int) ((s.control >> 24) & 0x3F);
    int ok = nspire_clock_force_lower(reg);
    platform_log("clock: forced lowering from x%d: %s", reg, ok ? "done" : "FAILED");
    if (!ok) {
        refuse_why = "RESET THE CALCULATOR FIRST.";
        say("CPU speed not put back: reset the calculator");
        return;
    }
    refuse_why = why_band;
    say(why_toast);
}
static void watch(void)
{
    nspire_clock_state s;
    nspire_clock_get(&s);
    if (!s.raised) { w_state = 0; return; }
    u32 r = nspire_clock_rtc_seconds(), t = platform_ticks();
    if (!w_state) { w_state = 1; w_rtc_last = r; return; }
    if (r == w_rtc_last) return;
    w_rtc_last = r;
    if (w_state == 1) { w_state = 2; w_rtc0 = r; w_ticks0 = t; return; }
    if (r - w_rtc0 < CLOCK_WATCH_S) return;
    w_rate = (t - w_ticks0) / (r - w_rtc0);
    w_windows++;
    platform_log("clock: watch: %u ticks a second over %u s of the real-time clock", (unsigned) w_rate, (unsigned) (r - w_rtc0));
    w_rtc0 = r;
    w_ticks0 = t;
    if (w_rate > TICK_HZ + TICK_HZ / 25 || w_rate < TICK_HZ - TICK_HZ / 25)
        force_lower("CLOCK CHECK DISAGREED: NORMAL THIS RUN.", "CPU speed normal: the clock check disagreed");
}

static unsigned switch_seen;
void clock_mode_frame(void)
{
    nspire_clock_state s;
    nspire_clock_get(&s);
    if (!s.raised) return;
    const char *usb = usb_why();
    if (usb) {
        /* review 2 of clock1, 1: something arrived on the port in a raised game: the OS's speed now, at the frame's
         * end, before the OS gets its time for it (devices_os_time comes after this) */
        clock_mode_normal();
        usb_said = usb;
        say("USB in: CPU speed normal");
        return;
    }
    watch();
}

/* review 2 of clock1, 10: a switch keeps the CPU ~0.1 s: the pacer starts over after one (app.c, every frame) */
int clock_mode_switched(void)
{
    u32 rate, n;
    nspire_clock_timer_info(&rate, &n);
    if (n == switch_seen) return 0;
    switch_seen = n;
    return 1;
}

const char *clock_mode_log_line(void)
{
    static char t[900];
    char r[300];
    u32 rate, n;
    nspire_clock_report(r, sizeof r);
    nspire_clock_timer_info(&rate, &n);
    nspire_clock_state s;
    nspire_clock_get(&s);
    snprintf(t, sizeof t, "cpu speed: %s, %s, measured %u MHz; %s; timer %u/s, "
             "watch %u/s (%u windows)%s%s", clock_mode_value(), s.raised ? "raised" : "not raised", (unsigned) s.mhz,
             r, (unsigned) rate, (unsigned) w_rate,
             (unsigned) w_windows, clock_mode_cable() ? "; USB CABLE: 288 MHZ" : "", refuse_why ? "; no raise this run" : "");
    return t;
}

const char *clock_mode_last_message(void) { return last_message; }

/* logger-off part B: the clock register's MHz (multiplier x 12 on the CX II; the PC: the fake's register), 0 if none */
unsigned clock_mode_register_mhz(void)
{
    nspire_clock_state s;
    nspire_clock_get(&s);
    return s.control ? (unsigned) ((s.control >> 24) & 0x3F) * 12u : 0;
}

static void log_state(const char *when)
{
    char r[300];
    nspire_clock_report(r, sizeof r);
    nspire_clock_state s;
    nspire_clock_get(&s);
    platform_log("clock: %s: setting %d, raised %d, measured %u MHz, marker %d (x%d); %s", when, cfg.cpu_speed, s.raised,
                 (unsigned) s.mhz, s.marker, s.marker_multiplier, r);
}

/* ---- the calls ---- */
/* the exit's put-back for any way out that misses clock_mode_quit (an exit() elsewhere): normal, no file call */
static void at_exit(void)
{
    nspire_clock_state s;
    nspire_clock_get(&s);
    if (!s.raised) return;
    os_took_over();
    nspire_clock_normal();   /* (writes nothing) */
    log_state("at exit");
}

void clock_mode_boot(int esc_held)
{
    int changed = 0;
    booting = 1;
    notice_title = notice_text = NULL;
    told_timer = 0;
    usb_said = refuse_why = NULL;
    dev_quiet_write_hook = write_check;
    proflog_clock_hook = clock_mode_log_line;
    if (cfg.cpu_speed < 0 || cfg.cpu_speed >= CLOCK_SPEEDS) cfg.cpu_speed = 0;
    nspire_cpu_speed = (u32) cfg.cpu_speed;
    platform_log("clock: at the start: setting %d seen \"%s\" esc %d", cfg.cpu_speed, cfg.cpu_seen, esc_held);
    /* which speed froze (the marker's first line, gpSP's "%d\n%s\n"), for the tile's band */
    int froze = 0, had = nspire_save_folder_had(CLOCK_MARKER_FILE);
    marker_found_boot = had;
    if (had) {
        char p[600], line[32] = "";
        nspire_save_file(p, sizeof p, CLOCK_MARKER_FILE);
        FILE *f = fopen(p, "r");
        if (f) {
            if (fgets(line, sizeof line, f)) froze = atoi(line);
            fclose(f);
        }
        if (froze >= 34 && froze <= 42) snprintf(cfg.cpu_seen, sizeof cfg.cpu_seen, "%u", (unsigned) froze * 12);
        else snprintf(cfg.cpu_seen, sizeof cfg.cpu_seen, "RAISED");   /* (a marker without its number) */
        cfg.cpu_speed = 0;
        changed = 1;
    }
    if (esc_held && cfg.cpu_speed) {
        cfg.cpu_speed = 0;
        snprintf(cfg.cpu_seen, sizeof cfg.cpu_seen, "ESC");
        changed = 1;
        notice_title = "CPU speed set to normal: ESC was held.";
        notice_text = NULL;
    }
    /* normal saved first (review of clock1, 6: gpSP's check removes the marker before its R3 save; a save that failed
     * would leave the next start raising again with no marker); then gpSP's start (nspire_host_main.c:1631-1635):
     * the marker read and removed, the next game's toast. If the save failed the marker stays: normal for this start
     * (nspire_cpu_speed below), and the next start finds it again. */
    int saved = !changed || config_save();
    if (!saved) {
        if (!notice_title) notice_title = "CPU speed set to normal";
        notice_text = "The settings could not be written: normal for this start only.";
        platform_log("clock: the change to normal could not be written");
    }
    if (had && saved && nspire_clock_check_crash())
        platform_log("clock: the marker was there (x%d, %s): the speed back to normal", froze, nspire_clock_crashed_rom);
    nspire_cpu_speed = (u32) cfg.cpu_speed;
    /* review 2 of clock1, 4: the OS left raised (a crash box, a quit that could not put it back, no reset since):
     * the OS's own values are x24 (a cable) and x33; anything above is ours: put back with the same switch, or no
     * raise this run and the start says to reset */
    if (early_from) {
        /* S2-3: put back before anything of ours was written (tns_main.c); told here */
        platform_log("clock: the program's start found x%d (%u MHz): %s", early_from, (unsigned) early_from * 12,
                     early_ok ? "put back to x33 before any file was written" : "NOT put back");
        early_from = 0;
    }
    nspire_clock_state s;
    nspire_clock_get(&s);
    int m = (int) ((s.control >> 24) & 0x3F);
    if (m > 33) {
        int ok = nspire_clock_force_lower(m);
        platform_log("clock: the start found x%d (%u MHz): %s", m, (unsigned) m * 12, ok ? "put back to x33" : "NOT put back");
        if (!ok) {
            refuse_why = "RESET THE CALCULATOR FIRST.";
            notice_title = "The CPU runs faster than normal";
            notice_text = "A run before this one left it raised and it could not be put back. Reset the calculator "
                          "before playing.";
        }
    }
    log_state("start");
    booting = 0;
}

int clock_mode_marker_found(void) { return marker_found_boot; }

void clock_mode_early(unsigned short *os_lcd)
{
    nspire_clock_state s;
    nspire_clock_get(&s);
    int m = (int) ((s.control >> 24) & 0x3F);
    if (m <= 33) return;
#ifndef NSPIRE_CLOCK_FAKE_HW
    if (!os_screen) os_screen = (u16 *) os_lcd;   /* (platform_init sets it again: the same buffer) */
#else
    (void) os_lcd;
#endif
    early_from = m;
    early_ok = nspire_clock_force_lower(m);
}

const char *clock_mode_boot_notice(const char **text)
{
    const char *t = notice_title;
    *text = notice_text;
    notice_title = notice_text = NULL;
    return t;
}

/* the raise gpSP's nspire_clock_game makes, for the setting's speed or 0; the rules first */
static void game_as(int want)
{
    nspire_cpu_speed = (u32) want;
    quiet_skipped = write_failed = close_failed = 0;
    nspire_clock_state s;
    nspire_clock_get(&s);
    if (!want && s.raised) os_took_over();
    nspire_clock_game();
    /* review 2 of clock1, 9: os_screen back whatever happened in this call */
#ifdef NSPIRE_CLOCK_FAKE_HW
    nspire_clock_fake.lcd_refused = 0;
#else
    if (screen_kept) os_screen = screen_kept;
    screen_kept = NULL;
#endif
    nspire_clock_get(&s);
    if (want && !s.raised && (quiet_skipped || write_failed || close_failed))
        say(quiet_skipped ? "CPU speed not raised: USB busy" : "CPU speed not raised: its marker was not written");
}

/* the setting's speed if every rule allows it now, else 0 (said once each) */
static int allowed(void)
{
    int want = cfg.cpu_speed >= 0 && cfg.cpu_speed < CLOCK_SPEEDS ? cfg.cpu_speed : 0;
    if (!want) return 0;
    if (refuse_why) return 0;
    const char *usb = usb_why();
    if (usb) {
        if (usb != usb_said) say("USB in: CPU speed stays normal");
        usb_said = usb;
        return 0;
    }
    usb_said = NULL;
    /* nds4nspire: no raise without a running timer: gpSP's check (the clock measured after the switch) times
     * against it, and a raise it cannot measure would count as done */
    if (!nspire_clock_timer_runs()) {
        if (!told_timer) say("CPU speed not raised: no timer to check it");
        told_timer = 1;
        return 0;
    }
    return want;
}

void clock_mode_game(const char *path)
{
    static int registered;
    /* (review of clock1, 3: registered after devices_start's USB stops, so that on an exit() elsewhere ours runs
     * first and they run at the OS's speed, gpSP's quit order) */
    if (!registered) registered = atexit(at_exit) == 0;
    if (path != gamepak_filename) snprintf(gamepak_filename, sizeof gamepak_filename, "%s", path ? path : "");
    game_as(allowed());
    log_state("game");
}

void clock_mode_normal(void)
{
    nspire_clock_state s;
    nspire_clock_get(&s);
    if (!s.raised) return;
    os_took_over();
    nspire_clock_normal();
    log_state("normal");
}

int clock_mode_hold(void)
{
    nspire_clock_state s;
    nspire_clock_get(&s);
    if (!s.raised) return 0;
    clock_mode_normal();
    return 1;
}

void clock_mode_release(int held)
{
    if (held) clock_mode_game(gamepak_filename);
}

int clock_mode_raised(void)
{
    nspire_clock_state s;
    nspire_clock_get(&s);
    return s.raised;
}

void clock_mode_quit(void)
{
    nspire_clock_state s;
    nspire_clock_get(&s);
    if (s.raised) os_took_over();
    nspire_clock_normal();
    nspire_clock_left_game();
    log_state("quit");
}

void clock_mode_abort(void)
{
    nspire_clock_state s;
    nspire_clock_get(&s);
    if (!s.raised) return;
    os_took_over();
    nspire_clock_normal();   /* (nspire_clock_normal makes no file call) */
    log_state("abort");
}

const char *clock_mode_switch(void)
{
    cfg.cpu_speed = (cfg.cpu_speed + 1) % CLOCK_SPEEDS;
    if (cfg.cpu_speed) cfg.cpu_seen[0] = 0;   /* (raised again: the old reason is gone) */
    platform_log("clock: the tile: %s", clock_mode_value());
    if (!cfg.cpu_speed) return "NORMAL: THE CALCULATOR'S OWN SPEED.";
    static char t[64];
    snprintf(t, sizeof t, "%u MHZ IN GAMES. FREEZE: NORMAL NEXT START.", speed_mhz(cfg.cpu_speed));
    return t;
}

/* ---- the PC program's fake (--clock-fake) ---- */
#ifdef NSPIRE_CLOCK_FAKE_HW
static void pc_freeze(int multiplier)
{
    platform_log("clock fake: the calculator froze at x%d: the program stops here, nothing put back", multiplier);
    fflush(NULL);
    _exit(86);
}
#endif

void clock_mode_fake(const char *spec)
{
#ifdef NSPIRE_CLOCK_FAKE_HW
    char t[128];
    snprintf(t, sizeof t, "%s", spec);
    for (char *w = strtok(t, ","); w; w = strtok(NULL, ",")) {
        if (!strcmp(w, "cable")) nspire_clock_fake.os_multiplier = 24;
        else if (!strncmp(w, "refuse=", 7)) nspire_clock_fake.refuse = atoi(w + 7);
        else if (!strcmp(w, "nolower")) nspire_clock_fake.no_lower = 1;
        else if (!strncmp(w, "stuck=", 6)) nspire_clock_fake.stuck_at = atoi(w + 6);
        else if (!strcmp(w, "follows")) nspire_clock_fake.pll_follows = 1;
        else if (!strncmp(w, "freeze=", 7)) { nspire_clock_fake.freeze_at = atoi(w + 7); nspire_clock_fake.on_freeze = pc_freeze; }
    }
    nspire_clock_fake_control = (u32) nspire_clock_fake.os_multiplier << 24 | 0x020303;
    nspire_clock_fake_pll = nspire_clock_fake.os_multiplier;
    platform_log("clock fake: %s (register %08x)", spec, (unsigned) nspire_clock_fake_control);
#else
    (void) spec;
#endif
}

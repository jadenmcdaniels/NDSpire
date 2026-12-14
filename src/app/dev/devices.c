/* devices.h over the device layer (SOUND=1): the calculator's nspire_os.c / nspire_exit.c / nspire_usbport.c /
 * usbsound.c over nspire-usbaudio, or on the PC the same usbsound.c over dev_host.c's fake adapter and OS. The order
 * of the start and the quit is PocketSNES frontend/devices_nspire.c's (f166d34, devices_start :177-235, devices_quit
 * :1072-1190, which name gpSP r18's nspire_host_main.c lines "g:N"), cut to the sound's steps. */
#include <stdio.h>
#include <string.h>
#include "dev_compat.h"
#include "dev_quiet.h"
#include "usbdev.h"
#include "nspire_exit.h"
#include "nspire_os.h"
#include "nspire_usbport.h"
#include "ua_os.h"
#include "usbsound.h"
#include "vfs.h"
#include "nspire_drive.h"
#include "usbms.h"
#include "usbms_platform.h"   /* usbms_platform_attached / _stalled / _owns_usb: the drive driver's words */
#include "dev_usbwatch.h"
#include "diag.h"   /* ours (logger-off part B): the sound's and the hub's OS time apart */

const char *dev_log_last_line(unsigned n);   /* dev_log.c */
int dev_log_has_lines(void);

static int started, sound_failed, sound_on;
static char last_exit[200];
/* the drive (PocketSNES dev_link_stub.c dev_link_driver_registered, rule 3): something was on the port's host end
 * when the drivers registered: TI's OS never offers it to them; its status line asks for a replug until the port
 * has been empty (or a drive came) */
static int drive_before;
static uint32_t drive_before_changes;
unsigned nspire_drive_os_callbacks(void);   /* nspire_drive_os.c (the PC: dev_host.c) */

int devices_built(void) { return 1; }
static int in_before(void) { return drive_before; }

static void sound_start_now(void)
{
    if (usbsound_started() || sound_failed || !nspire_timer_runs()) return;
    int r = usbsound_start();
    if (r) {
        sound_failed = 1;
        nspire_link_log("sound: the driver didn't start (%d): %s", r, usbsound_text());
        nspire_osd_message("USB sound didn't start: %s", usbsound_text());
    } else
        nspire_link_log("sound: the driver is registered with the OS");
}

const char *devices_start(int on)
{
    if (started) return NULL;
    started = 1;
    /* r19 T1: the last run's exit trail (gpSP's main, right after its saves folder is made) */
    nspire_exit_trail_check();
    const char *t = nspire_exit_trail_last_run();
    if (t && t[0]) snprintf(last_exit, sizeof last_exit, "Last time ndspire stopped while closing.");
    nspire_usbport_poll();
    /* SEAM-1 (PocketSNES devices_start): no driver without a running timer: the drivers' waits are bounded by the
     * ticks, which stand still then */
    sound_on = on;
    if (nspire_timer_runs()) {
        /* PocketSNES devices_start in:634 (T7): the drive driver registered with the OS before the USB sound's
         * (usbms_start: no memory taken until a drive is opened; its atexit stop within the exit's budget) */
        nspire_drive_start();
        nspire_link_log("drive: the driver %s", nspire_drive_state() == DRIVE_OFF ? "didn't start" : "is registered with the OS");
        /* dev_link_driver_registered: what is on the port's host end now was enumerated with no driver of ours */
        uint32_t b = nspire_usb_bits();
        /* review-usbdrive 15: a layout neither bit names is not the host's end (the donor's host_end_plugged,
         * dev_link_stub.c:229-241: no replug prompt while charging from a computer) */
        int host_end = b & 0x20000000u ? !(b & 0x20u) : b & 0x10000000u ? !(b & 0x01u) : 0;
        drive_before = nspire_usb_plugged() > 0 && host_end;
        drive_before_changes = nspire_usbport_changed_counter();
        usbwatch_set_before_driver(in_before);
    }
    if (on) sound_start_now();
    return last_exit[0] ? last_exit : NULL;
}

void devices_sound_enable(int on)
{
    sound_on = on;
    usbsound_enable(on);
    if (on) sound_start_now();
    else usbsound_play(0);
}

static int in_game;
void devices_in_game(int on) { in_game = on; }
/* usbsound.c's burst: the device the port's change brought is the drive's (attached), not an adapter coming */
int usbsound_port_taken(void) { return nspire_drive_state() >= DRIVE_ATTACHED; }

/* The drive's frame (PocketSNES devices_nspire.c in:192 / glue's frame point): one word (usbms_platform_attached,
 * the drive came or went), the write buffer given back 3 s after a burst (usbms_tick: never a command), "USB drive
 * removed" once; the replug hint's latch (rule 3) let go once the port was empty or a drive came */
static void drive_frame(void)
{
    nspire_drive_frame();
    if (drive_before && (nspire_usb_plugged() <= 0 || nspire_drive_state() >= DRIVE_ATTACHED ||
                         (nspire_usbport_changed_counter() != drive_before_changes && nspire_usbport_state() == PORT_EMPTY)))
        drive_before = 0;
}

/* review-usbdrive 9: the donors' USB watch (dev_usbwatch.c: the OS kept awake, the transceiver woken, the hub
 * watched) every frame and menu pass */
void devices_poll(void)
{
    nspire_usbport_poll();
    usbwatch_poll();
    drive_frame();
    usbsound_poll();
    dev_quiet_poll();
}

/* a game's frame: the sound's OS time (2: a burst), else a hub's tick (dev_usbwatch.c); 1 when the frames' pacing
 * starts over (a burst) */
int devices_os_time(uint32_t due)
{
    uint32_t t0 = DIAG_T0();
    int burst = usbsound_os_time(due) == 2;
    DIAG_ADD(snd_os_t, t0);
    if (!burst) {
        uint32_t t1 = DIAG_T0();
        int slept = usbwatch_os_time();
        DIAG_ADD(hub_t, t1);
        if (slept) DIAG_COUNT(hub_n);
    }
    return burst;
}

void devices_menu_tick(void)
{
    devices_poll();
    /* the menus give the OS its time while a device wants it (gpSP's keys_poll: nspire_audio_poll serves the
     * queue; an idle card wants a tick at most every TASK_MS) */
    (void) usbsound_menu_time();
    /* PocketSNES devices_menu_tick, its build without the pad driver (NSPIRE_NO_USBPAD): gpSP's drive-page tick (an
     * OS sleep every 50 ms while the driver runs, nspire_drive.c nspire_drive_menu_tick), which also opens a drive
     * that was attached, inside the bracket every drive call has */
    vfs_drive_call_begin();
    (void) nspire_drive_menu_tick();
    vfs_drive_call_end();
}

/* PocketSNES devices_quit (:1072-1190): the files first (app.c wrote the saves and the settings before this),
 * then the USB shutdowns' clock and backstop, each driver's bounded stop (a stop that doesn't finish restarts the
 * calculator), the keypad line kept off, the shutdowns' end; the device log is written by the hand-back
 * (nspire_exit.c, atexit), after every USB shutdown. */
void devices_quit(void)
{
    nspire_exit_begin();
    nspire_exit_trail("the quitting screen, the USB shutdowns' clock and backstop");
    nspire_exit_usb_begin();                    /* g:858 */
    /* (r19-usb-exit) nothing ever offered and the port quiet: the stop without its waits */
    int untouched = ua_seen_probes() == 0 && nspire_usbport_changed_counter() == 0;
    if (usbsound_started())
        nspire_exit_trail(untouched ? "USB sound's stop (nothing was ever offered: no wait)" : "USB sound's stop");
    if (usbsound_started() && untouched && usbsound_stop_quiet() == 0 && !usbsound_owns_usb())
        nspire_exit_step("USB audio shut down (no wait)");
    else {
        /* g:867-869 */
        if (usbsound_started() && (usbsound_stop_within(nspire_exit_usb_left_ms()) != 0 || usbsound_owns_usb()))
            nspire_exit_usb_timed_out("USB sound");
        nspire_exit_step("USB audio shut down");
    }
    /* g:888-889 (PocketSNES devices_quit, T7): the drive driver stopped within what is left (a callback of it still
     * inside the program waited for, bounded; then usbms_stop: the drive unmounted); one that doesn't finish
     * restarts the calculator. The quiet stop only with nothing ever offered and no drive ever attached
     * (nspire_drive.c's marked rule) */
    nspire_exit_trail(nspire_drive_state() >= DRIVE_ATTACHED ? "the USB drive's stop (a drive in: unmounted, its pipes closed)"
                                                             : "the USB drive's stop (no drive in)");
    if (untouched && nspire_drive_stop_quiet() == 0)
        nspire_exit_step("USB drive stopped (no wait)");
    else {
        if (nspire_drive_stop_within(nspire_exit_usb_left_ms()) != 0) nspire_exit_usb_timed_out("USB drive");
        nspire_exit_step("USB drive stopped");
    }
    /* review-usbdrive 9 (the pad glue's stop(), g:806-812): the exit's last USB step, after the sound's and the drive's
     * stops (on a bus the OS could not suspend under them): the OS's USB code put back */
    nspire_exit_trail("the OS's USB code put back (the awake patch)");
    nspire_link_log("usb watch: %u hub ticks in games", (unsigned) usbwatch_hub_ticks());
    usbwatch_end();
    nspire_os_keypad_keep_off();                /* g:885 */
    nspire_os_after_os_time();                  /* g:886 */
    nspire_exit_trail("the USB shutdowns' end (the backstop off)");
    nspire_exit_usb_end();                      /* g:893 */
    nspire_exit_step("USB shutdowns");
}

/* platform_nspire.c's __wrap_abort: abort()'s USB shutdowns (PocketSNES devices_abort :1504-1550, the sound's part).
 * review-fe2 N10: no exit-trail lines here (an abort never reaches the hand-back that removes the trail file).
 * review-fe3 F7: nothing here touches the heap (the abort may be the heap's): the ring is not freed, and the device
 * log is not written (a file call allocates newlib's buffer); its lines stay in RAM. A shutdown that times out
 * restarts the calculator; its trail line is read and removed by the next start (nspire_exit_trail_check). */
void devices_abort(void)
{
    usbsound_on_abort();
    nspire_link_log("abort: the USB shutdowns' clock and backstop");
    nspire_exit_usb_begin();
    if (usbsound_started()) nspire_link_log("abort: USB sound's stop");
    if (usbsound_started() && (usbsound_stop_within(nspire_exit_usb_left_ms()) != 0 || usbsound_owns_usb()))
        nspire_exit_usb_timed_out("USB sound (after an abort)");
    /* PocketSNES devices_abort (third drive review R1): the drive driver too, as devices_quit stops it: abort() runs
     * no atexit handler, so nspire_drive_stop never would, and the OS would call its freed match/attach/detach/
     * completion code at the next plug, pull or completion. (usbms_stop frees its read cache and handles: the
     * library's own frees, as the donor's abort makes them; review-fe3 F7's rule covers our ring only.) */
    nspire_link_log("abort: the USB drive's stop");
    if (nspire_drive_stop_within(nspire_exit_usb_left_ms()) != 0) nspire_exit_usb_timed_out("USB drive (after an abort)");
    usbwatch_end();   /* review-usbdrive 9: the OS's code put back (the abort's last USB step, as the exit's) */
    nspire_os_keypad_keep_off();
    nspire_os_after_os_time();
    nspire_exit_usb_end();
}

uint32_t devices_sound_rate(void) { return usbsound_rate(); }
uint32_t devices_sound_write(const int16_t *lr, uint32_t n) { return usbsound_write(lr, n); }
uint32_t devices_sound_queued(void) { return usbsound_queued(); }
void devices_sound_play(int on) { usbsound_play(on && sound_on); }

int devices_sound_state(void)
{
    static const int map[] = { DEV_SOUND_OFF, DEV_SOUND_NONE, DEV_SOUND_REPLUG, DEV_SOUND_SETUP, DEV_SOUND_READY,
                               DEV_SOUND_PLAYING, DEV_SOUND_ERROR };
    int s = usbsound_status();
    return s >= 0 && s < (int) (sizeof map / sizeof *map) ? map[s] : DEV_SOUND_ERROR;
}

/* mix-gate: the USB sound driver's own word, not the port's: an audio-class device it attached and set up (its pipe
 * open: ua READY or STREAMING, usbsound_status READY / PLAYING). A USB drive, a hub, a computer's cable or an adapter
 * still being set up, failed, gone or in before the driver (REPLUG) is nothing that plays. Before, anything at the
 * port's host end counted (the drive Platinum is played from made the core mix for nobody), and an adapter once set
 * up counted for the rest of the session. */
int devices_sound_ready(void)
{
    int st = devices_sound_state();
    return st == DEV_SOUND_READY || st == DEV_SOUND_PLAYING;
}

const char *devices_sound_text(void)
{
    if (!nspire_timer_runs() && !usbsound_started()) return "No sound: the timer doesn't run";
    return usbsound_text();
}

const char *devices_log_line(unsigned n) { return dev_log_last_line(n); }
void devices_log_flush(void) { nspire_link_log_flush(); }

/* The USB tree's busy rule (dev_quiet.h) */
const char *devices_usb_busy_why(void)
{
    static char why[80];
    uint32_t age = nspire_usbport_age_ms();
    /* the port's bits now (two register reads) against the observer's last look (every 8th poll, 122 ms at least
     * apart): a change it has not seen yet counts as busy at once */
    /* (fe/usbfix: a look that can't read the controller, nspire_usb_plugged() < 0, says nothing: as the observer) */
    int plugged = nspire_usb_plugged();
    uint32_t bits = plugged > 0 ? nspire_usb_bits() : 0;
    if (plugged >= 0 && bits != nspire_usbport_bits()) return "the USB port is changing";
    if (usbsound_started() && ua_busy()) return "a USB callback is running";
    if (nspire_drive_os_callbacks()) return "a USB drive callback is running";
    /* review-usbdrive2 N1: a hub's devices being set up (gpSP's rule asks the pad glue's tree the same) */
    const char *tree = usbwatch_tree_busy();
    if (tree) return tree;
    if (usbsound_started() && ua_state() == UA_SETUP) return "the OS is setting the adapter up";
    if (nspire_usbport_changed_counter() && age < QUIET_CHANGE_MS) {
        snprintf(why, sizeof why, "the USB port changed %u ms ago", (unsigned) age);
        return why;
    }
    /* something at the adapter's end not attached to the driver yet, for a while after its change */
    if (nspire_usbport_state() == PORT_HOST_END && nspire_usbport_changed_counter() && age < QUIET_COMEUP_MS &&
        !(usbsound_started() && ua_attached()) && nspire_drive_state() < DRIVE_ATTACHED &&
        (usbsound_started() || nspire_drive_state() != DRIVE_OFF))
        return "a device at the adapter not set up yet";
    return NULL;
}

/* ---- The sound engine's bracket (PocketSNES devices_nspire.c devices_save_call_begin / _end, r18 g:302-352: "the
 * file calls inside os_call_begin/end, in a game only") around every call that may make the drive's driver wait for
 * the OS: vfs.c's (the outermost call only) and romsrc.c's reads during play. In a game, with the adapter streaming:
 * the queue served for STATE_TAKE_MS first, then the CPU's interrupts on for the call (usbsound_os_call_begin). ---- */
#define STATE_TAKE_MS 25
static int call_depth, call_began;
static uint32_t call_cpsr;
static uint32_t calls_n, calls_bracketed;

void devices_call_begin(void)
{
    if (call_depth++) return;
    calls_n++;
    if (!in_game) return;
    usbsound_serve_ahead(STATE_TAKE_MS);
    call_began = usbsound_os_call_begin(&call_cpsr);
    calls_bracketed += call_began != 0;
}

void devices_call_end(void)
{
    if (!call_depth || --call_depth) return;
    if (call_began) usbsound_os_call_end(call_began, call_cpsr);
    call_began = 0;
}

void devices_call_counts(uint32_t *calls, uint32_t *bracketed, uint32_t *dry, uint32_t *ticks)
{
    struct usbsound_stats s;
    usbsound_stats(&s);
    *calls = calls_n;
    *bracketed = calls_bracketed;
    *dry = s.os_call_dry;
    *ticks = s.os_call_ticks;
}

/* ---- The USB drive (usbdev.h): gpSP's nspire_drive.c state machine (OFF until started, NONE, ATTACHED by the OS,
 * READY once opened, ERROR, NOMEM) with PocketSNES's words (devices_nspire.c devices_drive_* :1588-1790) ---- */
int devices_drive_state(void)
{
    nspire_drive_poll();   /* (one word: the state as of now) */
    switch (nspire_drive_state()) {
    case DRIVE_OFF: return DEV_DRIVE_OFF;
    case DRIVE_NONE: return drive_before && nspire_usb_plugged() > 0 ? DEV_DRIVE_REPLUG : DEV_DRIVE_NONE;
    case DRIVE_ATTACHED: return usbms_platform_stalled() ? DEV_DRIVE_STALLED : DEV_DRIVE_OPENING;
    case DRIVE_READY: return usbms_platform_stalled() ? DEV_DRIVE_STALLED : DEV_DRIVE_READY;
    case DRIVE_NOMEM: return DEV_DRIVE_NOMEM;
    default: return usbms_platform_stalled() ? DEV_DRIVE_STALLED : DEV_DRIVE_ERROR;
    }
}

/* PocketSNES devices_drive_open: one that could not be opened (an error, no memory) is tried again (gpSP's drive
 * page's enter), one that is attached is opened (its first commands, inside the bracket) */
int devices_drive_open(void)
{
    int st;
    nspire_drive_poll();
    st = nspire_drive_state();
    if (st == DRIVE_ERROR || st == DRIVE_NOMEM) nspire_drive_retry();
    if (nspire_drive_state() == DRIVE_ATTACHED) {
        vfs_drive_call_begin();
        (void) nspire_drive_usable(1);
        vfs_drive_call_end();
    }
    return devices_drive_state() == DEV_DRIVE_READY;
}

unsigned devices_drive_epoch(void) { nspire_drive_poll(); return nspire_drive_epoch(); }

/* The line r19 shows where a drive's things would be (nspire_drive_summary, usbms_status, PocketSNES
 * devices_drive_status_text): what the player is to do */
const char *devices_drive_text(void)
{
    static char text[96];
    switch (devices_drive_state()) {
    case DEV_DRIVE_OFF: return nspire_timer_runs() ? nspire_drive_summary() : "USB drives need the calculator's timer, and it doesn't run here";
    case DEV_DRIVE_NONE: return nspire_drive_summary();   /* "Plug in a USB drive (into the adapter or a USB hub)" */
    /* (review-usbdrive 15 and 9: what was in before the start may be the adapter, a hub or a drive, and a device
     * replugged into a hub TI's OS has put to sleep is never seen: the OTG adapter, PocketSNES's CX II text) */
    case DEV_DRIVE_REPLUG: return "Unplug the OTG adapter from the calculator and plug it back in";
    case DEV_DRIVE_OPENING: return nspire_drive_summary();   /* "Opening USB drive..." */
    case DEV_DRIVE_STALLED: return "USB drive stopped answering: unplug it and plug it in again";
    case DEV_DRIVE_NOMEM: return nspire_drive_summary();     /* "Not enough memory for the USB drive" */
    case DEV_DRIVE_ERROR:
        snprintf(text, sizeof text, "USB drive can't be read: %s", usbms_status());
        return text;
    default: break;
    }
    usbms_info_t info;
    usbms_info(&info);
    uint64_t mb = info.bytes >> 20;
    if (mb >= 1024) snprintf(text, sizeof text, "USB drive, %u.%u GB", (unsigned) (mb >> 10), (unsigned) ((mb & 1023) * 10 >> 10));
    else snprintf(text, sizeof text, "USB drive, %u MB", (unsigned) mb);
    return text;
}

/* The same in a few words for the band (r19's rule: a band's sentence fits it, about 43 characters) */
const char *devices_drive_band(void)
{
    switch (devices_drive_state()) {
    case DEV_DRIVE_OFF: return nspire_timer_runs() ? "USB drives unavailable" : "USB drives need the timer to run";
    case DEV_DRIVE_NONE: return "Plug in a USB drive";
    case DEV_DRIVE_REPLUG: return "Unplug the OTG adapter, plug it in again";
    case DEV_DRIVE_OPENING: return "Opening USB drive...";
    case DEV_DRIVE_STALLED: return "USB drive not answering: plug it in again";
    case DEV_DRIVE_NOMEM: return "Not enough memory for the USB drive";
    case DEV_DRIVE_ERROR: return "USB drive can't be read. Enter: again";
    default: return devices_drive_text();   /* "USB drive, 57.6 GB" */
    }
}

/* bytes the drive's driver holds now, and what opening one would take (heapneed.c) */
uint32_t devices_drive_mem_held(void) { return (uint32_t) nspire_drive_mem_held(); }
/* review-usbdrive 12: what opening a drive would take is kept free only once a drive was in this run (its epoch moved)
 * or is in now: a calculator game in a run with no drive keeps its 389 KB. A drive plugged in later during such a game
 * may then not open for lack of memory, which the menus say ("Not enough memory for the USB drive"; enter tries again) */
uint32_t devices_drive_open_room(void)
{
    return nspire_drive_epoch() || nspire_drive_state() >= DRIVE_ATTACHED ? (uint32_t) nspire_drive_open_room() : 0;
}
void devices_drive_trim(void) { nspire_drive_trim(); }

/* gpSP's pad log entries of the drive (nspire_drive.c PL_DRIVE): a line of the device log */
void nspire_padlog_add(int kind, int a, int b, int c, uint32_t w0, uint32_t w1, uint32_t w2)
{
    static const char *const st[] = { "off", "none", "attached", "ready", "error", "no memory" };
    if (kind == PL_DRIVE)
        nspire_link_log("drive: %s (%d %d, %u %u %u)", a >= 0 && a < 6 ? st[a] : "?", b, c, (unsigned) w0,
                        (unsigned) w1, (unsigned) w2);
}
u32 nspire_rom_load_need_mb;

/* usbsound.h. "a:N" below is PocketSNES frontend/dev/nspire_audio.c line N (f166d34; gpSP r18 7baa00e's file with
 * PocketSNES's marked changes): the functions taken from it keep its words and its rules; what is ours says so. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "dev_compat.h"
#include "nspire_os.h"
#include "nspire_usbport.h"
#include "pcm.h"
#include "ua_os.h"
#include "usbsound.h"
#include "diag.h"   /* ours (logger-off part B): the sleeps' ticks and the ring's lowest fill with proflog=1 */

#define barrier() __asm__ __volatile__("" ::: "memory")
#define MS_TICKS(ms) ((uint32_t)((uint64_t)NSPIRE_TICK_HZ * (ms) / 1000))
/* a:93-101, gpSP's constants for 4 transfers of 14 ms */
#define AWAY_MS ((UA_NX - 1) * UA_NF - 6)   /* 36 ms: how long MAIN may stay away with the fixed limit */
#define SETUP_MS 16                         /* configuring: the OS's control transfers */
#define SERVE_MS 24                         /* a window this long after the OS last served the queue */
#define OS_ROOM MS_TICKS(2)
#define TASK_MS 2000                        /* a task sleep at least this often (windows serving the queue) */
#define STALL_MS 100                        /* no completion this long, the OS served: the device stalls */
#define WIN_MISSES 3
#define WIN_SPIN ((uint32_t)NSPIRE_TICK_HZ * 3 / 10000)   /* a window waits 0.3 ms for a completion, at most */
#define DISCOVER_MS 8000                    /* a:232: the OS's time for what is on the port, this long after it moved */
#define Q_MARGIN_MS 6
#define Q_STARVES 3
#define Q_HOLD_MS 1000

static struct ring *output_mem;             /* a:80-85 (PocketSNES: malloc'd at the start) */
#define output (*output_mem)
static int initialized, exit_set, last_state, playing_wanted, idle_now = 1, primed;
static uint32_t rate, start_status;
static char text[96], fail_text[64];
static struct usbsound_stats st;
static int win_trusted = 1, stalled, q_trusted = 1, q_hold;
static unsigned win_misses;
static uint32_t served_at, comp_last, comp_at, win_tried_at, q_starved0, q_hold_at, last_poll;
static uint32_t port_bits_seen, port_moved_at, port_changes_at_start;
static int port_seen, port_state_seen, in_before;
static uint32_t setups;   /* set-ups seen (the burst's key) */

int usbsound_started(void) { return initialized; }
int usbsound_ring_held(void) { return output_mem != NULL; }
static int on_abort;
void usbsound_on_abort(void) { on_abort = 1; }
int usbsound_owns_usb(void) { return initialized && ua_owns_usb(); }
int usbsound_busy(void) { return initialized && (ua_busy() || ua_state() == UA_SETUP); }
static int streaming(void) { return ua_state() == UA_STREAMING; }
/* review-usbdrive2 N13 (gpSP's nspire_audio_serves_os): a stream that gives the OS its time (its sleeps): playing, not idle */
int usbsound_serves_os(void) { return initialized && streaming() && !idle_now; }
static void sleep_tick(void) { (void) nspire_os_sleep(); }

/* a:239-260 service_wanted: the OS's time while the driver owns the port, or DISCOVER_MS after the port moved
 * (the OS offers what is on it within a second or two of its time). No pads, hub or link here. */
static int sound_enabled = 1;   /* review-fe3 F4: the Sound setting (usbsound_enable) */
static int service_wanted(void)
{
    uint32_t bits, now;
    if (ua_owns_usb()) return 1;
    /* Sound Off: an adapter plugged in costs nothing (no OS time for its offer, so no set-up, no burst); Sound on
     * again: the port counts as just changed, so the offer gets its time then */
    if (!sound_enabled) { port_seen = 0; return 0; }
    if (nspire_usb_plugged() <= 0) { port_seen = 0; return 0; }
    bits = nspire_usb_bits();
    if (bits & 0x20000000u) { if (bits & 0x20u) { port_seen = 0; return 0; } }       /* CX II: not the host's end */
    else if (bits & 0x10000000u) { if (bits & 0x01u) { port_seen = 0; return 0; } }  /* CX: not the host's end */
    now = nspire_ticks();
    if (!port_seen || bits != port_bits_seen || (int) ua_state() != port_state_seen) {
        port_seen = 1;
        port_bits_seen = bits;
        port_state_seen = (int) ua_state();
        port_moved_at = now;
    }
    return now - port_moved_at < MS_TICKS(DISCOVER_MS);
}

/* a:331-345 away_limit, without the hub's and Bluetooth's task times */
static int queue_now(int32_t *ahead, int32_t *head);
static int by_windows(void) { return streaming() && !idle_now && win_trusted && !stalled; }
static uint32_t away_limit(void)
{
    int s = ua_state();
    int32_t ahead, head;
    if (s == UA_SETUP || s == UA_READY) return MS_TICKS(SETUP_MS);
    /* review-fe2 N1: the task's long limit only for a card idling while it streams (the donor's card_idle, a:276-279,
     * a:332-343); waiting for an offer, gone or stopped fall through to AWAY_MS as there */
    if (idle_now && streaming()) return MS_TICKS(TASK_MS);
    if (by_windows() || (streaming() && stalled)) return MS_TICKS(TASK_MS);
    if (streaming() && queue_now(&ahead, &head)) {
        int32_t left = ahead - (int32_t) MS_TICKS(Q_MARGIN_MS);
        return nspire_os_since_sleep() + (left > 0 ? (uint32_t) left : 0);
    }
    return MS_TICKS(AWAY_MS);
}

static uint32_t completions_now(void)   /* a:352-359 */
{
    struct ua_counters c;
    barrier();
    ua_counters(&c);
    barrier();
    return c.completions;
}

static void note_completions(uint32_t now)   /* a:364-377 */
{
    uint32_t c = completions_now();
    if (c != comp_last) {
        comp_last = c;
        comp_at = now;
        if (stalled) {
            stalled = 0;
            q_hold = 1;
            q_hold_at = now;
        }
    }
}

static uint32_t since_served(uint32_t now)   /* a:379-385 */
{
    uint32_t s = nspire_os_since_sleep(), w = (int32_t) (now - served_at) > 0 ? now - served_at : 0;
    return w < s ? w : s;
}

static int queue_now(int32_t *ahead, int32_t *head)   /* a:387-415 */
{
    struct ua_counters c;
    int a, h;
    if (q_hold && nspire_ticks() - q_hold_at >= MS_TICKS(Q_HOLD_MS)) q_hold = 0;
    if (!q_trusted || q_hold || idle_now || stalled || !ua_queue_ms(&a, &h)) return 0;
    ua_counters(&c);
    if (c.starved - q_starved0 >= Q_STARVES) {
        q_trusted = 0;
        return 0;
    }
    *ahead = (int32_t) NSPIRE_TICK_HZ * a / 1000;
    *head = (int32_t) NSPIRE_TICK_HZ * h / 1000;
    return 1;
}

static int os_sleep_counted(void)   /* a:450-461 */
{
    uint32_t t0 = DIAG_T0(), now;   /* (ours: the sleep's ticks, with proflog=1 only) */
    if (!nspire_os_sleep()) return 0;
    st.sleeps++;
    now = nspire_ticks();
    if (diag_on) st.sleep_ticks += now - t0;
    note_completions(now);
    return 1;
}

/* a:466-496 irq_window: the CPU's interrupts on until the pending completions have run, WIN_SPIN at most; the
 * keypad line kept off (R6). 1 if completions came. */
static int irq_window(void)
{
    uint32_t before = completions_now(), c, t0, old;
    unsigned spins = 0;
    nspire_os_keypad_keep_off();
    t0 = nspire_ticks();
    old = nspire_irqs_unmask();
    do {
        barrier();
        c = completions_now();
    } while (c == before && nspire_ticks() - t0 < WIN_SPIN && ++spins < 4096);
    nspire_irqs_restore(old);
    win_tried_at = nspire_ticks();
    st.spin_ticks += win_tried_at - t0;   /* ours: the window's spin (both reads were there) */
    nspire_os_after_os_time();
    st.windows++;
    if (c == before) return 0;
    st.windows_served++;
    served_at = nspire_ticks();
    note_completions(served_at);
    return 1;
}

static int serve_window(void)   /* a:498-514 */
{
    int expected = (int32_t) (nspire_ticks() - comp_at) >= (int32_t) MS_TICKS(UA_NF + 4);
    if (irq_window()) {
        win_misses = 0;
        win_trusted = 1;
        return 1;
    }
    if (expected && win_trusted && ++win_misses >= WIN_MISSES) win_trusted = 0;
    return 0;
}

static void check_stall(void)   /* a:516-529 */
{
    int32_t quiet;
    uint32_t now;
    if (!streaming() || stalled || idle_now) return;
    now = nspire_ticks();
    quiet = (int32_t) (now - comp_at);
    if (quiet >= (int32_t) MS_TICKS(STALL_MS) &&
        ((int32_t) nspire_os_since_sleep() < quiet || (int32_t) (win_tried_at - comp_at) > 0)) {
        stalled = 1;
        st.stalls++;   /* ours: the stalls begun */
    }
}

/* a:420-448 serve_queue */
static int serve_queue(uint32_t since, uint32_t horizon, uint32_t fixed)
{
    int32_t ahead, head;
    if (queue_now(&ahead, &head)) {
        if (ahead > (int32_t) (horizon + MS_TICKS(Q_MARGIN_MS))) return 0;
        if (head > 0 && (ahead >= (int32_t) MS_TICKS((UA_NX - 1) * UA_NF) || since + fixed < MS_TICKS(AWAY_MS))) return 0;
        if (serve_window()) return 0;
        if (head <= 0 && ua_queue_not_done() > 0 && queue_now(&ahead, &head) &&
            ahead > (int32_t) (horizon + MS_TICKS(Q_MARGIN_MS)))
            return 0;
        check_stall();
        return !stalled && os_sleep_counted();
    }
    if (since >= MS_TICKS(SERVE_MS) || since + fixed >= MS_TICKS(AWAY_MS)) {
        if (!serve_window() && since + fixed >= MS_TICKS(AWAY_MS)) {
            check_stall();
            return !stalled && os_sleep_counted();
        }
    }
    return 0;
}

/* a:936-962 serve_at_poll (anticipate: the next poll as far as this one from the last) */
static void serve_at_poll(void)
{
    uint32_t now = nspire_ticks(), gap = now - last_poll, ahead;
    last_poll = now;
    if (!(nspire_os_wanted & OS_WANT_AUDIO)) return;
    note_completions(now);
    ahead = gap < MS_TICKS(AWAY_MS) / 2 ? gap : MS_TICKS(AWAY_MS) / 2;
    if (by_windows()) {
        uint32_t since = since_served(now);
        (void) serve_queue(since, gap < MS_TICKS((UA_NX - 1) * UA_NF) ? gap : MS_TICKS((UA_NX - 1) * UA_NF), ahead);
        if (nspire_os_since_sleep() + ahead >= away_limit()) os_sleep_counted();
    } else if (nspire_os_since_sleep() + ahead >= away_limit())
        os_sleep_counted();
    check_stall();
}

/* a:804-812: FRINDEX, read only */
static uint32_t usb_frame_register(void)
{
    switch (nspire_usb_kind()) {
    case 2: return 0xB000001Cu;   /* CX II FOTG210 */
    case 1: return 0xB000014Cu;   /* CX ChipIdea */
    default: return 0;
    }
}

/* a:894-904 failed_text */
static const char *failed_text(void)
{
    unsigned step = 0, status = 0;
    ua_failure(&step, &status);
    if (step == S_CHOOSE)
        return ua_desc()->info.any_uac2 ? "not supported (USB Audio 2 device)" : "this device isn't supported";
    snprintf(fail_text, sizeof fail_text, "stopped at %s, %s", ua_step_name(step), ua_status_name(status));
    return fail_text;
}

/* Ours: every discontinuity drops what the ring holds (a:544-564 discard's first two lines: the consumer applies
 * the request, so it is safe while the USB task owns the ring). */
static void discard(void)
{
    if (output_mem) ring_request_clear(&output);
    primed = 0;
}

int usbsound_stop_within(unsigned ms)   /* a:701-728, verbatim but the names */
{
    if (!initialized) return 0;
    discard();
    uint32_t t0 = nspire_ticks();
    for (;;) {
        uint32_t old = nspire_irqs_unmask();
        int pending = ua_shutdown(sleep_tick);
        nspire_irqs_restore(old);
        nspire_os_after_os_time();
        if (!pending) break;
        if ((uint64_t) (nspire_ticks() - t0) * 1000 >= (uint64_t) ms * NSPIRE_TICK_HZ) return -1;
        sleep_tick();
    }
    initialized = 0;
    rate = 0;
    nspire_os_want(OS_WANT_AUDIO, 0);
    /* review-fe2 N7: retired (ua_shutdown 0: no callback can read the ring any more): the ring goes back to the
     * OS's heap; a stop that timed out keeps it (the calculator restarts then) */
    if (!on_abort) {   /* review-fe3 F7: nothing on the abort path touches the heap (it may be what failed) */
        free(output_mem);
        output_mem = NULL;
    }
    return 0;
}

int usbsound_stop_quiet(void)   /* a:741-757 (gpSP 2ab75a6) */
{
    if (!initialized) return 0;
    if (ua_state() != UA_WAITING) return -2;
    discard();
    {
        uint32_t old = nspire_irqs_unmask();
        int pending = ua_shutdown(NULL);
        nspire_irqs_restore(old);
        if (pending) return -2;
    }
    initialized = 0;
    rate = 0;
    nspire_os_want(OS_WANT_AUDIO, 0);
    /* review-fe2 N7: retired (ua_shutdown 0: no callback can read the ring any more): the ring goes back to the
     * OS's heap; a stop that timed out keeps it (the calculator restarts then) */
    if (!on_abort) {   /* review-fe3 F7: nothing on the abort path touches the heap (it may be what failed) */
        free(output_mem);
        output_mem = NULL;
    }
    return 0;
}

static void stop_atexit(void) { (void) usbsound_stop_within(1500); }   /* a:759-762 */

int usbsound_start(void)   /* a:764-802 */
{
    if (initialized) return 0;
    if (!output_mem && !(output_mem = malloc(sizeof *output_mem))) {
        snprintf(text, sizeof text, "Not enough memory for sound");
        start_status = 1;
        return -1;
    }
    if (ua_init()) {
        free(output_mem);
        output_mem = NULL;
        snprintf(text, sizeof text, "Sound driver: %s", ua_init_text());
        start_status = 2;
        return strstr(ua_init_text(), "memory") ? -1 : -2;
    }
    initialized = 1;
    start_status = 0;
    ring_init(&output);
    rate = 0;
    last_state = UA_WAITING;
    win_trusted = 1;
    win_misses = 0;
    stalled = 0;
    comp_last = 0;
    comp_at = served_at = nspire_ticks();
    idle_now = 1;
    primed = 0;
    /* ours: something on the adapter's end already: TI's OS never offers it to a driver registered after its
     * enumeration (DEVNOTES T4 of PocketSNES): "unplug and plug in again" until the port changes */
    /* review-fe2 N5: only at the adapter's end (the host's): a computer's or a charger's cable is the device's end */
    {
        uint32_t b = nspire_usb_bits();
        int host_end = b & 0x20000000u ? !(b & 0x20u) : b & 0x10000000u ? !(b & 0x01u) : 1;
        in_before = nspire_usb_plugged() > 0 && host_end;
    }
    port_changes_at_start = nspire_usbport_changed_counter();
    if (!exit_set) exit_set = atexit(stop_atexit) == 0;
    return 0;
}

/* ours (logger-off part B): the ring's lowest fill while the stream plays (frames; ~0 = not seen playing), sampled at
 * each poll, OS time and write with proflog=1; taken and reset per interval by the logger */
static uint32_t ring_min = ~0u;
static void ring_sample(void)
{
    if (diag_on && output_mem && streaming() && !idle_now && primed) {
        uint32_t u = ring_used(&output);
        if (u < ring_min) ring_min = u;
    }
}
uint32_t usbsound_ring_min_take(void)
{
    uint32_t m = ring_min;
    ring_min = ~0u;
    return m;
}

/* a:964-1058 poll, without the pad log and Bluetooth; the idle switch is ours (usbsound_play) */
void usbsound_poll(void)
{
    struct ua_event e;
    int s;
    if (!initialized) return;
    ring_sample();
    nspire_os_want(OS_WANT_AUDIO, service_wanted());
    serve_at_poll();
    s = ua_state();
    if (s == UA_READY) {
        rate = ua_desc()->rate;
        discard();
        ua_set_frame_clock(usb_frame_register());
        ua_set_volume(256);              /* the frontend's volume is already in the samples */
        ua_set_idle(1);                  /* nothing queued until the ring is primed (ua_os.h: idle before ua_start holds) */
        idle_now = 1;
        uint32_t old = nspire_irqs_unmask();
        if (rate && rate <= 192000) (void) ua_start(&output);
        else ua_stop(NULL);
        nspire_irqs_restore(old);
        nspire_os_after_os_time();
        comp_at = served_at = nspire_ticks();
        stalled = 0;
        win_misses = 0;
        {
            struct ua_counters c;
            ua_counters(&c);
            q_starved0 = c.starved;
            q_trusted = 1;
        }
        s = ua_state();
        in_before = 0;
    }
    if (s == UA_FAILED || s == UA_GONE) {
        if (last_state != s) discard();
        stalled = 0;
        rate = 0;
        if (s == UA_FAILED) {
            uint32_t old = nspire_irqs_unmask();
            ua_stop(NULL);
            nspire_irqs_restore(old);
            nspire_os_after_os_time();
        }
    }
    if (s != last_state) {
        if (s == UA_SETUP) setups++;
        if (s == UA_FAILED) {
            const char *why = failed_text();
            nspire_link_log("sound: the adapter %04x:%04x failed: %s", ua_desc()->vid, ua_desc()->pid, why);
            nspire_osd_message("USB sound: %s", why);
        } else
            nspire_link_log("sound: %s -> %s (%04x:%04x, %u Hz)", ua_state_name(last_state), ua_state_name(s),
                            ua_desc()->vid, ua_desc()->pid, (unsigned) ua_desc()->rate);
        if (s == UA_STREAMING) nspire_osd_message("USB sound: %u Hz", (unsigned) rate);
        if (s == UA_GONE) nspire_osd_message("USB sound disconnected");
    }
    last_state = s;
    if (in_before && nspire_usbport_changed_counter() != port_changes_at_start) in_before = 0;
    /* ours: play only what is primed; idle otherwise (a detach clears the driver's idle: asked again every pass) */
    if (streaming()) {
        uint32_t need = rate * USBSOUND_PRIME_MS / 1000;
        int want_idle = !playing_wanted || (!primed && ring_used(&output) < need);
        if (playing_wanted && !primed && ring_used(&output) >= need) { primed = 1; st.primes++; }
        if (want_idle) {
            if (!idle_now) discard();
            idle_now = 1;
            ua_set_idle(1);              /* every pass: the driver's keep-alive */
        } else if (idle_now) {
            idle_now = 0;
            comp_at = served_at = nspire_ticks();
            stalled = 0;
            win_misses = 0;
            ua_set_idle(0);
        }
    } else
        idle_now = 1;
    nspire_os_want(OS_WANT_AUDIO, service_wanted());
    for (unsigned i = 0; i < 64 && ua_take_event(&e); i++) {}
}

/* a:1097-1183, cut down: the queue by windows (as gpSP), then the task's time: a sleep now when the time since the
 * OS last ran would pass the limit before the next frame's end (gpSP places that sleep where it costs least over the
 * next frames; at 1-3 emulated frames a second there is no placement to be had: DEVNOTES F2). */
/* review-fe2 N1, gpSP's PAD3 rule (gpsp-devices.md section 7: "give the OS its time in one burst, only after the
 * 'connecting...' message was in a frame"): at 1-3 emulated frames a second the OS would get one slice a frame while
 * it enumerates or sets up an adapter, so an adapter plugged in during a game was hardly ever offered, and its set-up
 * outlasted the writes' 10 s bound. Once per port change (the offer) and once per set-up: the message in this frame,
 * then at the next frame's end OS ticks back to back until the state moves on, BURST_MS at the most. */
#define BURST_MS 2000
#define BURST_SLEEPS 700
static uint32_t burst_done_key, burst_key_said;
int usbsound_port_taken(void) __attribute__((weak));   /* devices.c: another of the program's drivers has the device */
static int burst(void)
{
    int s = ua_state();
    if (!sound_enabled) return 0;
    uint32_t key;
    if (s == UA_SETUP || s == UA_READY) key = 0x80000000u | setups;
    else if ((nspire_os_wanted & OS_WANT_AUDIO) && !ua_attached() && port_seen) key = port_moved_at | 1u;
    else return 0;
    if (key == burst_done_key) return 0;
    /* ours (branch fe/usbdrive): the port's change was a USB drive the drive driver took: the OS has enumerated what
     * came, so no burst for its offer (it would stand the game still 2 s for an adapter that is not there; one on a
     * hub beside the drive still gets the OS's ticks as service_wanted asks, DISCOVER_MS) */
    if (!(key & 0x80000000u) && usbsound_port_taken && usbsound_port_taken()) return 0;
    if (key != burst_key_said) {
        burst_key_said = key;
        nspire_osd_message(s == UA_SETUP || s == UA_READY ? "USB sound: setting the adapter up..." : "USB: connecting...");
        return 0;
    }
    burst_done_key = key;
    uint32_t t0 = nspire_ticks(), n = 0;
    const char *why = "2 s";
    /* review-fe3 F2, F3 (the donor's come-up burst, nspire_usbpad_glue.c:4189-4202, 4219): a new key press ends it,
     * the port going empty ends it, and BURST_SLEEPS bounds it should the timer stop (2 s at the CX's 2.98 ms tick;
     * the CX II's 10 ms tick gives ~200 within the 2 s) */
    int held = keys_raw_down();
    while (nspire_ticks() - t0 < MS_TICKS(BURST_MS)) {
        if (n >= BURST_SLEEPS) { why = "its sleeps' cap"; break; }
        if (!os_sleep_counted()) { why = "a refused sleep"; break; }
        n++;
        int now_s = ua_state(), down = keys_raw_down();
        if (key & 0x80000000u ? now_s != UA_SETUP : now_s != UA_WAITING && now_s != UA_GONE && now_s != UA_STOPPED) {
            why = "the state moved on";
            break;
        }
        if (down && !held) { why = "a key"; break; }
        held = down;
        if (nspire_usb_plugged() <= 0) { why = "the port went empty"; break; }
    }
    st.bursts++;
    nspire_link_log("sound: OS time in one burst: %u ticks, %u ms, state %s, ended by %s", (unsigned) n,
                    (unsigned) ((nspire_ticks() - t0) * 1000 / NSPIRE_TICK_HZ), ua_state_name(ua_state()), why);
    return 1;
}

static int os_time(uint32_t due, int game)
{
    uint32_t now, since, spare;
    if (!initialized || !(nspire_os_wanted & OS_WANT_AUDIO)) return 0;
    ring_sample();
    if (game && burst()) {
        usbsound_poll();   /* a READY adapter streams now, not a frame later */
        return 2;          /* (review-fe3 F6: the caller resets its pacing after this stop) */
    }
    now = nspire_ticks();
    spare = (int32_t) (due - now) > 0 ? due - now : 0;
    note_completions(now);
    if (by_windows() && serve_queue(since_served(now), spare + OS_ROOM, spare + OS_ROOM)) return 1;
    check_stall();
    since = nspire_os_since_sleep();
    if (since + OS_ROOM >= away_limit()) return os_sleep_counted();
    return 0;
}

int usbsound_os_time(uint32_t due) { return os_time(due, 1); }
/* the menus' passes (60 a second: the OS gets its ticks by AWAY_MS there; no burst) */
int usbsound_menu_time(void) { return os_time(nspire_ticks(), 0); }

/* ---- An OS call with the sound going on: gpSP final/pace6 (2026-11-17), PocketSNES frontend/dev/nspire_audio.c
 * a:585-676 (nspire_audio_os_call_begin / _end / serve_ahead), the bracket its devices_save_call_begin/end and vfs.c
 * put around every call that may wait for the OS (the drive's commands: usbms_nspire.c sleeps in the OS for each
 * transfer). The CPU's interrupts are on for the call (the adapter's completions run in it as in a window, the
 * keypad line kept off), so the ring plays on through it; should it run dry, its newest FADE_FRAMES were faded out
 * first: put back as they were if the call ended before the USB task reached them, else the stream starts again
 * primed (ours: discard and prime, usbsound_poll's own rule). serve_ahead: the queue served now if it would not
 * last ms more (the donor's serve_queue with that horizon). The donor's fade-in of the next sound is not taken: this
 * file's stream starts every discontinuity from a primed ring (DEVNOTES F2). */
#define FADE_FRAMES 96                 /* 2 ms at 48 kHz */
static int16_t fade_kept[FADE_FRAMES * 2];
static uint32_t fade_from, os_call_t0;
static unsigned fade_n;
static int fading;

static int16_t *ring_frame(uint32_t at) { return &output.buf[(at & (RING_FRAMES - 1)) * 2]; }

int usbsound_os_call_begin(uint32_t *cpsr)
{
    if (!initialized || !output_mem || !streaming() || stalled) return 0;
    fading = 0;
    if (!idle_now && primed && output.cleared_seq == output.clear_seq) {
        uint32_t used = ring_used(&output);
        fade_n = used < FADE_FRAMES ? used : FADE_FRAMES;
        fade_from = output.wr - fade_n;
        for (unsigned i = 0; i < fade_n; i++) {
            int16_t *f = ring_frame(fade_from + i);
            int32_t g = (int32_t) (fade_n - 1 - i);
            fade_kept[2 * i] = f[0];
            fade_kept[2 * i + 1] = f[1];
            f[0] = (int16_t) (f[0] * g / (int32_t) fade_n);
            f[1] = (int16_t) (f[1] * g / (int32_t) fade_n);
        }
        fading = fade_n > 0;
    }
    st.os_calls++;
    nspire_os_keypad_keep_off();
    os_call_t0 = nspire_ticks();
    *cpsr = nspire_irqs_unmask();
    return 1;
}

void usbsound_os_call_end(int began, uint32_t cpsr)
{
    uint32_t now;
    if (!began) return;
    nspire_irqs_restore(cpsr);
    nspire_os_after_os_time();
    now = nspire_ticks();
    st.os_call_ticks += now - os_call_t0;
    if (completions_now() != comp_last) served_at = now;
    note_completions(now);
    if (!fading || !output_mem) return;
    fading = 0;
    if ((int32_t) (output.rd - fade_from) <= 0) {   /* not reached: as it was */
        for (unsigned i = 0; i < fade_n; i++) {
            int16_t *f = ring_frame(fade_from + i);
            f[0] = fade_kept[2 * i];
            f[1] = fade_kept[2 * i + 1];
        }
        return;
    }
    /* it played into the faded end: the rest of the call was silence; primed again */
    st.os_call_dry++;
    discard();
}

void usbsound_serve_ahead(unsigned ms)
{
    uint32_t now, h;
    if (!initialized || !(nspire_os_wanted & OS_WANT_AUDIO) || !by_windows()) return;
    now = nspire_ticks();
    note_completions(now);
    h = MS_TICKS(ms) + OS_ROOM;   /* (the donor adds its measured work peak: no such measure here) */
    (void) serve_queue(since_served(now), h, h);
}

int usbsound_ring_ms(void)
{
    if (!initialized || !output_mem || !streaming() || stalled || idle_now || !primed || !rate) return -1;
    return (int) ((uint64_t) ring_used(&output) * 1000u / rate);
}

uint32_t usbsound_write(const int16_t *lr, uint32_t frames)
{
    if (!initialized || !streaming() || !playing_wanted || !rate) { st.dropped += frames; return 0; }
    ring_sample();
    uint32_t used = ring_used(&output), high = rate * USBSOUND_HIGH_MS / 1000, n = frames;
    if (used >= high) n = 0;
    else if (used + n > high) n = high - used;
    n = ring_put(&output, lr, n);
    st.written += n;
    st.dropped += frames - n;
    return n;
}

void usbsound_enable(int on) { sound_enabled = on != 0; }

void usbsound_play(int on)
{
    if (on == playing_wanted) return;
    playing_wanted = on;
    if (!on) discard();
}

uint32_t usbsound_rate(void) { return initialized && (streaming() || ua_state() == UA_READY) ? rate : 0; }
uint32_t usbsound_queued(void) { return initialized && output_mem ? ring_used(&output) : 0; }

int usbsound_status(void)
{
    if (!initialized) return start_status ? USND_ERROR : USND_OFF;
    switch (ua_state()) {
    case UA_SETUP: return USND_SETUP;
    case UA_READY: return USND_READY;
    case UA_STREAMING: return idle_now ? USND_READY : USND_PLAYING;
    case UA_FAILED: return USND_ERROR;
    default: return in_before ? USND_REPLUG : USND_NO_ADAPTER;
    }
}

const char *usbsound_text(void)
{
    const struct ua_desc *d;
    switch (usbsound_status()) {
    case USND_OFF: return "Sound driver off";
    case USND_ERROR:
        if (!initialized) return text;
        snprintf(text, sizeof text, "Error: %s", failed_text());
        return text;
    case USND_NO_ADAPTER: return "No USB audio adapter";
    case USND_REPLUG: return "Unplug the OTG adapter and plug it in again";   /* review-usbdrive 9: a hub may hold it */
    case USND_SETUP: return "Adapter found, setting up...";
    default: break;
    }
    d = ua_desc();
    snprintf(text, sizeof text, "%s %04x:%04x, %u Hz", usbsound_status() == USND_PLAYING ? "Playing:" : "Adapter",
             d->vid, d->pid, (unsigned) rate);
    return text;
}

void usbsound_stats(struct usbsound_stats *s)
{
    struct ua_counters c;
    *s = st;
    if (initialized) {
        ua_counters(&c);
        s->completions = c.completions;
        s->frames_ok = c.frames_ok;
        s->underrun_frames = c.underrun_frames;
        s->starved = c.starved;
    }
}

/* The calculator under the device layer, on the PC (make pc, SOUND=1): the OS's sleeps on a 10 ms grid of virtual
 * time, the CPU's interrupt windows, the USB port's registers as a plugged adapter makes them read, the exit's
 * budget, and a USB audio adapter behind the nspire-usbaudio driver's ua_* calls. The adapter is PocketSNES
 * frontend/devices_host_audio.c (f166d34) adapted: UA_NX transfers of UA_NF one-millisecond packets queued back to
 * back on the wire, each completing when its last packet is out; completions only in the OS's time (a sleep or an
 * interrupt window), each refilling its transfer from the ring with the driver's own pcm.c (packet sizes by
 * pkt_next, pcm_write; silence when the ring runs short: an underrun) and queuing it after the last; a completion that
 * finds nothing else queued is a gap on the wire. Added here: the OS's resources the driver holds (registered,
 * pipe open, transfers allocated, transfers queued, callbacks inside), so a test can say a quit left none; a set-up
 * that takes OS sleeps (the tree busy meanwhile); a stuck callback (a shutdown that cannot finish); the stream's
 * content (the frames taken from the ring, raw) beside the wire's WAV.
 *
 * Script lines (platform_host.c passes "audio ..." here):
 *   audio plug RATE        an adapter on the port (offered only if the driver is registered: TI's OS)
 *   audio unplug           out (a detach at the next OS sleep)
 *   audio cable 1|0        a computer's cable (the device's end) in or out
 *   audio plugdead         a device at the host's end that no driver takes (never offered)
 *   audio keyafter N       a key goes down N OS sleeps from now (keys_raw_down; "audio keyup" lets go)
 *   audio unplugafter N    pulled out N OS sleeps from now (inside a burst)
 *   audio abort            devices_abort() (the abort wrap's USB stop), then the run goes on
 *   audio clockstop 1|0    the timer stands still under the OS's sleeps (a burst's sleep cap)
 *   audio stall MS         it takes no packets for MS
 *   audio stuck 0|1        a callback stays inside the program (ua_shutdown can't retire)
 *   audio fail             the next set-up fails at S_CHOOSE (an unsupported device)
 *   audio busy 1|0         a callback stays inside the OS (ua_busy): the USB tree is busy until 0 (the fast CPU's
 *                          marker writes that are skipped rather than forced, review-fejit 5)
 *   audio wav FILE         the wire into FILE (16-bit stereo at the adapter's rate, gaps as silence)
 *   audio raw FILE         the frames the device took from the ring, raw s16 stereo
 *   audio log              one line of counters into the test log
 *   audio staledev 1|0     the adapter's device pointer stale (another structure: review-usbdrive2 N11)
 *
 * The USB drive (branch fe/usbdrive): nspire-usbms's own pretend drive (third_party/nspire-usbms/tests/fake_drive.c:
 * Bulk-Only Transport and SCSI over a disk image, its faults) under the real msc.c, usbms.c and msfs, through gpSP's
 * nspire_drive.c, as PocketSNES's devices_host.c builds it. Here the OS's side: the drive is offered DRIVE_OFFER_SLEEPS
 * of its ticks after the plug (as the adapter's 30; "drive late N"), never when it was in before the driver registered
 * (fake_drive.c's rule: the OS enumerated it with no driver); every bulk transfer costs the OS's time the
 * calculator's usbms_nspire.c sleeps for it (one OS sleep, one more per 32 KB, plus "drive slow MS"); a sound
 * adapter beside it on a hub streams on in those sleeps. Script lines:
 *   drive plug PATH        PATH a disk image, or a folder (a FAT32 image of it is made at PATH.img, as PocketSNES's)
 *   drive pull             pulled out (every command after it: gone)
 *   drive pullat N         pulled out at its Nth command from now (fake_drive.c's gone_after)
 *   drive pullread N       pulled out as the game's Nth ROM read from the drive begins (romsrc_drive_reads)
 *   drive late N           a drive plugged from now on is offered after N OS sleeps (default 20)
 *   drive slow MS          every transfer MS more
 *   drive error N          every Nth READ fails once with a medium error (fake_drive.c's medium_error_every)
 *   drive stall            it stops answering (not pulled out): every transfer times out until replugged
 *   drive protect 1|0      its write-protect switch
 *   drive syncfail 1|0     fail the next cache sync and optionally write-protect the drive afterward
 *   drive syncpass N       let the next N cache syncs succeed before drive syncfail triggers
 *   drive layout unknown   the port's registers read in a layout neither the CX II's nor the CX's (before the start)
 *   drive nomem 1|0        the drive's transfer memory refused (its opening: "not enough memory")
 *   drive log              its counters into the test log
 * and on the command line (platform_host.c): --usb PATH plugged once the driver registered, --usb-before PATH plugged
 * before the start (never offered: "unplug it and plug it in again"). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "dev_compat.h"
#include "dev_quiet.h"
#include "nspire_exit.h"
#include "nspire_os.h"
#include "pcm.h"
#include "platform.h"
#include "ua_os.h"
#include "usbsound.h"
#include "nspire_drive.h"
#include "romsrc.h"
#include "usbms_platform.h"
#include "tests/fake_drive.h"
#define USBSHIM_TEST 1
#include "usbshim_hub.h"
#include <sys/stat.h>

void platform_host_advance(uint32_t ticks);   /* platform_host.c: virtual time on */

/* ---------------------------------------------------------------- the timer, keys ---- */
u32 nspire_ticks(void) { return platform_ticks(); }
int nspire_timer_runs(void) { return 1; }
void nspire_timer_log_text(char *t, u32 n) { snprintf(t, n, "timer: the PC's virtual clock"); }
int nspire_timer_clock_text(char *t, u32 n) { snprintf(t, n, "clock: the PC's"); return 1; }
void nspire_timer_hand_back(void) {}
u32 nspire_rtc_seconds(void) { return platform_ticks() / TICK_HZ; }
void nspire_wait_until(u32 t) { platform_wait_until(t); }
static uint32_t key_at_sleep = ~0u, sleeps_now;   /* "audio keyafter N": a key goes down N OS sleeps from now */
int keys_raw_down(void) { return platform_any_key_down() || sleeps_now >= key_at_sleep; }

/* ---------------------------------------------------------------- the adapter ---- */
#define U_MS 32768ull                    /* the clock's unit: ticks x 1000; a ms is 32768 of them */
static uint64_t now_u(void) { return (uint64_t) platform_ticks() * 1000u; }

static int cable, registered, plugged, offered, offer_sleeps, state = UA_OFF, setup_sleeps, stuck, fail_next, pipe_open, xfers;
static uint32_t rate = 48000, probes;
static uint64_t stall_until;
static struct ring *ring;
static unsigned volume = 256;
static int idle;
static struct pkt_sched sched;
static struct ua_desc desc;
static struct ua_osinfo osinfo;
static struct ua_counters cnt;
static uint64_t ends[UA_NX];
static unsigned nq;
static uint64_t wire_end;
static FILE *wav, *raw;
static char wav_path[512];
static uint32_t wav_bytes, raw_frames;
static unsigned windows, windows_served, sleeps;
static uint32_t stream_completions;
static unsigned fail_step;

static uint64_t xfer_u(void) { return (uint64_t) UA_NF * U_MS; }
static void put_le(uint8_t *p, uint32_t v, int n) { for (int i = 0; i < n; i++) p[i] = (uint8_t) (v >> (8 * i)); }

static void wav_header(void)
{
    uint8_t h[44];
    memcpy(h, "RIFF", 4); put_le(h + 4, 36 + wav_bytes, 4); memcpy(h + 8, "WAVEfmt ", 8);
    put_le(h + 16, 16, 4); put_le(h + 20, 1, 2); put_le(h + 22, 2, 2); put_le(h + 24, rate, 4);
    put_le(h + 28, rate * 4, 4); put_le(h + 32, 4, 2); put_le(h + 34, 16, 2);
    memcpy(h + 36, "data", 4); put_le(h + 40, wav_bytes, 4);
    fseek(wav, 0, SEEK_SET);
    fwrite(h, 1, sizeof h, wav);
    fseek(wav, 0, SEEK_END);
}

static void wav_out(const uint8_t *b, unsigned bytes)
{
    if (!wav_path[0]) return;
    if (!wav) {
        if (!(wav = fopen(wav_path, "wb"))) { wav_path[0] = 0; return; }
        wav_bytes = 0;
        wav_header();
    }
    fwrite(b, 1, bytes, wav);
    wav_bytes += bytes;
}

static void wav_silence(unsigned frames)
{
    static const uint8_t z[256];
    while (frames) {
        unsigned n = frames > 64 ? 64 : frames;
        wav_out(z, n * 4);
        frames -= n;
    }
}

/* ua_os.c refill: a transfer's packets from the ring */
static void refill(int primer)
{
    static const struct dev_fmt stereo = { 2, 2, 0 };
    int16_t lr[2 * 200];
    uint8_t out[4 * 200];
    for (unsigned f = 0; f < UA_NF; f++) {
        unsigned n = pkt_next(&sched), got = 0, b;
        if (!primer && ring) {
            got = ring_get(ring, lr, n);
            if (got && raw) fwrite(lr, 4, got, raw);
            raw_frames += got;
            if (got < n) {
                cnt.underrun_pkts++;
                cnt.underrun_frames += n - got;
            }
        }
        b = pcm_write(&stereo, lr, got, volume, out);
        b += pcm_silence(&stereo, n - got, out + b);
        wav_out(out, b);
    }
    cnt.queued_frames += UA_NF;
}

static void queue_one(uint64_t now, int primer)
{
    uint64_t at = wire_end;
    if (at < now + 4 * U_MS) {
        if (at && nq == 0 && cnt.completions > stream_completions + 1) {
            uint64_t gap = now + 4 * U_MS - at;
            cnt.starved++;
            wav_silence((unsigned) (gap * rate / (U_MS * 1000)));
        }
        at = now + 4 * U_MS;
    }
    refill(primer);
    wire_end = at + xfer_u();
    ends[nq++] = wire_end;
}

static void detach(void)
{
    state = UA_GONE;
    nq = 0;
    wire_end = 0;
    pipe_open = 0;
    xfers = 0;
    idle = 0;   /* ua_os.h: a detach clears idle */
}

/* The OS's USB task (a sleep) or its interrupt (a window): the attach and detach in sleeps only; completions in both */
static void drive_os_time(void);
static void sleepy_tick(void);   /* review-usbdrive 9 (TI's sleep, below) */
static int sleepy_blocks(void);
static void os_time(int sleep)
{
    uint64_t now = now_u();
    if (!sleep) windows++;
    else sleeps++;
    if (sleep) { sleepy_tick(); drive_os_time(); }
    if (sleep && registered) {
        if (!plugged && (state == UA_SETUP || state == UA_READY || state == UA_STREAMING || state == UA_FAILED)) detach();
        /* TI's OS offers a device only after its debounce, reset and descriptors: OFFER_SLEEPS of its ticks after the
         * plug (review-fe2 N1: at 1 frame a second those ticks are what was missing) */
        if (plugged && offered && sleepy_blocks()) {}   /* (review-usbdrive 9: a sleeping hub or transceiver: not seen) */
        else if (plugged && offered && offer_sleeps < 30 && (state == UA_WAITING || state == UA_GONE || state == UA_STOPPED))
            offer_sleeps++;
        else if (plugged && offered && (state == UA_WAITING || state == UA_GONE || state == UA_STOPPED)) {
            state = UA_SETUP;
            setup_sleeps = 0;
            probes++;
        } else if (state == UA_SETUP && ++setup_sleeps >= 20) {   /* ~200 ms of the OS's control transfers */
            memset(&desc, 0, sizeof desc);
            desc.vid = 0x0d8c;
            desc.pid = 0x0014;
            desc.rate = rate;
            if (fail_next) {
                fail_next = 0;
                state = UA_FAILED;
                fail_step = S_CHOOSE;
            } else {
                desc.chosen = 0;
                state = UA_READY;
                pipe_open = 1;
                xfers = UA_NX;
            }
        }
    }
    if (state != UA_STREAMING || now < stall_until) return;
    int served = 0;
    while (nq && ends[0] <= now) {
        for (unsigned i = 1; i < nq; i++) ends[i - 1] = ends[i];
        nq--;
        cnt.completions++;
        cnt.frames_ok += UA_NF;
        served = 1;
        if (!idle) queue_one(now, 0);
    }
    while (served && !idle && nq < UA_NX) queue_one(now, 0);
    if (served && !sleep) windows_served++;
}

int ua_init(void)
{
    registered = 1;
    state = UA_WAITING;
    cnt.min_queued_ms = 0xFFFFFFFFu;
    return 0;
}
const char *ua_init_text(void) { return "the PC's model"; }
int ua_state(void) { return state; }
int ua_attached(void) { return state == UA_SETUP || state == UA_READY || state == UA_STREAMING || state == UA_FAILED; }
int ua_owns_usb(void) { return ua_attached() || pipe_open || xfers || stuck; }
static int busy_held;
int ua_busy(void) { return busy_held || (state == UA_SETUP && setup_sleeps < 5); }   /* the attach's requests inside the OS */
void ua_failure(unsigned *step, unsigned *status) { *step = fail_step; *status = 0; }
const struct ua_desc *ua_desc(void) { return &desc; }
const struct ua_osinfo *ua_osinfo(void) { return &osinfo; }
void ua_set_volume(unsigned v) { volume = v > 256 ? 256 : v; }
void ua_set_pause(int p) { (void) p; }
void ua_set_idle(int i)
{
    if (idle && !i && state == UA_STREAMING && !nq) {
        /* ua_os.h: the resume drops all but the newest UA_NX * UA_NF ms, queues one transfer of silence */
        if (ring) ring_drop_older(ring, rate * UA_NX * UA_NF / 1000);
        stream_completions = cnt.completions;
        queue_one(now_u(), 1);
    }
    idle = i != 0;
}
int ua_idle(void) { return idle && !nq; }
void ua_set_frame_clock(uint32_t a) { (void) a; }
int ua_take_event(struct ua_event *e) { (void) e; return 0; }
uint32_t ua_events_lost(void) { return 0; }
void ua_counters(struct ua_counters *c) { *c = cnt; c->inflight = nq; }
void ua_counters_reset_min(void) { cnt.min_queued_ms = 0xFFFFFFFFu; }
uint32_t ua_seen_probes(void) { return probes; }
const char *ua_state_name(int s)
{
    static const char *const n[] = { "off", "waiting", "setup", "ready", "streaming", "failed", "gone", "stopped" };
    return s >= 0 && s < 8 ? n[s] : "?";
}
const char *ua_step_name(unsigned s) { return s == S_CHOOSE ? "choose" : "step"; }
const char *ua_status_name(unsigned s) { (void) s; return "status 0"; }

int ua_start(struct ring *r)
{
    if (state != UA_READY) return 1;
    ring = r;
    pkt_init(&sched, rate);
    nq = 0;
    wire_end = 0;
    state = UA_STREAMING;
    stream_completions = cnt.completions;
    if (!idle) queue_one(now_u(), 1);   /* UA_START_ONE: the first transfer alone, silence */
    return 0;
}

void ua_stop(void (*sleep_tick)(void))
{
    (void) sleep_tick;
    if (state == UA_STREAMING || state == UA_READY || state == UA_FAILED) state = UA_STOPPED;
    nq = 0;
    wire_end = 0;
    pipe_open = 0;
    xfers = 0;
}

int ua_shutdown(void (*sleep_tick)(void))
{
    ua_stop(sleep_tick);
    if (stuck) return 1;   /* a callback inside: the caller sleeps and retries (bounded by it) */
    registered = 0;
    state = UA_OFF;
    ring = NULL;
    return 0;
}

int ua_queue_ms(int *ahead, int *head)
{
    uint64_t now = now_u();
    if (state != UA_STREAMING || idle || !nq) return 0;
    *ahead = (int) (((int64_t) wire_end - (int64_t) now) / (int64_t) U_MS);
    *head = (int) (((int64_t) ends[0] - (int64_t) now) / (int64_t) U_MS);
    return 1;
}
int ua_queue_not_done(void) { return 0; }

/* ---------------------------------------------------------------- the OS ---- */
unsigned nspire_os_wanted;
void (*nspire_os_sleep_guard)(void);
static uint32_t last_wake;
#define OS_TICK (TICK_HZ / 100)

static int clock_stopped;
static uint32_t unplug_at_sleep = ~0u;   /* "audio unplugafter N" */   /* "audio clockstop 1": the timer stands still (the OS's sleeps still come) */
static int sleep_held;
static uint32_t sleeps_held_n;
void nspire_os_sleep_hold(int on) { sleep_held = on; }
uint32_t nspire_os_sleeps_held(void) { return sleeps_held_n; }
int nspire_os_sleep(void)
{
    uint32_t now = platform_ticks(), next = (now / OS_TICK + 1) * OS_TICK;
    if (sleep_held) { sleeps_held_n++; return 0; }
    if (nspire_os_sleep_guard) nspire_os_sleep_guard();
    sleeps_now++;
    if (sleeps_now >= unplug_at_sleep) { unplug_at_sleep = ~0u; plugged = offered = 0; platform_log("fake usb: pulled out (in a sleep)"); }
    if (!clock_stopped) platform_host_advance(next - now);
    last_wake = platform_ticks();
    os_time(1);
    return 1;
}
int nspire_os_sleep_before(uint32_t deadline)
{
    uint32_t now = platform_ticks(), next = (now / OS_TICK + 1) * OS_TICK;
    if ((int32_t) (deadline - next) <= 0) return 0;
    return nspire_os_sleep();
}
uint32_t nspire_os_since_sleep(void) { return platform_ticks() - last_wake; }
/* the near sleep (nspire_os.c): a sleep only when the OS's next tick is within max_wait */
uint32_t nspire_os_near_wait(uint32_t since, uint32_t from, uint32_t until)
{
    uint32_t w = OS_TICK / 10 < 16 ? 16 : OS_TICK / 10;
    if (until > from && since > from) w += (OS_TICK / 2) * ((since > until ? until : since) - from) / (until - from);
    return w;
}
int nspire_os_sleep_near(uint32_t max_wait)
{
    uint32_t now = platform_ticks(), next = (now / OS_TICK + 1) * OS_TICK;
    return next - now <= max_wait ? nspire_os_sleep() : 0;
}
uint32_t nspire_os_sleeps(void) { return sleeps; }
void host_os_irq_window(void) { os_time(0); }
int nspire_os_keypad_keep_off(void) { return 0; }
void nspire_os_after_os_time(void) {}
static int drive_in;   /* the pretend drive is on the port (offered or not) */
static int layout_unknown;   /* "drive layout unknown": the port's register layout neither the CX II's nor the CX's */
/* review-usbdrive 9: TI's sleep of what nobody uses ("os sleepy", the model further down): the OTG adapter itself and
 * a hub on it are things of their own there */
static int sleepy, otg, hub;
static void root_changed(int was);
uint32_t host_usb_reg_read(uint32_t addr);
static int root_occupied(void) { return hub || drive_in || plugged; }
/* --port-flap: the controller unreadable (the calculator: its block powered down, nspire_os.c's usb_kind 0 or OTGCSR
 * 0: nspire_usb_plugged -1, the bits 0) in every other 133 ms while nothing is at the host's end, as a CX II
 * read it with no USB device (a calculator run, fe/usbfix); a computer's cable (the device's end) flaps the same */
static int port_flap;
void dev_host_port_flap(void) { port_flap = 1; }
static int unreadable_now(void)
{
    return port_flap && !plugged && !drive_in && !(sleepy && (otg || hub)) && (platform_ticks() / (TICK_HZ * 133 / 1000)) % 2 == 0;
}
int nspire_usb_plugged(void)
{
    if (unreadable_now()) return -1;
    return plugged || cable || drive_in || (sleepy && (otg || hub));
}
/* a CX II's FOTG210: at the host's end with the adapter or a drive (on a hub: both); a computer's cable is the
 * device's end (OTGCSR bit 5); the sleepy model: from its registers as nspire_os.c reads the calculator's */
uint32_t nspire_usb_bits(void)
{
    if (unreadable_now()) return 0;
    uint32_t b = plugged || drive_in ? 0x20000001u : cable ? 0x20000021u : 0;
    if (sleepy && nspire_usb_plugged())
        b = 0x20000000u | (host_usb_reg_read(0xB0000080u) >> 16 & 0x3F) | (host_usb_reg_read(0xB0000030u) & 5) << 8;
    return layout_unknown && b ? b & ~0x30000000u : b;
}
int nspire_usb_kind(void) { return 2; }
int nspire_usb_gated(void) { return 0; }

/* ---------------------------------------------------------------- the exit ---- */
static int exiting, usb_on, timed_out;
static uint32_t exit_t0, usb_t0;
void nspire_exit_begin(void) { if (!exiting) { exiting = 1; exit_t0 = platform_ticks(); nspire_usb_quiet_exit(); } }
void nspire_exit_step(const char *name) { platform_log("exit step: %s", name); }
void nspire_exit_trail(const char *what) { platform_log("exit trail: %s", what); }
void nspire_exit_trail_check(void) {}
const char *nspire_exit_trail_last_run(void) { return ""; }
void nspire_exit_usb_begin(void) { usb_on = 1; usb_t0 = platform_ticks(); platform_log("exit: the USB shutdowns begin"); }
unsigned nspire_exit_usb_left_ms(void)
{
    uint32_t ms = (uint32_t) ((uint64_t) (platform_ticks() - usb_t0) * 1000 / TICK_HZ);
    return !usb_on ? EXIT_USB_MS : ms >= EXIT_USB_MS ? 0 : EXIT_USB_MS - ms;
}
void nspire_exit_usb_end(void) { usb_on = 0; platform_log("exit: the USB shutdowns done"); }
void nspire_exit_usb_timed_out(const char *step)
{
    if (timed_out) return;
    timed_out = 1;
    platform_log("exit: USB shutdown timed out at %s: the calculator restarts", step);
}

/* platform_host.c's main, after devices_quit: what the OS still holds, and the device log written as the
 * calculator's hand-back writes it */
void dev_host_exit_report(void)
{
    if (wav) { wav_header(); fclose(wav); wav = NULL; }
    if (raw) { fclose(raw); raw = NULL; }
    unsigned busy, forced, busy_writes;
    dev_quiet_counts(&busy, &forced, &busy_writes);
    platform_log("fake usb at exit: registered %d pipes %d transfers %d queued %u callbacks %d", registered, pipe_open,
                 xfers, nq, stuck);
    platform_log("sound ring at exit: %d", usbsound_ring_held());
    platform_log("drive at exit: driver %s, attached %u, holds %u bytes", nspire_drive_state() == DRIVE_OFF ? "stopped" : "running",
                 (unsigned) usbms_platform_attached(), (unsigned) nspire_drive_mem_held());
    platform_log("usb quiet at exit: busy %u, went ahead %u, writes while busy %u", busy, forced, busy_writes);
    nspire_link_exit_close("exit: the PC's model (no hand-back)");
}

/* ---------------------------------------------------------------- the USB drive ---- */
#define DRIVE_OFFER_SLEEPS 20
static char drive_image[1100], usb_later[1100];
static int drive_offer_left = -1, drive_late = DRIVE_OFFER_SLEEPS, usb_later_set;
static uint32_t drive_slow_ms, drive_pull_read, drive_transfers, drive_bulk_bytes, drive_pulls;
unsigned nspire_drive_os_callbacks(void) { return 0; }   /* (nspire_drive_os.c's: no callback inside, the fake is synchronous) */

static int driver_registered(void) { return nspire_drive_state() != DRIVE_OFF; }

/* A folder: a FAT32 image of it at PATH.img, made anew (PocketSNES devices_host.c drive_image_of; truncated to 0 and
 * grown rather than removed); a file: that image. 0 when there is none. */
static int drive_image_of(const char *path, char *image, size_t size)
{
    struct stat st;
    char cmd[4000];
    size_t n;
    if (stat(path, &st) != 0) return 0;
    if (!S_ISDIR(st.st_mode)) { snprintf(image, size, "%s", path); return 1; }
    n = strlen(path);
    while (n > 1 && path[n - 1] == '/') n--;
    snprintf(image, size, "%.*s.img", (int) n, path);
    /* 64 MB and a fifth more than is in it (FAT32 with 512-byte clusters wants 33 MB at least); UTF-8 names */
    snprintf(cmd, sizeof cmd,
             "set -e; img='%s'; dir='%.*s'; kb=$(du -sk \"$dir\" | cut -f1); truncate -s 0 \"$img\"; "
             "truncate -s $(( kb * 1229 + 64 * 1024 * 1024 )) \"$img\"; mkfs.vfat -F 32 -s 1 -n NDSDRIVE \"$img\" >/dev/null; "
             "if [ -n \"$(ls -A \"$dir\")\" ]; then LC_ALL=C.UTF-8 MTOOLS_SKIP_CHECK=1 mcopy -s -i \"$img\" \"$dir\"/* ::/; fi",
             image, (int) n, path);
    if (system(cmd) != 0) { platform_log("fake drive: couldn't make the image of %s", path); return 0; }
    return 1;
}

static void drive_attach_now(void)
{
    drive_offer_left = -1;
    fake.stall = 0;
    fake.gone_after = 0;
    if (fake_plug(drive_image) != 0) { platform_log("fake drive: can't open %s", drive_image); drive_in = 0; return; }
    platform_log("fake drive: offered and attached (%s)", usbms_platform_attached() ? "the driver took it" : "no driver");
}

static void sleepy_before(void);
static void drive_plug(const char *path, int before_start)
{
    if (!drive_image_of(path, drive_image, sizeof drive_image)) return;
    int was = root_occupied();
    drive_in = 1;
    if (before_start) sleepy_before();
    else root_changed(was);
    if (before_start || !driver_registered() || !drive_late) {
        /* (no driver: fake_plug opens the image and attaches nothing: the OS enumerated it without us) */
        drive_attach_now();
        platform_log("fake drive: plugged in%s", driver_registered() ? "" : " before the driver registered (never offered)");
        return;
    }
    drive_offer_left = drive_late;
    platform_log("fake drive: plugged in, offered after %d OS sleeps", drive_late);
}

static void drive_pull(const char *why)
{
    if (!drive_in) return;
    fake_unplug();
    drive_in = 0;
    drive_offer_left = -1;
    drive_pulls++;
    platform_log("fake drive: pulled out (%s)", why);
    root_changed(1);
}

/* each OS sleep: a plug's offer comes after its sleeps; --usb's drive once the driver registered */
static void drive_os_time(void)
{
    if (usb_later_set && driver_registered()) { usb_later_set = 0; drive_plug(usb_later, 0); }
    if (drive_offer_left > 0 && !sleepy_blocks() && --drive_offer_left == 0) drive_attach_now();
}

void dev_host_usb(const char *path, int before_start)
{
    if (before_start) drive_plug(path, 1);
    else { snprintf(usb_later, sizeof usb_later, "%s", path); usb_later_set = 1; }
}

/* the transport under usbms.c (-Wl,--wrap=usbms_platform_transport): fake_drive.c's, each transfer costing the OS's
 * time the calculator's usbms_nspire.c t_bulk sleeps for its completion */
const msc_transport_t *__real_usbms_platform_transport(void);
static msc_transport_t wrapped;
static int wrap_bulk(void *ctx, int in, void *buf, uint32_t len, uint32_t *done)
{
    const msc_transport_t *t = __real_usbms_platform_transport();
    if (drive_pull_read && romsrc_drive_reads() >= drive_pull_read) {
        drive_pull_read = 0;
        drive_pull("at the game's ROM read");
    }
    int r = t->bulk(t->ctx, in, buf, len, done);
    drive_transfers++;
    drive_bulk_bytes += *done;
    for (uint32_t k = 0; k <= len / 32768u; k++) (void) nspire_os_sleep();
    if (drive_slow_ms) platform_host_advance(drive_slow_ms * TICK_HZ / 1000);
    if (drive_in && !usbms_platform_attached() && drive_offer_left < 0) {   /* fake_drive.c's gone_after pulled it */
        drive_in = 0;
        drive_pulls++;
        platform_log("fake drive: pulled out (its command count)");
    }
    return r;
}
static void wrap_sleep(void *ctx, int ms)
{
    const msc_transport_t *t = __real_usbms_platform_transport();
    t->sleep_ms(t->ctx, ms);
    for (int n = 0; n < ms; n += 10) (void) nspire_os_sleep();   /* (usbms_nspire.c t_sleep_ms: a sleep a 10 ms) */
}
const msc_transport_t *__wrap_usbms_platform_transport(void)
{
    const msc_transport_t *t = __real_usbms_platform_transport();
    wrapped = *t;
    wrapped.bulk = wrap_bulk;
    wrapped.sleep_ms = wrap_sleep;
    return &wrapped;
}

/* "drive nomem 1": the drive's transfer memory can't be had (-Wl,--wrap=usbms_platform_mem_take): an attached drive
 * is not opened for lack of memory (usbms_no_memory, DRIVE_NOMEM) */
static int drive_nomem;
static unsigned drive_mem_refused;
int __real_usbms_platform_mem_take(void);
int __wrap_usbms_platform_mem_take(void)
{
    if (drive_nomem) { drive_mem_refused++; return -1; }
    return __real_usbms_platform_mem_take();
}

/* ---------------------------------------------------------------- TI's sleep of what nobody uses ---- */
/* review-usbdrive 9: the OS as gpSP read TI's code (gpSP 70e9ce2 DEVNOTES "Hub 2", its host_usbpad.c "pad sleepy on"):
 * with the model on, a bus on which no driver uses a device (an empty OTG adapter, an empty hub, a hub whose last used
 * device left, a device no driver takes) is suspended SLEEP_MS later: the controller stopped, the port suspended, the
 * transceiver asleep (register 0x40 bit 8), a hub's status pipe closed (what is plugged into it is never seen). When
 * the suspended device leaves nothing resumes the port: the next device on the port is reset onto the sleeping
 * transceiver and stays "connected, not enabled", never offered, until the OTG adapter comes out (or the transceiver
 * was woken before it came: then the controller resumes and it is offered). What was in before the start was
 * enumerated at the home screen and suspended there. The awake patch (usbshim_awake_set: the three words) keeps every
 * suspend away while it is in. Registers: USBCMD, PORTSC, 0x40, OTGCSR at 0xB0000000 as nspire_usbcycle.c reads and
 * writes them (its transceiver wake, port resume and power restart run here unchanged). The hub as TI's hub driver
 * keeps it (usbshim's test hooks: its ports' bytes, the "a hub has news" flag, its explore). Script lines:
 *   os sleepy 1|0       the model on / off (default off: the earlier suites' OS never sleeps)
 *   os awake unknown    not the OS build whose code is known: no awake patch, no hub reads
 *   os log              its state into the test log
 *   os suspendport      the port suspended under its enabled device with the controller running (r19-usb's case)
 *   otg plug|pull       the OTG adapter itself (pulled: everything on it goes, the controller is set up anew)
 *   hub plug|pull       a hub on the OTG adapter (devices plugged while it is in go onto it) / out with all on it
 *   hub blip [dead]     the port's power falls 300 ms under the hub; "dead": the hub then answers nothing (the
 *                       r16 hardware log: its devices stop, the OS's explore never gets through) until a power restart
 * and on the command line --sleepy (the model on from the start: put it before --usb-before), --hub-before (a hub
 * with an adapter on it in before the start; --usb-before's drive goes onto it) and --awake-unknown (as the line). */
#define SLEEP_MS 1450                 /* gpSP DEVNOTES:7327 (1.45 s after the hub's offer, nothing else on the bus) */
#define HUB_OFFER_SLEEPS 10           /* the hub's own enumeration */
#define FOTG_PHY_SUSPEND 0x100u
static int awake_unknown, bus_susp, phy_sleep, port_stuck, before_susp, hub_susp, hub_dead, hub_ready, news, root_last;
static int idle_on, vbus_off, power_drop, fpr, susp_running, stale_dev;
static unsigned awake_mask, hub_sleeps, hub_explores, sleeps_suspended, wakes_seen;
static uint32_t idle_at, vbus_back_at;
static uint8_t hub_bytes[2];
/* the controller's "bus structure" (usbshim's test hooks take any pointer); the OTG adapter replugged builds a new
 * one (review-usbdrive3 R6: what TI does then is not known; the model takes the worse case) */
static int fake_bus_a, fake_bus_b;
static int *fake_bus = &fake_bus_a;

static int sleepy_blocks(void)
{
    if (!sleepy) return 0;
    return port_stuck || before_susp || power_drop || vbus_off || (hub && (!hub_ready || hub_susp || hub_dead));
}

/* the root port's device came or went (checked at every change and every OS sleep) */
static void root_changed(int was)
{
    (void) was;
    if (!sleepy) return;
    int now = root_occupied();
    if (now == root_last) return;
    root_last = now;
    if (now) {
        otg = 1;
        if (phy_sleep) {
            port_stuck = 1;
            bus_susp = 0;
            platform_log("fake os: a device on the port, reset onto the sleeping transceiver: connected, not enabled");
        } else {
            if (bus_susp) platform_log("fake os: a device on the port: the controller resumed");
            bus_susp = hub_susp = port_stuck = 0;
        }
        hub_sleeps = 0;
    } else {
        port_stuck = before_susp = hub_susp = hub_ready = 0;
        platform_log("fake os: the port is empty%s", phy_sleep ? " (the transceiver still asleep)" : "");
    }
    idle_on = 0;
}

static int bus_used(void)
{
    return usbms_platform_attached() || ua_attached() || drive_offer_left > 0 ||
           (plugged && offered && (state == UA_WAITING || state == UA_GONE || state == UA_STOPPED) && !sleepy_blocks());
}

/* each OS sleep (the OS's USB task) */
static void sleepy_tick(void)
{
    if (!sleepy) return;
    root_changed(root_last);
    if (vbus_off && (int32_t) (platform_ticks() - vbus_back_at) >= 0) {
        vbus_off = 0;
        platform_log("fake os: the port's power is back%s", hub_dead ? " (the hub answers nothing now)" : "");
        if (hub_dead) { fake.stall = 1; stall_until = ~0ull; }
    }
    if (hub && !port_stuck && !power_drop && hub_sleeps < HUB_OFFER_SLEEPS && ++hub_sleeps == HUB_OFFER_SLEEPS) {
        hub_ready = 1;
        platform_log("fake os: the hub is offered (the OS's hub driver has it)");
    }
    if (news && !hub_dead) news = 0;   /* (its explore task ran) */
    if (!otg || bus_susp || port_stuck || power_drop || (!awake_unknown && awake_mask == 7) || bus_used()) { idle_on = 0; return; }
    if (!idle_on) { idle_on = 1; idle_at = platform_ticks(); return; }
    if (platform_ticks() - idle_at < (uint32_t) ((uint64_t) TICK_HZ * SLEEP_MS / 1000)) return;
    bus_susp = phy_sleep = 1;
    hub_susp = hub;
    idle_on = 0;
    sleeps_suspended++;
    platform_log("fake os: nothing used the bus %u ms: suspended (the controller stopped, the transceiver asleep%s)", SLEEP_MS,
                 hub ? ", the hub's status pipe closed" : "");
}

/* --usb-before / --hub-before: enumerated at the home screen with no driver of ours and suspended there */
static void sleepy_before(void)
{
    if (!sleepy) return;
    otg = 1;
    root_last = 1;
    bus_susp = phy_sleep = before_susp = 1;
    hub_susp = hub;
    hub_ready = hub;
    hub_sleeps = HUB_OFFER_SLEEPS;
    platform_log("fake os: in before the start: enumerated with no driver of ours, suspended at the home screen");
}

static int conn(void) { return otg && root_occupied() && !power_drop; }
uint32_t host_usb_reg_read(uint32_t addr)
{
    switch (addr & 0xFFFu) {
    case 0x010: return otg && (!bus_susp || susp_running) && !power_drop ? 1u : 0u;           /* USBCMD: run */
    case 0x030:                                                                              /* PORTSC */
        if (!conn()) return 0;
        return 0x801u | (port_stuck ? 0x80u : bus_susp || susp_running ? 0x84u : 0x04u) | (fpr ? 0x40u : 0);
    case 0x040: return phy_sleep ? FOTG_PHY_SUSPEND : 0;                                     /* the transceiver */
    case 0x080:                                                                              /* OTGCSR */
        if (cable && !otg) return 1u << 21 | 1u << 17;
        if (!otg && !plugged && !drive_in) return 0;
        return (vbus_off || power_drop ? 0 : 1u << 19) | (power_drop ? 1u << 5 : 1u << 4);
    default: return 0;
    }
}

static void power_cut(int on)
{
    if (on && !power_drop) {
        power_drop = 1;
        platform_log("fake os: the port's power cut (a restart): everything on it detached");
        if (drive_in && usbms_platform_attached()) fake_unplug();
        drive_offer_left = -1;
        if (plugged && ua_attached()) detach();
        hub_ready = hub_dead = 0;
        fake.stall = 0;
        stall_until = 0;
        news = 0;
    } else if (!on && power_drop) {
        power_drop = 0;
        root_last = 0;
        root_changed(0);
        if (drive_in) drive_offer_left = drive_late ? drive_late : 1;
        if (plugged) { offered = registered; offer_sleeps = 0; }
        platform_log("fake os: the port's power back: what is on it comes up anew");
    }
}

void host_usb_reg_write(uint32_t addr, uint32_t v)
{
    switch (addr & 0xFFFu) {
    case 0x040:
        if (phy_sleep && !(v & FOTG_PHY_SUSPEND)) { phy_sleep = 0; wakes_seen++; platform_log("fake os: the transceiver woken"); }
        break;
    case 0x030:
        if (v & 0x40u) fpr = 1;
        else if (fpr) { fpr = 0; if (conn() && !port_stuck) { bus_susp = susp_running = 0; platform_log("fake os: the port resumed"); } }
        break;
    case 0x080:
        if (v & (1u << 5)) power_cut(1);
        else if (v & (1u << 4)) power_cut(0);
        break;
    default: break;
    }
}

int nspire_os_ready(void) { return 1; }
int nspire_usb_raw(uint32_t w[NSPIRE_USB_RAW])
{
    memset(w, 0, sizeof(uint32_t) * NSPIRE_USB_RAW);
    w[0] = host_usb_reg_read(0xB0000080u);
    w[2] = host_usb_reg_read(0xB0000010u);
    w[4] = host_usb_reg_read(0xB0000030u);
    return 2;
}

/* usbshim's test hooks (usbshim_awake.h, usbshim_explore.h, usbshim_hub.h with USBSHIM_TEST: dev_usbwatch.c) */
int usbshim_test_awake_known(void) { return sleepy && !awake_unknown; }
unsigned usbshim_test_awake_get(void) { return awake_mask; }
void usbshim_test_awake_put(unsigned mask)
{
    awake_mask = mask;
    platform_log("fake os: the awake patch %s (%u)", mask ? "in" : "out", mask);
}
int usbshim_test_explore_known(void) { return sleepy && !awake_unknown; }
int usbshim_test_explore_pending(const void *b) { (void) b; return news; }
int usbshim_test_hub_read(const void *b, struct usbshim_hub_info *out)
{
    if (b != fake_bus) return -1;   /* (not the controller's structure: TI's back-pointer checks fail) */
    if (!sleepy || awake_unknown || !hub || !hub_ready || port_stuck || power_drop) return 0;
    memset(out, 0, sizeof *out);
    out->nports = 4;
    out->root_port = 1;
    out->running = !hub_susp;
    out->suspended = (uint8_t) hub_susp;
    out->active = (uint8_t) ((usbms_platform_attached() != 0) + (ua_attached() != 0));
    if (!hub_susp && !hub_dead) {   /* (a suspended or dead hub's bytes are its last answer) */
        hub_bytes[0] = (uint8_t) (USBSHIM_HUBP_POWER | (drive_in ? USBSHIM_HUBP_CONNECTED | USBSHIM_HUBP_ENABLED : 0) |
                                  (drive_in && drive_offer_left < 0 ? USBSHIM_HUBP_DEVICE : 0));
        hub_bytes[1] = (uint8_t) (USBSHIM_HUBP_POWER | (plugged ? USBSHIM_HUBP_CONNECTED | USBSHIM_HUBP_ENABLED : 0) |
                                  (plugged && (ua_attached() || !offered) ? USBSHIM_HUBP_DEVICE : 0));
    }
    out->port[0] = hub_bytes[0];
    out->port[1] = hub_bytes[1];
    return 1;
}
int usbshim_test_hub_explore(const void *b)
{
    if (b != fake_bus) return -1;
    if (!sleepy || !hub || !hub_ready) return -1;
    news = 1;
    hub_explores++;
    return 0;
}
/* the device structures dev_usbwatch.c learns the bus from (nspire_drive_os.c / nspire_audio_os.c on the calculator) */
const void *nspire_drive_os_device(void) { return usbms_platform_attached() ? fake_bus : NULL; }
/* "audio staledev 1": the adapter's pointer outlives it (ua_os.c's att_dev after a device pulled between its
 * interfaces' offers, review-usbdrive2 N11): another, freed structure */
static int stale_struct[4];
const void *nspire_audio_os_device(void) { return stale_dev ? (const void *) stale_struct : ua_attached() ? fake_bus : NULL; }

void dev_host_sleepy(void) { sleepy = 1; }
void dev_host_awake_unknown(void) { awake_unknown = 1; }
void dev_host_hub_before(void)
{
    hub = 1;
    plugged = 1;
    offered = 0;
    sleepy_before();
    platform_log("fake usb: a hub with an adapter on it in before the start (never offered)");
}

static int sleepy_script(const char *cmd, const char *a, const char *b)
{
    if (!strcmp(cmd, "os")) {
        if (!strcmp(a, "sleepy")) { sleepy = atoi(b); root_last = root_occupied(); otg = otg || root_last; }
        else if (!strcmp(a, "awake")) awake_unknown = !strcmp(b, "unknown");
        else if (!strcmp(a, "suspendport")) {   /* the port suspended under the enabled device, the controller running */
            susp_running = 1;
            platform_log("fake os: the port suspended under its device, the controller running");
        }
        else if (!strcmp(a, "log"))
            platform_log("fake os: sleepy %d otg %d hub %d (ready %d, suspended %d, dead %d) bus suspended %d, transceiver "
                         "asleep %d, stuck %d, awake patch %u, %u suspends, %u wakes, %u explores asked", sleepy, otg, hub,
                         hub_ready, hub_susp, hub_dead, bus_susp, phy_sleep, port_stuck, awake_mask, sleeps_suspended, wakes_seen,
                         hub_explores);
        else return 0;
        return 1;
    }
    if (!strcmp(cmd, "otg")) {
        if (!strcmp(a, "plug")) { otg = 1; platform_log("fake os: the OTG adapter plugged in (empty)"); }
        else if (!strcmp(a, "pull")) {
            if (drive_in) drive_pull("the OTG adapter's pull");
            if (plugged) { plugged = offered = 0; platform_log("fake usb: adapter pulled out (the OTG adapter's pull)"); }
            hub = otg = 0;
            root_changed(1);
            bus_susp = phy_sleep = port_stuck = before_susp = hub_susp = hub_dead = 0;
            fake_bus = fake_bus == &fake_bus_a ? &fake_bus_b : &fake_bus_a;
            platform_log("fake os: the OTG adapter pulled out: the controller is set up anew");
        } else return 0;
        return 1;
    }
    if (!strcmp(a, "plug")) {
        int was = root_occupied();
        hub = 1;
        hub_ready = 0;
        hub_sleeps = 0;
        platform_log("fake os: a hub plugged in%s", was ? "" : " (empty)");
        root_last = was;
        root_changed(was);
    } else if (!strcmp(a, "pull")) {
        if (drive_in) drive_pull("the hub's pull");
        if (plugged) { plugged = offered = 0; platform_log("fake usb: adapter pulled out (the hub's pull)"); }
        hub = hub_ready = hub_dead = 0;
        platform_log("fake os: the hub pulled out");
        root_changed(1);
    } else if (!strcmp(a, "blip")) {
        vbus_off = 1;
        vbus_back_at = platform_ticks() + TICK_HZ * 300 / 1000;
        hub_dead = b && !strcmp(b, "dead");
        platform_log("fake os: the port's power falls under the hub for 300 ms%s", hub_dead ? ", the hub dead after it" : "");
    } else return 0;
    return 1;
}

static int drive_script(const char *a, const char *b)
{
    if (!strcmp(a, "plug")) drive_plug(b, 0);
    else if (!strcmp(a, "pull")) drive_pull("the script");
    else if (!strcmp(a, "pullat")) fake.gone_after = fake_commands() + (uint32_t) atoi(b);
    else if (!strcmp(a, "pullread")) drive_pull_read = romsrc_drive_reads() + (uint32_t) atoi(b);
    else if (!strcmp(a, "late")) drive_late = atoi(b);
    else if (!strcmp(a, "slow")) drive_slow_ms = (uint32_t) atoi(b);
    else if (!strcmp(a, "error")) fake.medium_error_every = (uint32_t) atoi(b);
    else if (!strcmp(a, "stall")) fake.stall = 1;
    else if (!strcmp(a, "protect")) fake.write_protect = atoi(b);
    else if (!strcmp(a, "syncfail")) {
        fake.sync_failures = 2;
        fake.protect_after_sync_failure = atoi(b);
    }
    else if (!strcmp(a, "syncpass")) fake.sync_pass = (unsigned) atoi(b);
    else if (!strcmp(a, "layout")) layout_unknown = !strcmp(b, "unknown");
    else if (!strcmp(a, "nomem")) { drive_nomem = atoi(b); platform_log("fake drive: memory refused %d (%u so far)", drive_nomem, drive_mem_refused); }
    else if (!strcmp(a, "log"))
        platform_log("fake drive: in %d attached %u state %d, %u commands, %u blocks read, %u written, %u transfers, %u "
                     "bytes, %u pulls", drive_in, (unsigned) usbms_platform_attached(), (int) nspire_drive_state(),
                     (unsigned) fake_commands(), (unsigned) fake.blocks_read, (unsigned) fake.blocks_written,
                     (unsigned) drive_transfers, (unsigned) drive_bulk_bytes, (unsigned) drive_pulls);
    else return 0;
    return 1;
}

/* ---------------------------------------------------------------- the script ---- */
/* platform_wait_until's spare time: the OS's sleeps while a device wants it (the calculator's rule) */
void dev_host_wait(uint32_t t)
{
    while (nspire_os_wanted && (int32_t) (t - platform_ticks()) > 0)
        if (!nspire_os_sleep_before(t)) break;
}

int dev_host_script(const char *cmd, const char *a, const char *b)
{
    (void) b;
    if (!strcmp(cmd, "drive")) return drive_script(a, b);
    if (!strcmp(cmd, "os") || !strcmp(cmd, "hub") || !strcmp(cmd, "otg")) return sleepy_script(cmd, a, b);
    if (strcmp(cmd, "audio")) return 0;
    if (!strncmp(a, "plug", 5) || !strcmp(a, "plug")) {
        int was = root_occupied();
        plugged = 1;
        root_changed(was);
        offered = registered;
        offer_sleeps = 0;
        rate = b && atoi(b) ? (uint32_t) atoi(b) : 48000;
        platform_log("fake usb: adapter plugged in, %u Hz%s", (unsigned) rate, offered ? "" : " (not offered: no driver yet)");
    } else if (!strcmp(a, "plugdead")) {
        int was = root_occupied();
        plugged = 1;
        offered = 0;
        root_changed(was);
        platform_log("fake usb: a device no driver takes plugged in");
    } else if (!strcmp(a, "staledev")) { stale_dev = atoi(b); platform_log("fake usb: the adapter's device pointer stale %d", stale_dev); }
    else if (!strcmp(a, "keyafter")) key_at_sleep = sleeps_now + (uint32_t) atoi(b);
    else if (!strcmp(a, "keyup")) key_at_sleep = ~0u;
    else if (!strcmp(a, "unplugafter")) unplug_at_sleep = sleeps_now + (uint32_t) atoi(b);
    else if (!strcmp(a, "clockstop")) clock_stopped = atoi(b);
    else if (!strcmp(a, "abort")) {   /* the abort wrap's USB part (the calculator's __wrap_abort), the run goes on */
        void devices_abort(void);
        devices_abort();
        platform_log("after the abort path: registered %d pipes %d ring %d; drive driver %s, attached %u", registered, pipe_open,
                     usbsound_ring_held(), nspire_drive_state() == DRIVE_OFF ? "stopped" : "running", (unsigned) usbms_platform_attached());
    }
    else if (!strcmp(a, "cable")) {
        cable = atoi(b);
        platform_log("fake usb: a computer's cable %s", cable ? "plugged in" : "pulled out");
    } else if (!strcmp(a, "unplug")) {
        plugged = offered = 0;
        platform_log("fake usb: adapter pulled out");
        root_changed(1);
    } else if (!strcmp(a, "stall")) stall_until = now_u() + (uint64_t) atoi(b) * U_MS;
    else if (!strcmp(a, "stuck")) stuck = atoi(b);
    else if (!strcmp(a, "busy")) { busy_held = atoi(b); platform_log("fake usb: busy %d", busy_held); }
    else if (!strcmp(a, "fail")) fail_next = 1;
    else if (!strcmp(a, "wav")) snprintf(wav_path, sizeof wav_path, "%s", b);
    else if (!strcmp(a, "raw")) { if (raw) fclose(raw); raw = fopen(b, "wb"); }
    else if (!strcmp(a, "log"))
        platform_log("fake usb: %s %u Hz, %u completions, %u underrun frames, %u gaps, raw %u frames, windows %u (%u "
                     "served), sleeps %u, registered %d pipes %d transfers %d queued %u, idle %d",
                     ua_state_name(state), (unsigned) rate, (unsigned) cnt.completions, (unsigned) cnt.underrun_frames,
                     (unsigned) cnt.starved, (unsigned) raw_frames, windows, windows_served, sleeps, registered,
                     pipe_open, xfers, nq, idle);
    else return 0;
    return 1;
}

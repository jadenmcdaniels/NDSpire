/* The USB audio adapter as nds4nspire's sound device: the nspire-usbaudio driver (third_party, ua_os.h) fed from a
 * ring the frontend fills at the adapter's rate (src/app/audio.c resamples). After gpSP r18/r19 nspire_audio.c
 * (PocketSNES frontend/dev/nspire_audio.c, f166d34): its start, stop (bounded), poll, OS time and interrupt
 * windows, taken function by function (usbsound.c names each); its rate control, Bluetooth, bank, mixer and
 * per-second log are not (DEVNOTES "Frontend F2"): the frontend already resamples to the adapter's rate and plays
 * only what is ready, silence otherwise.
 *
 * MAIN only (the OS calls the driver's callbacks in its USB task; see ua_os.h). On the PC the same file runs over the
 * fake adapter (src/app/dev/dev_host.c: the ua_* calls and the OS's sleeps). */
#ifndef USBSOUND_H
#define USBSOUND_H
#include <stdint.h>

/* Ring sizes: the driver queues UA_NX transfers of UA_NF ms (4 x 14 = 56 ms, gpSP's build). The producer primes
 * the ring to USBSOUND_PRIME_MS before the stream leaves idle (the driver keeps the newest UA_NX * UA_NF ms of it),
 * and anything past USBSOUND_HIGH_MS is dropped (the adapter's crystal running slower than the calculator's timer:
 * the latency stays bounded). */
#define USBSOUND_PRIME_MS 60
#define USBSOUND_HIGH_MS  200

/* Registers the driver with the OS (ua_init: its OS-visible blocks, ~235 KB, and the 64 KB ring malloc'd). 0 ok,
 * -1 no memory, -2 the driver refused (usbsound_text says why). An adapter plugged in before this is never offered
 * by TI's OS: usbsound_status says "replug" then. */
int  usbsound_start(void);
int  usbsound_started(void);
int  usbsound_ring_held(void);
/* The abort path (devices_abort): from here no free, no malloc (review-fe3 F7). */
void usbsound_on_abort(void);   /* the 64 KB ring is allocated (tests) */
/* Each frame and each menu pass: the driver's events, a stream started when an adapter is ready, the idle/play
 * switch, the OS wanted for sound (nspire_os_want OS_WANT_AUDIO). */
void usbsound_poll(void);
/* At a frame's end before its wait: the queue served by an interrupt window, or a sleep when it can't wait (gpSP's
 * nspire_audio_os_time, without its look-ahead placement). due: when the next frame may start. 1 if it slept. */
/* 1 if it slept, 2 after a burst of OS time (a stop of up to 2 s: review-fe3 F6). */
int  usbsound_os_time(uint32_t due);
/* The same for a menu's pass: no burst (review-fe2 N1: the burst is for the game's long frames). */
int  usbsound_menu_time(void);
/* The frontend's frames (stereo s16 at usbsound_rate()), into the ring. Returns frames taken (the rest dropped:
 * not playing, no adapter, or the ring past USBSOUND_HIGH_MS). Never blocks. */
uint32_t usbsound_write(const int16_t *lr, uint32_t frames);
/* 1: the written frames are played (primed first); 0: the card idles (nothing queued but a keep-alive a second,
 * ua_set_idle) and what was written is dropped. */
void usbsound_play(int on);
/* The Sound setting: 0 (Off) and no adapter attached: no OS time asked, no offer, no set-up, no burst (review-fe3 F4);
 * an attached adapter idles. 1: as usual (the port counts as just changed: an adapter in meanwhile is offered). */
void usbsound_enable(int on);
/* The rate the adapter runs at (0: none streaming or ready). */
uint32_t usbsound_rate(void);
uint32_t usbsound_queued(void);   /* frames in the ring */
enum { USND_OFF, USND_NO_ADAPTER, USND_REPLUG, USND_SETUP, USND_READY, USND_PLAYING, USND_ERROR };
int  usbsound_status(void);
const char *usbsound_text(void);  /* one line for the menu */
/* The quit: the stream stopped, a callback still inside the program waited for, the driver retired, within ms
 * (gpSP's nspire_audio_stop_within, verbatim): 0 done, -1 not (the caller restarts the calculator). */
int  usbsound_stop_within(unsigned ms);
/* gpSP 2ab75a6's nspire_audio_stop_quiet: no device ever offered: the retire without its waits; -2 not so. */
int  usbsound_stop_quiet(void);
int  usbsound_owns_usb(void);
int  usbsound_busy(void);         /* ua_busy or the driver setting a device up */
int  usbsound_serves_os(void);    /* streaming and not idle: its sleeps give the OS its time (dev_usbwatch.c) */
/* Counters for the menu's device page and the tests. */
struct usbsound_stats {
    uint32_t written, dropped, primes, windows, windows_served, sleeps, completions, underrun_frames, starved, bursts;
    uint32_t os_calls, os_call_dry, os_call_ticks;   /* the bracket below: calls, calls the ring ran dry in, their ticks */
    /* ours (logger-off part B): the windows' spin ticks; the sleeps' ticks (with proflog=1 only); stalls begun; frames
     * the adapter took (the driver's frames_ok: USB frames, 1 ms of sound each) */
    uint32_t spin_ticks, sleep_ticks, stalls, frames_ok;
};
void usbsound_stats(struct usbsound_stats *s);
/* The ring's lowest fill (frames) since the last take, while it played, with proflog=1; ~0 = none seen. Resets. */
uint32_t usbsound_ring_min_take(void);
/* Around a call that may wait for the OS while the adapter streams (gpSP final/pace6's nspire_audio_os_call_begin /
 * _end, PocketSNES nspire_audio.c a:585-664): the CPU's interrupts on for the call so the ring plays on through it,
 * its newest 2 ms faded out first (put back if not reached; reached: primed again). begin returns 1 when it turned
 * them on (cpsr: as they were); end puts them back. serve_ahead: the queue served now if it would not last ms more.
 * ring_ms: the sound in the ring (ms), -1 when none plays. */
int  usbsound_os_call_begin(uint32_t *cpsr);
void usbsound_os_call_end(int began, uint32_t cpsr);
void usbsound_serve_ahead(unsigned ms);
int  usbsound_ring_ms(void);
#endif

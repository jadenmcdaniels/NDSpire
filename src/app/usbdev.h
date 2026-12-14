/* usbdev.h (not "devices.h": that name is src/noods/devices.h, the core's hooks). USB devices, as the frontend sees them (app.c, audio.c, saves.c, config.c call these; nothing else of src/app/dev).
 * After PocketSNES frontend/devices.h (f166d34): the same places in the frame loop, cut down to USB sound and the
 * USB drive. Later kinds (pads, Bluetooth) go here beside them, over the same OS layer (src/app/dev/nspire_os.c), port
 * observer and exit (nspire_exit.c).
 *
 * Built in two ways: SOUND=1 (default) with the device layer (src/app/dev: devices.c over the nspire-usbaudio driver
 * on the calculator, over the fake adapter dev_host.c on the PC) and SOUND=0 (devices_none.c: every call a no-op,
 * no driver, no OS sleep, nothing linked from third_party). */
#ifndef APP_USBDEV_H
#define APP_USBDEV_H
#include <stdint.h>

/* 1 when this build has USB sound. */
int devices_built(void);
/* At the start, after platform_init and the settings: the last exit's trail checked, the OS layer readied, the
 * sound driver registered when sound_on (an adapter plugged in before that is never offered by TI's OS). Returns a
 * line for the user about the last run's exit (it did not end cleanly), or NULL. */
const char *devices_start(int sound_on);
/* The Sound setting switched in the menu: 1 registers the driver now (if not yet), 0 lets the card idle. */
void devices_sound_enable(int on);
/* Each emulated frame (fe_vblank, before the wait) and each pass of a menu or the game list: the driver's events,
 * the stream, the port observer, the quiet rule's transitions. */
void devices_poll(void);
/* Before a frame's wait: the OS's time for the sound's queue (an interrupt window, or a sleep that can't wait).
 * due: the next frame's tick. */
/* 1 after a burst of OS time (an adapter coming up: up to 2 s): the caller resets its pacing (review-fe3 F6). */
int devices_os_time(uint32_t due);
/* Each pass of a menu's or the list's input loop (60 a second): devices_poll and the OS's time as wanted. */
void devices_menu_tick(void);
/* The bounded exit (the calculator: every driver let go, the OS's USB as it was; a shutdown that does not finish
 * in time restarts the calculator, gpSP's rule). Before platform_shutdown. */
void devices_quit(void);

/* ---- sound ---- */
/* The adapter's rate (0: none ready or streaming). */
uint32_t devices_sound_rate(void);
/* Frames at devices_sound_rate() into the device's ring; returns frames taken (never blocks). */
uint32_t devices_sound_write(const int16_t *lr, uint32_t frames);
uint32_t devices_sound_queued(void);
/* 1: play what is written (primed first); 0: idle (the card plays nothing). */
void devices_sound_play(int on);
enum { DEV_SOUND_OFF, DEV_SOUND_NONE, DEV_SOUND_REPLUG, DEV_SOUND_SETUP, DEV_SOUND_READY, DEV_SOUND_PLAYING,
       DEV_SOUND_ERROR };
int devices_sound_state(void);
/* 1 while the USB sound driver has an audio adapter attached and set up (ready or streaming): the core mixes only
 * then (review-fe2 N6, mix-gate). A drive, a hub or a cable on the port does not count; an adapter that leaves stops
 * counting. */
int devices_sound_ready(void);
const char *devices_sound_text(void);
/* Lines of the device log (the menu's "USB log" page): the n'th newest line, NULL past the last. */
const char *devices_log_line(unsigned n);
/* The log's new lines appended to its file now, if the USB tree is quiet (a menu's opening). */
void devices_log_flush(void);

/* ---- the USB tree (dev_quiet.h's rule): why storage may not be written now, NULL when it may ---- */
const char *devices_usb_busy_why(void);

/* ---- the game is running (1) or a menu/the list is up (0): the bracket below works in a game only ---- */
void devices_in_game(int on);
/* The sound engine's bracket around a call that may make a USB driver wait for the OS (the drive's commands: vfs.c,
 * romsrc.c's reads in play), PocketSNES's devices_save_call_begin/end: nests, the outermost counts; in a game with
 * the adapter streaming the queue is served first and the CPU's interrupts are on for the call. counts: calls,
 * those bracketed, those the ring ran dry in, and their ticks (the tests, the drive's measurements). */
void devices_call_begin(void);
void devices_call_end(void);
void devices_call_counts(uint32_t *calls, uint32_t *bracketed, uint32_t *dry, uint32_t *ticks);

/* ---- the USB drive (gpSP r19 nspire_drive.c over nspire-usbms; files on it through vfs.h's "usb:/" paths) ---- */
enum { DEV_DRIVE_OFF, DEV_DRIVE_NONE, DEV_DRIVE_REPLUG, DEV_DRIVE_OPENING, DEV_DRIVE_READY, DEV_DRIVE_ERROR,
       DEV_DRIVE_NOMEM, DEV_DRIVE_STALLED };
int devices_drive_state(void);        /* now (a register word; asks the drive nothing) */
/* Opens a drive that is attached (its first commands: up to seconds), or tries one that could not be opened again;
 * 1 when it is ready. The menus only. */
int devices_drive_open(void);
unsigned devices_drive_epoch(void);   /* changes when a drive comes, goes or is opened */
const char *devices_drive_text(void); /* the status line (r19's words: what the player is to do) */
const char *devices_drive_band(void); /* the same in a few words, for the band (at most 43 characters) */
uint32_t devices_drive_mem_held(void);
uint32_t devices_drive_open_room(void);
void devices_drive_trim(void);
#endif

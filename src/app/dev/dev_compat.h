/* What gpSP's device files (src/app/dev: nspire_os.c, nspire_exit.c, nspire_usbport.c, nspire_audio_os.c, taken
 * unchanged from gpSP r19 70e9ce2, PROVENANCE.md) expect from the rest of gpSP, given by nds4nspire. The files
 * include gpSP's header names (common.h, nspire.h, nspire_link.h, ...); src/app/dev/compat has a one-line header of
 * each that includes this one, so the vendored files stay gpSP's byte for byte. After PocketSNES
 * frontend/dev/dev_compat.h (f166d34), cut down to what sound and the drive need: no link, no pads, no Bluetooth
 * (their names are answered "none"). Defined in dev_compat.c (the calculator) or dev_host.c (the PC). C only. */
#ifndef DEV_COMPAT_H
#define DEV_COMPAT_H
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int8_t s8;
typedef int16_t s16;
typedef int32_t s32;
typedef int64_t s64;

/* ---- the timer (platform_nspire.c's, platform.h's 32768 Hz ticks) ---- */
#define NSPIRE_TICK_HZ 32768u
u32 nspire_ticks(void);
int nspire_timer_runs(void);                       /* 1 if the timer moves on its own */
void nspire_timer_log_text(char *text, u32 size);  /* its line for the exit marker */
int nspire_timer_clock_text(char *text, u32 size); /* the clock select's line (read only) */
void nspire_timer_hand_back(void);                 /* the OS's timer settings back (once; QUIT6) */
u32 nspire_rtc_seconds(void);                      /* 0x90090000 */
void nspire_wait_until(u32 tick);                  /* platform_wait_until */

/* ---- keys ---- */
int keys_raw_down(void);                           /* any keypad key, the touchpad or on, from the hardware */

/* ---- messages: the frontend's toast line, and the device log (dev_log.c) ---- */
void nspire_osd_message(const char *format, ...) __attribute__((format(printf, 1, 2)));
void nspire_osd_withdraw(const char *text);
void nspire_link_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
int nspire_link_log_started(void);
const char *nspire_usb_role_text(uint32_t bits);   /* the port's bits for a log line */
void nspire_link_log_flush(void);
void nspire_link_log_request_flush(void);
/* The exit marker's lines (nspire_exit.c's hand-back, the files are written then) and the line after the
 * hand-back: both into the one device log file (dev_log.c), nds4nspire's only diagnostics file. */
void nspire_link_exit_close(const char *lines);
void nspire_link_exit_after(const char *line);
void nspire_picture_log_text(char *text, u32 size);
/* No link cable in nds4nspire. */
static inline int link_cable_fast_up(void) { return 0; }
static inline int link_cable_gated(void) { return 0; }

/* ---- files: 'name' in the files folder (platform_files_dir) ---- */
void nspire_save_file(char *out, size_t size, const char *name);

/* ---- the pad log: none (gpSP's exit marks in it are the device log's lines here) ---- */
enum { PL_EXIT_USB_BEGIN = 1, PL_EXIT_USB_DONE = 2, PL_SOUND = 3, PL_DRIVE = 4 };
void nspire_padlog_exit_mark(int what, u32 value);
void nspire_padlog_exit_timeout(const char *step, u32 ms);
/* gpSP's pad log entry (nspire_drive.c's drive states): one line of the device log here (dev_drive.c) */
void nspire_padlog_add(int kind, int a, int b, int c, uint32_t w0, uint32_t w1, uint32_t w2);
/* gpSP's ROM loader's "this USB game must fit in memory" figure (nspire_drive_load_error): never set here, a DS game
 * on the drive is read during play (romsrc.c) */
extern u32 nspire_rom_load_need_mb;

/* ---- the exit's restart message (nspire_exit.c restart_message), on the frontend's draw.c ---- */
#define UI_W 320
#define UI_H 240
struct ui_font { int size; };
struct ui_theme { u16 raised, text, accent, ink; };
extern struct ui_theme ui_theme;
#define UI_RAISED (ui_theme.raised)
#define UI_TEXT   (ui_theme.text)
extern const struct ui_font ui_font_small_strong;
void ui_clip(int x0, int x1);
void ui_rect(int x, int y, int w, int h, u16 color);
int ui_text_center(int center, int y, const char *s, const struct ui_font *f, u16 color);
void ui_present(void);
#endif

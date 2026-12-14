/* logger-off part B: the diagnostic counters of the hidden settings key proflog=1 (config.h; DEVNOTES "The logger
 * off in normal play"). With the key off (diag_on 0, the default) every DIAG_ macro is one load and a branch: no
 * clock read, no store. With it on, the spans below are read with platform_ticks (32,768 a second: a span shorter
 * than a tick reads 0 or 1, unbiased over many, as the logger's own buckets) and proflog.c writes them as the D lines
 * after each interval line (TESTING.md "Diagnostic D lines"), then zeroes them. Defined in proflog.c (and in
 * tools/speed/present_device.c for the model, which includes app.c without proflog.c). */
#ifndef APP_DIAG_H
#define APP_DIAG_H
#include <stdint.h>

typedef struct app_diag {
    /* pace (app.c fe_vblank's PB_PACE part): the device polls and the clock watch, the sound's OS time
     * (usbsound_os_time), the hub's OS ticks (usbwatch_os_time, dev_usbwatch.c) and how many slept, the pacer's wait */
    uint32_t poll_t, snd_os_t, hub_t, hub_n, wait_t;
    /* pres: the HUD drawn (app.c hud_draw) and how often; the HUD/history rectangles turned beside a direct or turned
     * picture (platform present_rest / present_direct), the write-buffer drain, the flip (the wait for the LCD to leave
     * the buffer and the base write; the PC: its --drawcost) */
    uint32_t hud_t, hud_n, rects_t, drain_t, flip_t;
    /* presents by path (app.c present): the core's turned picture shown; an unchanged picture (nothing turned, or
     * the shown one copied again); rgb565 turned directly; the whole way (rotate of the landscape screen); a turned
     * picture taken back to the usual way; turn targets the platform refused (turn_next: the LCD still on the buffer) */
    uint32_t p_turned, p_same, p_direct, p_full, p_fallback, turn_refused;
    uint32_t pad_t, pad_n;   /* the touchpad's I2C scan (platform_poll) */
    uint32_t frame_kind;     /* this frame's present: 1 a changed picture, 2 the same one (proflog_frame clears it) */
} app_diag;

extern app_diag diag;
extern int diag_on;
uint32_t platform_ticks(void);

#define DIAG_T0() (diag_on ? platform_ticks() : 0u)
#define DIAG_ADD(field, t0) do { if (diag_on) diag.field += platform_ticks() - (t0); } while (0)
#define DIAG_COUNT(field) do { if (diag_on) diag.field++; } while (0)
#endif

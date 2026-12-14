/* dev_quiet.h: after gpSP r19 nspire_usbquiet.c (70e9ce2) act_core / nspire_usb_quiet_wait / poll, with
 * devices_usb_busy_why() as the tree's word (no pad glue or Bluetooth here). Built in both SOUND modes (SOUND=0's
 * devices_usb_busy_why() is always NULL). */
#include <stdio.h>
#include "dev_quiet.h"
#include "usbdev.h"
#include "platform.h"

void nspire_link_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void nspire_osd_message(const char *format, ...) __attribute__((format(printf, 1, 2)));

static int exiting, busy;
static unsigned busy_n, forced_n, busy_writes;
static int act_on[QW_KINDS], act_forced[QW_KINDS];
static uint32_t act_at[QW_KINDS], busy_at;
static const char *const kind_name[QW_KINDS] = { "the battery save", "a save state", "the settings" };

static uint32_t ms_since(uint32_t at) { return (uint32_t) ((uint64_t) (platform_ticks() - at) * 1000 / TICK_HZ); }

const char *dev_quiet_why(void) { return exiting ? NULL : devices_usb_busy_why(); }
int dev_quiet_for_writes(void) { return dev_quiet_why() == NULL; }

void dev_quiet_poll(void)
{
    const char *why = dev_quiet_why();
    if (why && !busy) {
        busy = 1;
        busy_at = platform_ticks();
        busy_n++;
        nspire_link_log("usb quiet: busy (%s): storage writes wait", why);
        platform_log("usb quiet: busy (%s)", why);
    } else if (!why && busy) {
        busy = 0;
        nspire_link_log("usb quiet: quiet again after %u ms", (unsigned) ms_since(busy_at));
        platform_log("usb quiet: quiet after %u ms", (unsigned) ms_since(busy_at));
    }
}

/* force 0 (dev_quiet_wait_skip): at QUIET_ACT_MAX_MS no write goes ahead; -1 = gave up */
static int quiet_ready(int k, int force)
{
    const char *why;
    if (k < 0 || k >= QW_KINDS) return 1;
    if (act_forced[k]) return 1;
    why = dev_quiet_why();
    if (!why) return 1;
    if (!act_on[k]) {
        act_on[k] = 1;
        act_at[k] = platform_ticks();
        platform_log("usb quiet: %s waits (%s)", kind_name[k], why);
    }
    uint32_t ms = ms_since(act_at[k]);
    if (ms >= QUIET_ACT_MAX_MS && !force) {
        nspire_link_log("usb quiet: %s not written: the USB tree stayed busy %u ms (%s)", kind_name[k], (unsigned) ms, why);
        platform_log("usb quiet: %s not written after %u ms", kind_name[k], (unsigned) ms);
        act_on[k] = 0;
        return -1;
    }
    if (ms >= QUIET_ACT_MAX_MS) {
        act_forced[k] = 1;
        forced_n++;
        nspire_link_log("usb quiet: %s went ahead after waiting %u ms for the USB tree (%s)", kind_name[k],
                        (unsigned) ms, why);
        platform_log("usb quiet: %s went ahead after %u ms", kind_name[k], (unsigned) ms);
        return 1;
    }
    return 0;
}
int dev_quiet_ready(int k) { return quiet_ready(k, 1); }

void dev_quiet_done(int k)
{
    if (k < 0 || k >= QW_KINDS) return;
    if (act_on[k]) platform_log("usb quiet: %s written after %u ms", kind_name[k], (unsigned) ms_since(act_at[k]));
    act_on[k] = act_forced[k] = 0;
}

void app_busy_draw(const char *text, unsigned step);   /* app.c: a card on the screen with a moving mark */

static int quiet_wait(int k, int force)
{
    int said = 0, r;
    uint32_t drawn_at = 0;
    unsigned step = 0;
    while (!(r = quiet_ready(k, force))) {
        /* review-fe2 N4: on the screen once a write has waited QUIET_WORD_MS (fe/polish2: 1 s, was gpSP's 300 ms; the
         * quicker message was not wanted), moving every 1/8 s, so a quit that waits for the USB tree (up to 10 s a write)
         * never looks frozen; only a real device event makes a write wait now (nspire_usbport.c's start) */
        if (ms_since(act_at[k]) >= QUIET_WORD_MS && (!said || ms_since(drawn_at) >= 125)) {
            if (!said) nspire_osd_message("%s", QUIET_WAIT_TEXT);
            said = 1;
            drawn_at = platform_ticks();
            app_busy_draw(QUIET_WAIT_TEXT, step++);
        }
        devices_menu_tick();            /* the OS's time (what it sets up gets done) and the driver's poll */
        platform_wait_ui(platform_ticks() + TICK_HZ / 100);
    }
    return r < 0 ? 0 : !act_forced[k];
}
int dev_quiet_wait(int k) { return quiet_wait(k, 1); }
int dev_quiet_wait_skip(int k) { return quiet_wait(k, 0); }

void (*dev_quiet_write_hook)(void);
void dev_quiet_note_write(void)
{
    if (dev_quiet_write_hook) dev_quiet_write_hook();
    for (int k = 0; k < QW_KINDS; k++)
        if (act_forced[k]) return;   /* a write that went ahead after its 10 s: counted as such (forced_n) */
    if (!exiting && dev_quiet_why()) busy_writes++;
}

void dev_quiet_counts(unsigned *b, unsigned *f, unsigned *w)
{
    *b = busy_n;
    *f = forced_n;
    *w = busy_writes;
}

void nspire_usb_quiet_exit(void) { exiting = 1; }

void dev_quiet_reset(void)
{
    exiting = busy = 0;
    busy_n = forced_n = busy_writes = 0;
    for (int k = 0; k < QW_KINDS; k++) act_on[k] = act_forced[k] = 0;
}

/* No storage write while the USB tree is busy (gpSP r19 nspire_usbquiet.h, "final/r19-quiet": six hardware stops on
 * the CX II each came 0.03-1.1 s after a file write of gpSP's made while the OS was still setting a device up; not
 * proven the cause, the one thing present before every stop). The rule here, for a build with USB sound only:
 *   busy = the USB port changed in the last QUIET_CHANGE_MS (the port observer, nspire_usbport.c), or the sound
 *          driver is setting a device up (UA_SETUP) or has a callback inside the OS (ua_busy), or something is at
 *          the adapter's end that the OS has not offered or that is not yet attached (QUIET_COMEUP_MS after the
 *          port's change at the most).
 * The writers (dev_quiet_*), all in src/app: the battery save, save states, the settings. Each waits while busy, at
 * most QUIET_ACT_MAX_MS from its first wait, then goes ahead (logged): never lost, never more than 10 s late.
 * From the exit on everything is written (nspire_usb_quiet_exit). Pure logic over devices_usb_busy_why(); the same
 * code runs on the PC with the fake adapter (tests/suites/fe_sound). */
#ifndef DEV_QUIET_H
#define DEV_QUIET_H
#include <stdint.h>

#define QUIET_CHANGE_MS   3000    /* gpSP's: a port's change, this long */
#define QUIET_COMEUP_MS   6000    /* a device at the adapter's end not attached yet: this long after its change */
#define QUIET_ACT_MAX_MS  10000   /* gpSP's: a write waits this long at the most */
#define QUIET_WAIT_TEXT   "Waiting for USB to settle..."
#define QUIET_WORD_MS     1000    /* fe/polish2: QUIET_WAIT_TEXT once a write has waited this long */

/* Why storage may not be written now, in a few words; NULL when it may (always NULL once the exit began and in a
 * build without USB devices). */
const char *dev_quiet_why(void);
int dev_quiet_for_writes(void);
/* A writer about to write (what: "battery save", "save state", "settings"): 1 go ahead (quiet, or it has waited
 * QUIET_ACT_MAX_MS: logged); 0 not yet (its clock runs from the first 0 until dev_quiet_done(what)). One clock per
 * writer kind (QW_*). */
enum { QW_BATTERY, QW_STATE, QW_SETTINGS, QW_KINDS };
int dev_quiet_ready(int kind);
void dev_quiet_done(int kind);
/* Waits here (a menu's or the quit's own write: nothing comes back to retry), giving the OS its time
 * (devices_menu_tick) until quiet or QUIET_ACT_MAX_MS; 1 quiet, 0 went ahead. */
int dev_quiet_wait(int kind);
/* The same wait for an optional write (the fast CPU's marker before an optional step, review-fejit 5): 1 quiet (write
 * now), 0 the USB tree stayed busy QUIET_ACT_MAX_MS: nothing may be written (logged as not written, not counted as a
 * write that went ahead); the caller skips the step. */
int dev_quiet_wait_skip(int kind);
/* Counters for the tests and the log: busy times seen, writes that went ahead after the wait, writes made while
 * busy (must stay 0 but for those). */
void dev_quiet_counts(unsigned *busy, unsigned *forced, unsigned *busy_writes);
void dev_quiet_note_write(void);   /* a write about to be made (counted when made while busy) */
/* clock1 (review 2 of clock1, 2): called first by dev_quiet_note_write: every writer's one place, so clockmode.c's rule
 * "no file write while the CPU clock is raised" is checked there (NULL: none) */
extern void (*dev_quiet_write_hook)(void);
void dev_quiet_poll(void);         /* busy/quiet transitions into the device log */
void nspire_usb_quiet_exit(void);  /* gpSP's name (nspire_exit.c's exit start): everything is written from here */
void dev_quiet_reset(void);        /* tests */
#endif

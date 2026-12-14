/* Calculator entry (make tns): checks for a CX II (is_cx2 and a measured clock of at least 250 MHz,
 * DEVNOTES D22; read from the clock register, review-fe-hw 5), then runs the frontend (src/app/app.c) on the calculator back end (src/app/platform_nspire.c). */
#include <os.h>
#include <libndls.h>
#include <stdint.h>
#include <stdio.h>
#include "app.h"
#include "clockmode.h"   /* clock1 (review-clock1 S2-3): an earlier run's raised clock put back first */
#include "platform.h"
#ifdef APP_SOUND
#include "dev_compat.h"
#include "nspire_exit.h"
#endif

extern uint32_t nspire_cpu_mhz;   /* platform_nspire.c: times its timer by it */

#define REG(a) (*(volatile uint32_t *) (a))

/* The CPU clock from the CX II's clock register: 12 MHz x bits 24-29 of 0x90140030 (x33 = 396, x24 = 288 on USB
 * power), as both donors read it (PocketSNES timer_nspire.cpp:224, gpSP r19 nspire_clock.c:260). Read only:
 * review-fe-hw 5: the old timed loop wrote the clock select 0x900C0080, whose bits 3:2 clock the OS's USB timer
 * (R12: on the CX II nothing is written there), and took the OS's 0x900C0000 whatever it was doing. */
static uint32_t measure_mhz(void)
{
    return ((REG(0x90140030) >> 24) & 0x3F) * 12;
}

int main(int argc, char **argv)
{
    char msg[96];
    if (!is_cx2) {
        show_msgbox("ndspire", "This needs a TI-Nspire CX II.");
        return 0;
    }
    uint32_t mhz = measure_mhz();
    if (mhz < 250) {
        snprintf(msg, sizeof msg, "CX II, but the clock is %u MHz (need 250+; USB power gives 288 at best).", (unsigned) mhz);
        show_msgbox("ndspire", msg);
        return 0;
    }
    /* clock1: a multiplier above x33 left by an earlier run (a crash box, a quit that could not put it back) put back
     * with gpSP's switch before any file of ours is written (the exit trail's check below, the markers, the settings) */
    clock_mode_early((unsigned short *) REG(0xC0000010));
    mhz = measure_mhz();
    nspire_cpu_mhz = mhz;
#ifdef APP_SOUND
    /* gpSP's main's first act (nspire_exit.h): the hardware words noted, the OS's keypad line off (R6), the
     * hand-back registered with atexit (first, so it runs last: after the sound driver's own atexit stop) */
    nspire_exit_start();
#endif
    if (!platform_init(&argc, argv)) return 0;
    app_main();
    platform_shutdown();
    return 0;
}

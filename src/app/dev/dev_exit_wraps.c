/* After PocketSNES frontend/dev/dev_exit_wraps.c (f166d34, its second review of T1/T2, B1): nspire_os_backstop_arm
 * (nspire_os.c, from nspire_exit_usb_begin) times the SP805 watchdog against nspire_ticks in two spins; without a
 * running timer (platform_nspire.c's timer mode 0: the ticks move only by waiting) they never end. Then the backstop
 * is not armed (nothing written to the watchdog); the shutdowns' own bounds remain. Linked with
 * -Wl,--wrap=nspire_os_backstop_arm (mk/tns.mk). PocketSNES's abort wrap is platform_nspire.c's __wrap_abort here
 * (review-fe-hw 1). */
#include <stdio.h>
#include "dev_compat.h"
#include "nspire_os.h"
#include "nspire_exit.h"

uint32_t __real_nspire_os_backstop_arm(uint32_t ms);
static char backstop_step[48];

uint32_t __wrap_nspire_os_backstop_arm(uint32_t ms)
{
    uint32_t rate = 0;
    if (!nspire_timer_runs())
        snprintf(backstop_step, sizeof backstop_step, "watchdog backstop not armed (no timer)");
    else {
        rate = __real_nspire_os_backstop_arm(ms);
        snprintf(backstop_step, sizeof backstop_step, rate ? "watchdog backstop armed at %lu counts/ms" :
                 "watchdog backstop not armed (it doesn't count)", (unsigned long) rate);
    }
    nspire_exit_step(backstop_step);
    return rate;
}

/* review-fe2 N10: the pad glue's word that gpSP r19's nspire_exit.c asks (a weak reference there,
 * nspire_exit.c:161-168, trail_quiet): was anything on the USB port this run? Without it the exit trail was written
 * a line at a time (a file open, append, close each) at every quit. Here: the port observer saw a change, or the
 * sound driver was ever offered a device, or a drive came, went or was opened (usbdrive). Then (and when the last exit did not end) the trail is written as gpSP
 * writes it; else it is kept in memory but its first line (nspire_exit.c's quiet run), and the clean hand-back
 * removes the file either way. */
#include <stdint.h>
#include "nspire_usbport.h"

uint32_t ua_seen_probes(void);
unsigned nspire_drive_epoch(void) __attribute__((weak));   /* (the drive came or went, or was opened: nspire_drive.c) */

int nspire_usbpad_port_used(void)
{
    return nspire_usbport_changed_counter() != 0 || ua_seen_probes() != 0 || (nspire_drive_epoch && nspire_drive_epoch() != 0);
}

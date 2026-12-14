/* The USB watch of gpSP r19's / PocketSNES's pad glue without the pad driver (review-usbdrive 9; dev_usbwatch.c says
 * what is copied from where). devices.c calls it. */
#ifndef DEV_USBWATCH_H
#define DEV_USBWATCH_H
#include <stdint.h>

/* every frame and every menu pass (devices_poll): the port's words read every 250 ms at most; the OS's USB kept
 * awake at the first host's-end reading, the transceiver woken, a suspended port resumed, the hub watched */
void usbwatch_poll(void);
/* a game's frame, after devices_poll (devices_os_time): the OS's tick a hub wants (none while a sound adapter's
 * stream serves the OS); 1 if it slept; the count of them so far */
int usbwatch_os_time(void);
uint32_t usbwatch_hub_ticks(void);
/* the hub's tree busy for the USB-quiet rule (gpSP's nspire_usbpad_tree): why, or NULL */
const char *usbwatch_tree_busy(void);
/* the exit's last USB step and the abort's: the OS's code put back */
void usbwatch_end(void);
/* 7 the OS's USB is kept awake, -1 not the OS build whose code is known, 0 not asked yet */
int usbwatch_awake(void);
/* a hub is on the port (as the OS's hub driver has it) */
int usbwatch_hub(void);
/* what was on the port before the drivers registered (devices.c's drive_before): no port resume under it */
void usbwatch_set_before_driver(int (*fn)(void));

#endif

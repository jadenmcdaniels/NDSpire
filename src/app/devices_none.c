/* devices.h without a device layer (make ... SOUND=0): no USB driver, no OS sleep, nothing from third_party. The
 * sound path then ends at audio.c's null sink on the calculator. */
#include <stdarg.h>
#include "usbdev.h"

int devices_built(void) { return 0; }
const char *devices_start(int sound_on) { (void) sound_on; return 0; }
void devices_sound_enable(int on) { (void) on; }
void devices_poll(void) {}
int devices_os_time(uint32_t due) { (void) due; return 0; }
void devices_menu_tick(void) {}
void devices_quit(void) {}
uint32_t devices_sound_rate(void) { return 0; }
uint32_t devices_sound_write(const int16_t *lr, uint32_t frames) { (void) lr; (void) frames; return 0; }
uint32_t devices_sound_queued(void) { return 0; }
void devices_sound_play(int on) { (void) on; }
int devices_sound_state(void) { return DEV_SOUND_OFF; }
int devices_sound_ready(void) { return 0; }
const char *devices_sound_text(void) { return "Not in this build (SOUND=0)"; }
const char *devices_log_line(unsigned n) { (void) n; return 0; }
const char *devices_usb_busy_why(void) { return 0; }
void devices_log_flush(void) {}
void nspire_link_log(const char *fmt, ...) { (void) fmt; }
void nspire_osd_message(const char *fmt, ...) { (void) fmt; }
void devices_in_game(int on) { (void) on; }
void devices_call_begin(void) {}
void devices_call_end(void) {}
void devices_call_counts(uint32_t *c, uint32_t *b, uint32_t *d, uint32_t *t) { *c = *b = *d = *t = 0; }
int devices_drive_state(void) { return DEV_DRIVE_OFF; }
int devices_drive_open(void) { return 0; }
unsigned devices_drive_epoch(void) { return 0; }
const char *devices_drive_text(void) { return "USB drives not in this build (SOUND=0)"; }
const char *devices_drive_band(void) { return "No USB drives in this build"; }
uint32_t devices_drive_mem_held(void) { return 0; }
uint32_t devices_drive_open_room(void) { return 0; }
void devices_drive_trim(void) {}

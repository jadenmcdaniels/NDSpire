/* The autotest runner's ROM: the frontend's own reader (src/app/romsrc.c: a raw .nds or a packed .ndz, whole or split,
 * through the page cache), without the frontend. A game on the USB drive is not read here: a job's ROM is a file. */
#include <stdarg.h>
#include <stdio.h>
#include "autotest.h"
#include "platform.h"
#include "romsrc.h"
#include "usbfile.h"

/* (the frontend's default, app.c app_opt_cache_kb: a job times the reader as a game has it) */
#define CACHE_KB 4096u

int autotest_rom_open(const char *path, uint32_t cache_kb) { return romsrc_open(path, cache_kb ? cache_kb : CACHE_KB); }
void autotest_rom_close(void)
{
    romsrc_close();
    if (romsrc_trace_file) fclose(romsrc_trace_file);   /* (romtrace=: this job's only) */
    romsrc_trace_file = NULL;
}

/* romsrc.c's drive side: never there */
usbfile *usbfile_open(const char *path) { (void) path; return NULL; }
usbfile *usbfile_open_look(const char *path) { (void) path; return NULL; }
int usbfile_read(usbfile *f, uint32_t off, void *dst, uint32_t n) { (void) f; (void) off; (void) dst; (void) n; return -1; }
int usbfile_read_small(usbfile *f, uint32_t off, void *dst, uint32_t n) { (void) f; (void) off; (void) dst; (void) n; return -1; }
uint32_t usbfile_size(const usbfile *f) { (void) f; return 0; }
void usbfile_close(usbfile *f) { (void) f; }
int usbfile_drive_ready_now(void) { return 0; }
uint32_t platform_ticks(void) { return 0; }   /* (romsrc.c: the drive reads' times only) */

void platform_log(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
}

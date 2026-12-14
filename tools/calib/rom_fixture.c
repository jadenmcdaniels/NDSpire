/* Table reads and page fills use the calculator's USB ROM source. The storage
 * transport here only opens an existing fixture in read-only mode. */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "devices.h"
#include "fe_api.h"
#include "gamedb.h"
#include "platform.h"
#include "romsrc.h"
#include "usbfile.h"

extern const uint8_t gamedb_bin[];
extern const uint32_t gamedb_bin_size;

struct usbfile { FILE *file; uint32_t size; };
static usbfile fixture;

usbfile *usbfile_open(const char *path)
{
    if (fixture.file || strncmp(path, "usb:", 4)) return NULL;
    FILE *f = fopen(path + 4, "rb");
    if (!f) return NULL;
    long size = fseek(f, 0, SEEK_END) ? -1 : ftell(f);
    if (size <= 0 || (unsigned long) size > UINT32_MAX) {
        fclose(f);
        return NULL;
    }
    fixture = (usbfile){f, (uint32_t) size};
    return &fixture;
}

uint32_t usbfile_size(const usbfile *f) { return f->size; }
int usbfile_drive_ready_now(void) { return fixture.file != NULL; }

void usbfile_close(usbfile *f)
{
    if (!f) return;
    fclose(f->file);
    f->file = NULL;
}

int usbfile_read(usbfile *f, uint32_t off, void *dst, uint32_t size)
{
    if (off > f->size || size > f->size - off) return -1;
    return fseek(f->file, (long) off, SEEK_SET) || fread(dst, 1, size, f->file) != size ? -1 : 0;
}

/* Host I/O duration does not represent device I/O. The profile clock is the
 * ARM model's clock, and romsrc's transport counters only need a stub here. */
uint32_t platform_ticks(void) { return 0; }

void platform_log(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
}

static int32_t save_size(const uint8_t *header, uint32_t rom_size)
{
    (void) rom_size;
    gamedb_save s = gamedb_lookup(gamedb_bin, gamedb_bin_size / 8, header + 0x0C);
    return s.type == GAMEDB_NAND ? -1 : (int32_t) s.size;
}

int calib_rom_open(const char *path, nds_options_t *opt)
{
    size_t n = strlen(path);
    if (n < 4 || strcmp(path + n - 4, ".ndz") || !opt->rom_cache_kb) return -1;
    char drive[512];
    if (snprintf(drive, sizeof drive, "usb:%s", path) >= (int) sizeof drive) return -1;
    if (romsrc_open(drive, opt->rom_cache_kb)) return -1;
    noods_set_save_db(save_size);
    opt->flags |= NDS_OPT_SAVE_DB;
    printf("model ROM=%s cache=%u KiB save_db=1 save_bytes=%ld source=usb-fixture\n",
           opt->flags & NDS_OPT_ROM_STREAM ? "stream" : "ram",
           (unsigned) (romsrc_cache_bytes() >> 10), (long) save_size(romsrc_header(), rom_size()));
    return 0;
}

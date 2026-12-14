/* rom_read backend: the ROM is one flat file, opened by headless_main.c (rom_flat_open). WI-5 replaces
 * this with the page cache and .ndz. */
#include <stdio.h>
#include "fe_api.h"
#include "rom_flat.h"

static FILE *rom;
static uint32_t rom_bytes;

int rom_flat_open(const char *path)
{
    rom = fopen(path, "rb");
    if (!rom) return -1;
    if (fseek(rom, 0, SEEK_END) || ftell(rom) < 0) return -1;
    rom_bytes = (uint32_t) ftell(rom);
    return 0;
}

void rom_flat_close(void)
{
    if (rom) fclose(rom);
    rom = NULL;
}

uint32_t rom_size(void) { return rom_bytes; }

int32_t rom_read(uint32_t off, void *dst, uint32_t len)
{
    if (!rom) return -1;
    if (off >= rom_bytes) return 0;
    if (len > rom_bytes - off) len = rom_bytes - off;
    if (fseek(rom, (long) off, SEEK_SET)) return -1;
    return (int32_t) fread(dst, 1, len, rom);
}

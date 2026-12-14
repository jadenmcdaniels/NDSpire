#include "gamedb.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

gamedb_save gamedb_lookup(const uint8_t *data, uint32_t n, const uint8_t code[4])
{
    gamedb_save r = {GAMEDB_FLASH, 512u << 10, 0, 0};
    uint32_t lo = 0, hi = n;
    while (lo < hi) {
        uint32_t m = (lo + hi) >> 1;
        const uint8_t *e = data + m * 8;
        int c = memcmp(e, code, 4);
        if (!c) {
            r.type = e[4] >> 5;
            r.size = r.type ? 1u << (e[4] & 31) : 0;
            r.chip_id = e[5] | e[6] << 8 | (uint32_t)e[7] << 16;
            r.found = 1;
            return r;
        }
        if (c < 0) lo = m + 1; else hi = m;
    }
    return r;
}

uint32_t gamedb_load_file(const char *path, uint8_t **out)
{
    FILE *f = fopen(path, "rb");
    long n;
    uint8_t *b;
    *out = NULL;
    if (!f) return 0;
    fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
    if (n <= 0 || n % 8 || !(b = malloc((size_t)n))) { fclose(f); return 0; }
    if (fread(b, 1, (size_t)n, f) != (size_t)n) { free(b); fclose(f); return 0; }
    fclose(f);
    *out = b;
    return (uint32_t)n / 8;
}

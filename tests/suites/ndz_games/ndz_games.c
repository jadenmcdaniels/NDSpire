/* ndz_games (make test-games): the three bench games (your own dumps) packed by tools/ndz.py into build/ndz/ (derived files
 * only; the games are read in place) and read back byte-exact through the page cache. Prints the sizes. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "check.h"
#include "ndz.h"
#include "rom_cache.h"

#define GDIR NDSPIRE_GAMES_DIR
static const char *G[] = {"mkds", "nsmb", "platinum"};

static int fill(void *ctx, uint32_t page, uint8_t *dst) { return ndz_read_page(ctx, page, dst); }

void suite_run(void)
{
    unsigned g;
    char cmd[512], path[256];
    system("mkdir -p build/ndz");
    for (g = 0; g < 3; g++) {
        FILE *f;
        long fsz;
        uint8_t *r, *buf;
        ndz *z;
        rom_cache *c;
        uint32_t used, n, off, mism = 0, i;
        snprintf(cmd, sizeof cmd, "python3 tools/ndz.py --strict -o build/ndz %s%s.nds >/dev/null", GDIR, G[g]);
        CHECK_EQ_U32(system(cmd), 0);
        snprintf(path, sizeof path, "%s%s.nds", GDIR, G[g]);
        f = fopen(path, "rb");
        if (!f) { CHECK(0); continue; }
        fseek(f, 0, SEEK_END); fsz = ftell(f); fseek(f, 0, SEEK_SET);
        r = malloc((size_t)fsz);
        CHECK(fread(r, 1, (size_t)fsz, f) == (size_t)fsz);
        fclose(f);
        used = r[0x80] | r[0x81] << 8 | r[0x82] << 16 | (uint32_t)r[0x83] << 24;
        CHECK_EQ_U32(r[0x4000] | r[0x4001] << 8 | r[0x4002] << 16 | (uint32_t)r[0x4003] << 24, 0xE7FFDEFFu);
        snprintf(path, sizeof path, "build/ndz/%s.ndz", G[g]);
        z = ndz_open_file(path);
        CHECK(z != NULL);
        if (!z) { free(r); continue; }
        CHECK_EQ_U32(ndz_get_info(z)->rom_size, used);
        CHECK_EQ_U32(ndz_get_info(z)->crc32, rom_crc32(r, used));
        c = rom_cache_new(used, 4u << 20, fill, z);
        buf = malloc(NDZ_PAGE);
        for (off = 0; off < used; off += NDZ_PAGE) { /* sequential through the cache, 32 KB at a time */
            n = used - off < NDZ_PAGE ? used - off : NDZ_PAGE;
            rom_cache_read(c, off, buf, n);
            if (memcmp(buf, r + off, n)) mism++;
        }
        for (i = 0; i < 20000; i++) { /* and random 512 B reads */
            off = (uint32_t)(((uint64_t)rand() * 32768 + (uint32_t)rand()) % (used - 512));
            rom_cache_read(c, off, buf, 512);
            if (memcmp(buf, r + off, 512)) mism++;
        }
        CHECK_EQ_U32(mism, 0);
        {   FILE *o = fopen(path, "rb"); long sz; fseek(o, 0, SEEK_END); sz = ftell(o); fclose(o);
            printf("  %s: %.2f MiB used -> %.2f MiB ndz, %u pages, save type %u size %u, mismatches %u\n", G[g],
                   used / 1048576.0, sz / 1048576.0, (unsigned)ndz_get_info(z)->pages, ndz_get_info(z)->save_type,
                   1u << ndz_get_info(z)->save_log2, mism); }
        rom_cache_free(c); free(buf); ndz_close_file(z); free(r);
    }
}

/* ndz: the shared vector small.ndz (made by tools/ndz.py, ROM regenerated here from vec.h), inflate on
 * stored / fixed / dynamic blocks and damaged input; on the host also the 8 homebrew ROMs round trip
 * through tools/ndz.py (whole, and split into parts). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "check.h"
#include "ndz.h"
#include "inflate.h"
#include "vec.h"

static uint8_t rom[VEC_SIZE];

static int mem_read(void *ctx, uint32_t off, void *dst, uint32_t n)
{
    const uint8_t *m = ctx; /* first 4 bytes of the ctx buffer hold its length */
    uint32_t len = m[0] | m[1] << 8 | m[2] << 16 | (uint32_t)m[3] << 24;
    if (off > len || n > len - off) return -1;
    memcpy(dst, m + 4 + off, n);
    return 0;
}

static uint8_t *slurp(const char *path, uint32_t *len, uint32_t lead)
{
    FILE *f = fopen(path, "rb");
    uint8_t *b;
    long n;
    if (!f) return NULL;
    fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
    b = malloc((size_t)n + lead);
    if (fread(b + lead, 1, (size_t)n, f) != (size_t)n) { fclose(f); free(b); return NULL; }
    fclose(f);
    *len = (uint32_t)n;
    return b;
}

static void inflate_tests(void)
{
    static const uint8_t fixed[] = {0xcb, 0x48, 0xcd, 0xc9, 0xc9, 0x57, 0xc8, 0x40, 0x27, 0x01};
    static const uint8_t stored[] = {0x01, 0x06, 0x00, 0xf9, 0xff, 0x61, 0x62, 0x63, 0x64, 0x65, 0x66};
    uint8_t out[32];
    CHECK_EQ_U32(rom_inflate(fixed, sizeof fixed, out, 23), 0);
    CHECK_MEM(out, "hello hello hello hello", 23);
    CHECK_EQ_U32(rom_inflate(stored, sizeof stored, out, 6), 0);
    CHECK_MEM(out, "abcdef", 6);
    CHECK(rom_inflate(fixed, sizeof fixed, out, 22) != 0);       /* output longer than the buffer */
    CHECK(rom_inflate(fixed, sizeof fixed, out, 24) != 0);       /* stream ends early */
    CHECK(rom_inflate(fixed, 5, out, 23) != 0);                  /* truncated input */
    CHECK(rom_inflate(stored, 8, out, 6) != 0);
    {   uint8_t bad[] = {0x07, 0, 0, 0};                          /* block type 3 */
        CHECK(rom_inflate(bad, sizeof bad, out, 4) != 0); }
}

static void vector_tests(void)
{
    uint32_t len, i, bad = 0;
    uint8_t *file = slurp("tests/suites/ndz/small.ndz", &len, 4), *pg = malloc(NDZ_PAGE);
    ndz *z = ndz_open_file("tests/suites/ndz/small.ndz");
    const ndz_info *f;
    CHECK(z != NULL && file != NULL);
    if (!z || !file) return;
    f = ndz_get_info(z);
    CHECK_EQ_U32(f->rom_size, VEC_SIZE);
    CHECK_EQ_U32(f->pages, 4);
    CHECK_EQ_U32(f->orig_size, VEC_SIZE);
    CHECK_EQ_U32(f->part_size, 0);
    CHECK_EQ_U32(f->crc32, rom_crc32(rom, VEC_SIZE));
    CHECK_EQ_U32(rom_crc32("123456789", 9), 0xCBF43926u);
    CHECK_MEM(f->game_code, "AMCE", 4);
    CHECK_EQ_U32(f->save_type, 2);       /* FLASH */
    CHECK_EQ_U32(f->save_log2, 18);      /* 256 KB */
    CHECK_EQ_U32(f->chip_id, 0x204013);
    CHECK_MEM(f->cart_header, rom, 0x200);
    CHECK_MEM(f->banner, rom + VEC_BANNER, NDZ_BANNER);
    for (i = 0; i < f->pages; i++) {
        uint32_t n = VEC_SIZE - i * NDZ_PAGE;
        if (n > NDZ_PAGE) n = NDZ_PAGE;
        if (ndz_read_page(z, i, pg) || memcmp(pg, rom + i * NDZ_PAGE, n)) bad++;
        if (n < NDZ_PAGE) { uint32_t k; for (k = n; k < NDZ_PAGE; k++) if (pg[k]) { bad++; break; } }
    }
    CHECK_EQ_U32(bad, 0);
    CHECK(ndz_read_page(z, 4, pg) != 0 && pg[0] == 0xFF && pg[NDZ_PAGE - 1] == 0xFF);
    /* fe/polish1: a page from its span's bytes (romsrc's read-ahead) is the page ndz_read_page gives; all the pages' bytes
     * in one read; a wrong length or page fails */
    {
        static uint8_t run[4 * NDZ_PAGE], pg2[NDZ_PAGE];
        uint32_t off0, len0, off, len, at = 0;
        CHECK(ndz_page_span(z, 0, &off0, &len0) == 0);
        CHECK(ndz_page_span(z, f->pages, &off, &len) != 0);
        ndz_page_span(z, f->pages - 1, &off, &len);
        CHECK(off + len - off0 <= sizeof run && ndz_read_raw(z, off0, run, off + len - off0) == 0);
        for (i = 0, bad = 0; i < f->pages; i++) {
            ndz_page_span(z, i, &off, &len);
            if (off != off0 + at) bad++;
            if (ndz_page_from(z, i, run + at, len, pg) || ndz_read_page(z, i, pg2) || memcmp(pg, pg2, NDZ_PAGE)) bad++;
            at += len;
        }
        CHECK_EQ_U32(bad, 0);
        CHECK(ndz_page_from(z, 0, run, len0 - 1, pg) != 0 && pg[0] == 0xFF);
        CHECK(ndz_page_from(z, f->pages, run, len0, pg) != 0);
    }
    ndz_close_file(z);

    /* damaged files are refused or fail the page read, never crash */
    {   ndz_io io = {mem_read, file};
        uint32_t k;
        file[0] = len & 255; file[1] = len >> 8 & 255; file[2] = len >> 16 & 255; file[3] = len >> 24;
        z = ndz_open(io);
        CHECK(z != NULL);
        ndz_close(z);
        file[4] ^= 1;                                              /* magic */
        CHECK(ndz_open(io) == NULL);
        file[4] ^= 1;
        file[4 + 4] ^= 1;                                          /* header size */
        CHECK(ndz_open(io) == NULL);
        file[4 + 4] ^= 1;
        file[4 + 16] ^= 1;                                         /* page count */
        CHECK(ndz_open(io) == NULL);
        file[4 + 16] ^= 1;
        /* flip bytes inside page 0's compressed data: the page read must not return success with wrong data */
        z = ndz_open(io);
        {   uint32_t off0 = file[4 + NDZ_TABLE_OFF] | file[4 + NDZ_TABLE_OFF + 1] << 8 | file[4 + NDZ_TABLE_OFF + 2] << 16;
            uint32_t tampered = 0, silent = 0;
            for (k = 0; k < 64; k++) {
                file[4 + off0 + k] ^= 0x55;
                if (ndz_read_page(z, 0, pg)) tampered++; else if (memcmp(pg, rom, NDZ_PAGE)) silent++;
                file[4 + off0 + k] ^= 0x55;
            }
            CHECK(tampered > 0);
            CHECK_EQ_U32(ndz_read_page(z, 0, pg), 0);
            CHECK_MEM(pg, rom, NDZ_PAGE);
            printf("  tampered page 0: %u of 64 flips detected, %u silent corruptions (no checksum in a page)\n", (unsigned)tampered, (unsigned)silent);
        }
        ndz_close(z);
        /* truncated file: the table does not fit */
        file[0] = 0x40; file[1] = 0; file[2] = 0; file[3] = 0;
        CHECK(ndz_open(io) == NULL);
    }
    free(file); free(pg);
}

#ifndef __arm__
static const char *HB[] = {"delve", "jamclown", "minecraftds", "nmap", "rockwrestler", "speedtrap", "spirits_ds", "traffic_escape"};
#define HBDIR NDSPIRE_TESTROMS_DIR

static uint32_t trim_of(const uint8_t *r, uint32_t n)
{
    uint32_t used = n >= 0x84 ? r[0x80] | r[0x81] << 8 | r[0x82] << 16 | (uint32_t)r[0x83] << 24 : 0;
    return used < 0x200 || used > n ? n : used;
}

static void homebrew_tests(void)
{
    unsigned i, nsplit = 0, mism = 0, total_rom = 0, total_ndz = 0;
    char cmd[1024], path[256];
    system("mkdir -p build/tests/ndz");
    for (i = 0; i < 8; i++) {
        int split;
        for (split = 0; split < 2; split++) {
            uint32_t rl, k, pages;
            uint8_t *r, *pg = malloc(NDZ_PAGE);
            ndz *z;
            snprintf(cmd, sizeof cmd, "python3 tools/ndz.py -o build/tests/ndz%s %s '%s%s.nds' >/dev/null",
                     split ? "s" : "", split ? "--split 0.25" : "", HBDIR, HB[i]);
            CHECK_EQ_U32(system(cmd), 0);
            snprintf(path, sizeof path, HBDIR "%s.nds", HB[i]);
            r = slurp(path, &rl, 0);
            snprintf(path, sizeof path, "build/tests/ndz%s/%s.ndz", split ? "s" : "", HB[i]);
            z = ndz_open_file(path);
            CHECK(r && z);
            if (!r || !z) { free(pg); free(r); continue; }
            CHECK_EQ_U32(ndz_get_info(z)->rom_size, trim_of(r, rl));
            CHECK_EQ_U32(ndz_get_info(z)->crc32, rom_crc32(r, trim_of(r, rl)));
            CHECK_EQ_U32(ndz_get_info(z)->orig_size, rl);
            if (split) { uint32_t ps = ndz_get_info(z)->part_size; CHECK(ps == 262144 || ps == 0); nsplit += ps != 0; }
            pages = ndz_get_info(z)->pages;
            for (k = 0; k < pages; k++) {
                uint32_t n = trim_of(r, rl) - k * NDZ_PAGE;
                if (n > NDZ_PAGE) n = NDZ_PAGE;
                if (ndz_read_page(z, k, pg) || memcmp(pg, r + k * NDZ_PAGE, n)) mism++;
            }
            if (!split) {
                FILE *f = fopen(path, "rb"); long sz;
                fseek(f, 0, SEEK_END); sz = ftell(f); fclose(f);
                total_rom += trim_of(r, rl); total_ndz += (unsigned)sz;
            }
            ndz_close_file(z); free(pg); free(r);
        }
    }
    CHECK_EQ_U32(mism, 0);
    CHECK(nsplit >= 4);
    printf("  8 homebrew ROMs: %u B trimmed -> %u B ndz, %u page mismatches\n", total_rom, total_ndz, mism);
}
#endif

void suite_run(void)
{
    vec_gen(rom);
    inflate_tests();
    vector_tests();
#ifndef __arm__
    /* the committed vector is what the Python packer makes today from the same generator */
    system("mkdir -p build/tests");
    CHECK_EQ_U32(system("python3 tests/suites/ndz/gen_vectors.py build/tests/small_regen.ndz >/dev/null"), 0);
    {   uint32_t a, b;
        uint8_t *x = slurp("tests/suites/ndz/small.ndz", &a, 0), *y = slurp("build/tests/small_regen.ndz", &b, 0);
        CHECK(x && y && a == b && !memcmp(x, y, a));
        free(x); free(y);
    }
    homebrew_tests();
#endif
}

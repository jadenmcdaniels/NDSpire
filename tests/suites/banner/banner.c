/* banner: icon RGB565 CRC-32 of src/rom/banner.c vs a C port of NooDS ui/nds_icon.cpp's decode
 * (ds-ref/NooDS-upstream, tile shuffle and 5->8 bit expansion copied) reduced to RGB565 the same way.
 * Host: the 8 homebrew ROMs, read flat and through .ndz. Both targets: the synthetic vector ROM. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "check.h"
#include "banner.h"
#include "ndz.h"
#include "vec.h"

/* ---- oracle: nds_icon.cpp NdsIcon::NdsIcon(), file reads replaced by memory, uint32_t ABGR out ---- */
static void oracle_icon(const uint8_t *rom, uint32_t len, uint32_t icon[32 * 32])
{
    uint32_t off = rom[0x68] | rom[0x69] << 8 | rom[0x6A] << 16 | (uint32_t)rom[0x6B] << 24, tiles[32 * 32];
    const uint8_t *data, *palette;
    int i, j, k;
    if (off + 0x240 > len) { memset(icon, 0, 32 * 32 * 4); return; }
    data = rom + off + 0x20; palette = rom + off + 0x220;
    for (i = 0; i < 32 * 32; i++) {
        uint8_t index = (i & 1) ? ((data[i / 2] & 0xF0) >> 4) : (data[i / 2] & 0x0F);
        uint16_t color = index ? (uint16_t)(palette[index * 2] | palette[index * 2 + 1] << 8) : 0xFFFF;
        uint8_t r = ((color >> 0) & 0x1F) * 255 / 31, g = ((color >> 5) & 0x1F) * 255 / 31, b = ((color >> 10) & 0x1F) * 255 / 31;
        tiles[i] = (0xFFu << 24) | (b << 16) | (g << 8) | r;
    }
    for (i = 0; i < 4; i++)
        for (j = 0; j < 8; j++)
            for (k = 0; k < 4; k++)
                memcpy(&icon[256 * i + 32 * j + 8 * k], &tiles[256 * i + 8 * j + 64 * k], 8 * sizeof(uint32_t));
}

static uint32_t oracle_crc565(const uint8_t *rom, uint32_t len)
{
    uint32_t icon[1024], i;
    uint16_t px[1024];
    oracle_icon(rom, len, icon);
    for (i = 0; i < 1024; i++) {
        uint32_t r = icon[i] & 255, g = icon[i] >> 8 & 255, b = icon[i] >> 16 & 255;
        px[i] = (uint16_t)((r >> 3) << 11 | (g >> 2) << 5 | (b >> 3));
    }
    return rom_crc32(px, sizeof px);
}

static uint32_t mine_crc565(const uint8_t *banner)
{
    uint16_t px[1024];
    banner_icon_rgb565(banner, px);
    return rom_crc32(px, sizeof px);
}

static uint8_t rom[VEC_SIZE];

static void synthetic(void)
{
    uint8_t b[NDZ_BANNER];
    uint16_t px[1024];
    char t[64];
    ndz *z = ndz_open_file("tests/suites/ndz/small.ndz");
    vec_gen(rom);
    CHECK_EQ_U32(mine_crc565(rom + VEC_BANNER), oracle_crc565(rom, VEC_SIZE));
    if (z) { CHECK_EQ_U32(mine_crc565(ndz_get_info(z)->banner), oracle_crc565(rom, VEC_SIZE)); ndz_close_file(z); }
    /* hand-made icon: tile 1 (x 8..15, y 0..7) pixel 0 = palette 1 (pure red), all else index 0 = opaque white;
     * tile 5 (x 8..15, y 8..15) pixel 63 = palette 2 (green 0x03E0) */
    memset(b, 0, sizeof b);
    b[0x20 + 32 * 1] = 0x01;
    b[0x20 + 32 * 5 + 31] = 0x20;
    b[0x220 + 2] = 0x1F; b[0x220 + 3] = 0x00;
    b[0x220 + 4] = 0xE0; b[0x220 + 5] = 0x03;
    banner_icon_rgb565(b, px);
    CHECK_EQ_U32(px[0], 0xFFFF);
    CHECK_EQ_U32(px[8], 0xF800);                       /* tile 1 pixel 0: red */
    CHECK_EQ_U32(px[15 * 32 + 15], 0x07E0);            /* tile 5 pixel 63: green */
    CHECK_EQ_U32(px[1], 0xFFFF);
    /* titles */
    memset(b, 0, sizeof b);
    {   const char *s = "Hi\nthere"; int i;
        for (i = 0; s[i]; i++) b[0x240 + 0x100 + 2 * i] = (uint8_t)s[i];
        b[0x240 + 0x100 + 2 * 3 + 1] = 0x30;           /* a CJK unit becomes '?' */
        banner_title(b, 1, t, sizeof t);
        CHECK(!strcmp(t, "Hi ?here"));
        banner_title(b, 1, t, 4);
        CHECK(!strcmp(t, "Hi "));
        banner_title(b, 0, t, sizeof t);
        CHECK(!strcmp(t, ""));
        banner_title(b, 9, t, sizeof t);
        CHECK(!strcmp(t, ""));
    }
}

#ifndef __arm__
static const char *HB[] = {"delve", "jamclown", "minecraftds", "nmap", "rockwrestler", "speedtrap", "spirits_ds", "traffic_escape"};

static void homebrew(void)
{
    unsigned i, ok = 0, nonwhite = 0, nobanner = 0;
    char cmd[512], path[256];
    system("mkdir -p build/tests/banner");
    for (i = 0; i < 8; i++) {
        FILE *f;
        long n;
        uint8_t *r;
        uint32_t off, c1, c2;
        ndz *z;
        uint16_t px[1024];
        char t[80];
        snprintf(path, sizeof path, NDSPIRE_TESTROMS_DIR "%s.nds", HB[i]);
        f = fopen(path, "rb");
        if (!f) { CHECK(0); continue; }
        fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
        r = malloc((size_t)n);
        CHECK(fread(r, 1, (size_t)n, f) == (size_t)n);
        fclose(f);
        off = r[0x68] | r[0x69] << 8 | r[0x6A] << 16 | (uint32_t)r[0x6B] << 24;
        if (!off || off + NDZ_BANNER > (uint32_t)n) { /* no banner (rockwrestler): .ndz stores zeros */
            static const uint8_t zero[NDZ_BANNER];
            nobanner++;
            snprintf(cmd, sizeof cmd, "python3 tools/ndz.py -o build/tests/banner '%s' >/dev/null", path);
            CHECK_EQ_U32(system(cmd), 0);
            snprintf(path, sizeof path, "build/tests/banner/%s.ndz", HB[i]);
            z = ndz_open_file(path);
            CHECK(z != NULL);
            if (z) { CHECK_MEM(ndz_get_info(z)->banner, zero, NDZ_BANNER); ndz_close_file(z); }
            free(r);
            continue;
        }
        c1 = mine_crc565(r + off); c2 = oracle_crc565(r, (uint32_t)n);
        CHECK_EQ_U32(c1, c2);
        ok += c1 == c2;
        banner_icon_rgb565(r + off, px);
        { unsigned k; for (k = 0; k < 1024; k++) if (px[k] != 0xFFFF) { nonwhite++; break; } }
        snprintf(cmd, sizeof cmd, "python3 tools/ndz.py -o build/tests/banner '%s' >/dev/null", path);
        CHECK_EQ_U32(system(cmd), 0);
        snprintf(path, sizeof path, "build/tests/banner/%s.ndz", HB[i]);
        z = ndz_open_file(path);
        CHECK(z != NULL);
        if (z) {
            CHECK_MEM(ndz_get_info(z)->banner, r + off, NDZ_BANNER);   /* stored banner == the ROM's */
            CHECK_EQ_U32(mine_crc565(ndz_get_info(z)->banner), c2);
            banner_title(ndz_get_info(z)->banner, 1, t, sizeof t);
            CHECK(strlen(t) > 0);
            printf("  %-14s icon crc %08x  title \"%s\"\n", HB[i], (unsigned)c1, t);
            ndz_close_file(z);
        }
        free(r);
    }
    CHECK_EQ_U32(ok, 8 - nobanner);
    CHECK_EQ_U32(nobanner, 1);
    CHECK(nonwhite >= 6);
}
#endif

void suite_run(void)
{
    synthetic();
#ifndef __arm__
    homebrew();
#endif
}

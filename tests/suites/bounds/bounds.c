/* bounds: reads and writes behind an array, found by the audit of December 2026 and its check: the DLDI scan at the end of
 * a section (#94), three BIOS tables (#107), the microphone without samples and behind them (#98), and polygons of 11 to
 * 16 corners, which crashed every rasterizer (#93). Those go the whole way: a program (quad.c) sends quads that cross
 * themselves at the camera to the geometry engine, and both renderers draw them. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "check.h"
#include "fe_api.h"
#include "devices.h"

int bounds_dldi(void);
int bounds_tables(void);
int bounds_mic(void);
int bounds_corners(const int32_t *q);

uint8_t bounds_rom[0x10000];
uint32_t bounds_romn = sizeof bounds_rom;
uint32_t rom_size(void) { return bounds_romn; }
int32_t rom_read(uint32_t off, void *dst, uint32_t len)
{
    if (off >= bounds_romn) return 0;
    if (len > bounds_romn - off) len = bounds_romn - off;
    memcpy(dst, bounds_rom + off, len);
    return (int32_t) len;
}
static uint32_t pic[2][NDS_SCREEN_W * NDS_SCREEN_H];
static const uint32_t clear_colour = 0x3F << 12;   /* the program's blue: 6 bits a channel, blue on top */
static int keep;
int fe_vblank(const nds_frame_t *f)
{
    if (f->frame_no == 7 && f->fb[0]) memcpy(pic[keep], f->fb[0], sizeof pic[keep]);
    return 0;
}

/* the matrix (20.12) and the corners (4.12): from a search through 1.2 billion random quads, 16 corners the most */
static const struct { int corners; int32_t q[28]; } quads[] = {
    { 16, { -1219, 434, -3190, -2230, -1949, 2115, 1794, 3278, -3469, -1639, -2542, -3827, -2370, -2995, 334, 1125,
            19072, -25895, 12466, 21698, 31618, -17656, 28850, -30288, 18722, -26156, 12847, -20217 } },
    { 16, { -253, 128, 390, 142, 219, -34, 284, -182, -282, -275, 82, 410, 256, 43, 272, 58,
            2189, -1527, -20716, -7546, -2747, 7797, 4374, 2248, -25315, 26842, -17353, 30573 } },
    { 16, { 336, 1852, -875, -1877, 426, -1059, 1304, 286, -1727, -624, -966, 1875, -104, -777, 71, 1647,
            5859, 1679, 26787, 12057, 4365, -32183, -31640, 6431, 12594, 11561, -2945, -14471 } },
    { 15, { 5448, 2212, 5447, 1166, 2092, 4144, -2676, 4227, 3264, -1107, 311, 6689, -7342, 8095, -5215, -5040,
            10052, -28944, -21973, 29238, 23677, 19104, -17880, -30934, -6792, -15085, -10085, 22631 } },
};
static void w32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t) (v >> (8 * i)); }

static void corners(int wbuf)
{
    static const uint32_t flags[2] = { 0, NDS_OPT_R3D_FAST };
    for (unsigned k = 0; k < sizeof quads / sizeof *quads; k++) {
        CHECK_EQ_U32((uint32_t) bounds_corners(quads[k].q), (uint32_t) quads[k].corners);
        memset(bounds_rom, 0, sizeof bounds_rom);
        bounds_romn = sizeof bounds_rom;
        FILE *f = fopen(QUAD_BIN, "rb");
        size_t n = f ? fread(bounds_rom + 0x4000, 1, 0x3000, f) : 0;
        if (f) fclose(f);
        CHECK(n > 0x100);
        for (int i = 0; i < 28; i++) w32(bounds_rom + 0x4004 + i * 4, (uint32_t) quads[k].q[i]);
        w32(bounds_rom + 0x4004 + 28 * 4, (uint32_t) wbuf << 1);
        memcpy(bounds_rom + 0x0C, "ZZZZ", 4);
        w32(bounds_rom + 0x20, 0x4000); w32(bounds_rom + 0x24, 0x02000000); w32(bounds_rom + 0x28, 0x02000000); w32(bounds_rom + 0x2C, 0x3000);
        w32(bounds_rom + 0x30, 0xF000); w32(bounds_rom + 0x34, 0x02380000); w32(bounds_rom + 0x38, 0x02380000); w32(bounds_rom + 0x3C, 4);
        w32(bounds_rom + 0x80, sizeof bounds_rom); w32(bounds_rom + 0x84, 0x4000);
        w32(bounds_rom + 0xF000, 0xEAFFFFFEu);
        for (keep = 0; keep < 2; keep++) {
            nds_options_t opt = { FE_API_VERSION, NDS_OPT_ROM_STREAM | flags[keep], 0, 4096 };
            memset(pic[keep], 0, sizeof pic[keep]);
            CHECK(nds_core_open(&opt) == 0);
            CHECK_EQ_U32(nds_core_run(8), 8);
            nds_core_close();
        }
        /* the two pictures: the quad is there, over the same pixels, in the same colours but for the last levels (the fast
         * renderer's rounding, DESIGN.md 7) */
        uint32_t drawn = 0, cover = 0, off = 0;
        for (int i = 0; i < NDS_SCREEN_W * NDS_SCREEN_H; i++) {
            const uint32_t a = pic[0][i] & 0x3FFFF, b = pic[1][i] & 0x3FFFF;
            const int inA = a != clear_colour, inB = b != clear_colour;
            drawn += inA;
            cover += inA != inB;
            for (int c = 0; c < 18; c += 6) if (inA && inB && abs((int) (a >> c & 0x3F) - (int) (b >> c & 0x3F)) > 3) { off++; break; }
        }
        printf("  %d corners, %s: %u pixels drawn, %u by one renderer only, %u in another colour\n", quads[k].corners, wbuf ? "W" : "Z", (unsigned) drawn, (unsigned) cover, (unsigned) off);
        CHECK(drawn > 4000);
        /* the first quad runs along the far plane for 24 lines: with Z its depth there is the clear plane's own, and the
         * last bit of each renderer's rounding decides which pixels pass. With W every pixel is in front of it */
        CHECK(cover == 0 || (k == 0 && !wbuf && cover < 1500));
        CHECK(off < drawn / 100);
    }
}

void suite_run(void)
{
    CHECK_EQ_U32((uint32_t) bounds_dldi(), 0);
    CHECK_EQ_U32((uint32_t) bounds_tables(), 0);
    CHECK_EQ_U32((uint32_t) bounds_mic(), 0);
    corners(0);
    corners(1);
}

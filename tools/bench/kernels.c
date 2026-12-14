/* Video kernels: see kernels.h. Pixel format RGB555 (bit 15 set = transparent in line buffers). */
#include <string.h>
#include "kernels.h"

#define F_MASK 0x03E07C1Fu          /* RGB555 spread: fields 5 bits wide with 5-bit gaps */

static uint32_t lcg_state = 12345;
static uint32_t lcg(void) { lcg_state = lcg_state * 1664525u + 1013904223u; return lcg_state >> 8; }

/* ---- inputs and outputs ---- */
static uint16_t map[32 * 32];               /* text map: tile 0-1023, hflip 10, vflip 11, palette 12-15 */
static uint32_t tiles4[1024 * 8];           /* 4bpp tiles: 8 words each */
static uint16_t pal[256];
static uint16_t palt[256];                  /* pal with index 0 of every 16 = 0x8000 (made when the palette is written) */
static uint8_t tiles8[1024 * 64];           /* 8bpp tiles */
static uint16_t extpal[16 * 256];
static uint16_t extpalt[16 * 256];          /* the same for the extended palettes */
static uint16_t layer[5][W + 16] __attribute__((aligned(4)));  /* 4 BG + OBJ line buffers */
static uint16_t lineB[W] __attribute__((aligned(4))), lineT[W] __attribute__((aligned(4)));
static uint16_t tex[64 * 64];
static int32_t mtx[16];
static int32_t verts[6400 * 3];
static int32_t clip_out[6400 * 4];
static uint8_t ids[H][W];
static uint16_t frame[H][W] __attribute__((aligned(4)));
static uint32_t zfr[H][W];
static uint8_t fogtab[128];

#define SCROLL_X 13
#define SCROLL_Y 5

void bench_init(void)
{
    lcg_state = 12345;
    for (int i = 0; i < 32 * 32; i++) {
        uint32_t r = lcg();
        map[i] = (r & 0x3FF) | ((r >> 4 & 1) << 10) | ((r >> 5 & 1) << 11) | ((r >> 8 & 15) << 12);
    }
    for (int i = 0; i < 1024 * 8; i++) {
        uint32_t r = lcg() * 2654435761u;
        tiles4[i] = (lcg() & 3) ? r : 0x11111111u * 0;   /* a quarter of the rows are all transparent */
    }
    for (int i = 0; i < 256; i++) pal[i] = lcg() & 0x7FFF;
    for (int i = 0; i < 1024 * 64; i++) tiles8[i] = (lcg() & 3) ? lcg() : 0;
    for (int i = 0; i < 16 * 256; i++) extpal[i] = lcg() & 0x7FFF;
    for (int i = 0; i < 256; i++) palt[i] = (i & 15) ? pal[i] : 0x8000;
    for (int i = 0; i < 16 * 256; i++) extpalt[i] = (i & 255) ? extpal[i] : 0x8000;
    for (int l = 0; l < 5; l++)
        for (int x = 0; x < W + 16; x++) layer[l][x] = (lcg() & 3) ? (lcg() & 0x7FFF) : 0x8000;
    for (int x = 0; x < W; x++) { lineB[x] = lcg() & 0x7FFF; lineT[x] = lcg() & 0x7FFF; }
    for (int i = 0; i < 64 * 64; i++) tex[i] = lcg() & 0x7FFF;
    for (int i = 0; i < 16; i++) mtx[i] = (int32_t) (lcg() & 0x3FFF) - 0x2000;
    mtx[15] = 0x1000;
    for (int i = 0; i < 6400 * 3; i++) verts[i] = (int32_t) (lcg() & 0xFFFFF) - 0x80000;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            ids[y][x] = (x / 24 + y / 20) & 7;
            frame[y][x] = lcg() & 0x7FFF;
            zfr[y][x] = (lcg() & 0xFFFF) << 4;
        }
    for (int i = 0; i < 128; i++) fogtab[i] = (i * 33 / 127) > 32 ? 32 : i * 33 / 127;
}

uint32_t fnv_bytes(const void *p, uint32_t n)
{
    const uint8_t *b = p;
    uint32_t h = 2166136261u;
    while (n--) h = (h ^ *b++) * 16777619u;
    return h;
}

/* ---- 1. text BG, 4bpp, 256 px lines, scrolled (SCROLL_X, SCROLL_Y); transparent = 0x8000 ---- */
static uint16_t bg4_out[H][W] __attribute__((aligned(4)));

static void r_bg4(void)
{
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            int sx = x + SCROLL_X, sy = y + SCROLL_Y;
            uint16_t e = map[((sy >> 3) & 31) * 32 + ((sx >> 3) & 31)];
            int px = sx & 7, py = sy & 7;
            if (e & 0x400) px = 7 - px;
            if (e & 0x800) py = 7 - py;
            uint32_t row = tiles4[(e & 0x3FF) * 8 + py];
            uint32_t c = (row >> (px * 4)) & 15;
            bg4_out[y][x] = c ? pal[(e >> 12) * 16 + c] : 0x8000;
        }
}

static void k_bg4(void)
{
    for (int y = 0; y < H; y++) {
        int sy = y + SCROLL_Y;
        const uint16_t *mrow = &map[((sy >> 3) & 31) * 32];
        int py0 = sy & 7;
        uint16_t line[W + 8] __attribute__((aligned(4)));
        uint16_t *o = line;
        for (int t = 0; t < 33; t++) {
            uint16_t e = mrow[((SCROLL_X >> 3) + t) & 31];
            uint32_t row = tiles4[(e & 0x3FF) * 8 + ((e & 0x800) ? 7 - py0 : py0)];
            const uint16_t *p = &palt[(e >> 12) * 16];
            if (!row) {                       /* all transparent: 4 words */
                ((uint32_t *) o)[0] = ((uint32_t *) o)[1] = ((uint32_t *) o)[2] = ((uint32_t *) o)[3] = 0x80008000u;
                o += 8;
                continue;
            }
            if (e & 0x400) {                  /* hflip: reverse the nibbles */
                row = ((row & 0x0F0F0F0Fu) << 4) | ((row >> 4) & 0x0F0F0F0Fu);
                row = ((row & 0x00FF00FFu) << 8) | ((row >> 8) & 0x00FF00FFu);
                row = (row << 16) | (row >> 16);
            }
            for (int i = 0; i < 4; i++) {
                ((uint32_t *) o)[i] = p[row & 15] | (uint32_t) p[(row >> 4) & 15] << 16;
                row >>= 8;
            }
            o += 8;
        }
        memcpy(bg4_out[y], line + (SCROLL_X & 7), W * 2);
    }
}
static const void *o_bg4(void) { return bg4_out; }

/* ---- 2. identity extended-tile BG: 8bpp tiles, per-tile ext palette, dx=1 dy=0 ---- */
static uint16_t ext_out[H][W] __attribute__((aligned(4)));

static void r_ext(void)
{
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            uint16_t e = map[((y >> 3) & 31) * 32 + ((x >> 3) & 31)];
            uint8_t c = tiles8[(e & 0x3FF) * 64 + (y & 7) * 8 + (x & 7)];
            ext_out[y][x] = c ? extpal[(e >> 12) * 256 + c] : 0x8000;
        }
}

static void k_ext(void)
{
    for (int y = 0; y < H; y++) {
        const uint16_t *mrow = &map[((y >> 3) & 31) * 32];
        uint16_t *o = ext_out[y];
        for (int t = 0; t < 32; t++) {
            uint16_t e = mrow[t];
            const uint8_t *s = &tiles8[(e & 0x3FF) * 64 + (y & 7) * 8];
            uint32_t w0 = ((const uint32_t *) s)[0], w1 = ((const uint32_t *) s)[1];
            const uint16_t *p = &extpalt[(e >> 12) * 256];
            if (!(w0 | w1)) {
                ((uint32_t *) o)[0] = ((uint32_t *) o)[1] = ((uint32_t *) o)[2] = ((uint32_t *) o)[3] = 0x80008000u;
                o += 8;
                continue;
            }
            ((uint32_t *) o)[0] = p[w0 & 255] | (uint32_t) p[(w0 >> 8) & 255] << 16;
            ((uint32_t *) o)[1] = p[(w0 >> 16) & 255] | (uint32_t) p[w0 >> 24] << 16;
            ((uint32_t *) o)[2] = p[w1 & 255] | (uint32_t) p[(w1 >> 8) & 255] << 16;
            ((uint32_t *) o)[3] = p[(w1 >> 16) & 255] | (uint32_t) p[w1 >> 24] << 16;
            o += 8;
        }
    }
}
static const void *o_ext(void) { return ext_out; }

/* ---- 3. compose: 4 BG lines + OBJ line by priority (BG priorities 2,0,3,1; OBJ priority 1 wins ties
 * over a BG of the same priority); backdrop 0 ---- */
static uint16_t comp_out[H][W] __attribute__((aligned(4)));
static const uint8_t bgprio[4] = { 2, 0, 3, 1 };

static void r_comp(void)
{
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            uint16_t best = 0;
            int bp = 9;
            for (int l = 0; l < 4; l++) {
                uint16_t c = layer[l][x + (y & 7)];
                if (!(c & 0x8000) && bgprio[l] < bp) { bp = bgprio[l]; best = c; }
            }
            uint16_t c = layer[4][x + (y & 7)];
            if (!(c & 0x8000) && 1 <= bp) best = c;
            comp_out[y][x] = best;
        }
}

static void k_comp(void)
{
    /* layers in priority order: BG1 (0), BG3 (1) + OBJ over it, BG0 (2), BG2 (3): the first opaque wins */
    for (int y = 0; y < H; y++) {
        const uint16_t *l1 = &layer[1][y & 7], *l4 = &layer[4][y & 7], *l3 = &layer[3][y & 7];
        const uint16_t *l0 = &layer[0][y & 7], *l2 = &layer[2][y & 7];
        uint16_t *o = comp_out[y];
        for (int x = 0; x < W; x++) {
            uint32_t c = l1[x];
            if (c & 0x8000) { c = l4[x];
            if (c & 0x8000) { c = l3[x];
            if (c & 0x8000) { c = l0[x];
            if (c & 0x8000) { c = l2[x];
            if (c & 0x8000) c = 0; } } } }
            o[x] = c;
        }
    }
}
static const void *o_comp(void) { return comp_out; }

/* ---- 4. alpha blend of two line buffers, EVA + EVB <= 16 (3 values per frame), per line ---- */
static uint16_t blend_out[H][W] __attribute__((aligned(4)));
static const uint8_t evas[4] = { 9, 5, 12, 16 }, evbs[4] = { 7, 11, 4, 0 };

static void r_blend(void)
{
    for (int y = 0; y < H; y++) {
        int ea = evas[y & 3], eb = evbs[y & 3];
        for (int x = 0; x < W; x++) {
            uint32_t a = lineT[x], b = lineB[x];
            uint32_t r = ((a & 31) * ea + (b & 31) * eb) >> 4;
            uint32_t g = (((a >> 5) & 31) * ea + ((b >> 5) & 31) * eb) >> 4;
            uint32_t bl = (((a >> 10) & 31) * ea + ((b >> 10) & 31) * eb) >> 4;
            blend_out[y][x] = r | g << 5 | bl << 10;
        }
    }
}

static void k_blend(void)
{
    for (int y = 0; y < H; y++) {
        uint32_t ea = evas[y & 3], eb = evbs[y & 3];
        const uint32_t *t = (const uint32_t *) lineT, *b = (const uint32_t *) lineB;
        uint32_t *o = (uint32_t *) blend_out[y];
        for (int x = 0; x < W / 2; x++) {
            uint32_t a = t[x], c = b[x], lo, hi;
            lo = ((a & 0xFFFF) | (a << 16)) & F_MASK;       /* pixel 0: spread */
            hi = ((a >> 16) | (a & 0xFFFF0000u)) & F_MASK;
            uint32_t lo2 = ((c & 0xFFFF) | (c << 16)) & F_MASK;
            uint32_t hi2 = ((c >> 16) | (c & 0xFFFF0000u)) & F_MASK;
            lo = ((lo * ea + lo2 * eb) >> 4) & F_MASK;
            hi = ((hi * ea + hi2 * eb) >> 4) & F_MASK;
            o[x] = ((lo | lo >> 16) & 0xFFFF) | ((hi | hi >> 16) << 16);
        }
    }
}
static const void *o_blend(void) { return blend_out; }

/* ---- 5-8. 3D spans: 192 spans of 256 px (one frame); depth test z < zbuf, 16.16 interpolants ---- */
static uint16_t span_c[H][W] __attribute__((aligned(4)));
static uint32_t span_z[H][W];

static void span_reset(void)
{
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) { span_c[y][x] = 0; span_z[y][x] = zfr[y][x] + 0x100000; }
}
#define SPAN_Z0(y) (0x80000u + (uint32_t) (y) * 0x1800u)
#define SPAN_DZ(y) (((y) & 15) * 0x80 + 0x20)

/* flat colour */
static void r_flat(void)
{
    for (int y = 0; y < H; y++) {
        uint32_t z = SPAN_Z0(y);
        for (int x = 0; x < W; x++, z += SPAN_DZ(y))
            if (z < span_z[y][x]) { span_z[y][x] = z; span_c[y][x] = 0x1234 + y; }
    }
}
static void k_flat(void)
{
    for (int y = 0; y < H; y++) {
        uint32_t z = SPAN_Z0(y), dz = SPAN_DZ(y), c = 0x1234 + y;
        uint32_t *zb = span_z[y];
        uint16_t *cb = span_c[y];
        for (int x = W; x; x -= 2) {
            uint32_t z1 = z + dz;
            if (z < zb[0]) { zb[0] = z; cb[0] = c; }
            if (z1 < zb[1]) { zb[1] = z1; cb[1] = c; }
            z = z1 + dz; zb += 2; cb += 2;
        }
    }
}

/* textured: u,v 16.16 stepped per px, 64x64 RGB555 texture, transparent texel (bit 15) not written */
#define SPAN_U0(y) ((uint32_t) (y) * 0x3000u)
#define SPAN_V0(y) ((uint32_t) (y) * 0x1100u)
static void r_tex(void)
{
    for (int y = 0; y < H; y++) {
        uint32_t z = SPAN_Z0(y), u = SPAN_U0(y), v = SPAN_V0(y);
        for (int x = 0; x < W; x++, z += SPAN_DZ(y), u += 0x9000, v += 0x3400) {
            uint16_t t = tex[((v >> 16) & 63) * 64 + ((u >> 16) & 63)];
            if (z < span_z[y][x] && !(t & 0x8000)) { span_z[y][x] = z; span_c[y][x] = t; }
        }
    }
}
static void k_tex(void)
{
    for (int y = 0; y < H; y++) {
        uint32_t z = SPAN_Z0(y), dz = SPAN_DZ(y), u = SPAN_U0(y), v = SPAN_V0(y);
        uint32_t *zb = span_z[y];
        uint16_t *cb = span_c[y];
        for (int x = W; x; x--) {
            if (z < *zb) {
                uint32_t t = tex[((v >> 10) & 0xFC0) + ((u >> 16) & 63)];
                if (!(t & 0x8000)) { *zb = z; *cb = t; }
            }
            z += dz; u += 0x9000; v += 0x3400; zb++; cb++;
        }
    }
}

/* Gouraud: r,g,b 16.16 each stepped per px, packed to RGB555 */
static void r_gour(void)
{
    for (int y = 0; y < H; y++) {
        uint32_t z = SPAN_Z0(y), r = 0x20000 + y * 0x100, g = 0x80000 + y * 0x200, b = 0x100000 + y * 0x80;
        for (int x = 0; x < W; x++, z += SPAN_DZ(y), r += 0x1A00, g += 0x0900, b += 0x1100)
            if (z < span_z[y][x]) {
                span_z[y][x] = z;
                span_c[y][x] = ((r >> 16) & 31) | (((g >> 16) & 31) << 5) | (((b >> 16) & 31) << 10);
            }
    }
}
static void k_gour(void)
{
    for (int y = 0; y < H; y++) {
        uint32_t z = SPAN_Z0(y), dz = SPAN_DZ(y), r = 0x20000 + y * 0x100, g = 0x80000 + y * 0x200,
                 b = 0x100000 + y * 0x80;
        uint32_t *zb = span_z[y];
        uint16_t *cb = span_c[y];
        for (int x = W; x; x--) {
            if (z < *zb) {
                *zb = z;
                *cb = ((r >> 16) & 31) | ((g >> 11) & 0x3E0) | ((b >> 6) & 0x7C00);
            }
            z += dz; r += 0x1A00; g += 0x0900; b += 0x1100; zb++; cb++;
        }
    }
}

/* depth-fail: every pixel fails the test (z starts above the buffer): the cheapest path */
static void span_reset_far(void)
{
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) { span_c[y][x] = 7; span_z[y][x] = 0x1000; }
}
static void r_dfail(void)
{
    for (int y = 0; y < H; y++) {
        uint32_t z = SPAN_Z0(y);
        for (int x = 0; x < W; x++, z += SPAN_DZ(y))
            if (z < span_z[y][x]) { span_z[y][x] = z; span_c[y][x] = 0x1234 + y; }
    }
}
static void k_dfail(void)
{
    for (int y = 0; y < H; y++) {
        uint32_t z = SPAN_Z0(y), dz = SPAN_DZ(y), c = 0x1234 + y;
        uint32_t *zb = span_z[y];
        uint16_t *cb = span_c[y];
        /* z only grows: once it passes the buffer's value it fails for the rest of this (constant-z) row */
        for (int x = W; x; x--) {
            if (z < *zb) { *zb = z; *cb = c; }
            z += dz; zb++; cb++;
        }
    }
}
static const void *o_span(void) { return span_c; }
static const void *o_dfail(void) { return span_c; }

/* ---- 9. vertex transform: s32 20.12 matrix, 3-component vertex (w = 1), 6,400 vertices ---- */
static void r_xform(void)
{
    for (int i = 0; i < 6400; i++) {
        int64_t x = verts[i * 3], y = verts[i * 3 + 1], z = verts[i * 3 + 2];
        for (int r = 0; r < 4; r++) {
            int64_t s = x * mtx[r] + y * mtx[4 + r] + z * mtx[8 + r] + ((int64_t) mtx[12 + r] << 12);
            clip_out[i * 4 + r] = (int32_t) (s >> 12);
        }
    }
}
static void k_xform(void)
{
    const int32_t m0 = mtx[0], m1 = mtx[1], m2 = mtx[2], m3 = mtx[3], m4 = mtx[4], m5 = mtx[5], m6 = mtx[6],
                  m7 = mtx[7], m8 = mtx[8], m9 = mtx[9], m10 = mtx[10], m11 = mtx[11], m12 = mtx[12],
                  m13 = mtx[13], m14 = mtx[14], m15 = mtx[15];
    const int32_t *v = verts;
    int32_t *o = clip_out;
    for (int i = 0; i < 6400; i++, v += 3, o += 4) {
        int32_t x = v[0], y = v[1], z = v[2];
        int64_t s;
        s = (int64_t) x * m0 + (int64_t) y * m4 + (int64_t) z * m8 + ((int64_t) m12 << 12);  o[0] = (int32_t) (s >> 12);
        s = (int64_t) x * m1 + (int64_t) y * m5 + (int64_t) z * m9 + ((int64_t) m13 << 12);  o[1] = (int32_t) (s >> 12);
        s = (int64_t) x * m2 + (int64_t) y * m6 + (int64_t) z * m10 + ((int64_t) m14 << 12); o[2] = (int32_t) (s >> 12);
        s = (int64_t) x * m3 + (int64_t) y * m7 + (int64_t) z * m11 + ((int64_t) m15 << 12); o[3] = (int32_t) (s >> 12);
    }
}
static const void *o_xform(void) { return clip_out; }

/* ---- 10. fog post-pass: fog table (0..32) indexed by depth >> 13 (128 entries), fog colour mix ---- */
static uint16_t fog_out[H][W] __attribute__((aligned(4)));
#define FOG_COLOR 0x2A6B

static void r_fog(void)
{
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            uint32_t c = frame[y][x], t = fogtab[(zfr[y][x] >> 13) & 127];
            uint32_t r = ((c & 31) * (32 - t) + (FOG_COLOR & 31) * t) >> 5;
            uint32_t g = (((c >> 5) & 31) * (32 - t) + ((FOG_COLOR >> 5) & 31) * t) >> 5;
            uint32_t b = (((c >> 10) & 31) * (32 - t) + ((FOG_COLOR >> 10) & 31) * t) >> 5;
            fog_out[y][x] = r | g << 5 | b << 10;
        }
}
static void k_fog(void)
{
    const uint32_t fs = ((FOG_COLOR | (FOG_COLOR << 16)) & F_MASK);
    for (int y = 0; y < H; y++) {
        const uint16_t *c = frame[y];
        const uint32_t *z = zfr[y];
        uint16_t *o = fog_out[y];
        for (int x = 0; x < W; x++) {
            uint32_t t = fogtab[(z[x] >> 13) & 127];
            uint32_t s = (c[x] | (c[x] << 16)) & F_MASK;
            s = ((s * (32 - t) + fs * t) >> 5) & F_MASK;
            o[x] = (uint16_t) (s | s >> 16);
        }
    }
}
static const void *o_fog(void) { return fog_out; }

/* ---- 11. edge post-pass: a pixel whose polygon id differs from its left/right/up/down neighbour gets the
 * edge colour of its id (id * 0x0421 | 1); frame border not marked ---- */
static uint16_t edge_out[H][W] __attribute__((aligned(4)));
static void prep_edge(void) { memcpy(edge_out, frame, sizeof edge_out); }
static void r_edge(void)
{
    for (int y = 1; y < H - 1; y++)
        for (int x = 1; x < W - 1; x++) {
            uint8_t i = ids[y][x];
            if (ids[y][x - 1] != i || ids[y][x + 1] != i || ids[y - 1][x] != i || ids[y + 1][x] != i)
                edge_out[y][x] = 0x0421 * i | 1;
        }
}
static void k_edge(void)
{
    for (int y = 1; y < H - 1; y++) {
        const uint8_t *r = ids[y], *u = ids[y - 1], *d = ids[y + 1];
        uint16_t *o = edge_out[y];
        for (int x = 1; x < W - 1; x++) {
            uint32_t i = r[x];
            if ((r[x - 1] ^ i) | (r[x + 1] ^ i) | (u[x] ^ i) | (d[x] ^ i))
                o[x] = 0x0421 * i | 1;
        }
    }
}
static const void *o_edge(void) { return edge_out; }

#define K(n, o, bytes, prep) { #n, k_##n, r_##n, o, bytes, prep }
const kernel_t kernels[] = {
    K(bg4, o_bg4, sizeof bg4_out, 0),
    K(ext, o_ext, sizeof ext_out, 0),
    K(comp, o_comp, sizeof comp_out, 0),
    K(blend, o_blend, sizeof blend_out, 0),
    K(flat, o_span, sizeof span_c, span_reset),
    K(tex, o_span, sizeof span_c, span_reset),
    K(gour, o_span, sizeof span_c, span_reset),
    K(dfail, o_dfail, sizeof span_c, span_reset_far),
    K(xform, o_xform, sizeof clip_out, 0),
    K(fog, o_fog, sizeof fog_out, 0),
    K(edge, o_edge, sizeof edge_out, prep_edge),
};
const int n_kernels = sizeof kernels / sizeof kernels[0];

void bench_clear_out(const kernel_t *k)
{
    memset((void *) k->out(), 0xA5, k->out_bytes);
    if (k->prep)
        k->prep();
}

/* g2d_fast.c: DraStic-style batched 16-bit RGB565 tile-strip 2D renderer (dec09-2dcache).
 *
 * Key architectural wins for the 396 MHz ARM926EJ-S (8 KB 4-way no-write-allocate D-cache, 16 KB I-cache):
 *  1. Direct 16-bit RGB565 palettes & 4-line strip buffer (2,176 B = 1 way of 8 KB D-cache, pre-touched into
 *     D-cache before writing): halves palette footprint (512 B/bank vs 1 KB), keeps strip buffer resident in
 *     write-back D-cache across BG1/BG2/BG3/3D/OBJ/turn2, and eliminates RGB6->RGB565 shifting in g2d_turn2_565.
 *  2. Layer-major 4-line tile-strip composition with 8-px guard padding on each side: each BG reads its tilemap
 *     row ONCE per tile-half (4 rows = 1 exact 32-byte tile cache line) with zero edge-tile clipping.
 *  3. Batch-level planning + internal odd-boundary held RGB565 row: handles mid-frame HOFS splits without
 *     falling back to cold per-line g2d_draw_line.
 *  4. Pre-decoded OAM metadata + per-priority/window bitmasks + active-line masks (rebuilt only on oamgen/mosaic)
 *     + ARMv5 unmasked/window-masked OBJ tile kernels (g2d_obj4f_565, g2d_obj4fw_565, g2d_obj8f_565, g2d_obj4f_wmask).
 *  5. Single-pass 3D->RGB565 kernels (copy, window-masked, and exact 3D-over blend).
 *
 * All cache state lives in file-static storage indexed by engine (NOT inside g2d_engine / Core), preserving
 * Core struct offsets and hot_sections.ld. Headless switch: g2dfast=0|1 (default 1). */
#include "g2d_int.h"
#include "r3d/r3df.h"
#include "../prof/prof.h"

int nds_g2d_fast = 1;

static inline uint16_t g2d_rgb5_to_565(uint32_t c)
{
    return (uint16_t) (((c & 0x001Fu) << 11) | ((c & 0x03E0u) << 1) | ((c >> 10) & 0x001Fu));
}

static inline uint16_t g2d_rgb6_to_565(uint32_t a)
{
    return (uint16_t) (((a << 10) & 0xF800u) | ((a & 0x0FC0u) >> 1) | ((a >> 13) & 0x1Fu));
}

static inline uint32_t g2d_rgb565_to_rgb6(uint16_t c)
{
    uint32_t r = ((uint32_t) c >> 10) & 0x3Eu;
    uint32_t g = ((uint32_t) c >> 5) & 0x3Fu;
    uint32_t b = ((uint32_t) c << 1) & 0x3Eu;
    return (b << 12) | (g << 6) | r;
}

/* ---- C reference kernels (checked bit-for-bit against g2d_arm.S in tests/suites/v2d) ---- */

void g2d_touch_lines_c(const void *p, int nlines)
{
    const volatile uint32_t *q = (const volatile uint32_t *) p;
    uint32_t acc = 0;
    for (int i = 0; i < nlines; i++) acc ^= q[i * 8];
    (void) acc;
}

void g2d_turn2_565_c(const uint16_t *a, const uint16_t *b, uint32_t *d, int pitch)
{
    for (int x = 0; x < 256; x++) {
        *d = (uint32_t) b[x] | ((uint32_t) a[x] << 16);
        d = (uint32_t *) (void *) ((char *) d + pitch);
    }
}

void g2d_turn4_565_c(const uint16_t *s0, const uint16_t *s1, const uint16_t *s2, const uint16_t *s3,
                     uint32_t *d, int pitch)
{
    for (int x = 0; x < 256; x++) {
        d[0] = (uint32_t) s3[x] | ((uint32_t) s2[x] << 16);
        d[1] = (uint32_t) s1[x] | ((uint32_t) s0[x] << 16);
        d = (uint32_t *) (void *) ((char *) d + pitch);
    }
}

void g2d_strip8basef_565_c(uint16_t *dst, const uint16_t *map, int n, const g2d_stripctx *c)
{
    int nrows = c->nrows;
    for (; n > 0; n--, dst += 8) {
        uint32_t t = *map++;
        int vflip = (t & 0x800) != 0;
        int hflip = (t & 0x400) != 0;
        uintptr_t tptr = (vflip ? c->bflip : c->brow) + ((uintptr_t) (t & 0x3FF) << 6);
        int tstep = vflip ? -8 : 8;
        const uint16_t *pal = (const uint16_t *) ((const uint8_t *) c->pal + ((t >> 3) & c->palmask));
        uint16_t *row = dst;
        for (int r = 0; r < nrows; r++, row += G2D_STRIP_STRIDE, tptr += tstep) {
            const uint32_t *p = (const uint32_t *) tptr;
            uint32_t w0 = p[0], w1 = p[1];
            if (!hflip) {
                row[0] = pal[w0 & 255];         row[1] = pal[(w0 >> 8) & 255];
                row[2] = pal[(w0 >> 16) & 255]; row[3] = pal[w0 >> 24];
                row[4] = pal[w1 & 255];         row[5] = pal[(w1 >> 8) & 255];
                row[6] = pal[(w1 >> 16) & 255]; row[7] = pal[w1 >> 24];
            } else {
                row[7] = pal[w0 & 255];         row[6] = pal[(w0 >> 8) & 255];
                row[5] = pal[(w0 >> 16) & 255]; row[4] = pal[w0 >> 24];
                row[3] = pal[w1 & 255];         row[2] = pal[(w1 >> 8) & 255];
                row[1] = pal[(w1 >> 16) & 255]; row[0] = pal[w1 >> 24];
            }
        }
    }
}

void g2d_strip8f_565_c(uint16_t *dst, const uint16_t *map, int n, const g2d_stripctx *c)
{
    int nrows = c->nrows;
    for (; n > 0; n--, dst += 8) {
        uint32_t t = *map++;
        int vflip = (t & 0x800) != 0;
        int hflip = (t & 0x400) != 0;
        uintptr_t tptr = (vflip ? c->bflip : c->brow) + ((uintptr_t) (t & 0x3FF) << 6);
        int tstep = vflip ? -8 : 8;
        const uint16_t *pal = (const uint16_t *) ((const uint8_t *) c->pal + ((t >> 3) & c->palmask));
        uint16_t *row = dst;
        for (int r = 0; r < nrows; r++, row += G2D_STRIP_STRIDE, tptr += tstep) {
            const uint32_t *p = (const uint32_t *) tptr;
            uint32_t w0 = p[0], w1 = p[1];
            if (!(w0 | w1)) continue;
            uint32_t px;
            if (!hflip) {
                if ((px = w0 & 255))         row[0] = pal[px];
                if ((px = (w0 >> 8) & 255))  row[1] = pal[px];
                if ((px = (w0 >> 16) & 255)) row[2] = pal[px];
                if ((px = w0 >> 24))         row[3] = pal[px];
                if ((px = w1 & 255))         row[4] = pal[px];
                if ((px = (w1 >> 8) & 255))  row[5] = pal[px];
                if ((px = (w1 >> 16) & 255)) row[6] = pal[px];
                if ((px = w1 >> 24))         row[7] = pal[px];
            } else {
                if ((px = w0 & 255))         row[7] = pal[px];
                if ((px = (w0 >> 8) & 255))  row[6] = pal[px];
                if ((px = (w0 >> 16) & 255)) row[5] = pal[px];
                if ((px = w0 >> 24))         row[4] = pal[px];
                if ((px = w1 & 255))         row[3] = pal[px];
                if ((px = (w1 >> 8) & 255))  row[2] = pal[px];
                if ((px = (w1 >> 16) & 255)) row[1] = pal[px];
                if ((px = w1 >> 24))         row[0] = pal[px];
            }
        }
    }
}

void g2d_strip4f_565_c(uint16_t *dst, const uint16_t *map, int n, const g2d_stripctx *c)
{
    int nrows = c->nrows;
    for (; n > 0; n--, dst += 8) {
        uint32_t t = *map++;
        int vflip = (t & 0x800) != 0;
        int hflip = (t & 0x400) != 0;
        uintptr_t tptr = (vflip ? c->bflip : c->brow) + ((uintptr_t) (t & 0x3FF) << 5);
        int tstep = vflip ? -4 : 4;
        const uint16_t *pal = (const uint16_t *) ((const uint8_t *) c->pal + ((t >> 7) & c->palmask));
        uint16_t *row = dst;
        for (int r = 0; r < nrows; r++, row += G2D_STRIP_STRIDE, tptr += tstep) {
            uint32_t w = *(const uint32_t *) tptr;
            if (!w) continue;
            uint32_t px;
            if (!hflip) {
                if ((px = w & 15))          row[0] = pal[px];
                if ((px = (w >> 4) & 15))   row[1] = pal[px];
                if ((px = (w >> 8) & 15))   row[2] = pal[px];
                if ((px = (w >> 12) & 15))  row[3] = pal[px];
                if ((px = (w >> 16) & 15))  row[4] = pal[px];
                if ((px = (w >> 20) & 15))  row[5] = pal[px];
                if ((px = (w >> 24) & 15))  row[6] = pal[px];
                if ((px = w >> 28))         row[7] = pal[px];
            } else {
                if ((px = w & 15))          row[7] = pal[px];
                if ((px = (w >> 4) & 15))   row[6] = pal[px];
                if ((px = (w >> 8) & 15))   row[5] = pal[px];
                if ((px = (w >> 12) & 15))  row[4] = pal[px];
                if ((px = (w >> 16) & 15))  row[3] = pal[px];
                if ((px = (w >> 20) & 15))  row[2] = pal[px];
                if ((px = (w >> 24) & 15))  row[1] = pal[px];
                if ((px = w >> 28))         row[0] = pal[px];
            }
        }
    }
}

void g2d_bg_3d_copy_565_c(const uint32_t *src, uint16_t *dst, uint32_t backdrop565, int init_bd)
{
    uint16_t bd = (uint16_t) backdrop565;
    for (int x = 0; x < 256; x++) {
        uint32_t v = src[x];
        if (v & 0xFC0000u) dst[x] = g2d_rgb6_to_565(v);
        else if (init_bd) dst[x] = bd;
    }
}

void g2d_bg_3d_win_565_c(const uint32_t *src, uint16_t *dst, const uint8_t *wm, uint32_t bgbit,
                         uint32_t backdrop565, int init_bd)
{
    uint16_t bd = (uint16_t) backdrop565;
    for (int x = 0; x < 256; x++) {
        if (wm[x] & bgbit) {
            uint32_t v = src[x];
            if (v & 0xFC0000u) { dst[x] = g2d_rgb6_to_565(v); continue; }
        }
        if (init_bd) dst[x] = bd;
    }
}

void g2d_bg_3d_over_565_c(const uint32_t *src, uint16_t *dst)
{
    for (int x = 0; x < 256; x++) {
        uint32_t v = src[x];
        if (!(v & 0xFC0000u)) continue;
        uint32_t eva = ((v >> 18) & 0x3F) + 1;
        if (eva == 64) { dst[x] = g2d_rgb6_to_565(v); continue; }
        uint32_t b5 = dst[x], evb = 64 - eva;
        uint32_t br = (b5 >> 10) & 0x3Eu;
        uint32_t bg = (b5 >> 5) & 0x3Fu;
        uint32_t bb = (b5 << 1) & 0x3Eu;
        uint32_t r = (((v >> 0) & 0x3F) * eva + br * evb) >> 6;
        uint32_t g = (((v >> 6) & 0x3F) * eva + bg * evb) >> 6;
        uint32_t bl = (((v >> 12) & 0x3F) * eva + bb * evb) >> 6;
        dst[x] = (uint16_t) (((r & 0x3Eu) << 10) | (g << 5) | (bl >> 1));
    }
}

void g2d_obj4f_565_c(uint16_t *dst, const uint8_t *row, int ntiles, const uint16_t *pal, int hflip)
{
    if (!hflip) {
        for (int j = 0; j < ntiles; j++, dst += 8, row += 32) {
            uint32_t w = *(const uint32_t *) row;
            if (!w) continue;
            uint32_t px;
            if ((px = w & 15))          dst[0] = pal[px];
            if ((px = (w >> 4) & 15))   dst[1] = pal[px];
            if ((px = (w >> 8) & 15))   dst[2] = pal[px];
            if ((px = (w >> 12) & 15))  dst[3] = pal[px];
            if ((px = (w >> 16) & 15))  dst[4] = pal[px];
            if ((px = (w >> 20) & 15))  dst[5] = pal[px];
            if ((px = (w >> 24) & 15))  dst[6] = pal[px];
            if ((px = w >> 28))         dst[7] = pal[px];
        }
    } else {
        dst += (ntiles - 1) * 8;
        for (int j = 0; j < ntiles; j++, dst -= 8, row += 32) {
            uint32_t w = *(const uint32_t *) row;
            if (!w) continue;
            uint32_t px;
            if ((px = w & 15))          dst[7] = pal[px];
            if ((px = (w >> 4) & 15))   dst[6] = pal[px];
            if ((px = (w >> 8) & 15))   dst[5] = pal[px];
            if ((px = (w >> 12) & 15))  dst[4] = pal[px];
            if ((px = (w >> 16) & 15))  dst[3] = pal[px];
            if ((px = (w >> 20) & 15))  dst[2] = pal[px];
            if ((px = (w >> 24) & 15))  dst[1] = pal[px];
            if ((px = w >> 28))         dst[0] = pal[px];
        }
    }
}

void g2d_obj4fw_565_c(uint16_t *dst, const uint8_t *row, int ntiles, const uint16_t *pal,
                      const uint8_t *wm, int hflip)
{
    if (!hflip) {
        for (int j = 0; j < ntiles; j++, dst += 8, wm += 8, row += 32) {
            uint32_t w = *(const uint32_t *) row;
            if (!w) continue;
            for (int k = 0; k < 8; k++) {
                uint32_t px = (w >> (4 * k)) & 15;
                if (px && (wm[k] & 0x10)) dst[k] = pal[px];
            }
        }
    } else {
        dst += (ntiles - 1) * 8;
        wm += (ntiles - 1) * 8;
        for (int j = 0; j < ntiles; j++, dst -= 8, wm -= 8, row += 32) {
            uint32_t w = *(const uint32_t *) row;
            if (!w) continue;
            for (int k = 0; k < 8; k++) {
                uint32_t px = (w >> (4 * k)) & 15;
                if (px && (wm[7 - k] & 0x10)) dst[7 - k] = pal[px];
            }
        }
    }
}

void g2d_obj4f_wmask_c(uint8_t *wm, const uint8_t *row, int ntiles, uint32_t ow, int hflip)
{
    uint8_t v = (uint8_t) ow;
    if (!hflip) {
        for (int j = 0; j < ntiles; j++, wm += 8, row += 32) {
            uint32_t w = *(const uint32_t *) row;
            if (!w) continue;
            for (int k = 0; k < 8; k++)
                if ((w >> (4 * k)) & 15) wm[k] = v;
        }
    } else {
        wm += (ntiles - 1) * 8;
        for (int j = 0; j < ntiles; j++, wm -= 8, row += 32) {
            uint32_t w = *(const uint32_t *) row;
            if (!w) continue;
            for (int k = 0; k < 8; k++)
                if ((w >> (4 * k)) & 15) wm[7 - k] = v;
        }
    }
}

void g2d_obj8f_565_c(uint16_t *dst, const uint8_t *row, int ntiles, const uint16_t *pal, int hflip)
{
    if (!hflip) {
        for (int j = 0; j < ntiles; j++, dst += 8, row += 64) {
            const uint32_t *p = (const uint32_t *) row;
            uint32_t w0 = p[0], w1 = p[1];
            if (!(w0 | w1)) continue;
            uint32_t px;
            if ((px = w0 & 255))         dst[0] = pal[px];
            if ((px = (w0 >> 8) & 255))  dst[1] = pal[px];
            if ((px = (w0 >> 16) & 255)) dst[2] = pal[px];
            if ((px = w0 >> 24))         dst[3] = pal[px];
            if ((px = w1 & 255))         dst[4] = pal[px];
            if ((px = (w1 >> 8) & 255))  dst[5] = pal[px];
            if ((px = (w1 >> 16) & 255)) dst[6] = pal[px];
            if ((px = w1 >> 24))         dst[7] = pal[px];
        }
    } else {
        dst += (ntiles - 1) * 8;
        for (int j = 0; j < ntiles; j++, dst -= 8, row += 64) {
            const uint32_t *p = (const uint32_t *) row;
            uint32_t w0 = p[0], w1 = p[1];
            if (!(w0 | w1)) continue;
            uint32_t px;
            if ((px = w0 & 255))         dst[7] = pal[px];
            if ((px = (w0 >> 8) & 255))  dst[6] = pal[px];
            if ((px = (w0 >> 16) & 255)) dst[5] = pal[px];
            if ((px = w0 >> 24))         dst[4] = pal[px];
            if ((px = w1 & 255))         dst[3] = pal[px];
            if ((px = (w1 >> 8) & 255))  dst[2] = pal[px];
            if ((px = (w1 >> 16) & 255)) dst[1] = pal[px];
            if ((px = w1 >> 24))         dst[0] = pal[px];
        }
    }
}

/* ---- Per-engine RGB565 palettes, OBJ metadata, held odd-split row, and shared strip buffer ---- */

static const uint8_t g2d_f_obj_sizes[32] = {
    8, 8, 16, 16, 32, 32, 64, 64,
    16, 8, 32, 8, 32, 16, 64, 32,
    8, 16, 8, 32, 16, 32, 32, 64,
    0, 0, 0, 0, 0, 0, 0, 0
};

#define G2D_OM_FAST   0x01u
#define G2D_OM_BPP8   0x02u
#define G2D_OM_HFLIP  0x04u
#define G2D_OM_VFLIP  0x08u
#define G2D_OM_MOSAIC 0x10u

typedef struct {
    uint16_t a0, a1, a2;
    int16_t x, y;
    uint8_t w, h, w2, h2, type, prio, flags, ntiles;
    uint32_t cmask;
} g2d_om_ent;

typedef struct {
    const g2d_engine *owner;
    uint32_t pal565_gen;
    uint16_t pal565[512] __attribute__((aligned(32)));
    const uint8_t *ext565_src[5];
    uint32_t ext565_gen[5];
    uint16_t ext565_bd[4];
    uint16_t ext565[5][4096] __attribute__((aligned(32)));
    uint32_t objrun_gen;
    uint16_t objrun[128];
    uint32_t om_gen;
    uint16_t om_mosaic;
    uint32_t prio_oam_mask[4][4];
    uint32_t win_oam_mask[4];
    uint32_t semi_oam_mask[4];
    uint8_t line_objflags[G2D_LINES];
    uint32_t win_lines[6];
    uint32_t col_lines[6];
    uint32_t semi_lines[6];
    g2d_om_ent om[128];
} g2d_fast_state;

static g2d_fast_state g2d_fstate[2];
static uint16_t g2d_strip[G2D_STRIP_MAX][G2D_STRIP_STRIDE] __attribute__((aligned(32)));
static uint16_t g2d_tmp565[256] __attribute__((aligned(32)));
static uint8_t g2d_fwmask[256] __attribute__((aligned(32)));

void g2d_fast_clear_held(g2d_engine *e)
{
    e->held_valid = 0;
}

int g2d_fast_take_held(g2d_engine *e, uint32_t *dst_rgb6)
{
    if (!e->held_valid) return 0;
    e->held_valid = 0;
    for (int x = 0; x < 256; x++) dst_rgb6[x] = g2d_rgb565_to_rgb6(e->held565[x]);
    return 1;
}

#if defined(__GNUC__) && !defined(__clang__)
#define G2DF_NOLIBC __attribute__((optimize("no-tree-loop-distribute-patterns")))
#else
#define G2DF_NOLIBC
#endif

G2DF_NOLIBC static void g2d_f_fill8(uint8_t *d, uint8_t v, int n)
{
    for (; n > 0 && ((uintptr_t) d & 3); n--) *d++ = v;
    uint32_t w = v * 0x01010101u;
    for (; n >= 4; n -= 4, d += 4) *(uint32_t *) d = w;
    for (; n > 0; n--) *d++ = v;
}

G2DF_NOLIBC static void g2d_f_copy16n(uint16_t *d, const uint16_t *s, int n)
{
    if ((((uintptr_t) d | (uintptr_t) s) & 3) == 0) {
        for (; n >= 8; n -= 8, d += 8, s += 8) {
            uint32_t a = ((const uint32_t *) s)[0], b = ((const uint32_t *) s)[1];
            uint32_t c = ((const uint32_t *) s)[2], e = ((const uint32_t *) s)[3];
            ((uint32_t *) d)[0] = a; ((uint32_t *) d)[1] = b;
            ((uint32_t *) d)[2] = c; ((uint32_t *) d)[3] = e;
        }
        for (; n >= 2; n -= 2, d += 2, s += 2) *(uint32_t *) d = *(const uint32_t *) s;
    }
    for (; n > 0; n--) *d++ = *s++;
}

static g2d_fast_state *g2d_f_get_state(const g2d_engine *e)
{
    g2d_fast_state *f = &g2d_fstate[e->engine & 1];
    if (f->owner != e) {
        f->owner = e;
        f->pal565_gen = 0;
        f->objrun_gen = 0;
        f->om_gen = 0;
        for (int i = 0; i < 5; i++) { f->ext565_src[i] = 0; f->ext565_gen[i] = 0; }
    }
    return f;
}

static __attribute__((noinline)) void g2d_f_pal565_build(const g2d_engine *e, g2d_fast_state *f)
{
    const uint16_t *src = (const uint16_t *) e->pal;
    uint16_t *dst = f->pal565;
    for (int i = 0; i < 512; i++) dst[i] = g2d_rgb5_to_565(src[i]);
    f->pal565_gen = e->palgen + 1;
}

static __attribute__((noinline)) const uint16_t *g2d_f_ext565_build(const g2d_engine *e, g2d_fast_state *f, int slot)
{
    const uint8_t *src = e->extpal[slot];
    uint16_t *d = f->ext565[slot];
    for (int i = 0; i < 4096; i++)
        d[i] = g2d_rgb5_to_565((uint32_t) src[2 * i] | ((uint32_t) src[2 * i + 1] << 8));
    if (slot < 4) {
        uint16_t bd = f->pal565[0];
        for (int bank = 0; bank < 16; bank++) d[bank * 256] = bd;
        f->ext565_bd[slot] = bd;
    }
    f->ext565_src[slot] = src;
    f->ext565_gen[slot] = e->mapgen + 1;
    return d;
}

static inline const uint16_t *g2d_f_ext565(const g2d_engine *e, g2d_fast_state *f, int slot)
{
    if (!e->extpal[slot]) return NULL;
    if (f->ext565_src[slot] == e->extpal[slot] && f->ext565_gen[slot] == e->mapgen + 1) {
        if (slot < 4 && f->ext565_bd[slot] != f->pal565[0]) {
            uint16_t bd = f->pal565[0];
            for (int bank = 0; bank < 16; bank++) f->ext565[slot][bank * 256] = bd;
            f->ext565_bd[slot] = bd;
        }
        return f->ext565[slot];
    }
    return g2d_f_ext565_build(e, f, slot);
}

static __attribute__((noinline)) void g2d_f_objrun_build(const g2d_engine *e, g2d_fast_state *f)
{
    for (int i = 127; i >= 0; i--)
        f->objrun[i] = (uint16_t) ((i < 127 && e->objpg[i + 1] == e->objpg[i] + 4096) ? f->objrun[i + 1] + 1 : 1);
    f->objrun_gen = e->pg_gen;
}

static __attribute__((noinline)) void g2d_f_obj_meta_build(g2d_engine *e, g2d_fast_state *f)
{
    if (e->ol_gen != e->oamgen + 1 || e->ol_mosaic != e->mosaic) g2d_obj_lists(e);
    for (int p = 0; p < 4; p++)
        for (int w = 0; w < 4; w++) f->prio_oam_mask[p][w] = 0;
    for (int w = 0; w < 4; w++) f->win_oam_mask[w] = f->semi_oam_mask[w] = 0;
    for (int i = 0; i < 6; i++) f->win_lines[i] = f->col_lines[i] = f->semi_lines[i] = 0;
    g2d_f_fill8(f->line_objflags, 0, G2D_LINES);

    int mv = ((e->mosaic >> 12) & 0xF) + 1;
    const uint8_t *oam = e->oam;
    for (int i = 0; i < 128; i++) {
        uint32_t a0 = *(const uint16_t *) (oam + i * 8);
        if (((a0 >> 8) & 3) == 2) continue;
        uint32_t a1 = *(const uint16_t *) (oam + i * 8 + 2);
        const uint8_t *sz = &g2d_f_obj_sizes[((a0 >> 11) & 0x18) | ((a1 >> 13) & 0x6)];
        int w = sz[0], h = sz[1];
        if (!h) continue;
        int sh = ((a0 & 0x300) == 0x300) ? 1 : 0;
        int w2 = w << sh, h2 = h << sh;
        int x = (int) (a1 & 0x1FF);
        if (x >= 256) x -= 512;
        if (x >= 256 || x + w2 <= 0) continue;
        int y = (int) (a0 & 0xFF);
        if (y >= 192) y -= 256;
        uint32_t a2 = *(const uint16_t *) (oam + i * 8 + 4);
        int type = (int) ((a0 >> 10) & 3);
        int prio = (int) ((a2 >> 10) & 3);

        g2d_om_ent *m = &f->om[i];
        m->a0 = (uint16_t) a0; m->a1 = (uint16_t) a1; m->a2 = (uint16_t) a2;
        m->x = (int16_t) x; m->y = (int16_t) y;
        m->w = (uint8_t) w; m->h = (uint8_t) h;
        m->w2 = (uint8_t) w2; m->h2 = (uint8_t) h2;
        m->type = (uint8_t) type; m->prio = (uint8_t) prio;
        uint8_t flg = 0;
        if (type != 3 && !(a0 & G2D_BIT(8)) && x >= 0 && x + w <= 256) flg |= G2D_OM_FAST;
        if (a0 & G2D_BIT(13)) flg |= G2D_OM_BPP8;
        if (a1 & G2D_BIT(12)) flg |= G2D_OM_HFLIP;
        if (a1 & G2D_BIT(13)) flg |= G2D_OM_VFLIP;
        if (a0 & G2D_BIT(12)) flg |= G2D_OM_MOSAIC;
        m->flags = flg;
        m->ntiles = (uint8_t) (w >> 3);
        if (flg & G2D_OM_FAST) {
            int c0 = x >> 3, c1 = (x + w - 1) >> 3;
            m->cmask = ((1u << (c1 - c0 + 1)) - 1u) << c0;
        } else {
            m->cmask = 0xFFFFFFFFu;
        }

        uint32_t bit = 1u << (i & 31);
        int wi = i >> 5;
        if (type == 2) {
            f->win_oam_mask[wi] |= bit;
            if (a0 & G2D_BIT(12)) {
                for (int l = 0; l < G2D_LINES; l++) {
                    int sy = l - l % mv - y;
                    if (sy >= 0 && sy < h2) f->win_lines[l >> 5] |= 1u << (l & 31);
                }
            } else {
                int l0 = y < 0 ? 0 : y, l1 = y + h2 > G2D_LINES ? G2D_LINES : y + h2;
                for (int l = l0; l < l1; l++) f->win_lines[l >> 5] |= 1u << (l & 31);
            }
        } else {
            f->prio_oam_mask[prio][wi] |= bit;
            uint8_t fl = (uint8_t) ((1u << prio) | (type == 1 ? 0x10u : 0u));
            if (type == 1) f->semi_oam_mask[wi] |= bit;
            if (a0 & G2D_BIT(12)) {
                for (int l = 0; l < G2D_LINES; l++) {
                    int sy = l - l % mv - y;
                    if (sy >= 0 && sy < h2) {
                        f->line_objflags[l] |= fl;
                        f->col_lines[l >> 5] |= 1u << (l & 31);
                        if (type == 1) f->semi_lines[l >> 5] |= 1u << (l & 31);
                    }
                }
            } else {
                int l0 = y < 0 ? 0 : y, l1 = y + h2 > G2D_LINES ? G2D_LINES : y + h2;
                for (int l = l0; l < l1; l++) {
                    f->line_objflags[l] |= fl;
                    f->col_lines[l >> 5] |= 1u << (l & 31);
                    if (type == 1) f->semi_lines[l >> 5] |= 1u << (l & 31);
                }
            }
        }
    }
    f->om_gen = e->oamgen + 1;
    f->om_mosaic = e->mosaic;
}

/* ---- Window segment helpers ---- */
typedef struct { uint16_t sx[12]; uint8_t sv[12]; int n; } g2d_f_segs;

static __attribute__((noinline)) void g2d_f_seg_paint(g2d_f_segs *g, int a, int b, uint8_t v)
{
    uint16_t nx[12];
    uint8_t nv[12];
    int m = 0, ins = 0;
    for (int i = 0; i < g->n; i++) {
        int s0 = g->sx[i], t = g->sx[i + 1];
        if (s0 < a) { nx[m] = (uint16_t) s0; nv[m++] = g->sv[i]; }
        if (!ins && t > a) { nx[m] = (uint16_t) a; nv[m++] = v; ins = 1; }
        if (t > b) { nx[m] = (uint16_t) (s0 > b ? s0 : b); nv[m++] = g->sv[i]; }
    }
    int k = 0;
    for (int i = 0; i < m; i++)
        if (!k || nv[i] != g->sv[k - 1]) { g->sx[k] = nx[i]; g->sv[k++] = nv[i]; }
    g->n = k;
    g->sx[k] = 256;
}

static __attribute__((noinline)) void g2d_f_win_segs(const g2d_engine *e, uint8_t vf, g2d_f_segs *g,
                                                     uint32_t *wor, uint32_t *wand)
{
    uint32_t dc = e->dispcnt;
    g->n = 1; g->sx[0] = 0; g->sx[1] = 256; g->sv[0] = e->winout & 0x3F;
    for (int w = 1; w >= 0; w--) {
        if (!(dc & G2D_BIT(13 + w)) || !((vf >> w) & 1)) continue;
        uint8_t v = (e->winin >> (8 * w)) & 0x3F;
        int x1 = e->winx1[w], x2 = e->winx2[w];
        if (x1 > 256) x1 = 256;
        if (x2 > 256) x2 = 256;
        if (!e->winhflip[w]) {
            if (x2 > x1) g2d_f_seg_paint(g, x1, x2, v);
        } else {
            if (x1 > 0) g2d_f_seg_paint(g, 0, x1, v);
            if (x2 < 256) g2d_f_seg_paint(g, x2, 256, v);
        }
    }
    uint32_t o = 0, a = 0x3F;
    for (int i = 0; i < g->n; i++) { o |= g->sv[i]; a &= g->sv[i]; }
    *wor = o;
    *wand = a;
}

static void g2d_f_seg_copy16(uint16_t *d, const uint16_t *s, const g2d_f_segs *g, uint32_t bit)
{
    for (int i = 0; i < g->n; i++)
        if (!(g->sv[i] & bit)) g2d_f_copy16n(d + g->sx[i], s + g->sx[i], g->sx[i + 1] - g->sx[i]);
}

/* ---- OBJ rendering directly to RGB565 (and OBJ window mask from pre-decoded om[]) ---- */

static inline void g2d_f_spr_params(const g2d_engine *e, uint32_t a1, int *p)
{
    uint32_t o = ((a1 >> 9) & 0x1F) * 0x20;
    p[0] = (int16_t) *(const uint16_t *) (e->oam + o + 0x06);
    p[1] = (int16_t) *(const uint16_t *) (e->oam + o + 0x0E);
    p[2] = (int16_t) *(const uint16_t *) (e->oam + o + 0x16);
    p[3] = (int16_t) *(const uint16_t *) (e->oam + o + 0x1E);
}

static __attribute__((noinline)) void g2d_f_obj_win_spr(const g2d_engine *e, g2d_fast_state *f,
                                                        const g2d_om_ent *m, int line, uint8_t *wm)
{
    uint32_t dc = e->dispcnt, a0 = m->a0, a1 = m->a1, a2 = m->a2;
    int width = m->w, height = m->h, w2 = m->w2, h2 = m->h2, x = m->x;
    int ml = (a0 & G2D_BIT(12)) ? line - line % (((e->mosaic >> 12) & 0xF) + 1) : line;
    int sy = ml - m->y;
    if (sy < 0 || sy >= h2) return;
    int bpp8 = (a0 & G2D_BIT(13)) != 0;
    if (bpp8 && (dc & G2D_BIT(31)) && !e->extpal[4]) return;
    uint32_t bound = (dc & G2D_BIT(4)) ? (32u << ((dc >> 20) & 0x3)) : 32u;
    uint32_t tileBase = (a2 & 0x3FF) * bound;
    int mapWidth = (dc & G2D_BIT(4)) ? width : (bpp8 ? 128 : 256);
    uint8_t ow = (uint8_t) ((e->winout >> 8) & 0x3F);

    if (!(a0 & G2D_BIT(8))) {
        if (a1 & G2D_BIT(13)) tileBase += (uint32_t) ((7 - (sy & 7) + ((height - 1 - sy) >> 3) * mapWidth) * (bpp8 ? 8 : 4));
        else tileBase += (uint32_t) (((sy & 7) + (sy >> 3) * mapWidth) * (bpp8 ? 8 : 4));

        /* Fast flat 4bpp ARM kernel for on-screen OBJ-window sprites (MKDS) */
        if (!bpp8 && x >= 0 && x + width <= 256) {
            int ntiles = width >> 3;
            uint32_t span = (uint32_t) (ntiles - 1) * 32u + 3u;
            uint32_t p0 = (tileBase >> 12) & 0x7Fu;
            uint32_t p1 = ((tileBase + span) >> 12) & 0x7Fu;
            if (p1 == p0 || (p1 > p0 && f->objrun[p0] >= p1 - p0 + 1)) {
                const uint8_t *row_ptr = e->objpg[p0] + (tileBase & 0xFFCu);
                g2d_obj4f_wmask(wm + x, row_ptr, ntiles, ow, (a1 & G2D_BIT(12)) != 0);
                return;
            }
        }

        int hf = (a1 & G2D_BIT(12)) != 0, step = hf ? -1 : 1;
        for (int j = 0; j < width; j += 8) {
            uint32_t w0, w1 = 0;
            if (bpp8) {
                uint32_t ta = tileBase + (uint32_t) (j >> 3) * 64;
                w0 = G2D_OBJ32(e, ta);
                w1 = G2D_OBJ32(e, ta + 4);
            } else w0 = G2D_OBJ32(e, tileBase + (uint32_t) (j >> 3) * 32);
            if (!(w0 | w1)) continue;
            int o0 = hf ? x + width - 1 - j : x + j, o7 = o0 + 7 * step;
            int lo = hf ? o7 : o0, hi = hf ? o0 : o7;
            if (hi < 0 || lo >= 256) continue;
            if (lo >= 0 && hi < 256) {
                if (bpp8) {
                    if (w0 & 255)         wm[o0]            = ow;
                    if ((w0 >> 8) & 255)  wm[o0 + step]     = ow;
                    if ((w0 >> 16) & 255) wm[o0 + 2 * step] = ow;
                    if (w0 >> 24)         wm[o0 + 3 * step] = ow;
                    if (w1 & 255)         wm[o0 + 4 * step] = ow;
                    if ((w1 >> 8) & 255)  wm[o0 + 5 * step] = ow;
                    if ((w1 >> 16) & 255) wm[o0 + 6 * step] = ow;
                    if (w1 >> 24)         wm[o0 + 7 * step] = ow;
                } else {
                    if (w0 & 15)          wm[o0]            = ow;
                    if ((w0 >> 4) & 15)   wm[o0 + step]     = ow;
                    if ((w0 >> 8) & 15)   wm[o0 + 2 * step] = ow;
                    if ((w0 >> 12) & 15)  wm[o0 + 3 * step] = ow;
                    if ((w0 >> 16) & 15)  wm[o0 + 4 * step] = ow;
                    if ((w0 >> 20) & 15)  wm[o0 + 5 * step] = ow;
                    if ((w0 >> 24) & 15)  wm[o0 + 6 * step] = ow;
                    if (w0 >> 28)         wm[o0 + 7 * step] = ow;
                }
            } else {
                for (int k = 0; k < 8; k++) {
                    uint32_t idx = bpp8 ? ((k < 4 ? w0 >> (8 * k) : w1 >> (8 * (k - 4))) & 255) : ((w0 >> (4 * k)) & 15);
                    int o = o0 + k * step;
                    if (idx && (unsigned) o < 256) wm[o] = ow;
                }
            }
        }
        return;
    }

    int p[4];
    g2d_f_spr_params(e, a1, p);
    int nx = p[0] * (0 - w2 / 2) + p[1] * (sy - h2 / 2), ny = p[2] * (0 - w2 / 2) + p[3] * (sy - h2 / 2);
    for (int j = 0; j < w2; j++, nx += p[0], ny += p[2]) {
        int o = x + j;
        if ((unsigned) o >= 256) continue;
        int rx = (nx >> 8) + width / 2;
        if ((unsigned) rx >= (unsigned) width) continue;
        int ry = (ny >> 8) + height / 2;
        if ((unsigned) ry >= (unsigned) height) continue;
        uint32_t idx;
        if (bpp8)
            idx = G2D_OBJ8(e, tileBase + (uint32_t) (((ry >> 3) * mapWidth + (ry & 7)) * 8 + (rx >> 3) * 64 + (rx & 7)));
        else {
            idx = G2D_OBJ8(e, tileBase + (uint32_t) (((ry >> 3) * mapWidth + (ry & 7)) * 4 + (rx >> 3) * 32 + (rx & 7) / 2));
            idx = (rx & 1) ? idx >> 4 : idx & 0x0F;
        }
        if (idx) wm[o] = ow;
    }
}

static __attribute__((noinline)) void g2d_f_build_wmask(const g2d_engine *e, g2d_fast_state *f, int line, uint8_t vf,
                                                        uint8_t *wm, uint32_t *wor, uint32_t *wand,
                                                        uint32_t *wm_obj_any, uint32_t *wm_obj_all)
{
    uint32_t dc = e->dispcnt;
    g2d_f_fill8(wm, e->winout & 0x3F, 256);
    if ((dc & (G2D_BIT(12) | G2D_BIT(15))) == (G2D_BIT(12) | G2D_BIT(15))) {
        const uint32_t *bits = e->ol_bits[line];
        for (int w = 0; w < 4; w++)
            for (uint32_t b = bits[w] & f->win_oam_mask[w]; b; b &= b - 1)
                g2d_f_obj_win_spr(e, f, &f->om[w * 32 + __builtin_ctz(b)], line, wm);
    }
    for (int w = 1; w >= 0; w--) {
        if (!(dc & G2D_BIT(13 + w)) || !((vf >> w) & 1)) continue;
        uint8_t v = (e->winin >> (8 * w)) & 0x3F;
        int x1 = e->winx1[w], x2 = e->winx2[w];
        if (x1 > 256) x1 = 256;
        if (x2 > 256) x2 = 256;
        if (!e->winhflip[w]) {
            if (x2 > x1) g2d_f_fill8(wm + x1, v, x2 - x1);
        } else {
            g2d_f_fill8(wm, v, x1);
            if (x2 < 256) g2d_f_fill8(wm + x2, v, 256 - x2);
        }
    }
    const uint32_t *w4 = (const uint32_t *) wm;
    uint32_t o = 0, a = 0xFFFFFFFFu, oa = 0, aa = 0;
    for (int c = 0; c < 32; c++) {
        uint32_t v0 = w4[c * 2], v1 = w4[c * 2 + 1];
        uint32_t vo = v0 | v1, va = v0 & v1;
        o |= vo;
        a &= va;
        if (vo & 0x10101010u) oa |= 1u << c;
        if ((va & 0x10101010u) == 0x10101010u) aa |= 1u << c;
    }
    o |= o >> 16; o |= o >> 8;
    a &= a >> 16; a &= a >> 8;
    *wor = o & 0x3F;
    *wand = a & 0x3F;
    *wm_obj_any = oa;
    *wm_obj_all = aa;
}

static __attribute__((noinline)) void g2d_f_obj_draw_slow_565(const g2d_engine *e, g2d_fast_state *f,
                                                              const g2d_om_ent *m, int sy, uint16_t *dst,
                                                              const uint8_t *wm)
{
    uint32_t dc = e->dispcnt, a0 = m->a0, a1 = m->a1, a2 = m->a2;
    int width = m->w, height = m->h, w2 = m->w2, h2 = m->h2, x = m->x;

    if (m->type == 3) {
        uint32_t dataBase;
        int bw;
        if (dc & G2D_BIT(6)) {
            dataBase = (a2 & 0x3FF) * ((dc & G2D_BIT(22)) ? 256 : 128);
            bw = width;
        } else {
            uint32_t xm = (dc & G2D_BIT(5)) ? 0x1F : 0x0F;
            dataBase = (a2 & xm) * 0x10 + (a2 & 0x3FF & ~xm) * 0x80;
            bw = (dc & G2D_BIT(5)) ? 256 : 128;
        }
        if (a0 & G2D_BIT(8)) {
            int p[4];
            g2d_f_spr_params(e, a1, p);
            int nx = p[0] * (0 - w2 / 2) + p[1] * (sy - h2 / 2), ny = p[2] * (0 - w2 / 2) + p[3] * (sy - h2 / 2);
            for (int j = 0; j < w2; j++, nx += p[0], ny += p[2]) {
                int o = x + j;
                if ((unsigned) o >= 256) continue;
                int rx = (nx >> 8) + width / 2;
                if ((unsigned) rx >= (unsigned) width) continue;
                int ry = (ny >> 8) + height / 2;
                if ((unsigned) ry >= (unsigned) height) continue;
                uint32_t px = G2D_OBJ16(e, dataBase + (uint32_t) (ry * bw + rx) * 2);
                if ((px & 0x8000u) && (!wm || (wm[o] & 0x10))) dst[o] = g2d_rgb5_to_565(px);
            }
        } else {
            dataBase += (uint32_t) (((a1 & G2D_BIT(13)) ? (height - sy - 1) : sy) * bw * 2);
            int hf = (a1 & G2D_BIT(12)) != 0;
            for (int j = 0; j < width; j++) {
                int o = hf ? x + width - j - 1 : x + j;
                if ((unsigned) o >= 256) continue;
                uint32_t px = G2D_OBJ16(e, dataBase + (uint32_t) j * 2);
                if ((px & 0x8000u) && (!wm || (wm[o] & 0x10))) dst[o] = g2d_rgb5_to_565(px);
            }
        }
        return;
    }

    uint32_t bound = (dc & G2D_BIT(4)) ? (32u << ((dc >> 20) & 0x3)) : 32u;
    uint32_t tileBase = (a2 & 0x3FF) * bound;
    int bpp8 = (a0 & G2D_BIT(13)) != 0;
    const uint16_t *pal;
    if (bpp8) {
        if (dc & G2D_BIT(31)) {
            const uint16_t *xp = g2d_f_ext565(e, f, 4);
            if (!xp) return;
            pal = xp + (a2 >> 12) * 256;
        } else pal = f->pal565 + 256;
    } else pal = f->pal565 + 256 + (a2 >> 12) * 16;
    int mapWidth = (dc & G2D_BIT(4)) ? width : (bpp8 ? 128 : 256);

    if (a0 & G2D_BIT(8)) {
        int p[4];
        g2d_f_spr_params(e, a1, p);
        int nx = p[0] * (0 - w2 / 2) + p[1] * (sy - h2 / 2), ny = p[2] * (0 - w2 / 2) + p[3] * (sy - h2 / 2);
        for (int j = 0; j < w2; j++, nx += p[0], ny += p[2]) {
            int o = x + j;
            if ((unsigned) o >= 256) continue;
            int rx = (nx >> 8) + width / 2;
            if ((unsigned) rx >= (unsigned) width) continue;
            int ry = (ny >> 8) + height / 2;
            if ((unsigned) ry >= (unsigned) height) continue;
            uint32_t idx;
            if (bpp8)
                idx = G2D_OBJ8(e, tileBase + (uint32_t) (((ry >> 3) * mapWidth + (ry & 7)) * 8 + (rx >> 3) * 64 + (rx & 7)));
            else {
                idx = G2D_OBJ8(e, tileBase + (uint32_t) (((ry >> 3) * mapWidth + (ry & 7)) * 4 + (rx >> 3) * 32 + (rx & 7) / 2));
                idx = (rx & 1) ? idx >> 4 : idx & 0x0F;
            }
            if (idx && (!wm || (wm[o] & 0x10))) dst[o] = pal[idx];
        }
        return;
    }

    int hf = (a1 & G2D_BIT(12)) != 0, step = hf ? -1 : 1;
    if (a1 & G2D_BIT(13)) tileBase += (uint32_t) ((7 - (sy & 7) + ((height - 1 - sy) >> 3) * mapWidth) * (bpp8 ? 8 : 4));
    else tileBase += (uint32_t) (((sy & 7) + (sy >> 3) * mapWidth) * (bpp8 ? 8 : 4));
    for (int j = 0; j < width; j += 8) {
        uint32_t w0, w1 = 0;
        if (bpp8) {
            uint32_t ta = tileBase + (uint32_t) (j >> 3) * 64;
            w0 = G2D_OBJ32(e, ta);
            w1 = G2D_OBJ32(e, ta + 4);
        } else w0 = G2D_OBJ32(e, tileBase + (uint32_t) (j >> 3) * 32);
        if (!(w0 | w1)) continue;
        int o0 = hf ? x + width - 1 - j : x + j, o7 = o0 + 7 * step;
        int lo = hf ? o7 : o0, hi = hf ? o0 : o7;
        if (hi < 0 || lo >= 256) continue;
        for (int k = 0; k < 8; k++) {
            uint32_t idx = bpp8 ? ((k < 4 ? w0 >> (8 * k) : w1 >> (8 * (k - 4))) & 255) : ((w0 >> (4 * k)) & 15);
            int o = o0 + k * step;
            if (idx && (unsigned) o < 256 && (!wm || (wm[o] & 0x10))) dst[o] = pal[idx];
        }
    }
}

static __attribute__((noinline)) void g2d_f_obj_paint_565(const g2d_engine *e, g2d_fast_state *f, int line,
                                                          uint16_t *dst, int p, const uint8_t *wm,
                                                          uint32_t wm_obj_any, uint32_t wm_obj_all)
{
    uint32_t dc = e->dispcnt;
    uint32_t bound = (dc & G2D_BIT(4)) ? (32u << ((dc >> 20) & 0x3)) : 32u;
    int map1d = (dc & G2D_BIT(4)) != 0;
    const uint32_t *bits = e->ol_bits[line];
    const uint32_t *pmask = f->prio_oam_mask[p];
    int mv = ((e->mosaic >> 12) & 0xF) + 1;
    const uint16_t *objpal = f->pal565 + 256;

    for (int w = 3; w >= 0; w--) {
        uint32_t b = bits[w] & pmask[w];
        while (b) {
            int bit = 31 - __builtin_clz(b);
            b ^= 1u << bit;
            const g2d_om_ent *m = &f->om[w * 32 + bit];
            uint8_t flg = m->flags;
            int ml = (flg & G2D_OM_MOSAIC) ? line - line % mv : line;
            int sy = ml - m->y;
            if ((unsigned) sy >= (unsigned) m->h2) continue;

            if (flg & G2D_OM_FAST) {
                const uint8_t *swm = wm;
                if (swm) {
                    uint32_t cm = m->cmask;
                    if (!(wm_obj_any & cm)) continue;
                    if ((wm_obj_all & cm) == cm) {
                        swm = 0;
                    } else {
                        const uint8_t *wp = swm + m->x;
                        uint32_t oa = 0, aa = 0x10u;
                        for (int k = 0; k < m->w; k++) { oa |= wp[k]; aa &= wp[k]; }
                        if (!(oa & 0x10u)) continue;
                        if (aa) swm = 0;
                    }
                }
                int bpp8 = (flg & G2D_OM_BPP8) != 0;
                if (!swm || !bpp8) {
                    const uint16_t *pal;
                    if (bpp8) {
                        if (dc & G2D_BIT(31)) {
                            pal = g2d_f_ext565(e, f, 4);
                            if (!pal) continue;
                            pal += (m->a2 >> 12) * 256;
                        } else pal = objpal;
                    } else pal = objpal + (m->a2 >> 12) * 16;

                    int ntiles = m->ntiles;
                    int mapWidth = map1d ? m->w : (bpp8 ? 128 : 256);
                    uint32_t row_off = (m->a2 & 0x3FF) * bound;
                    if (flg & G2D_OM_VFLIP)
                        row_off += (uint32_t) ((7 - (sy & 7) + ((m->h - 1 - sy) >> 3) * mapWidth) * (bpp8 ? 8 : 4));
                    else
                        row_off += (uint32_t) (((sy & 7) + (sy >> 3) * mapWidth) * (bpp8 ? 8 : 4));

                    uint32_t span = (uint32_t) (ntiles - 1) * (bpp8 ? 64u : 32u) + (bpp8 ? 7u : 3u);
                    uint32_t p0 = (row_off >> 12) & 0x7Fu;
                    uint32_t p1 = ((row_off + span) >> 12) & 0x7Fu;
                    if (p1 == p0 || (p1 > p0 && f->objrun[p0] >= p1 - p0 + 1)) {
                        const uint8_t *row_ptr = e->objpg[p0] + (row_off & 0xFFCu);
                        int hf = (flg & G2D_OM_HFLIP) != 0;
                        if (bpp8)     g2d_obj8f_565(dst + m->x, row_ptr, ntiles, pal, hf);
                        else if (swm) g2d_obj4fw_565(dst + m->x, row_ptr, ntiles, pal, swm + m->x, hf);
                        else          g2d_obj4f_565(dst + m->x, row_ptr, ntiles, pal, hf);
                        continue;
                    }
                }
            }
            g2d_f_obj_draw_slow_565(e, f, m, sy, dst, wm);
        }
    }
}

/* ---- Precomputed per-BG batch descriptor + strip painters ---- */

enum { FK_TEXT, FK_3D, FK_EXT_ID };

typedef struct {
    int bg, kind, bpp8, flat, wrap, mosaic_on, skip;
    uint32_t tileBase, indexBase, wide, tall, hofs, vofs, palmask;
    int size, x0, iy0;
    const uint16_t *pal;
    const uint8_t *flat_base;
} g2d_f_bg;

static int g2d_f_flat_base(const g2d_engine *e, uint32_t base, uint32_t bpt, const uint8_t **out_ptr)
{
    uint32_t p0 = (base >> 12) & 0xFF, p1 = ((base + 1024 * bpt - 1) >> 12) & 0xFF;
    if (p1 >= p0 && e->bgrun[p0] >= p1 - p0 + 1) {
        *out_ptr = e->bgpg[p0] + (base & 0xFFF);
        return 1;
    }
    return 0;
}

static __attribute__((noinline)) void g2d_f_text_nonflat_line(const g2d_engine *e, const g2d_f_bg *b, int ly,
                                                              uint16_t *dst_vis, int with_bd)
{
    uint32_t yoff = (uint32_t) (ly + b->vofs) & 0x1FF;
    uint32_t tb = b->tileBase + ((yoff & 0xF8) << 3);
    if (yoff >= 256 && b->tall) tb += b->wide ? 0x1000 : 0x800;
    uint32_t hofs = b->hofs, fy = yoff & 7;
    int s = (int) (hofs & 7), ntiles = s ? 33 : 32;
    uint32_t vrow = b->indexBase + fy * (b->bpp8 ? 8u : 4u);
    uint32_t vflip = b->indexBase + (7 - fy) * (b->bpp8 ? 8u : 4u);
    uint16_t *d = dst_vis - s;

    for (int t = 0; t < ntiles; t++, d += 8) {
        uint32_t xoff = ((uint32_t) t * 8 + hofs) & 0x1FF;
        uint32_t ta = tb + ((xoff & 0xF8) >> 2) + (xoff >= 256 ? b->wide : 0);
        uint32_t tile = G2D_BG16(e, ta);
        int hf = (tile & 0x400) != 0;
        if (b->bpp8) {
            uint32_t ia = ((tile & 0x3FF) << 6) + ((tile & 0x800) ? vflip : vrow);
            uint32_t w0 = G2D_BG32(e, ia), w1 = G2D_BG32(e, ia + 4);
            const uint16_t *pal = (const uint16_t *) ((const uint8_t *) b->pal + ((tile >> 3) & b->palmask));
            if (!(w0 | w1) && !with_bd) continue;
            for (int k = 0; k < 8; k++) {
                uint32_t c = ((k < 4 ? w0 >> (8 * k) : w1 >> (8 * (k - 4))) & 255);
                if (c || with_bd) d[hf ? 7 - k : k] = pal[c];
            }
        } else {
            uint32_t ia = ((tile & 0x3FF) << 5) + ((tile & 0x800) ? vflip : vrow);
            uint32_t w = G2D_BG32(e, ia);
            const uint16_t *pal = (const uint16_t *) ((const uint8_t *) b->pal + ((tile >> 7) & b->palmask));
            if (!w && !with_bd) continue;
            for (int k = 0; k < 8; k++) {
                uint32_t c = (w >> (4 * k)) & 15;
                if (c || with_bd) d[hf ? 7 - k : k] = pal[c];
            }
        }
    }
}

static __attribute__((noinline)) void g2d_f_paint_text_strip(const g2d_engine *e, const g2d_f_bg *b,
                                                             int y0, int h, int with_bd)
{
    if (b->mosaic_on || !b->flat) {
        int mv = ((e->mosaic >> 4) & 0xF) + 1;
        for (int r = 0; r < h; r++) {
            int line = y0 + r;
            int ly = b->mosaic_on ? line - line % mv : line;
            if (!b->flat) {
                g2d_f_text_nonflat_line(e, b, ly, &g2d_strip[r][G2D_STRIP_PAD], with_bd);
                continue;
            }
            uint32_t yoff = (uint32_t) (ly + b->vofs) & 0x1FF;
            uint32_t tb = b->tileBase + ((yoff & 0xF8) << 3);
            if (yoff >= 256 && b->tall) tb += b->wide ? 0x1000 : 0x800;
            uint32_t fy = yoff & 7, bpr = b->bpp8 ? 8u : 4u;
            g2d_stripctx sc = {
                (uintptr_t) (b->flat_base + fy * bpr),
                (uintptr_t) (b->flat_base + (7 - fy) * bpr),
                b->pal, b->palmask, 1
            };
            int s = (int) (b->hofs & 7), ntiles = s ? 33 : 32;
            uint16_t *dst0 = &g2d_strip[r][G2D_STRIP_PAD - s];
            for (int t = 0; t < ntiles;) {
                uint32_t xoff = ((uint32_t) t * 8 + b->hofs) & 0x1FF;
                uint32_t ta = tb + ((xoff & 0xF8) >> 2) + (xoff >= 256 ? b->wide : 0);
                int col = (int) ((xoff >> 3) & 31), cntt = 32 - col, lim = ntiles - t;
                if (cntt > lim) cntt = lim;
                const uint16_t *map = (const uint16_t *) (G2D_BGP(e, ta) + (ta & 0xFFE));
                if (b->bpp8) {
                    if (with_bd) g2d_strip8basef_565(dst0 + t * 8, map, cntt, &sc);
                    else         g2d_strip8f_565(dst0 + t * 8, map, cntt, &sc);
                } else {
                    g2d_strip4f_565(dst0 + t * 8, map, cntt, &sc);
                }
                t += cntt;
            }
        }
        return;
    }

    uint32_t hofs = b->hofs, wide = b->wide;
    int s = (int) (hofs & 7), ntiles = s ? 33 : 32;
    uint32_t bpr = b->bpp8 ? 8u : 4u;
    g2d_stripctx sc;
    sc.pal = b->pal;
    sc.palmask = b->palmask;

    for (int r = 0; r < h;) {
        uint32_t yoff = (uint32_t) (y0 + r + b->vofs) & 0x1FF;
        uint32_t fy = yoff & 7;
        int nrows = 8 - (int) fy;
        if (nrows > h - r) nrows = h - r;

        uint32_t tb = b->tileBase + ((yoff & 0xF8) << 3);
        if (yoff >= 256 && b->tall) tb += wide ? 0x1000 : 0x800;
        sc.brow = (uintptr_t) (b->flat_base + fy * bpr);
        sc.bflip = (uintptr_t) (b->flat_base + (7 - fy) * bpr);
        sc.nrows = nrows;

        uint16_t *dst0 = &g2d_strip[r][G2D_STRIP_PAD - s];
        for (int t = 0; t < ntiles;) {
            uint32_t xoff = ((uint32_t) t * 8 + hofs) & 0x1FF;
            uint32_t ta = tb + ((xoff & 0xF8) >> 2) + (xoff >= 256 ? wide : 0);
            int col = (int) ((xoff >> 3) & 31), cntt = 32 - col, lim = ntiles - t;
            if (cntt > lim) cntt = lim;
            const uint16_t *map = (const uint16_t *) (G2D_BGP(e, ta) + (ta & 0xFFE));
            if (b->bpp8) {
                if (with_bd) g2d_strip8basef_565(dst0 + t * 8, map, cntt, &sc);
                else         g2d_strip8f_565(dst0 + t * 8, map, cntt, &sc);
            } else {
                g2d_strip4f_565(dst0 + t * 8, map, cntt, &sc);
            }
            t += cntt;
        }
        r += nrows;
    }
}

static __attribute__((noinline)) void g2d_f_paint_ext_id_strip(const g2d_engine *e, const g2d_f_bg *b,
                                                               int rel0, int h, int with_bd)
{
    if (b->skip) return;
    int size = b->size, mask = size - 1, map_cols = size >> 3;
    int x0 = b->x0;

    if (b->flat && (b->wrap || (x0 >= 0 && x0 + 256 <= size))) {
        int xs = b->wrap ? (x0 & mask) : x0;
        int s = xs & 7, ntiles = s ? 33 : 32;
        g2d_stripctx sc;
        sc.pal = b->pal;
        sc.palmask = b->palmask;

        for (int r = 0; r < h;) {
            int y = b->iy0 + rel0 + r;
            if (b->wrap) y &= mask;
            else if (y < 0 || y >= size) { r++; continue; }

            uint32_t fy = (uint32_t) (y & 7);
            int nrows = 8 - (int) fy;
            if (nrows > h - r) nrows = h - r;
            if (!b->wrap && y + nrows > size) nrows = size - y;

            uint32_t mrow = b->tileBase + (uint32_t) ((y >> 3) * map_cols) * 2;
            sc.brow = (uintptr_t) (b->flat_base + fy * 8u);
            sc.bflip = (uintptr_t) (b->flat_base + (7 - fy) * 8u);
            sc.nrows = nrows;

            uint16_t *dst0 = &g2d_strip[r][G2D_STRIP_PAD - s];
            for (int t = 0; t < ntiles;) {
                int col = ((xs >> 3) + t) & (map_cols - 1);
                int cntt = map_cols - col, lim = ntiles - t;
                if (cntt > lim) cntt = lim;
                uint32_t ma = mrow + (uint32_t) col * 2;
                const uint16_t *map = (const uint16_t *) (G2D_BGP(e, ma) + (ma & 0xFFE));
                if (with_bd) g2d_strip8basef_565(dst0 + t * 8, map, cntt, &sc);
                else         g2d_strip8f_565(dst0 + t * 8, map, cntt, &sc);
                t += cntt;
            }
            r += nrows;
        }
        return;
    }

    int i0 = 0, i1 = 256;
    if (!b->wrap) {
        i0 = x0 < 0 ? -x0 : 0;
        i1 = size - x0;
        if (i1 > 256) i1 = 256;
        if (i0 >= i1) return;
    }
    for (int r = 0; r < h; r++) {
        int y = b->iy0 + rel0 + r;
        if (b->wrap) y &= mask;
        else if (y < 0 || y >= size) continue;
        uint32_t mrow = b->tileBase + (uint32_t) ((y >> 3) * map_cols) * 2;
        uint32_t fy = (uint32_t) (y & 7);
        uint32_t vrow = b->indexBase + fy * 8u, vflip = b->indexBase + (7 - fy) * 8u;
        uint16_t *dst = &g2d_strip[r][G2D_STRIP_PAD];
        for (int i = i0; i < i1;) {
            int x = (x0 + i) & mask, sub = x & 7, n = 8 - sub;
            if (n > i1 - i) n = i1 - i;
            uint32_t tile = G2D_BG16(e, mrow + (uint32_t) (x >> 3) * 2);
            uint32_t ia = ((tile & 0x3FF) << 6) + ((tile & 0x800) ? vflip : vrow);
            uint32_t w0 = G2D_BG32(e, ia), w1 = G2D_BG32(e, ia + 4);
            if (w0 | w1) {
                const uint16_t *pal = (const uint16_t *) ((const uint8_t *) b->pal + ((tile >> 3) & b->palmask));
                int hf = (tile & 0x400) != 0;
                for (int k = 0; k < n; k++) {
                    int tc = hf ? 7 - (sub + k) : (sub + k);
                    uint32_t c = (tc < 4 ? w0 >> (8 * tc) : w1 >> (8 * (tc - 4))) & 255;
                    if (c) dst[i + k] = pal[c];
                }
            }
            i += n;
        }
    }
}

static __attribute__((noinline)) void g2d_f_paint_bg_line(const g2d_engine *e, const g2d_f_bg *b,
                                                          int line, int rel, int r,
                                                          const uint32_t *d3, int over3d, uint32_t bd565, int init_bd)
{
    if (b->kind == FK_3D) {
        if (over3d) {
            if (init_bd) g2d_fill((uint32_t *) &g2d_strip[r][G2D_STRIP_PAD], bd565 | (bd565 << 16), 128);
            g2d_bg_3d_over_565(d3, &g2d_strip[r][G2D_STRIP_PAD]);
        } else {
            g2d_bg_3d_copy_565(d3, &g2d_strip[r][G2D_STRIP_PAD], bd565, init_bd);
        }
    } else if (b->kind == FK_TEXT) {
        int ly = b->mosaic_on ? line - line % (((e->mosaic >> 4) & 0xF) + 1) : line;
        if (!b->flat) {
            g2d_f_text_nonflat_line(e, b, ly, &g2d_strip[r][G2D_STRIP_PAD], init_bd);
            return;
        }
        uint32_t yoff = (uint32_t) (ly + b->vofs) & 0x1FF;
        uint32_t tb = b->tileBase + ((yoff & 0xF8) << 3);
        if (yoff >= 256 && b->tall) tb += b->wide ? 0x1000 : 0x800;
        uint32_t fy = yoff & 7, bpr = b->bpp8 ? 8u : 4u;
        g2d_stripctx sc = {
            (uintptr_t) (b->flat_base + fy * bpr),
            (uintptr_t) (b->flat_base + (7 - fy) * bpr),
            b->pal, b->palmask, 1
        };
        int s = (int) (b->hofs & 7), ntiles = s ? 33 : 32;
        uint16_t *dst0 = &g2d_strip[r][G2D_STRIP_PAD - s];
        for (int t = 0; t < ntiles;) {
            uint32_t xoff = ((uint32_t) t * 8 + b->hofs) & 0x1FF;
            uint32_t ta = tb + ((xoff & 0xF8) >> 2) + (xoff >= 256 ? b->wide : 0);
            int col = (int) ((xoff >> 3) & 31), cntt = 32 - col, lim = ntiles - t;
            if (cntt > lim) cntt = lim;
            const uint16_t *map = (const uint16_t *) (G2D_BGP(e, ta) + (ta & 0xFFE));
            if (b->bpp8) {
                if (init_bd) g2d_strip8basef_565(dst0 + t * 8, map, cntt, &sc);
                else         g2d_strip8f_565(dst0 + t * 8, map, cntt, &sc);
            } else {
                g2d_strip4f_565(dst0 + t * 8, map, cntt, &sc);
            }
            t += cntt;
        }
    } else {
        if (b->skip) return;
        int size = b->size, mask = size - 1, map_cols = size >> 3, x0 = b->x0;
        int y = b->iy0 + rel;
        if (b->wrap) y &= mask;
        else if (y < 0 || y >= size) return;
        uint32_t mrow = b->tileBase + (uint32_t) ((y >> 3) * map_cols) * 2;
        uint32_t fy = (uint32_t) (y & 7);
        if (b->flat && (b->wrap || (x0 >= 0 && x0 + 256 <= size))) {
            int xs = b->wrap ? (x0 & mask) : x0;
            int s = xs & 7, ntiles = s ? 33 : 32;
            g2d_stripctx sc = {
                (uintptr_t) (b->flat_base + fy * 8u),
                (uintptr_t) (b->flat_base + (7 - fy) * 8u),
                b->pal, b->palmask, 1
            };
            uint16_t *dst0 = &g2d_strip[r][G2D_STRIP_PAD - s];
            for (int t = 0; t < ntiles;) {
                int col = ((xs >> 3) + t) & (map_cols - 1);
                int cntt = map_cols - col, lim = ntiles - t;
                if (cntt > lim) cntt = lim;
                uint32_t ma = mrow + (uint32_t) col * 2;
                const uint16_t *map = (const uint16_t *) (G2D_BGP(e, ma) + (ma & 0xFFE));
                if (init_bd) g2d_strip8basef_565(dst0 + t * 8, map, cntt, &sc);
                else         g2d_strip8f_565(dst0 + t * 8, map, cntt, &sc);
                t += cntt;
            }
        } else {
            int i0 = 0, i1 = 256;
            if (!b->wrap) { i0 = x0 < 0 ? -x0 : 0; i1 = size - x0; if (i1 > 256) i1 = 256; }
            uint32_t vrow = b->indexBase + fy * 8u, vflip = b->indexBase + (7 - fy) * 8u;
            uint16_t *dst = &g2d_strip[r][G2D_STRIP_PAD];
            for (int i = i0; i < i1;) {
                int x = (x0 + i) & mask, sub = x & 7, n = 8 - sub;
                if (n > i1 - i) n = i1 - i;
                uint32_t tile = G2D_BG16(e, mrow + (uint32_t) (x >> 3) * 2);
                uint32_t ia = ((tile & 0x3FF) << 6) + ((tile & 0x800) ? vflip : vrow);
                uint32_t w0 = G2D_BG32(e, ia), w1 = G2D_BG32(e, ia + 4);
                if (w0 | w1) {
                    const uint16_t *pal = (const uint16_t *) ((const uint8_t *) b->pal + ((tile >> 3) & b->palmask));
                    int hf = (tile & 0x400) != 0;
                    for (int k = 0; k < n; k++) {
                        int tc = hf ? 7 - (sub + k) : (sub + k);
                        uint32_t c = (tc < 4 ? w0 >> (8 * tc) : w1 >> (8 * (tc - 4))) & 255;
                        if (c) dst[i + k] = pal[c];
                    }
                }
                i += n;
            }
        }
    }
}

static __attribute__((noinline)) void g2d_f_paint_bg_masked(const g2d_engine *e, const g2d_f_bg *b,
                                                            int line, int rel, int r,
                                                            const uint32_t *d3, int over3d, uint32_t bd565, int init_bd)
{
    uint32_t bit = 1u << b->bg;
    if (b->kind == FK_3D && !over3d) {
        g2d_bg_3d_win_565(d3, &g2d_strip[r][G2D_STRIP_PAD], g2d_fwmask, bit, bd565, init_bd);
        return;
    }
    uint16_t *vis = &g2d_strip[r][G2D_STRIP_PAD];
    if (init_bd) g2d_fill((uint32_t *) vis, bd565 | (bd565 << 16), 128);
    g2d_copy((uint32_t *) g2d_tmp565, (const uint32_t *) vis, 128);
    g2d_f_paint_bg_line(e, b, line, rel, r, d3, over3d, bd565, 0);
    for (int x = 0; x < 256; x++)
        if (!(g2d_fwmask[x] & bit)) vis[x] = g2d_tmp565[x];
}

static inline void g2d_f_emit_pair(const g2d_batch_out *out, int y,
                                   const uint32_t *d3_0, const uint16_t *s565_0,
                                   const uint32_t *d3_1, const uint16_t *s565_1)
{
    if (out->turn_at) {
        uint32_t *dst = (uint32_t *) (void *) (out->turn_at - (y + 1));
        if (d3_0 && d3_1) {
            g2d_turn2(d3_0, d3_1, dst, out->turn_pitch_bytes);
        } else if (!d3_0 && !d3_1) {
            g2d_turn2_565(s565_0, s565_1, dst, out->turn_pitch_bytes);
        } else if (d3_0) {
            g2d_row565(d3_0, g2d_tmp565);
            g2d_turn2_565(g2d_tmp565, s565_1, dst, out->turn_pitch_bytes);
        } else {
            g2d_row565(d3_1, g2d_tmp565);
            g2d_turn2_565(s565_0, g2d_tmp565, dst, out->turn_pitch_bytes);
        }
    } else {
        uint16_t *fb0 = out->fb565 + y * 256;
        if (d3_0) g2d_row565(d3_0, fb0);
        else      g2d_copy((uint32_t *) fb0, (const uint32_t *) s565_0, 128);
        if (d3_1) g2d_row565(d3_1, fb0 + 256);
        else      g2d_copy((uint32_t *) (fb0 + 256), (const uint32_t *) s565_1, 128);
    }
}

/* Emit a single row y (used for odd leading/trailing turn lines via held565, or odd linear fb565 line) */
static void g2d_f_emit_single(const g2d_batch_out *out, g2d_engine *he, int y,
                              const uint32_t *d3, const uint16_t *s565)
{
    if (!out->turn_at) {
        uint16_t *fb = out->fb565 + y * 256;
        if (d3) g2d_row565(d3, fb);
        else    g2d_copy((uint32_t *) fb, (const uint32_t *) s565, 128);
        return;
    }
    if (!(y & 1)) {
        if (d3) g2d_row565(d3, he->held565);
        else    g2d_copy((uint32_t *) he->held565, (const uint32_t *) s565, 128);
        he->held_valid = 1;
    } else {
        uint32_t *dst = (uint32_t *) (void *) (out->turn_at - y);
        if (d3) {
            g2d_row565(d3, g2d_tmp565);
            g2d_turn2_565(he->held565, g2d_tmp565, dst, out->turn_pitch_bytes);
        } else {
            g2d_turn2_565(he->held565, s565, dst, out->turn_pitch_bytes);
        }
        he->held_valid = 0;
    }
}

/* Emit a strip [y0 .. y0+h-1] (handles any odd/even y0 or h with linear or portrait-turned output) */
static void g2d_f_emit_strip(const g2d_batch_out *out, g2d_engine *he, int y0, int h,
                             const uint32_t *const *d3_rows)
{
    if (out->turn_at && !(y0 & 1) && h == 4 && !d3_rows) {
        uint32_t *dst = (uint32_t *) (void *) (out->turn_at - (y0 + 3));
        g2d_turn4_565(&g2d_strip[0][G2D_STRIP_PAD], &g2d_strip[1][G2D_STRIP_PAD],
                      &g2d_strip[2][G2D_STRIP_PAD], &g2d_strip[3][G2D_STRIP_PAD],
                      dst, out->turn_pitch_bytes);
        return;
    }
    int r = 0;
    if (out->turn_at && (y0 & 1)) {
        g2d_f_emit_single(out, he, y0, d3_rows ? d3_rows[0] : 0, d3_rows ? 0 : &g2d_strip[0][G2D_STRIP_PAD]);
        r = 1;
    }
    for (; r + 1 < h; r += 2) {
        g2d_f_emit_pair(out, y0 + r,
                        d3_rows ? d3_rows[r] : 0, d3_rows ? 0 : &g2d_strip[r][G2D_STRIP_PAD],
                        d3_rows ? d3_rows[r + 1] : 0, d3_rows ? 0 : &g2d_strip[r + 1][G2D_STRIP_PAD]);
    }
    if (r < h) {
        g2d_f_emit_single(out, he, y0 + r,
                          d3_rows ? d3_rows[r] : 0, d3_rows ? 0 : &g2d_strip[r][G2D_STRIP_PAD]);
    }
}

static inline int g2d_f_d3_is_full(const g2d_engine *e, int line, const uint32_t *d3, uint32_t tg2, int allow_scan)
{
    if (e->d3uni && e->d3uni[line])
        return tg2 ? ((d3[0] & 0xFC0000u) == 0xFC0000u) : ((d3[0] & 0xFC0000u) != 0);
    if (e->d3cov && e->d3cov[line]) {
        int cov = e->d3cov[line];
        return tg2 ? (cov == 3) : (cov >= 2);
    }
    if (!allow_scan) return 0;
    if (tg2 ? ((d3[0] & d3[255] & 0xFC0000u) == 0xFC0000u) : ((d3[0] & 0xFC0000u) && (d3[255] & 0xFC0000u)))
        return g2d_3d_full(d3, tg2 != 0) != 0;
    return 0;
}

/* The space after the RGBA palette is free while fb[0] is packed. Use a 32-bit
 * stride for the RGB565 table so ARM can index it with a shifted word load.
 * Two rows of temporary RGBA suffice for mixed strips (at most a window pair
 * lives across iterations). Pending pure strips always point into the tokens. */
#define LUT565 (R3DF_PALETTE_OFFSET + 1024)
static const uint32_t *g2d_f_expand(uint32_t *packed, int y)
{
    const uint32_t *src = packed + 128 * y, *pal = packed + R3DF_PALETTE_OFFSET;
    uint32_t *dst = packed + LUT565 + 1024 + 256 * (y & 1);
    for (int i = 0; i < 128; i++) {
        uint32_t pair = src[i];
        dst[2*i] = pal[pair & 1023];
        dst[2*i+1] = pal[pair >> 16];
    }
    return dst;
}

/* A short or unpaired pure strip, including linear output and held odd splits. */
static void g2d_f_emit_direct(const g2d_batch_out *out, g2d_engine *e, int y, int h,
                              const uint32_t *const *rows, const uint32_t *lut)
{
    if (lut) {
        for (int r = 0; r < h; r++) {
            uint16_t *dst = &g2d_strip[r][G2D_STRIP_PAD];
            for (int i = 0; i < 128; i++) {
                uint32_t pair = rows[r][i];
                dst[2*i] = (uint16_t) lut[pair & 1023];
                dst[2*i+1] = (uint16_t) lut[pair >> 16];
            }
        }
        rows = NULL;
    }
    g2d_f_emit_strip(out, e, y, h, rows);
}

#define G2D_EMIT(...) g2d_lcd_emit(__VA_ARGS__, g2d_strip, sizeof g2d_strip[0], g2d_f_emit_direct)
#if !defined(__arm__) || defined(G2D_NO_ASM)

void g2d_turn8_tokens(const uint32_t *row, uint32_t *dst, int pitch, const uint32_t *lut)
{
    for (int x = 0; x < 256; x++) {
        int shift = (x & 1) * 16;
        for (int j = 0; j < 4; j++) {
            const uint32_t *p = row + (6 - 2*j) * 128 + x / 2;
            dst[j] = lut[(p[128] >> shift) & 1023] | (lut[(p[0] >> shift) & 1023] << 16);
        }
        if (x < 255) dst = (uint32_t *) (void *) ((char *) dst + pitch);
    }
}
#endif

int g2d_batch_565(g2d_engine *e, int y_from, int n, const g2d_batch_out *out)
{
    return g2d_batch_565_layer(e, y_from, n, out, NULL);
}

#if defined(__arm__)
__attribute__((section(".text.g2d_batch_565")))
#endif
G2D_PERLINE int g2d_batch_565_layer(g2d_engine *e, int y_from, int n, const g2d_batch_out *out, uint32_t *packed)
{
    PROF_SCOPE(PB_2D);
    if (n <= 0 || g2d_force_layered) return 0;
    uint32_t dc = e->dispcnt;
    if (((dc >> 16) & 3) != 1) return 0;

    uint32_t mb = e->mbright, mbf = mb & 0x1F, mbm = (mb >> 14) & 3;
    if (mbf && (mbm == 1 || mbm == 2)) return 0;

    g2d_pages_ensure(e);
    if (e->pg_bad) return 0;

    g2d_fast_state *f = g2d_f_get_state(e);
    if (out->turn_at && (y_from & 1) && !e->held_valid) return 0;
    if (f->pal565_gen != e->palgen + 1) g2d_f_pal565_build(e, f);
    if (f->objrun_gen != e->pg_gen) g2d_f_objrun_build(e, f);

    g2d_f_bg bgs[4];
    int nb = 0;
    uint32_t ids = 0x20;
    int has_3d = 0;
    uint32_t mode = dc & 7;
    if (mode >= 6) return 0;
    int t0 = (dc & G2D_BIT(3)) ? FK_3D : FK_TEXT;

    static const uint8_t mode_kinds[6][4] = {
        { 0, 0, 0, 0 },
        { 2, 0, 0, 0 },
        { 2, 2, 0, 0 },
        { 3, 0, 0, 0 },
        { 3, 2, 0, 0 },
        { 3, 3, 0, 0 },
    };

    for (int idx = 0; idx < 4; idx++) {
        int bg = 3 - idx;
        if (!(dc & G2D_BIT(8 + bg))) continue;
        int mk = (bg == 0) ? (t0 == FK_3D ? 1 : 0) : mode_kinds[mode][idx];
        if (mk == 2) return 0;
        g2d_f_bg *b = &bgs[nb];
        b->bg = bg;
        b->skip = 0;
        uint32_t cnt = e->bgcnt[bg];
        if (mk == 1) {
            b->kind = FK_3D;
            has_3d = 1;
        } else if (mk == 0) {
            b->kind = FK_TEXT;
            b->bpp8 = (cnt & G2D_BIT(7)) != 0;
            b->tileBase = ((dc >> 11) & 0x70000) + ((cnt << 3) & 0x0F800);
            b->indexBase = ((dc >> 8) & 0x70000) + ((cnt << 12) & 0x3C000);
            b->hofs = e->hofs[bg];
            b->vofs = e->vofs[bg];
            b->wide = (cnt & G2D_BIT(14)) ? 0x800 : 0;
            b->tall = (cnt & G2D_BIT(15)) != 0;
            b->mosaic_on = (cnt & G2D_BIT(6)) && (e->mosaic & 0xF0);
            if (b->bpp8) {
                const uint16_t *ext = NULL;
                int slot = bg + ((bg < 2 && (cnt & G2D_BIT(13))) ? 2 : 0);
                if (dc & G2D_BIT(30)) ext = g2d_f_ext565(e, f, slot);
                b->pal = ext ? ext : f->pal565;
                b->palmask = ext ? 0x1E00u : 0u;
                b->flat = g2d_f_flat_base(e, b->indexBase, 64, &b->flat_base);
            } else {
                b->pal = f->pal565;
                b->palmask = 0x1E0u;
                b->flat = g2d_f_flat_base(e, b->indexBase, 32, &b->flat_base);
            }
        } else {
            if (cnt & G2D_BIT(7)) return 0;
            int ai = bg - 2;
            if (e->pa[ai] != 0x100 || e->pc[ai] != 0 || e->pb[ai] != 0 || e->pd[ai] != 0x100)
                return 0;
            b->kind = FK_EXT_ID;
            b->bpp8 = 1;
            b->tileBase = ((cnt << 3) & 0x0F800) + ((dc >> 11) & 0x70000);
            b->indexBase = ((cnt << 12) & 0x3C000) + ((dc >> 8) & 0x70000);
            b->size = 128 << ((cnt >> 14) & 3);
            b->wrap = (cnt & G2D_BIT(13)) != 0;
            b->x0 = e->ix[ai] >> 8;
            b->iy0 = e->iy[ai] >> 8;
            b->mosaic_on = 0;
            const uint16_t *ext = NULL;
            if (dc & G2D_BIT(30)) {
                ext = g2d_f_ext565(e, f, bg);
                if (!ext) b->skip = 1;
            }
            b->pal = ext ? ext : f->pal565;
            b->palmask = ext ? 0x1E00u : 0u;
            b->flat = b->skip ? 0 : g2d_f_flat_base(e, b->indexBase, 64, &b->flat_base);
        }
        ids |= 1u << bg;
        nb++;
    }

    int has_obj = (dc & G2D_BIT(12)) != 0;
    if (has_obj && (e->ol_gen != e->oamgen + 1 || e->ol_mosaic != e->mosaic ||
                    f->om_gen != e->oamgen + 1 || f->om_mosaic != e->mosaic))
        g2d_f_obj_meta_build(e, f);

    uint32_t bc = e->bldcnt, bm = (bc >> 6) & 3, tg1 = bc & 0x3F, tg2 = bc & 0x3F00;
    uint32_t ids_all = ids | (has_obj ? 0x10u : 0u);
    uint32_t tg1on = tg1 & ids_all;
    uint32_t tg1a = tg1on & (has_3d ? ~1u : ~0u);
    if (bm == 1 && tg1a && tg2) return 0;
    if (bm >= 2 && e->bldy && tg1on) return 0;
    if (has_obj && tg2) {
        for (int l = y_from; l < y_from + n; l++)
            if (f->line_objflags[l] & 0x10) return 0;
    }
    int over3d = has_3d && tg2 && ((ids_all & ~1u) & ~(tg2 >> 8)) == 0;
    if (has_3d && tg2 && !over3d) return 0;

    uint32_t bg_pm = 0, k3 = 32;
    for (int k = 0; k < nb; k++) {
        uint32_t prio = e->bgcnt[bgs[k].bg] & 3;
        uint32_t key = (3u - prio) * 8 + (uint32_t) k;
        bg_pm |= 1u << key;
        if (bgs[k].kind == FK_3D) k3 = key;
    }
    uint32_t bg_above_3d = (k3 < 32) ? (bg_pm & ~((1u << (k3 + 1)) - 1)) : 0;
    int above_3d_all_text = 1;
    for (uint32_t rem = bg_above_3d; rem; rem &= rem - 1)
        if (bgs[__builtin_ctz(rem) & 7].kind != FK_TEXT) above_3d_all_text = 0;

    int win = (dc & 0xE000) != 0;
    int has_ow = (dc & G2D_BIT(15)) != 0;
    uint32_t bd565 = f->pal565[0];
    uint32_t bd_pair = bd565 | (bd565 << 16);
    int strip_touched = 0;

    int y_end = y_from + n;
    /* Align unwindowed 4-line strips to the primary scrolling tile BG's 4-row 32-byte cache-line
     * boundary so every 4-line strip hits a single tilemap row & single 32-byte cache line per tile. */
    int has_align = 0, align_phase = 0;
    if (!win) {
        for (int k = 0; k < nb; k++) {
            if (bgs[k].kind == FK_EXT_ID && bgs[k].flat) {
                has_align = 1;
                align_phase = bgs[k].iy0 - y_from;
                break;
            }
        }
        if (!has_align) {
            for (int k = 0; k < nb; k++) {
                if (bgs[k].kind == FK_TEXT && bgs[k].flat && !bgs[k].mosaic_on) {
                    has_align = 1;
                    align_phase = (int) bgs[k].vofs;
                    break;
                }
            }
        }
    }

    /* raster-census: a pure 3D 4-line strip of fb[0] rows waits here for the next one, so that the two go out with
     * g2d_turn8 (one 4-word write-buffer entry per LCD line); an unpaired one goes out as before */
    uint32_t *lut = NULL; const int lutn = 1024 - r3df_lcd.lutless;   /* W1.3 (g2d_lcd.c) */
    if (packed && has_3d) {
        lut = packed + LUT565;
        g2d_touch_lines(lut, lutn * 4 / 32);
        for (int i = 0; i < lutn; i++) lut[i] = g2d_rgb6_to_565(packed[R3DF_PALETTE_OFFSET + i]);
    }
    int pend_y0 = -1;
    const uint32_t *pend_rows[4] = { 0, 0, 0, 0 };
    for (int y0 = y_from; y0 < y_end;) {
        int rem = y_end - y0;
        int h;
        if (win) {
            if (out->turn_at && (y0 & 1)) h = 1;
            else if (rem == 1) h = 1;
            else {
                h = rem > G2D_STRIP_MAX ? G2D_STRIP_MAX : rem;
                if (out->turn_at && (h & 1) && h > 1) h &= ~1;
            }
        } else if (has_align && y0 == y_from && ((unsigned) (y0 + align_phase) & 3u) != 0) {
            int to4 = 4 - (int) ((unsigned) (y0 + align_phase) & 3u);
            h = to4 < rem ? to4 : rem;
        } else {
            h = rem > G2D_STRIP_MAX ? G2D_STRIP_MAX : rem;
        }

        /* Pure direct-3D strip fast path (Twinleaf / MKDS pure-3D bands) */
        if (k3 < 32) {
            int all_d3 = 1;
            const uint32_t *d3_rows[G2D_STRIP_MAX];
            uint32_t again_hits = 0;
            for (int r = 0; r < h; r++) {
                int y = y0 + r;
                /* With tokens, only coverage can decide a direct strip. Never
                 * scan packed pixels as RGBA or call get3d (it expands in place). */
                if (packed && (!e->d3cov || !e->d3cov[y])) { all_d3 = 0; break; }
                const uint32_t *d3 = packed ? packed + 128 * y : e->get3d(e->ctx, y);
                d3_rows[r] = d3;
                if (out->d3_was && ((out->d3_was[y >> 5] >> (y & 31)) & 1)) {
                    if (g2d_f_d3_is_full(e, y, d3, tg2, 0)) {
                        again_hits++;
                        continue;
                    }
                    all_d3 = 0;
                    break;
                }
                if (has_obj && (f->line_objflags[y] & 0xF)) { all_d3 = 0; break; }
                if (win) {
                    if (has_ow && has_obj && ((f->win_lines[y >> 5] >> (y & 31)) & 1)) { all_d3 = 0; break; }
                    g2d_f_segs sg;
                    uint32_t wor, wand;
                    uint8_t vf = out->due_win ? out->due_win[y] : (uint8_t) (e->winvflag[0] | (e->winvflag[1] << 1));
                    g2d_f_win_segs(e, vf, &sg, &wor, &wand);
                    if (!(wand & 1)) { all_d3 = 0; break; }
                    if (bg_above_3d) {
                        int ok = 1;
                        for (uint32_t remb = bg_above_3d; remb; remb &= remb - 1) {
                            int k = __builtin_ctz(remb) & 7;
                            if (!((wor >> bgs[k].bg) & 1)) continue;
                            if (bgs[k].kind != FK_TEXT || !g2d_text_line_empty(e, bgs[k].bg, y)) { ok = 0; break; }
                        }
                        if (!ok) { all_d3 = 0; break; }
                    }
                } else if (bg_above_3d) {
                    if (!above_3d_all_text) { all_d3 = 0; break; }
                    int ok = 1;
                    for (uint32_t remb = bg_above_3d; remb; remb &= remb - 1) {
                        int k = __builtin_ctz(remb) & 7;
                        if (!g2d_text_line_empty(e, bgs[k].bg, y)) { ok = 0; break; }
                    }
                    if (!ok) { all_d3 = 0; break; }
                }
                if (!g2d_f_d3_is_full(e, y, d3, tg2, 1)) { all_d3 = 0; break; }
            }
            if (all_d3) {
                if (out->d3_now)
                    for (int r = 0; r < h; r++)
                        out->d3_now[(y0 + r) >> 5] |= 1u << ((y0 + r) & 31);
                if (out->d3_again_cnt && again_hits) *out->d3_again_cnt += again_hits;
                if (g2d_turn8_on && out->turn_at && h == 4 && !(y0 & 1) &&
                    (packed || (d3_rows[1] == d3_rows[0] + 256 && d3_rows[2] == d3_rows[0] + 512 &&
                                d3_rows[3] == d3_rows[0] + 768))) {
                    if (pend_y0 >= 0 && pend_y0 + 4 == y0 && (packed || d3_rows[0] == pend_rows[0] + 1024)) {
                        uint32_t *dst = (uint32_t *) (void *) (out->turn_at - (pend_y0 + 7));
                        if (packed) g2d_lcd_turn8(out, pend_rows[0], dst, lut);
                        else g2d_turn8(pend_rows[0], dst, out->turn_pitch_bytes);
                        g2d_turn8_calls++;
                        pend_y0 = -1;
                    } else {
                        if (pend_y0 >= 0) G2D_EMIT(out, e, pend_y0, 4, pend_rows, lut);
                        pend_y0 = y0;
                        for (int r = 0; r < 4; r++) pend_rows[r] = d3_rows[r];
                    }
                } else
                    G2D_EMIT(out, e, y0, h, d3_rows, lut);
                y0 += h;
                continue;
            }
        }

        /* Pre-allocate the 2 KB strip buffer into the ARM926 no-write-allocate D-cache once per batch
         * (before the first non-direct3D strip), so strip writes hit write-back D-cache and g2d_turn2_565
         * reads hit instead of missing 320K cycles/frame! */
        if (!strip_touched) {
            g2d_touch_lines(g2d_strip, G2D_STRIP_MAX * (G2D_STRIP_STRIDE * 2 / 32));
            strip_touched = 1;
        }

        if (!win) {
            uint32_t pm = bg_pm;
            uint8_t obj_or = 0;
            if (has_obj) {
                for (int r = 0; r < h; r++) obj_or |= f->line_objflags[y0 + r];
                for (int p = 0; p < 4; p++)
                    if (obj_or & (1u << p)) pm |= 1u << ((3u - p) * 8 + 4);
            }

            int covered = 0;
            if (pm) {
                int first_key = __builtin_ctz(pm), first = first_key & 7;
                if (first < 4) {
                    const g2d_f_bg *b = &bgs[first];
                    if (b->kind == FK_TEXT && b->bpp8 && b->flat && !b->mosaic_on) {
                        g2d_f_paint_text_strip(e, b, y0, h, 1);
                        pm &= pm - 1;
                        covered = 1;
                    } else if (b->kind == FK_EXT_ID && b->flat && b->wrap && !b->skip) {
                        g2d_f_paint_ext_id_strip(e, b, y0 - y_from, h, 1);
                        pm &= pm - 1;
                        covered = 1;
                    }
                }
            }
            if (!covered) {
                for (int r = 0; r < h; r++)
                    g2d_fill((uint32_t *) &g2d_strip[r][G2D_STRIP_PAD], bd_pair, 128);
            }

            for (; pm; pm &= pm - 1) {
                int key = __builtin_ctz(pm), k = key & 7;
                if (k == 4) {
                    int p = 3 - (key >> 3);
                    uint8_t pbit = (uint8_t) (1u << p);
                    for (int r = 0; r < h; r++)
                        if (f->line_objflags[y0 + r] & pbit)
                            g2d_f_obj_paint_565(e, f, y0 + r, &g2d_strip[r][G2D_STRIP_PAD], p, 0, 0xFFFFFFFFu, 0xFFFFFFFFu);
                    continue;
                }
                const g2d_f_bg *b = &bgs[k];
                if (b->kind == FK_TEXT) {
                    g2d_f_paint_text_strip(e, b, y0, h, 0);
                } else if (b->kind == FK_EXT_ID) {
                    g2d_f_paint_ext_id_strip(e, b, y0 - y_from, h, 0);
                } else {
                    for (int r = 0; r < h; r++) {
                        int y = y0 + r;
                        const uint32_t *d3 = packed ? g2d_f_expand(packed, y) : e->get3d(e->ctx, y);
                        if (e->d3uni && e->d3uni[y] && !(d3[0] & 0xFC0000u)) continue;
                        if (over3d) g2d_bg_3d_over_565(d3, &g2d_strip[r][G2D_STRIP_PAD]);
                        else        g2d_bg_3d_copy_565(d3, &g2d_strip[r][G2D_STRIP_PAD], bd565, 0);
                    }
                }
            }

            g2d_f_emit_strip(out, e, y0, h, 0);
            y0 += h;
            continue;
        }

        /* ---- Windowed strip (1 or 2 lines at a time) ---- */
        int ph = (h >= 2) ? 2 : 1;
        const uint32_t *pair_d3[2] = { 0, 0 };
        for (int r = 0; r < ph; r++) {
            int y = y0 + r;
            const uint32_t *d3 = (k3 < 32) ? (packed ? g2d_f_expand(packed, y) : e->get3d(e->ctx, y)) : 0;

            if (k3 < 32 && out->d3_was && ((out->d3_was[y >> 5] >> (y & 31)) & 1) &&
                g2d_f_d3_is_full(e, y, d3, tg2, 0)) {
                pair_d3[r] = d3;
                if (out->d3_now) out->d3_now[y >> 5] |= 1u << (y & 31);
                if (out->d3_again_cnt) (*out->d3_again_cnt)++;
                continue;
            }

            uint8_t vf = out->due_win ? out->due_win[y] : (uint8_t) (e->winvflag[0] | (e->winvflag[1] << 1));
            int line_has_ow = has_ow && has_obj && ((f->win_lines[y >> 5] >> (y & 31)) & 1);
            g2d_f_segs sg;
            uint32_t wor, wand, wm_obj_any = 0xFFFFFFFFu, wm_obj_all = 0xFFFFFFFFu;
            if (line_has_ow) g2d_f_build_wmask(e, f, y, vf, g2d_fwmask, &wor, &wand, &wm_obj_any, &wm_obj_all);
            else             g2d_f_win_segs(e, vf, &sg, &wor, &wand);

            uint32_t pm = 0;
            for (int k = 0; k < nb; k++)
                if ((wor >> bgs[k].bg) & 1)
                    pm |= 1u << ((3u - (e->bgcnt[bgs[k].bg] & 3)) * 8 + (uint32_t) k);
            uint8_t ofl = has_obj ? (f->line_objflags[y] & 0xF) : 0;
            if (ofl && (wor & 0x10))
                for (int p = 0; p < 4; p++)
                    if (ofl & (1u << p)) pm |= 1u << ((3u - p) * 8 + 4);

            int covered = 0;
            if (k3 < 32 && (wand & 1)) {
                int d3full = g2d_f_d3_is_full(e, y, d3, tg2, (pm & ((1u << k3) - 1) & 0x0F0F0F0Fu) != 0);
                if (d3full) {
                    covered = 1;
                    pm &= ~((1u << k3) - 1);
                    uint32_t above = pm & ~(1u << k3);
                    if (above && !(above & 0x10101010u)) {
                        int all_empty = 1;
                        for (uint32_t remb = above; remb; remb &= remb - 1) {
                            int k = __builtin_ctz(remb) & 7;
                            if (bgs[k].kind != FK_TEXT || !g2d_text_line_empty(e, bgs[k].bg, y)) {
                                all_empty = 0;
                                break;
                            }
                        }
                        if (all_empty) pm = 1u << k3;
                    }
                    if (pm == (1u << k3)) {
                        pair_d3[r] = d3;
                        if (out->d3_now) out->d3_now[y >> 5] |= 1u << (y & 31);
                        continue;
                    }
                    if (!over3d) {
                        g2d_row565(d3, &g2d_strip[r][G2D_STRIP_PAD]);
                        pm &= ~(1u << k3);
                    }
                }
            }

            if (!covered && pm) {
                int fk = __builtin_ctz(pm), first = fk & 7;
                if (first < 4) {
                    const g2d_f_bg *b = &bgs[first];
                    if (b->kind == FK_3D && !over3d) {
                        if ((wand & 1)) {
                            g2d_bg_3d_copy_565(d3, &g2d_strip[r][G2D_STRIP_PAD], bd565, 1);
                            pm &= pm - 1;
                            covered = 1;
                        } else if (line_has_ow) {
                            g2d_bg_3d_win_565(d3, &g2d_strip[r][G2D_STRIP_PAD], g2d_fwmask, 1, bd565, 1);
                            pm &= pm - 1;
                            covered = 1;
                        }
                    } else if (b->kind == FK_TEXT && b->bpp8 && b->flat && ((wand >> b->bg) & 1)) {
                        g2d_f_paint_bg_line(e, b, y, y - y_from, r, d3, over3d, bd565, 1);
                        pm &= pm - 1;
                        covered = 1;
                    } else if (b->kind == FK_EXT_ID && b->flat && b->wrap && !b->skip && ((wand >> b->bg) & 1)) {
                        g2d_f_paint_bg_line(e, b, y, y - y_from, r, d3, over3d, bd565, 1);
                        pm &= pm - 1;
                        covered = 1;
                    }
                }
            }
            if (!covered) g2d_fill((uint32_t *) &g2d_strip[r][G2D_STRIP_PAD], bd_pair, 128);

            for (; pm; pm &= pm - 1) {
                int key = __builtin_ctz(pm), k = key & 7;
                if (k == 4) {
                    int p = 3 - (key >> 3);
                    if ((wand & 0x10) || line_has_ow) {
                        g2d_f_obj_paint_565(e, f, y, &g2d_strip[r][G2D_STRIP_PAD], p,
                                            (wand & 0x10) ? 0 : g2d_fwmask, wm_obj_any, wm_obj_all);
                    } else {
                        g2d_f_seg_copy16(g2d_tmp565, &g2d_strip[r][G2D_STRIP_PAD], &sg, 0x10);
                        g2d_f_obj_paint_565(e, f, y, &g2d_strip[r][G2D_STRIP_PAD], p, 0, 0xFFFFFFFFu, 0xFFFFFFFFu);
                        g2d_f_seg_copy16(&g2d_strip[r][G2D_STRIP_PAD], g2d_tmp565, &sg, 0x10);
                    }
                    continue;
                }
                const g2d_f_bg *b = &bgs[k];
                if (b->kind == FK_3D && e->d3uni && e->d3uni[y] && !(d3[0] & 0xFC0000u)) continue;
                if ((wand >> b->bg) & 1) {
                    g2d_f_paint_bg_line(e, b, y, y - y_from, r, d3, over3d, bd565, 0);
                } else if (!line_has_ow) {
                    uint32_t bit = 1u << b->bg;
                    g2d_f_seg_copy16(g2d_tmp565, &g2d_strip[r][G2D_STRIP_PAD], &sg, bit);
                    g2d_f_paint_bg_line(e, b, y, y - y_from, r, d3, over3d, bd565, 0);
                    g2d_f_seg_copy16(&g2d_strip[r][G2D_STRIP_PAD], g2d_tmp565, &sg, bit);
                } else {
                    g2d_f_paint_bg_masked(e, b, y, y - y_from, r, d3, over3d, bd565, 0);
                }
            }
        }

        if (ph == 2)
            g2d_f_emit_pair(out, y0, pair_d3[0], &g2d_strip[0][G2D_STRIP_PAD], pair_d3[1], &g2d_strip[1][G2D_STRIP_PAD]);
        else
            g2d_f_emit_single(out, e, y0, pair_d3[0], &g2d_strip[0][G2D_STRIP_PAD]);
        y0 += ph;
    }
    if (pend_y0 >= 0) G2D_EMIT(out, e, pend_y0, 4, pend_rows, lut);

    for (int k = 0; k < nb; k++) {
        if (bgs[k].kind == FK_EXT_ID) {
            int ai = bgs[k].bg - 2;
            e->ix[ai] += n * (int) e->pb[ai];
            e->iy[ai] += n * (int) e->pd[ai];
        }
    }
    e->fbflag24 = 0;
    return 1;
}

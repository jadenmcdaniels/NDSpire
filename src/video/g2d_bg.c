/* g2d BG kernels (C). Each one reproduces the NooDS function named beside it pixel for pixel
 * (src/noods/core/gpu/gpu_2d.cpp), drawing whole tile rows from the RGB6 palette shadows instead of calling
 * drawBgPixel per pixel. */
#include "g2d_int.h"

/* ---- 3D layer (drawText(0) with DISPCNT bit 3, gpu_2d.cpp:487-497) ---- */
uint32_t g2d_bg_3d_c(const uint32_t *src, uint32_t *dst)
{
    uint32_t tr = 0;
    for (int x = 0; x < 256; x++) {
        uint32_t v = src[x];
        if (v & 0xFC0000u) {
            dst[x] = v;
            tr |= ((v + 0x40000u) & 0xFC0000u) >= 0x80000u;   /* alpha + 1 in 2..63: 0 < alpha < 63 */
        }
    }
    return tr;
}

/* the same without the flag: lines whose BLDCNT has no second target */
void g2d_bg_3d_copy_c(const uint32_t *src, uint32_t *dst)
{
    for (int x = 0; x < 256; x++)
        if (src[x] & 0xFC0000u) dst[x] = src[x];
}

uint32_t g2d_3d_full_c(const uint32_t *src, uint32_t all63)
{
    for (int x = 0; x < 256; x++) {
        uint32_t a = src[x] & 0xFC0000u;
        if (all63 ? a != 0xFC0000u : a == 0) return 0;
    }
    return 1;
}

/* The 3D layer painted over the layers under it with NooDS's special 3D blend (gpu_2d.cpp:292-305) where
 * 0 < alpha < 63: exact when every layer that can be under BG0 is a BLDCNT second target, which the driver
 * checks (then what is in dst is NooDS's second layer wherever the 3D pixel ends up on top). */
void g2d_bg_3d_over_c(const uint32_t *src, uint32_t *dst)
{
    for (int x = 0; x < 256; x++) {
        uint32_t v = src[x];
        if (!(v & 0xFC0000u)) continue;
        uint32_t eva = ((v >> 18) & 0x3F) + 1;
        if (eva == 64) { dst[x] = v; continue; }
        uint32_t b = dst[x], evb = 64 - eva;
        uint32_t r = (((v >> 0) & 0x3F) * eva + ((b >> 0) & 0x3F) * evb) >> 6;
        uint32_t g = (((v >> 6) & 0x3F) * eva + ((b >> 6) & 0x3F) * evb) >> 6;
        uint32_t bl = (((v >> 12) & 0x3F) * eva + ((b >> 12) & 0x3F) * evb) >> 6;
        dst[x] = (bl << 12) | (g << 6) | r;
    }
}

/* ---- text BG (Gpu2D::drawText<0>, gpu_2d.cpp:485-572) ---------------------------------------------------- */

#define PX(c, pos) do { uint32_t c_ = (c); if (c_) d[pos] = pal[c_]; } while (0)

/* one 4bpp tile row at d (8 pixels, all on screen) */
static inline void g2d_row4(uint32_t *d, uint32_t w, const uint32_t *pal, int hflip)
{
    if (!hflip) {
        PX(w & 15, 0); PX((w >> 4) & 15, 1); PX((w >> 8) & 15, 2); PX((w >> 12) & 15, 3);
        PX((w >> 16) & 15, 4); PX((w >> 20) & 15, 5); PX((w >> 24) & 15, 6); PX(w >> 28, 7);
    } else {
        PX(w & 15, 7); PX((w >> 4) & 15, 6); PX((w >> 8) & 15, 5); PX((w >> 12) & 15, 4);
        PX((w >> 16) & 15, 3); PX((w >> 20) & 15, 2); PX((w >> 24) & 15, 1); PX(w >> 28, 0);
    }
}

static inline void g2d_row8(uint32_t *d, uint32_t w0, uint32_t w1, const uint32_t *pal, int hflip)
{
    if (!hflip) {
        PX(w0 & 255, 0); PX((w0 >> 8) & 255, 1); PX((w0 >> 16) & 255, 2); PX(w0 >> 24, 3);
        PX(w1 & 255, 4); PX((w1 >> 8) & 255, 5); PX((w1 >> 16) & 255, 6); PX(w1 >> 24, 7);
    } else {
        PX(w0 & 255, 7); PX((w0 >> 8) & 255, 6); PX((w0 >> 16) & 255, 5); PX(w0 >> 24, 4);
        PX(w1 & 255, 3); PX((w1 >> 8) & 255, 2); PX((w1 >> 16) & 255, 1); PX(w1 >> 24, 0);
    }
}

/* the C references of the ARM tile-row runs (g2d_int.h g2d_runctx) */
void g2d_run4_c(uint32_t *d, const uint16_t *map, int n, const g2d_runctx *c)
{
    for (; n > 0; n--, d += 8) {
        uint32_t t = *map++;
        uint32_t a = ((t & 0x3FF) << 5) + ((t & 0x800) ? c->bflip : c->brow);
        uint32_t w = *(const uint32_t *) (c->pg[a >> 12] + (a & 0xFFF));
        if (!w) continue;
        g2d_row4(d, w, (const uint32_t *) ((const uint8_t *) c->pal + ((t >> 6) & c->palmask)), t & 0x400);
    }
}

void g2d_run4f_c(uint32_t *d, const uint16_t *map, int n, const g2d_runctx *c)
{
    for (; n > 0; n--, d += 8) {
        uint32_t t = *map++;
        uint32_t w = *(const uint32_t *) (((t & 0x800) ? c->bflip : c->brow) + ((t & 0x3FF) << 5));
        if (!w) continue;
        g2d_row4(d, w, (const uint32_t *) ((const uint8_t *) c->pal + ((t >> 6) & c->palmask)), t & 0x400);
    }
}

void g2d_run8f_c(uint32_t *d, const uint16_t *map, int n, const g2d_runctx *c)
{
    for (; n > 0; n--, d += 8) {
        uint32_t t = *map++;
        const uint32_t *p = (const uint32_t *) (((t & 0x800) ? c->bflip : c->brow) + ((t & 0x3FF) << 6));
        uint32_t w0 = p[0], w1 = p[1];
        if (!(w0 | w1)) continue;
        g2d_row8(d, w0, w1, (const uint32_t *) ((const uint8_t *) c->pal + ((t >> 2) & c->palmask)), t & 0x400);
    }
}

void g2d_run8basef_c(uint32_t *d, const uint16_t *map, int n, const g2d_runctx *c)
{
    g2d_fill_c(d, c->pal[0], n * 8);
    g2d_run8f_c(d, map, n, c);
}

int g2d_run_setup(const g2d_engine *e, g2d_runctx *c, uint32_t base, uint32_t fy, uint32_t bpr, uint32_t bpt)
{
    uint32_t p0 = (base >> 12) & 0xFF, p1 = ((base + 1024 * bpt - 1) >> 12) & 0xFF;
    c->pg = e->bgpg;
    c->brow = base + fy * bpr;
    c->bflip = base + (7 - fy) * bpr;
    if (p1 >= p0 && e->bgrun[p0] >= p1 - p0 + 1) {   /* no wrap at 1 MB, all pages contiguous */
        c->brow = (uintptr_t) (e->bgpg[p0] + (c->brow - (base & ~0xFFFu)));
        c->bflip = (uintptr_t) (e->bgpg[p0] + (c->bflip - (base & ~0xFFFu)));
        return 1;
    }
    return 0;
}

void g2d_run8_c(uint32_t *d, const uint16_t *map, int n, const g2d_runctx *c)
{
    for (; n > 0; n--, d += 8) {
        uint32_t t = *map++;
        uint32_t a = ((t & 0x3FF) << 6) + ((t & 0x800) ? c->bflip : c->brow);
        const uint32_t *p = (const uint32_t *) (c->pg[a >> 12] + (a & 0xFFF));
        uint32_t w0 = p[0], w1 = p[1];
        if (!(w0 | w1)) continue;
        g2d_row8(d, w0, w1, (const uint32_t *) ((const uint8_t *) c->pal + ((t >> 2) & c->palmask)), t & 0x400);
    }
}

void g2d_bg_text(g2d_engine *e, int bg, int line, uint32_t *dst, int with_backdrop)
{
    uint32_t cnt = e->bgcnt[bg], dc = e->dispcnt;
    uint32_t tileBase = ((dc >> 11) & 0x70000) + ((cnt << 3) & 0x0F800);
    uint32_t indexBase = ((dc >> 8) & 0x70000) + ((cnt << 12) & 0x3C000);
    int ly = (cnt & G2D_BIT(6)) ? line - line % (((e->mosaic >> 4) & 0xF) + 1) : line;
    uint32_t yoff = (uint32_t) (ly + e->vofs[bg]) & 0x1FF;
    tileBase += (yoff & 0xF8) << 3;
    if (yoff >= 256 && (cnt & G2D_BIT(15)))
        tileBase += (cnt & G2D_BIT(14)) ? 0x1000 : 0x800;
    uint32_t hofs = e->hofs[bg];
    int s = hofs & 7, ntiles = s ? 33 : 32;
    uint32_t wide = (cnt & G2D_BIT(14)) ? 0x800 : 0;
    uint32_t fy = yoff & 7;

    int bpp8 = (cnt & G2D_BIT(7)) != 0;
    g2d_runctx rc;
    rc.pg = e->bgpg;
    void (*run)(uint32_t *, const uint16_t *, int, const g2d_runctx *);
    if (bpp8) {   /* an unmapped extended slot falls back to the standard palette */
        const uint32_t *ext = NULL;
        int slot = bg + ((bg < 2 && (cnt & G2D_BIT(13))) ? 2 : 0);
        if (dc & G2D_BIT(30)) ext = g2d_extsh(e, slot);
        int flat = g2d_run_setup(e, &rc, indexBase, fy, 8, 64);
        rc.pal = ext ? ext : e->palsh;
        rc.palmask = ext ? 0x3C00 : 0;
        if (flat && with_backdrop) {
            /* Ordinary painters skip index zero. All sixteen banks agree on it for the backmost painter. */
            if (ext && ext[0] != e->palsh[0])
                for (int bank = 0; bank < 16; bank++) e->extsh[slot][bank * 256] = e->palsh[0];
            run = g2d_run8basef;
        } else {
            run = flat ? g2d_run8f : g2d_run8;
        }
    } else {
        int flat = g2d_run_setup(e, &rc, indexBase, fy, 4, 32);
        rc.pal = e->palsh;
        rc.palmask = 0x3C0;
        run = flat ? g2d_run4f : g2d_run4;
    }
    if (with_backdrop && run != g2d_run8basef) g2d_fill(dst, e->palsh[0], 256);
    /* tiles 1..31 (all of 0..31 when s = 0) are whole on screen: runs of consecutive map entries; the partly
     * visible tiles 0 and 32 (s > 0) are clipped per pixel */
    for (int t = 0; t < ntiles;) {
        uint32_t xoff = (t * 8 + hofs) & 0x1FF;
        uint32_t ta = tileBase + ((xoff & 0xF8) >> 2) + (xoff >= 256 ? wide : 0);
        if (s && (t == 0 || t == 32)) {   /* the run kernel into 8 scratch words, then the visible part */
            uint32_t tmp[8];
            tmp[0] = tmp[1] = tmp[2] = tmp[3] = tmp[4] = tmp[5] = tmp[6] = tmp[7] = G2D_CLEAR;
            const uint16_t *map = (const uint16_t *) (G2D_BGP(e, ta) + (ta & 0xFFE));
            run(tmp, map, 1, &rc);
            int k0 = t ? 0 : s, k1 = t ? s : 8;
            for (int k = k0; k < k1; k++)
                if (!(tmp[k] & G2D_CLEAR)) dst[t * 8 + k - s] = tmp[k];
            t++;
            continue;
        }
        int col = (xoff >> 3) & 31, cntt = 32 - col, lim = 32 - t;
        if (cntt > lim) cntt = lim;
        const uint16_t *map = (const uint16_t *) (G2D_BGP(e, ta) + (ta & 0xFFE));
        run(dst + t * 8 - s, map, cntt, &rc);
        t += cntt;
    }
}

int g2d_text_line_empty(const g2d_engine *e, int bg, int line)
{
    uint32_t cnt = e->bgcnt[bg], dc = e->dispcnt;
    uint32_t tileBase = ((dc >> 11) & 0x70000) + ((cnt << 3) & 0x0F800);
    uint32_t indexBase = ((dc >> 8) & 0x70000) + ((cnt << 12) & 0x3C000);
    int ly = (cnt & G2D_BIT(6)) ? line - line % (((e->mosaic >> 4) & 0xF) + 1) : line;
    uint32_t yoff = (uint32_t) (ly + e->vofs[bg]) & 0x1FF;
    tileBase += (yoff & 0xF8) << 3;
    if (yoff >= 256 && (cnt & G2D_BIT(15)))
        tileBase += (cnt & G2D_BIT(14)) ? 0x1000 : 0x800;
    uint32_t hofs = e->hofs[bg];
    int s = hofs & 7, ntiles = s ? 33 : 32;
    uint32_t wide = (cnt & G2D_BIT(14)) ? 0x800 : 0;
    uint32_t fy = yoff & 7;
    int bpp8 = (cnt & G2D_BIT(7)) != 0;
    g2d_runctx rc;
    int flat = bpp8 ? g2d_run_setup(e, &rc, indexBase, fy, 8, 64)
                    : g2d_run_setup(e, &rc, indexBase, fy, 4, 32);

    /* Fast path: screen-aligned map row (32 consecutive tiles in one 64-byte row, 4-byte aligned).
     * OR all 16 map words; when every tile index is 0, only tile 0's row needs checking (~25 insns). */
    if (!s && (hofs & 0xFF) == 0) {
        uint32_t xoff = hofs & 0x1FF;
        uint32_t ta = tileBase + (xoff >= 256 ? wide : 0);
        const uint16_t *map = (const uint16_t *) (G2D_BGP(e, ta) + (ta & 0xFFE));
        if (((uintptr_t) map & 3) == 0) {
            const uint32_t *m32 = (const uint32_t *) map;
            uint32_t acc = 0;
            for (int i = 0; i < 16; i++) acc |= m32[i];
            if ((acc & 0x03FF03FFu) == 0) {
                const uint32_t *p = flat ? (const uint32_t *) rc.brow
                                         : (const uint32_t *) (rc.pg[rc.brow >> 12] + (rc.brow & 0xFFF));
                uint32_t nz = bpp8 ? (p[0] | p[1]) : *p;
                if (!nz && (acc & 0x08000800u)) {
                    const uint32_t *pf = flat ? (const uint32_t *) rc.bflip
                                              : (const uint32_t *) (rc.pg[rc.bflip >> 12] + (rc.bflip & 0xFFF));
                    nz = bpp8 ? (pf[0] | pf[1]) : *pf;
                }
                return nz == 0;
            }
        }
    }

    for (int t = 0; t < ntiles;) {
        uint32_t xoff = (t * 8 + hofs) & 0x1FF;
        uint32_t ta = tileBase + ((xoff & 0xF8) >> 2) + (xoff >= 256 ? wide : 0);
        const uint16_t *map = (const uint16_t *) (G2D_BGP(e, ta) + (ta & 0xFFE));
        if (s && (t == 0 || t == 32)) {
            uint32_t tile = map[0];
            uint32_t tidx = tile & 0x3FF;
            int k0 = t ? 0 : s, k1 = t ? s : 8;
            int hf = (tile & 0x400) != 0;
            if (bpp8) {
                uintptr_t a = ((tile & 0x800) ? rc.bflip : rc.brow) + ((uintptr_t) tidx << 6);
                const uint32_t *p = flat ? (const uint32_t *) a
                                         : (const uint32_t *) (rc.pg[a >> 12] + (a & 0xFFF));
                uint32_t w0 = p[0], w1 = p[1];
                if (w0 | w1) {
                    for (int k = k0; k < k1; k++) {
                        int tc = hf ? 7 - k : k;
                        uint32_t c = (tc < 4 ? w0 >> (8 * tc) : w1 >> (8 * (tc - 4))) & 255;
                        if (c) return 0;
                    }
                }
            } else {
                uintptr_t a = ((tile & 0x800) ? rc.bflip : rc.brow) + ((uintptr_t) tidx << 5);
                const uint32_t *p = flat ? (const uint32_t *) a
                                         : (const uint32_t *) (rc.pg[a >> 12] + (a & 0xFFF));
                uint32_t w = *p;
                if (w) {
                    for (int k = k0; k < k1; k++) {
                        int tc = hf ? 7 - k : k;
                        if ((w >> (tc * 4)) & 0xF) return 0;
                    }
                }
            }
            t++;
            continue;
        }
        int col = (xoff >> 3) & 31, cntt = 32 - col, lim = 32 - t;
        if (cntt > lim) cntt = lim;
        if (bpp8) {
            for (int j = 0; j < cntt; j++) {
                uint32_t tile = map[j];
                uintptr_t a = ((tile & 0x800) ? rc.bflip : rc.brow) + ((uintptr_t) (tile & 0x3FF) << 6);
                const uint32_t *p = flat ? (const uint32_t *) a
                                         : (const uint32_t *) (rc.pg[a >> 12] + (a & 0xFFF));
                if (p[0] | p[1]) return 0;
            }
        } else {
            for (int j = 0; j < cntt; j++) {
                uint32_t tile = map[j];
                uintptr_t a = ((tile & 0x800) ? rc.bflip : rc.brow) + ((uintptr_t) (tile & 0x3FF) << 5);
                const uint32_t *p = flat ? (const uint32_t *) a
                                         : (const uint32_t *) (rc.pg[a >> 12] + (a & 0xFFF));
                if (*p) return 0;
            }
        }
        t += cntt;
    }
    return 1;
}

/* ---- affine walks ------------------------------------------------------------------------------------------
 * NooDS: rotscaleX = internalX - PA; per pixel rotscaleX += PA, x = rotscaleX >> 8 (the same for Y with PC).
 * Identity (PA = 0x100, PC = 0): x = (ix >> 8) + i, y = iy >> 8 for the whole line. */

/* the visible i range [*i0, *i1) of an identity walk without wraparound over [0, size) starting at x0 */
static inline void g2d_span(int x0, int size, int *i0, int *i1)
{
    int a = x0 < 0 ? -x0 : 0, b = size - x0;
    if (b > 256) b = 256;
    *i0 = a;
    *i1 = b;
}

/* For a general affine walk without wraparound: the i range [*i0, *i1) where 0 <= (r0 + (i+1)*d) >> 8 < size,
 * an interval because the coordinate is monotonic in i. Found by stepping in from both ends (exact; the
 * coordinates stay far inside 32 bits: |r0| < 2^28, |i * d| <= 2^23). */
static void g2d_aff_range(int r0, int d, int size, int *i0, int *i1)
{
    int lo = 0, hi = 256, lim = size << 8;
    while (lo < hi) { int v = r0 + (lo + 1) * d; if (v >= 0 && v < lim) break; lo++; }
    while (hi > lo) { int v = r0 + hi * d; if (v >= 0 && v < lim) break; hi--; }
    *i0 = lo;
    *i1 = hi;
}

/* ---- affine BG, 8-bit map (Gpu2D::drawAffine<0>, gpu_2d.cpp:574-617) ---- */
void g2d_bg_affine(g2d_engine *e, int bg, uint32_t *dst)
{
    uint32_t cnt = e->bgcnt[bg], dc = e->dispcnt;
    uint32_t tileBase = ((cnt << 3) & 0x0F800) + ((dc >> 11) & 0x70000);
    uint32_t indexBase = ((cnt << 12) & 0x3C000) + ((dc >> 8) & 0x70000);
    int pa = e->pa[bg - 2], pc = e->pc[bg - 2];
    int rx = e->ix[bg - 2] - pa, ry = e->iy[bg - 2] - pc;
    int size = 128 << ((cnt & 0xC000) >> 14);
    int wrap = cnt & G2D_BIT(13);
    const uint32_t *pal = e->palsh;
    for (int i = 0; i < 256; i++) {
        int x = (rx += pa) >> 8;
        int y = (ry += pc) >> 8;
        if (wrap) { x &= size - 1; y &= size - 1; }
        else if (x < 0 || x >= size || y < 0 || y >= size) continue;
        uint32_t tile = G2D_BG8(e, tileBase + (uint32_t) ((y >> 3) * (size >> 3) + (x >> 3)));
        uint32_t index = G2D_BG8(e, indexBase + tile * 64 + (y & 7) * 8 + (x & 7));
        if (index) dst[i] = pal[index];
    }
}

/* ---- extended BG (Gpu2D::drawExtended, gpu_2d.cpp:619-732) ---- */

static inline uint32_t g2d_byte8(uint32_t w0, uint32_t w1, int tc)
{
    return (tc < 4 ? w0 >> (8 * tc) : w1 >> (8 * (tc - 4))) & 255;
}

/* identity walk over an extended-tile BG (16-bit map entries, 8 bpp tiles): whole tile rows where aligned */
static void g2d_ext_tile_id(g2d_engine *e, uint32_t *dst, uint32_t tileBase, uint32_t indexBase, int size,
                            int wrap, int x0, int y, const uint32_t *ext)
{
    int i0 = 0, i1 = 256, mask = size - 1;
    if (wrap) y &= mask;
    else {
        if (y < 0 || y >= size) return;
        g2d_span(x0, size, &i0, &i1);
    }
    uint32_t mrow = tileBase + (uint32_t) ((y >> 3) * (size >> 3)) * 2;
    uint32_t fy = y & 7;
    g2d_runctx rc;
    int flat = g2d_run_setup(e, &rc, indexBase, fy, 8, 64);
    uint32_t vrow = indexBase + fy * 8, vflip = indexBase + (7 - fy) * 8;
    rc.pal = ext ? ext : e->palsh;
    rc.palmask = ext ? 0x3C00 : 0;
    for (int i = i0; i < i1;) {
        int x = (x0 + i) & mask;     /* already in range when !wrap */
        int sub = x & 7;
        if (sub == 0 && i1 - i >= 8) {   /* whole tiles up to the end of the map row (or of the span) */
            int nt = (i1 - i) >> 3, left = (size - x) >> 3;
            if (nt > left) nt = left;
            uint32_t ma = mrow + (uint32_t) (x >> 3) * 2;
            (flat ? g2d_run8f : g2d_run8)(dst + i, (const uint16_t *) (G2D_BGP(e, ma) + (ma & 0xFFE)), nt, &rc);
            i += nt * 8;
            continue;
        }
        int n = 8 - sub;
        if (n > i1 - i) n = i1 - i;
        uint32_t tile = G2D_BG16(e, mrow + (uint32_t) (x >> 3) * 2);
        uint32_t ia = (tile & 0x3FF) * 64 + ((tile & G2D_BIT(11)) ? vflip : vrow);
        uint32_t w0 = G2D_BG32(e, ia), w1 = G2D_BG32(e, ia + 4);
        if (w0 | w1) {   /* a partly visible tile, per pixel (cheaper than the run kernel for these few pixels) */
            const uint32_t *pal = ext ? ext + (tile >> 12) * 256 : e->palsh;
            int hf = (tile & G2D_BIT(10)) != 0;
            for (int k = 0; k < n; k++) {
                int tc = sub + k;
                uint32_t c = g2d_byte8(w0, w1, hf ? 7 - tc : tc);
                if (c) dst[i + k] = pal[c];
            }
        }
        i += n;
    }
}

/* general affine walk over an extended-tile BG: the visible span first (no per-pixel bounds tests), the
 * decoded tile row is reused while consecutive pixels stay in it */
static void g2d_ext_tile_aff(g2d_engine *e, uint32_t *dst, uint32_t tileBase, uint32_t indexBase, int size,
                             int wrap, int rx, int ry, int pa, int pc, const uint32_t *ext)
{
    int i0 = 0, i1 = 256, mask = size - 1, sh = 0;
    while ((8 << sh) < size) sh++;   /* size / 8 = 1 << sh */
    if (!wrap) {
        int a0, a1, b0, b1;
        g2d_aff_range(rx, pa, size, &a0, &a1);
        g2d_aff_range(ry, pc, size, &b0, &b1);
        i0 = a0 > b0 ? a0 : b0;
        i1 = a1 < b1 ? a1 : b1;
        mask = -1;
    }
    rx += pa * i0;
    ry += pc * i0;
    uint32_t last = 0xFFFFFFFFu, w0 = 0, w1 = 0, tile = 0;
    const uint32_t *pal = 0;
    for (int i = i0; i < i1; i++) {
        rx += pa;
        ry += pc;
        int x = (rx >> 8) & mask, y = (ry >> 8) & mask;
        uint32_t ta = tileBase + (uint32_t) (((y >> 3) << sh) + (x >> 3)) * 2;
        uint32_t key = ta | ((uint32_t) (y & 7) << 24);
        if (key != last) {
            last = key;
            tile = G2D_BG16(e, ta);
            uint32_t ia = indexBase + (tile & 0x3FF) * 64 + (((tile & G2D_BIT(11)) ? 7 - y : y) & 7) * 8;
            w0 = G2D_BG32(e, ia);
            w1 = G2D_BG32(e, ia + 4);
            pal = ext ? ext + (tile >> 12) * 256 : e->palsh;
        }
        int tc = ((tile & G2D_BIT(10)) ? 7 - x : x) & 7;
        uint32_t c = g2d_byte8(w0, w1, tc);
        if (c) dst[i] = pal[c];
    }
}

/* PA = 0 (x constant along the line: 90/270 degree rotations, MKDS's map): one map column, the tile's texel
 * column gathered once per tile and indexed by y & 7 */
static void g2d_ext_tile_col(g2d_engine *e, uint32_t *dst, uint32_t tileBase, uint32_t indexBase, int size,
                             int wrap, int rx, int ry, int pc, const uint32_t *ext)
{
    int i0 = 0, i1 = 256, mask = size - 1, sh = 0;
    while ((8 << sh) < size) sh++;
    int x = rx >> 8;                 /* rx + PA * k = rx for every pixel */
    if (wrap) x &= mask;
    else {
        if (x < 0 || x >= size) return;
        g2d_aff_range(ry - pc, pc, size, &i0, &i1);   /* ry is the first pixel's: the range wants r0 + (i+1) d */
        mask = -1;
    }
    ry += pc * (i0 - 1);
    uint32_t col = (uint32_t) (x >> 3) * 2, tc = x & 7, last = 0xFFFFFFFFu;
    uint8_t c8[8];
    const uint32_t *pal = e->palsh;
    for (int i = i0; i < i1; i++) {
        ry += pc;
        int y = (ry >> 8) & mask;
        uint32_t ty = (uint32_t) y >> 3;
        if (ty != last) {
            last = ty;
            uint32_t tile = G2D_BG16(e, tileBase + ((ty << sh) << 1) + col);
            uint32_t ia = indexBase + (tile & 0x3FF) * 64 + ((tile & G2D_BIT(10)) ? 7 - tc : tc);
            for (int r = 0; r < 8; r++) c8[r] = G2D_BG8(e, ia + (uint32_t) (((tile & G2D_BIT(11)) ? 7 - r : r) * 8));
            pal = ext ? ext + (tile >> 12) * 256 : e->palsh;
        }
        uint32_t c = c8[y & 7];
        if (c) dst[i] = pal[c];
    }
}

/* PC = 0 (y constant: horizontal scaling): one map row and tile row, the row decoded once per tile */
static void g2d_ext_tile_row(g2d_engine *e, uint32_t *dst, uint32_t tileBase, uint32_t indexBase, int size,
                             int wrap, int rx, int ry, int pa, const uint32_t *ext)
{
    int i0 = 0, i1 = 256, mask = size - 1, sh = 0;
    while ((8 << sh) < size) sh++;
    int y = ry >> 8;
    if (wrap) y &= mask;
    else {
        if (y < 0 || y >= size) return;
        g2d_aff_range(rx - pa, pa, size, &i0, &i1);
        mask = -1;
    }
    rx += pa * (i0 - 1);
    uint32_t mrow = tileBase + ((((uint32_t) y >> 3) << sh) << 1), fy = y & 7, last = 0xFFFFFFFFu, hx = 0;
    uint8_t c8[8];
    const uint32_t *pal = e->palsh;
    for (int i = i0; i < i1; i++) {
        rx += pa;
        int x = (rx >> 8) & mask;
        uint32_t tx = (uint32_t) x >> 3;
        if (tx != last) {
            last = tx;
            uint32_t tile = G2D_BG16(e, mrow + tx * 2);
            uint32_t ia = indexBase + (tile & 0x3FF) * 64 + ((tile & G2D_BIT(11)) ? 7 - fy : fy) * 8;
            uint32_t w0 = G2D_BG32(e, ia), w1 = G2D_BG32(e, ia + 4);
            for (int k = 0; k < 4; k++) { c8[k] = (uint8_t) (w0 >> (8 * k)); c8[k + 4] = (uint8_t) (w1 >> (8 * k)); }
            hx = (tile & G2D_BIT(10)) ? 7 : 0;
            pal = ext ? ext + (tile >> 12) * 256 : e->palsh;
        }
        uint32_t c = c8[(x & 7) ^ hx];
        if (c) dst[i] = pal[c];
    }
}

void g2d_bg_ext(g2d_engine *e, int bg, uint32_t *dst)
{
    uint32_t cnt = e->bgcnt[bg], dc = e->dispcnt;
    int pa = e->pa[bg - 2], pc = e->pc[bg - 2];
    int ix = e->ix[bg - 2], iy = e->iy[bg - 2];
    int rx = ix - pa, ry = iy - pc;
    int wrap = cnt & G2D_BIT(13);
    int ident = pa == 0x100 && pc == 0;

    if (cnt & G2D_BIT(7)) { /* bitmap */
        uint32_t dataBase = (cnt << 6) & 0x7C000;
        static const uint16_t sizes[] = { 128, 128, 256, 256, 512, 256, 512, 512 };
        const uint16_t *sz = &sizes[(cnt >> 13) & 0x6];
        int sizeX = sz[0], sizeY = sz[1];
        const uint32_t *pal = e->palsh;
        if (ident) {
            int x0 = ix >> 8, y = iy >> 8, i0 = 0, i1 = 256, xm = sizeX - 1;
            if (wrap) y &= sizeY - 1;
            else {
                if (y < 0 || y >= sizeY) return;
                g2d_span(x0, sizeX, &i0, &i1);
            }
            uint32_t row = (uint32_t) (y * sizeX);
            if (cnt & G2D_BIT(2)) {
                for (int i = i0; i < i1; i++) {
                    uint32_t p = G2D_BG16(e, dataBase + (row + (uint32_t) ((x0 + i) & xm)) * 2);
                    if (p & 0x8000u) dst[i] = g2d_rgb6(p);
                }
            } else {
                for (int i = i0; i < i1; i++) {
                    uint32_t index = G2D_BG8(e, dataBase + row + (uint32_t) ((x0 + i) & xm));
                    if (index) dst[i] = pal[index];
                }
            }
            return;
        }
        if (cnt & G2D_BIT(2)) { /* direct colour */
            for (int i = 0; i < 256; i++) {
                int x = (rx += pa) >> 8;
                int y = (ry += pc) >> 8;
                if (wrap) { x &= sizeX - 1; y &= sizeY - 1; }
                else if (x < 0 || x >= sizeX || y < 0 || y >= sizeY) continue;
                uint32_t p = G2D_BG16(e, dataBase + (uint32_t) (y * sizeX + x) * 2);
                if (p & 0x8000u) dst[i] = g2d_rgb6(p);
            }
        } else {
            for (int i = 0; i < 256; i++) {
                int x = (rx += pa) >> 8;
                int y = (ry += pc) >> 8;
                if (wrap) { x &= sizeX - 1; y &= sizeY - 1; }
                else if (x < 0 || x >= sizeX || y < 0 || y >= sizeY) continue;
                uint32_t index = G2D_BG8(e, dataBase + (uint32_t) (y * sizeX + x));
                if (index) dst[i] = pal[index];
            }
        }
        return;
    }

    /* extended tile: 16-bit map entries, 8 bpp tiles, extended palettes */
    uint32_t tileBase = ((cnt << 3) & 0x0F800) + ((dc >> 11) & 0x70000);
    uint32_t indexBase = ((cnt << 12) & 0x3C000) + ((dc >> 8) & 0x70000);
    int size = 128 << ((cnt >> 14) & 0x3);
    const uint32_t *ext = NULL;
    if (dc & G2D_BIT(30)) {
        ext = g2d_extsh(e, bg);
        if (!ext) return;   /* NooDS skips every pixel (gpu_2d.cpp:713) */
    }
    if (ident) g2d_ext_tile_id(e, dst, tileBase, indexBase, size, wrap, ix >> 8, iy >> 8, ext);
    else if (pa == 0) g2d_ext_tile_col(e, dst, tileBase, indexBase, size, wrap, ix, iy, pc, ext);
    else if (pc == 0) g2d_ext_tile_row(e, dst, tileBase, indexBase, size, wrap, ix, iy, pa, ext);
    else g2d_ext_tile_aff(e, dst, tileBase, indexBase, size, wrap, rx, ry, pa, pc, ext);
}

/* ---- large bitmap BG (Gpu2D::drawLarge, gpu_2d.cpp:787-827) ---- */
void g2d_bg_large(g2d_engine *e, uint32_t *dst)
{
    uint32_t cnt = e->bgcnt[2];
    int pa = e->pa[0], pc = e->pc[0];
    int rx = e->ix[0] - pa, ry = e->iy[0] - pc;
    int sizeX = ((cnt >> 14) & 0x3) ? 1024 : 512;
    int sizeY = ((cnt >> 14) & 0x3) ? 512 : 1024;
    int wrap = cnt & G2D_BIT(13);
    int ymask = e->engine ? sizeY / 4 - 1 : -1;
    const uint32_t *pal = e->palsh;
    for (int i = 0; i < 256; i++) {
        int x = (rx += pa) >> 8;
        int y = (ry += pc) >> 8;
        if (wrap) { x &= sizeX - 1; y &= sizeY - 1; }
        else if (x < 0 || x >= sizeX || y < 0 || y >= sizeY) continue;
        y &= ymask;
        uint32_t index = G2D_BG8(e, (uint32_t) (y * sizeX + x));
        if (index) dst[i] = pal[index];
    }
}

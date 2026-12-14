/* g2d OBJ line (Gpu2D::drawObjects<0>, gpu_2d.cpp:829-1128) with per-line sprite lists.
 *
 * NooDS walks all 128 OAM entries on every line and calls drawObjPixel per pixel. Here the sprites that cover
 * each line are kept as a 128-bit set per line (e->ol_bits), rebuilt only when this engine's OAM was written
 * (Memory::oamGen) or MOSAIC changed; the per-line test is NooDS's own, so the sets are exact, not conservative.
 *
 * NooDS's pixel rule (drawObjPixel, gpu_2d.cpp:476-482): an OBJ pixel is written when nothing is there yet or
 * its priority is lower (better) than the one there, so the result per pixel is the opaque texel of the sprite
 * with the lowest (priority, OAM index). Two ways to get it here:
 *  - into objbuf (the layered path): the rule itself, the priority kept in the word (bits 27-28);
 *  - painted straight into the line (the paint path): per priority level, the sprites of that priority in
 *    descending OAM index, each overwriting: the last write is the lowest index (g2d_obj_paint).
 * Windows: an OBJ pixel a window hides is hidden for every sprite at that x, so masking at the end (compose)
 * or per write (paint) is the same as NooDS's masking per write. */
#include "g2d_int.h"

static const uint8_t g2d_obj_sizes[32] = {
    8, 8, 16, 16, 32, 32, 64, 64,       /* square */
    16, 8, 32, 8, 32, 16, 64, 32,       /* horizontal */
    8, 16, 8, 32, 16, 32, 32, 64,       /* vertical */
    0, 0, 0, 0, 0, 0, 0, 0              /* prohibited */
};

#define OAM16(e, o) (*(const uint16_t *) ((e)->oam + (o)))

void g2d_obj_lists(g2d_engine *e)
{
    uint32_t (*bits)[4] = e->ol_bits;
    for (int l = 0; l < G2D_LINES; l++) bits[l][0] = bits[l][1] = bits[l][2] = bits[l][3] = 0;
    int mv = ((e->mosaic >> 12) & 0xF) + 1;
    for (int i = 0; i < 128; i++) {
        uint32_t a0 = OAM16(e, i * 8), a1 = OAM16(e, i * 8 + 2);
        if (((a0 >> 8) & 0x3) == 2) continue;                    /* disabled */
        const uint8_t *size = &g2d_obj_sizes[((a0 >> 11) & 0x18) | ((a1 >> 13) & 0x6)];
        int h2 = size[1] << (((a0 & 0x300) == 0x300) ? 1 : 0);
        if (!h2) continue;
        int y = a0 & 0xFF;
        if (y >= 192) y -= 256;
        uint32_t m = 1u << (i & 31);
        int w = i >> 5;
        if (a0 & G2D_BIT(12)) {                                   /* vertical mosaic: NooDS's per-line test */
            for (int l = 0; l < G2D_LINES; l++) {
                int sy = l - l % mv - y;
                if (sy >= 0 && sy < h2) bits[l][w] |= m;
            }
        } else {
            int l0 = y < 0 ? 0 : y, l1 = y + h2 > G2D_LINES ? G2D_LINES : y + h2;
            for (int l = l0; l < l1; l++) bits[l][w] |= m;
        }
    }
    e->ol_gen = e->oamgen + 1;
    e->ol_mosaic = e->mosaic;
}

/* the decoded attributes of one sprite on one line */
typedef struct {
    uint32_t a0, a1, a2;
    int width, height, width2, height2, x, sy, type;
} g2d_spr;

static inline int g2d_spr_get(const g2d_engine *e, int i, int line, g2d_spr *s)
{
    s->a0 = OAM16(e, i * 8);
    s->a1 = OAM16(e, i * 8 + 2);
    s->a2 = OAM16(e, i * 8 + 4);
    const uint8_t *size = &g2d_obj_sizes[((s->a0 >> 11) & 0x18) | ((s->a1 >> 13) & 0x6)];
    s->width = size[0];
    s->height = size[1];
    int shift = (s->a0 & 0x300) == 0x300;
    s->width2 = s->width << shift;
    s->height2 = s->height << shift;
    int y = s->a0 & 0xFF;
    if (y >= 192) y -= 256;
    int ml = (s->a0 & G2D_BIT(12)) ? line - line % (((e->mosaic >> 12) & 0xF) + 1) : line;
    s->sy = ml - y;
    if (s->sy < 0 || s->sy >= s->height2) return 0;
    s->x = s->a1 & 0x1FF;
    if (s->x >= 256) s->x -= 512;
    s->type = (s->a0 >> 10) & 0x3;
    return 1;
}

static inline void g2d_spr_params(const g2d_engine *e, uint32_t a1, int *p)
{
    uint32_t o = ((a1 >> 9) & 0x1F) * 0x20;
    p[0] = (int16_t) OAM16(e, o + 0x06);
    p[1] = (int16_t) OAM16(e, o + 0x0E);
    p[2] = (int16_t) OAM16(e, o + 0x16);
    p[3] = (int16_t) OAM16(e, o + 0x1E);
}

/* draw modes: the object window pass (BIT(24) into the row), objbuf with NooDS's rule, painted, painted
 * through the window mask (bit 4), the object window pass straight into the window mask (WINOUT's OBJ window
 * byte where the row would get BIT(24)) */
enum { OM_WIN, OM_BUF, OM_PAINT, OM_PAINTW, OM_WMASK };

#define PUT(o, v) do { \
    int o_ = (o); \
    if (mode == OM_WIN) dst[o_] |= G2D_BIT(24); \
    else if (mode == OM_WMASK) ((uint8_t *) wm)[o_] = (uint8_t) ((e->winout >> 8) & 0x3F); \
    else if (mode == OM_BUF) { uint32_t c_ = dst[o_]; if (!c_ || prio < G2D_OBJ_PRIO(c_)) dst[o_] = (v); } \
    else if (mode == OM_PAINT) dst[o_] = (v); \
    else if (wm[o_] & 0x10) dst[o_] = (v); \
} while (0)

static inline __attribute__((always_inline)) void g2d_obj_draw(g2d_engine *e, const g2d_spr *s, int mode,
                                                               uint32_t *dst, const uint8_t *wm)
{
    uint32_t dc = e->dispcnt, a0 = s->a0, a1 = s->a1, a2 = s->a2;
    int width = s->width, height = s->height, w2 = s->width2, h2 = s->height2, x = s->x, sy = s->sy;
    uint32_t prio = (a2 >> 10) & 0x3;  /* NooDS stores prio - 1 against BG priorities; the order is the same */
    /* the flag bits of every pixel word (objbuf: presence and priority too); brightened lines (objbr) drop
     * BIT(25): brightness clears it in NooDS */
    uint32_t semi = ((s->type == 1 && !e->objbr) ? G2D_BIT(25) : 0) | (mode == OM_BUF ? G2D_CLEAR | (prio << 27) : 0);

    if (s->type == 3) { /* bitmap OBJ (only in the colour passes: type 3 is never the window type) */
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
            g2d_spr_params(e, a1, p);
            int nx = p[0] * (0 - w2 / 2) + p[1] * (sy - h2 / 2), ny = p[2] * (0 - w2 / 2) + p[3] * (sy - h2 / 2);
            for (int j = 0; j < w2; j++, nx += p[0], ny += p[2]) {
                int o = x + j;
                if (o < 0 || o >= 256) continue;
                int rx = (nx >> 8) + width / 2;
                if (rx < 0 || rx >= width) continue;
                int ry = (ny >> 8) + height / 2;
                if (ry < 0 || ry >= height) continue;
                uint32_t px = G2D_OBJ16(e, dataBase + (uint32_t) (ry * bw + rx) * 2);
                if (px & 0x8000u) PUT(o, semi | (e->objbr ? g2d_bright1(e->brlut, g2d_rgb6(px)) : g2d_rgb6(px)));
            }
        } else {
            dataBase += (uint32_t) (((a1 & G2D_BIT(13)) ? (height - sy - 1) : sy) * bw * 2);
            int hf = a1 & G2D_BIT(12);
            for (int j = 0; j < width; j++) {
                int o = hf ? x + width - j - 1 : x + j;
                if (o < 0 || o >= 256) continue;
                uint32_t px = G2D_OBJ16(e, dataBase + (uint32_t) j * 2);
                if (px & 0x8000u) PUT(o, semi | (e->objbr ? g2d_bright1(e->brlut, g2d_rgb6(px)) : g2d_rgb6(px)));
            }
        }
        return;
    }

    uint32_t bound = (dc & G2D_BIT(4)) ? (32u << ((dc >> 20) & 0x3)) : 32u;
    uint32_t tileBase = (a2 & 0x3FF) * bound;
    int bpp8 = a0 & G2D_BIT(13);
    const uint32_t *pal;
    if (bpp8) {
        if (dc & G2D_BIT(31)) {
            const uint32_t *xp = g2d_extsh(e, 4);
            if (!xp) return;            /* NooDS skips the sprite (gpu_2d.cpp:963, 1057), window pass included */
            pal = xp + (a2 >> 12) * 256;
        } else pal = e->objbr ? e->objbr : e->palsh + 256;
    } else pal = (e->objbr ? e->objbr : e->palsh + 256) + (a2 >> 12) * 16;
    int mapWidth = (dc & G2D_BIT(4)) ? width : (bpp8 ? 128 : 256);

    if (a0 & G2D_BIT(8)) { /* rotscale */
        int p[4];
        g2d_spr_params(e, a1, p);
        int nx = p[0] * (0 - w2 / 2) + p[1] * (sy - h2 / 2), ny = p[2] * (0 - w2 / 2) + p[3] * (sy - h2 / 2);
        for (int j = 0; j < w2; j++, nx += p[0], ny += p[2]) {
            int o = x + j;
            if (o < 0 || o >= 256) continue;
            int rx = (nx >> 8) + width / 2;
            if (rx < 0 || rx >= width) continue;
            int ry = (ny >> 8) + height / 2;
            if (ry < 0 || ry >= height) continue;
            uint32_t index;
            if (bpp8)
                index = G2D_OBJ8(e, tileBase + (uint32_t) (((ry >> 3) * mapWidth + (ry & 7)) * 8 + (rx >> 3) * 64 + (rx & 7)));
            else {
                index = G2D_OBJ8(e, tileBase + (uint32_t) (((ry >> 3) * mapWidth + (ry & 7)) * 4 + (rx >> 3) * 32 + (rx & 7) / 2));
                index = (rx & 1) ? index >> 4 : index & 0x0F;
            }
            if (index) PUT(o, semi | pal[index]);
        }
        return;
    }

    /* tile rows: texel k of the row at sprite column j lands at o0 + k * step; rows wholly on screen are written
     * without per-pixel clipping */
    int hf = (a1 & G2D_BIT(12)) != 0, step = hf ? -1 : 1;
    if (a1 & G2D_BIT(13)) tileBase += (uint32_t) ((7 - (sy % 8) + ((height - 1 - sy) / 8) * mapWidth) * (bpp8 ? 8 : 4));
    else tileBase += (uint32_t) (((sy % 8) + (sy / 8) * mapWidth) * (bpp8 ? 8 : 4));
    for (int j = 0; j < width; j += 8) {
        uint32_t w0, w1 = 0;
        if (bpp8) {
            uint32_t ta = tileBase + (uint32_t) (j / 8) * 64;
            w0 = G2D_OBJ32(e, ta);
            w1 = G2D_OBJ32(e, ta + 4);
        } else w0 = G2D_OBJ32(e, tileBase + (uint32_t) (j / 8) * 32);
        if (!(w0 | w1)) continue;
        int o0 = hf ? x + width - 1 - j : x + j, o7 = o0 + 7 * step;
        int lo = hf ? o7 : o0, hi = hf ? o0 : o7;
        if (hi < 0 || lo >= 256) continue;
        if (lo >= 0 && hi < 256) {
#define PUTK(k, idx) do { uint32_t i_ = (idx); if (i_) PUT(o0 + (k) * step, semi | pal[i_]); } while (0)
            if (bpp8) {
                PUTK(0, w0 & 255); PUTK(1, (w0 >> 8) & 255); PUTK(2, (w0 >> 16) & 255); PUTK(3, w0 >> 24);
                PUTK(4, w1 & 255); PUTK(5, (w1 >> 8) & 255); PUTK(6, (w1 >> 16) & 255); PUTK(7, w1 >> 24);
            } else {
                PUTK(0, w0 & 15); PUTK(1, (w0 >> 4) & 15); PUTK(2, (w0 >> 8) & 15); PUTK(3, (w0 >> 12) & 15);
                PUTK(4, (w0 >> 16) & 15); PUTK(5, (w0 >> 20) & 15); PUTK(6, (w0 >> 24) & 15); PUTK(7, w0 >> 28);
            }
#undef PUTK
        } else {
            for (int k = 0; k < 8; k++) {
                uint32_t index = bpp8 ? (k < 4 ? w0 >> (8 * k) : w1 >> (8 * (k - 4))) & 255 : (w0 >> (4 * k)) & 15;
                int o = o0 + k * step;
                if (index && (unsigned) o < 256) PUT(o, semi | pal[index]);
            }
        }
    }
}

/* ---- object window pass (gpu_2d.cpp:987-990 and the copies) ---- */
void g2d_obj_window(g2d_engine *e, int line, uint32_t *fbrow)
{
    const uint32_t *bits = e->ol_bits[line];
    for (int w = 0; w < 4; w++)
        for (uint32_t b = bits[w]; b; b &= b - 1) {
            int i = w * 32 + __builtin_ctz(b);
            if (((e->oam[i * 8 + 1] >> 2) & 0x3) != 2) continue;
            g2d_spr s;
            if (!g2d_spr_get(e, i, line, &s)) continue;
            g2d_obj_draw(e, &s, OM_WIN, fbrow, 0);
        }
}

/* the same pass into the window mask wm (filled with WINOUT's outside byte, before WIN1/WIN0 are applied): for a
 * line whose row holds no stale BIT(24) and is rewritten whole by this line (display mode 1), where the row's BIT(24)
 * after the pass would be exactly these pixels */
void g2d_obj_window_mask(g2d_engine *e, int line, uint8_t *wm)
{
    const uint32_t *bits = e->ol_bits[line];
    for (int w = 0; w < 4; w++)
        for (uint32_t b = bits[w]; b; b &= b - 1) {
            int i = w * 32 + __builtin_ctz(b);
            if (((e->oam[i * 8 + 1] >> 2) & 0x3) != 2) continue;
            g2d_spr s;
            if (!g2d_spr_get(e, i, line, &s)) continue;
            g2d_obj_draw(e, &s, OM_WMASK, 0, wm);
        }
}

/* the colour sprites of the line g2d_obj_scan last saw, decoded, in OAM order (g2d_obj_paint's input) */
static g2d_spr g2d_line_spr[128];
static int g2d_line_nspr;

/* the colour sprites on a line: flags and per-level spans, decoded into g2d_line_spr, optionally drawn into
 * objbuf */
static inline __attribute__((always_inline)) uint32_t g2d_obj_walk(g2d_engine *e, int line, uint32_t *objbuf,
                                                                   int *x0, int *x1)
{
    int ns = 0;
    const uint32_t *bits = e->ol_bits[line];
    uint32_t flags = 0;
    for (int p = 0; p < 4; p++) { x0[p] = 256; x1[p] = 0; }
    for (int w = 0; w < 4; w++)
        for (uint32_t b = bits[w]; b; b &= b - 1) {
            int i = w * 32 + __builtin_ctz(b);
            if (((e->oam[i * 8 + 1] >> 2) & 0x3) == 2) continue;
            g2d_spr s;
            if (!g2d_spr_get(e, i, line, &s)) continue;
            /* the on-screen span: the flags and ranges are per sprite (what the driver scans), not per pixel */
            int sx0 = s.x < 0 ? 0 : s.x, sx1 = s.x + s.width2 > 256 ? 256 : s.x + s.width2;
            if (sx0 >= sx1) continue;
            int p = (s.a2 >> 10) & 3;
            flags |= (1u << p) | (s.type == 1 ? G2D_OBJ_SEMI : 0);
            if (sx0 < x0[p]) x0[p] = sx0;
            if (sx1 > x1[p]) x1[p] = sx1;
            if (objbuf) g2d_obj_draw(e, &s, OM_BUF, objbuf, 0);
            else g2d_line_spr[ns++] = s;
        }
    if (!objbuf) g2d_line_nspr = ns;
    return flags;
}

uint32_t g2d_obj_scan(g2d_engine *e, int line, int *x0, int *x1) { return g2d_obj_walk(e, line, 0, x0, x1); }

uint32_t g2d_obj_line(g2d_engine *e, int line, uint32_t *objbuf, int *x0, int *x1)
{
    return g2d_obj_walk(e, line, objbuf, x0, x1);
}

/* paint the colour sprites of priority p straight into out, highest OAM index first (wm: window mask, or NULL
 * when the windows show OBJ everywhere on the line); the sprites are the ones g2d_obj_scan decoded */
void g2d_obj_paint(g2d_engine *e, int line, uint32_t *out, int p, const uint8_t *wm)
{
    (void) line;
    for (int k = g2d_line_nspr - 1; k >= 0; k--) {
        const g2d_spr *s = &g2d_line_spr[k];
        if (((s->a2 >> 10) & 3) != (uint32_t) p) continue;
        if (wm) g2d_obj_draw(e, s, OM_PAINTW, out, wm);
        else g2d_obj_draw(e, s, OM_PAINT, out, 0);
    }
}

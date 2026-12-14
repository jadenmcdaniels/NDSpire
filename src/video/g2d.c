/* g2d line driver: layer list, OBJ, windows, the compose paths, display mode and master brightness.
 * The semantics are Gpu2D::drawScanline's (src/noods/core/gpu/gpu_2d.cpp:222-424); see DEVNOTES "2D renderer".
 *
 * Paint path (no blending can happen on the line): the line starts as the backdrop and the layers are painted
 * back to front straight into it: for priority 3..0 the BGs of that priority in the order 3..0, then the OBJ
 * pixels of that priority. That is NooDS's top-of-two-layers result (OBJ wins a tie with a BG, a lower BG number
 * wins a tie between BGs). With windows, a layer the window shows everywhere on the line is painted directly,
 * one it hides everywhere is skipped, and a partly shown one goes through a scratch line and a masked merge.
 * When every layer that can be on top is a BLDCNT first target and the line has no windows, brightness is
 * applied to the whole line afterwards ("uniform brightness", NSMB's bottom screen).
 *
 * Layered path (everything else: alpha blending, semi-transparent OBJ or translucent 3D with second targets,
 * brightness with windows or with layers that are not first targets): every BG into its own line, then per
 * pixel the first two opaque layers in priority order (with the window enables) and NooDS's blend rules.
 *
 * Kernels paint output words (RGB6 from the palette shadows): the later RGB565 / batch-at-VBlank / dirty-skip
 * steps change the shadows' format and where the row lives (g2d_draw_line's out), not the kernels' structure. */
#include "g2d_int.h"
#include "../prof/prof.h"   /* fe/prof1: the 2D bucket */
#if !defined(__arm__)
#include <stdio.h>
#endif

int g2d_force_layered;
int g2d_trace;

#if !defined(__arm__)
/* ---- path statistics (host builds; tools/v2d_paths.sh): per drawn line, the path that composed it and the
 * register state that chose it ---- */
int g2d_stats_on;
enum { ST_PAINT, ST_PAINT_WIN, ST_PAINT_BRPAL, ST_PAINT_UNIFORM, ST_LAYERED, ST_LAYERED_3D, ST_NPATH };
static const char *const st_names[ST_NPATH] = { "paint", "paint+winmerge", "paint+brpal", "paint+brightpass",
                                                "layered", "layered(3D translucent)" };
/* why a line left the paint path */
#define SR_SEMI   1u    /* need2: a semi-transparent OBJ and second targets */
#define SR_ALPHA  2u    /* need2: BLDCNT alpha (mode 1) with first and second targets */
#define SR_BWIN   4u    /* needb not uniform: windows */
#define SR_BTG    8u    /* needb not uniform: a layer on the line is not a first target */
#define SR_B3D   16u    /* needb not uniform: 3D with second targets */
#define SR_3DTR  32u    /* translucent 3D pixels and second targets, and the 3D-over paint not allowed */
#define SR_FORCE 64u
typedef struct {
    uint32_t path, why, dc, bc, ba, by, objf, mb, mos, n;
} st_ent;
static st_ent st_tab[512];
static int st_n;
static uint64_t st_lines[ST_NPATH], st_cover;

static void g2d_stat(uint32_t path, uint32_t why, const g2d_engine *e, uint32_t objf, int mos)
{
    uint32_t mb = e->mbright, f = mb & 0x1F, mm = (mb >> 14) & 3;
    st_ent k = { path, why, e->dispcnt & 0xC003FF0Fu, e->bldcnt, e->bldalpha, e->bldy, objf,
                 (f && (mm == 1 || mm == 2)) ? mb : 0, (uint32_t) mos, 0 };
    st_lines[path]++;
    for (int i = 0; i < st_n; i++) {
        st_ent *s = &st_tab[i];
        if (s->path == k.path && s->why == k.why && s->dc == k.dc && s->bc == k.bc && s->ba == k.ba && s->by == k.by &&
            s->objf == k.objf && s->mb == k.mb && s->mos == k.mos) { s->n++; return; }
    }
    if (st_n < 512) { k.n = 1; st_tab[st_n++] = k; }
}

void g2d_stats_print(void)
{
    uint64_t tot = 0;
    for (int p = 0; p < ST_NPATH; p++) tot += st_lines[p];
    fprintf(stderr, "g2d paths: %llu lines\n", (unsigned long long) tot);
    for (int p = 0; p < ST_NPATH; p++)
        if (st_lines[p]) fprintf(stderr, "  %-26s %8llu lines\n", st_names[p], (unsigned long long) st_lines[p]);
    fprintf(stderr, "  (paint lines with a covering 3D line: %llu)\n", (unsigned long long) st_cover);
    /* the states, most lines first */
    for (int i = 0; i < st_n; i++)
        for (int j = i + 1; j < st_n; j++)
            if (st_tab[j].n > st_tab[i].n) { st_ent t = st_tab[i]; st_tab[i] = st_tab[j]; st_tab[j] = t; }
    fprintf(stderr, "  lines    path                       why  DISPCNT  BLDCNT ALPHA BLDY objflags MASTER mosaic\n");
    for (int i = 0; i < st_n && i < 60; i++) {
        const st_ent *s = &st_tab[i];
        fprintf(stderr, "  %7u  %-26s %3X  %08X %04X   %04X  %2u   %03X      %04X   %u\n", s->n, st_names[s->path], s->why,
                s->dc, s->bc, s->ba, s->by, s->objf, s->mb, s->mos);
    }
    st_n = 0;   /* counted afresh from here */
    st_cover = 0;
    for (int p = 0; p < ST_NPATH; p++) st_lines[p] = 0;
}
#define G2D_STAT(p, w, mos) do { if (g2d_stats_on) g2d_stat((p), (w), e, objflags, (mos)); } while (0)
#else
#define G2D_STAT(p, w, mos) do { } while (0)
#endif

enum { K_TEXT, K_3D, K_AFFINE, K_EXT, K_LARGE };

static uint32_t g2d_bgbuf[4][256] __attribute__((aligned(32)));
static uint32_t g2d_scratch[256] __attribute__((aligned(32)));
static uint32_t g2d_outbuf[256] __attribute__((aligned(32)));
static uint32_t g2d_objbuf[256] __attribute__((aligned(32)));
static uint8_t g2d_wmask[256] __attribute__((aligned(32)));
static uint8_t g2d_dbg_id[256];

int g2d_debug_top_id(int x) { return g2d_dbg_id[x & 255]; }

#if defined(__GNUC__) && !defined(__clang__)
#define G2D_NOLIBC __attribute__((optimize("no-tree-loop-distribute-patterns")))
#else
#define G2D_NOLIBC
#endif

G2D_NOLIBC void g2d_fill_c(uint32_t *d, uint32_t v, int n)
{
    for (; n > 0; n -= 8, d += 8) { d[0] = v; d[1] = v; d[2] = v; d[3] = v; d[4] = v; d[5] = v; d[6] = v; d[7] = v; }
}

G2D_NOLIBC void g2d_copy_c(uint32_t *d, const uint32_t *s, int n)
{
    for (; n > 0; n -= 8, d += 8, s += 8) {
        uint32_t a = s[0], b = s[1], c = s[2], e = s[3], f = s[4], g = s[5], h = s[6], i = s[7];
        d[0] = a; d[1] = b; d[2] = c; d[3] = e; d[4] = f; d[5] = g; d[6] = h; d[7] = i;
    }
}

/* bytes: to a word boundary, then words, then the tail */
G2D_NOLIBC static void g2d_fill8(uint8_t *d, uint8_t v, int n)
{
    for (; n > 0 && ((uintptr_t) d & 3); n--) *d++ = v;
    uint32_t w = v * 0x01010101u;
    for (; n >= 4; n -= 4, d += 4) *(uint32_t *) d = w;
    for (; n > 0; n--) *d++ = v;
}

/* n words (any n >= 0) */
G2D_NOLIBC static void g2d_copyn(uint32_t *d, const uint32_t *s, int n)
{
    for (; n >= 4; n -= 4, d += 4, s += 4) { uint32_t a = s[0], b = s[1], c = s[2], f = s[3]; d[0] = a; d[1] = b; d[2] = c; d[3] = f; }
    for (; n > 0; n--) *d++ = *s++;
}

/* ---- window segments: the line's window mask as runs, when it comes from WIN0/WIN1 only (no object window
 * pixels): starts sx[0..n-1] (sx[n] = 256) and enable bytes sv[], built as g2d_build_wmask builds the bytes ---- */
typedef struct { uint16_t sx[12]; uint8_t sv[12]; int n; } g2d_segs;

/* [a, b) (a < b) gets v */
static void g2d_seg_paint(g2d_segs *g, int a, int b, uint8_t v)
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
    int k = 0;                       /* merge equal neighbours */
    for (int i = 0; i < m; i++)
        if (!k || nv[i] != g->sv[k - 1]) { g->sx[k] = nx[i]; g->sv[k++] = nv[i]; }
    g->n = k;
    g->sx[k] = 256;
}

static void g2d_win_segs(const g2d_engine *e, g2d_segs *g)
{
    uint32_t dc = e->dispcnt;
    g->n = 1; g->sx[0] = 0; g->sx[1] = 256; g->sv[0] = e->winout & 0x3F;
    for (int w = 1; w >= 0; w--) {
        if (!(dc & G2D_BIT(13 + w)) || !e->winvflag[w]) continue;
        uint8_t v = (e->winin >> (8 * w)) & 0x3F;
        int x1 = e->winx1[w], x2 = e->winx2[w];
        if (x1 > 256) x1 = 256;
        if (x2 > 256) x2 = 256;
        if (!e->winhflip[w]) {
            if (x2 > x1) g2d_seg_paint(g, x1, x2, v);
        } else {
            if (x1 > 0) g2d_seg_paint(g, 0, x1, v);
            if (x2 < 256) g2d_seg_paint(g, x2, 256, v);
        }
    }
}

/* copy the runs where layer bit is hidden (save: out -> scratch; restore: scratch -> out) */
static void g2d_seg_copy(uint32_t *d, const uint32_t *s, const g2d_segs *g, uint32_t bit)
{
    for (int i = 0; i < g->n; i++)
        if (!(g->sv[i] & bit)) g2d_copyn(d + g->sx[i], s + g->sx[i], g->sx[i + 1] - g->sx[i]);
}

const uint32_t *g2d_extsh_build(g2d_engine *e, int slot)
{
    const uint8_t *src = e->extpal[slot];
    uint32_t *d = e->extsh[slot];
    for (int i = 0; i < 4096; i++) d[i] = g2d_rgb6(src[2 * i] | (src[2 * i + 1] << 8));
    if (slot < 4)
        for (int bank = 0; bank < 16; bank++) d[bank * 256] = e->palsh[0];
    e->extsh_src[slot] = src;
    e->extsh_gen[slot] = e->mapgen + 1;
    return d;
}

static void g2d_pages(g2d_engine *e)
{
    uint32_t bgbase = e->engine ? 0x6200000u : 0x6000000u, objbase = e->engine ? 0x6600000u : 0x6400000u;
    static const uint8_t zero_page[4096] __attribute__((aligned(32)));
    e->pg_bad = 0;
    for (int k = 0; k < 2; k++) {
        uint32_t base = k ? objbase : bgbase, n = k ? 128 : 256;
        const uint8_t **pg = k ? e->objpg : e->bgpg;
        for (uint32_t i = 0; i < n; i++) {
            uint32_t a = base + i * 4096;
            const uint8_t *p = e->map9[a >> 12];
            if (!p) {
                if (e->vram_count(e->ctx, a) > 1) e->pg_bad = 1;
                p = zero_page;
            }
            if ((uintptr_t) p & 3) e->pg_bad = 1;
            pg[i] = p;
        }
    }
    for (int i = 255; i >= 0; i--)
        e->bgrun[i] = (uint16_t) ((i < 255 && e->bgpg[i + 1] == e->bgpg[i] + 4096) ? e->bgrun[i + 1] + 1 : 1);
    e->pg_gen = e->mapgen + 1;
}

void g2d_pages_ensure(g2d_engine *e)
{
    if (e->pg_gen != e->mapgen + 1) g2d_pages(e);
}

static void g2d_build_wmask(g2d_engine *e, int line, const uint32_t *fbrow, uint8_t *wm, int owdirect)
{
    uint32_t dc = e->dispcnt;
    g2d_fill8(wm, e->winout & 0x3F, 256);
    if (owdirect) {   /* the OBJ window's pixels straight into the mask (the row has no stale BIT(24)) */
        if (dc & G2D_BIT(12)) g2d_obj_window_mask(e, line, wm);
    } else if (dc & G2D_BIT(15)) {
        uint8_t ow = (e->winout >> 8) & 0x3F;
        for (int x = 0; x < 256; x++)
            if (fbrow[x] & G2D_BIT(24)) wm[x] = ow;
    }
    for (int w = 1; w >= 0; w--) {
        if (!(dc & G2D_BIT(13 + w)) || !e->winvflag[w]) continue;
        uint8_t v = (e->winin >> (8 * w)) & 0x3F;
        int x1 = e->winx1[w], x2 = e->winx2[w];
        if (x1 > 256) x1 = 256;
        if (x2 > 256) x2 = 256;
        if (!e->winhflip[w]) {
            if (x2 > x1) g2d_fill8(wm + x1, v, x2 - x1);
        } else {
            g2d_fill8(wm, v, x1);
            if (x2 < 256) g2d_fill8(wm + x2, v, 256 - x2);
        }
    }
}

/* the 3D layer (kept out of line: g2d_draw_bg is inlined into the driver's per-level loop) */
static __attribute__((noinline)) uint32_t g2d_draw_3d(const g2d_engine *e, const uint32_t *d3, uint32_t *dst)
{
    if (e->bldcnt & 0x3F00) return g2d_bg_3d(d3, dst);
    g2d_bg_3d_copy(d3, dst);
    return 0;
}

/* draw one BG's opaque pixels into dst; returns the 3D layer's translucency flag (0 for the others, and for
 * the 3D layer when nobody needs it: no BLDCNT second target, or the layered path) */
static uint32_t g2d_draw_bg(g2d_engine *e, int bg, int kind, int line, uint32_t *dst, const uint32_t *d3)
{
    switch (kind) {
    case K_TEXT: g2d_bg_text(e, bg, line, dst, 0); break;
    case K_3D: return g2d_draw_3d(e, d3, dst);
    case K_AFFINE: g2d_bg_affine(e, bg, dst); break;
    case K_EXT: g2d_bg_ext(e, bg, dst); break;
    case K_LARGE: g2d_bg_large(e, dst); break;
    }
    return 0;
}

/* a BG the windows show on part of the line (the paint path): with window runs (g) the hidden runs are saved,
 * the layer drawn straight in (the kernels write only opaque pixels; the 3D-over only covered pixels) and the
 * runs put back; with the byte mask, through the scratch line. Returns the 3D translucency flag (as
 * g2d_draw_bg) */
static __attribute__((noinline)) uint32_t g2d_paint_partial(g2d_engine *e, int bg, int kind, int line, uint32_t *out,
                                                           const uint32_t *d3, int over3d, const g2d_segs *g)
{
    uint32_t bit = 1u << bg, tr = 0;
    if (g) {
        g2d_seg_copy(g2d_scratch, out, g, bit);
        if (kind == K_3D && over3d) g2d_bg_3d_over(d3, out);
        else tr = g2d_draw_bg(e, bg, kind, line, out, d3);
        g2d_seg_copy(out, g2d_scratch, g, bit);
    } else if (kind == K_3D && over3d) {   /* blended on a copy, taken where BG0 is shown */
        g2d_copy(g2d_scratch, out, 256);
        g2d_bg_3d_over(d3, g2d_scratch);
        for (int x = 0; x < 256; x++)
            if (g2d_wmask[x] & 1) out[x] = g2d_scratch[x];
    } else {
        g2d_fill(g2d_scratch, G2D_CLEAR, 256);
        tr = g2d_draw_bg(e, bg, kind, line, g2d_scratch, d3);
        for (int x = 0; x < 256; x++)
            if (!(g2d_scratch[x] & G2D_CLEAR) && (g2d_wmask[x] & bit)) out[x] = g2d_scratch[x];
    }
    return tr;
}

/* NooDS's blend of the first two layers (gpu_2d.cpp:290-374) for one pixel; v0/v1 are output words already
 * (NooDS converts both with rgb5ToRgb6 first, which the shadows did) */
static inline uint32_t g2d_blend(const g2d_engine *e, uint32_t v0, uint32_t i0, uint32_t v1, uint32_t i1, uint32_t w,
                                 int win)
{
    uint32_t bc = e->bldcnt, m = (bc >> 6) & 3;
    if (v0 & G2D_BIT(26)) {                      /* 3D on top */
        if (bc & G2D_BIT(8 + i1)) {
            uint32_t eva = ((v0 >> 18) & 0x3F) + 1;
            if (eva == 64) return v0;
            uint32_t evb = 64 - eva;
            uint32_t r = (((v0 >> 0) & 0x3F) * eva + ((v1 >> 0) & 0x3F) * evb) >> 6;
            uint32_t g = (((v0 >> 6) & 0x3F) * eva + ((v1 >> 6) & 0x3F) * evb) >> 6;
            uint32_t b = (((v0 >> 12) & 0x3F) * eva + ((v1 >> 12) & 0x3F) * evb) >> 6;
            return (b << 12) | (g << 6) | r;     /* <= 63 each: eva + evb = 64 */
        }
        if (m < 2 || !(bc & G2D_BIT(i0))) return v0;
    } else if (v0 & G2D_BIT(25)) {               /* semi-transparent OBJ: alpha even with mode 0, no window test */
        if (bc & G2D_BIT(8 + i1)) goto alpha;
        if (m < 2 || !(bc & G2D_BIT(i0))) return v0;
    } else if (m == 0 || !(bc & G2D_BIT(i0)) || (m == 1 && !(bc & G2D_BIT(8 + i1)))) {
        return v0;
    }
    if (win && !(w & G2D_BIT(5))) return v0;
    switch (m) {
    case 1:
    alpha: {
        uint32_t eva = e->bldalpha & 0x1F, evb = (e->bldalpha >> 8) & 0x1F;
        if (eva > 16) eva = 16;
        if (evb > 16) evb = 16;
        uint32_t r = (((v0 >> 0) & 0x3F) * eva + ((v1 >> 0) & 0x3F) * evb) >> 4;
        uint32_t g = (((v0 >> 6) & 0x3F) * eva + ((v1 >> 6) & 0x3F) * evb) >> 4;
        uint32_t b = (((v0 >> 12) & 0x3F) * eva + ((v1 >> 12) & 0x3F) * evb) >> 4;
        if (r > 63) r = 63;
        if (g > 63) g = 63;
        if (b > 63) b = 63;
        return (b << 12) | (g << 6) | r;
    }
    case 2:
        if (e->bldy) {
            uint32_t y = e->bldy, r = v0 & 0x3F, g = (v0 >> 6) & 0x3F, b = (v0 >> 12) & 0x3F;
            r += ((63 - r) * y) >> 4; g += ((63 - g) * y) >> 4; b += ((63 - b) * y) >> 4;
            return (b << 12) | (g << 6) | r;
        }
        return v0;
    case 3:
        if (e->bldy) {
            uint32_t y = e->bldy, r = v0 & 0x3F, g = (v0 >> 6) & 0x3F, b = (v0 >> 12) & 0x3F;
            r -= (r * y) >> 4; g -= (g * y) >> 4; b -= (b * y) >> 4;
            return (b << 12) | (g << 6) | r;
        }
        return v0;
    }
    return v0;
}

/* brightness up (mode 2) or down (3) by y/16: NooDS's formulas through a 64-entry table per channel (BLDY,
 * gpu_2d.cpp:356-372; MASTER_BRIGHT, 399-423, uses the same arithmetic) */
static void g2d_bright_lut(uint8_t *lut, int mode, uint32_t y)
{
    for (uint32_t c = 0; c < 64; c++) lut[c] = (uint8_t) (mode == 2 ? c + (((63 - c) * y) >> 4) : c - ((c * y) >> 4));
}

static void g2d_bright(uint32_t *d, int mode, uint32_t y)
{
    uint8_t lut[64];
    g2d_bright_lut(lut, mode, y);
    for (int x = 0; x < 256; x++) d[x] = g2d_bright1(lut, d[x]);
}

typedef struct { int bg, kind; } g2d_layer;

/* the BLDY channel table and the brightened palette shadow (BG + OBJ), rebuilt when BLDY, the mode or the
 * palette changed */
static void g2d_br_prepare(g2d_engine *e, uint32_t m, const uint32_t *palsh)
{
    uint32_t key = (m << 8) | e->bldy;
    if (e->brlut_key != key + 1) {
        g2d_bright_lut(e->brlut, (int) m, e->bldy);
        e->brlut_key = key + 1;
    }
    if (e->br_gen != e->palgen + 1 || e->br_key != key) {
        for (int i = 0; i < 512; i++) e->brsh[i] = g2d_bright1(e->brlut, palsh[i]);
        e->br_gen = e->palgen + 1;
        e->br_key = key;
    }
}

/* the layered compose (out of line: the paint path is the common one): every BG into its own line, then per pixel
 * the first two opaque layers in priority order with the window enables, and NooDS's blend */
static __attribute__((noinline)) void g2d_layered(g2d_engine *e, int line, const g2d_layer *list, int n,
                                                  const uint8_t *prio, const uint32_t *d3, uint32_t backdrop, int win,
                                                  uint32_t *out)
{
    const uint32_t *bufs[4];
    uint8_t lid[4], prs[4];
    int order[4], no = 0;
    for (int k = 0; k < n; k++) {
        g2d_fill(g2d_bgbuf[k], G2D_CLEAR, 256);
        g2d_draw_bg(e, list[k].bg, list[k].kind, line, g2d_bgbuf[k], d3);
    }
    /* priority order: (priority, BG number) ascending */
    for (int p = 0; p < 4; p++)
        for (int k = n - 1; k >= 0; k--)
            if (prio[k] == p) order[no++] = k;
    for (int j = 0; j < no; j++) {
        bufs[j] = g2d_bgbuf[order[j]];
        lid[j] = (uint8_t) list[order[j]].bg;
        prs[j] = prio[order[j]];
    }
    for (int x = 0; x < 256; x++) {
        uint32_t w = win ? g2d_wmask[x] : 0x3F;
        uint32_t v0 = backdrop, v1 = backdrop, i0 = 5, i1 = 5;
        int c = 0;
        uint32_t ov = (w & 0x10) ? g2d_objbuf[x] : 0, op = ov ? G2D_OBJ_PRIO(ov) : 9;
        ov = G2D_OBJ_WORD(ov);
#define PUSH(v, id) do { if (c == 0) { v0 = (v); i0 = (id); } else { v1 = (v); i1 = (id); } c++; } while (0)
        for (int j = 0; j < no && c < 2; j++) {
            if (op <= prs[j]) {
                PUSH(ov, 4);
                op = 9;
                if (c == 2) break;
            }
            uint32_t v = bufs[j][x];
            if (!(v & G2D_CLEAR) && (w >> lid[j] & 1)) PUSH(v, lid[j]);
        }
        if (c < 2 && op != 9) PUSH(ov, 4);
#undef PUSH
        g2d_dbg_id[x] = (uint8_t) i0;
        out[x] = g2d_blend(e, v0, i0, v1, i1, w, win);
    }
}

void g2d_row565_c(const uint32_t *row, uint16_t *out)
{
    for (int x = 0; x < 256; x++) {
        uint32_t a = row[x];
        out[x] = (uint16_t) (((a << 10) & 0xF800u) | ((a & 0x0FC0u) >> 1) | ((a >> 13) & 0x1Fu));
    }
}

int g2d_turn8_on = 1;   /* (integ/r6: on by default; headless turn8=0 is the referee; DEVNOTES "raster-census", "Integration r6") */
uint32_t g2d_turn8_calls;   /* (counts the 8-line turns; the v2d suite checks its batches took that path) */

void g2d_turn8_c(const uint32_t *row0, uint32_t *d, int pitch)
{
    for (int k = 0; k < 4; k++)
        g2d_turn2_c(row0 + (6 - 2 * k) * 256, row0 + (7 - 2 * k) * 256, d + k, pitch);
}

void g2d_turn2_c(const uint32_t *a, const uint32_t *b, uint32_t *d, int pitch)
{
    for (int x = 0; x < 256; x++) {
        uint32_t u = a[x], v = b[x];
        uint32_t cu = ((u << 10) & 0xF800u) | ((u & 0x0FC0u) >> 1) | ((u >> 13) & 0x1Fu);
        uint32_t cv = ((v << 10) & 0xF800u) | ((v & 0x0FC0u) >> 1) | ((v >> 13) & 0x1Fu);
        *d = cv | cu << 16;
        d = (uint32_t *) (void *) ((char *) d + pitch);
    }
}

/* "Advance without drawing" (DEVNOTES "2D per-line state"): the affine reference points move exactly as they
 * would if the line were drawn (g2d_draw_line's advance loop below and NooDS's per-BG increments). */
void g2d_skip_line(g2d_engine *e)
{
    uint32_t dc = e->dispcnt, mode = dc & 7, b2 = dc & G2D_BIT(10), b3 = dc & G2D_BIT(11);
    int adv2 = (mode == 2 || mode == 4 || mode == 5 || mode == 6) && b2;
    int adv3 = mode >= 1 && mode <= 5 && b3;
    if (adv2) { e->ix[0] += e->pb[0]; e->iy[0] += e->pd[0]; }
    if (adv3) { e->ix[1] += e->pb[1]; e->iy[1] += e->pd[1]; }
}

/* dec05 twod: g2d_draw_line's way to its return 3, for a line that took it with the same 2D inputs (g2d.h): every
 * test before the coverage test reads 2D inputs only (the layer list, windows, OBJ, BLDCNT, the text lines above, master
 * brightness, the display mode), so only that test and the return's effects are made here, as g2d_draw_line makes them:
 * the 3D line fetched, its coverage from r3d4's uniform flag (first word) or the cached coverage byte (without either the
 * line is drawn: the scan's own conditions read the paint mask), the affine reference points advanced (g2d_skip_line
 * moves exactly the layers g2d_draw_line's list holds from K_AFFINE on), the row's object-window flags dropped */
G2D_PERLINE int g2d_d3_again(g2d_engine *e, int line)
{
    if (e->pg_gen != e->mapgen + 1 || e->pg_bad) return 0;
    const uint32_t *d3 = e->get3d(e->ctx, line);
    if (!d3) return 0;
    uint32_t tg2 = e->bldcnt & 0x3F00;
    int full;
    if (e->d3uni && e->d3uni[line])
        full = tg2 ? ((d3[0] & 0xFC0000u) == 0xFC0000u) : ((d3[0] & 0xFC0000u) != 0);
    else {
        int cov = e->d3cov ? e->d3cov[line] : 0;
        if (!cov) return 0;
        full = tg2 ? (cov == 3) : (cov >= 2);
    }
    if (!full) return 0;
    g2d_skip_line(e);
    e->direct_row = d3;
    e->fbflag24 = 0;
    return 3;
}

G2D_PERLINE int g2d_draw_line(g2d_engine *e, int line, uint32_t *fbrow, uint32_t *raw)
{
    PROF_SCOPE(PB_2D);
    if (e->pg_gen != e->mapgen + 1) g2d_pages(e);
    if (e->pg_bad) return 0;

    uint32_t dc = e->dispcnt;
    uint32_t backdrop = e->palsh[0];

    /* the BGs NooDS draws in this mode, in its order (3, 2, 1, 0) */
    g2d_layer list[4];
    int n = 0;
#define ADD(b, k) do { if (dc & G2D_BIT(8 + (b))) { list[n].bg = (b); list[n].kind = (k); n++; } } while (0)
    int t0 = (dc & G2D_BIT(3)) ? K_3D : K_TEXT;
    switch (dc & 7) {
    case 0: ADD(3, K_TEXT); ADD(2, K_TEXT); ADD(1, K_TEXT); ADD(0, t0); break;
    case 1: ADD(3, K_AFFINE); ADD(2, K_TEXT); ADD(1, K_TEXT); ADD(0, t0); break;
    case 2: ADD(3, K_AFFINE); ADD(2, K_AFFINE); ADD(1, K_TEXT); ADD(0, t0); break;
    case 3: ADD(3, K_EXT); ADD(2, K_TEXT); ADD(1, K_TEXT); ADD(0, t0); break;
    case 4: ADD(3, K_EXT); ADD(2, K_AFFINE); ADD(1, K_TEXT); ADD(0, t0); break;
    case 5: ADD(3, K_EXT); ADD(2, K_EXT); ADD(1, K_TEXT); ADD(0, t0); break;
    case 6: ADD(2, K_LARGE); break;
    default: break;
    }
#undef ADD

    /* 3D line (NooDS calls getLine from drawText(0) when BG0 is drawn as 3D) */
    const uint32_t *d3 = 0;
    uint32_t ids = 0x20;    /* the layers that can be on top: backdrop, drawn BGs, OBJ */
    for (int k = 0; k < n; k++) {
        if (list[k].kind == K_3D) d3 = e->get3d(e->ctx, line);
        ids |= 1u << list[k].bg;
    }
    /* r3d4: a 3D line the rasteriser marks uniform (e->d3uni: every word d3[0]) is decided from its first word:
     * alpha 0 paints nothing, and whether it covers every pixel is the edge test alone */
    const int d3uni = d3 && e->d3uni && e->d3uni[line], d3none = d3uni && !(d3[0] & 0xFC0000u);

    uint32_t bc = e->bldcnt, m = (bc >> 6) & 3, tg1 = bc & 0x3F, tg2 = bc & 0x3F00;
    int win = (dc & 0xE000) != 0;
    int direct = 0;
    for (int k = 0; k < n; k++)
        if (list[k].kind == K_EXT && (e->bgcnt[list[k].bg] & 0x84) == 0x84) direct = 1;

    /* a uniform-brightness line from standard palettes only, OBJ included: the OBJ pass draws brightened
     * colours (this implies the paint path's brpal below) */
    int brobj = (dc & G2D_BIT(12)) && m >= 2 && e->bldy && !tg2 && !win && !d3 && !direct &&
                !(dc & (G2D_BIT(30) | G2D_BIT(31))) && (tg1 & 0x30) == 0x30 && (ids & ~tg1) == 0 && !g2d_force_layered;
    if (brobj) g2d_br_prepare(e, m, e->palsh);

    /* The object window: NooDS ORs BIT(24) into the row and reads it back, so a row holding no stale BIT(24)
     * (e->fbflag24 = 0: Gpu2D::fbFlag24) that this line rewrites whole (display mode 1) ends up the same when the
     * window pass writes the mask directly and the row is never read (DEVNOTES v2d2) */
    int dmode = (dc >> 16) & 3;
    int owdirect = (dc & G2D_BIT(15)) && !e->fbflag24 && dmode == 1;

    /* OBJ: the window pass (BIT(24) into the row) now; the colour sprites are only scanned here (flags and
     * spans), then painted per priority level (paint path) or drawn into objbuf (layered path) */
    uint32_t objflags = 0;
    int ox0[4], ox1[4], oa = 256, ob = 0;
    if (dc & G2D_BIT(12)) {
        if (e->ol_gen != e->oamgen + 1 || e->ol_mosaic != e->mosaic) g2d_obj_lists(e);
        if ((dc & G2D_BIT(15)) && !owdirect) g2d_obj_window(e, line, fbrow);
        objflags = g2d_obj_scan(e, line, ox0, ox1);
        if (objflags) ids |= 0x10;
        for (int p = 0; p < 4; p++)
            if (objflags & (1u << p)) {
                if (ox0[p] < oa) oa = ox0[p];
                if (ox1[p] > ob) ob = ox1[p];
            }
    }

    int objbuf_used = 0;
    /* the window mask: as runs when only WIN0/WIN1 make it (paint path), else as bytes (built when needed) */
    int segok = win && (!(dc & G2D_BIT(15)) || (owdirect && !(dc & G2D_BIT(12))));
    int wm_built = 0;
    /* the first targets that can be on top. A 3D pixel on top never takes BLDALPHA (gpu_2d.cpp:292-305: its own
     * alpha with a second target under it, else nothing in mode 1), so in mode 1 the 3D layer as the only first
     * target needs no second layer (NSMB's opening cutscene: BLDCNT 0x3E41): the paint path's 3D-over does it */
    uint32_t tg1on = tg1 & ids, tg1a = tg1on & (d3 ? ~1u : ~0u);
    int need2 = (tg2 && (objflags & G2D_OBJ_SEMI)) || (m == 1 && tg1a && tg2);
    int needb = m >= 2 && e->bldy && tg1on;
    int uniform = needb && !win && (ids & ~tg1) == 0 && (!d3 || !tg2);
    /* 3D over: when every layer that can be under the 3D layer is a second target, its blend is painted */
    /* (with windows too: the special blend ignores the window's blend enable, gpu_2d.cpp:292-305, and the paint
     * path's line under BG0 is the top visible layer, NooDS's second layer) */
    int over3d = d3 && tg2 && ((ids & ~1u) & ~(tg2 >> 8)) == 0;
    uint8_t prio[4];
    int mos = 0;
    for (int k = 0; k < n; k++) {
        prio[k] = e->bgcnt[list[k].bg] & 3;
        if (list[k].kind == K_TEXT && (e->bgcnt[list[k].bg] & G2D_BIT(6)) && (e->mosaic & 0xF0)) mos = 1;
    }
    (void) mos;

    uint32_t *out = dmode == 1 ? fbrow : raw ? raw : g2d_outbuf;

#if !defined(__arm__)
    if (g2d_trace)
        fprintf(stderr, "g2d trace %c line %3d DISPCNT %08X BGCNT %04X %04X %04X %04X BLDCNT %04X ALPHA %04X Y %2d obj %03X"
                " win %d need2 %d needb %d uniform %d gen %u P %d %d %d %d / %d %d %d %d\n", e->engine ? 'B' : 'A', line, dc,
                e->bgcnt[0], e->bgcnt[1], e->bgcnt[2], e->bgcnt[3], bc, e->bldalpha, e->bldy, objflags, win, need2, needb,
                uniform, e->mapgen, e->pa[0], e->pb[0], e->pc[0], e->pd[0], e->pa[1], e->pb[1], e->pc[1], e->pd[1]);
#endif

    if (!need2 && (!needb || uniform) && !g2d_force_layered) {
        /* ---- paint path ---- */
        uint32_t wor = 0x3F, wand = 0x3F;
        g2d_segs sg;
        if (segok) {
            g2d_win_segs(e, &sg);
            uint32_t o = 0, a = 0x3F;
            for (int i = 0; i < sg.n; i++) { o |= sg.sv[i]; a &= sg.sv[i]; }
            wor = o;
            wand = a;
        } else if (win) {
            g2d_build_wmask(e, line, fbrow, g2d_wmask, owdirect);
            wm_built = 1;
            const uint32_t *w4 = (const uint32_t *) g2d_wmask;
            uint32_t o = 0, a = 0xFFFFFFFFu;
            for (int i = 0; i < 64; i++) { o |= w4[i]; a &= w4[i]; }
            o |= o >> 16; o |= o >> 8; a &= a >> 16; a &= a >> 8;
            wor = o & 0x3F;
            wand = a & 0x3F;
        }
        /* uniform brightness on a line drawn from the standard BG palette only: paint from the brightened
         * palette shadow (rebuilt when the palette or BLDY changes) instead of a pass over the line; OBJ pixels
         * are brightened as they are copied in */
        int brpal = 0, winmerge = 0;
        (void) winmerge;
        const uint8_t *lut = e->brlut;
        const uint32_t *palsave = e->palsh;
        if (uniform && !d3 && !(dc & G2D_BIT(30)) && !direct) brpal = 1;
        /* OBJ through objbuf (from the plain palettes) only when its pixels need the channel table: brightness
         * with OBJ extended palettes or second targets */
        int objlut = objflags && brpal && !brobj;
        if (objlut) {
            g2d_obj_line(e, line, g2d_objbuf, ox0, ox1);
            objbuf_used = 1;
        }
        if (brpal) {
            g2d_br_prepare(e, m, palsave);
            e->palsh = e->brsh;
            backdrop = e->brsh[0];
        }
        /* the paint order as a mask: key (3 - priority) * 8 + list index for a BG (the list is BG 3..0), + 4 for
         * the OBJ of that priority; painted in ascending key order, without what the windows hide everywhere */
        uint32_t pm = 0, k3 = 32;
        for (int k = 0; k < n; k++) {
            uint32_t key = (3u - prio[k]) * 8 + (uint32_t) k;
            if ((wor >> list[k].bg) & 1) pm |= 1u << key;
            if (list[k].kind == K_3D) k3 = key;
        }
        if (objlut || (wor & 0x10))
            for (int p = 0; p < 4; p++)
                if ((objflags >> p) & 1) pm |= 1u << ((3u - p) * 8 + 4);
        /* a 3D line that covers every pixel (shown everywhere, alpha != 0, or alpha 63 where a second target
         * could take its special blend) hides everything painted before it: the backdrop and every key below
         * its own (v2d2). When r3df_out.cov is cached, this is a 1-byte check with no 192 KB scan. */
        int covered = 0;
        int d3full = 0;
        if (k3 < 32 && (wand & 1)) {
            const int d3cov = e->d3cov ? e->d3cov[line] : 0;
            if (d3uni)
                d3full = tg2 ? ((d3[0] & 0xFC0000u) == 0xFC0000u) : ((d3[0] & 0xFC0000u) != 0);
            else if (d3cov)
                d3full = tg2 ? (d3cov == 3) : (d3cov >= 2);
            else if ((pm & ((1u << k3) - 1) & 0x0F0F0F0Fu) &&
                     (tg2 ? ((d3[0] & d3[255] & 0xFC0000u) == 0xFC0000u) : ((d3[0] & 0xFC0000u) && (d3[255] & 0xFC0000u))) &&
                     g2d_3d_full(d3, tg2 != 0))
                d3full = 1;
        }
        if (d3full) {
            covered = 1;
            pm &= ~((1u << k3) - 1);
            if (e->allow_direct3d && !uniform && dmode == 1 && !raw) {
                uint32_t mb = e->mbright, f = mb & 0x1F, mm = (mb >> 14) & 3;
                if (!(f && (mm == 1 || mm == 2))) {
                    uint32_t above = pm & ~(1u << k3);
                    if (above && !(above & 0x10101010u)) {
                        int all_empty = 1;
                        for (uint32_t rem = above; rem; rem &= rem - 1) {
                            int k = __builtin_ctz(rem) & 7;
                            if (list[k].kind != K_TEXT || !g2d_text_line_empty(e, list[k].bg, line)) {
                                all_empty = 0;
                                break;
                            }
                        }
                        if (all_empty) pm = 1u << k3;
                    }
                    if (pm == (1u << k3)) {
                        e->palsh = palsave;
                        for (int k = 0; k < n; k++)
                            if (list[k].kind >= K_AFFINE) {
                                e->ix[list[k].bg - 2] += e->pb[list[k].bg - 2];
                                e->iy[list[k].bg - 2] += e->pd[list[k].bg - 2];
                            }
                        e->direct_row = d3;
                        e->fbflag24 = 0;
                        G2D_STAT(ST_PAINT, 0, mos);
                        return 3;
                    }
                }
            }
        }
#if !defined(__arm__)
        if (covered && g2d_stats_on) st_cover++;
#endif
        /* A text BG visible everywhere can draw the backdrop at transparent texels in the same pass. */
        if (!covered && pm) {
            int first = __builtin_ctz(pm) & 7;
            if (first < 4 && list[first].kind == K_TEXT) {
                int bg = list[first].bg;
                if (((wand >> bg) & 1) && (e->bgcnt[bg] & G2D_BIT(7))) {
                    g2d_bg_text(e, bg, line, out, 1);
                    pm &= pm - 1;
                    covered = 1;
                }
            }
        }
        if (!covered) g2d_fill(out, backdrop, 256);
        for (; pm; pm &= pm - 1) {
            int key = __builtin_ctz(pm), k = key & 7;
            if (k == 4) {                       /* OBJ of priority p */
                int p = 3 - (key >> 3);
                if (objlut) {
                    uint32_t tag = 0x10 | (uint32_t) p;   /* objbuf word >> 27: present, this priority */
                    for (int x = ox0[p]; x < ox1[p]; x++)
                        if ((g2d_objbuf[x] >> 27) == tag) out[x] = g2d_bright1(lut, g2d_objbuf[x]);
                    continue;
                }
                e->objbr = brobj ? e->brsh + 256 : 0;
                if ((wand & 0x10) || !segok) g2d_obj_paint(e, line, out, p, (wand & 0x10) ? 0 : g2d_wmask);
                else {
                    g2d_seg_copy(g2d_scratch, out, &sg, 0x10);
                    g2d_obj_paint(e, line, out, p, 0);
                    g2d_seg_copy(out, g2d_scratch, &sg, 0x10);
                }
                e->objbr = 0;
                continue;
            }
            uint32_t tr = 0;
            int bg = list[k].bg, kind = list[k].kind;
            if (kind == K_3D && d3none) continue;   /* r3d4: every 3D pixel transparent: nothing to paint */
            if (!((wand >> bg) & 1)) {
                winmerge = 1;
                tr = g2d_paint_partial(e, bg, kind, line, out, d3, over3d, segok ? &sg : 0);
            } else if (kind == K_3D && over3d) g2d_bg_3d_over(d3, out);
            else tr = g2d_draw_bg(e, bg, kind, line, out, d3);
            if (tr && tg2) {                    /* translucent 3D with second targets: it blends after all */
                e->palsh = palsave;
                G2D_STAT(ST_LAYERED_3D, SR_3DTR, mos);
                goto layered;
            }
        }
        e->palsh = palsave;
        if (uniform && !brpal) g2d_bright(out, (int) m, e->bldy);
        G2D_STAT(brpal ? ST_PAINT_BRPAL : uniform ? ST_PAINT_UNIFORM : winmerge ? ST_PAINT_WIN : ST_PAINT, 0, mos);
    } else {
#if !defined(__arm__)
        if (g2d_stats_on) {
            uint32_t why = g2d_force_layered ? SR_FORCE : 0;
            if (tg2 && (objflags & G2D_OBJ_SEMI)) why |= SR_SEMI;
            if (m == 1 && tg1a && tg2) why |= SR_ALPHA;
            if (needb && !uniform) {
                if (win) why |= SR_BWIN;
                if (ids & ~tg1) why |= SR_BTG;
                if (d3 && tg2) why |= SR_B3D;
            }
            G2D_STAT(ST_LAYERED, why, mos);
        }
#endif
    layered:
        /* ---- layered path ---- */
        if (win && !wm_built) g2d_build_wmask(e, line, fbrow, g2d_wmask, owdirect);
        if (objflags && !objbuf_used) {
            g2d_obj_line(e, line, g2d_objbuf, ox0, ox1);
            objbuf_used = 1;
        }
        g2d_layered(e, line, list, n, prio, d3, backdrop, win, out);
    }
    if (objbuf_used)
        for (int x = oa; x < ob; x++) g2d_objbuf[x] = 0;

    /* the affine reference points advance for every rotscale BG drawn (gpu_2d.cpp:615-616, 730-731, 825-826) */
    for (int k = 0; k < n; k++)
        if (list[k].kind >= K_AFFINE) {
            e->ix[list[k].bg - 2] += e->pb[list[k].bg - 2];
            e->iy[list[k].bg - 2] += e->pd[list[k].bg - 2];
        }

    /* master brightness (gpu_2d.cpp:399-423) applies to the row after the display mode */
    uint32_t mb = e->mbright, f = mb & 0x1F, mm = (mb >> 14) & 3;
    if (f > 16) f = 16;
    int bright = f && (mm == 1 || mm == 2);

    /* display mode (gpu_2d.cpp:377-396): out is fbrow in mode 1, else raw or a scratch line. In mode 1 without
     * master brightness the row is the raw line: nothing copied, the caller points the raw line at the row */
    int ret = 1;
    switch (dmode) {
    case 0: g2d_fill(fbrow, 0xFFFFFFFFu, 256); break;
    case 1:
        if (!raw) break;
        if (bright) g2d_copy(raw, fbrow, 256);
        else ret = 2;
        break;
    case 2: e->vram_display(e->ctx, line, fbrow); break;
    case 3: break; /* display FIFO: NooDS leaves the row as it was */
    }

    if (bright) g2d_bright(fbrow, mm == 1 ? 2 : 3, f);
    /* what the row holds now (Gpu2D::noteDrawn's rule): BIT(24) possible after display mode 0 or 3 unless master
     * brightness rewrote the row */
    e->fbflag24 = (uint8_t) ((dmode == 0 || dmode == 3) && !bright);
    return ret;
}

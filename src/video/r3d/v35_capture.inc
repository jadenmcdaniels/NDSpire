/* A tagged LUT contains synthetic, nonzero nonopaque keys in the unused
 * 25th bit. No changes to scan_*, PAL IDs, depth, or assembly are required. */
typedef struct {
    uint8_t n, alpha;
    uint16_t sx, sy, len;
    uint32_t payload[250];
} Overlay;

typedef struct {
    uint8_t type, top, bottom, column;
    int32_t xl, xr, dxl, dxr;
    int16_t sl, sr, el, er;
    int32_t t0, dt;
    uint16_t w0, w1;
} OverlayTile;
_Static_assert(sizeof(OverlayTile) == 40, "tile layout");

static uint32_t ovlLut[7][256];
static const r3df_tex *ovlTexture;
static Overlay *ovlRecord;
static int ovlRejected;
static scan_job *ovlTouched[7];

static void ovl_init(void) {
    for (unsigned j = 0; j < 7; j++)
        for (unsigned i = 0; i < 256; i++) ovlLut[j][i] = 0x1000000u | ((j + 1) << 8) | i;
}

static uint8_t ovlAlphaCache[R3DF_TEX_ENTRIES];
static unsigned ovlSavedN;
static uint16_t ovlSavedIdx[256];
static uint32_t ovlSavedCol[256];
static int saveMinY, saveMaxY;

/* Call with actual decoded texture dimensions and cache the result only
 * while both bytes and LUT are live. Zero means ineligible. */
static unsigned ovl_alpha(const r3df_tex *t, unsigned sx, unsigned sy) {
    if (!t || !sx || !sy || sx > 1024 || sy > 1024 || t->shT > 10 || (1u << t->shT) != sx ||
        t->kind != R3DF_TEX_IDX8 || !t->lutN || t->lutN > 256)
        return 0;
    const uint8_t *d = t->data;
    if (d[0] >= t->lutN) return 0;
    unsigned first = t->lut[d[0]], a = first >> 18, distinct = 0;
    if (!a || a >= 63) return 0;
    for (unsigned i = 0; i < sx * sy; i++) {
        if (d[i] >= t->lutN) return 0;
        unsigned c = t->lut[d[i]];
        if (c >> 18 != a) return 0;
        distinct |= c != first;
    }
    return distinct ? a : 0;
}

static unsigned ovl_alpha_cached(const r3df_tex *t, unsigned sx, unsigned sy) {
    if (!t || !sx || !sy || sx > 1024 || sy > 1024 || t->shT > 10 || (1u << t->shT) != sx ||
        t->kind != R3DF_TEX_IDX8 || !t->lutN || t->lutN > 256)
        return 0;
    unsigned ref = (unsigned)(t - strip_tex_entries);
    if (!strip_tex_dirty && ref < R3DF_TEX_ENTRIES && t->k2 == (sx | (sy << 16))) {
        unsigned cached = ovlAlphaCache[ref];
        if (cached) return cached == 255 ? 0 : cached;
        unsigned a = ovl_alpha(t, sx, sy);
        ovlAlphaCache[ref] = a ? (uint8_t)a : 255;
        return a;
    }
    return ovl_alpha(t, sx, sy);
}

static void ovl_begin(Overlay *o, const r3df_tex *t, unsigned sx, unsigned sy, unsigned alpha) {
    ovlRejected = 0;
    ovlSavedN = 0;
    ovlTexture = t;
    ovlRecord = alpha && alpha < 63 && t && r3df_scan_palette >= 3 ? o : NULL;
    if (o) {
        o->n = 0;
        o->len = 0;
        o->alpha = alpha;
        o->sx = sx;
        o->sy = sy;
    }
}

/* Call only for the chosen texture after shape setup. Vertex W endpoints
 * along each horizontal side agree by construction in r3df_scan_shapes. */
static __attribute__((noinline)) void ovl_capture(const r3df_poly *p, scan_job *j, const r3d_vertex *v) {
    Overlay *o = ovlRecord;
    const r3d_poly *a = p->p;
    unsigned tile = j->flags & SCAN_TILE;
    unsigned len = tile ? sizeof(OverlayTile) : 4 + sizeof *a + a->size * sizeof *v;
    if (o->n >= 7 || o->len + len > sizeof o->payload || p->color != 0xffffff || !p->flat || !p->trans ||
        j->lut != p->tex->lut || (j->flags & (SCAN_GOUR | SCAN_MOD)) || a->sizeS != o->sx || a->sizeT != o->sy) {
        ovlRejected = 1;
        return;
    }
    uint8_t *q = (uint8_t *)o->payload + o->len;
    if (tile) {
        unsigned w0 = 0, w1 = 0;
        for (int k = 0; k < a->size; k++) {
            if (v[k].y == p->top) w0 = scan_w(v + k, a->wShift);
            if (v[k].y == p->bot) w1 = scan_w(v + k, a->wShift);
        }
        OverlayTile b = {1,     j->top, j->bottom, !!(j->flags & SCAN_COLUMN),
                         j->xl, j->xr,  j->dxl,    j->dxr,
                         j->sl, j->sr,  j->el,     j->er,
                         j->t0, j->dt,  w0,        w1};
        memcpy(q, &b, sizeof b);
    } else {
        memset(q, 0, 4);
        memcpy(q + 4, a, sizeof *a);
        memcpy(q + 4 + sizeof *a, v, a->size * sizeof *v);
    }
    o->len += len;
    ovlTouched[o->n] = j;
    j->lut = ovlLut[o->n++];
}

/* A palette failure may continue with the same scan jobs in the ordinary
 * renderer. Restore real LUTs before that path can draw anything. */
static __attribute__((noinline)) void ovl_cancel(void) {
    for (unsigned i = 0; i < ovlRecord->n; i++) ovlTouched[i]->lut = ovlTexture->lut;
    ovlRecord = NULL;
    ovlRejected = 1;
}

/* Bit 31 cannot occur in a normal scanPalette color. Original keys use
 * no more than 24 source bits plus six polygon ID bits. */
static inline uint32_t ovl_real(unsigned c) {
    if (!(c >> 31)) return c;
    unsigned old = c & 1023, ix = (c >> 10) & 255;
    return scan_blend(scanPalette[old], ovlTexture->lut[ix]) | (1u << 26);
}

/* Replace the intern on a successful (different ID) translucent mix.
 * A later unsuppressed blend rejects admission but the visible draw still
 * receives the exact normal result. A solid overwrite or edge finish just
 * replaces the token. Only the original opaque ID determines edges. */
static inline uint32_t ovl_mix(unsigned old, unsigned key) {
    unsigned id = key & 63, src = key >> 6, x = scanPalette[old];
    if (x >> 31) {
        ovlRejected = 1;
        x = ovl_real(x);
        if (src >> 24) src = ovlTexture->lut[src & 255];
    }
    if (src >> 24) return r3df_pal_intern(0x80000000u | ((src & 2047) << 10) | old, palWork->id[old], id);
    return r3df_pal_intern(scan_blend(x, src), palWork->id[old], id);
}

/* Call after copying scanPalette to the visible framebuffer palette.
 * Leave the codec's palette in scanPalette. A symbol contains a job in
 * bits 27..29 and the exact unblended underlying color in bits 0..26. */
static __attribute__((noinline)) void ovl_finish(uint32_t *visible) {
    ovlSavedN = 0;
    for (unsigned b = 0; b < 2; b++) {
        for (unsigned i = 512 * b; i < palWork->used[b]; i++) {
            unsigned c = scanPalette[i];
            if (c >> 31) {
                unsigned old = c & 1023, job = (c >> 18) & 7;
                uint32_t real = ovl_real(c);
                visible[i] = real;
                if (ovlSavedN < 256) {
                    ovlSavedIdx[ovlSavedN] = (uint16_t)i;
                    ovlSavedCol[ovlSavedN] = real;
                }
                ovlSavedN++;
                scanPalette[i] = scanPalette[old] | (job << 27);
            }
        }
    }
}
enum { MAXTAIL = 4, MAXAREA = 2047, MAXOP = 32, MAXR = 768 };
typedef struct {
    unsigned z;
    int16_t x, y, w, h;
} Box;
typedef struct {
    unsigned n, used, nr;
    Box box[MAXTAIL];
    unsigned op[MAXOP];
    unsigned short runs[MAXR];
} Meta;
static Meta me;
static unsigned depthProfile[32];
static int have, disable;
/* Past the packed output palette and scan scratch. The full-frame
 * fallback clears row ownership before it can reuse this memory. */
static unsigned (*payload)[MAXAREA];
_Static_assert(sizeof(pal_scratch) + MAXTAIL * MAXAREA * sizeof(unsigned) <= (R3DF_PALETTE_OFFSET - 1024) * 4,
               "payload scratch");
static unsigned rejectCode;
static __attribute__((noinline)) void saveband(uint32_t z[][256], int y) {
    if (y + 3 < saveMinY || y > saveMaxY) return;
    unsigned minZ = (-(palWork->bias >> 8)) & 0xffffffu;
    const uint8_t *tr = palWork->trans;
    for (unsigned k = 0; k < me.n + have; k++) {
        Box a = me.box[k];
        if (y + 4 < a.y || y > a.y + a.h) continue;
        int isOpt = (k == me.n);
        for (int i = 0; i < 4; i++) {
            int yy = y + i;
            if (yy < a.y - 1 || yy > a.y + a.h) continue;
            unsigned *p = z[i] + a.x;
            unsigned ids = 0;
            if (a.x) ids |= p[-1];
            if (a.x + a.w < 256) ids |= p[a.w];
            int dy = yy - a.y;
            if ((unsigned)dy < (unsigned)a.h) {
                unsigned depth = isOpt ? depthProfile[dy] : a.z;
                unsigned *d = payload[k] + dy * a.w;
                if (!isOpt) {
                    if (depth >= minZ) {
                        unsigned diff = depth - minZ;
                        unsigned thr = diff >= 0x1fffffu ? ~0u : ((diff << 11) | 2047u);
                        for (int j = 0; j < a.w; j++) {
                            unsigned v = p[j];
                            ids |= v;
                            if (v <= thr) d[j] = 1;
                        }
                    } else {
                        for (int j = 0; j < a.w; j++) ids |= p[j];
                    }
                } else {
                    if (depth >= minZ) {
                        unsigned diff = depth - minZ;
                        unsigned thr = diff >= 0x1fffffu ? ~0u : ((diff << 11) | 2047u);
                        for (int j = 0; j < a.w; j++) {
                            unsigned v = p[j];
                            ids |= v;
                            if (v <= thr)
                                d[j] = 1;
                            else if (!tr[v & 1023])
                                d[j] |= 32;
                        }
                    } else {
                        for (int j = 0; j < a.w; j++) {
                            unsigned v = p[j];
                            ids |= v;
                            if (!tr[v & 1023]) d[j] |= 32;
                        }
                    }
                }
            } else {
                for (int j = 0; j < a.w; j++) ids |= p[j];
            }
            if (ids & 512) {
                if (isOpt)
                    disable = 1;
                else
                    rejectCode |= 1;
            }
        }
    }
}
static inline void admitSource(unsigned *ptr, unsigned c, unsigned id, unsigned z, unsigned target) {
    if (!c || (!(c >> 18))) return;
    if ((c >> 18) == 63) {
        if (z == target) rejectCode |= 2;
        return;
    }
    if (z >= target) return;
    unsigned prev = *ptr & 31;
    if (prev && (*ptr >> 26) == id) return;
    if ((me.op[prev] >> 24) & 1) {
        rejectCode |= 4;
        return;
    }
    if (c >> 24) c &= ~255u;
    unsigned word = c | (prev << 27) | ((!id) << 25), i = 2;
    while (i < me.used && me.op[i] != word) i++;
    if (i == me.used) {
        if (i >= MAXOP) {
            rejectCode |= 8;
            return;
        }
        me.op[me.used++] = word;
    }
    *ptr = (id << 26) | i;
}
/* The geometry key includes material addresses. The decoded texture check here is
 * in addition to the ordinary source validation in r3df_tex_get. */
#include "v35_view.h"
void *v35_stage(unsigned bytes) {
    ringKeyOk = 0;
    return bytes <= sizeof(lblk[RING]) ? (void *)RING_MEM : NULL;
}
typedef struct {
    unsigned disp, clear, depth, cuts, stream, scancuts, useAsm, edge[8];
} V35Regs;
typedef struct {
    V35Regs regs;
    unsigned count, room, ndep;
    uint8_t available[48];
    struct {
        uint32_t k0, k1, k2;
        uint16_t expect, pad;
    } deps[128];
    Overlay ov;
} V35State;
_Static_assert(SCAN_ACTIVE <= 255, "remaining scan capacity fits in byte");
static V35State scratchView;
static uint8_t *views[256];
static unsigned viewEpoch;
/* Depth and ID conflicts often persist across neighbouring views.
 * Delay new recordings only. Hits always get a chance to replay. */
static unsigned holdoff, penalty;
static uint8_t scanDelay[256];
static V35State *record;
static const r3d_ctx *activeCtx;
static const r3d_poly *pp;
static const r3d_vertex *vv;
static int npoly;
static unsigned started, used0, used1, extra;
static unsigned char seen[R3DF_TEX_ENTRIES];
static uint16_t actorTable[256];
static unsigned nactor, ncolors, overflow;
static uint32_t *colors;
static unsigned actorColor(unsigned color) {
    unsigned pos = (color * 2654435761u) >> 24;
    while (actorTable[pos]) {
        unsigned ix = actorTable[pos];
        if (colors[ix] == color) return ix;
        pos = (pos + 1) & 255;
    }
    if (nactor == 255 || ncolors >= 1024) {
        overflow = 1;
        return 0;
    }
    ++nactor;
    colors[ncolors] = color;
    if (r3df_lcd.on) r3df_lcd.lut[ncolors] = r3df_lcd_565(color);
    return actorTable[pos] = ncolors++;
}
#define V35_OVL 65534u
static __attribute__((noinline)) void track(const r3df_poly *p, scan_job *j, const r3d_vertex *v) {
    const r3d_poly *a = p->p;
    const r3df_tex *tex = p->tex;
    unsigned ref = tex - strip_tex_entries;
    /* Every ordinary source binding is fixed by the geometry witness.
     * A prior ineligible use keeps the entire source ordinary. */
    if (!seen[ref]) {
        if (record->ndep >= 128) {
            rejectCode |= 16;
            return;
        }
        seen[ref] = 1;
        unsigned index = record->ndep++;
        unsigned expected = strip_tex_ids[ref];
        if (!ovlRecord && p->trans && (a->textureFmt == 1 || a->textureFmt == 6) && p->flat &&
            p->color == 0xffffff && j->lut == tex->lut) {
            unsigned alpha = ovl_alpha_cached(tex, a->sizeS, a->sizeT);
            if (alpha) {
                ovl_begin(&record->ov, tex, a->sizeS, a->sizeT, alpha);
                expected = V35_OVL;
            }
        }
        record->deps[index].k0 = tex->k0;
        record->deps[index].k1 = tex->k1;
        record->deps[index].k2 = tex->k2;
        record->deps[index].expect = (uint16_t)expected;
        record->deps[index].pad = 0;
    }
    if (ovlRecord && tex == ovlTexture) ovl_capture(p, j, v);
}
#if defined(V35_VERIFY) || defined(V35_TRACE)
#include <stdio.h>
static unsigned v35_calls, v35_stores, v35_admits, v35_hits, v35_selected, v35_tried;
static int v35_path, v35_id, v35_bg;
static const char *v35_reason;
#define V35_COUNT(x)                                                                                               \
    do {                                                                                                           \
        x;                                                                                                         \
    } while (0)
#define V35_FAIL(cause) (v35_reason = (cause), 0)
static void v35_line(int good) {
    fprintf(stderr,
            "V35 f=%u n=%d bg=%d id=%d path=%d result=%s calls=%u selected=%u stores=%u admits=%u tries=%u hits=%u "
            "rej=%u used=%u/%u colors=%u extra=%u ov=%d\n",
            r3df_st.frames, npoly, v35_bg, v35_id, v35_path, good ? "ok" : v35_reason, v35_calls, v35_selected,
            v35_stores, v35_admits, v35_tried, v35_hits, rejectCode, used0, used1, ncolors, extra, ovlRejected);
}
#else
#define V35_COUNT(x)                                                                                               \
    do {                                                                                                           \
    } while (0)
#define V35_FAIL(cause) 0
#endif

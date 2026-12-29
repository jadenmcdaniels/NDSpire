/* Input is the decoded 16-bit image with
 * a private output palette copied from the codec dictionary. Append up to
 * 255 blend colors to that copy only. Do not mutate cached ancestors. */
typedef struct {
    uint32_t cache[256];
    unsigned used, count, failed;
    uint32_t *colors;
    const uint32_t *lut;
} OverlayPatch;

static __attribute__((noinline)) unsigned ovl_add(OverlayPatch *p, unsigned key, unsigned slot) {
    while (p->cache[slot]) {
        if ((p->cache[slot] >> 10) == key) return p->cache[slot] & 1023;
        slot = (slot + 1) & 255;
    }
    if (p->count >= 255 || p->used >= 1024) {
        p->failed = 1;
        return 0;
    }
    unsigned c = p->colors[(key >> 8) & 1023] & 0x7ffffffu;
    unsigned out = p->used++;
    p->count++;
    p->colors[out] = scan_blend(c, p->lut[key & 255]) | (1u << 26);
    if (r3df_lcd.on) r3df_lcd.lut[out] = r3df_lcd_565(p->colors[out]);
    p->cache[slot] = (key << 10) | out;
    return out;
}

static inline unsigned ovl_patch_tok(OverlayPatch *p, uint16_t *dst, unsigned id, unsigned ix) {
    unsigned key = (1u << 18) | (id << 8) | ix;
    unsigned slot = (key * 2654435761u) >> 24;
    unsigned hit = p->cache[slot];
    unsigned token = (hit >> 10) == key ? (hit & 1023) : ovl_add(p, key, slot);
    *dst = (uint16_t)token;
    return token;
}

static void ovl_quad(OverlayPatch *p, const OverlayTile *b, const r3df_tex *t, unsigned sy, uint16_t *dst,
                     unsigned job, int cx0, int cy0, int cx1, int cy1) {
    int y0 = b->top > cy0 ? b->top : cy0;
    int y1 = b->bottom < cy1 ? b->bottom : cy1;
    if (y0 > y1) return;
    int xl0 = b->xl + (y0 - b->top) * b->dxl;
    int xr0 = b->xr + (y0 - b->top) * b->dxr;
    int w0 = b->w0, w1 = b->w1;
    scan_edge e = {.w0 = w0, .w1 = w1, .len = b->bottom - b->top + 1, .wa = (w0 >> 1) + ((w0 & 1) && !(w1 & 1))};
    int sh = t->shT, ms = (1 << sh) - 1, mt = sy - 1;
    const uint32_t *col = p->colors;
    for (int y = y0; y <= y1; y++) {
        int xl = xl0 >> 16, xr = xr0 >> 16;
        xl0 += b->dxl;
        xr0 += b->dxr;
        if (xl >= 256) continue;
        if (xr < xl) xr = xl;
        int x0 = xl > cx0 ? xl : cx0;
        int x1 = xr < cx1 ? xr : cx1;
        if (x0 > x1) continue;
        int w = xr - xl + 1, f = scan_factor(&e, y - b->top);
        int sl = b->sl + (((b->el - b->sl) * f) >> 9), sr = b->sr + (((b->er - b->sr) * f) >> 9);
        int tl = b->t0 + ((b->dt * f) >> 9);
        int colmode = b->column;
        const uint8_t *tex = (const uint8_t *)t->data + (colmode ? ((tl >> 4) & ms) : (((tl >> 4) & mt) << sh));
        int ds = (sr - sl) * 16, s = sl * 4096;
        unsigned step = w > 1 ? (rcp32[w] >> 8) + 1 : 1 << 24;
        if (!((w0 + (((w1 - w0) * f) >> 9)) & 127)) {
            ds = ceil_step(sr - sl, rcp_make(w), 12);
            step = 65536;
        }
        uint16_t *row = dst + y * 256;
        uint16_t *const lrow = r3df_lcd.on ? r3df_lcd.at + y * r3df_lcd.dy : NULL;
        const int ldx = r3df_lcd.dx;
        const uint16_t *const llut = r3df_lcd.lut;
        unsigned q = (unsigned)(x0 - xl) * step;
        if (!colmode) {
            for (int x = x0; x <= x1; x++, q += step) {
                unsigned id = row[x];
                if ((col[id] >> 27) != job) continue;
                int tx = (s + ds * (int)(q >> 16)) >> 16;
                unsigned tok = ovl_patch_tok(p, row + x, id, tex[tx & ms]);
                if (lrow) lrow[x * ldx] = llut[tok];
            }
        } else {
            for (int x = x0; x <= x1; x++, q += step) {
                unsigned id = row[x];
                if ((col[id] >> 27) != job) continue;
                int tx = (s + ds * (int)(q >> 16)) >> 16;
                unsigned tok = ovl_patch_tok(p, row + x, id, tex[(tx & mt) << sh]);
                if (lrow) lrow[x * ldx] = llut[tok];
            }
        }
    }
}

static void ovl_general(OverlayPatch *p, scan_job *j, uint16_t *dst, unsigned job, int cx0, int cy0, int cx1, int cy1) {
    int y0 = j->top > cy0 ? j->top : cy0;
    int y1 = j->bottom < cy1 ? j->bottom : cy1;
    const uint32_t *col = p->colors;
    for (int y = y0; y <= y1; y++) {
        const scan_span *a = j->sp + y - j->top;
        int x = a->x, width = a->width;
        if (!width) continue;
        int i0 = cx0 > x ? cx0 - x : 0;
        int i1 = x + width - 1 < cx1 ? width - 1 : cx1 - x;
        if (i0 > i1) continue;
        int s = a->s0 * 4096, t = a->t0 * 4096, ds = a->s1 - a->s0, dt = a->t1 - a->t0;
        int lin = a->w0 == a->w1 && !(a->w0 & 127);
        if (lin) {
            rcp rw = rcp_make(width);
            ds = ceil_step(ds, rw, 12);
            dt = ceil_step(dt, rw, 12);
        } else {
            ds *= 16;
            dt *= 16;
        }
        int dx = a->w0 - a->w1, den = a->w1 * width;
        int ms = j->mask & 1023, mt = (j->mask >> 10) & 1023, sh = j->mask >> 20;
        unsigned partial = (rcp32[width] >> 8) + 1;
        uint16_t *row = dst + y * 256 + x;
        uint16_t *const lrow = r3df_lcd.on ? r3df_lcd.at + y * r3df_lcd.dy + x * r3df_lcd.dx : NULL;
        const int ldx = r3df_lcd.dx;
        const uint16_t *const llut = r3df_lcd.lut;
        for (int i = i0; i <= i1; i++) {
            unsigned id = row[i];
            if ((col[id] >> 27) != job) continue;
            int q = lin   ? i
                    : !dx ? (int)((partial * i) >> 16)
                          : (int)r3df_udiv(((unsigned)a->w0 * i) << 8, (unsigned)(den + dx * i));
            int tx = (s + ds * q) >> 16, ty = (t + dt * q) >> 16;
            if (j->flags & SCAN_FLIP) {
                const r3d_poly *a0 = j->poly;
                tx = scan_coord(tx, a0->sizeS, a0->repeatS, a0->flipS);
                ty = scan_coord(ty, a0->sizeT, a0->repeatT, a0->flipT);
            }
            unsigned tok = ovl_patch_tok(p, row + i, id, j->tex[((ty & mt) << sh) + (tx & ms)]);
            if (lrow) lrow[i * ldx] = llut[tok];
        }
    }
}

/* General jobs were not tiles during original shape setup. Shape selection
 * and projected vertices must remain identical. Uses transient ringB only. */
static __attribute__((noinline)) int ovl_rebuild(OverlayPatch *patch, const uint8_t *q, const r3df_tex *t,
                                                 uint16_t *dst, unsigned job, unsigned disp,
                                                 int cx0, int cy0, int cx1, int cy1) {
    scan_mem *m = (scan_mem *)(void *)RING_MEM;
    ringKeyOk = 0;
    memset(m->curves, 0, sizeof m->curves);
    uint32_t *cursor = (uint32_t *)(void *)(m + 1), *end = (uint32_t *)(void *)(RING_MEM + RING);
    r3d_poly a;
    memcpy(&a, q, sizeof a);
    q += sizeof a;
    a.vertices = 0;
    r3d_vertex v[10];
    memcpy(v, q, a.size * sizeof *v);
    r3d_ctx cc = {.verts = v, .disp3DCnt = disp};
    int top = 192, bot = 0, flip = (a.repeatS && a.flipS) || (a.repeatT && a.flipT);
    for (int i = 0; i < a.size; i++) {
        if (v[i].y < top) top = v[i].y;
        if (v[i].y > bot) bot = v[i].y;
        flip |= (!a.repeatS && (unsigned)v[i].s >= (unsigned)a.sizeS << 4) ||
                (!a.repeatT && (unsigned)v[i].t >= (unsigned)a.sizeT << 4);
    }
    bot += bot == top;
    r3df_poly p = {.p = &a,
                   .ctx = &cc,
                   .top = top,
                   .bot = bot,
                   .tex = t,
                   .flat = 1,
                   .color = 0xffffff,
                   .trans = 1,
                   .kflags = R3DF_KF_TEX8 | (flip ? R3DF_KF_FLIP : 0)};
    scan_job j = {.top = top,
                  .bottom = bot - 1,
                  .rcp = rcp32,
                  .flags = a.id | SCAN_TRANS | (flip ? SCAN_FLIP : 0),
                  .tex = t->data,
                  .lut = t->lut,
                  .mask = (a.sizeS - 1) | (a.sizeT - 1) << 10 | (unsigned)t->shT << 20};
    if (!r3df_scan_shapes(m, &cursor, end, &p, &j) || (j.flags & SCAN_TILE)) return 0;
    ovl_general(patch, &j, dst, job, cx0, cy0, cx1, cy1);
    return sizeof a + a.size * sizeof *v;
}

/* Revalidate decoded alpha before publishing the overlay. */
static __attribute__((noinline)) unsigned ovl_repaint(const Overlay *o, const r3df_tex *t, unsigned sx, unsigned sy,
                                                      uint16_t *dst, uint32_t *colors, unsigned used,
                                                      unsigned disp, int cx0, int cy0, int cx1, int cy1) {
    if (!o || !o->n) return used;
    if (sx != o->sx || sy != o->sy || !o->alpha || ovl_alpha_cached(t, sx, sy) != o->alpha) return 0;
    static OverlayPatch patch;
    memset(patch.cache, 0, sizeof patch.cache);
    patch.used = used;
    patch.count = patch.failed = 0;
    patch.colors = colors;
    patch.lut = t->lut;
    const uint8_t *q = (const uint8_t *)o->payload;
    for (unsigned job = 1; job <= o->n; job++) {
        if (*q) {
            OverlayTile b;
            memcpy(&b, q, sizeof b);
            q += sizeof b;
            ovl_quad(&patch, &b, t, sy, dst, job, cx0, cy0, cx1, cy1);
        } else {
            int len = ovl_rebuild(&patch, q + 4, t, dst, job, disp, cx0, cy0, cx1, cy1);
            if (!len) return 0;
            q += 4 + len;
        }
    }
    return patch.failed ? 0 : patch.used;
}

static int suffix(int i) {
    const r3d_poly *a = pp + i;
    if (!a->textureFmt || a->size != 4 || a->id || a->alpha != 63 || a->mode || a->wBuffer || a->depthTestEqual ||
        a->transNewDepth || a->textureFmt == 1 || a->textureFmt == 6)
        return 0;
    const r3d_vertex *v = vv + a->vertices;
    for (int k = 0; k < 4; k++)
        if (v[k].z != v[0].z || v[k].color != 262143) return 0;
    return 1;
}
static int startTail(unsigned *defPre) {
    int t = npoly;
    unsigned pre = *defPre;
    while (t > 0) {
        if (pre && (unsigned)t <= pre) {
            v35_ensure_decoded(pp);
            *defPre = pre = 0;
        }
        if (!suffix(t - 1)) break;
        t--;
    }
    return t;
}
static unsigned short offsets[MAXTAIL];
static unsigned applyOp(unsigned c, unsigned ix);
static unsigned prediction[32];
static Box forecast;
static scan_job optjob;
static int optMode;
static unsigned char *optAt;
static unsigned *optColor;
static uint32_t optCurves[512];

static int optional(int t) {
    const r3d_poly *a = pp + t - 1;
    if (t <= 1 || a->size != 4 || a->id || !a->alpha || a->mode || a->wBuffer || a->depthTestEqual ||
        a->transNewDepth || !a->textureFmt || a->textureFmt == 1 || a->textureFmt == 6 || a->wShift < -30 || a->wShift > 30 ||
        a->crossed > 1)
        return 0;
    const r3d_vertex *v = vv + a->vertices;
    if (!a->sizeS || !a->sizeT) return 0;
    r3df_tex temp = {.kind = R3DF_TEX_IDX8, .shT = __builtin_ctz(a->sizeS)};
    const r3df_tex *tex = &temp;
    int top = 192, bot = 0, flip = (a->repeatS && a->flipS) || (a->repeatT && a->flipT);
    for (int i = 0; i < 4; i++) {
        if (v[i].color != 262143 || (unsigned)v[i].x > 256 || (unsigned)v[i].y > 192 ||
            (unsigned)v[i].z >= 0x1000000u || scan_w(v + i, a->wShift) - 1u >= 32767u)
            return 0;
        if (v[i].y < top) top = v[i].y;
        if (v[i].y > bot) bot = v[i].y;
        flip |= (!a->repeatS && (unsigned)v[i].s >= (unsigned)a->sizeS << 4) ||
                (!a->repeatT && (unsigned)v[i].t >= (unsigned)a->sizeT << 4);
    }
    if (!top || bot >= 192 || top >= bot || bot - top > 32 || tex->kind != R3DF_TEX_IDX8) return 0;
    scan_mem *m = (scan_mem *)(void *)RING_MEM;
    memset(m->curves, 0, sizeof m->curves);
    uint32_t *cursor = optCurves;
    r3df_poly p = {.p = a,
                   .ctx = activeCtx,
                   .top = top,
                   .bot = bot,
                   .tex = tex,
                   .flat = 1,
                   .color = 0xffffff,
                   .trans = a->alpha < 63,
                   .kflags = R3DF_KF_TEX8 | (flip ? R3DF_KF_FLIP : 0)};
    scan_job j = {.top = top,
                  .bottom = bot - 1,
                  .rcp = rcp32,
                  .flags = flip ? SCAN_FLIP : 0,
                  .tex = tex->data,
                  .lut = tex->lut,
                  .mask = (a->sizeS - 1) | (a->sizeT - 1) << 10 | (unsigned)tex->shT << 20};
    if (!r3df_scan_shapes(m, &cursor, optCurves + 512, &p, &j) || !(j.flags & SCAN_TILE) || (j.flags & SCAN_COLUMN))
        return 0;
    optjob = j;
    return 1;
}
static void predict() {
    scan_job j = optjob;
    int l = 256, r = 0, h = j.bottom - j.top + 1;
    for (int y = 0; y < h; y++) {
        int x = j.xl >> 16, b = j.xr >> 16;
        if (x < l) l = x;
        if (x > b) b = x;
        if (b >= r) r = b + 1;
        j.xl += j.dxl;
        j.xr += j.dxr;
        prediction[y] = j.curve[y].zd >> 8;
    }
    l = l > 64 ? l - 64 : 0;
    r = r < 192 ? r + 64 : 256;
    if ((r - l) * h <= MAXAREA)
        forecast = (Box){0, l, j.top, r - l, h};
    else
        forecast = (Box){0};
}
static int prepOptional(int t, uint16_t *dst) {
    if (!have) return 0;
    Box a = me.box[me.n];
    scan_job j = optjob;
    const r3d_poly *p = pp + t - 1;
    const r3df_tex *tex = r3df_tex_get(activeCtx, p);
    if (!tex || tex->kind != R3DF_TEX_IDX8 || (p->alpha < 63 && tex->lutN > 64 && j.bottom + 1 - j.top < 4))
        return 0;
    j.tex = tex->data;
    j.lut = tex->lut;
    if (a.y != j.top || j.bottom != a.y + a.h - 1) return 0;
    const unsigned short *r = me.runs + offsets[me.n];
    for (int i = 0; i < a.w * a.h;) {
        unsigned q = *r++;
        memset(optAt + i, q >> 10, q & 1023);
        i += q & 1023;
    }
    memset(optColor, 0, 4 * a.w * a.h);
    for (int y = j.top; y <= j.bottom; y++) {
        int xl = j.xl >> 16, xr = j.xr >> 16;
        j.xl += j.dxl;
        j.xr += j.dxr;
        if (xr < xl) xr = xl;
        if (xl < a.x || xr >= a.x + a.w || !xl || xr >= 255) return 0;
        const scan_curve *c = j.curve + y - j.top;
        if (c->zd >> 8 != depthProfile[y - j.top]) return 0;
        int w = xr - xl + 1, f = c->f;
        int sl = j.sl + (((j.el - j.sl) * f) >> 9), sr = j.sr + (((j.er - j.sr) * f) >> 9);
        int tl = j.t0 + ((j.dt * f) >> 9);
        int ms = j.mask & 1023, mt = (j.mask >> 10) & 1023, sh = j.mask >> 20;
        const uint8_t *src = j.tex + (((tl >> 4) & mt) << sh);
        int ds = (sr - sl) * 16, s = sl * 4096;
        unsigned step = w > 1 ? (rcp32[w] >> 8) + 1 : 1 << 24;
        if (c->zd & 1) {
            ds = ceil_step(sr - sl, rcp_make(w), 12);
            step = 65536;
        }
        unsigned q = 0;
        uint16_t *const lrow = r3df_lcd.on ? r3df_lcd.at + y * r3df_lcd.dy : NULL;
        const int ldx = r3df_lcd.dx;
        const uint16_t *const llut = r3df_lcd.lut;
        for (int x = xl; x <= xr; x++, q += step) {
            int tx = (s + ds * (int)(q >> 16)) >> 16;
            unsigned color = j.lut[src[tx & ms]];
            if (!(color >> 18)) continue;
            if (color >> 18 != 63) return 0;
            int index = (y - a.y) * a.w + x - a.x;
            if (p->alpha == 63) {
                unsigned op = optAt[index] & 31;
                if (op == 1) continue;
                color |= 1u << 26;
                unsigned tok = actorColor(op ? applyOp(color, op) : color);
                dst[y * 256 + x] = (uint16_t)tok;
                if (lrow) lrow[x * ldx] = llut[tok];
            } else
                color = scan_mod(color, (p->alpha << 18) | 262143);
            optColor[index] = color;
        }
    }
    optMode = p->alpha;
    return 1;
}
static void finishOptional(uint16_t *dst) {
    if (optMode && optMode < 63) {
        Box a = me.box[me.n];
        const int lcd = r3df_lcd.on, ldx = r3df_lcd.dx, ldy = r3df_lcd.dy;
        const uint16_t *const llut = r3df_lcd.lut;
        for (int y = 0; y < a.h; y++) {
            uint16_t *const lrow = lcd ? r3df_lcd.at + (a.y + y) * ldy + a.x * ldx : NULL;
            for (int x = 0; x < a.w; x++) {
                int ix = y * a.w + x;
                if (optColor[ix] && !(optAt[ix] & 32) && optAt[ix] != 1) {
                    uint16_t *d = dst + (a.y + y) * 256 + a.x + x;
                    unsigned tok = actorColor(scan_blend(colors[*d], optColor[ix]) | (1u << 26));
                    *d = (uint16_t)tok;
                    if (lrow) lrow[x * ldx] = llut[tok];
                }
            }
        }
    }
}

static int startme(int t) {
    me.n = npoly - t;
    if (me.n > MAXTAIL || !me.n) return 0;
    me.used = 2;
    me.op[0] = 0;
    me.op[1] = 1;
    me.nr = 0;
    for (int j = t; j < npoly; j++) {
        int x = 256, r = 0, y = 192, b = 0;
        const r3d_vertex *v = vv + pp[j].vertices;
        for (int a = 0; a < 4; a++) {
            if ((unsigned)v[a].x > 256 || (unsigned)v[a].y > 192) return 0;
            if (x > v[a].x) x = v[a].x;
            if (r < v[a].x) r = v[a].x;
            if (y > v[a].y) y = v[a].y;
            if (b < v[a].y) b = v[a].y;
        }
        x = x > 2 ? x - 2 : 0;
        r = r < 254 ? r + 2 : 256;
        me.box[j - t] = (Box){v->z, x, y, r - x, b - y};
        if ((r - x) * (b - y) > MAXAREA || b <= y || r <= x) return 0;
        memset(payload[j - t], 0, 4 * (r - x) * (b - y));
    }
    have = forecast.h && me.n < MAXTAIL;
    disable = 0;
    if (have) {
        me.box[me.n] = forecast;
        memcpy(depthProfile, prediction, 4 * forecast.h);
        memset(payload[me.n], 0, 4 * forecast.w * forecast.h);
    }
    int minY = 192, maxY = -1;
    for (unsigned k = 0; k < me.n + have; k++) {
        int y0 = me.box[k].y - 1;
        int y1 = me.box[k].y + me.box[k].h;
        if (y0 < minY) minY = y0;
        if (y1 > maxY) maxY = y1;
    }
    saveMinY = minY;
    saveMaxY = maxY;
    return 1;
}
static unsigned sorted[MAXTAIL];
static int finishme() {
    if (ovlRejected || rejectCode) return 0;
    for (int y = 0; y < 192; y++)
        if (activeCtx->out->cov[y] != 3) return 0;
    if (disable) have = 0;
    for (unsigned k = 0; k < me.n + have; k++) {
        int area = me.box[k].w * me.box[k].h;
        offsets[k] = me.nr;
        const unsigned *p = payload[k];
        for (int x = 0; x < area;) {
            unsigned c = p[x];
            int l = x++;
            int lim = l + 1023;
            if (lim > area) lim = area;
            while (x + 4 <= lim && p[x] == c && p[x + 1] == c && p[x + 2] == c && p[x + 3] == c) x += 4;
            while (x < lim && p[x] == c) x++;
            if (me.nr >= MAXR) return 0;
            me.runs[me.nr++] = (unsigned short)((c & 63) << 10 | (x - l));
        }
        if (k == me.n) break;
        int l = k;
        while (l && me.box[sorted[l - 1]].z <= me.box[k].z) {
            sorted[l] = sorted[l - 1];
            l--;
        }
        sorted[l] = k;
    }
    return 1;
}
static int ovlActorTouched;
static unsigned applyOp(unsigned c, unsigned ix) {
    unsigned chain[32], n = 0;
    while (ix) {
        chain[n++] = me.op[ix];
        ix = me.op[ix] >> 27;
    }
    while (n) {
        unsigned a = chain[--n];
        if (a & 0x1000000) {
            c |= (a >> 8 & 7) << 27;
            ovlActorTouched = 1;
        } else
            c = scan_blend(c, a & 0xffffff) | (1u << 26);
    }
    return c;
}

static unsigned char *ops;
static int paint(int t, uint16_t *dst) {
    if ((unsigned)(npoly - t) != me.n) return 0;
    scan_mem *m = (scan_mem *)(void *)RING_MEM;
    memset(m->curves, 0, sizeof m->curves);
    uint32_t *cursor = (uint32_t *)(void *)(m + 1), *end = (uint32_t *)(void *)(RING_MEM + RING);
    for (unsigned z = 0; z < me.n; z++) {
        unsigned k = sorted[z];
        Box b = me.box[k];
        const r3d_poly *a = pp + t + k;
        const r3d_vertex *v = vv + a->vertices;
        if ((unsigned)v->z != b.z) return 0;
        const r3df_tex *tex = r3df_tex_get(activeCtx, a);
        if (!tex) return 0;
        if (a->wShift < -30 || a->wShift > 30 || a->crossed > 1 || tex->kind != R3DF_TEX_IDX8) return 0;
        for (int i = 0; i < tex->lutN; i++)
            if (tex->lut[i] >> 18 != 63 && (i || tex->lut[i] >> 18)) return 0;
        int top = 192, bot = 0, flip = (a->repeatS && a->flipS) || (a->repeatT && a->flipT);
        for (int i = 0; i < 4; i++) {
            if ((unsigned)v[i].x > 256 || (unsigned)v[i].y > 192 || (unsigned)v[i].z >= 0x1000000u ||
                scan_w(v + i, a->wShift) - 1u >= 32767u)
                return 0;
            if (v[i].y < top) top = v[i].y;
            if (v[i].y > bot) bot = v[i].y;
            flip |= (!a->repeatS && (unsigned)v[i].s >= (unsigned)a->sizeS << 4) ||
                    (!a->repeatT && (unsigned)v[i].t >= (unsigned)a->sizeT << 4);
        }
        if (top < b.y || bot > b.y + b.h || bot <= top) return 0;
        r3df_poly p = {.p = a,
                       .ctx = activeCtx,
                       .top = top,
                       .bot = bot,
                       .tex = tex,
                       .flat = 1,
                       .color = 0xffffff,
                       .trans = 0,
                       .kflags = R3DF_KF_TEX8 | (flip ? R3DF_KF_FLIP : 0)};
        scan_job j = {.top = top,
                      .bottom = bot - 1,
                      .rcp = rcp32,
                      .flags = flip ? SCAN_FLIP : 0,
                      .tex = tex->data,
                      .lut = tex->lut,
                      .mask = (a->sizeS - 1) | (a->sizeT - 1) << 10 | (unsigned)tex->shT << 20};
        if (!r3df_scan_shapes(m, &cursor, end, &p, &j)) return 0;
        if (!(j.flags & SCAN_TILE)) {
            return 0;
        }

        const unsigned short *r = me.runs + offsets[k];
        for (int i = 0; i < b.w * b.h;) {
            unsigned q = *r++;
            memset(ops + i, q >> 10, q & 1023);
            i += q & 1023;
        }
        for (int y = top; y < bot; y++) {
            int xl = j.xl >> 16, xr = j.xr >> 16;
            j.xl += j.dxl;
            j.xr += j.dxr;
            if (xl >= 256) continue;
            if (xr < xl) xr = xl;
            if (xl < b.x || (xr >= b.x + b.w && b.x + b.w != 256)) return 0;
            const scan_curve *c = j.curve + y - top;
            if (c->zd >> 8 != b.z) return 0;
            int w = xr - xl + 1, f = c->f;
            int sl = j.sl + (((j.el - j.sl) * f) >> 9), sr = j.sr + (((j.er - j.sr) * f) >> 9);
            int tl = j.t0 + ((j.dt * f) >> 9);
            int ms = j.mask & 1023, mt = (j.mask >> 10) & 1023, sh = j.mask >> 20;
            int col = j.flags & SCAN_COLUMN;
            const uint8_t *src = j.tex + (col ? ((tl >> 4) & ms) : (((tl >> 4) & mt) << sh));
            int ds = (sr - sl) * 16, s = sl * 4096;
            unsigned step = w > 1 ? (rcp32[w] >> 8) + 1 : 1 << 24;
            if (c->zd & 1) {
                ds = ceil_step(sr - sl, rcp_make(w), 12);
                step = 65536;
            }
            unsigned q = 0;
            unsigned char *o = ops + (y - b.y) * b.w;
            uint16_t *const lrow = r3df_lcd.on ? r3df_lcd.at + y * r3df_lcd.dy : NULL;
            const int ldx = r3df_lcd.dx;
            const uint16_t *const llut = r3df_lcd.lut;
            for (int x = xl; x <= xr && x < 256; x++, q += step) {
                int tx = (s + ds * (int)(q >> 16)) >> 16;
                unsigned color = j.lut[src[col ? ((tx & mt) << sh) : (tx & ms)]];
                if (!(color >> 18)) continue;
                unsigned op = o[x - b.x];
                if (op == 1) {
                    continue;
                }
                if (optMode) {
                    Box a = me.box[me.n];
                    if ((unsigned)(y - a.y) < (unsigned)a.h && (unsigned)(x - a.x) < (unsigned)a.w) {
                        int ix = (y - a.y) * a.w + x - a.x;
                        if (optColor[ix]) {
                            unsigned d = depthProfile[y - a.y];
                            if (optMode == 63) {
                                if (d <= b.z) continue;
                            } else
                                optAt[ix] = (d >= b.z || (me.op[op] & (1u << 25))) ? 32 : 0;
                        }
                    }
                }
                color |= 1u << 26;
                if (op) {
                    color = applyOp(color, op);
                }
                if ((activeCtx->clearColor & 0x3f000000u) && (!x || x == 255 || !y || y == 191) &&
                    (x == xl || x == xr || y == top || y == bot - 1)) {
                    color = edge6[0];
                }
                unsigned tok = actorColor(color);
                dst[y * 256 + x] = (uint16_t)tok;
                if (lrow) lrow[x * ldx] = llut[tok];
            }
        }
    }
    return 1;
}

/* The same walk measures, packs and unpacks. Counts precede each
 * variable-length field and the allocation is private to this epoch. */
static inline __attribute__((always_inline)) unsigned v35_transfer(V35State *s, uint8_t *q, int load) {
    unsigned pos = 0;
#define TRANSFER(field, bytes)                                                                                     \
    do {                                                                                                           \
        unsigned len = (bytes);                                                                                    \
        if (load)                                                                                                  \
            memcpy((field), q + pos, len);                                                                         \
        else if (q)                                                                                                \
            memcpy(q + pos, (field), len);                                                                         \
        pos += len;                                                                                                \
    } while (0)
    TRANSFER(s, offsetof(V35State, deps));
    TRANSFER(s->deps, s->ndep * sizeof s->deps[0]);
    TRANSFER(&s->ov, offsetof(Overlay, payload));
    TRANSFER(s->ov.payload, s->ov.len);
    TRANSFER(&have, sizeof have);
    TRANSFER(&me, offsetof(Meta, box));
    unsigned count = me.n + have;
    TRANSFER(me.box, count * sizeof me.box[0]);
    TRANSFER(me.op, me.used * sizeof me.op[0]);
    if (have) {
        TRANSFER(depthProfile, me.box[me.n].h * sizeof depthProfile[0]);
    }
    TRANSFER(sorted, me.n * sizeof sorted[0]);
    TRANSFER(offsets, count * sizeof offsets[0]);
    TRANSFER(me.runs, me.nr * sizeof me.runs[0]);
#undef TRANSFER
    return pos;
}

/* All side effects are staged in the output layer until success. The
 * caller restarts with the same full-list renderer on any failure. */
static int v35_track_textures(V35State *s, const r3d_ctx *c) {
    ovlTexture = NULL;
    for (unsigned k = 0; k < s->ndep; k++) {
        uint32_t k0 = s->deps[k].k0, k1 = s->deps[k].k1, k2 = s->deps[k].k2;
        unsigned expect = s->deps[k].expect;
        r3d_poly key = {0};
        key.textureAddr = k0 & 0xFFFFFFu;
        key.textureFmt = (uint8_t)((k0 >> 24) & 7u);
        key.transparent0 = (uint8_t)((k0 >> 28) & 1u);
        key.paletteAddr = k1;
        key.sizeS = (uint16_t)(k2 & 0xFFFFu);
        key.sizeT = (uint16_t)(k2 >> 16);
        const r3df_tex *t = r3df_tex_get(c, &key);
        if (!t || t->kind != R3DF_TEX_IDX8) return V35_FAIL("texMissing");
        if (expect == V35_OVL) {
            if (ovlTexture && ovlTexture != t) return 0;
            if (key.sizeS != s->ov.sx || key.sizeT != s->ov.sy) return 0;
            ovlTexture = t;
        } else if (expect != strip_tex_ids[t - strip_tex_entries])
            return V35_FAIL("texChanged");
    }
    return !strip_tex_dirty;
}
static int v35_can_draw(const V35State *s, int bg, unsigned cd) {
    unsigned spare = s->room;
    uint16_t used[48] = {0};
    for (int i = bg; i < npoly; i++) {
        const r3d_poly *a = pp + i;
        if (!a->textureFmt) return 0;
        const r3d_vertex *v = vv + a->vertices;
        unsigned top = 192, bot = 0;
        for (unsigned j = 0; j < 4; j++) {
            unsigned y = v[j].y;
            if ((unsigned)v[j].z >= cd || (unsigned)v[j].x > 256 || y > 192) return 0;
            if (y < top) top = y;
            if (y > bot) bot = y;
        }
        if (top >= bot) return 0;
        unsigned need = (bot - top) * sizeof(scan_span);
        if (a->alpha < 63) need += 256 * 4;
        if (need > spare) return V35_FAIL("space");
        spare -= need;
        for (unsigned k = top / 4; k <= (bot - 1) / 4; k++)
            if (++used[k] > s->available[k]) return V35_FAIL("active");
    }
    return 1;
}
#ifdef __arm__
#define V35_VIEW_EXT __attribute__((noinline, section(".palext")))
#else
#define V35_VIEW_EXT __attribute__((noinline))
#endif

/* The view whose picture to try for rawId. A twin found just now is not an alias yet: the caller makes it one
 * once the picture passes the checks, or else the view could never store its own. */
static V35_VIEW_EXT unsigned v35_resolve_id(unsigned rawId, const r3d_poly *pp, unsigned bg) {
    unsigned id = v35_owner_of(rawId);
    if (id != rawId && !views[id - 1]) {
        v35_alias(rawId, 0); /* the owner's record is gone (strip_tex_dirty) */
        id = rawId;
    }
    if (!v35_cached(id)) {
        unsigned of = v35_same(id, pp, bg);
        if (of && of <= 256 && v35_cached(of) && views[of - 1]) {
            id = of;
            v35_cold_warm();
        }
    }
    unsigned seen = scanDelay[rawId - 1] >> 7;
    scanDelay[rawId - 1] |= 0x80u;
    v35_cold_note(rawId, (int)seen);
    return id;
}

static int v35_try_inner(const r3d_ctx *c, unsigned cc, unsigned cd, unsigned ca, int count) {
    if (r3df_scan_palette < 3 || r3df_scan_palette > 4) return 0;
    V35_COUNT(v35_calls++; v35_bg = v35_id = v35_path = 0; v35_reason = "suffix");
    activeCtx = c;
    pp = c->polys;
    vv = c->verts;
    npoly = count;
    unsigned defPre = v35_deferred_pre(pp);
    int t = startTail(&defPre);
    if (t < 48 || t == count || count - t > MAXTAIL) return 0;
    unsigned epoch = v35_epoch();
    if (!epoch) return V35_FAIL("noLease");
    if (!started) {
        ovl_init();
        started = 1;
    }
    if (strip_tex_dirty || viewEpoch != epoch) {
        memset(views, 0, sizeof views);
        memset(ovlAlphaCache, 0, sizeof ovlAlphaCache);
        viewEpoch = epoch;
        holdoff = penalty = 0;
        memset(scanDelay, 0, sizeof scanDelay);
        v35_cold_reset();
        strip_tex_dirty = 0;
    }
    ringKeyOk = 0;
    if (defPre && (unsigned)(t - 1) < defPre) {
        v35_ensure_decoded(pp);
        defPre = 0;
    }
    int opt = optional(t);
    int bg = t - opt;
    V35_COUNT(v35_bg = bg; v35_reason = "key");
    if (bg < 48) return 0;
    unsigned id = v35_key(pp, bg);
    if (!id || id > 256 || epoch != v35_epoch()) return 0;
    unsigned rawId = id;
    id = v35_resolve_id(rawId, pp, bg);
    int twin = id != rawId && v35_owner_of(rawId) == rawId;
    V35_COUNT(v35_id = id; v35_selected++; v35_reason = "guard");
    V35State *s = &scratchView;
    V35Regs g = {c->disp3DCnt,     c->clearColor,  c->clearDepth, (unsigned)(r3df_cuts & ~(R3DF_CUT_SOLID | R3DF_CUT_FAR | R3DF_CUT_LAZY)),
                 r3df_scan_stream, r3df_scan_cuts, r3df_use_asm,  {0}};
    memcpy(g.edge, edge6, sizeof g.edge);
    uint16_t *dst = (uint16_t *)(void *)c->fb[0];
    colors = c->fb[0] + R3DF_PALETTE_OFFSET;
    payload = (void *)((uint8_t *)(colors + 1024) + sizeof(pal_scratch));
    /* Once finishme has read payload, repaint can reuse the same space. */
    optColor = payload[0];
    optAt = (void *)payload[1];
    ops = (void *)payload[2];
    int admitted = 0;
    int stored = v35_cached(id);
    if (stored) {
        V35_COUNT(v35_path = 2; v35_tried++);
        if (!views[id - 1]) return V35_FAIL("revoked");
        v35_transfer(s, views[id - 1], 1);
        if (s->count != (unsigned)bg) return V35_FAIL("revoked");
        if (memcmp(&s->regs, &g, sizeof g))
            stored = V35_FAIL("regs");
        else
            stored = v35_can_draw(s, bg, cd) && v35_track_textures(s, c);
        if (!stored && (!twin || strip_tex_dirty)) return 0;
    }
    if (stored) {
        if (twin) v35_alias(rawId, id);
        memset(c->out->keyOk, 0, sizeof c->out->keyOk);
        if (!v35_fetch(id, dst, colors, &ncolors) || !ncolors || ncolors > 1024) return V35_FAIL("fetch");
    } else {
        id = rawId;
        V35_COUNT(v35_id = id);
        if (defPre) {
            v35_ensure_decoded(pp);
            defPre = 0;
        }
        if (!v35_room()) return V35_FAIL("full");
        if (holdoff) {
            --holdoff;
            return V35_FAIL("cooldown");
        }
        if (scanDelay[id - 1] & 0x7fu) {
            scanDelay[id - 1]--;
            return V35_FAIL("retry");
        }
        if (!v35_cold_allow()) return V35_FAIL("cold");
        V35_COUNT(v35_path = 1; v35_reason = "setup");
        forecast = (Box){0};
        if (opt) {
            predict();
            if (!forecast.h || count - t == MAXTAIL) return V35_FAIL("optional");
        }
        memset(c->out->keyOk, 0, sizeof c->out->keyOk);
        if (!startme(t)) return 0;
        s->regs = g;
        s->count = 0;
        s->ndep = 0;
        memset(seen, 0, sizeof seen);
        record = s;
        rejectCode = extra = 0;
        ovl_begin(&s->ov, NULL, 0, 0, 0);
        int ok = r3df_scan_frame(c, cc, (int32_t)cd, ca, bg);
        ovlRecord = NULL;
        record = NULL;
        if (strip_tex_dirty) return V35_FAIL("scan");
        if (ok <= 0 && !rejectCode && !ovlRejected && !disable) {
            scanDelay[id - 1] = (uint8_t)((scanDelay[id - 1] & 0x80u) | 15u);
            return V35_FAIL("scan");
        }
        if (ok <= 0 || !finishme() || (opt && !have)) {
            penalty = !penalty ? 8 : penalty < 32 ? penalty * 2 : 32;
            holdoff = penalty;
            return V35_FAIL("finish");
        }
        penalty = 0;
        s->count = bg;
        unsigned bytes = v35_transfer(s, NULL, 0);
        /* Both packers mask each lane to ten bits. Edge writes replace
         * a lane with ID >> 3 (0..7), and tail painting runs later. */
        _Static_assert(PAL_MASK == 1023, "codec input must be ten-bit");
        uint8_t *packed = v35_store_packed(id, dst, scanPalette, used0, used1, bytes);
        if (!packed) return V35_FAIL("store");
        v35_transfer(s, packed, 0);
        views[id - 1] = packed;
        v35_cold_stored();
        V35_COUNT(v35_stores++);
        ncolors = used1;
        admitted = 1;
        if (s->ov.n && ovlSavedN <= 256) {
            for (unsigned k = 0; k < ovlSavedN; k++) colors[ovlSavedIdx[k]] = ovlSavedCol[k];
        }
    }
    nactor = overflow = 0;
    memset(actorTable, 0, sizeof actorTable);
    optMode = 0;
    ovlActorTouched = 0;
    if (opt && !prepOptional(t, dst)) return V35_FAIL("optPaint");
    if (!paint(t, dst) || strip_tex_dirty) return V35_FAIL("paint");
    if (overflow) return V35_FAIL("actorColors");
    if (admitted && s->ov.n && ovlSavedN <= 256) {
        if (ovlActorTouched) {
            int ax0 = 256, ay0 = 192, ax1 = -1, ay1 = -1;
            for (unsigned k = 0; k < me.n + have; k++) {
                Box b = me.box[k];
                if (b.x < ax0) ax0 = b.x;
                if (b.y < ay0) ay0 = b.y;
                if (b.x + b.w - 1 > ax1) ax1 = b.x + b.w - 1;
                if (b.y + b.h - 1 > ay1) ay1 = b.y + b.h - 1;
            }
            if (ax0 < 0) ax0 = 0;
            if (ay0 < 0) ay0 = 0;
            if (ax1 > 255) ax1 = 255;
            if (ay1 > 191) ay1 = 191;
            if (ax0 <= ax1 && ay0 <= ay1) {
                ncolors = ovl_repaint(&s->ov, ovlTexture, s->ov.sx, s->ov.sy, dst, colors, ncolors, c->disp3DCnt,
                                      ax0, ay0, ax1, ay1);
                if (!ncolors) return V35_FAIL("repaint");
            }
        }
    } else {
        ncolors = ovl_repaint(&s->ov, ovlTexture, s->ov.sx, s->ov.sy, dst, colors, ncolors, c->disp3DCnt,
                              0, 0, 255, 191);
        if (!ncolors) return V35_FAIL("repaint");
    }
    finishOptional(dst);
    if (overflow) return V35_FAIL("optColors");
    memset(c->out->cov, 3, sizeof c->out->cov);
    memset(c->out->uni, 0, sizeof c->out->uni);
    memset(c->out->keyOk, 0, sizeof c->out->keyOk);
    c->out->palette = 1;
    V35_COUNT(if (v35_path == 1) v35_admits++; else v35_hits++);
    return 1;
}
static __attribute__((noinline)) int v35_try(const r3d_ctx *c, unsigned cc, unsigned cd, unsigned ca, int count) {
    int ok = v35_try_inner(c, cc, cd, ca, count);
    if (!ok) v35_ensure_decoded(c->polys);
    return ok;
}
#ifdef V35_VERIFY
/* Compare every visible RGBA and coverage value to the original raw
 * scan, while preserving the candidate for normal downstream checks. */
static void v35_oracle(const r3d_ctx *c, unsigned cc, int cd, unsigned ca, int count) {
    v35_ensure_decoded(c->polys);
    r3df_lcd_t lcd = r3df_lcd;   /* (the raw scan must not write the picture under test) */
    r3df_lcd.at = NULL;
    static uint32_t check[256 * 192];
    static r3df_out ref;
    r3d_ctx b = *c;
    b.out = &ref;
    b.fb[0] = check;
    memset(&ref, 0, sizeof ref);
    int ok = r3df_scan_frame(&b, cc, cd, ca, count);
    if (ok <= 0) {
        fprintf(stderr, "V35 reference raw fallback f=%u n=%d result=%d\n", r3df_st.frames, count, ok);
        abort();
    }
    const uint16_t *ix = (const uint16_t *)(void *)c->fb[0], *rx = (const uint16_t *)(void *)check;
    for (unsigned k = 0; k < 256 * 192; k++) {
        unsigned got = c->fb[0][R3DF_PALETTE_OFFSET + ix[k]];
        unsigned want = ref.palette ? check[R3DF_PALETTE_OFFSET + rx[k]] : check[k];
        if (ix[k] >= 1024 || got != want || ref.cov[k >> 8] != c->out->cov[k >> 8]) {
            fprintf(stderr, "V35 mismatch f=%u id=%d x=%u y=%u token=%u got=%08x expected=%08x cov=%u/%u\n",
                    r3df_st.frames, v35_id, k & 255, k >> 8, ix[k], got, want, c->out->cov[k >> 8],
                    ref.cov[k >> 8]);
            abort();
        }
    }
    r3df_lcd = lcd;
}
#endif

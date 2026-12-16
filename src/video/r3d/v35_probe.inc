/* While recording, resolve translucent pixels overlapping each moving
 * polygon against its depth. Save the blend operations for later replay. */
R3DF_INLINE void probeGeneral(const scan_job *j, int row, unsigned *rowPtr, int L, int R, unsigned target) {
    const scan_span *a = j->sp + row;
    const int x = a->x, width = a->width;
    if (!width) return;
    const uint32_t flags = j->flags;
    int s = (int)a->s0 * 4096, t = (int)a->t0 * 4096;
    int ds = a->s1 - a->s0, dt = a->t1 - a->t0;
    int lin = a->w0 == a->w1 && !(a->w0 & 127);
    int r = 0, g = 0, b = 0, dr = 0, dg = 0, db = 0;
    if (flags & SCAN_GOUR) {
        const scan_rgb *rgb = j->rgb + row;
        r = rgb->r[0] * 4096;
        g = rgb->g[0] * 4096;
        b = rgb->b[0] * 4096;
        dr = rgb->r[1] - rgb->r[0];
        dg = rgb->g[1] - rgb->g[0];
        db = rgb->b[1] - rgb->b[0];
    }
    if (lin) {
        rcp rw = rcp_make((uint32_t)width);
        ds = ceil_step(ds, rw, 12);
        dt = ceil_step(dt, rw, 12);
        if (flags & SCAN_GOUR) {
            dr = ceil_step(dr, rw, 12);
            dg = ceil_step(dg, rw, 12);
            db = ceil_step(db, rw, 12);
        }
    } else {
        ds *= 16;
        dt *= 16;
        dr *= 16;
        dg *= 16;
        db *= 16;
    }
    int dx = a->w0 - a->w1, den = a->w1 * width;
    const uint32_t cap = width + x > 256 ? 256 - x : width;
    int mS = j->mask & 1023, mT = (j->mask >> 10) & 1023, shT = j->mask >> 20;
    const uint32_t partial = (rcp32[width] >> 8) + 1;
    for (unsigned i = L > x ? L - x : 0; i < cap && x + (int)i < R; i++) {
        uint32_t d = (a->z + i * a->dz) >> 8;
        if (d > target) continue;
        int q = lin   ? (int)i
                : !dx ? (int)((partial * i) >> 16)
                      : (int)r3df_udiv(((uint32_t)a->w0 * i) << 8, (uint32_t)(den + dx * (int)i));
        int tx = (s + ds * q) >> 16, ty = (t + dt * q) >> 16;
        if (flags & SCAN_FLIP) {
            const r3d_poly *p = j->poly;
            tx = scan_coord(tx, p->sizeS, p->repeatS, p->flipS);
            ty = scan_coord(ty, p->sizeT, p->repeatT, p->flipT);
        }
        unsigned ix = j->tex[((ty & mT) << shT) + (tx & mS)];
        uint32_t c = j->lut[ix];
        if (flags & SCAN_GOUR) {
            uint32_t vc = (j->mod & 0xFC0000u) | ((uint32_t)((b + db * q) >> 15) << 12) |
                          ((uint32_t)((g + dg * q) >> 15) << 6) | (uint32_t)((r + dr * q) >> 15);
            c = scan_mod(c, vc);
        } else if (flags & SCAN_MOD)
            c = scan_mod(c, j->mod);
        admitSource(rowPtr + (x + i - L), c, flags & 63, d, target);
    }
}

/* A trapezoid with horizontal parallel edges. Interpolate Z, W and T once for
 * the row and evaluate the exact 8-bit horizontal factor at each pixel. */
R3DF_INLINE void probeQuad(scan_job *j, int y, unsigned *rowPtr, int L, int R, unsigned target) {
    int i = y - j->top;
    const scan_curve *curve = j->curve + i;
    int xl = j->xl >> 16, xr = j->xr >> 16;
    j->xl += j->dxl;
    j->xr += j->dxr;
    if (xl >= 256) return;
    if (xr < xl) xr = xl;
    int w = xr - xl + 1;
    int f = (int)curve->f;
    int sl = j->sl + (((j->el - j->sl) * f) >> 9), sr = j->sr + (((j->er - j->sr) * f) >> 9);
    int tl = j->t0 + ((j->dt * f) >> 9);
    const int ms = j->mask & 1023, mt = (j->mask >> 10) & 1023, sh = j->mask >> 20;
    /* Column jobs store T in sl/sr and S in t0/dt. Only the address
     * calculation changes, including on the linear-W fallback. */
    const int col = (j->flags & SCAN_COLUMN) != 0;
    const uint8_t *tex = j->tex + (col ? ((tl >> 4) & ms) : (((tl >> 4) & mt) << sh));
    const uint32_t *lut = j->lut;
    const uint32_t flags = j->flags;
    const uint32_t d = (curve->zd) >> 8;
    if (d > target || xr < L || xl >= R) return;
    int ds = (sr - sl) * 16, s = sl * 4096;
    int step = w > 1 ? (int)(rcp32[w] >> 8) + 1 : (1 << 24);
    if (curve->zd & 1) {
        ds = ceil_step(sr - sl, rcp_make((uint32_t)w), 12);
        step = 65536;
    }
    int first = xl > L ? xl : L;
    uint32_t q = (first - xl) * (uint32_t)step;
    for (int x = first; x <= xr && x < R; x++, q += (uint32_t)step) {
        int tx = (s + ds * (int)(q >> 16)) >> 16;
        unsigned ix = tex[col ? ((tx & mt) << sh) : (tx & ms)];
        uint32_t c = lut[ix];
        admitSource(rowPtr + (x - L), c, flags & 63, d, target);
    }
}
static __attribute__((noinline)) void evalTrans(scan_mem *m, int n) {
    for (int i = 0; i < n; i++) {
        scan_job *j = m->jobs + i;
        if (!(j->flags & SCAN_TRANS)) continue;
        for (unsigned k = 0; k < me.n + have; k++) {
            Box a = me.box[k];
            int top = a.y > j->top ? a.y : j->top, bot = a.y + a.h < j->bottom + 1 ? a.y + a.h : j->bottom + 1;
            if (top >= bot) continue;
            scan_job tmp = *j;
            if (j->flags & SCAN_TILE) {
                tmp.xl += (top - j->top) * tmp.dxl;
                tmp.xr += (top - j->top) * tmp.dxr;
            }
            for (int y = top; y < bot; y++) {
                unsigned *row = payload[k] + (y - a.y) * a.w;
                if (j->flags & SCAN_TILE)
                    probeQuad(&tmp, y, row, a.x, a.x + a.w, k == me.n ? depthProfile[y - a.y] : a.z);
                else
                    probeGeneral(j, y - j->top, row, a.x, a.x + a.w, k == me.n ? depthProfile[y - a.y] : a.z);
            }
        }
    }
}

static int v35_can_draw(const V35State *s, int bg, unsigned cd);

/* Account for scratch the complete list could need on a miss. Include
 * the moving tail in the packed frame's depth range. */
static __attribute__((noinline)) int v35_bounds(const scan_mem *m, int raw, unsigned words, unsigned *minZ,
                                                unsigned *maxZ, unsigned cd) {
    if (extra > words * 4) return 0;
    record->room = words * 4 - extra;
    for (unsigned k = 0; k < 48; k++) record->available[k] = SCAN_ACTIVE - m->count[k];
    if (!v35_can_draw(record, raw, cd) || rejectCode || ovlRejected) return 0;
    for (int i = raw; i < npoly; i++) {
        const r3d_vertex *v = vv + pp[i].vertices;
        for (int k = 0; k < 4; k++) {
            if ((unsigned)v[k].z < *minZ) *minZ = v[k].z;
            if ((unsigned)v[k].z > *maxZ) *maxZ = v[k].z;
        }
    }
    return 1;
}

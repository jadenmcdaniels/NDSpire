#ifdef __arm__
extern void r3df_pal_edge_arm(const uint32_t *, const uint32_t *, const uint32_t *,
    uint32_t *, uint32_t, uint32_t, const uint8_t *);
extern void r3df_pal_edge_lcd_arm(const uint32_t *, const uint32_t *, const uint32_t *,
    uint32_t *, uint32_t, uint32_t, const uint8_t *, uint16_t *, int, const uint16_t *);
extern unsigned r3df_pal_pack_arm(const uint32_t *, uint32_t *, uint32_t *, uint32_t *);
extern unsigned r3df_pal_pack_lcd_flat_arm(const uint32_t *, uint32_t *, uint32_t *, uint32_t *,
    uint32_t *, const uint16_t *);
extern unsigned r3df_pal_pack_lcd_turn_arm(const uint32_t *, uint32_t *, uint32_t *, uint32_t *,
    uint32_t *, int, const uint16_t *);
#endif

static __attribute__((noinline)) uint8_t r3df_pal_pack(const uint32_t *z, uint32_t *out,
    uint32_t *nz, uint32_t *ed, uint32_t cc) {
    unsigned any = 0;
#ifdef __arm__
    if (r3df_use_asm) any = r3df_pal_pack_arm(z, out, nz, ed);
    else
#endif
    {
        uint32_t n = 0, e = 0;
        for (int i = 0; i < 256; i += 2) {
            uint32_t a = z[i], b = z[i+1];
            if ((a | b) & 512) n |= 1u << (i >> 3);
            if ((a | b) & PAL_EDGE) e |= 1u << (i >> 3);
            any |= a >= 0xfffff800u || b >= 0xfffff800u;
            out[i/2] = (a & PAL_MASK) | ((b & PAL_MASK) << 16);
        }
        *nz = n;
        *ed = e;
    }
    if (!any || (cc >> 18 & 63)) return 3;
    for (int i = 0; i < 256; i++) if (z[i] == palWork->clear) return 1;
    return 2;
}

R3DF_INLINE void pal_edges(const uint32_t *z, const uint32_t *up, const uint32_t *down,
    uint32_t *out, uint32_t candidates, uint16_t *px) {
    while (candidates) {
        int j = 31 - __builtin_clz(candidates);
        candidates ^= 1u << j;
        for (int x = j*8; x < j*8+8; x++) {
            uint32_t a = z[x];
            if (!(a & PAL_EDGE)) continue;
            uint32_t id = palWork->id[a & PAL_MASK];
            uint32_t left = x ? z[x-1] : palWork->clear, right = x < 255 ? z[x+1] : palWork->clear;
#define PAL_OUT(v) ((a|2047u) < (v) && id != palWork->id[(v) & PAL_MASK])
            if (PAL_OUT(left) || PAL_OUT(right) || PAL_OUT(up[x]) || PAL_OUT(down[x])) {
                unsigned shift = (x & 1) << 4;
                out[x/2] = (out[x/2] & ~(65535u << shift)) | ((id >> 3) << shift);
                if (px) px[x * r3df_lcd.dx] = r3df_lcd.lut[id >> 3];
            }
#undef PAL_OUT
        }
    }
}
static __attribute__((noinline)) void r3df_pal_edges(const uint32_t *z, const uint32_t *up, const uint32_t *down,
    uint32_t *out, uint32_t candidates) {
    pal_edges(z, up, down, out, candidates, NULL);
}
static R3DF_LCD_FN void r3df_pal_edges_lcd(const uint32_t *z, const uint32_t *up, const uint32_t *down,
    uint32_t *out, uint32_t candidates, uint16_t *px) {
    pal_edges(z, up, down, out, candidates, px);
}

R3DF_INLINE uint8_t r3df_pal_cov_tail(const uint32_t *z, unsigned any, uint32_t cc) {
    if (!any || (cc >> 18 & 63)) return 3;
    for (int i = 0; i < 256; i++) if (z[i] == palWork->clear) return 1;
    return 2;
}

R3DF_INLINE void r3df_pal_lcd_sync(void) {
    uint16_t *const lut = r3df_lcd.lut;
    for (unsigned b = 0; b < 2; b++) {   /* the colours interned since the last band */
        unsigned i = r3df_lcd.n[b], end = palWork->used[b];
        if (i < end) {
            for (; i < end; i++) {
                uint32_t col = scanPalette[i];
#ifdef V35_LIVE
                if (col >> 31) col = ovl_real(col);   /* a recorded view's symbol: what it stands for */
#endif
                lut[i] = r3df_lcd_565(col);
            }
            r3df_lcd.n[b] = end;
        }
    }
}

/* W1.3 (r3df_lcd.h): a band's four rows into the output (when not already emitted by fused pack+LCD),
 * then the edge marking of the rows that now have both neighbours into the tokens and the output. */
static __attribute__((noinline)) void r3df_pal_lcd_band(scan_mem *m, uint32_t (*zr)[256], uint32_t (*pr)[256], uint32_t *out, int start, int emitted) {
    uint16_t *const at = r3df_lcd.at;
    const int dy = r3df_lcd.dy;
#ifdef __arm__
    uint16_t *const lut = r3df_lcd.lut;
    const int dx = r3df_lcd.dx;
#endif
    if (!emitted) {
        r3df_pal_lcd_sync();
#ifdef __arm__
        if (r3df_use_asm) {
            if (dy > 0) r3df_lcd_rows_flat_arm(zr[0], (uint32_t *)(void *)(at + start * dy), lut);
            else r3df_lcd_rows_arm(zr[0], (uint32_t *)(void *)(at - (start + 3)), dx * 2, lut);
        } else
#endif
        r3df_lcd_rows(zr[0], start);
    }
    const int stop = start + 4;
    for (int y = start ? start-1 : start; y < (stop == 192 ? stop : stop-1); y++) {
        uint32_t mask = scan_candidates(m,y);
        if (!mask) continue;
        int r = y-start;
        const uint32_t *z = r < 0 ? pr[1] : zr[r];
        const uint32_t *up = !y ? m->empty : r <= 0 ? pr[1+r] : zr[r-1];
        const uint32_t *down = y == 191 ? m->empty : zr[r+1];
        uint16_t *px = at + y * dy;
#ifdef __arm__
        if (r3df_use_asm) {
            r3df_pal_edge_lcd_arm(z,up,down,out+y*128,mask,palWork->clear,palWork->id,px,dx,lut);
            continue;
        }
#endif
        r3df_pal_edges_lcd(z,up,down,out+y*128,mask,px);
    }
}

#ifdef V35_LIVE
#include "v35_probe.inc"
#endif
static __attribute__((noinline)) int r3df_pal_frame(scan_mem *m, const r3d_ctx *c, unsigned cc, unsigned ca, int n, unsigned bias) {
    int stop = 0;
    palWork = (pal_scratch *)(void *)(c->fb[0] + R3DF_PALETTE_OFFSET + 1024);
    palWork->bias = bias;
#ifdef V35_LIVE
    if (record) {
        evalTrans(m, n);
        if (rejectCode || ovlRejected) goto fail;
    }
#endif
    if (!r3df_pal_build(m->job, &m->material, n, cc, ca)) goto fail;
    fill_words(m->empty, palWork->clear, 256);
    m->nz[0] = m->nz[193] = ~0u;
    const int lcd = r3df_lcd_begin();
    scan_rows *rows = scanRows ? scanRows : &m->local;
    uint32_t (*zr)[256] = rows->z, (*pr)[256] = rows->prev;
    uint32_t *out = c->fb[0];
    for (int band = 0; band < 48; band++) {
        int start = band*4;
        stop = start+4;
#if defined(__arm__) && !defined(__thumb__)
        fill_words(zr[0], palWork->clear, 4*256);
#else
        for (int r=0; r<4; r++) fill_words(zr[r], palWork->clear, 256);
#endif
        int count = m->count[band];
#ifdef __arm__
        if (r3df_use_asm) {
            scan_band b = {{zr[0],zr[1],zr[2],zr[3]}, (uint32_t *)(void *)palWork, NULL, start, palWork->bias};
            r3df_palette_band_arm(m->job,m->rows[band],m->rows[band]+count,&b);
        } else
#endif
        for (int i=0; i<count; i++) {
            scan_job *j = m->job + m->rows[band][i];
            int lo = j->top > start ? j->top : start;
            int hi = j->bottom+1 < stop ? j->bottom+1 : stop;
            if (j->flags & SCAN_TILE) {
                for (int y=lo; y<hi; y++) r3df_pal_quad(j,y,zr[y-start]);
            } else {
                for (int y=lo; y<hi; y++) r3df_pal_general(j,y-j->top,zr[y-start]);
            }
        }
#ifdef V35_LIVE
        if (record) {
            saveband(zr, start);
            if (rejectCode || disable || ovlRejected) goto fail;
        }
#endif
        if (palWork->overflow) goto fail;
        int lcdEmitted = 0;
#ifdef __arm__
        if (lcd && r3df_use_asm) {
            r3df_pal_lcd_sync();
            unsigned anyMask = 0;
            if (r3df_lcd.dy < 0)
                anyMask = r3df_pal_pack_lcd_turn_arm(zr[0], out + start * 128, m->nz + start + 1, m->ed + start,
                    (uint32_t *)(void *)(r3df_lcd.at - (start + 3)), r3df_lcd.dx * 2, r3df_lcd.lut);
            for (int r = 0; r < 4; r++) {
                int y = start+r;
                unsigned any = r3df_lcd.dy > 0
                    ? r3df_pal_pack_lcd_flat_arm(zr[r], out+y*128, m->nz+y+1, m->ed+y,
                        (uint32_t *)(void *)(r3df_lcd.at + y * r3df_lcd.dy), r3df_lcd.lut)
                    : (anyMask >> r) & 1u;
                c->out->cov[y] = r3df_pal_cov_tail(zr[r], any, cc);
#ifdef V35_LIVE
                if (record && c->out->cov[y] != 3) {
                    rejectCode |= 32;
                    goto fail;
                }
#endif
            }
            lcdEmitted = 1;
        } else
#endif
        for (int r = 0; r < 4; r++) {
            int y = start+r;
            c->out->cov[y] = r3df_pal_pack(zr[r],out+y*128,m->nz+y+1,m->ed+y,cc);
#ifdef V35_LIVE
            if (record && c->out->cov[y] != 3) {
                rejectCode |= 32;
                goto fail;
            }
#endif
        }
        if (lcd) r3df_pal_lcd_band(m, zr, pr, out, start, lcdEmitted);
        else for (int y = start ? start-1 : start; y < (stop == 192 ? stop : stop-1); y++) {
            uint32_t mask = scan_candidates(m,y);
            if (!mask) continue;
            int r = y-start;
            const uint32_t *z = r < 0 ? pr[1] : zr[r];
            const uint32_t *up = !y ? m->empty : r <= 0 ? pr[1+r] : zr[r-1];
            const uint32_t *down = y == 191 ? m->empty : zr[r+1];
#ifdef __arm__
            if (r3df_use_asm) r3df_pal_edge_arm(z,up,down,out+y*128,mask,palWork->clear,palWork->id);
            else
#endif
            r3df_pal_edges(z,up,down,out+y*128,mask);
        }
        if (stop != 192) {
            uint32_t e = m->ed[stop-1];
            while (e) {
                int g = 31 - __builtin_clz(e);
                e ^= 1u << g;
                memcpy(pr[0]+g*8,zr[2]+g*8,32);
            }
            memcpy(pr[1],zr[3],sizeof pr[1]);
        }
    }
#ifdef V35_LIVE
    if (record) {
        used0 = palWork->used[0];
        used1 = palWork->used[1];
        if (ovlRecord) ovl_finish(out + R3DF_PALETTE_OFFSET);
    }
#endif
    memcpy(out+R3DF_PALETTE_OFFSET,scanPalette,sizeof scanPalette);
    palWork = NULL;
    c->out->palette = 1;
    if (r3df_scan_palette == 1) r3df_out_unpack(c->out,out);
    return 1;
fail:
    r3df_lcd.on = 0;
    palWork = NULL;
#ifdef V35_LIVE
    if (record) return 0; /* The caller rebuilds the complete list. */
#endif
    /* Only the tile X walkers advance in place. Restore exactly the
     * rows already attempted before the ordinary scan overwrites fb. */
    for (int i=0; i<n; i++) {
        scan_job *j = &m->job[i];
        j->flags &= FLAG_HOLE-1;
        if (j->flags & SCAN_TILE && stop > j->top) {
            int k = (j->bottom+1 < stop ? j->bottom+1 : stop) - j->top;
            j->xl -= k*j->dxl;
            j->xr -= k*j->dxr;
        }
    }
    return 0;
}

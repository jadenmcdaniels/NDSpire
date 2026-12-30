#include <stdio.h>
/* r3d span kernels (included by r3d_raster.c only). r3d_span_generic is drawPolygon's pixel loop
 * (gpu_3d_renderer.cpp:959-1183) with direct formulas; the fast kernels below it are specialisations proven equal to
 * it (tests/suites/r3d and the dual-render check build). */

/* Texture blend of one texel with the interpolated colour (gpu_3d_renderer.cpp:1077-1121) */
R3D_INLINE uint32_t blend_tex(const r3d_ctx *c, uint32_t mode, uint32_t texel, uint32_t color) {
    switch (mode) {
    case 0: {
        uint32_t r = ((((texel >> 0) & 0x3F) + 1) * (((color >> 0) & 0x3F) + 1) - 1) >> 6;
        uint32_t g = ((((texel >> 6) & 0x3F) + 1) * (((color >> 6) & 0x3F) + 1) - 1) >> 6;
        uint32_t b = ((((texel >> 12) & 0x3F) + 1) * (((color >> 12) & 0x3F) + 1) - 1) >> 6;
        uint32_t a = ((((texel >> 18) & 0x3F) + 1) * (((color >> 18) & 0x3F) + 1) - 1) >> 6;
        return (a << 18) | (b << 12) | (g << 6) | r;
    }
    case 1:
    case 3: {
        uint32_t at = ((texel >> 18) & 0x3F);
        uint32_t r = (((texel >> 0) & 0x3F) * at + ((color >> 0) & 0x3F) * (63 - at)) >> 6;
        uint32_t g = (((texel >> 6) & 0x3F) * at + ((color >> 6) & 0x3F) * (63 - at)) >> 6;
        uint32_t b = (((texel >> 12) & 0x3F) * at + ((color >> 12) & 0x3F) * (63 - at)) >> 6;
        uint32_t a = ((color >> 18) & 0x3F);
        return (a << 18) | (b << 12) | (g << 6) | r;
    }
    default: {
        uint32_t toon = rgba5to6(c->toonTable[(color & 0x3F) / 2]);
        uint32_t r, g, b;
        if (c->disp3DCnt & BIT(1)) {
            r = ((((texel >> 0) & 0x3F) + 1) * (((color >> 0) & 0x3F) + 1) - 1) >> 6;
            g = ((((texel >> 6) & 0x3F) + 1) * (((color >> 6) & 0x3F) + 1) - 1) >> 6;
            b = ((((texel >> 12) & 0x3F) + 1) * (((color >> 12) & 0x3F) + 1) - 1) >> 6;
            r += ((toon >> 0) & 0x3F); if (r > 63) r = 63;
            g += ((toon >> 6) & 0x3F); if (g > 63) g = 63;
            b += ((toon >> 12) & 0x3F); if (b > 63) b = 63;
        }
        else {
            r = ((((texel >> 0) & 0x3F) + 1) * (((toon >> 0) & 0x3F) + 1) - 1) >> 6;
            g = ((((texel >> 6) & 0x3F) + 1) * (((toon >> 6) & 0x3F) + 1) - 1) >> 6;
            b = ((((texel >> 12) & 0x3F) + 1) * (((toon >> 12) & 0x3F) + 1) - 1) >> 6;
        }
        uint32_t a = ((((texel >> 18) & 0x3F) + 1) * (((color >> 18) & 0x3F) + 1) - 1) >> 6;
        return (a << 18) | (b << 12) | (g << 6) | r;
    }
    }
}

/* Toon/highlight without a texture (gpu_3d_renderer.cpp:1123-1139) */
R3D_INLINE uint32_t toon_notex(const r3d_ctx *c, uint32_t color) {
    uint32_t toon = rgba5to6(c->toonTable[(color & 0x3F) / 2]);
    uint32_t r, g, b;
    if (c->disp3DCnt & BIT(1)) {
        r = ((color >> 0) & 0x3F) + ((toon >> 0) & 0x3F); if (r > 63) r = 63;
        g = ((color >> 6) & 0x3F) + ((toon >> 6) & 0x3F); if (g > 63) g = 63;
        b = ((color >> 12) & 0x3F) + ((toon >> 12) & 0x3F); if (b > 63) b = 63;
    }
    else {
        r = ((toon >> 0) & 0x3F);
        g = ((toon >> 6) & 0x3F);
        b = ((toon >> 12) & 0x3F);
    }
    return (color & 0xFC0000) | (b << 12) | (g << 6) | r;
}

/* The pixel write once a colour is known (gpu_3d_renderer.cpp:1141-1182). Returns nothing; skips like `continue` */
R3D_INLINE void put_pixel(r3d_ctx *c, const r3d_poly *polygon, const span *sp, uint32_t x, int i, int layer,
                          int32_t depth, uint32_t color, uint32_t d3) {
    if (!(color & 0xFC0000) || ((x < sp->x1e || x >= sp->x4e) && ((color >> 18) == 0x3F || !(d3 & BIT(3)))))
        return;
    if ((color >> 18) == 0x3F) {
        uint32_t edgeAlpha = 0x3F;
        uint32_t edge = (x <= sp->x2 || x >= sp->x3 || sp->horizontal);
        if ((d3 & BIT(4)) && layer == 0 && edge) {
            c->fb[1][i] = c->fb[0][i];
            c->depth[1][i] = c->depth[0][i];
            c->attr[1][i] = c->attr[0][i];
            if (x <= sp->x2) edgeAlpha = ilin(sp->x1a, sp->x2a, sp->x1, x, sp->x2) & 0xFF;
            else if (x >= sp->x3) edgeAlpha = ilin(sp->x3a, sp->x4a, sp->x3, x, sp->x4) & 0xFF;
        }
        c->fb[layer][i] = BIT(26) | color;
        c->depth[layer][i] = depth;
        c->attr[layer][i] = (c->attr[layer][i] & 0x0FC0) | (edgeAlpha << 15) | (edge << 14) |
            ((uint32_t)polygon->fog << 13) | polygon->id;
    }
    else if (!(c->attr[layer][i] & BIT(12)) || ((c->attr[layer][i] >> 6) & 0x3F) != polygon->id) {
        uint32_t old = c->fb[layer][i];
        c->fb[layer][i] = BIT(26) | (((d3 & BIT(3)) && (old & 0xFC0000)) ? icolor63(old, color, color >> 18) : color);
        if (polygon->transNewDepth) c->depth[layer][i] = depth;
        c->attr[layer][i] = (c->attr[layer][i] & (0x1FC03F | ((uint32_t)polygon->fog << 13))) | BIT(12) | ((uint32_t)polygon->id << 6);
        if ((d3 & BIT(4)) && layer == 0 && (c->attr[0][i] & BIT(14))) {
            uint32_t old1 = c->fb[1][i];
            c->fb[1][i] = BIT(26) | (((d3 & BIT(3)) && (old1 & 0xFC0000)) ? icolor63(old1, color, color >> 18) : color);
            if (polygon->transNewDepth) c->depth[1][i] = depth;
            c->attr[1][i] = (c->attr[1][i] & (0x1FC03F | ((uint32_t)polygon->fog << 13))) | BIT(12) | ((uint32_t)polygon->id << 6);
        }
    }
}

#pragma GCC push_options
#pragma GCC optimize("O2")
__attribute__((noinline)) static void r3d_put_slow(r3d_ctx *c, const r3d_poly *polygon, const span *sp, uint32_t x, int i,
                                                  int layer, int32_t depth, uint32_t color, uint32_t d3) {
    put_pixel(c, polygon, sp, x, i, layer, depth, color, d3);
}

__attribute__((noinline)) static void r3d_span_generic(r3d_ctx *c, const r3d_poly *polygon, const span *sp, int line) {
    const uint32_t x1 = sp->x1, x2 = sp->x2, x3 = sp->x3, x4 = sp->x4;
    const uint32_t we0 = sp->we[0], we1 = sp->we[1];
    const uint32_t d3 = c->disp3DCnt;
    rcp rs = rcp_span(x1, x4);
    int lastS = 0xFFFF, lastT = 0xFFFF;
    uint32_t texel = 0;
#ifdef R3D_STATS
    c->spans[R3D_K_GENERIC]++;
#endif

    for (uint32_t x = x1; x < x4; x++) {
        if (!sp->horizontal && polygon->alpha == 0 && x == x2 + 1 && x3 > x2) x = x3;
        if (x >= 256) break;
#ifdef R3D_STATS
        c->pix[R3D_K_GENERIC]++;
#endif
        int layer = 0;
        int i = line * 256 + x;

        uint32_t factor;
        if (we0 == we1 && !(we0 & 0x7F)) factor = (uint32_t)-1;
        else if (x <= x1) factor = 0;
        else if (x >= x4) factor = (1 << 8);
        else factor = udiv_var((we0 * (x - x1)) << 8, we1 * (x4 - x) + we0 * (x - x1));

        int32_t depth;
        if (polygon->wBuffer) {
            depth = (factor == (uint32_t)-1) ? (int32_t)ilin_r(we0, we1, x1, x, x4, rs) : (int32_t)ifac(factor, 8, we0, we1);
            if (polygon->wShift > 0) depth = (int32_t)((uint32_t)depth << polygon->wShift);
            else if (polygon->wShift < 0) depth >>= -polygon->wShift;
        }
        else {
            depth = (int32_t)ilin_r(sp->ze[0], sp->ze[1], x1, x, x4, rs);
        }

        int depthPass0, depthPass1;
        if (polygon->depthTestEqual) {
            uint32_t margin = (polygon->wBuffer ? 0xFF : 0x200);
            uint32_t d0 = (uint32_t)c->depth[0][i];
            depthPass0 = (d0 >= depth - margin && d0 <= depth + margin);
            uint32_t dd1 = (uint32_t)c->depth[1][i];
            depthPass1 = (d3 & BIT(4)) && (c->attr[0][i] & BIT(14)) && (dd1 >= depth - margin && dd1 <= depth + margin);
        }
        else {
            depthPass0 = (c->depth[0][i] > depth);
            depthPass1 = (d3 & BIT(4)) && (c->attr[0][i] & BIT(14)) && (c->depth[1][i] > depth);
        }

        if (polygon->mode == 3) {
            if (polygon->id == 0) {
                if (!depthPass0) c->stencil[i] |= BIT(0);
                if (!depthPass1) c->stencil[i] |= BIT(1);
                continue;
            }
            else if (!depthPass0 || !(c->stencil[i] & BIT(0)) || (c->attr[0][i] & 0x3F) == polygon->id) {
                if (!depthPass1 || !(c->stencil[i] & BIT(1)) || (c->attr[1][i] & 0x3F) == polygon->id)
                    continue;
                layer = 1;
            }
        }
        else if (!depthPass0) {
            if (!depthPass1) continue;
            layer = 1;
        }

        uint32_t rv, gv, bv;
        if (factor == (uint32_t)-1) {
            rv = ilin_r(sp->re[0], sp->re[1], x1, x, x4, rs) >> 3;
            gv = ilin_r(sp->ge[0], sp->ge[1], x1, x, x4, rs) >> 3;
            bv = ilin_r(sp->be[0], sp->be[1], x1, x, x4, rs) >> 3;
        }
        else {
            rv = ifac(factor, 8, sp->re[0], sp->re[1]) >> 3;
            gv = ifac(factor, 8, sp->ge[0], sp->ge[1]) >> 3;
            bv = ifac(factor, 8, sp->be[0], sp->be[1]) >> 3;
        }
        uint32_t color = ((uint32_t)(polygon->alpha ? polygon->alpha : 0x3F) << 18) | (bv << 12) | (gv << 6) | rv;

        if (polygon->textureFmt != 0) {
            int s, t;
            if (factor == (uint32_t)-1) {
                s = (int)(ilin_r(sp->se[0] + 0xFFFF, sp->se[1] + 0xFFFF, x1, x, x4, rs) - 0xFFFF) >> 4;
                t = (int)(ilin_r(sp->te[0] + 0xFFFF, sp->te[1] + 0xFFFF, x1, x, x4, rs) - 0xFFFF) >> 4;
            }
            else {
                s = (int)(ifac(factor, 8, sp->se[0] + 0xFFFF, sp->se[1] + 0xFFFF) - 0xFFFF) >> 4;
                t = (int)(ifac(factor, 8, sp->te[0] + 0xFFFF, sp->te[1] + 0xFFFF) - 0xFFFF) >> 4;
            }
            if (s != lastS || t != lastT) {
                lastS = s; lastT = t;
                texel = r3d_tex_read(c, polygon, s, t);
            }
            color = blend_tex(c, polygon->mode, texel, color);
        }
        else if (polygon->mode == 2) {
            color = toon_notex(c, color);
        }

        put_pixel(c, polygon, sp, x, i, layer, depth, color, d3);
    }
}
#pragma GCC pop_options


/* ---- the fast kernels ---------------------------------------------------------------------------------------
 * For polygons that are not shadows, not wireframe (alpha != 0) and not depth-equal, with every linear
 * interpolation of the span free of 32-bit wraparound (r3d_span_dispatch checks it). Compile-time variants:
 *   LIN  the span's W values are equal with low bits clear: NooDS's linear fallback (factor -1), else perspective
 *   WB   W-buffer depth, else Z
 *   TEX  textured
 *   GOUR the colour differs between the span's ends (else it is constant: interpolating equal values returns them)
 *   AA   DISP3DCNT bit 4 (the back layer, edge pushes and edge alphas)
 *   OPQ  the polygon can only give alpha 0 or 63 (alpha 63, texture format not A3I5/A5I3): no translucent path,
 *        and its pixels outside [x1e, x4e) are skipped whatever their colour, so the loop starts and ends there
 * Linear interpolations walk as quotient + remainder (dda below): exactly v1 + floor(dv * k / D), or
 * v2 + floor(dv * (D - k) / D) when v1 > v2 (interpolateLinear's two formulas). The perspective factor is
 * udivVar of NooDS's own numerator and denominator, both kept incrementally (the same values mod 2^32). */

typedef struct dda { uint32_t v, acc, q, r, D; int32_t inc; } dda;

R3D_INLINE void dda_init(dda *d, uint32_t v1, uint32_t v2, uint32_t k0, uint32_t D, rcp rD) {
    d->D = D;
    if (v1 <= v2) {
        uint32_t dv = v2 - v1;
        d->q = rcp_div(rD, dv); d->r = dv - d->q * D; d->inc = 1;
        uint32_t num = dv * k0, qq = rcp_div(rD, num);
        d->v = v1 + qq; d->acc = num - qq * D;
    }
    else {
        uint32_t dv = v1 - v2;
        uint32_t q0 = rcp_div(rD, dv);
        d->q = (uint32_t)0 - q0; d->r = dv - q0 * D; d->inc = -1;
        uint32_t num = dv * (D - k0), qq = rcp_div(rD, num);
        d->v = v2 + qq; d->acc = D - 1 - (num - qq * D);
    }
}
R3D_INLINE void dda_step(dda *d) {
    d->v += d->q;
    d->acc += d->r;
    if (d->acc >= d->D) { d->acc -= d->D; d->v += d->inc; }
}
/* dv * D < 2^32 for interpolateLinear's product never to wrap over the span */
R3D_INLINE int dda_ok(uint32_t v1, uint32_t v2, uint32_t D) {
    uint32_t dv = v1 <= v2 ? v2 - v1 : v1 - v2;
    return !(((uint64_t)dv * D) >> 32);
}

/* interpolateFactor(f, 8, v1, v2) with the direction chosen once */
typedef struct fval { uint32_t base, dv; int rev; } fval;
R3D_INLINE fval fval_of(uint32_t v1, uint32_t v2) {
    fval r;
    if (v1 <= v2) { r.base = v1; r.dv = v2 - v1; r.rev = 0; }
    else { r.base = v2; r.dv = v1 - v2; r.rev = 1; }
    return r;
}
R3D_INLINE uint32_t fval_at(fval v, uint32_t f, uint32_t nf) { return v.base + ((v.dv * (v.rev ? nf : f)) >> 8); }

/* A texture as one span reads it: the wrap rules and, when the whole texture lies in one 128 KB slot, its data
 * pointer (texel reads then skip the slot lookup); otherwise texels go through r3d_tex_read */
typedef struct texd {
    const uint8_t *data;   /* 0: use r3d_tex_read */
    const uint8_t *pal;    /* get_pal(paletteAddr), may be 0 */
    const uint8_t *pidx;   /* 4x4: the slot-1 palette index words, 0 if that slot is unmapped */
    uint32_t sizeS, sizeT, sshift;
    uint32_t fmt, t0;
    int slotNull;          /* the texture's slot is unmapped: every texel is 0 */
    uint32_t srep, sflip, smask, tsrep, tflip, tmask;
    int smax, tmax;
    uint32_t palAddr;
} texd;

R3D_INLINE uint32_t log2u(uint32_t v) { return 31 - __builtin_clz(v); }

static void r3d_texd_init(const r3d_ctx *c, const r3d_poly *p, texd *td) {
    uint32_t S = p->sizeS, T = p->sizeT, bytes;
    td->sizeS = S; td->sizeT = T; td->sshift = log2u(S);
    td->fmt = p->textureFmt; td->t0 = p->transparent0;
    td->data = 0; td->pal = 0; td->pidx = 0; td->slotNull = 0;
    td->srep = p->repeatS; td->sflip = p->flipS ? S : 0; td->smask = S - 1; td->smax = (int)S - 1;
    td->tsrep = p->repeatT; td->tflip = p->flipT ? T : 0; td->tmask = T - 1; td->tmax = (int)T - 1;
    td->palAddr = p->paletteAddr;
    switch (p->textureFmt) {
    case 2: case 5: bytes = S * T / 4; break;
    case 3: bytes = S * T / 2; break;
    case 7: bytes = S * T * 2; break;
    default: bytes = S * T; break;
    }
    uint32_t addr = p->textureAddr;
    static const uint16_t palBytes[8] = { 0, 64, 8, 32, 512, 0, 16, 0 };
    if ((addr & 0x1FFFF) + bytes > 0x20000 || (addr >> 17) >= 4) return; /* generic reads */
    if (palBytes[p->textureFmt] && (p->paletteAddr & 0x3FFF) + palBytes[p->textureFmt] > 0x4000) return; /* cross-slot palette */
    if (p->textureFmt == 5) {
        uint32_t a2 = 0x20000 + (addr % 0x20000) / 2 + ((addr / 0x20000 == 2) ? 0x10000 : 0);
        if ((a2 & 0x1FFFF) + bytes / 2 > 0x20000) return;
        td->pidx = get_tex(c, a2);
    }
    td->data = c->tex3D[addr >> 17];
    if (!td->data) { td->slotNull = 1; td->data = (const uint8_t *)1; return; }
    td->data += addr & 0x1FFFF;
    td->pal = get_pal(c, p->paletteAddr);
}

/* a texture the specialised fetches can read: one slot, mapped, with its palette (and 4x4 index words) mapped */
R3D_INLINE int texd_direct(const texd *td) {
    if (!td->data || td->slotNull) return 0;
    if (td->fmt == 5) return td->pidx != 0;
    if (td->fmt == 7) return 1;
    return td->pal != 0;
}

/* rgba5ToRgba6((0x1F << 15) | color) through the tables */
R3D_INLINE uint32_t pal6(const uint8_t *pal, uint32_t index) {
    uint32_t col = U16AT(pal, index * 2);
    return (0x3Fu << 18) | ((uint32_t)c5to6b[(col >> 10) & 0x1F] << 12) | c10to12[col & 0x3FF];
}

R3D_INLINE int wrap_s(const texd *td, int s) {
    if (td->srep) { if (s & td->sflip) s = -1 - s; s &= td->smask; }
    else if (s < 0) s = 0;
    else if (s > td->smax) s = td->smax;
    return s;
}
R3D_INLINE int wrap_t(const texd *td, int t) {
    if (td->tsrep) { if (t & td->tflip) t = -1 - t; t &= td->tmask; }
    else if (t < 0) t = 0;
    else if (t > td->tmax) t = td->tmax;
    return t;
}

/* the 4x4 block's palette word decoded: palette pointer and mode, kept while the texel stays in one block */
typedef struct tile4 { uint32_t tile, palAddr; const uint8_t *pl; uint32_t mode, valid; uint32_t col[4]; } tile4;

/* readTexture for a texd_direct texture, format FMT (1-7) */
R3D_INLINE uint32_t tex_fetch(const r3d_ctx *c, const texd *td, tile4 *tc, int s, int t, const int FMT) {
    s = wrap_s(td, s);
    t = wrap_t(td, t);
    uint32_t o = ((uint32_t)t << td->sshift) + s;
    const uint8_t *pal = td->pal;
    switch (FMT) {
    case 1: {
        uint32_t index = td->data[o];
        uint32_t color = U16AT(pal, (index & 0x1F) * 2) & ~BIT(15);
        uint32_t alpha = (index >> 5) * 4 + (index >> 5) / 2;
        return rgba5to6((alpha << 15) | color);
    }
    case 2: {
        uint32_t index = (td->data[o >> 2] >> ((s & 3) * 2)) & 3;
        if (td->t0 && index == 0) return 0;
        return pal6(pal, index);
    }
    case 3: {
        uint32_t index = (td->data[o >> 1] >> ((s & 1) * 4)) & 0xF;
        if (td->t0 && index == 0) return 0;
        return pal6(pal, index);
    }
    case 4: {
        uint32_t index = td->data[o];
        if (td->t0 && index == 0) return 0;
        return pal6(pal, index);
    }
    case 5: {
        uint32_t tile = ((uint32_t)(t >> 2) << (td->sshift - 2)) + (s >> 2);
        uint32_t index = (td->data[tile * 4 + (t & 3)] >> ((s & 3) * 2)) & 3;
        if (tile != tc->tile) {
            uint32_t palBase = U16AT(td->pidx, tile * 2);
            tc->tile = tile;
            tc->palAddr = td->palAddr + (palBase & 0x3FFF) * 4;
            tc->pl = get_pal(c, tc->palAddr);
            tc->mode = palBase >> 14;
            tc->valid = 0;
        }
        /* the block's four colours, decoded when first used (palette RAM does not change within a span) */
        if (tc->valid & (1u << index)) return tc->col[index];
        const uint8_t *pl = tc->pl;
        uint32_t col;
        if (tc->mode == 0 || tc->mode == 2) {
            if (tc->mode == 0 && index == 3) col = 0;
            else {
                const uint8_t *pe = (index < 2 || (tc->palAddr & 0x3FFF) <= 0x3FF8)
                    ? (pl ? pl + index * 2 : 0)
                    : get_pal(c, tc->palAddr + index * 2);
                col = pe ? pal6(pe, 0) : 0;
            }
        }
        else if (!pl) col = 0;
        else if (tc->mode == 1) {
            col = (index == 2) ? icolor_s(pal6(pl, 0), pal6(pl, 1), 1, 1) : (index == 3) ? 0 : pal6(pl, index);
        }
        else {
            col = (index == 2) ? icolor_s(pal6(pl, 0), pal6(pl, 1), 3, 3) :
                  (index == 3) ? icolor_s(pal6(pl, 0), pal6(pl, 1), 5, 3) : pal6(pl, index);
        }
        tc->valid |= 1u << index;
        tc->col[index] = col;
        return col;
    }
    case 6: {
        uint32_t index = td->data[o];
        uint32_t color = U16AT(pal, (index & 0x07) * 2) & ~BIT(15);
        return rgba5to6(((index >> 3) << 15) | color);
    }
    default: {
        uint32_t color = U16AT(td->data, o * 2);
        return rgba5to6(((color & BIT(15)) ? (0x1Fu << 15) : 0) | color);
    }
    }
}

/* readTexture through texd for any texture */
static uint32_t r3d_texd_read(const r3d_ctx *c, const r3d_poly *p, const texd *td, int s, int t) {
    if (!texd_direct(td)) {
        if (!td->data) return r3d_tex_read(c, p, s, t);
        /* one slot but the slot (or its palette) unmapped: NooDS returns 0 after the wrap */
        if (td->slotNull) return 0;
        if (td->fmt == 5) return 0; /* index words unmapped */
        if (td->fmt != 7 && !td->pal) return 0;
    }
    tile4 tc = { 0xFFFFFFFFu, 0, 0, 0, 0, { 0, 0, 0, 0 } };
    switch (td->fmt) {
    case 1: return tex_fetch(c, td, &tc, s, t, 1);
    case 2: return tex_fetch(c, td, &tc, s, t, 2);
    case 3: return tex_fetch(c, td, &tc, s, t, 3);
    case 4: return tex_fetch(c, td, &tc, s, t, 4);
    case 5: return tex_fetch(c, td, &tc, s, t, 5);
    case 6: return tex_fetch(c, td, &tc, s, t, 6);
    default: return tex_fetch(c, td, &tc, s, t, 7);
    }
}

R3D_INLINE uint32_t blend_mod(uint32_t texel, uint32_t color) {
    uint32_t r = ((((texel >> 0) & 0x3F) + 1) * (((color >> 0) & 0x3F) + 1) - 1) >> 6;
    uint32_t g = ((((texel >> 6) & 0x3F) + 1) * (((color >> 6) & 0x3F) + 1) - 1) >> 6;
    uint32_t b = ((((texel >> 12) & 0x3F) + 1) * (((color >> 12) & 0x3F) + 1) - 1) >> 6;
    uint32_t a = ((((texel >> 18) & 0x3F) + 1) * (((color >> 18) & 0x3F) + 1) - 1) >> 6;
    return (a << 18) | (b << 12) | (g << 6) | r;
}

/* The translucent pixel write (gpu_3d_renderer.cpp:1168-1181), out of line; returns 1 when the polygon ID rule
 * skips the pixel */
static int r3d_put_trans(r3d_ctx *c, const r3d_poly *polygon, uint32_t *fbl, int32_t *dpl, uint32_t *atl, uint32_t *fb1,
                         int32_t *dp1, uint32_t *at1, const uint32_t *at0, uint32_t x, int layer, int32_t depth,
                         uint32_t color, uint32_t d3, int aa) {
    (void)c;
    const uint32_t transMask = 0x1FC03F | ((uint32_t)polygon->fog << 13);
    const uint32_t transBits = BIT(12) | ((uint32_t)polygon->id << 6);
    uint32_t a = atl[x];
    if ((a & BIT(12)) && ((a >> 6) & 0x3F) == polygon->id) return 1;
    uint32_t old = fbl[x];
    fbl[x] = BIT(26) | (((d3 & BIT(3)) && (old & 0xFC0000)) ? icolor63(old, color, color >> 18) : color);
    if (polygon->transNewDepth) dpl[x] = depth;
    atl[x] = (a & transMask) | transBits;
    if (aa && layer == 0 && (at0[x] & BIT(14))) {
        uint32_t old1 = fb1[x];
        fb1[x] = BIT(26) | (((d3 & BIT(3)) && (old1 & 0xFC0000)) ? icolor63(old1, color, color >> 18) : color);
        if (polygon->transNewDepth) dp1[x] = depth;
        at1[x] = (at1[x] & transMask) | transBits;
    }
    return 0;
}

/* The fast kernels. Template parameters (compile-time constants in each instance):
 *   LIN   the span's W values are equal with low bits clear: NooDS's linear fallback (factor -1), else perspective
 *   WB    W-buffer depth, else Z
 *   FMT   0 untextured, 1-7 that texture format through tex_fetch (texd_direct textures), 8 any texture (r3d_texd_read)
 *   GOUR  the colour differs between the span's ends (else it is constant: interpolating equal values returns them)
 *   AA    DISP3DCNT bit 4 (the back layer, edge pushes and edge alphas)
 *   OPQ   the polygon can only give alpha 0 or 63 (alpha 63, texture format not A3I5/A5I3): no translucent path,
 *         and its pixels outside [x1e, x4e) are skipped whatever their colour, so the loop starts and ends there
 *   MODE  0 modulate, 1 decal, 9 any (blend_tex / toon_notex)
 * For polygons that are not shadows, not wireframe (alpha != 0), not depth-equal, with every linear interpolation
 * of the span free of 32-bit wraparound (r3d_span_dispatch checks it). Linear interpolations walk as quotient +
 * remainder (dda): exactly interpolateLinear's two formulas. The perspective factor is udivVar of NooDS's own
 * numerator and denominator, both kept incrementally (the same values mod 2^32). */

static uint32_t r3d_pass_k[256], r3d_pass_st[256], r3d_pass_c[256];
static int32_t r3d_pass_d[256];

/* Perspective spans in two passes (the same pixels, the same order of writes): first the factor, the depth and the
 * depth test for every pixel, keeping the pixels that pass with their factor and depth; then the colour, texture and
 * writes for those. Each loop has few enough live values to stay in registers. Not for shadows. */
R3D_INLINE void span_persp(r3d_ctx *c, const r3d_poly *polygon, const span *sp, int line, const texd *tx,
                           const int WB, const int FMT, const int GOUR, const int AA, const int OPQ, const int MODE) {
    const uint32_t x1 = sp->x1, x2 = sp->x2, x3 = sp->x3, x4 = sp->x4;
    const uint32_t D = x4 - x1;
    const uint32_t d3 = c->disp3DCnt;
    const uint32_t mode = MODE == 9 ? polygon->mode : (uint32_t)MODE;
    uint32_t xs = x1, xe = x4 < 256 ? x4 : 256;
    if (OPQ) {
        if (sp->x1e > xs) xs = sp->x1e;
        if (sp->x4e < xe) xe = sp->x4e;
        if (xs >= xe) return;
    }
    const uint32_t k0 = xs - x1;
    const int rowo = line * 256;
    uint32_t *fb0 = c->fb[0] + rowo, *at0 = c->attr[0] + rowo;
    int32_t *dp0 = c->depth[0] + rowo;
    uint32_t *fb1 = c->fb[1] + rowo, *at1 = c->attr[1] + rowo;
    int32_t *dp1 = c->depth[1] + rowo;
    const uint32_t we0 = sp->we[0], we1 = sp->we[1];
#ifdef R3D_STATS
    c->spans[R3D_K_FAST]++;
    c->pix[R3D_K_FAST] += xe - xs;
#endif
    /* pass 1: x | layer << 8 | factor << 9 and the depth of each pixel that passes */
    /* the pass arrays live outside the stack (one span at a time; a 4 KB stack frame here pushed the setup's own
     * data out of the data cache: DEVNOTES "3D rasteriser (r3d)") */
    uint32_t *const pk = r3d_pass_k, *const pst = r3d_pass_st, *const pc = r3d_pass_c;
    int32_t *const pd = r3d_pass_d;
    int n = 0;
    {
        uint32_t N = (we0 * k0) << 8, Dn = we1 * (D - k0) + we0 * k0;
        const uint32_t N_step = we0 << 8, Dn_step = we0 - we1;
        const int wsh = polygon->wShift;
        fval wf;
        dda zd;
        if (WB) wf = fval_of(we0, we1);
        else dda_init(&zd, sp->ze[0], sp->ze[1], k0, D, rcp_of(D));
        for (uint32_t x = xs; x < xe; x++) {
            uint32_t f = udiv_var(N, Dn); /* N is 0 at x1: 0, as NooDS's clamp */
            N += N_step; Dn += Dn_step;
            int32_t depth;
            if (WB) {
                depth = (int32_t)fval_at(wf, f, 256 - f);
                if (wsh > 0) depth = (int32_t)((uint32_t)depth << wsh);
                else if (wsh < 0) depth >>= -wsh;
            }
            else { depth = (int32_t)zd.v; dda_step(&zd); }
            if (dp0[x] > depth) { pk[n] = x | (f << 9); pd[n] = depth; n++; }
            else if (AA && (at0[x] & BIT(14)) && dp1[x] > depth) { pk[n] = x | BIT(8) | (f << 9); pd[n] = depth; n++; }
        }
    }
    if (!n) return;

    /* pass 2: the texture coordinates and (Gouraud) the vertex colour of each kept pixel */
    const uint32_t alphaBits = (uint32_t)(polygon->alpha ? polygon->alpha : 0x3F) << 18;
    if (FMT) {
        const fval sf = fval_of(sp->se[0] + 0xFFFF, sp->se[1] + 0xFFFF), tf = fval_of(sp->te[0] + 0xFFFF, sp->te[1] + 0xFFFF);
        for (int i = 0; i < n; i++) {
            const uint32_t f = pk[i] >> 9, nf = 256 - f;
            int s = (int)(fval_at(sf, f, nf) - 0xFFFF) >> 4, t = (int)(fval_at(tf, f, nf) - 0xFFFF) >> 4;
            pst[i] = ((uint32_t)s & 0xFFFF) | ((uint32_t)t << 16); /* |s|, |t| < 2^15 (from 16-bit vertex values) */
        }
    }
    uint32_t vcolor = 0;
    if (GOUR) {
        const fval rf = fval_of(sp->re[0], sp->re[1]), gf = fval_of(sp->ge[0], sp->ge[1]), bf = fval_of(sp->be[0], sp->be[1]);
        for (int i = 0; i < n; i++) {
            const uint32_t f = pk[i] >> 9, nf = 256 - f;
            uint32_t rv = fval_at(rf, f, nf) >> 3, gv = fval_at(gf, f, nf) >> 3, bv = fval_at(bf, f, nf) >> 3;
            uint32_t color = alphaBits | (bv << 12) | (gv << 6) | rv;
            if (!FMT && mode == 2) color = toon_notex(c, color);
            pc[i] = color;
        }
    }
    else {
        vcolor = alphaBits | ((sp->be[0] >> 3) << 12) | ((sp->ge[0] >> 3) << 6) | (sp->re[0] >> 3);
        if (!FMT && mode == 2) vcolor = toon_notex(c, vcolor);
    }
    /* pass 3: texels and the blend */
    if (FMT) {
        uint32_t lastST = 0x80008000u; /* no pixel has s = t = -32768 */
        uint32_t texel = 0, tcolor = 0, lastTexel = 0xFFFFFFFFu;
        tile4 tc = { 0xFFFFFFFFu, 0, 0, 0, 0, { 0, 0, 0, 0 } };
        for (int i = 0; i < n; i++) {
            const uint32_t st = pst[i];
            if (GOUR) {
                if (st != lastST) {
                    lastST = st;
                    int s = (int16_t)(st & 0xFFFF), t = (int32_t)st >> 16;
                    texel = (FMT == 8) ? r3d_texd_read(c, polygon, tx, s, t) : tex_fetch(c, tx, &tc, s, t, FMT);
                }
                pc[i] = (MODE == 0) ? blend_mod(texel, pc[i]) : blend_tex(c, mode, texel, pc[i]);
            }
            else {
                if (st != lastST) {
                    lastST = st;
                    int s = (int16_t)(st & 0xFFFF), t = (int32_t)st >> 16;
                    texel = (FMT == 8) ? r3d_texd_read(c, polygon, tx, s, t) : tex_fetch(c, tx, &tc, s, t, FMT);
                    if (texel != lastTexel) {
                        lastTexel = texel;
                        tcolor = (MODE == 0) ? blend_mod(texel, vcolor) : blend_tex(c, mode, texel, vcolor);
                    }
                }
                pc[i] = tcolor;
            }
        }
    }
    else if (!GOUR) {
        for (int i = 0; i < n; i++) pc[i] = vcolor;
    }

    /* pass 4: the writes (gpu_3d_renderer.cpp:1141-1182); back-layer pixels (AA) through r3d_put_slow */
    const uint32_t attrK = ((uint32_t)polygon->fog << 13) | polygon->id;
    const uint32_t ibase = x2 + 1, ilen = (!sp->horizontal && x3 > x2 + 1) ? x3 - x2 - 1 : 0;
    rcp r12 = { 1, 0 }, r34 = { 1, 0 };
    if (AA) { r12 = rcp_span(x1, x2); r34 = rcp_span(x3, x4); }
    for (int i = 0; i < n; i++) {
        const uint32_t k = pk[i], x = k & 0xFF;
        const uint32_t color = pc[i];
        if (AA && (k & BIT(8))) { r3d_put_slow(c, polygon, sp, x, line * 256 + x, 1, pd[i], color, d3); continue; }
        if (OPQ) {
            if (!(color & 0xFC0000)) continue;
        }
        else {
            if (!(color & 0xFC0000) || ((x < sp->x1e || x >= sp->x4e) && ((color >> 18) == 0x3F || !(d3 & BIT(3)))))
                continue;
        }
        if (OPQ || (color >> 18) == 0x3F) {
            uint32_t edge = (x - ibase) >= ilen; /* x <= x2 || x >= x3 || horizontal */
            uint32_t edgeAlpha = 0x3F;
            if (AA && edge) {
                fb1[x] = fb0[x]; dp1[x] = dp0[x]; at1[x] = at0[x];
                if (x <= x2) edgeAlpha = ilin_r(sp->x1a, sp->x2a, x1, x, x2, r12) & 0xFF;
                else if (x >= x3) edgeAlpha = ilin_r(sp->x3a, sp->x4a, x3, x, x4, r34) & 0xFF;
            }
            fb0[x] = BIT(26) | color;
            dp0[x] = pd[i];
            at0[x] = (at0[x] & 0x0FC0) | (edgeAlpha << 15) | (edge << 14) | attrK;
        }
        else r3d_put_trans(c, polygon, fb0, dp0, at0, fb1, dp1, at1, at0, x, 0, pd[i], color, d3, AA);
    }
}

R3D_INLINE void span_fast(r3d_ctx *c, const r3d_poly *polygon, const span *sp, int line, const texd *tx,
                          const int LIN, const int WB, const int FMT, const int GOUR, const int AA, const int OPQ,
                          const int MODE, const int SHADOW) {
    if (!LIN && !SHADOW) { span_persp(c, polygon, sp, line, tx, WB, FMT, GOUR, AA, OPQ, MODE); return; }
    const uint32_t x1 = sp->x1, x2 = sp->x2, x3 = sp->x3, x4 = sp->x4;
    const uint32_t D = x4 - x1;
    const uint32_t d3 = c->disp3DCnt;
    const uint32_t mode = MODE == 9 ? polygon->mode : (uint32_t)MODE;
    uint32_t xs = x1, xe = x4 < 256 ? x4 : 256;
    if (OPQ) {
        if (sp->x1e > xs) xs = sp->x1e;
        if (sp->x4e < xe) xe = sp->x4e;
        if (xs >= xe) return;
    }
    const rcp rD = rcp_of(D);
    const uint32_t k0 = xs - x1;
    const int rowo = line * 256;
    uint32_t *fb0 = c->fb[0] + rowo, *at0 = c->attr[0] + rowo;
    int32_t *dp0 = c->depth[0] + rowo;
    uint32_t *fb1 = c->fb[1] + rowo, *at1 = c->attr[1] + rowo;
    int32_t *dp1 = c->depth[1] + rowo;
    const uint32_t we0 = sp->we[0], we1 = sp->we[1];
    const int wsh = polygon->wShift;
    const uint32_t alphaBits = (uint32_t)(polygon->alpha ? polygon->alpha : 0x3F) << 18;
    const uint32_t attrK = ((uint32_t)polygon->fog << 13) | polygon->id;
#ifdef R3D_STATS
    c->spans[R3D_K_FAST]++;
    c->pix[R3D_K_FAST] += xe - xs;
#endif

    /* perspective factor: N = (we0 * k) << 8, Dn = we1 * (D - k) + we0 * k, both mod 2^32 as NooDS computes them */
    uint32_t N = 0, Dn = 0;
    const uint32_t N_step = we0 << 8, Dn_step = we0 - we1;
    if (!LIN) { N = (we0 * k0) << 8; Dn = we1 * (D - k0) + we0 * k0; }

    dda zd, wd, rd, gd, bd, sd, td;
    fval wf, rf, gf, bf, sf, tf;
    if (WB) {
        if (LIN) dda_init(&wd, we0, we1, k0, D, rD); else wf = fval_of(we0, we1);
    }
    else dda_init(&zd, sp->ze[0], sp->ze[1], k0, D, rD);
    uint32_t vcolor = 0;
    if (GOUR) {
        if (LIN) {
            dda_init(&rd, sp->re[0], sp->re[1], k0, D, rD);
            dda_init(&gd, sp->ge[0], sp->ge[1], k0, D, rD);
            dda_init(&bd, sp->be[0], sp->be[1], k0, D, rD);
        }
        else { rf = fval_of(sp->re[0], sp->re[1]); gf = fval_of(sp->ge[0], sp->ge[1]); bf = fval_of(sp->be[0], sp->be[1]); }
    }
    else {
        vcolor = alphaBits | ((sp->be[0] >> 3) << 12) | ((sp->ge[0] >> 3) << 6) | (sp->re[0] >> 3);
        if (!FMT && mode == 2) vcolor = toon_notex(c, vcolor);
    }
    if (FMT) {
        if (LIN) {
            dda_init(&sd, sp->se[0] + 0xFFFF, sp->se[1] + 0xFFFF, k0, D, rD);
            dda_init(&td, sp->te[0] + 0xFFFF, sp->te[1] + 0xFFFF, k0, D, rD);
        }
        else { sf = fval_of(sp->se[0] + 0xFFFF, sp->se[1] + 0xFFFF); tf = fval_of(sp->te[0] + 0xFFFF, sp->te[1] + 0xFFFF); }
    }
    int lastS = 0x7FFFFFFF, lastT = 0x7FFFFFFF;
    uint32_t texel = 0, tcolor = 0, lastTexel = 0xFFFFFFFFu;
    tile4 tc = { 0xFFFFFFFFu, 0, 0, 0, 0, { 0, 0, 0, 0 } };
    /* the interior (no edge) is x2 < x < x3 on a line that is not the polygon's top or bottom */
    const uint32_t ibase = x2 + 1, ilen = (!sp->horizontal && x3 > x2 + 1) ? x3 - x2 - 1 : 0;

    for (uint32_t x = xs; x < xe; x++) {
        uint32_t f = 0, nf = 0;
        if (!LIN) {
            f = udiv_var(N, Dn); /* N is 0 at x1: 0, as NooDS's clamp */
            nf = 256 - f;
            N += N_step; Dn += Dn_step;
        }
        int32_t depth;
        if (WB) {
            uint32_t w = LIN ? wd.v : fval_at(wf, f, nf);
            depth = (int32_t)w;
            if (wsh > 0) depth = (int32_t)((uint32_t)depth << wsh);
            else if (wsh < 0) depth >>= -wsh;
        }
        else depth = (int32_t)zd.v;

        int layer = 0;
        if (SHADOW) {
            /* shadow polygons (mode 3, ID != 0): drawn where a mask set the stencil bit and the old pixel's ID
             * differs (gpu_3d_renderer.cpp:1026-1033) */
            const uint8_t *stl = c->stencil + rowo;
            if (!(dp0[x] > depth) || !(stl[x] & BIT(0)) || (at0[x] & 0x3F) == polygon->id) {
                if (!(AA && (at0[x] & BIT(14)) && dp1[x] > depth) || !(stl[x] & BIT(1)) || (at1[x] & 0x3F) == polygon->id)
                    goto next;
                layer = 1;
            }
        }
        else if (!(dp0[x] > depth)) {
            if (!AA) goto next;
            if (!((at0[x] & BIT(14)) && dp1[x] > depth)) goto next;
            layer = 1;
        }

        {
            uint32_t color;
            int s = 0, t = 0;
            if (FMT) {
                if (LIN) { s = (int)(sd.v - 0xFFFF) >> 4; t = (int)(td.v - 0xFFFF) >> 4; }
                else { s = (int)(fval_at(sf, f, nf) - 0xFFFF) >> 4; t = (int)(fval_at(tf, f, nf) - 0xFFFF) >> 4; }
            }
            if (GOUR) {
                uint32_t rv, gv, bv;
                if (LIN) { rv = rd.v >> 3; gv = gd.v >> 3; bv = bd.v >> 3; }
                else { rv = fval_at(rf, f, nf) >> 3; gv = fval_at(gf, f, nf) >> 3; bv = fval_at(bf, f, nf) >> 3; }
                color = alphaBits | (bv << 12) | (gv << 6) | rv;
                if (FMT) {
                    if (s != lastS || t != lastT) {
                        lastS = s; lastT = t;
                        texel = (FMT == 8) ? r3d_texd_read(c, polygon, tx, s, t) : tex_fetch(c, tx, &tc, s, t, FMT);
                    }
                    color = (MODE == 0) ? blend_mod(texel, color) : blend_tex(c, mode, texel, color);
                }
                else if (mode == 2) color = toon_notex(c, color);
            }
            else if (FMT) {
                if (s != lastS || t != lastT) {
                    lastS = s; lastT = t;
                    texel = (FMT == 8) ? r3d_texd_read(c, polygon, tx, s, t) : tex_fetch(c, tx, &tc, s, t, FMT);
                    if (texel != lastTexel) {
                        lastTexel = texel;
                        tcolor = (MODE == 0) ? blend_mod(texel, vcolor) : blend_tex(c, mode, texel, vcolor);
                    }
                }
                color = tcolor;
            }
            else color = vcolor;

            if (OPQ) {
                if (!(color & 0xFC0000)) goto next;
            }
            else {
                if (!(color & 0xFC0000) || ((x < sp->x1e || x >= sp->x4e) && ((color >> 18) == 0x3F || !(d3 & BIT(3)))))
                    goto next;
            }

            uint32_t *fbl = layer ? fb1 : fb0, *atl = layer ? at1 : at0;
            int32_t *dpl = layer ? dp1 : dp0;
            if (OPQ || (color >> 18) == 0x3F) {
                uint32_t edge = (x - ibase) >= ilen; /* x <= x2 || x >= x3 || horizontal */
                uint32_t edgeAlpha = 0x3F;
                if (AA && layer == 0 && edge) {
                    fb1[x] = fb0[x]; dp1[x] = dp0[x]; at1[x] = at0[x];
                    if (x <= x2) edgeAlpha = ilin(sp->x1a, sp->x2a, x1, x, x2) & 0xFF;
                    else if (x >= x3) edgeAlpha = ilin(sp->x3a, sp->x4a, x3, x, x4) & 0xFF;
                }
                fbl[x] = BIT(26) | color;
                dpl[x] = depth;
                atl[x] = (atl[x] & 0x0FC0) | (edgeAlpha << 15) | (edge << 14) | attrK;
            }
            else if (r3d_put_trans(c, polygon, fbl, dpl, atl, fb1, dp1, at1, at0, x, layer, depth, color, d3, AA)) goto next;
        }
    next:
        if (LIN) {
            if (WB) dda_step(&wd);
            if (GOUR) { dda_step(&rd); dda_step(&gd); dda_step(&bd); }
            if (FMT) { dda_step(&sd); dda_step(&td); }
        }
        if (!WB) dda_step(&zd);
    }
}

/* Shadow mask polygons (mode 3, ID 0): no pixel drawn, the stencil bits of the pixels failing the depth tests set
 * (gpu_3d_renderer.cpp:1020-1024). Not wireframe, not depth-equal; Z spans with the walk's no-wrap condition */
R3D_INLINE void span_mask(r3d_ctx *c, const r3d_poly *polygon, const span *sp, int line, const int LIN, const int WB,
                          const int AA) {
    const uint32_t x1 = sp->x1, x4 = sp->x4;
    const uint32_t D = x4 - x1;
    uint32_t xe = x4 < 256 ? x4 : 256;
    const rcp rD = rcp_of(D);
    const int rowo = line * 256;
    int32_t *dp0 = c->depth[0] + rowo, *dp1 = c->depth[1] + rowo;
    uint32_t *at0 = c->attr[0] + rowo;
    uint8_t *st = c->stencil + rowo;
    const uint32_t we0 = sp->we[0], we1 = sp->we[1];
    const int wsh = polygon->wShift;
#ifdef R3D_STATS
    c->spans[R3D_K_FAST]++;
    c->pix[R3D_K_FAST] += xe - x1;
#endif
    uint32_t N = 0, Dn = we1 * D;
    const uint32_t N_step = we0 << 8, Dn_step = we0 - we1;
    dda zd, wd;
    fval wf;
    if (WB) { if (LIN) dda_init(&wd, we0, we1, 0, D, rD); else wf = fval_of(we0, we1); }
    else dda_init(&zd, sp->ze[0], sp->ze[1], 0, D, rD);
    for (uint32_t x = x1; x < xe; x++) {
        int32_t depth;
        if (WB) {
            uint32_t w;
            if (LIN) { w = wd.v; dda_step(&wd); }
            else {
                uint32_t f = udiv_var(N, Dn);
                N += N_step; Dn += Dn_step;
                w = fval_at(wf, f, 256 - f);
            }
            depth = (int32_t)w;
            if (wsh > 0) depth = (int32_t)((uint32_t)depth << wsh);
            else if (wsh < 0) depth >>= -wsh;
        }
        else { depth = (int32_t)zd.v; dda_step(&zd); }
        uint32_t bits = 0;
        if (!(dp0[x] > depth)) bits = BIT(0);
        if (!(AA && (at0[x] & BIT(14)) && dp1[x] > depth)) bits |= BIT(1);
        st[x] |= bits;
    }
}

typedef void (*r3d_kernel)(r3d_ctx *, const r3d_poly *, const span *, int, const texd *);

#define R3D_K(L, W, F, G, A, O, M) \
    static void r3d_span_##L##W##F##G##A##O##_##M(r3d_ctx *c, const r3d_poly *p, const span *sp, int line, const texd *tx) \
    { span_fast(c, p, sp, line, tx, L, W, F, G, A, O, M, 0); }
/* the any-format kernels: LIN x TEX x AA compile-time; WB, GOUR and OPQ decided at run time (FMT 8 or 0, MODE 9);
 * built at -O2 (they are the rarely used classes: size over speed) */
#pragma GCC push_options
#pragma GCC optimize("O2")
#define R3D_KA(L, F, A) \
    static void r3d_span_any_##L##F##A(r3d_ctx *c, const r3d_poly *p, const span *sp, int line, const texd *tx, int w, int g, int o) \
    { if (w) { if (o) span_fast(c, p, sp, line, tx, L, 1, F, g, A, 1, 9, 0); else span_fast(c, p, sp, line, tx, L, 1, F, g, A, 0, 9, 0); } \
      else { if (o) span_fast(c, p, sp, line, tx, L, 0, F, g, A, 1, 9, 0); else span_fast(c, p, sp, line, tx, L, 0, F, g, A, 0, 9, 0); } }
#define R3D_KA_A(L, F) R3D_KA(L, F, 0) R3D_KA(L, F, 1)
R3D_KA_A(0, 0) R3D_KA_A(0, 8) R3D_KA_A(1, 0) R3D_KA_A(1, 8)
#pragma GCC pop_options
typedef void (*r3d_akernel)(r3d_ctx *, const r3d_poly *, const span *, int, const texd *, int, int, int);
#define KA(L, F, A) r3d_span_any_##L##F##A
#define KA_A(L, F) KA(L, F, 0), KA(L, F, 1)
/* index: LIN << 2 | TEX << 1 | AA */
static const r3d_akernel any_kernels[8] = { KA_A(0, 0), KA_A(0, 8), KA_A(1, 0), KA_A(1, 8) };
#define KN(L, W, F, G, A, O, M) r3d_span_##L##W##F##G##A##O##_##M

/* the specialised kernels: the classes the bench games spend their pixels in (DEVNOTES "3D rasteriser (r3d)") */
R3D_K(0, 1, 5, 0, 1, 1, 0) /* MKDS: 4x4, W, perspective, flat, AA, opaque, modulate */
R3D_K(0, 1, 5, 1, 1, 1, 0)
R3D_K(0, 1, 3, 0, 1, 1, 0)
R3D_K(0, 1, 3, 1, 1, 1, 0)
R3D_K(0, 1, 1, 0, 1, 0, 0)
R3D_K(0, 0, 3, 0, 1, 1, 0) /* Platinum: 16-colour, Z, perspective, flat, AA, opaque, modulate */
R3D_K(0, 0, 2, 0, 1, 1, 0)
R3D_K(0, 0, 1, 0, 1, 0, 0)
R3D_K(0, 0, 2, 0, 1, 0, 0)
R3D_K(1, 0, 3, 0, 1, 1, 0)
R3D_K(1, 0, 4, 1, 1, 1, 0) /* NSMB: 256-colour, Z, linear, AA, opaque, modulate */
R3D_K(1, 0, 4, 0, 1, 1, 0)
R3D_K(1, 0, 6, 0, 1, 0, 0)
/* MKDS's shadows (mode 3, ID != 0): untextured, W, perspective, flat, AA, translucent */
static void r3d_span_shadow_01001(r3d_ctx *c, const r3d_poly *p, const span *sp, int line, const texd *tx)
{ span_fast(c, p, sp, line, tx, 0, 1, 0, 0, 1, 0, 9, 1); }
typedef struct { uint16_t key; r3d_kernel k; } kspec;
/* key: LIN << 12 | WB << 11 | FMT << 8 | GOUR << 7 | AA << 6 | OPQ << 5 | MODE */
#define KS(L, W, F, G, A, O, M) { (L << 12) | (W << 11) | (F << 8) | (G << 7) | (A << 6) | (O << 5) | M, KN(L, W, F, G, A, O, M) }
static const kspec spec_kernels[] = {
    KS(0, 1, 5, 0, 1, 1, 0), KS(0, 1, 5, 1, 1, 1, 0), KS(0, 1, 3, 0, 1, 1, 0), KS(0, 1, 3, 1, 1, 1, 0),
    KS(0, 1, 1, 0, 1, 0, 0), KS(0, 0, 3, 0, 1, 1, 0), KS(0, 0, 2, 0, 1, 1, 0), KS(0, 0, 1, 0, 1, 0, 0),
    KS(0, 0, 2, 0, 1, 0, 0), KS(1, 0, 3, 0, 1, 1, 0), KS(1, 0, 4, 1, 1, 1, 0), KS(1, 0, 4, 0, 1, 1, 0),
    KS(1, 0, 6, 0, 1, 0, 0),
};

/* spec_kernels by key, filled once (r3d_kernels_init) */
static r3d_kernel spec_table[256];
static void r3d_kernels_init(void) {
    for (unsigned n = 0; n < sizeof(spec_kernels) / sizeof(spec_kernels[0]); n++) {
        uint32_t k = spec_kernels[n].key;
        uint32_t L = (k >> 12) & 1, W = (k >> 11) & 1, F = (k >> 8) & 7, G = (k >> 7) & 1, A = (k >> 6) & 1, O = (k >> 5) & 1;
        spec_table[(L << 7) | (W << 6) | (F << 3) | (G << 2) | (A << 1) | O] = spec_kernels[n].k;
    }
}

#define R3D_M(L, W, A) \
    static void r3d_mask_##L##W##A(r3d_ctx *c, const r3d_poly *p, const span *sp, int line) { span_mask(c, p, sp, line, L, W, A); }
R3D_M(0, 0, 0) R3D_M(0, 0, 1) R3D_M(0, 1, 0) R3D_M(0, 1, 1) R3D_M(1, 0, 0) R3D_M(1, 0, 1) R3D_M(1, 1, 0) R3D_M(1, 1, 1)
typedef void (*r3d_mkernel)(r3d_ctx *, const r3d_poly *, const span *, int);
static const r3d_mkernel mask_kernels[8] = { r3d_mask_000, r3d_mask_001, r3d_mask_010, r3d_mask_011, r3d_mask_100,
    r3d_mask_101, r3d_mask_110, r3d_mask_111 };

#ifdef R3D_STATS
/* per-class histogram of span pixels (the stats builds): key = fmt | mode << 3 | wbuf << 5 | linear << 6 |
 * translucent << 7 | aa << 8 | eq << 9 | gouraud << 10 | wire << 11 */
static uint64_t hist_pix[4096], hist_spans[4096];
void r3d_stats_dump(void) {
    for (int n = 0; n < 40; n++) {
        int best = -1;
        for (int k = 0; k < 4096; k++) if (hist_pix[k] && (best < 0 || hist_pix[k] > hist_pix[best])) best = k;
        if (best < 0) break;
        fprintf(stderr, "r3d-class fmt=%d mode=%d wbuf=%d lin=%d trans=%d aa=%d eq=%d gour=%d wire=%d pix=%llu spans=%llu\n",
            best & 7, (best >> 3) & 3, (best >> 5) & 1, (best >> 6) & 1, (best >> 7) & 1, (best >> 8) & 1,
            (best >> 9) & 1, (best >> 10) & 1, (best >> 11) & 1, (unsigned long long)hist_pix[best],
            (unsigned long long)hist_spans[best]);
        hist_pix[best] = 0;
    }
}
void r3d_stats_reset(void) { memset(hist_pix, 0, sizeof(hist_pix)); memset(hist_spans, 0, sizeof(hist_spans)); }
#endif

static void r3d_span_dispatch(r3d_ctx *c, const r3d_poly *polygon, const span *sp, int line) {
#ifdef R3D_STATS
    {
        uint32_t xe = sp->x4 < 256 ? sp->x4 : 256;
        int lin = (sp->we[0] == sp->we[1] && !(sp->we[0] & 0x7F));
        int trans = polygon->alpha < 0x3F || polygon->textureFmt == 1 || polygon->textureFmt == 6;
        int gour = !(sp->re[0] == sp->re[1] && sp->ge[0] == sp->ge[1] && sp->be[0] == sp->be[1]);
        int key = polygon->textureFmt | (polygon->mode << 3) | (polygon->wBuffer << 5) | (lin << 6) | (trans << 7) |
            (((c->disp3DCnt >> 4) & 1) << 8) | (polygon->depthTestEqual << 9) | (gour << 10) | ((polygon->alpha == 0) << 11);
        hist_pix[key] += xe - sp->x1;
        hist_spans[key]++;
    }
#endif
    const uint32_t D = sp->x4 - sp->x1;
    const int lin = (sp->we[0] == sp->we[1] && !(sp->we[0] & 0x7F));
    const int aa = (c->disp3DCnt >> 4) & 1;
    if (polygon->mode == 3 && polygon->id == 0 && polygon->alpha != 0 && !polygon->depthTestEqual) {
        int ok = 1;
        if (!polygon->wBuffer) ok = dda_ok(sp->ze[0], sp->ze[1], D);
        else if (lin) ok = dda_ok(sp->we[0], sp->we[1], D);
        if (ok) { mask_kernels[(lin << 2) | (polygon->wBuffer << 1) | aa](c, polygon, sp, line); return; }
    }
    if ((polygon->mode != 3 || polygon->id != 0) && polygon->alpha != 0 && !polygon->depthTestEqual) {
        int gour = !(sp->re[0] == sp->re[1] && sp->ge[0] == sp->ge[1] && sp->be[0] == sp->be[1]);
        int tex = polygon->textureFmt != 0;
        int ok = 1;
        if (!polygon->wBuffer) ok &= dda_ok(sp->ze[0], sp->ze[1], D);
        /* colour channels stay within 6 bits (the kernels' opaque test and constant colour rely on it): the edge
         * colours are at most 63 << 3, and the perspective factor at most 256 (no 32-bit wrap in NooDS's numerator
         * and denominator over the pixels drawn) */
        ok &= (sp->re[0] | sp->re[1] | sp->ge[0] | sp->ge[1] | sp->be[0] | sp->be[1]) < 512;
        if (!lin) {
            /* span_persp keeps S and T in 16 bits each: the edge values within the vertices' 16-bit range */
            if (tex) ok &= ((uint32_t)(sp->se[0] + 0xFFFF) | (uint32_t)(sp->se[1] + 0xFFFF) |
                            (uint32_t)(sp->te[0] + 0xFFFF) | (uint32_t)(sp->te[1] + 0xFFFF)) <= 0x1FFFF;
            uint32_t wmax = sp->we[0] > sp->we[1] ? sp->we[0] : sp->we[1];
            uint32_t kmax = (sp->x4 < 256 ? sp->x4 : 256) - sp->x1;
            ok &= !(((uint64_t)wmax * D) >> 32) && !(((uint64_t)sp->we[0] * kmax) >> 24);
        }
        if (lin) {
            if (polygon->wBuffer) ok &= dda_ok(sp->we[0], sp->we[1], D);
            if (gour) ok &= dda_ok(sp->re[0], sp->re[1], D) & dda_ok(sp->ge[0], sp->ge[1], D) & dda_ok(sp->be[0], sp->be[1], D);
            if (tex) ok &= dda_ok(sp->se[0] + 0xFFFF, sp->se[1] + 0xFFFF, D) & dda_ok(sp->te[0] + 0xFFFF, sp->te[1] + 0xFFFF, D);
        }
        if (ok && polygon->mode == 3) {
            /* the shadow kernel (the dispatch reaches here with mode 3 only for ID != 0) */
            if (!lin && polygon->wBuffer && !tex && !gour && aa && polygon->alpha != 0x3F) {
                r3d_span_shadow_01001(c, polygon, sp, line, 0);
                return;
            }
            ok = 0;
        }
        if (ok) {
            int opq = polygon->alpha == 0x3F && polygon->textureFmt != 1 && polygon->textureFmt != 6;
            texd tx;
            if (tex) {
                r3d_texd_init(c, polygon, &tx);
                if (polygon->mode == 0 && texd_direct(&tx)) {
                    /* key: LIN << 7 | WB << 6 | FMT << 3 | GOUR << 2 | AA << 1 | OPQ (the specialised kernels are all
                     * modulate) */
                    r3d_kernel k = spec_table[(lin << 7) | (polygon->wBuffer << 6) | (polygon->textureFmt << 3) |
                        (gour << 2) | (aa << 1) | opq];
                    if (k) { k(c, polygon, sp, line, &tx); return; }
                }
            }
            any_kernels[(lin << 2) | (tex << 1) | aa](c, polygon, sp, line, &tx, polygon->wBuffer, gour, opq);
            return;
        }
    }
    r3d_span_generic(c, polygon, sp, line);
}

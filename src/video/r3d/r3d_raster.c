/* r3d: the 3D span rasteriser. Exact re-implementation of Gpu3DRenderer::drawScanline1's clear, drawPolygon and
 * finishScanline (src/noods/core/gpu/gpu_3d_renderer.cpp): same edge walk, same perspective factors, same rounding,
 * same depth/attribute/stencil rules, same finish passes. What changes is how the per-pixel work is done: the
 * polygon's loop-invariant decisions are made once per span, the linear interpolations walk incrementally
 * (quotient + remainder, exact), the perspective factor is tracked incrementally (exact: r3d_fac_* below), the
 * texel decode is chosen once per span and the per-pixel divisions are reciprocals or shifts.
 * DEVNOTES "3D rasteriser (r3d)" has the classes and the NooDS quirks this keeps (with gpu_3d_renderer.cpp lines). */
#include "r3d.h"
#include <string.h>
#include <stdlib.h>

#define BIT(i) (1U << (i))
#define R3D_INLINE static inline __attribute__((always_inline))
#define R3D_SWAP(a, b) do { __typeof__(a) t_ = (a); (a) = (b); (b) = t_; } while (0)

extern const uint32_t r3d_recip_table[256];
static uint32_t recip_small[1024];

/* RGB555 -> RGBA6 through two tables: red and green (10 bits) and blue, x * 2 + (x > 0) per channel */
static uint16_t c10to12[1024];
static uint8_t c5to6b[32];

static void r3d_kernels_init(void);

void r3d_init(void) {
    if (recip_small[2]) return;
    r3d_kernels_init();
    for (uint32_t i = 0; i < 32; i++) c5to6b[i] = i ? i * 2 + 1 : 0;
    for (uint32_t i = 0; i < 1024; i++) c10to12[i] = (uint16_t)(c5to6b[i & 31] | (c5to6b[i >> 5] << 6));
    for (uint32_t d = 2; d < 1024; d++) recip_small[d] = 0xFFFFFFFFu / d;
}

/* ---- exact division helpers (the C twins of exact_div.h's RecipU32 / udivVar) ---------------------------------- */
typedef struct { uint32_t d, m; } rcp;

R3D_INLINE rcp rcp_of(uint32_t d) {
    rcp r;
    r.d = d;
    r.m = (d > 1) ? (d < 1024 ? recip_small[d] : 0xFFFFFFFFu / d) : 0;
    return r;
}
/* spanRecip: d = x2 - x1 when x2 > x1 (else unused: the interpolation returns before dividing) */
R3D_INLINE rcp rcp_span(uint32_t x1, uint32_t x2) {
    rcp r = { 1, 0 };
    if (x2 > x1) r = rcp_of(x2 - x1);
    return r;
}
R3D_INLINE uint32_t rcp_div(rcp r, uint32_t n) {
    if (r.d == 1) return n;
    uint32_t q = (uint32_t)(((uint64_t)n * r.m) >> 32);
    if (n - q * r.d >= r.d) q++;
    return q;
}

uint32_t r3d_udiv_var(uint32_t n, uint32_t d) {
    if (d == 0) return 0;
    uint32_t s = __builtin_clz(d);
    uint32_t dn = d << s;
    uint32_t rec = r3d_recip_table[(dn >> 23) & 0xFF];
    uint32_t q = (uint32_t)(((uint64_t)n * rec) >> 32) >> (31 - s);
    uint32_t r = n - q * d;
    if (r >= d) {
        q++; r -= d;
        if (r >= d) {
            q++; r -= d;
            if (r >= d) q += r / d;
        }
    }
    return q;
}
R3D_INLINE uint32_t udiv_var(uint32_t n, uint32_t d) {
    if (d == 0) return 0;
    uint32_t s = __builtin_clz(d);
    uint32_t dn = d << s;
    uint32_t rec = r3d_recip_table[(dn >> 23) & 0xFF];
    uint32_t q = (uint32_t)(((uint64_t)n * rec) >> 32) >> (31 - s);
    uint32_t r = n - q * d;
    if (r >= d) {
        q++; r -= d;
        if (r >= d) {
            q++; r -= d;
            if (r >= d) q += r / d;
        }
    }
    return q;
}

/* n / 63 for n < 2^13 (the blend's (v2 - v1) * a / 63 with v, a <= 63): checked exhaustively by tests/suites/r3d */
R3D_INLINE uint32_t div63(uint32_t n) { return (n * 0x8209u) >> 21; }
uint32_t r3d_div63(uint32_t n) { return div63(n); }

/* ---- NooDS's interpolation primitives (gpu_3d_renderer.cpp:393-431) ------------------------------------------- */
R3D_INLINE uint32_t ilin_r(uint32_t v1, uint32_t v2, uint32_t x1, uint32_t x, uint32_t x2, rcp r) {
    if (x <= x1) return v1;
    if (x >= x2) return v2;
    if (v1 <= v2) return v1 + rcp_div(r, (v2 - v1) * (x - x1));
    return v2 + rcp_div(r, (v1 - v2) * (x2 - x));
}
R3D_INLINE uint32_t ilin(uint32_t v1, uint32_t v2, uint32_t x1, uint32_t x, uint32_t x2) {
    if (x <= x1) return v1;
    if (x >= x2) return v2;
    rcp r = rcp_of(x2 - x1);
    if (v1 <= v2) return v1 + rcp_div(r, (v2 - v1) * (x - x1));
    return v2 + rcp_div(r, (v1 - v2) * (x2 - x));
}
R3D_INLINE uint32_t ilinrev(uint32_t v1, uint32_t v2, uint32_t x1, uint32_t x, uint32_t x2) {
    if (x <= x1) return v1;
    if (x >= x2) return v2;
    rcp r = rcp_of(x2 - x1);
    if (v1 <= v2) return v2 - rcp_div(r, (v2 - v1) * (x2 - x));
    return v1 - rcp_div(r, (v1 - v2) * (x - x1));
}
R3D_INLINE uint32_t ifac(uint32_t factor, uint32_t shift, uint32_t v1, uint32_t v2) {
    if (v1 <= v2) return v1 + (((v2 - v1) * factor) >> shift);
    return v2 + (((v1 - v2) * ((1u << shift) - factor)) >> shift);
}
/* interpolateColor(c1, c2, 0, a, 63): the translucent blend and the anti-aliasing blend */
R3D_INLINE uint32_t ich63(uint32_t v1, uint32_t v2, uint32_t a) {
    if (a == 0) return v1;
    if (a >= 63) return v2;
    if (v1 <= v2) return v1 + div63((v2 - v1) * a);
    return v2 + div63((v1 - v2) * (63 - a));
}
R3D_INLINE uint32_t icolor63(uint32_t c1, uint32_t c2, uint32_t a) {
    uint32_t r = ich63((c1 >> 0) & 0x3F, (c2 >> 0) & 0x3F, a);
    uint32_t g = ich63((c1 >> 6) & 0x3F, (c2 >> 6) & 0x3F, a);
    uint32_t b = ich63((c1 >> 12) & 0x3F, (c2 >> 12) & 0x3F, a);
    uint32_t a1 = (c1 >> 18) & 0x3F, a2 = (c2 >> 18) & 0x3F;
    return ((a1 > a2 ? a1 : a2) << 18) | (b << 12) | (g << 6) | r;
}
/* interpolateColor(c1, c2, 0, x, x2) with x2 = 2 or 8 (the 4x4 texture's blended colours) */
R3D_INLINE uint32_t ichs(uint32_t v1, uint32_t v2, uint32_t x, uint32_t sh) {
    if (v1 <= v2) return v1 + (((v2 - v1) * x) >> sh);
    return v2 + (((v1 - v2) * ((1u << sh) - x)) >> sh);
}
R3D_INLINE uint32_t icolor_s(uint32_t c1, uint32_t c2, uint32_t x, uint32_t sh) {
    uint32_t r = ichs((c1 >> 0) & 0x3F, (c2 >> 0) & 0x3F, x, sh);
    uint32_t g = ichs((c1 >> 6) & 0x3F, (c2 >> 6) & 0x3F, x, sh);
    uint32_t b = ichs((c1 >> 12) & 0x3F, (c2 >> 12) & 0x3F, x, sh);
    uint32_t a1 = (c1 >> 18) & 0x3F, a2 = (c2 >> 18) & 0x3F;
    return ((a1 > a2 ? a1 : a2) << 18) | (b << 12) | (g << 6) | r;
}

R3D_INLINE uint32_t rgba5to6(uint32_t color) {
    uint32_t r = ((color >> 0) & 0x1F) * 2; if (r > 0) r++;
    uint32_t g = ((color >> 5) & 0x1F) * 2; if (g > 0) g++;
    uint32_t b = ((color >> 10) & 0x1F) * 2; if (b > 0) b++;
    uint32_t a = ((color >> 15) & 0x1F) * 2; if (a > 0) a++;
    return (a << 18) | (b << 12) | (g << 6) | r;
}
uint32_t r3d_rgba5_to_rgba6(uint32_t color) { return rgba5to6(color); }

#define U16AT(p, i) (*(const uint16_t *)((const uint8_t *)(p) + (i)))

/* ---- texture reads: Gpu3DRenderer::readTexture (gpu_3d_renderer.cpp:433-630), exact ---------------------------- */
R3D_INLINE uint8_t *get_tex(const r3d_ctx *c, uint32_t address) {
    uint8_t *slot = R3D_SLOT(c->tex3D, address >> 17, 4);
    return slot ? &slot[address & 0x1FFFF] : 0;
}
R3D_INLINE uint8_t *get_pal(const r3d_ctx *c, uint32_t address) {
    uint8_t *slot = R3D_SLOT(c->pal3D, address >> 14, 6);
    return slot ? &slot[address & 0x3FFF] : 0;
}

static uint32_t r3d_tex_read(const r3d_ctx *c, const r3d_poly *p, int s, int t) {
    if (p->repeatS) {
        if (p->flipS && (s & p->sizeS)) s = -1 - s;
        s &= p->sizeS - 1;
    }
    else if (s < 0) s = 0;
    else if (s >= p->sizeS) s = p->sizeS - 1;
    if (p->repeatT) {
        if (p->flipT && (t & p->sizeT)) t = -1 - t;
        t &= p->sizeT - 1;
    }
    else if (t < 0) t = 0;
    else if (t >= p->sizeT) t = p->sizeT - 1;

    switch (p->textureFmt) {
    case 1: {
        uint8_t *data = get_tex(c, p->textureAddr + (t * p->sizeS + s));
        if (!data) return 0;
        uint8_t index = *data;
        uint8_t *pal = get_pal(c, p->paletteAddr + (index & 0x1F) * 2);
        if (!pal) return 0;
        uint16_t color = U16AT(pal, 0) & ~BIT(15);
        uint8_t alpha = (index >> 5) * 4 + (index >> 5) / 2;
        return rgba5to6((alpha << 15) | color);
    }
    case 2: {
        uint8_t *data = get_tex(c, p->textureAddr + (t * p->sizeS + s) / 4);
        if (!data) return 0;
        uint8_t index = (*data >> ((s % 4) * 2)) & 0x03;
        if (p->transparent0 && index == 0) return 0;
        uint8_t *pal = get_pal(c, p->paletteAddr + index * 2);
        if (!pal) return 0;
        return rgba5to6((0x1F << 15) | U16AT(pal, 0));
    }
    case 3: {
        uint8_t *data = get_tex(c, p->textureAddr + (t * p->sizeS + s) / 2);
        if (!data) return 0;
        uint8_t index = (*data >> ((s % 2) * 4)) & 0x0F;
        if (p->transparent0 && index == 0) return 0;
        uint8_t *pal = get_pal(c, p->paletteAddr + index * 2);
        if (!pal) return 0;
        return rgba5to6((0x1F << 15) | U16AT(pal, 0));
    }
    case 4: {
        uint8_t *data = get_tex(c, p->textureAddr + (t * p->sizeS + s));
        if (!data) return 0;
        uint8_t index = *data;
        if (p->transparent0 && index == 0) return 0;
        uint8_t *pal = get_pal(c, p->paletteAddr + index * 2);
        if (!pal) return 0;
        return rgba5to6((0x1F << 15) | U16AT(pal, 0));
    }
    case 5: {
        int tile = (t / 4) * (p->sizeS / 4) + (s / 4);
        uint8_t *data = get_tex(c, p->textureAddr + (tile * 4 + t % 4));
        if (!data) return 0;
        uint8_t index = (*data >> ((s % 4) * 2)) & 0x03;
        uint32_t address = 0x20000 + (p->textureAddr % 0x20000) / 2 + ((p->textureAddr / 0x20000 == 2) ? 0x10000 : 0);
        if (!(data = get_tex(c, address + tile * 2))) return 0;
        uint16_t palBase = U16AT(data, 0);
        uint8_t *pal = get_pal(c, p->paletteAddr + (palBase & 0x3FFF) * 4 + (((~palBase >> 14) & 1) * (index * 2)));
        if (!pal) return 0;
        uint32_t c1, c2;
        switch ((palBase & 0xC000) >> 14) {
        case 0:
            if (index == 3) return 0;
            return rgba5to6((0x1F << 15) | U16AT(pal, 0));
        case 1:
            switch (index) {
            case 2:
                c1 = rgba5to6((0x1F << 15) | U16AT(pal, 0));
                c2 = rgba5to6((0x1F << 15) | U16AT(pal, 2));
                return icolor_s(c1, c2, 1, 1);
            case 3:
                return 0;
            default:
                return rgba5to6((0x1F << 15) | U16AT(pal, index * 2));
            }
        case 2:
            return rgba5to6((0x1F << 15) | U16AT(pal, 0));
        default:
            switch (index) {
            case 2:
                c1 = rgba5to6((0x1F << 15) | U16AT(pal, 0));
                c2 = rgba5to6((0x1F << 15) | U16AT(pal, 2));
                return icolor_s(c1, c2, 3, 3);
            case 3:
                c1 = rgba5to6((0x1F << 15) | U16AT(pal, 0));
                c2 = rgba5to6((0x1F << 15) | U16AT(pal, 2));
                return icolor_s(c1, c2, 5, 3);
            default:
                return rgba5to6((0x1F << 15) | U16AT(pal, index * 2));
            }
        }
    }
    case 6: {
        uint8_t *data = get_tex(c, p->textureAddr + (t * p->sizeS + s));
        if (!data) return 0;
        uint8_t index = *data;
        uint8_t *pal = get_pal(c, p->paletteAddr + (index & 0x07) * 2);
        if (!pal) return 0;
        uint16_t color = U16AT(pal, 0) & ~BIT(15);
        uint8_t alpha = index >> 3;
        return rgba5to6((alpha << 15) | color);
    }
    default: {
        uint8_t *data = get_tex(c, p->textureAddr + (t * p->sizeS + s) * 2);
        if (!data) return 0;
        uint16_t color = U16AT(data, 0);
        uint8_t alpha = (color & BIT(15)) ? 0x1F : 0;
        return rgba5to6((alpha << 15) | color);
    }
    }
}

/* ---- the line clear (drawScanline1, gpu_3d_renderer.cpp:222-237) ---------------------------------------------- */
void r3d_clear_line(r3d_ctx *c, int line) {
    uint32_t cc = c->clearColor;
    uint32_t color = BIT(26) | rgba5to6(((cc & 0x001F0000) >> 1) | (cc & 0x00007FFF));
    int32_t depth = (c->clearDepth == 0x7FFF) ? 0xFFFFFF : (int32_t)(c->clearDepth << 9);
    uint32_t attrib = ((cc & BIT(15)) >> 2) | ((cc & 0x3F000000) >> 18) | ((cc & 0x3F000000) >> 24) |
        (0x3F << 15) | (((cc & 0x001F0000) && ((cc & 0x001F0000) >> 16) < 31) << 12);
    uint32_t *fb = c->fb[0] + line * 256, *at = c->attr[0] + line * 256;
    int32_t *dp = c->depth[0] + line * 256;
    for (int i = 0; i < 256; i += 4) {
        fb[i] = color; fb[i + 1] = color; fb[i + 2] = color; fb[i + 3] = color;
        dp[i] = depth; dp[i + 1] = depth; dp[i + 2] = depth; dp[i + 3] = depth;
        at[i] = attrib; at[i + 1] = attrib; at[i + 2] = attrib; at[i + 3] = attrib;
    }
    c->stencilClear[line] = 0;
}

/* ---- the span: everything drawPolygon computes before its pixel loop ------------------------------------------- */
typedef struct span {
    uint32_t x1, x2, x3, x4;      /* x4 already incremented (gpu_3d_renderer.cpp:945) */
    uint32_t x1a, x2a, x3a, x4a;  /* edge alphas */
    uint32_t x1e, x4e;            /* hidden-edge bounds */
    int horizontal;
    uint32_t ze[2], we[2], re[2], ge[2], be[2], se[2], te[2];
} span;

#include "r3d_kernels.h"

/* drawPolygon's edge walk (gpu_3d_renderer.cpp:632-957), exact */
void r3d_draw_polygon(r3d_ctx *c, int line, int idx) {
    const r3d_poly *polygon = &c->polys[idx];
    const r3d_vertex *vertices[R3D_CORNERS];
    int size = polygon->size;
    for (int i = 0; i < size; i++) vertices[i] = &c->verts[polygon->vertices + i];
    if (polygon->crossed) R3D_SWAP(vertices[2], vertices[3]);

    int start = 0;
    for (int i = 0; i < size; i++)
        if (vertices[start]->y > vertices[i]->y) start = i;

    /* the indices stay in [0, size): the % of drawPolygon as a compare */
#define R3D_NEXT(i) ((i) + 1 == size ? 0 : (i) + 1)
#define R3D_PREV(i) ((i) == 0 ? size - 1 : (i) - 1)
    int v[4] = { start, R3D_NEXT(start), start, R3D_PREV(start) };
    while (vertices[v[1]]->y <= line) {
        v[0] = v[1];
        v[1] = R3D_NEXT(v[1]);
        if (v[0] == start) break;
    }
    while (vertices[v[3]]->y <= line) {
        v[2] = v[3];
        v[3] = R3D_PREV(v[3]);
        if (v[2] == start) break;
    }
    if (polygon->clockwise) {
        R3D_SWAP(v[0], v[2]);
        R3D_SWAP(v[1], v[3]);
    }
    if (vertices[v[0]]->y > vertices[v[1]]->y) R3D_SWAP(v[0], v[1]);
    if (vertices[v[2]]->y > vertices[v[3]]->y) R3D_SWAP(v[2], v[3]);

    const uint32_t aa = c->disp3DCnt & BIT(4);
    span sp;
    uint32_t x1, x2, x3, x4;
    uint32_t x1a = 0x3F, x2a = 0x3F, x3a = 0x3F, x4a = 0x3F;

    /* left edge */
    {
        const r3d_vertex *a = vertices[v[0]], *b = vertices[v[1]];
        if (a->y == b->y) {
            x1 = a->x; x2 = b->x;
            if (a->x > b->x) { R3D_SWAP(v[0], v[1]); R3D_SWAP(x1, x2); }
        }
        else if (abs(b->x - a->x) > b->y - a->y) {
            rcp r = rcp_span(a->y, b->y);
            x1 = ilin_r(a->x * 2, b->x * 2, a->y, line, b->y, r) + 1;
            x2 = ilin_r(a->x * 2, b->x * 2, a->y, line + 1, b->y, r) + 1;
            int negative = (a->x > b->x);
            if (negative) { R3D_SWAP(v[0], v[1]); R3D_SWAP(x1, x2); }
            if (aa) {
                const r3d_vertex *a2 = vertices[v[0]], *b2 = vertices[v[1]];
                rcp r2 = rcp_span(a2->x * 2, b2->x * 2);
                x1a = ilin_r(a2->y * 64, b2->y * 64, a2->x * 2, x1, b2->x * 2, r2) & 0x3F;
                x2a = ilin_r(a2->y * 64, b2->y * 64, a2->x * 2, x2 - 2, b2->x * 2, r2) & 0x3F;
                if (negative) { x1a = 0x3F - x1a; x2a = 0x3F - x2a; }
            }
            x1 >>= 1;
            x2 >>= 1;
        }
        else {
            if (a->x > b->x)
                x1 = ilinrev(a->x * 64, b->x * 64, a->y, line, b->y) - 1;
            else
                x1 = ilin(a->x * 64, b->x * 64, a->y, line, b->y);
            if (aa) {
                if (abs(b->x - a->x) == b->y - a->y) x2a = x1a = 0x20;
                else x2a = x1a = 0x3F - (x1 & 0x3F);
            }
            x2 = x1 >>= 6;
        }
    }

    /* right edge */
    {
        const r3d_vertex *a = vertices[v[2]], *b = vertices[v[3]];
        if (a->y == b->y) {
            x3 = a->x; x4 = b->x;
            if (a->x > b->x) { R3D_SWAP(v[2], v[3]); R3D_SWAP(x3, x4); }
        }
        else if (a->x == b->x) {
            x3 = a->x;
            if ((vertices[v[0]]->x != vertices[v[1]]->x || vertices[v[0]]->x != a->x) && x3 > 0) x3--;
            x4 = x3;
        }
        else if (abs(b->x - a->x) > b->y - a->y) {
            rcp r = rcp_span(a->y, b->y);
            x3 = ilin_r(a->x * 2, b->x * 2, a->y, line, b->y, r) + 1;
            x4 = ilin_r(a->x * 2, b->x * 2, a->y, line + 1, b->y, r) + 1;
            int negative = (a->x > b->x);
            if (negative) { R3D_SWAP(v[2], v[3]); R3D_SWAP(x3, x4); }
            if (aa) {
                const r3d_vertex *a2 = vertices[v[2]], *b2 = vertices[v[3]];
                rcp r2 = rcp_span(a2->x * 2, b2->x * 2);
                x3a = ilin_r(a2->y * 64, b2->y * 64, a2->x * 2, x3, b2->x * 2, r2) & 0x3F;
                x4a = ilin_r(a2->y * 64, b2->y * 64, a2->x * 2, x4 - 2, b2->x * 2, r2) & 0x3F;
                if (!negative) { x3a = 0x3F - x3a; x4a = 0x3F - x4a; }
            }
            x3 >>= 1;
            x4 >>= 1;
        }
        else {
            if (a->x > b->x)
                x3 = ilinrev(a->x * 64, b->x * 64, a->y, line, b->y) - 1;
            else
                x3 = ilin(a->x * 64, b->x * 64, a->y, line, b->y);
            if (aa) {
                if (abs(b->x - a->x) == b->y - a->y) x4a = x3a = 0x20;
                else x4a = x3a = x3 & 0x3F;
            }
            x4 = x3 >>= 6;
        }
    }

    if (x2 > x1) x2--;
    if (x4 > x3) x4--;
    if (x2 > x3) { x2 = x3; }
    if (x1 > x2) { x2 = x1; x1a = 0x3F - x1a; x2a = 0x3F - x2a; }
    if (x2 > x3) { x3 = x2; }
    if (x3 > x4) { x3 = x4; x3a = 0x3F - x3a; x4a = 0x3F - x4a; }
    if (x1 > x4) {
        R3D_SWAP(v[0], v[2]); R3D_SWAP(v[1], v[3]);
        R3D_SWAP(x1, x3); R3D_SWAP(x2, x4);
        R3D_SWAP(x1a, x3a); R3D_SWAP(x2a, x4a);
    }

    uint32_t xe1[2], xe[2], xe2[2];
    int hideLeft, hideRight;
    if (abs(vertices[v[1]]->x - vertices[v[0]]->x) > abs(vertices[v[1]]->y - vertices[v[0]]->y)) {
        xe1[0] = vertices[v[0]]->x; xe[0] = x1; xe2[0] = vertices[v[1]]->x;
        hideLeft = (vertices[v[0]]->y < vertices[v[1]]->y);
    }
    else {
        xe1[0] = vertices[v[0]]->y; xe[0] = line; xe2[0] = vertices[v[1]]->y;
        hideLeft = 0;
    }
    if (abs(vertices[v[3]]->x - vertices[v[2]]->x) > abs(vertices[v[3]]->y - vertices[v[2]]->y)) {
        xe1[1] = vertices[v[2]]->x; xe[1] = x4; xe2[1] = vertices[v[3]]->x;
        hideRight = (vertices[v[2]]->y > vertices[v[3]]->y);
    }
    else {
        xe1[1] = vertices[v[2]]->y; xe[1] = line; xe2[1] = vertices[v[3]]->y;
        hideRight = (vertices[v[2]]->x != vertices[v[3]]->x);
    }

    uint32_t ws[4];
    if (polygon->wShift >= 0) {
        for (int i = 0; i < 4; i++) ws[i] = vertices[v[i]]->w >> polygon->wShift;
    }
    else {
        for (int i = 0; i < 4; i++) ws[i] = vertices[v[i]]->w << -polygon->wShift;
    }

    /* The values the kernels read: Z only for Z-buffering, S/T only when textured, and when every vertex has the
     * same colour the edge colours are that colour (both interpolations return v1 when v1 == v2) */
    const int needZ = !polygon->wBuffer, needST = polygon->textureFmt != 0;
    int flat = 1;
    for (int i = 1; i < size; i++) flat &= vertices[i]->color == vertices[0]->color;
    if (flat) {
        uint32_t cc = vertices[0]->color;
        sp.re[0] = sp.re[1] = ((cc >> 0) & 0x3F) << 3;
        sp.ge[0] = sp.ge[1] = ((cc >> 6) & 0x3F) << 3;
        sp.be[0] = sp.be[1] = ((cc >> 12) & 0x3F) << 3;
    }
    if (!needZ) sp.ze[0] = sp.ze[1] = 0;
    if (!needST) sp.se[0] = sp.se[1] = sp.te[0] = sp.te[1] = 0;
    for (int i = 0; i < 2; i++) {
        int i2 = i * 2;
        const r3d_vertex *a = vertices[v[i2]], *b = vertices[v[i2 + 1]];
        rcp re1 = rcp_span(xe1[i], xe2[i]);
        if (needZ) sp.ze[i] = ilin_r(a->z, b->z, xe1[i], xe[i], xe2[i], re1);
        if (ws[i2] == ws[i2 + 1] && !(ws[i2] & 0x00FE)) {
            sp.we[i] = ilin_r(ws[i2], ws[i2 + 1], xe1[i], xe[i], xe2[i], re1);
            if (!flat) {
                sp.re[i] = ilin_r(((a->color >> 0) & 0x3F) << 3, ((b->color >> 0) & 0x3F) << 3, xe1[i], xe[i], xe2[i], re1);
                sp.ge[i] = ilin_r(((a->color >> 6) & 0x3F) << 3, ((b->color >> 6) & 0x3F) << 3, xe1[i], xe[i], xe2[i], re1);
                sp.be[i] = ilin_r(((a->color >> 12) & 0x3F) << 3, ((b->color >> 12) & 0x3F) << 3, xe1[i], xe[i], xe2[i], re1);
            }
            if (needST) {
                sp.se[i] = ilin_r((int32_t)a->s + 0xFFFF, (int32_t)b->s + 0xFFFF, xe1[i], xe[i], xe2[i], re1) - 0xFFFF;
                sp.te[i] = ilin_r((int32_t)a->t + 0xFFFF, (int32_t)b->t + 0xFFFF, xe1[i], xe[i], xe2[i], re1) - 0xFFFF;
            }
        }
        else {
            uint32_t factor;
            if (xe[i] <= xe1[i]) factor = 0;
            else if (xe[i] >= xe2[i]) factor = (1 << 9);
            else {
                /* udiv64Small's quotient: (ws/2 * (xe - xe1)) << 9 over den; the numerator is below 2^41 */
                uint32_t wa = (ws[i2] >> 1) + ((ws[i2] & 1) && !(ws[i2 + 1] & 1));
                uint32_t den = (ws[i2 + 1] >> 1) * (xe2[i] - xe[i]) + wa * (xe[i] - xe1[i]);
                uint64_t num = (uint64_t)((ws[i2] >> 1) * (xe[i] - xe1[i])) << 9;
                if (!(num >> 32)) factor = udiv_var((uint32_t)num, den);
                else if (den == 0) factor = 0;
                else {
                    /* the quotient is at most 512 when den >= the numerator's ws/2 * (xe - xe1) part, else
                     * long division (exact, no 64-bit divide) */
                    uint64_t q = 0, d = den, n = num;
                    int sh = 0;
                    while ((d << 1) <= n && !(d >> 62)) { d <<= 1; sh++; }
                    for (; sh >= 0; sh--, d >>= 1) { q <<= 1; if (n >= d) { n -= d; q |= 1; } }
                    factor = (uint32_t)q;
                }
            }
            sp.we[i] = ifac(factor, 9, ws[i2], ws[i2 + 1]);
            if (!flat) {
                sp.re[i] = ifac(factor, 9, ((a->color >> 0) & 0x3F) << 3, ((b->color >> 0) & 0x3F) << 3);
                sp.ge[i] = ifac(factor, 9, ((a->color >> 6) & 0x3F) << 3, ((b->color >> 6) & 0x3F) << 3);
                sp.be[i] = ifac(factor, 9, ((a->color >> 12) & 0x3F) << 3, ((b->color >> 12) & 0x3F) << 3);
            }
            if (needST) {
                sp.se[i] = ifac(factor, 9, (int32_t)a->s + 0xFFFF, (int32_t)b->s + 0xFFFF) - 0xFFFF;
                sp.te[i] = ifac(factor, 9, (int32_t)a->t + 0xFFFF, (int32_t)b->t + 0xFFFF) - 0xFFFF;
            }
        }
    }

    if (polygon->mode == 3 && polygon->id == 0) {
        if (!c->stencilClear[line]) {
            memset(&c->stencil[line * 256], 0, 256);
            c->stencilClear[line] = 1;
        }
    }
    else {
        c->stencilClear[line] = 0;
    }

    uint32_t x1e = x1, x4e = ++x4;
    if (polygon->alpha != 0 && !(c->disp3DCnt & (BIT(4) | BIT(5)))) {
        if (hideLeft) x1e = x2 + 1;
        if (hideRight) x4e = x3;
        if (!(hideLeft && hideRight) && x4e <= x1e) x4e = x1e + 1;
    }

    sp.x1 = x1; sp.x2 = x2; sp.x3 = x3; sp.x4 = x4;
    sp.x1a = x1a; sp.x2a = x2a; sp.x3a = x3a; sp.x4a = x4a;
    sp.x1e = x1e; sp.x4e = x4e;
    sp.horizontal = (line == c->polyTop[idx] || line == c->polyBot[idx] - 1);

    if (x1 >= x4 || x1 >= 256) return; /* no pixel: the loop would not run */
    r3d_span_dispatch(c, polygon, &sp, line);
}

/* tests/suites/r3d: the incremental walk against the direct formula */
int r3d_test_dda(uint32_t v1, uint32_t v2, uint32_t D, uint32_t k0, uint32_t *out) {
    if (D == 0 || k0 >= D || !dda_ok(v1, v2, D)) return -1;
    dda d;
    dda_init(&d, v1, v2, k0, D, rcp_of(D));
    for (uint32_t k = k0; k < D; k++) { out[k - k0] = d.v; dda_step(&d); }
    return (int)(D - k0);
}

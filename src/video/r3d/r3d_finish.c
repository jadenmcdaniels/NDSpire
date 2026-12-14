/* r3d: the finish pass of a 3D line, Gpu3DRenderer::finishScanline (gpu_3d_renderer.cpp:284-379), exact:
 * edge marking, fog (both layers when anti-aliasing is on) and the anti-aliasing blend. The divisions become shifts:
 * fogStep is 0x400 >> shift (a power of two or 0), the density blend divides by 128 and every operand is >= 0 there;
 * the signed offset / fogStep and offset % fogStep keep C's truncation toward zero. */
#include "r3d.h"

#define BIT(i) (1U << (i))
#define R3D_INLINE static inline __attribute__((always_inline))

R3D_INLINE uint32_t ich63(uint32_t v1, uint32_t v2, uint32_t a) {
    if (a == 0) return v1;
    if (a >= 63) return v2;
    if (v1 <= v2) return v1 + (((v2 - v1) * a * 0x8209u) >> 21);
    return v2 + (((v1 - v2) * (63 - a) * 0x8209u) >> 21);
}

static void r3d_edge_mark(r3d_ctx *c, int line) {
    uint32_t *at = c->attr[0] + line * 256;
    int32_t *dp = c->depth[0] + line * 256;
    uint32_t *fb = c->fb[0] + line * 256;
    uint32_t cid = (c->clearColor >> 24) & 0x3F;
    int32_t cdepth = (c->clearDepth == 0x7FFF) ? 0xFFFFFF : (int32_t)(c->clearDepth << 9);
    for (int x = 0; x < 256; x++) {
        /* four pixels at a time while none of them has the edge bit */
        if (!(x & 3) && !((at[x] | at[x + 1] | at[x + 2] | at[x + 3]) & BIT(14))) { x += 3; continue; }
        uint32_t a = at[x];
        if (!(a & BIT(14))) continue;
        uint32_t idv = a & 0x3F;
        int32_t d = dp[x];
        uint32_t id[4];
        int32_t dd[4];
        id[0] = (x > 0) ? (at[x - 1] & 0x3F) : cid;           dd[0] = (x > 0) ? dp[x - 1] : cdepth;
        id[1] = (x < 255) ? (at[x + 1] & 0x3F) : cid;         dd[1] = (x < 255) ? dp[x + 1] : cdepth;
        id[2] = (line > 0) ? (at[x - 256] & 0x3F) : cid;      dd[2] = (line > 0) ? dp[x - 256] : cdepth;
        id[3] = (line < 191) ? (at[x + 256] & 0x3F) : cid;    dd[3] = (line < 191) ? dp[x + 256] : cdepth;
        for (int j = 0; j < 4; j++) {
            if (idv != id[j] && d < dd[j]) {
                fb[x] = BIT(26) | r3d_rgba5_to_rgba6((0x1F << 15) | c->edgeColor[idv >> 3]);
                at[x] = (a & ~(0x3Fu << 15)) | (0x20u << 15);
                break;
            }
        }
    }
}

static void r3d_fog_layer(r3d_ctx *c, int line, int layer, uint32_t fog, int fogShift) {
    uint32_t *at = c->attr[layer] + line * 256;
    int32_t *dp = c->depth[layer] + line * 256;
    uint32_t *fb = c->fb[layer] + line * 256;
    const uint8_t *tbl = c->fogTable;
    const int32_t fogOffset = (int32_t)c->fogOffset;
    const int fogStep = 0x400 >> fogShift;
    const uint32_t onlyAlpha = c->disp3DCnt & BIT(6);
    const uint32_t fa = (fog >> 18) & 0x3F, fr = fog & 0x3F, fg = (fog >> 6) & 0x3F, fbl = (fog >> 12) & 0x3F;
    /* density depends on the depth only and the result on (colour, density): neighbours often repeat both (the
     * rear plane: one depth, one colour), so the last ones are kept */
    int32_t lastDepth = 0;
    uint32_t density = 0, lastIn = 0xFFFFFFFFu, lastOut = 0, lastDen = 0xFFFFFFFFu;
    int haveDepth = 0;
    for (int x = 0; x < 256; x++) {
        /* four pixels at a time while none of them has the fog bit */
        if (!(x & 3) && !((at[x] | at[x + 1] | at[x + 2] | at[x + 3]) & BIT(13))) { x += 3; continue; }
        if (!(at[x] & BIT(13))) continue;
        int32_t dv = dp[x];
        if (!haveDepth || dv != lastDepth) {
            haveDepth = 1; lastDepth = dv;
            int32_t offset = ((dv >= 0) ? (dv >> 9) : -((-dv) >> 9)) - fogOffset; /* depth / 0x200 */
            int n;
            if (fogStep > 0) {
                /* offset / fogStep - 1 and offset % fogStep with truncation toward zero */
                int32_t q = (offset >= 0) ? (offset >> (10 - fogShift)) : -((-offset) >> (10 - fogShift));
                n = q - 1;
                if (n >= 31) density = tbl[31];
                else if (n < 0) density = tbl[0];
                else {
                    int32_t m = offset - q * fogStep;
                    density = (m >= 0) ? (((uint32_t)tbl[n + 1] * m + (uint32_t)tbl[n] * (fogStep - m)) >> (10 - fogShift)) : tbl[0];
                    density &= 0xFF;
                }
            }
            else {
                n = (offset > 0) ? 31 : 0;
                density = (n >= 31) ? tbl[31] : tbl[0];
            }
            if (density == 127) density++;
        }
        uint32_t p = fb[x];
        if (p == lastIn && density == lastDen) { fb[x] = lastOut; continue; }
        lastIn = p; lastDen = density;
        uint32_t a = ((fa * density + ((p >> 18) & 0x3F) * (128 - density)) >> 7) & 0xFF;
        uint32_t out;
        if (onlyAlpha) {
            out = (p & ~(0x3Fu << 18)) | (a << 18);
        }
        else {
            uint32_t r = ((fr * density + ((p >> 0) & 0x3F) * (128 - density)) >> 7) & 0xFF;
            uint32_t g = ((fg * density + ((p >> 6) & 0x3F) * (128 - density)) >> 7) & 0xFF;
            uint32_t b = ((fbl * density + ((p >> 12) & 0x3F) * (128 - density)) >> 7) & 0xFF;
            out = BIT(26) | (a << 18) | (b << 12) | (g << 6) | r;
        }
        lastOut = out;
        fb[x] = out;
    }
}

static void r3d_antialias(r3d_ctx *c, int line) {
    uint32_t *at = c->attr[0] + line * 256;
    uint32_t *f0 = c->fb[0] + line * 256, *f1 = c->fb[1] + line * 256;
    for (int x = 0; x < 256; x++) {
        /* four pixels at a time while all of them have edge alpha 63 */
        if (!(x & 3) && (at[x] & at[x + 1] & at[x + 2] & at[x + 3] & 0x1F8000) == 0x1F8000) { x += 3; continue; }
        uint32_t ea = (at[x] >> 15) & 0x3F;
        if (ea >= 0x3F) continue;
        uint32_t b = f1[x], f = f0[x];
        if ((b >> 18) & 0x3F) {
            uint32_t r = ich63((b >> 0) & 0x3F, (f >> 0) & 0x3F, ea);
            uint32_t g = ich63((b >> 6) & 0x3F, (f >> 6) & 0x3F, ea);
            uint32_t bl = ich63((b >> 12) & 0x3F, (f >> 12) & 0x3F, ea);
            uint32_t a1 = (b >> 18) & 0x3F, a2 = (f >> 18) & 0x3F;
            f0[x] = BIT(26) | ((a1 > a2 ? a1 : a2) << 18) | (bl << 12) | (g << 6) | r;
        }
        else {
            f0[x] = (f & ~0xFC0000u) | ((at[x] & 0x1F8000) << 3);
        }
    }
}

void r3d_finish_line(r3d_ctx *c, int line) {
    uint32_t d3 = c->disp3DCnt;
    if (d3 & BIT(5)) r3d_edge_mark(c, line);
    if (d3 & BIT(7)) {
        uint32_t fc = c->fogColor;
        uint32_t fog = r3d_rgba5_to_rgba6(((fc & 0x001F0000) >> 1) | (fc & 0x00007FFF));
        int fogShift = (d3 & 0x0F00) >> 8;
        int layers = (d3 & BIT(4)) ? 2 : 1;
        for (int layer = 0; layer < layers; layer++) r3d_fog_layer(c, line, layer, fog, fogShift);
    }
    if (d3 & BIT(4)) r3d_antialias(c, line);
}

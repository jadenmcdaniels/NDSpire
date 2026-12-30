/* r3d: the span rasteriser (src/video/r3d) against NooDS's own (Gpu3DRenderer::drawPolygon / finishScanline), on
 * polygon lists made here (no ROM): directed scenes for every texture format x wrap mode x blend mode x alpha
 * class, W and Z buffering, depth-equal, wireframe, shadows and the stencil, edge marking, fog, anti-aliasing,
 * tiny / clipped / degenerate / crossed polygons and the rear plane, then seeded random polygon soups. Every frame
 * is drawn by both through Gpu3DRenderer::drawScanline (lines 0..191, finish pass included) and compared after each
 * line: colour, depth, attributes of both layers and the stencil. Plus the exact helpers: the blend's /63, the
 * per-pixel divide and the incremental span walk against the direct formulas. TESTING.md "r3d". */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "check.h"
#include "r3d.h"
#include "fe_api.h"

/* the NooDS objects come with the fe_api wrapper, which calls this; nothing here runs a frame */
#ifndef R3D_TEST_NO_MAIN
int fe_vblank(const nds_frame_t *f) { (void)f; return 0; }
#endif

static uint32_t rng = 0x12345678;
static uint32_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }
static int rr(int lo, int hi) { return lo + (int)(rnd() % (uint32_t)(hi - lo + 1)); }

#define TEX_SLOT 0x20000
#define PAL_SLOT 0x4000
static uint8_t *tex[4], *pal[6];
static uint8_t *texNull[4], *palNull[6]; /* some slots unmapped */
static r3d_poly polys[2048];
static r3d_vertex verts[6144];
static int npoly, nvert;
static void *env;
static uint64_t framesRun, polysRun;

/* integer directions for convex polygons (cos, sin) * 1024, 16 steps */
static const int dirs[16][2] = {
    {1024, 0}, {946, 392}, {724, 724}, {392, 946}, {0, 1024}, {-392, 946}, {-724, 724}, {-946, 392},
    {-1024, 0}, {-946, -392}, {-724, -724}, {-392, -946}, {0, -1024}, {392, -946}, {724, -724}, {946, -392}
};

typedef struct {
    uint16_t d3, clearD, fogO;
    uint32_t clear, fogC;
    uint16_t edge[8], toon[32];
    uint8_t fogT[32];
} regs_t;
static regs_t R;

static void regs_default(void) {
    memset(&R, 0, sizeof(R));
    R.d3 = 0x0001;
    R.clear = 0x001F0000 | (rnd() & 0x7FFF);
    R.clearD = 0x7FFF;
    for (int i = 0; i < 8; i++) R.edge[i] = rnd() & 0x7FFF;
    for (int i = 0; i < 32; i++) R.toon[i] = rnd() & 0x7FFF;
    uint8_t v = 0;
    for (int i = 0; i < 32; i++) { v += rnd() % 5; R.fogT[i] = v & 0x7F; }
}

static void fill_vram(void) {
    for (int i = 0; i < 4; i++) {
        for (int j = 0; j < TEX_SLOT; j++) tex[i][j] = rnd();
        for (int j = TEX_SLOT; j < TEX_SLOT * 2; j++) (void)rnd(); /* preserve rng stream for r3df golden hash */
    }
    for (int i = 0; i < 6; i++) {
        for (int j = 0; j < PAL_SLOT; j++) pal[i][j] = rnd();
        for (int j = PAL_SLOT; j < PAL_SLOT * 5; j++) (void)rnd(); /* preserve rng stream for r3df golden hash */
    }
}

static r3d_poly *poly_new(void) {
    r3d_poly *p = &polys[npoly++];
    memset(p, 0, sizeof(*p));
    p->alpha = 0x3F;
    p->vertices = nvert;
    p->wBuffer = 1;
    return p;
}
static r3d_vertex *vert_new(r3d_poly *p, int x, int y, int z, int w, int s, int t, uint32_t color) {
    r3d_vertex *v = &verts[nvert++];
    v->x = x; v->y = y; v->z = z; v->w = w; v->s = (int16_t)s; v->t = (int16_t)t; v->color = color;
    p->size++;
    return v;
}
static uint32_t rcolor(void) { return rnd() & 0x3FFFF; }

/* wShift as Gpu3D derives it: the polygon's W values brought to 16 bits */
static void set_wshift(r3d_poly *p) {
    uint32_t mx = 0;
    for (int i = 0; i < p->size; i++) { uint32_t w = (uint32_t)verts[p->vertices + i].w; if (w > mx) mx = w; }
    int sh = 0;
    while ((mx >> sh) > 0xFFFF) sh += 4;
    if (sh == 0) while (sh > -12 && mx && (mx << -(sh - 4)) <= 0xFFFF) sh -= 4;
    p->wShift = sh;
}

/* A quad TL TR BR BL (clockwise on screen) with per-vertex depth, W, texture coordinates and colour */
static r3d_poly *quad(int x0, int y0, int x1, int y1, const int *z, const int *w, const int *s, const int *t, int gour) {
    r3d_poly *p = poly_new();
    uint32_t c = rcolor();
    vert_new(p, x0, y0, z[0], w[0], s[0], t[0], gour ? rcolor() : c);
    vert_new(p, x1, y0, z[1], w[1], s[1], t[1], gour ? rcolor() : c);
    vert_new(p, x1, y1, z[2], w[2], s[2], t[2], gour ? rcolor() : c);
    vert_new(p, x0, y1, z[3], w[3], s[3], t[3], gour ? rcolor() : c);
    p->clockwise = 1;
    set_wshift(p);
    return p;
}

/* A random convex polygon of n vertices (3 to 16: a quad that crosses itself has up to 16 after the clipping, issue #93)
 * around (cx, cy), radius r */
static r3d_poly *convex(int cx, int cy, int r, int n) {
    r3d_poly *p = poly_new();
    int used[16] = {0}, k = 0, ang[16];
    while (k < n) { int a = rr(0, 15); if (!used[a]) { used[a] = 1; k++; } }
    k = 0;
    for (int a = 0; a < 16; a++) if (used[a]) ang[k++] = a;
    int gour = rnd() & 1;
    uint32_t c = rcolor();
    int zb = rr(0, 0xFFFFFF), wb = rr(1, 0xFFFFF);
    for (int i = 0; i < n; i++) {
        int rad = r * rr(768, 1024) / 1024;
        int x = cx + dirs[ang[i]][0] * rad / 1024, y = cy + dirs[ang[i]][1] * rad / 1024;
        int z = zb + rr(-0x40000, 0x40000); if (z < 0) z = 0; if (z > 0xFFFFFF) z = 0xFFFFFF;
        int w = wb + rr(-wb / 2, wb / 2); if (w < 1) w = 1;
        vert_new(p, x, y, z, w, rr(-4096, 4096), rr(-4096, 4096), gour ? rcolor() : c);
    }
    p->clockwise = (rnd() % 10) != 0; /* angles grow clockwise on screen; sometimes the flag is wrong */
    set_wshift(p);
    return p;
}

static void rand_attrs(r3d_poly *p) {
    static const uint16_t sizes[] = { 8, 16, 32, 64, 128, 256, 512, 1024 };
    p->textureFmt = rr(0, 7);
    p->sizeS = sizes[rr(0, 5)];
    p->sizeT = sizes[rr(0, 5)];
    p->textureAddr = (rnd() & 0x7FFF) << 3;
    if (p->textureAddr + p->sizeS * p->sizeT * 2 > 0x80000) p->textureAddr = 0;
    p->paletteAddr = (rnd() & 0x1FFF) << ((p->textureFmt == 2) ? 3 : 4);
    p->paletteAddr %= 0x14000;
    p->repeatS = rnd() & 1; p->repeatT = rnd() & 1; p->flipS = rnd() & 1; p->flipT = rnd() & 1;
    p->transparent0 = rnd() & 1;
    p->mode = rr(0, 3);
    int ac = rr(0, 9);
    p->alpha = ac < 5 ? 0x3F : ac < 7 ? rr(1, 62) : ac < 8 ? 0 : rr(0, 63);
    p->id = (rnd() & 3) ? rr(0, 63) : 0;
    p->transNewDepth = rnd() & 1;
    p->depthTestEqual = (rnd() % 6) == 0;
    p->fog = rnd() & 1;
    p->wBuffer = rnd() & 1;
    p->crossed = (p->size == 4) && (rnd() % 8) == 0;
}

/* Run the scene for two frames (the back layer carries over between frames) and compare */
/* tests/suites/r3df includes this file with R3D_TEST_RUN_HOOK (its own comparison) and R3D_TEST_NO_MAIN */
#ifdef R3D_TEST_RUN_HOOK
#define run R3D_TEST_RUN_HOOK
#endif
static void run_exact(const char *name) {
    char msg[256];
    r3d_test_scene(env, polys, npoly, verts, tex, pal);
    r3d_test_regs(env, R.d3, R.edge, R.clear, R.clearD, R.fogC, R.fogO, R.fogT, R.toon);
    r3d_test_reset(env);
    for (int f = 0; f < 2; f++) {
        int d = r3d_test_frame(env, msg, sizeof msg);
        if (d) {
            printf("  r3d %s frame %d: %d differences, first %s\n", name, f, d, msg);
            if (f == 0) {
                /* the first polygon count that differs (frame 0 only depends on the polygons drawn) */
                for (int n = 1; n <= npoly; n++) {
                    r3d_test_scene(env, polys, n, verts, tex, pal);
                    r3d_test_reset(env);
                    if (r3d_test_frame(env, msg, sizeof msg)) {
                        r3d_poly *p = &polys[n - 1];
                        printf("    polygon %d: fmt %d mode %d alpha %d id %d wbuf %d wshift %d eq %d fog %d tnd %d tex 0x%X pal 0x%X "
                            "%dx%d rep %d%d flip %d%d t0 %d cw %d crossed %d DISP3DCNT 0x%04X\n", n - 1, p->textureFmt, p->mode, p->alpha,
                            p->id, p->wBuffer, p->wShift, p->depthTestEqual, p->fog, p->transNewDepth, p->textureAddr,
                            p->paletteAddr, p->sizeS, p->sizeT, p->repeatS, p->repeatT, p->flipS, p->flipT, p->transparent0,
                            p->clockwise, p->crossed, R.d3);
                        for (int v = 0; v < p->size; v++) {
                            r3d_vertex *q = &verts[p->vertices + v];
                            printf("      v%d x %d y %d z 0x%X w 0x%X s %d t %d c 0x%05X\n", v, q->x, q->y, q->z, q->w, q->s, q->t, q->color);
                        }
                        /* alone */
                        r3d_test_scene(env, p, 1, verts, tex, pal);
                        r3d_test_reset(env);
                        int d1 = r3d_test_frame(env, msg, sizeof msg);
                        printf("    alone: %d differences %s\n", d1, d1 ? msg : "");
                        break;
                    }
                }
                r3d_test_scene(env, polys, npoly, verts, tex, pal);
            }
        }
        CHECK(d == 0);
        framesRun++;
    }
    polysRun += npoly;
    npoly = nvert = 0;
}

#ifndef R3D_TEST_RUN_HOOK
#define run run_exact
#endif
static void persp(int *w, int a, int b) { w[0] = a; w[1] = b; w[2] = b; w[3] = a; }

/* every texture format x S/T clamp/repeat/flip x blend mode (modulate, decal, toon, highlight) x alpha class
 * (opaque, translucent, wireframe), W-buffered perspective and Z-buffered */
static void scenes_textures(void) {
    static const int Z[4] = { 0x100000, 0x200000, 0x300000, 0x180000 };
    for (int fmt = 1; fmt <= 7; fmt++)
    for (int sm = 0; sm < 3; sm++)
    for (int tm = 0; tm < 3; tm++)
    for (int bm = 0; bm < 4; bm++)
    for (int ac = 0; ac < 3; ac++) {
        regs_default();
        R.d3 = 0x0001 | (bm == 3 ? 0x0002 : 0) | ((fmt + sm) & 1 ? 0x0008 : 0) | ((tm + ac) % 3 == 0 ? 0x0010 : 0);
        int W[4], S[4], T[4];
        /* background */
        persp(W, 0x4000, 0x4000);
        int s0[4] = { 0, 0, 0, 0 };
        r3d_poly *bg = quad(rr(0, 20), rr(0, 20), rr(200, 255), rr(150, 191), Z, W, s0, s0, 1);
        bg->id = 5;
        /* the textured quad, perspective (W changes across it) and its texture coordinates past both ends */
        uint16_t size = (uint16_t)(8 << rr(0, 4));
        int sz = size * 16;
        S[0] = -sz * 3 / 2; S[1] = sz * 5 / 2; S[2] = sz * 5 / 2; S[3] = -sz * 3 / 2;
        T[0] = -sz; T[1] = -sz; T[2] = sz * 2; T[3] = sz * 2;
        persp(W, rr(0x800, 0x8000), rr(0x800, 0xF000));
        int z2[4] = { 0x80000, 0x90000, 0xA0000, 0x88000 };
        for (int pass = 0; pass < 2; pass++) {
            r3d_poly *p = quad(rr(10, 60), rr(10, 60), rr(120, 250), rr(100, 190), z2, W, S, T, pass);
            p->textureFmt = fmt;
            p->sizeS = size; p->sizeT = (uint16_t)(8 << rr(0, 4));
            p->textureAddr = (uint32_t)rr(0, 0x3F) << 12;
            if (fmt == 5) p->textureAddr = (rnd() & 1) ? 0x1000 : 0x41000;
            p->paletteAddr = (uint32_t)rr(0, 0x7F) << 4;
            p->repeatS = sm > 0; p->flipS = sm == 2;
            p->repeatT = tm > 0; p->flipT = tm == 2;
            p->transparent0 = (bm + pass) & 1;
            p->mode = bm == 3 ? 2 : bm;
            p->alpha = ac == 0 ? 0x3F : ac == 1 ? 20 : 0;
            p->id = 9 + pass;
            p->wBuffer = pass == 0;
            p->fog = pass;
        }
        run("textures");
    }
}

/* shadow masks (mode 3, id 0) and shadows (mode 3, id != 0) over opaque geometry, with and without AA */
static void scenes_shadows(void) {
    for (int n = 0; n < 60; n++) {
        regs_default();
        R.d3 = 0x0001 | ((n & 1) ? 0x0010 : 0) | ((n & 2) ? 0x0008 : 0) | ((n & 4) ? 0x0020 : 0);
        for (int k = 0; k < 4; k++) { r3d_poly *p = convex(rr(40, 210), rr(30, 160), rr(20, 90), rr(3, 6)); p->id = rr(1, 63); p->wBuffer = n & 8 ? 0 : 1; }
        for (int g = 0; g < 2; g++) {
            int cx = rr(40, 210), cy = rr(30, 160), r = rr(20, 70);
            int masks = rr(1, 3);
            for (int k = 0; k < masks; k++) {
                r3d_poly *p = convex(cx + rr(-10, 10), cy + rr(-10, 10), r, rr(3, 8));
                p->mode = 3; p->id = 0; p->alpha = rr(1, 31); p->wBuffer = n & 8 ? 0 : 1;
            }
            r3d_poly *p = convex(cx, cy, r + 10, rr(3, 8));
            p->mode = 3; p->id = rr(0, 63) | 1; p->alpha = (n & 16) ? 0x3F : rr(1, 62); p->wBuffer = n & 8 ? 0 : 1;
            if (n & 32) { p->textureFmt = rr(1, 7); p->sizeS = 32; p->sizeT = 32; p->textureAddr = 0x2000; }
        }
        run("shadows");
    }
}

/* edge marking with all 8 edge colours (IDs from each group), with AA on and off */
static void scenes_edges(void) {
    for (int n = 0; n < 64; n++) {
        regs_default();
        R.d3 = 0x0021 | ((n & 1) ? 0x0010 : 0) | ((n & 2) ? 0x0080 : 0);
        R.clear = (R.clear & 0x7FFF) | ((uint32_t)rr(0, 31) << 16) | ((uint32_t)rr(0, 63) << 24) | ((n & 4) ? 0x8000 : 0);
        R.clearD = (n & 8) ? 0x7FFF : rr(0, 0x7FFE);
        for (int k = 0; k < 10; k++) {
            r3d_poly *p = convex(rr(-20, 275), rr(-20, 211), rr(8, 80), rr(3, 10));
            p->id = (uint8_t)((k % 8) * 8 + rr(0, 7));
            p->wBuffer = rnd() & 1;
            p->alpha = (k == 9) ? rr(1, 62) : 0x3F;
            p->fog = rnd() & 1;
        }
        run("edges");
    }
}

/* fog: every shift, both fog-alpha modes, random offsets and tables, Z and W depths, clear fog bit */
static void scenes_fog(void) {
    for (int sh = 0; sh < 16; sh++)
    for (int am = 0; am < 2; am++)
    for (int v = 0; v < 3; v++) {
        regs_default();
        R.d3 = 0x0081 | (sh << 8) | (am ? 0x0040 : 0) | (v == 2 ? 0x0010 : 0) | (v == 1 ? 0x0008 : 0);
        R.fogC = rnd() & 0x001F7FFF;
        R.fogO = rnd() & 0x7FFF;
        if (v == 0) R.fogT[31] = 127;
        R.clear = (rnd() & 0x3F1FFFFF) | ((v & 1) ? 0x8000 : 0);
        R.clearD = rnd() & 0x7FFF;
        for (int k = 0; k < 8; k++) {
            r3d_poly *p = convex(rr(20, 235), rr(20, 170), rr(10, 70), rr(3, 8));
            p->fog = (k & 3) != 0; p->wBuffer = k & 1;
            p->alpha = (k == 7) ? 15 : 0x3F; p->id = k;
        }
        run("fog");
    }
}

/* depth-equal, W vs Z, tiny / clipped / degenerate / crossed polygons, the rear plane */
static void scenes_misc(void) {
    for (int n = 0; n < 200; n++) {
        regs_default();
        R.d3 = (uint16_t)((rnd() & 0x00FF) | 0x0001);
        R.clear = rnd() & 0x3F1FFFFF;
        R.clearD = (n & 1) ? 0x7FFF : (rnd() & 0x7FFF);
        int kind = n % 10;
        for (int k = 0; k < 12; k++) {
            r3d_poly *p;
            int x = rr(-30, 285), y = rr(-30, 221);
            switch (kind) {
            case 0: { /* one pixel wide / high */
                int Z[4] = { 0x1000, 0x1000, 0x1000, 0x1000 }, W[4] = { 0x1000, 0x1000, 0x1000, 0x1000 }, S[4] = { 0, 64, 64, 0 };
                p = (k & 1) ? quad(x, y, x + 1, y + rr(1, 40), Z, W, S, S, 0) : quad(x, y, x + rr(1, 40), y + 1, Z, W, S, S, 1);
                break;
            }
            case 1: /* degenerate: a horizontal or vertical line */
                p = poly_new();
                for (int i = 0; i < 3; i++) vert_new(p, (k & 1) ? x : x + i * rr(0, 30), (k & 1) ? y + i * rr(0, 30) : y, 0x1000, 0x1000, 0, 0, rcolor());
                set_wshift(p);
                break;
            case 2: /* clipped by the screen edges */
                p = convex(rr(-60, 315), rr(-60, 251), rr(30, 120), rr(3, 10));
                break;
            case 3: /* depth equal: the same polygon twice, then slightly moved in depth */
                p = convex(rr(30, 220), rr(30, 160), rr(10, 60), rr(3, 6));
                rand_attrs(p);
                p->depthTestEqual = 0;
                {
                    r3d_poly *q = poly_new();
                    *q = *p; q->vertices = nvert;
                    for (int i = 0; i < p->size; i++) { verts[nvert] = verts[p->vertices + i]; verts[nvert].z += rr(-0x300, 0x300); verts[nvert].w += rr(-0x200, 0x200); if (verts[nvert].w < 1) verts[nvert].w = 1; nvert++; }
                    q->depthTestEqual = 1; q->mode = rr(0, 2); q->alpha = (rnd() & 1) ? 0x3F : 25; q->id = rr(0, 63);
                    p = q;
                }
                break;
            case 4: /* equal W (linear fallback), W with low bits, odd wShifts */
                p = convex(rr(30, 220), rr(30, 160), rr(10, 80), rr(3, 8));
                for (int i = 0; i < p->size; i++) verts[p->vertices + i].w = (k & 1) ? 0x1000 : 0x1000 + (k & 2) * 0x41;
                set_wshift(p);
                if (k == 5) p->wShift = -4;
                break;
            case 5: /* wireframe */
                p = convex(rr(30, 220), rr(30, 160), rr(10, 80), rr(3, 8));
                rand_attrs(p); p->alpha = 0;
                break;
            default:
                p = convex(rr(0, 255), rr(0, 191), rr(3, 100), rr(3, 10));
                break;
            }
            if (kind != 3 && kind != 5) rand_attrs(p);
        }
        run("misc");
    }
}

/* random polygon soups: every attribute random, 48 polygons a scene */
static void scenes_soup(int scenes) {
    for (int n = 0; n < scenes; n++) {
        regs_default();
        R.d3 = (uint16_t)(rnd() & 0x0FFF);
        R.clear = rnd() & 0x3F1FFFFF;
        R.clearD = (rnd() & 1) ? 0x7FFF : (rnd() & 0x7FFF);
        R.fogC = rnd() & 0x001F7FFF; R.fogO = rnd() & 0x7FFF;
        for (int k = 0; k < 48; k++) {
            r3d_poly *p = convex(rr(-20, 275), rr(-20, 211), rr(2, 110), rr(3, 10));
            rand_attrs(p);
        }
        run("soup");
    }
}

/* 32 directions (cos, sin) * 1024 for convex polygons with > 16 corners (exercises >4-bit vertex keys in small_run / walk_line) */
static const int dirs32[32][2] = {
    {1024, 0}, {1004, 200}, {946, 392}, {851, 569}, {724, 724}, {569, 851}, {392, 946}, {200, 1004},
    {0, 1024}, {-200, 1004}, {-392, 946}, {-569, 851}, {-724, 724}, {-851, 569}, {-946, 392}, {-1004, 200},
    {-1024, 0}, {-1004, -200}, {-946, -392}, {-851, -569}, {-724, -724}, {-569, -851}, {-392, -946}, {-200, -1004},
    {0, -1024}, {200, -1004}, {392, -946}, {569, -851}, {724, -724}, {851, -569}, {946, -392}, {1004, -200}
};

static r3d_poly *convex_many(int cx, int cy, int rx, int ry, int n) {
    r3d_poly *p = poly_new();
    int used[32] = {0}, k = 0, ang[32];
    while (k < n) { int a = rr(0, 31); if (!used[a]) { used[a] = 1; k++; } }
    k = 0;
    for (int a = 0; a < 32; a++) if (used[a]) ang[k++] = a;
    int gour = rnd() & 1;
    uint32_t c = rcolor();
    int zb = rr(0, 0xFFFFFF), wb = rr(1, 0xFFFFF);
    for (int i = 0; i < n; i++) {
        int x = cx + dirs32[ang[i]][0] * rx / 1024, y = cy + dirs32[ang[i]][1] * ry / 1024;
        int z = zb + rr(-0x40000, 0x40000); if (z < 0) z = 0; if (z > 0xFFFFFF) z = 0xFFFFFF;
        int w = wb + rr(-wb / 2, wb / 2); if (w < 1) w = 1;
        vert_new(p, x, y, z, w, rr(-4096, 4096), rr(-4096, 4096), gour ? rcolor() : c);
    }
    p->clockwise = (rnd() % 10) != 0;
    set_wshift(p);
    return p;
}

/* Polygons of 11 to 16 corners (issue #93), every attribute, on the screen and across its edges */
static void scenes_corners(int scenes) {
    for (int n = 0; n < scenes; n++) {
        regs_default();
        R.d3 |= (rnd() & 0x003E) | ((rnd() & 3) == 0 ? 0x0080 : 0);
        int np = rr(1, 24);
        for (int i = 0; i < np; i++) {
            r3d_poly *p = convex(rr(-20, 275), rr(-20, 211), rr(4, 120), rr(11, 16));
            rand_attrs(p);
        }
        run("corners");
    }
}

/* Polygons of 20 and 32 corners (issue #93): tall (r3df_walk_line / band / w3) and short Z-buffered (small_run, <= 8 lines) */
static void scenes_many_corners(void) {
    static const int counts[2] = { 20, 32 };
    for (int ci = 0; ci < 2; ci++) {
        int nc = counts[ci];
        for (int n = 0; n < 12; n++) {
            regs_default();
            R.d3 |= (rnd() & 0x003E);
            for (int i = 0; i < 6; i++) {
                int short_band = (i & 1); /* short Z-buffered polygons hit small_run directly */
                int rx = rr(20, 90), ry = short_band ? rr(2, 4) : rr(20, 80);
                r3d_poly *p = convex_many(rr(30, 220), rr(20, 170), rx, ry, nc);
                rand_attrs(p);
                if (short_band) {
                    p->wBuffer = 0;
                    p->alpha = 0x3F;
                    /* Mix equal-W (exercises r3df_small_lines_arm on ARM) and varying-W (exercises C small_run on ARM & PC) */
                    if (i == 1) {
                        for (int v = 0; v < p->size; v++) verts[p->vertices + v].w = 0x4000;
                        p->wShift = 0;
                    }
                }
            }
            run("many_corners");
        }
    }
}

/* Addresses behind the last slot and crossing intra-slot boundaries (issue #97): a palette base of 0x18000 and more,
 * a compressed texture whose own palette offset goes past slot 5 or sits at 0x17FFC, a compressed texture whose slot-1
 * index table crosses slot 1, a palette crossing slot 5 (0x17FF0), and a texture that starts in slot 3 and runs past it.
 * The DS has nothing past the last slot: the reads give 0, in all renderers. The slot tables stand in blocks of their
 * own length, and each slot buffer is exact-sized (TEX_SLOT / PAL_SLOT), for the sanitizers. */
static void scenes_slots(void) {
    uint8_t **t4 = malloc(4 * sizeof *t4), **p6 = malloc(6 * sizeof *p6);
    memcpy(t4, tex, 4 * sizeof *t4); memcpy(p6, pal, 6 * sizeof *p6);
    r3d_ctx c;
    memset(&c, 0, sizeof c);
    c.tex3D = t4; c.pal3D = p6;
    for (uint32_t s = 0; s < 32; s++) {
        CHECK(R3D_SLOT(c.tex3D, s, 4) == (s < 4 ? tex[s] : NULL));
        CHECK(R3D_SLOT(c.pal3D, s, 6) == (s < 6 ? pal[s] : NULL));
    }
    free(t4); free(p6);
    for (int fmt = 1; fmt <= 7; fmt++)
        for (int k = 0; k < 5; k++) {
            regs_default();
            for (int i = 0; i < 12; i++) {
                r3d_poly *p = convex(rr(30, 220), rr(30, 160), rr(20, 90), rr(3, 6));
                rand_attrs(p);
                p->alpha = 0x3F; p->mode = 0; p->textureFmt = fmt;
                p->sizeS = 256; p->sizeT = 256; p->repeatS = p->repeatT = 1;
                if (k == 0) p->paletteAddr = 0x18000 + (uint32_t) rr(0, 0x7FF) * 16;       /* slots 6 and 7 */
                if (k == 1) p->paletteAddr = 0x14000 + (uint32_t) rr(0, 0x3FF) * 16;       /* slot 5, and a tile's own offset */
                if (k == 2) { p->textureAddr = 0x7F000 + (uint32_t) rr(0, 0x1F) * 8; p->paletteAddr = 0; }
                if (k == 3) { p->paletteAddr = 0x17FF0; p->textureAddr = (uint32_t) rr(0, 0x3F) * 0x1000; } /* palette crossing end of slot 5 */
                if (k == 4) { p->textureAddr = 0x5F000; p->paletteAddr = 0x17FF0; }        /* fmt 5 index table crossing slot 1 + palette at slot 5 end */
            }
            run("slots");
        }
    /* Explicit 4x4 compressed palette at 0x17FFC (4 bytes before end of slot 5) in all 4 interpolation modes */
    {
        uint8_t saved[16];
        memcpy(saved, tex[1] + 0x0000, sizeof saved);
        for (int m = 0; m < 4; m++) {
            uint16_t w = (uint16_t)((m << 14) | 3u); /* 0x17FF0 + 3 * 4 = 0x17FFC */
            tex[1][m * 2] = (uint8_t)w;
            tex[1][m * 2 + 1] = (uint8_t)(w >> 8);
        }
        regs_default();
        int Z[4] = { 0x100000, 0x100000, 0x100000, 0x100000 };
        int W[4] = { 0x4000, 0x4000, 0x4000, 0x4000 };
        int S[4] = { 0, 16 * 16, 16 * 16, 0 }, T[4] = { 0, 0, 8 * 16, 8 * 16 };
        r3d_poly *p = quad(10, 10, 138, 74, Z, W, S, T, 0);
        p->textureFmt = 5; p->sizeS = 16; p->sizeT = 8;
        p->textureAddr = 0; p->paletteAddr = 0x17FF0;
        p->repeatS = p->repeatT = 1; p->alpha = 0x3F; p->mode = 0;
        run("slots_4x4_17ffc");
        memcpy(tex[1] + 0x0000, saved, sizeof saved);
    }
}

static void unit_helpers(void) {
    /* the blend's division by 63 */
    int bad = 0;
    for (uint32_t n = 0; n < 8192; n++) bad += r3d_div63(n) != n / 63;
    CHECK(bad == 0);
    /* the per-pixel divide against plain division: the perspective factor's operand forms and random */
    bad = 0;
    for (uint32_t a = 1; a <= 0xFFFF; a = a * 3 + 1)
        for (uint32_t b = 1; b <= 0xFFFF; b = b * 5 + 3)
            for (uint32_t D = 1; D <= 256; D++)
                for (uint32_t k = 0; k < D; k++) {
                    uint32_t n = (a * k) << 8, d = b * (D - k) + a * k;
                    bad += r3d_udiv_var(n, d) != (d ? n / d : 0);
                }
    for (int i = 0; i < 2000000; i++) { uint32_t n = rnd(), d = rnd() >> (rnd() & 31); bad += r3d_udiv_var(n, d) != (d ? n / d : 0); }
    CHECK(bad == 0);
    /* the incremental span walk against interpolateLinear's two formulas, every start position */
    static uint32_t out[512];
    bad = 0;
    int walks = 0;
    for (int i = 0; i < 40000; i++) {
        uint32_t D = (i < 256) ? (uint32_t)i + 1 : (uint32_t)rr(1, 300);
        uint32_t range = (i & 3) == 0 ? 0x3F << 3 : (i & 3) == 1 ? 0x1FFFE : (i & 3) == 2 ? 0xFFFFFF : 0xFFFFFFFFu / D - 1;
        uint32_t v1 = rnd() % (range + 1), v2 = rnd() % (range + 1);
        if (i % 7 == 0) v2 = v1;
        uint32_t k0 = rnd() % D;
        int n = r3d_test_dda(v1, v2, D, k0, out);
        if (n < 0) {
            if (((uint64_t)(v1 > v2 ? v1 - v2 : v2 - v1) * D >> 32) == 0 && bad++ < 3) printf("  dda refused v1 %u v2 %u D %u\n", v1, v2, D);
            continue;
        }
        walks++;
        for (uint32_t k = k0; k < D; k++) {
            uint32_t ref = (k == 0) ? v1 : (v1 <= v2) ? v1 + (v2 - v1) * k / D : v2 + (v1 - v2) * (D - k) / D;
            if (out[k - k0] != ref && bad++ < 3) printf("  dda v1 %u v2 %u D %u k0 %u k %u: %u, formula %u\n", v1, v2, D, k0, k, out[k - k0], ref);
        }
    }
    CHECK(bad == 0);
    CHECK(walks > 30000);
}

#ifndef R3D_TEST_NO_MAIN
void suite_run(void) {
    for (int i = 0; i < 4; i++) { tex[i] = calloc(TEX_SLOT, 1); texNull[i] = (i == 1) ? NULL : tex[i]; }
    for (int i = 0; i < 6; i++) { pal[i] = calloc(PAL_SLOT, 1); palNull[i] = (i == 2) ? NULL : pal[i]; }
    fill_vram();
    r3d_init();
    unit_helpers();
    env = r3d_test_open();
    scenes_textures();
    scenes_shadows();
    scenes_edges();
    scenes_fog();
    scenes_misc();
    scenes_slots();
    scenes_corners(60);
    scenes_many_corners();
    int soups = 250;
    const char *e = getenv("R3D_SOUPS");
    if (e) soups = atoi(e);
    scenes_soup(soups);
    /* unmapped texture and palette slots */
    uint8_t *t0[4], *p0[6];
    memcpy(t0, tex, sizeof t0); memcpy(p0, pal, sizeof p0);
    memcpy(tex, texNull, sizeof tex); memcpy(pal, palNull, sizeof pal);
    scenes_soup(40);
    memcpy(tex, t0, sizeof tex); memcpy(pal, p0, sizeof pal);
    printf("  r3d: %llu frames, %llu polygons compared\n", (unsigned long long)framesRun, (unsigned long long)polysRun);
    r3d_test_close(env);
}
#endif

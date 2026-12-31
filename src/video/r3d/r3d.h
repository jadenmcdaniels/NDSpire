/* r3d: the 3D span rasteriser (M5, DEVNOTES "3D rasteriser (r3d)"). Draws the polygon lists NooDS's geometry engine
 * produces (Gpu3D::polygonsOut / verticesOut) line by line into the same buffers Gpu3DRenderer had, producing exactly
 * the pixels, depths, attributes and stencil bits of Gpu3DRenderer::drawPolygon / finishScanline
 * (src/noods/core/gpu/gpu_3d_renderer.cpp). Plain C, no float, no 64-bit division. */
#ifndef R3D_H
#define R3D_H
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Mirrors of NooDS's Vertex and _Polygon (gpu_3d.h:97-133); the glue checks every offset with static_assert */
typedef struct r3d_vertex {
    int32_t x, y, z, w;
    int16_t s, t;
    uint32_t color;
} r3d_vertex;

typedef struct r3d_poly {
    uint32_t textureAddr, paletteAddr;
    uint16_t sizeS, sizeT;
    uint8_t textureFmt;
    uint8_t repeatS, repeatT, flipS, flipT, transparent0;
    uint16_t vertices;
    uint8_t size;
    int8_t wShift;
    uint8_t wBuffer, crossed, clockwise;
    uint8_t mode, alpha, id, transNewDepth, depthTestEqual, fog;
} r3d_poly;

/* Per-class pixel counters (R3D_STATS builds): pixels entering a span kernel, per kernel */
enum {
    R3D_K_GENERIC = 0, /* everything not below: shadows, wireframe, depth-equal, toon/highlight, odd W */
    R3D_K_FAST,        /* the specialised opaque/translucent kernels (no shadow, no wireframe, no depth-equal) */
    R3D_K_COUNT
};

typedef struct r3d_ctx {
    /* the buffers (Gpu3DRenderer's arrays, or the check build's second set) */
    uint32_t *fb[2];
    int32_t *depth[2];
    uint32_t *attr[2];
    uint8_t *stencil;
    uint8_t *stencilClear; /* [384] */

    /* the frame's lists and the per-polygon line bounds (Gpu3DRenderer::polygonTop/Bot, set at line 0) */
    const r3d_poly *polys;
    const r3d_vertex *verts;
    const int *polyTop, *polyBot;

    /* texture and palette slots (Memory::tex3D[4] / pal3D[6]), read through exactly as getTexture/getPalette */
    uint8_t *const *tex3D;
    uint8_t *const *pal3D;

    /* registers, copied by the glue before each line */
    uint32_t disp3DCnt;
    uint32_t clearColor, clearDepth, fogColor, fogOffset;
    const uint16_t *edgeColor; /* [8] */
    const uint8_t *fogTable;   /* [32] */
    const uint16_t *toonTable; /* [32] */

    /* the fast mode's output state (r3df.h r3df_out; Gpu3DRenderer's own) */
    struct r3df_out *out;

    /* statistics (R3D_STATS) */
    uint32_t pix[R3D_K_COUNT];
    uint32_t spans[R3D_K_COUNT];
} r3d_ctx;

void r3d_init(void);
/* Clear line `line` with the clear colour/depth/attributes and reset its stencil-clear flag (drawScanline1's start) */
void r3d_clear_line(r3d_ctx *c, int line);
/* Draw polygon `idx` on `line` (Gpu3DRenderer::drawPolygon) */
void r3d_draw_polygon(r3d_ctx *c, int line, int idx);
/* Edge marking, fog and anti-aliasing of a finished line (Gpu3DRenderer::finishScanline) */
void r3d_finish_line(r3d_ctx *c, int line);

uint32_t r3d_rgba5_to_rgba6(uint32_t color);
void r3d_stats_dump(void);  /* R3D_STATS builds */
void r3d_stats_reset(void);

/* Exact helpers, exported for tests/suites/r3d */
uint32_t r3d_udiv_var(uint32_t n, uint32_t d);
uint32_t r3d_div63(uint32_t n);
/* the span walk of interpolateLinear(v1, v2, 0, k, D) for k = k0..D-1 into out; -1 if the walk is not used there */
int r3d_test_dda(uint32_t v1, uint32_t v2, uint32_t D, uint32_t k0, uint32_t *out);
/* drive Gpu3DRenderer twice over a zeroed Core: NooDS's drawPolygon/finishScanline (a) and r3d (b) */
void *r3d_test_open(void);
void r3d_test_close(void *h);
void r3d_test_scene(void *h, r3d_poly *polys, int count, r3d_vertex *verts, uint8_t *const *tex, uint8_t *const *pal);
void r3d_test_regs(void *h, uint16_t d3, const uint16_t *edge, uint32_t clear, uint16_t clearD, uint32_t fogC,
    uint16_t fogO, const uint8_t *fogT, const uint16_t *toonT);
int r3d_test_frame(void *h, char *msg, int msgLen);
void *r3d_test_open_modes(int modeA, int modeB);
void r3d_test_draw(void *h, const uint32_t **fa, const uint32_t **fb);
void r3d_test_reset(void *h);
/* r3d4 (tests/suites/r3df): renderer `which` (0 = a, 1 = b) alone: drawScanline(line); getLine(line) and its uniform
 * flag; a CLEAR_COLOR write after the batch (bumps the register generation); the mode (modeOverride); the whole layer */
void r3d_test_draw_line(void *h, int which, int line);
const uint32_t *r3d_test_get_line(void *h, int which, int line, int *uniform);
void r3d_test_remap(void *h, int slot, uint8_t *vram);
void r3d_test_write_clear(void *h, int which, uint32_t value);
void r3d_test_set_mode(void *h, int which, int mode);
const uint32_t *r3d_test_layer(void *h, int which);

/* The corners a polygon can have: a quad that crosses itself has more than 10 after the clipping (16, the most in 1.2 billion
 * random ones, issue #93). The geometry engine's own limit, GEOM_CLIP_MAX. */
#define R3D_CORNERS 64

/* Slot i of the n texture or palette slots, null when there is no such slot: a palette base reaches slot 7, a compressed
 * texture's own offset 11, a large texture that starts in the last slot 19; the DS reads 0 there (issue #97). No branch,
 * so that the functions with it keep their profile (mk/pgo.mk). */
#define R3D_SLOT(slots, i, n) ((uint8_t *) ((uintptr_t) (slots)[(i) & (0u - (uint32_t) ((i) < (n)))] & ((uintptr_t) 0 - (uintptr_t) ((i) < (n)))))

/* The bytes of palette a texture of each format reads (0: none, or 4x4 blocks with offsets of their own). In r3dx_texgen.c,
 * whose constants lie behind all others: 20 bytes more before them took the hot ones to other lines of the data cache */
extern const uint16_t r3d_pal_bytes[8];

#ifdef __cplusplus
}
#endif
#endif

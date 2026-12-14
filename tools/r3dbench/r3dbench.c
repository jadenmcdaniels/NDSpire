/* tools/r3dbench: replays 3D frames dumped by a stats build (R3D_DUMP=FRAME:PATH, gpu_3d_renderer.cpp dumpFrame)
 * through r3d alone, the way Gpu3DRenderer draws them (lines 0..191, the finish pass one line behind), between
 * plugin marks; checks the finished colour buffer against the dump's (what the emulator drew). Usage:
 *   tools/r3dbench/r3dbench.sh DUMP...        (builds build/r3dbench/r3dbench.elf, runs it under the ARM926 plugin)
 * A dev tool for the rasteriser's kernels: one frame costs seconds instead of a bench's minutes.
 * First argument "fast": each frame is drawn by the exact rasteriser with anti-aliasing masked (untimed, the
 * oracle), then by the fast mode (r3df_frame) twice between marks: cold (texture cache empty) and warm (cache
 * filled, sources hashed), and the fast picture compared with the oracle's (pixels with a different colour word).
 * After "fast": "arena=BYTES", "reps=N" (N fast frames instead of 2). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "r3d.h"
#include "r3df.h"

void __attribute__((noinline)) bench_mark(void) { __asm__ volatile("" ::: "memory"); }

static uint32_t hdr[8];
static uint16_t edge[8], toon[32];
static uint8_t fogT[32];
static r3d_poly polys[2048];
static r3d_vertex verts[6144];
static uint8_t *tex[4], *pal[6];
static uint32_t *fb, *at, *ref;
static int32_t *dp;
static uint8_t st[256 * 192], stc[384];
static int top[2048], bot[2048];

static int rd(FILE *f, void *p, size_t n) { return fread(p, 1, n, f) == n; }

int main(int argc, char **argv) {
    r3d_init();
    int fast = argc > 1 && !strcmp(argv[1], "fast");
    uint32_t arenaBytes = R3DF_ARENA_DEFAULT;
    if (fast) { argv++; argc--; }
    if (fast && argc > 1 && !strncmp(argv[1], "arena=", 6)) { arenaBytes = (uint32_t)atoi(argv[1] + 6); argv++; argc--; }
    int reps = 2;
    if (fast && argc > 1 && !strncmp(argv[1], "reps=", 5)) { reps = atoi(argv[1] + 5); argv++; argc--; }
    if (fast && r3df_open(arenaBytes)) { printf("no memory\n"); return 1; }
    fb = malloc(2 * 256 * 192 * 4); dp = malloc(2 * 256 * 192 * 4); at = malloc(2 * 256 * 192 * 4); ref = malloc(256 * 192 * 4);
    for (int i = 0; i < 4; i++) tex[i] = malloc(0x20000);
    for (int i = 0; i < 6; i++) pal[i] = malloc(0x4000);
    int bad = 0;
    for (int a = 1; a < argc; a++) {
        FILE *f = fopen(argv[a], "rb");
        if (!f) { printf("cannot open %s\n", argv[a]); return 1; }
        rd(f, hdr, 32); rd(f, edge, 16); rd(f, fogT, 32); rd(f, toon, 64);
        int np = hdr[1], nv = hdr[2];
        rd(f, polys, np * sizeof(r3d_poly)); rd(f, verts, nv * sizeof(r3d_vertex));
        uint8_t *t3[4], *p3[6];
        for (int i = 0; i < 4; i++) { uint8_t m; rd(f, &m, 1); rd(f, tex[i], 0x20000); t3[i] = m ? tex[i] : NULL; }
        for (int i = 0; i < 6; i++) { uint8_t m; rd(f, &m, 1); rd(f, pal[i], 0x4000); p3[i] = m ? pal[i] : NULL; }
        rd(f, fb, 2 * 256 * 192 * 4); rd(f, dp, 2 * 256 * 192 * 4); rd(f, at, 2 * 256 * 192 * 4);
        rd(f, st, sizeof st); rd(f, stc, sizeof stc);
        if (!rd(f, ref, 256 * 192 * 4)) { printf("%s: short file\n", argv[a]); return 1; }
        fclose(f);

        r3d_ctx c;
        memset(&c, 0, sizeof c);
        c.fb[0] = fb; c.fb[1] = fb + 256 * 192; c.depth[0] = dp; c.depth[1] = dp + 256 * 192;
        c.attr[0] = at; c.attr[1] = at + 256 * 192; c.stencil = st; c.stencilClear = stc;
        c.polys = polys; c.verts = verts; c.polyTop = top; c.polyBot = bot; c.tex3D = t3; c.pal3D = p3;
        c.disp3DCnt = hdr[3]; c.clearColor = hdr[4]; c.clearDepth = hdr[5]; c.fogColor = hdr[6]; c.fogOffset = hdr[7];
        c.edgeColor = edge; c.fogTable = fogT; c.toonTable = toon;

        if (fast) c.disp3DCnt &= ~0x10u; /* the oracle: anti-aliasing off */
        else bench_mark();
        /* Gpu3DRenderer::drawScanline: bounds at line 0, then per line the polygons in index order, solid first */
        for (int i = 0; i < np; i++) {
            top[i] = 192 * 2; bot[i] = 0;
            for (int j = 0; j < polys[i].size; j++) {
                const r3d_vertex *v = &verts[polys[i].vertices + j];
                if (v->y < top[i]) top[i] = v->y;
                if (v->y > bot[i]) bot[i] = v->y;
            }
            if (top[i] == bot[i]) bot[i]++;
        }
        static uint16_t list[2048], trans[2048];
        for (int line = 0; line < 192; line++) {
            int n = 0, nt = 0;
            for (int i = 0; i < np; i++) {
                if (line < top[i] || line >= bot[i]) continue;
                const r3d_poly *p = &polys[i];
                if (p->alpha < 0x3F || p->textureFmt == 1 || p->textureFmt == 6) trans[nt++] = i; else list[n++] = i;
            }
            for (int k = 0; k < nt; k++) list[n++] = trans[k];
            r3d_clear_line(&c, line);
            for (int k = 0; k < n; k++) r3d_draw_polygon(&c, line, list[k]);
            if (line > 0) r3d_finish_line(&c, line - 1);
            if (line == 191) r3d_finish_line(&c, 191);
        }
        if (fast) {
            memcpy(ref, fb, 256 * 192 * 4);
            r3df_invalidate();
            for (int k = 0; k < reps; k++) {
                bench_mark();
                r3df_frame(&c, np, 0);
                bench_mark();
            }
            int d = 0;
            for (int i = 0; i < 256 * 192; i++) d += (fb[i] & 0xFFFFFF) != (ref[i] & 0xFFFFFF);
            printf("FRAME %s polygons %d fast_vs_oracle_differing %d\n", argv[a], np, d);
            continue;
        }
        bench_mark();
        int d = 0;
        for (int i = 0; i < 256 * 192; i++) d += fb[i] != ref[i];
        printf("FRAME %s polygons %d differing %d\n", argv[a], np, d);
        bad += d != 0;
    }
    if (fast) r3df_stats_print();
    return bad != 0;
}

/* r3df: the fast 3D rasteriser (src/video/r3d/r3df_*) against the exact one with anti-aliasing masked (the
 * image-difference oracle, nds_r3d_mode 2), on the scenes of tests/suites/r3d (every texture format x wrap x blend
 * x alpha class, shadows, edge marking, fog, degenerate and clipped polygons, random soups; its builders are
 * included and their run() hooked here): every frame within the M5 limits (mean absolute error <= 0.5 per 5-bit
 * channel over pixels drawn by both, >= 99% of drawn pixels within +-2 over the whole run; coverage difference
 * <= 0.3% on every frame; the frames over the colour limits alone are counted and printed), and every
 * frame drawn twice by the fast mode identical (no dependence on what was drawn before: texture cache, buffers).
 * Then the span kernels: the two-pass kernels each class runs against the single-pass reference with the same
 * flags (r3df_ktab vs r3df_ktab_ref), on random spans, bit for bit (colour, depth, attributes, the end state). */
#define R3D_TEST_NO_MAIN
#define R3D_TEST_RUN_HOOK run_fast
static void run_fast(const char *name);
#include "../r3d/r3d_test.c"
#include "r3df.h"
#include "r3df_int.h"

int fe_vblank(const nds_frame_t *f) { (void)f; return 0; }

static uint64_t px_both, px_union, px_cov, px_w2, sum_err;
static double worst_mae; static const char *worst_name = "";
static int frames_over, frames_onscreen, frames_offscreen_over;
static uint32_t first_fast[256 * 192];

static int frame_metrics(const char *name, const uint32_t *a, const uint32_t *b) {
    uint64_t both = 0, uni = 0, cov = 0, w2 = 0, err = 0;
    for (int p = 0; p < 256 * 192; p++) {
        uint32_t x = a[p] & 0xFFFFFF, y = b[p] & 0xFFFFFF;
        int da = (x & 0xFC0000) != 0, db = (y & 0xFC0000) != 0;
        if (da && db) {
            int dr = abs((int)((x & 0x3F) >> 1) - (int)((y & 0x3F) >> 1));
            int dg = abs((int)(((x >> 6) & 0x3F) >> 1) - (int)(((y >> 6) & 0x3F) >> 1));
            int dbl = abs((int)(((x >> 12) & 0x3F) >> 1) - (int)(((y >> 12) & 0x3F) >> 1));
            int dal = abs((int)(((x >> 18) & 0x3F) >> 1) - (int)(((y >> 18) & 0x3F) >> 1));
            both++; uni++; err += (uint64_t)(dr + dg + dbl);
            if (dr <= 2 && dg <= 2 && dbl <= 2 && dal <= 2) w2++;
        }
        else if (da != db) { uni++; cov++; }
    }
    double mae = both ? (double)err / (3.0 * (double)both) : 0.0;
    double within = uni ? 100.0 * (double)w2 / (double)uni : 100.0;
    double cv = 100.0 * (double)cov / 49152.0;
    int over = mae > 0.5 || within < 99.0 || cv > 0.3;
    if (over && frames_over < 8) {
        int fp = 0;
        while (fp < 256 * 192 && (a[fp] & 0xFFFFFF) == (b[fp] & 0xFFFFFF)) fp++;
        printf("  r3df %s: mae %.4f within2 %.3f%% coverage %.4f%% (first difference x %d y %d oracle 0x%06X fast 0x%06X, d3 0x%04X)\n",
            name, mae, within, cv, fp % 256, fp / 256, a[fp] & 0xFFFFFF, b[fp] & 0xFFFFFF, R.d3);
    }
    frames_over += over;
    /* per frame: coverage always; the colour limits on every frame whose vertices are all on the screen (NooDS's
     * clipped geometry; vertices outside 0..256 x 0..192 need a viewport larger than the screen, where NooDS's u32
     * products wrap and the fast mode's documented approximations differ: DEVNOTES stage 3, the synthetic frames) */
    CHECK(cv <= 0.3);
    int offscreen = 0;
    for (int i = 0; i < npoly && !offscreen; i++)
        for (int j = 0; j < polys[i].size; j++) {
            const r3d_vertex *v = &verts[polys[i].vertices + j];
            if (v->x < 0 || v->x > 256 || v->y < 0 || v->y > 192) { offscreen = 1; break; }
        }
    if (!offscreen) { CHECK(mae <= 0.5); CHECK(within >= 99.0); frames_onscreen++; }
    else frames_offscreen_over += over;
    if (mae > worst_mae) { worst_mae = mae; worst_name = name; }
    px_both += both; px_union += uni; px_cov += cov; px_w2 += w2; sum_err += err;
    return over;
}

static int trace_on = -1, traced;
/* R3DF_TRACE=1: for each frame over the limits, the first polygon (in list order) after which the two differ,
 * with its attributes (the open issue of DEVNOTES stage 2: which synthetic cases differ, and why) */
static void trace_frame(const char *name) {
    const uint32_t *a, *b;
    int n0 = npoly;
    for (int k = 1; k <= n0; k++) {
        r3d_test_scene(env, polys, k, verts, tex, pal);
        r3d_test_reset(env);
        r3d_test_draw(env, &a, &b);
        int fp = 0;
        while (fp < 256 * 192 && (a[fp] & 0xFFFFFF) == (b[fp] & 0xFFFFFF)) fp++;
        if (fp < 256 * 192) {
            const r3d_poly *p = &polys[k - 1];
            printf("  trace %s: poly %d/%d first diff x %d y %d oracle 0x%06X fast 0x%06X d3 0x%04X | fmt %d mode %d alpha %d id %d "
                "wbuf %d eq %d newd %d rep %d%d flip %d%d tr0 %d size %dx%d crossed %d cw %d n %d wshift %d fog %d\n",
                name, k - 1, n0, fp % 256, fp / 256, a[fp] & 0xFFFFFF, b[fp] & 0xFFFFFF, R.d3, p->textureFmt, p->mode, p->alpha,
                p->id, p->wBuffer, p->depthTestEqual, p->transNewDepth, p->repeatS, p->repeatT, p->flipS, p->flipT,
                p->transparent0, p->sizeS, p->sizeT, p->crossed, p->clockwise, p->size, p->wShift, p->fog);
            int off = 0;
            for (int j = 0; j < p->size; j++) {
                const r3d_vertex *v = &verts[p->vertices + j];
                printf("      v%d x %d y %d z %d w %d s %d t %d c %05X\n", j, v->x, v->y, v->z, v->w, v->s, v->t, v->color);
                off |= v->x < 0 || v->x > 256 || v->y < 0 || v->y > 192;
            }
            if (!off) {
                /* on-screen: the polygon alone, and the pixel's details */
                r3d_poly one = *p;
                r3d_test_scene(env, &one, 1, verts, tex, pal);
                r3d_test_reset(env);
                r3d_test_draw(env, &a, &b);
                int n1 = 0, f1 = -1;
                for (int q = 0; q < 256 * 192; q++) if ((a[q] & 0xFFFFFF) != (b[q] & 0xFFFFFF)) { n1++; if (f1 < 0) f1 = q; }
                printf("      alone: %d pixels differ", n1);
                if (f1 >= 0) printf(" (first x %d y %d oracle 0x%06X fast 0x%06X)", f1 % 256, f1 / 256, a[f1] & 0xFFFFFF, b[f1] & 0xFFFFFF);
                printf(" tex 0x%X pal 0x%X\n", p->textureAddr, p->paletteAddr);
            }
            break;
        }
    }
    r3d_test_scene(env, polys, n0, verts, tex, pal);
    npoly = n0;
}

/* ---- r3d4: the sparse frame path (lines no polygon drew on are not cleared, finished or copied, but handed out
 * as a uniform row) against the stage-3 path (r3df_sparse 0: every line cleared, finished and copied), on what the
 * 2D engine and display capture read: getLine(line) at the line's VCOUNT, the 3D lines drawn 48 lines ahead as
 * gpu.cpp draws them. Renderer a draws with r3df_sparse 0, b with 1; frames follow each other without a reset, so
 * every scene is also a change from the one before (the ring's and the layer's kept state) */
static void *envS;
static uint64_t sp_frames, sp_lines, sp_uni, sp_diff, sp_flag, sp_rerender;
/* v2d3: the 2D side reads a line's 3D row late (its due lines are drawn at the latest at VCOUNT 192, before the next
 * frame starts at 215): the words and the uniform flag getLine gives for line L at VCOUNT 192 must be the ones it gave
 * at VCOUNT L, re-renders from a later band included */
static uint32_t sp_rec[192][256];
static int sp_recU[192];
static uint64_t sp_late, sp_lateLines, sp_lateFlag;
static int sp_printed;
/* one frame; wv >= 0: CLEAR_COLOR := wc written at VCOUNT wv (after the batch when wv < 192: a re-render) */
static void sparse_frame(const char *name, int wv, uint32_t wc) {
    r3d_test_scene(envS, polys, npoly, verts, tex, pal);
    r3d_test_regs(envS, R.d3, R.edge, R.clear, R.clearD, R.fogC, R.fogO, R.fogT, R.toon);
    if (wv >= 0 && wv < 192) sp_rerender++;
    for (int v = 215; v < 215 + 263; v++) {
        const int V = v % 263, L = (V + 48) % 263;
        if (V == wv) { r3d_test_write_clear(envS, 0, wc); r3d_test_write_clear(envS, 1, wc); }
        if (L < 192) {
            r3df_sparse = 0; r3d_test_draw_line(envS, 0, L);
            r3df_sparse = 1; r3d_test_draw_line(envS, 1, L);
        }
        if (V < 192) {
            int ua = 0, ub = 0;
            const uint32_t *a = r3d_test_get_line(envS, 0, V, &ua), *b = r3d_test_get_line(envS, 1, V, &ub);
            int d = memcmp(a, b, 1024) != 0, f = ua;
            if (ub) for (int x = 1; x < 256; x++) f |= b[x] != b[0];
            if ((d || f) && sp_printed++ < 6) {
                int x = 0; while (x < 255 && a[x] == b[x]) x++;
                printf("  r3df sparse %s: line %d differs (uniform %d/%d) x %d full 0x%08X sparse 0x%08X (batch %u)\n", name, V, ua, ub, x, a[x], b[x], r3df_st.frames);
            }
            sp_diff += d; sp_flag += f; sp_uni += ub; sp_lines++;
            memcpy(sp_rec[V], b, 1024);
            sp_recU[V] = ub;
        }
        if (V == 192) {   /* v2d3: the 2D side's frame-end flush reads every line of the frame now */
            for (int l = 0; l < 192; l++) {
                int u = 0;
                const uint32_t *c = r3d_test_get_line(envS, 1, l, &u);
                /* the words must be the same; the uniform flag may go from 1 to 0 (a re-render from a later band writes the
                 * old uniform row into fb[0] for the lines above it): g2d paints the same either way */
                int bad = memcmp(c, sp_rec[l], 1024) != 0 || (u && !sp_recU[l]);
                if (bad && sp_printed++ < 6) printf("  r3df sparse %s: line %d read at VCOUNT 192 differs from its line's moment (uniform %d/%d)\n", name, l, sp_recU[l], u);
                sp_late += bad;
                sp_lateFlag += u != sp_recU[l];
                sp_lateLines++;
            }
        }
    }
    sp_frames++;
}

/* rfin: the same frame drawn by renderer a with r3df_direct 0 (every frame's colour through the ring and the copy)
 * and by b with 1 (frames with edge marking, blending and no fog straight into fb[0]), read as gpu.cpp reads it
 * (sparse_frame's order, re-renders included): every line's words, uniform flag and coverage (r3df_out.cov, what
 * g2d decides a line's 3D blending from) equal. sp: r3df_sparse for both. Frames follow each other without a reset
 * (the ring's colour left stale by a direct frame, the rows' keys). And the ring's frames without R3DF_CUT_CLEAR: every
 * white W span through the loops with a depth test */
static void *envD;
static uint64_t dr_frames, dr_direct, dr_lines, dr_diff, dr_flag, dr_cov;
static int dr_printed;
/* a line's groups of eight pixels proved opaque: from its ends (r3df_lnR) or each by itself (r3df_full) */
static uint32_t DR_PROVED(int l) {
    uint32_t m = r3df_full[l];
    for (int q = 0; q < 32; q++) if (q * 8 + 8 <= r3df_lnR[l].a || q * 8 > r3df_lnR[l].b1) m |= 1u << q;
    return m;
}
static uint64_t dr_proved, dr_whole, dr_false; /* groups of eight pixels the walkers proved opaque on the lines of coverage 3 over a clear plane that is not; those lines; proved groups with a pixel that is not opaque */
static void direct_frame(const char *name, int wv, uint32_t wc, int sp) {
    r3d_test_scene(envD, polys, npoly, verts, tex, pal);
    r3d_test_regs(envD, R.d3, R.edge, R.clear, R.clearD, R.fogC, R.fogO, R.fogT, R.toon);
    r3df_sparse = sp;
    static const r3df_out *oa, *ob;
    int drawn = 0;
    for (int v = 215; v < 215 + 263; v++) {
        const int V = v % 263, L = (V + 48) % 263;
        if (V == wv) { r3d_test_write_clear(envD, 0, wc); r3d_test_write_clear(envD, 1, wc); }
        if (L < 192) {
            uint32_t f0 = r3df_st.frames;
            int dir = 0;
            r3df_direct = 0; r3df_cuts &= ~R3DF_CUT_CLEAR; r3d_test_draw_line(envD, 0, L); r3df_cuts |= R3DF_CUT_CLEAR;
            if (r3df_st.frames != f0) oa = r3df_test_last_out(&dir);
            f0 = r3df_st.frames;
            r3df_direct = 1; r3d_test_draw_line(envD, 1, L);
            if (r3df_st.frames != f0) { ob = r3df_test_last_out(&dir); dr_direct += dir != 0; drawn = 1; }
        }
        if (V < 192) {
            int ua = 0, ub = 0;
            const uint32_t *a = r3d_test_get_line(envD, 0, V, &ua), *b = r3d_test_get_line(envD, 1, V, &ub);
            const int d = memcmp(a, b, 1024) != 0, f = ua != ub, cv = oa && ob && oa->cov[V] != ob->cov[V];
            if ((d || f || cv) && dr_printed++ < 6) {
                int x = 0; while (x < 255 && a[x] == b[x]) x++;
                printf("  r3df direct %s: line %d differs (uniform %d/%d, coverage %d/%d) x %d ring 0x%08X direct 0x%08X (sparse %d)\n",
                    name, V, ua, ub, oa ? oa->cov[V] : -1, ob ? ob->cov[V] : -1, x, a[x], b[x], sp);
            }
            dr_diff += d; dr_flag += f; dr_cov += cv; dr_lines++;
            if (r3df_solid.ln && drawn) { /* (r3df_full is this scene's: a frame without a polygon is not the renderer's) */
                if (ob->cov[V] == 3 && !ub) { dr_whole++; dr_proved += (uint64_t)__builtin_popcount(DR_PROVED(V)); }
                if (!ub) for (int x = 0; x < 256; x++) dr_false += (DR_PROVED(V) >> (x >> 3) & 1) && (b[x] & 0xFC0000) != 0xFC0000;
            }
        }
    }
    r3df_sparse = 1; r3df_direct = 1;
    dr_frames++;
}

/* r3d4: a hash of every frame the fast mode drew (its colour layer, first draw of each scene), printed at the end:
 * equal to the fast mode of master 7060cbb (the same scenes and random sequence: tests/suites/r3df's own frames) */
static uint32_t fast_hash = 2166136261u;
static uint64_t w2_frames, w2_frames_bad, small_frames, small_frames_bad;
static uint64_t fog_frames, fog_rows, fog_fewRows, fog_none, fog_bad;
static void hash_layer(const uint32_t *b) { for (int i = 0; i < 256 * 192; i++) { fast_hash ^= b[i]; fast_hash *= 16777619u; } }
static void run_fast(const char *name) {
    if (trace_on < 0) trace_on = getenv("R3DF_TRACE") ? atoi(getenv("R3DF_TRACE")) : 0;
    r3d_test_scene(env, polys, npoly, verts, tex, pal);
    r3d_test_regs(env, R.d3, R.edge, R.clear, R.clearD, R.fogC, R.fogO, R.fogT, R.toon);
    r3d_test_reset(env);
    const uint32_t *a, *b;
    r3d_test_draw(env, &a, &b);
    int over = frame_metrics(name, a, b);
    if (trace_on && traced < 400) {
        int diff = memcmp(a, b, 4 * 256 * 192) != 0, off = 0;
        for (int i = 0; i < npoly && !off; i++)
            for (int j = 0; j < polys[i].size; j++) {
                const r3d_vertex *v = &verts[polys[i].vertices + j];
                if (v->x < 0 || v->x > 256 || v->y < 0 || v->y > 192) { off = 1; break; }
            }
        /* R3DF_TRACE=1: the over frames; =2: every on-screen frame that is not identical */
        if (trace_on == 2 ? (diff && !off) : over) { traced++; trace_frame(name); r3d_test_reset(env); r3d_test_draw(env, &a, &b); }
    }
    memcpy(first_fast, b, sizeof(first_fast));
    hash_layer(b);
    /* the same frame again: the fast mode keeps nothing that changes its picture */
    r3d_test_draw(env, &a, &b);
    CHECK_MEM(first_fast, b, sizeof(first_fast));
    /* r3d6: and again with every polygon drawn by the band walker (the stepping walker off): the same words */
    r3df_walk2 = 0;
    r3d_test_reset(env);
    r3d_test_draw(env, &a, &b);
    r3df_walk2 = 1;
    w2_frames++;
    if (memcmp(first_fast, b, sizeof(first_fast))) {
        if (w2_frames_bad++ < 4) {
            int fp = 0;
            while (fp < 256 * 192 && first_fast[fp] == b[fp]) fp++;
            printf("  r3df walk2 %s: the frame differs with the stepping walker off (x %d y %d on 0x%08X off 0x%08X)\n", name,
                fp % 256, fp / 256, first_fast[fp], b[fp]);
        }
    }
    /* EXP-0118: the fog pass on every line and only on those of polygons with fog: the same words */
    if (R.d3 & 0x80) {
        extern int r3df_cuts;
        const uint32_t rows = r3df_solid.fog & 0xFFFFFF;
        r3df_cuts &= ~R3DF_CUT_FOG;
        r3d_test_reset(env);
        r3d_test_draw(env, &a, &b);
        r3df_cuts |= R3DF_CUT_FOG;
        fog_frames++; fog_rows += __builtin_popcount(rows); fog_none += !rows;
        /* the same frame with fog on one polygon or none, over a clear plane without it */
        static uint8_t keepFog[sizeof polys / sizeof polys[0]];
        static uint32_t few[256 * 192];
        const uint32_t clear = R.clear & ~0x8000u;
        const int one = npoly ? (int)(fog_frames * 7919u % (unsigned)npoly) : 0;
        for (int i = 0; i < npoly; i++) { keepFog[i] = polys[i].fog; polys[i].fog = i == one && fog_frames % 4 != 0; }
        r3d_test_regs(env, R.d3, R.edge, clear, R.clearD, R.fogC, R.fogO, R.fogT, R.toon);
        for (int on = 0; on < 2; on++) {
            if (!on) r3df_cuts &= ~R3DF_CUT_FOG;
            r3d_test_scene(env, polys, npoly, verts, tex, pal);
            r3d_test_reset(env);
            r3d_test_draw(env, &a, &b);
            r3df_cuts |= R3DF_CUT_FOG;
            if (!on) memcpy(few, b, sizeof few);
        }
        const uint32_t rowsFew = r3df_solid.fog & 0xFFFFFF;
        fog_fewRows += __builtin_popcount(rowsFew); fog_none += !rowsFew;
        if (memcmp(few, b, sizeof few) && fog_bad++ < 4) printf("  r3df fog rows %s: the frame with one fogged polygon differs (rows %06X)\n", name, rowsFew);
        for (int i = 0; i < npoly; i++) polys[i].fog = keepFog[i];
        r3d_test_regs(env, R.d3, R.edge, R.clear, R.clearD, R.fogC, R.fogO, R.fogT, R.toon);
        r3d_test_scene(env, polys, npoly, verts, tex, pal);
        r3d_test_reset(env);
        r3d_test_draw(env, &a, &b);
        if (memcmp(first_fast, b, sizeof(first_fast)) && fog_bad++ < 4) printf("  r3df fog rows %s: the frame differs with the pass on every line (rows %06X)\n", name, rows);
    }
    /* perf/small-poly: with the small-polygon path off and on: the same words */
    for (int sm = 0; sm < 2; sm++) {
        const int keep = r3df_walk2;
        r3df_walk2 = sm ? keep & ~R3DF_SMALL_OFF : keep | R3DF_SMALL_OFF;
        r3d_test_reset(env);
        r3d_test_draw(env, &a, &b);
        r3df_walk2 = keep;
        small_frames++;
        if (memcmp(first_fast, b, sizeof(first_fast)) && small_frames_bad++ < 4) {
            int fp = 0;
            while (fp < 256 * 192 && first_fast[fp] == b[fp]) fp++;
            printf("  r3df small %s: the frame differs with the small path %d (x %d y %d default 0x%08X other 0x%08X)\n", name,
                sm, fp % 256, fp / 256, first_fast[fp], b[fp]);
        }
    }
    sparse_frame(name, -1, 0);
    direct_frame(name, -1, 0, 1);
    if (R.d3 & 0x0020) direct_frame(name, -1, 0, 0);
    framesRun++;
    polysRun += npoly;
    npoly = nvert = 0;
}

/* ---- kernels: two-pass against single-pass on random spans ---- */
static uint32_t lb_a[768], lb_b[768];
static uint8_t st_a[256], st_b[256];
static uint8_t t8[64 * 64];
static uint16_t t16[64 * 64];
static uint32_t lutk[1024];
/* rfin: the colour at co bytes from the depth word: the ring block's (-1024) or, every other span, a row of its own
 * as in a frame drawn straight into the output (r3df_direct), both kernels' rows compared too */
static uint32_t cb_a[256], cb_b[256];
static int coDirectSpans;
static void pick_co(r3df_kspan *a, r3df_kspan *b, int x0) {
    for (int i = 0; i < 256; i++) cb_a[i] = cb_b[i] = lb_a[(i + 37) & 255] ^ 0x00A5A5A5u;
    if (rnd() & 1) { a->co = b->co = -1024; return; }
    a->co = (intptr_t)(cb_a + x0) - (intptr_t)a->dp;
    b->co = (intptr_t)(cb_b + x0) - (intptr_t)b->dp;
    coDirectSpans++;
}
#define CB_SAME (!memcmp(cb_a, cb_b, sizeof cb_a))

static void rand_span(r3df_kspan *k, int kind, uint32_t flags) {
    memset(k, 0, sizeof(*k));
    int W = rr(1, 255), k0 = rr(0, W - 1);
    int n = rr(1, W - k0);
    k->n = (uint32_t)n;
    k->S = rr(-4096, 4096) * 4096; k->T = rr(-4096, 4096) * 4096;
    k->R = rr(0, 511) << 12; k->G = rr(0, 511) << 12; k->B = rr(0, 511) << 12;
    k->dsh = k->dsk = 8; k->dlsh = (uint32_t)(rr(0, 2) * 4);
    if (kind == 0) {
        k->dS = rr(-300000, 300000); k->dT = rr(-300000, 300000);
        k->dR = rr(-8000, 8000); k->dG = rr(-8000, 8000); k->dB = rr(-8000, 8000);
        k->D = (uint32_t)rr(0, 0xFFFFFF) << 8; k->dD = (uint32_t)rr(-20000, 20000);
        if (k->R + k->dR * n < 0 || k->R + k->dR * n >= (512 << 12)) k->dR = 0;
        if (k->G + k->dG * n < 0 || k->G + k->dG * n >= (512 << 12)) k->dG = 0;
        if (k->B + k->dB * n < 0 || k->B + k->dB * n >= (512 << 12)) k->dB = 0;
    }
    else {
        k->dS = rr(-8192, 8192) * 16; k->dT = rr(-8192, 8192) * 16;
        k->dR = (rr(0, 511) - (k->R >> 12)) * 16; k->dG = (rr(0, 511) - (k->G >> 12)) * 16; k->dB = (rr(0, 511) - (k->B >> 12)) * 16;
        if (kind == 2) { int w0 = rr(1, 0xFFFF), w1 = rr(1, 0xFFFF); k->D = (uint32_t)w0 << 8; k->dD = (uint32_t)(w1 - w0); }
        else { k->D = (uint32_t)rr(0, 0xFFFFFF) << 8; k->dD = (uint32_t)rr(-20000, 20000); }
        /* the factor of a span of width W from x1, at k0 (r3df_raster.c span_state) */
        int32_t w0s, w1s;
        do { w0s = rr(0, 0x7FFF); w1s = rr(0, 0x7FFF); } while ((uint32_t)(w0s > w1s ? w0s : w1s) * (uint32_t)W >= (1u << 22) || (w0s == 0 && w1s == 0));
        uint32_t aa = (uint32_t)w0s * (uint32_t)k0;
        int32_t num = (int32_t)(aa << 8), den = (int32_t)((uint32_t)w1s * (uint32_t)(W - k0) + aa);
        int32_t q = 0, r = 0;
        if (den > 0) { q = num / den; r = num - q * den; }
        k->q = q; k->r = r; k->den = den; k->dden = w0s - w1s; k->m = 256 / W; k->c = (w0s << 8) - q * (w0s - w1s);
    }
    k->maskS = 63; k->maskT = 63; k->shT = 6;
    k->tex8 = t8; k->tex16 = t16; k->lut = lutk;
    k->fbS = (flags & R3DF_KF_FLIP) && (rnd() & 1) ? 64 : 0; k->fbT = (flags & R3DF_KF_FLIP) && (rnd() & 1) ? 64 : 0;
    k->loS = k->fbS || (rnd() & 1) ? INT32_MIN : 0; k->hiS = k->loS ? INT32_MAX : 63;
    k->loT = k->fbT || (rnd() & 1) ? INT32_MIN : 0; k->hiT = k->loT ? INT32_MAX : 63;
    uint32_t alpha = (rnd() & 1) ? 0x3F : (uint32_t)rr(1, 0x3F);
    k->color = (alpha << 18) | (rnd() & 0x3FFFF);
    k->polyId = rnd() & 0x3F; k->fogBit = (rnd() & 1) << 13;
    k->attr = (1u << 14) | k->fogBit | k->polyId; k->attrI = k->fogBit | k->polyId;
    k->e0 = rr(0, n); k->e1 = rr(k->e0, n);
    k->onlyTrans = (rnd() % 8) == 0;
}

/* EXP-0118: half of the W spans without a depth shift as a polygon's with wShift -4 (W up to 4,095: r3df_p1_w0_arm's other
 * loop); drawn from the span itself, the tests' random numbers stay as they were */
static int shift12Spans;
static void shift12(r3df_kspan *k) { if (!k->dlsh && ((k->n ^ k->polyId) & 1)) { k->dsh = 12; shift12Spans++; } }

/* dec11 wpass (R3DF_CUT_WPASS): the white class's one-pass W kernels. Random perspective W spans as the walkers make
 * them (dden = -dD, R3DF_KF_NOEND), the ring's colour plane or a row of its own (a direct frame), 8/16-bit indices, depth shift 0/4/8, textures with and
 * without alpha-0 texels (R3DF_KF_OPAQUETEX), edge ranges, onlyTrans: the table's kernel (r3df_spw_arm.S on ARM,
 * r3df_spw_white_c on the PC) and r3df_spw_white_c against kern_body (r3df_ktab_ref), colour, depth and attribute
 * rows bit for bit; the table's kernel took the one-pass path (it writes no end state: the factor's fields of the
 * span are left as they were) on every span it should, and with the cut off it is the two-pass kernel again. */
void r3df_spw_white_c(r3df_kspan *k, int w16);
static void spw_tests(void) {
    extern int r3df_cuts;
    const int saveCuts = r3df_cuts;
    static uint32_t lb_c[768], cb_c[256];
    long runs = 0, bad = 0, onePass = 0, eligible = 0, offTwoPass = 0, offRuns = 0, overRuns = 0, overBad = 0;
    long overWant = 0, overNoTest = 0, overOff = 0, overOffPlain = 0;
    for (int i = 0; i < 64 * 64; i++) { t8[i] = (uint8_t)rnd(); t16[i] = (uint16_t)(rnd() & 1023); }
    for (int rep = 0; rep < 6000; rep++) {
        const int w16 = rep & 1, opq = (rep >> 1) & 1, cutOff = rep % 7 == 6;
        for (int i = 0; i < 1024; i++) {
            uint32_t a = (!opq && rnd() % 5 == 0) ? 0 : 0x3F;
            lutk[i] = (a << 18) | (rnd() & 0x3FFFF);
        }
        r3df_kspan k0s;
        rand_span(&k0s, 2, R3DF_KF_WHITE);
        /* the walkers' W span: D = w0 << 8, dD = w1 - w0 with the factor's own w0, w1 (dden = w0 - w1) */
        int32_t w0 = (int32_t)(k0s.c + k0s.q * k0s.dden) >> 8; /* c = (w0 << 8) - q (w0 - w1) */
        k0s.D = (uint32_t)w0 << 8; k0s.dD = (uint32_t)(-k0s.dden);
        k0s.color = 0xFFFFFFu;
        k0s.flags = R3DF_KF_WHITE | (w16 ? R3DF_KF_TEX16 : R3DF_KF_TEX8) | R3DF_KF_PERSP | R3DF_KF_WBUF | R3DF_KF_NOEND |
            (opq ? R3DF_KF_OPAQUETEX : 0);
        k0s.dlsh = (uint32_t)(rr(0, 2) * 4);
        if (rnd() & 1) { k0s.attrI = k0s.attr; } /* one attribute (the polygon's first and last lines) */
        k0s.onlyTrans = (rnd() % 16) == 0;
        /* texture sizes up to 64 x 64 with every shift (the masks), the T row stride */
        int lS = rr(0, 6), lT = rr(0, 6);
        k0s.maskS = (1u << lS) - 1; k0s.maskT = (1u << lT) - 1; k0s.shT = (uint32_t)lS;
        for (int i = 0; i < 768; i++) lb_a[i] = rnd();
        for (int i = 256; i < 512; i++) lb_a[i] = (uint32_t)rr(0, 0xFFFFFF) << (rnd() & 7);
        for (int i = 512; i < 768; i++) lb_a[i] &= 0x7FFF;
        memcpy(lb_b, lb_a, sizeof lb_a); memcpy(lb_c, lb_a, sizeof lb_a);
        const int x0 = rr(0, 256 - (int)k0s.n);
        r3df_kspan ka = k0s, kb = k0s, kc = k0s;
        ka.dp = (int32_t *)lb_a + 256 + x0; kb.dp = (int32_t *)lb_b + 256 + x0; kc.dp = (int32_t *)lb_c + 256 + x0;
        ka.st = kb.st = kc.st = st_a + x0;
        pick_co(&ka, &kb, x0); /* (the ring's row, or one of its own: cb_a, cb_b, cb_c) */
        memcpy(cb_c, cb_a, sizeof cb_c);
        kc.co = ka.co == -1024 ? -1024 : (intptr_t)(cb_c + x0) - (intptr_t)kc.dp;
        r3df_cuts = cutOff ? (saveCuts & ~R3DF_CUT_WPASS) : saveCuts;
        r3df_ktab[R3DF_KB_WHITE][w16][2][0](&ka);
        r3df_spw_white_c(&kb, w16);
        r3df_ktab_ref[R3DF_KB_WHITE][w16][2][0](&kc);
        const int same = !memcmp(lb_a, lb_c, sizeof lb_a) && !memcmp(lb_b, lb_c, sizeof lb_b) && CB_SAME && !memcmp(cb_a, cb_c, sizeof cb_a);
        if (!same && bad++ < 4)
            printf("  r3df wpass: span differs (w16 %d opq %d n %u dlsh %u e0 %d e1 %d onlyTrans %u cut %d)\n", w16, opq, ka.n,
                ka.dlsh, ka.e0, ka.e1, ka.onlyTrans, !cutOff);
        CHECK(same);
        runs++;
        /* EXP-0118: the same span over the clear plane: the loops without a depth test (r3df_spwc_white*_arm) */
        {
            r3df_kspan kd = k0s, ke = k0s;
            for (uint32_t i = 0; i < k0s.n; i++) { lb_a[256 + x0 + i] = 0xFFFFFF; lb_a[x0 + i] = cb_a[x0 + i] = rnd() & 0xFFFFFF; } /* (colours no drawn pixel has: bit 26) */
            memcpy(lb_b, lb_a, sizeof lb_a); memcpy(cb_b, cb_a, sizeof cb_b); memcpy(lb_c, lb_a, sizeof lb_c); memcpy(cb_c, cb_a, sizeof cb_c);
            kd.dp = ka.dp; ke.dp = kb.dp; kd.st = ke.st = ka.st; kd.co = ka.co; ke.co = kb.co;
            if (w16) r3df_cw_white_16w(&kd); else r3df_cw_white_8w(&kd);
            r3df_spw_white_c(&ke, w16);
            const int eq = !memcmp(lb_a, lb_b, sizeof lb_a) && !memcmp(cb_a, cb_b, sizeof cb_a);
            if (!eq && overBad++ < 4) printf("  r3df wpass: span over the clear plane differs (w16 %d opq %d n %u dlsh %u)\n", w16, opq, k0s.n, k0s.dlsh);
            CHECK(eq);
            overRuns++;
#if defined(__arm__)
            /* that it has no depth test: over the nearest depth, where the tested loops draw nothing, it draws the same */
            r3df_kspan kf = k0s;
            int same0 = 1, none = 1, drew = 0;
            kf.dp = kc.dp; kf.st = ka.st; kf.co = kc.co;
            for (uint32_t i = 0; i < k0s.n; i++) lb_c[256 + x0 + i] = 0;
            memcpy(lb_a, lb_c, sizeof lb_a); memcpy(cb_a, cb_c, sizeof cb_a);
            if (w16) r3df_cw_white_16w(&kf); else r3df_cw_white_8w(&kf);
            none = !memcmp(lb_a, lb_c, sizeof lb_a) && !memcmp(cb_a, cb_c, sizeof cb_a);
            for (uint32_t i = 0; i < k0s.n; i++) {
                const uint32_t d = lb_b[256 + x0 + i];
                drew |= d != 0xFFFFFF;
                same0 &= lb_c[256 + x0 + i] == (d == 0xFFFFFF ? 0 : d);
                lb_c[256 + x0 + i] = d;
            }
            same0 &= !memcmp(lb_c, lb_b, sizeof lb_c) && !memcmp(cb_c, cb_b, sizeof cb_c);
            if (drew && cutOff) { overOff++; overOffPlain += none; }
            else if (drew) { overWant++; overNoTest += same0 && !none; }
#endif
        }
        /* which path ran: the two-pass kernel writes the factor's end state, the one-pass one nothing */
        const int moved = ka.q != k0s.q || ka.r != k0s.r || ka.den != k0s.den || ka.c != k0s.c || ka.m != k0s.m;
        const int canMove = kc.q != k0s.q || kc.r != k0s.r || kc.den != k0s.den || kc.c != k0s.c || kc.m != k0s.m;
        if (cutOff) { offRuns++; offTwoPass += moved == canMove; }
        else if (canMove && !k0s.onlyTrans) { eligible++; onePass += !moved; }
    }
    r3df_cuts = saveCuts;
    printf("  r3df wpass: %ld white W spans against kern_body, %ld differ; one pass on %ld of %ld spans that move the factor;"
        " cut off: the two-pass kernel on %ld of %ld\n", runs, bad, onePass, eligible, offTwoPass, offRuns);
    CHECK(bad == 0);
    CHECK(eligible > 1000 && onePass == eligible);
    CHECK(offTwoPass == offRuns);
    printf("  r3df wpass: %ld of the spans over the clear plane without a depth test, %ld differ\n", overRuns, overBad);
    CHECK(overBad == 0);
#if defined(__arm__)
    printf("  r3df wpass: over the nearest depth %ld of %ld drawn all the same; cut off: %ld of %ld not drawn\n", overNoTest, overWant, overOffPlain, overOff);
    CHECK(overWant > 1000 && overNoTest == overWant);
    CHECK(overOff > 100 && overOffPlain == overOff);
#else
    (void)overWant; (void)overNoTest; (void)overOff; (void)overOffPlain;
#endif
}

/* EXP-0118: the first pass's hidden ends (r3df_p1_trim_arm): two-pass W spans as the walkers call them (R3DF_KF_NOEND)
 * over runs of nearer pixels at both ends and in the middle, of every length from none to the whole span, against the
 * C reference */
static void trim_tests(void) {
    int bad = 0, runs = 0, ends[4] = { 0, 0, 0, 0 };
    for (int rep = 0; rep < 12000; rep++) {
        const int kb = rnd() % 2 ? R3DF_KB_TRANS : R3DF_KB_GOUR, w16 = rnd() & 1;
        for (int i = 0; i < 1024; i++) if (!rep || rnd() % 16 == 0) lutk[i] = rnd() & 0x3FFFF;
        for (int i = 0; i < 1024; i++) { lutk[i] &= 0x3FFFF; lutk[i] |= (i % 5 ? 0x3Fu : kb == R3DF_KB_TRANS ? (uint32_t)(i * 7) & 0x3F : 0) << 18; }
        r3df_kspan ka, kc;
        rand_span(&ka, 2, r3df_ktab_flags[kb]);
        if (kb == R3DF_KB_GOUR) ka.color |= 0x3Fu << 18;
        ka.flags |= R3DF_KF_NOEND; ka.onlyTrans = 0;
        shift12(&ka);
        const int n = (int)ka.n, x0 = rr(0, 256 - n), w0 = (int)(ka.D >> 8), w1 = w0 + (int)ka.dD, sr = (int)ka.dsh - 8;
        const int32_t near = (w0 < w1 ? w0 : w1) >> sr << ka.dlsh, far = (((w0 > w1 ? w0 : w1) >> sr) + 1) << ka.dlsh;
        for (int i = 0; i < 256; i++) lb_a[i] = rnd() & 0xFFFFFF;
        for (int i = 512; i < 768; i++) lb_a[i] = rnd() & 0x7FFF;
        const int a = rnd() & 1 ? rr(0, n) : rr(0, 9), b = rnd() & 1 ? rr(0, n) : rr(0, 9);
        for (int i = 0; i < 256; i++) {
            const int x = i - x0;
            const int hid = x < a || x >= n - b || rnd() % 16 == 0;
            lb_a[256 + i] = (uint32_t)(hid ? near - (rnd() & 1 ? rr(0, near) : 0) : rnd() % 8 ? far : rr(near, far));
        }
        ends[(a > 0) + 2 * (b > 0)]++;
        memcpy(lb_b, lb_a, sizeof lb_a);
        kc = ka;
        ka.dp = (int32_t *)lb_a + 256 + x0; ka.st = st_a + x0;
        kc.dp = (int32_t *)lb_b + 256 + x0; kc.st = st_b + x0;
        pick_co(&ka, &kc, x0);
        r3df_ktab[kb][w16][2][0](&ka);
        r3df_ktab_ref[kb][w16][2][0](&kc);
        if ((memcmp(lb_a, lb_b, sizeof lb_a) || !CB_SAME) && bad++ < 4) printf("  r3df trim: class %d n %d hidden %d and %d: differs\n", kb, n, a, b);
        runs++;
    }
    printf("  r3df trim: %d two-pass W spans with hidden ends (none %d, left %d, right %d, both %d), %d differ\n", runs, ends[0], ends[1], ends[2], ends[3], bad);
    printf("  r3df shift 12: %d spans so far\n", shift12Spans);
    CHECK(shift12Spans > 1000);
    CHECK(bad == 0);
}

/* EXP-0118: the other textured classes' W spans (r3dx_spl_arm.S: the depth test and the texels in one loop) against
 * kern_body, bit for bit: every class, index width, depth shift (0, 4, 8 and wShift -4), mirrored and clamped axes, texture
 * sizes, alpha-0 texels, hidden ends, edge ranges, 1 to 255 pixels wide; and spans it must leave to the two-pass kernel
 * (an end state wanted, a factor that is not the depth's, fractions below 1/4096, a depth shift of 16, onlyTrans). It never
 * writes the factor's increment (m), which the two-pass kernels do: that tells which path ran */
static void spl_tests(void) {
    long runs = 0, bad = 0, own = 0, taken = 0, left = 0, narrow[5] = { 0 };
    for (int i = 0; i < 64 * 64; i++) { t8[i] = (uint8_t)rnd(); t16[i] = (uint16_t)(rnd() & 1023); }
    for (int rep = 0; rep < 40000; rep++) {
        const int kb = rr(R3DF_KB_MOD, R3DF_KB_TRANS_ND), w16 = rnd() & 1, fl = rnd() % 3 == 0, trans = kb >= R3DF_KB_TRANS;
        const uint32_t F = r3df_ktab_flags[kb] | (fl ? R3DF_KF_FLIP : 0) | (w16 ? R3DF_KF_TEX16 : R3DF_KF_TEX8) | R3DF_KF_PERSP | R3DF_KF_WBUF | R3DF_KF_NOEND;
        for (int i = 0; i < 1024; i++) if (!(rep & 255) || (i & 63) == (rep & 63))
            lutk[i] = (rnd() & 0x3FFFF) | (rnd() % 3 == 0 ? 0u : !trans ? 0x3Fu : rnd() & 0x3F) << 18;
        for (int i = 0; i < 1024; i++) if (!trans && (lutk[i] & 0xFC0000)) lutk[i] |= 0xFC0000;
        r3df_kspan ka, kc, k0s;
        do rand_span(&k0s, 2, F); while (rnd() % 4 && k0s.n > 40);
        if (rnd() % 3 == 0 && k0s.n > 4) { k0s.n = (uint32_t)rr(1, 4); k0s.e0 = rr(0, (int)k0s.n); k0s.e1 = rr(k0s.e0, (int)k0s.n); }
        const int32_t w0 = (int32_t)(k0s.c + k0s.q * k0s.dden) >> 8;
        k0s.D = (uint32_t)w0 << 8; k0s.dD = (uint32_t)(-k0s.dden);
        k0s.flags = F; k0s.onlyTrans = 0;
        if (!trans) k0s.color |= 0x3Fu << 18;
        shift12(&k0s);
        if (rnd() & 1) k0s.attrI = k0s.attr;
        const int lS = rr(0, 6), lT = rr(0, 6);
        k0s.maskS = (1u << lS) - 1; k0s.maskT = (1u << lT) - 1; k0s.shT = (uint32_t)lS;
        if (k0s.fbS) k0s.fbS = 1 << lS;
        if (k0s.fbT) k0s.fbT = 1 << lT;
        if (!k0s.loS) k0s.hiS = (int32_t)k0s.maskS;
        if (!k0s.loT) k0s.hiT = (int32_t)k0s.maskT;
        if (fl && (rnd() & 1)) { k0s.dS >>= 6; k0s.dT >>= 6; k0s.dS &= ~15; k0s.dT &= ~15; } /* (crosses no texture edge) */
        const int why = rnd() % 16;
        int mine = !fl;
        if (why == 0) { k0s.flags &= ~R3DF_KF_NOEND; mine = 0; }
        else if (why == 1) { k0s.dD += 1; mine = 0; }
        else if (why == 2) { k0s.S += rr(1, 15); mine = 0; }
        else if (why == 3) { k0s.dS += rr(1, 15); mine = 0; }
        else if (why == 4) { k0s.onlyTrans = 1; mine = 0; }
        else if (why == 5) { k0s.dsh = 16; k0s.dsk = R3DF_DSK(16); k0s.dlsh = 0; mine = 0; }
        else if (why == 6) { k0s.dsh = k0s.dsk = 8; k0s.dlsh = 12; mine = 0; }
        else if (why == 7 && w0 < 0x7FFF && w0 + (int)k0s.dD < 0x7FFF) { k0s.dsh = k0s.dsk = 8; k0s.dlsh = 16; mine = 0; }
        if (trans && w16) mine = 0; /* (no loop: the two-pass kernels) */
        const int n = (int)k0s.n, x0 = rr(0, 256 - n), sr = (int)k0s.dsh - 8, far = rnd() & 1, w1 = w0 + (int)k0s.dD;
        const int32_t lo = (w0 < w1 ? w0 : w1) >> sr << k0s.dlsh, hi = (((w0 > w1 ? w0 : w1) >> sr) + 1) << k0s.dlsh;
        const int a = rnd() & 1 ? 0 : rr(0, n), b = rnd() & 1 ? 0 : rr(0, n);
        narrow[n < 5 ? n - 1 : 4]++;
        for (int i = 0; i < 256; i++) {
            const int x = i - x0;
            lb_a[i] = (rnd() & 0x3FFFF) | (rnd() % 4 ? 0x3Fu : rnd() & 0x3F) << 18 | 0x4000000;
            if (rnd() % 8 == 0) lb_a[i] &= ~0xFC0000u;
            lb_a[256 + i] = (uint32_t)(x < a || x >= n - b ? lo - (rnd() & 1 ? rr(0, lo) : 0) : far ? 0xFFFFFFF : rr(lo, hi));
            lb_a[512 + i] = (rnd() & 0x37FFF) & ~(rnd() & 1 ? 0x1000u : 0);
            if (rnd() % 4 == 0) lb_a[512 + i] = (lb_a[512 + i] & ~0xFC0u) | 0x1000 | k0s.polyId << 6;
        }
        memcpy(lb_b, lb_a, sizeof lb_a);
        ka = kc = k0s;
        ka.dp = (int32_t *)lb_a + 256 + x0; ka.st = st_a + x0;
        kc.dp = (int32_t *)lb_b + 256 + x0; kc.st = st_b + x0;
        pick_co(&ka, &kc, x0);
        r3df_ktab[kb][w16][2][fl](&ka);
        r3df_ktab_ref[kb][w16][2][fl](&kc);
        const int same = !memcmp(lb_a, lb_b, sizeof lb_a) && CB_SAME &&
            ((k0s.flags & R3DF_KF_NOEND) || (ka.q == kc.q && ka.r == kc.r && ka.den == kc.den && ka.c == kc.c && ka.S == kc.S && ka.T == kc.T));
        if (!same && bad++ < 6)
            printf("  r3df spl: class %d w16 %d flip %d n %d dsh %u dlsh %u e %d %d why %d: differs\n", kb, w16, fl, n, k0s.dsh, k0s.dlsh, k0s.e0, k0s.e1, why);
        runs++;
        if (mine) { own++; taken += ka.m == k0s.m; }
        else left++;
    }
    printf("  r3df spl: %ld W spans of the classes with colours (1 pixel %ld, 2 %ld, 3 %ld, 4 %ld, wider %ld), %ld for the one loop (%ld took it), %ld others; %ld differ\n",
        runs, narrow[0], narrow[1], narrow[2], narrow[3], narrow[4], own, taken, left, bad);
    CHECK(bad == 0);
#if defined(__arm__)
    CHECK(own > 10000 && own == taken);
#endif
}

/* EXP-0118: W spans whose far W is 0: the factor is 256 all along, and not 255 at most (r3dx_unflip.c). S and T are put next
 * to a texture edge, so that the texel at 255 is on one side of it and the one at 256 on the other in half of the spans */
/* EXP-0118: linear spans (r3dx_lin_arm.S) with R3DF_KF_NOEND, as the walkers call them, against kern_body: every textured
 * class, 8 and 16-bit indices, plain, mirrored and clamped, texture sizes from 1 to 64 KB of texels, a constant and a
 * stepped depth, spans of one pixel to whole lines, hidden pixels at the ends and between, edge pixels anywhere; and the
 * translucent polygons without a texture, one colour and Gouraud, over opaque, empty and translucent pixels, the same
 * polygon ID among them. A sixth of the spans have a depth shift, no NOEND or only translucent pixels to draw: the C
 * kernel's */
static void lin_tests(void) {
    long bad = 0, runs = 0, few = 0, kinds[3] = { 0 };
    static uint8_t big8[256 * 256]; static uint16_t big16[256 * 256];
    for (int i = 0; i < 256 * 256; i++) { big8[i] = (uint8_t)rnd(); big16[i] = (uint16_t)(rnd() & 1023); }
    for (int rep = 0; rep < 40000; rep++) {
        const int plain = rnd() % 4 == 0, kb = rr(0, R3DF_KB_COUNT - 1), w16 = rnd() & 1, fl = rnd() % 3 == 0, gour = rnd() & 1;
        const int trans = plain || kb >= R3DF_KB_TRANS, nd = rnd() & 1;
        uint32_t F = plain ? R3DF_KF_TRANS | R3DF_KF_BLEND | (nd ? R3DF_KF_NEWD : 0) | (gour ? R3DF_KF_GOUR : 0) :
            r3df_ktab_flags[kb] | (fl ? R3DF_KF_FLIP : 0) | (w16 ? R3DF_KF_TEX16 : R3DF_KF_TEX8);
        F |= R3DF_KF_NOEND;
        for (int i = 0; i < 1024; i++) if (!(rep & 255) || (i & 63) == (rep & 63))
            lutk[i] = (rnd() & 0x3FFFF) | (rnd() % 3 == 0 ? 0u : !trans ? 0x3Fu : rnd() & 0x3F) << 18;
        for (int i = 0; i < 1024; i++) if (!trans && (lutk[i] & 0xFC0000)) lutk[i] |= 0xFC0000;
        r3df_kspan ka, kc, k0s;
        do rand_span(&k0s, 0, F); while (rnd() % 4 && k0s.n > 40);
        if (rnd() % 3 == 0 && k0s.n > 4) { k0s.n = (uint32_t)rr(1, 4); k0s.e0 = rr(0, (int)k0s.n); k0s.e1 = rr(k0s.e0, (int)k0s.n); }
        k0s.flags = F; k0s.onlyTrans = 0; k0s.dlsh = 0;
        few += k0s.n <= 4;
        if (!trans) k0s.color |= 0x3Fu << 18;
        if (!plain && kb == R3DF_KB_WHITE) k0s.color = 0xFFFFFF;
        if (plain) k0s.color = (k0s.color & 0x3FFFF) | (uint32_t)rr(1, 62) << 18;
        if (rnd() & 1) k0s.attrI = k0s.attr;
        if (rnd() % 8 == 0) { k0s.e0 -= rr(0, 3); k0s.e1 += rr(0, 3); }
        const int lS = rr(0, 8), lT = rr(0, 8);
        k0s.tex8 = big8; k0s.tex16 = big16;
        k0s.maskS = (1u << lS) - 1; k0s.maskT = (1u << lT) - 1; k0s.shT = (uint32_t)lS;
        if (k0s.fbS) k0s.fbS = 1 << lS;
        if (k0s.fbT) k0s.fbT = 1 << lT;
        if (!k0s.loS) k0s.hiS = (int32_t)k0s.maskS;
        if (!k0s.loT) k0s.hiT = (int32_t)k0s.maskT;
        const int n = (int)k0s.n, x0 = rr(0, 256 - n), still = rnd() & 1;
        if (still) k0s.dD = 0;
        else { const int32_t z1 = rr(0, 0xFFFFFF); k0s.D = (uint32_t)rr(0, 0xFFFFFF) << 8; k0s.dD = (uint32_t)(((int64_t)z1 * 256 - (int64_t)k0s.D) / n); }
        const int why = rnd() % 18;
        if (why == 0) k0s.flags &= ~R3DF_KF_NOEND;
        else if (why == 1) k0s.onlyTrans = 1;
        else if (why == 2) k0s.dlsh = 4;
        const int a = rnd() & 1 ? 0 : rr(0, n), b = rnd() & 1 ? 0 : rr(0, n), far = rnd() & 1;
        for (int i = 0; i < 256; i++) {
            const int x = i - x0;
            const int32_t d = (int32_t)((k0s.D + k0s.dD * (uint32_t)(x < 0 ? 0 : x >= n ? n - 1 : x)) >> 8 << k0s.dlsh);
            lb_a[i] = (rnd() & 0x3FFFF) | (rnd() % 4 ? 0x3Fu : rnd() & 0x3F) << 18 | 0x4000000;
            if (rnd() % 8 == 0) lb_a[i] &= ~0xFC0000u;
            lb_a[256 + i] = (uint32_t)(x < a || x >= n - b ? d - (int32_t)(rnd() % 3) * 5 : far ? 0xFFFFFFF : d + rr(-1, 2));
            lb_a[512 + i] = (rnd() & 0x37FFF) & ~(rnd() & 1 ? 0x1000u : 0);
            if (rnd() % 4 == 0) lb_a[512 + i] = (lb_a[512 + i] & ~0xFC0u) | 0x1000 | k0s.polyId << 6;
        }
        memcpy(lb_b, lb_a, sizeof lb_a);
        ka = kc = k0s;
        ka.dp = (int32_t *)lb_a + 256 + x0; ka.st = st_a + x0;
        kc.dp = (int32_t *)lb_b + 256 + x0; kc.st = st_b + x0;
        pick_co(&ka, &kc, x0);
#if defined(__arm__)
        if (plain) (gour ? r3df_l_tgour : nd ? r3df_l_tflatnd : r3df_l_tflat)(&ka);
        else
#else
        if (plain) r3df_k_generic(&ka);
        else
#endif
            r3df_ktab[kb][w16][0][fl](&ka);
        kc.flags &= ~R3DF_KF_NOEND;
        r3df_k_generic(&kc);
        const int same = !memcmp(lb_a, lb_b, sizeof lb_a) && CB_SAME && ka.color == k0s.color &&
            ((k0s.flags & R3DF_KF_NOEND) || (ka.D == kc.D && (plain || (ka.S == kc.S && ka.T == kc.T)) &&
             (!(F & R3DF_KF_GOUR) || (ka.R == kc.R && ka.G == kc.G && ka.B == kc.B))));
        if (!same && bad++ < 8)
            printf("  r3df linear: plain %d class %d w16 %d flip %d gour %d nd %d n %d e %d %d dD %d why %d: differs\n", plain, kb, w16, fl, gour, nd, n, k0s.e0, k0s.e1, (int)k0s.dD, why);
        runs++; kinds[plain ? 2 : fl]++;
    }
    printf("  r3df linear: %ld spans, %ld plain, %ld mirrored or clamped, %ld without a texture, %ld of 1 to 4 pixels; %ld differ\n", runs, kinds[0], kinds[1], kinds[2], few, bad);
    CHECK(bad == 0 && few > 10000);
}

/* EXP-0118: a span with k->over (nothing drawn on its pixels yet: r3df.h) by a kernel against the C reference, over the clear
 * plane; and, on ARM, whether the kernel read the old depth: over the nearest depth, where a depth test lets no pixel through,
 * it draws the same. `seen` counts the spans with a drawn pixel, `blind` those of them drawn without a test. 1: equal */
static int over_span(const r3df_kspan *k0, r3df_kernel_fn fn, r3df_kernel_fn ref, long *seen, long *blind) {
    static uint32_t lb_c[768], lb_d[768];
    const int n = (int)k0->n, x0 = rr(0, 256 - n);
    for (int i = 0; i < 256; i++) {
        lb_a[i] = rnd() & 0xFFFFFF; /* (colours no drawn pixel has: bit 26) */
        lb_a[256 + i] = i >= x0 && i < x0 + n ? 0xFFFFFF : rnd() & 0xFFFFFF;
        lb_a[512 + i] = rnd() & 0x6FFF;
    }
    memcpy(lb_b, lb_a, sizeof lb_a); memcpy(lb_c, lb_a, sizeof lb_a);
    r3df_kspan ka = *k0, kb = *k0, kc = *k0;
    ka.over = 1; kb.over = 0; kc.over = 1;
    ka.dp = (int32_t *)lb_a + 256 + x0; kb.dp = (int32_t *)lb_b + 256 + x0; kc.dp = (int32_t *)lb_c + 256 + x0;
    ka.st = kb.st = kc.st = st_a + x0; ka.co = kb.co = kc.co = -1024;
    fn(&ka);
    ref(&kb);
    const int same = !memcmp(lb_a, lb_b, sizeof lb_a);
#if defined(__arm__)
    for (int i = 0; i < n; i++) lb_c[256 + x0 + i] = 0;
    memcpy(lb_d, lb_c, sizeof lb_d);
    fn(&kc);
    int drew = 0, as = 1;
    for (int i = 0; i < 768; i++) {
        const int in = i >= 256 && i < 512 && i - 256 >= x0 && i - 256 < x0 + n;
        drew |= in && lb_b[i] != 0xFFFFFF;
        as &= lb_c[i] == (in && lb_b[i] == 0xFFFFFF ? 0 : lb_b[i]);
    }
    *seen += drew; *blind += drew && as;
    if (!(drew && as) && memcmp(lb_c, lb_d, sizeof lb_d)) return 0; /* (neither the one nor the other) */
#else
    (void)lb_d; (void)kc; (void)seen; (void)blind;
#endif
    return same;
}

/* EXP-0118: the Z-buffered perspective spans (r3df_spw_arm.S and r3dx_spl_arm.S, \\z 1: depth, texel and, for the white class,
 * the write in one loop) against kern_body, bit for bit: every textured class, index width, mirrored and clamped axes, texture
 * sizes, with and without alpha-0 texels, constant and stepped depths up to the far plane, equal W, flat rows, hidden ends,
 * edge ranges, 1 to 255 pixels; the opaque ones over the clear plane too. And spans that are the two-pass kernels' (an end
 * state wanted, a depth shift, fractions below 1/4096, onlyTrans): those write the factor's end state, the one loop never */
static void spz_tests(void) {
    static uint32_t lutq[1024];
    long runs = 0, bad = 0, own = 0, taken = 0, over = 0, overBad = 0, seen = 0, blind = 0, nearer = 0;
    for (int i = 0; i < 64 * 64; i++) { t8[i] = (uint8_t)rnd(); t16[i] = (uint16_t)(rnd() & 1023); }
    for (int rep = 0; rep < 40000; rep++) {
        const int kb = rr(0, R3DF_KB_COUNT - 1), w16 = rnd() & 1, fl = rnd() % 3 == 0, trans = kb >= R3DF_KB_TRANS, opq = !trans && (rnd() & 1);
        const uint32_t F = r3df_ktab_flags[kb] | (fl ? R3DF_KF_FLIP : 0) | (w16 ? R3DF_KF_TEX16 : R3DF_KF_TEX8) | R3DF_KF_PERSP | R3DF_KF_NOEND |
            (opq ? R3DF_KF_OPAQUETEX : 0);
        for (int i = 0; i < 1024; i++) if (!(rep & 255) || (i & 63) == (rep & 63)) {
            lutk[i] = (rnd() & 0x3FFFF) | (rnd() % 3 == 0 ? 0u : !trans ? 0x3Fu : rnd() & 0x3F) << 18;
            lutq[i] = lutk[i] | 0xFC0000;
        }
        for (int i = 0; i < 1024; i++) if (!trans && (lutk[i] & 0xFC0000)) lutk[i] |= 0xFC0000;
        r3df_kspan ka, kc, k0s;
        do rand_span(&k0s, 1, F); while (rnd() % 4 && k0s.n > 40);
        if (rnd() % 3 == 0 && k0s.n > 4) { k0s.n = (uint32_t)rr(1, 4); k0s.e0 = rr(0, (int)k0s.n); k0s.e1 = rr(k0s.e0, (int)k0s.n); }
        const int n = (int)k0s.n, kind = rnd() % 8;
        if (opq) k0s.lut = lutq;
        k0s.flags = F; k0s.onlyTrans = 0; k0s.dlsh = 0;
        if (kb == R3DF_KB_WHITE) k0s.color = 0xFFFFFF;
        else if (!trans) k0s.color |= 0x3Fu << 18;
        else if (rnd() & 1) k0s.color = 0xFFFFFF;
        /* the depth at both ends, each the far plane or 0 at times */
        const int32_t z0 = rnd() % 16 == 0 ? 0xFFFFFF - rr(0, 2) : rnd() % 16 == 0 ? 0 : rr(0, 0xFFFFFF);
        const int32_t z1 = kind < 3 ? z0 : rnd() % 16 == 0 ? 0xFFFFFF - rr(0, 2) : rnd() % 16 == 0 ? 0 : rr(0, 0xFFFFFF);
        k0s.D = (uint32_t)z0 << 8; k0s.dD = n > 1 ? (uint32_t)(((int64_t)(z1 - z0) * 256 + (z1 >= z0 ? n - 2 : 2 - n)) / (n - 1)) : 0;
        if (kind == 0 || kind == 4) { /* equal W (kind 0: and one depth and T, a flat row) */
            const int W = rr(n, 256), k0 = rr(0, W - n);
            k0s.den = W; k0s.c = 256; k0s.dden = 0; k0s.q = (k0 << 8) / W; k0s.r = (k0 << 8) % W; k0s.m = 256 / W;
            if (!kind) k0s.dT = 0;
        }
        if (rnd() & 1) k0s.attrI = k0s.attr;
        const int lS = rr(0, 6), lT = rr(0, 6);
        k0s.maskS = (1u << lS) - 1; k0s.maskT = (1u << lT) - 1; k0s.shT = (uint32_t)lS;
        if (k0s.fbS) k0s.fbS = 1 << lS;
        if (k0s.fbT) k0s.fbT = 1 << lT;
        if (!k0s.loS) k0s.hiS = (int32_t)k0s.maskS;
        if (!k0s.loT) k0s.hiT = (int32_t)k0s.maskT;
        if (fl && (rnd() & 1)) { k0s.dS >>= 6; k0s.dT >>= 6; k0s.dS &= ~15; k0s.dT &= ~15; } /* (crosses no texture edge) */
        const int why = rnd() % 16;
        int mine = !fl && !(kind == 0 && ((kb == R3DF_KB_WHITE && !w16) || (kb == R3DF_KB_TRANS && !w16 && k0s.color == 0xFFFFFF)));
        if (why == 0) { k0s.flags &= ~R3DF_KF_NOEND; mine = 0; }
        else if (why == 1 && kb != R3DF_KB_WHITE) { k0s.S += rr(1, 15); mine = 0; }
        else if (why == 2 && kb != R3DF_KB_WHITE) { k0s.dS += rr(1, 15); mine = 0; }
        else if (why == 3) { k0s.onlyTrans = 1; mine = 0; }
        else if (why == 4) { k0s.dlsh = 4; mine = 0; }
        if (!trans && !k0s.onlyTrans && !k0s.dlsh && rnd() % 3 == 0) {
            /* over the clear plane; the loops without a test want both ends nearer than it */
            const uint32_t end = k0s.D + (uint32_t)(n - 1) * k0s.dD;
            const int near = mine && k0s.D < 0xFFFFFF00u && end < 0xFFFFFF00u;
            long s = 0, b = 0;
            if (!over_span(&k0s, r3df_ktab[kb][w16][1][fl], r3df_ktab_ref[kb][w16][1][fl], &s, &b) && overBad++ < 6)
                printf("  r3df spz: over the clear plane: class %d w16 %d flip %d n %d D %08X dD %d kind %d why %d: differs\n", kb, w16, fl, n, k0s.D, (int)k0s.dD, kind, why);
            over++; nearer += near;
            if (near) { seen += s; blind += b; }
            continue;
        }
        const int x0 = rr(0, 256 - n), far = rnd() & 1, a = rnd() & 1 ? 0 : rr(0, n), b = rnd() & 1 ? 0 : rr(0, n);
        for (int i = 0; i < 256; i++) {
            const int x = i - x0;
            const int32_t d = (int32_t)((k0s.D + k0s.dD * (uint32_t)(x < 0 ? 0 : x >= n ? n - 1 : x)) >> 8 << k0s.dlsh);
            lb_a[i] = (rnd() & 0x3FFFF) | (rnd() % 4 ? 0x3Fu : rnd() & 0x3F) << 18 | 0x4000000;
            if (rnd() % 8 == 0) lb_a[i] &= ~0xFC0000u;
            lb_a[256 + i] = (uint32_t)(x < a || x >= n - b ? d - (int32_t)(rnd() % 3) * 5 : far ? 0xFFFFFFF : d + rr(-1, 2));
            lb_a[512 + i] = (rnd() & 0x37FFF) & ~(rnd() & 1 ? 0x1000u : 0);
            if (rnd() % 4 == 0) lb_a[512 + i] = (lb_a[512 + i] & ~0xFC0u) | 0x1000 | k0s.polyId << 6;
        }
        memcpy(lb_b, lb_a, sizeof lb_a);
        ka = kc = k0s;
        ka.dp = (int32_t *)lb_a + 256 + x0; ka.st = st_a + x0;
        kc.dp = (int32_t *)lb_b + 256 + x0; kc.st = st_b + x0;
        pick_co(&ka, &kc, x0);
        r3df_ktab[kb][w16][1][fl](&ka);
        r3df_ktab_ref[kb][w16][1][fl](&kc);
        const int same = !memcmp(lb_a, lb_b, sizeof lb_a) && CB_SAME && ((k0s.flags & R3DF_KF_NOEND) ||
            (ka.D == kc.D && ka.q == kc.q && ka.r == kc.r && ka.den == kc.den && ka.c == kc.c && ka.S == kc.S && ka.T == kc.T));
        if (!same && bad++ < 6)
            printf("  r3df spz: class %d w16 %d flip %d opaque %d n %d e %d %d D %08X dD %d kind %d why %d: differs\n", kb, w16, fl, opq, n, k0s.e0, k0s.e1, k0s.D, (int)k0s.dD, kind, why);
        runs++;
        const int canMove = kc.q != k0s.q || kc.r != k0s.r || kc.den != k0s.den || kc.D != k0s.D;
        if (mine && canMove) { own++; taken += ka.q == k0s.q && ka.r == k0s.r && ka.den == k0s.den && ka.D == k0s.D; }
    }
    printf("  r3df spz: %ld Z spans of the textured classes, %ld of %ld in the one loop, %ld differ; %ld over the clear plane, %ld differ, %ld of %ld drawn without a depth test\n",
        runs, taken, own, bad, over, overBad, blind, seen);
    CHECK(bad == 0 && overBad == 0);
#if defined(__arm__)
    CHECK(own > 8000 && own == taken);
    CHECK(nearer > 1500 && seen > 1500 && blind == seen);
#endif
}

/* EXP-0118: the opaque polygons without a texture (r3dx_lin.c), one colour and Gouraud, linear spans; and k->over with them and
 * with the textured opaque classes' linear kernels */
static void opaque_tests(void) {
    long bad = 0, runs = 0, over = 0, overBad = 0, seen = 0, blind = 0, flatRuns = 0;
    for (int i = 0; i < 64 * 64; i++) { t8[i] = (uint8_t)rnd(); t16[i] = (uint16_t)(rnd() & 1023); }
    for (int rep = 0; rep < 24000; rep++) {
        const int tex = rnd() & 1, kb = tex ? rr(0, R3DF_KB_GOUR) : -1, w16 = rnd() & 1, gour = tex ? kb == R3DF_KB_GOUR : rnd() & 1;
        const uint32_t F = (tex ? r3df_ktab_flags[kb] | (w16 ? R3DF_KF_TEX16 : R3DF_KF_TEX8) : gour ? R3DF_KF_GOUR : 0) | R3DF_KF_NOEND;
        for (int i = 0; i < 1024; i++) if (!(rep & 255) || (i & 63) == (rep & 63)) lutk[i] = (rnd() & 0x3FFFF) | (rnd() % 3 ? 0xFC0000 : 0);
        for (int i = 0; i < 1024; i++) if (lutk[i] & 0xFC0000) lutk[i] |= 0xFC0000;
        r3df_kspan ka, kc, k0s;
        do rand_span(&k0s, 0, F); while (rnd() % 4 && k0s.n > 40);
        if (rnd() % 4 == 0 && k0s.n > 6) { k0s.n = (uint32_t)rr(1, 6); k0s.e0 = rr(0, (int)k0s.n); k0s.e1 = rr(k0s.e0, (int)k0s.n); }
        k0s.flags = F; k0s.onlyTrans = 0; k0s.dlsh = 0;
        k0s.color = kb == R3DF_KB_WHITE ? 0xFFFFFF : k0s.color | 0xFC0000;
        if (rnd() & 1) k0s.attrI = k0s.attr;
        if (rnd() % 8 == 0) { k0s.e0 -= rr(0, 3); k0s.e1 += rr(0, 3); }
        const int n = (int)k0s.n, x0 = rr(0, 256 - n);
        const int32_t z0 = rnd() % 16 == 0 ? 0xFFFFFF - rr(0, 2) : rr(0, 0xFFFFFF), z1 = rnd() & 1 ? z0 : rnd() % 16 == 0 ? 0xFFFFFF : rnd() % 16 == 0 ? 0 : rr(0, 0xFFFFFF);
        k0s.D = (uint32_t)z0 << 8; k0s.dD = n > 1 ? (uint32_t)(((int64_t)(z1 - z0) * 256 + (z1 >= z0 ? n - 2 : 2 - n)) / (n - 1)) : 0;
        const r3df_kernel_fn fn = tex ? r3df_ktab[kb][w16][0][0] : gour ? r3df_l_ogour : r3df_l_oflat;
        if (rnd() & 1) {
            const uint32_t end = k0s.D + (uint32_t)(n - 1) * k0s.dD;
            long s = 0, b = 0;
            if (!over_span(&k0s, fn, r3df_k_generic, &s, &b) && overBad++ < 6)
                printf("  r3df opaque: over the clear plane: tex %d class %d w16 %d gour %d n %d D %08X dD %d: differs\n", tex, kb, w16, gour, n, k0s.D, (int)k0s.dD);
            over++;
            if (k0s.D < 0xFFFFFF00u && end < 0xFFFFFF00u && (tex ? n > 4 : !gour && !k0s.dD)) { seen += s; blind += b; }
            continue;
        }
        const int why = rnd() % 16, a = rnd() & 1 ? 0 : rr(0, n), b = rnd() & 1 ? 0 : rr(0, n), far = rnd() & 1;
        if (why == 0) k0s.flags &= ~R3DF_KF_NOEND;
        else if (why == 1) k0s.onlyTrans = 1;
        else if (why == 2) k0s.dlsh = 4;
        for (int i = 0; i < 256; i++) {
            const int x = i - x0;
            const int32_t d = (int32_t)((k0s.D + k0s.dD * (uint32_t)(x < 0 ? 0 : x >= n ? n - 1 : x)) >> 8 << k0s.dlsh);
            lb_a[i] = rnd() & 0x7FFFFFF; lb_a[512 + i] = rnd() & 0x37FFF;
            lb_a[256 + i] = (uint32_t)(x < a || x >= n - b ? d - (int32_t)(rnd() % 3) * 5 : far ? 0xFFFFFFF : d + rr(-1, 2));
        }
        memcpy(lb_b, lb_a, sizeof lb_a);
        ka = kc = k0s;
        ka.dp = (int32_t *)lb_a + 256 + x0; ka.st = st_a + x0;
        kc.dp = (int32_t *)lb_b + 256 + x0; kc.st = st_b + x0;
        pick_co(&ka, &kc, x0);
        fn(&ka);
        r3df_k_generic(&kc);
        if ((memcmp(lb_a, lb_b, sizeof lb_a) || !CB_SAME) && bad++ < 6)
            printf("  r3df opaque: tex %d class %d w16 %d gour %d n %d e %d %d dD %d why %d: differs\n", tex, kb, w16, gour, n, k0s.e0, k0s.e1, (int)k0s.dD, why);
        runs++; flatRuns += !tex;
    }
    printf("  r3df opaque: %ld linear spans (%ld without a texture), %ld differ; %ld over the clear plane, %ld differ, %ld of %ld drawn without a depth test\n",
        runs, flatRuns, bad, over, overBad, blind, seen);
    CHECK(bad == 0 && overBad == 0 && flatRuns > 4000);
#if defined(__arm__)
    CHECK(seen > 4000 && blind == seen);
#endif
}

static void unflip_tests(void) {
    static uint32_t tab[2][1024]; /* (an opaque class never has a translucent texel) */
    long bad = 0, across = 0;
    for (int i = 0; i < 2048; i++) tab[i >> 10][i & 1023] = (rnd() & 0x3FFFF) | (rnd() % 4 == 0 ? 0u : i >> 10 ? rnd() & 0x3F : 0x3Fu) << 18;
    for (int rep = 0; rep < 20000; rep++) {
        const int kb = rr(0, R3DF_KB_COUNT - 1), w16 = rnd() & 1, trans = kb >= R3DF_KB_TRANS;
        const uint32_t F = r3df_ktab_flags[kb] | R3DF_KF_FLIP | (w16 ? R3DF_KF_TEX16 : R3DF_KF_TEX8) | R3DF_KF_PERSP | R3DF_KF_WBUF | R3DF_KF_NOEND;
        r3df_kspan ka, kc, k0s;
        rand_span(&k0s, 2, F);
        k0s.lut = tab[trans];
        const int W = rr(5, 255), k0 = rr(1, W - 4), n = rr(4, W - k0), w0 = rr(1, 0x3FFF);
        k0s.n = (uint32_t)n; k0s.e0 = 0; k0s.e1 = n; k0s.attrI = k0s.attr; k0s.flags = F; k0s.onlyTrans = 0;
        k0s.q = 256; k0s.r = 0; k0s.den = w0 * k0; k0s.dden = w0; k0s.m = 0; k0s.c = 0;
        k0s.D = (uint32_t)w0 << 8; k0s.dD = (uint32_t)-w0; k0s.dsh = k0s.dsk = 8; k0s.dlsh = 0;
        if (kb == R3DF_KB_WHITE) { k0s.color = 0xFFFFFF; k0s.dR = k0s.dG = k0s.dB = 0; }
        else if (!trans) k0s.color |= 0x3Fu << 18;
        const int32_t d = rr(1, 4096) << 4, edge = rr(-3, 3) * 64 * 65536; /* (S + 255 d < edge <= S + 256 d, or away from it) */
        const int32_t v = edge - 256 * d + (rnd() & 1 ? rr(0, d / 16 - 1) * 16 : rr(-8, 8) * d);
        if (rnd() & 1) { k0s.S = v; k0s.dS = d; } else { k0s.T = v; k0s.dT = d; }
        across += v + 255 * d < edge && v + 256 * d >= edge;
        const int x0 = rr(0, 256 - n);
        for (int i = 0; i < 256; i++) { lb_a[i] = rnd() & 0x7FFFFFF; lb_a[256 + i] = rnd() % 8 ? 0xFFFFFF : 0; lb_a[512 + i] = rnd() & 0x7FFF; }
        memcpy(lb_b, lb_a, sizeof lb_a);
        ka = kc = k0s;
        ka.dp = (int32_t *)lb_a + 256 + x0; ka.st = st_a + x0;
        kc.dp = (int32_t *)lb_b + 256 + x0; kc.st = st_b + x0;
        pick_co(&ka, &kc, x0);
        r3df_ktab[kb][w16][2][1](&ka);
        r3df_ktab_ref[kb][w16][2][1](&kc);
        if ((memcmp(lb_a, lb_b, sizeof lb_a) || !CB_SAME) && bad++ < 6) printf("  r3df unflip: class %d w16 %d n %d fb %d %d lo %d %d: differs\n", kb, w16, n, k0s.fbS, k0s.fbT, k0s.loS != 0, k0s.loT != 0);
    }
    printf("  r3df unflip: 20000 mirrored and clamped W spans with a far W of 0, %ld with a texture edge between factors 255 and 256; %ld differ\n", across, bad);
    CHECK(bad == 0 && across > 5000);
}

#if defined(__arm__)
/* EXP-0118: the palette rows' perspective factors (r3df_pal_q) against the division, every width with W pairs from equal
 * to 1:32767, a byte a pixel and nothing after the last one */
static void pal_q_call(const uint32_t *rcp, uint32_t n, uint32_t width, uint32_t w0, uint32_t w1, uint8_t *out) {
    register const uint32_t *r0 __asm__("r0") = rcp; register uint32_t r1 __asm__("r1") = n;
    register uint32_t r5 __asm__("r5") = width, r6 __asm__("r6") = w0; register uint32_t r12 __asm__("r12") = (uint32_t)out;
    register uint32_t r3 __asm__("r3") = w1;
    __asm__ volatile("push {r7, r11}\n mov r7, r3\n bl r3df_pal_q\n pop {r7, r11}\n"
        : "+r"(r0), "+r"(r1), "+r"(r5), "+r"(r6), "+r"(r12), "+r"(r3) : : "r2", "r8", "r9", "lr", "cc", "memory");
}
/* EXP-0118: the packed scan's spans of flat polygons (r3dx_sides.c) against r3df_scan_sides: 3 to 8 corners, crossed
 * quads, both windings, vertical, wide and one-row edges, equal W, one-texel polygons, spans of one pixel, ends off the
 * screen (refused by both), heights to 192 (more than one lot of rows) */
#include "r3df_scan_job.h"
static void sides_tests(void) {
    static scan_span sa[193], sb[193];
    static r3d_vertex v[8];
    int made = 0, refused = 0, bad = 0, one = 0;
    long rows = 0;
    {   /* (a frame of nothing: makes the reference's reciprocals) */
        static uint32_t layer[256 * 192];
        r3d_ctx e = { .fb = { layer }, .polys = polys, .verts = verts, .tex3D = tex, .pal3D = pal, .edgeColor = R.edge,
            .toonTable = R.toon, .clearDepth = 0x7fff };
        r3df_frame(&e, 0, 0);
    }
    for (int rep = 0; rep < 16000; rep++) {
        r3d_poly a = { 0 };
        r3d_ctx c = { .verts = v };
        r3df_poly p = { .p = &a, .ctx = &c };
        const int n = 3 + (int)(rnd() % (rep & 1 ? 2 : 6)), small = rnd() % 3, eq = rnd() % 4 == 0, flat = rnd() % 4 == 0;
        const int cx = rr(-2, 250), cy = rr(0, 170), wd = small ? rr(1, 24) : rr(1, 255), ht = small ? rr(1, 24) : rr(1, 191 - cy > 0 ? 191 - cy : 1);
        const uint32_t w = (uint32_t)rr(1, 32767), z = rnd() & 0xFFFFFF;
        /* corners on the box's outline, in order: up the left side, down the right one */
        const int right = 1 + (int)(rnd() % (unsigned)(n - 1));
        for (int i = 0; i < n; i++) {
            const int k = i < right ? i : i - right, m = i < right ? right : n - right, up = i >= right;
            int y = m > 1 ? ht * k / (m - 1) : rr(0, ht), x = rnd() & 1 ? 0 : rr(0, wd / 2);
            if (m > 1 && k && k < m - 1) y = rr(ht * (k - 1) / (m - 1), ht * (k + 1) / (m - 1));
            if (up) { y = ht - y; x = wd - x; }
            v[i].x = cx + x; v[i].y = cy + y;
            v[i].z = flat ? (int)z : rnd() % 3 ? (int)(rnd() & 0xFFFFFF) : (int)((z + (rnd() & 0xFFF)) & 0xFFFFFF);
            v[i].w = eq ? (int)w : rnd() % 3 ? rr(1, 32767) : (int)(w > 32000 ? w : w + rnd() % 700);
            v[i].s = (int16_t)rnd(); v[i].t = (int16_t)(rnd() & 1 ? rnd() : rnd() & 0x3FF);
        }
        a.size = (uint8_t)n; a.clockwise = rnd() & 1; a.wShift = 0;
        if (n == 4 && rnd() % 4 == 0) { r3d_vertex t = v[2]; v[2] = v[3]; v[3] = t; a.crossed = 1; }
        int lo = v[0].y, hi = v[0].y;
        for (int i = 1; i < n; i++) { if (v[i].y < lo) lo = v[i].y; if (v[i].y > hi) hi = v[i].y; }
        if (hi == lo || hi - lo > 192) continue;
        p.top = (int16_t)lo; p.bot = (int16_t)hi;
        const int single = rnd() & 1;
        memset(sa, 0xA5, sizeof sa); memset(sb, 0xA5, sizeof sb);
        const int ra = r3df_scan_sides_ref(sb, &p, single), rb = r3df_scan_sides_fast(sa, &p, single);
        if (ra) { made++; rows += hi - lo; for (int i = 0; i < hi - lo; i++) one += sb[i].width == 1; } else refused++;
        if ((ra != rb || (ra && memcmp(sa, sb, sizeof(scan_span) * (size_t)(hi - lo + 1)))) && bad++ < 4) {
            int i = 0;
            while (i < hi - lo && !memcmp(&sa[i], &sb[i], sizeof sa[0])) i++;
            printf("  r3df sides: %d corners, crossed %d, winding %d, returns %d not %d; row %d of %d: x %d %d w %d %d e %d %d %d %d z %X %X dz %X %X s %d %d %d %d W %d %d %d %d\n", n, a.crossed, a.clockwise, rb, ra, i, hi - lo,
                sa[i].x, sb[i].x, sa[i].width, sb[i].width, sa[i].e0, sb[i].e0, sa[i].e1, sb[i].e1, (unsigned)sa[i].z, (unsigned)sb[i].z, (unsigned)sa[i].dz, (unsigned)sb[i].dz,
                sa[i].s0, sb[i].s0, sa[i].s1, sb[i].s1, sa[i].w0, sb[i].w0, sa[i].w1, sb[i].w1);
        }
    }
    /* the tiles' depth profiles, against r3df_scan_profile */
    extern const scan_curve *r3df_scan_profile_ref(void *m, uint32_t **cursor, uint32_t *end, const r3d_vertex *l,
        const r3d_vertex *b, int w0, int w1, int h, int isolated);
    extern unsigned r3df_pal_pack_arm(const uint32_t *, uint32_t *, uint32_t *, uint32_t *);
    scan_curve_key *const keys = SCAN_CURVES;
    static uint32_t ca[192 * 7 + 16] __attribute__((aligned(32))), cb[192 * 7 + 16];
    int pbad = 0, prof = 0;
    for (int rep = 0; rep < 6000; rep++) {
        r3d_vertex l = { .y = rr(0, 191), .z = (int)(rnd() & 0xFFFFFF) }, b = { .z = rnd() % 5 ? (int)(rnd() & 0xFFFFFF) : l.z };
        const int h = rep < 192 ? rep + 1 : rr(1, rep & 1 ? 20 : 192), iso = rnd() & 1, w0 = rnd() % 8 ? rr(1, 32767) : rr(1, 3);
        const int w1 = rnd() % 4 == 0 ? w0 : rnd() % 8 ? rr(1, 32767) : rr(1, 3);
        if (w0 == w1 && !(w0 & 0xFE)) continue;
        memset(ca, 0x5A, sizeof ca); memset(keys, 0, 64 * sizeof *keys);
        uint32_t *at = ca + rr(0, 7), *was = at, *bt = cb;
        const scan_curve *x = r3df_scan_profile_fast(&at, ca + 192 * 7 + 16, &l, &b, w0, w1, h, iso);
        const scan_curve *y = r3df_scan_profile_ref(NULL, &bt, cb + 192 * 7 + 16, &l, &b, w0, w1, h, 1);
        const int words = h * (iso ? 7 : 2);
        if (!x || !y || (const uint32_t *)(const void *)x != was || memcmp(x, y, (size_t)h * 8) ||
            at != (const uint32_t *)(const void *)x + words || ((const uint32_t *)(const void *)x)[2 * h] != 0x5A5A5A5A) pbad++;
        /* found again, unless it is an isolated tile's; refused when the scratch is full */
        uint32_t *at2 = at;
        if (!iso && (r3df_scan_profile_fast(&at2, ca + 192 * 7 + 16, &l, &b, w0, w1, h, 0) != x || at2 != at)) pbad++;
        memset(keys, 0, 64 * sizeof *keys);
        at2 = was;
        if (r3df_scan_profile_fast(&at2, was + words - 1, &l, &b, w0, w1, h, iso) || at2 != was) pbad++;
        prof++;
    }
    /* a row's tokens, its masks and whether a pixel is untouched */
    extern unsigned r3df_pal_pack_lcd_flat_arm(const uint32_t *, uint32_t *, uint32_t *, uint32_t *, uint32_t *, const uint16_t *);
    static uint16_t test_lut[1024];
    for (int i = 0; i < 1024; i++) test_lut[i] = (uint16_t)((i * 37 + 13) ^ (i << 7));
    int kbad = 0;
    for (int rep = 0; rep < 3000; rep++) {
        static uint32_t z[256], ta[130], tb[128], fa[130], fb[128];
        const int kind = rep % 5;
        for (int i = 0; i < 256; i++) {
            z[i] = kind == 0 ? rnd() & 0x7FFFFFFF : kind == 1 ? rnd() : kind == 2 ? rnd() & 0xFFFFF1FF : 0xFFFFF000u | (rnd() & 0x7FF);
            if (kind == 4 && rnd() % 100 == 0) z[i] |= 0xFFFFF800u;
            if (kind == 0 && rep % 10 == 0 && i == (rep / 10 * 7) % 256) z[i] = 0xFFFFF800u | (rnd() & 0x7FF);
        }
        uint32_t na = 5, ea = 5, nb = 0, eb = 0, any = 0;
        memset(ta, 0x33, sizeof ta);
        memset(fa, 0x44, sizeof fa);
        for (int i = 0; i < 256; i++) {
            if (z[i] & 512) nb |= 1u << (i >> 3);
            if (z[i] & 1024) eb |= 1u << (i >> 3);
            any |= z[i] >= 0xFFFFF800u;
            uint32_t t = z[i] & 1023;
            if (!(i & 1)) { tb[i / 2] = t; fb[i / 2] = test_lut[t]; }
            else { tb[i / 2] |= t << 16; fb[i / 2] |= (uint32_t)test_lut[t] << 16; }
        }
        const unsigned got = r3df_pal_pack_arm(z, ta, &na, &ea);
        if (!got != !any || na != nb || ea != eb || memcmp(ta, tb, sizeof tb) || ta[128] != 0x33333333) kbad++;
        na = 7; ea = 7; memset(ta, 0x33, sizeof ta);
        const unsigned gotf = r3df_pal_pack_lcd_flat_arm(z, ta, &na, &ea, fa, test_lut);
        if (!gotf != !any || na != nb || ea != eb || memcmp(ta, tb, sizeof tb) || memcmp(fa, fb, sizeof fb) ||
            ta[128] != 0x33333333 || fa[128] != 0x44444444) kbad++;
    }
    /* Fused 4-row pack + transposed RGB565 emit for turn=1 */
    extern unsigned r3df_pal_pack_lcd_turn_arm(const uint32_t *, uint32_t *, uint32_t *, uint32_t *, uint32_t *, int, const uint16_t *);
    int tbad = 0;
    for (int rep = 0; rep < 600; rep++) {
        static uint32_t z4[4][256], t4a[4][128], t4b[4][128];
        static uint32_t lcdA[256 * 120], lcdB[256 * 120];
        const int pitchW = rep % 3 == 0 ? 120 : rep % 3 == 1 ? 96 : 2; /* words per column (240/192/4 halfwords) */
        const int pitchB = pitchW * 4;
        uint32_t nza[4] = { 5, 5, 5, 5 }, eda[4] = { 5, 5, 5, 5 }, nzb[4] = { 0 }, edb[4] = { 0 };
        unsigned anyB = 0;
        for (int r = 0; r < 4; r++) {
            const int kind = (rep + r) % 5;
            for (int i = 0; i < 256; i++) {
                uint32_t v = kind == 0 ? rnd() & 0x7FFFFFFF : kind == 1 ? rnd() : kind == 2 ? rnd() & 0xFFFFF1FF : 0xFFFFF000u | (rnd() & 0x7FF);
                if (kind == 4 && rnd() % 100 == 0) v |= 0xFFFFF800u;
                if (kind == 0 && rep % 10 == 0 && i == (rep / 10 * 7 + r * 31) % 256) v = 0xFFFFF800u | (rnd() & 0x7FF);
                z4[r][i] = v;
                if (v & 512) nzb[r] |= 1u << (i >> 3);
                if (v & 1024) edb[r] |= 1u << (i >> 3);
                if (v >= 0xFFFFF800u) anyB |= 1u << r;
                uint32_t t = v & 1023;
                if (!(i & 1)) t4b[r][i / 2] = t; else t4b[r][i / 2] |= t << 16;
            }
        }
        for (int c = 0; c < 256; c++) {
            lcdB[c * pitchW + 0] = test_lut[z4[3][c] & 1023] | ((uint32_t)test_lut[z4[2][c] & 1023] << 16);
            lcdB[c * pitchW + 1] = test_lut[z4[1][c] & 1023] | ((uint32_t)test_lut[z4[0][c] & 1023] << 16);
        }
        memset(t4a, 0x33, sizeof t4a);
        memset(lcdA, 0x55, sizeof lcdA);
        const unsigned anyA = r3df_pal_pack_lcd_turn_arm(z4[0], t4a[0], nza, eda, lcdA, pitchB, test_lut);
        int ok = anyA == anyB && !memcmp(nza, nzb, sizeof nzb) && !memcmp(eda, edb, sizeof edb) && !memcmp(t4a, t4b, sizeof t4b);
        for (int c = 0; ok && c < 256; c++)
            ok = lcdA[c * pitchW] == lcdB[c * pitchW] && lcdA[c * pitchW + 1] == lcdB[c * pitchW + 1];
        if (!ok) tbad++;
    }
    printf("  r3df sides: %d depth profiles, %d differ; 3000 token rows, %d differ; 600 turn=1 bands, %d differ\n", prof, pbad, kbad, tbad);
    CHECK(pbad == 0 && kbad == 0 && tbad == 0);
    printf("  r3df sides: %d polygons, %ld rows (%d of one pixel), %d more refused; %d differ\n", made, rows, one, refused, bad);
    CHECK(bad == 0 && made > 3000 && refused > 100);
}

static void pal_q_tests(void) {
    static uint32_t rc[513];
    for (uint32_t d = 0; d <= 512; d++) rc[d] = d < 2 ? 0xFFFFFFFFu : 0xFFFFFFFFu / d;
    int spans = 0, bad = 0;
    for (int rep = 0; rep < 9000; rep++) {
        const uint32_t width = rep < 512 ? (uint32_t)(1 + rep % 256) : (uint32_t)rr(1, rep & 1 ? 24 : 256), n = rnd() & 1 ? width : (uint32_t)rr(1, (int)width);
        const int kind = rep % 6;
        uint32_t w0 = (uint32_t)rr(1, 32767), w1 = kind == 0 ? w0 : kind == 1 ? (uint32_t)rr(1, 32767) : kind == 2 ? 1 :
            kind == 3 ? w0 + w0 / 40 : kind == 4 ? w0 - w0 / 50 : (w0 + 32767) / 2;
        if (kind == 2) { w1 = (uint32_t)rr(1, 40); w0 = 32767 - (uint32_t)rr(0, 40); if (rnd() & 1) { uint32_t t = w0; w0 = w1; w1 = t; } }
        if (w1 > 32767) w1 = 32767;
        uint8_t q[264];
        memset(q, 0xA5, sizeof q);
        pal_q_call(rc, n, width, w0, w1, q);
        for (uint32_t i = 0; i < n; i++) {
            const uint32_t want = w0 == w1 ? (i * ((rc[width] >> 8) + 1)) >> 16 : (uint32_t)(((uint64_t)256 * i * w0) / ((uint64_t)(width - i) * w1 + (uint64_t)i * w0));
            if (q[i] != want && bad++ < 4) printf("  r3df pal q: width %u w %u %u pixel %u: %u, not %u\n", (unsigned)width, (unsigned)w0, (unsigned)w1, (unsigned)i, q[i], (unsigned)want);
        }
        if (q[n] != 0xA5 && bad++ < 4) printf("  r3df pal q: width %u: written past pixel %u\n", (unsigned)width, (unsigned)n);
        spans++;
    }
    printf("  r3df pal q: %d spans' perspective factors, %d differ\n", spans, bad);
    CHECK(bad == 0);
}
#endif

/* EXP-0118: Gouraud-translucent and toon spans (r3dx_vcol.c) against the generic kernel, bit for bit: both index widths,
 * mirrored and clamped spans, translucent and opaque polygons, the depth written or not, the polygon's alpha, edge
 * segments, over opaque, translucent (the same polygon ID among them) and empty pixels, 1 to 255 pixels wide; and spans
 * that are not theirs (no blending, translucent pixels only, a depth shift left of 12) */
extern uint32_t r3df_toon6[32];
static void vcol_tests(void) {
    uint32_t keep[32];
    memcpy(keep, r3df_toon6, sizeof keep);
    for (int i = 0; i < 32; i++) r3df_toon6[i] = rnd() & 0xFFFFFF;
    int runs = 0, bad = 0, narrow[5] = { 0 };
    for (int rep = 0; rep < 24000; rep++) {
        const int trans = rnd() & 1, toon = rnd() & 1, gour = !toon || (rnd() & 1);
        uint32_t F = R3DF_KF_PERSP | R3DF_KF_WBUF | R3DF_KF_NOEND | (rnd() & 1 ? R3DF_KF_TEX8 : R3DF_KF_TEX16) | (toon ? R3DF_KF_TOON : 0) |
            (gour ? R3DF_KF_GOUR : 0) | (trans ? R3DF_KF_TRANS : 0) | (rnd() % 8 ? R3DF_KF_BLEND : 0) | (trans && (rnd() & 1) ? R3DF_KF_NEWD : 0) |
            (rnd() % 3 == 0 ? R3DF_KF_FLIP : 0);
        for (int i = 0; i < 1024; i++) if (!(rep & 255) || (i & 63) == (rep & 63)) lutk[i] = rnd() & 0x3FFFF;
        for (int i = 0; i < 1024; i++) lutk[i] = (lutk[i] & 0x3FFFF) | (i % 5 ? 0x3Fu : trans ? (uint32_t)(i * 7 + rep) & 0x3F : 0) << 18;
        r3df_kspan ka, kc;
        rand_span(&ka, 2, F);
        if (rnd() % 3 == 0 && ka.n > 4) { ka.n = (uint32_t)rr(1, 4); ka.e0 = rr(0, (int)ka.n); ka.e1 = rr(ka.e0, (int)ka.n); }
        ka.flags = F;
        if (!trans) ka.color |= 0x3Fu << 18;
        shift12(&ka);
        if (rnd() % 32 == 0) ka.dlsh = 12;
        if (rnd() & 1) ka.attr = ka.attrI;
        const int n = (int)ka.n, x0 = rr(0, 256 - n), far = rnd() & 1;
        narrow[n < 5 ? n - 1 : 4]++;
        for (int i = 0; i < 256; i++) {
            lb_a[i] = (rnd() & 0x3FFFF) | (rnd() % 4 ? 0x3Fu : rnd() & 0x3F) << 18 | 0x4000000;
            if (rnd() % 8 == 0) lb_a[i] &= ~0xFC0000u;
            lb_a[256 + i] = far ? 0xFFFFFFF : rnd() & 0xFFFFFF;
            lb_a[512 + i] = (rnd() & 0x37FFF) & ~(rnd() & 1 ? 0x1000u : 0);
            if (rnd() % 4 == 0) lb_a[512 + i] = (lb_a[512 + i] & ~0xFC0u) | 0x1000 | ka.polyId << 6;
        }
        memcpy(lb_b, lb_a, sizeof lb_a);
        kc = ka;
        ka.dp = (int32_t *)lb_a + 256 + x0; ka.st = st_a + x0;
        kc.dp = (int32_t *)lb_b + 256 + x0; kc.st = st_b + x0;
        pick_co(&ka, &kc, x0);
        const uint32_t color = ka.color;
        r3df_k_vcol_w(&ka);
        r3df_k_generic(&kc);
        if ((memcmp(lb_a, lb_b, sizeof lb_a) || !CB_SAME || ka.color != color || ka.n != kc.n || ka.dp - (int32_t *)lb_a != kc.dp - (int32_t *)lb_b) && bad++ < 4)
            printf("  r3df vcol: flags %06X n %d e %d %d dlsh %d colour %06X: differs\n", F, n, ka.e0, ka.e1, ka.dlsh, color);
        runs++;
    }
    memcpy(r3df_toon6, keep, sizeof keep);
    printf("  r3df vcol: %d Gouraud-translucent and toon W spans (1 pixel %d, 2 %d, 3 %d, 4 %d, wider %d), %d differ from the generic kernel\n",
        runs, narrow[0], narrow[1], narrow[2], narrow[3], narrow[4], bad);
    CHECK(bad == 0);
}

/* EXP-0118: a texture is hashed again only when one of its VRAM slots can have changed (r3dx_texgen.c). Random textures of
 * every format over the banks as Memory lays them out, some over a slot's end or an unmapped slot; between the frames banks
 * are taken away, written and put back (the count goes up), swapped, or left alone; every answer against the hash of the
 * bytes. Without counts every texture with a mapped slot is hashed as before */
uint32_t r3df_source_hash_ref(const r3d_ctx *c, const r3d_poly *p, const r3df_tex *e);
/* EXP-0118: textures without a palette kept as indices (r3df_index_colours): every texel, through the entry's table, against
 * r3df_tex_read_vram. Direct colour of 1 to 4,096 colours about the counts where the kind changes (256 and 2,048, or half
 * the texels), with and without transparent texels, whose 32,768 colours are all one; and textures of every format that
 * lie across two slots of VRAM (read texel by texel, then indexed), one of them unmapped at times */
static void index_tests(void) {
    static uint8_t slot[3][0x20000], palette[6][0x4000];
    uint8_t *tex[4] = { slot[0], slot[1], slot[2], NULL }, *pal[6];
    static r3df_out out;
    r3d_ctx c;
    memset(&c, 0, sizeof c);
    for (int i = 0; i < 6; i++) { pal[i] = palette[i]; for (int j = 0; j < 0x4000; j += 4) *(uint32_t *)(palette[i] + j) = rnd(); }
    c.tex3D = tex; c.pal3D = pal; c.out = &out;
    const struct r3df_vram was = r3df_vram;
    r3df_vram.banks = NULL; r3df_vram.gen = NULL;
    const int opened = !r3df_ready();
    if (opened) r3df_open(R3DF_ARENA_DEFAULT);
    r3df_invalidate();
    static const int counts[] = { 1, 2, 17, 255, 256, 257, 300, 1023, 1024, 2047, 2048, 2049, 4096 };
    long wrong = 0, texels = 0, kinds[4] = { 0 }, across = 0, kindBad = 0, room = 0;
    for (int rep = 0; rep < 700; rep++) {
        r3d_poly p;
        memset(&p, 0, sizeof p);
        const int straddle = rep % 3 == 0;
        p.sizeS = (uint16_t)(8 << rnd() % 6); p.sizeT = (uint16_t)(8 << rnd() % 6);
        const uint32_t n = (uint32_t)p.sizeS * p.sizeT;
        p.textureFmt = (uint8_t)(straddle ? 1 + rnd() % 7 : 7);
        p.transparent0 = rnd() & 1; p.paletteAddr = (rnd() % 5) * 0x4000 + (rnd() & 0xFF0);
        p.repeatS = p.repeatT = 1;
        int want = -1;
        if (straddle) {
            static const uint8_t bpp[8] = { 0, 8, 2, 4, 8, 2, 8, 16 };
            const uint32_t len = n * bpp[p.textureFmt] / 8;
            p.textureAddr = (uint32_t)(1 + rnd() % 2) * 0x20000 - (len / 2 & ~7u);
            tex[2] = rnd() % 4 ? slot[2] : NULL;
            for (int i = 0; i < 0x20000; i += 4) { const uint32_t v = rnd(); *(uint32_t *)(slot[0] + i) = v; *(uint32_t *)(slot[1] + i) = rnd() & 0x83FF83FF; *(uint32_t *)(slot[2] + i) = v ^ 0x5A; }
            across++;
        }
        else {
            const int nc = counts[rnd() % (sizeof counts / sizeof *counts)], holes = rnd() & 1;
            uint16_t *const t = (uint16_t *)slot[0];
            for (uint32_t i = 0; i < n; i++) {
                const uint32_t k = i < (uint32_t)nc ? i : rnd() % (uint32_t)nc; /* (every colour there, if there is room) */
                t[i] = holes && k == 0 ? (uint16_t)(rnd() & 0x7FFF) : (uint16_t)(0x8000 | (k * 2657u & 0x7FFF));
            }
            const uint32_t have = (uint32_t)nc < n ? (uint32_t)nc : n, most = n / 2 <= 256 ? 256 : n / 2 < 2048 ? n / 2 : 2048;
            want = have <= 256 ? R3DF_TEX_IDX8 : have <= most ? R3DF_TEX_IDX16 : R3DF_TEX_RAW32;
        }
        r3df_invalidate();
        r3df_tex_frame_open(&c);
        const r3df_tex *const e = r3df_tex_get(&c, &p);
        if (!e) { wrong++; continue; }
        /* (what the next texture gets starts behind this one) */
        r3d_poly q = p; q.sizeS = q.sizeT = 8; q.textureFmt = 4; q.textureAddr = 0; q.paletteAddr = 0;
        const r3df_tex *const f = r3df_tex_get(&c, &q);
        const uint8_t *const end = (const uint8_t *)e->data + (e->kind == R3DF_TEX_IDX8 ? n + 1024 : e->kind == R3DF_TEX_IDX16 ? n * 2 : n * 4);
        if (!f || (const uint8_t *)f->data < end) room++;
        kinds[e->kind]++;
        if (want >= 0 && e->kind != want) kindBad++;
        int opaque = 1;
        for (uint32_t i = 0; i < n; i++) {
            const uint32_t v = r3df_tex_read_vram(&c, &p, (int)(i % p.sizeS), (int)(i / p.sizeS));
            const uint32_t x = e->kind == R3DF_TEX_IDX8 ? e->lut[((const uint8_t *)e->data)[i]] :
                e->kind == R3DF_TEX_IDX16 ? e->lut[((const uint16_t *)e->data)[i]] : ((const uint32_t *)e->data)[i];
            if (x >> 18 != v >> 18 || (v >> 18 && x != v) || (e->kind == R3DF_TEX_IDX8 && e->lutN && ((const uint8_t *)e->data)[i] >= e->lutN)) wrong++;
            opaque &= v >> 18 == 63;
        }
        if (e->opaque && !opaque) wrong++;
        texels += n;
    }
    printf("  r3df index: 700 textures, %ld across two slots, %ld texels: %ld as 8-bit indices, %ld as 16-bit ones, %ld as words; %ld texels wrong, %ld kinds, %ld without their room\n",
        across, texels, kinds[R3DF_TEX_IDX8], kinds[R3DF_TEX_IDX16], kinds[R3DF_TEX_RAW32], wrong, kindBad, room);
    CHECK(wrong == 0 && kindBad == 0 && room == 0 && kinds[R3DF_TEX_IDX8] > 100 && kinds[R3DF_TEX_IDX16] > 50 && kinds[R3DF_TEX_RAW32] > 50);
    r3df_invalidate();
    if (opened) r3df_close();
    r3df_vram = was;
}

static void texgen_tests(void) {
    static uint8_t bank[0x98000];
    static const uint32_t at[7] = { 0, 0x20000, 0x40000, 0x60000, 0x80000, 0x90000, 0x94000 };
    static r3df_out out;
    uint32_t gen[9] = { 0 };
    uint8_t *tex[4], *pal[6];
    r3d_ctx c;
    r3d_poly p[24];
    long lookups = 0, wrong = 0, stale = 0, changes = 0, sames = 0, notSames = 0;
    memset(&c, 0, sizeof c); memset(p, 0, sizeof p);
    c.tex3D = tex; c.pal3D = pal; c.out = &out; r3df_vram.banks = bank; r3df_vram.gen = gen;
    for (uint32_t i = 0; i < sizeof bank; i += 4) *(uint32_t *)(bank + i) = rnd();
    for (int i = 0; i < 4; i++) tex[i] = bank + at[i];
    for (int i = 0; i < 4; i++) pal[i] = bank + at[4] + i * 0x4000;
    pal[4] = bank + at[5]; pal[5] = bank + at[6];
    for (int i = 0; i < 24; i++) {
        p[i].textureFmt = (uint8_t)(1 + i % 7);
        p[i].sizeS = (uint16_t)(8 << rnd() % 4); p[i].sizeT = (uint16_t)(8 << rnd() % 4);
        p[i].textureAddr = p[i].textureFmt == 5 ? (rnd() % 2 * 0x40000) + (rnd() & 0xFFF8) : rnd() % 4 == 0 ? (1 + rnd() % 3) * 0x20000 - 64 : rnd() & 0x7FFF8;
        p[i].paletteAddr = rnd() % 4 == 0 ? (1 + rnd() % 5) * 0x4000 - 16 : rnd() & 0x17FF0;
        p[i].repeatS = p[i].repeatT = 1;
    }
    const int opened = !r3df_ready();
    if (opened) r3df_open(R3DF_ARENA_DEFAULT);
    r3df_invalidate();
    const uint32_t known0 = r3df_texknown[0];
    uint32_t knownIn = 0;
    for (int f = 0; f < 3000; f++) {
        const int what = rnd() % 8, b = rnd() % 7;
        if (f == 2000) knownIn = r3df_texknown[0] - known0;
        if (f >= 2000) r3df_vram.gen = 0; /* (no counts from here on; the bytes change without a word) */
        if (what == 0 || f >= 2000) { /* a bank written: only possible while it is mapped elsewhere */
            for (int i = 0; i < 64; i++) *(uint32_t *)(bank + at[b] + (rnd() % ((b < 4 ? 0x20000u : b < 5 ? 0x10000u : 0x4000u) >> 2)) * 4) = rnd();
            if (rnd() & 1) memset(bank + at[b], (int)rnd(), 0x4000);
            gen[b] += 2; changes++;
        }
        else if (what == 1) { gen[b] += 2; changes++; } /* remapped, the same bytes */
        else if (what == 2) { /* two slots swapped, or one unmapped */
            if (rnd() & 1) { const int i = rnd() % 4, j = rnd() % 4; uint8_t *t = tex[i]; tex[i] = tex[j]; tex[j] = t; gen[i]++; gen[j]++; }
            else { const int i = rnd() % 4; tex[i] = tex[i] ? 0 : bank + at[i]; gen[i]++; }
            changes++;
        }
        r3df_tex_frame_open(&c);
        uint32_t usedNow = 0;
        for (int n = 0; n < 12; n++) {
            const int qi = rnd() % 24;
            const r3d_poly *q = &p[qi];
            usedNow |= 1u << qi;
            const r3df_tex *e = r3df_tex_get(&c, q);
            lookups++;
            if (e && e->hash != r3df_source_hash_ref(&c, q, e) && wrong++ < 4)
                printf("  r3df texgen: frame %d format %d at %05X / %05X: the hash is not the bytes'\n", f, q->textureFmt, q->textureAddr, q->paletteAddr);
        }
        if (rnd() % 4 == 0) { /* the frame drawn before, asked for again after a change or none */
            if (rnd() & 1) { for (uint32_t i = rnd() % 0x400; i < 0x4000; i += 0x400) bank[at[b] + i] ^= 0x5A; gen[b] += 2; changes++; }
            const uint32_t used = usedNow; /* the frame's textures */
            const int same = r3df_same_textures_now(&c);
            int is = 1;
            for (int i = 0; i < 24; i++) if (used >> i & 1) {
                const r3df_tex *e = r3df_tex_get(&c, &p[i]); /* (this frame's entries come back unchecked) */
                if (e && e->hash != r3df_source_hash_ref(&c, &p[i], e)) is = 0;
            }
            if (same && !is) stale++;
            if (rnd() & 1) { /* the same question with every texture hashed (this makes every slot new for the next frame) */
                const uint32_t *g = r3df_vram.gen;
                r3df_vram.gen = 0;
                if (r3df_same_textures_now(&c) != same) stale++;
                r3df_vram.gen = g;
            }
            sames += same; notSames += !same;
        }
    }
    printf("  r3df texgen: %ld lookups, %ld mapping changes, %u textures not hashed again with the counts, %u without; %ld wrong;"
        " frames asked for again: %ld the same, %ld not, %ld of the answers wrong\n",
        lookups, changes, knownIn, r3df_texknown[0] - known0 - knownIn, wrong, sames, notSames, stale);
    CHECK(wrong == 0 && stale == 0);
    CHECK(knownIn > 5000 && sames > 100 && notSames > 30);
    r3df_invalidate();
    if (opened) r3df_close();
}

#if defined(__arm__)
/* EXP-0118: the texel pass (r3df_arm.S P2A, P2AF) against its definition in C: lists of 1 to 256 pixels with gaps, every
 * texture size of up to 64 K texels, each axis repeated, mirrored or clamped (for the plain loops: repeated), starts up
 * to the ends of the 16-bit range on both sides, all eight loops; the lists, the depth words and what follows them */
typedef void (*p2a_fn)(const r3df_kspan *, uint32_t *, int);
#define TX(n) void r3df_p2a_##n##_arm(const r3df_kspan *, uint32_t *, int), r3df_p2a_##n##f_arm(const r3df_kspan *, uint32_t *, int);
TX(o8) TX(o16) TX(t8) TX(t16)
static int32_t texel_axis(int32_t v, int32_t fb, int32_t lo, int32_t hi, uint32_t mask) {
    v >>= 16;
    if (v & fb) v = ~v;
    v = v < lo ? lo : v > hi ? hi : v;
    return v & (int32_t)mask;
}
static void texel_tests(void) {
    static const p2a_fn fn[2][4] = { { r3df_p2a_o8_arm, r3df_p2a_o16_arm, r3df_p2a_t8_arm, r3df_p2a_t16_arm },
                                     { r3df_p2a_o8f_arm, r3df_p2a_o16f_arm, r3df_p2a_t8f_arm, r3df_p2a_t16f_arm } };
    static uint8_t x8[65536]; static uint16_t x16[65536]; static uint32_t lut[1024], la[260 * 3], lb[260 * 3], da[260], db[260];
    long runs = 0, bad = 0, px[3] = { 0, 0, 0 }, changed = 0;
    for (int i = 0; i < 65536; i++) { x8[i] = (uint8_t)rnd(); x16[i] = (uint16_t)(rnd() & 1023); }
    for (int i = 0; i < 1024; i++) lut[i] = (rnd() & 0x3FFFF) | (rnd() % 4 ? 0x3Fu << 18 : 0);
    for (int rep = 0; rep < 60000; rep++) {
        const int w = rep & 3, flip = rep % 12 >= 4, lS = rr(3, 10), lT = rr(3, 16 - lS < 10 ? 16 - lS : 10), far = rnd() % 8 == 0;
        const int n = rnd() % 16 == 0 ? 256 : rnd() % 4 ? rr(1, 40) : rr(1, 4);
        const int mS = flip ? (int)(rnd() % 3) : 0, mT = flip ? (int)(rnd() % 3) : 0; /* repeated, mirrored, clamped */
        r3df_kspan k; memset(&k, 0, sizeof k);
        k.tex8 = x8; k.tex16 = x16; k.lut = lut; k.shT = (uint32_t)lS; k.maskS = (1u << lS) - 1; k.maskT = (1u << lT) - 1;
        k.fbS = mS == 1 ? 1 << lS : 0; k.loS = mS == 2 ? 0 : INT32_MIN; k.hiS = mS == 2 ? (int32_t)k.maskS : INT32_MAX;
        k.fbT = mT == 1 ? 1 << lT : 0; k.loT = mT == 2 ? 0 : INT32_MIN; k.hiT = mT == 2 ? (int32_t)k.maskT : INT32_MAX;
        k.S = far ? (int32_t)(rnd() ^ rnd() << 16) : rr(-(3 << lS), 3 << lS) * 65536 + (int32_t)(rnd() & 0xFFFF);
        k.T = far ? (int32_t)(rnd() ^ rnd() << 16) : rr(-(3 << lT), 3 << lT) * 65536 + (int32_t)(rnd() & 0xFFFF);
        k.dS = rnd() & 1 ? rr(-3000, 3000) : rr(-200000, 200000); k.dT = rnd() & 1 ? rr(-3000, 3000) : rr(-200000, 200000);
        if (rnd() % 8 == 0) { k.S &= ~0xFFFF; k.dS = rr(-2, 2) * 65536; k.T &= ~0xFFFF; k.dT = rr(-2, 2) * 65536; } /* (on the texels' edges) */
        uint32_t u = (uint32_t)rr(0, 40);
        for (int i = 0; i < 260; i++) {
            la[i * 3] = u; la[i * 3 + 1] = (uint32_t)(uintptr_t)&da[i]; la[i * 3 + 2] = rnd() & 0xFFFFFF; da[i] = rnd();
            u += rnd() % 3 ? 1 : (uint32_t)rr(0, 6);
        }
        memcpy(lb, la, sizeof lb); memcpy(db, da, sizeof db);
        for (int i = 0; i < n; i++) {
            const int32_t s = (int32_t)((uint32_t)k.S + (uint32_t)k.dS * lb[i * 3]), t = (int32_t)((uint32_t)k.T + (uint32_t)k.dT * lb[i * 3]);
            const int32_t a = texel_axis(s, k.fbS, k.loS, k.hiS, k.maskS), b = texel_axis(t, k.fbT, k.loT, k.hiT, k.maskT);
            const uint32_t x = lut[w & 1 ? x16[a + (b << lS)] : x8[a + (b << lS)]];
            changed += a != ((s >> 16) & (int32_t)k.maskS) || b != ((t >> 16) & (int32_t)k.maskT);
            if (w >= 2) lb[i * 3] = x;
            else { if (x & 0xFC0000) db[i] = lb[i * 3 + 2]; lb[i * 3 + 2] = x; }
            px[flip ? 1 + (mS == 2 || mT == 2) : 0]++;
        }
        const r3df_kspan k0 = k;
        fn[flip][w](&k, la, n);
        runs++;
        if ((memcmp(&k, &k0, sizeof k) || memcmp(la, lb, sizeof la) || memcmp(da, db, sizeof da)) && bad++ < 4)
            printf("  r3df texels: loop %d%s, %d pixels, modes %d %d, size %d x %d: differs\n", w, flip ? " flip" : "", n, mS, mT, 1 << lS, 1 << lT);
    }
    printf("  r3df texels: %ld lists, %ld differ; pixels: plain loops %ld, mirrored %ld, clamped %ld (%ld mirrored or held at an edge)\n",
        runs, bad, px[0], px[1], px[2], changed);
    CHECK(bad == 0);
    CHECK(px[0] > 100000 && px[1] > 100000 && px[2] > 100000 && changed > 200000);
}
#endif

#if defined(__arm__)
/* EXP-0118: the Gouraud colour pass (r3df_arm.S r3df_p2b_gour_arm, r3df_p2b_grey) against its definition: lists of 1 to 256
 * texels, a part of them transparent, with three colours, with one, and with one but for a single value (the entry's
 * four tests); the depth words, the colours at another offset, the attributes and what lies behind them */
void r3df_p2b_gour_arm(const r3df_kspan *, uint32_t *, int);
static void gour_tests(void) {
    static uint32_t la[260 * 3], ma[1024], mb[1024]; /* 256 depth words, 256 attributes, 256 colours */
    long bad = 0, px[3] = { 0, 0, 0 }, over = 0;
    for (int rep = 0; rep < 60000; rep++) {
        const int n = rnd() % 16 == 0 ? 256 : rr(1, 30), kind = rep % 3;
        r3df_kspan k; memset(&k, 0, sizeof k);
        int32_t *const c = &k.R, *const d = &k.dR; /* (R G B, dR dG dB) */
        for (int i = 0; i < 3; i++) {
            const int c0 = rnd() % 4 ? rr(0, 63) : 63 * (int)(rnd() & 1), c1 = rnd() % 4 ? rr(0, 63) : c0;
            c[i] = c0 << 15; d[i] = (c1 - c0) * 128; /* (u 256: the other end) */
        }
        if (kind) { c[1] = c[2] = c[0]; d[1] = d[2] = d[0]; }
        if (kind == 2) { const int w = rnd() % 6; if (w < 3) { c[w] ^= 1 << 15; d[w] = d[(w + 1) % 3] = d[(w + 2) % 3] = 0; } else d[w - 3] = 0; }
        k.attrI = rnd() & 0x3FFFF; k.co = 2048;
        uint32_t u = 0;
        for (int i = 0; i < 1024; i++) ma[i] = mb[i] = rnd();
        for (int i = 0; i < 260; i++) la[i * 3 + 2] = 0xFFFFFFFF;
        for (int i = 0; i < n; i++) {
            const uint32_t x = (rnd() & 0x3FFFF) | (rnd() % 4 ? 0xFC0000 : 0);
            la[i * 3] = u; la[i * 3 + 1] = (uint32_t)(uintptr_t)&ma[i]; la[i * 3 + 2] = x;
            if (x >> 18) {
                uint32_t v = 0x4FC0000;
                for (int j = 0; j < 3; j++) {
                    const uint32_t t = x >> (6 * j) & 63, e = (uint32_t)((c[j] + d[j] * (int32_t)u) >> 15);
                    over += e > 63;
                    v |= (((t + 1) * (e + 1) - 1) >> 6) << (6 * j);
                }
                mb[512 + i] = v; mb[256 + i] = k.attrI;
            }
            px[kind]++;
            u = u + 1 + rnd() % 3 > 256 ? 256 : u + 1 + rnd() % 3;
            if (u > 256) u = 256;
        }
        r3df_p2b_gour_arm(&k, la, n);
        if (memcmp(ma, mb, sizeof ma) && bad++ < 4) printf("  r3df gouraud: %d pixels, kind %d: differs\n", n, kind);
    }
    printf("  r3df gouraud: %ld lists differ; pixels in three colours %ld, in one %ld, in one but for a value %ld\n", bad, px[0], px[1], px[2]);
    CHECK(bad == 0 && over == 0);
}
#endif

#if defined(__arm__)
/* EXP-0118: a fogged line by r3df_fog_line_arm against r3df_raster.c r3df_fog_line: every shift (above 10 and fog of the
 * alpha alone are the C version's), depths below the table, inside each step and past its end, runs of one depth and of
 * one colour, single pixels with fog, ranges from 0 pixels to the line, the line's own colour row and another one */
void r3df_fog_line_ref(const r3d_ctx *c, int line, int x0, int x1);
void r3df_fog_row(const r3d_ctx *c, int line, int x0, int x1);
extern intptr_t r3df_coLine[193];
extern uint32_t r3df_dcov;
extern void *r3df_ringp;
static void fog_tests(void) {
    static uint32_t line0[776], got[776], row0[256], rowGot[256], row[256];
    static uint8_t tbl[32];
    long bad = 0, px = 0, asmLines = 0, zone[3] = { 0, 0, 0 };
    const uint32_t fogWas = r3df_solid.fog, covWas = r3df_dcov; const int asmWas = r3df_use_asm;
    r3df_solid.fog = 0xFFFFFFFFu;
    for (int rep = 0; rep < 30000; rep++) {
        r3d_ctx c; memset(&c, 0, sizeof c);
        const int shift = rnd() % 8 ? rr(0, 10) : rr(11, 15), alpha = rnd() % 16 == 0, l = rr(0, 191), step = 0x400 >> shift;
        const int x0 = rr(0, 64) * 4, x1 = rnd() % 4 ? x0 + 4 * rr(0, 64 - x0 / 4) : x0, far = rnd() % 4 == 0;
        c.disp3DCnt = (uint32_t)shift << 8 | (uint32_t)alpha << 6 | 0x80; c.fogColor = rnd() & 0x1F7FFF; c.fogOffset = rnd() % 4 ? rnd() & 0x7FFF : 0; c.fogTable = tbl;
        for (int i = 0; i < 32; i++) tbl[i] = (uint8_t)(rnd() % 8 ? rnd() & 127 : 127 * (rnd() & 1));
        uint32_t *const R = (uint32_t *)((char *)r3df_ringp + ((uint32_t)l * 3 & 63) * 3104);
        uint32_t d = 0, p = 0;
        const int few = (int)(rnd() % 3);
        for (int x = 0; x < 256; x++) {
            if (x == 0 || rnd() % 3 == 0) {
                const int32_t v = (int32_t)c.fogOffset + (far ? rr(0, 0x7FFF) : rr(-2 * step - 2, 34 * step + 40));
                d = (uint32_t)(v < 0 ? 0 : v > 0x7FFF ? 0x7FFF : v) << 9 | (rnd() & 511);
            }
            if (x == 0 || rnd() % 4 == 0) p = rnd() & 0x7FFFFFF;
            R[x] = p; R[256 + x] = d;
            R[512 + x] = (rnd() & 0x31FFF) | (few == 0 ? 0x2000 : few == 1 ? (rnd() & 0x2000) : rnd() % 16 ? 0 : 0x2000);
            row[x] = rnd() & 0x7FFFFFF;
        }
        const intptr_t was = r3df_coLine[l], co = rnd() & 1 ? -1024 : (intptr_t)row - (intptr_t)(R + 256);
        r3df_coLine[l] = co;
        memcpy(line0, R, sizeof line0); memcpy(row0, row, sizeof row);
        r3df_dcov = 9; r3df_use_asm = 1; r3df_fog_row(&c, l, x0, x1);
        const uint32_t cov = r3df_dcov;
        memcpy(got, R, sizeof got); memcpy(rowGot, row, sizeof row);
        memcpy(R, line0, sizeof line0); memcpy(row, row0, sizeof row);
        r3df_dcov = 9; r3df_fog_line_ref(&c, l, x0, x1);
        if ((memcmp(got, R, sizeof got) || memcmp(rowGot, row, sizeof row) || cov != r3df_dcov) && bad++ < 4)
            printf("  r3df fog line: shift %d alpha alone %d pixels %d-%d: differs (coverage %u / %u)\n", shift, alpha, x0, x1, (unsigned)cov, (unsigned)r3df_dcov);
        if (shift <= 10 && !alpha) {
            asmLines++;
            for (int x = x0; x < x1; x++) if (line0[512 + x] & 0x2000) {
                const int32_t q = ((int32_t)(line0[256 + x] >> 9) - (int32_t)c.fogOffset) >> (10 - shift);
                px++; zone[q < 1 ? 0 : q >= 32 ? 2 : 1]++;
            }
        }
        r3df_coLine[l] = was;
    }
    r3df_solid.fog = fogWas; r3df_dcov = covWas; r3df_use_asm = asmWas;
    printf("  r3df fog line: 30000 lines (%ld the assembler's, %ld fogged pixels: before the table %ld, in it %ld, past it %ld), %ld differ\n",
        asmLines, px, zone[0], zone[1], zone[2], bad);
    CHECK(bad == 0 && asmLines > 10000 && zone[0] > 10000 && zone[1] > 10000 && zone[2] > 10000);
}
#endif

#if defined(__arm__)
/* EXP-0118: a polygon's constant span fields (r3dx_w3_set_arm.S r3df_kspan_poly_arm) against r3df_kspan_poly: every
 * texture kind and none, repeating, mirrored and clamped axes, W shifts of both signs, coloured flat polygons (left to
 * the C version), nothing else in the record or behind it written */
static void kspan_tests(void) {
    static uint32_t lut[256], texels[4];
    long bad = 0, kinds[4] = { 0, 0, 0, 0 }, coloured = 0;
    for (int i = 0; i < 256; i++) lut[i] = rnd() & 0xFFFFFF;
    for (int rep = 0; rep < 40000; rep++) {
        r3d_poly p; r3df_poly P; r3df_tex t;
        struct { r3df_kspan k; uint32_t behind[4]; } a, b;
        memset(&P, 0, sizeof P);
        for (unsigned i = 0; i < sizeof p; i++) ((uint8_t *)&p)[i] = (uint8_t)rnd();
        for (unsigned i = 0; i < sizeof t; i++) ((uint8_t *)&t)[i] = (uint8_t)rnd();
        for (unsigned i = 0; i < sizeof a; i += 4) ((uint32_t *)(void *)&a)[i / 4] = rnd();
        b = a;
        p.sizeS = (uint16_t)(8 << rnd() % 8); p.sizeT = (uint16_t)(8 << rnd() % 8);
        p.repeatS = rnd() & 1; p.repeatT = rnd() & 1; p.flipS = rnd() & 1; p.flipT = rnd() & 1;
        p.wBuffer = rnd() & 1; p.wShift = (int8_t)rr(-16, 16); p.fog = rnd() & 1; p.id = rnd() & 63;
        t.kind = (uint8_t)rr(1, 3); t.lut = lut; t.data = texels; t.lutN = (uint16_t)(rnd() % 4 ? 4 << rnd() % 7 : 0); t.shT = (uint8_t)rr(3, 10);
        P.p = &p; P.tex = rnd() % 6 ? &t : 0; P.flat = rnd() & 1; P.color = rnd() & 1 ? 0xFFFFFF : rnd() & 0xFFFFFF;
        P.top = (int16_t)rr(0, 20); P.bot = (int16_t)(P.top + rr(1, 8)); P.kflags = rnd() % 4 ? 0 : 1u << rnd() % 20;
        r3df_kspan_poly_ref(&P, &a.k);
        r3df_kspan_poly_arm(&P, &b.k);
        kinds[P.tex ? t.kind : 0]++; coloured += P.tex && t.kind == 1 && P.flat && P.color != 0xFFFFFF;
        if (memcmp(&a, &b, sizeof a) && bad++ < 4) printf("  r3df span fields: polygon %d differs\n", rep);
    }
    printf("  r3df span fields: %ld polygons differ; without a texture %ld, 8-bit %ld (coloured %ld), 32-bit %ld, 16-bit %ld\n",
        bad, kinds[0], kinds[1], coloured, kinds[2], kinds[3]);
    CHECK(bad == 0);
}
#endif

/* EXP-0118: the set-up in one pass (r3dx_setup.c) against r3df_frame_setup's two: random lists over random textures of
 * every format, translucent, clamped, mirrored and untextured polygons, some off the screen or without a height, with a
 * texture store large enough and one that fills up during a frame. Runs of four frames from an empty store, first with
 * one, then with the other: what each frame leaves behind is the same word for word */
extern uint32_t r3df_toon6[32], r3df_highlight;
static uint32_t setup_hash(uint32_t h, const void *d, uint32_t n) {
    const uint8_t *b = d;
    while (n--) h = (h ^ *b++) * 16777619u;
    return h;
}
/* EXP-0118: the frame driver's own unit (r3dx_bands.c). The ring's place for any address of the output: inside its memory, at
 * a cache line, and no depth or attribute word in the SDRAM bank of its colour word. And the frame's line ranges in place */
extern uint8_t r3df_ringmem[]; /* (64 blocks of 3,104 bytes and R3DF_RING_SLACK) */
void r3df_frame_open(const r3d_ctx *c);
int r3df_setup_pass_end(int16_t r[194]);
extern int32_t r3df_polylines;
static void bands_tests(void) {
    static r3df_out out;
    r3d_ctx c; memset(&c, 0, sizeof c);
    c.out = &out; c.disp3DCnt = 8; c.clearDepth = 0x7FFF; c.clearColor = 0x3F1F0000;
    const int cuts = r3df_cuts;
    long bad = 0, shared = 0, places = 0;
    for (uint32_t at = 0; at < 8192 * 2; at += 4) {
        const uintptr_t fb = 0x10000000u + at;
        c.fb[0] = (uint32_t *)fb;
        r3df_frame_open(&c);
        const uintptr_t off = (uintptr_t)r3df_ringp - (uintptr_t)r3df_ringmem;
        places++;
        if ((uintptr_t)r3df_ringp < (uintptr_t)r3df_ringmem || off + 64 * 3104 > 64 * 3104 + 7168 || ((uintptr_t)r3df_ringp & 31)) { bad++; continue; }
        /* (from an output at a cache line a bank ends at one too: every eighth word is enough) */
        if (at % 32 == 0 || at % 252 == 0) for (int l = 0; l < 192; l++) for (int x = 0; x < 256; x += at % 32 ? 1 : 8) {
            const uintptr_t col = fb + (uintptr_t)(l * 256 + x) * 4, dep = (uintptr_t)r3df_ringp + (uintptr_t)(l * 3 & 63) * 3104 + 1024 + (uintptr_t)x * 4;
            shared += (col >> 11 & 3) == (dep >> 11 & 3) || (col >> 11 & 3) == ((dep + 1024) >> 11 & 3);
        }
    }
    r3df_cuts = cuts;
    long rbad = 0, ranges = 0;
    for (int rep = 0; rep < 4000; rep++) {
        static int16_t r[194];
        int cnt[193] = { 0 };
        memset(r, 0, sizeof r);
        const int n = rep < 2 ? 96 : rr(0, 60);
        for (int k = 0; k < n; k++) { /* (the first two: the most ranges there can be) */
            const int a = rep < 2 ? 2 * k + rep : rr(0, 191), b = rep < 2 ? a + 1 : rnd() & 1 ? a + 1 : rr(a + 1, rnd() & 1 ? 192 : a + 8 > 192 ? 192 : a + 8);
            r[a]++; r[b]--;
            for (int l = a; l < b; l++) cnt[l]++;
        }
        r3df_setup_pass_end(r);
        int m = 0, sum = 0, ok = 1;
        for (int l = 0; l < 192; l++) {
            sum += cnt[l];
            if (cnt[l] && (l == 0 || !cnt[l - 1])) { m++; ok &= r[2 * m] == l; }
            if (cnt[l] && !cnt[l + 1]) ok &= r[2 * m + 1] == l + 1;
        }
        rbad += !ok || r[0] != m || r3df_polylines != sum;
        ranges += m;
    }
    printf("  r3df bands: the ring at %ld output addresses, %ld misplaced, %ld colour words in the bank of their depth or attribute word; %ld merged line ranges, %ld frames' differ\n",
        places, bad, shared, ranges, rbad);
    CHECK(bad == 0);
    CHECK(shared == 0);
    CHECK(rbad == 0 && ranges > 10000);
}

static void setup_tests(void) {
    enum { NP = 400, RUNS = 240, SEQ = 4 };
    static uint8_t bank[0x98000];
    static const uint32_t at[7] = { 0, 0x20000, 0x40000, 0x60000, 0x80000, 0x90000, 0x94000 };
    static r3df_out out;
    static r3d_poly p[NP];
    static r3d_vertex v[NP * 10];
    static uint16_t toon[32];
    uint8_t *tex[4], *pal[6];
    r3d_ctx c;
    long bad = 0, frames = 0, full = 0, polygons = 0, sorted = 0, fogMiss = 0, same = 0, lookups[2] = { 0, 0 };
    memset(&c, 0, sizeof c);
    c.tex3D = tex; c.pal3D = pal; c.out = &out; c.polys = p; c.verts = v; c.toonTable = toon;
    const uint8_t *const banks0 = r3df_vram.banks; const uint32_t *const gen0 = r3df_vram.gen;
    r3df_vram.banks = 0; r3df_vram.gen = 0;
    for (uint32_t i = 0; i < sizeof bank; i += 4) *(uint32_t *)(bank + i) = rnd();
    for (int i = 0; i < 4; i++) tex[i] = bank + at[i];
    for (int i = 0; i < 4; i++) pal[i] = bank + at[4] + i * 0x4000;
    pal[4] = bank + at[5]; pal[5] = bank + at[6];
    const int opened = !r3df_ready();
    for (int small = 0; small < 2; small++) {
        if (r3df_ready()) r3df_close();
        r3df_open(small ? 96 * 1024 : R3DF_ARENA_DEFAULT);
        for (int run = 0; run < RUNS / 2; run++) {
            const uint32_t seed = rnd();
            uint32_t want[SEQ], wantFog[SEQ];
            for (int one = 0; one < 2; one++) {
                rng = seed | 1;
                r3df_invalidate();
                for (int x = 0; x < 256; x++) { r3df_clrrow_ref.at[x] = 0x5A; r3df_clrrow_ref.dp[x] = x; } /* (made in frames with edge marking only) */
                for (int f = 0; f < SEQ; f++) {
                    const int n = rr(0, NP), kinds = rr(1, 60);
                    c.disp3DCnt = rnd() & 0xFFFF; c.clearColor = rnd() & 0x3FFFFFFF; c.clearDepth = rnd() & 1 ? 0x7FFF : rnd() & 0x7FFF;
                    for (int i = 0; i < 32; i++) toon[i] = (uint16_t)(rnd() & 0x7FFF);
                    memset(p, 0, sizeof p);
                    int inside = 0, sameCol = 0;
                    uint32_t col = 0;
                    for (int i = 0; i < n; i++) {
                        r3d_poly *q = &p[i];
                        const uint32_t kind = (seed ^ (uint32_t)(rnd() % (uint32_t)kinds)) * 0x9E3779B1u; /* (textures used more than once) */
                        q->vertices = (uint16_t)(i * 10); q->size = (uint8_t)rr(3, 10);
                        q->textureFmt = (uint8_t)(kind >> 29);
                        q->sizeS = (uint16_t)(8 << (kind >> 4 & 3)); q->sizeT = (uint16_t)(8 << (kind >> 6 & 3));
                        q->textureAddr = (kind >> 8 & 0x3FFF) << 3; q->paletteAddr = (kind >> 12 & 0xFFF) << 4;
                        q->transparent0 = kind >> 3 & 1;
                        q->repeatS = rnd() & 1; q->repeatT = rnd() & 1; q->flipS = rnd() & 1; q->flipT = rnd() & 1;
                        q->alpha = (uint8_t)(rnd() % 3 ? 63 : rnd() & 63); q->id = rnd() % 4 ? rnd() & 63 : 0;
                        q->mode = (uint8_t)(rnd() % 3 ? 0 : rnd() & 3); q->fog = rnd() % 4 == 0;
                        q->wBuffer = rnd() & 1; q->transNewDepth = rnd() & 1; q->depthTestEqual = rnd() % 5 == 0;
                        /* runs of one material, a part of them with one thing changed, in and out of their texture */
                        const int run_ = i && rnd() % 6, keep = run_ && rnd() % 8;
                        if (!keep) { inside = rnd() & 1; sameCol = rnd() & 1; col = rnd() & 1 ? 0x3FFFF : rnd() & 0x3FFFF; }
                        if (run_) {
                            const r3d_poly was = *q, *const b = q - 1;
                            *q = *b; q->vertices = was.vertices; q->size = was.size; q->fog = was.fog; q->id = was.id;
                            switch (rnd() % 32) {
                            case 0: q->textureAddr ^= 8; break;
                            case 1: q->paletteAddr ^= 16; break;
                            case 2: q->sizeS ^= 8 ^ 16; if (q->sizeS != 8 && q->sizeS != 16) q->sizeS = 8; break;
                            case 3: q->sizeT ^= 8 ^ 16; if (q->sizeT != 8 && q->sizeT != 16) q->sizeT = 8; break;
                            case 4: q->textureFmt = (uint8_t)((q->textureFmt + 1) & 7); break;
                            case 5: q->repeatS ^= 1; break;
                            case 6: q->repeatT ^= 1; break;
                            case 7: q->flipS ^= 1; break;
                            case 8: q->flipT ^= 1; break;
                            case 9: q->transparent0 ^= 1; break;
                            case 10: q->wBuffer ^= 1; break;
                            case 11: q->mode = (uint8_t)((q->mode + 1) & 3); break;
                            case 12: q->alpha = (uint8_t)((q->alpha + 1) & 63); break;
                            case 13: q->transNewDepth ^= 1; break;
                            case 14: q->depthTestEqual ^= 1; break;
                            default: same++; break;
                            }
                        }
                        const int y0 = rr(-60, 250), h = rnd() % 5 ? rr(0, 90) : 0;
                        for (int k = 0; k < q->size; k++) {
                            r3d_vertex *w = &v[q->vertices + k];
                            w->x = rr(-10, 270); w->y = y0 + (h ? rr(0, h) : 0);
                            w->s = inside ? rr(0, q->sizeS * 16 - 1) : rr(-200, 1200); w->t = inside ? rr(0, q->sizeT * 16 - 1) : rr(-200, 1200);
                            w->color = sameCol ? col : rnd() & 0x3FFFF;
                        }
                    }
                    r3df_tex_frame_open(&c);
                    r3df_solid.fog = 0;
                    const r3df_stats st0 = r3df_st;
                    const int ns = one ? r3df_frame_setup_1p(&c, n, -1) : r3df_frame_setup_ref(&c, n, -1);
                    uint32_t g = setup_hash(2166136261u, &ns, sizeof ns);
                    for (int i = 0; i < r3df_framepolys_ref; i++) {
                        const r3df_poly *P = &r3df_pf_ref[i];
                        const uintptr_t w[10] = { (uintptr_t)P->p, (uintptr_t)P->tex, (uintptr_t)P->ctx, (uintptr_t)P->kern, (uintptr_t)P->kernP,
                            P->kflags, P->color, P->idx | (uint32_t)(uint16_t)P->top << 16, (uint16_t)P->bot | (uint32_t)P->cls << 16 | (uint32_t)P->flat << 24, P->trans };
                        g = setup_hash(g, w, sizeof w);
                    }
                    g = setup_hash(g, r3df_byband_ref, (uint32_t)ns * 2); g = setup_hash(g, r3df_bandcount_ref, sizeof r3df_bandcount_ref);
                    g = setup_hash(g, r3df_linerun, sizeof r3df_linerun); g = setup_hash(g, &r3df_clrrow_ref, sizeof r3df_clrrow_ref);
                    /* (the lookups are fewer: a run of one material has one) */
                    const uint32_t rest[8] = { (uint32_t)r3df_framepolys_ref, (uint32_t)r3df_frameuses_ref, (uint32_t)r3df_w2share_ref,
                        (uint32_t)r3df_polylines, 0, r3df_highlight, r3df_st.polys - st0.polys, r3df_st.texDecodes - st0.texDecodes };
                    lookups[one] += r3df_st.texLookups - st0.texLookups;
                    g = setup_hash(g, rest, sizeof rest);
                    for (int i = 0; i < 7; i++) { const uint32_t d = r3df_st.specialWhy[i] - st0.specialWhy[i]; g = setup_hash(g, &d, sizeof d); }
                    if (r3df_frameuses_ref & R3DF_USES_TOON) g = setup_hash(g, r3df_toon6, sizeof r3df_toon6);
                    /* the rows of eight lines with fog: the polygons' own; in two passes a frame drawn again has more (the second
                     * time a polygon off the screen has top 192, and its rows wrap: a fog pass over rows without any) */
                    uint32_t fog = 0;
                    for (int i = 0; i < n; i++) if (p[i].fog) {
                        int top = 384, bot = 0;
                        for (int k = 0; k < p[i].size; k++) { const int y = v[p[i].vertices + k].y; if (y < top) top = y; if (y > bot) bot = y; }
                        bot += top == bot;
                        for (int l = top < 0 ? 0 : top; l < bot && l < 192; l++) fog |= 1u << (l >> 3);
                    }
                    fogMiss += (fog & ~r3df_solid.fog) != 0;
                    if (!one) { want[f] = g; wantFog[f] = r3df_solid.fog; full += r3df_st.texResets != st0.texResets; }
                    else {
                        frames++; polygons += n; sorted += ns;
                        if (r3df_st.texResets == st0.texResets ? r3df_solid.fog != wantFog[f] : (r3df_solid.fog & ~wantFog[f]) != 0) g = ~want[f];
                        if (g != want[f] && bad++ < 4) printf("  r3df setup: run %d frame %d of the %s store differs (%d polygons)\n", run, f, small ? "small" : "large", n);
                    }
                }
            }
        }
    }
    printf("  r3df setup: %ld frames in one pass and in two, %ld polygons (%ld on the screen, %ld like the one before), texture lookups %ld and %ld, the store full in %ld, %ld differ\n",
        frames, polygons, sorted, same / 2, lookups[1], lookups[0], full, bad);
    CHECK(lookups[1] < lookups[0] * 19 / 20);
    CHECK(bad == 0);
    CHECK(fogMiss == 0);
    CHECK(full > 50 && full < frames - 200);
    r3df_close();
    if (!opened) r3df_open(R3DF_ARENA_DEFAULT);
    r3df_vram.banks = banks0; r3df_vram.gen = gen0;
}

/* EXP-0118: colour tables modulated by a polygon's colour: r3df_mod_lut (r3df_mod_lut_arm on ARM) against the
 * formula, every length from 1 to 256, alphas that come to 0 and polygon alpha 31 among them, nothing after the last word */
static void modlut_tests(void) {
    static uint32_t src[260];
    long bad = 0, words = 0, zero = 0;
    for (int rep = 0; rep < 4000; rep++) {
        const uint32_t n = rep < 256 ? (uint32_t)rep + 1 : (uint32_t)rr(1, 256), c = (rnd() & 0x3FFFF) | (rnd() & 1 ? 0x3Fu : rnd() & 0x3F) << 18;
        const int few = rnd() & 1;
        for (uint32_t i = 0; i < 260; i++) src[i] = (rnd() & 0xFFFFFF) & ~(few && rnd() % 3 == 0 ? 0xFC0000u : 0);
        for (uint32_t i = 0; i < 256; i++) r3df_ml.w[i] = 0xDEAD0000u + i;
        r3df_mod_lut(src, c, n);
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t want = 0xDEAD0000u + i;
            if (i < n) {
                uint32_t o = 0;
                for (int f = 0; f < 24; f += 6) o |= ((((src[i] >> f & 63) + 1) * ((c >> f & 63) + 1) - 1) >> 6) << f;
                want = o & 0xFC0000 ? o : 0;
                words++; zero += !want;
            }
            if (r3df_ml.w[i] != want && bad++ < 4) printf("  r3df modlut: n %u colour %06X word %u: %08X, not %08X\n", n, c, i, r3df_ml.w[i], want);
        }
        CHECK(r3df_ml.src == src && r3df_ml.col == c && r3df_ml.n == n);
    }
    printf("  r3df modlut: 4000 tables, %ld words (%ld of them 0), %ld differ\n", words, zero, bad);
    CHECK(bad == 0);
}

static void kernels(void) {
    for (int i = 0; i < 64 * 64; i++) { t8[i] = (uint8_t)rnd(); t16[i] = (uint16_t)(rnd() & 1023); }
    int runs = 0;
    for (int kb = 0; kb < R3DF_KB_COUNT; kb++)
        for (int w16 = 0; w16 < 2; w16++)
            for (int kind = 0; kind < 3; kind++)
                for (int fl = 0; fl < 2; fl++)
                    for (int rep = 0; rep < 60; rep++) {
                        /* textures with transparent and translucent texels unless the class is opaque-only */
                        for (int i = 0; i < 1024; i++) {
                            uint32_t a = (rnd() % 5 == 0) ? 0 : 0x3F;
                            if (kb >= R3DF_KB_TRANS && rnd() % 3 == 0) a = (uint32_t)rr(1, 0x3E);
                            lutk[i] = (a << 18) | (rnd() & 0x3FFFF);
                            if (kb == R3DF_KB_WHITE && a) lutk[i] |= 0x3F << 18;
                        }
                        uint32_t flags = r3df_ktab_flags[kb] | (fl ? R3DF_KF_FLIP : 0);
                        r3df_kspan ka, kc;
                        rand_span(&ka, kind, flags);
                        if (kind == 2) shift12(&ka);
                        if (kb == R3DF_KB_WHITE) ka.color = 0xFFFFFF;
                        if (kb < R3DF_KB_TRANS) ka.color |= 0x3Fu << 18; /* opaque classes: polygon alpha 31 (r3df_classify), what the asm pass 2 relies on */
                        for (int i = 0; i < 768; i++) lb_a[i] = rnd();
                        for (int i = 256; i < 512; i++) lb_a[i] = (uint32_t)rr(0, 0xFFFFFF) << (rnd() & 4);
                        for (int i = 512; i < 768; i++) lb_a[i] &= 0x7FFF;
                        for (int i = 0; i < 256; i++) st_a[i] = rnd() & 3;
                        memcpy(lb_b, lb_a, sizeof(lb_a)); memcpy(st_b, st_a, sizeof(st_a));
                        int x0 = rr(0, 256 - (int)ka.n);
                        kc = ka;
                        ka.dp = (int32_t *)lb_a + 256 + x0; ka.st = st_a + x0;
                        kc.dp = (int32_t *)lb_b + 256 + x0; kc.st = st_b + x0;
                        pick_co(&ka, &kc, x0);
                        r3df_ktab[kb][w16][kind][fl](&ka);
                        r3df_ktab_ref[kb][w16][kind][fl](&kc);
                        /* (not m, here and below: a guess of the next increment, corrected at every pixel) */
                        int same = !memcmp(lb_a, lb_b, sizeof(lb_a)) && CB_SAME && ka.q == kc.q && ka.r == kc.r && ka.den == kc.den &&
                            ka.c == kc.c && ka.D == kc.D && (kind || (ka.S == kc.S && ka.T == kc.T));
                        if (!same && runs < 4) printf("  r3df kernel class %d w16 %d kind %d flip %d: differs\n", kb, w16, kind, fl);
                        CHECK(same);
                        runs++;
                    }
    /* the shadow mask and shadow kernels (perspective W): with the asm (MASKW, pass 1 + shadow pass 2) against kern_body */
    void r3df_k_mask_pw(r3df_kspan *k);
    void r3df_k_shadow_pw(r3df_kspan *k);
    void r3df_r_mask_pw(r3df_kspan *k);
    void r3df_r_shadow_pw(r3df_kspan *k);
    for (int which = 0; which < 2; which++)
        for (int rep = 0; rep < 300; rep++) {
            r3df_kspan ka, kc;
            rand_span(&ka, 2, 0);
            shift12(&ka);
            if (which && (rnd() & 1)) ka.color |= 0x3Fu << 18; /* opaque shadows too */
            for (int i = 0; i < 768; i++) lb_a[i] = rnd();
            for (int i = 256; i < 512; i++) lb_a[i] = (uint32_t)rr(0, 0xFFFFFF) << (rnd() & 4);
            for (int i = 512; i < 768; i++) lb_a[i] &= 0x7FFF;
            for (int i = 0; i < 256; i++) st_a[i] = rnd() & 3;
            memcpy(lb_b, lb_a, sizeof(lb_a)); memcpy(st_b, st_a, sizeof(st_a));
            int x0 = rr(0, 256 - (int)ka.n);
            kc = ka;
            ka.dp = (int32_t *)lb_a + 256 + x0; ka.st = st_a + x0;
            kc.dp = (int32_t *)lb_b + 256 + x0; kc.st = st_b + x0;
            pick_co(&ka, &kc, x0);
            (which ? r3df_k_shadow_pw : r3df_k_mask_pw)(&ka);
            (which ? r3df_r_shadow_pw : r3df_r_mask_pw)(&kc);
            int same = !memcmp(lb_a, lb_b, sizeof(lb_a)) && CB_SAME && !memcmp(st_a, st_b, sizeof(st_a)) && ka.q == kc.q && ka.r == kc.r &&
                ka.den == kc.den && ka.c == kc.c;
            if (!same && runs < 1000000) printf("  r3df %s kernel differs (n %u)\n", which ? "shadow" : "mask", ka.n);
            CHECK(same);
            runs++;
        }
    /* dec06 rastcuts item 2 (R3DF_CUT_BIAS, r3dcuts bit 0): r3df_p1_z_eqw_arm's biased remainder. Equal-W Z spans (the
     * eqw pass 1 of the two-pass classes: den W and c 256, or den w W and c w << 8 as the stepping walkers set them),
     * constant and sloped depth, each run with the bit set and clear and against kern_body (C): the line block, the
     * colour row and the end state all equal */
    {
        extern int r3df_cuts;
        static uint32_t lb0[768];
        const int saveCuts = r3df_cuts;
        long cutRuns = 0;
        for (int rep = 0; rep < 3000; rep++) {
            /* (the opaque two-pass classes: not the single-pass white8 / trans8 kernels, which take some of these
             * spans themselves) */
            int kb = (rnd() & 1) ? R3DF_KB_MOD : R3DF_KB_GOUR, w16 = rnd() & 1, fl = rnd() & 1;
            r3df_kspan k0s;
            rand_span(&k0s, 1, r3df_ktab_flags[kb] | (fl ? R3DF_KF_FLIP : 0));
            int W = rr(1, 256), k0 = rr(0, W - 1), n = rr(1, W - k0);
            k0s.n = (uint32_t)n; k0s.dlsh = 0; k0s.dden = 0; k0s.m = 256 / W;
            k0s.e0 = rr(0, n); k0s.e1 = rr(k0s.e0, n);
            if (rep & 1) {
                uint32_t num = (uint32_t)k0 << 8;
                k0s.den = W; k0s.c = 256; k0s.q = (int32_t)(num / (uint32_t)W); k0s.r = (int32_t)(num % (uint32_t)W);
            }
            else {
                int w; do w = rr(1, 0x7FFF); while ((uint32_t)w * (uint32_t)W >= (1u << 22));
                uint32_t num = ((uint32_t)w * (uint32_t)k0) << 8, den = (uint32_t)w * (uint32_t)W;
                k0s.den = (int32_t)den; k0s.c = w << 8; k0s.q = (int32_t)(num / den); k0s.r = (int32_t)(num % den);
            }
            if (rnd() & 1) k0s.dD = 0;
            k0s.color |= 0x3Fu << 18; /* opaque classes: polygon alpha 31 (r3df_classify), as the asm pass 2 needs */
            for (int i = 0; i < 1024; i++) lutk[i] = ((rnd() % 5 == 0 ? 0u : 0x3Fu) << 18) | (rnd() & 0x3FFFF);
            for (int i = 0; i < 768; i++) lb0[i] = rnd();
            for (int i = 256; i < 512; i++) lb0[i] = (uint32_t)rr(0, 0xFFFFFF) << (rnd() & 4);
            for (int i = 512; i < 768; i++) lb0[i] &= 0x7FFF;
            const int x0 = rr(0, 256 - n);
            const uint32_t coSeed = rnd();
            for (int cut = 0; cut < 2; cut++) {
                r3df_kspan ka = k0s, kc = k0s;
                memcpy(lb_a, lb0, sizeof lb0); memcpy(lb_b, lb0, sizeof lb0);
                ka.dp = (int32_t *)lb_a + 256 + x0; ka.st = st_a + x0;
                kc.dp = (int32_t *)lb_b + 256 + x0; kc.st = st_b + x0;
                for (int i = 0; i < 256; i++) cb_a[i] = cb_b[i] = lb_a[(i + 37) & 255] ^ 0x00A5A5A5u;
                if (coSeed & 1) ka.co = kc.co = -1024;
                else { ka.co = (intptr_t)(cb_a + x0) - (intptr_t)ka.dp; kc.co = (intptr_t)(cb_b + x0) - (intptr_t)kc.dp; }
                r3df_cuts = cut ? saveCuts : (saveCuts & ~R3DF_CUT_BIAS);
                r3df_ktab[kb][w16][1][fl](&ka);
                r3df_ktab_ref[kb][w16][1][fl](&kc);
                int same = !memcmp(lb_a, lb_b, sizeof(lb_a)) && CB_SAME && ka.q == kc.q && ka.r == kc.r && ka.den == kc.den &&
                    ka.c == kc.c && ka.D == kc.D;
                if (!same && cutRuns < 1000000) printf("  r3df cut bias %d: eqw span differs (n %u den %d)\n", cut, ka.n, (int)k0s.den);
                CHECK(same);
                cutRuns++;
            }
        }
        r3df_cuts = saveCuts;
        printf("  r3df cut bias: %ld equal-W Z spans, each with the cut on and off against kern_body\n", cutRuns);
    }
    /* Compare linear, Z and W spans at the valid W*width limit, including zero endpoint weights, partial
     * spans, increasing and decreasing depth, and textures with both coordinates clamped. */
    {
        static const struct { int W, k0, n; int32_t w0, w1, dW_w0, dW_w1; } cases[] = {
            { 1, 0, 1, 0xFFFF, 1, 0xFFFF, 1 },
            { 2, 0, 2, 0xFFFF, 0, 0xFFFF, 0 },
            { 2, 0, 2, 1, 0xFFFF, 1, 0xFFFF },
            { 3, 0, 3, 0xFFFF, 1, 0xFFFF, 1 },
            { 3, 1, 2, 1, 0xFFFF, 1, 0xFFFF },
            { 255, 0, 255, 0x7FFF, 1, 0xFFFF, 0 },
            { 255, 0, 255, 1, 0x7FFF, 0, 0xFFFF },
            { 256, 0, 256, 0x7FFF, 0x7FFE, 0xFFFF, 1 },
            { 256, 0, 256, 0x7FFF, 1, 0xFFFF, 1 },
            { 256, 128, 128, 0x7FFF, 1, 1, 0xFFFF },
            { 128, 0, 128, 0xFFFF, 1, 0xFFFF, 1 },
            { 128, 0, 128, 1, 0xFFFF, 1, 0xFFFF },
            { 64, 0, 64, 0xFFFF, 0, 0xFFFF, 0 },
            { 64, 0, 64, 0, 0xFFFF, 0, 0xFFFF },
        };
        for (int ci = 0; ci < (int)(sizeof(cases) / sizeof(cases[0])); ci++) {
            for (int kind = 0; kind < 3; kind++) {
                for (int dlsh = 0; dlsh <= 8; dlsh += 4) {
                    if (kind == 1 && dlsh != 0) continue;
                    r3df_kspan ka, kc;
                    memset(&ka, 0, sizeof(ka));
                    int W = cases[ci].W, k0 = cases[ci].k0, n = cases[ci].n;
                    ka.n = (uint32_t)n;
                    ka.S = -(2048 << 12); ka.T = 4096 << 12;
                    ka.dS = (kind ? 4096 << 4 : 120000); ka.dT = (kind ? -(4096 << 4) : -120000);
                    ka.R = 64 << 12; ka.G = 256 << 12; ka.B = 400 << 12;
                    ka.dR = (kind ? 200 << 4 : 100); ka.dG = (kind ? -(100 << 4) : -50); ka.dB = (kind ? -(200 << 4) : -100);
                    ka.dsh = ka.dsk = 8; ka.dlsh = (uint32_t)dlsh;
                    if (kind == 0) {
                        ka.D = (uint32_t)0x800000u << 8;
                        ka.dD = (ci & 1) ? 0u : (uint32_t)-12345;
                    }
                    else if (kind == 1) {
                        ka.D = (uint32_t)0x900000u << 8;
                        ka.dD = (uint32_t)((ci & 1) ? 9876 : -9876);
                    }
                    else {
                        ka.D = (uint32_t)cases[ci].dW_w0 << 8;
                        ka.dD = (uint32_t)(cases[ci].dW_w1 - cases[ci].dW_w0);
                    }
                    if (kind > 0) {
                        int32_t w0s = cases[ci].w0, w1s = cases[ci].w1;
                        uint32_t aa = (uint32_t)w0s * (uint32_t)k0;
                        int32_t num = (int32_t)(aa << 8), den = (int32_t)((uint32_t)w1s * (uint32_t)(W - k0) + aa);
                        int32_t q = 0, r = 0;
                        if (den > 0) { q = num / den; r = num - q * den; }
                        ka.q = q; ka.r = r; ka.den = den; ka.dden = w0s - w1s; ka.m = 256 / W;
                        ka.c = (w0s << 8) - q * (w0s - w1s);
                    }
                    ka.maskS = 63; ka.maskT = 63; ka.shT = 6;
                    ka.tex8 = t8; ka.tex16 = t16; ka.lut = lutk;
                    /* Exercise pure clamp-both (fbS=fbT=0, lo=0, hi=mask) as well as flip/repeat */
                    ka.fbS = 0; ka.fbT = 0; ka.loS = 0; ka.hiS = 63; ka.loT = 0; ka.hiT = 63;
                    ka.color = (0x3Fu << 18) | 0x15555u;
                    ka.polyId = 7; ka.fogBit = 1u << 13;
                    ka.attr = (1u << 14) | ka.fogBit | ka.polyId; ka.attrI = ka.fogBit | ka.polyId;
                    ka.e0 = n > 2 ? 1 : 0; ka.e1 = n > 2 ? n - 1 : n;
                    for (int kb = 0; kb < R3DF_KB_COUNT; kb++) {
                        for (int i = 0; i < 1024; i++) {
                            uint32_t a = (i % 5 == 0) ? 0 : 0x3F;
                            if (kb >= R3DF_KB_TRANS && i % 3 == 0) a = (uint32_t)(1 + (i % 0x3E));
                            lutk[i] = (a << 18) | ((uint32_t)(i * 2654435761u) & 0x3FFFF);
                        }
                        for (int fl = 0; fl < 2; fl++) {
                            r3df_kspan ta = ka, tc;
                            if (kb == R3DF_KB_WHITE) ta.color = 0xFFFFFF;
                            else if (kb >= R3DF_KB_TRANS) ta.color = (0x20u << 18) | 0x2AAAAu;
                            for (int i = 0; i < 768; i++) lb_a[i] = rnd();
                            for (int i = 256; i < 512; i++) lb_a[i] = (uint32_t)rr(0, 0xFFFFFF) << (rnd() & 4);
                            for (int i = 512; i < 768; i++) lb_a[i] &= 0x7FFF;
                            for (int i = 0; i < 256; i++) st_a[i] = rnd() & 3;
                            memcpy(lb_b, lb_a, sizeof(lb_a)); memcpy(st_b, st_a, sizeof(st_a));
                            int x0 = 256 - n;
                            tc = ta;
                            ta.dp = (int32_t *)lb_a + 256 + x0; ta.st = st_a + x0;
                            tc.dp = (int32_t *)lb_b + 256 + x0; tc.st = st_b + x0;
                            pick_co(&ta, &tc, x0);
                            r3df_ktab[kb][ci & 1][kind][fl](&ta);
                            r3df_ktab_ref[kb][ci & 1][kind][fl](&tc);
                            int same = !memcmp(lb_a, lb_b, sizeof(lb_a)) && CB_SAME && ta.q == tc.q && ta.r == tc.r && ta.den == tc.den &&
                                ta.c == tc.c && ta.D == tc.D && (kind || (ta.S == tc.S && ta.T == tc.T));
                            if (!same) printf("  r3df extreme ci %d kind %d dlsh %d kb %d fl %d differs\n", ci, kind, dlsh, kb, fl);
                            CHECK(same);
                            runs++;
                        }
                    }
                    if (kind == 2) {
                        for (int i = 0; i < 768; i++) lb_a[i] = rnd();
                        for (int i = 256; i < 512; i++) lb_a[i] = (uint32_t)rr(0, 0xFFFFFF) << (rnd() & 4);
                        for (int i = 0; i < 256; i++) st_a[i] = rnd() & 3;
                        memcpy(lb_b, lb_a, sizeof(lb_a)); memcpy(st_b, st_a, sizeof(st_a));
                        int x0 = 256 - n;
                        kc = ka;
                        ka.dp = (int32_t *)lb_a + 256 + x0; ka.st = st_a + x0;
                        kc.dp = (int32_t *)lb_b + 256 + x0; kc.st = st_b + x0;
                        pick_co(&ka, &kc, x0);
                        r3df_k_mask_pw(&ka);
                        r3df_r_mask_pw(&kc);
                        int same = !memcmp(lb_a, lb_b, sizeof(lb_a)) && CB_SAME && !memcmp(st_a, st_b, sizeof(st_a)) && ka.q == kc.q &&
                            ka.r == kc.r && ka.den == kc.den && ka.c == kc.c;
                        CHECK(same);
                        runs++;
                    }
                }
            }
        }
    }
    /* Targeted eqw flat-Z/T single-pass fuzzing: white8 (dS==0, stepR==0, general, OPAQUETEX, alpha-0, NOEND)
     * and trans8 (color==0xFFFFFF, stepR==0, general, a=0/1..62/63, same polyId, empty/opaque dst, NOEND). */
    {
        static const int widths[] = { 1, 2, 4, 8, 16, 32, 64, 128, 256, 3, 7, 13, 29, 63, 199, 255 };
        for (int wi = 0; wi < (int)(sizeof(widths) / sizeof(widths[0])); wi++) {
            int W = widths[wi];
            for (int mode = 0; mode < 6; mode++) {
                int kb = (mode < 4) ? R3DF_KB_WHITE : R3DF_KB_TRANS;
                int opaque = (mode == 0 || mode == 2);
                int constS = (mode == 2 || mode == 3);
                for (int i = 0; i < 256; i++) {
                    uint32_t a = opaque ? 0x3Fu : (i % 4 == 0 ? 0u : 0x3Fu);
                    if (kb == R3DF_KB_TRANS && i % 3 == 1) a = (uint32_t)(1 + (i % 0x3E));
                    lutk[i] = (a << 18) | (rnd() & 0x3FFFF);
                }
                for (int rep = 0; rep < 4; rep++) {
                    r3df_kspan ka, kc;
                    memset(&ka, 0, sizeof(ka));
                    int k0 = (rep == 0) ? 0 : rr(0, W - 1);
                    int n = (rep == 0) ? W : rr(1, W - k0);
                    uint32_t num = (uint32_t)k0 << 8;
                    ka.n = (uint32_t)n;
                    ka.S = rr(-2048, 2048) * 4096; ka.T = rr(-2048, 2048) * 4096;
                    ka.dS = constS ? 0 : (rr(-4096, 4096) * 16);
                    ka.dT = 0;
                    ka.D = (uint32_t)rr(0, 0xFFFFFF) << 8; ka.dD = 0;
                    ka.dsh = ka.dsk = 8; ka.dlsh = 0;
                    ka.q = (int32_t)(num / (uint32_t)W);
                    ka.r = (int32_t)(num - (uint32_t)ka.q * (uint32_t)W);
                    ka.den = W; ka.dden = 0; ka.c = 256; ka.m = 256 / W;
                    ka.maskS = 63; ka.maskT = 63; ka.shT = 6;
                    ka.tex8 = t8; ka.lut = lutk;
                    ka.color = 0xFFFFFFu;
                    ka.polyId = rnd() & 0x3F; ka.fogBit = (rnd() & 1) << 13;
                    ka.attr = (1u << 14) | ka.fogBit | ka.polyId;
                    ka.attrI = (rep == 3) ? ka.attr : (ka.fogBit | ka.polyId);
                    ka.e0 = rr(0, n); ka.e1 = rr(ka.e0, n);
                    ka.onlyTrans = 0;
                    ka.flags = (opaque ? R3DF_KF_OPAQUETEX : 0u) | ((rep & 1) ? R3DF_KF_NOEND : 0u);
                    for (int i = 0; i < 256; i++) lb_a[i] = (rnd() % 3 == 0) ? (rnd() & 0x3FFFF) : (rnd() & 0xFFFFFF);
                    for (int i = 256; i < 512; i++) lb_a[i] = (uint32_t)rr(0, 0xFFFFFF);
                    for (int i = 512; i < 768; i++) lb_a[i] = (rnd() % 3 == 0) ? (0x1000u | (ka.polyId << 6) | (rnd() & 0x3F)) : (rnd() & 0x7FFF);
                    memcpy(lb_b, lb_a, sizeof(lb_a));
                    int x0 = rr(0, 256 - n);
                    kc = ka;
                    ka.dp = (int32_t *)lb_a + 256 + x0; ka.st = st_a + x0;
                    kc.dp = (int32_t *)lb_b + 256 + x0; kc.st = st_b + x0;
                    pick_co(&ka, &kc, x0);
                    r3df_ktab[kb][0][1][0](&ka);
                    r3df_ktab_ref[kb][0][1][0](&kc);
                    int same = !memcmp(lb_a, lb_b, sizeof(lb_a)) && CB_SAME &&
                        ((ka.flags & R3DF_KF_NOEND) || (ka.q == kc.q && ka.r == kc.r && ka.den == kc.den && ka.c == kc.c));
                    if (!same) printf("  r3df eqw_flatzt W %d mode %d rep %d differs\n", W, mode, rep);
                    CHECK(same);
                    runs++;
                }
            }
        }
    }
    printf("  r3df: %d kernel spans compared (%d with the colour in a row of its own, rfin)\n", runs, coDirectSpans);
    CHECK(coDirectSpans > runs / 3);
}

/* ---- the incremental edge walk against the per-line one (r3df_test_walk) ---- */
static void walk_tests(void) {
    static r3d_poly wp[2048];
    static r3d_vertex wv[6144];
    r3d_ctx c;
    memset(&c, 0, sizeof c);
    c.polys = wp; c.verts = wv;
    static const int ys[] = { 0, 1, 2, 3, 4, 5, 7, 8, 9, 15, 16, 17, 31, 32, 63, 64, 100, 127, 128, 129, 150, 190, 191, 192 };
    static const int xs[] = { 0, 1, 2, 3, 5, 8, 31, 64, 100, 127, 128, 129, 200, 254, 255, 256 };
    const int NY = (int)(sizeof ys / sizeof ys[0]), NX = (int)(sizeof xs / sizeof xs[0]);
    long lines = 0, bad = 0;
    for (int batch = 0; batch < 120; batch++) {
        int np = 0, nv = 0;
        while (np < 2048 && nv + 10 <= 6144) {
            r3d_poly *p = &wp[np++];
            memset(p, 0, sizeof *p);
            p->vertices = (uint16_t)nv;
            p->alpha = 0x3F;
            int kind = rr(0, 9);
            int n = kind < 4 ? 3 : kind < 7 ? 4 : rr(3, 10);
            int wb = rr(1, 0xFFFFF);
            for (int i = 0; i < n; i++) {
                r3d_vertex *v = &wv[nv++];
                if (kind < 6) { v->x = xs[rr(0, NX - 1)]; v->y = ys[rr(0, NY - 1)]; } /* dense corner cases */
                else if (kind < 9) { v->x = rr(0, 256); v->y = rr(0, 192); }
                else { v->x = rr(-300, 600); v->y = rr(-100, 400); }   /* off-screen and wrapping products */
                v->z = rr(0, 0xFFFFFF);
                v->w = (rnd() & 3) ? wb + rr(-wb / 2, wb / 2) : rr(1, 0xFFFFFF);
                if (v->w < 1) v->w = 1;
                if (rnd() % 8 == 0) v->w = wb & ~0xFF;    /* equal W: linear edges */
                v->s = (int16_t)rr(-32768, 32767); v->t = (int16_t)rr(-32768, 32767);
                v->color = (rnd() & 1) ? 0x3FFFF : rnd() & 0x3FFFF;
                p->size++;
            }
            uint32_t mx = 0;
            for (int i = 0; i < n; i++) if ((uint32_t)wv[p->vertices + i].w > mx) mx = (uint32_t)wv[p->vertices + i].w;
            int sh = 0;
            while ((mx >> sh) > 0xFFFF) sh += 4;
            if (sh == 0) while (sh > -12 && mx && (mx << -(sh - 4)) <= 0xFFFF) sh -= 4;
            p->wShift = (int8_t)sh;
            p->clockwise = rnd() & 1; p->crossed = n == 4 && (rnd() % 6) == 0;
            p->wBuffer = rnd() & 1; p->textureFmt = (uint8_t)(rnd() & 1);
            p->alpha = (rnd() % 8) ? 0x3F : 0; p->mode = (uint8_t)(rnd() & 3); p->id = (uint8_t)(rnd() & 1);
        }
        c.disp3DCnt = (rnd() & 1) ? 0x20 : 0;
        int restart = rr(0, 47) * 4;
        bad += r3df_test_walk(&c, np, 0) + r3df_test_walk(&c, np, restart);
        for (int i = 0; i < np; i++) { int t = 1000, b = -1000; for (int j = 0; j < wp[i].size; j++) { int y = wv[wp[i].vertices + j].y; t = y < t ? y : t; b = y > b ? y : b; } lines += b - t; }
    }
    printf("  r3df: incremental edge walk vs per-line on ~%ld polygon-lines (bands from line 0 and from a random band): %ld differ\n", lines, bad);
    CHECK(bad == 0);
}

/* ---- r3d6: the stepping walker (r3df_w2_band) on generated polygons ----
 * Polygons of the kinds it takes and around them: two chains of vertices down the screen (triangles, quads,
 * trapezoids with horizontal ends, up to 8 vertices), sides Y-major, vertical, exactly diagonal and some X-major
 * (where it must stop), either winding, crossed quads, any start vertex; W equal along an edge, equal on both
 * sides at each height (the ground quads of a tilted camera: the shared sides), linear (bits 1-7 clear), tiny, or
 * spread over 16 bits; Z and T the same on both sides or not; W- and Z-buffered; with and without a texture;
 * opaque, translucent (blending on and off) and with the single-pass kernels' flags; edge marking on and off (the
 * hidden right edge pixel). Against the per-line walk (every line it makes: bounds, edge values, visibility) and
 * against the band walker (every kernel call of every polygon-band: the kernel, each field its path sets, the
 * spans left to r3df_draw_span, the lines' drawn ranges and stencil marks), from line 0 and from a random band */
static void walk2_tests(void) {
    static r3d_poly wp[2048];
    static r3d_vertex wv[2048 * 8];
    static uint32_t kf[2048];
    r3d_ctx c;
    memset(&c, 0, sizeof c);
    c.polys = wp; c.verts = wv;
    long made[3] = { 0, 0, 0 }, madeC[3] = { 0, 0, 0 }, lines0 = 0, bad0 = 0, bad1 = 0, bad2 = 0, polyLines = 0;
    extern int r3df_use_asm;
    for (int batch = 0; batch < 160; batch++) {
        int np = 0, nv = 0;
        while (np < 2048) {
            r3d_poly *p = &wp[np];
            memset(p, 0, sizeof *p);
            p->vertices = (uint16_t)nv;
            /* the two chains: heights y[0] < ... , each chain's x at some of them */
            int nl = rr(1, 3), nr = rr(1, 3);              /* edges per chain */
            int flatTop = rr(0, 2) == 0, flatBot = rr(0, 2) == 0;
            int y0 = rr(0, 180), ys[5], xl[4], xr[4], yl[4], yr[4];
            int maxdy = (rnd() & 3) ? rr(1, 40) : rr(1, 191);
            ys[0] = y0;
            for (int i = 1; i < 5; i++) { ys[i] = ys[i - 1] + rr(1, maxdy); if (ys[i] > 192) ys[i] = 192; }
            int steep = rr(0, 9);                         /* 0: some X-major sides; 1: diagonals; else Y-major */
            int same = rr(0, 2) == 0;                     /* both chains turn at the same heights */
            if (same) nr = nl;
            int yb = ys[nl > nr ? nl : nr];
            if (yb <= y0) { continue; }
            int x = rr(0, 256);
            int wdt = rr(0, 3) ? rr(0, 60) : rr(0, 256);
            xl[0] = x; yl[0] = y0; xr[0] = flatTop ? (x + wdt > 256 ? 256 : x + wdt) : x; yr[0] = y0;
            for (int i = 1; i <= nl; i++) {
                yl[i] = i == nl ? yb : ys[i];
                int dy = yl[i] - yl[i - 1], lim = steep == 0 ? dy * 3 + 2 : dy;
                int d = steep == 1 ? ((rnd() & 1) ? dy : -dy) : (rnd() & 3) ? rr(-lim, lim) : 0;
                xl[i] = xl[i - 1] + d; if (xl[i] < 0) xl[i] = 0; if (xl[i] > 256) xl[i] = 256;
            }
            for (int i = 1; i <= nr; i++) {
                yr[i] = i == nr ? yb : ys[i];
                int dy = yr[i] - yr[i - 1], lim = steep == 0 ? dy * 3 + 2 : dy;
                int d = steep == 1 ? ((rnd() & 1) ? dy : -dy) : (rnd() & 3) ? rr(-lim, lim) : 0;
                xr[i] = xr[i - 1] + d; if (xr[i] < 0) xr[i] = 0; if (xr[i] > 256) xr[i] = 256;
                if (same && rr(0, 3)) xr[i] = xl[i] + wdt > 256 ? 256 : xl[i] + wdt;
            }
            if (!flatBot) xr[nr] = xl[nl];
            /* the vertex list: down the left chain, up the right one (the top and bottom vertices once when shared) */
            int vx[8], vy[8], side[8], n = 0;
            for (int i = 0; i <= nl; i++) { vx[n] = xl[i]; vy[n] = yl[i]; side[n++] = 0; }
            for (int i = nr; i >= 0; i--) {
                if ((i == nr && !flatBot) || (i == 0 && !flatTop)) continue;
                vx[n] = xr[i]; vy[n] = yr[i]; side[n++] = 1;
            }
            if (n < 3) continue;
            /* W, Z, S, T */
            int wkind = rr(0, 7), wb = rr(1, 0xFFFF), shr = rr(0, 2) != 0;
            int zb = rr(0, 0xFFFFFF), zkind = rr(0, 3), tb = rr(-2000, 2000), sb = rr(-2000, 2000), sof = rr(-300, 300);
            int rot = rr(0, n - 1), rev = rnd() & 1;
            for (int i = 0; i < n; i++) {
                int j = (i + rot) % n;
                if (rev) j = (n - j) % n;                 /* the other winding, still starting anywhere */
                r3d_vertex *v = &wv[nv + i];
                v->x = vx[j]; v->y = vy[j];
                /* by height (the same on both sides where they turn at the same heights) or per vertex */
                uint32_t hy = (uint32_t)vy[j] * 2654435761u;
                uint32_t hv = shr ? hy : hy ^ ((uint32_t)j * 40503u + 977u);
                hv ^= hv >> 15; hv *= 2246822519u; hv ^= hv >> 13;
                switch (wkind) {
                case 0: v->w = wb; break;                                   /* equal W */
                case 1: v->w = wb & ~0xFF; break;                           /* linear */
                case 2: v->w = 1 + (int)(hv % 3); break;                    /* tiny */
                case 3: v->w = 1 + (int)(hv % 0xFFFF); break;               /* anything */
                case 5: v->w = 1 + (int)(hv % (uint32_t)(wb / 4 + 1)); break; /* anything below a bound */
                case 4: v->w = (wb & ~0xFF) + ((hv & 7) == 0 ? 0x100 : 0); break; /* linear and not, mixed */
                default: v->w = wb / 2 + 1 + (int)(hv % (uint32_t)(wb / 2 + 1)); break; /* within a factor of two */
                }
                if (v->w < 1) v->w = 1;
                v->z = zkind == 0 ? zb : zkind == 1 ? (int)((hy >> 8) & 0xFFFFFF) : (int)(hv & 0xFFFFFF);
                v->t = (int16_t)(zkind == 3 ? (int)(hv % 4000) - 2000 : tb + (int)((hy >> 4) % 512));
                v->s = (int16_t)(sb + (int)((hy >> 12) % 700) + (side[j] ? sof : 0) + (zkind == 2 ? (int)(hv % 9) : 0));
                v->color = 0x3FFFF;
            }
            if (rr(0, 15) == 0) wv[nv + rr(0, n - 1)].color = 0x12345; /* Gouraud: not the stepping walker's */
            uint32_t mx = 0;
            for (int i = 0; i < n; i++) if ((uint32_t)wv[nv + i].w > mx) mx = (uint32_t)wv[nv + i].w;
            int sh = 0;
            while ((mx >> sh) > 0xFFFF) sh += 4;
            if (rr(0, 3) == 0) while (sh > -12 && (mx << -(sh - 4)) <= 0xFFFF) sh -= 4;
            p->wShift = (int8_t)sh;
            p->size = (uint8_t)n;
            /* the winding flag as the list is (the right way round), wrong for 1 in 16 (the sides cross) */
            p->clockwise = (uint8_t)(rev ? 1 : 0);
            if (rr(0, 15) == 0) p->clockwise ^= 1;
            if (n == 4 && rr(0, 3) == 0) { r3d_vertex t = wv[nv + 2]; wv[nv + 2] = wv[nv + 3]; wv[nv + 3] = t; p->crossed = 1; }
            p->wBuffer = rr(0, 3) == 0; p->textureFmt = (uint8_t)(rr(0, 7) != 0);
            p->alpha = (uint8_t)(rr(0, 15) ? (rr(0, 3) ? 0x3F : rr(1, 0x3E)) : 0);
            p->mode = (uint8_t)(rr(0, 11) ? rr(0, 2) : 3); p->id = (uint8_t)(rnd() & 63); p->fog = rnd() & 1;
            int kk = rr(0, 3);
            kf[np] = kk == 0 ? R3DF_KF_WHITE : kk == 1 ? (R3DF_KF_TRANS | R3DF_KF_BLEND) : kk == 2 ? R3DF_KF_TRANS : 0;
            for (int i = 0; i < n; i++) { int t = 1000, b = -1000; for (int j = 0; j < n; j++) { int y = wv[nv + j].y; t = y < t ? y : t; b = y > b ? y : b; } if (!i) polyLines += b - t; }
            nv += n; np++;
        }
        c.disp3DCnt = (uint32_t)(((rnd() & 1) ? 0x20 : 0) | ((rnd() & 1) ? 0x08 : 0));
        int restart = rr(0, 5) * 32;
        long m0[2] = { 0, 0 };
        bad0 += r3df_test_walk2(&c, np, 0, 0, kf, m0) + r3df_test_walk2(&c, np, restart, 0, kf, m0);
        lines0 += m0[0];
        bad1 += r3df_test_walk2(&c, np, 0, 1, kf, made) + r3df_test_walk2(&c, np, restart, 1, kf, made);
#if defined(__arm__)
        /* (the lines the assembler made above, made by the C body) */
        r3df_use_asm = 0;
        bad2 += r3df_test_walk2(&c, np, 0, 1, kf, madeC) + r3df_test_walk2(&c, np, restart, 1, kf, madeC);
        r3df_use_asm = 1;
#endif
    }
    printf("  r3df walk2: %ld polygon-lines generated; the stepping walker's lines against the per-line walk: %ld made, %ld differ;"
        " its polygon-bands against the band walker's kernel calls: %ld calls on %ld lines, %ld bands differ\n",
        polyLines, lines0, bad0, made[0], made[1], bad1);
    CHECK(bad0 == 0);
    CHECK(bad1 == 0);
#if defined(__arm__)
    printf("  r3df walk2: %ld of those lines made by r3df_w2_lines_arm (the rest of its polygons' lines by the band walker); with the C body alone: %ld calls on %ld lines, %ld bands differ\n",
        made[2], madeC[0], madeC[1], bad2);
    CHECK(bad2 == 0);
    CHECK(made[2] > polyLines / 10); /* (the assembler's polygons: textured, Z-buffered, no hidden edge pixel) */
    CHECK(madeC[1] > polyLines / 2 && madeC[2] == 0);
#else
    CHECK(made[1] > polyLines / 2);
#endif
    CHECK(lines0 > polyLines / 2);   /* (twice over the list: more than a quarter of the lines are its own) */
    CHECK(made[0] > polyLines / 4);
}

/* ---- r3d8: the general stepping walker (r3df_w3_band) on generated polygons of every class it takes ----
 * W-buffered with equal and unequal W (linear edges, equal W, tiny, anything, within a factor of two), Z-buffered;
 * flat and Gouraud with every sign of each colour's change along an edge (and equal colours); textured or not;
 * opaque, translucent (alpha below 31 with blending on and off), shadows and shadow masks; sides Y-major, vertical,
 * diagonal and X-major of both directions (shallow to nearly horizontal), horizontal ends, either winding, crossed
 * quads; polygons that start or end inside a band, one-line polygons, sides at or past the screen's right edge
 * (coordinates up to 300, and a few up to 520: not its sides); edge marking on and off (the hidden edge pixels on
 * both ends). Against the per-line walk (every line it makes) and the band walker (every kernel call of every
 * polygon-band, its drawn ranges and stencil marks), from line 0 and from a random band */
/* walk3_tests' polygons (perf/small-poly: shared with small_tests): a list of 2048 into wp / wv / kf, the generated
 * polygon-lines by class into cls[8] and *polyLines. small > 0: polygons of a few lines (vertex steps of 1 to small
 * lines), equal-depth and new-depth polygons too */
static int gen_walk_polys(r3d_poly *wp, r3d_vertex *wv, uint32_t *kf, int small, long *cls, long *polyLinesP) {
    int np = 0, nv = 0;
    long polyLines = 0;
    while (np < 2048) {
        r3d_poly *p = &wp[np];
        memset(p, 0, sizeof *p);
        p->vertices = (uint16_t)nv;
        int nl = rr(1, 3), nr = rr(1, 3);
        int flatTop = rr(0, 2) == 0, flatBot = rr(0, 2) == 0;
        int y0 = rr(0, 191), ys[5], xl[4], xr[4], yl[4], yr[4];
        int maxdy = small ? (rr(0, 3) == 0 ? 1 : rr(1, small)) : rr(0, 7) == 0 ? 1 : (rnd() & 3) ? rr(1, 40) : rr(1, 191);
        ys[0] = y0;
        for (int i = 1; i < 5; i++) { ys[i] = ys[i - 1] + rr(1, maxdy); if (ys[i] > 192) ys[i] = 192; }
        int steep = rr(0, 5);                         /* 0, 1: X-major sides (1: nearly horizontal); 2: diagonals */
        int same = rr(0, 2) == 0;
        if (same) nr = nl;
        int yb = ys[nl > nr ? nl : nr];
        if (yb <= y0) continue;
        int xmax = rr(0, 15) == 0 ? 520 : rr(0, 3) == 0 ? 300 : 256;
        int x = rr(0, xmax);
        int wdt = rr(0, 3) ? rr(0, 60) : rr(0, 256);
        xl[0] = x; yl[0] = y0; xr[0] = flatTop ? (x + wdt > xmax ? xmax : x + wdt) : x; yr[0] = y0;
        for (int i = 1; i <= nl; i++) {
            yl[i] = i == nl ? yb : ys[i];
            int dy = yl[i] - yl[i - 1], lim = steep == 0 ? dy * 3 + 2 : steep == 1 ? dy * 40 + 2 : dy;
            int d = steep == 2 ? ((rnd() & 1) ? dy : -dy) : (rnd() & 3) ? rr(-lim, lim) : 0;
            xl[i] = xl[i - 1] + d; if (xl[i] < 0) xl[i] = 0; if (xl[i] > xmax) xl[i] = xmax;
        }
        for (int i = 1; i <= nr; i++) {
            yr[i] = i == nr ? yb : ys[i];
            int dy = yr[i] - yr[i - 1], lim = steep == 0 ? dy * 3 + 2 : steep == 1 ? dy * 40 + 2 : dy;
            int d = steep == 2 ? ((rnd() & 1) ? dy : -dy) : (rnd() & 3) ? rr(-lim, lim) : 0;
            xr[i] = xr[i - 1] + d; if (xr[i] < 0) xr[i] = 0; if (xr[i] > xmax) xr[i] = xmax;
            if (same && rr(0, 3)) xr[i] = xl[i] + wdt > xmax ? xmax : xl[i] + wdt;
        }
        if (!flatBot) xr[nr] = xl[nl];
        int vx[8], vy[8], side[8], n = 0;
        for (int i = 0; i <= nl; i++) { vx[n] = xl[i]; vy[n] = yl[i]; side[n++] = 0; }
        for (int i = nr; i >= 0; i--) {
            if ((i == nr && !flatBot) || (i == 0 && !flatTop)) continue;
            vx[n] = xr[i]; vy[n] = yr[i]; side[n++] = 1;
        }
        if (n < 3) continue;
        int wkind = rr(0, 7), wb = rr(1, 0xFFFF), shr = rr(0, 2) != 0;
        int zb = rr(0, 0xFFFFFF), zkind = rr(0, 3), tb = rr(-2000, 2000), sb = rr(-2000, 2000), sof = rr(-300, 300);
        int ckind = rr(0, 3); /* colours: 0 flat, 1 per vertex, 2 per height, 3 one component changes */
        uint32_t cbase = rnd() & 0x3FFFF;
        /* a polygon of no height: its one line's sides are horizontal, or points (EXP-0118) where the vertices share their X */
        const int none = rr(0, 15) == 0, few = rr(0, 2);
        if (none) for (int i = 0; i < n; i++) { vy[i] = y0; if (few) vx[i] = few == 1 ? xl[0] : xl[0] + rr(0, 1); }
        int rot = rr(0, n - 1), rev = rnd() & 1;
        for (int i = 0; i < n; i++) {
            int j = (i + rot) % n;
            if (rev) j = (n - j) % n;
            r3d_vertex *v = &wv[nv + i];
            v->x = vx[j]; v->y = vy[j];
            uint32_t hy = (uint32_t)(none ? vy[j] + j : vy[j]) * 2654435761u;
            uint32_t hv = shr ? hy : hy ^ ((uint32_t)j * 40503u + 977u);
            hv ^= hv >> 15; hv *= 2246822519u; hv ^= hv >> 13;
            switch (wkind) {
            case 0: v->w = wb; break;
            case 1: v->w = wb & ~0xFF; break;
            case 2: v->w = 1 + (int)(hv % 3); break;
            case 3: v->w = 1 + (int)(hv % 0xFFFF); break;
            case 5: v->w = 1 + (int)(hv % (uint32_t)(wb / 4 + 1)); break;
            case 4: v->w = (wb & ~0xFF) + ((hv & 7) == 0 ? 0x100 : 0); break;
            default: v->w = wb / 2 + 1 + (int)(hv % (uint32_t)(wb / 2 + 1)); break;
            }
            if (v->w < 1) v->w = 1;
            v->z = zkind == 0 ? zb : zkind == 1 ? (int)((hy >> 8) & 0xFFFFFF) : (int)(hv & 0xFFFFFF);
            if (hv >> 26 == 5) v->z = -1 - (int)(hv & 0xFF); /* (in front of the near plane: seen in scenes) */
            v->t = (int16_t)(zkind == 3 ? (int)(hv % 4000) - 2000 : tb + (int)((hy >> 4) % 512));
            v->s = (int16_t)(sb + (int)((hy >> 12) % 700) + (side[j] ? sof : 0) + (zkind == 2 ? (int)(hv % 9) : 0));
            v->color = ckind == 0 ? cbase : ckind == 1 ? (rnd() & 0x3FFFF) : ckind == 2 ? ((hv >> 3) & 0x3FFFF) :
                (cbase & ~0x3Fu) | (uint32_t)rr(0, 63);
        }
        uint32_t mx = 0;
        for (int i = 0; i < n; i++) if ((uint32_t)wv[nv + i].w > mx) mx = (uint32_t)wv[nv + i].w;
        int sh = 0;
        while ((mx >> sh) > 0xFFFF) sh += 4;
        if (rr(0, 3) == 0) while (sh > -12 && (mx << -(sh - 4)) <= 0xFFFF) sh -= 4;
        p->wShift = (int8_t)sh;
        p->size = (uint8_t)n;
        p->clockwise = (uint8_t)(rev ? 1 : 0);
        if (rr(0, 15) == 0) p->clockwise ^= 1;
        if (n == 4 && rr(0, 3) == 0) { r3d_vertex t = wv[nv + 2]; wv[nv + 2] = wv[nv + 3]; wv[nv + 3] = t; p->crossed = 1; }
        p->wBuffer = rr(0, 2) != 0; p->textureFmt = (uint8_t)(rr(0, 3) != 0);
        p->alpha = (uint8_t)(rr(0, 31) ? (rr(0, 3) ? 0x3F : rr(1, 0x3E)) : 0);
        p->mode = (uint8_t)(rr(0, 5) ? rr(0, 2) : 3); p->id = (uint8_t)(rr(0, 1) ? 0 : rnd() & 63); p->fog = rnd() & 1;
        if (small) { p->depthTestEqual = (uint8_t)(rr(0, 7) == 0); p->transNewDepth = (uint8_t)(rr(0, 3) == 0); }
        int kk = rr(0, 3);
        kf[np] = kk == 0 ? R3DF_KF_WHITE : kk == 1 ? (R3DF_KF_TRANS | R3DF_KF_BLEND) : kk == 2 ? R3DF_KF_TRANS : 0;
        int t = 1000, b = -1000, flat = 1, xm = 0;
        for (int j = 0; j < n; j++) {
            const r3d_vertex *v = &wv[nv + j], *u = &wv[nv + (j + 1) % n];
            t = v->y < t ? v->y : t; b = v->y > b ? v->y : b; flat &= v->color == wv[nv].color;
            xm |= abs(u->x - v->x) > abs(u->y - v->y) && u->y != v->y;
        }
        long h = b > t ? b - t : 1;
        polyLines += h;
        if (p->wBuffer) cls[0] += h;
        if (!flat) cls[1] += h;
        if (!p->textureFmt) cls[2] += h;
        if (p->mode == 3) cls[3] += h;
        if (xm) cls[4] += h;
        if (p->alpha < 31 || (kf[np] & R3DF_KF_TRANS)) cls[5] += h;
        if (p->crossed) cls[6] += h;
        if (h == 1) cls[7] += h;
        nv += n; np++;
    }
    *polyLinesP += polyLines;
    return np;
}

/* EXP-0118: spans with W * width between 2^23 and 2^25: every kernel for perspective W spans, which step the factor,
 * against the generic one dividing it at every pixel (R3DF_KF_DIV): all classes and texel sizes, mirrored textures, W of any
 * two sizes, 1 to 511 pixels wide of which 256 at most are drawn, from their side or a pixel further on, over depths that hide none, some, or runs at the ends
 * (r3df_p1_trim_arm) */
static void wide_tests(void) {
    static uint32_t pa[3 * 256 + 8], pb[3 * 256 + 8], lut[2][256];
    static uint8_t t8[64 * 64], st[256];
    static uint16_t t16[64 * 64];
    static const uint32_t kf[R3DF_KB_COUNT] = { [R3DF_KB_WHITE] = R3DF_KF_WHITE, [R3DF_KB_MOD] = 0, [R3DF_KB_GOUR] = R3DF_KF_GOUR,
        [R3DF_KB_TRANS] = R3DF_KF_TRANS | R3DF_KF_BLEND, [R3DF_KB_TRANS_ND] = R3DF_KF_TRANS | R3DF_KF_BLEND | R3DF_KF_NEWD };
    long spans = 0, wide = 0, drawn = 0, bad = 0, worst = 0;
    for (int i = 0; i < 256; i++) { /* (an opaque class's texels have alpha 0 or 63) */
        lut[0][i] = (rnd() & 0x3FFFF) | (rnd() % 4 ? 0xFC0000 : 0);
        lut[1][i] = (rnd() & 0x3FFFF) | (rnd() % 3 ? (rnd() & 63) << 18 : 0xFC0000);
    }
    for (int i = 0; i < 64 * 64; i++) { t8[i] = (uint8_t)rnd(); t16[i] = (uint16_t)(rnd() & 255); }
    r3df_poly P; r3d_poly p;
    memset(&P, 0, sizeof P); memset(&p, 0, sizeof p); P.p = &p;
    for (int rep = 0; rep < 60000; rep++) {
        const int K = rnd() % 4 ? rr(128, 511) : rr(1, 511), k0 = rnd() & 1 ? 0 : rr(0, K < 256 ? K - 1 : 255), n = K - k0 < 256 - k0 ? K - k0 : 256 - k0, kb = (int)(rnd() % R3DF_KB_COUNT), w16 = rnd() & 1, fl = rnd() & 1;
        uint32_t w0 = rnd() % 4 ? (uint32_t)rr(0x4000, 0xFFFF) : 1u + (rnd() & 0xFFFFu) % (1u << rr(1, 16));
        uint32_t w1 = rnd() % 4 ? (uint32_t)rr(0x4000, 0xFFFF) : 1u + (rnd() & 0xFFFFu) % (1u << rr(1, 16));
        if (w0 > 0xFFFF) w0 = 0xFFFF;
        if (w1 > 0xFFFF) w1 = 0xFFFF;
        if (rnd() % 32 == 0) w1 = w0;
        if (rnd() % 64 == 0) w1 = 0; /* (the factor is 256 but for the first pixel) */
        r3df_kspan a, b;
        memset(&a, 0, sizeof a);
        a.S = rr(-30000, 30000) * 4096; a.dS = rr(-30000, 30000) * 16; a.T = rr(-30000, 30000) * 4096; a.dT = rr(-30000, 30000) * 16;
        a.R = rr(0, 504) << 12; a.G = rr(0, 504) << 12; a.B = rr(0, 504) << 12;
        a.dR = (rr(0, 504) - (a.R >> 12)) * 16; a.dG = (rr(0, 504) - (a.G >> 12)) * 16; a.dB = (rr(0, 504) - (a.B >> 12)) * 16;
        a.D = w0 << 8; a.dD = w1 - w0; a.n = (uint32_t)n; a.st = st;
        a.tex8 = w16 ? 0 : t8; a.tex16 = w16 ? t16 : 0; a.lut = lut[kb >= R3DF_KB_TRANS]; a.maskS = a.maskT = 63; a.shT = 6;
        a.fbS = fl && rnd() % 2 ? 64 : 0; a.fbT = fl && rnd() % 2 ? 64 : 0;
        a.loS = a.loT = INT32_MIN; a.hiS = a.hiT = INT32_MAX;
        if (fl && !a.fbS && rnd() % 2) { a.loS = 0; a.hiS = 63; }
        a.color = kb == R3DF_KB_WHITE ? 0xFFFFFF : rnd() & 0xFFFFFF; if (!(a.color >> 18)) a.color |= 1u << 18;
        if (kb < R3DF_KB_TRANS) a.color |= 0xFC0000;
        a.polyId = rnd() & 63; a.attr = a.attrI = a.polyId; a.fogBit = (rnd() & 1) << 13 | 0x20000; a.attr |= 0x4000;
        a.e0 = rnd() & 1 ? 0 : rr(0, n); a.e1 = a.e0 ? rr(a.e0, n) : n;
        a.dsh = a.dsk = 8; a.dlsh = (uint32_t)(rnd() % 3) * 4; a.poly = &P; a.co = 1024 * 4 / 2; /* depth, attributes, colours */
        a.flags = kf[kb] | (w16 ? R3DF_KF_TEX16 : R3DF_KF_TEX8) | (fl ? R3DF_KF_FLIP : 0) | R3DF_KF_WBUF | R3DF_KF_PERSP | R3DF_KF_NOEND;
        b = a;
        a.q = k0; a.den = K; a.c = (int32_t)w0; a.dden = (int32_t)w1; a.flags |= R3DF_KF_DIV;
        if (w0 == w1) { b.den = K; b.c = 256; b.q = k0 * 256 / K; b.r = k0 * 256 % K; }
        else {
            const uint64_t num = (uint64_t)w0 * (uint32_t)k0 * 256, dn = (uint64_t)w1 * (uint32_t)(K - k0) + (uint64_t)w0 * (uint32_t)k0;
            b.q = dn ? (int32_t)(num / dn) : 0; b.r = dn ? (int32_t)(num % dn) : 0;
            b.den = (int32_t)dn; b.dden = (int32_t)(w0 - w1); b.c = (int32_t)(w0 << 8) - b.q * b.dden;
        }
        b.m = 256 / K;
        const int hide = rnd() % 4;
        const int32_t mid = (int32_t)(((w0 + w1) / 2) << a.dlsh);
        for (int i = 0; i < 256; i++) {
            pa[i] = hide == 0 ? 0xFFFFFF : hide == 1 ? rnd() & 0xFFFFFF : hide == 2 ? (uint32_t)mid : (i < n / 3 || i > n - n / 4) ? 0 : 0xFFFFFF;
            pa[256 + i] = (rnd() & 0x3F) | (rnd() % 3 ? 0 : 0x1000 | (rnd() & 63) << 6) | (rnd() & 1) << 13; pa[512 + i] = (rnd() & 0xFFFFFF) | 1u << 26;
        }
        memcpy(pa + 768, "behind the planes, 32 bytes long", 32); memcpy(pb, pa, sizeof pa);
        uint32_t before = 0; for (int i = 0; i < 256; i++) before += pa[512 + i];
        a.dp = (int32_t *)pa; b.dp = (int32_t *)pb;
        r3df_k_generic(&a);
        r3df_ktab[kb][w16][2][fl](&b);
        spans++; const uint64_t den = (uint64_t)(w0 > w1 ? w0 : w1) * (uint32_t)K; wide += den >= 1u << 23; if ((long)(den >> 10) > worst) worst = (long)(den >> 10);
        uint32_t after = 0; for (int i = 0; i < 256; i++) after += pa[512 + i]; drawn += after != before;
        if (memcmp(pa, pb, sizeof pa) && bad++ < 4) printf("  r3df wide: span %d (kernel %d %d %d, W %u to %u, %d pixels, depths %d) differs\n", rep, kb, w16, fl, w0, w1, K, hide);
    }
    printf("  r3df wide: %ld W spans stepped and divided, %ld with W * width from 2^23 on (up to %ld * 2^10), %ld drew; %ld differ\n", spans, wide, worst, drawn, bad);
    CHECK(bad == 0);
    CHECK(wide > spans / 3 && worst > 32000 && drawn > spans / 3);
}

static void walk3_tests(void) {
    static r3d_poly wp[2048];
    static r3d_vertex wv[2048 * 8];
    static uint32_t kf[2048];
    r3d_ctx c;
    memset(&c, 0, sizeof c);
    c.polys = wp; c.verts = wv;
    long made[4] = { 0, 0, 0, 0 }, madeC[4] = { 0, 0, 0, 0 }, lines0 = 0, bad0 = 0, bad1 = 0, bad2 = 0, polyLines = 0;
    static uint8_t t8[64 * 32];
    static uint16_t t16[64 * 32];
    static uint32_t tl[768];
    long white[2] = { 0, 0 }, badW = 0;
    for (int i = 0; i < 64 * 32; i++) { t8[i] = (uint8_t)rnd(); t16[i] = (uint16_t)(rnd() & 255); }
    for (int i = 0; i < 768; i++) tl[i] = (rnd() & 0x3FFFF) | (i >= 512 && rr(0, 1) ? rnd() % 63 << 18 : i >= 256 || rr(0, 3) ? 0xFC0000u : 0);
    extern int r3df_use_asm, r3df_cuts;
    /* (no frame is open and the lines hold random depths: not what the last frame of the parts before knew of its clear plane) */
    const int cuts = r3df_cuts;
    r3df_cuts &= ~(R3DF_CUT_SOLID | R3DF_CUT_FAR | R3DF_CUT_LAZY);
    long cls[8] = { 0 }; /* polygon-lines generated: W, Gouraud, untextured, shadow, X-major side, translucent, crossed, one line */
    for (int batch = 0; batch < 200; batch++) {
        int np = gen_walk_polys(wp, wv, kf, 0, cls, &polyLines);
        c.disp3DCnt = (uint32_t)(((rnd() & 1) ? 0x20 : 0) | ((rnd() & 1) ? 0x08 : 0));
        int restart = rr(0, 5) * 32;
        long m0[2] = { 0, 0 };
        bad0 += r3df_test_walk3(&c, np, 0, 0, kf, m0) + r3df_test_walk3(&c, np, restart, 0, kf, m0);
        lines0 += m0[0];
        if (batch % 8 == 0) badW += r3df_test_walk3_white(&c, np, t8, t16, tl, white);
        r3df_walk2 |= R3DF_W3_NOCLIP; /* (the calls recorded: a clipped translucent span is C's three) */
        bad1 += r3df_test_walk3(&c, np, 0, 1, kf, made) + r3df_test_walk3(&c, np, restart, 1, kf, made);
#if defined(__arm__)
        /* (the lines the assembler made above, made by the C body) */
        r3df_use_asm = 0;
        bad2 += r3df_test_walk3(&c, np, 0, 1, kf, madeC) + r3df_test_walk3(&c, np, restart, 1, kf, madeC);
        r3df_use_asm = 1;
#endif
        r3df_walk2 &= ~R3DF_W3_NOCLIP;
    }
    printf("  r3df walk3: %ld polygon-lines generated (W-buffered %ld, Gouraud %ld, untextured %ld, shadows %ld, an X-major side"
        " %ld, translucent %ld, crossed quads %ld, one-line %ld); the general walker's lines against the per-line walk: %ld"
        " made, %ld differ; its polygon-bands against the band walker's kernel calls: %ld calls on %ld lines, %ld bands differ\n",
        polyLines, cls[0], cls[1], cls[2], cls[3], cls[4], cls[5], cls[6], cls[7], lines0, bad0, made[0], made[1], bad1);
    printf("  r3df walk3: the W-buffered polygons textured, white and translucent, drawn: %ld pixels on %ld lines, %ld bands differ from the band walker's two-pass kernels\n",
        white[0], white[1], badW);
    CHECK(badW == 0 && white[0] > 100000);
    CHECK(bad0 == 0);
    CHECK(bad1 == 0);
    CHECK(lines0 > polyLines / 2);
#if defined(__arm__)
    printf("  r3df walk3: %ld of those lines made by r3df_w3_lines_arm (W-buffered polygons; the lines it does not make by the C body); with the C body alone: %ld calls on %ld lines, %ld bands differ\n",
        made[2], madeC[0], madeC[1], bad2);
    printf("  r3df walk3: %ld lines of the Z-buffered polygons made by r3df_w3z_poly_arm (of %ld)\n", made[3], 2 * (polyLines - cls[0]));
    CHECK(made[3] > (polyLines - cls[0]) / 2);
    CHECK(bad2 == 0);
    CHECK(made[2] > polyLines / 4);
    CHECK(madeC[1] > polyLines / 2 && madeC[2] == 0);
#else
    CHECK(made[1] > polyLines / 2);
#endif
    r3df_cuts = cuts;
}

/* perf/small-poly: the small-polygon path (r3df_small_poly) against the band walker (r3df_band_poly), every kernel call
 * of every polygon-band recorded (which kernel, every field its path sets, r3df_draw_span's spans), the drawn ranges
 * and stencil marks: walk3_tests' polygons of every class (W and Z, flat and Gouraud, textured or not, shadows and
 * masks, translucent with and without blending, equal-depth and new-depth, fog bit, crossed quads, X-major and
 * horizontal sides, one-line polygons, sides past the right edge and past 511, W from 1 to 0xFFFF with every shift),
 * edge marking on and off; two of three batches polygons of a few lines (bands of at most 8 lines compared), the
 * third any height (every band compared: the path is exact at any height) */
#if defined(__arm__)
/* a flat-on polygon's lines in assembler (r3dx_small_arm.S) against r3df_small_poly: every kernel call recorded */
typedef struct { uint32_t w[32]; } small_call;
static small_call smallRec[2][400];
static int smallN, smallOn;
static uint8_t smallOver[2][400];
static void small_rec(r3df_kspan *k) {
    if (smallN >= 400) { smallN++; return; }
    uint32_t *o = smallRec[smallOn][smallN++].w;
    memset(o, 0, sizeof(small_call));
    const int one = k->n == 1; /* (one pixel's steps are never read) */
    o[0] = (uint32_t)k->S; o[1] = (uint32_t)k->T; o[2] = k->D; o[3] = (uint32_t)k->R; o[4] = (uint32_t)k->G; o[5] = (uint32_t)k->B;
    if (!one) {
        o[6] = (uint32_t)k->dS; o[7] = (uint32_t)k->dT; o[8] = k->dD; o[9] = (uint32_t)k->dR; o[10] = (uint32_t)k->dG; o[11] = (uint32_t)k->dB;
    }
    o[12] = k->n; o[13] = (uint32_t)(uintptr_t)k->dp; o[14] = (uint32_t)(uintptr_t)k->st; o[15] = k->attr; o[16] = k->attrI;
    /* the interior: none, or [e0, e1) inside the span (all pixels alike: whatever it is) */
    if (k->attr != k->attrI) { o[17] = (uint32_t)k->e0; o[18] = (uint32_t)k->e1; }
    o[19] = k->flags; o[20] = k->onlyTrans; o[21] = (uint32_t)k->co; o[22] = k->color; o[23] = k->fbS; o[24] = (uint32_t)(uintptr_t)k->poly;
    smallOver[smallOn][smallN - 1] = k->over != 0; /* (every width: r3df_l_oflat reads k->over at any width) */
    /* (a kernel may leave its stepped values behind) */
    k->S = k->T = (int32_t)0x55555555; k->D = 0x55555555;
}
/* EXP-0118: a line's coverage (r3df_cov_arm) from its words and from what was proved of it, the ends (r3df_lnR) and the groups
 * of eight pixels (r3df_full), against a look at every word. What is claimed proved is opaque, as the walkers' claims are */
static void cov_tests(void) {
    extern uint32_t r3df_cov_arm(const uint32_t *, const uint32_t *row, int n);
    static uint32_t rows[4 * 256];
    const struct r3df_solid was = r3df_solid;
    const uint32_t dcovWas = r3df_dcov;
    long bad = 0, by[4] = { 0 }, some = 0;
    for (int rep = 0; rep < 40000; rep++) {
        const int l = rep & 3, kind = rnd() % 4, holes = kind == 0 ? 0 : kind == 1 ? 1 : rr(1, 12);
        uint32_t *const row = rows + l * 256;
        for (int x = 0; x < 256; x++) row[x] = (rnd() & 0x3FFFF) | 0xFC0000 | 0x4000000;
        for (int i = 0; i < holes; i++) row[rnd() & 255] &= ~(rnd() & 1 ? 0xFC0000u : (uint32_t)rr(1, 63) << 18);
        int cov = 3, a = 0, b1 = 255;
        uint32_t whole = 0;
        for (int x = 0; x < 256; x++) if (!(row[x] & 0xFC0000)) cov = 1; else if ((row[x] >> 18 & 63) != 63 && cov == 3) cov = 2;
        while (a < 256 && (row[a] >> 18 & 63) == 63) a++;
        while (b1 >= 0 && (row[b1] >> 18 & 63) == 63) b1--;
        for (int q = 0; q < 32; q++) { int o = 1; for (int x = q * 8; x < q * 8 + 8; x++) o &= (row[x] >> 18 & 63) == 63; whole |= (uint32_t)o << q; }
        if (a > 255) a = 255;
        if (b1 < 0) b1 = 0;
        /* (a claim is some of it; the whole line from the ends is a > b1) */
        if (cov != 3 || (rnd() & 1)) { a = rnd() & 1 ? rr(0, a) : 0; b1 = rnd() & 1 ? rr(b1, 255) : 255; if (cov == 3 && a > b1) b1 = 255; }
        lnR[l].a = (uint8_t)a; lnR[l].b1 = (uint8_t)b1; lnR[l].lo = 0; lnR[l].hi1 = 255;
        r3df_full[l] = rnd() % 4 == 0 ? 0 : whole & (rnd() % 3 ? rnd() | rnd() | rnd() : 0xFFFFFFFFu);
        r3df_solid.ln = rnd() % 8 ? lnR : 0; r3df_solid.fb = rows; r3df_solid.clear0 = rnd() & 1; r3df_dcov = 0;
        some += r3df_solid.ln && r3df_full[l] && (a || b1 < 255);
        const uint32_t got = r3df_cov_arm(row, row, 256);
        if (got != (uint32_t)cov && bad++ < 4) printf("  r3df cov: a %d b1 %d groups %08X (whole %08X): %u for %d\n", a, b1, r3df_full[l], whole, got, cov);
        by[cov]++;
    }
    r3df_solid = was; r3df_dcov = dcovWas;
    memset(r3df_full, 0, sizeof r3df_full);
    printf("  r3df cov: 40000 lines (with a hole %ld, a translucent pixel %ld, opaque %ld; %ld with both proofs), %ld wrong\n", by[1], by[2], by[3], some, bad);
    CHECK(bad == 0 && by[1] > 5000 && by[2] > 5000 && by[3] > 5000 && some > 5000);
}

static void small_arm_tests(void) {
    extern void r3df_small_poly_ref(const r3df_poly *P, int la, int lb, uint32_t d3, r3df_kspan *k);
    extern int r3df_small_lines_arm(const r3df_poly *P, int la, int lb, uint32_t features, r3df_kspan *k, r3df_kernel_fn kernL,
        uint32_t flagsL);
    extern uint8_t r3df_stclear_ref[192];
    extern intptr_t r3df_coline_ref[193];
    r3d_vertex v[10];
    r3d_poly p;
    r3d_ctx c;
    r3df_poly P;
    memset(&c, 0, sizeof c);
    c.verts = v;
    for (int l = 0; l < 192; l++) r3df_coline_ref[l] = -1024 - 4096 * (intptr_t)l;
    int bad = 0, taken = 0, refused = 0, wrong = 0;
    long calls = 0, ones = 0, parts = 0, crossed = 0, lines = 0, proved = 0, unproved = 0, wrongFull = 0, over[2] = { 0, 0 }, wrongOver = 0;
    extern int r3df_cuts;
    const int cuts = r3df_cuts;
    r3df_cuts |= R3DF_CUT_FAR;
    for (int rep = 0; rep < 24000; rep++) {
        memset(&p, 0, sizeof p); memset(&P, 0, sizeof P);
        const int kind = rnd() % 8, sz = rnd() % 4 ? rr(3, 4) : rr(3, 10), box = kind < 4 ? rr(0, 6) : kind < 7 ? 40 : 256;
        const int bx = rr(0, 256), by = rr(0, 192), ws = rr(-3, 6);
        const uint32_t w = rnd() % 16 ? 0x1000u : (uint32_t)rr(0, 40) << 8, col = rnd() & 0x3FFFF;
        const int flatw = rnd() % 32 != 0, gour = rnd() & 1, zflat = rnd() & 1, big = rnd() % 8 == 0;
        p.size = (uint8_t)sz; p.wShift = (int8_t)ws;
        const int32_t zz = (int32_t)(rnd() & 0xFFFFFF);
        for (int i = 0; i < sz; i++) {
            int x = bx + rr(-box, box), y = by + rr(-box, box);
            if (kind == 1) { x = bx + (i == 1 || i == 2 ? box : 0); y = by + (i >= 2 ? box : 0); }
            if (kind == 2 && i) y = v[0].y;
            v[i].x = x < 0 ? 0 : x > 256 ? 256 : x; v[i].y = y < 0 ? 0 : y > 192 ? 192 : y;
            v[i].z = zflat ? zz : (int32_t)(rnd() & 0xFFFFFF);
            if (rnd() % 64 == 0) v[i].z = rnd() & 1 ? 0xFFFFFF - rr(0, 3) : -rr(1, 80); /* (the clear plane's depth; in front of the near plane) */
            v[i].w = (int32_t)(ws >= 0 ? w << ws : w >> -ws << 0);
            if (ws < 0) v[i].w = (int32_t)(w);
            if (!flatw && i == sz - 1) v[i].w += rr(1, 900);
            v[i].s = big ? (int16_t)rnd() : (int16_t)rr(-2048, 2048); v[i].t = big ? (int16_t)rnd() : (int16_t)rr(-2048, 2048);
            v[i].color = gour ? rnd() & 0x3FFFF : col;
        }
        int top = 1000, bot = -1000, flat = 1;
        for (int i = 0; i < sz; i++) { if (v[i].y < top) top = v[i].y; if (v[i].y > bot) bot = v[i].y; flat &= v[i].color == v[0].color; }
        if (top == bot) bot++;
        p.crossed = rnd() % 4 == 0; p.clockwise = rnd() & 1; p.id = rnd() & 63; p.fog = rnd() & 1;
        p.alpha = rnd() % 3 ? 31 : (uint8_t)rr(0, 63); p.sizeS = p.sizeT = 64;
        P.p = &p; P.ctx = &c; P.top = (int16_t)top; P.bot = (int16_t)bot; P.flat = (uint8_t)flat; P.trans = rnd() & 1;
        P.kflags = (rnd() % 4 ? R3DF_KF_TEX8 : 0) | (flat ? 0 : R3DF_KF_GOUR) | (P.trans ? R3DF_KF_TRANS : 0) | (rnd() & 1 ? R3DF_KF_OPAQUETEX : 0);
        P.color = 0xFFFFFF; P.kern = P.kernP = small_rec;
        const uint32_t d3 = (uint32_t)(((rnd() & 1) ? 0x20 : 0) | ((rnd() & 1) ? 8 : 0));
        const int la = rnd() % 4 ? top : rr(top, bot - 1);
        int lb = rnd() % 4 ? bot : rr(la + 1, bot);
        if (lb > 192) lb = 192;
        if (lb > (la | 31) + 1) lb = (la | 31) + 1; /* (inside a band, as r3df_frame's) */
        if (la >= lb) continue;
        r3df_kspan k;
        lnrange rg[2][192], before[192]; /* (what other polygons drew on the lines: nothing on half of them) */
        for (int l = 0; l < 192; l++) {
            before[l] = LN_NONE;
            if (rep & 1) { before[l].lo = (uint8_t)rr(0, 255); before[l].hi1 = (uint8_t)rr(before[l].lo, 255); }
        }
        uint8_t sc[2][192];
        int n[2];
        const uint32_t ww = ws >= 0 ? (uint32_t)v[0].w >> ws : (uint32_t)v[0].w << -ws;
        int want = !(ww & 255);
        for (int i = 1; i < sz; i++) want &= v[i].w == v[0].w;
        n[0] = n[1] = 0;
        /* (a refused one is not drawn: its perspective spans would read a texture) */
        for (int s = 0; s < 2 && want; s++) {
            memcpy(lnR, before, sizeof before);
            for (int l = 0; l < 192; l++) r3df_stclear_ref[l] = 1;
            memset(&k, 0, sizeof k);
            k.color = 0xFFFFFF; k.poly = &P;
            smallOn = s; smallN = 0;
            const lnrange *const solidWas = r3df_solid.ln;
            r3df_solid.ln = rep & 3 ? lnR : 0;
            memset(r3df_full, 0, sizeof r3df_full);
            if (s) r3df_small_poly_fast(&P, la, lb, d3, &k); else r3df_small_poly_ref(&P, la, lb, d3, &k);
            r3df_solid.ln = solidWas;
            /* k->over, which takes a kernel's depth test away: only for a span outside what its line held */
            for (int i = 0; i < smallN && i < 400; i++) {
                const uint32_t *const o = smallRec[s][i].w;
                const int l = (-1024 - (int32_t)o[21]) / 4096;
                const int x = (int)((o[13] - (uint32_t)(uintptr_t)r3df_ringp - (uint32_t)(l * 3 & 63) * 3104u - 1024u) >> 2), e = x + (int)o[12];
                if (!smallOver[s][i]) continue;
                over[s]++;
                wrongOver += !(before[l].lo > before[l].hi1 || e <= before[l].lo || x > before[l].hi1);
            }
            if (s) { /* r3df_full: the groups of eight pixels its spans cover whole, when it is opaque and nearer than the clear plane
                      * (a wireframe, alpha 0, is the C walker's: none) */
                uint32_t want8[192];
                memset(want8, 0, sizeof want8);
                int near = (rep & 3) && p.alpha && !P.trans && (P.kflags & R3DF_KF_OPAQUETEX || !(P.kflags & R3DF_KF_TEX8));
                int all = 1;
                for (int i = 0; i < sz; i++) all &= (uint32_t)v[i].z < 0xFFFFFE;
                near &= all;
                wrongFull += r3df_poly_nearer(&P) != all; /* (r3df_w3z_poly_arm's polygons) */
                for (int i = 0; i < smallN && i < 400; i++) {
                    const uint32_t *const o = smallRec[1][i].w;
                    const int l = (-1024 - (int32_t)o[21]) / 4096;
                    const int x = (int)((o[13] - (uint32_t)(uintptr_t)r3df_ringp - (uint32_t)(l * 3 & 63) * 3104u - 1024u) >> 2), e = x + (int)o[12];
                    for (int q = 0; near && q < 32; q++) if (x <= q * 8 && e >= q * 8 + 8) want8[l] |= 1u << q;
                }
                wrongFull += memcmp(want8, r3df_full, sizeof want8) != 0;
                for (int l = la; l < lb; l++) { proved += __builtin_popcount(r3df_full[l]); unproved += !near && lnR[l].hi1 > lnR[l].lo + 16; }
            }
            n[s] = smallN;
            memcpy(rg[s], lnR, sizeof rg[s]); memcpy(sc[s], r3df_stclear_ref, sizeof sc[s]);
        }
        int d = want && (n[0] != n[1] || n[0] > 400 || memcmp(rg[0], rg[1], sizeof rg[0]) || memcmp(sc[0], sc[1], sizeof sc[0]));
        for (int i = 0; !d && i < n[0]; i++) d = memcmp(&smallRec[0][i], &smallRec[1][i], sizeof(small_call)) ? i + 1 : 0;
        if (d && bad++ < 3) {
            printf("  small: rep %d kind %d size %d top %d bot %d la %d lb %d d3 %x trans %d alpha %d crossed %d cw %d: %d / %d calls, call %d\n",
                rep, kind, sz, top, bot, la, lb, d3, P.trans, p.alpha, p.crossed, p.clockwise, n[0], n[1], d - 1);
            for (int i = 0; i < 32 && d < 401; i++)
                if (smallRec[0][d - 1].w[i] != smallRec[1][d - 1].w[i]) printf("    word %d: %x / %x\n", i, smallRec[0][d - 1].w[i], smallRec[1][d - 1].w[i]);
            for (int i = 0; i < sz; i++) printf("    v %d %d z %x s %d t %d c %x\n", v[i].x, v[i].y, (unsigned)v[i].z, v[i].s, v[i].t, v[i].color);
        }
        for (int i = 0; i < n[0] && i < 400; i++) { ones += smallRec[0][i].w[12] == 1; parts += smallRec[0][i].w[20]; }
        calls += n[0]; crossed += p.crossed; lines += lb - la;
        /* which ones the assembler takes: exactly the flat-on ones */
        smallN = 0;
        const int got = r3df_small_lines_arm(&P, la, lb, 0, &k, small_rec, 0);
        if (got != want || (!got && smallN)) wrong++;
        if (got) taken++; else refused++;
    }
    printf("  r3df small arm: %d flat-on polygons (%d others refused), %ld lines, %ld kernel calls (%ld of one pixel, %ld hidden"
        " parts); %d differ, %d wrongly taken or refused; %ld groups of eight pixels proved opaque, %ld wide lines of others, %ld polygons' wrong;"
        " over the clear plane %ld / %ld spans, %ld wrongly\n", taken, refused, lines, calls, ones, parts, bad, wrong, proved, unproved, wrongFull, over[0], over[1], wrongOver);
    r3df_cuts = cuts;
    CHECK(wrongOver == 0 && over[0] > 10000 && over[1] > 10000);
    CHECK(bad == 0 && wrong == 0 && wrongFull == 0 && proved > 10000 && unproved > 1000);
    CHECK(taken > 20000 && refused > 200 && ones > 2000 && parts > 1000);
    /* Narrowing flat-on untextured single-colour triangle behind a nearer polygon:
     * wide upper lines over undrawn pixels set k->over, lower 1-4 px lines fall behind the nearer polygon. */
    {
        void *e = r3d_test_open_modes(R3D_MODE_ORACLE, R3D_MODE_FAST);
        regs_default();
        R.clearD = 0x7FFF;
        R.d3 = 0x0009;
        npoly = nvert = 0;
        /* Nearer polygon covering y=55..70, x=50..100 at z=0x100000: starts right where the triangle narrows to <= 4 px */
        int nz[4] = { 0x100000, 0x100000, 0x100000, 0x100000 }, nw[4] = { 0x1000, 0x1000, 0x1000, 0x1000 }, nst[4] = { 0, 0, 0, 0 };
        r3d_poly *np = quad(50, 55, 100, 70, nz, nw, nst, nst, 0);
        np->textureFmt = 0; np->wBuffer = 0; np->alpha = 63; np->mode = 0; np->id = 1;
        for (int i = 0; i < 4; i++) verts[np->vertices + i].color = 0x0003F; /* red */
        /* Farther narrowing flat-on triangle in band 1 (y=35..60): y=35..54 wide (>4 px) over clear plane, y=55..60 narrow (<=4 px) behind np */
        r3d_poly *tp = &polys[npoly++];
        memset(tp, 0, sizeof *tp);
        tp->vertices = (uint16_t)nvert; tp->size = 3; tp->textureFmt = 0; tp->wBuffer = 0;
        tp->alpha = 63; tp->mode = 0; tp->id = 2; tp->clockwise = 1;
        const int tx[3] = { 55, 85, 70 }, ty[3] = { 35, 35, 60 };
        for (int i = 0; i < 3; i++) {
            r3d_vertex *tv = &verts[nvert++];
            memset(tv, 0, sizeof *tv);
            tv->x = tx[i]; tv->y = ty[i]; tv->z = 0x200000; tv->w = 0x1000; tv->color = 0x3F000; /* blue */
        }
        r3d_test_scene(e, polys, npoly, verts, tex, pal);
        r3d_test_regs(e, R.d3, R.edge, R.clear, R.clearD, R.fogC, R.fogO, R.fogT, R.toon);
        const uint32_t *fa, *fb;
        r3d_test_draw(e, &fa, &fb);
        int tbad = 0;
        for (int y = 55; y < 65; y++)
            for (int x = 50; x < 100; x++)
                if (fa[y * 256 + x] != fb[y * 256 + x]) tbad++;
        CHECK_EQ_U32((uint32_t)tbad, 0);
        r3d_test_close(e);
        r3df_cuts = cuts;
        npoly = nvert = 0;
    }
}
#endif

#if defined(__arm__)
/* the general walker's polygon set-up in assembler (r3dx_w3_set_arm.S) against r3df_w3_band_arm's C around the same line
 * loop: every kernel call recorded (small_rec's words and the factor's), the ranges and the marks */
typedef struct { uint32_t w[32]; } w3_call;
static w3_call w3Rec[2][260];
static int w3N, w3On;
static void w3_rec(r3df_kspan *k) {
    if (w3N < 260) {
        uint32_t *o = w3Rec[w3On][w3N].w;
        memset(o, 0, sizeof(w3_call));
        if (k->flags & R3DF_KF_ANYTEX) { o[0] = (uint32_t)k->S; o[1] = (uint32_t)k->T; o[2] = (uint32_t)k->dS; o[3] = (uint32_t)k->dT; }
        if (k->flags & R3DF_KF_GOUR) {
            o[4] = (uint32_t)k->R; o[5] = (uint32_t)k->G; o[6] = (uint32_t)k->B; o[7] = (uint32_t)k->dR; o[8] = (uint32_t)k->dG; o[9] = (uint32_t)k->dB;
        }
        o[10] = k->D; o[11] = k->dD; o[12] = (uint32_t)k->q; o[13] = (uint32_t)k->r; o[14] = (uint32_t)k->den; o[15] = (uint32_t)k->c;
        o[16] = (uint32_t)k->dden; o[17] = k->n; o[18] = (uint32_t)(uintptr_t)k->dp; o[19] = (uint32_t)(uintptr_t)k->st;
        o[20] = k->attr; o[21] = k->attrI; if (k->attr != k->attrI) { o[22] = (uint32_t)k->e0; o[23] = (uint32_t)k->e1; }
        o[24] = k->flags; o[25] = k->onlyTrans; o[26] = (uint32_t)k->co; o[27] = (uint32_t)k->m;
    }
    w3N++;
}
static void w3_set_tests(void) {
    extern int r3df_w3_band_ref(const r3df_poly *P, int la, int lb, uint32_t d3, r3df_kspan *k);
    extern uint8_t r3df_stclear_ref[192], r3df_stdirty_ref[64];
    extern intptr_t r3df_coline_ref[193];
    static r3d_poly wp[2048];
    static r3d_vertex wv[2048 * 8];
    static uint32_t kf[2048];
    static uint8_t tex[64 * 64];
    static uint32_t lut[256];
    long cls[8] = { 0 }, polyLines = 0, polys = 0, lines = 0, calls = 0, kinds[4] = { 0 }, stopped = 0;
    int bad = 0;
    r3d_ctx c;
    memset(&c, 0, sizeof c);
    c.polys = wp; c.verts = wv;
    for (int i = 0; i < 256; i++) lut[i] = 0xFFFFFF;
    for (int batch = 0; batch < 60; batch++) {
        const int np = gen_walk_polys(wp, wv, kf, batch % 3 ? rr(1, 12) : 0, cls, &polyLines);
        for (int l = 0; l < 192; l++) r3df_coline_ref[l] = batch & 1 ? -1024 : -1024 - 4096 * (intptr_t)(l + 1);
        for (int i = 0; i < np; i++) {
            r3d_poly *p = &wp[i];
            r3d_vertex *v = wv + p->vertices;
            p->wBuffer = 1;
            if (batch % 4 == 3) for (int j = 0; j < p->size; j++) v[j].w = (int32_t)(1 + rnd() % 0xFFFF);   /* (any 16-bit W) */
            if (batch % 4 == 3) p->wShift = 0;
            r3df_poly P;
            memset(&P, 0, sizeof P);
            P.p = p; P.ctx = &c; P.idx = (uint16_t)i;
            int top = 400, bot = -1000, flat = 1;
            for (int j = 0; j < p->size; j++) { if (v[j].y < top) top = v[j].y; if (v[j].y > bot) bot = v[j].y; flat &= v[j].color == v[0].color; }
            if (top == bot) bot++;
            P.top = (int16_t)top; P.bot = (int16_t)bot; P.flat = (uint8_t)flat;
            P.kflags = (p->textureFmt ? R3DF_KF_TEX8 | kf[i] : 0) | R3DF_KF_WBUF | (flat ? 0 : R3DF_KF_GOUR) |
                (p->mode == 3 ? (p->id == 0 ? R3DF_KF_MASK : R3DF_KF_SHADOW) | R3DF_KF_TRANS : rnd() % 3 == 0 ? R3DF_KF_TRANS : 0);
            P.trans = (P.kflags & R3DF_KF_TRANS) != 0;
            P.cls = R3DF_CLS_TEX_GOUR; P.color = 0xFFFFFFu; P.kern = P.kernP = w3_rec;
            const uint32_t d3 = (rnd() & 1 ? 0x20u : 0) | (rnd() & 1 ? 8u : 0);
            if (top < 0) continue;
            for (int L0 = top & ~31; L0 < bot && L0 < 192; L0 += 32) {
                const int a = top > L0 ? top : L0, b = (bot < 192 ? bot : 192) < L0 + 32 ? (bot < 192 ? bot : 192) : L0 + 32;
                r3df_kspan k;
                lnrange rg[2][192];
                uint8_t sc[2][192], sd[2][64];
                int n[2], ret[2];
                for (int s = 0; s < 2; s++) {
                    for (int l = 0; l < 192; l++) { lnR[l] = LN_NONE; r3df_stclear_ref[l] = 1; }
                    memset(r3df_stdirty_ref, 0, 64);
                    memset(&k, 0, sizeof k);
                    k.color = 0xFFFFFF; k.poly = &P; k.tex8 = tex; k.lut = lut; k.maskS = k.maskT = 63; k.shT = 6; k.dsh = k.dsk = 8; k.flags = P.kflags;
                    k.loS = k.loT = INT32_MIN; k.hiS = k.hiT = INT32_MAX;
                    w3On = s; w3N = 0;
                    ret[s] = s ? r3df_w3_poly_arm(&P, a, b, d3, &k) : r3df_w3_band_ref(&P, a, b, d3, &k);
                    n[s] = w3N;
                    memcpy(rg[s], lnR, sizeof rg[s]); memcpy(sc[s], r3df_stclear_ref, sizeof sc[s]); memcpy(sd[s], r3df_stdirty_ref, 64);
                }
                int d = n[0] != n[1] || n[0] > 260 || ret[0] != ret[1] || memcmp(rg[0], rg[1], sizeof rg[0]) || memcmp(sc[0], sc[1], sizeof sc[0]) ||
                    memcmp(sd[0], sd[1], 64);
                for (int j = 0; !d && j < n[0]; j++) d = memcmp(&w3Rec[0][j], &w3Rec[1][j], sizeof(w3_call)) ? j + 1 : 0;
                if (d && bad++ < 3) {
                    printf("  w3set: poly %d lines %d-%d of %d-%d size %d cw %d cr %d d3 %x kf %x: %d / %d calls, returned %d / %d, call %d\n", i, a, b,
                        top, bot, p->size, p->clockwise, p->crossed, d3, P.kflags, n[0], n[1], ret[0], ret[1], d - 1);
                    for (int j = 0; j < 32 && d <= n[0]; j++)
                        if (w3Rec[0][d - 1].w[j] != w3Rec[1][d - 1].w[j]) printf("    word %d: %x / %x\n", j, w3Rec[0][d - 1].w[j], w3Rec[1][d - 1].w[j]);
                    for (int j = 0; j < p->size; j++) printf("    v %d %d w %x s %d t %d c %x\n", v[j].x, v[j].y, v[j].w >> (p->wShift > 0 ? p->wShift : 0), v[j].s, v[j].t, v[j].color);
                }
                polys++; lines += b - a; calls += n[0]; stopped += ret[0] < b;
                kinds[0] += !flat; kinds[1] += p->mode == 3; kinds[2] += p->crossed; kinds[3] += top + 1 == bot;
            }
        }
    }
    printf("  r3df w3 set-up: %ld polygon-bands (Gouraud %ld, shadows %ld, crossed %ld, one-line %ld), %ld lines, %ld kernel calls, %ld left"
        " to the band walker; %d differ\n", polys, kinds[0], kinds[1], kinds[2], kinds[3], lines, calls, stopped, bad);
    CHECK(bad == 0);
    CHECK(polys > 20000 && calls > 100000 && kinds[1] > 1000 && kinds[3] > 100);
}
#endif

static void small_tests(void) {
    static r3d_poly wp[2048];
    static r3d_vertex wv[2048 * 8];
    static uint32_t kf[2048];
    r3d_ctx c;
    memset(&c, 0, sizeof c);
    c.polys = wp; c.verts = wv;
    long made[2] = { 0, 0 }, bad = 0, polyLines = 0, oneLine = 0;
    long cls[8] = { 0 };
    for (int batch = 0; batch < 150; batch++) {
        const int few = batch % 3 != 2;
        int np = gen_walk_polys(wp, wv, kf, few ? rr(1, 3) : 0, cls, &polyLines);
        c.disp3DCnt = (uint32_t)(((rnd() & 1) ? 0x20 : 0) | ((rnd() & 1) ? 0x08 : 0) | ((rnd() & 1) ? 0x80 : 0));
        const int restart = rr(0, 5) * 32, maxLines = few ? 8 : 32;
        bad += r3df_test_small(&c, np, 0, maxLines, kf, made) + r3df_test_small(&c, np, restart, maxLines, kf, made);
    }
    oneLine = cls[7];
    printf("  r3df small: %ld polygon-lines generated (W-buffered %ld, Gouraud %ld, untextured %ld, shadows %ld, an X-major side"
        " %ld, translucent %ld, crossed quads %ld, one-line %ld); the small-polygon path against the band walker: %ld kernel"
        " calls on %ld lines, %ld bands differ\n", polyLines, cls[0], cls[1], cls[2], cls[3], cls[4], cls[5], cls[6], oneLine,
        made[0], made[1], bad);
    CHECK(bad == 0);
    CHECK(made[1] > polyLines / 2);
    CHECK(made[0] > made[1] / 2);
}

/* rfin: the frame's test for the assembler walker's polygons (w2_asm_flags on r3df_classify's flags, then
 * w2_asm_rest) against w2_bits on every combination it reads: texture format 0-7, W-buffer, flat or Gouraud, the
 * four modes (shadow mask and shadow), alpha 0 / translucent / opaque, crossed or not, triangles and quads */
static void w2class_tests(void) {
    static r3d_poly wp[2048];
    static r3d_vertex wv[2048 * 4];
    r3d_ctx c;
    memset(&c, 0, sizeof c);
    c.polys = wp; c.verts = wv;
    int np = 0, bad = 0, total = 0, asmPolys = 0;
    for (int combo = 0; combo < 8 * 2 * 2 * 5 * 3 * 2 * 2; combo++) {
        int k = combo;
        const int fmt = k % 8; k /= 8;
        const int wbuf = k % 2; k /= 2;
        const int gour = k % 2; k /= 2;
        const int mode = k % 5; k /= 5;   /* 4: mode 3 with id 0 (the shadow mask) */
        const int al = k % 3; k /= 3;
        const int crossed = k % 2; k /= 2;
        const int size = 3 + k % 2;
        r3d_poly *p = &wp[np];
        memset(p, 0, sizeof *p);
        p->vertices = (uint16_t)(np * 4); p->size = (uint8_t)size;
        p->textureFmt = (uint8_t)fmt; p->wBuffer = (uint8_t)wbuf; p->mode = (uint8_t)(mode == 4 ? 3 : mode);
        p->id = (uint8_t)(mode == 4 ? 0 : 5); p->alpha = (uint8_t)(al == 0 ? 0 : al == 1 ? 17 : 31);
        p->crossed = (uint8_t)crossed; p->repeatS = p->repeatT = 1; p->sizeS = p->sizeT = 64;
        for (int i = 0; i < 4; i++) {
            r3d_vertex *v = &wv[np * 4 + i];
            memset(v, 0, sizeof *v);
            v->x = (i == 1 || i == 2) ? 40 : 0; v->y = i < 2 ? 0 : 40; v->w = 0x1000;
            v->color = gour && i == 2 ? 0x12345 : 0x3FFFF;
        }
        if (++np == 2048) { bad += r3df_test_w2class(&c, np); total += np; np = 0; }
        asmPolys += !wbuf && !gour && fmt && mode != 3 && mode != 4 && al && (!crossed || size == 4);
    }
    bad += r3df_test_w2class(&c, np); total += np;
    printf("  r3df w2class: %d polygons (%d the assembler walker's), the classified test against w2_bits: %d differ\n", total, asmPolys, bad);
    CHECK(bad == 0);
    CHECK(asmPolys > 0);
}

/* sparse frames (r3d4): empty frames, one polygon, polygons in some bands only, one-pixel and off-screen polygons,
 * many tiny polygons (NSMB's character), the whole screen; clear colour with alpha 0 / 31 / between, the clear
 * attributes' fog bit with fog on, edge marking, DISP3DCNT bit 14 (the clear image: NooDS and r3d draw the clear
 * colour); a CLEAR_COLOR write mid-frame (re-render from a later band, the uniform word changing),
 * the exact mode for a frame in between, the whole layer read in between (materialised) */
/* dmode (rfin): the frames to direct_frame instead, their registers mostly with edge marking and blending and no fog
 * (every sixth run of registers kept as made: a frame through the ring between direct ones) */
static void scenes_sparse(int frames, int dmode) {
    for (int n = 0; n < frames; n++) {
        /* the registers stay for runs of 6 frames (a game's frames: the same uniform word, the drawn lines and
         * ranges moving), then change */
        static regs_t Rkeep;
        if (n % 6 == 0) {
            regs_default();
            const int ca = rr(0, 3);
            R.clear = (rnd() & 0x3F007FFF) | ((uint32_t)(ca == 0 ? 0 : ca == 1 ? 31 : rr(1, 30)) << 16) | ((rnd() & 1) ? 0x8000 : 0);
            R.clearD = (rnd() & 1) ? 0x7FFF : (rnd() & 0x7FFF);
            R.d3 = (uint16_t)(0x0001 | (rnd() & 0x0008) | ((n % 18 == 0) ? 0x0020 : 0) | ((n % 24 < 12) ? 0x0080 | (rr(0, 15) << 8) | (rnd() & 0x0040) : 0) |
                              ((n % 42 == 6) ? 0x4000 : 0));
            R.fogC = rnd() & 0x001F7FFF; R.fogO = rnd() & 0x7FFF;
            if (dmode && n % 36 != 30) R.d3 = (uint16_t)((R.d3 | 0x0028) & ~0x0080);
            Rkeep = R;
        }
        else R = Rkeep;
        const int kind = n % 9;
        int np = 0;
        switch (kind) {
        case 0: break;                                        /* empty */
        case 1: np = 1; break;                                /* one polygon */
        case 2: {                                             /* in one or two bands of 32 lines only */
            int b1 = rr(0, 5), b2 = rr(0, 5);
            for (int k = 0; k < 6; k++) { int b = (k & 1) ? b2 : b1; convex(rr(10, 245), b * 32 + rr(6, 26), rr(2, 6), rr(3, 6)); }
            break;
        }
        case 3:                                               /* one-pixel polygons */
            for (int k = 0; k < 10; k++) { int Z[4] = { 0x1000, 0x1000, 0x1000, 0x1000 }, W[4] = { 0x1000, 0x1000, 0x1000, 0x1000 }, S[4] = { 0, 8, 8, 0 };
                int x = rr(0, 255), y = rr(0, 191); quad(x, y, x + 1, y + 1, Z, W, S, S, 0); }
            break;
        case 4:                                               /* off the screen */
            for (int k = 0; k < 4; k++) convex((k & 1) ? rr(-200, -40) : rr(300, 400), (k & 2) ? rr(-200, -40) : rr(240, 400), rr(5, 30), rr(3, 6));
            break;
        case 5:                                               /* many tiny polygons in one place */
            { int cx = rr(20, 235), cy = rr(20, 170); for (int k = 0; k < 120; k++) convex(cx + rr(-16, 16), cy + rr(-16, 16), rr(1, 4), 3); }
            break;
        case 6: {                                             /* the whole screen */
            int Z[4] = { 0x2000, 0x2000, 0x3000, 0x3000 }, W[4] = { 0x1000, 0x1200, 0x1400, 0x1100 }, S[4] = { 0, 1024, 1024, 0 };
            quad(-4, -4, 260, 196, Z, W, S, S, rnd() & 1);
            break;
        }
        default: np = rr(2, 30); break;                       /* a few anywhere */
        }
        for (int k = 0; k < np; k++) convex(rr(-20, 275), rr(-20, 211), rr(2, 60), rr(3, 8));
        for (int k = 0; k < npoly; k++) {
            if (rnd() & 1) rand_attrs(&polys[k]);
            if (kind != 3 && kind != 6 && (rnd() & 3) == 0) polys[k].alpha = rr(1, 30);
            polys[k].fog = rnd() & 1;
        }
        const int wv = (n % 5 == 2) ? rr(0, 150) : (n % 5 == 4) ? 230 : -1;
        const uint32_t wc = (rnd() & 0x3F1FFFFF) | ((rnd() & 1) ? 0x8000 : 0);
        void *E = dmode ? envD : envS;
        if (n % 17 == 9) { r3d_test_set_mode(E, 0, R3D_MODE_EXACT); r3d_test_set_mode(E, 1, R3D_MODE_EXACT); }
        if (dmode) direct_frame("direct", wv, wc, n % 3 != 1);
        else sparse_frame("sparse", wv, wc);
        if (n % 17 == 9) { r3d_test_set_mode(E, 0, R3D_MODE_FAST); r3d_test_set_mode(E, 1, R3D_MODE_FAST); }
        if (n % 23 == 11) { /* the whole layer read (materialised) between frames: the same words */
            const uint32_t *la = r3d_test_layer(E, 0), *lb = r3d_test_layer(E, 1);
            CHECK_MEM(la, lb, 4 * 256 * 192);
        }
        npoly = nvert = 0;
    }
}

/* EXP-0118: the direct frames without edge marking (r3df_frame_open): clear planes with holes and fog that leaves
 * them alone. Rows of tiles that share their edges cover some lines whole, so the walker proves them opaque
 * (r3df_lnR's a and b, r3df_cov_arm); translucent, holed, depth-equal and shadow polygons before, between and behind
 * them, W and Z buffers, a clear plane nearer than some tiles. direct_frame compares the words and every line's
 * coverage with the ring's, which are read off the pixels */
static void scenes_solid(int frames) {
    for (int n = 0; n < frames; n++) {
        static regs_t Rkeep;
        if (n % 4 == 0) {
            regs_default();
            const int ca = n % 32 == 4 ? 31 : n % 32 == 12 ? rr(1, 30) : 0, fog = n % 12 == 8;
            R.clear = (rnd() & 0x3F007FFF) | (uint32_t)ca << 16 | (fog ? (n % 48 == 32 ? 0x8000 : 0) : rnd() & 1 ? 0 : 0x8000); /* (fog on the clear plane: not a direct frame) */
            R.clearD = n % 40 == 16 ? (rnd() & 0x7FFF) : 0x7FFF;
            R.d3 = (uint16_t)(0x0009 | (fog ? 0x0080 | rr(0, 15) << 8 | (rnd() & 0x0040) : 0));
            R.fogC = (rnd() & 0x7FFF) | (n % 24 == 8 ? 0x1F0000 : 0); R.fogO = rnd() & 0x7FFF;
            Rkeep = R;
        }
        else R = Rkeep;
        const int wbuf = n % 8 != 7, cols = rr(1, 5), rows = rr(1, 4), kind = n % 5;
        int gx[5][6], gy[5][6];
        for (int j = 0; j <= rows; j++) for (int i = 0; i <= cols; i++) {
            gx[j][i] = i == 0 ? (kind == 3 ? 1 : 0) : i == cols ? (kind == 4 ? 255 : 256) : i * 256 / cols + rr(-12, 12);
            gy[j][i] = j == 0 ? 0 : j == rows ? 192 : j * 192 / rows + rr(-10, 10);
        }
        if (kind == 1) for (int k = 0; k < 3; k++) { convex(rr(0, 255), rr(0, 191), rr(10, 60), rr(3, 8)); rand_attrs(&polys[npoly - 1]); }
        for (int j = 0; j < rows; j++) for (int i = 0; i < cols; i++) {
            int Z[4], W[4], T[4], U[4];
            const int wb = rr(0x100, 0xF000);
            for (int k = 0; k < 4; k++) { Z[k] = rr(0, 0x7FFFFF); W[k] = R.clearD != 0x7FFF ? rr(0x100, 0xF000) : wb + rr(-0x80, 0x80); /* (through a near clear plane) */ T[k] = rr(-2048, 2048); U[k] = rr(-2048, 2048); }
            r3d_poly *p = quad(0, 0, 1, 1, Z, W, T, U, rnd() & 1);
            r3d_vertex *v = verts + p->vertices;
            v[0].x = gx[j][i]; v[0].y = gy[j][i]; v[1].x = gx[j][i + 1]; v[1].y = gy[j][i + 1];
            v[2].x = gx[j + 1][i + 1]; v[2].y = gy[j + 1][i + 1]; v[3].x = gx[j + 1][i]; v[3].y = gy[j + 1][i];
            if (rnd() & 1) { rand_attrs(p); p->alpha = 0x3F; p->mode = rnd() % 3; p->depthTestEqual = 0; p->transparent0 = 0;
                p->crossed = 0; p->transNewDepth = 0; if (p->textureFmt == 1 || p->textureFmt == 6) p->textureFmt = 3; }
            if (kind == 2 && rnd() % 4 == 0) { rand_attrs(p); p->crossed = 0; p->transNewDepth = n % 10 == 2; }
            if (n % 16 == 11) p->wShift += 4;
        }
        if (kind != 0) for (int k = rr(0, 4); k > 0; k--) {
            r3d_poly *p = convex(rr(-20, 275), rr(-20, 211), rr(2, 60), rr(3, 8));
            if (rnd() & 1) rand_attrs(p);
            if (kind != 4) p->transNewDepth = 0;
        }
        for (int k = 0; k < npoly; k++) { polys[k].wBuffer = (uint8_t)wbuf; polys[k].fog = n % 96 / 4 == 2 ? k == npoly - 1 : rnd() & 1; } /* (or lines with fog next to lines without) */
        const int wv = n % 7 == 2 ? rr(0, 150) : -1;
        direct_frame("solid", wv, R.clear ^ (n & 1 ? 0x1F0000 : 0x3), n % 3 != 1);
        npoly = nvert = 0;
    }
}

/* Compare the complete RGBA output of the shared-edge span path with the
 * ordinary C kernels. Include depth failures, transparent texels, clipping,
 * and equal-W linear rows inside a perspective quad. */
#if defined(__arm__)
static void shared_edge_frames(void) {
    extern int r3df_use_asm;
    const uint32_t saved_rng = rng;
    for (int i = 0; i < 24; i++) {
        npoly = nvert = 0;
        regs_default();
        R.d3 |= 0x28;
        const int z[] = {0x180000, 0x180000, 0x580000, 0x580000};
        const int w[] = {0x327f, 0x327f, 0x4600, 0x4600};
        const int s[] = {-31, 545, 584, 8}, t[] = {13, 13, 261, 261};
        for (int layer = 0; layer < 2; layer++) {
            int x = layer ? 30 : 2, right = x + 5 + 12 * i;
            r3d_poly *p = quad(x, 14, right, 83, z, w, s, t, 0);
            p->wBuffer = 0;
            p->alpha = layer && (i & 1) ? 21 : 63;
            p->textureFmt = 4;
            p->transparent0 = i & 1;
            p->sizeS = p->sizeT = 16;
            p->repeatS = p->repeatT = 1;
            p->id = (uint8_t)(layer + 1);
            for (int j = 0; j < 4; j++) {
                r3d_vertex *v = &verts[p->vertices + j];
                v->color = 0x3ffff;
                if (j >= 2) v->x += j == 2 ? 7 : 3;
                if (layer && (i & 2)) v->z -= 0x10000;
            }
        }
        /* Different palette indices can have the same RGBA value. Alternate
         * single-colour, opaque mixed, transparent and mixed-alpha rows. */
        uint8_t *pixels = tex[0];
        uint16_t *palette = (uint16_t *)pal[0];
        palette[1] = palette[2] = 0x1f00;
        palette[3] = 0x7c00;
        static const uint8_t pattern[4][2] = {{1, 2}, {1, 3}, {0, 0}, {0, 2}};
        for (int y = 0; y < 16; y++) {
            for (int x = 0; x < 16; x++) {
                pixels[y * 16 + x] = pattern[(y + i) & 3][x & 1];
            }
        }
        r3d_test_scene(envS, polys, npoly, verts, tex, pal);
        r3d_test_regs(envS, R.d3, R.edge, R.clear, R.clearD, R.fogC, R.fogO, R.fogT, R.toon);
        r3d_test_reset(envS);
        for (int which = 0; which < 2; which++) {
            r3df_use_asm = which;
            for (int line = 0; line < 192; line++) r3d_test_draw_line(envS, which, line);
        }
        CHECK_MEM(r3d_test_layer(envS, 0), r3d_test_layer(envS, 1), 256 * 192 * sizeof(uint32_t));
    }
    npoly = nvert = 0;
    rng = saved_rng;
}
#endif

static void texture_remap_frames(void) {
    const uint32_t saved_rng = rng;
    int z[4] = { 200, 200, 200, 200 }, w[4] = { 256, 256, 256, 256 };
    int st[4] = { 0, 0, 0, 0 };
    npoly = nvert = 0;
    regs_default();
    r3d_poly *p = quad(20, 10, 100, 80, z, w, st, st, 0);
    p->textureFmt = 4;
    p->sizeS = p->sizeT = 8;
    for (int i = 0; i < 4; i++) verts[i].color = 0x3ffff;
    memset(tex[0], 1, 64);
    memcpy(tex[1], tex[0], 64);
    uint16_t *palette = (uint16_t *)pal[0];
    palette[1] = 0x001f; palette[2] = 0x03e0;
    r3d_test_scene(envS, polys, npoly, verts, tex, pal);
    r3d_test_regs(envS, R.d3, R.edge, R.clear, R.clearD, R.fogC, R.fogO, R.fogT, R.toon);
    r3d_test_reset(envS);
    r3d_test_draw_line(envS, 1, 0);
    uint32_t batches = r3df_st.frames;
    uint32_t before = r3d_test_layer(envS, 1)[40 * 256 + 50];
    r3d_test_remap(envS, 0, tex[1]);
    r3d_test_draw_line(envS, 1, 0);
    CHECK(r3df_st.frames == batches);
    CHECK(r3d_test_layer(envS, 1)[40 * 256 + 50] == before);

    tex[1][0] = 2;
    r3d_test_remap(envS, 0, tex[1]);
    r3d_test_draw_line(envS, 1, 0);
    CHECK(r3df_st.frames == ++batches);
    uint32_t green = r3d_test_layer(envS, 1)[40 * 256 + 50];
    CHECK(green != before);
    palette[2] = 0x7c00;
    r3d_test_remap(envS, 0, tex[1]);
    r3d_test_draw_line(envS, 1, 0);
    CHECK(r3df_st.frames == ++batches);
    CHECK(r3d_test_layer(envS, 1)[40 * 256 + 50] != green);

    r3d_test_draw_line(envS, 0, 0);
    batches = r3df_st.frames;
    r3d_test_remap(envS, 0, tex[1]);
    r3d_test_draw_line(envS, 1, 0);
    CHECK(r3df_st.frames == ++batches);
    r3df_invalidate();
    r3d_test_remap(envS, 0, tex[1]);
    r3d_test_draw_line(envS, 1, 0);
    CHECK(r3df_st.frames == ++batches);

    /* Larger than the decoded texture cache permits: even identical geometry
     * samples live VRAM, so each remap forces a new batch. */
    p->sizeS = p->sizeT = 512;
    r3d_test_scene(envS, polys, npoly, verts, tex, pal);
    r3d_test_draw_line(envS, 1, 0);
    batches = r3df_st.frames;
    r3d_test_remap(envS, 0, tex[0]);
    r3d_test_draw_line(envS, 1, 0);
    CHECK(r3df_st.frames == batches + 1);
    npoly = nvert = 0;
    rng = saved_rng;
}

/* Exercise the dense Z path directly, including a crossing whose first
 * row requires swapping the sides. Then force a late rejection after the
 * ring was used for scratch, and a W-buffered list outside the viewport. */
static void scan_frames(void) {
    const int cuts = r3df_cuts, direct = r3df_direct;
    const uint32_t seed = rng;
    static uint32_t layer[256*192];
    static r3df_out o;
    r3d_ctx c = { .fb = {layer}, .out = &o, .polys = polys, .verts = verts,
        .tex3D = tex, .pal3D = pal, .edgeColor = R.edge, .toonTable = R.toon,
        .disp3DCnt = 0x29, .clearDepth = 0x7fff };
    r3df_direct = 1;
    for (int scene = 0; scene < 60; scene++) {
        npoly = nvert = 0;
        c.clearColor = (scene & 1) ? 0x071f1234 : 0;
        for (int i = 0; i < 64; i++) {
            int x = rr(2,212), y = rr(0,158), d = rr(200,500000);
            int z[] = {d, d, d+4096, d+4096}, w[] = {7001,7001,8409,8409};
            int s[] = {-40,600,600,0}, t[] = {0,0,400,400};
            if (i & 1) { z[1] += 200; w[2] += 50; }
            if (i % 7 == 3) w[0] = w[1] = w[2] = w[3] = 8192;
            if (scene >= 12) {
                const int extreme[] = {0xffffff, 0xfffffe, 0x800101, 0x800100, 0x8000ff, 1, 0};
                z[0] = z[1] = extreme[(i / 4) % 7];
                z[2] = z[3] = i % 4 ? z[0] : extreme[rr(0,6)];
                if (i < 3) { x = 2; y = 65; }
            }
            r3d_poly *p = quad(x,y,x+36,y+30,z,w,s,t,i%11 == 4);
            p->textureFmt = i%5 ? 3 : 1;
            p->sizeS = p->sizeT = 32;
            p->repeatS = p->repeatT = 1;
            p->flipS = i%11 == 3;
            p->transparent0 = i & 1;
            p->id = i;
            p->wBuffer = scene == 11;
            if (i%9 == 4) p->alpha = 35;
            r3d_vertex *v = verts + p->vertices;
            v[2].x += rr(-6,6);
            v[3].x += rr(-2,6);
            if (i%3 == 2) v[1].y += rr(1,6);
            if (i == 63) {
                v[0].x = 194; v[1].x = 193; v[2].x = v[3].x = 192;
                if (scene == 10) p->depthTestEqual = 1;
                if (scene == 11) v[2].x = 300;
                if (scene >= 12) {
                    /* The right edge backs up one pixel, making a one-pixel
                     * span with a 24.8 delta of INT32_MIN. */
                    v[0].x = v[3].x = 194; v[1].x = v[2].x = 195;
                    v[0].z = v[3].z = 0x800000; v[1].z = v[2].z = 0;
                }
            }
        }
        uint8_t cov[192];
        if (scene < 12) {
            r3df_cuts = cuts & ~R3DF_CUT_SCAN;
            r3df_frame(&c,npoly,0);
            r3df_out_materialise(&o,layer);
            memcpy(first_fast,layer,sizeof(layer));
            /* Materialising a uniform line leaves its old coverage unknown. */
            for (int y = 0; y < 192; y++) {
                cov[y] = 3;
                for (int x = 0; x < 256; x++) {
                    uint32_t alpha = (layer[y*256+x] >> 18) & 63;
                    if (!alpha) { cov[y] = 1; break; }
                    if (alpha != 63) cov[y] = 2;
                }
            }
        }
        uint32_t hits = r3df_st.scanFrames;
        r3df_cuts = (cuts | R3DF_CUT_SCAN) & ~(R3DF_CUT_ORDER | R3DF_CUT_FUSE);
        r3df_frame(&c,npoly,0);
        r3df_out_materialise(&o,layer);
        const int packed = scene != 10 && scene != 11;
        CHECK(r3df_st.scanFrames == hits + packed);
        if (scene < 12) {
            CHECK_MEM(first_fast,layer,sizeof(layer));
            if (packed) CHECK_MEM(cov,o.cov,sizeof(cov));
        }
        memcpy(first_fast,layer,sizeof(layer));
        memcpy(cov,o.cov,sizeof(cov));
        r3df_cuts |= R3DF_CUT_ORDER | R3DF_CUT_FUSE;
        uint32_t lookups = r3df_st.texLookups;
        r3df_frame(&c,npoly,0);
        r3df_out_materialise(&o,layer);
        CHECK(r3df_st.scanFrames == hits + 2 * packed);
        /* A late rejection discards partial jobs and restarts setup. */
        if (scene == 10) CHECK(r3df_st.texLookups > lookups + npoly);
        if (packed) CHECK(r3df_st.texLookups > lookups && r3df_st.texLookups <= lookups + npoly);
        CHECK_MEM(first_fast,layer,sizeof(layer));
        if (packed) CHECK_MEM(cov,o.cov,sizeof(cov));
    }
    /* Use the last scene to force arena exhaustion during preparation,
     * including a mix of clamps, repeats and deferred translucent polygons.
     * Compare the overflow fallback, texture demand and rendered layer. */
    for (int i = 0; i < npoly; i++) {
        polys[i].textureFmt = 4;
        polys[i].sizeS = polys[i].sizeT = 256;
        polys[i].paletteAddr = (i % 16) * 512;
        polys[i].repeatS = i & 1;
        polys[i].repeatT = (i >> 1) & 1;
    }
    uint32_t uncached = 0;
    for (int fuse = 0; fuse < 2; fuse++) {
        r3df_invalidate();
        r3df_cuts = fuse ? cuts | R3DF_CUT_FUSE : cuts & ~R3DF_CUT_FUSE;
        uint32_t misses = r3df_st.texUncached, resets = r3df_st.texResets;
        CHECK(r3df_frame(&c,npoly,0) & R3DF_USES_UNCACHED);
        CHECK(r3df_st.texResets == resets + 1);
        r3df_out_materialise(&o,layer);
        if (!fuse) {
            memcpy(first_fast,layer,sizeof(layer));
            uncached = r3df_st.texUncached - misses;
        } else {
            CHECK_MEM(first_fast,layer,sizeof(layer));
            CHECK(r3df_st.texUncached - misses == uncached);
        }
    }
    r3df_invalidate();
    r3df_direct = direct;
    r3df_cuts = cuts;
    rng = seed;
    npoly = nvert = 0;
}

/* Exercise the actual dense path twice. The second draw should hand out
 * indexed pixels unless we deliberately exceed Z or colour capacity.
 * A late overflow must restore tile X and replay the whole frame. */
static void scan_palette_frames(void) {
    const int keep = r3df_scan_palette, cuts = r3df_cuts, direct = r3df_direct;
    const uint32_t seed = rng;
    static uint32_t layer[256*192];
    static r3df_out o;
    r3d_ctx c = { .fb = {layer}, .out = &o, .polys = polys, .verts = verts,
        .tex3D = tex, .pal3D = pal, .edgeColor = R.edge, .toonTable = R.toon,
        .disp3DCnt = 0x29, .clearDepth = 0x7fff };
    r3df_direct = 1;
    for (int scene = 0; scene < 28; scene++) {
        npoly = nvert = 0;
        c.clearColor = scene & 1 ? 0x071f1234 : 0;
        c.clearDepth = scene == 24 ? 0x0400 : 0x7fff;
        r3df_cuts = (cuts | R3DF_CUT_SCAN) & ~(scene & 2 ? R3DF_CUT_FUSE : 0);
        for (int i = 0; i < 56; i++) {
            int x = rr(0,215), y = rr(0,145), d = 0xd00100 - 18*i;
            int z[] = {d, d, d+100, d+100}, w[] = {7001,7001,8409,8409};
            int s[] = {-40,600,600,0}, t[] = {0,0,400,400};
            if (i % 4 == 0) z[1]++;
            if (i % 7 == 3) w[0] = w[1] = w[2] = w[3] = 8192;
            if (i == 0 && scene == 25) z[0] = 0x100;
            int many = scene == 27;
            r3d_poly *p = quad(x,y,x+36,y+30,z,w,s,t,many);
            p->textureFmt = 3;
            p->sizeS = p->sizeT = 32;
            p->repeatS = p->repeatT = 1;
            p->flipS = i%11 == 3;
            p->transparent0 = i & 1;
            p->id = scene == 26 ? i : (i & 2) ? 63 : 0;
            p->wBuffer = 0;
            if (!many) for (int k=0; k<4; k++) verts[p->vertices+k].color = 0x3ffff;
            if (i == 51 || i == 52 || i == 53) {
                /* Same-ID blends over another translucent, then a distinct ID. */
                p->alpha = 21;
                p->id = i == 53 ? 11 : 5;
                for (int k=0; k<4; k++) {
                    verts[p->vertices+k].s = 0;
                    verts[p->vertices+k].t = 0;
                }
            }
        }
        r3df_scan_palette = 0;
        r3df_frame(&c,npoly,0);
        r3df_out_materialise(&o,layer);
        memcpy(first_fast,layer,sizeof layer);
        uint8_t cov[192];
        memcpy(cov, o.cov, sizeof cov);
        memset(layer,0x5a,sizeof layer);
        uint32_t hits = r3df_st.scanFrames;
        r3df_scan_palette = 2;
        r3df_frame(&c,npoly,0);
        CHECK(r3df_st.scanFrames == hits+1);
        CHECK(o.palette == (scene < 24));
        CHECK_MEM(cov,o.cov,sizeof cov);
        r3df_out_materialise(&o,layer);
        CHECK(!o.palette);
        CHECK_MEM(first_fast,layer,sizeof layer);
    }
    r3df_scan_palette = keep;
    r3df_direct = direct;
    r3df_cuts = cuts;
    rng = seed;
    npoly = nvert = 0;
}

/* Exercise the ARM palette kernels added for translucent tiles (including
 * column tiles, uniform/non-uniform rows, alpha 0/1..62/63 solid texels,
 * sloped-S, wide-dS and linear-W fallbacks), translucent general spans
 * (level, mild perspective, steep perspective reciprocal, linear-W), and
 * opaque clamped/mirrored general spans (all 9 repeat/flip SxT modes).
 * Compare palette C, palette ARM, and non-palette reference bit for bit. */
static void scan_palette_fast_paths(void) {
    extern int r3df_use_asm;
    const int keep = r3df_scan_palette, cuts = r3df_cuts, direct = r3df_direct, asmKeep = r3df_use_asm;
    const uint32_t seed = rng;
    static uint32_t layer[256*192];
    static uint8_t cov[192], savedTex[1024];
    static r3df_out o;
    /* Build a compact 32x32 A3I5 texture in tex[0] (offset 0x8000) with 4 distinct
     * texel classes: alpha=0 (hole), alpha=18 & 45 (translucent), alpha=63 (solid),
     * plus uniform rows (y=0..3) to hit uniform/non-uniform/solid/blend paths without
     * overflowing the 1024-entry palette. */
    const uint32_t a3Addr = 0x8000;
    memcpy(savedTex, tex[0] + a3Addr, sizeof savedTex);
    for (int y = 0; y < 32; y++) {
        for (int x = 0; x < 32; x++) {
            uint8_t v;
            if (y < 2) v = (2u << 5) | 1u;             /* uniform translucent row */
            else if (y == 2) v = 0u;                   /* uniform alpha-0 row */
            else if (y == 3) v = (7u << 5) | 2u;       /* uniform solid (alpha=63) row */
            else {
                static const uint8_t vals[4] = { 0u, (2u << 5) | 1u, (5u << 5) | 2u, (7u << 5) | 3u };
                v = vals[(x + y) & 3];
            }
            tex[0][a3Addr + y * 32 + x] = v;
        }
    }
    r3df_invalidate();
    r3d_ctx c = { .fb = {layer}, .out = &o, .polys = polys, .verts = verts,
        .tex3D = tex, .pal3D = pal, .edgeColor = R.edge, .toonTable = R.toon,
        .disp3DCnt = 0x29, .clearDepth = 0x7fff };
    r3df_direct = 1;
    rng = 0x51A9F00Du;
    int palScenes = 0;
    for (int scene = 0; scene < 24; scene++) {
        npoly = nvert = 0;
        c.clearColor = (scene & 1) ? 0x071f1234 : 0;
        r3df_cuts = (cuts | R3DF_CUT_SCAN) & ~(scene & 2 ? R3DF_CUT_ORDER : 0);
        for (int i = 0; i < 60; i++) {
            int x = rr(0, 210), y = rr(0, 145), d = 0xd00100 - 20 * i;
            if (i < 36) {
                /* Opaque background tiles + opaque SCAN_FLIP general spans covering all 9 SxT modes */
                int z[] = { d, d + (i & 1 ? 64 : 0), d + 120, d + 120 };
                int w[] = { 7001, 7001, 8409, 8409 };
                if (i >= 18) {
                    int m = (i - 18) % 9;
                    int ms = m % 3, mt = m / 3;
                    int s[] = { -160, 720, 720, -160 }, t[] = { -120, -120, 680, 680 };
                    if (i % 4 == 0) { w[0] = 32700; w[1] = 120; w[2] = 120; w[3] = 32700; }
                    else if (i % 4 == 1) { w[0] = w[1] = w[2] = w[3] = 8192; }
                    else if (i % 4 == 2) { w[0] = 9001; w[1] = 8900; w[2] = 8900; w[3] = 9001; }
                    r3d_poly *p = quad(x, y, x + 36, y + 28, z, w, s, t, 0);
                    verts[p->vertices + 1].y += 2;
                    p->textureFmt = 2; p->sizeS = p->sizeT = 32;
                    p->repeatS = ms > 0; p->flipS = ms == 2;
                    p->repeatT = mt > 0; p->flipT = mt == 2;
                    p->transparent0 = i & 1;
                    p->id = (uint8_t)((i & 1) ? 17 : 0);
                    p->wBuffer = 0;
                    for (int k = 0; k < 4; k++) verts[p->vertices + k].color = 0x3ffff;
                } else {
                    int s[] = { 0, 512, 512, 0 }, t[] = { 0, 0, 512, 512 };
                    r3d_poly *p = quad(x, y, x + 42, y + 36, z, w, s, t, 0);
                    p->textureFmt = 2; p->sizeS = p->sizeT = 32;
                    p->repeatS = p->repeatT = 1; p->transparent0 = i & 1;
                    p->id = (uint8_t)((i & 1) ? 17 : 0); p->wBuffer = 0;
                    for (int k = 0; k < 4; k++) verts[p->vertices + k].color = 0x3ffff;
                }
            } else if (i < 50) {
                /* Translucent tiles: regular, column, sloped-S, wide-dS, linear-W */
                int kind = (i - 36) % 5;
                int z[] = { d, d, d + 80, d + 80 };
                int w[] = { 7001, 7001, 8409, 8409 };
                int s[] = { 0, 512, 512, 0 }, t[] = { 0, 0, 512, 512 };
                if (kind == 1) { /* SCAN_COLUMN */
                    s[0] = s[1] = 32; s[2] = s[3] = 480;
                    t[0] = t[3] = 16; t[1] = t[2] = 496;
                } else if (kind == 2) { /* sloped S */
                    s[0] = -40; s[1] = 480; s[2] = 560; s[3] = 20;
                } else if (kind == 3) { /* wide dS -> C fallback */
                    s[0] = s[3] = -20000; s[1] = s[2] = 20000;
                } else if (kind == 4) { /* linear-W -> C fallback */
                    w[0] = w[1] = w[2] = w[3] = 8192;
                }
                int x2 = (i == 49) ? 256 : x + 28;
                r3d_poly *p = quad(x, y, x2, y + 22, z, w, s, t, 0);
                p->textureFmt = (i & 1) ? 1 : 2;
                p->textureAddr = (p->textureFmt == 1) ? a3Addr : 0;
                p->sizeS = p->sizeT = 32;
                p->repeatS = p->repeatT = 1;
                p->alpha = (p->textureFmt == 2) ? 21 : 63;
                p->id = (uint8_t)((i & 2) ? 11 : 5);
                p->wBuffer = 0;
                for (int k = 0; k < 4; k++) verts[p->vertices + k].color = 0x3ffff;
            } else {
                /* Translucent general spans: level, mild persp, steep persp (divide), linear-W */
                int kind = (i - 50) % 4;
                int z[] = { d, d + (kind & 1 ? 200 : 0), d + 120, d + 40 };
                int w[] = { 7001, 7001, 8409, 8409 };
                if (kind == 1) { w[0] = 9001; w[1] = 8800; w[2] = 8800; w[3] = 9001; }
                else if (kind == 2) { w[0] = 32700; w[1] = 95; w[2] = 120; w[3] = 32000; }
                else if (kind == 3) { w[0] = w[1] = w[2] = w[3] = 8192; }
                int s[] = { -80, 600, 520, 40 }, t[] = { -40, 80, 560, 440 };
                r3d_poly *p = quad(x, y, x + 28, y + 22, z, w, s, t, 0);
                verts[p->vertices + 1].y += 3;
                p->textureFmt = (i & 1) ? 1 : 2;
                p->textureAddr = (p->textureFmt == 1) ? a3Addr : 0;
                p->sizeS = p->sizeT = 32;
                p->repeatS = p->repeatT = 1;
                p->alpha = (p->textureFmt == 2) ? 19 : 63;
                p->id = (uint8_t)((i & 2) ? 11 : 5);
                p->wBuffer = 0;
                for (int k = 0; k < 4; k++) verts[p->vertices + k].color = 0x3ffff;
            }
        }
        r3df_scan_palette = 0;
        r3df_use_asm = 0;
        r3df_frame(&c, npoly, 0);
        r3df_out_materialise(&o, layer);
        memcpy(first_fast, layer, sizeof layer);
        memcpy(cov, o.cov, sizeof cov);
        for (int useAsm = 0; useAsm < 2; useAsm++) {
            memset(layer, 0x5a, sizeof layer);
            r3df_scan_palette = 2;
            r3df_use_asm = useAsm;
            r3df_frame(&c, npoly, 0);
            if (o.palette) palScenes += useAsm;
            CHECK_MEM(cov, o.cov, sizeof cov);
            r3df_out_materialise(&o, layer);
            CHECK_MEM(first_fast, layer, sizeof layer);
        }
    }
    printf("  r3df scan palette fast paths: %d of 24 scenes packed, ARM/C/non-palette identical\n", palScenes);
    CHECK(palScenes == 24);
    memcpy(tex[0] + a3Addr, savedTex, sizeof savedTex);
    r3df_invalidate();
    r3df_scan_palette = keep;
    r3df_use_asm = asmKeep;
    r3df_direct = direct;
    r3df_cuts = cuts;
    rng = seed;
    npoly = nvert = 0;
}

/* EXP-0118: every kind of row of the palette kernel at every width that matters: tiles, texture columns, constant S, general
 * spans of mild, steep, equal and linear W, and a texture of 64K texels (a larger one is never decoded); opaque, with holes and translucent; at the
 * left, at the right end of the line and cut by it; behind strips one to seven pixels wide, nearer or at the same depth,
 * so that groups of four are partly hidden. The palette path in ARM and in C against the ordinary spans */
static void scan_palette_rows(void) {
    extern int r3df_use_asm;
    static const int widths[] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 11, 12, 15, 16, 17, 31, 64, 127, 128, 255, 256 };
    enum { KINDS = 10, NW = sizeof widths / sizeof *widths };
    const int keep = r3df_scan_palette, cuts = r3df_cuts, direct = r3df_direct, asmKeep = r3df_use_asm;
    const uint32_t seed = rng;
    static uint32_t layer[256 * 192];
    static uint8_t cov[192];
    static r3df_out o;
    r3d_ctx c = { .fb = {layer}, .out = &o, .polys = polys, .verts = verts, .tex3D = tex, .pal3D = pal, .edgeColor = R.edge,
        .toonTable = R.toon, .disp3DCnt = 0x29, .clearDepth = 0x7fff, .clearColor = 0x3F1F1234 };
    int frames = 0, packed = 0, drawn = 0; long bad = 0;
    r3df_direct = 1;
    rng = 0x0118E5A1u;
    for (int kind = 0; kind < KINDS; kind++) for (int look = 0; look < 3; look++) for (int place = 0; place < 3; place++) for (int wi = 0; wi < NW; wi += 5) {
        npoly = nvert = 0;
        r3df_cuts = (cuts | R3DF_CUT_SCAN) & ~(frames & 1 ? R3DF_CUT_ORDER : 0);
        const int flat[4] = { 0, 0, 0, 0 }, d = 0x700000;
        const int zb[4] = { d + 0x10000, d + 0x10000, d + 0x10000, d + 0x10000 }, w7[4] = { 7001, 7001, 7001, 7001 };
        r3d_poly *b = quad(0, 0, 256, 192, zb, w7, flat, flat, 0); /* (behind) */
        b->textureFmt = 2; b->sizeS = b->sizeT = 32; b->repeatS = b->repeatT = 1; b->transparent0 = 0; b->alpha = 63; b->id = 1; b->wBuffer = 0;
        for (int k = 0, x = rr(0, 5); k < 60; k++, x = x > 248 ? rr(0, 9) : x) {
            const int wd = rr(1, 7), z = rnd() & 1 ? d : d - 0x100 * rr(1, 40), zz[4] = { z, z, z, z }, y = rr(0, 100);
            r3d_poly *q = quad(x, y, x + wd, y + rr(30, 90), zz, w7, flat, flat, 0);
            q->textureFmt = 2; q->sizeS = q->sizeT = 32; q->repeatS = q->repeatT = 1; q->transparent0 = 0; q->alpha = 63; q->id = (uint8_t)rr(2, 9); q->wBuffer = 0;
            x += wd + rr(1, 12);
        }
        for (int k = 0; k < 5; k++) {
            const int wd = widths[wi + k], y = 4 + k * 37, h = k == 3 ? rr(1, 3) : rr(8, 34);
            const int x = place == 0 ? rr(0, 1) * (wd < 200 ? rr(1, 9) : 0) : place == 1 || kind >= 4 ? 256 - wd : rr(0, 256 - wd);
            int z[4] = { d, d, d, d }, w[4] = { 7001, 7001, 8409, 8409 };
            int s[4] = { -60, 700, 700, -60 }, t[4] = { -40, -40, 600, 600 };
            if (kind == 1) { s[2] = 900; s[3] = 80; }
            else if (kind == 2) { s[0] = s[1] = rr(-200, 40); s[2] = s[3] = rr(300, 900); t[0] = t[3] = rr(-300, 100); t[1] = t[2] = rr(200, 1100); }
            else if (kind == 3) s[0] = s[1] = s[2] = s[3] = rr(-100, 600);
            else if (kind >= 4) {
                t[0] = -40; t[1] = 90; t[2] = 610; t[3] = 480;
                if (kind == 4) { w[0] = 9001; w[1] = 7400; w[2] = 7300; w[3] = 9100; }
                else if (kind == 5) w[0] = w[1] = w[2] = w[3] = 8192;
                else if (kind == 6) { w[0] = 32700; w[1] = 95; w[2] = 120; w[3] = 32000; }
                else if (kind == 7) w[0] = w[1] = w[2] = w[3] = 8200;
                else if (kind == 8) { w[0] = 9001; w[1] = 7400; w[2] = 7300; w[3] = 9100; s[0] = s[1] = s[2] = s[3] = rr(-100, 600); }
                else { w[0] = 9001; w[1] = 7400; w[2] = 7300; w[3] = 9100; s[1] = s[2] = 8100; t[2] = 4000; t[3] = 3900; }
                if (k & 1) { z[1] += 0x3000; z[2] += 0x2000; }
            }
            r3d_poly *p = quad(x, y, x + wd, y + h, z, w, s, t, 0);
            if (place == 2 && kind >= 4 && wd > 4) /* the right side slanted, up or down to the screen's end: a steep one from x 256 on top covers pixel 256 */
                verts[p->vertices + (k & 1 ? 2 : 1)].x -= rr(1, rnd() & 1 || wd < 12 ? 2 : wd / 2);
            p->textureFmt = 2; p->sizeS = kind == 9 ? 256 : 32; p->sizeT = kind == 9 ? 256 : kind == 2 ? 64 : 32;
            p->repeatS = p->repeatT = 1; p->transparent0 = look == 1; p->alpha = look == 2 ? 21 : 63;
            p->id = (uint8_t)(20 + k); p->wBuffer = 0;
            drawn++;
        }
        for (int i = 0; i < nvert; i++) verts[i].color = 0x3FFFF;
        r3df_scan_palette = 0; r3df_use_asm = 0;
        r3df_frame(&c, npoly, 0);
        r3df_out_materialise(&o, layer);
        memcpy(first_fast, layer, sizeof layer); memcpy(cov, o.cov, sizeof cov);
        for (int useAsm = 0; useAsm < 2; useAsm++) {
            memset(layer, 0x5a, sizeof layer);
            r3df_scan_palette = 2; r3df_use_asm = useAsm;
            r3df_frame(&c, npoly, 0);
            packed += useAsm && o.palette;
            r3df_out_materialise(&o, layer);
            if ((memcmp(first_fast, layer, sizeof layer) || memcmp(cov, o.cov, sizeof cov)) && bad++ < 6) {
                int i = 0; while (i < 256 * 192 && first_fast[i] == layer[i]) i++;
                printf("  r3df palette rows: kind %d look %d place %d widths %d.. asm %d: x %d y %d is %08X, not %08X\n", kind, look, place, widths[wi], useAsm,
                    i % 256, i / 256, i < 256 * 192 ? layer[i] : 0, i < 256 * 192 ? first_fast[i] : 0);
            }
        }
        frames++;
    }
    printf("  r3df palette rows: %d polygons of %d kinds and %d widths in %d frames, %d packed; %ld differ\n", drawn, KINDS, NW, frames, packed, bad);
    CHECK(bad == 0);
    CHECK(packed == frames);
    r3df_invalidate();
    r3df_scan_palette = keep; r3df_use_asm = asmKeep; r3df_direct = direct; r3df_cuts = cuts;
    rng = seed;
    npoly = nvert = 0;
}

/* Untouched pixels keep a stale colour word while a band is drawn. The
 * packed batch must still produce the walker's picture over a garbage
 * layer, both after a batch that covered every row (fill afterwards) and
 * after one that left rows clear (fill first), including translucent
 * polygons over untouched pixels and over each other. */
static void scan_lazy_clear(void) {
    const int cuts = r3df_cuts, direct = r3df_direct;
    const uint32_t seed = rng;
    static uint32_t layer[256*192];
    static r3df_out o;
    r3d_ctx c = { .fb = {layer}, .out = &o, .polys = polys, .verts = verts,
        .tex3D = tex, .pal3D = pal, .edgeColor = R.edge, .toonTable = R.toon,
        .disp3DCnt = 0x29, .clearDepth = 0x7fff };
    r3df_direct = 1;
    for (int round = 0; round < 24; round++) {
        npoly = nvert = 0;
        const int cover = round % 4;          /* 0 none, 1 full screen, 2 top half, 3 full and translucent */
        c.clearColor = (round & 1) ? 0x071f1234 : 0x001f7c1f;
        if (cover) {
            int z[] = {0xF00000, 0xF00000, 0xF00000, 0xF00000}, w[] = {7001,7001,7001,7001};
            int s[] = {0,512,512,0}, t[] = {0,0,512,512};
            r3d_poly *p = quad(0, 0, 256, cover == 2 ? 96 : 192, z, w, s, t, 0);
            p->textureFmt = 3; p->sizeS = p->sizeT = 32; p->repeatS = p->repeatT = 1;
            p->transparent0 = 0; p->id = 1; p->wBuffer = 0;
            if (cover == 3) {
                int z2[] = {0x10000, 0x10000, 0x10000, 0x10000};
                p = quad(0, 0, 256, 192, z2, w, s, t, 0);
                p->textureFmt = 3; p->sizeS = p->sizeT = 32; p->repeatS = p->repeatT = 1;
                p->id = 2; p->alpha = 20; p->wBuffer = 0;
            }
        }
        for (int i = 0; i < 56; i++) {
            int x = rr(0,220), y = rr(0,162), d = rr(200,500000);
            int z[] = {d, d, d+4096, d+4096}, w[] = {7001,7001,8409,8409};
            int s[] = {-40,600,600,0}, t[] = {0,0,400,400};
            if (i % 7 == 3) w[0] = w[1] = w[2] = w[3] = 8192;
            r3d_poly *p = quad(x, y, x+rr(1,36), y+rr(1,30), z, w, s, t, i%11 == 4);
            p->textureFmt = i%5 ? 3 : 1;
            p->sizeS = p->sizeT = 32;
            p->repeatS = p->repeatT = 1;
            p->transparent0 = i & 1;
            p->id = 8 + i;
            p->wBuffer = 0;
            if (i%3 != 0) p->alpha = (uint8_t)rr(1, 30);
        }
        r3df_cuts = cuts & ~R3DF_CUT_SCAN;
        r3df_frame(&c,npoly,0);
        r3df_out_materialise(&o,layer);
        memcpy(first_fast,layer,sizeof(layer));
        for (int k = 0; k < 256*192; k++) layer[k] = 0x5A5A5A5Au ^ (uint32_t)k * 2654435761u;
        const uint32_t hits = r3df_st.scanFrames;
        r3df_cuts = cuts | R3DF_CUT_SCAN | R3DF_CUT_ORDER;
        r3df_frame(&c,npoly,0);
        r3df_out_materialise(&o,layer);
        CHECK(r3df_st.scanFrames == hits + 1);
        CHECK_MEM(first_fast,layer,sizeof(layer));
    }
    r3df_direct = direct;
    r3df_cuts = cuts;
    rng = seed;
    npoly = nvert = 0;
}

/* Flat convex polygons of 3 to 8 vertices, several edges on each side:
 * the packed batch (both sides walked together) against the walker. */
static void scan_convex_frames(void) {
    const int cuts = r3df_cuts, direct = r3df_direct;
    const uint32_t seed = rng;
    static uint32_t layer[256*192];
    static r3df_out o;
    r3d_ctx c = { .fb = {layer}, .out = &o, .polys = polys, .verts = verts,
        .tex3D = tex, .pal3D = pal, .edgeColor = R.edge, .toonTable = R.toon,
        .disp3DCnt = 0x29, .clearDepth = 0x7fff };
    r3df_direct = 1;
    int packed = 0;
    for (int scene = 0; scene < 120; scene++) {
        npoly = nvert = 0;
        c.clearColor = (scene & 1) ? 0x071f1234 : 0;
        for (int i = 0; i < 60; i++) {
            const int n = rr(3, 8), cx = rr(-10, 265), cy = rr(-10, 200), r = rr(2, scene % 3 ? 40 : 120);
            r3d_poly *p = poly_new();
            const uint32_t col = rnd() % 4 ? 0x3FFFF : rcolor();
            const int zb = rr(0, 0xFFF000), wb = rr(4700, 16000);
            for (int k = 0; k < n; k++) {
                /* angles ascend clockwise on screen: a convex polygon */
                const int a = k * 16 / n + (int)(rnd() % (unsigned)(16 / n > 1 ? 16 / n : 1));
                const int rad = r * rr(768, 1024) / 1024;
                int x = cx + dirs[a & 15][0] * rad / 1024, y = cy + dirs[a & 15][1] * rad / 1024;
                if (x < 0) x = 0;
                if (x > 256) x = 256;
                if (y < 0) y = 0;
                if (y > 192) y = 192;
                int z = zb + rr(0, 0xFFF), w = wb + rr(-wb / 8, wb / 8);
                vert_new(p, x, y, z, w, rr(-600, 600), rr(-600, 600), col);
            }
            p->clockwise = 1;
            set_wshift(p);
            p->textureFmt = i % 5 ? 3 : 1;
            p->sizeS = p->sizeT = 32;
            p->repeatS = p->repeatT = 1;
            p->flipS = i % 13 == 3;
            p->transparent0 = i & 1;
            p->id = (uint8_t)i;
            p->wBuffer = 0;
            if (i % 9 == 4) p->alpha = 21;
        }
        r3df_cuts = cuts & ~R3DF_CUT_SCAN;
        r3df_frame(&c,npoly,0);
        r3df_out_materialise(&o,layer);
        memcpy(first_fast,layer,sizeof(layer));
        const uint32_t hits = r3df_st.scanFrames;
        r3df_cuts = cuts | R3DF_CUT_SCAN | R3DF_CUT_ORDER;
        r3df_frame(&c,npoly,0);
        r3df_out_materialise(&o,layer);
        packed += r3df_st.scanFrames != hits;
        CHECK_MEM(first_fast,layer,sizeof(layer));
    }
    printf("  r3df scan convex: %d of 120 frames packed, each equal to the walker's\n", packed);
    CHECK(packed >= 60);
    r3df_direct = direct;
    r3df_cuts = cuts;
    rng = seed;
    npoly = nvert = 0;
}

/* raster-mem: the packed path's depth ring and translucent rows in a page-aligned block (r3df_set_rows, the core's
 * Core-tail block) instead of the line ring: every packed batch the same picture and coverage either way, whatever the
 * block held before (two garbage patterns), and the block is the one drawn in (its words change). A batch reads only
 * what it wrote first: the block is scratch. Before raster-mem the rows had no other place. */
static void scan_rows_block(void) {
    const int cuts = r3df_cuts, direct = r3df_direct;
    const uint32_t seed = rng;
    static uint32_t layer[256*192], ref[256*192];
    static uint8_t refCov[192];
    static _Alignas(4096) uint8_t block[R3DF_ROWS_BYTES];
    static r3df_out o;
    r3d_ctx c = { .fb = {layer}, .out = &o, .polys = polys, .verts = verts,
        .tex3D = tex, .pal3D = pal, .edgeColor = R.edge, .toonTable = R.toon,
        .disp3DCnt = 0x29, .clearDepth = 0x7fff };
    void *const was = r3df_rows();
    r3df_direct = 1;
    int packed = 0, diff = 0, untouched = 0;
    for (int scene = 0; scene < 60; scene++) {
        npoly = nvert = 0;
        c.clearColor = (scene & 1) ? 0x071f1234 : 0;
        for (int i = 0; i < 60; i++) {
            const int n = rr(3, 8), cx = rr(-10, 265), cy = rr(-10, 200), r = rr(2, scene % 3 ? 40 : 120);
            r3d_poly *p = poly_new();
            const uint32_t col = rnd() % 4 ? 0x3FFFF : rcolor();
            const int zb = rr(0, 0xFFF000), wb = rr(4700, 16000);
            for (int k = 0; k < n; k++) {
                const int a = k * 16 / n + (int)(rnd() % (unsigned)(16 / n > 1 ? 16 / n : 1));
                const int rad = r * rr(768, 1024) / 1024;
                int x = cx + dirs[a & 15][0] * rad / 1024, y = cy + dirs[a & 15][1] * rad / 1024;
                if (x < 0) x = 0;
                if (x > 256) x = 256;
                if (y < 0) y = 0;
                if (y > 192) y = 192;
                vert_new(p, x, y, zb + rr(0, 0xFFF), wb + rr(-wb / 8, wb / 8), rr(-600, 600), rr(-600, 600), col);
            }
            p->clockwise = 1;
            set_wshift(p);
            p->textureFmt = i % 5 ? 3 : 1;
            p->sizeS = p->sizeT = 32;
            p->repeatS = p->repeatT = 1;
            p->transparent0 = i & 1;
            p->id = (uint8_t)i;
            p->wBuffer = 0;
            if (i % 4 == 1) p->alpha = (uint8_t)rr(1, 30);
        }
        r3df_cuts = cuts | R3DF_CUT_SCAN | R3DF_CUT_ORDER;
        r3df_set_rows(0);
        uint32_t hits = r3df_st.scanFrames;
        r3df_frame(&c,npoly,0);
        r3df_out_materialise(&o,layer);
        const int was_packed = r3df_st.scanFrames != hits;
        packed += was_packed;
        memcpy(ref,layer,sizeof(layer));
        memcpy(refCov,o.cov,sizeof(refCov));
        for (int g = 0; g < 2; g++) {
            for (unsigned k = 0; k < sizeof block; k++) block[k] = (uint8_t)(g ? 0xFF ^ k * 7u : k * 2654435761u >> 24);
            r3df_set_rows(block);
            CHECK(r3df_rows() == block);
            hits = r3df_st.scanFrames;
            r3df_frame(&c,npoly,0);
            r3df_out_materialise(&o,layer);
            CHECK(r3df_st.scanFrames - hits == (uint32_t)was_packed);
            diff += memcmp(ref,layer,sizeof(layer)) != 0 || (was_packed && memcmp(refCov,o.cov,sizeof(refCov)) != 0);
            int changed = 0;
            for (unsigned k = 0; k < sizeof block && !changed; k++)
                changed = block[k] != (uint8_t)(g ? 0xFF ^ k * 7u : k * 2654435761u >> 24);
            untouched += was_packed && !changed;
        }
    }
    printf("  r3df scan rows block: %d of 60 frames packed, %d differ with the rows in a page-aligned block, %d left it "
        "untouched\n", packed, diff, untouched);
    CHECK(packed >= 30);
    CHECK(diff == 0);
    CHECK(untouched == 0);
    r3df_set_rows(was);
    r3df_direct = direct;
    r3df_cuts = cuts;
    rng = seed;
    npoly = nvert = 0;
}

/* Truncating a 24.8 ceiling step at each edge position is not exact.
 * For example 1/17 * 16 rounds up to 1. Check the production
 * reciprocal and factor against the original interpolators at all
 * positions, including W pairs with a zero denominator. */
extern int r3df_test_scan_edge(int z0, int z1, int w0, int w1, int len, int pos);
static void scan_edge_values(void) {
    CHECK(r3df_test_scan_edge(0, 1, 3, 7, 17, 16));
    uint32_t seed = rng;
    int bad = 0;
    for (int len = 1; len <= 256; len++) {
        for (int k = 0; k <= len; k++) {
            bad += !r3df_test_scan_edge(0, 0xffffff, 1, 1, len, k);
            bad += !r3df_test_scan_edge(0xffffff, 0, 32767, 1, len, k);
            bad += !r3df_test_scan_edge(1, 0xfffffe, 2, 32767, len, k);
            int z0 = (int)(rnd() & 0xffffffu), z1 = (int)(rnd() & 0xffffffu);
            int w0 = rr(1, 32767), w1 = rr(1, 32767);
            bad += !r3df_test_scan_edge(z0, z1, w0, w1, len, k);
        }
    }
    CHECK(bad == 0);
    rng = seed;
}

/* Compare complete batches with and without the compact jobs. Full-height
 * columns in the last batch overflow the old 28-byte span reservation even
 * though an eight-byte profile per row would fit. Both must fall back. */
static void scan_stream_frames(void) {
    extern int r3df_scan_stream;
    const int cuts = r3df_cuts, stream = r3df_scan_stream, direct = r3df_direct;
    const uint32_t seed = rng;
    static uint32_t layer[256*192];
    static r3df_out o;
    r3d_ctx c = { .fb = {layer}, .out = &o, .polys = polys, .verts = verts,
        .tex3D = tex, .pal3D = pal, .edgeColor = R.edge, .toonTable = R.toon,
        .disp3DCnt = 0x29, .clearDepth = 0x7fff };
    r3df_cuts |= R3DF_CUT_SCAN;
    r3df_direct = 1;
    for (int scene = 0; scene <= 16; scene++) {
        npoly = nvert = 0;
        for (int i = 0; i < 48; i++) {
            int x = rr(8,190), y = scene == 16 ? 0 : rr(0,148);
            int height = scene == 16 ? 192 : rr(8,44);
            int single = scene != 16 && i % 4 == 0;
            int bottom = (i & 1) ? 0xffffff : 0;
            int z[] = {0xffffff-bottom,0xffffff-bottom,bottom,bottom};
            int w[] = {7001,7001,8409,8409};
            int s[] = {-32768,-32768,32767,32767};
            int t[] = {256,-256,-256,256};
            if (single) z[1] = z[2] = 0x800000;
            if (i % 3 == 0) w[0] = w[1] = 8192;
            if (scene != 16 && i % 7 == 0) t[2] = t[1] = -257;
            /* Horizontal endpoints at the first texel beyond the edge.
             * Try both axes with just enough linear-step margin and
             * one unit too little. A bottom W of one can round f to
             * 512 early, so the vertical endpoint then matters too. */
            int border = (scene & 1) && !single;
            if (border) {
                int gap = 15 + (i % 3);
                if (i & 2) {
                    s[0] = s[3] = 1024-gap; s[1] = s[2] = 1024;
                    t[0] = t[1] = 0; t[2] = t[3] = 512;
                } else {
                    s[0] = s[1] = 0; s[2] = s[3] = 1024;
                    t[0] = t[3] = 512-gap; t[1] = t[2] = 512;
                }
                if (i & 8) w[2] = w[3] = 1;
                if (i % 11 == 0) { x = 0; height = 32; }
            }
            int right = border && !x ? 256 : x + (single ? 1 : 34);
            r3d_poly *p = quad(x,y,right,y+height,z,w,s,t,0);
            p->textureFmt = 3; p->sizeS = 64; p->sizeT = 32;
            p->repeatS = p->repeatT = !border || (i & 16);
            p->flipS = p->flipT = border && (i & 16);
            p->transparent0 = i & 1;
            p->id = (uint8_t)i;
            p->wBuffer = 0;
            if (i%5 == 3) p->alpha = 23;
            r3d_vertex *v = verts + p->vertices;
            if (!single && x) { v[2].x += rr(-8,8); v[3].x += rr(-8,8); }
            if (i & 2) {
                r3d_vertex tmp = v[1]; v[1] = v[3]; v[3] = tmp;
                p->clockwise = 0;
            }
            if (i & 4) {
                r3d_vertex tmp = v[2]; v[2] = v[3]; v[3] = tmp;
                p->crossed = 1;
            }
        }
        uint8_t cov[192];
        for (int pass = 0; pass < 2; pass++) {
            r3df_scan_stream = pass ? 7 : 0;
            uint32_t hits = r3df_st.scanFrames;
            r3df_frame(&c,npoly,0);
            r3df_out_materialise(&o,layer);
            CHECK(r3df_st.scanFrames == hits + (scene != 16));
            if (!pass) {
                memcpy(first_fast, layer, sizeof(layer));
                memcpy(cov,o.cov,sizeof(cov));
            } else {
                CHECK_MEM(first_fast,layer,sizeof(layer));
                if (scene != 16) CHECK_MEM(cov,o.cov,sizeof(cov));
            }
        }
    }
    r3df_scan_stream = stream;
    r3df_direct = direct;
    r3df_cuts = cuts;
    rng = seed;
    npoly = nvert = 0;
}

#if defined(__arm__)
#include "r3df_scan_job.h"

/* Direct ARM comparison against ordinary spans. Exercise the signed
 * scaled-delta limits, both texture axes wrapping, linear W, singletons,
 * equal depths with different low bits, the last column and last band. */
static void scan_stream_planes(void) {
    typedef struct { uint32_t depth[4][256], colour[1024]; uint8_t id[1024]; } planes;
    static planes got, ref;
    static uint8_t texels[1024*32];
    const uint32_t seed = rng;
    uint32_t recip[257], lut[256];
    const uint16_t order[] = {0};
    scan_band b = { .colour = got.colour, .trans = got.id, .start = 188 };
    scan_band c = { .colour = ref.colour, .trans = ref.id, .start = 188 };
    for (int r = 0; r < 4; r++) { b.depth[r] = got.depth[r]; c.depth[r] = ref.depth[r]; }
    for (unsigned i = 1; i <= 256; i++) recip[i] = UINT32_MAX / i;
    for (unsigned i = 0; i < sizeof(texels); i++) texels[i] = rnd();
    for (int i = 0; i < 512; i++) {
        int sh = 3 + (i & 7), width = 1 + (i >> 1), x = 256 - width;
        int single = i & 8, trans = !single && (i & 16);
        if (single) { width = 1; x = i & 64 ? 255 : 0; }
        int tl = i & 32 ? -32768 : 32767;
        int tr = tl + (i & 32 ? (32767 >> sh) : -(32768 >> sh));
        for (int k = 0; k < 256; k++)
            lut[k] = k % 11 ? ((trans && (k & 1) ? 23u : 63u) << 18) | (rnd() & 0x3ffff) : 0;
        scan_curve curve[4];
        scan_span sp[4];
        scan_job j = { .tex = texels, .lut = lut, .rcp = recip,
            .mask = ((1u << sh)-1) | 31 << 10 | sh << 20,
            .flags = 29 | (trans ? SCAN_TRANS : 0), .top = 188, .bottom = 191 };
        scan_job oracle = j;
        oracle.sp = sp;
        for (int r = 0; r < 4; r++) {
            uint32_t z = (r == 0 ? 0u : r == 3 ? 0xffffff00u : rnd() & 0xffffff00u);
            int lin = (i + r) % 9 == 0, s = -32768 + ((65535 * (r*137)) >> 9);
            curve[r] = (scan_curve){z | lin, r*137};
            sp[r] = (scan_span){ .x = x, .width = width, .e0 = !r || r==3 ? width : 1,
                .e1 = width-1, .z = z, .dz = single ? 0x80000000u : 0,
                .s0 = s, .s1 = s, .t0 = tl, .t1 = tr, .w0 = 8192+!lin, .w1 = single ? 1 : 8192+!lin };
            for (int k = 0; k < 256; k++) {
                got.depth[r][k] = (i+k)%3 ? z | (rnd() & 255) : z+256;
                got.colour[r*256+k] = rnd() & 0xffffff;
                got.id[r*256+k] = k%5 ? 255 : 29;
            }
        }
        if (single) {
            j.flags |= SCAN_SINGLE;
            j.sp = sp;
        } else {
            j.flags |= SCAN_COLUMN | SCAN_TILE;
            j.xl = x << 16; j.xr = 255 << 16; j.curve = curve;
            j.sl = j.el = tl; j.sr = j.er = tr;
            j.t0 = -32768; j.dt = 65535;
        }
        ref = got;
        r3df_scan_band_arm(&j, order, order+1, &b);
        r3df_scan_slow(&oracle,188,192,&c);
        CHECK_MEM(&got,&ref,sizeof(got));
    }
    rng = seed;
}


/* The scalar slow path evaluates every tile row, including the exact
 * per-pixel S, depth, endpoint bits, alpha and translucent ID rules. */
static void scan_uniform_rows(void) {
    typedef struct {
        uint32_t depth[4][256], colour[1024];
        uint8_t id[1024];
    } planes;
    static planes got, ref;
    uint32_t recip[257], lut[256] = {0};
    for (unsigned i = 1; i <= 256; i++) recip[i] = UINT32_MAX / i;
    scan_curve curve[6];
    const unsigned widths[] = {1, 2, 3, 4, 7, 32, 255, 256};
    const uint16_t order[] = {2, 0, 1};
    uint8_t tex[8][8] = {{0}}, flags[8] = {0};
    scan_band b = { .colour = got.colour, .trans = got.id, .start = 12 };
    scan_band c = { .colour = ref.colour, .trans = ref.id, .start = 12 };
    for (int r = 0; r < 4; r++) {
        b.depth[r] = got.depth[(r+2)%4];
        c.depth[r] = ref.depth[(r+2)%4];
    }
    const uint32_t z = 0x7f8400;
    for (unsigned alpha = 0; alpha < 64; alpha++)
    for (unsigned w = 0; w < sizeof widths / sizeof widths[0]; w++)
    for (int mode = 0; mode < 8; mode++) {
        int x = 256 - widths[w];
        /* Wrapped negative T visits rows 7,0,1,2. Row 0 forces a return
         * through C between two uniform rows. Distinct indices can decode
         * to the same colour, including index 255. */
        lut[62] = lut[255] = alpha << 18 | ((alpha * 13337 + w * 713 + mode) & 0x3ffff);
        lut[1] = 0xfc2a37;
        for (int t = 0; t < 8; t++) {
            for (int s = 0; s < 8; s++)
                tex[t][s] = !t ? s & 1 : t == 2 ? 1 : ((t+s) & 1) ? 62 : 255;
            flags[t] = !t ? 0 : t == 2 ? 3 : 1;
        }
        for (int i = 0; i < 6; i++) curve[i] = (scan_curve){z | ((mode+i)&1), i*64};
        for (int i = 0; i < 1024; i++) {
            got.colour[i] = 0x4000000 | ((i * 7919u + alpha * 41009u) & 0xffffff);
            got.id[i] = i % 5 ? 255 : 63;
            got.depth[i/256][i%256] = i%3 == 0 ? z-1 : i%3 == 1 ? z|255 : z+256;
        }
        ref = got;
        r3df_scan_cc = 0x4000000 | ((alpha * 2654435761u) & 0xffffff);
        scan_job jobs[3], expected[3];
        for (int k = 0; k < 3; k++) {
            int top = k == 2 ? 13 : 12 - (mode & 1);
            jobs[k] = (scan_job){
                .tex = tex[0], .lut = lut, .mask = 7 | 7 << 10 | 3 << 20,
                .top = top, .bottom = k == 2 ? 14 : 15 + (mode & 1),
                .flags = SCAN_TILE | SCAN_FIXED_S | (k == 2 ? 62 : SCAN_TRANS | 63),
                .rcp = recip, .xl = x << 16, .xr = 255 << 16,
                .dxl = x ? -6553 : 0, .dxr = 0, .curve = curve,
                .sl = (mode & 2) ? -32768 : -128, .sr = (mode & 2) ? 32767 : 256,
                .t0 = k == 2 ? 32 : (top - 13) * 16, .dt = k == 2 ? 0 : 128,
                .rowFlags = (mode & 4) ? NULL : flags
            };
            /* Also drive the mixed opaque loop and its wide-S fallback. */
            if (k == 2 && (w & 1)) jobs[k].t0 = 0;
            jobs[k].el = jobs[k].sl;
            jobs[k].er = jobs[k].sr;
            expected[k] = jobs[k];
        }
        r3df_scan_band_arm(jobs, order, order, &b);
        CHECK_MEM(&got, &ref, sizeof got);
        r3df_scan_band_arm(jobs, order, order+3, &b);
        for (int i = 0; i < 3; i++) {
            int k = order[i];
            for (int y = 12; y < 16; y++)
                if (y >= expected[k].top && y <= expected[k].bottom)
                    r3df_scan_slow(expected+k, y, y+1, &c);
            CHECK(jobs[k].xl == expected[k].xl && jobs[k].xr == expected[k].xr);
        }
        CHECK_MEM(got.depth, ref.depth, sizeof got.depth);
        CHECK_MEM(got.colour, ref.colour, sizeof got.colour);
        CHECK_MEM(got.id, ref.id, sizeof got.id);
    }
}

/* For every pair of channel values and alphas handled by the blend
 * loop, check the packed arithmetic against direct division. Odd
 * multipliers permute all 64 channel values independently per lane. */
static void scan_uniform_blend(void) {
    static uint32_t depth[4][256], colour[1024], expected[1024];
    static uint8_t id[1024];
    const uint16_t order[] = {0};
    const scan_curve curve[] = {{256,0}, {257,1}, {256,2}, {257,3}};
    const uint8_t indices[] = {0}, flags[] = {1};
    uint32_t source;
    scan_band band = {{depth[0], depth[1], depth[2], depth[3]}, colour, id, 4, 0};
    scan_job job = {
        .tex = indices, .lut = &source, .flags = SCAN_TILE | SCAN_TRANS | 17,
        .top = 4, .bottom = 7, .xr = 255 << 16, .curve = curve, .rowFlags = flags
    };
    /* Touched depth: an untouched pixel (SCAN_CLEAR, ID 255) blends with
     * the clear colour instead of its colour word. */
    const uint32_t touched = UINT32_MAX & ~SCAN_CLEAR;
    for (unsigned x = 0; x < 1024; x++) depth[x/256][x%256] = touched;
    for (unsigned a = 0; a < 63; a++)
    for (unsigned s = 0; s < 64; s++)
    for (unsigned base = 0; base < 64; base += 16) {
        source = (a << 18) | (s << 12) | ((63-s) << 6) | (s*29 & 63);
        memset(id, 255, sizeof id);
        for (unsigned x = 0; x < 1024; x++) {
            unsigned b = base + (x >> 6), d = x & 63;
            colour[x] = 0x4000000 | (b << 18) | ((d*37 & 63) << 12) | ((63-d) << 6) | d;
            uint32_t result = 0x4000000 | ((a > b ? a : b) << 18);
            for (int i = 0; i < 18; i += 6) {
                unsigned src = (source >> i) & 63, dst = (colour[x] >> i) & 63;
                result |= ((src*a + dst*(63-a)) / 63) << i;
            }
            expected[x] = !a ? colour[x] : !b ? (source | 0x4000000) : result;
        }
        r3df_scan_band_arm(&job, order, order+1, &band);
        CHECK_MEM(colour, expected, sizeof colour);
        for (unsigned x = 0; x < 1024; x++) {
            if (id[x] != (a ? 17 : 255) || depth[x/256][x%256] != touched) {
                CHECK_EQ_U32(id[x], a ? 17 : 255);
                CHECK_EQ_U32(depth[x/256][x%256], touched);
                return;
            }
        }
    }
}

/* General jobs row by row: the ARM flat opaque rows (r3df_scan_level's
 * opaque loop and r3df_scan_opaque without division) against the scalar
 * rows, beside rows that stay in C (translucent, flipped, Gouraud,
 * modulated, linear W, dividing). Random spans include zero widths,
 * rows clipped at 256, crossed edge ranges, deltas outside a signed
 * halfword, equal depths and alpha 1..62 texels. */
static void scan_general_rows(void) {
    typedef struct {
        uint32_t depth[4][256], colour[1024];
        uint8_t id[1024];
    } planes;
    static planes got, ref;
    static uint8_t texels[64*64];
    static uint32_t recip[257], lut[256];
    static scan_span spans[6][12];
    static scan_rgb rgbs[6][12];
    static r3d_poly polys6[6];
    const uint32_t seed = rng;
    for (unsigned i = 1; i <= 256; i++) recip[i] = UINT32_MAX / i;
    recip[0] = UINT32_MAX;
    scan_band b = { .colour = got.colour, .trans = got.id, .start = 20 };
    scan_band c = { .colour = ref.colour, .trans = ref.id, .start = 20 };
    for (int r = 0; r < 4; r++) {
        b.depth[r] = got.depth[(r+1)%4];
        c.depth[r] = ref.depth[(r+1)%4];
    }
    for (int round = 0; round < 3000; round++) {
        for (unsigned i = 0; i < sizeof texels; i++) texels[i] = (uint8_t)rnd();
        for (int i = 0; i < 256; i++) {
            const uint32_t k = rnd() % 8;
            const uint32_t a = k < 3 ? 63 : k < 5 ? 0 : k == 5 ? (uint32_t)rr(1, 62) : 1;
            lut[i] = a << 18 | (k == 7 ? 0 : rnd() & 0x3ffff);
        }
        const uint32_t base = (uint32_t)rr(0, 0xfffff0) << 8;
        for (int i = 0; i < 1024; i++) {
            got.colour[i] = 0x4000000 | (rnd() & 0xffffff);
            got.id[i] = rnd() % 3 ? 255 : (uint8_t)rr(0, 63);
            uint32_t d = base + ((uint32_t)rr(-8, 8) << 8);
            got.depth[i/256][i%256] = rnd() % 5 ? (d | (rnd() & 0xff)) : (rnd() & ~0x80u);
        }
        ref = got;
        r3df_scan_cc = 0x4000000 | (rnd() & 0xffffff);
        scan_job jobs[6], expected[6];
        uint16_t order[6];
        for (int k = 0; k < 6; k++) {
            order[k] = (uint16_t)k;
            /* A band list holds only jobs that reach the band. */
            const int top = rr(14, 23), reach = top + rr(0, 8), bottom = reach < 20 ? 20 + rr(0, 2) : reach;
            const int lgS = rr(3, 6), sizeS = 1 << lgS, sizeT = 8 << rr(0, 3);
            const uint32_t kind = rnd() % 16;
            uint32_t flags = (uint32_t)rr(0, 63);
            if (kind == 1 || kind == 2) flags |= SCAN_TRANS;
            if (kind == 3) flags |= SCAN_FLIP;
            if (kind == 4) flags |= SCAN_GOUR;
            if (kind == 5) flags |= SCAN_MOD;
            if (kind == 6) flags |= SCAN_TRANS | SCAN_FLIP;
            r3d_poly *p = &polys6[k];
            memset(p, 0, sizeof *p);
            p->sizeS = (uint16_t)sizeS; p->sizeT = (uint16_t)sizeT;
            p->repeatS = (uint8_t)(rnd() & 1); p->repeatT = (uint8_t)(rnd() & 1);
            p->flipS = (uint8_t)(rnd() & 1); p->flipT = (uint8_t)(rnd() & 1);
            for (int row = 0; row <= bottom - top; row++) {
                scan_span *a = &spans[k][row];
                const uint32_t shape = rnd() % 8;
                a->x = (uint16_t)(shape == 0 ? rr(200, 255) : rr(0, 255));
                a->width = (uint16_t)(shape == 1 ? 0 : shape == 2 ? 1 : shape == 0 ? rr(1, 256) : rr(1, 40));
                a->e0 = (uint16_t)rr(0, a->width + 1);
                a->e1 = (uint16_t)(rnd() % 4 ? rr(0, a->width + 1) : a->width);
                const uint32_t zk = rnd() % 4;
                a->z = zk == 0 ? (uint32_t)rr(0, 0xffffff) << 8 : (base + ((uint32_t)rr(-4, 4) << 8)) & ~0xffu;
                a->dz = rnd() % 3 ? 0 : (uint32_t)rr(-4096, 4096);
                const int wide = rnd() % 8 == 0;
                a->s0 = (int16_t)(wide ? rr(-32768, 32767) : rr(-600, 600));
                a->s1 = (int16_t)(wide ? rr(-32768, 32767) : rr(-600, 600));
                a->t0 = (int16_t)(wide && (rnd() & 1) ? rr(-32768, 32767) : rr(-600, 600));
                a->t1 = (int16_t)(wide && (rnd() & 1) ? rr(-32768, 32767) : rr(-600, 600));
                const uint32_t wk = rnd() % 6;
                int w0 = rr(2, 32767), w1 = w0;
                if (wk == 1) w1 = w0 = rr(1, 255) * 128;
                if (wk == 2) w1 = w0 + rr(-w0 / 40, w0 / 40);
                if (wk == 3) w1 = rr(2, 32767);
                if (wk == 4) w1 = w0 = (w0 & ~127) | 64;
                if (w1 < 1) w1 = 1;
                a->w0 = (uint16_t)w0; a->w1 = (uint16_t)w1;
                for (int t = 0; t < 2; t++) {
                    rgbs[k][row].r[t] = (int16_t)rr(0, 31 * 64);
                    rgbs[k][row].g[t] = (int16_t)rr(0, 31 * 64);
                    rgbs[k][row].b[t] = (int16_t)rr(0, 31 * 64);
                }
            }
            jobs[k] = (scan_job){
                .tex = texels, .lut = lut, .flags = flags, .rcp = recip,
                .mask = (uint32_t)(sizeS - 1) | (uint32_t)(sizeT - 1) << 10 | (uint32_t)lgS << 20,
                .top = (uint16_t)top, .bottom = (uint16_t)bottom
            };
            jobs[k].sp = spans[k];
            jobs[k].rgb = rgbs[k];
            jobs[k].mod = rnd() & 0xffffff;
            jobs[k].poly = p;
            expected[k] = jobs[k];
        }
        r3df_scan_band_arm(jobs, order, order + 6, &b);
        for (int k = 0; k < 6; k++)
            for (int y = 20; y < 24; y++)
                if (y >= expected[k].top && y <= expected[k].bottom)
                    r3df_scan_slow(expected + k, y, y + 1, &c);
        CHECK_MEM(got.depth, ref.depth, sizeof got.depth);
        CHECK_MEM(got.colour, ref.colour, sizeof got.colour);
        CHECK_MEM(got.id, ref.id, sizeof got.id);
        CHECK_MEM(jobs, expected, sizeof jobs);
    }
    rng = seed;
}

/* The rows the band loop runs in ARM since perf/raster-w change 2: translucent rows with a perspective factor, a Z
 * slope or wide deltas (and the level ones it ran before). Every row of these jobs must stay out of r3df_scan_slow
 * (counted through --wrap, r3df.mk), and the planes must equal r3df_scan_slow's, row by row. */
int __real_r3df_scan_slow(scan_job *, int, int, const scan_band *);
static long slowRows;
static int slowOn;
int __wrap_r3df_scan_slow(scan_job *j, int y, int limit, const scan_band *b) {
    if (slowOn) slowRows += limit - y;
    return __real_r3df_scan_slow(j, y, limit, b);
}
static void scan_arm_classes(void) {
    typedef struct {
        uint32_t depth[4][256], colour[1024];
        uint8_t id[1024];
    } planes;
    static planes got, ref;
    static uint8_t texels[64*64];
    static uint32_t recip[257], lut[256];
    static scan_span spans[6][12];
    static scan_rgb rgbs[6][12];
    static r3d_poly polys6[6];
    const uint32_t seed = rng;
    long rows = 0, persp = 0, slope = 0;
    for (unsigned i = 1; i <= 256; i++) recip[i] = UINT32_MAX / i;
    recip[0] = UINT32_MAX;
    scan_band b = { .colour = got.colour, .trans = got.id, .start = 40 };
    scan_band c = { .colour = ref.colour, .trans = ref.id, .start = 40 };
    for (int r = 0; r < 4; r++) {
        b.depth[r] = got.depth[(r+3)%4];
        c.depth[r] = ref.depth[(r+3)%4];
    }
    slowRows = 0;
    for (int round = 0; round < 3000; round++) {
        for (unsigned i = 0; i < sizeof texels; i++) texels[i] = (uint8_t)rnd();
        for (int i = 0; i < 256; i++) {
            const uint32_t k = rnd() % 8;
            const uint32_t a = k < 3 ? 63 : k < 5 ? 0 : k == 5 ? (uint32_t)rr(1, 62) : 1;
            lut[i] = a << 18 | (k == 7 ? 0 : rnd() & 0x3ffff);
        }
        const uint32_t base = (uint32_t)rr(0, 0xfffff0) << 8;
        for (int i = 0; i < 1024; i++) {
            got.colour[i] = 0x4000000 | (rnd() & 0xffffff);
            got.id[i] = rnd() % 3 ? 255 : (uint8_t)rr(0, 63);
            uint32_t d = base + ((uint32_t)rr(-8, 8) << 8);
            /* touched words, untouched ones (SCAN_CLEAR) and garbage */
            const uint32_t pick = rnd() % 6;
            got.depth[i/256][i%256] = pick < 3 ? (d | (rnd() & 0x7f)) : pick < 5 ? (d | SCAN_CLEAR | (rnd() & 63)) : rnd();
        }
        ref = got;
        r3df_scan_cc = 0x4000000 | (rnd() & 0xffffff);
        scan_job jobs[6], expected[6];
        uint16_t order[6];
        for (int k = 0; k < 6; k++) {
            order[k] = (uint16_t)k;
            const int top = rr(34, 43), reach = top + rr(0, 8), bottom = reach < 40 ? 40 + rr(0, 2) : reach;
            const int lgS = rr(3, 6), sizeS = 1 << lgS, sizeT = 8 << rr(0, 3);
            const uint32_t flags = (uint32_t)rr(0, 63) | SCAN_TRANS;
            r3d_poly *p = &polys6[k];
            memset(p, 0, sizeof *p);
            p->sizeS = (uint16_t)sizeS; p->sizeT = (uint16_t)sizeT;
            p->repeatS = (uint8_t)(rnd() & 1); p->repeatT = (uint8_t)(rnd() & 1);
            p->flipS = (uint8_t)(rnd() & 1); p->flipT = (uint8_t)(rnd() & 1);
            for (int row = 0; row <= bottom - top; row++) {
                scan_span *a = &spans[k][row];
                const uint32_t shape = rnd() % 8;
                a->x = (uint16_t)(shape == 0 ? rr(200, 255) : rr(0, 255));
                a->width = (uint16_t)(shape == 1 ? 0 : shape == 2 ? 1 : shape == 0 || shape == 3 ? rr(1, 256) : rr(1, 40));
                a->e0 = (uint16_t)rr(0, a->width + 1);
                a->e1 = (uint16_t)(rnd() % 4 ? rr(0, a->width + 1) : a->width);
                const uint32_t zk = rnd() % 4;
                /* far and near extremes, equal depths */
                a->z = zk == 0 ? (uint32_t)rr(0, 0xffffff) << 8 : zk == 1 ? (rnd() & 1 ? 0xffffff00u : 0) :
                    (base + ((uint32_t)rr(-4, 4) << 8)) & ~0xffu;
                a->dz = rnd() % 2 || zk == 1 ? 0 : (uint32_t)rr(-4096, 4096);
                const int wide = rnd() % 6 == 0;
                a->s0 = (int16_t)(wide ? rr(-32768, 32767) : rr(-600, 600));
                a->s1 = (int16_t)(wide ? rr(-32768, 32767) : rr(-600, 600));
                a->t0 = (int16_t)(wide && (rnd() & 1) ? rr(-32768, 32767) : rr(-600, 600));
                a->t1 = (int16_t)(wide && (rnd() & 1) ? rr(-32768, 32767) : rr(-600, 600));
                /* W the ARM rows take: equal off a multiple of 128, or a factor that needs no division */
                int w0 = rr(2, 32767);
                if ((w0 & 127) == 0) w0 |= 1 + (int)(rnd() % 127);
                int w1 = w0;
                const uint32_t wk = rnd() % 4;
                if (wk == 1) w1 = w0 + rr(-w0 / 40, w0 / 40);
                if (wk == 2) { w0 = rr(32000, 32767); w1 = w0 - rr(0, w0 / 33); }
                if (wk == 3) w1 = w0 = rr(1, 200) | 1;
                if (w1 < 1) w1 = 1;
                if (abs(w0 - w1) * 32 > w1) w1 = w0;
                if (w1 == w0 && !(w0 & 127)) w1 = w0 = w0 | 1;
                a->w0 = (uint16_t)w0; a->w1 = (uint16_t)w1;
                if (top + row >= 40 && top + row < 44 && a->width) {
                    rows++;
                    if (w0 != w1) persp++;
                    else if (a->dz) slope++;
                }
            }
            jobs[k] = (scan_job){
                .tex = texels, .lut = lut, .flags = flags, .rcp = recip,
                .mask = (uint32_t)(sizeS - 1) | (uint32_t)(sizeT - 1) << 10 | (uint32_t)lgS << 20,
                .top = (uint16_t)top, .bottom = (uint16_t)bottom
            };
            jobs[k].sp = spans[k];
            jobs[k].rgb = rgbs[k];
            jobs[k].mod = rnd() & 0xffffff;
            jobs[k].poly = p;
            expected[k] = jobs[k];
        }
        slowOn = 1;
        r3df_scan_band_arm(jobs, order, order + 6, &b);
        slowOn = 0;
        for (int k = 0; k < 6; k++)
            for (int y = 40; y < 44; y++)
                if (y >= expected[k].top && y <= expected[k].bottom)
                    r3df_scan_slow(expected + k, y, y + 1, &c);
        CHECK_MEM(got.depth, ref.depth, sizeof got.depth);
        CHECK_MEM(got.colour, ref.colour, sizeof got.colour);
        CHECK_MEM(got.id, ref.id, sizeof got.id);
        CHECK_MEM(jobs, expected, sizeof jobs);
    }
    printf("  r3df scan ARM classes: %ld translucent rows (%ld with a perspective factor, %ld with a Z slope), %ld through"
        " r3df_scan_slow\n", rows, persp, slope, slowRows);
    CHECK(slowRows == 0);
    CHECK(persp > 10000 && slope > 5000);
    rng = seed;
}

/* The two-pixel kernel handles both depth failures together, then
 * mixed pairs and full pairs separately. Force each branch for every
 * legal width, with both S directions, cutout texels and ties.
 * Run after scan_frames so the C reference has its reciprocal table. */
static void scan_tile_pairs(void) {
    typedef struct {
        uint32_t depth[4][256], colour[1024];
        uint8_t id[1024];
    } planes;
    static planes got, ref;
    const uint32_t z = 0x7f8400;
    const uint16_t order[] = {0};
    const scan_curve curve[4] = {{z, 0}, {z, 128}, {z, 256}, {z, 384}};
    const uint8_t tex[8] = {1, 0, 0, 2, 3, 0, 4, 2};
    const uint32_t lut[5] = {0, 0xFC0021, 0xFC0A42, 0xFC24C0, 0xFCEA01};
    uint32_t recip[257];
    for (unsigned i = 1; i <= 256; i++) recip[i] = UINT32_MAX / i;
    scan_band a = { .colour = got.colour, .trans = got.id, .start = 12 };
    scan_band b = { .colour = ref.colour, .trans = ref.id, .start = 12 };
    for (int r = 0; r < 4; r++) {
        a.depth[r] = got.depth[r];
        b.depth[r] = ref.depth[r];
    }
    for (int width = 1; width <= 256; width++)
    for (int reverse = 0; reverse <= 1; reverse++) {
        int left = reverse ? 0 : 256 - width;
        scan_job job = {
            .tex = tex, .lut = lut, .mask = 7 | 3 << 20,
            .flags = SCAN_TILE | SCAN_FIXED_S | 37, .top = 12, .bottom = 15,
            .rcp = recip, .xl = left << 16, .xr = (left + width - 1) << 16,
            .curve = curve, .sl = reverse ? 2047 : -145, .sr = reverse ? -145 : 2047
        };
        job.el = job.sl; job.er = job.sr;
        scan_job expected = job;
        memset(&got, 0xa5, sizeof got);
        for (int r = 0; r < 4; r++)
            for (int x = 0; x < 256; x++)
                got.depth[r][x] = r & (1 << (x & 1)) ? z + 256 : z | 255;
        ref = got;
        r3df_scan_band_arm(&job, order, order + 1, &a);
        for (int y = 12; y < 16; y++) r3df_scan_slow(&expected, y, y+1, &b);
        CHECK_MEM(&got, &ref, sizeof got);
    }
}

/* A 256-texel ramp turns any error in the quotient into a different
 * colour. Exercise both signs, the largest input, and the shared mixed
 * tile shader with endpoint edges and translucent ID writes. */
static void scan_wide_rows(void) {
    typedef struct {
        uint32_t depth[4][256], colour[1024];
        uint8_t id[1024];
    } planes;
    static planes got, ref;
    static uint8_t tex[256];
    static uint32_t lut[256], recip[257];
    scan_band b = { .colour = got.colour, .trans = got.id, .start = 0 };
    scan_band c = { .colour = ref.colour, .trans = ref.id, .start = 0 };
    const uint16_t order[1] = {0};
    const scan_curve curve[4] = {{0x123400, 0}, {0x123400, 127}, {0x123400, 255}, {0x123400, 500}};
    scan_span sp[4];
    for (int i = 0; i < 4; i++) {
        b.depth[i] = got.depth[i];
        c.depth[i] = ref.depth[i];
    }
    for (unsigned i = 0; i < 256; i++) { recip[i+1] = UINT32_MAX / (i+1); tex[i] = (uint8_t)i; }
    slowRows = 0;
    for (int kind = 0; kind < 3; kind++) {
        for (unsigned i = 0; i < 256; i++) {
            unsigned alpha = !kind || (i & 3) == 0 ? 63 : (i & 3) == 1 ? 0 : (i & 3) == 2 ? 1 : 62;
            lut[i] = (alpha << 18) | i;
        }
        for (int width = 1; width <= 256; width++) {
            for (int r = 0; r < 4; r++) {
                sp[r] = (scan_span){ .width = width, .e0 = 1, .e1 = width-1, .s1 = 4096,
                    .w0 = r & 1 ? 1 : 32767, .w1 = r & 1 ? 32767 : r & 2 ? 12345 : 1 };
            }
            scan_job job = { .tex = tex, .lut = lut, .mask = 255 | 8 << 20, .top = 0, .bottom = 3,
                .flags = 35 | (kind ? SCAN_TRANS : 0), .rcp = recip };
            if (kind == 2) {
                job.flags |= SCAN_TILE;
                job.xr = (width-1) << 16;
                job.curve = curve;
                job.sr = 4096; job.el = -512; job.er = 1536;
            } else job.sp = sp;
            scan_job expected = job;
            memset(&got, 0xff, sizeof got);
            ref = got;
            slowOn = 1;
            r3df_scan_band_arm(&job, order, order+1, &b);
            slowOn = 0;
            for (int y = 0; y < 4; y++) r3df_scan_slow(&expected, y, y+1, &c);
            CHECK_MEM(&got, &ref, sizeof got);
        }
    }
    CHECK(slowRows == 0);
}

static void scan_finish_arm_test(void) {
    static uint32_t z[256], up[256], down[256], coGot[256], coRef[256], e6[8];
    const uint32_t seed = rng;
    for (int i = 0; i < 8; i++) e6[i] = 0x4FC0000u | ((uint32_t)(i * 0x13579u) & 0x3FFFFu);
    int marked = 0, cov1 = 0, cov2 = 0, cov3 = 0;
    for (int round = 0; round < 500; round++) {
        const uint32_t clear = ((uint32_t)rr(0, 0xFFFFFF) << 8) | SCAN_CLEAR | (uint32_t)rr(0, 63);
        const uint32_t base = (uint32_t)rr(0, 0xFFFFF0) << 8;
        for (int x = 0; x < 256; x++) {
            uint32_t dz = (base + ((uint32_t)rr(-4, 4) << 8)) & ~0xFFu;
            z[x] = dz | (uint32_t)rr(0, 63) | ((rnd() % 5 == 0) ? SCAN_EDGE : 0) | ((rnd() % 7 == 0) ? SCAN_CLEAR : 0);
            up[x] = ((base + ((uint32_t)rr(-4, 4) << 8)) & ~0xFFu) | (uint32_t)rr(0, 63);
            down[x] = ((base + ((uint32_t)rr(-4, 4) << 8)) & ~0xFFu) | (uint32_t)rr(0, 63);
            uint32_t a = (round % 3 == 0) ? 63u : (round % 3 == 1) ? (uint32_t)rr(1, 63) : (rnd() % 16 ? (uint32_t)rr(1, 63) : 0u);
            coGot[x] = coRef[x] = 0x4000000u | (a << 18) | (rnd() & 0x3FFFFu);
        }
        /* Also force edge cases at x=0 and x=255 and an empty candidate group. */
        z[0] |= SCAN_EDGE; z[255] |= SCAN_EDGE;
        if (round & 1) { for (int x = 16; x < 24; x++) z[x] &= ~SCAN_EDGE; }
        const uint32_t candidates = (round % 5 == 0) ? 0u : (rnd() | 0x80000005u);
        const uint32_t marks = (round & 2) ? 0u : SCAN_CLEAR;
        uint32_t c = candidates;
        while (c) {
            int j = 31 - __builtin_clz(c);
            c ^= 1u << j;
            for (int x = j * 8; x < j * 8 + 8; x++) {
                uint32_t a = z[x];
                if (!(a & SCAN_EDGE)) continue;
                uint32_t zl = x > 0 ? z[x - 1] : clear;
                uint32_t zr = x < 255 ? z[x + 1] : clear;
#define SO(v) (((a ^ (v)) & 63u) && (a | 255u) < (v))
                if (SO(zl) || SO(zr) || SO(up[x]) || SO(down[x])) {
                    coRef[x] = e6[(a & 63u) >> 3];
                    marked++;
                }
#undef SO
            }
        }
        uint8_t refCov = 3;
        if (marks & SCAN_CLEAR) {
            uint32_t opq = 0xFC0000u;
            int hasZero = 0;
            for (int x = 0; x < 256; x++) {
                uint32_t a = coRef[x] & 0xFC0000u;
                if (!a) { hasZero = 1; break; }
                opq &= a;
            }
            refCov = hasZero ? 1 : (opq == 0xFC0000u ? 3 : 2);
        }
        uint8_t gotCov = r3df_scan_finish_arm(z, up, down, coGot, marks, candidates, clear, e6);
        CHECK_EQ_U32(gotCov, refCov);
        CHECK_MEM(coGot, coRef, sizeof coGot);
        if (refCov == 1) cov1++; else if (refCov == 2) cov2++; else cov3++;
    }
    printf("  r3df scan finish ARM: 500 rows (%d edge px, cov 1/2/3 = %d/%d/%d), exact\n", marked, cov1, cov2, cov3);
    CHECK(marked > 1000 && cov1 > 50 && cov2 > 50 && cov3 > 100);
    rng = seed;
}
#endif

/* the first argument: the sum of the parts to run (all without it), so that they can run at once: 1 the scenes against
 * the reference, 2 the lines as gpu.cpp reads them, 4 the packed path, 8 the kernels, 16 / 32 the walkers, 64 the
 * small polygons. (Each part's random numbers go on from the parts before it.) */
static int parts_on(int part) { return check_argc < 2 || (atoi(check_argv[1]) & part); }

static void suite_scenes(void) {
    scenes_textures();
    scenes_shadows();
    scenes_edges();
    scenes_fog();
    scenes_misc();
    int soups = 120;
    const char *e = getenv("R3D_SOUPS");
    if (e) soups = atoi(e);
    scenes_soup(soups);
    uint8_t *t0[4], *p0[6];
    memcpy(t0, tex, sizeof t0); memcpy(p0, pal, sizeof p0);
    memcpy(tex, texNull, sizeof tex); memcpy(pal, palNull, sizeof pal);
    scenes_soup(20);
    memcpy(tex, t0, sizeof tex); memcpy(pal, p0, sizeof pal);
    printf("  r3df: %llu frames, %llu polygons: mae %.4f within2 %.3f%% coverage %.4f%% (worst frame mae %.4f, %s), %d over\n",
        (unsigned long long)framesRun, (unsigned long long)polysRun, px_both ? (double)sum_err / (3.0 * (double)px_both) : 0.0,
        px_union ? 100.0 * (double)px_w2 / (double)px_union : 100.0, 100.0 * (double)px_cov / (49152.0 * (double)framesRun),
        worst_mae, worst_name, frames_over);
    printf("  r3df: %d frames with every vertex on the screen (each within the colour limits); %d of the over frames have "
        "vertices off the screen\n", frames_onscreen, frames_offscreen_over);
    CHECK(frames_over == frames_offscreen_over);
    CHECK(px_both && (double)sum_err / (3.0 * (double)px_both) <= 0.5);
    CHECK(px_union && 100.0 * (double)px_w2 / (double)px_union >= 99.0);
    /* pixel-identical to the fast mode of master 7060cbb (r3d4's rule); a deliberate picture change updates it. The
     * ARM build's differs from the PC build's on master too (its asm kernels: some synthetic frames differ). nodetail
     * (2026-12-06): the half-line and 5/8-scaled frames that followed these went with the modes (master f5b7b8d:
     * PC 3E83F7A6, ARM B1F44755). Issue #97: fixing intra-slot OOB reads in all three renderers and tightening tex[4] /
     * pal[6] to exact slot sizes changes cross-slot textures/palettes in the seeded scenes from the old over-allocated
     * slot tails to the actual next slot (or 0 when unmapped): PC 43A83A4F, ARM FE513C5A. */
#if defined(__arm__)
    const uint32_t want = 0xFE513C5Au;
#else
    const uint32_t want = 0x43A83A4Fu;
#endif
    printf("  r3df: the fast frames' hash %08X (want %08X)\n", fast_hash, want);
    CHECK(fast_hash == want);
    /* 11 to 32 corners (issue #93) and slot boundaries (issue #97), with every walker as the frames above; the random numbers go on as without them */
    const uint32_t rngWas = rng;
    scenes_corners(60);
    scenes_many_corners();
    scenes_slots();
    rng = rngWas;
    printf("  r3df walk2: %llu frames drawn with the stepping walker on and off, %llu differ\n", (unsigned long long)w2_frames,
        (unsigned long long)w2_frames_bad);
    CHECK(w2_frames_bad == 0);
    printf("  r3df small: %llu frames drawn with the small-polygon path off and on, %llu differ\n",
        (unsigned long long)small_frames, (unsigned long long)small_frames_bad);
    CHECK(small_frames_bad == 0);
    CHECK(small_frames > 0);
    printf("  r3df fog rows: %llu frames with fog drawn with the pass on every line and on the fogged polygons' (%.1f of 24 rows, and with fog on one polygon or none %.1f; none in %llu), %llu differ\n",
        (unsigned long long)fog_frames, fog_frames ? (double)fog_rows / (double)fog_frames : 0,
        fog_frames ? (double)fog_fewRows / (double)fog_frames : 0, (unsigned long long)fog_none, (unsigned long long)fog_bad);
    CHECK(fog_bad == 0);
}

/* EXP-0118: the switches R3DF_CUT_CLEAR and R3DF_CUT_FOG off and on: two runs of the same frames, one after the other through
 * the ring without a reset, give the same words. Large W-buffered white polygons first, so that many spans lie on nothing
 * drawn yet, then translucent polygons, shadows and mask volumes, fog, edge marking in one frame of eight, clear planes at
 * other depths, sparse frames and not */
static void switch_tests(void) {
    enum { FR = 900 };
    static uint32_t h[2][FR];
    const uint32_t seed = rng;
    uint64_t bad = 0, far = 0, wide = 0;
    /* 4x4 textures of more than 256 colours (16-bit indices) at 0x4000 and, without a transparent texel, 0x8000: their
     * palette words are in slot 1 */
    static uint8_t keep0[0x8000], keep1[0x4000];
    memcpy(keep0, tex[0] + 0x4000, sizeof keep0); memcpy(keep1, tex[1] + 0x2000, sizeof keep1);
    for (int i = 0; i < 0x8000; i++) tex[0][0x4000 + i] = (uint8_t)rnd();
    for (int i = 0; i < 0x4000; i += 2) { const uint32_t w = (rnd() & 0x7FF) | (i < 0x2000 ? rnd() & 0xC000 : 0x8000);
        tex[1][0x2000 + i] = (uint8_t)w; tex[1][0x2001 + i] = (uint8_t)(w >> 8); }
    for (int on = 0; on < 2; on++) {
        rng = seed;
        if (on) r3df_cuts |= (R3DF_CUT_WPASS | R3DF_CUT_CLEAR | R3DF_CUT_FOG | R3DF_CUT_ROWS);
        else r3df_cuts &= ~(R3DF_CUT_WPASS | R3DF_CUT_CLEAR | R3DF_CUT_FOG | R3DF_CUT_ROWS);
        r3d_test_reset(env);
        for (int n = 0; n < FR; n++) {
            regs_default();
            const int run = n / 7;
            R.clear = 0x3F000000u * (run & 1) | (uint32_t)(run % 3 ? 31 : rr(0, 1) * 9) << 16 | (run % 11 == 5 ? 0x8000 : 0) | 0x1234;
            R.clearD = run % 6 == 4 ? rnd() & 0x7FFF : 0x7FFF;
            R.d3 = (uint16_t)(0x0009 | (n % 8 == 3 ? 0x20 : 0) | (run % 3 == 1 ? 0x80 | (rr(0, 15) << 8) : 0));
            R.fogC = rnd() & 0x001F7FFF; R.fogO = rnd() & 0x7FFF;
            const int np = rr(1, 40), top = rr(-20, 180), few = rnd() & 1;
            for (int k = 0; k < np; k++) convex(rr(-20, 275), few ? top + rr(0, 40) : rr(-20, 211), rr(2, 60), rr(3, 8));
            for (int k = 0; k < npoly; k++) {
                if (rnd() & 1) rand_attrs(&polys[k]);
                polys[k].alpha = rnd() % 4 == 0 ? (uint8_t)rr(1, 62) : 63;
                if (rnd() % 4 == 0) polys[k].id = 5;
                polys[k].fog = rnd() % 6 == 0;
                polys[k].wBuffer = n % 5 != 0;
                if (k < np / 2) { polys[k].alpha = 63; polys[k].mode = 0; }
                if (k < np / 2 && rnd() % 3 == 0) { polys[k].textureFmt = 5; polys[k].sizeS = 128; polys[k].sizeT = 128 >> (rnd() & 1);
                    polys[k].textureAddr = rnd() & 1 ? 0x4000 : 0x8000; polys[k].paletteAddr = 0; polys[k].repeatS = polys[k].repeatT = 1;
                    polys[k].flipS = polys[k].flipT = rnd() % 3 == 0; polys[k].depthTestEqual = 0; wide += on;
                    for (int i = 0; i < polys[k].size; i++) verts[polys[k].vertices + i].color = 0x3FFFF; /* (white: no colour table) */ }
            }
            r3df_sparse = n % 9 != 4;
            r3d_test_scene(env, polys, npoly, verts, tex, pal);
            r3d_test_regs(env, R.d3, R.edge, R.clear, R.clearD, R.fogC, R.fogO, R.fogT, R.toon);
            const uint32_t *a, *b;
            r3d_test_draw(env, &a, &b);
            uint32_t v = 2166136261u;
            for (int i = 0; i < 256 * 192; i++) v = (v ^ b[i]) * 16777619u;
            h[on][n] = v;
            if (on) {
                far += (r3df_cuts & R3DF_CUT_FAR) != 0;
                if (h[0][n] != v && bad++ < 4) printf("  r3df switches: frame %d differs\n", n);
            }
            npoly = nvert = 0;
        }
    }
    memcpy(tex[0] + 0x4000, keep0, sizeof keep0); memcpy(tex[1] + 0x2000, keep1, sizeof keep1);
    r3df_sparse = 1;
    r3d_test_reset(env);
    printf("  r3df switches: %d frames twice, %llu over a clear plane behind everything, %llu polygons with textures of 16-bit indices, %llu differ\n",
        FR, (unsigned long long)far, (unsigned long long)wide, (unsigned long long)bad);
    CHECK(bad == 0);
    CHECK(far > FR / 2);
}

/* EXP-0118: edge marking over the units of eight pixels that hold a marked word (r3dx_rows.c edge_poly, r3df_w3_arm.S) and
 * over whole lines (R3DF_CUT_ROWS off): the same words. Polygons at both ends of the lines, many with vertices off the
 * screen; half of them of the kinds the C walkers draw (depth equal, crossed sides, shadows, Z-buffered) */
static void edge_frames(void) {
    enum { FR = 500 };
    static uint32_t h[2][FR];
    const uint32_t seed = rng; const int was = r3df_cuts;
    long bad = 0, left = 0, marked = 0;
    static uint32_t plain[256 * 192];
    for (int on = 0; on < 2; on++) {
        rng = seed;
        r3df_cuts = on ? was | R3DF_CUT_ROWS : was & ~R3DF_CUT_ROWS;
        r3d_test_reset(env);
        for (int n = 0; n < FR; n++) {
            regs_default();
            R.clear = 0x3F1F0000u | 0x1234; R.clearD = 0x7FFF;
            R.d3 = n % 4 == 3 ? 0x0029 : n % 4 == 2 ? 0x00A9 : 0x0021; /* (units: without blending, or with fog; else the whole line for the coverage) */
            R.fogC = 0x001F0000 | (rnd() & 0x7FFF); R.fogO = rnd() & 0x7FFF;
            for (int i = 0; i < 8; i++) R.edge[i] = (uint16_t)(rnd() & 0x7FFF);
            const int np = rr(1, 10), y = rr(10, 170);
            for (int k = 0; k < np; k++) convex(rnd() & 1 ? rr(-30, 50) : rnd() & 1 ? rr(210, 285) : rr(0, 255), y + rr(-15, 15), rr(3, 70), rr(3, 6));
            if (n & 1) for (int k = rr(1, 3); k--;) { /* upright ones: a side at the first or last pixels, long level edges off the screen */
                const int right = rnd() & 1, x = rnd() & 1 ? rr(1, 3) : rr(8, 120), z = rr(0x1000, 0xFFFFFF), w = rr(0x1000, 0xFFFF), yq = y + rr(-15, 15);
                const int zz[4] = { z, z, z, z }, ww[4] = { w, w, w, w }, st[4] = { 0, 0, 0, 0 };
                quad(right ? 256 - x : rnd() & 3 ? 0 : -rr(1, 40), yq, right ? 256 + (rnd() & 3 ? 0 : rr(1, 40)) : x, yq + rr(3, 20), zz, ww, st, st, 0);
            }
            for (int k = 0; k < npoly; k++) {
                r3d_poly *q = &polys[k];
                q->alpha = rnd() % 5 == 0 ? (uint8_t)rr(1, 62) : 63; q->id = (uint8_t)(rnd() & 1 ? 63 : rnd() & 63); /* (63: the clear plane's) */ q->mode = rnd() % 10 == 0 ? 3 : 0;
                q->wBuffer = rnd() % 8 != 0; q->depthTestEqual = rnd() % 3 == 0; q->crossed = q->size == 4 && rnd() % 3 == 0;
                int neg = 0; for (int i = 0; i < q->size; i++) neg |= verts[q->vertices + i].x < 0;
                left += on && neg && (q->depthTestEqual || q->crossed);
            }
            if (n % 5 == 0) { /* a strip of the clear plane's ID at the first or last pixel, before a farther polygon: only the pixel beside it differs */
                const int right = rnd() & 1, wd = rr(1, 2), st[4] = { 0, 0, 0, 0 };
                for (int k = 0; k < 2; k++) {
                    const int w = k ? 0x1000 : 0x8000, ww[4] = { w, w, w, w }, zz[4] = { w << 8, w << 8, w << 8, w << 8 }, x = k ? wd : 40;
                    r3d_poly *q = quad(right ? 256 - x : 0, y - 8, right ? 256 : x, y + 8, zz, ww, st, st, 0);
                    q->alpha = 63; q->mode = 0; q->id = k ? 63 : 9; q->wBuffer = 1; q->textureFmt = 0;
                }
            }
            r3d_test_scene(env, polys, npoly, verts, tex, pal);
            const uint32_t *a, *b;
            if (on && n % 7 == 0) {
                r3d_test_regs(env, R.d3 & ~0x20, R.edge, R.clear, R.clearD, R.fogC, R.fogO, R.fogT, R.toon);
                r3d_test_draw(env, &a, &b); memcpy(plain, b, sizeof plain); r3d_test_reset(env);
            }
            r3d_test_regs(env, R.d3, R.edge, R.clear, R.clearD, R.fogC, R.fogO, R.fogT, R.toon);
            r3d_test_draw(env, &a, &b);
            if (on && n % 7 == 0) for (int i = 0; i < 256 * 192; i++) marked += plain[i] != b[i];
            uint32_t v = 2166136261u;
            for (int i = 0; i < 256 * 192; i++) v = (v ^ b[i]) * 16777619u;
            h[on][n] = v;
            if (on && h[0][n] != v && bad++ < 4) printf("  r3df edges: frame %d differs\n", n);
            npoly = nvert = 0;
        }
    }
    r3df_cuts = was;
    r3d_test_reset(env);
    printf("  r3df edges: %d frames by units and by lines, %ld polygons of the C walkers with a vertex off the left, %ld pixels marked in every seventh frame; %ld differ\n",
        FR, left, marked, bad);
    CHECK(bad == 0 && left > 100 && marked > 5000);
}

static void suite_lines(void) {
    switch_tests();
    edge_frames();
    scenes_sparse(1200, 0);
    printf("  r3df sparse: %llu frames (%llu with a re-render), %llu lines read as gpu.cpp reads them: %llu uniform, %llu differ from the"
        " full path, %llu with a wrong uniform flag\n", (unsigned long long)sp_frames, (unsigned long long)sp_rerender,
        (unsigned long long)sp_lines, (unsigned long long)sp_uni, (unsigned long long)sp_diff, (unsigned long long)sp_flag);
    CHECK(sp_diff == 0);
    CHECK(sp_flag == 0);
    CHECK(sp_uni > 0);
    printf("  r3df sparse, read late (v2d3: at VCOUNT 192): %llu lines, %llu differ from their moment's read (%llu uniform"
        " then materialised, the same words)\n", (unsigned long long)sp_lateLines, (unsigned long long)sp_late,
        (unsigned long long)sp_lateFlag);
    CHECK(sp_late == 0);
    CHECK(sp_lateLines > 0);
    scenes_sparse(600, 1);
    printf("  r3df direct: %llu frames drawn through the ring and straight into the output (%llu of them direct), %llu lines"
        " read as gpu.cpp reads them: %llu differ, %llu with another uniform flag, %llu with another coverage\n",
        (unsigned long long)dr_frames, (unsigned long long)dr_direct, (unsigned long long)dr_lines, (unsigned long long)dr_diff,
        (unsigned long long)dr_flag, (unsigned long long)dr_cov);
    CHECK(dr_diff == 0);
    CHECK(dr_flag == 0);
    CHECK(dr_cov == 0);
    CHECK(dr_direct > 300);
    dr_frames = dr_direct = dr_lines = dr_diff = dr_flag = dr_cov = 0;
    scenes_solid(800);
    printf("  r3df solid: %llu frames (%llu direct), %llu lines: %llu differ, %llu with another uniform flag, %llu with another"
        " coverage; %llu lines opaque over a clear plane that is not, %llu of their %llu groups of pixels proved by the walkers, %llu wrongly\n",
        (unsigned long long)dr_frames, (unsigned long long)dr_direct, (unsigned long long)dr_lines, (unsigned long long)dr_diff,
        (unsigned long long)dr_flag, (unsigned long long)dr_cov, (unsigned long long)dr_whole, (unsigned long long)dr_proved,
        (unsigned long long)dr_whole * 32, (unsigned long long)dr_false);
    CHECK(dr_diff == 0);
    CHECK(dr_flag == 0);
    CHECK(dr_cov == 0);
    CHECK(dr_direct > 400);
#if defined(__arm__)
    CHECK(dr_proved > dr_whole * 16);
    CHECK(dr_false == 0);
#endif
}

static void suite_packed(void) {
#if defined(__arm__)
    shared_edge_frames();
#endif
    scan_frames();
    scan_lazy_clear();
    scan_palette_frames();
    scan_palette_fast_paths();
    scan_palette_rows();
    scan_convex_frames();
    scan_rows_block();
    scan_edge_values();
    scan_stream_frames();
#if defined(__arm__)
    scan_stream_planes();
    scan_uniform_rows();
    scan_uniform_blend();
    scan_general_rows();
    scan_arm_classes();
    scan_tile_pairs();
    scan_wide_rows();
    scan_finish_arm_test();
#endif
    texture_remap_frames();
}

void suite_run(void) {
    for (int i = 0; i < 4; i++) { tex[i] = calloc(TEX_SLOT, 1); texNull[i] = (i == 1) ? NULL : tex[i]; }
    for (int i = 0; i < 6; i++) { pal[i] = calloc(PAL_SLOT, 1); palNull[i] = (i == 2) ? NULL : pal[i]; }
    fill_vram();
    r3d_init();
    env = r3d_test_open_modes(R3D_MODE_ORACLE, R3D_MODE_FAST);
    envS = r3d_test_open_modes(R3D_MODE_FAST, R3D_MODE_FAST);
    envD = r3d_test_open_modes(R3D_MODE_FAST, R3D_MODE_FAST);
    if (parts_on(1)) suite_scenes();
    if (parts_on(2)) suite_lines();
    r3df_invalidate(); /* (the texture table is empty before the first frame, whichever part draws it) */
    if (parts_on(4)) suite_packed();
    r3d_test_close(envS);
    r3d_test_close(envD);
    r3d_test_close(env);
    r3df_cuts &= ~R3DF_CUT_SOLID; /* (the last frame's: the walkers' own tests compare the line ranges alone) */
    if (parts_on(8)) {
        kernels();
        trim_tests();
        vcol_tests();
        spl_tests();
        lin_tests();
        spz_tests();
        opaque_tests();
        unflip_tests();
        texgen_tests();
        index_tests();
        setup_tests(); modlut_tests();
        bands_tests();
        wide_tests();
#if defined(__arm__)
        texel_tests();
        gour_tests();
        fog_tests();
        kspan_tests();
        pal_q_tests();
        sides_tests();
#endif
        spw_tests();
    }
    if (parts_on(16)) {
        walk_tests();
        walk2_tests();
    }
    if (parts_on(32)) walk3_tests();
    if (parts_on(64)) {
        small_tests();
#if defined(__arm__)
        small_arm_tests();
        cov_tests();
        w3_set_tests();
#endif
        w2class_tests();
    }
}

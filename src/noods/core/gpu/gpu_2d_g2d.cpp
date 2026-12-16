/* The hook from NooDS's Gpu2D into g2d (src/video/g2d.h): Gpu2D::drawScanline copies the engine registers into
 * the g2d_engine and lets g2d draw the line; NooDS's own renderer (Gpu2D::drawScanlineNoods, gpu_2d.cpp) is the
 * fallback for lines g2d declines (overlapping VRAM banks) and the oracle of the check build.
 *
 * Builds: default = g2d; -DG2D_OFF (make V2D=noods) = NooDS only; -DG2D_CHECK (make V2D=check) = both renderers
 * on every line, NooDS's result kept, every differing pixel counted and the first ones printed to stderr with
 * the engine state (TESTING.md "g2d check build"). */
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "../core.h"

static int g2dVramCount(void *ctx, uint32_t addr)
{
    return static_cast<Core *>(ctx)->memory.vramMapCount(addr);
}

static const uint32_t *g2dGet3d(void *ctx, int line)
{
    return static_cast<Core *>(ctx)->gpu3DRenderer.getLine(line);
}

static void g2dVramDisplay(void *ctx, int line, uint32_t *fbrow)
{
    // Gpu2D::drawScanlineNoods display mode 2 (gpu_2d.cpp:387-391); the engine's DISPCNT is read by the caller
    Core *core = static_cast<Core *>(ctx);
    uint32_t dispCnt = core->gpu2D[0].readDispCnt(); // only engine A has display mode 2 (B's DISPCNT mask)
    for (uint32_t addr = 0x6800000 + ((dispCnt >> 1) & 0x60000) + line * 256 * 2, i = 0; i < 256; i++) {
        uint32_t color = core->memory.read<uint16_t>(0, addr + i * 2);
        uint8_t r = ((color << 1) & 0x3E), g = ((color >> 4) & 0x3E), b = ((color >> 9) & 0x3E);
        fbrow[i] = (color & 0xFFFC0000) | (b << 12) | (g << 6) | r;
    }
}

void Gpu2D::g2dSync()
{
    // The registers NooDS's renderer reads (gpu_2d.h), copied every line; cheap next to a line of pixels
    g2d_engine *e = &g2d;
    e->dispcnt = dispCnt;
    // (element by element: as loops GCC made three memcpy calls of these 8-byte arrays, v2d2)
    e->bgcnt[0] = bgCnt[0]; e->bgcnt[1] = bgCnt[1]; e->bgcnt[2] = bgCnt[2]; e->bgcnt[3] = bgCnt[3];
    e->hofs[0] = bgHOfs[0]; e->hofs[1] = bgHOfs[1]; e->hofs[2] = bgHOfs[2]; e->hofs[3] = bgHOfs[3];
    e->vofs[0] = bgVOfs[0]; e->vofs[1] = bgVOfs[1]; e->vofs[2] = bgVOfs[2]; e->vofs[3] = bgVOfs[3];
    for (int i = 0; i < 2; i++) {
        e->pa[i] = bgPA[i]; e->pb[i] = bgPB[i]; e->pc[i] = bgPC[i]; e->pd[i] = bgPD[i];
        e->ix[i] = internalX[i]; e->iy[i] = internalY[i];
        e->winx1[i] = winX1[i]; e->winx2[i] = winX2[i];
        e->winhflip[i] = winHFlip[i]; e->winvflag[i] = winVFlag[i];
    }
    e->winin = winIn; e->winout = winOut;
    e->bldcnt = bldCnt; e->bldalpha = bldAlpha; e->bldy = bldY;
    e->mosaic = mosaic; e->mbright = masterBright;
    e->palgen = core->memory.palGen[engine];
    e->oamgen = core->memory.oamGen[engine];
    // The extended palette pointers change only in Memory::updateVram, which bumps mapGen / vram2dMapGen
    const uint32_t mgen = nds_g2d_fast ? core->gpuTurn.vram2dMapGen[engine] : core->memory.mapGen;
    if (e->mapgen != mgen || !e->ctx) {
        for (int i = 0; i < 5; i++) e->extpal[i] = extPalettes[i];
        e->mapgen = mgen;
    }
    if (!e->ctx) { // the pointers into the Core never change
        e->engine = engine;
        e->pal = palette;
        e->palsh = core->memory.palShadow + engine * 0x200;
        e->oam = oam;
        e->map9 = core->memory.readMap9A;
        e->vram_count = g2dVramCount;
        e->get3d = g2dGet3d;
        e->d3uni = core->gpu3DRenderer.uniformLines(); // r3d4: the fast 3D mode's uniform lines
        e->d3cov = core->gpu3DRenderer.covLines();     // cached per-line 3D coverage (skips g2d_3d_full_arm scan)
        e->vram_display = g2dVramDisplay;
        e->ctx = core;
    }
}

// dec05 twod (tests/suites/v2d "a 3D line again"): the line with the registers as they are, drawn into a scratch row as
// flushDue draws a late line of a shown screen (the 3D line may be the row: g2d_draw_line's 3); the engine's state is
// put back afterwards. Mode 0: g2d_draw_line's answer. Mode 1: g2d_d3_again against it: 0 = g2d_d3_again declined,
// 1 = both 3 with the same row and the same affine reference points after, 1000 = they differ. -1: not such a line.
int Gpu2D::g2dD3Check(int line, int mode) {
    // (review-dec05-C F2: only the tests call this; its scratch copies, 2 x 89 KB, come from the heap at the first call
    // instead of lying in every program's BSS, the calculator's too)
    static uint32_t *row;
    static g2d_engine *scratch;
    if (!scratch) {
        row = static_cast<uint32_t *>(malloc(256 * sizeof(uint32_t)));
        scratch = static_cast<g2d_engine *>(malloc(2 * sizeof(g2d_engine)));
        if (!row || !scratch) { free(row); free(scratch); row = nullptr; scratch = nullptr; return -1; }
    }
    g2d_engine &save = scratch[0], &drawn = scratch[1];
    if (fbFlag24[line] || ((dispCnt >> 16) & 3) != 1) return -1;
    g2dSync();
    g2d.fbflag24 = 0;
    save = g2d;
    g2d.allow_direct3d = 1;
    int r = g2d_draw_line(&g2d, line, row, nullptr);
    drawn = g2d;
    g2d = save;
    if (mode == 0) return r;
    g2d.allow_direct3d = 1;
    int a = g2d_d3_again(&g2d, line);
    int res = a != 3 ? 0
        : (r == 3 && g2d.direct_row == drawn.direct_row && g2d.ix[0] == drawn.ix[0] && g2d.ix[1] == drawn.ix[1] &&
           g2d.iy[0] == drawn.iy[0] && g2d.iy[1] == drawn.iy[1]) ? 1
        : 1000 + (r != 3) + 2 * (g2d.direct_row != drawn.direct_row) + 4 * (g2d.ix[0] != drawn.ix[0] || g2d.ix[1] != drawn.ix[1] ||
                                                                        g2d.iy[0] != drawn.iy[0] || g2d.iy[1] != drawn.iy[1]);
    g2d = save;
    return res;
}

int Gpu2D::g2dCheckLine(int line, int verbose, uint64_t frame) {
    // Both renderers on one line: g2d on copies of the row first, then NooDS's for real (its result is kept, so
    // the emulation is the same as without g2d). Returns -1 if g2d declined the line, else the number of
    // differing pixels (framebuffer row or raw line) + 1000 if the affine reference points differ.
    static uint32_t fbIn[256], fbMine[256], rawMine[256];
    memcpy(fbIn, &framebuffer[line * 256], sizeof(fbIn));
    memcpy(fbMine, fbIn, sizeof(fbMine));
    g2dSync();
    g2d.fbflag24 = fbFlag24[line];
    int saveX[2] = { internalX[0], internalX[1] }, saveY[2] = { internalY[0], internalY[1] };
    // Only engine A's raw line is read (display capture, gpu.cpp:251): g2d skips B's
    int ok = g2d_draw_line(&g2d, line, fbMine, engine ? nullptr : rawMine);
    drawScanlineNoods(line);
    noteDrawn(line);   // what the row holds now (as drawScanline does)
    rawLine = nullptr;
    if (!ok) return -1;
    if (ok == 2) memcpy(rawMine, fbMine, sizeof(rawMine));   // the raw line is the row (g2d.h)
    int bad = 0, firstX = -1;
    for (int x = 0; x < 256; x++)
        if (fbMine[x] != framebuffer[line * 256 + x] || (!engine && rawMine[x] != layers[0][x])) {
            if (firstX < 0) firstX = x;
            bad++;
        }
    bool refBad = g2d.ix[0] != internalX[0] || g2d.ix[1] != internalX[1] || g2d.iy[0] != internalY[0] ||
        g2d.iy[1] != internalY[1];
    if ((!bad && !refBad) || !verbose) return bad + (refBad ? 1000 : 0);

    // Re-run the line through the layered compose on the saved inputs to name the layer g2d put on top
    uint32_t keepFb[256], keepRaw[256];
    memcpy(keepFb, fbMine, sizeof(keepFb));
    memcpy(keepRaw, rawMine, sizeof(keepRaw));
    memcpy(fbMine, fbIn, sizeof(fbMine));
    g2dSync();
    g2d.fbflag24 = 1;   // the row read back as it was before the line
    for (int i = 0; i < 2; i++) { g2d.ix[i] = saveX[i]; g2d.iy[i] = saveY[i]; }
    g2d_force_layered = 1;
    g2d_draw_line(&g2d, line, fbMine, rawMine);
    g2d_force_layered = 0;
    int x = firstX < 0 ? 0 : firstX;
    fprintf(stderr, "g2d diff: frame %llu line %d engine %c: %d px, first x %d: fb g2d %08X noods %08X raw g2d %08X noods %08X"
        " top g2d %d (layered %08X) noods %d%s\n", (unsigned long long) frame, line, engine ? 'B' : 'A', bad, x,
        keepFb[x], framebuffer[line * 256 + x], keepRaw[x], layers[0][x], g2d_debug_top_id(x), rawMine[x],
        blendBits[0][x], refBad ? " (affine reference points differ)" : "");
    fprintf(stderr, "  DISPCNT %08X BGCNT %04X %04X %04X %04X HOFS %X %X %X %X VOFS %X %X %X %X PA %d %d PB %d %d"
        " PC %d %d PD %d %d X %d %d Y %d %d (before %d %d %d %d)\n", dispCnt, bgCnt[0], bgCnt[1], bgCnt[2], bgCnt[3],
        bgHOfs[0], bgHOfs[1], bgHOfs[2], bgHOfs[3], bgVOfs[0], bgVOfs[1], bgVOfs[2], bgVOfs[3], bgPA[0], bgPA[1],
        bgPB[0], bgPB[1], bgPC[0], bgPC[1], bgPD[0], bgPD[1], internalX[0], internalX[1], internalY[0], internalY[1],
        saveX[0], saveX[1], saveY[0], saveY[1]);
    fprintf(stderr, "  BLDCNT %04X BLDALPHA %04X BLDY %d WIN0 %d-%d%s v%d WIN1 %d-%d%s v%d WININ %04X WINOUT %04X"
        " MOSAIC %04X MASTER %04X\n", bldCnt, bldAlpha, bldY, winX1[0], winX2[0], winHFlip[0] ? "f" : "", winVFlag[0],
        winX1[1], winX2[1], winHFlip[1] ? "f" : "", winVFlag[1], winIn, winOut, mosaic, masterBright);
    return bad + (refBad ? 1000 : 0);
}

// (The skip path is Gpu2D::skipScanline in gpu_2d.cpp, from the M2 hidden-screen/frameskip work: it advances the affine
// reference points and keeps the framebuffer's object-window bit as a drawn line would; g2dSync copies them into g2d
// before the next drawn line. g2d_skip_line stays as g2d's own statement of the same rule, checked by the v2d suite.)
#if defined(G2D_CHECK)
static struct G2dCheckStats {
    uint64_t lines = 0, diffLines = 0, diffPixels = 0, fallback = 0, frames = 0, printed = 0;
    ~G2dCheckStats() {
        fprintf(stderr, "g2d check: frames %llu lines %llu differing_lines %llu differing_pixels %llu fallback_lines %llu\n",
            (unsigned long long) frames, (unsigned long long) lines, (unsigned long long) diffLines,
            (unsigned long long) diffPixels, (unsigned long long) fallback);
#if !defined(__arm__)
        if (g2d_stats_on) g2d_stats_print();
#endif
    }
} g2dStats;
#endif

void Gpu2D::drawScanline(int line) {
    invalidateFrameSnap();
#if defined(G2D_OFF)
    drawScanlineNoods(line);
#elif !defined(G2D_CHECK)
    g2dSync();
    g2d.fbflag24 = fbFlag24[line];
    // (a line drawn at its moment: a display capture line, or the 2D thread's; late lines are flushDue's)
    // Only engine A's raw line is read (display capture, gpu.cpp:251): g2d skips B's, and leaves A's in the
    // framebuffer row when the two are the same words (return 2)
    uint32_t *row = &framebuffer[line * 256];
    int r = g2d_draw_line(&g2d, line, row, engine ? nullptr : layers[0]);
    if (r) {
        internalX[0] = g2d.ix[0]; internalX[1] = g2d.ix[1];
        internalY[0] = g2d.iy[0]; internalY[1] = g2d.iy[1];
        rawLine = (r == 2) ? row : nullptr;
        fbFlag24[line] = g2d.fbflag24;   // = noteDrawn (gpu.cpp calls it too; the 2D thread does not)
    }
    else {
        drawScanlineNoods(line);
        rawLine = nullptr;
        noteDrawn(line);
    }
    core->gpu.stripLine(engine, line, row);   // draw5: the line as RGB565 when its screen leaves the core so
#else
    if (line == 0 && engine == 0) {
        g2dStats.frames++;
        static long traceFrame = getenv("G2D_TRACE") ? atol(getenv("G2D_TRACE")) : -1;
        g2d_trace = (long) g2dStats.frames == traceFrame;
#if !defined(__arm__)
        static int statsOn = getenv("G2D_STATS") ? 1 : 0;   // (host builds: the path table, g2d.c)
        g2d_stats_on = statsOn;
#endif
    }
    int r = g2dCheckLine(line, g2dStats.printed < 40, g2dStats.frames);
    if (r < 0) { g2dStats.fallback++; return; }
    g2dStats.lines++;
    if (r) {
        g2dStats.diffLines++;
        g2dStats.diffPixels += r % 1000;
        g2dStats.printed++;
    }
#endif
}

// ---- v2d3: lines drawn late (DEVNOTES "2D lines drawn late") ------------------------------------------------------
// A drawn line's moment (Gpu::scanline256Full) calls lineDue: the line is noted due and drawn by flushDue, in line
// order, before anything it reads changes. What a line reads and how each is covered:
//  - the engine's registers: every Gpu2D::write* flushes first (gpu_2d.cpp G2D_DUE_FLUSH), as do reloadRegisters,
//    saveState and loadState; POWCNT1 and DISPCAPCNT writes (gpu.cpp);
//  - palette, VRAM and OAM bytes: Memory::write flushes first on 0x5000000-0x7FFFFFF (memory.h), and while lines are
//    due the ARM9's VRAM TLB entries are write-slow (interp_glue.cpp tlb_compute, blk_vram_guard), so the slice
//    interpreter's and the JIT's stores take that path too; DMA, the HLE BIOS and capture write through Memory::write;
//  - the maps (VRAM banks, TCM): updateMap9, updateVram, updateVramMaps flush first (memory.cpp); a state load too;
//  - the window Y flags (updateWindows every line, no write): latched per line in dueWin;
//  - the affine internal registers: advanced by the drawing itself, in line order; skipScanline (which advances
//    them for a line not drawn) flushes first; BGX/BGY writes are register writes;
//  - the framebuffer row's stale BIT(24) (fbFlag24) and the row: only the line itself writes its row;
//  - the 3D line: drawn 48 lines ahead (VCOUNT L-48) and redrawn only from VCOUNT + 47 on, the next frame's from
//    VCOUNT 215: every due line is drawn by VCOUNT 192 (the frame's end flush, gpu.cpp);
//  - display capture reads the line's raw output at its moment: capture lines are drawn at once (now = true).
uint32_t g2dFlushCount[G2D_FL_N], g2dFlushLines;

#if defined(G2D_DEFER_CHECK)
// The proof build (make V2D=defer): every due line is also drawn at its moment, by g2d into copies, and the late draw
// is compared with it: the row, engine A's raw line, the handed-back fbFlag24 and the affine internal registers
static uint32_t momRow[2][192][256], momRaw[192][256];
static int32_t momReg[2][192][4];
static uint8_t momFlag[2][192], momOk[2][192];
static struct G2dDeferStats {
    uint64_t lines = 0, diffLines = 0, diffPixels = 0, stateDiffs = 0, printed = 0;
    ~G2dDeferStats() {
        fprintf(stderr, "g2d defer check: lines %llu differing_lines %llu differing_pixels %llu state_diffs %llu\n",
            (unsigned long long) lines, (unsigned long long) diffLines, (unsigned long long) diffPixels,
            (unsigned long long) stateDiffs);
        static const char *const names[G2D_FL_N] = { "other", "register", "palette", "vram", "oam", "map", "frame_end",
                                                     "skip_line", "capture", "powcnt_capcnt", "state", "gap" };
        fprintf(stderr, "g2d flushes:");
        for (int i = 0; i < G2D_FL_N; i++) fprintf(stderr, " %s %u", names[i], g2dFlushCount[i]);
        fprintf(stderr, " lines %u\n", g2dFlushLines);
    }
} g2dDeferStats;

void Gpu2D::deferCheckMoment(int line) {
    // what drawScanline would do now, into copies; nothing of the emulated state changes
    g2dSync();
    for (int k = 0; k < dueN; k++) g2d_skip_line(&g2d);   // the advance of the due lines before this one
    g2d.fbflag24 = fbFlag24[line];
    memcpy(momRow[engine][line], &framebuffer[line * 256], sizeof(momRow[0][0]));
    int r = g2d_draw_line(&g2d, line, momRow[engine][line], engine ? nullptr : momRaw[line]);
    momOk[engine][line] = r != 0;
    if (r == 2) memcpy(momRaw[line], momRow[engine][line], sizeof(momRaw[0]));
    momFlag[engine][line] = g2d.fbflag24;
    momReg[engine][line][0] = g2d.ix[0]; momReg[engine][line][1] = g2d.ix[1];
    momReg[engine][line][2] = g2d.iy[0]; momReg[engine][line][3] = g2d.iy[1];
}

void Gpu2D::deferCheckLate(int line, const uint32_t *row) {
    if (!momOk[engine][line]) return;   // NooDS drew it (overlapping banks): both times
    g2dDeferStats.lines++;
    // row: where the late line was drawn (the framebuffer row, or draw5's scratch row: then no raw line is written,
    // and the line's whole row is its output: display mode 1)
    const bool scratch = row != &framebuffer[line * 256];
    const uint32_t *raw = getRawLine();
    int bad = 0;
    for (int x = 0; x < 256; x++)
        if (row[x] != momRow[engine][line][x] || (!engine && !scratch && raw[x] != momRaw[line][x])) bad++;
    // (the batch keeps the affine registers in g2d until its end)
    int st = fbFlag24[line] != momFlag[engine][line] || g2d.ix[0] != momReg[engine][line][0] ||
        g2d.ix[1] != momReg[engine][line][1] || g2d.iy[0] != momReg[engine][line][2] || g2d.iy[1] != momReg[engine][line][3];
    if (bad) { g2dDeferStats.diffLines++; g2dDeferStats.diffPixels += bad; }
    if (st) g2dDeferStats.stateDiffs++;
    if ((bad || st) && g2dDeferStats.printed++ < 20)
        fprintf(stderr, "g2d defer diff: engine %c line %d: %d px, state %d (DISPCNT %08X)\n", engine ? 'B' : 'A', line, bad, st, dispCnt);
}
#endif

void Gpu2D::lineDue(int line, bool now) {
    if (now || (dueN && line != dueFrom + dueN)) {
        if (core->memory.g2dDue) g2dFlushAll(core, now ? G2D_FL_CAPTURE : G2D_FL_GAP);
        if (now) {
            drawScanline(line);
            noteDrawn(line);
            return;
        }
    }
#if defined(G2D_DEFER_CHECK)
    deferCheckMoment(line);
#endif
    if (!dueN) dueFrom = (uint16_t) line;
    dueWin[line] = (uint8_t) (winVFlag[0] | (winVFlag[1] << 1));
    dueN++;
    if (!core->memory.g2dDue) {
        core->memory.g2dDue = 1;
#ifdef NDS_CPU_BLOCK
        blk_vram_guard(core);   // the ARM9's VRAM stores take Memory::write while lines are due
#endif
    }
}

// The row a late line is drawn into (the one place that chooses it; g2d.fbflag24 holds the line's row state).
// draw5: a late line that leaves the core as RGB565 (Gpu::rowScratch: its engine's screen is shown, out565) is
// composed in the GPU's one row, which stays in the data cache (the framebuffer row is 1 KB of 196: its stores miss, and
// the conversion would read it back cold). Only in display mode 1 on a row that holds no BIT(24): the framebuffer row
// then stays as it is and still holds none. Its raw line is not written: only a display capture reads it, and capture
// lines are drawn at their moment (drawScanline).
inline uint32_t *Gpu2D::lateRow(int line) {
    return (core->gpu.rowScratch(engine) && !g2d.fbflag24 && ((dispCnt >> 16) & 3) == 1) ? core->gpu.scratchRowFor(engine, line)
                                                                                           : &framebuffer[line * 256];
}

// dec05 twod (DEVNOTES "A 3D line again"): headless d3again=0 turns it off (the A/B)
int nds_g2d_again = 1;

void Gpu2D::flushDue() {
    int n = dueN;
    if (!n) return;
    dueN = 0;
    g2dFlushLines += n;
#if !defined(G2D_OFF) && !defined(G2D_CHECK)
#if !defined(G2D_DEFER_CHECK)
    const bool uses3D = !engine && (dispCnt & 7) != 6 && (dispCnt & BIT(8)) && (dispCnt & BIT(3));
    const uint32_t d3GenNow = uses3D ? core->gpu3DRenderer.frameGenVal() : 0;
    const int screenNow = core->gpu.stripScreenOf(engine);
    const uint32_t mgenNow = nds_g2d_fast ? core->gpuTurn.vram2dMapGen[engine] : core->memory.mapGen;
    // dec05 twod: the whole frame's 2D inputs the same as the frame frameSnap describes, the 3D aside: when the 3D is
    // the same too the frame is skipped (v2d3); else the lines whose row was the 3D line itself can be that again
    // (g2d_d3_again: only the 3D line's coverage is tested again)
    bool again = false;
    if (dueFrom == 0 && n == 192 && frameSnap.valid && ((dispCnt >> 16) & 3) == 1 &&
        (core->gpu.canSkipFullFrame(engine) || (uses3D && nds_g2d_again))
#if !defined(__arm__)
        && !g2d_force_layered && !g2d_stats_on && !g2d_trace
#endif
        ) {
        const uint32_t *fb24w = (const uint32_t *)fbFlag24;
        uint32_t any24 = 0;
        for (int i = 0; i < 48; i++) any24 |= fb24w[i];
        if (!any24 &&
            frameSnap.screen == screenNow &&
            frameSnap.dispCnt == dispCnt &&
            frameSnap.palGen == core->memory.palGen[engine] &&
            frameSnap.oamGen == core->memory.oamGen[engine] &&
            frameSnap.mapGen == mgenNow &&
            frameSnap.vramWriteGen == core->memory.vramWriteGen[engine] &&
            frameSnap.winIn == winIn && frameSnap.winOut == winOut &&
            frameSnap.bldCnt == bldCnt && frameSnap.bldAlpha == bldAlpha &&
            frameSnap.bldY == bldY && frameSnap.mosaic == mosaic &&
            frameSnap.masterBright == masterBright &&
            frameSnap.bgCnt[0] == bgCnt[0] && frameSnap.bgCnt[1] == bgCnt[1] &&
            frameSnap.bgCnt[2] == bgCnt[2] && frameSnap.bgCnt[3] == bgCnt[3] &&
            frameSnap.bgHOfs[0] == bgHOfs[0] && frameSnap.bgHOfs[1] == bgHOfs[1] &&
            frameSnap.bgHOfs[2] == bgHOfs[2] && frameSnap.bgHOfs[3] == bgHOfs[3] &&
            frameSnap.bgVOfs[0] == bgVOfs[0] && frameSnap.bgVOfs[1] == bgVOfs[1] &&
            frameSnap.bgVOfs[2] == bgVOfs[2] && frameSnap.bgVOfs[3] == bgVOfs[3] &&
            frameSnap.bgPA[0] == bgPA[0] && frameSnap.bgPA[1] == bgPA[1] &&
            frameSnap.bgPB[0] == bgPB[0] && frameSnap.bgPB[1] == bgPB[1] &&
            frameSnap.bgPC[0] == bgPC[0] && frameSnap.bgPC[1] == bgPC[1] &&
            frameSnap.bgPD[0] == bgPD[0] && frameSnap.bgPD[1] == bgPD[1] &&
            frameSnap.internalX[0] == internalX[0] && frameSnap.internalX[1] == internalX[1] &&
            frameSnap.internalY[0] == internalY[0] && frameSnap.internalY[1] == internalY[1] &&
            frameSnap.winX1[0] == winX1[0] && frameSnap.winX1[1] == winX1[1] &&
            frameSnap.winX2[0] == winX2[0] && frameSnap.winX2[1] == winX2[1] &&
            frameSnap.winHFlip[0] == (uint8_t)winHFlip[0] && frameSnap.winHFlip[1] == (uint8_t)winHFlip[1] &&
            (!(dispCnt & 0x6000) || memcmp(frameSnap.dueWin, dueWin, 192) == 0)) {
          if (frameSnap.d3Gen != d3GenNow || !core->gpu.canSkipFullFrame(engine)) {
            again = uses3D && nds_g2d_again;
          } else {
            uint32_t plan = skipPlan;
            if (plan & SKIP_BG2) { internalX[0] += 192 * (int)bgPB[0]; internalY[0] += 192 * (int)bgPD[0]; }
            if (plan & SKIP_BG3) { internalX[1] += 192 * (int)bgPB[1]; internalY[1] += 192 * (int)bgPD[1]; }
            rawLine = nullptr;
            core->gpu.skipStripFrame(engine);
            return;
          }
        }
    }
    uint32_t *d3Was = core->gpuTurn.d3Lines[engine], d3Now[6] = {};
    const int startX[2] = { internalX[0], internalX[1] };
    const int startY[2] = { internalY[0], internalY[1] };
    bool allScratch = (dueFrom == 0 && n == 192 && ((dispCnt >> 16) & 3) == 1 && core->gpu.canRecordFullFrame(engine));
#endif
    // The batch: the registers synced once (nothing changes them between the lines: a change would have flushed);
    // per line only the latched window flags and the row's BIT(24) state; g2d advances the affine registers itself
    // (written back at the end, and before a line NooDS draws)
    g2dSync();
    int line = dueFrom, lineEnd = dueFrom + n;
#if !defined(G2D_DEFER_CHECK)
    if (nds_g2d_fast && ((dispCnt >> 16) & 3) == 1
#if !defined(__arm__)
        && !g2d_force_layered && !g2d_stats_on && !g2d_trace
#endif
        ) {
        uint16_t *fb565 = nullptr, *turn_at = nullptr;
        int turn_pitch_bytes = 0;
        if (core->gpu.stripBatchTarget(engine, line, fb565, turn_at, turn_pitch_bytes)) {
            uint8_t any24b = 0;
            for (int l = line; l < lineEnd; l++) any24b |= fbFlag24[l];
            if (!any24b) {
                g2d_batch_out bout;
                bout.fb565 = fb565;
                bout.turn_at = turn_at;
                bout.turn_pitch_bytes = turn_pitch_bytes;
                bout.due_win = dueWin;
                bout.d3_was = again ? d3Was : nullptr;
                bout.d3_now = d3Now;
                bout.d3_again_cnt = &core->gpuTurn.d3Again;
                uint32_t *packed = engine ? nullptr : core->gpu3DRenderer.packedLayer();
                if (g2d_batch_565_layer(&g2d, line, lineEnd - line, &bout, packed)) {
                    core->gpu.stripBatchDone(engine, line, lineEnd - line);
                    rawLine = nullptr;
                    line = lineEnd;
                } else if (turn_at && g2d_fast_take_held(&g2d, core->gpuTurn.rows[engine][0])) {
                    core->gpuTurn.held[engine] = core->gpuTurn.rows[engine][0];
                }
            }
        }
    }
    if (line < lineEnd && g2d_fast_take_held(&g2d, core->gpuTurn.rows[engine][0]))
        core->gpuTurn.held[engine] = core->gpuTurn.rows[engine][0];
#endif
    for (; line < lineEnd; line++) {
        g2d.winvflag[0] = dueWin[line] & 1;
        g2d.winvflag[1] = (dueWin[line] >> 1) & 1;
        g2d.fbflag24 = fbFlag24[line];
        uint32_t *fbrow = &framebuffer[line * 256], *row = lateRow(line);
        const bool scratch = row != fbrow;
        g2d.allow_direct3d = scratch ? 1 : 0;
        int r;
#if !defined(G2D_DEFER_CHECK)
        if (again && scratch && ((d3Was[line >> 5] >> (line & 31)) & 1) && g2d_d3_again(&g2d, line) == 3) {
            r = 3;
            core->gpuTurn.d3Again++;
        } else
#endif
            r = g2d_draw_line(&g2d, line, row, (engine || scratch) ? nullptr : layers[0]);
        g2d.allow_direct3d = 0;
        if (r) {
            if (r == 3) {
#if !defined(G2D_DEFER_CHECK)
                d3Now[line >> 5] |= 1u << (line & 31);
#endif
                rawLine = nullptr;
                fbFlag24[line] = 0;
                row = const_cast<uint32_t *>(g2d.direct_row);
            } else {
                rawLine = (r == 2 && !scratch) ? row : nullptr;
                fbFlag24[line] = g2d.fbflag24;   // (= noteDrawn; in display mode 1 it is 0: the row, untouched, holds none)
            }
        } else {                             // overlapping banks: NooDS draws it, with the line's state
            internalX[0] = g2d.ix[0]; internalX[1] = g2d.ix[1];
            internalY[0] = g2d.iy[0]; internalY[1] = g2d.iy[1];
            bool w0 = winVFlag[0], w1 = winVFlag[1];
            winVFlag[0] = dueWin[line] & 1;
            winVFlag[1] = (dueWin[line] >> 1) & 1;
            drawScanlineNoods(line);
            rawLine = nullptr;
            noteDrawn(line);
            winVFlag[0] = w0; winVFlag[1] = w1;
            g2dSync();
            row = fbrow;
        }
#if !defined(G2D_DEFER_CHECK)
        if (!scratch || !r) allScratch = false;
#endif
        core->gpu.stripLine(engine, line, row);   // draw5: the line as RGB565 when its screen leaves the core so
#if defined(G2D_DEFER_CHECK)
        deferCheckLate(line, row);
#endif
    }
    internalX[0] = g2d.ix[0]; internalX[1] = g2d.ix[1];
    internalY[0] = g2d.iy[0]; internalY[1] = g2d.iy[1];
    core->gpu.turnKeep(engine);   // dec05 twod: an even line waiting for its odd one keeps its row past the batch
#if !defined(G2D_DEFER_CHECK)
    if (allScratch) {
        frameSnap.valid = true;
        frameSnap.screen = (int8_t)screenNow;
        frameSnap.bldY = bldY;
        frameSnap.winHFlip[0] = (uint8_t)winHFlip[0];
        frameSnap.winHFlip[1] = (uint8_t)winHFlip[1];
        frameSnap.dispCnt = dispCnt;
        for (int i = 0; i < 4; i++) {
            frameSnap.bgCnt[i] = bgCnt[i];
            frameSnap.bgHOfs[i] = bgHOfs[i];
            frameSnap.bgVOfs[i] = bgVOfs[i];
        }
        for (int i = 0; i < 2; i++) {
            frameSnap.bgPA[i] = bgPA[i]; frameSnap.bgPB[i] = bgPB[i];
            frameSnap.bgPC[i] = bgPC[i]; frameSnap.bgPD[i] = bgPD[i];
            frameSnap.internalX[i] = startX[i]; frameSnap.internalY[i] = startY[i];
            frameSnap.winX1[i] = winX1[i]; frameSnap.winX2[i] = winX2[i];
        }
        frameSnap.winIn = winIn; frameSnap.winOut = winOut;
        frameSnap.bldCnt = bldCnt; frameSnap.bldAlpha = bldAlpha;
        frameSnap.mosaic = mosaic; frameSnap.masterBright = masterBright;
        frameSnap.palGen = core->memory.palGen[engine];
        frameSnap.oamGen = core->memory.oamGen[engine];
        frameSnap.mapGen = mgenNow;
        frameSnap.vramWriteGen = core->memory.vramWriteGen[engine];
        frameSnap.d3Gen = uses3D ? core->gpu3DRenderer.frameGenVal() : 0;
        if (dispCnt & 0x6000) memcpy(frameSnap.dueWin, dueWin, 192);
        memcpy(d3Was, d3Now, sizeof d3Now);   // dec05 twod: the frame's lines that were the 3D line
        core->gpu.markFrameBufOwner(engine);
    } else {
        frameSnap.valid = false;
    }
#endif
#else
    bool w0 = winVFlag[0], w1 = winVFlag[1];
    for (int line = dueFrom; line < dueFrom + n; line++) {
        winVFlag[0] = dueWin[line] & 1;
        winVFlag[1] = (dueWin[line] >> 1) & 1;
        drawScanline(line);
        noteDrawn(line);
    }
    winVFlag[0] = w0;
    winVFlag[1] = w1;
#endif
}

void Gpu2D::flushOwn(int cause) {
    g2dFlushCount[cause]++;
    flushDue();
    if (!core->gpu2D[0].dueN && !core->gpu2D[1].dueN && core->memory.g2dDue) {
        core->memory.g2dDue = 0;
#ifdef NDS_CPU_BLOCK
        blk_vram_guard(core);
#endif
    }
}

void g2dFlushAll(Core *core, int cause) {
    if (!core->memory.g2dDue) return;
    // cleared first: the lines' drawing reads memory only, nothing of it can come back here
    core->memory.g2dDue = 0;
    g2dFlushCount[cause]++;
    core->gpu2D[0].flushDue();
    core->gpu2D[1].flushDue();
#ifdef NDS_CPU_BLOCK
    blk_vram_guard(core);
#endif
}

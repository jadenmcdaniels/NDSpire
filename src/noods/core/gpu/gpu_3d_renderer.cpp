/*
    Copyright 2019-2026 Hydr8gon

    This file is part of NooDS.

    NooDS is free software: you can redistribute it and/or modify it
    under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 3 of the License, or
    (at your option) any later version.

    NooDS is distributed in the hope that it will be useful, but
    WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
    General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with NooDS. If not, see <https://www.gnu.org/licenses/>.
*/

#include <algorithm>
#include <cstring>
#include <vector>
#include <cstddef>
#include <cstdlib>

#include "../core.h"
#include "../../../prof/prof.h" // fe/prof1: the 3D raster bucket

#ifdef V35_POOL
#include "../../../core/jit/v35_pool.h"
#endif
#ifdef V35_AUX_LAYERS
// Only the embedded renderer, while its exact-mode layers are still pristine.
// Once an exact scanline runs, the back layer can carry over between frames.
static Gpu3DRenderer *v35Pristine;
#endif

// r3d reads NooDS's lists through mirror structs (src/video/r3d/r3d.h): their layouts must match
static_assert(sizeof(r3d_vertex) == sizeof(Vertex), "r3d_vertex");
static_assert(offsetof(r3d_vertex, x) == offsetof(Vertex, x) && offsetof(r3d_vertex, y) == offsetof(Vertex, y) &&
    offsetof(r3d_vertex, z) == offsetof(Vertex, z) && offsetof(r3d_vertex, w) == offsetof(Vertex, w) &&
    offsetof(r3d_vertex, s) == offsetof(Vertex, s) && offsetof(r3d_vertex, t) == offsetof(Vertex, t) &&
    offsetof(r3d_vertex, color) == offsetof(Vertex, color), "r3d_vertex layout");
static_assert(sizeof(r3d_poly) == sizeof(_Polygon), "r3d_poly");
#define R3D_SAME(f) (offsetof(r3d_poly, f) == offsetof(_Polygon, f))
static_assert(R3D_SAME(textureAddr) && R3D_SAME(paletteAddr) && R3D_SAME(sizeS) && R3D_SAME(sizeT) &&
    R3D_SAME(textureFmt) && R3D_SAME(repeatS) && R3D_SAME(repeatT) && R3D_SAME(flipS) && R3D_SAME(flipT) &&
    R3D_SAME(transparent0) && R3D_SAME(vertices) && R3D_SAME(size) && R3D_SAME(wShift) && R3D_SAME(wBuffer) &&
    R3D_SAME(crossed) && R3D_SAME(clockwise) && R3D_SAME(mode) && R3D_SAME(alpha) && R3D_SAME(id) &&
    R3D_SAME(transNewDepth) && R3D_SAME(depthTestEqual) && R3D_SAME(fog), "r3d_poly layout");
static_assert(sizeof(bool) == 1, "stencilClear is read as bytes"); static_assert(R3D_CORNERS == GEOM_CLIP_MAX, "R3D_CORNERS");
#undef R3D_SAME

Gpu3DRenderer::Gpu3DRenderer(Core *core): core(core) {
#ifdef V35_AUX_LAYERS
    if (!v35Pristine && core && this == &core->gpu3DRenderer) v35Pristine = this;
#endif
    r3d_init();
    // fast mode's texture cache: allocated at core open when fast mode is selected (else at its first frame)
    if (nds_r3d_mode == R3D_MODE_FAST) r3df_open(R3DF_ARENA_DEFAULT);
#ifdef R3D_CHECK
    chkFb = (uint32_t*)calloc(2 * 256 * 192, 4);
    chkDepth = (int32_t*)calloc(2 * 256 * 192, 4);
    chkAttr = (uint32_t*)calloc(2 * 256 * 192, 4);
    chkStencil = (uint8_t*)calloc(256 * 192, 1);
#endif
#ifdef R3D_STATS
    if (const char *e = getenv("R3D_STATS_FROM")) statFrom = atoi(e);
#endif
    // Mark the scanlines as ready to start
    // This is mainly in case 3D is requested before the threads have a chance to start
    for (int i = 0; i < 192 * 2; i++)
        ready[i].store(3);
}

Gpu3DRenderer::~Gpu3DRenderer() {
#ifdef V35_AUX_LAYERS
    if (v35Pristine == this) {
        v35_video_end(core, 0);
        v35Pristine = nullptr;
    }
#endif
    r3df_close();
#ifdef R3D_CHECK
    fprintf(stderr, "r3d-check lines=%llu lines_diff=%llu pixels_diff=%llu finish_diff=%llu\n",
        (unsigned long long)checkStats.lines, (unsigned long long)checkStats.linesDiff,
        (unsigned long long)checkStats.pixelsDiff, (unsigned long long)checkStats.finishDiff);
    free(chkFb); free(chkDepth); free(chkAttr); free(chkStencil);
#endif
#ifdef R3D_STATS
    fprintf(stderr, "r3d-stats frames=%llu", (unsigned long long)statFrames);
    for (int k = 0; k < R3D_K_COUNT; k++)
        fprintf(stderr, " k%d=%llu/%llu", k, (unsigned long long)r3d.pix[k], (unsigned long long)r3d.spans[k]);
    fprintf(stderr, "\n");
    r3d_stats_dump();
#endif
    // Clean up the threads
    for (size_t i = 0; i < threads.size(); i++) {
        threads[i]->join();
        delete threads[i];
    }
}

void Gpu3DRenderer::saveState(FILE *file) {
    // Write state data to the file
    fwrite(&disp3DCnt, sizeof(disp3DCnt), 1, file);
    fwrite(edgeColor, 2, sizeof(edgeColor) / 2, file);
    fwrite(&clearColor, sizeof(clearColor), 1, file);
    fwrite(&clearDepth, sizeof(clearDepth), 1, file);
    fwrite(&fogColor, sizeof(fogColor), 1, file);
    fwrite(&fogOffset, sizeof(fogOffset), 1, file);
    fwrite(fogTable, 1, sizeof(fogTable), file);
    fwrite(toonTable, 2, sizeof(toonTable) / 2, file);
}

void Gpu3DRenderer::loadState(FILE *file) {
#ifdef V35_AUX_LAYERS
    if (v35Pristine == this) v35_video_end(core, 1);
#endif
    // The layer is derived (never saved). Keep the old pixels readable until the next batch.
    if (fastOut.palette) r3df_out_unpack(&fastOut, framebuffer[0]);
    // Read state data from the file
    fread(&disp3DCnt, sizeof(disp3DCnt), 1, file);
    fread(edgeColor, 2, sizeof(edgeColor) / 2, file);
    fread(&clearColor, sizeof(clearColor), 1, file);
    fread(&clearDepth, sizeof(clearDepth), 1, file);
    fread(&fogColor, sizeof(fogColor), 1, file);
    fread(&fogOffset, sizeof(fogOffset), 1, file);
    fread(fogTable, 1, sizeof(fogTable), file);
    fread(toonTable, 2, sizeof(toonTable) / 2, file);
    regGen[0]++;
    fastValid = false;
    bumpFrameGen();
    lastFastLine = 192;
    r3df_invalidate(); // derived state (validated by content anyway): rebuilt after a load
}

uint32_t Gpu3DRenderer::rgba5ToRgba6(uint32_t color) {
    // Convert an RGBA5 value to an RGBA6 value (the way the 3D engine does it)
    uint8_t r = ((color >> 0) & 0x1F) * 2; if (r > 0) r++;
    uint8_t g = ((color >> 5) & 0x1F) * 2; if (g > 0) g++;
    uint8_t b = ((color >> 10) & 0x1F) * 2; if (b > 0) b++;
    uint8_t a = ((color >> 15) & 0x1F) * 2; if (a > 0) a++;
    return (a << 18) | (b << 12) | (g << 6) | r;
}

uint32_t *Gpu3DRenderer::getLine(int line) {
    // Includes capture, the original 2D renderer and g2d's per-line fallback.
    if (fastOut.palette) r3df_out_unpack(&fastOut, framebuffer[0]);
    // r3d4: a finished line at native resolution (always so without 3D threads): getLine1's answer without its call
    if (!resShift && ready[line].load() >= 3) return fastOut.uni[line] ? fastOut.row : &framebuffer[0][line * 256];

    // Get 2 lines when high-res is enabled, to ensure they're both finished
    if (resShift) {
        uint32_t *data = getLine1(line * 2);
        getLine1(line * 2 + 1);
        return data;
    }

    return getLine1(line);
}

uint32_t *Gpu3DRenderer::getLine1(int line) {
    // If a thread is falling behind, see if this thread can help out instead of waiting around
    // Threads go back for the final pass after drawing their next scanline, so check 2 scanlines ahead
    if (ready[line].load() < 3 && line + activeThreads * 2 < (192 << resShift)) {
        int next = line + activeThreads * 2;
        switch (ready[next].exchange(1)) {
        case 0:
            // Draw the scanline if it hasn't been started yet
            drawScanline1(next);
            ready[next].store(2);
            break;

        case 2:
            // If the thread somehow caught up, restore the scanline's state
            if (ready[next].exchange(2) == 3)
                ready[next].store(3);
            break;

        case 3:
            // If the thread somehow caught up, restore the scanline's state
            ready[next].store(3);
            break;
        }
    }

    // Wait until a scanline is ready, and then return it (r3d4: the fast mode's uniform row for a line no polygon drew on)
    while (ready[line].load() < 3) std::this_thread::yield();
    return fastOut.uni[line] ? fastOut.row : &framebuffer[0][line * 256];
}

void Gpu3DRenderer::drawScanlineFull(int line) {
    PROF_SCOPE(PB_3DRAST);
    // geom2: lists the geometry engine swapped out unbuilt (skip mode) are built before anything reads them (in the
    // geometry bucket: Gpu3D::replay)
    core->gpu3D.materialiseOut();
#ifndef R3D_CHECK
    // r3d4: the fast mode draws the whole frame at its first line (drawFast) and needs none of the per-line work
    // below; the per-polygon line bounds are the exact mode's (buildLineList), made when an exact line needs them
    const bool fast = !noodsRaster && r3dMode() == R3D_MODE_FAST;
#else
    const bool fast = false;
#endif
#ifdef V35_AUX_LAYERS
    if ((!fast || activeThreads || resShift) && v35Pristine == this) {
        v35_video_end(core, 1);
        v35Pristine = nullptr;
    }
#endif
    // Switching to per-line rendering can finish the preceding scanline. Expand before
    // either row is touched (also before launching any worker threads at line zero).
    if (!fast && fastOut.palette) r3df_out_unpack(&fastOut, framebuffer[0]);
    if (line == 0) {
        if (fast) boundsStale = true;
        else computeBounds();

        // Update the resolution shift for the next frame
        resShift = false; // native resolution only (original: Settings::highRes3D)

        // Clean up any existing threads
        for (size_t i = 0; i < threads.size(); i++) {
            threads[i]->join();
            delete threads[i];
        }
        threads.clear();

        // Set up threaded 3D rendering if enabled
#ifdef NO_THREADS
        activeThreads = 0; // No std::thread in this build
#else
        if ((activeThreads = Settings::threaded3D & 0xF)) {
            // Mark the scanlines as not ready
            for (int i = 0; i < (192 << resShift); i++)
                ready[i].store(0);

            // Create threads to draw the scanlines
            for (uint8_t i = 0; i < activeThreads; i++)
                threads.push_back(new std::thread(&Gpu3DRenderer::drawThreaded, this, i));
        }
#endif
    }

    if (fast && activeThreads == 0 && !resShift) { drawFast(line); return; }

    // Draw scanlines normally when threading is disabled
    if (activeThreads == 0) {
        if (resShift) {
            // Draw two scanlines at a time when high-res is enabled
            for (int i = line * 2; i < line * 2 + 2; i++) {
                drawScanline1(i);
                if (i > 0) finishScanline(i - 1);
                if (i == 383) finishScanline(383);
            }
        }
        else {
            // Draw one scanline at a time
            drawScanline1(line);
            if (line > 0) finishScanline(line - 1);
            if (line == 191) finishScanline(191);
        }
    }
}

void Gpu3DRenderer::computeBounds() {
    // Calculate the scanline bounds for each polygon
    for (int i = 0; i < core->gpu3D.polygonCountOut; i++) {
        polygonTop[i] = 192 * 2;
        polygonBot[i] = 0 * 2;

        _Polygon *polygon = &core->gpu3D.polygonsOut[i];
        for (int j = 0; j < polygon->size; j++) {
            Vertex *vertex = &core->gpu3D.verticesOut[polygon->vertices + j];
            if (vertex->y < polygonTop[i]) polygonTop[i] = vertex->y;
            if (vertex->y > polygonBot[i]) polygonBot[i] = vertex->y;
        }

        // Allow horizontal line polygons to be drawn
        if (polygonTop[i] == polygonBot[i]) polygonBot[i]++;
    }
    polyOrderCount = -1; // the bounds changed: drawScanline1 re-sorts
    boundsStale = false;
}

void Gpu3DRenderer::drawThreaded(int thread) {
    // Draw the 3D scanlines in a threaded sequence
    // The amount of scanlines skipped per thread depends on the number of active threads
    // Together, they render the entire 3D image
    int i, end = 192 << resShift;
    for (i = thread; i < end; i += activeThreads) {
        switch (ready[i].exchange(1)) {
        case 0:
            // Draw a scanline if it hasn't been started, save for the final pass
            drawScanline1(i);
            ready[i].store(2);
            break;

        case 2:
            // Restore the scanline's state if it was already drawn
            ready[i].store(2);
            break;
        }

        if (i < activeThreads) continue;
        int prev = i - activeThreads;

        // Wait for this thread's previous scanline and its surrounding scanlines to be drawn
        while ((prev > 0 && ready[prev - 1].load() < 2) || ready[prev].load() < 2 || ready[prev + 1].load() < 2)
            std::this_thread::yield();

        // Finish this thread's previous scanline
        finishScanline(prev);
        ready[prev].store(3);
    }

    int prev = i - activeThreads;

    // Wait for this thread's final scanline and its surrounding scanlines to be drawn
    while (ready[prev - 1].load() < 2 || ready[prev].load() < 2 || (prev < 191 && ready[prev + 1].load() < 2))
        std::this_thread::yield();

    // Finish this thread's final scanline
    finishScanline(prev);
    ready[prev].store(3);
}

void Gpu3DRenderer::buildLineList(int line) {
    // Find the polygons on this line: the same set and order as testing every polygon's bounds (index order), from
    // a list sorted by top line and an active list (lines only increase between rebuilds). lineList gets the solid
    // polygons in index order, then the translucent ones in index order (the order drawScanline1 always drew them)
    int count = core->gpu3D.polygonCountOut;
    if (count != polyOrderCount || line < polyOrderLine) {
        if (count != polyOrderCount) {
            for (int i = 0; i < count; i++) polyOrder[i] = i;
            std::stable_sort(polyOrder, polyOrder + count, [this](uint16_t a, uint16_t b) { return polygonTop[a] < polygonTop[b]; });
            polyOrderCount = count;
        }
        polyOrderNext = polyActiveCount = 0;
    }
    polyOrderLine = line;
    while (polyOrderNext < count && polygonTop[polyOrder[polyOrderNext]] <= line) {
        uint16_t idx = polyOrder[polyOrderNext++];
        int k = polyActiveCount++;
        while (k > 0 && polyActive[k - 1] > idx) { polyActive[k] = polyActive[k - 1]; k--; }
        polyActive[k] = idx;
    }

    uint16_t translucent[2048];
    int nTrans = 0, kept = 0;
    lineCount = 0;
    for (int k = 0; k < polyActiveCount; k++) {
        int i = polyActive[k];
        // Skip polygons that aren't on the current scanline (those above it are gone for good)
        if (line >= polygonBot[i])
            continue;
        polyActive[kept++] = i;

        // Draw solid polygons and save the translucent ones for later
        _Polygon *polygon = &core->gpu3D.polygonsOut[i];
        if (polygon->alpha < 0x3F || polygon->textureFmt == 1 || polygon->textureFmt == 6)
            translucent[nTrans++] = i;
        else
            lineList[lineCount++] = i;
    }
    polyActiveCount = kept;
    for (int k = 0; k < nTrans; k++) lineList[lineCount++] = translucent[k];
}

void Gpu3DRenderer::syncR3d() {
    // The registers and lists r3d reads, as the NooDS code reads them (members of this class and of Core)
    r3d.polys = reinterpret_cast<const r3d_poly*>(core->gpu3D.polygonsOut);
    r3d.verts = reinterpret_cast<const r3d_vertex*>(core->gpu3D.verticesOut);
    r3d.polyTop = polygonTop;
    r3d.polyBot = polygonBot;
    r3d.tex3D = core->memory.tex3D;
    r3d.pal3D = core->memory.pal3D;
    r3d.disp3DCnt = disp3DCnt;
    if (r3dMode() == R3D_MODE_ORACLE) r3d.disp3DCnt &= ~BIT(4); // the image-difference oracle: AA off
    r3d.clearColor = clearColor;
    r3d.clearDepth = clearDepth;
    r3d.fogColor = fogColor;
    r3d.fogOffset = fogOffset;
    r3d.edgeColor = edgeColor;
    r3d.fogTable = fogTable;
    r3d.toonTable = toonTable;
    r3d.out = &fastOut;
#ifdef R3D_CHECK
    r3d.fb[0] = chkFb; r3d.fb[1] = chkFb + 256 * 192;
    r3d.depth[0] = chkDepth; r3d.depth[1] = chkDepth + 256 * 192;
    r3d.attr[0] = chkAttr; r3d.attr[1] = chkAttr + 256 * 192;
    r3d.stencil = chkStencil;
    r3d.stencilClear = chkStencilClear;
#else
    r3d.fb[0] = framebuffer[0]; r3d.fb[1] = framebuffer[1];
    r3d.depth[0] = depthBuffer[0]; r3d.depth[1] = depthBuffer[1];
    r3d.attr[0] = attribBuffer[0]; r3d.attr[1] = attribBuffer[1];
    r3d.stencil = stencilBuffer;
    r3d.stencilClear = reinterpret_cast<uint8_t*>(stencilClear);
#endif
}

#ifdef R3D_STATS
// R3D_DUMP=FRAME:PATH (stats/check builds): the 3D frame starting after FRAME frames is written to PATH for
// tools/r3dbench (the lists, bounds, registers, texture/palette slots and the buffers before line 0), and the
// finished colour buffer is appended after line 191
void Gpu3DRenderer::dumpFrame(int line) {
    static int dumpAt = -2; static char path[256]; static FILE *df = nullptr;
    if (dumpAt == -2) {
        dumpAt = -1;
        if (const char *e = getenv("R3D_DUMP")) { dumpAt = atoi(e); const char *c = strchr(e, ':'); if (c) snprintf(path, sizeof path, "%s", c + 1); }
    }
    if (dumpAt < 0) return;
    if (line == 0 && !df && (int)core->gpu.videoStats().frames >= dumpAt) {
        df = fopen(path, "wb");
        if (!df) { dumpAt = -1; return; }
        uint32_t hdr[8] = { 0x52334431, core->gpu3D.polygonCountOut, core->gpu3D.vertexCountOut, disp3DCnt, clearColor, clearDepth, fogColor, fogOffset };
        fwrite(hdr, 4, 8, df);
        fwrite(edgeColor, 2, 8, df); fwrite(fogTable, 1, 32, df); fwrite(toonTable, 2, 32, df);
        fwrite(core->gpu3D.polygonsOut, sizeof(_Polygon), core->gpu3D.polygonCountOut, df);
        fwrite(core->gpu3D.verticesOut, sizeof(Vertex), core->gpu3D.vertexCountOut, df);
        static uint8_t zero[0x20000];
        for (int i = 0; i < 4; i++) { uint8_t f = core->memory.tex3D[i] != nullptr; fwrite(&f, 1, 1, df); fwrite(f ? core->memory.tex3D[i] : zero, 1, 0x20000, df); }
        for (int i = 0; i < 6; i++) { uint8_t f = core->memory.pal3D[i] != nullptr; fwrite(&f, 1, 1, df); fwrite(f ? core->memory.pal3D[i] : zero, 1, 0x4000, df); }
        fwrite(r3d.fb[0], 4, 256 * 192, df); fwrite(r3d.fb[1], 4, 256 * 192, df);
        fwrite(r3d.depth[0], 4, 256 * 192, df); fwrite(r3d.depth[1], 4, 256 * 192, df);
        fwrite(r3d.attr[0], 4, 256 * 192, df); fwrite(r3d.attr[1], 4, 256 * 192, df);
        fwrite(r3d.stencil, 1, 256 * 192, df); fwrite(r3d.stencilClear, 1, 384, df);
    }
    if (line == -1 && df) {
        fwrite(r3d.fb[0], 4, 256 * 192, df);
        fclose(df); df = nullptr; dumpAt = -1;
        fprintf(stderr, "r3d: frame dumped to %s\n", path);
    }
}
#endif

void Gpu3DRenderer::drawFast(int line) {
#ifdef V35_AUX_LAYERS
    if (v35Pristine == this && !activeThreads && !resShift)
        v35_video_fast(core, framebuffer[1], depthBuffer[0], depthBuffer[1], attribBuffer[0], attribBuffer[1]);
#endif
    // The frame in one batch at its first line (line 0 at VCOUNT 215, or the first line drawn when the 3D
    // became dirty mid-frame); later lines only check whether a register changed since (then the bands from
    // this line's predecessor are drawn again with the new values: the exact mode draws line L with the
    // registers of VCOUNT L-48 and finishes it one line later)
    // Register groups: [0] DISP3DCNT and the rear plane, [1] toon table (read by toon/highlight polygons only),
    // [2] fog (read only with DISP3DCNT bit 7), [3] edge colours (bit 5)
#ifdef R3D_STATS
    syncR3d();
    dumpFrame(line);
    if (line == 0) {
        if ((int)core->gpu.videoStats().frames < statFrom) {
            memset(r3d.pix, 0, sizeof(r3d.pix)); memset(r3d.spans, 0, sizeof(r3d.spans)); statFrames = 0;
            r3d_stats_reset();
        }
        else statFrames++;
    }
#endif
    if (line == 0 || line <= lastFastLine) {
        const uint32_t cfg = (uint32_t)(r3df_sparse & 1);
        const bool regsSame = regGen[0] == batchRegGen[0] &&
            (regGen[1] == batchRegGen[1] || !(batchUses & R3DF_USES_TOON)) &&
            (regGen[2] == batchRegGen[2] || !(disp3DCnt & BIT(7))) &&
            (regGen[3] == batchRegGen[3] || !(disp3DCnt & BIT(5)));
        if (line == 0 && fastValid && !nds_r3d_watch && cfg == batchCfg &&
            batchGeomGen == core->gpu3D.geomListGen && regsSame) {
            bool same = batchMapGen == core->memory.mapGen;
            if (!same && !(batchUses & R3DF_USES_UNCACHED) && !(disp3DCnt & BIT(14))) {
                syncR3d();
                same = r3dx_same_textures(&r3d);
            }
            if (same) {
                batchMapGen = core->memory.mapGen;
                memcpy(batchRegGen, regGen, sizeof(regGen));
                lastFastLine = 0;
                return;
            }
        }
        syncR3d();
        memcpy(batchRegGen, regGen, sizeof(regGen));
        batchMapGen = core->memory.mapGen;
        batchGeomGen = core->gpu3D.geomListGen;
        batchCfg = cfg;
        batchUses = r3dx_frame(&r3d, core->gpu3D.polygonCountOut, line);
        fastValid = (line == 0);
        bumpFrameGen();
    }
    else if (memcmp(regGen, batchRegGen, sizeof(regGen))) {
        bool redo = regGen[0] != batchRegGen[0] || (regGen[1] != batchRegGen[1] && (batchUses & R3DF_USES_TOON)) ||
            (regGen[2] != batchRegGen[2] && (disp3DCnt & BIT(7))) || (regGen[3] != batchRegGen[3] && (disp3DCnt & BIT(5)));
        memcpy(batchRegGen, regGen, sizeof(regGen));
        if (redo) {
            r3df_st.rerenders++;
            syncR3d();
            batchUses = r3dx_frame(&r3d, core->gpu3D.polygonCountOut, line - 1);
            fastValid = false; // mid-frame register split: next frame cannot reuse as a uniform line-0 frame
            bumpFrameGen();
        }
    }
    lastFastLine = line;
    if (line == 191 && nds_r3d_watch) { syncR3d(); r3df_watch_end(&r3d, batchMapGen, core->memory.mapGen); }
}

void Gpu3DRenderer::drawScanline1(int line) {
#ifndef R3D_CHECK
    if (!noodsRaster && r3dMode() == R3D_MODE_FAST) { drawFast(line); return; } // fast mode bins the polygons itself
#endif
    if (boundsStale) computeBounds();
    buildLineList(line);
    syncR3d();
#ifdef R3D_STATS
    dumpFrame(line);
#endif
#ifdef R3D_STATS
    if (line == 0) {
        if ((int)core->gpu.videoStats().frames < statFrom) {
            memset(r3d.pix, 0, sizeof(r3d.pix)); memset(r3d.spans, 0, sizeof(r3d.spans)); statFrames = 0;
            r3d_stats_reset();
        }
        else statFrames++;
    }
#endif
#ifdef R3D_CHECK
    fastValid = false;
    bumpFrameGen();
    checkLine(line);
#else
    fastValid = false;
    bumpFrameGen();
    if (noodsRaster) { fastOut.uni[line] = 0; fastOut.keyOk[line] = 0; drawScanlineNoods(line); return; }
    fastOut.uni[line] = 0; fastOut.keyOk[line] = 0; // the line is in framebuffer[0] again
    r3d_clear_line(&r3d, line);
    for (int k = 0; k < lineCount; k++)
        r3d_draw_polygon(&r3d, line, lineList[k]);
#endif
}

void Gpu3DRenderer::drawScanlineNoods(int line) {
    // Convert the clear values
    // The attribute buffer contains the polygon IDs (0-5, 6-11), transparency bit (12), fog bit (13), edge bit (14), and edge alpha (15-20)
    uint32_t color = BIT(26) | rgba5ToRgba6(((clearColor & 0x001F0000) >> 1) | (clearColor & 0x00007FFF));
    int32_t depth = (clearDepth == 0x7FFF) ? 0xFFFFFF : (clearDepth << 9);
    uint32_t attrib = ((clearColor & BIT(15)) >> 2) | ((clearColor & 0x3F000000) >> 18) | ((clearColor & 0x3F000000) >> 24) |
        (0x3F << 15) | (((clearColor & 0x001F0000) && ((clearColor & 0x001F0000) >> 16) < 31) << 12);

    // Clear the scanline buffers with the clear values
    int start = line * 256, end = start + (256 << resShift);
    for (int i = start; i < end; i++) {
        framebuffer[0][i] = color;
        depthBuffer[0][i] = depth;
        attribBuffer[0][i] = attrib;
    }

    stencilClear[line] = false;

    for (int k = 0; k < lineCount; k++)
        drawPolygon(line, lineList[k]);
}

int Gpu3DRenderer::r3dMode() const {
#ifdef R3D_CHECK
    return R3D_MODE_EXACT; // the dual-render build compares the exact rasteriser only
#else
    int m = modeOverride >= 0 ? modeOverride : nds_r3d_mode;
    if (m == R3D_MODE_FAST && !r3df_ready() && r3df_open(R3DF_ARENA_DEFAULT)) m = R3D_MODE_EXACT; // no memory: exact
    return m;
#endif
}

void Gpu3DRenderer::finishScanline(int line) {
#ifndef R3D_CHECK
    if (r3dMode() == R3D_MODE_FAST && !noodsRaster) return; // done in the batch
#endif
    syncR3d();
    bumpFrameGen();
#ifdef R3D_CHECK
    checkFinish(line);
#else
    if (noodsRaster) { finishScanlineNoods(line); return; }
    r3d_finish_line(&r3d, line);
#endif
#ifdef R3D_STATS
    if (line == 191) dumpFrame(-1);
#endif
}

void Gpu3DRenderer::finishScanlineNoods(int line) {
    // Perform edge marking if enabled
    if (disp3DCnt & BIT(5)) {
        int offset = line * 256;
        int w = (256 << resShift) - 1;
        int h = (192 << resShift) - 1;

        for (int i = offset; i <= offset + w; i++) {
            if (attribBuffer[0][i] & BIT(14)) { // Edge bit
                // Get the polygon IDs of the surrounding pixels
                uint32_t id[4] = {
                    (((i & w) > 0) ? attribBuffer[0][i - 1] : (clearColor >> 24)) & 0x3F, // Left
                    (((i & w) < w) ? attribBuffer[0][i + 1] : (clearColor >> 24)) & 0x3F, // Right
                    ((line > 0) ? attribBuffer[0][i - 256] : (clearColor >> 24)) & 0x3F, // Up
                    ((line < h) ? attribBuffer[0][i + 256] : (clearColor >> 24)) & 0x3F // Down
                };

                // Get the depth values of the surrounding pixels
                int32_t depth[4] = {
                    (((i & w) > 0) ? depthBuffer[0][i - 1] : ((clearDepth == 0x7FFF) ? 0xFFFFFF : (clearDepth << 9))), // Left
                    (((i & w) < w) ? depthBuffer[0][i + 1] : ((clearDepth == 0x7FFF) ? 0xFFFFFF : (clearDepth << 9))), // Right
                    ((line > 0) ? depthBuffer[0][i - 256] : ((clearDepth == 0x7FFF) ? 0xFFFFFF : (clearDepth << 9))), // Up
                    ((line < h) ? depthBuffer[0][i + 256] : ((clearDepth == 0x7FFF) ? 0xFFFFFF : (clearDepth << 9))) // Down
                };

                // Check the surrounding pixels, and mark the edge if at least one has a different ID and greater depth
                for (int j = 0; j < 4; j++) {
                    if ((attribBuffer[0][i] & 0x3F) != id[j] && depthBuffer[0][i] < depth[j]) {
                        framebuffer[0][i] = BIT(26) | rgba5ToRgba6((0x1F << 15) | edgeColor[(attribBuffer[0][i] & 0x3F) >> 3]);
                        attribBuffer[0][i] = (attribBuffer[0][i] & ~(0x3F << 15)) | (0x20 << 15);
                        break;
                    }
                }
            }
        }
    }

    // Draw fog if enabled
    if (disp3DCnt & BIT(7)) {
        uint32_t fog = rgba5ToRgba6(((fogColor & 0x001F0000) >> 1) | (fogColor & 0x00007FFF));
        int fogStep = 0x400 >> ((disp3DCnt & 0x0F00) >> 8);

        for (int layer = 0; layer < ((disp3DCnt & BIT(4)) ? 2 : 1); layer++) { // Apply to the back layer as well if anti-aliased
            int start = line * 256, end = start + (256 << resShift);
            for (int i = start; i < end; i++) {
                if (attribBuffer[layer][i] & BIT(13)) { // Fog bit
                    // Determine the fog table index for the current pixel's depth
                    int32_t offset = ((depthBuffer[layer][i] / 0x200) - fogOffset);
                    int n = (fogStep > 0) ? (offset / fogStep - 1) : ((offset > 0) ? 31 : 0);

                    // Get the fog density from the table
                    uint8_t density;
                    if (n >= 31) { // Maximum
                        density = fogTable[31];
                    }
                    else if (n < 0 || fogStep == 0) { // Minimum
                        density = fogTable[0];
                    }
                    else { // Linear interpolation
                        int m = offset % fogStep;
                        density = ((m >= 0) ? ((fogTable[n + 1] * m + fogTable[n] * (fogStep - m)) / fogStep) : fogTable[0]);
                    }

                    if (density == 127)
                        density++;

                    // Blend the fog with the pixel
                    uint8_t a = (((fog >> 18) & 0x3F) * density + ((framebuffer[layer][i] >> 18) & 0x3F) * (128 - density)) / 128;
                    if (disp3DCnt & BIT(6)) { // Only alpha
                        framebuffer[layer][i] = (framebuffer[layer][i] & ~(0x3F << 18)) | (a << 18);
                    }
                    else {
                        uint8_t r = (((fog >> 0) & 0x3F) * density + ((framebuffer[layer][i] >> 0) & 0x3F) * (128 - density)) / 128;
                        uint8_t g = (((fog >> 6) & 0x3F) * density + ((framebuffer[layer][i] >> 6) & 0x3F) * (128 - density)) / 128;
                        uint8_t b = (((fog >> 12) & 0x3F) * density + ((framebuffer[layer][i] >> 12) & 0x3F) * (128 - density)) / 128;
                        framebuffer[layer][i] = BIT(26) | (a << 18) | (b << 12) | (g << 6) | r;
                    }
                }
            }
        }
    }

    // Perform anti-aliasing if enabled
    if (disp3DCnt & BIT(4)) {
        int start = line * 256, end = start + (256 << resShift);
        for (int i = start; i < end; i++) {
            if (((attribBuffer[0][i] >> 15) & 0x3F) < 0x3F) { // Edge not opaque
                // Blend with the lower pixel, or simply set the alpha if the lower pixel has alpha 0
                if ((framebuffer[1][i] >> 18) & 0x3F)
                    framebuffer[0][i] = BIT(26) | interpolateColor(framebuffer[1][i], framebuffer[0][i], 0, ((attribBuffer[0][i] >> 15) & 0x3F), 0x3F);
                else
                    framebuffer[0][i] = (framebuffer[0][i] & ~0xFC0000) | ((attribBuffer[0][i] & 0x1F8000) << 3);
            }
        }
    }
}

uint8_t *Gpu3DRenderer::getTexture(uint32_t address) {
    // Get a pointer to texture data
    uint8_t *slot = R3D_SLOT(core->memory.tex3D, address >> 17, 4);
    return slot ? &slot[address & 0x1FFFF] : nullptr;
}

uint8_t *Gpu3DRenderer::getPalette(uint32_t address) {
    // Get a pointer to palette data
    uint8_t *slot = R3D_SLOT(core->memory.pal3D, address >> 14, 6);
    return slot ? &slot[address & 0x3FFF] : nullptr;
}

uint32_t Gpu3DRenderer::interpolateLinear(uint32_t v1, uint32_t v2, uint32_t x1, uint32_t x, uint32_t x2) {
    if (x <= x1) return v1;
    if (x >= x2) return v2;

    // Linearly interpolate a new value between the min and max values
    if (v1 <= v2)
        return v1 + (v2 - v1) * (x - x1) / (x2 - x1);
    else
        return v2 + (v1 - v2) * (x2 - x) / (x2 - x1);
}

uint32_t Gpu3DRenderer::interpolateLinRev(uint32_t v1, uint32_t v2, uint32_t x1, uint32_t x, uint32_t x2) {
    if (x <= x1) return v1;
    if (x >= x2) return v2;

    // Linearly interpolate a new value between the min and max values (reverse formula)
    if (v1 <= v2)
        return v2 - (v2 - v1) * (x2 - x) / (x2 - x1);
    else
        return v1 - (v1 - v2) * (x - x1) / (x2 - x1);
}

uint32_t Gpu3DRenderer::interpolateFactor(uint32_t factor, uint32_t shift, uint32_t v1, uint32_t v2) {
    // Interpolate a new value between the min and max values using a factor
    if (v1 <= v2)
        return v1 + (((v2 - v1) * factor) >> shift);
    else
        return v2 + (((v1 - v2) * ((1 << shift) - factor)) >> shift);
}

uint32_t Gpu3DRenderer::interpolateColor(uint32_t c1, uint32_t c2, uint32_t x1, uint32_t x, uint32_t x2) {
    // Apply linear interpolation separately on the RGB values (one reciprocal of x2 - x1 for the three)
    RecipU32 rc = spanRecip(x1, x2);
    uint32_t r = interpolateLinear((c1 >> 0) & 0x3F, (c2 >> 0) & 0x3F, x1, x, x2, rc);
    uint32_t g = interpolateLinear((c1 >> 6) & 0x3F, (c2 >> 6) & 0x3F, x1, x, x2, rc);
    uint32_t b = interpolateLinear((c1 >> 12) & 0x3F, (c2 >> 12) & 0x3F, x1, x, x2, rc);
    uint32_t a = (((c1 >> 18) & 0x3F) > ((c2 >> 18) & 0x3F)) ? ((c1 >> 18) & 0x3F) : ((c2 >> 18) & 0x3F);
    return (a << 18) | (b << 12) | (g << 6) | r;
}

uint32_t Gpu3DRenderer::readTexture(_Polygon *polygon, int s, int t) {
    // Handle S-coordinate overflows
    if (polygon->repeatS) {
        // Flip the S-coordinate every second repeat
        if (polygon->flipS && (s & polygon->sizeS))
            s = -1 - s;

        // Wrap the S-coordinate
        s &= polygon->sizeS - 1;
    }
    else if (s < 0) {
        // Clamp the S-coordinate on the left
        s = 0;
    }
    else if (s >= polygon->sizeS) {
        // Clamp the S-coordinate on the right
        s = polygon->sizeS - 1;
    }

    // Handle T-coordinate overflows
    if (polygon->repeatT) {
        // Flip the T-coordinate every second repeat
        if (polygon->flipT && (t & polygon->sizeT))
            t = -1 - t;

        // Wrap the T-coordinate
        t &= polygon->sizeT - 1;
    }
    else if (t < 0) {
        // Clamp the T-coordinate on the top
        t = 0;
    }
    else if (t >= polygon->sizeT) {
        // Clamp the T-coordinate on the bottom
        t = polygon->sizeT - 1;
    }

    // Decode a texel
    switch (polygon->textureFmt) {
    case 1: { // A3I5 translucent
        // Get the 8-bit palette index
        uint32_t address = polygon->textureAddr + (t * polygon->sizeS + s);
        uint8_t *data = getTexture(address);
        if (!data) return 0;
        uint8_t index = *data;

        // Get the palette
        uint8_t *palette = getPalette(polygon->paletteAddr + (index & 0x1F) * 2);
        if (!palette) return 0;

        // Return the palette color
        uint16_t color = U8TO16(palette, 0) & ~BIT(15);
        uint8_t alpha = (index >> 5) * 4 + (index >> 5) / 2;
        return rgba5ToRgba6((alpha << 15) | color);
    }

    case 2: { // 4-color palette
        // Get the 2-bit palette index
        uint32_t address = polygon->textureAddr + (t * polygon->sizeS + s) / 4;
        uint8_t *data = getTexture(address);
        if (!data) return 0;
        uint8_t index = (*data >> ((s % 4) * 2)) & 0x03;

        // Return a transparent pixel if enabled
        if (polygon->transparent0 && index == 0)
            return 0;

        // Get the palette
        uint8_t *palette = getPalette(polygon->paletteAddr + index * 2);
        if (!palette) return 0;

        // Return the palette color
        return rgba5ToRgba6((0x1F << 15) | U8TO16(palette, 0));
    }

    case 3: { // 16-color palette
        // Get the 4-bit palette index
        uint32_t address = polygon->textureAddr + (t * polygon->sizeS + s) / 2;
        uint8_t *data = getTexture(address);
        if (!data) return 0;
        uint8_t index = (*data >> ((s % 2) * 4)) & 0x0F;

        // Return a transparent pixel if enabled
        if (polygon->transparent0 && index == 0)
            return 0;

        // Get the palette
        uint8_t *palette = getPalette(polygon->paletteAddr + index * 2);
        if (!palette) return 0;

        // Return the palette color
        return rgba5ToRgba6((0x1F << 15) | U8TO16(palette, 0));
    }

    case 4: { // 256-color palette
        // Get the 8-bit palette index
        uint32_t address = polygon->textureAddr + (t * polygon->sizeS + s);
        uint8_t *data = getTexture(address);
        if (!data) return 0;
        uint8_t index = *data;

        // Return a transparent pixel if enabled
        if (polygon->transparent0 && index == 0)
            return 0;

        // Get the palette
        uint8_t *palette = getPalette(polygon->paletteAddr + index * 2);
        if (!palette) return 0;

        // Return the palette color
        return rgba5ToRgba6((0x1F << 15) | U8TO16(palette, 0));
    }

    case 5: { // 4x4 compressed
        // Get the 2-bit palette index
        int tile = (t / 4) * (polygon->sizeS / 4) + (s / 4);
        uint32_t address = polygon->textureAddr + (tile * 4 + t % 4);
        uint8_t *data = getTexture(address);
        if (!data) return 0;
        uint8_t index = (*data >> ((s % 4) * 2)) & 0x03;

        // Get the palette, using the base for the tile stored in slot 1
        address = 0x20000 + (polygon->textureAddr % 0x20000) / 2 + ((polygon->textureAddr / 0x20000 == 2) ? 0x10000 : 0);
        if (!(data = getTexture(address + tile * 2))) return 0;
        uint16_t palBase = U8TO16(data, 0);
        uint8_t *palette = getPalette(polygon->paletteAddr + (palBase & 0x3FFF) * 4 + (((~palBase >> 14) & 1) * (index * 2)));
        if (!palette) return 0;

        // Return the palette color or a transparent or interpolated color based on the mode
        uint32_t c1, c2;
        switch ((palBase & 0xC000) >> 14) { // Interpolation mode
        case 0:
            if (index == 3) return 0;
            return rgba5ToRgba6((0x1F << 15) | U8TO16(palette, 0));

        case 1:
            switch (index) {
            case 2:
                c1 = rgba5ToRgba6((0x1F << 15) | U8TO16(palette, 0));
                c2 = rgba5ToRgba6((0x1F << 15) | U8TO16(palette, 2));
                return interpolateColor(c1, c2, 0, 1, 2);

            case 3:
                return 0;

            default:
                return rgba5ToRgba6((0x1F << 15) | U8TO16(palette, index * 2));
            }

        case 2:
            return rgba5ToRgba6((0x1F << 15) | U8TO16(palette, 0));

        case 3:
            switch (index) {
            case 2:
                c1 = rgba5ToRgba6((0x1F << 15) | U8TO16(palette, 0));
                c2 = rgba5ToRgba6((0x1F << 15) | U8TO16(palette, 2));
                return interpolateColor(c1, c2, 0, 3, 8);

            case 3:
                c1 = rgba5ToRgba6((0x1F << 15) | U8TO16(palette, 0));
                c2 = rgba5ToRgba6((0x1F << 15) | U8TO16(palette, 2));
                return interpolateColor(c1, c2, 0, 5, 8);

            default:
                return rgba5ToRgba6((0x1F << 15) | U8TO16(palette, index * 2));
            }
        }
    }

    case 6: { // A5I3 translucent
        // Get the 8-bit palette index
        uint32_t address = polygon->textureAddr + (t * polygon->sizeS + s);
        uint8_t *data = getTexture(address);
        if (!data) return 0;
        uint8_t index = *data;

        // Get the palette
        uint8_t *palette = getPalette(polygon->paletteAddr + (index & 0x07) * 2);
        if (!palette) return 0;

        // Return the palette color
        uint16_t color = U8TO16(palette, 0) & ~BIT(15);
        uint8_t alpha = index >> 3;
        return rgba5ToRgba6((alpha << 15) | color);
    }

    default: { // Direct color
        // Get the color data
        uint8_t *data = getTexture(polygon->textureAddr + (t * polygon->sizeS + s) * 2);
        if (!data) return 0;

        // Return the direct color
        uint16_t color = U8TO16(data, 0);
        uint8_t alpha = (color & BIT(15)) ? 0x1F : 0;
        return rgba5ToRgba6((alpha << 15) | color);
    }}
}

void Gpu3DRenderer::drawPolygon(int line, int polygonIndex) {
    _Polygon *polygon = &core->gpu3D.polygonsOut[polygonIndex];

    // Get the polygon vertices
    Vertex *vertices[R3D_CORNERS]; // NooDS: [10]
    for (int i = 0; i < polygon->size; i++)
        vertices[i] = &core->gpu3D.verticesOut[polygon->vertices + i];

    // Unclipped quad strip polygons have their vertices crossed, so uncross them
    if (polygon->crossed)
        SWAP(vertices[2], vertices[3]);

    // Find the starting (top) vertex
    int start = 0;
    for (int i = 0; i < polygon->size; i++) {
        if (vertices[start]->y > vertices[i]->y)
            start = i;
    }

    // Set the starting edges
    int v[4] = {
        start, (start + 1) % polygon->size,
        start, (start - 1 + polygon->size) % polygon->size
    };

    // Follow the vertices forwards to the first intersecting edge
    while (vertices[v[1]]->y <= line) {
        v[0] = v[1];
        v[1] = (v[1] + 1) % polygon->size;
        if (v[0] == start) break; // Full loop, no intersection
    }

    // Follow the vertices backwards to the first intersecting edge
    while (vertices[v[3]]->y <= line) {
        v[2] = v[3];
        v[3] = (v[3] - 1 + polygon->size) % polygon->size;
        if (v[2] == start) break; // Full loop, no intersection
    }

    // Swap the edges depending on polygon orientation
    if (polygon->clockwise) {
        SWAP(v[0], v[2]);
        SWAP(v[1], v[3]);
    }

    // Rearrange the vertices so the lower Y values come first
    if (vertices[v[0]]->y > vertices[v[1]]->y) SWAP(v[0], v[1]);
    if (vertices[v[2]]->y > vertices[v[3]]->y) SWAP(v[2], v[3]);

    uint32_t x1, x2, x3, x4;
    uint32_t x1a = 0x3F, x2a = 0x3F, x3a = 0x3F, x4a = 0x3F;

    // Calculate the left edge bounds
    if (vertices[v[0]]->y == vertices[v[1]]->y) { // Horizontal
        x1 = vertices[v[0]]->x;
        x2 = vertices[v[1]]->x;

        // Rearrange the vertices so the lower X values come first
        if (vertices[v[0]]->x > vertices[v[1]]->x) {
            SWAP(v[0], v[1]);
            SWAP(x1, x2);
        }
    }
    else if (abs(vertices[v[1]]->x - vertices[v[0]]->x) > vertices[v[1]]->y - vertices[v[0]]->y) { // X-major
        // Interpolate with an extra bit of precision so the result can be rounded
        x1 = interpolateLinear(vertices[v[0]]->x * 2, vertices[v[1]]->x * 2, vertices[v[0]]->y, line, vertices[v[1]]->y) + 1;
        x2 = interpolateLinear(vertices[v[0]]->x * 2, vertices[v[1]]->x * 2, vertices[v[0]]->y, line + 1, vertices[v[1]]->y) + 1;

        bool negative = (vertices[v[0]]->x > vertices[v[1]]->x);

        // Rearrange the vertices so the lower X values come first
        if (negative) {
            SWAP(v[0], v[1]);
            SWAP(x1, x2);
        }

        // Calculate the edge alpha values if anti-aliasing is enabled
        if (disp3DCnt & BIT(4)) {
            x1a = interpolateLinear(vertices[v[0]]->y * 64, vertices[v[1]]->y * 64, vertices[v[0]]->x * 2, x1, vertices[v[1]]->x * 2) & 0x3F;
            x2a = interpolateLinear(vertices[v[0]]->y * 64, vertices[v[1]]->y * 64, vertices[v[0]]->x * 2, x2 - 2, vertices[v[1]]->x * 2) & 0x3F;

            if (negative) {
                x1a = 0x3F - x1a;
                x2a = 0x3F - x2a;
            }
        }

        x1 >>= 1;
        x2 >>= 1;
    }
    else { // Y-major
        // Interpolate with extra precision for edge alpha calculation
        // Note that negative Y-major edges seem to be interpolated in reverse from positive ones
        if (vertices[v[0]]->x > vertices[v[1]]->x)
            x1 = interpolateLinRev(vertices[v[0]]->x * 64, vertices[v[1]]->x * 64, vertices[v[0]]->y, line, vertices[v[1]]->y) - 1;
        else
            x1 = interpolateLinear(vertices[v[0]]->x * 64, vertices[v[1]]->x * 64, vertices[v[0]]->y, line, vertices[v[1]]->y);

        // Set the edge alpha values if anti-aliasing is enabled
        if (disp3DCnt & BIT(4)) {
            if (abs(vertices[v[1]]->x - vertices[v[0]]->x) == vertices[v[1]]->y - vertices[v[0]]->y)
                x2a = x1a = 0x20;
            else
                x2a = x1a = 0x3F - (x1 & 0x3F);
        }

        x2 = x1 >>= 6;
    }

    // Calculate the right edge bounds
    if (vertices[v[2]]->y == vertices[v[3]]->y) { // Horizontal
        x3 = vertices[v[2]]->x;
        x4 = vertices[v[3]]->x;

        // Rearrange the vertices so the lower X values come first
        if (vertices[v[2]]->x > vertices[v[3]]->x) {
            SWAP(v[2], v[3]);
            SWAP(x3, x4);
        }
    }
    else if (vertices[v[2]]->x == vertices[v[3]]->x) { // Vertical
        // Unless a line polygon, vertical right edges have their X reduced by 1
        x3 = vertices[v[2]]->x;
        if ((vertices[v[0]]->x != vertices[v[1]]->x || vertices[v[0]]->x != vertices[v[2]]->x) && x3 > 0) x3--;
        x4 = x3;
    }
    else if (abs(vertices[v[3]]->x - vertices[v[2]]->x) > vertices[v[3]]->y - vertices[v[2]]->y) { // X-major
        // Interpolate with an extra bit of precision so the result can be rounded
        x3 = interpolateLinear(vertices[v[2]]->x * 2, vertices[v[3]]->x * 2, vertices[v[2]]->y, line, vertices[v[3]]->y) + 1;
        x4 = interpolateLinear(vertices[v[2]]->x * 2, vertices[v[3]]->x * 2, vertices[v[2]]->y, line + 1, vertices[v[3]]->y) + 1;

        bool negative = (vertices[v[2]]->x > vertices[v[3]]->x);

        // Rearrange the vertices so the lower X values come first
        if (negative) {
            SWAP(v[2], v[3]);
            SWAP(x3, x4);
        }

        // Calculate the edge alpha values if anti-aliasing is enabled
        if (disp3DCnt & BIT(4)) {
            x3a = interpolateLinear(vertices[v[2]]->y * 64, vertices[v[3]]->y * 64, vertices[v[2]]->x * 2, x3, vertices[v[3]]->x * 2) & 0x3F;
            x4a = interpolateLinear(vertices[v[2]]->y * 64, vertices[v[3]]->y * 64, vertices[v[2]]->x * 2, x4 - 2, vertices[v[3]]->x * 2) & 0x3F;

            if (!negative) {
                x3a = 0x3F - x3a;
                x4a = 0x3F - x4a;
            }
        }

        x3 >>= 1;
        x4 >>= 1;
    }
    else { // Y-major
        // Interpolate with extra precision for edge alpha calculation
        // Note that negative Y-major edges seem to be interpolated in reverse from positive ones
        if (vertices[v[2]]->x > vertices[v[3]]->x)
            x3 = interpolateLinRev(vertices[v[2]]->x * 64, vertices[v[3]]->x * 64, vertices[v[2]]->y, line, vertices[v[3]]->y) - 1;
        else
            x3 = interpolateLinear(vertices[v[2]]->x * 64, vertices[v[3]]->x * 64, vertices[v[2]]->y, line, vertices[v[3]]->y);

        // Set the edge alpha values if anti-aliasing is enabled
        if (disp3DCnt & BIT(4)) {
            if (abs(vertices[v[3]]->x - vertices[v[2]]->x) == vertices[v[3]]->y - vertices[v[2]]->y)
                x4a = x3a = 0x20;
            else
                x4a = x3a = x3 & 0x3F;
        }

        x4 = x3 >>= 6;
    }

    // Reduce the bounds so they don't overlap
    if (x2 > x1) x2--;
    if (x4 > x3) x4--;

    // Handle crossed edges; these become "dotted" if their orientation is wrong
    if (x2 > x3) { x2 = x3; }
    if (x1 > x2) { x2 = x1; x1a = 0x3F - x1a; x2a = 0x3F - x2a; }
    if (x2 > x3) { x3 = x2; }
    if (x3 > x4) { x3 = x4; x3a = 0x3F - x3a; x4a = 0x3F - x4a; }

    // Swap the edges so the leftmost one comes first
    if (x1 > x4) {
        SWAP(v[0], v[2]);
        SWAP(v[1], v[3]);
        SWAP(x1, x3);
        SWAP(x2, x4);
        SWAP(x1a, x3a);
        SWAP(x2a, x4a);
    }

    uint32_t xe1[2], xe[2], xe2[2];
    bool hideLeft, hideRight;

    // Choose between X and Y coordinates for interpolation on the left (whichever is more precise)
    if (abs(vertices[v[1]]->x - vertices[v[0]]->x) > abs(vertices[v[1]]->y - vertices[v[0]]->y)) { // X-major
        xe1[0] = vertices[v[0]]->x;
        xe[0] = x1;
        xe2[0] = vertices[v[1]]->x;
        hideLeft = (vertices[v[0]]->y < vertices[v[1]]->y);
    }
    else { // Y-major
        xe1[0] = vertices[v[0]]->y;
        xe[0] = line;
        xe2[0] = vertices[v[1]]->y;
        hideLeft = false;
    }

    // Choose between X and Y coordinates for interpolation on the right (whichever is more precise)
    if (abs(vertices[v[3]]->x - vertices[v[2]]->x) > abs(vertices[v[3]]->y - vertices[v[2]]->y)) { // X-major
        xe1[1] = vertices[v[2]]->x;
        xe[1] = x4;
        xe2[1] = vertices[v[3]]->x;
        hideRight = (vertices[v[2]]->y > vertices[v[3]]->y);
    }
    else { // Y-major
        xe1[1] = vertices[v[2]]->y;
        xe[1] = line;
        xe2[1] = vertices[v[3]]->y;
        hideRight = (vertices[v[2]]->x != vertices[v[3]]->x);
    }

    // Apply W-shift to reduce (or expand) W values to 16 bits
    uint32_t ws[4];
    if (polygon->wShift >= 0) {
        for (int i = 0; i < 4; i++)
            ws[i] = vertices[v[i]]->w >> polygon->wShift;
    }
    else {
        for (int i = 0; i < 4; i++)
            ws[i] = vertices[v[i]]->w << -polygon->wShift;
    }

    uint32_t ze[2], we[2];
    uint32_t re[2], ge[2], be[2];
    uint32_t se[2], te[2];

    // Interpolate values along the left and right polygon edges for the current line
    for (int i = 0; i < 2; i++) {
        int i2 = i * 2;
        RecipU32 re1 = spanRecip(xe1[i], xe2[i]); // one reciprocal for every value of this edge

        // Linearly interpolate the Z value of a polygon edge
        ze[i] = interpolateLinear(vertices[v[i2]]->z, vertices[v[i2 + 1]]->z, xe1[i], xe[i], xe2[i], re1);
        
        // Fall back to linear interpolation if the W values are equal and their lower bits are clear
        if (ws[i2] == ws[i2 + 1] && !(ws[i2] & 0x00FE)) {
            // Linearly interpolate the W value of a polygon edge
            we[i] = interpolateLinear(ws[i2], ws[i2 + 1], xe1[i], xe[i], xe2[i], re1);

            // Linearly interpolate the vertex color of a polygon edge
            // The color values are expanded to 9 bits during interpolation for extra precision
            re[i] = interpolateLinear(((vertices[v[i2]]->color >> 0) & 0x3F) << 3, ((vertices[v[i2 + 1]]->color >> 0) & 0x3F) << 3, xe1[i], xe[i], xe2[i], re1);
            ge[i] = interpolateLinear(((vertices[v[i2]]->color >> 6) & 0x3F) << 3, ((vertices[v[i2 + 1]]->color >> 6) & 0x3F) << 3, xe1[i], xe[i], xe2[i], re1);
            be[i] = interpolateLinear(((vertices[v[i2]]->color >> 12) & 0x3F) << 3, ((vertices[v[i2 + 1]]->color >> 12) & 0x3F) << 3, xe1[i], xe[i], xe2[i], re1);

            // Linearly interpolate the texture coordinates of a polygon edge
            // Interpolation is unsigned, so temporarily convert the signed values to unsigned
            se[i] = interpolateLinear((int32_t)vertices[v[i2]]->s + 0xFFFF, (int32_t)vertices[v[i2 + 1]]->s + 0xFFFF, xe1[i], xe[i], xe2[i], re1) - 0xFFFF;
            te[i] = interpolateLinear((int32_t)vertices[v[i2]]->t + 0xFFFF, (int32_t)vertices[v[i2 + 1]]->t + 0xFFFF, xe1[i], xe[i], xe2[i], re1) - 0xFFFF;
        }
        else {
            // Calculate the interpolation factor with a precision of 9 bits for polygon edges
            uint32_t factor;
            if (xe[i] <= xe1[i]) {
                // Clamp to the minimum value
                factor = 0;
            }
            else if (xe[i] >= xe2[i]) {
                // Clamp to the maximum value
                factor = (1 << 9);
            }
            else {
                // Adjust W values to be 15-bit so that a 32-bit calculation wouldn't overflow
                // The calculation is actually 64-bit for upscaling, but it can still be accurate
                uint32_t wa = (ws[i2] >> 1) + ((ws[i2] & 1) && !(ws[i2 + 1] & 1));
                // (exact_div.h: the 64-bit quotient through a table reciprocal instead of a 64-bit division)
                uint32_t den = (ws[i2 + 1] >> 1) * (xe2[i] - xe[i]) + wa * (xe[i] - xe1[i]);
                factor = (uint32_t)udiv64Small(uint64_t((ws[i2] >> 1) * (xe[i] - xe1[i])) << 9, den);
            }

            // Interpolate the W value of a polygon edge using a factor
            we[i] = interpolateFactor(factor, 9, ws[i2], ws[i2 + 1]);

            // Interpolate the vertex color of a polygon edge using a factor
            // The color values are expanded to 9 bits during interpolation for extra precision
            re[i] = interpolateFactor(factor, 9, ((vertices[v[i2]]->color >> 0) & 0x3F) << 3, ((vertices[v[i2 + 1]]->color >> 0) & 0x3F) << 3);
            ge[i] = interpolateFactor(factor, 9, ((vertices[v[i2]]->color >> 6) & 0x3F) << 3, ((vertices[v[i2 + 1]]->color >> 6) & 0x3F) << 3);
            be[i] = interpolateFactor(factor, 9, ((vertices[v[i2]]->color >> 12) & 0x3F) << 3, ((vertices[v[i2 + 1]]->color >> 12) & 0x3F) << 3);

            // Interpolate the texture coordinates of a polygon edge using a factor
            // Interpolation is unsigned, so temporarily convert the signed values to unsigned
            se[i] = interpolateFactor(factor, 9, (int32_t)vertices[v[i2]]->s + 0xFFFF, (int32_t)vertices[v[i2 + 1]]->s + 0xFFFF) - 0xFFFF;
            te[i] = interpolateFactor(factor, 9, (int32_t)vertices[v[i2]]->t + 0xFFFF, (int32_t)vertices[v[i2 + 1]]->t + 0xFFFF) - 0xFFFF;
        }
    }

    // Keep track of shadow mask polygons
    if (polygon->mode == 3 && polygon->id == 0) { // Shadow mask polygon
        // Clear the stencil buffer at the start of a shadow mask polygon group
        if (!stencilClear[line]) {
            memset(&stencilBuffer[line * 256], 0, 256 << resShift);
            stencilClear[line] = true;
        }
    }
    else {
        // End a shadow mask polygon group
        stencilClear[line] = false;
    }

    // Increment the right bound not only for drawing, but for interpolation across the scanline as well
    // This seems to give results accurate to hardware
    uint32_t x1e = x1, x4e = ++x4;

    // Set special bounds that hide some edges for opaque pixels with no edge effects
    if (polygon->alpha != 0 && !(disp3DCnt & (BIT(4) | BIT(5)))) {
        if (hideLeft) x1e = x2 + 1;
        if (hideRight) x4e = x3;
        if (!(hideLeft && hideRight) && x4e <= x1e)
            x4e = x1e + 1;
    }

    // Because edge traversal doesn't consider equal values to be intersecting, it skips horizontal edges
    // Instead, simply consider the entire span across the top and bottom of a polygon to be an edge
    bool horizontal = (line == polygonTop[polygonIndex] || line == polygonBot[polygonIndex] - 1);

    int lastS = 0xFFFF, lastT = 0xFFFF;
    uint32_t texel;

    // One reciprocal of the span width for every per-pixel linear interpolation (x1 .. x4)
    RecipU32 rs = spanRecip(x1, x4);

    // Draw a line segment
    for (uint32_t x = x1; x < x4; x++) {
        // Skip the polygon interior for wireframe polygons
        if (!horizontal && polygon->alpha == 0 && x == x2 + 1 && x3 > x2)
            x = x3;

        // Invalid viewports can cause out-of-bounds vertices, so only draw within bounds
        if (x >= (256 << resShift))
            break;

        bool layer = 0;
        int i = line * 256 + x;

        // Calculate the interpolation factor with a precision of 8 bits for polygon fills
        uint32_t factor;
        if (we[0] == we[1] && !(we[0] & 0x7F)) // Linear fallback
            factor = -1;
        else if (x <= x1) // Clamp min
            factor = 0;
        else if (x >= x4) // Clamp max
            factor = (1 << 8);
        else if (resShift && ((x - x1) >> 8)) // 64-bit for upscaling
            factor = (uint64_t(we[0] * (x - x1)) << 8) / (we[1] * (x4 - x) + we[0] * (x - x1));
        else // 32-bit (exact_div.h: the same quotient without libgcc's division loop)
            factor = udivVar((we[0] * (x - x1)) << 8, we[1] * (x4 - x) + we[0] * (x - x1));

        // Calculate the depth value of the current pixel
        int32_t depth;
        if (polygon->wBuffer) {
            depth = (factor == -1) ? interpolateLinear(we[0], we[1], x1, x, x4, rs) :
                interpolateFactor(factor, 8, we[0], we[1]);
            if (polygon->wShift > 0)
                depth = (int32_t)((uint32_t)depth << polygon->wShift);
            else if (polygon->wShift < 0)
                depth >>= -polygon->wShift;
        }
        else {
            depth = interpolateLinear(ze[0], ze[1], x1, x, x4, rs);
        }

        // Depth test the pixel on the front layer, and on the back layer if under an anti-aliased edge
        bool depthPass[2];
        if (polygon->depthTestEqual) {
            uint32_t margin = (polygon->wBuffer ? 0xFF : 0x200);
            depthPass[0] = (depthBuffer[0][i] >= depth - margin && depthBuffer[0][i] <= depth + margin);
            depthPass[1] = (disp3DCnt & BIT(4)) && (attribBuffer[0][i] & BIT(14)) &&
                (depthBuffer[1][i] >= depth - margin && depthBuffer[1][i] <= depth + margin);
        }
        else {
            depthPass[0] = (depthBuffer[0][i] > depth);
            depthPass[1] = (disp3DCnt & BIT(4)) && (attribBuffer[0][i] & BIT(14)) && (depthBuffer[1][i] > depth);
        }

        // Check if the pixel should be drawn
        if (polygon->mode == 3) { // Shadow
            if (polygon->id == 0) { // Mask
                // Don't render shadow mask pixels, but set a stencil buffer bit for ones that fail the depth test
                if (!depthPass[0]) stencilBuffer[i] |= BIT(0);
                if (!depthPass[1]) stencilBuffer[i] |= BIT(1);
                continue;
            }
            else if (!depthPass[0] || !(stencilBuffer[i] & BIT(0)) || (attribBuffer[0][i] & 0x3F) == polygon->id) {
                // Only render non-mask shadow pixels if the stencil bit is set and the old pixel's polygon ID differs
                if (!depthPass[1] || !(stencilBuffer[i] & BIT(1)) || (attribBuffer[1][i] & 0x3F) == polygon->id)
                    continue;

                // Draw the pixel on the back layer
                layer = 1;
            }
        }
        else if (!depthPass[0]) {
            // Only render normal pixels if the depth test passes
            if (!depthPass[1])
                continue;

            // Draw the pixel on the back layer
            layer = 1;
        }

        // Interpolate the vertex color at the current pixel
        uint32_t rv, gv, bv;
        if (factor == -1) {
            rv = interpolateLinear(re[0], re[1], x1, x, x4, rs) >> 3;
            gv = interpolateLinear(ge[0], ge[1], x1, x, x4, rs) >> 3;
            bv = interpolateLinear(be[0], be[1], x1, x, x4, rs) >> 3;
        }
        else {
            rv = interpolateFactor(factor, 8, re[0], re[1]) >> 3;
            gv = interpolateFactor(factor, 8, ge[0], ge[1]) >> 3;
            bv = interpolateFactor(factor, 8, be[0], be[1]) >> 3;
        }
        uint32_t color = ((polygon->alpha ? polygon->alpha : 0x3F) << 18) | (bv << 12) | (gv << 6) | rv;

        // Blend the texture with the vertex color
        if (polygon->textureFmt != 0) {
            // Interpolate the texture coordinates at the current pixel
            int s, t;
            if (factor == -1) {
                s = (int)(interpolateLinear(se[0] + 0xFFFF, se[1] + 0xFFFF, x1, x, x4, rs) - 0xFFFF) >> 4;
                t = (int)(interpolateLinear(te[0] + 0xFFFF, te[1] + 0xFFFF, x1, x, x4, rs) - 0xFFFF) >> 4;
            }
            else {
                s = (int)(interpolateFactor(factor, 8, se[0] + 0xFFFF, se[1] + 0xFFFF) - 0xFFFF) >> 4;
                t = (int)(interpolateFactor(factor, 8, te[0] + 0xFFFF, te[1] + 0xFFFF) - 0xFFFF) >> 4;
            }

            // Read a new texel from the texture if the coordinates changed
            if (s != lastS || t != lastT) {
                lastS = s; lastT = t;
                texel = readTexture(polygon, s, t);
            }

            // Apply texture blending
            // These formulas are a translation of the pseudocode from GBATEK to C++
            switch (polygon->mode) {
            case 0: { // Modulation
                uint8_t r = ((((texel >> 0) & 0x3F) + 1) * (((color >> 0) & 0x3F) + 1) - 1) / 64;
                uint8_t g = ((((texel >> 6) & 0x3F) + 1) * (((color >> 6) & 0x3F) + 1) - 1) / 64;
                uint8_t b = ((((texel >> 12) & 0x3F) + 1) * (((color >> 12) & 0x3F) + 1) - 1) / 64;
                uint8_t a = ((((texel >> 18) & 0x3F) + 1) * (((color >> 18) & 0x3F) + 1) - 1) / 64;
                color = (a << 18) | (b << 12) | (g << 6) | r;
                break;
            }

            case 1: // Decal
            case 3: { // Shadow
                uint8_t at = ((texel >> 18) & 0x3F);
                uint8_t r = (((texel >> 0) & 0x3F) * at + ((color >> 0) & 0x3F) * (63 - at)) / 64;
                uint8_t g = (((texel >> 6) & 0x3F) * at + ((color >> 6) & 0x3F) * (63 - at)) / 64;
                uint8_t b = (((texel >> 12) & 0x3F) * at + ((color >> 12) & 0x3F) * (63 - at)) / 64;
                uint8_t a = ((color >> 18) & 0x3F);
                color = (a << 18) | (b << 12) | (g << 6) | r;
                break;
            }

            case 2: { // Toon/Highlight
                uint32_t toon = rgba5ToRgba6(toonTable[(color & 0x3F) / 2]);
                uint8_t r, g, b;

                if (disp3DCnt & BIT(1)) { // Highlight
                    r = ((((texel >> 0) & 0x3F) + 1) * (((color >> 0) & 0x3F) + 1) - 1) / 64;
                    g = ((((texel >> 6) & 0x3F) + 1) * (((color >> 6) & 0x3F) + 1) - 1) / 64;
                    b = ((((texel >> 12) & 0x3F) + 1) * (((color >> 12) & 0x3F) + 1) - 1) / 64;
                    r += ((toon >> 0) & 0x3F); if (r > 63) r = 63;
                    g += ((toon >> 6) & 0x3F); if (g > 63) g = 63;
                    b += ((toon >> 12) & 0x3F); if (b > 63) b = 63;
                }
                else { // Toon
                    r = ((((texel >> 0) & 0x3F) + 1) * (((toon >> 0) & 0x3F) + 1) - 1) / 64;
                    g = ((((texel >> 6) & 0x3F) + 1) * (((toon >> 6) & 0x3F) + 1) - 1) / 64;
                    b = ((((texel >> 12) & 0x3F) + 1) * (((toon >> 12) & 0x3F) + 1) - 1) / 64;
                }

                uint8_t a = ((((texel >> 18) & 0x3F) + 1) * (((color >> 18) & 0x3F) + 1) - 1) / 64;
                color = (a << 18) | (b << 12) | (g << 6) | r;
                break;
            }}
        }
        else if (polygon->mode == 2) { // Toon/Highlight (no texture)
            uint32_t toon = rgba5ToRgba6(toonTable[(color & 0x3F) / 2]);
            uint8_t r, g, b;

            if (disp3DCnt & BIT(1)) { // Highlight
                r = ((color >> 0) & 0x3F) + ((toon >> 0) & 0x3F); if (r > 63) r = 63;
                g = ((color >> 6) & 0x3F) + ((toon >> 6) & 0x3F); if (g > 63) g = 63;
                b = ((color >> 12) & 0x3F) + ((toon >> 12) & 0x3F); if (b > 63) b = 63;
            }
            else { // Toon
                r = ((toon >> 0) & 0x3F);
                g = ((toon >> 6) & 0x3F);
                b = ((toon >> 12) & 0x3F);
            }

            color = (color & 0xFC0000) | (b << 12) | (g << 6) | r;
        }

        // Skip fully transparent pixels, and hidden edge pixels if the pixel is opaque or blending is disabled
        if (!(color & 0xFC0000) || ((x < x1e || x >= x4e) && ((color >> 18) == 0x3F || !(disp3DCnt & BIT(3)))))
            continue;

        // Draw a pixel, marked with an extra bit as an indicator for 2D blending
        if ((color >> 18) == 0x3F) { // Opaque
            uint8_t edgeAlpha = 0x3F;
            bool edge = (x <= x2 || x >= x3 || horizontal);

            // Push the previous pixel to the back layer if drawing a front anti-aliased edge pixel
            if ((disp3DCnt & BIT(4)) && layer == 0 && edge) {
                framebuffer[1][i] = framebuffer[0][i];
                depthBuffer[1][i] = depthBuffer[0][i];
                attribBuffer[1][i] = attribBuffer[0][i];

                // Set the pixel transparency for anti-aliasing
                if (x <= x2)
                    edgeAlpha = interpolateLinear(x1a, x2a, x1, x, x2);
                else if (x >= x3)
                    edgeAlpha = interpolateLinear(x3a, x4a, x3, x, x4);
            }

            framebuffer[layer][i] = BIT(26) | color;
            depthBuffer[layer][i] = depth;
            attribBuffer[layer][i] = (attribBuffer[layer][i] & 0x0FC0) | (edgeAlpha << 15) |
                (edge << 14) | (polygon->fog << 13) | polygon->id;
        }
        else if (!(attribBuffer[layer][i] & BIT(12)) || ((attribBuffer[layer][i] >> 6) & 0x3F) != polygon->id) { // Transparent
            // Transparent pixels are only drawn if the old pixel isn't transparent or the polygon ID differs
            framebuffer[layer][i] = BIT(26) | (((disp3DCnt & BIT(3)) && (framebuffer[layer][i] & 0xFC0000)) ?
                interpolateColor(framebuffer[layer][i], color, 0, color >> 18, 63) : color);
            if (polygon->transNewDepth) depthBuffer[layer][i] = depth;
            attribBuffer[layer][i] = (attribBuffer[layer][i] & (0x1FC03F | (polygon->fog << 13))) | BIT(12) | (polygon->id << 6);

            // Blend with the back layer as well if drawing over a front anti-aliased edge pixel
            if ((disp3DCnt & BIT(4)) && layer == 0 && (attribBuffer[0][i] & BIT(14))) {
                framebuffer[1][i] = BIT(26) | (((disp3DCnt & BIT(3)) && (framebuffer[1][i] & 0xFC0000)) ?
                    interpolateColor(framebuffer[1][i], color, 0, color >> 18, 63) : color);
                if (polygon->transNewDepth) depthBuffer[1][i] = depth;
                attribBuffer[1][i] = (attribBuffer[1][i] & (0x1FC03F | (polygon->fog << 13))) | BIT(12) | (polygon->id << 6);
            }
        }
    }
}

void Gpu3DRenderer::writeDisp3DCnt(uint16_t mask, uint16_t value) {
    // If any of the error bits are set, acknowledge the errors by clearing them
    if (value & BIT(12)) disp3DCnt &= ~BIT(12);
    if (value & BIT(13)) disp3DCnt &= ~BIT(13);

    // Write to the DISP3DCNT register and invalidate the 3D if a parameter changed
    mask &= 0x4FFF;
    if ((value & mask) == (disp3DCnt & mask)) return;
    disp3DCnt = (disp3DCnt & ~mask) | (value & mask);
    regGen[0]++;
    core->gpu.invalidate3D();
}

void Gpu3DRenderer::writeEdgeColor(int index, uint16_t mask, uint16_t value) {
    // Write to one of the EDGE_COLOR registers and invalidate the 3D if a parameter changed
    mask &= 0x7FFF;
    if ((value & mask) == (edgeColor[index] & mask)) return;
    edgeColor[index] = (edgeColor[index] & ~mask) | (value & mask);
    regGen[3]++;
    core->gpu.invalidate3D();
}

void Gpu3DRenderer::writeClearColor(uint32_t mask, uint32_t value) {
    // Write to the CLEAR_COLOR register and invalidate the 3D if a parameter changed
    mask &= 0x3F1FFFFF;
    if ((value & mask) == (clearColor & mask)) return;
    clearColor = (clearColor & ~mask) | (value & mask);
    regGen[0]++;
    core->gpu.invalidate3D();
}

void Gpu3DRenderer::writeClearDepth(uint16_t mask, uint16_t value) {
    // Write to the CLEAR_DEPTH register and invalidate the 3D if a parameter changed
    mask &= 0x7FFF;
    if ((value & mask) == (clearDepth & mask)) return;
    clearDepth = (clearDepth & ~mask) | (value & mask);
    regGen[0]++;
    core->gpu.invalidate3D();
}

void Gpu3DRenderer::writeToonTable(int index, uint16_t mask, uint16_t value) {
    // Write to one of the TOON_TABLE registers and invalidate the 3D if a parameter changed
    mask &= 0x7FFF;
    if ((value & mask) == (toonTable[index] & mask)) return;
    toonTable[index] = (toonTable[index] & ~mask) | (value & mask);
    regGen[1]++;
    core->gpu.invalidate3D();
}

void Gpu3DRenderer::writeFogColor(uint32_t mask, uint32_t value) {
    // Write to the FOG_COLOR register and invalidate the 3D if a parameter changed
    mask &= 0x001F7FFF;
    if ((value & mask) == (fogColor & mask)) return;
    fogColor = (fogColor & ~mask) | (value & mask);
    regGen[2]++;
    core->gpu.invalidate3D();
}

void Gpu3DRenderer::writeFogOffset(uint16_t mask, uint16_t value) {
    // Write to the FOG_OFFSET register and invalidate the 3D if a parameter changed
    mask &= 0x7FFF;
    if ((value & mask) == (fogOffset & mask)) return;
    fogOffset = (fogOffset & ~mask) | (value & mask);
    regGen[2]++;
    core->gpu.invalidate3D();
}

void Gpu3DRenderer::writeFogTable(int index, uint8_t value) {
    // Write to one of the FOG_TABLE registers and invalidate the 3D if a parameter changed
    if ((value & 0x7F) == (fogTable[index] & 0x7F)) return;
    fogTable[index] = value & 0x7F;
    regGen[2]++;
    core->gpu.invalidate3D();
}

#ifdef R3D_CHECK
// ---- the dual-render check (make pc R3D=check; TESTING.md "r3d check build") ----------------------------------
// Every 3D line is drawn by NooDS (into this class's arrays, which the 2D engine reads) and by r3d (into chk*).
// Both start from the same state; any difference in colour, depth, attributes or stencil (both layers) is reported
// with the first polygon after which the two differ, and r3d's line is then reset to NooDS's.
static int r3dReportLeft = 200;

int Gpu3DRenderer::compareLine(int line, bool report, int poly) {
    int diffs = 0;
    int o = line * 256;
    for (int l = 0; l < 2; l++) {
        for (int x = 0; x < 256; x++) {
            int i = o + x, j = l * 256 * 192 + i;
            const char *what = nullptr;
            uint32_t a = 0, b = 0;
            if (framebuffer[l][i] != chkFb[j]) { what = "color"; a = framebuffer[l][i]; b = chkFb[j]; }
            else if (depthBuffer[l][i] != chkDepth[j]) { what = "depth"; a = depthBuffer[l][i]; b = chkDepth[j]; }
            else if (attribBuffer[l][i] != chkAttr[j]) { what = "attr"; a = attribBuffer[l][i]; b = chkAttr[j]; }
            else if (l == 0 && stencilBuffer[i] != chkStencil[i]) { what = "stencil"; a = stencilBuffer[i]; b = chkStencil[i]; }
            if (!what) continue;
            diffs++;
            if (report && r3dReportLeft > 0) {
                r3dReportLeft--;
                fprintf(stderr, "r3d-diff frame=%u line=%d x=%d layer=%d %s noods=0x%08X r3d=0x%08X DISP3DCNT=0x%04X",
                    core->gpu.videoStats().frames, line, x, l, what, a, b, disp3DCnt);
                if (poly >= 0) {
                    _Polygon *p = &core->gpu3D.polygonsOut[poly];
                    fprintf(stderr, " poly=%d fmt=%d mode=%d alpha=%d id=%d wbuf=%d wshift=%d eq=%d fog=%d tnd=%d tex=0x%X pal=0x%X"
                        " size=%dx%d rep=%d%d flip=%d%d t0=%d n=%d", poly, p->textureFmt, p->mode, p->alpha, p->id,
                        p->wBuffer, p->wShift, p->depthTestEqual, p->fog, p->transNewDepth, p->textureAddr,
                        p->paletteAddr, p->sizeS, p->sizeT, p->repeatS, p->repeatT, p->flipS, p->flipT,
                        p->transparent0, p->size);
                }
                fprintf(stderr, "\n");
            }
        }
    }
    if (stencilClear[line] != (bool)chkStencilClear[line]) {
        diffs++;
        if (report && r3dReportLeft > 0) {
            r3dReportLeft--;
            fprintf(stderr, "r3d-diff frame=%u line=%d stencilClear noods=%d r3d=%d poly=%d\n",
                core->gpu.videoStats().frames, line, stencilClear[line], chkStencilClear[line], poly);
        }
    }
    return diffs;
}

void Gpu3DRenderer::checkLine(int line) {
    // Snapshot NooDS's state of this line (layer 1 and the stencil carry over from earlier frames)
    static uint32_t sFb[2][256], sAt[2][256]; static int32_t sDp[2][256]; static uint8_t sSt[256]; static bool sSc;
    int o = line * 256;
    for (int l = 0; l < 2; l++) {
        memcpy(sFb[l], &framebuffer[l][o], 1024); memcpy(sDp[l], &depthBuffer[l][o], 1024); memcpy(sAt[l], &attribBuffer[l][o], 1024);
    }
    memcpy(sSt, &stencilBuffer[o], 256); sSc = stencilClear[line];
    auto restore = [&]() {
        for (int l = 0; l < 2; l++) {
            memcpy(&framebuffer[l][o], sFb[l], 1024); memcpy(&depthBuffer[l][o], sDp[l], 1024); memcpy(&attribBuffer[l][o], sAt[l], 1024);
            memcpy(&chkFb[l * 256 * 192 + o], sFb[l], 1024); memcpy(&chkDepth[l * 256 * 192 + o], sDp[l], 1024);
            memcpy(&chkAttr[l * 256 * 192 + o], sAt[l], 1024);
        }
        memcpy(&stencilBuffer[o], sSt, 256); memcpy(&chkStencil[o], sSt, 256);
        stencilClear[line] = sSc; chkStencilClear[line] = sSc;
    };
    restore(); // r3d starts from NooDS's state
    drawScanlineNoods(line);
    r3d_clear_line(&r3d, line);
    for (int k = 0; k < lineCount; k++) r3d_draw_polygon(&r3d, line, lineList[k]);
    checkStats.lines++;
    int d = compareLine(line, false, -1);
    if (!d) return;
    checkStats.linesDiff++;
    checkStats.pixelsDiff += d;
    // Find the first polygon after which the two differ, report its pixels
    restore();
    drawScanlineNoods(line); // for its clear only: redo the clear on both, then polygon by polygon
    restore();
    {
        int nc = lineCount; lineCount = 0; drawScanlineNoods(line); lineCount = nc;
    }
    r3d_clear_line(&r3d, line);
    bool found = false;
    if (compareLine(line, false, -1)) { compareLine(line, true, -1); found = true; }
    for (int k = 0; k < lineCount && !found; k++) {
        drawPolygon(line, lineList[k]);
        r3d_draw_polygon(&r3d, line, lineList[k]);
        if (compareLine(line, false, lineList[k])) { compareLine(line, true, lineList[k]); found = true; }
    }
    // Continue from NooDS's result
    restore();
    drawScanlineNoods(line);
    for (int l = 0; l < 2; l++) {
        memcpy(&chkFb[l * 256 * 192 + o], &framebuffer[l][o], 1024); memcpy(&chkDepth[l * 256 * 192 + o], &depthBuffer[l][o], 1024);
        memcpy(&chkAttr[l * 256 * 192 + o], &attribBuffer[l][o], 1024);
    }
    memcpy(&chkStencil[o], &stencilBuffer[o], 256); chkStencilClear[line] = stencilClear[line];
}

void Gpu3DRenderer::checkFinish(int line) {
    // The finish pass reads lines line-1..line+1 and changes line `line` (both layers): run both and compare
    finishScanlineNoods(line);
    r3d_finish_line(&r3d, line);
    int d = compareLine(line, false, -1);
    if (!d) return;
    checkStats.finishDiff += d;
    if (r3dReportLeft > 0) fprintf(stderr, "r3d-diff in the finish pass:\n");
    compareLine(line, true, -1);
    int o = line * 256;
    for (int l = 0; l < 2; l++) {
        memcpy(&chkFb[l * 256 * 192 + o], &framebuffer[l][o], 1024); memcpy(&chkDepth[l * 256 * 192 + o], &depthBuffer[l][o], 1024);
        memcpy(&chkAttr[l * 256 * 192 + o], &attribBuffer[l][o], 1024);
    }
}
#endif

// ---- tests/suites/r3d: NooDS's raster (a) against r3d (b) on polygon lists made by the test, over a zeroed Core ----
void Gpu3DRenderer::testRegs(uint16_t d3, const uint16_t *edge, uint32_t clear, uint16_t clearD, uint32_t fogC,
    uint16_t fogO, const uint8_t *fogT, const uint16_t *toonT) {
    disp3DCnt = d3; clearColor = clear; clearDepth = clearD; fogColor = fogC; fogOffset = fogO;
    memcpy(edgeColor, edge, sizeof(edgeColor)); memcpy(fogTable, fogT, sizeof(fogTable)); memcpy(toonTable, toonT, sizeof(toonTable));
}

int Gpu3DRenderer::testFrame(Gpu3DRenderer *a, Gpu3DRenderer *b, char *msg, int msgLen) {
    // Both draw the frame the way gpu.cpp asks for it (drawScanline 0..191); after each call every line so far is
    // compared (colour, depth, attributes of both layers, stencil). Returns the number of differing values
    int diffs = 0;
    msg[0] = 0;
    for (int line = 0; line < 192; line++) {
        a->drawScanline(line);
        b->drawScanline(line);
        int hi = line, lo = line > 0 ? line - 1 : 0;
        for (int l = 0; l < 2; l++) {
            for (int i = lo * 256; i < (hi + 1) * 256; i++) {
                const char *what = nullptr; uint32_t va = 0, vb = 0;
                if (a->framebuffer[l][i] != b->framebuffer[l][i]) { what = "color"; va = a->framebuffer[l][i]; vb = b->framebuffer[l][i]; }
                else if (a->depthBuffer[l][i] != b->depthBuffer[l][i]) { what = "depth"; va = a->depthBuffer[l][i]; vb = b->depthBuffer[l][i]; }
                else if (a->attribBuffer[l][i] != b->attribBuffer[l][i]) { what = "attr"; va = a->attribBuffer[l][i]; vb = b->attribBuffer[l][i]; }
                else if (l == 0 && a->stencilBuffer[i] != b->stencilBuffer[i]) { what = "stencil"; va = a->stencilBuffer[i]; vb = b->stencilBuffer[i]; }
                if (!what) continue;
                if (!diffs) snprintf(msg, msgLen, "after drawScanline(%d): line %d x %d layer %d %s noods 0x%08X r3d 0x%08X",
                    line, i / 256, i % 256, l, what, va, vb);
                diffs++;
            }
        }
        if (a->stencilClear[line] != b->stencilClear[line]) diffs++;
    }
    return diffs;
}

extern "C" {
struct r3d_test_env { Core *core; Gpu3DRenderer *a, *b; };

void *r3d_test_open(void) {
    r3d_test_env *e = new r3d_test_env;
    e->core = (Core*)calloc(1, sizeof(Core)); // only gpu3D's lists and memory's slot pointers are read
    e->a = new Gpu3DRenderer(e->core);
    e->b = new Gpu3DRenderer(e->core);
    e->a->noodsRaster = true;
    return e;
}

void r3d_test_close(void *h) {
    r3d_test_env *e = (r3d_test_env*)h;
    delete e->a; delete e->b; free(e->core); delete e;
}

void r3d_test_scene(void *h, r3d_poly *polys, int count, r3d_vertex *verts, uint8_t *const *tex, uint8_t *const *pal) {
    r3d_test_env *e = (r3d_test_env*)h;
    e->core->gpu3D.polygonsOut = reinterpret_cast<_Polygon*>(polys);
    e->core->gpu3D.verticesOut = reinterpret_cast<Vertex*>(verts);
    e->core->gpu3D.polygonCountOut = count;
    e->core->gpu3D.geomListGen++;
    for (int i = 0; i < 4; i++) e->core->memory.tex3D[i] = tex[i];
    for (int i = 0; i < 6; i++) e->core->memory.pal3D[i] = pal[i];
}

/* Remap a texture slot without changing the geometry list. */
void r3d_test_remap(void *h, int slot, uint8_t *vram) {
    r3d_test_env *e = (r3d_test_env *)h;
    e->core->memory.tex3D[slot] = vram;
    e->core->memory.mapGen++;
}

void r3d_test_regs(void *h, uint16_t d3, const uint16_t *edge, uint32_t clear, uint16_t clearD, uint32_t fogC,
    uint16_t fogO, const uint8_t *fogT, const uint16_t *toonT) {
    r3d_test_env *e = (r3d_test_env*)h;
    e->a->testRegs(d3, edge, clear, clearD, fogC, fogO, fogT, toonT);
    e->b->testRegs(d3, edge, clear, clearD, fogC, fogO, fogT, toonT);
}

void r3d_test_reset(void *h) {
    // Both renderers back to the same (zero) buffers: the back layer and the stencil carry over between frames
    r3d_test_env *e = (r3d_test_env*)h;
    Gpu3DRenderer *r[2] = { e->a, e->b };
    for (int k = 0; k < 2; k++) {
        memset(r[k]->framebuffer, 0, sizeof(r[k]->framebuffer)); memset(r[k]->depthBuffer, 0, sizeof(r[k]->depthBuffer));
        memset(r[k]->attribBuffer, 0, sizeof(r[k]->attribBuffer)); memset(r[k]->stencilBuffer, 0, sizeof(r[k]->stencilBuffer));
        memset(r[k]->stencilClear, 0, sizeof(r[k]->stencilClear));
        r3df_out_reset(&r[k]->fastOut);
        r[k]->fastValid = false;
    }
}

/* tests/suites/r3df: renderer a in mode modeA, b in modeB (R3D_MODE_*), both drawing through r3d (no NooDS raster) */
void *r3d_test_open_modes(int modeA, int modeB) {
    r3d_test_env *e = (r3d_test_env*)r3d_test_open();
    e->a->noodsRaster = false;
    e->a->modeOverride = modeA;
    e->b->modeOverride = modeB;
    return e;
}

/* draw the frame with both (drawScanline 0..191, as gpu.cpp asks for it) and hand out their colour layers */
void r3d_test_draw(void *h, const uint32_t **fa, const uint32_t **fb) {
    r3d_test_env *e = (r3d_test_env*)h;
    for (int line = 0; line < 192; line++) { e->a->drawScanline(line); e->b->drawScanline(line); }
    *fa = e->a->colorLayer();
    *fb = e->b->colorLayer();
}

/* tests/suites/r3df (r3d4): one renderer at a time, as gpu.cpp drives it: drawScanline(line) of renderer `which`
 * (0 = a, 1 = b), getLine(line) with its uniform flag (what the 2D engine and display capture read), a register write
 * after the batch (CLEAR_COLOR, as writeClearColor: bumps the generation the fast mode re-renders on), the mode */
void r3d_test_draw_line(void *h, int which, int line) {
    r3d_test_env *e = (r3d_test_env*)h;
    (which ? e->b : e->a)->drawScanline(line);
}
const uint32_t *r3d_test_get_line(void *h, int which, int line, int *uniform) {
    r3d_test_env *e = (r3d_test_env*)h;
    Gpu3DRenderer *r = which ? e->b : e->a;
    const uint32_t *p = r->getLine(line);
    if (uniform) *uniform = r->uniformLines()[line];
    return p;
}
void r3d_test_write_clear(void *h, int which, uint32_t value) {
    r3d_test_env *e = (r3d_test_env*)h;
    Gpu3DRenderer *r = which ? e->b : e->a;
    if ((value & 0x3F1FFFFF) == r->clearColor) return;
    r->clearColor = value & 0x3F1FFFFF;
    r->regGen[0]++;
}
void r3d_test_set_mode(void *h, int which, int mode) {
    r3d_test_env *e = (r3d_test_env*)h;
    (which ? e->b : e->a)->modeOverride = mode;
}
const uint32_t *r3d_test_layer(void *h, int which) {
    r3d_test_env *e = (r3d_test_env*)h;
    return (which ? e->b : e->a)->colorLayer();
}

int r3d_test_frame(void *h, char *msg, int msgLen) {
    r3d_test_env *e = (r3d_test_env*)h;
    return Gpu3DRenderer::testFrame(e->a, e->b, msg, msgLen);
}
}

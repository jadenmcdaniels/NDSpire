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

#pragma once

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <thread>

#include "exact_div.h"
#include "../../../video/r3d/r3d.h"
#include "../../../video/r3d/r3df.h"

class Core;
struct Vertex;
struct _Polygon;

class Gpu3DRenderer {
public:
    Gpu3DRenderer(Core *core);
    ~Gpu3DRenderer();

    void saveState(FILE *file);
    void loadState(FILE *file);

    // r3d4: the line after one the fast mode handled, with no register write since, needs nothing (drawFast would only
    // move lastFastLine: the batch drew the frame). Inline at the caller (gpu.cpp): out of line its code was cold at
    // every line. (The lists cannot be swapped in mid-frame: the swap is at line 192 and the 3D lines are drawn at
    // VCOUNT 215..143, so materialiseOut has nothing to do here.) Everything else: drawScanlineFull
    void drawScanline(int line) {
#ifndef R3D_CHECK
        if (canFastNoop(line)) {
            lastFastLine = line;
            return;
        }
#endif
        drawScanlineFull(line);
    }
    bool canFastNoop(int line) const {
#ifndef R3D_CHECK
        return line == lastFastLine + 1 && !noodsRaster && activeThreads == 0 &&
            (modeOverride >= 0 ? modeOverride : nds_r3d_mode) == R3D_MODE_FAST &&
            !((regGen[0] ^ batchRegGen[0]) | (regGen[1] ^ batchRegGen[1]) | (regGen[2] ^ batchRegGen[2]) | (regGen[3] ^ batchRegGen[3])) &&
            !(line == 191 && nds_r3d_watch);
#else
        (void)line; return false;
#endif
    }
    void advanceFastNoop(int line) { lastFastLine = line; }
    void drawScanlineFull(int line);
    uint32_t *getLine(int line);

    uint16_t readDisp3DCnt() { return disp3DCnt; }

    // Draw with NooDS's own drawPolygon/finishScanline instead of r3d (tests/suites/r3d's reference renderer)
    bool noodsRaster = false;
    // r3d mode for this renderer (-1: the global nds_r3d_mode; tests/suites/r3df sets 0/1/2 per renderer)
    int modeOverride = -1;
    // tests/suites/r3df, the headless layer3d dump: the whole colour layer (the fast mode's uniform lines written in)
    const uint32_t *colorLayer() { r3df_out_materialise(&fastOut, framebuffer[0]); return framebuffer[0]; }
    // r3d4: per line, 1 when getLine hands out the fast mode's uniform row (every word the same: no polygon drew on
    // the line); g2d reads it (g2d_engine.d3uni) to skip a 3D line that draws nothing
    const uint8_t *uniformLines() const { return fastOut.uni; }
    // Only the synchronous g2d batch understands this layout. No getLine during that batch.
    uint32_t *packedLayer() { return fastOut.palette && !activeThreads ? framebuffer[0] : nullptr; }
    const uint8_t *covLines() const { return fastOut.cov; }
    uint32_t frameGenVal() const { return frameGen; }
    void bumpFrameGen() { frameGen++; if (!frameGen) frameGen = 1; }
    // tests/suites/v2d: the lines with lines[l] != 0 handed out as the uniform row of `value` (as the fast mode does)
    void testUniform(uint32_t value, const uint8_t *lines) {
        if (fastOut.palette) r3df_out_unpack(&fastOut, framebuffer[0]);
        for (int x = 0; x < 256; x++) fastOut.row[x] = value;
        fastOut.u = value; fastOut.rowOk = 1;
        for (int l = 0; l < 192; l++) { fastOut.uni[l] = lines[l] != 0; fastOut.cov[l] = 0; }
        fastValid = false;
        bumpFrameGen();
    }
    // tests/suites/r3d (extern "C" wrappers r3d_test_* at the end of gpu_3d_renderer.cpp)
    friend struct V2DPaletteTest; friend struct R3dxVram; // (r3dx_vram.cpp)
    friend void r3d_test_reset(void *h);
    friend void r3d_test_write_clear(void *h, int which, uint32_t value);
    static int testFrame(Gpu3DRenderer *a, Gpu3DRenderer *b, char *msg, int msgLen);
    void testRegs(uint16_t d3, const uint16_t *edge, uint32_t clear, uint16_t clearD, uint32_t fogC, uint16_t fogO,
        const uint8_t *fogT, const uint16_t *toonT);

    void writeDisp3DCnt(uint16_t mask, uint16_t value);
    void writeEdgeColor(int index, uint16_t mask, uint16_t value);
    void writeClearColor(uint32_t mask, uint32_t value);
    void writeClearDepth(uint16_t mask, uint16_t value);
    void writeFogColor(uint32_t mask, uint32_t value);
    void writeFogOffset(uint16_t mask, uint16_t value);
    void writeFogTable(int index, uint8_t value);
    void writeToonTable(int index, uint16_t mask, uint16_t value);

private:
    Core *core;

    bool resShift = false;
    // Native 256x192 only (original: 256 * 192 * 4 for the hi-res mode). Both [2] layers stay: the back layer
    // is used by anti-aliasing and fog (gpu_3d_renderer.cpp finishScanline)
    // Each layer padded by R3D_PAD words (r3d, DEVNOTES "3D rasteriser (r3d)"): unpadded, the six arrays are 196,608
    // bytes apart, a multiple of the ARM926 data cache's 4 KB way, so a pixel's colour, depth and attributes of both
    // layers all fall in one 4-way set and evict each other. With 672 bytes more per layer they use six sets
    static const int R3D_PAD = 168;
    uint32_t framebuffer[2][256 * 192 + R3D_PAD] = {};
    int32_t depthBuffer[2][256 * 192 + R3D_PAD] = {};
    uint32_t attribBuffer[2][256 * 192 + R3D_PAD] = {};
    uint8_t stencilBuffer[256 * 192] = {};
    bool stencilClear[256 * 2] = {};

    int polygonTop[2048] = {};
    int polygonBot[2048] = {};

    // drawScanline1's polygon walk (M2): polygon indices sorted by top line (stable), rebuilt when line 0 recomputes
    // the bounds or the polygon count changes, and the indices of the polygons that reach the current line, kept in
    // index order (the order the original full walk drew them in)
    uint16_t polyOrder[2048] = {};
    uint16_t polyActive[2048] = {};
    int polyOrderCount = -1, polyOrderNext = 0, polyActiveCount = 0, polyOrderLine = 0;

    // r3d (src/video/r3d, DEVNOTES "3D rasteriser (r3d)"): the rasteriser every build draws with. NooDS's
    // drawPolygon/finishScanline stay for the R3D_CHECK build, which draws every line with both (NooDS into the
    // arrays above, r3d into a second set) and reports any difference
    r3d_ctx r3d = {};
    uint16_t lineList[2048] = {};
    int lineCount = 0;
    const void *r3dPolys = nullptr;
    // fast mode (r3df, DEVNOTES "3D rasteriser fast mode (r3df)"): the whole frame is drawn when its first line is
    // asked for; register writes after that bump regGen and the bands from the line asked for are drawn again
    uint32_t regGen[4] = {}, batchRegGen[4] = {}, batchMapGen = 0, batchUses = 0;
    uint32_t batchGeomGen = 0, batchCfg = 0;
    bool fastValid = false;
    uint32_t frameGen = 1;
    int lastFastLine = 192;
    bool boundsStale = false; // r3d4: polygonTop/Bot not made at line 0 (fast mode): computeBounds before an exact line
    void computeBounds();
    void drawFast(int line);
    // r3d4: the fast mode's colour layer state (src/video/r3d/r3df.h r3df_out): uniform lines are not in framebuffer[0]
    r3df_out fastOut = {};
    int r3dMode() const;
    void syncR3d();
    void buildLineList(int line);
#ifdef R3D_CHECK
public:
    struct CheckStats { uint64_t lines, linesDiff, pixelsDiff, finishDiff; };
    CheckStats checkStats = {};
private:
    uint32_t *chkFb = nullptr, *chkAttr = nullptr; int32_t *chkDepth = nullptr; uint8_t *chkStencil = nullptr;
    uint8_t chkStencilClear[384] = {};
    void checkLine(int line);
    void checkFinish(int line);
    int compareLine(int line, bool report, int poly);
#endif
#ifdef R3D_STATS
public:
    uint64_t statPix[R3D_K_COUNT] = {}, statSpans[R3D_K_COUNT] = {}, statFrames = 0;
    int statFrom = 0;
private:
    void dumpFrame(int line);
#endif

    uint8_t activeThreads = 0;
    std::vector<std::thread*> threads;
#ifdef NO_THREADS
    struct PlainAtomicInt {
        int v = 0;
        PlainAtomicInt(int x = 0): v(x) {}
        int load() const { return v; }
        void store(int x) { v = x; }
        int exchange(int x) { int old = v; v = x; return old; }
        operator int() const { return v; }
    };
    PlainAtomicInt ready[192 * 2];
#else
    std::atomic<int> ready[192 * 2];
#endif

    uint16_t disp3DCnt = 0;
    uint16_t edgeColor[8] = {};
    uint32_t clearColor = 0;
    uint16_t clearDepth = 0;
    uint32_t fogColor = 0;
    uint16_t fogOffset = 0;
    uint8_t fogTable[32] = {};
    uint16_t toonTable[32] = {};

    static uint32_t rgba5ToRgba6(uint32_t color);

    uint32_t *getLine1(int line);

    void drawThreaded(int thread);
    void drawScanline1(int line);
    void finishScanline(int line);

    uint8_t *getTexture(uint32_t address);
    uint8_t *getPalette(uint32_t address);

    static uint32_t interpolateLinear(uint32_t v1, uint32_t v2, uint32_t x1, uint32_t x, uint32_t x2);
    // The same with the division by (x2 - x1) done through a reciprocal made once per span or edge (r.d == x2 - x1
    // whenever x1 < x2; exact_div.h). Bit-identical to the plain one, including 32-bit wraparound of the product
    static uint32_t interpolateLinear(uint32_t v1, uint32_t v2, uint32_t x1, uint32_t x, uint32_t x2, const RecipU32 &r) {
        if (x <= x1) return v1;
        if (x >= x2) return v2;
        if (v1 <= v2)
            return v1 + r.div((v2 - v1) * (x - x1));
        else
            return v2 + r.div((v1 - v2) * (x2 - x));
    }
    static RecipU32 spanRecip(uint32_t x1, uint32_t x2) {
        RecipU32 r;
        if (x2 > x1) r.set(x2 - x1);
        return r;
    }
    static uint32_t interpolateLinRev(uint32_t v1, uint32_t v2, uint32_t x1, uint32_t x, uint32_t x2);
    static uint32_t interpolateFactor(uint32_t factor, uint32_t shift, uint32_t v1, uint32_t v2);
    static uint32_t interpolateColor(uint32_t c1, uint32_t c2, uint32_t x1, uint32_t x, uint32_t x2);

    uint32_t readTexture(_Polygon *polygon, int s, int t);
    void drawPolygon(int line, int polygonIndex);
    void drawScanlineNoods(int line);
    void finishScanlineNoods(int line);
};

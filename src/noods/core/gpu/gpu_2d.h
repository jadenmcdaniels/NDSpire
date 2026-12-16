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

#include <cstdint>
#include <cstdio>
#include "../../../video/g2d.h"

class Core;

class Gpu2D {
public:
    Gpu2D(Core *core, bool engine);
    void saveState(FILE *file);
    void loadState(FILE *file);

    void reloadRegisters();
    void updateWindows(int line) { // (ev1: inline; the scanline events call it every line)
        // Enable or disable vertical window areas at the set scanlines
        for (int i = 0; i < 2; i++) {
            if (line == winY2[i])
                winVFlag[i] = false;
            else if (line == winY1[i])
                winVFlag[i] = true;
        }
    }
    void drawGbaScanline(int line);
    void drawScanline(int line);       // g2d (src/video), or NooDS's own below: gpu_2d_g2d.cpp
    void drawScanlineNoods(int line);  // NooDS's renderer: the oracle of the check build and the fallback
    int g2dCheckLine(int line, int verbose, uint64_t frame); // both renderers, NooDS's kept: differing pixels
    int g2dD3Check(int line, int mode); // dec05 twod (tests/suites/v2d): g2d_d3_again against g2d_draw_line
    g2d_engine *g2dState() { return &g2d; }
    void g2dSync();                    // copy the registers into g2d (every line)
    int32_t readInternal(int i) { return i < 2 ? internalX[i] : internalY[i - 2]; }

    // Hidden-screen skip and frameskip (M2, Gpu::scanline256): skipScanline does what drawScanline does to the
    // state that outlives the line (affine internal registers; the object-window flag BIT(24) a later frame's
    // drawScanline reads back from the framebuffer) without drawing. It returns false, having done nothing,
    // when the line cannot be skipped (display mode 3 keeps the old framebuffer contents): draw it then.
    // noteDrawn records what a drawn line left in the framebuffer.
    bool skipScanline(int line) { // (ev1: inline from DISPCNT's skipPlan, the framebuffer part out of line)
        if (__builtin_expect(dueN != 0, 0)) flushDue();   // v2d3: due lines first (the advance below is theirs after)
        // Display mode 3 (main memory display) leaves the framebuffer line as it was: only drawing reproduces it
        uint32_t plan = skipPlan;
        if (plan & SKIP_MODE3) return false;

        // Advance the affine internal registers of the layers drawScanline would draw (drawAffine, drawExtended and
        // drawLarge add PB/PD at the end of every line they draw)
        if (plan & SKIP_BG2) { internalX[0] += bgPB[0]; internalY[0] += bgPD[0]; }
        if (plan & SKIP_BG3) { internalX[1] += bgPB[1]; internalY[1] += bgPD[1]; }

        // The framebuffer line (skipFramebuffer): only mode 0 or a line that may hold BIT(24) has anything to do
        if ((plan & SKIP_MODE0) || fbFlag24[line]) skipFramebuffer(line, (dispCnt >> 16) & 0x3);
        return true;
    }
    // ev1: what skipScanline does, from DISPCNT (updateSkipPlan at every DISPCNT change; not state)
    enum { SKIP_BG2 = 1, SKIP_BG3 = 2, SKIP_MODE0 = 4, SKIP_MODE3 = 8 };
    uint8_t skipPlan = SKIP_MODE0;
    bool skipPlanOk() { uint8_t p = skipPlan; updateSkipPlan(); bool ok = p == skipPlan; skipPlan = p; return ok; } // (tests)
    void updateSkipPlan() {
        uint32_t mode = (dispCnt >> 16) & 0x3, p = 0;
        switch (dispCnt & 0x7) {
        case 1: case 3: if (dispCnt & (1u << 11)) p |= SKIP_BG3; break;
        case 2: case 4: case 5: if (dispCnt & (1u << 11)) p |= SKIP_BG3; if (dispCnt & (1u << 10)) p |= SKIP_BG2; break;
        case 6: if (dispCnt & (1u << 10)) p |= SKIP_BG2; break;
        }
        if (mode == 0) p |= SKIP_MODE0;
        if (mode == 3) p |= SKIP_MODE3;
        skipPlan = (uint8_t)p;
    }
    bool skipScanlineIsNoop(int line) const { return !(dueN | skipPlan | fbFlag24[line]); }
    void skipScanlineOut(int line);
    void skipFramebuffer(int line, uint32_t mode);

    // v2d3 (DEVNOTES "2D lines drawn late"): a line's moment notes it due (lineDue) and the line is drawn later by
    // flushDue, in line order, with the state as it is then: everything a due line reads is flushed before it changes
    // (the register writes below, Memory::write's palette / VRAM / OAM hook and the VRAM TLB guard, the map changes,
    // the frame's end, state loads). The window Y flags are latched per line; the affine internal registers advance
    // inside the flush. now = draw at the moment (a display capture line: it reads this line's raw output).
    void lineDue(int line, bool now);
    bool canLineDueFast(int line) const {
#if defined(G2D_DEFER_CHECK)
        (void)line; return false;
#else
        return dueN != 0 && line == (int)(dueFrom + dueN);
#endif
    }
    void lineDueFast(int line) {
        dueWin[line] = (uint8_t)(winVFlag[0] | (winVFlag[1] << 1));
        dueN++;
    }
    // Stop just before a window changes. Neither flag needs to be updated in the run.
    uint32_t idleEnd(uint32_t first, uint32_t end, bool visible, bool draw) const {
        for (unsigned i = 0; i < 2; i++) {
            if (winY1[i] >= first && winY1[i] < end) end = winY1[i];
            if (winY2[i] >= first && winY2[i] < end) end = winY2[i];
        }
        if (visible && !draw) {
            if (dueN || skipPlan) return first;
            for (uint32_t v = first; v < end; v++) if (fbFlag24[v]) return v;
        }
        return end;
    }
    void idleDue(uint32_t first, uint32_t count) {
        __builtin_memset(dueWin + first, winVFlag[0] | (winVFlag[1] << 1), count);
        dueN += count;
    }
    void flushDue();
    void flushOwn(int cause);            // this engine's due lines (a register write): Memory::g2dDue kept right
    uint32_t *lateRow(int line);         // the row a late line is drawn into (gpu_2d_g2d.cpp)
    uint16_t dueCount() const { return dueN; }
    void invalidateFrameSnap() { frameSnap.valid = false; }
#if defined(G2D_DEFER_CHECK)
    void deferCheckMoment(int line);     // the proof build: the line drawn at its moment into copies
    void deferCheckLate(int line, const uint32_t *row);   // ... compared with its late draw (into row)
#endif
    void noteDrawn(int line) {
        // Mode 0 lines are white (BIT(24) set) unless master brightness rewrote them; mode 3 lines keep whatever
        // they held plus this line's object-window flags
        uint32_t mode = (dispCnt >> 16) & 0x3;
        uint32_t mbMode = (masterBright >> 14) & 0x3;
        bool bright = (mbMode == 1 || mbMode == 2) && (masterBright & 0x1F);
        fbFlag24[line] = (mode == 0 || mode == 3) && !bright;
    }

    uint32_t *getFramebuffer() { return framebuffer; }
    uint32_t *getRawLine() { return rawLine ? rawLine : layers[0]; } // or the framebuffer row g2d left identical to it

    uint32_t readDispCnt() { return dispCnt; }
    uint16_t readBgCnt(int bg) { return bgCnt[bg]; }
    uint16_t readWinIn() { return winIn; }
    uint16_t readWinOut() { return winOut; }
    uint16_t readBldCnt() { return bldCnt; }
    uint16_t readBldAlpha() { return bldAlpha; }
    uint16_t readMasterBright() { return masterBright; }

    void writeDispCnt(uint32_t mask, uint32_t value);
    void writeBgCnt(int bg, uint16_t mask, uint16_t value);
    void writeBgHOfs(int bg, uint16_t mask, uint16_t value);
    void writeBgVOfs(int bg, uint16_t mask, uint16_t value);
    void writeBgPA(int bg, uint16_t mask, uint16_t value);
    void writeBgPB(int bg, uint16_t mask, uint16_t value);
    void writeBgPC(int bg, uint16_t mask, uint16_t value);
    void writeBgPD(int bg, uint16_t mask, uint16_t value);
    void writeBgX(int bg, uint32_t mask, uint32_t value);
    void writeBgY(int bg, uint32_t mask, uint32_t value);
    void writeWinH(int win, uint16_t mask, uint16_t value);
    void writeWinV(int win, uint16_t mask, uint16_t value);
    void writeWinIn(uint16_t mask, uint16_t value);
    void writeWinOut(uint16_t mask, uint16_t value);
    void writeMosaic(uint16_t mask, uint16_t value);
    void writeBldCnt(uint16_t mask, uint16_t value);
    void writeBldAlpha(uint16_t mask, uint16_t value);
    void writeBldY(uint8_t value);
    void writeMasterBright(uint16_t mask, uint16_t value);

private:
    Core *core;
    bool engine;

    uint32_t bgVramAddr, objVramAddr;
    uint8_t *palette, *oam;
    uint8_t **extPalettes;

    uint32_t framebuffer[256 * 192] = {};
    alignas(4) uint8_t fbFlag24[192] = {}; // 1: the framebuffer line may hold BIT(24) (display mode 0 or 3 last), 0: it does not
    uint32_t layers[2][256] = {};
    int8_t priorities[2][256] = {};
    int8_t blendBits[2][256] = {};

    int internalX[2] = {};
    int internalY[2] = {};
    bool winHFlip[2] = {};
    bool winVFlag[2] = {};

    uint32_t dispCnt = 0;
    uint16_t bgCnt[4] = {};
    uint16_t bgHOfs[4] = {};
    uint16_t bgVOfs[4] = {};
    int16_t bgPA[2] = {};
    int16_t bgPB[2] = {};
    int16_t bgPC[2] = {};
    int16_t bgPD[2] = {};
    int32_t bgX[2] = {};
    int32_t bgY[2] = {};
    uint16_t winX1[2] = {};
    uint16_t winX2[2] = {};
    uint16_t winY1[2] = {};
    uint16_t winY2[2] = {};
    uint16_t winIn = 0;
    uint16_t winOut = 0;
    uint16_t bldCnt = 0;
    uint16_t mosaic = 0;
    uint16_t bldAlpha = 0;
    uint8_t bldY = 0;
    uint16_t masterBright = 0;

    g2d_engine g2d = {};
    uint16_t dueFrom = 0, dueN = 0; // v2d3: lines dueFrom .. dueFrom + dueN - 1 are due (not drawn yet)
    uint8_t dueWin[192] = {};       // their window Y flags at their moments (bit 0 WIN0, bit 1 WIN1)
    uint32_t *rawLine = nullptr; // null: layers[0] (not a pointer into this object: Core copies its Gpu2Ds)

    // Exact unchanged-frame 2D skip snapshot: when a full 192-line display-mode-1 scratch batch has identical
    // registers, VRAM/palette/OAM/map/3D generations, and window Y flags, the target RGB565 frameBuf already holds
    // the exact picture and needs no re-composition or RGB565 conversion.
    struct FrameSnap {
        bool valid;
        int8_t screen;
        uint8_t bldY;
        uint8_t winHFlip[2];
        uint32_t dispCnt;
        uint16_t bgCnt[4], bgHOfs[4], bgVOfs[4];
        int16_t bgPA[2], bgPB[2], bgPC[2], bgPD[2];
        int32_t internalX[2], internalY[2];
        uint16_t winX1[2], winX2[2];
        uint16_t winIn, winOut, bldCnt, bldAlpha, mosaic, masterBright;
        uint32_t palGen, oamGen, mapGen, vramWriteGen, d3Gen;
        uint8_t dueWin[192];
    };
    FrameSnap frameSnap = {};

    static uint32_t rgb5ToRgb6(uint32_t color);

    void drawBgPixel(int bg, int line, int x, uint32_t pixel);
    void drawObjPixel(int line, int x, uint32_t pixel, int8_t priority);

    template <bool gbaMode> void drawText(int bg, int line);
    template <bool gbaMode> void drawAffine(int bg, int line);
    void drawExtended(int bg, int line);
    void drawExtendedGba(int bg, int line);
    void drawLarge(int bg, int line);
    template <bool gbaMode> void drawObjects(int line, bool window);
};

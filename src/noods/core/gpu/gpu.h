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
#include <thread>
#include <mutex>
#include <queue>

#include "../defines.h"

class Core;

// dec05 twod (DEVNOTES "The picture turned straight into the LCD buffer"; devices.h nds_core_set_turn): with out565 and
// no sink, in a frame that shows one screen only, that screen's picture goes to the frontend's target as it is drawn,
// turned for a portrait panel: pixel (x, y) at want[s][x * pitch[s] - y] (pitch even, want[s] - 1 4-byte aligned: two
// lines a word, g2d_turn2). Read at the next frame's line 0 (at); no 256 x 192 picture is written for that screen.
// Gpu::turnStateOf(s) after the frame: TURNED (all 192 lines are in the target), TURN_SAME (nothing written: the
// picture is the one last handed out for s, turned), or 0 (no picture handed out turned: frame565Of(s) as without a
// target (an unchanged frame whose picture frameBuf holds), or nothing: not drawn, or not complete, and what was
// written must not be shown). Emulated state never depends on any of it. It lives at the end of the Core
// (Core::gpuTurn), so that no other member of the Core moves: the code of the hot stretch depends on their offsets.
struct GpuTurn {
    uint16_t *want[2] = {};        // the frontend's targets (nds_core_set_turn)
    uint32_t pitch[2] = {};
    uint16_t *at[2] = {};          // this frame's (latched at line 0)
    uint32_t atPitch[2] = {};
    const uint32_t *held[2] = {};  // per engine: the even row waiting for its odd line
    int8_t owner[2] = { -1, -1 };  // engine whose whole frame (its frameSnap) is the turned picture last handed out for s
    uint8_t claim[2] = {};         // per engine: this frame went into the target whole (markFrameBufOwner)
    uint8_t skipped[2] = {};       // per engine: the frame skipped (frameSnap): 1 = TURN_SAME, 2 = frameBuf holds it
    uint8_t state[2] = {};         // per screen: the frame end's answer
    uint32_t turns = 0;            // pictures handed out turned
    // The rows a late line of engine e is composed in while turning: the even line's row must outlive the odd line's
    // composition (they are turned together), and an engine's held row the other engine's lines: one per engine and
    // line parity
    uint32_t rows[2][2][256] = {};
    // DEVNOTES "A 3D line again" (Gpu2D::flushDue): per engine, the lines of the frame Gpu2D::frameSnap describes whose
    // row was the 3D line itself (g2d_draw_line's 3), and the lines decided again that way (not state)
    uint32_t d3Lines[2][6] = {};
    uint32_t d3Again = 0;
    // dec09-2dcache: per-engine 2D VRAM/ExtPal mapping generation (ignores 3D texture/palette/LCDC-only remaps)
    uint32_t vram2dMapGen[2] = {};
};

class Gpu {
public:
    Gpu(Core *core);
    ~Gpu();

    void saveState(FILE *file);
    void loadState(FILE *file);

    bool takeFrame(const uint32_t *out[2]);

    // draw5 (DEVNOTES "The picture as RGB565"; out565, from nds_out565 at construction): the shown screens leave the
    // core as RGB565. Every drawn line of an engine that a shown screen takes (routed per line with
    // POWCNT1's swap) is converted when it is drawn (g2d_row565: the frontend's formula) while its row is still in
    // the data cache; a line drawn late (v2d3's due lines) is composed in a scratch row (scratchRowFor), not in the 196 KB framebuffer.
    // Without a sink the lines go into the screen's 256 x 192 picture (frame565Of; the framebuffer copy at line 192
    // is not made, takeFrame's pointers are null); with one (stripFn, nds_core_set_strips) they go out in strips of
    // STRIP_LINES lines and the frame only says which screens came that way (frameStripsMask). Emulated state does
    // not depend on any of it.
    typedef void (*StripFn)(int screen, int y, int lines, const uint16_t *pix);
    bool out565 = false;
    StripFn stripFn = nullptr;
#line 86 // (issue #115: the line pgo/ knows what follows by)
    const uint16_t *frame565Of(int s) const { return frame565[s]; } // valid like takeFrame's pointers
    uint32_t frame565GenOf(int s) const { return frame565Gen[s]; }  // monotonic gen bumped only when frameBuf[s] changes
    uint32_t frameStripsMask() const { return frameStrips; }
    bool rowScratch(int e) const { return stripScreen[e] >= 0; }
    // (with a turn target the picture last handed out may be the turned one: the frame end then says TURN_SAME;
    // core.h defines the helpers that read Core::gpuTurn)
    inline bool canSkipFullFrame(int e) const;
    bool canRecordFullFrame(int e) const {
        return out565 && !stripFn && stripScreen[e] >= 0 && stripNext[e] == 0;
    }
    int stripScreenOf(int e) const { return stripScreen[e]; }
    // (skipped: 1 = the turned picture last handed out is this frame's, TURN_SAME; 2 = frameBuf[s] holds it: handed
    // out as frame565 as without a target)
    inline void skipStripFrame(int e);
    inline void markFrameBufOwner(int e);
    void stripLine(int e, int line, const uint32_t *row);
    inline bool stripBatchTarget(int e, int y_from, uint16_t *&fb565, uint16_t *&turn_at, int &turn_pitch_bytes) const;
    void stripBatchDone(int e, int y_from, int n);
    // The row a late line of engine e is composed in (Gpu2D::lateRow): with a turn target GpuTurn::rows, otherwise the
    // one row of before (draw5), shared
    inline uint32_t *scratchRowFor(int e, int line);
    uint32_t scratchRow[256] = {};

    // dec05 twod: the turn (GpuTurn above)
    enum { TURN_SAME = 1, TURNED = 2 };
    inline uint8_t turnStateOf(int s) const;
    void turnKeep(int e);   // a batch of engine e ends: a held row that can change before the next line is copied
    bool stripFirst(int e, int line, const uint32_t *row); // stripLine's line 0, or any line with a turn target
    void turnLine(int e, int line, const uint32_t *row);   // stripLine's line when the screen has a turn target
    void turnLatch();                                      // line 0: this frame's targets
    bool turnEnd(int s, int e);                            // the frame end of shown screen s
    uint32_t strips565 = 0, swapped565 = 0; // strips sent; frames whose screens were sent as latched after a swap

    // Hidden-screen skip and frameskip (M2; fe_api.h nds_core_set_shown/set_render). shown: bit 0 top screen,
    // bit 1 bottom; render 0 draws nothing. Read at the next frame's start (line 215 for 3D, line 0 for 2D).
    // A screen not drawn comes out of takeFrame as NULL. Emulated state never depends on these.
    void setVideo(uint8_t shown, bool render) { wantShown = shown & 3; wantRender = render; }
    // geom2 (devices.h nds_core_set_render_ahead): bit k = frame N+2+k will be drawn (0xFFFFFFFF: off); then
    // planGeometry tells the geometry engine, once per frame before it runs, which frames will show its picture
    void setRenderAhead(uint32_t mask) { wantAhead = mask; }
    void planGeometry(); void emit3D(); /* W1.3, gpu_emit.cpp */
    struct VideoStats {
        uint32_t frames;        // frames completed
        uint32_t captureFrames; // frames with at least one effective display capture line (DISPCAPCNT on and
                                // its destination block LCDC-mapped)
        uint32_t captureLines;  // effective capture lines
        uint32_t late3D;        // 3D lines drawn late because a prediction at line 215 said "not needed"
        uint32_t lines2D[2];    // 2D lines drawn per engine (A, B)
        uint32_t lines3D;       // 3D lines drawn
        uint32_t partial;       // shown screens handed out as NULL because their engine was not fully drawn
    };
    const VideoStats &videoStats() const { return stats; }
    void invalidate3D() { dirty3D |= BIT(0); }

    void gbaScanline240();
    void gbaScanline308();
    void scanline256();
    void scanline355();
    uint32_t rangeIdleLines(uint32_t t0, uint32_t duration, uint32_t &last, const uint32_t *pg, uint32_t pgw);
    uint32_t batchIdleLines(uint32_t t0, uint32_t r_c_end, uint32_t &out_last_t0);
    bool lineQuickOff = false; // ev1 (tests/suites/line_quick): true = always the full paths (not state)
    // dec05 memo hook (src/core/cpu/irq_memo.h; read only): the next NDS_SCANLINE355 event takes scanline355()'s quick
    // path and sends no V-count interrupt to either CPU, so all it touches is VCOUNT, DISPSTAT, the windows' line state
    // and its own next event
    bool memoLineQuiet() const {
#ifdef NDS_EV_PROBE
        return false;
#else
        uint32_t v = vCount + 1;
        if (lineQuickOff || thread || v == 192 || v >= 262) return false;
        for (int i = 0; i < 2; i++)
            if (v == ((dispStat[i] >> 8) | ((dispStat[i] & BIT(7)) << 1)) && (dispStat[i] & BIT(5))) return false;
        return true;
#endif
    }
    uint32_t quickLines = 0;   // ev1: events that took a quick path (not state). dec05 memo (src/core/cpu/irq_memo.h)
                               // counts on it: exactly one per scanline256() / scanline355() call that takes the quick
                               // path, and those paths store to no guest memory and run no CPU
    enum { LINE_FIELDS = 20 };
    void lineFields(uint32_t *out) const; // the line bookkeeping that is not in the state file (line_quick)

    uint16_t readDispStat(bool cpu) { return dispStat[cpu]; }
    uint16_t readVCount() { return vCount; }
    uint32_t readDispCapCnt() { return dispCapCnt; }
    uint16_t readPowCnt1() { return powCnt1; }

    void writeDispStat(bool cpu, uint16_t mask, uint16_t value);
    void writeDispCapCnt(uint32_t mask, uint32_t value);
    void writePowCnt1(uint16_t mask, uint16_t value);

private:
    Core *core;

    void dispStat7Changed(uint16_t v); // fix/touch (gpu.cpp writeDispStat)

    // The finished frame: two RGB6 framebuffers, top screen first (see takeFrame)
    uint32_t frameBuf[2][256 * 192] = {};
    bool frameReady = false;

#ifdef NO_THREADS
    template <typename T>
    struct PlainAtomic {
        T v = 0;
        PlainAtomic(T x = 0): v(x) {}
        T load() const { return v; }
        void store(T x) { v = x; }
        T exchange(T x) { T old = v; v = x; return old; }
        operator T() const { return v; }
    };
    PlainAtomic<bool> running;
    PlainAtomic<int> drawing;
#else
    std::atomic<bool> running;
    std::atomic<int> drawing;
#endif
    std::thread *thread = nullptr;

    int frames = 0;
    bool gbaBlock = true;
    bool displayCapture = false;
    uint8_t dirty3D = 0;

    uint16_t dispStat[2] = {};
    uint16_t vCount = 0;
    uint32_t dispCapCnt = 0;
    uint16_t powCnt1 = 0;

    // Hidden-screen skip and frameskip state (none of it is emulated state; see setVideo)
    uint8_t wantShown = 3;
    bool wantRender = true;
    const uint32_t *frameOut[2] = {};
    uint8_t frameShown = 3;     // screens to draw this frame (latched at line 0)
    bool draw2D[2] = { true, true }; // engines currently feeding the requested LCDs
    bool lcdSwap = false; // routing of the next visible row, retained through VBlank
    uint8_t copiedRows = 0; // RGB6 prefix already copied on a routing change
    uint16_t skipped2D[2] = {}; // skipped rows following the LCD routing
    int8_t stripScreen[2] = { -1, -1 }; // draw5: the screen engine e's lines go to this frame, or -1 (not state)
    uint8_t stripNext[2] = {};  // the next line of engine e to convert (they come in order)
    enum { STRIP_LINES = 8 };   // lines a strip (2 and 4 measured slower: DEVNOTES)
    uint32_t stripWords[2][8 * 128] = {}; // a strip of RGB565 per screen (words: g2d_row565 stores 4-byte aligned)
    uint16_t *stripBuf(int s) { return (uint16_t *)stripWords[s]; }
    const uint16_t *frame565[2] = {};
    uint32_t frame565Gen[2] = {}; // monotonic generation of frameBuf[s] RGB565 contents (0 = unknown)
    int8_t frameBufOwner[2] = { -1, -1 }; // engine that last wrote all 192 lines of frameBuf[s] intact, or -1
    uint32_t frameStrips = 0;
    bool draw3D = true;         // latched at line 215 for the 3D frame drawn from there
    bool stale3D = false;       // a 3D line that would have been drawn was skipped: force a redraw
    uint32_t missed3D[6] = {};  // the 3D frame's skipped lines (bit per line)
    bool captureFrame = false;  // an effective capture happened this frame (lines 0-191)
    bool swapLine0 = false, swapLine0Prev = false;
    VideoStats stats = {};
    uint32_t wantAhead = 0xFFFFFFFF;          // geom2 (see setRenderAhead)
    uint32_t capSeenCount = 0, capSeenFrame = 0; // geom2: the last frame with an effective capture

    void scanline256Full();
    void scanline256Thread();
    void scanline256Capture();
    void scanline355Full();
    bool captureEffective();
    bool predict3D();
    void catchUp3D();
    static uint32_t rgb5ToRgb8(uint32_t color);
    static uint32_t rgb6ToRgb8(uint32_t color);
    static uint16_t rgb6ToRgb5(uint32_t color);

    void drawGbaThreaded();
    void drawThreaded();
};

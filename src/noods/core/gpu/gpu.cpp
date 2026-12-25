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

#include <cstring>
#include "../core.h"
#include "../../../prof/prof.h"
#include "../../../core/sram/core_stack.h"   // perf/core-stack: the frontend's strip sink on the OS's stack
#ifdef NDS_EV_PROBE
extern "C" int nds_ev_probe; // ev1 measurement build (core.cpp)
extern "C" void nds_evstat_frame();
#endif

// draw5: 1 = the cores built next hand their shown screens over as RGB565 (headless out565=1; FE_API 8's NDS_OPT_RGB565)
int nds_out565 = 0;

static uint32_t nextFrame565Gen() {
    static uint32_t gen = 0;
    if (++gen == 0) gen = 1;
    return gen;
}

Gpu::Gpu(Core *core): core(core) {
    out565 = nds_out565 != 0;
    frame565Gen[0] = nextFrame565Gen();
    frame565Gen[1] = nextFrame565Gen();
    // Mark the thread as not drawing to start
    running.store(false);
    drawing.store(0);
}

Gpu::~Gpu() {
    // Clean up the thread
    if (thread) {
        running.store(false);
        thread->join();
        delete thread;
    }
}

void Gpu::init() {
    // Set the new LCD initialization ready flags on DSi
    if (!core->dsiMode) return;
    dispStat[0] |= BIT(6);
    dispStat[1] |= BIT(6);
}

void Gpu::saveState(FILE *file) {
    // Write state data to the file
    fwrite(dispStat, 2, sizeof(dispStat) / 2, file);
    fwrite(&vCount, sizeof(vCount), 1, file);
    fwrite(&dispCapCnt, sizeof(dispCapCnt), 1, file);
    fwrite(&powCnt1, sizeof(powCnt1), 1, file);
}

void Gpu::loadState(FILE *file) {
    if (core->memory.g2dDue) g2dFlushAll(core, G2D_FL_STATE); // v2d3
    // Read state data from the file
    fread(dispStat, 2, sizeof(dispStat) / 2, file);
    fread(&vCount, sizeof(vCount), 1, file);
    fread(&dispCapCnt, sizeof(dispCapCnt), 1, file);
    fread(&powCnt1, sizeof(powCnt1), 1, file);
    // The saved registers describe the restored routing. No copied LCD
    // prefix or engine selection from the abandoned timeline is valid.
    lcdSwap = powCnt1 & BIT(15);
    copiedRows = 0;
    frameShown = wantRender ? wantShown : 0;
    draw2D[0] = frameShown & (lcdSwap ? 1 : 2);
    draw2D[1] = frameShown & (lcdSwap ? 2 : 1);
    skipped2D[0] = skipped2D[1] = 0;
    stripScreen[0] = stripScreen[1] = -1; // draw5: the frame being drawn at the load is not handed out as RGB565
    frameBufOwner[0] = frameBufOwner[1] = -1;
    GpuTurn &t = core->gpuTurn;           // dec05 twod (nor turned: no target of the frame is in force)
    t.owner[0] = t.owner[1] = -1;
    t.at[0] = t.at[1] = nullptr;
    t.held[0] = t.held[1] = nullptr; r3df_lcd.at = r3df_lcd.sent = nullptr; r3df_lcd.lutless = 0; r3df_lcd.flat[0] = r3df_lcd.flat[1] = 0; // W1.3
    frame565Gen[0] = nextFrame565Gen();
    frame565Gen[1] = nextFrame565Gen();
}

uint32_t Gpu::rgb5ToRgb8(uint32_t color) {
    // Convert an RGB5 value to an RGB8 value, with RGB6 as an intermediate
    uint8_t r = (((color >> 0) & 0x1F) << 1) * 255 / 63;
    uint8_t g = (((color >> 5) & 0x1F) << 1) * 255 / 63;
    uint8_t b = (((color >> 10) & 0x1F) << 1) * 255 / 63;
    return (0xFF << 24) | (b << 16) | (g << 8) | r;
}

uint32_t Gpu::rgb6ToRgb8(uint32_t color) {
    // Convert an RGB6 value to an RGB8 value
    uint8_t r = ((color >> 0) & 0x3F) * 255 / 63;
    uint8_t g = ((color >> 6) & 0x3F) * 255 / 63;
    uint8_t b = ((color >> 12) & 0x3F) * 255 / 63;
    return (0xFF << 24) | (b << 16) | (g << 8) | r;
}

uint16_t Gpu::rgb6ToRgb5(uint32_t color) {
    // Convert an RGB6 value to an RGB5 value
    uint8_t r = ((color >> 0) & 0x3F) / 2;
    uint8_t g = ((color >> 6) & 0x3F) / 2;
    uint8_t b = ((color >> 12) & 0x3F) / 2;
    return BIT(15) | (b << 10) | (g << 5) | r;
}

// The frame hand-over: dst = src & 0x3FFFF (the 18 colour bits) for n words, n a multiple of 8. On ARM an
// 8-register LDM/STM loop (1.5 host instructions per pixel; the compiler's loop took 3.5-5)
static void copyMasked(uint32_t *dst, const uint32_t *src, uint32_t n) {
#if defined(__arm__) && !defined(__thumb__)
    const uint32_t *end = src + n;
    uint32_t mask = 0x3FFFF;
    asm volatile(
        "1:\n\t"
        "ldmia %[s]!, {r4-r10, r12}\n\t"
        "and r4, r4, %[m]\n\t"
        "and r5, r5, %[m]\n\t"
        "and r6, r6, %[m]\n\t"
        "and r7, r7, %[m]\n\t"
        "and r8, r8, %[m]\n\t"
        "and r9, r9, %[m]\n\t"
        "and r10, r10, %[m]\n\t"
        "and r12, r12, %[m]\n\t"
        "stmia %[d]!, {r4-r10, r12}\n\t"
        "cmp %[s], %[e]\n\t"
        "bne 1b\n\t"
        : [s] "+r" (src), [d] "+r" (dst)
        : [e] "r" (end), [m] "r" (mask)
        : "r4", "r5", "r6", "r7", "r8", "r9", "r10", "r12", "cc", "memory");
#else
    for (uint32_t i = 0; i < n; i++) dst[i] = src[i] & 0x3FFFF;
#endif
}

void Gpu::lineFields(uint32_t *out) const {
    uint32_t k = 0;
    out[k++] = frames; out[k++] = frameShown; out[k++] = draw2D[0]; out[k++] = draw2D[1];
    out[k++] = skipped2D[0]; out[k++] = skipped2D[1]; out[k++] = draw3D; out[k++] = stale3D; out[k++] = dirty3D;
    for (int i = 0; i < 6; i++) out[k++] = missed3D[i];
    out[k++] = captureFrame; out[k++] = swapLine0 | (swapLine0Prev << 1); out[k++] = displayCapture;
    out[k++] = frameReady; out[k++] = vCount;
}

bool Gpu::takeFrame(const uint32_t *out[2]) {
    // Hand over the finished frame (RGB6, top screen first) without the original's queue and RGB8 conversion; it
    // stays valid until the next frame completes. The ghosting blend (a 1.5MB static) is dropped.
    if (!frameReady) return false;
    frameReady = false;
    out[0] = frameOut[0];
    out[1] = frameOut[1];
    return true;
}

bool Gpu::captureEffective() {
    // A display capture changes memory only when its destination block (A-D) is mapped to LCDC: otherwise its
    // writes land nowhere (Memory::write, VramMapping count 0), so its source need not be drawn
    uint8_t cnt = core->memory.readVramCnt((dispCapCnt >> 16) & 0x3);
    return (cnt & BIT(7)) && !(cnt & 0x7);
}

bool Gpu::predict3D() {
    // Called at line 215, where the next frame's 3D starts drawing: needed when engine A's screen is shown next
    // (by POWCNT1 bit 15 now), when a capture is requested or ran this frame, or when the game swaps the screens
    // from frame to frame (then the swap at line 0 cannot be predicted)
    bool swap = (powCnt1 & BIT(15));
    if (wantRender && (wantShown & (swap ? 1 : 2))) return true;
    if ((dispCapCnt & BIT(31)) || captureFrame) return true;
    return swap != swapLine0 || swapLine0 != swapLine0Prev;
}

void Gpu::planGeometry() {
    // geom2: the frames that will show the 3D picture, for the geometry engine's skip (Gpu3D::geomPlan; bit k =
    // frame F + k, F the frame about to run). Shown: drawn (set_render for F, the ahead mask for F + 1 .. F + 8,
    // unknown after) with engine A's screen among the shown ones (POWCNT1 now, as predict3D). Everything while a
    // display capture ran in the last 8 frames or is asked for, or while the game swaps the screens from frame to
    // frame. (Only a cost decision: whatever the rasteriser or a capture reads is built when it reads it.)
    Gpu3D &g = core->gpu3D;
    g.geomAuto = wantAhead != 0xFFFFFFFF;
    uint32_t need = ~0u;
    if (g.geomAuto) {
        if (stats.captureFrames != capSeenCount) { capSeenCount = stats.captureFrames; capSeenFrame = stats.frames; }
        bool swap = (powCnt1 & BIT(15));
        bool capture = (dispCapCnt & BIT(31)) || stats.frames - capSeenFrame < 8;
        bool unsure = swap != swapLine0 || swapLine0 != swapLine0Prev;
        if (!capture && !unsure)
            need = (wantShown & (swap ? 1 : 2)) ? (wantRender ? 1u : 0u) | (wantAhead & 0xFF) << 1 | ~0x1FFu : 0u;
    }
    g.geomPlan(need);
}

void Gpu::stripLine(int e, int line, const uint32_t *row) {
    // draw5: a drawn line of engine e as RGB565, into its screen's picture or the strip the sink gets
    int s = stripScreen[e];
    if (s < 0 || line != stripNext[e]) return;
    stripNext[e] = line + 1;
    if (!stripFn) {
        // (line 0 and a turn target out of line, dec05 twod: the hot stretch is full)
        if ((line == 0 || core->gpuTurn.at[s]) && stripFirst(e, line, row)) return;
        g2d_row565(row, (uint16_t *)frameBuf[s] + line * 256);
        return;
    }
    g2d_row565(row, stripBuf(s) + (line & (STRIP_LINES - 1)) * 256);
    if ((line & (STRIP_LINES - 1)) == STRIP_LINES - 1) {
        CS_OS4(void, stripFn, s, line - (STRIP_LINES - 1), STRIP_LINES, stripBuf(s)); // (perf/core-stack)
        strips565++;
    }
}

__attribute__((noinline)) bool Gpu::stripFirst(int e, int line, const uint32_t *row) {
    // stripLine's line 0, or its line when the screen has a turn target (then true: done)
    int s = stripScreen[e];
    if (core->gpuTurn.at[s]) { turnLine(e, line, row); return true; }
    frameBufOwner[s] = -1;
    frame565Gen[s] = nextFrame565Gen();
    return false;
}

void Gpu::stripBatchDone(int e, int y_from, int n) {
    int s = stripScreen[e];
    if (s < 0) return;
    if (y_from == 0) {
        frameBufOwner[s] = -1;
        if (core->gpuTurn.at[s]) core->gpuTurn.owner[s] = -1;
        frame565Gen[s] = nextFrame565Gen();
    }
    stripNext[e] = (uint8_t)(y_from + n);
}

void Gpu::turnLine(int e, int line, const uint32_t *row) {
    // dec05 twod: stripLine's line with a turn target: two lines a word, straight into the frontend's buffer (an even
    // line waits for its odd one; turnKeep keeps its row past the end of a batch)
    int s = stripScreen[e];
    GpuTurn &t = core->gpuTurn;
    if (line == 0) {
        frameBufOwner[s] = -1;
        t.owner[s] = -1;
        frame565Gen[s] = nextFrame565Gen();
    }
    if (!(line & 1)) { t.held[e] = row; return; }
    g2d_turn2(t.held[e], row, (uint32_t *)(void *)(t.at[s] - line), (int)(t.atPitch[s] * 2));
    t.held[e] = nullptr;
}

__attribute__((noinline)) void Gpu::turnLatch() {
    // Latch the single-screen target independently of the engine feeding it.
    GpuTurn &t = core->gpuTurn;
    for (int s = 0; s < 2; s++) {
        t.at[s] = (out565 && !stripFn && frameShown == BIT(s)) ? t.want[s] : nullptr;
        t.atPitch[s] = t.pitch[s]; frameBufOwner[s] |= -(int)r3df_lcd.flat[s]; frame565Gen[s] &= r3df_lcd.flat[s] - 1u; r3df_lcd.flat[s] = 0; // W1.3: the raster wrote over it
    }
    t.held[0] = t.held[1] = nullptr; r3df_lcd.at = nullptr; // (W1.3, gpu_emit.cpp)
    g2d_fast_clear_held(core->gpu2D[0].g2dState());
    g2d_fast_clear_held(core->gpu2D[1].g2dState());
    t.skipped[0] = t.skipped[1] = 0;
    t.claim[0] = t.claim[1] = 0;
}

__attribute__((noinline)) bool Gpu::turnEnd(int s, int e) {
    // Completion follows the screen. Only an intact single-engine frame can claim reuse.
    GpuTurn &t = core->gpuTurn;
    t.state[s] = 0;
    if (!t.at[s]) { t.owner[s] = -1; return false; } // what s shows now is not a turned picture
    if (!out565) return false;
    if (!(powCnt1 & BIT(0))) { // LCDs off: black, as the picture would be
        for (int x = 0; x < 256; x++) memset(t.at[s] + x * t.atPitch[s] - 191, 0, 192 * sizeof(uint16_t));
        frameBufOwner[s] = t.owner[s] = -1;
        frame565Gen[s] = nextFrame565Gen();
        t.state[s] = TURNED;
        return true;
    }
    if (skipped2D[e] || stripScreen[e] != s || stripNext[e] != 192) {
        stats.partial++;
        t.owner[s] = -1;
        return true;
    }
    if (t.skipped[e] == 2) { frame565[s] = (const uint16_t *)frameBuf[s]; return true; } // as without a target
    if (t.skipped[e]) { t.state[s] = TURN_SAME; return true; }
    t.state[s] = TURNED;
    t.owner[s] = t.claim[e] ? (int8_t)e : (int8_t)-1;
    t.turns++;
    return true;
}

void Gpu::turnKeep(int e) {
    // dec05 twod: the even row waiting for its odd line (stripLine) is the engine's framebuffer row or its scratch row
    // of parity 0, which nothing writes before that line; or a row the engine does not own (the 3D line drawn
    // straight through, g2d_draw_line's 3): that one is copied at the end of its batch (the CPUs run before the next)
    GpuTurn &t = core->gpuTurn;
    const uint32_t *h = t.held[e];
    if (!h || h == t.rows[e][0]) return;
    const uint32_t *fb = core->gpu2D[e].getFramebuffer();
    if (h >= fb && h < fb + 256 * 192) return;
    memcpy(t.rows[e][0], h, sizeof(t.rows[e][0]));
    t.held[e] = t.rows[e][0];
}

void Gpu::catchUp3D() {
    // The 3D picture is needed after all (a capture, or engine A drawn although the prediction said hidden):
    // draw the lines skipped so far in order, then draw the rest on schedule
    for (int line = 0; line < 192; line++) {
        if (missed3D[line >> 5] & BIT(line & 31)) {
            core->gpu3DRenderer.drawScanline(line);
            stats.lines3D++;
            stats.late3D++;
        }
    }
    memset(missed3D, 0, sizeof(missed3D));
    stale3D = false;
    draw3D = true;
}

void Gpu::gbaScanline240() {
    if (vCount < 160) {
        if (thread) {
            // Wait for the thread to finish the scanline
            while (drawing.load() != 0)
                std::this_thread::yield();
        }
        else if (frames == 0) {
            // Draw the current scanline
            core->gpu2D[0].drawGbaScanline(vCount);
        }

        // Trigger H-blank DMA transfers for visible scanlines
        core->dma[1].trigger(2);
    }

    // Set the H-blank flag
    dispStat[1] |= BIT(1);

    // Trigger an H-blank IRQ if enabled
    if (dispStat[1] & BIT(4))
        core->interpreter[1].sendInterrupt(1);

    // Reschedule the task for the next scanline
    core->schedule(GBA_SCANLINE240, 308 * 4);
}

void Gpu::gbaScanline308() {
    // Clear the H-blank flag
    dispStat[1] &= ~BIT(1);

    // Move to the next scanline
    switch (++vCount) {
    case 160: // End of visible scanlines
        // Stop the thread now that the frame has been drawn
        if (thread) {
            running.store(false);
            thread->join();
            delete thread;
            thread = nullptr;
        }

        // Set the V-blank flag
        dispStat[1] |= BIT(0);

        // Trigger a V-blank IRQ if enabled
        if (dispStat[1] & BIT(3))
            core->interpreter[1].sendInterrupt(0);

        // Trigger V-blank DMA transfers
        core->dma[1].trigger(1);

        // (GBA mode frames are not output: this core runs DS games only)

        // Update the frame count to skip frames when non-zero
        if (frames++ >= Settings::frameskip)
            frames = 0;

        // Stop execution here in case the frontend needs to do things
        core->endFrame();
        break;

    case 227: // Last scanline
        // Clear the V-blank flag
        dispStat[1] &= ~BIT(0);
        break;

    case 228: // End of frame
        // Start the next frame
        vCount = 0;
        core->gpu2D[0].reloadRegisters();

        // Start the 2D thread if enabled
#ifndef NO_THREADS
        if (Settings::threaded2D && frames == 0 && !thread) {
            running.store(true);
            thread = new std::thread(&Gpu::drawGbaThreaded, this);
        }
#endif
        break;
    }

    // Update window flags for the next scanline
    core->gpu2D[0].updateWindows(vCount);

    // Signal that the next scanline should start drawing
    if (vCount < 160 && thread)
        drawing.store(1);

    // Check if the current scanline matches the V-counter
    if (vCount == (dispStat[1] >> 8)) {
        // Set the V-counter flag
        dispStat[1] |= BIT(2);

        // Trigger a V-counter IRQ if enabled
        if (dispStat[1] & BIT(5))
            core->interpreter[1].sendInterrupt(2);
    }
    else if (dispStat[1] & BIT(2)) {
        // Clear the V-counter flag on the next line
        dispStat[1] &= ~BIT(2);
    }

    // Reschedule the task for the next scanline
    core->schedule(GBA_SCANLINE308, 308 * 4);
}

// ev1 (DEVNOTES "The event diet"): the scanline events' usual lines in a few cache lines. Every line runs one of the two
// events while the CPUs' code runs around it, so the task's code is cold each time (FINDINGS Part 24: 6-18 I-misses a
// call). The quick paths do exactly what the full functions do on the lines they take, in the same order; anything
// else goes to scanline256Full / scanline355Full (NooDS's code, unchanged).
// HBlank start, quick when: no 2D thread, no frameskip count, not line 0 (the frame's latch) or 215 (the 3D
// prediction); a visible line is neither drawn (draw2D) nor captured and neither engine shows display mode 3 (whose
// lines are drawn); a 3D line (the next frame's, drawn 48 lines ahead) is not drawn (draw3D)
void Gpu::scanline256() {
    uint32_t v = vCount;
    bool line3D = frames == 0 && dirty3D && (core->gpu2D[0].readDispCnt() & BIT(3)) && (v < 144 || v >= 215);
    if (__builtin_expect(lineQuickOff || thread || frames != 0 || v == 0 || v == 215 ||
        (v < 192 && (displayCapture ||
        ((core->gpu2D[0].skipPlan | core->gpu2D[1].skipPlan) & Gpu2D::SKIP_MODE3) ||
        (!draw3D && draw2D[0] && (core->gpu2D[0].readDispCnt() & BIT(3))))), 0)) {
        scanline256Full();
        return;
    }
    if (v < 192 && ((draw2D[0] && (!core->memory.g2dDue || !core->gpu2D[0].canLineDueFast(v))) ||
                    (draw2D[1] && (!core->memory.g2dDue || !core->gpu2D[1].canLineDueFast(v))))) {
        scanline256Full();
        return;
    }
    int d3Line = v < 144 ? (int)v + 48 : (int)v - 215;
    if (line3D && draw3D && !core->gpu3DRenderer.canFastNoop(d3Line)) {
        scanline256Full();
        return;
    }
    quickLines++;
    if (v < 192) {
        for (int e = 0; e < 2; e++) {
            if (draw2D[e]) {
                core->gpu2D[e].lineDueFast(v);
                stats.lines2D[e]++;
            } else {
                if (__builtin_expect(!core->gpu2D[e].skipScanlineIsNoop(v), 0))
                    core->gpu2D[e].skipScanlineOut(v);
                skipped2D[e]++;
            }
        }
        core->dma[0].trigger(2);
    }
    if (line3D) {
        if (draw3D) {
            core->gpu3DRenderer.advanceFastNoop(d3Line);
            stats.lines3D++;
        } else {
            missed3D[d3Line >> 5] |= BIT(d3Line & 31);
            stale3D = true;
        }
        if (v == 143) dirty3D &= ~BIT(1);
    }
    for (int i = 0; i < 2; i++) {
        // Set the H-blank flag
        dispStat[i] |= BIT(1);

        // Trigger an H-blank IRQ if enabled
        if (dispStat[i] & BIT(4))
            core->interpreter[i].sendInterrupt(1);
    }
    core->schedule(NDS_SCANLINE256, 355 * 6);
#ifdef NDS_EV_PROBE
    if (nds_ev_probe == 3) core->schedule(EV_PROBE, 0);
#endif
}

__attribute__((noinline, cold)) void Gpu::scanline256Thread() {
    // Make sure the thread has started before changing the state
    while (drawing.load() == 1)
        std::this_thread::yield();

    switch (drawing.exchange(3)) {
    case 2:
        // Draw engine B's scanline if it hasn't started yet (and purposely fall through)
        core->gpu2D[1].drawScanline(vCount);

    case 3:
        // Wait for the thread to finish the scanlines
        while (drawing.load() != 0)
            std::this_thread::yield();
        break;
    }
}

__attribute__((noinline, cold)) void Gpu::scanline256Capture() {
    // Determine the capture size
    static const uint16_t sizes[] = { 128, 128, 256, 64, 256, 128, 256, 192 };
    const uint16_t *size = &sizes[(dispCapCnt >> 19) & 0x6];
    const uint16_t width = size[0];
    const uint16_t height = size[1];

    // Get the VRAM destination address for the current scanline
    uint32_t base = 0x6800000 + ((dispCapCnt & 0x00030000) >> 16) * 0x20000;
    uint32_t writeOffset = ((dispCapCnt & 0x000C0000) >> 3) + vCount * width * 2;

    // Copy the source contents to memory as a 15-bit bitmap
    switch ((dispCapCnt & 0x60000000) >> 29) { // Capture source
    case 0: { // Source A
        uint32_t *source = (dispCapCnt & BIT(24)) ? core->gpu3DRenderer.getLine(vCount) : core->gpu2D[0].getRawLine();
        bool resShift = (Settings::highRes3D && (dispCapCnt & BIT(24)));
        for (int i = 0; i < width; i++)
            core->memory.write<uint16_t>(0, base + ((writeOffset + i * 2) & 0x1FFFF), rgb6ToRgb5(source[i << resShift]));
        break;
    }

    case 1: { // Source B
        if (dispCapCnt & BIT(25)) {
            LOG_CRIT("Unimplemented display capture source: display FIFO\n");
            break;
        }
        uint32_t readOffset = ((dispCapCnt & 0x0C000000) >> 11) + vCount * width * 2;
        for (int i = 0; i < width; i++) {
            uint16_t color = core->memory.read<uint16_t>(0, base + ((readOffset + i * 2) & 0x1FFFF));
            core->memory.write<uint16_t>(0, base + ((writeOffset + i * 2) & 0x1FFFF), color);
        }
        break;
    }

    default: { // Blended
        if (dispCapCnt & BIT(25)) {
            LOG_CRIT("Unimplemented display capture source: display FIFO\n");
            break;
        }
        uint32_t *source = (dispCapCnt & BIT(24)) ? core->gpu3DRenderer.getLine(vCount) : core->gpu2D[0].getRawLine();
        bool resShift = (Settings::highRes3D && (dispCapCnt & BIT(24)));
        uint32_t readOffset = ((dispCapCnt & 0x0C000000) >> 11) + vCount * width * 2;
        uint8_t eva = std::min((dispCapCnt >> 0) & 0x1F, 16U);
        uint8_t evb = std::min((dispCapCnt >> 8) & 0x1F, 16U);
        for (int i = 0; i < width; i++) {
            uint16_t c1 = rgb6ToRgb5(source[i << resShift]);
            uint16_t c2 = core->memory.read<uint16_t>(0, base + ((readOffset + i * 2) & 0x1FFFF));
            uint8_t r = std::min((((c1 >> 0) & 0x1F) * eva + ((c2 >> 0) & 0x1F) * evb) / 16, 31);
            uint8_t g = std::min((((c1 >> 5) & 0x1F) * eva + ((c2 >> 5) & 0x1F) * evb) / 16, 31);
            uint8_t b = std::min((((c1 >> 10) & 0x1F) * eva + ((c2 >> 10) & 0x1F) * evb) / 16, 31);
            uint16_t color = BIT(15) | (b << 10) | (g << 5) | r;
            core->memory.write<uint16_t>(0, base + ((writeOffset + i * 2) & 0x1FFFF), color);
        }
        break;
    }}

    // End the display capture
    if (vCount + 1 == height) {
        displayCapture = false;
        dispCapCnt &= ~BIT(31);
    }
}

__attribute__((noinline)) void Gpu::scanline256Full() {
    if (vCount < 192) {
        if (__builtin_expect(thread != nullptr, 0)) {
            scanline256Thread();
        }
        else if (frames == 0) {
            if (vCount == 0) {
                // Latch what this frame draws: the screens asked for, mapped to engines by POWCNT1 bit 15
                bool swap = (powCnt1 & BIT(15));
                frameShown = wantRender ? wantShown : 0;
                draw2D[0] = frameShown & (swap ? 1 : 2);
                draw2D[1] = frameShown & (swap ? 2 : 1);
                skipped2D[0] = skipped2D[1] = 0;
                // draw5: the screen each drawn engine's lines go to as RGB565 (engine A: the top one with the swap)
                stripScreen[0] = (out565 && draw2D[0]) ? (swap ? 0 : 1) : -1;
                stripScreen[1] = (out565 && draw2D[1]) ? (swap ? 1 : 0) : -1;
                stripNext[0] = stripNext[1] = 0;
                lcdSwap = swap;
                copiedRows = 0;
                turnLatch();
                captureFrame = false;
                swapLine0Prev = swapLine0;
                swapLine0 = swap;
            }

            // A display capture on this line reads engine A's picture or the 3D picture back into VRAM
            bool capA = false, cap3D = false;
            if (__builtin_expect((displayCapture || (vCount == 0 && (dispCapCnt & BIT(31)))) && captureEffective(), 0)) {
                if (!captureFrame) stats.captureFrames++;
                captureFrame = true;
                stats.captureLines++;
                if (((dispCapCnt >> 29) & 0x3) != 1) { // Source A or blended
                    if (dispCapCnt & BIT(24)) cap3D = true; else capA = true;
                }
            }
            bool drawA = draw2D[0] || capA;
            if (__builtin_expect(!draw3D && (cap3D || (drawA && (core->gpu2D[0].readDispCnt() & BIT(3)))), 0))
                catchUp3D();

            // Draw the current scanlines, or advance what drawing would have advanced
            for (int e = 0; e < 2; e++) {
                if ((e == 0 ? drawA : draw2D[1]) || !core->gpu2D[e].skipScanline(vCount)) {
                    core->gpu2D[e].lineDue(vCount, capA || cap3D); // v2d3: due (drawn late), or now on a capture line
                    stats.lines2D[e]++;
                }
                else {
                    skipped2D[e]++;
                }
            }
        }

        // Trigger H-blank DMA transfers for visible scanlines (ARM9 only)
        core->dma[0].trigger(2);

        // Start a display capture at the beginning of the frame if one was requested
        if (__builtin_expect(vCount == 0 && (dispCapCnt & BIT(31)), 0))
            displayCapture = true;

        // Perform a display capture
        if (__builtin_expect(displayCapture, 0))
            scanline256Capture();
    }

    // Draw 3D scanlines 48 lines in advance, if the current 3D is dirty
    // If the 3D parameters haven't changed since the last frame, there's no need to draw it again
    // Bit 0 of the dirty variable represents invalidation, and bit 1 represents a frame currently drawing
    // Hidden-screen skip / frameskip: when the frame's 3D is not needed (draw3D, decided at line 215) the line is
    // recorded instead of drawn, with the dirty bits moving exactly as when drawing; a skipped line forces the
    // next 3D frame to be drawn (stale3D), so the picture never depends on what was skipped
    if (vCount == 215 && frames == 0) {
        if (stale3D) dirty3D |= BIT(0);
        stale3D = false;
        memset(missed3D, 0, sizeof(missed3D));
        draw3D = predict3D();
    }
    if (frames == 0 && dirty3D && (core->gpu2D[0].readDispCnt() & BIT(3)) && ((vCount + 48) % 263) < 192) {
        if (vCount == 215) dirty3D = BIT(1);
        int line = (vCount + 48) % 263;
        if (draw3D) {
            core->gpu3DRenderer.drawScanline(line);
            stats.lines3D++;
        }
        else {
            missed3D[line >> 5] |= BIT(line & 31);
            stale3D = true;
        }
        if (vCount == 143) dirty3D &= ~BIT(1);
    }

    for (int i = 0; i < 2; i++) {
        // Set the H-blank flag
        dispStat[i] |= BIT(1);

        // Trigger an H-blank IRQ if enabled
        if (dispStat[i] & BIT(4))
            core->interpreter[i].sendInterrupt(1);
    }

    // Reschedule the task for the next scanline
    core->schedule(NDS_SCANLINE256, 355 * 6);
#ifdef NDS_EV_PROBE
    if (nds_ev_probe == 3) core->schedule(EV_PROBE, 0);
#endif
}

// Line end, quick for every line but the three of the frame's events (192: V-blank start; 262: V-blank end; 263: the
// frame's end) when there is no 2D thread
void Gpu::scanline355() {
    uint32_t v = vCount + 1;
    if (__builtin_expect(lineQuickOff || thread || v == 192 || v >= 262, 0)) {
        scanline355Full();
        return;
    }
    quickLines++;
    vCount = v;
    core->gpu2D[0].updateWindows(v);
    core->gpu2D[1].updateWindows(v);
    for (int i = 0; i < 2; i++) {
        // Check if the current scanline matches the V-counter
        if (v == ((dispStat[i] >> 8) | ((dispStat[i] & BIT(7)) << 1))) {
            // Set the V-counter flag
            dispStat[i] |= BIT(2);

            // Trigger a V-counter IRQ if enabled
            if (dispStat[i] & BIT(5))
                core->interpreter[i].sendInterrupt(2);
        }
        else if (dispStat[i] & BIT(2)) {
            // Clear the V-counter flag on the next line
            dispStat[i] &= ~BIT(2);
        }

        // Clear the H-blank flag
        dispStat[i] &= ~BIT(1);
    }
    core->schedule(NDS_SCANLINE355, 355 * 6);
#ifdef NDS_EV_PROBE
    if (nds_ev_probe == 1 || nds_ev_probe == 2) core->schedule(EV_PROBE, 777);
#endif
}

// Repeating HBlank responses while the mixer is deferring pure samples. The
// token proves every response leaves RAM unchanged. deferAhead requires all
// playing channels decoded ahead (startWindow proves RAM/WRAM or no reads),
// or no channels. Without CPU or DMA writes no new channel or capture starts.
// memoApart also excludes a refill observing a transient store in a response.
uint32_t Gpu::rangeIdleLines(uint32_t t0, uint32_t duration, uint32_t &last,
                             const uint32_t *pg, uint32_t pgw) {
#ifdef NDS_EV_PROBE
    return 0;
#else
    if (lineQuickOff || thread || frames != 0 || displayCapture || core->dma[0].hblankArmed() ||
        !(dispStat[0] & BIT(4)) || (dispStat[1] & BIT(4)) || ((dispStat[0] | dispStat[1]) & BIT(2)) ||
        ((core->gpu2D[0].skipPlan | core->gpu2D[1].skipPlan) & Gpu2D::SKIP_MODE3) ||
        duration >= 2129 || !core->spu.memoApart(pg, pgw)) return 0;

    uint32_t t355 = 0, t256 = 0, stop = 0x7fffffff;
    bool sample = false;
    auto &q = core->events;
    for (size_t k = 1; k < q.size(); ++k) {
        const auto &e = q[k];
        if (e.task == NDS_SCANLINE355 && !t355) t355 = e.cycles;
        else if (e.task == NDS_SCANLINE256 && !t256) t256 = e.cycles;
        else if (e.task == NDS_SPU_SAMPLE && !sample) sample = true;
        else { stop = e.cycles - t0; break; }
    }
    if (t355 <= t0 || t256 != t355 + 1536 || t256 - t0 + 1 + duration >= stop) return 0;
    // Exclusive end. Never cross frame, VCOUNT, 3D or window boundaries.
    uint32_t first = vCount + 1;
    bool visible = first < 192;
    uint32_t crosses = duration >= 593;
    uint32_t end = visible ? 192 - crosses : 262 - crosses;
    if (first <= 143) end = 143;
    if (first <= 215 && !visible) end = 215;
    for (int i = 0; i < 2; ++i) {
        uint32_t match = (dispStat[i] >> 8) | ((dispStat[i] & BIT(7)) << 1);
        if (match >= first && match < end + crosses) end = match - crosses;
    }
    if (first == 192 || first >= end) return 0;
    end = std::min(end, first + 1 + (stop - (t256 - t0) - 2 - duration) / 2130);
    bool has3D = core->gpu2D[0].readDispCnt() & BIT(3);
    bool line3D = dirty3D && has3D && (first < 144 || first >= 215);
    int d3 = first < 144 ? first + 48 : first - 215;
    if ((visible && !draw3D && draw2D[0] && has3D) ||
        (line3D && (!draw3D || !core->gpu3DRenderer.canFastNoop(d3)))) return 0;
    for (int i = 0; i < 2; ++i) {
        auto &g = core->gpu2D[i];
        if (visible && draw2D[i] && (!core->memory.g2dDue || !g.canLineDueFast(first))) return 0;
        end = g.idleEnd(first, end, visible, draw2D[i]);
    }
    uint32_t count = end - first;
    if (!count) return 0;
    if (visible) for (int i = 0; i < 2; ++i) {
        if (draw2D[i]) {
            core->gpu2D[i].idleDue(first, count);
            stats.lines2D[i] += count;
        } else skipped2D[i] += count;
    }
    if (line3D) {
        core->gpu3DRenderer.advanceFastNoop(d3 + count - 1);
        stats.lines3D += count;
    }
    vCount = end - 1;
    quickLines += count * 2;
    q.remove(NDS_SCANLINE355);
    q.remove(NDS_SCANLINE256);
    // The current IRQ stays at q[0]. Run each actual sample task on its
    // own clock, inserting the last two scanner successors in dispatch
    // order so FIFO ties with a queued sample keep their original order.
    // A sample tied with the scanner itself cannot create a successor tied
    // with that same scanner (1024 does not divide 2130).
    auto mixBefore = [&](uint32_t limit) {
        while (q.size() > 1 && q[1].task == NDS_SPU_SAMPLE && q[1].cycles < limit) {
            core->globalCycles = q[1].cycles;
            q.remove(NDS_SPU_SAMPLE);
            PROF_SCOPE(PB_SPU);
            prof_count(PC_TASKS, 1);
            core->spu.runSample();
        }
    };
    uint32_t next355 = t355 + count * 2130, next256 = t256 + count * 2130;
    last = next256 - 2129;
    mixBefore(next355 - 2130);
    q.insertSorted(SchedEvent(NDS_SCANLINE355, next355));
    mixBefore(next256 - 2130);
    q.insertSorted(SchedEvent(NDS_SCANLINE256, next256));
    mixBefore(last + 1);
    return count;
#endif
}

// dec06-plat60: batch consecutive plain idle scanlines when both CPUs are halted and a self-repeating ARM9 HBlank
// memo token just committed at time t0. Advances VCOUNT, 2D due/skipped lines, 3D fast-noop lines, windows, and the
// SCANLINE355/SCANLINE256 event timestamps in one step. Stop strictly before a non-scanline event unless it only
// consumes a predecoded audio sample. Also stop before VCount matches, VBlank and lines 0, 143, 215 and 262.
// Returns the number of extra scanlines batched.
__attribute__((noinline)) uint32_t Gpu::batchIdleLines(uint32_t t0, uint32_t r_c_end, uint32_t &out_last_t0) {
#ifdef NDS_EV_PROBE
    (void)t0; (void)r_c_end; (void)out_last_t0;
    return 0;
#else
    if (lineQuickOff || thread || frames != 0 || displayCapture || core->dma[0].hblankArmed())
        return 0;
    if (!(dispStat[0] & BIT(4)) || (dispStat[1] & BIT(4)))
        return 0;
    if ((dispStat[0] | dispStat[1]) & BIT(2))
        return 0;
    if ((core->gpu2D[0].skipPlan | core->gpu2D[1].skipPlan) & Gpu2D::SKIP_MODE3)
        return 0;

    bool has355 = false, has256 = false, hasStop = false, hasSample = false;
    uint32_t t355 = 0, t256 = 0, stopOff = 0x7FFFFFFFu, firstSample = 0;
    const uint32_t decodedSamples = core->spu.memoDecodedSamples();
    size_t n = core->events.size();
    for (size_t k = 1; k < n; k++) {
        const SchedEvent &e = core->events[k];
        if (e.task == NDS_SCANLINE355 && !has355) {
            t355 = e.cycles; has355 = true;
        } else if (e.task == NDS_SCANLINE256 && !has256) {
            t256 = e.cycles; has256 = true;
        } else {
            uint32_t off = e.cycles - t0;
            if (e.task == NDS_SPU_SAMPLE && decodedSamples && !hasSample) {
                hasSample = true;
                firstSample = off;
                off += decodedSamples * 1024u;
            }
            if (!hasStop || off < stopOff) { stopOff = off; hasStop = true; }
        }
    }
    if (!has355 || !has256) return 0;
    if ((int32_t)(t355 - t0) <= 0 || (int32_t)(t256 - t355) != 256 * 6) return 0;

    uint32_t off256 = t256 - t0;
    if (off256 + 1u + r_c_end >= stopOff) return 0;

    uint32_t vm0 = (dispStat[0] >> 8) | ((dispStat[0] & BIT(7)) << 1);
    uint32_t vm1 = (dispStat[1] >> 8) | ((dispStat[1] & BIT(7)) << 1);
    bool has3D = (core->gpu2D[0].readDispCnt() & BIT(3)) != 0;
    uint32_t K = 0;
    // dec12-harvest: a response that starts at an H-blank (t256 + 1) and runs past the next line's start (594 cycles
    // on) has that line's NDS_SCANLINE355 inside it: for the last line batched that event stays queued and runs after
    // the response's whole effect is applied, as in the token path (memo_window), which allows it only when the line
    // is quiet (memoLineQuiet). So the line after each one batched must be quiet too. plat60 did not ask: a long
    // response at line 191 had the V-blank's line start inside it and the frame ended with the handler done, not in
    // it (tests/suites/irq_memo case 17, sound silent: the state files differed). Responses of a whole line or more
    // are never batched.
    if (r_c_end + 1u >= 2130u) return 0;
    const bool crosses = r_c_end + 1u >= 594u;

    while (off256 + K * 2130u + 1u + r_c_end < stopOff) {
        uint32_t v = (uint32_t)vCount + 1u;
        if (v == 0 || v == 143 || v == 192 || v == 215 || v >= 262 || v == vm0 || v == vm1)
            break;
        if (crosses && (v + 1u == 192 || v + 1u >= 262 || v + 1u == vm0 || v + 1u == vm1))
            break;
        if (v < 192) {
            if (!draw3D && draw2D[0] && has3D) break;
            if (draw2D[0] ? (!core->memory.g2dDue || !core->gpu2D[0].canLineDueFast((int)v))
                          : !core->gpu2D[0].skipScanlineIsNoop((int)v)) break;
            if (draw2D[1] ? (!core->memory.g2dDue || !core->gpu2D[1].canLineDueFast((int)v))
                          : !core->gpu2D[1].skipScanlineIsNoop((int)v)) break;
        }
        bool line3D = dirty3D && has3D && (v < 144 || v >= 215);
        int d3Line = v < 144 ? (int)v + 48 : (int)v - 215;
        if (line3D && draw3D && !core->gpu3DRenderer.canFastNoop(d3Line))
            break;

        vCount = (uint16_t)v;
        core->gpu2D[0].updateWindows((int)v);
        core->gpu2D[1].updateWindows((int)v);
        if (v < 192) {
            if (draw2D[0]) { core->gpu2D[0].lineDueFast((int)v); stats.lines2D[0]++; }
            else skipped2D[0]++;
            if (draw2D[1]) { core->gpu2D[1].lineDueFast((int)v); stats.lines2D[1]++; }
            else skipped2D[1]++;
        }
        if (line3D) {
            if (draw3D) { core->gpu3DRenderer.advanceFastNoop(d3Line); stats.lines3D++; }
            else { missed3D[d3Line >> 5] |= BIT(d3Line & 31); stale3D = true; }
        }
        K++;
    }
    if (!K) return 0;

    quickLines += 2u * K;
    core->events.remove(NDS_SCANLINE355);
    core->events.remove(NDS_SCANLINE256);
    core->events.insertSorted(SchedEvent(NDS_SCANLINE355, t355 + K * 2130u));
    core->events.insertSorted(SchedEvent(NDS_SCANLINE256, t256 + K * 2130u));
    out_last_t0 = t256 + (K - 1u) * 2130u + 1u;
    const uint32_t endOff = out_last_t0 - t0;
    if (hasSample && firstSample < endOff) {
        // The skipped events only consume predecoded samples. Leave a sample at or after
        // the final IRQ time queued. Its predecessor ran after the last batched line began,
        // so insert it after the scanline events to keep their order on a tied deadline.
        const uint32_t samples = (endOff - firstSample + 1023u) >> 10;
        core->events.remove(NDS_SPU_SAMPLE);
        core->events.insertSorted(SchedEvent(NDS_SPU_SAMPLE, t0 + firstSample + samples * 1024u));
        PROF_SCOPE(PB_SPU);
        prof_count(PC_TASKS, samples);
        core->spu.memoMixDecoded(samples);
    }
    return K;
#endif
}

__attribute__((noinline)) void Gpu::scanline355Full() {
    // Move to the next scanline
    switch (++vCount) {
    case 192: // End of visible scanlines
        if (core->memory.g2dDue) g2dFlushAll(core, G2D_FL_FRAME); // v2d3: the frame's due 2D lines
#if defined(NDS_EV_PROBE) && !defined(__arm__)
        nds_evstat_frame();
#endif
        // Stop the thread now that the frame has been drawn
        if (thread) {
            running.store(false);
            thread->join();
            delete thread;
            thread = nullptr;
        }

        for (int i = 0; i < 2; i++) {
            // Set the V-blank flag
            dispStat[i] |= BIT(0);

            // Trigger a V-blank IRQ if enabled
            if (dispStat[i] & BIT(3))
                core->interpreter[i].sendInterrupt(0);

            // Trigger V-blank DMA transfers
            core->dma[i].trigger(1);
        }

        // Swap the buffers of the 3D engine if needed
        if (core->gpu3D.shouldSwap())
            core->gpu3D.swapBuffers();

        if (frames == 0) {
            // Copy the completed 2D framebuffers, top screen first, keeping the 18 colour bits (RGB6); the engines'
            // words also carry internal flags (BIT(24) object window, BIT(26) 3D) that the original's RGB8
            // conversion dropped. Zeros when the LCDs are off. (Original: two new[]'d copies pushed on a queue.)
            // Last visible routing, even if POWCNT1 changed during HBlank 191.
            bool swap = lcdSwap;
            frameStrips = 0;
            for (int s = 0; s < 2; s++) {
                int e = (s == 0) == swap ? 0 : 1;
                frameOut[s] = nullptr;
                frame565[s] = nullptr;
                if (!(frameShown & BIT(s))) { core->gpuTurn.state[s] = 0; continue; }
                if (turnEnd(s, e)) continue; // dec05 twod
                if (out565) {
                    if (!(powCnt1 & BIT(0))) { // LCDs off: black
                        if (stripFn) {
                            memset(stripWords[0], 0, sizeof(stripWords[0]));
                            for (int y = 0; y < 192; y += STRIP_LINES)
                                CS_OS4(void, stripFn, s, y, STRIP_LINES, stripBuf(0)); // (perf/core-stack)
                            stripNext[0] = stripNext[1] = 0; // (stripBuf[0] no longer holds engine A's lines)
                            frameStrips |= BIT(s);
                        }
                        else {
                            memset(frameBuf[s], 0, 256 * 192 * sizeof(uint16_t));
                            frameBufOwner[s] = -1;
                            frame565Gen[s] = nextFrame565Gen();
                            frame565[s] = (const uint16_t *)frameBuf[s];
                        }
                        continue;
                    }
                    if (stripFn) {
                        if (stripScreen[e] != s || stripNext[e] != 192) { stats.partial++; continue; }
                        frameStrips |= BIT(s);
                    }
                    else {
                        if (skipped2D[e] || stripScreen[e] != s || stripNext[e] != 192) { stats.partial++; continue; }
                        frame565[s] = (const uint16_t *)frameBuf[s];
                    }
                    continue;
                }
                if (powCnt1 & BIT(0)) { // LCDs enabled
                    if (skipped2D[e]) { stats.partial++; continue; }
                    const uint32_t *src = core->gpu2D[e].getFramebuffer();
                    copyMasked(frameBuf[s] + copiedRows * 256, src + copiedRows * 256, 256 * (192 - copiedRows));
                }
                else {
                    memset(frameBuf[s], 0, sizeof(frameBuf[s]));
                }
                frameOut[s] = frameBuf[s];
            }
            frameReady = true;
            stats.frames++;
        }

        // Update the frame count to skip frames when non-zero
        if (frames++ >= Settings::frameskip)
            frames = 0;

        // Apply cheats and stop execution in case the frontend needs to do things
        core->actionReplay.applyCheats();
        core->endFrame();
        break;

    case 262: // Last scanline
        // Clear the V-blank flags
        dispStat[0] &= ~BIT(0);
        dispStat[1] &= ~BIT(0);
        break;

    case 263: // End of frame
        // Start the next frame
        vCount = 0;
        core->gpu2D[0].reloadRegisters();
        core->gpu2D[1].reloadRegisters();

        // Start the 2D thread if enabled
#ifndef NO_THREADS
        if (Settings::threaded2D && frames == 0 && !thread) {
            running.store(true);
            thread = new std::thread(&Gpu::drawThreaded, this);
        }
#endif
        break;
    }

    // Update window flags for the next scanline
    core->gpu2D[0].updateWindows(vCount);
    core->gpu2D[1].updateWindows(vCount);

    // Signal that the next scanline should start drawing
    if (vCount < 192 && thread)
        drawing.store(1);

    for (int i = 0; i < 2; i++) {
        // Check if the current scanline matches the V-counter
        if (vCount == ((dispStat[i] >> 8) | ((dispStat[i] & BIT(7)) << 1))) {
            // Set the V-counter flag
            dispStat[i] |= BIT(2);

            // Trigger a V-counter IRQ if enabled
            if (dispStat[i] & BIT(5))
                core->interpreter[i].sendInterrupt(2);
        }
        else if (dispStat[i] & BIT(2)) {
            // Clear the V-counter flag on the next line
            dispStat[i] &= ~BIT(2);
        }

        // Clear the H-blank flag
        dispStat[i] &= ~BIT(1);
    }

    // Reschedule the task for the next scanline
    core->schedule(NDS_SCANLINE355, 355 * 6);
#ifdef NDS_EV_PROBE
    if (nds_ev_probe == 1 || nds_ev_probe == 2) core->schedule(EV_PROBE, 777);
#endif
}

void Gpu::drawGbaThreaded() {
    while (running.load()) {
        // Wait until the next scanline should start
        while (drawing.load() != 1) {
            if (!running.load()) return;
            std::this_thread::yield();
        }

        // Draw the current scanline
        core->gpu2D[0].drawGbaScanline(vCount);

        // Signal that the scanline is finished
        drawing.store(0);
    }
}

void Gpu::drawThreaded() {
    while (running.load()) {
        // Wait until the next scanline should start
        while (drawing.load() != 1) {
            if (!running.load()) return;
            std::this_thread::yield();
        }

        // Draw engine A's scanline
        drawing.store(2);
        core->gpu2D[0].drawScanline(vCount);

        // Draw engine B's scanline if it hasn't started yet
        if (drawing.exchange(3) == 2)
            core->gpu2D[1].drawScanline(vCount);

        // Signal that the scanlines are finished
        drawing.store(0);
    }
}

void Gpu::writeDispStat(bool cpu, uint16_t mask, uint16_t value) {
    // Write to one of the DISPSTAT registers
    mask &= 0xFFB8;
    uint16_t v = (dispStat[cpu] & ~mask) | (value & mask);
    if (cpu && v != dispStat[1]) return dispStat7Changed(v); // (fix/touch)
    dispStat[cpu] = v;
}

// fix/touch: an ARM7 DISPSTAT write that changes it. When the VCount compare or its IRQ enable moved, the touch-sampling
// chain stepped (hle_arm7.cpp "The VCount hold"). Out of line, so writeDispStat (in hot_sections.ld's call-order group)
// keeps nearly its size and the group its addresses
__attribute__((noinline)) void Gpu::dispStat7Changed(uint16_t v) {
    if ((v ^ dispStat[1]) & 0xFFA0) core->arm7Fast.vcount |= VC_WCUR;
    dispStat[1] = v;
}

void Gpu::writeDispCapCnt(uint32_t mask, uint32_t value) {
    // Write to the DISPCAPCNT register
    if (core->memory.g2dDue) g2dFlushAll(core, G2D_FL_POWCNT); // v2d3
    mask &= 0xEF3F1F1F;
    dispCapCnt = (dispCapCnt & ~mask) | (value & mask);
}

void Gpu::writePowCnt1(uint16_t mask, uint16_t value) {
    // Write to the POWCNT1 register
    if (core->memory.g2dDue) g2dFlushAll(core, G2D_FL_POWCNT); // v2d3
    mask &= 0x820F;
    bool changed = (powCnt1 ^ value) & mask & BIT(15);
    powCnt1 = (powCnt1 & ~mask) | (value & mask);
    // Like melonDS GPU_Soft.cpp DrawScanline, sample the engine routing at
    // HBlank start. Due rows above were rendered under the old routing.
    int next = vCount + !!(dispStat[0] & BIT(1));
    if (!changed || frames || !next || next >= 192 || !frameShown) return;

    if (!out565 && next > copiedRows) {
        for (int s = 0; s < 2; s++) if (frameShown & BIT(s)) {
            int e = (s == 0) == lcdSwap ? 0 : 1;
            const uint32_t *src = core->gpu2D[e].getFramebuffer();
            copyMasked(frameBuf[s] + copiedRows * 256, src + copiedRows * 256, 256 * (next - copiedRows));
        }
        copiedRows = next;
    }
    // A portrait word straddling the swap needs the old engine's even
    // row. Normalize either fast or ordinary held data into the new scratch.
    GpuTurn &t = core->gpuTurn;
    if (out565 && (next & 1) && (t.at[0] || t.at[1])) {
        int old = draw2D[0] ? 0 : 1;
        uint32_t *row = t.rows[old ^ 1][0];
        if (g2d_fast_take_held(core->gpu2D[old].g2dState(), row))
            t.held[old ^ 1] = row;
        else if (t.held[old]) {
            memcpy(row, t.held[old], sizeof(t.rows[0][0]));
            t.held[old ^ 1] = row;
        }
        t.held[old] = nullptr;
    }
    lcdSwap = !lcdSwap;
    std::swap(draw2D[0], draw2D[1]);
    std::swap(skipped2D[0], skipped2D[1]);
    std::swap(stripScreen[0], stripScreen[1]);
    std::swap(stripNext[0], stripNext[1]);
}

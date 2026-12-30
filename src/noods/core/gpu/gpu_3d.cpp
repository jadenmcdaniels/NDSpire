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
#ifdef GEOM_STANDALONE
#include "gpu_3d.h"
#include "../settings.h"
#else
#include "../core.h"
#endif
#include "exact_div.h"
#include "../../../prof/prof.h" // fe/prof1: the geometry bucket
#include "../../../video/geom/geom_kernels.h"
#ifdef GEOM_CHECK
#include "../../../video/geom/geom_ref.h"
#include "../../../video/geom/geom_check.h"
#endif
#include "../../../video/geom/geom_arm.h" // W1.2: the kernels that replace whole handlers
// dec05-geom step 1 (tools/geom/geomprobe.cpp, the measurement build only): every executed command, every clip matrix a
// vertex is transformed with, every polygon's outcome and every swap, handed to the probe tool; nothing otherwise
#ifdef GEOM_PROBE
extern void geomProbe(uint32_t kind, uint32_t a, uint32_t b);
extern void geomProbeClip(const int32_t *clip);
#define GEOM_PROBE_EV(k, a, b) geomProbe(k, a, b)
#define GEOM_PROBE_CLIP(m) geomProbeClip(m)
#elif defined(GEOM_S0PROBE)
// dec06-geom stage 0 (src/video/geom/geom_s0probe.h, the measurement build only): the same events, counted
#define GEOM_PROBE_EV(k, a, b) S0Probe::ev(this, k, a, b)
#define GEOM_PROBE_CLIP(m) S0Probe::vertex(this)
#else
#define GEOM_PROBE_EV(k, a, b) ((void)0)
#define GEOM_PROBE_CLIP(m) ((void)0)
#endif
// The engine's side effects on the machine; logged too in the check build (GEOM_STANDALONE: logged only, no machine;
// geom-eager: with GEOM_FXLOG also there, for the programs that compare two engines' effects: tests/suites/gx_direct)
#if defined(GEOM_CHECK) || (defined(GEOM_STANDALONE) && defined(GEOM_FXLOG))
#define GX_LOG(c, a) fx.add(c, a)
#else
#define GX_LOG(c, a) ((void)0)
#endif
#ifdef GEOM_STANDALONE
// (round 2: the fast timing without a machine, tools/geom/skimcmp FAST=1: the pending flag as the emulator's)
#define GX_SCHEDULE(c) do { GX_LOG(GFX_SCHED, c); if (__builtin_expect(gxFast, 0)) gxPending = true; } while (0)
#define GX_DMA() GX_LOG(GFX_DMA, 7)
#define GX_IRQ() GX_LOG(GFX_IRQ, 21)
#define GX_HALT() GX_LOG(GFX_HALT, 1)
#define GX_UNHALT() GX_LOG(GFX_UNHALT, 1)
#define GX_INVALIDATE() GX_LOG(GFX_INVAL, 0)
#else
#define GX_SCHEDULE(c) do { GX_LOG(GFX_SCHED, c); \
    if (__builtin_expect(gxFast, 0)) gxPending = true; else core->schedule(GPU3D_COMMANDS, c); } while (0)
#define GX_DMA() do { GX_LOG(GFX_DMA, 7); core->dma[0].trigger(7); } while (0)
#define GX_IRQ() do { GX_LOG(GFX_IRQ, 21); core->interpreter[0].sendInterrupt(21); } while (0)
#define GX_HALT() do { GX_LOG(GFX_HALT, 1); core->interpreter[0].halt(1); } while (0)
#define GX_UNHALT() do { GX_LOG(GFX_UNHALT, 1); core->interpreter[0].unhalt(1); } while (0)
#define GX_INVALIDATE() do { GX_LOG(GFX_INVAL, 0); core->gpu.invalidate3D(); } while (0)
#endif

// The FIFO register writes (GXFIFO's named ports 0x4000440-0x40005CC): one entry each
#ifdef GEOM_CHECK
#define GX_WRITE(name, cmd) void Gpu3D::name(uint32_t mask, uint32_t value) { \
    geomRec(0x100 | cmd, mask, value); geomCheckPre(); ref->name(mask, value); addEntry(Entry(cmd, value & mask)); geomCompare(#name, false); }
#else
#define GX_WRITE(name, cmd) void Gpu3D::name(uint32_t mask, uint32_t value) { \
    if (__builtin_expect(gxqOpen, 0)) gxqClose(); \
    if (__builtin_expect(lazyPart, 0)) lazyFlush(); \
    addEntry(Entry(cmd, value & mask)); \
    if (__builtin_expect(gxPending, 0)) gxDrainIfNeed(); }
#endif

#ifdef GEOM_STANDALONE
extern "C" { int geom_standalone_ie; }
#endif
inline bool Gpu3D::gxNeedDrain() const {
    if (gxFast == 1 || fifo.count >= pipeSize + 192u) return true;
#ifdef GEOM_STANDALONE
    return (gxStat & 0xC0000000u) != 0 && geom_standalone_ie; // (IE bit 21, set by the tool)
#else
    return (gxStat & 0xC0000000u) != 0 && (core->interpreter[0].readIe(0) & BIT(21)) != 0;
#endif
}

// geom-eager: whether the direct loop can take the next word (directRun's comment): not in skip mode, no skim open,
// the engine not halted (and not a loaded state's RUNNING without a drain due, which the ring path leaves waiting for
// an observer), and the ring's entries not executed are the packed command's own (gxFifoCount of them, from the front
// one; its byte is the command runCommands would execute: the entries before the ones a port write put behind them
// may have been taken by an earlier command, a NooDS quirk the direct loop follows by taking the same ones); and the
// test and matrix queues count those entries only (the same quirk can leave them off by the entries an earlier command
// took, for good: then GXSTAT bits 0 and 14 at a drain depend on how the pushes and the executions interleave, and
// only the ring path interleaves them as the ring path does)
inline bool Gpu3D::directOk() const {
    uint32_t cnt = gxFifoCount;
    if (fifo.count - gxDone != cnt || ((geomFlags & GF_SKIP) | skimPlane) || state == GX_HALTED) return false;
    if (state != GX_IDLE && !gxPending) return false;
    if (cnt) {
        uint32_t c = gxFifo & 0xFF;
        if (cnt >= paramCounts[c] || fifo.buf[(fifo.head + gxDone) & (fifo.cap - 1)].command != c) return false;
        return testQueue == (c - 0x70u < 3 ? cnt : 0) && matrixQueue == (c == 0x12 ? cnt : 0); // (MTX_PUSH has none)
    }
    return (testQueue | matrixQueue) == 0;
}

void Gpu3D::gxDrain() {
    if (__builtin_expect(gxqOpen, 0)) gxqClose(); // (geom-lazy: the stage's words first)
    if (__builtin_expect(dlOpenWords, 0)) dlCloseOpen();
    if (__builtin_expect(lazyPart, 0)) lazyFlush(); // (round 2: a command's parameters gathered by writeGxFifo)
    while (gxPending) {
        gxPending = false;
        runCommands();
    }
}

void Gpu3D::gxDrainIfNeed() {
    if (gxNeedDrain()) gxDrain();
}

// After a word written to GXFIFO in skip mode (round 2: at a command's end the fast timing drains now while every
// stretch is recorded, so the next word finds the FIFO empty: lazyRun's comment)
void Gpu3D::gxDrainSkipWord() {
    if ((gxFifoCount == 0 && groupRem == 0 && lazyFastOk()) || gxNeedDrain()) gxDrain();
}

#if !defined(GEOM_CHECK) && !defined(GEOM_STANDALONE)
#ifdef NDS_CPU_BLOCK
#include "../../../core/cpu/cpu_select.h"
#endif
extern "C" { int nds_gx_fast = 0; } // gx1 phase 2: gxfast=1 (eager), gxfast=2 (batched lazy); read at core construction
// geom-eager (headless geomdirect=0|1): the fast timing's words executed as they complete commands (directRun); 0 is
// the ring path, the referee. Read at core construction
extern "C" { int nds_geom_direct = 1; }
Gpu3D::Gpu3D(Core *core): core(core) {
#ifdef NDS_CPU_BLOCK
    gxFast = (nds_gx_fast && nds_cpu_slices) ? (uint8_t)nds_gx_fast : 0; // slice mode only
    if (!gxFast && nds_loose && nds_cpu_slices) gxFast = 2; // dec11 loose timing: the batched lazy drain
#endif
    gxDirect = gxFast == 2 && nds_geom_direct;
    skimInit();
}
#endif

#ifndef GEOM_STANDALONE
// dec05-geom: the skim's switch (headless geomskim=0|1; read at core construction) and its counters for the headless
// report (the last core constructed)
extern "C" {
// dec05-geom round 2 (headless geomlazy=0|1): every stretch is recorded and built when its lists are first read (skip
// mode's recording and replay, geom2 / geom3), one run a swap instead of one per FIFO batch
int nds_geom_lazy = 1;
int nds_geom_skim = 1;
void nds_geom_skim_stats(uint32_t *out) {
    static_assert(sizeof(Gpu3D::SkimStats) == 8 * 4, "eight counters");
    memcpy(out, &Gpu3D::skimStats, sizeof(Gpu3D::SkimStats));
}
}
#endif
// dec05-gasm (headless geomws=0|1; DEVNOTES "finishList's W shifts made when the polygons are added"): finishList
// takes each polygon's W shift from wsSide (below) where it was recorded; read at each finishList
extern "C" { int nds_geom_ws = 1; }
// dec06-geomcuts item 1 (headless geomskimpays=N): a skim over the recording (skimStream, the build's) of fewer than N
// polygons makes the engine pass over the next dropped polygons (SKIM_BACKOFF); 8 is the eager skim's rule (SKIM_PAYS).
// Which skims start is no proof obligation (DEVNOTES "Geometry that never reaches the screen", item 6): time only
extern "C" { int nds_geom_skim_pays = 1; }
extern "C" { int nds_geom_skim_diff = 1; } // (headless geomskimdiff=0|1: the skim over the recording takes VTX_DIFF)
#ifdef GEOM_CHECK
extern "C" { uint64_t geom_ws_used; } // (the geom suite's count of the W shifts finishList took from wsSide)
#endif
#ifdef GEOM_LZPROBE
LzProbe lzp;
static int lzpCaller;
#endif
// Headless geomlogs=0 selects the original ARM table and C++ log writer.
extern "C" { int nds_geomlogs = 1; }
#ifdef V35_LIVE
#ifndef V35_BYPASS
#define V35_BYPASS 1
#endif
#include "v35_key.inc"
#endif
static uint8_t lazyTab[0x100], logTab[0x100]; // dec05-geom round 2 ("lazyRun" below): made by lazyTabInit
void Gpu3D::skimInit() {
#ifdef V35_LIVE
    live35::clear();
#endif
#ifndef GEOM_STANDALONE
    skimArm = nds_geom_skim != 0; // (the standalone programs set skimArm themselves; on by default)
    geomLazy = (uint8_t)nds_geom_lazy; // (round 2; the same: 0 off, 1 where it pays, 2 always)
#endif
    lazyTabInit();
    GEOM_LIGHT_STALE(); GEOM_DIR_STALE(); GEOM_CLIP_STALE(); wsReset(); // (dec05-gasm: an engine freed without its destructor may have had these addresses)
    // a new engine starts its tries afresh (the counters are the program's, like the window: one engine skims at a time)
    if (!skimSt.owner) skimSt.backoff = 0;
}
Gpu3D::SkimState Gpu3D::skimSt;
Gpu3D::SkimStats Gpu3D::skimStats;

Gpu3D::~Gpu3D() {
#ifdef V35_LIVE
    live35::clear();
#endif
    if (skimSt.owner == this) skimSt.owner = nullptr;
    wsReset(); // (dec05-gasm: an engine made later may have these addresses)
    free(recWord[0]);
    free(dlArena);
    free(gxqRaw);
}

bool Gpu3D::recAlloc() {
    // geom2: the two recordings in one block, taken at the first skip (GEOM_REC_BYTES; none without a skip); geom3:
    // the matrix log and the compaction's list after them
    // (review-dec05-C F1: asked for once: the lazy path's policy would ask again at every swap, at the frame's plan and
    // at RAM_COUNT reads, each a failing 456 KB malloc; without the block the engine is eager, the lazy path off)
    if (skipStats.recordFail) return false;
    void *b = malloc(GEOM_REC_BYTES);
    if (!b) { skipStats.recordFail++; geomLazy = 0; return false; }
    recWord[0] = static_cast<uint32_t*>(b);
    recWord[1] = recWord[0] + GEOM_REC_WORDS;
    recCmd[0] = reinterpret_cast<uint8_t*>(recWord[1] + GEOM_REC_WORDS);
    recCmd[1] = recCmd[0] + GEOM_REC_CMDS;
    // (after the command bytes: runCommandsSkip reads the byte past a recording's last, GEOM_REC_CMDS % 4 == 0)
    mtxOps = reinterpret_cast<uint32_t*>(recCmd[1] + GEOM_REC_CMDS);
    stateLog = mtxOps + GEOM_OPS;
    return true;
}

Matrix Matrix::operator*(Matrix &mtx) {
    // Multiply 2 matrices
    Matrix result;
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 4; x++) {
            uint64_t acc = (uint64_t)((int64_t)data[y * 4 + 0] * mtx.data[0 + x])
                         + (uint64_t)((int64_t)data[y * 4 + 1] * mtx.data[4 + x])
                         + (uint64_t)((int64_t)data[y * 4 + 2] * mtx.data[8 + x])
                         + (uint64_t)((int64_t)data[y * 4 + 3] * mtx.data[12 + x]);
            result.data[y * 4 + x] = (int64_t)acc >> 12;
        }
    return result;
}

int32_t Vector::operator*(Vector &vtr) {
    // Multiply 2 vectors
    uint64_t acc = (uint64_t)((int64_t)x * vtr.x) + (uint64_t)((int64_t)y * vtr.y) + (uint64_t)((int64_t)z * vtr.z);
    return (int64_t)acc >> 12;
}

Vector Vector::operator*(Matrix &mtx) {
    // Multiply a vector with a matrix
    Vector result;
    result.x = (int64_t)((uint64_t)((int64_t)x * mtx.data[0]) + (uint64_t)((int64_t)y * mtx.data[4]) + (uint64_t)((int64_t)z * mtx.data[8])) >> 12;
    result.y = (int64_t)((uint64_t)((int64_t)x * mtx.data[1]) + (uint64_t)((int64_t)y * mtx.data[5]) + (uint64_t)((int64_t)z * mtx.data[9])) >> 12;
    result.z = (int64_t)((uint64_t)((int64_t)x * mtx.data[2]) + (uint64_t)((int64_t)y * mtx.data[6]) + (uint64_t)((int64_t)z * mtx.data[10])) >> 12;
    return result;
}

Vertex Vertex::operator*(Matrix &mtx) {
    // Multiply a vertex with a matrix
    Vertex result = *this;
    result.x = ((int64_t)x * mtx.data[0] + (int64_t)y * mtx.data[4] + (int64_t)z * mtx.data[8] + (int64_t)w * mtx.data[12]) >> 12;
    result.y = ((int64_t)x * mtx.data[1] + (int64_t)y * mtx.data[5] + (int64_t)z * mtx.data[9] + (int64_t)w * mtx.data[13]) >> 12;
    result.z = ((int64_t)x * mtx.data[2] + (int64_t)y * mtx.data[6] + (int64_t)z * mtx.data[10] + (int64_t)w * mtx.data[14]) >> 12;
    result.w = ((int64_t)x * mtx.data[3] + (int64_t)y * mtx.data[7] + (int64_t)z * mtx.data[11] + (int64_t)w * mtx.data[15]) >> 12;
    return result;
}

const uint8_t Gpu3D::paramCounts[] = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, // 0x00-0x0F
    1, 0, 1, 1, 1, 0, 16, 12, 16, 12, 9, 3, 3, 0, 0, 0, // 0x10-0x1F
    1, 1, 1, 2, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, // 0x20-0x2F
    1, 1, 1, 1, 32, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, // 0x30-0x3F
    1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, // 0x40-0x4F
    1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, // 0x50-0x5F
    1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, // 0x60-0x6F
    3, 2, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, // 0x70-0x7F
};

void Gpu3D::GX_BODY(saveState)(FILE *file) {
    if (__builtin_expect(gxqOpen, 0)) gxqClose(); // (geom-lazy: the stage's words first)
    if (__builtin_expect(dlOpenWords, 0)) dlCloseOpen();
    if (__builtin_expect(gxPending, 0)) gxDrain();
    // geom2: a state holds NooDS's lists: build what skip mode left unbuilt (the run goes on building them)
    materialiseOut();
    materialiseIn();
    if (skimPlane) skimExit(); // dec05-geom: and what a skim left unbuilt (the stale entries, savedPolygon, savedVertex)
#ifdef V35_LIVE
    live35::ensureSaveState(this, polygonsIn == polygons2 ? 1 : 0, vertexCountIn, polygonCountIn,
                            vertexCountOut, polygonCountOut, vertices1, vertices2, polygons1, polygons2);
#endif
    // Write state data to the file
    fwrite(&state, sizeof(state), 1, file);
    fwrite(&pipeSize, sizeof(pipeSize), 1, file);
    fwrite(&testQueue, sizeof(testQueue), 1, file);
    fwrite(&matrixQueue, sizeof(matrixQueue), 1, file);
    fwrite(&matrixMode, sizeof(matrixMode), 1, file);
    fwrite(&clipDirty, sizeof(clipDirty), 1, file);
    fwrite(&projection, sizeof(projection), 1, file);
    fwrite(&projectionStack, sizeof(projectionStack), 1, file);
    fwrite(&coordinate, sizeof(coordinate), 1, file);
    fwrite(coordinateStack, sizeof(Matrix), sizeof(coordinateStack) / sizeof(Matrix), file);
    fwrite(&direction, sizeof(direction), 1, file);
    fwrite(directionStack, sizeof(Matrix), sizeof(coordinateStack) / sizeof(Matrix), file);
    fwrite(&texture, sizeof(texture), 1, file);
    fwrite(&textureStack, sizeof(textureStack), 1, file);
    fwrite(&clip, sizeof(clip), 1, file);
    fwrite(verticesIn, sizeof(Vertex), sizeof(vertices1) / sizeof(Vertex), file);
    fwrite(verticesOut, sizeof(Vertex), sizeof(vertices2) / sizeof(Vertex), file);
    fwrite(&vertexCountIn, sizeof(vertexCountIn), 1, file);
    fwrite(&vertexCountOut, sizeof(vertexCountOut), 1, file);
    fwrite(&processCount, sizeof(processCount), 1, file);
    fwrite(polygonsIn, sizeof(_Polygon), sizeof(polygons1) / sizeof(_Polygon), file);
    fwrite(polygonsOut, sizeof(_Polygon), sizeof(polygons2) / sizeof(_Polygon), file);
    fwrite(&polygonCountIn, sizeof(polygonCountIn), 1, file);
    fwrite(&polygonCountOut, sizeof(polygonCountOut), 1, file);
    fwrite(&savedVertex, sizeof(savedVertex), 1, file);
    fwrite(&savedPolygon, sizeof(savedPolygon), 1, file);
    fwrite(&s, sizeof(s), 1, file);
    fwrite(&t, sizeof(t), 1, file);
    fwrite(&vertexCount, sizeof(vertexCount), 1, file);
    fwrite(&clockwise, sizeof(clockwise), 1, file);
    fwrite(&polygonType, sizeof(polygonType), 1, file);
    fwrite(&textureCoordMode, sizeof(textureCoordMode), 1, file);
    fwrite(&polygonAttr, sizeof(polygonAttr), 1, file);
    fwrite(&enabledLights, sizeof(enabledLights), 1, file);
    fwrite(&renderBack, sizeof(renderBack), 1, file);
    fwrite(&renderFront, sizeof(renderFront), 1, file);
    fwrite(&diffuseColor, sizeof(diffuseColor), 1, file);
    fwrite(&ambientColor, sizeof(ambientColor), 1, file);
    fwrite(&specularColor, sizeof(specularColor), 1, file);
    fwrite(&emissionColor, sizeof(emissionColor), 1, file);
    fwrite(&shininessEnabled, sizeof(shininessEnabled), 1, file);
    fwrite(lightVector, sizeof(Vector), sizeof(lightVector) / sizeof(Vector), file);
    fwrite(halfVector, sizeof(Vector), sizeof(halfVector) / sizeof(Vector), file);
    fwrite(lightColor, 4, sizeof(lightColor) / 4, file);
    fwrite(shininess, 1, sizeof(shininess), file);
    fwrite(viewport, 2, sizeof(viewport) / 2, file);
    fwrite(viewportNext, 2, sizeof(viewportNext) / 2, file);
    fwrite(&gxFifo, sizeof(gxFifo), 1, file);
    fwrite(&gxStat, sizeof(gxStat), 1, file);
    fwrite(posResult, 4, sizeof(posResult) / 4, file);
    fwrite(vecResult, 2, sizeof(vecResult) / 2, file);
    fwrite(&gxFifoCount, sizeof(gxFifoCount), 1, file);
    // As SaveStates::writeFifo: the entry count, then the entries (8 bytes each)
    // (gx1: never more than the ring holds. A count that underflowed, 2026-11-29 with a broken scheduler, wrote 2^32
    // entries, 34 GB, and took the machine's memory as page cache; such a state is saved with an empty FIFO)
    uint32_t fifoCount = fifo.size();
    if (fifoCount > fifo.cap) {
        LOG_CRIT("Gpu3D::saveState: FIFO count %u over the ring's %u entries, saved as 0\n", fifoCount, fifo.cap);
        fifoCount = 0;
    }
    fwrite(&fifoCount, sizeof(fifoCount), 1, file);
    for (uint32_t i = 0; i < fifoCount; i++)
        fwrite(&fifo[i], sizeof(Entry), 1, file);
}

void Gpu3D::GX_BODY(loadState)(FILE *file) {
#ifdef V35_LIVE
    live35::clear();
#endif
    if (__builtin_expect(gxqOpen, 0)) gxqClose(); // (geom-lazy: the stage's words first)
    // dec05-geom: a skim belongs to the state being replaced (and the tries start afresh: a state loaded twice is
    // skimmed the same way twice)
    if (skimPlane) { skimPlane = 0; skimSt.owner = nullptr; }
    if (!skimSt.owner) skimSt.backoff = 0;
    if (skimArm) skimArm = 1;
    // Read state data from the file
    fread(&state, sizeof(state), 1, file);
    fread(&pipeSize, sizeof(pipeSize), 1, file);
    fread(&testQueue, sizeof(testQueue), 1, file);
    fread(&matrixQueue, sizeof(matrixQueue), 1, file);
    fread(&matrixMode, sizeof(matrixMode), 1, file);
    fread(&clipDirty, sizeof(clipDirty), 1, file);
    fread(&projection, sizeof(projection), 1, file);
    fread(&projectionStack, sizeof(projectionStack), 1, file);
    fread(&coordinate, sizeof(coordinate), 1, file);
    fread(coordinateStack, sizeof(Matrix), sizeof(coordinateStack) / sizeof(Matrix), file);
    fread(&direction, sizeof(direction), 1, file); GEOM_DIR_STALE();
    fread(directionStack, sizeof(Matrix), sizeof(coordinateStack) / sizeof(Matrix), file);
    fread(&texture, sizeof(texture), 1, file);
    fread(&textureStack, sizeof(textureStack), 1, file);
    fread(&clip, sizeof(clip), 1, file); GEOM_CLIP_STALE();
    fread(vertices1, sizeof(Vertex), sizeof(vertices1) / sizeof(Vertex), file);
    fread(vertices2, sizeof(Vertex), sizeof(vertices2) / sizeof(Vertex), file);
    fread(&vertexCountIn, sizeof(vertexCountIn), 1, file);
    fread(&vertexCountOut, sizeof(vertexCountOut), 1, file);
    fread(&processCount, sizeof(processCount), 1, file);
    fread(polygons1, sizeof(_Polygon), sizeof(polygons1) / sizeof(_Polygon), file);
    fread(polygons2, sizeof(_Polygon), sizeof(polygons2) / sizeof(_Polygon), file);
    fread(&polygonCountIn, sizeof(polygonCountIn), 1, file);
    fread(&polygonCountOut, sizeof(polygonCountOut), 1, file);
    fread(&savedVertex, sizeof(savedVertex), 1, file);
    fread(&savedPolygon, sizeof(savedPolygon), 1, file);
    savedPolygon.pad_ = 0;
    geomListGen++;
    fread(&s, sizeof(s), 1, file);
    fread(&t, sizeof(t), 1, file);
    fread(&vertexCount, sizeof(vertexCount), 1, file);
    fread(&clockwise, sizeof(clockwise), 1, file);
    fread(&polygonType, sizeof(polygonType), 1, file);
    fread(&textureCoordMode, sizeof(textureCoordMode), 1, file);
    fread(&polygonAttr, sizeof(polygonAttr), 1, file);
    fread(&enabledLights, sizeof(enabledLights), 1, file);
    fread(&renderBack, sizeof(renderBack), 1, file);
    fread(&renderFront, sizeof(renderFront), 1, file);
    fread(&diffuseColor, sizeof(diffuseColor), 1, file);
    fread(&ambientColor, sizeof(ambientColor), 1, file);
    fread(&specularColor, sizeof(specularColor), 1, file);
    fread(&emissionColor, sizeof(emissionColor), 1, file);
    fread(&shininessEnabled, sizeof(shininessEnabled), 1, file);
    fread(lightVector, sizeof(Vector), sizeof(lightVector) / sizeof(Vector), file); GEOM_LIGHT_STALE();
    fread(halfVector, sizeof(Vector), sizeof(halfVector) / sizeof(Vector), file);
    fread(lightColor, 4, sizeof(lightColor) / 4, file);
    fread(shininess, 1, sizeof(shininess), file);
    fread(viewport, 2, sizeof(viewport) / 2, file);
    fread(viewportNext, 2, sizeof(viewportNext) / 2, file);
    fread(&gxFifo, sizeof(gxFifo), 1, file);
    fread(&gxStat, sizeof(gxStat), 1, file);
    fread(posResult, 4, sizeof(posResult) / 4, file);
    fread(vecResult, 2, sizeof(vecResult) / 2, file);
    fread(&gxFifoCount, sizeof(gxFifoCount), 1, file);
    // As SaveStates::readFifo
    fifo.clear();
    uint32_t fifoCount = 0;
    fread(&fifoCount, sizeof(fifoCount), 1, file);
    for (uint32_t i = 0; i < fifoCount; i++) {
        Entry e(0, 0);
        fread(&e, sizeof(Entry), 1, file);
        fifo.push_back(e);
    }

    // geom2: a loaded state is built in full (its lists are NooDS's: saveState builds them first)
    gxPending = false;
    gxDone = 0; // (geom-eager: the ring is the file's)
    lazyPart = 0;
    geomFlags = 0;
    outPending = false;
    mtxOpN = mtxOpDone = stateN = 0;
    stateFull = false;
    execC = execW = 0;
    groupRem = 0;
    dlReset();

    wsReset(); // (dec05-gasm: the lists came from the file)

    // Reset vertex and polygon buffers
    verticesIn = vertices1;
    verticesOut = vertices2;
    polygonsIn = polygons1;
    polygonsOut = polygons2;

    // Rebuild the derived state (M6)
    updateLightTerms();
    triRem = 3 - (uint8_t)((uint32_t)vertexCount % 3);
}

uint32_t Gpu3D::rgb5ToRgb6(uint16_t color) {
    // Convert an RGB5 value to an RGB6 value (the way the 3D engine does it)
    uint8_t r = ((color >> 0) & 0x1F) * 2; if (r > 0) r++;
    uint8_t g = ((color >> 5) & 0x1F) * 2; if (g > 0) g++;
    uint8_t b = ((color >> 10) & 0x1F) * 2; if (b > 0) b++;
    return (b << 12) | (g << 6) | r;
}

// The interpolation of intersection() with divisor type R (GeomDiv32 when the quotients are interpolations between
// 32-bit values, GeomRecipS64 otherwise): exact identity coord = -Sign * w on the active clip plane when no 32-bit
// overflow occurred, plus exact equal-endpoint skips on x/y/z/w/s/t/color.
template <class R>
static inline Vertex intersectPlane(const R &rd, int64_t d1, int64_t d2, const Vertex *vtx1, const Vertex *vtx2, int plane, bool useId) {
    Vertex vertex;
    int32_t w = (vtx1->w == vtx2->w) ? vtx1->w : (int32_t)rd.div(((d2 * vtx1->w) - (d1 * vtx2->w)));
    vertex.w = w;
    int32_t idVal = (plane & 1) ? w : -w;
    int axis = useId ? (plane >> 1) : -1;
    vertex.x = (axis == 0) ? idVal : (vtx1->x == vtx2->x) ? vtx1->x : (int32_t)rd.div(((d2 * vtx1->x) - (d1 * vtx2->x)));
    vertex.y = (axis == 1) ? idVal : (vtx1->y == vtx2->y) ? vtx1->y : (int32_t)rd.div(((d2 * vtx1->y) - (d1 * vtx2->y)));
    vertex.z = (axis == 2) ? idVal : (vtx1->z == vtx2->z) ? vtx1->z : (int32_t)rd.div(((d2 * vtx1->z) - (d1 * vtx2->z)));
    vertex.s = (vtx1->s == vtx2->s) ? vtx1->s : (int16_t)rd.div(((d2 * vtx1->s) - (d1 * vtx2->s)));
    vertex.t = (vtx1->t == vtx2->t) ? vtx1->t : (int16_t)rd.div(((d2 * vtx1->t) - (d1 * vtx2->t)));

    // Interpolate the vertex color (exact skip when RGB6 matches: ((d2 - d1) * c) / (d2 - d1) == c)
    if (((vtx1->color ^ vtx2->color) & 0x3FFFFu) == 0) {
        vertex.color = vtx1->color;
    }
    else {
        uint8_t r = rd.div(((d2 * ((vtx1->color >> 0) & 0x3F)) - (d1 * ((vtx2->color >> 0) & 0x3F))));
        uint8_t g = rd.div(((d2 * ((vtx1->color >> 6) & 0x3F)) - (d1 * ((vtx2->color >> 6) & 0x3F))));
        uint8_t b = rd.div(((d2 * ((vtx1->color >> 12) & 0x3F)) - (d1 * ((vtx2->color >> 12) & 0x3F))));
        vertex.color = (vtx1->color & 0xFC0000) | (b << 12) | (g << 6) | r;
    }
    return vertex;
}

static __attribute__((noinline)) Vertex intersectionPlane(const Vertex *vtx1, const Vertex *vtx2, int32_t val1, int32_t val2, int plane) {
    // Calculate the interpolation coefficients (preserving NooDS's 32-bit signed val + w semantics)
    int64_t d1 = (int32_t)((uint32_t)val1 + (uint32_t)vtx1->w);
    int64_t d2 = (int32_t)((uint32_t)val2 + (uint32_t)vtx2->w);
    if (d2 == d1) return *vtx1;
    // Exact clip-plane identity holds whenever |coord|, |w| < 0x3FFFFFFF (no 32-bit negation or addition overflow)
    bool useId = false;
    if (plane >= 0 &&
        ((uint32_t)vtx1->w + 0x3FFFFFFFu < 0x7FFFFFFEu) &&
        ((uint32_t)vtx2->w + 0x3FFFFFFFu < 0x7FFFFFFEu)) {
        int32_t c1 = (plane < 2) ? vtx1->x : (plane < 4) ? vtx1->y : vtx1->z;
        int32_t c2 = (plane < 2) ? vtx2->x : (plane < 4) ? vtx2->y : vtx2->z;
        useId = ((uint32_t)c1 + 0x3FFFFFFFu < 0x7FFFFFFEu) &&
                ((uint32_t)c2 + 0x3FFFFFFFu < 0x7FFFFFFEu);
    }
    if ((d1 ^ d2) < 0 || d1 == 0 || d2 == 0) {
        GeomDiv32 rd;
        rd.set(d2 - d1);
        return intersectPlane(rd, d1, d2, vtx1, vtx2, plane, useId);
    }
    GeomRecipS64 rd;
    rd.set(d2 - d1);
    return intersectPlane(rd, d1, d2, vtx1, vtx2, plane, useId);
}

Vertex Gpu3D::intersection(Vertex *vtx1, Vertex *vtx2, int32_t val1, int32_t val2) {
    return intersectionPlane(vtx1, vtx2, val1, val2, -1);
}

static inline int32_t neg32(int32_t x) { return (int32_t)(0u - (uint32_t)x); }

static inline uint32_t clipOutcode(const Vertex *v, uint32_t *rejOut) {
    int32_t vx = v->x, vy = v->y, vz = v->z, vw = v->w, nw = neg32(vw);
    uint32_t oc = 0;
    if (vx < nw) oc |= 1u;
    if (neg32(vx) < nw) oc |= 2u;
    if (vy < nw) oc |= 4u;
    if (neg32(vy) < nw) oc |= 8u;
    if (vz < nw) oc |= 16u;
    if (neg32(vz) < nw) oc |= 32u;
    // Conservative sound trivial reject: plane 0 is exact (no prior clip passes); planes 1..5 require ALL four
    // coordinates of every vertex to have |c| < 0x3FFFFFFF (so no prior clip pass can overflow 32-bit val + w
    // and turn interpolation into extrapolation) plus margin -12 for integer truncation across prior passes.
    uint32_t rej = oc & 1u;
    uint32_t maxAbs = ((uint32_t)(vx ^ (vx >> 31))) | ((uint32_t)(vy ^ (vy >> 31))) |
                      ((uint32_t)(vz ^ (vz >> 31))) | ((uint32_t)(vw ^ (vw >> 31)));
    if ((oc & 0x3Eu) && maxAbs < 0x3FFFFFFFu) {
        if (-vx + vw < -12) rej |= 2u;
        if (vy + vw < -12) rej |= 4u;
        if (-vy + vw < -12) rej |= 8u;
        if (vz + vw < -12) rej |= 16u;
        if (-vz + vw < -12) rej |= 32u;
    }
    *rejOut = rej;
    return oc;
}

template <int Axis, int Sign>
static inline int clipPlane(const Vertex *src, int oldSize, Vertex *dst, bool *clip, bool knownOut) {
    auto getVal = [](const Vertex *v) -> int32_t {
        int32_t c = (Axis == 0) ? v->x : (Axis == 1) ? v->y : v->z;
        return (Sign > 0) ? c : neg32(c);
    };
    if (!knownOut) {
        bool all = true;
        for (int j = 0; j < oldSize; j++) {
            if (getVal(&src[j]) < neg32(src[j].w)) { all = false; break; }
        }
        if (all) return -1; // unchanged
    }
    int n = 0;
    const Vertex *previous = &src[oldSize - 1];
    int32_t previousVal = getVal(previous);
    bool prevIn = previousVal >= neg32(previous->w);
    for (int j = 0; j < oldSize; j++) {
        const Vertex *current = &src[j];
        int32_t currentVal = getVal(current);
        bool curIn = currentVal >= neg32(current->w);
        if (curIn) {
            if (!prevIn) {
                dst[n++] = intersectionPlane(current, previous, currentVal, previousVal, Axis * 2 + (Sign < 0));
                *clip = true;
            }
            dst[n++] = *current;
        }
        else if (prevIn) {
            dst[n++] = intersectionPlane(current, previous, currentVal, previousVal, Axis * 2 + (Sign < 0));
            *clip = true;
        }
        previous = current;
        previousVal = currentVal;
        prevIn = curIn;
    }
    return n;
}

GEOM_REPLACED_WEAK bool Gpu3D::clipPolygon(Vertex *unclipped, Vertex *clipped, uint8_t *size) {
    // NooDS's clipper (Sutherland-Hodgman against -w <= x, y, z <= w): 6-bit outcodes for fast trivial accept/reject
    // and plane skipping, templated per-plane passes with clip-plane coord identity, ping-pong directly with clipped.
    int n = *size;
    uint32_t allOr = 0, allRej = 0x3Fu;
    for (int j = 0; j < n; j++) {
        uint32_t rej;
        allOr |= clipOutcode(&unclipped[j], &rej);
        allRej &= rej;
    }
    if (allOr == 0) {
        for (int j = 0; j < n; j++) clipped[j] = unclipped[j];
        return false;
    }
    if (allRej != 0) {
        *size = 0;
        return false;
    }

    alignas(Vertex) uint8_t bufA[GEOM_CLIP_MAX * sizeof(Vertex)];
    Vertex *src = unclipped, *dst = clipped, *spare = reinterpret_cast<Vertex*>(bufA);
    bool clip = false, ran = false;

#define RUN_PLANE(Bit, Axis, Sign) do { \
        if (ran || (allOr & (1u << (Bit)))) { \
            int r = clipPlane<(Axis), (Sign)>(src, n, dst, &clip, !ran); \
            if (r >= 0) { \
                n = r; \
                if (n == 0) { *size = 0; return clip; } \
                src = dst; dst = spare; spare = src; \
                ran = true; \
            } \
        } \
    } while (0)

    RUN_PLANE(0, 0,  1);
    RUN_PLANE(1, 0, -1);
    RUN_PLANE(2, 1,  1);
    RUN_PLANE(3, 1, -1);
    RUN_PLANE(4, 2,  1);
    RUN_PLANE(5, 2, -1);
#undef RUN_PLANE

    if (src != clipped)
        for (int j = 0; j < n; j++) clipped[j] = src[j];
    *size = (uint8_t)n;
    return clip;
}

// Cold geometry commands (dec02-geom): kept out-of-line so runCommands() stays compact in I-cache.
void Gpu3D::execCommandSlow(uint32_t command, uint32_t param, const uint32_t *params) {
    switch (command) {
        case 0x16: mtxLoad44Cmd(params); break; // MTX_LOAD_4x4
        case 0x17: mtxLoad43Cmd(params); break; // MTX_LOAD_4x3
        case 0x18: mtxMult44Cmd(params); break; // MTX_MULT_4x4
        case 0x19: mtxMult43Cmd(params); break; // MTX_MULT_4x3
        case 0x1A: mtxMult33Cmd(params); break; // MTX_MULT_3x3
        case 0x1B: mtxScaleCmd(params); break; // MTX_SCALE
        case 0x1C: mtxTransCmd(params); break; // MTX_TRANS
        case 0x2A: texImageParamCmd(param); break; // TEXIMAGE_PARAM
        case 0x30: difAmbCmd(param); break; // DIF_AMB
        case 0x31: speEmiCmd(param); break; // SPE_EMI
        case 0x32: lightVectorCmd(param); break; // LIGHT_VECTOR
        case 0x33: lightColorCmd(param); break; // LIGHT_COLOR
        case 0x34: shininessCmd(params); break; // SHININESS
        case 0x50: swapBuffersCmd(param); break; // SWAP_BUFFERS
        case 0x60: viewportCmd(param); break; // VIEWPORT
        case 0x70: boxTestCmd(params); break; // BOX_TEST
        case 0x71: posTestCmd(params); break; // POS_TEST
        case 0x72: vecTestCmd(param); break; // VEC_TEST

    default:
        LOG_CRIT("Unknown GXFIFO command: 0x%X\n", command);
        break;
    }
}

// One geometry command (runCommands, and the replay of a skipped stretch). params: the command's parameters when it
// takes more than one; param: its only one (or the entry's word for one that takes none)
__attribute__((always_inline)) inline void Gpu3D::execCommand(uint32_t command, uint32_t param, const uint32_t *params) {
    GEOM_PROBE_EV(command, param, params ? params[1] : 0);
    switch (command) {
        case 0x10: mtxModeCmd(param); break; // MTX_MODE
        case 0x11: mtxPushCmd(); break; // MTX_PUSH
        case 0x12: mtxPopCmd(param); break; // MTX_POP
        case 0x13: mtxStoreCmd(param); break; // MTX_STORE
        case 0x14: mtxRestoreCmd(param); break; // MTX_RESTORE
        case 0x15: mtxIdentityCmd(); break; // MTX_IDENTITY
        case 0x20: savedVertex.color = rgb5ToRgb6(param); break; // COLOR
        case 0x21: normalCmd(param); break; // NORMAL
        case 0x22: texCoordCmd(param); break; // TEXCOORD
        case 0x23: // VTX_16
            savedVertex.x = (int16_t)(params[0] >> 0);
            savedVertex.y = (int16_t)(params[0] >> 16);
            savedVertex.z = (int16_t)(params[1]);
            addVertex();
            break;
        case 0x24: // VTX_10
            savedVertex.x = (int16_t)((param & 0x000003FF) << 6);
            savedVertex.y = (int16_t)((param & 0x000FFC00) >> 4);
            savedVertex.z = (int16_t)((param & 0x3FF00000) >> 14);
            addVertex();
            break;
        case 0x25: // VTX_XY
            savedVertex.x = (int16_t)(param >> 0);
            savedVertex.y = (int16_t)(param >> 16);
            addVertex();
            break;
        case 0x26: // VTX_XZ
            savedVertex.x = (int16_t)(param >> 0);
            savedVertex.z = (int16_t)(param >> 16);
            addVertex();
            break;
        case 0x27: // VTX_YZ
            savedVertex.y = (int16_t)(param >> 0);
            savedVertex.z = (int16_t)(param >> 16);
            addVertex();
            break;
        case 0x28: vtxDiffCmd(param); break; // VTX_DIFF
        case 0x29: polygonAttr = param; break; // POLYGON_ATTR
        case 0x2B: savedPolygon.paletteAddr = param & 0x00001FFF; break; // PLTT_BASE
        case 0x40: beginVtxsCmd(param); break; // BEGIN_VTXS
        case 0x41: break; // END_VTXS
        default: execCommandSlow(command, param, params); break;
    }
}

// The end of a batch (runCommands, runCommandsSkip): the FIFO's new state, its status bits, DMA, IRQ, the CPU halt
// and the next batch
template <bool InSkip>
__attribute__((always_inline)) inline void Gpu3D::batchEnd(uint32_t head, uint32_t size, uint32_t pipe, uint32_t cycles) {
    fifo.head = size ? head : 0;
    fifo.count = size;
    pipeSize = pipe;

    // Update the FIFO status
    uint32_t queued = size - pipe;
    gxStat = (gxStat & ~0x01FF0000) | (queued << 16); // FIFO entries
    if (queued == 0) gxStat |= BIT(26); // FIFO empty
    if (size == 0) gxStat &= ~BIT(27); // Commands not executing

    // If the FIFO becomes less than half full, trigger GXFIFO DMA transfers
    // If the FIFO is already less than half full when a DMA starts, it will automatically activate
    if (queued < 128 && !(gxStat & BIT(25))) {
        gxStat |= BIT(25);
        GX_DMA();
    }

    // Send a GXFIFO interrupt if enabled
    switch ((gxStat & 0xC0000000) >> 30) {
        case 1: if (gxStat & BIT(25)) GX_IRQ(); break;
        case 2: if (gxStat & BIT(26)) GX_IRQ(); break;
    }

    // Unhalt the CPU if the FIFO was full but now has space free
    if (queued <= 256)
        GX_UNHALT();

    // Keep executing commands as long as they're ready (geom3: in skip mode the front is the recording's)
    if (state != GX_HALTED) {
        if (size != 0 && size >= paramCounts[InSkip ? recCmd[recIn][execC] : fifo.frontCommand()])
            GX_SCHEDULE(cycles);
        else
            state = GX_IDLE;
    }
}


__attribute__((noinline)) uint32_t Gpu3D::runVertexPairs(const Entry *first, uint32_t n) {
    const Entry *p = first, *end = first + (n & ~1u);
    do {
        uint32_t vtx = p[1].command;
#ifdef GEOM_CHECK
        for (int i = 0; i < 2; i++) {
            uint32_t *c = ckCmd[ckCmdPos++ & 15];
            c[0] = p[i].command; c[1] = p[i].param; c[2] = 0; geomCheckStats.commands++;
        }
#endif
        GEOM_PROBE_EV(0x22, p[0].param, 0);
        GEOM_PROBE_EV(vtx, p[1].param, 0);
        texCoordCmd(p[0].param);
        if (vtx == 0x25) vtxXYCmd(p[1].param);
        else if (vtx == 0x26) vtxXZCmd(p[1].param);
        else vtxYZCmd(p[1].param);
        p += 2;
    } while (p != end && p[0].command == 0x22 && uint32_t(p[1].command - 0x25) <= 2 && !skimPlane);
    return p - first;
}

// geom-eager: a drain's start with entries the direct loop executed at the FIFO's front (as runCommands would have,
// in order: directRun): passed over. True: the batch ended here, nothing after them can run (the engine halted by
// their SWAP_BUFFERS, or the next command not whole); else runCommands goes on from the next entry. Either way they
// were a run's commands (stretchRuns: runCommands' done is then at least 1, or counted here)
bool Gpu3D::directSkip() {
    uint32_t size = fifo.count - gxDone, head = (fifo.head + gxDone) & (fifo.cap - 1);
    gxDone = 0;
    fifo.head = head;
    fifo.count = size;
    if (size != 0 && state != GX_HALTED && size >= paramCounts[fifo.buf[head].command]) return false;
    stretchRuns++;
    batchEnd<false>(head, size, size < 4 ? size : 4u, 0);
    return true;
}

void Gpu3D::GX_BODY(runCommands)() {
    if (__builtin_expect(gxqOpen, 0)) gxqClose(); // (geom-lazy: the stage's words first)
    PROF_SCOPE(PB_GEOM); // (fe/prof1; geom2: runCommandsSkip and a replay of a full recording run inside it)
    // geom2: a skipped stretch runs its own loop (geom3: the recording holds the FIFO already; while the matrix log
    // has room for a batch)
    if (__builtin_expect(geomFlags & GF_SKIP, 0)) {
        if (GEOM_OPS - mtxOpN >= GPU3D_BATCH / 2) { runCommandsSkip(); return; }
        skipStats.recordFull++;
        materialiseIn();
    }
    // Run a batch of geometry commands: up to GPU3D_BATCH / 2 commands of 2 cycles each, ended early when the next one's
    // parameters are not all in (geom2: the next command and its count fetched once, at the end of the one before;
    // the batch is scheduled only when the first one's are in). M6: the ring's position and the pipe in registers
    // geom-eager: the leading entries the direct loop executed, passed over (directSkip)
    if (__builtin_expect(gxDone, 0) && directSkip()) return;
    Entry *buf = fifo.buf;
    const uint8_t *const pcTab = paramCounts;
    uint32_t msk = fifo.cap - 1, head = fifo.head, size = fifo.count, size0 = size, pipe = pipeSize;
    uint32_t done = 0, maxCmds = (gxFast == 2) ? 0xFFFFFFFFu : (GPU3D_BATCH / 2);
    uint32_t command = buf[head].command, count = pcTab[command];
    for (;;) {
        // dec05-geom: while a skim is open its loop takes the commands (as many entries, commands and cycles as
        // executing them; it ends itself at the first one it cannot take, which is executed below)
        if (__builtin_expect(skimPlane, 0)) {
            fifo.head = head;
            fifo.count = size;
            done += skimRun(maxCmds - done);
            head = fifo.head;
            size = fifo.count;
            if (!size || done == maxCmds) break;
            command = buf[head].command;
            count = pcTab[command];
            if (size < count) break;
            if (skimPlane) continue; // (the trail's last polygon started the next skim)
        }
        // Consume contiguous TEXCOORD + VTX_XY/XZ/YZ pairs within this batch. These
        // commands each take a single word and cannot halt the geometry engine.
        if (command == 0x22 && size >= 2 && head != msk &&
            uint32_t(buf[head + 1].command - 0x25) <= 2 && done + 1 < maxCmds) {
            uint32_t n = std::min(size, std::min(msk + 1 - head, maxCmds - done));
            n = runVertexPairs(buf + head, n);
            head = (head + n) & msk;
            size -= n;
            done += n;
            if (!size || done == maxCmds) break;
            command = buf[head].command;
            count = pcTab[command];
            if (size < count) break;
            if (__builtin_expect(skimPlane, 0)) continue; // (dec05-geom: the last pair's polygon started a skim)
        }
        if (count <= 1) {
            uint32_t param = buf[head].param;
            head = (head + 1) & msk;
            size--;
#ifdef GEOM_CHECK
            { uint32_t *c = ckCmd[ckCmdPos++ & 15]; c[0] = command; c[1] = param; c[2] = 0; geomCheckStats.commands++; }
#endif
            execCommand(command, param, nullptr);
        }
        else if (command == 0x23) { // VTX_16: 2 params in registers, no params[32] stack copy
            uint32_t p0 = buf[head].param;
            head = (head + 1) & msk;
            uint32_t p1 = buf[head].param;
            head = (head + 1) & msk;
            size -= 2;
#ifdef GEOM_CHECK
            { uint32_t *c = ckCmd[ckCmdPos++ & 15]; c[0] = command; c[1] = p0; c[2] = p1; geomCheckStats.commands++; }
#endif
            GEOM_PROBE_EV(command, p0, p1);
            savedVertex.x = (int16_t)(p0 >> 0);
            savedVertex.y = (int16_t)(p0 >> 16);
            savedVertex.z = (int16_t)(p1);
            addVertex();
        }
        else {
            uint32_t params[32]; // the most any command takes (SHININESS)
            for (uint32_t i = 0; i < count; i++) {
                params[i] = buf[head].param;
                head = (head + 1) & msk;
            }
            size -= count;
#ifdef GEOM_CHECK
            { uint32_t *c = ckCmd[ckCmdPos++ & 15]; c[0] = command; c[1] = params[0]; c[2] = params[1]; geomCheckStats.commands++; }
#endif
            GEOM_PROBE_EV(command, params[0], params[1]);
            execCommandSlow(command, params[0], params);
        }
        if (++done == maxCmds || size == 0 || (gxFast == 2 && state == GX_HALTED)) break;
        command = buf[head].command;
        count = pcTab[command];
        if (size < count) break;
    }
    // O(1) post-loop pipe: size decreases monotonically, so once size < 4 pipe clamps to size;
    // while size >= 4 pipe alternates 3/4 strictly by total entries consumed parity.
    // (round 2, the fast timing: the pipe as full as it can be, whatever the drains before took. NooDS's parity
    // depends on how many entries each batch took, and a fast drain's place is the engine's own choice: with it the
    // FIFO count read while a command is partly in would depend on that choice; DEVNOTES "One geometry run a display list")
    pipe = (size < 4) ? size : (gxFast == 2 ? 4u : 4u - ((pipe + (size0 - size)) & 1u));
    stretchCmds += done; // (round 2, the lazy path's policy: what the eager engine ran since the swap, in how many runs)
    stretchRuns += done != 0;
    batchEnd<false>(head, size, pipe, 2 * done);
}

// ---- dec05-geom: the skim (gpu_3d.h; the proof: DEVNOTES "Geometry that never reaches the screen") ----

// The engine passes over the next 1, 3, 7 ... 127, 254 dropped polygons (skimArm counts them down to 1 in addPolygon
// and clipPolygonSlow: no call, no other data touched) after a skim that did not pay or a dropped polygon no skim
// can start from
enum { SKIM_PAYS = 8 };
#define SKIM_BACKOFF() do { \
        st.backoff = (uint8_t)(st.backoff >= 127 ? 254 : 2 * st.backoff + 1); \
        skimArm = (uint8_t)(1 + st.backoff); \
        skimStats.backoff += st.backoff; \
    } while (0)

// A separate polygon that was not culled has just been dropped (addPolygon, clipPolygonSlow; its vertices are still
// in the list's free entries): start a skim of the polygons that follow if one X or Y plane has all of them beyond
// it. Which plane is a guess (the one this polygon is beyond); what makes a skimmed polygon safe is the loop's test
void Gpu3D::skimEnter() {
    SkimState &st = skimSt;
    SkimCtx &sk = st.sk;
    if (st.owner && st.owner != this) return; // (a test program's other engine has the window)
    uint32_t size = 3 + (polygonType & 1);
    const int32_t *m = clip.data;
    // What the proof assumes: the polygon list not full and room for one polygon's vertices (no vertex or polygon
    // is refused); texture coordinates not made from the normal (mode 2: NORMAL's and TEXCOORD's order matters, the
    // skim keeps only the last of each); the coordinates the next vertex starts from in VTX_16's range; and a clip
    // matrix with which no coordinate of any vertex in that range reaches 2^29 (8 = 32768 / 4096; + 2: the
    // truncation and the margin), so neither the transform's sums nor the tests' wrap and clipOutcode's maxAbs
    // condition holds
    // (every entry of the matrix under 2^24 in size: a column's 8 (|m0| + |m1| + |m2|) + |m3| + 2 is then under 25 *
    // 2^24 + 2 < 2^29)
    uint32_t big = 0;
    for (int j = 0; j < 16; j++) big |= (uint32_t)(m[j] ^ (m[j] >> 31));
    if (__builtin_expect(textureCoordMode == 2 || polygonCountIn >= 2048 || (uint32_t)vertexCountIn + size > 6144 ||
                         (uint32_t)(savedVertex.x + 32768) >= 65536 || (uint32_t)(savedVertex.y + 32768) >= 65536 ||
                         (uint32_t)(savedVertex.z + 32768) >= 65536 || big >= 0x1000000u, 0)) {
        skimStats.refused++;
        skimArm = 32; // (pass over 31)
        skimStats.backoff += 31;
        return;
    }
    // The planes every vertex of the dropped polygon is beyond, by the engine's own tests (clipOutcode's; a guess:
    // the sums may wrap for vertices an earlier matrix made)
    const Vertex *u = &verticesIn[vertexCountIn];
    uint32_t all = 0xF;
    for (uint32_t j = 0; j < size; j++) {
        uint32_t x = (uint32_t)u[j].x, y = (uint32_t)u[j].y, w = (uint32_t)u[j].w;
        all &= (uint32_t)((int32_t)(x + w) < 0) | (uint32_t)((int32_t)(w - x) < -12) << 1 |
               (uint32_t)((int32_t)(y + w) < -12) << 2 | (uint32_t)((int32_t)(w - y) < -12) << 3;
    }
    if (!all) { // (dropped behind the near or far plane, or by its coordinates' size: passed over like a skim of nothing)
        SKIM_BACKOFF();
        return;
    }
    uint32_t p = __builtin_ctz(all), a = p >> 1;
    // The form (DEVNOTES): with S_j = x m[j] + y m[4 + j] + z m[8 + j], the engine's coordinates are c_j = floor(S_j /
    // 4096) + m[12 + j] (no wrap: the matrix is tame). Planes 0 and 2 (c_a + c_w < 0, < -12): T = S_a + S_w + 4096
    // (m[12 + a] + m[15]) has c_a + c_w <= floor(T / 4096), so T < 0 gives c_a + c_w <= -1 and T < -12 * 4096 gives
    // <= -13. Planes 1 and 3 (c_w - c_a < -12): T = S_w - S_a + 4096 (m[15] - m[12 + a]) has c_w - c_a <= floor(T /
    // 4096) + 1, so T < -13 * 4096 gives <= -13. Kept as nthr + A x + B y + C z < 0
    // (the sums in 32 bits: every entry is under 2^24)
    int32_t sg = (p & 1) ? -1 : 1;
    sk.a = m[3] + sg * m[a]; sk.b = m[7] + sg * m[4 + a]; sk.c = m[11] + sg * m[8 + a];
    sk.nthr = (int64_t)(m[15] + sg * m[12 + a] + (p == 0 ? 0 : p & 1 ? 13 : 12)) * 4096;
    skimPlane = (uint8_t)(1 + p);
    st.owner = this;
    st.trail = st.k = 0;
    sk.x = savedVertex.x; sk.y = savedVertex.y; sk.z = savedVertex.z;
    sk.tex = sk.col = sk.hasTex = sk.colCmd = 0;
    sk.size = sk.k = size;
    sk.polys = 0;
    SkimSlot *sl = &st.win[0];
    sk.cur = sl;
    sk.sum = (uintptr_t)&st.win[0] + (uintptr_t)&st.win[1];
    sk.w = &sl->ent[0][0];
    sl->x = sk.x; sl->y = sk.y; sl->z = sk.z;
    sl->tex = sl->col = sl->hasTex = sl->colCmd = 0;
    st.s0 = s; st.t0 = t; st.svS0 = savedVertex.s; st.svT0 = savedVertex.t; st.color0 = savedVertex.color;
    st.vc0 = vertexCount;
    skimStats.starts++;
}

// One of the skim's commands executed as runCommands' loop executes it
inline void Gpu3D::skimExec(uint32_t command, uint32_t param, uint32_t param1) {
    switch (command) {
        case 0x20: savedVertex.color = rgb5ToRgb6(param); break;
        case 0x21: normalCmd(param); break;
        case 0x22: texCoordCmd(param); break;
        case 0x23:
            savedVertex.x = (int16_t)(param >> 0);
            savedVertex.y = (int16_t)(param >> 16);
            savedVertex.z = (int16_t)(param1);
            addVertex();
            break;
        case 0x24: vtx10Cmd(param); break;
        case 0x25: vtxXYCmd(param); break;
        case 0x26: vtxXZCmd(param); break;
        default: vtxYZCmd(param); break;
    }
}

// The commands of one polygon of the window, executed (no skim starts from them)
void Gpu3D::skimPlay(const SkimSlot *slot) {
    uint8_t arm = skimArm;
    skimArm = 0;
#ifdef GEOM_CHECK
    uint64_t submitted = geomCheckStats.submitted; // (counted when they were skimmed)
#endif
    for (const uint32_t *q = &slot->ent[0][0], *end = slot->end; q != end; q += 2) {
        uint32_t c = q[0] & 0xFF, p = q[1], p1 = 0;
        if (c == 0x23) { q += 2; p1 = q[1]; }
        if (c >= 0x23) skimStats.replayed++;
        skimExec(c, p, p1);
    }
#ifdef GEOM_CHECK
    geomCheckStats.submitted = submitted;
#endif
    skimArm = arm;
}

// The state a polygon of the window starts from: its coordinates, and the attributes as the skim's commands before
// it left them (the last TEXCOORD and the last COLOR or NORMAL; with none, the skim's start's, still in place)
#define SKIM_START(sl) do { \
        savedVertex.x = (sl)->x; savedVertex.y = (sl)->y; savedVertex.z = (sl)->z; \
        if ((sl)->hasTex) texCoordCmd((sl)->tex); \
        if ((sl)->colCmd == 0x20) savedVertex.color = rgb5ToRgb6((sl)->col); \
        else if ((sl)->colCmd) normalCmd((sl)->col); \
    } while (0)

// A skim's result for the next tries. Its end executes the last polygon it skimmed (the dead values), so a skim of n
// polygons saves n - 1, and one that starts with its code out of the cache costs about 10,000 cycles of line fills
// (MKDS in the replay bench: 1.8 polygons a skim and 3% more cycles with a backoff only after empty skims; with
// SKIM_PAYS 8 and this ceiling +0.1%, with a ceiling of 62 +0.4%): a skim of fewer than SKIM_PAYS polygons backs off
#define SKIM_SCORE() do { \
        skimStats.polys += sk.polys; \
        skimStats.verts += sk.polys * sk.size; \
        if (sk.polys >= SKIM_PAYS) st.backoff = 0; \
        else SKIM_BACKOFF(); \
    } while (0)

// A whole polygon skimmed: the window's other slot starts the next one
inline void Gpu3D::skimFlip() {
    SkimCtx &sk = skimSt.sk;
    SkimSlot *done = sk.cur, *next = reinterpret_cast<SkimSlot*>(sk.sum - (uintptr_t)done);
    done->end = sk.w;
    sk.cur = next;
    next->x = sk.x; next->y = sk.y; next->z = sk.z;
    next->tex = sk.tex; next->col = sk.col; next->hasTex = sk.hasTex; next->colCmd = sk.colCmd;
    sk.w = &next->ent[0][0];
    sk.k = sk.size;
    sk.polys++;
}

// A vertex failed the test (the loop kept it in the window with the polygon's commands before it): the polygon it
// belongs to is executed from its start, the commands so far here and the rest as they come (skimRun's trail). With
// no skimmed polygon before it, or when the vertex was its last, there is nothing else to restore: the skim is over
void Gpu3D::skimTrailBegin() {
    SkimState &st = skimSt;
    SkimCtx &sk = st.sk;
    SkimSlot *cur = sk.cur;
    cur->end = sk.w;
    SKIM_START(cur);
    vertexCount = st.vc0 + (int)(sk.size * sk.polys);
    skimPlay(cur);
    skimStats.trails++;
    SKIM_SCORE();
    uint32_t executed = sk.size - sk.k + 1;
    if (!sk.polys || executed == sk.size) { skimPlane = 0; st.owner = nullptr; }
    else { st.trail = 1; st.k = (uint8_t)executed; }
}

// End a skim now: the engine's state as full execution has it here. The last whole skimmed polygon and the one being
// formed are executed from the state kept at their start: the two are what full execution's dead values come from
// (the list's entries past its count, savedPolygon's size, first vertex and orientation), and everything live
// (savedVertex, s and t, the strip counter, the vertex count) follows from executing them
void Gpu3D::skimExit() {
    SkimState &st = skimSt;
    SkimCtx &sk = st.sk;
    SkimSlot *cur = sk.cur, *prev = reinterpret_cast<SkimSlot*>(sk.sum - (uintptr_t)cur);
    cur->end = sk.w;
    if (st.trail) {
        // the polygon being formed has been executed so far: out of the list again, the attributes as at the start
        vertexCountIn -= st.k;
        s = st.s0; t = st.t0;
        savedVertex.s = st.svS0; savedVertex.t = st.svT0; savedVertex.color = st.color0;
    }
    else SKIM_SCORE();
    skimStats.exits++;
    const SkimSlot *first = sk.polys ? prev : cur;
    skimPlane = 0;
    st.trail = 0;
    st.owner = nullptr;
    SKIM_START(first);
    vertexCount = st.vc0 + (int)(sk.size * (sk.polys - (sk.polys ? 1 : 0)));
    triRem = 3;
    skimPlay(first);
    if (sk.polys) skimPlay(cur);
}

// What stopped the skim's loop: the run of entries ended (or the window's slot is full: the caller tells by where);
// a vertex failed the test (taken and kept in the window); a command the loop does not take; VTX_16's second word
// is not in; the slot has no room for the command
enum { SKIM_END = 0, SKIM_FAIL = 2, SKIM_OTHER = 3, SKIM_WAIT = 4, SKIM_FULL = 5 };

#if defined(__arm__) && !defined(__thumb__) && !defined(GEOM_SKIM_C)
// The loop (ARM): uint32_t geom_skim_loop(SkimCtx *ctx, const Entry *e, const Entry *eEnd). Entries from e up to eLim
// (the run's end eEnd, or sooner where the slot being filled is full: computed here and at each polygon) while they
// are COLOR, NORMAL, TEXCOORD or VTX_16 / VTX_10 / VTX_XY / VTX_XZ / VTX_YZ whose vertex passes the test. Each entry
// is kept in the window (two words: the entry's first word, whose low byte is the command and whose other bytes the
// ring leaves 0, and its parameter), then: COLOR / NORMAL / TEXCOORD noted as the last one; a vertex's coordinates
// decoded into x, y, z and nthr + a x + b y + c z formed in 64 bits, negative = beyond the plane; every size-th
// vertex the other slot started (as skimFlip). Returns SKIM_END (e reached eLim), SKIM_FAIL (the vertex is taken and
// kept) or SKIM_OTHER (e at the command not taken: one the skim does not know, or a VTX_16 whose second entry is
// past eLim); ctx->e = where it stopped, ctx->n16 = the VTX_16 commands taken. The handlers are 64 bytes apart
// (the dispatch adds the command << 6 to pc); r0 ctx, r1 e, r2 eLim, r3 / r12 the entry (then the form's sum),
// r4-r6 x y z, r7-r9 a b c, r10 w, r11 k, lr scratch
extern "C" uint32_t geom_skim_loop(void *ctx, const Entry *e, const Entry *eEnd);
static_assert(sizeof(Entry) == 8 && offsetof(Entry, param) == 4, "an entry is two words");
__asm__(
    ".section .text.geom_skim_loop,\"ax\",%progbits\n"
    ".arm\n"
    ".p2align 6\n"
    ".space 44\n"
    ".type geom_skim_body, %function\n"
    "geom_skim_body:\n"
    "1:  ldmia r1!, {r3, r12}\n"
    "    sub   lr, r3, #0x20\n"
    "    cmp   lr, #7\n"
    "    addls pc, pc, lr, lsl #6\n"
    "    b     8f\n"
    // 0x20 COLOR
    "    stmia r10!, {r3, r12}\n"
    "    str   r12, [r0, #36]\n"
    "    str   r3, [r0, #44]\n"
    "    cmp   r1, r2\n"
    "    blo   1b\n"
    "    b     9f\n"
    ".p2align 6\n"
    // 0x21 NORMAL
    "    stmia r10!, {r3, r12}\n"
    "    str   r12, [r0, #36]\n"
    "    str   r3, [r0, #44]\n"
    "    cmp   r1, r2\n"
    "    blo   1b\n"
    "    b     9f\n"
    ".p2align 6\n"
    // 0x22 TEXCOORD
    "    stmia r10!, {r3, r12}\n"
    "    str   r12, [r0, #32]\n"
    "    str   r3, [r0, #40]\n"
    "    cmp   r1, r2\n"
    "    blo   1b\n"
    "    b     9f\n"
    ".p2align 6\n"
    // 0x23 VTX_16 (its second entry whatever its command byte)
    "    cmp   r1, r2\n"
    "    bhs   8f\n"
    "    stmia r10!, {r3, r12}\n"
    "    mov   r4, r12, lsl #16\n"
    "    mov   r4, r4, asr #16\n"
    "    mov   r5, r12, asr #16\n"
    "    ldmia r1!, {r3, r12}\n"
    "    stmia r10!, {r3, r12}\n"
    "    mov   r6, r12, lsl #16\n"
    "    mov   r6, r6, asr #16\n"
    "    ldr   r3, [r0, #76]\n"
    "    add   r3, r3, #1\n"
    "    str   r3, [r0, #76]\n"
    "    b     5f\n"
    ".p2align 6\n"
    // 0x24 VTX_10
    "    stmia r10!, {r3, r12}\n"
    "    mov   r4, r12, lsl #22\n"
    "    mov   r4, r4, asr #16\n"
    "    mov   r5, r12, lsr #10\n"
    "    mov   r5, r5, lsl #22\n"
    "    mov   r5, r5, asr #16\n"
    "    mov   r6, r12, lsr #20\n"
    "    mov   r6, r6, lsl #22\n"
    "    mov   r6, r6, asr #16\n"
    "    b     5f\n"
    ".p2align 6\n"
    // 0x25 VTX_XY
    "    stmia r10!, {r3, r12}\n"
    "    mov   r4, r12, lsl #16\n"
    "    mov   r4, r4, asr #16\n"
    "    mov   r5, r12, asr #16\n"
    "    ldr   r3, [r0, #24]\n"
    "    ldr   r12, [r0, #28]\n"
    "    smlal r3, r12, r7, r4\n"
    "    smlal r3, r12, r8, r5\n"
    "    smlals r3, r12, r9, r6\n"
    "    bpl   7f\n"
    "    subs  r11, r11, #1\n"
    "    beq   6f\n"
    "    cmp   r1, r2\n"
    "    blo   1b\n"
    "    b     9f\n"
    ".p2align 6\n"
    // 0x26 VTX_XZ
    "    stmia r10!, {r3, r12}\n"
    "    mov   r4, r12, lsl #16\n"
    "    mov   r4, r4, asr #16\n"
    "    mov   r6, r12, asr #16\n"
    "    ldr   r3, [r0, #24]\n"
    "    ldr   r12, [r0, #28]\n"
    "    smlal r3, r12, r7, r4\n"
    "    smlal r3, r12, r8, r5\n"
    "    smlals r3, r12, r9, r6\n"
    "    bpl   7f\n"
    "    subs  r11, r11, #1\n"
    "    beq   6f\n"
    "    cmp   r1, r2\n"
    "    blo   1b\n"
    "    b     9f\n"
    ".p2align 6\n"
    // 0x27 VTX_YZ
    "    stmia r10!, {r3, r12}\n"
    "    mov   r5, r12, lsl #16\n"
    "    mov   r5, r5, asr #16\n"
    "    mov   r6, r12, asr #16\n"
    // the test (VTX_16 and VTX_10 come here)
    "5:  ldr   r3, [r0, #24]\n"
    "    ldr   r12, [r0, #28]\n"
    "    smlal r3, r12, r7, r4\n"
    "    smlal r3, r12, r8, r5\n"
    "    smlals r3, r12, r9, r6\n"
    "    bpl   7f\n"
    "    subs  r11, r11, #1\n"
    "    beq   6f\n"
    "    cmp   r1, r2\n"
    "    blo   1b\n"
    "    b     9f\n"
    // a whole polygon: the other slot starts the next one from this state; eLim for its room
    "6:  ldr   r3, [r0, #60]\n"
    "    ldr   r12, [r0, #64]\n"
    "    str   r10, [r3, #28]\n"
    "    rsb   r3, r3, r12\n"
    "    str   r3, [r0, #60]\n"
    "    stmia r3!, {r4, r5, r6}\n"
    "    add   r12, r0, #32\n"
    "    ldmia r12, {r2, r10, r11, r12}\n"
    "    stmia r3!, {r2, r10, r11, r12}\n"
    "    add   r10, r3, #4\n"
    "    ldr   r11, [r0, #56]\n"
    "    ldr   r3, [r0, #68]\n"
    "    add   r3, r3, #1\n"
    "    str   r3, [r0, #68]\n"
    "    ldr   r12, [r0, #72]\n"
    "    add   r2, r1, #192\n"
    "    cmp   r2, r12\n"
    "    movhi r2, r12\n"
    "    cmp   r1, r2\n"
    "    blo   1b\n"
    "9:  mov   lr, #0\n"
    "    b     10f\n"
    "7:  mov   lr, #2\n"
    "    b     10f\n"
    "8:  sub   r1, r1, #8\n"
    "    mov   lr, #3\n"
    "10: stmia r0, {r4, r5, r6}\n"
    "    str   r10, [r0, #48]\n"
    "    str   r11, [r0, #52]\n"
    "    str   r1, [r0, #80]\n"
    "    mov   r0, lr\n"
    "    pop   {r4-r11, pc}\n"
    ".size geom_skim_body, .-geom_skim_body\n"
    ".global geom_skim_loop\n"
    ".type geom_skim_loop, %function\n"
    "geom_skim_loop:\n"
    "    push  {r4-r11, lr}\n"
    "    ldmia r0, {r4-r9}\n"
    "    ldr   r10, [r0, #48]\n"
    "    ldr   r3, [r0, #60]\n"
    "    ldr   r11, [r0, #52]\n"
    "    str   r2, [r0, #72]\n"
    "    add   r3, r3, #224\n"       // the slot's end: 32 + 8 * SKIM_WIN
    "    sub   r3, r3, r10\n"        // its room, in bytes (an entry is 8 in the ring and in the window)
    "    add   r3, r1, r3\n"
    "    cmp   r3, r2\n"
    "    movlo r2, r3\n"
    "    mov   r3, #0\n"
    "    str   r3, [r0, #76]\n"
    "    cmp   r1, r2\n"
    "    blo   1b\n"
    "    b     9b\n"
    ".size geom_skim_loop, .-geom_skim_loop\n"
    ".previous\n"
);
#define SKIM_ASM 1

// Round 2, the skim over a recording (skimStream): uint32_t geom_skim_stream(StreamCtx *ctx, const uint8_t *c, const
// uint8_t *cEnd). Command bytes from c up to cEnd and their words from ctx->w while they are the commands the skim
// takes and their vertices pass the test; nothing is copied: a COLOR / NORMAL / TEXCOORD is noted by where its word
// is, and at every size-th vertex the place and the state there are written to the mark that is not the last one
// (skimStream's Mark; ctx->cur: the last one written). Returns 0 (c reached cEnd), 2 (a vertex failed) or 3 (a
// command not taken); ctx->cStop and ctx->w = that command and its first word. r0 ctx, r1 c, r2 cEnd, r3 / r12 /
// lr scratch, r4-r6 x y z, r7-r9 a b c, r10 w, r11 k. The handlers are 64 bytes apart, as geom_skim_loop's.
// (dec06-geomcuts: a ninth, VTX_DIFF, last; geom_skim_loop, the eager skim's, does not take it)
extern "C" uint32_t geom_skim_stream(void *ctx, const uint8_t *c, const uint8_t *cEnd);
__asm__(
    ".section .text.geom_skim_stream,\"ax\",%progbits\n"
    ".arm\n"
    ".p2align 6\n"
    ".space 44\n"
    ".type geom_skim_stream_body, %function\n"
    "geom_skim_stream_body:\n"
    "1:  ldrb  lr, [r1], #1\n"
    "    sub   lr, lr, #0x20\n"
    "    cmp   lr, #8\n"
    "    addls pc, pc, lr, lsl #6\n"
    "    b     8f\n"
    // 0x20 COLOR
    "    str   r10, [r0, #36]\n"
    "    mov   r3, #0x20\n"
    "    str   r3, [r0, #40]\n"
    "    add   r10, r10, #4\n"
    "    cmp   r1, r2\n"
    "    blo   1b\n"
    "    b     9f\n"
    ".p2align 6\n"
    // 0x21 NORMAL
    "    str   r10, [r0, #36]\n"
    "    mov   r3, #0x21\n"
    "    str   r3, [r0, #40]\n"
    "    add   r10, r10, #4\n"
    "    cmp   r1, r2\n"
    "    blo   1b\n"
    "    b     9f\n"
    ".p2align 6\n"
    // 0x22 TEXCOORD
    "    str   r10, [r0, #32]\n"
    "    add   r10, r10, #4\n"
    "    cmp   r1, r2\n"
    "    blo   1b\n"
    "    b     9f\n"
    ".p2align 6\n"
    // 0x23 VTX_16
    "    ldmia r10!, {r3, r12}\n"
    "    mov   r4, r3, lsl #16\n"
    "    mov   r4, r4, asr #16\n"
    "    mov   r5, r3, asr #16\n"
    "    mov   r6, r12, lsl #16\n"
    "    mov   r6, r6, asr #16\n"
    "    ldr   r3, [r0, #24]\n"
    "    ldr   r12, [r0, #28]\n"
    "    smlal r3, r12, r7, r4\n"
    "    smlal r3, r12, r8, r5\n"
    "    smlals r3, r12, r9, r6\n"
    "    bmi   4f\n"
    "    sub   r10, r10, #4\n"
    "    b     7f\n"
    ".p2align 6\n"
    // 0x24 VTX_10
    "    ldr   r12, [r10], #4\n"
    "    mov   r4, r12, lsl #22\n"
    "    mov   r4, r4, asr #16\n"
    "    mov   r5, r12, lsr #10\n"
    "    mov   r5, r5, lsl #22\n"
    "    mov   r5, r5, asr #16\n"
    "    mov   r6, r12, lsr #20\n"
    "    mov   r6, r6, lsl #22\n"
    "    mov   r6, r6, asr #16\n"
    "    b     5f\n"
    ".p2align 6\n"
    // 0x25 VTX_XY
    "    ldr   r12, [r10], #4\n"
    "    mov   r4, r12, lsl #16\n"
    "    mov   r4, r4, asr #16\n"
    "    mov   r5, r12, asr #16\n"
    "    ldr   r3, [r0, #24]\n"
    "    ldr   r12, [r0, #28]\n"
    "    smlal r3, r12, r7, r4\n"
    "    smlal r3, r12, r8, r5\n"
    "    smlals r3, r12, r9, r6\n"
    "    bpl   7f\n"
    "    subs  r11, r11, #1\n"
    "    beq   6f\n"
    "    cmp   r1, r2\n"
    "    blo   1b\n"
    "    b     9f\n"
    ".p2align 6\n"
    // 0x26 VTX_XZ
    "    ldr   r12, [r10], #4\n"
    "    mov   r4, r12, lsl #16\n"
    "    mov   r4, r4, asr #16\n"
    "    mov   r6, r12, asr #16\n"
    "    ldr   r3, [r0, #24]\n"
    "    ldr   r12, [r0, #28]\n"
    "    smlal r3, r12, r7, r4\n"
    "    smlal r3, r12, r8, r5\n"
    "    smlals r3, r12, r9, r6\n"
    "    bpl   7f\n"
    "    subs  r11, r11, #1\n"
    "    beq   6f\n"
    "    cmp   r1, r2\n"
    "    blo   1b\n"
    "    b     9f\n"
    ".p2align 6\n"
    // 0x27 VTX_YZ
    "    ldr   r12, [r10], #4\n"
    "    mov   r5, r12, lsl #16\n"
    "    mov   r5, r5, asr #16\n"
    "    mov   r6, r12, asr #16\n"
    "    b     5f\n"
    ".p2align 6\n"
    // 0x28 VTX_DIFF (dec06-geomcuts; the last handler, so of any length): with the switch (ctx->diff) off, a
    // command not taken. Each offset is its 10-bit field sign-extended; taken only while the coordinates stay in
    // VTX_16's range (else as a failed vertex: not taken)
    "    ldr   r3, [r0, #68]\n"
    "    cmp   r3, #0\n"
    "    beq   8f\n"
    "    ldr   r12, [r10], #4\n"
    "    mov   r3, r12, lsl #22\n"
    "    add   r4, r4, r3, asr #22\n"
    "    mov   r3, r12, lsl #12\n"
    "    add   r5, r5, r3, asr #22\n"
    "    mov   r3, r12, lsl #2\n"
    "    add   r6, r6, r3, asr #22\n"
    "    add   r3, r4, #32768\n"
    "    cmp   r3, #65536\n"
    "    addlo r3, r5, #32768\n"
    "    cmplo r3, #65536\n"
    "    addlo r3, r6, #32768\n"
    "    cmplo r3, #65536\n"
    "    bhs   7f\n"
    // the test (VTX_10, VTX_YZ and VTX_DIFF come here)
    "5:  ldr   r3, [r0, #24]\n"
    "    ldr   r12, [r0, #28]\n"
    "    smlal r3, r12, r7, r4\n"
    "    smlal r3, r12, r8, r5\n"
    "    smlals r3, r12, r9, r6\n"
    "    bpl   7f\n"
    "4:  subs  r11, r11, #1\n"
    "    beq   6f\n"
    "    cmp   r1, r2\n"
    "    blo   1b\n"
    "    b     9f\n"
    // a whole polygon: the other mark takes the place after it and the state there
    "6:  ldr   r3, [r0, #48]\n"
    "    ldr   r12, [r0, #52]\n"
    "    rsb   r3, r3, r12\n"
    "    str   r3, [r0, #48]\n"
    "    stmia r3!, {r1, r10}\n"
    "    stmia r3!, {r4, r5, r6}\n"
    "    add   r12, r0, #32\n"
    "    ldmia r12, {r11, r12, lr}\n"
    "    stmia r3, {r11, r12, lr}\n"
    "    ldr   r11, [r0, #44]\n"
    "    ldr   r3, [r0, #56]\n"
    "    add   r3, r3, #1\n"
    "    str   r3, [r0, #56]\n"
    "    cmp   r1, r2\n"
    "    blo   1b\n"
    "9:  mov   lr, #0\n"
    "    b     10f\n"
    "7:  sub   r10, r10, #4\n"   // a vertex failed: back to its command and its first word
    "    sub   r1, r1, #1\n"
    "    mov   lr, #2\n"
    "    b     10f\n"
    "8:  sub   r1, r1, #1\n"
    "    mov   lr, #3\n"
    "10: str   r1, [r0, #60]\n"
    "    str   r10, [r0, #64]\n"
    "    mov   r0, lr\n"
    "    pop   {r4-r11, pc}\n"
    ".size geom_skim_stream_body, .-geom_skim_stream_body\n"
    ".global geom_skim_stream\n"
    ".type geom_skim_stream, %function\n"
    "geom_skim_stream:\n"
    "    push  {r4-r11, lr}\n"
    "    ldmia r0, {r4-r9}\n"
    "    ldr   r10, [r0, #64]\n"
    "    ldr   r11, [r0, #44]\n"
    "    cmp   r1, r2\n"
    "    blo   1b\n"
    "    b     9b\n"
    ".size geom_skim_stream, .-geom_skim_stream\n"
    ".previous\n"
);
#endif

// dec05-geom round 2: the skim over a recording (replay's loop; a skim has just been opened by the polygon the
// command before c[i] completed). The recording stays where it is, so nothing is copied: the commands from c[i] are
// decoded and their vertices tested while they are the skim's eight commands and pass, up to c[lim]; two marks keep
// where the last whole polygon and the one being formed start and the state there (the coordinates, the last
// TEXCOORD and COLOR / NORMAL of the skim before it). The first command that is not taken (a vertex that fails is
// not taken either) ends the skim as skimExit does: the last whole polygon and the part of the one being formed are
// executed from the earlier mark's state, with no skim starting from them. Returns the index of the first command
// not executed or skimmed, w its parameters.
__attribute__((noinline)) uint32_t Gpu3D::skimStream(const uint8_t *c, const uint32_t *&wr, uint32_t i, uint32_t lim) {
    // (a mark: the place after a whole polygon, c and w the next command and its word, and the state there;
    // geom_skim_stream writes them by offset)
    struct Mark { const uint8_t *c; const uint32_t *w; int32_t x, y, z; const uint32_t *tex, *col; uint32_t colCmd; };
    SkimState &st = skimSt;
    SkimCtx &sk = st.sk;
    const uint32_t size = sk.size;
    const uint32_t *w = wr;
    uint32_t polys = 0;
#ifdef GEOM_S0PROBE
    uint32_t s0code = 0;
#endif
    Mark cur = { c + i, w, sk.x, sk.y, sk.z, nullptr, nullptr, 0 }, prev = cur;
#ifdef GEOM3_PROBE
    const uint32_t i0probe = i;
#endif
#ifdef SKIM_ASM
    {
        struct alignas(8) StreamCtx {
            int32_t x, y, z, a, b, c;       //  0, 12
            int64_t nthr;                   // 24
            const uint32_t *tex, *col;      // 32, 36
            uint32_t colCmd, size;          // 40, 44
            Mark *cur;                      // 48: the last mark written (the other: sum - cur)
            uintptr_t sum;                  // 52
            uint32_t polys;                 // 56
            const uint8_t *cStop;           // 60
            const uint32_t *w;              // 64
            uint32_t diff;                  // 68: VTX_DIFF taken (nds_geom_skim_diff)
        } sx;
        static_assert(offsetof(StreamCtx, nthr) == 24 && offsetof(StreamCtx, tex) == 32 && offsetof(StreamCtx, size) == 44 &&
                      offsetof(StreamCtx, cur) == 48 && offsetof(StreamCtx, polys) == 56 && offsetof(StreamCtx, w) == 64 &&
                      offsetof(StreamCtx, diff) == 68 &&
                      sizeof(Mark) == 32 && offsetof(Mark, x) == 8 && offsetof(Mark, tex) == 20, "geom_skim_stream's offsets");
        // (review D1: geom_skim_loop and geom_skim_stream read and write SkimCtx at these offsets: gpu_3d.h)
        static_assert(offsetof(SkimCtx, x) == 0 && offsetof(SkimCtx, y) == 4 && offsetof(SkimCtx, z) == 8 &&
                      offsetof(SkimCtx, a) == 12 && offsetof(SkimCtx, b) == 16 && offsetof(SkimCtx, c) == 20 &&
                      offsetof(SkimCtx, nthr) == 24 && offsetof(SkimCtx, tex) == 32 && offsetof(SkimCtx, col) == 36 &&
                      offsetof(SkimCtx, hasTex) == 40 && offsetof(SkimCtx, colCmd) == 44 && offsetof(SkimCtx, w) == 48 &&
                      offsetof(SkimCtx, k) == 52 && offsetof(SkimCtx, size) == 56 && offsetof(SkimCtx, cur) == 60 &&
                      offsetof(SkimCtx, sum) == 64 && offsetof(SkimCtx, polys) == 68 && offsetof(SkimCtx, eEnd) == 72 &&
                      offsetof(SkimCtx, n16) == 76 && offsetof(SkimCtx, e) == 80, "geom_skim_loop's SkimCtx offsets");
        Mark m[2];
        m[0] = cur;
        sx.x = sk.x; sx.y = sk.y; sx.z = sk.z; sx.a = sk.a; sx.b = sk.b; sx.c = sk.c;
        sx.nthr = sk.nthr;
        sx.tex = sx.col = nullptr;
        sx.colCmd = 0; sx.size = size;
        sx.cur = &m[0];
        sx.sum = (uintptr_t)&m[0] + (uintptr_t)&m[1];
        sx.polys = 0;
        sx.w = w;
        sx.diff = (uint32_t)nds_geom_skim_diff;
        geom_skim_stream(&sx, c + i, c + lim);
        i = (uint32_t)(sx.cStop - c);
        w = sx.w;
        polys = sx.polys;
        cur = *sx.cur;
        prev = *(Mark *)(sx.sum - (uintptr_t)sx.cur);
    }
#else
    {
        const int32_t a = sk.a, b = sk.b, cc = sk.c;
        const int64_t nthr = sk.nthr;
        int32_t x = sk.x, y = sk.y, z = sk.z;
        const uint32_t *tex = nullptr, *col = nullptr;
        uint32_t colCmd = 0, k = size;
        S0P(s0code = 0);
        while (i < lim) {
            uint32_t cmd = c[i], p = *w, nw = 1;
            int32_t nx = x, ny = y, nz = z;
            switch (cmd) {
                case 0x20: case 0x21: col = w++; colCmd = cmd; i++; continue;
                case 0x22: tex = w++; i++; continue;
                case 0x23: nx = (int16_t)p; ny = (int16_t)(p >> 16); nz = (int16_t)w[1]; nw = 2; break;
                case 0x24:
                    nx = (int16_t)((p & 0x000003FF) << 6);
                    ny = (int16_t)((p & 0x000FFC00) >> 4);
                    nz = (int16_t)((p & 0x3FF00000) >> 14);
                    break;
                case 0x25: nx = (int16_t)p; ny = (int16_t)(p >> 16); break;
                case 0x26: nx = (int16_t)p; nz = (int16_t)(p >> 16); break;
                case 0x27: ny = (int16_t)p; nz = (int16_t)(p >> 16); break;
                case 0x28: // VTX_DIFF: each offset is its 10-bit field, sign-extended (vtxDiffCmd's (v << 6) / 8 >> 3)
                    if (!nds_geom_skim_diff) { S0P(s0code = 3); goto out; }
                    nx = x + ((int32_t)(p << 22) >> 22);
                    ny = y + ((int32_t)(p << 12) >> 22);
                    nz = z + ((int32_t)(p << 2) >> 22);
                    // (taken only while the coordinates stay in VTX_16's range: the proof's bound, DEVNOTES)
                    if ((uint32_t)(nx + 32768) >= 65536 || (uint32_t)(ny + 32768) >= 65536 || (uint32_t)(nz + 32768) >= 65536)
                        { S0P(s0code = 2); goto out; }
                    break;
                default: S0P(s0code = 3); goto out;
            }
            if (nthr + (int64_t)a * nx + (int64_t)b * ny + (int64_t)cc * nz >= 0) { S0P(s0code = 2); break; }
            x = nx; y = ny; z = nz;
            w += nw;
            i++;
            if (--k == 0) {
                prev = cur;
                cur.c = c + i; cur.w = w; cur.x = x; cur.y = y; cur.z = z; cur.tex = tex; cur.col = col; cur.colCmd = colCmd;
                k = size;
                polys++;
            }
        }
    }
    out:
#endif
    skimPlane = 0;
    st.owner = nullptr;
    sk.polys = polys;
    skimStats.polys += polys;
    skimStats.verts += polys * size;
    if (polys >= (uint32_t)nds_geom_skim_pays) st.backoff = 0;
    else SKIM_BACKOFF();
    skimStats.exits++;
    {
        const Mark &first = polys ? prev : cur;
        G3P(G3Probe::skimmed(this, i0probe, (uint32_t)(first.c - c)));
        S0P(S0Probe::skimEnd(this, s0code, i < lim ? c[i] : 0, polys, (uint32_t)(c + i - first.c)));
        if (first.c != c + i) {
            uint8_t arm = skimArm;
            skimArm = 0;
            savedVertex.x = (int16_t)first.x; savedVertex.y = (int16_t)first.y; savedVertex.z = (int16_t)first.z;
            if (first.tex) texCoordCmd(*first.tex);
            if (first.colCmd == 0x20) savedVertex.color = rgb5ToRgb6(*first.col);
            else if (first.colCmd) normalCmd(*first.col);
            vertexCount = st.vc0 + (int)(size * (polys - (polys ? 1 : 0)));
            triRem = 3;
            const uint32_t *q = first.w;
            for (uint32_t j = (uint32_t)(first.c - c); j < i; j++) {
                uint32_t cmd = c[j];
                if (cmd >= 0x23) skimStats.replayed++;
                execCommand(cmd, *q, q);
                q += cmd == 0x23 ? 2 : 1;
            }
            skimArm = arm;
        }
    }
    wr = w;
    return i;
}

// The loop in C++ (every build's reference; the ARM build's for what geom_skim_loop leaves: one command, a VTX_16
// across the ring's wrap or a command byte with other bits set in its entry's first word). Ring entries from i while
// avail entries and left commands remain; one: at most one command
uint32_t Gpu3D::skimLoopC(const Entry *buf, uint32_t &i, uint32_t msk, uint32_t &avail, uint32_t &left, bool one) {
    SkimCtx &sk = skimSt.sk;
    while (avail && left) {
        uint32_t c = buf[i].command, p = buf[i].param, p1 = 0, ne = c == 0x23 ? 2 : 1;
        if (c - 0x20 > 7) return SKIM_OTHER;
        if ((uint32_t)(sk.w - &sk.cur->ent[0][0]) / 2 + ne > SKIM_WIN) return SKIM_FULL;
        if (avail < ne) return SKIM_WAIT;
        sk.w[0] = c; sk.w[1] = p;
        sk.w += 2;
        if (ne == 2) {
            const Entry *e1 = &buf[(i + 1) & msk];
            p1 = e1->param;
            sk.w[0] = e1->command; sk.w[1] = p1;
            sk.w += 2;
        }
        i = (i + ne) & msk; avail -= ne; left--;
#ifdef GEOM_CHECK
        { uint32_t *q = ckCmd[ckCmdPos++ & 15]; q[0] = c; q[1] = p; q[2] = p1; geomCheckStats.commands++; }
#endif
        if (c == 0x22) { sk.tex = p; sk.hasTex = c; }
        else if (c < 0x22) { sk.col = p; sk.colCmd = c; }
        else {
            if (c == 0x23) { sk.x = (int16_t)p; sk.y = (int16_t)(p >> 16); sk.z = (int16_t)p1; }
            else if (c == 0x24) {
                sk.x = (int16_t)((p & 0x000003FF) << 6);
                sk.y = (int16_t)((p & 0x000FFC00) >> 4);
                sk.z = (int16_t)((p & 0x3FF00000) >> 14);
            }
            else if (c == 0x25) { sk.x = (int16_t)p; sk.y = (int16_t)(p >> 16); }
            else if (c == 0x26) { sk.x = (int16_t)p; sk.z = (int16_t)(p >> 16); }
            else { sk.y = (int16_t)p; sk.z = (int16_t)(p >> 16); }
#ifdef GEOM_CHECK
            geomCheckStats.submitted++;
#endif
            if (sk.nthr + (int64_t)sk.a * sk.x + (int64_t)sk.b * sk.y + (int64_t)sk.c * sk.z >= 0) return SKIM_FAIL;
            if (--sk.k == 0) skimFlip();
        }
        if (one) break;
    }
    return SKIM_END;
}

// The skim's part of runCommands' loop: the ring's entries from its head (fifo.head, fifo.count: runCommands' loop
// puts its own there and takes them back) while they are commands the skim takes, at most budget of them; returns
// the commands taken. It returns with the skim open when the entries or the budget ran out (or VTX_16's second word
// is not in), closed when the next command is one runCommands must execute. skimRun: the usual case, one run of the
// loop that takes all there is; skimSlow: everything else (stop, n: what the first run of the loop did, SKIM_NONE:
// it did not run)
enum { SKIM_NONE = 9 };
__attribute__((noinline)) uint32_t Gpu3D::skimSlow(uint32_t budget, uint32_t stop, uint32_t n) {
    SkimState &st = skimSt;
    SkimCtx &sk = st.sk;
    const Entry *buf = fifo.buf;
    uint32_t msk = fifo.cap - 1, i = fifo.head, avail = fifo.count, left = budget;
    for (;;) {
        if (__builtin_expect(st.trail, 0)) {
            // The trail: the polygon a failed vertex belongs to, executed and kept in the window as it comes
            while (avail && left) {
                uint32_t c = buf[i].command, p = buf[i].param, p1 = 0, ne = c == 0x23 ? 2 : 1;
                if (c - 0x20 > 7 || (uint32_t)(sk.w - &sk.cur->ent[0][0]) / 2 + ne > SKIM_WIN) { skimExit(); goto out; }
                if (avail < ne) goto out;
                sk.w[0] = c; sk.w[1] = p;
                sk.w += 2;
                if (ne == 2) {
                    const Entry *e1 = &buf[(i + 1) & msk];
                    p1 = e1->param;
                    sk.w[0] = e1->command; sk.w[1] = p1;
                    sk.w += 2;
                }
                i = (i + ne) & msk; avail -= ne; left--;
#ifdef GEOM_CHECK
                { uint32_t *q = ckCmd[ckCmdPos++ & 15]; q[0] = c; q[1] = p; q[2] = p1; geomCheckStats.commands++; }
#endif
                if (c >= 0x23 && ++st.k == sk.size) {
                    // its last vertex: complete, it overwrites every dead value the skimmed polygons would have
                    // left (and may start the next skim)
                    skimPlane = 0;
                    st.trail = 0;
                    st.owner = nullptr;
                    skimExec(c, p, p1);
                    goto out;
                }
                skimExec(c, p, p1);
            }
            goto out;
        }
#ifdef SKIM_ASM
        {
            // a run of whole entries in one piece of the ring, one command each at least
            const Entry *e0 = buf + i, *eEnd = e0 + std::min(std::min(avail, left), msk + 1 - i);
            if (stop == SKIM_NONE) {
                stop = geom_skim_loop(&sk, e0, eEnd);
                n = (uint32_t)(sk.e - e0);
            }
#ifdef GEOM_CHECK
            for (uint32_t j = 0; j < n; j++) {
                uint32_t *q = ckCmd[ckCmdPos++ & 15];
                q[0] = e0[j].command; q[1] = e0[j].param; q[2] = 0;
                if (q[0] >= 0x23) geomCheckStats.submitted++;
                if (q[0] == 0x23) { q[2] = e0[++j].param; }
                geomCheckStats.commands++;
            }
#endif
            i = (i + n) & msk; avail -= n; left -= n - sk.n16;
            if (stop == SKIM_END && avail && left) {
                // the run's end with more to take: across the ring's wrap, or after VTX_16s (two entries a command);
                // the slot's end: the C++ loop says so
                if (sk.e == eEnd) { stop = SKIM_NONE; continue; }
                stop = skimLoopC(buf, i, msk, avail, left, true);
            }
            else if (stop == SKIM_OTHER) stop = skimLoopC(buf, i, msk, avail, left, true);
            if (stop == SKIM_END && avail && left) { stop = SKIM_NONE; continue; }
        }
#else
        stop = skimLoopC(buf, i, msk, avail, left, false);
#endif
        if (stop == SKIM_FAIL) {
            skimTrailBegin();
            stop = SKIM_NONE;
            if (skimPlane) continue; // (the trail takes what follows)
        }
        else if (stop == SKIM_OTHER || stop == SKIM_FULL) skimExit();
        break;
    }
out:
    (void)n;
    fifo.head = i;
    fifo.count = avail;
    return budget - left;
}

__attribute__((noinline)) uint32_t Gpu3D::skimRun(uint32_t budget) {
#if defined(SKIM_ASM) && !defined(GEOM_CHECK)
    SkimState &st = skimSt;
    if (__builtin_expect(!st.trail, 1)) {
        uint32_t i = fifo.head, avail = fifo.count, msk = fifo.cap - 1;
        uint32_t run = std::min(std::min(avail, budget), msk + 1 - i);
        const Entry *e0 = fifo.buf + i;
        uint32_t stop = geom_skim_loop(&st.sk, e0, e0 + run);
        uint32_t n = (uint32_t)(st.sk.e - e0);
        if (__builtin_expect(stop == SKIM_END && n == run && !st.sk.n16 && (n == avail || n == budget), 1)) {
            fifo.head = (i + n) & msk;
            fifo.count = avail - n;
            return n;
        }
        return skimSlow(budget, stop, n);
    }
#endif
    return skimSlow(budget, SKIM_NONE, 0);
}

static __attribute__((noinline)) void processVertexSlow(Vertex *v, uint16_t x, uint16_t y, uint16_t w, uint16_t h,
                                                        uint16_t xMask, uint16_t yMask) {
    int32_t vw = v->w;
    GeomRecipS64 r;
    r.set((int64_t)vw * 2);
    v->x = (r.div(( (int64_t)v->x + vw) * w) + x) & xMask;
    v->y = (r.div((-(int64_t)v->y + vw) * h) + y) & yMask;
    v->z = (int32_t)((uint32_t)((r.div((int64_t)v->z * (1 << 14) * 2)) + 0x3FFF) << 9);
}

GEOM_REPLACED_WEAK void Gpu3D::processVertices() {
    if (__builtin_expect(geomFlags & GF_SKIP, 0)) { // geom2 skip mode: no list; the viewport moves on as below
        processCount = vertexCountIn;
        for (int i = 0; i < 4; i++) viewport[i] = viewportNext[i];
        return;
    }
#ifdef V35_BYPASS
    if (vertexCountIn > live35::high) live35::high = ~0u;
#endif
    // Scale the viewport based on the high-res 3D setting
    bool resShift = Settings::highRes3D;
    uint16_t x = viewport[0] << resShift;
    uint16_t y = viewport[1] << resShift;
    uint16_t w = viewport[2] << resShift;
    uint16_t h = viewport[3] << resShift;
    uint16_t xMask = (0x200 << resShift) - 1;
    uint16_t yMask = (0x100 << resShift) - 1;

    // Normalize and scale new vertices to the viewport
    // X coordinates are 9-bit and Y coordinates are 8-bit; invalid viewports can cause wraparound
    // Z coordinates (and depth values in general) are 24-bit
    Vertex *v = &verticesIn[processCount];
    Vertex *const vend = &verticesIn[vertexCountIn];
    for (; v < vend; v++) {
        int32_t vw = v->w;
        if (__builtin_expect(vw == 0, 0)) continue;
        // Fast path for any vertex inside the clip volume with 1 <= W < 2^30 (covers both small W < 2^14
        // via pure 32-bit geomDivSmall32 and large W >= 2^14 via geomDivSmall)
        if (__builtin_expect((uint32_t)vw - 1u < 0x3FFFFFFFu, 1)) {
            uint32_t d = (uint32_t)vw << 1;
            uint32_t xw = (uint32_t)v->x + (uint32_t)vw;
            uint32_t yw = (uint32_t)vw - (uint32_t)v->y;
            int32_t vz = v->z;
            uint32_t az = vz < 0 ? 0u - (uint32_t)vz : (uint32_t)vz;
            if (__builtin_expect(xw <= d && yw <= d && az <= (uint32_t)vw, 1)) {
                int l = 32 - __builtin_clz(d); // 2..31
                uint32_t qx, qy;
                int32_t qz;
                if (l >= 16) {
                    int sh = l - 16;
                    uint32_t m = geomRecip16(d >> sh);
                    if (l <= (22 - (int)resShift)) {
                        qx = geomDivSmallMid(xw * w, d, m, sh);
                        qy = geomDivSmallMid(yw * h, d, m, sh);
                    }
                    else {
                        qx = geomDivSmall((uint64_t)xw * w, d, m, sh);
                        qy = geomDivSmall((uint64_t)yw * h, d, m, sh);
                    }
                    qz = (int32_t)geomDivSmall((uint64_t)az << 15, d, m, sh);
                }
                else {
                    uint32_t m = geomRecip16(d << (16 - l));
                    int sh = l + 16, s32 = 16 - l;
                    qx = geomDivSmall32(xw * w, d, m, sh, s32);
                    qy = geomDivSmall32(yw * h, d, m, sh, s32);
                    qz = (int32_t)geomDivSmall32(az << 15, d, m, sh, s32);
                }
                if (vz < 0) qz = -qz;
                v->x = (qx + x) & xMask;
                v->y = (qy + y) & yMask;
                v->z = (int32_t)((uint32_t)(qz + 0x3FFF) << 9);
                continue;
            }
        }
        processVertexSlow(v, x, y, w, h, xMask, yMask);
    }

    // Count vertices as processed and update the viewport
    processCount = vertexCountIn;
    for (int i = 0; i < 4; i++) viewport[i] = viewportNext[i];
}

// dec05-gasm: finishList's W shift of each polygon, made when the polygon is added (its vertices are in the data
// cache then, just written and read by the inside test; at the swap the polygon records and their vertices are not:
// finishList took 3,386 data misses a MKDS frame, 1.13 ms at 396 MHz). Two slots, one per list buffer (buf, the
// address of polygons1 or polygons2 of one engine); ws[k][i] is the shift of the polygon at index i of buffer
// buf[k] and n[k] how many leading entries are valid. Every addition records (wsNote: index i <= n makes n = i + 1,
// a gap i > n is not recorded), so an entry below n is that of the polygon now at its index: a polygon's record and
// the W of its vertices do not change once it is in (the discards, the strip restarts and the clipper write only
// vertices at or after the first one of the polygon being made; the replays and snapshots add the polygons again
// from their first index). loadState and an engine that starts or ends empty its slots. Not state, and nothing
// else reads it: finishList's loop computes what is not recorded, as before. The vertex and polygon buffers are
// swapped together, so a polygon buffer always pairs with the same vertex buffer
GEOM_ARM_STATIC struct WsSide {
    const _Polygon *buf[2];
    uint32_t n[2];
    int8_t ws[2][2048];
} wsSide;
static inline int8_t wShiftOf(uint32_t value) {
    // O(1) W-shift in 4-bit increments via clz (exact match to the two while loops)
    if (value == 0) return 0;
    int bits = 32 - __builtin_clz(value);
    if (value > 0xFFFFu) return (int8_t)((bits - 13) & ~3); // 17..32
    return (int8_t)-((16 - bits) & ~3);                     // 1..16
}
static inline uint32_t wMax(const Vertex *u, int size) {
    uint32_t value = u[0].w;
    for (int j = 1; j < size; j++)
        if ((uint32_t)u[j].w > value) value = u[j].w;
    return value;
}
// (a buffer without a slot takes the one not holding the engine's other buffer)
__attribute__((noinline)) static void wsTake(const _Polygon *buf, const _Polygon *other, uint32_t i, int8_t ws) {
    WsSide &d = wsSide;
    int k = d.buf[0] == other ? 1 : 0;
    d.buf[k] = buf;
    d.n[k] = 0;
    if (i == 0) { d.ws[k][0] = ws; d.n[k] = 1; }
}
static inline void wsNote(const _Polygon *buf, const _Polygon *other, uint32_t i, int8_t ws) {
    WsSide &d = wsSide;
    int k;
    if (d.buf[0] == buf) k = 0;
    else if (d.buf[1] == buf) k = 1;
    else { wsTake(buf, other, i, ws); return; }
    if (i > d.n[k]) return;
    d.ws[k][i] = ws;
    d.n[k] = i + 1;
}
// The polygon about to go in at polygonCountIn (savedPolygon's vertices): its shift recorded. Out of line, in the
// geometry's warm group: addPolygon and clipPolygonSlow are in the SRAM hot stretch, which has no room to grow
__attribute__((noinline)) void Gpu3D::wsAdd() {
    wsNote(polygonsIn, polygonsOut, polygonCountIn, wShiftOf(wMax(&verticesIn[savedPolygon.vertices], savedPolygon.size)));
}
void Gpu3D::wsReset() {
    for (int k = 0; k < 2; k++)
        if (wsSide.buf[k] == polygons1 || wsSide.buf[k] == polygons2) { wsSide.buf[k] = nullptr; wsSide.n[k] = 0; }
}

void Gpu3D::finishList() {
    // Process final vertices and reset the count
    processVertices();
    processCount = 0;

    // Determine each polygon's W-shift value to be used for reducing (or expanding) W values to 16 bits
    int i0 = 0;
#ifdef V35_LIVE
    int inIdx = (polygonsIn == polygons2) ? 1 : 0;
    if (live35::deferredCur == inIdx && live35::deferred[inIdx].gpu == this) {
        if ((uint16_t)vertexCountIn > live35::deferred[inIdx].vEnd)
            live35::deferred[inIdx].vEnd = (uint16_t)vertexCountIn;
        if ((uint16_t)polygonCountIn > live35::deferred[inIdx].pEnd)
            live35::deferred[inIdx].pEnd = (uint16_t)polygonCountIn;
    } else {
        if (live35::deferred[inIdx].gpu == this) {
            live35::Deferred35 &old = live35::deferred[inIdx];
            live35::pushStale(inIdx, old.v, old.pre, old.pv, old.vEnd, old.pEnd, old.ws);
            old.gpu = nullptr;
        }
        if (live35::hasStale(inIdx))
            live35::pushStale(inIdx, nullptr, 0, 0, (uint16_t)vertexCountIn, (uint16_t)polygonCountIn, 0);
    }
    live35::deferredCur = -1;
#endif
    if (nds_geom_ws) { // dec05-gasm: those made when the polygons were added (wsSide)
        int k = wsSide.buf[0] == polygonsIn ? 0 : wsSide.buf[1] == polygonsIn ? 1 : -1;
        if (k >= 0) {
            i0 = (int)wsSide.n[k] < polygonCountIn ? (int)wsSide.n[k] : polygonCountIn;
            const int8_t *ws = wsSide.ws[k];
            int wsStart = 0;
#ifdef V35_LIVE
            if (live35::skipWsPre) {
                if (live35::skipWsPre <= (uint32_t)i0)
                    wsStart = (int)live35::skipWsPre;
                else
                    live35::ensureBufDecoded(this, inIdx);
                live35::skipWsPre = 0;
            }
#endif
            for (int i = wsStart; i < i0; i++) {
#ifdef GEOM_CHECK
                int8_t want = wShiftOf(wMax(&verticesIn[polygonsIn[i].vertices], polygonsIn[i].size));
                if (ws[i] != want) {
                    printf("geom: finishList: polygon %d's recorded W shift %d, %d by its vertices\n", i, ws[i], want);
                    geomCheckStats.diffs++;
                }
#endif
                polygonsIn[i].wShift = ws[i];
            }
#ifdef GEOM_CHECK
            geom_ws_used += (uint32_t)i0;
#endif
        }
    }
#ifdef V35_LIVE
    if (live35::skipWsPre) {
        live35::ensureBufDecoded(this, inIdx);
        live35::skipWsPre = 0;
    }
#endif
    for (int i = i0; i < polygonCountIn; i++) {
        _Polygon *p = &polygonsIn[i];

        // Find the polygon's greatest W value
        uint32_t value = verticesIn[p->vertices].w;
        for (int j = 1; j < p->size; j++)
            if ((uint32_t)verticesIn[p->vertices + j].w > value)
                value = verticesIn[p->vertices + j].w;

        // O(1) W-shift in 4-bit increments via clz (exact match to the two while loops)
        if (value == 0) {
            p->wShift = 0;
        }
        else if (value > 0xFFFFu) {
            int bits = 32 - __builtin_clz(value); // 17..32
            p->wShift = (int8_t)((bits - 13) & ~3);
        }
        else {
            int bits = 32 - __builtin_clz(value); // 1..16
            p->wShift = (int8_t)-((16 - bits) & ~3);
        }
    }
}

void Gpu3D::GX_BODY(swapBuffers)() {
    if (__builtin_expect(gxqOpen, 0)) gxqClose(); // (geom-lazy: the stage's words first)
    if (__builtin_expect(dlOpenWords, 0)) dlCloseOpen();
    PROF_SCOPE(PB_GEOM);
    G3P(G3Probe::swap(this));
    LZP((lzp.swaps++, (geomFlags & GF_SKIP) ? lzp.lazySwaps++ : 0));
    GEOM_PROBE_EV(0x202, 0, 0);
    // geom2: the swap history for geomPlan; a parity left unsure by the out-lists about to be dropped is settled first
    skipStats.swaps++;
    uint32_t period = planFrame - lastSwapFrame;
    swapPeriod = period < 1 ? 1 : period > 8 ? 8 : period;
    lastSwapFrame = planFrame;
    // dec05-geom round 2: a recorded stretch the plan does not skip is built now, in one run from its snapshot (the
    // lists and the whole state as executing each command when it came leaves them: materialiseIn), and the next
    // stretch is recorded from the swap on
    const bool lazy = geomLazy && (geomFlags & GF_SKIP) && !planSkip;
#ifdef V35_LIVE
    live35::published = live35::pending = nullptr;
    if (lazy) {
        if (r3df_scan_palette == 3 || r3df_scan_palette == 4) live35::during = this;
        materialiseIn();
        live35::during = nullptr;
    }
#else
    if (lazy) materialiseIn();
#endif
    if (__builtin_expect(geomFlags & GF_SKIP, 0)) {
        // geom2 skip mode: the lists stay unbuilt; this stretch's snapshot and recording become the out-lists' (built
        // when read: materialiseOut), the next stretch is skipped too until geomPlan says otherwise. geom3: a parity
        // left unsure at the last swap is settled now if this stretch did not set it again before using it (the
        // out-lists that can settle it are about to be dropped); then the state at the swap is computed (compact)
        if (__builtin_expect(geomFlags & GF_CWUNSURE, 0)) {
            if (stripUse(recIn, execC) >= 0) settleClockwise();
            else geomFlags &= ~GF_CWUNSURE;
        }
        // geom3 step 2: the stretch is what ran; the FIFO's entries (the recording's tail) start the next one's
        uint32_t tailC = recNC[recIn] - execC, tailW = recNW[recIn] - execW;
        skipStats.tailEntries += tailW;
        recNC[recIn] = execC;
        recNW[recIn] = execW;
        compact();
        processVertices();
        processCount = 0;
        SWAP(verticesOut, verticesIn);
        SWAP(polygonsOut, polygonsIn);
        vertexCountOut = 0;
        polygonCountOut = 0;
        outPending = true;
#ifdef V35_LIVE
        live35::lastPublished = nullptr;
        live35::lastPublishedOwner = nullptr;
#endif
        geomListGen++;
        skipStats.skippedSwaps++;
        // a triangle strip's parity carried into the next frame is what skip mode counted, which is NooDS's unless a
        // list overflowed (then NooDS stops counting): settled at the next vertex if no BEGIN_VTXS comes first
        if (polygonType == 2) geomFlags |= GF_CWUNSURE;
        vertexCountIn = 0;
        vertexCount = 0;
        triRem = 3;
        polygonCountIn = 0;
        stretchCmds = stretchRuns = 0;
        stretchRecorded = true; // (the next stretch is recorded from here)
        if (recNW[recIn] > skipStats.recordMax) skipStats.recordMax = recNW[recIn];
        // (the out-lists dropped here were the other recording's: it takes the tail)
        memmove(recCmd[recIn ^ 1], recCmd[recIn] + execC, tailC);
        memmove(recWord[recIn ^ 1], recWord[recIn] + execW, 4 * tailW);
        recIn ^= 1;
        recHasDlRef[recIn] = false;
        snapTake(snap[recIn]);
        recNC[recIn] = tailC;
        recNW[recIn] = tailW;
        execC = execW = 0;
        statClrN[recIn] = 0;
        clipRdN = 0;
        skipStats.snaps++;
    }
    else {
        if (__builtin_expect(geomFlags & GF_CWUNSURE, 0)) settleClockwise();
        finishList();

        // Exact 3D frame equivalence: compare new finished lists (In) against previous (Out) before swapping.
        // Vertices diverge at index 0 on moving frames (<20 cycles); identical frames keep geomListGen unchanged.
#ifdef V35_LIVE
        bool sameGeom;
        if (!outPending && live35::pending && live35::pending == live35::lastPublished &&
            live35::lastPublishedOwner == this) {
            const live35::View &v = *live35::pending;
            sameGeom = polygonCountIn == polygonCountOut && vertexCountIn == vertexCountOut &&
                polygonCountIn >= v.pre && vertexCountIn >= v.pv &&
                memcmp(verticesIn + v.pv, verticesOut + v.pv, (size_t)(vertexCountIn - v.pv) * sizeof(Vertex)) == 0 &&
                memcmp(polygonsIn + v.pre, polygonsOut + v.pre, (size_t)(polygonCountIn - v.pre) * sizeof(_Polygon)) == 0;
        } else if (live35::hasDeferred(this)) {
            sameGeom = false;
        } else {
            sameGeom = !outPending && polygonCountIn == polygonCountOut &&
                (polygonCountIn == 0 || (vertexCountIn == vertexCountOut &&
                 memcmp(verticesIn, verticesOut, (size_t)vertexCountIn * sizeof(Vertex)) == 0 &&
                 memcmp(polygonsIn, polygonsOut, (size_t)polygonCountIn * sizeof(_Polygon)) == 0));
        }
#else
        bool sameGeom = !outPending && polygonCountIn == polygonCountOut &&
            (polygonCountIn == 0 || (vertexCountIn == vertexCountOut &&
             memcmp(verticesIn, verticesOut, (size_t)vertexCountIn * sizeof(Vertex)) == 0 &&
             memcmp(polygonsIn, polygonsOut, (size_t)polygonCountIn * sizeof(_Polygon)) == 0));
#endif
        if (!sameGeom) geomListGen++;

        // Swap the vertex buffers
        SWAP(verticesOut, verticesIn);
        vertexCountOut = vertexCountIn;
        vertexCountIn = 0;
        vertexCount = 0;
        triRem = 3;

        // Swap the polygon buffers
        SWAP(polygonsOut, polygonsIn);
        polygonCountOut = polygonCountIn;
        polygonCountIn = 0;
        outPending = false; // (older unbuilt out-lists, if any, are never shown now)
#ifdef V35_LIVE
        live35::lastPublished = live35::pending;
        live35::lastPublishedOwner = live35::pending ? this : nullptr;
        if (live35::pending) {
            live35::owner = this;
            live35::out = polygonsOut;
            live35::verts = verticesOut;
            live35::count = polygonCountOut;
            live35::nv = vertexCountOut;
            live35::published = live35::pending;
            if (polygonCountOut < 48 || polygonCountOut > 512)
                live35::ensureBufDecoded(this, polygonsOut == polygons2 ? 1 : 0);
        }
#endif
        recHasDlRef[0] = recHasDlRef[1] = false;
        // dec05-geom round 2, the lazy path's policy (geomLazy 1). Recording pays when the stretch is long and the
        // eager engine runs it in short pieces (gpu_3d.h, LAZY_MIN_CMDS): a stretch that ran eager from swap to swap
        // says so with its counts; while stretches are recorded one in LAZY_PROBE runs eager to count again
        if (geomLazy == 1) {
            if (!stretchRecorded) {
                lazyWant = stretchCmds >= LAZY_MIN_CMDS && stretchCmds < LAZY_RUN_CMDS * stretchRuns;
                lazyProbe = LAZY_PROBE;
            }
#ifdef V35_LIVE
            else if (lazyProbe && !live35::published) lazyProbe--;
#else
            else if (lazyProbe) lazyProbe--;
#endif
        }
        stretchCmds = stretchRuns = 0;
        stretchRecorded = false;
        if (lazyOn() && !(geomFlags & GF_SKIP)) setSkip(true);
    }

    // Invalidate the 3D so a new frame is drawn
    GX_INVALIDATE();

    // Unhalt the GXFIFO, and start executing commands if one is ready
    if (!fifo.empty() && fifo.size() >= paramCounts[frontCmd()]) {
        GX_SCHEDULE(2);
        state = GX_RUNNING;
    }
    else {
        state = GX_IDLE;
    }
    if (__builtin_expect(gxPending, 0)) gxDrain();
}

// Keep the transform shared. With compact matrix products GCC also inlines it
// in vtxDiffCmd, growing that hot handler from 60 to 672 ARM bytes.
GEOM_REPLACED_WEAK __attribute__((noinline)) void Gpu3D::addVertex() {
#ifdef GEOM_CHECK
    geomCheckStats.submitted++;
#endif
    if (__builtin_expect(geomFlags, 0) && addVertexSlow()) return; // geom2: skip mode
    // Set the new vertex
    if (__builtin_expect(vertexCountIn >= 6144, 0)) { GEOM_PROBE_EV(0x201, 0, 0); return; }
    Vertex *v = &verticesIn[vertexCountIn];

    // Update the clip matrix if necessary
    if (__builtin_expect(clipDirty, 0)) {
        S0P(S0Probe::clipRebuild(this, 0));
        geomMatMul(clip.data, coordinate.data, projection.data);
        clipDirty = false; GEOM_CLIP_STALE();
    }
    GEOM_PROBE_CLIP(clip.data);

    // Transform the vertex (W = 1: the last row is added shifted) and copy s, t, color
    geomXformVertex(v, &savedVertex, clip.data);

    // Transform the texture coordinates (the texture matrix with S and T in its last row, W = 1)
    if (__builtin_expect(textureCoordMode == 3, 0)) {
        const int32_t *m = texture.data;
        int32_t x = savedVertex.x, y = savedVertex.y, z = savedVertex.z;
        v->s = mulRow(x, y, z, m[0], m[4], m[8], (int32_t)((uint32_t)s << 12)) >> 12;
        v->t = mulRow(x, y, z, m[1], m[5], m[9], (int32_t)((uint32_t)t << 12)) >> 12;
    }

    // Move to the next vertex
    vertexCountIn++;
#ifdef V35_BYPASS
    live35::note(vertexCountIn, 1);
#endif
    int n = ++vertexCount;

    // Move to the next polygon if one has been completed
    switch (polygonType) {
        case 0: { int r = (int)triRem - 1; if (r == 0) { triRem = 3; addPolygon(); } else triRem = (uint8_t)r; break; }
        case 1: if ((n & 3) == 0) addPolygon(); break; // Separate quads
        case 2: if (n >= 3) addPolygon(); break; // Triangle strips
        case 3: if (n >= 4 && (n & 1) == 0) addPolygon(); break; // Quad strips
    }
}

GEOM_REPLACED_WEAK void Gpu3D::addPolygon() {
    // Set the polygon vertex information
    if (__builtin_expect(polygonCountIn >= 2048, 0)) { GEOM_PROBE_EV(0x200, 6, 0); return; }
    int size = 3 + (polygonType & 1);
    savedPolygon.size = size;
    savedPolygon.vertices = vertexCountIn - size;

    // The unclipped vertices in place (M6: no copy; quad strip vertices taken counter-clockwise: 0, 1, 3, 2)
    const Vertex *u = &verticesIn[savedPolygon.vertices];
    const Vertex *u2 = (polygonType == 3) ? u + 3 : u + 2;

    int64_t dot = geomPolyDot(&u[0], &u[1], u2);

    // Separate from vertex store order, the renderer needs to know the raw polygon orientation to calculate edges
    savedPolygon.clockwise = (dot < 0);

    // Every other triangle strip polygon is stored clockwise instead of counter-clockwise
    // Keep track of this, and reverse the dot product of clockwise polygons to accomodate
    if (polygonType == 2) {
        if (clockwise) dot = -dot;
        clockwise = !clockwise;
    }

    // Check if the polygon should be culled
    bool cull = (!renderFront && dot > 0) || (!renderBack && dot < 0);
    if (!cull) {
        // Every vertex inside all six planes (clipPolygon's test): the polygon goes in as it is (M6: no copies)
        bool inside = true;
        for (int j = 0; j < size; j++) {
            const Vertex *v = &u[j];
            int32_t vw = v->w;
            if (__builtin_expect((uint32_t)vw < 0x40000000u, 1)) {
                uint32_t w2 = (uint32_t)vw << 1;
                if ((uint32_t)v->x + (uint32_t)vw > w2 ||
                    (uint32_t)v->y + (uint32_t)vw > w2 ||
                    (uint32_t)v->z + (uint32_t)vw > w2) {
                    inside = false;
                    break;
                }
            }
            else if (v->x < -vw || -v->x < -vw || v->y < -vw || -v->y < -vw || v->z < -vw || -v->z < -vw) {
                inside = false;
                break;
            }
        }
        if (inside) {
            _Polygon *p = &polygonsIn[polygonCountIn];
            copyPolygon(p, &savedPolygon);
            p->crossed = (polygonType == 3);
            p->paletteAddr <<= 4 - (savedPolygon.textureFmt == 2);
            wsAdd(); // (dec05-gasm)
            polygonCountIn++;
            GEOM_PROBE_EV(0x200, 0, 0); // kept, inside
            return;
        }
        if (!geomOutsideXY(u, size)) {
#if defined(GEOM_PROBE) || defined(GEOM_S0PROBE)
            uint16_t pc0 = polygonCountIn;
            clipPolygonSlow(size);
            GEOM_PROBE_EV(0x200, polygonCountIn != pc0 ? 4 : 3, 0); // clipped and kept / clipped to nothing
#else
            clipPolygonSlow(size);
#endif
            return;
        }
        savedPolygon.size = 0;
        GEOM_PROBE_EV(0x200, 2, 0); // outside one X/Y plane
    }
    else GEOM_PROBE_EV(0x200, 1, 0); // culled by its winding

    // Discard culled polygons or polygons wholly beyond one clip plane
    switch (polygonType) {
    case 0: case 1: // Separate polygons
        // Discard the vertices (dec05-geom: one beyond a plane may start a skim of those that follow)
        vertexCountIn -= size;
        S0P(if (!cull) S0Probe::drop(this, skimArm));
        if (!cull && skimArm) { if (skimArm == 1) skimEnter(); else skimArm--; }
        return;

    case 2: // Triangle strips
        if (vertexCount == 3) { // First triangle in the strip
            // Discard the first vertex, but keep the other 2 for the next triangle
            verticesIn[vertexCountIn - 3] = verticesIn[vertexCountIn - 2];
            verticesIn[vertexCountIn - 2] = verticesIn[vertexCountIn - 1];
            vertexCountIn--;
            vertexCount--;
        }
        else if (vertexCountIn < 6144) {
            // End the previous strip, and start a new one with the last 2 vertices
            verticesIn[vertexCountIn - 0] = verticesIn[vertexCountIn - 1];
            verticesIn[vertexCountIn - 1] = verticesIn[vertexCountIn - 2];
            vertexCountIn++;
#ifdef V35_BYPASS
            live35::note(vertexCountIn, 1);
#endif
            vertexCount = 2;
        }
        return;

    case 3: // Quad strips
        if (vertexCount == 4) { // First quad in the strip
            // Discard the first 2 vertices, but keep the other 2 for the next quad
            verticesIn[vertexCountIn - 4] = verticesIn[vertexCountIn - 2];
            verticesIn[vertexCountIn - 3] = verticesIn[vertexCountIn - 1];
            vertexCountIn -= 2;
            vertexCount -= 2;
        }
        else {
            // End the previous strip, and start a new one with the last 2 vertices
            vertexCount = 2;
        }
        return;
    }
}

void Gpu3D::mtxModeCmd(uint32_t param) {
    // Set the matrix mode
    matrixMode = param & 0x00000003;
}

void Gpu3D::mtxPushCmd() {
    // Push the current matrix onto a stack
    switch (matrixMode) {
    case 0: // Projection stack
        if (!(gxStat & BIT(13))) {
            // Push to the single projection stack slot and increment the pointer
            projectionStack = projection;
            gxStat |= BIT(13);
        }
        else {
            // Indicate a matrix stack overflow error
            gxStat |= BIT(15);
        }
        break;

    case 1: case 2: { // Coordinate and directional stacks
        // Get the stack pointer to push to
        uint8_t pointer = (gxStat >> 8) & 0x1F;

        // Indicate a matrix stack overflow error
        // Even though the 31st slot exists, it still causes an overflow error
        if (pointer >= 30)
            gxStat |= BIT(15);

        // Push to the current coordinate and directional stack slots and increment the pointer
        if (pointer < 31) {
            coordinateStack[pointer] = coordinate;
            directionStack[pointer] = direction;
            gxStat += BIT(8);
        }
        break;
    }

    case 3: // Texture stack
        // Push to the single texture stack slot
        textureStack = texture;
        break;
    }

    // Clear the busy bit if no more matrix commands are queued
    if (--matrixQueue == 0)
        gxStat &= ~BIT(14);
}

void Gpu3D::mtxPopCmd(uint32_t param) {
    // Pop a matrix from a stack
    switch (matrixMode) {
    case 0: // Projection stack
        if (gxStat & BIT(13)) {
            // Pop from the single projection stack slot and decrement the pointer
            gxStat &= ~BIT(13);
            projection = projectionStack;
            clipDirty = true;
        }
        else {
            // Indicate a matrix stack underflow error
            gxStat |= BIT(15);
        }
        break;

    case 1: case 2: { // Coordinate and directional stacks
        // Get the stack pointer to pop from
        uint8_t pointer = ((gxStat >> 8) & 0x1F) - ((int8_t)(param << 2) >> 2);

        // Indicate a matrix stack underflow or overflow error
        // Even though the 31st slot exists, it still causes an overflow error
        if (pointer >= 30)
            gxStat |= BIT(15);

        // Pop from the current coordinate and directional stack slots and update the pointer
        if (pointer < 31) {
            gxStat = (gxStat & ~0x1F00) | (pointer << 8);
            coordinate = coordinateStack[pointer];
            direction = directionStack[pointer]; GEOM_DIR_STALE();
            clipDirty = true;
        }
        break;
    }

    case 3: // Texture stack
        // Pop from the single texture stack slot
        texture = textureStack;
        break;
    }

    // Clear the busy bit if no more matrix commands are queued
    if (--matrixQueue == 0)
        gxStat &= ~BIT(14);
}

void Gpu3D::mtxStoreCmd(uint32_t param) {
    // Store a matrix to the stack
    switch (matrixMode) {
    case 0: // Projection stack
        // Store to the single projection stack slot
        projectionStack = projection;
        break;

    case 1: case 2: { // Coordinate and directional stacks
        // Get the stack address to store to
        int address = param & 0x0000001F;

        // Indicate a matrix stack overflow error
        // Even though the 31st slot exists, it still causes an overflow error
        if (address == 31) gxStat |= BIT(15);

        // Store to the current coordinate and directional stack slots
        coordinateStack[address] = coordinate;
        directionStack[address] = direction;
        break;
    }

    case 3: // Texture stack
        // Store to the single texture stack slot
        textureStack = texture;
        break;
    }
}

void Gpu3D::mtxRestoreCmd(uint32_t param) {
    // Restore a matrix from the stack
    switch (matrixMode) {
    case 0: // Projection stack
        // Restore from the single projection stack slot
        projection = projectionStack;
        clipDirty = true;
        break;

    case 1: case 2: { // Coordinate and directional stacks
        // Get the stack address to store to
        int address = param & 0x0000001F;

        // Indicate a matrix stack overflow error
        // Even though the 31st slot exists, it still causes an overflow error
        if (address == 31) gxStat |= BIT(15);

        // Restore from the current coordinate and directional stack slots
        coordinate = coordinateStack[address];
        direction = directionStack[address]; GEOM_DIR_STALE();
        clipDirty = true;
        break;
   }

    case 3: // Texture stack
        // Restore from the single texture stack slot
        texture = textureStack;
        break;
    }
}

void Gpu3D::mtxIdentityCmd() {
    // Set a matrix to the identity matrix
    switch (matrixMode) {
    case 0: // Projection stack
        projection = Matrix();
        clipDirty = true;
        break;

    case 1: // Coordinate stack
        coordinate = Matrix();
        clipDirty = true;
        break;

    case 2: // Coordinate and directional stacks
        coordinate = Matrix();
        direction = Matrix(); GEOM_DIR_STALE();
        clipDirty = true;
        break;

    case 3: // Texture stack
        texture = Matrix();
        break;
    }
}

static inline void storeMtx43(int32_t *__restrict d, const uint32_t *__restrict p) {
    d[0] = (int32_t)p[0]; d[1] = (int32_t)p[1]; d[2]  = (int32_t)p[2];  d[3]  = 0;
    d[4] = (int32_t)p[3]; d[5] = (int32_t)p[4]; d[6]  = (int32_t)p[5];  d[7]  = 0;
    d[8] = (int32_t)p[6]; d[9] = (int32_t)p[7]; d[10] = (int32_t)p[8];  d[11] = 0;
    d[12] = (int32_t)p[9]; d[13] = (int32_t)p[10]; d[14] = (int32_t)p[11]; d[15] = 1 << 12;
}

void Gpu3D::mtxLoad44Cmd(const uint32_t *params) {
    // Set a matrix directly from the 4x4 parameter words (no stack Matrix temporary)
    int32_t *dst;
    switch (matrixMode) {
    case 0: dst = projection.data; clipDirty = true; break;
    case 1: case 2: dst = coordinate.data; clipDirty = true; break;
    case 3: dst = texture.data; break;
    default: return;
    }
    memcpy(dst, params, sizeof(Matrix));
    if (matrixMode == 2) { memcpy(direction.data, params, sizeof(Matrix)); GEOM_DIR_STALE(); }
}

void Gpu3D::mtxLoad43Cmd(const uint32_t *params) {
    // Store the 4x3 matrix directly into the target (single expansion, zero stack Matrix)
    int32_t *dst;
    switch (matrixMode) {
    case 0: dst = projection.data; clipDirty = true; break;
    case 1: case 2: dst = coordinate.data; clipDirty = true; break;
    case 3: dst = texture.data; break;
    default: return;
    }
    storeMtx43(dst, params);
    if (matrixMode == 2) { memcpy(direction.data, dst, sizeof(Matrix)); GEOM_DIR_STALE(); }
}

void Gpu3D::mtxMult44Cmd(const uint32_t *params) {
    // Multiply a matrix in place directly from the 4x4 parameter words (zero stack Matrix/memcpy)
    const int32_t *a = reinterpret_cast<const int32_t *>(params);
    int32_t *dst;
    switch (matrixMode) {
    case 0: dst = projection.data; clipDirty = true; break;
    case 1: case 2: dst = coordinate.data; clipDirty = true; break;
    case 3: dst = texture.data; break;
    default: return;
    }
    geomMatMulIn(dst, a);
    if (matrixMode == 2) { geomMatMulIn(direction.data, a); GEOM_DIR_STALE(); }
}

void Gpu3D::mtxMult43Cmd(const uint32_t *params) {
    // Multiply a matrix in place by the 4x3 parameters (48-mul direct kernel, zero stack Matrix/memcpy)
    int32_t *dst;
    switch (matrixMode) {
    case 0: dst = projection.data; clipDirty = true; break;
    case 1: case 2: dst = coordinate.data; clipDirty = true; break;
    case 3: dst = texture.data; break;
    default: return;
    }
    geomMatMul43In(dst, params);
    if (matrixMode == 2) { geomMatMul43In(direction.data, params); GEOM_DIR_STALE(); }
}

void Gpu3D::mtxMult33Cmd(const uint32_t *params) {
    // Multiply a matrix in place by the 3x3 parameters (36-mul direct kernel, zero stack Matrix/memcpy)
    int32_t *dst;
    switch (matrixMode) {
    case 0: dst = projection.data; clipDirty = true; break;
    case 1: case 2: dst = coordinate.data; clipDirty = true; break;
    case 3: dst = texture.data; break;
    default: return;
    }
    geomMatMul33In(dst, params);
    if (matrixMode == 2) { geomMatMul33In(direction.data, params); GEOM_DIR_STALE(); }
}

void Gpu3D::mtxScaleCmd(const uint32_t *params) {
    // Multiply a matrix by the scale matrix diag(params[0..2], 1) (geom2: as its 12 nonzero products, geomScaleRows)
    switch (matrixMode) {
    case 0: // Projection stack
        geomScaleRows(projection.data, (int32_t)params[0], (int32_t)params[1], (int32_t)params[2]);
        clipDirty = true;
        break;

    case 1: case 2: // Coordinate stack
        geomScaleRows(coordinate.data, (int32_t)params[0], (int32_t)params[1], (int32_t)params[2]);
        clipDirty = true;
        break;

    case 3: // Texture stack
        geomScaleRows(texture.data, (int32_t)params[0], (int32_t)params[1], (int32_t)params[2]);
        break;
    }
}

GEOM_REPLACED_WEAK void Gpu3D::mtxTransCmd(const uint32_t *params) {
    // Multiply a matrix by the translation matrix (identity, row 3 = (params[0..2], 1); geom2: as its last row,
    // geomTransRow)
    switch (matrixMode) {
    case 0: // Projection stack
        geomTransRow(projection.data, (int32_t)params[0], (int32_t)params[1], (int32_t)params[2]);
        clipDirty = true;
        break;

    case 1: // Coordinate stack
        geomTransRow(coordinate.data, (int32_t)params[0], (int32_t)params[1], (int32_t)params[2]);
        clipDirty = true;
        break;

    case 2: // Coordinate and directional stacks
        geomTransRow(coordinate.data, (int32_t)params[0], (int32_t)params[1], (int32_t)params[2]);
        geomTransRow(direction.data, (int32_t)params[0], (int32_t)params[1], (int32_t)params[2]);
        clipDirty = true;
        break;

    case 3: // Texture stack
        geomTransRow(texture.data, (int32_t)params[0], (int32_t)params[1], (int32_t)params[2]);
        break;
    }
}

void Gpu3D::colorCmd(uint32_t param) {
    // Set the vertex color
    savedVertex.color = rgb5ToRgb6(param);
}

// Specular-enabled lighting path (out-of-line so the common diffuse/ambient path stays spill-free and compact).
uint32_t Gpu3D::lightOfSpec(int32_t tx, int32_t ty, int32_t tz) const {
    uint32_t mask = enabledLights & 0xFu;
    uint32_t color = emissionColor;
    int r = (color >> 0) & 0x3F;
    int g = (color >> 6) & 0x3F;
    int b = (color >> 12) & 0x3F;
    const uint32_t sm = lightSpecMask, dm = lightDiffMask;
    const bool useShin = shininessEnabled;
    do {
        int i = __builtin_ctz(mask);
        uint32_t bit = BIT(i);
        mask &= mask - 1;

        const LightTerm &lt = lightTerm[i];
        r += lt.amb[0];
        g += lt.amb[1];
        b += lt.amb[2];

        if (dm & bit) {
            int diffuseLevel = -mulRow3(lightVector[i].x, lightVector[i].y, lightVector[i].z, tx, ty, tz);
            if (diffuseLevel > 0) {
                if (diffuseLevel > (1 << 12)) diffuseLevel = (1 << 12);
                r += (lt.diff[0] * diffuseLevel) >> 18;
                g += (lt.diff[1] * diffuseLevel) >> 18;
                b += (lt.diff[2] * diffuseLevel) >> 18;
            }
        }

        if (sm & bit) {
            int shininessLevel = -mulRow3(halfVector[i].x, halfVector[i].y, halfVector[i].z, tx, ty, tz);
            if (shininessLevel <= 0) {
                shininessLevel = useShin ? (shininess[0] << 4) : 0;
            }
            else {
                if (shininessLevel > (1 << 12)) shininessLevel = (1 << 12);
                shininessLevel = (shininessLevel * shininessLevel) >> 12;

                // NooDS quirk kept: a level of exactly 1.0 indexes shininess[128], one past the table, and reads the byte
                // after it (the low byte of viewport[0] in NooDS's member order); spelled out so the member order is free
                if (useShin) {
                    uint32_t idx = shininessLevel >> 5;
                    shininessLevel = (idx < 128 ? shininess[idx] : (uint8_t)viewport[0]) << 4;
                }
            }

            if (shininessLevel) {
                r += (lt.spec[0] * shininessLevel) >> 18;
                g += (lt.spec[1] * shininessLevel) >> 18;
                b += (lt.spec[2] * shininessLevel) >> 18;
            }
        }

        if (r > 0x3F) r = 0x3F;
        if (g > 0x3F) g = 0x3F;
        if (b > 0x3F) b = 0x3F;
    } while (mask);
    return (b << 12) | (g << 6) | r;
}

// normalCmd's lighting of the transformed normal (tx, ty, tz), from the emission colour (M6: the per-light colour
// products precomputed; dec02-geom: register-resident diffuse/ambient fast path, specular split out-of-line)
__attribute__((always_inline)) inline uint32_t Gpu3D::lightOf(int32_t tx, int32_t ty, int32_t tz) const {
    uint32_t mask = enabledLights & 0xFu;
    if (!mask) return emissionColor;
    if (__builtin_expect(mask & lightSpecMask, 0))
        return lightOfSpec(tx, ty, tz);
    uint32_t color = emissionColor;
    int r = (color >> 0) & 0x3F;
    int g = (color >> 6) & 0x3F;
    int b = (color >> 12) & 0x3F;
    const uint32_t dm = lightDiffMask;
    do {
        int i = __builtin_ctz(mask);
        uint32_t bit = BIT(i);
        mask &= mask - 1;

        const LightTerm &lt = lightTerm[i];
        r += lt.amb[0];
        g += lt.amb[1];
        b += lt.amb[2];

        if (dm & bit) {
            int diffuseLevel = -mulRow3(lightVector[i].x, lightVector[i].y, lightVector[i].z, tx, ty, tz);
            if (diffuseLevel > 0) {
                if (diffuseLevel > (1 << 12)) diffuseLevel = (1 << 12);
                r += (lt.diff[0] * diffuseLevel) >> 18;
                g += (lt.diff[1] * diffuseLevel) >> 18;
                b += (lt.diff[2] * diffuseLevel) >> 18;
            }
        }

        if (r > 0x3F) r = 0x3F;
        if (g > 0x3F) g = 0x3F;
        if (b > 0x3F) b = 0x3F;
    } while (mask);
    return (b << 12) | (g << 6) | r;
}

void Gpu3D::normalTexCoord(int32_t nx, int32_t ny, int32_t nz) {
    const int32_t *m = texture.data;
    savedVertex.s = mulRow(nx, ny, nz, m[0], m[4], m[8], (int32_t)((uint32_t)s << 12)) >> 12;
    savedVertex.t = mulRow(nx, ny, nz, m[1], m[5], m[9], (int32_t)((uint32_t)t << 12)) >> 12;
}

// Headless comparison against eager lighting, generic matrix delivery
// and the command walk on culled lists. No player setting.
extern "C" { int nds_geomfold = 1; }

GEOM_REPLACED void Gpu3D::normalCmd(uint32_t param) {
    GEOM_OPAQUE(param); uint32_t lights = enabledLights & 0xFu;
    if (__builtin_expect(textureCoordMode != 2 && !lights, 0)) {
        savedVertex.color = emissionColor;
        return;
    }

    // Get the normal vector
    int32_t nx = ((int16_t)((param & 0x000003FF) << 6)) >> 3;
    int32_t ny = ((int16_t)((param & 0x000FFC00) >> 4)) >> 3;
    int32_t nz = ((int16_t)((param & 0x3FF00000) >> 14)) >> 3;

    // Transform the texture coordinates (the texture matrix with S and T in its last row, W = 1)
    if (__builtin_expect(textureCoordMode == 2, 0))
        normalTexCoord(nx, ny, nz);

    if (!lights) {
        savedVertex.color = emissionColor;
        return;
    }

    // Multiply the normal vector with the directional matrix
    geomNormalXform(direction.data, nx, ny, nz);
    if (__builtin_expect(lightDiffMask & LIGHT_DIRTY, 0)) updateLightTerms();
    savedVertex.color = lightOf(nx, ny, nz);
}

void Gpu3D::texCoordCmd(uint32_t param) {
    // Set the untransformed texture coordinates
    s = (int16_t)(param >> 0);
    t = (int16_t)(param >> 16);

    // Transform the texture coordinates
    if (textureCoordMode == 1) {
        // The vertex (S << 8, T << 8, 1 << 8, 1 << 8) times the texture matrix (Vertex::operator*, M6 inline)
        const int32_t *m = texture.data;
        int32_t vx = s * 256, vy = t * 256;
        int32_t rx = (int32_t)(((int64_t)vx * m[0] + (int64_t)vy * m[4] + (int64_t)256 * m[8] + (int64_t)256 * m[12]) >> 12);
        int32_t ry = (int32_t)(((int64_t)vx * m[1] + (int64_t)vy * m[5] + (int64_t)256 * m[9] + (int64_t)256 * m[13]) >> 12);

        // Save the transformed coordinates
        savedVertex.s = rx >> 8;
        savedVertex.t = ry >> 8;
    }
    else {
        savedVertex.s = s;
        savedVertex.t = t;
    }
}

void Gpu3D::vtx16Cmd(const uint32_t *params) {
    // Set the X, Y, and Z coordinates
    savedVertex.x = (int16_t)(params[0] >> 0);
    savedVertex.y = (int16_t)(params[0] >> 16);
    savedVertex.z = (int16_t)(params[1]);
    addVertex();
}

void Gpu3D::vtx10Cmd(uint32_t param) {
    // Set the X, Y, and Z coordinates
    savedVertex.x = (int16_t)((param & 0x000003FF) << 6);
    savedVertex.y = (int16_t)((param & 0x000FFC00) >> 4);
    savedVertex.z = (int16_t)((param & 0x3FF00000) >> 14);
    addVertex();
}

void Gpu3D::vtxXYCmd(uint32_t param) {
    // Set the X and Y coordinates
    savedVertex.x = (int16_t)(param >> 0);
    savedVertex.y = (int16_t)(param >> 16);
    addVertex();
}

void Gpu3D::vtxXZCmd(uint32_t param) {
    // Set the X and Z coordinates
    savedVertex.x = (int16_t)(param >> 0);
    savedVertex.z = (int16_t)(param >> 16);
    addVertex();
}

void Gpu3D::vtxYZCmd(uint32_t param) {
    // Set the Y and Z coordinates
    savedVertex.y = (int16_t)(param >> 0);
    savedVertex.z = (int16_t)(param >> 16);
    addVertex();
}

void Gpu3D::vtxDiffCmd(uint32_t param) {
    // Add offsets to the X, Y, and Z coordinates
    savedVertex.x += ((int16_t)((param & 0x000003FF) << 6) / 8) >> 3;
    savedVertex.y += ((int16_t)((param & 0x000FFC00) >> 4) / 8) >> 3;
    savedVertex.z += ((int16_t)((param & 0x3FF00000) >> 14) / 8) >> 3;
    addVertex();
}

void Gpu3D::polygonAttrCmd(uint32_t param) {
    // Set the polygon attributes
    // Values are not actually applied until the next vertex list
    polygonAttr = param;
}

void Gpu3D::texImageParamCmd(uint32_t param) {
    // Set the texture parameters
    savedPolygon.textureAddr = (param & 0x0000FFFF) << 3;
    savedPolygon.sizeS = 8 << ((param & 0x00700000) >> 20);
    savedPolygon.sizeT = 8 << ((param & 0x03800000) >> 23);
    savedPolygon.repeatS = param & BIT(16);
    savedPolygon.repeatT = param & BIT(17);
    savedPolygon.flipS = param & BIT(18);
    savedPolygon.flipT = param & BIT(19);
    savedPolygon.textureFmt = (param & 0x1C000000) >> 26;
    savedPolygon.transparent0 = param & BIT(29);
    textureCoordMode = (param & 0xC0000000) >> 30;
}

void Gpu3D::plttBaseCmd(uint32_t param) {
    // Set the palette base address
    savedPolygon.paletteAddr = param & 0x00001FFF;
}

void Gpu3D::difAmbCmd(uint32_t param) {
    GEOM_LIGHT_STALE(); // Set the diffuse and ambient reflection colors
    uint32_t diffuse = rgb5ToRgb6(param), ambient = rgb5ToRgb6(param >> 16);
    if (diffuse != diffuseColor || ambient != ambientColor) {
        diffuseColor = diffuse;
        ambientColor = ambient;
        lightDiffMask |= LIGHT_DIRTY;
    }

    if (!nds_geomfold) updateLightTerms();
    // Directly set the vertex color
    if (param & BIT(15))
        savedVertex.color = diffuseColor;
}

void Gpu3D::speEmiCmd(uint32_t param) {
    GEOM_LIGHT_STALE(); // Set the specular reflection and emission colors
    uint32_t specular = rgb5ToRgb6(param);
    if (specular != specularColor) {
        specularColor = specular;
        lightDiffMask |= LIGHT_DIRTY;
    }
    emissionColor = rgb5ToRgb6(param >> 16);

    if (!nds_geomfold) updateLightTerms();
    // Set the shininess table toggle
    shininessEnabled = param & BIT(15);
}

void Gpu3D::lightVectorCmd(uint32_t param) {
    GEOM_LIGHT_STALE(); // Set one of the light vectors
    lightVector[param >> 30].x = ((int16_t)((param & 0x000003FF) << 6)) >> 3;
    lightVector[param >> 30].y = ((int16_t)((param & 0x000FFC00) >> 4)) >> 3;
    lightVector[param >> 30].z = ((int16_t)((param & 0x3FF00000) >> 14)) >> 3;

    // Multiply the light vector by the directional matrix
    lightVector[param >> 30] = lightVector[param >> 30] * direction;

    // Set one of the half vectors
    halfVector[param >> 30].x = (lightVector[param >> 30].x) / 2;
    halfVector[param >> 30].y = (lightVector[param >> 30].y) / 2;
    halfVector[param >> 30].z = (lightVector[param >> 30].z - (1 << 12)) / 2;
}

void Gpu3D::lightColorCmd(uint32_t param) {
    GEOM_LIGHT_STALE(); // Set one of the light colors
    uint32_t color = rgb5ToRgb6(param);
    if (lightColor[param >> 30] != color) {
        lightColor[param >> 30] = color;
        lightDiffMask |= LIGHT_DIRTY;
    }
    if (!nds_geomfold) updateLightTerms();
}

void Gpu3D::shininessCmd(const uint32_t *params) {
    // Set the values of the specular reflection shininess table
    for (int i = 0; i < 32; i++) {
        shininess[i * 4 + 0] = params[i] >> 0;
        shininess[i * 4 + 1] = params[i] >> 8;
        shininess[i * 4 + 2] = params[i] >> 16;
        shininess[i * 4 + 3] = params[i] >> 24;
    }
}

void Gpu3D::beginVtxsCmd(uint32_t param) {
    // Clipping a polygon strip starts a new strip with the last 2 vertices of the old one
    // Discard these vertices if they're unused
    if (vertexCount < 3 + (polygonType & 1) && !(geomFlags & GF_SKIP))
        vertexCountIn -= vertexCount;
    geomFlags &= ~GF_CWUNSURE; // (the strip parity starts again)

    // Process the previous vertex list and start a new one
    processVertices();
    polygonType = param & 0x00000003;
    vertexCount = 0;
    triRem = 3;
    clockwise = false;

    // Apply the polygon attributes
    enabledLights = polygonAttr & 0x0000000F;
    savedPolygon.mode = (polygonAttr & 0x00000030) >> 4;
    renderBack = polygonAttr & BIT(6);
    renderFront = polygonAttr & BIT(7);
    savedPolygon.transNewDepth = polygonAttr & BIT(11);
    savedPolygon.depthTestEqual = polygonAttr & BIT(14);
    savedPolygon.fog = polygonAttr & BIT(15);
    savedPolygon.alpha = ((polygonAttr & 0x001F0000) >> 16) * 2;
    if (savedPolygon.alpha > 0) savedPolygon.alpha++;
    savedPolygon.id = (polygonAttr & 0x3F000000) >> 24;
}

void Gpu3D::swapBuffersCmd(uint32_t param) {
    // Set the W-buffering toggle
    savedPolygon.wBuffer = param & BIT(1);

    // Halt the geometry engine
    // The buffers will be swapped and the engine unhalted on next V-blank
    state = GX_HALTED;
}

void Gpu3D::viewportCmd(uint32_t param) {
    // Set the viewport dimensions to apply for the next vertex list
    viewportNext[0] = ((param >> 0) & 0xFF) & 0x1FF;
    viewportNext[1] = (191 - ((param >> 24) & 0xFF)) & 0xFF;
    viewportNext[2] = (((param >> 16) & 0xFF) - viewportNext[0] + 1) & 0x1FF;
    viewportNext[3] = ((191 - ((param >> 8) & 0xFF)) - viewportNext[1] + 1) & 0xFF;
}

void Gpu3D::boxTestCmd(const uint32_t *params) {
    // Store the parameters (X-pos, Y-pos, Z-pos, width, height, depth)
    int16_t boxTestCoords[6] = {
        (int16_t)params[0], (int16_t)(params[0] >> 16),
        (int16_t)params[1], (int16_t)(params[1] >> 16),
        (int16_t)params[2], (int16_t)(params[2] >> 16)
    };

    // Add positions to the offsets so everything is a 16-bit position
    boxTestCoords[3] += boxTestCoords[0];
    boxTestCoords[4] += boxTestCoords[1];
    boxTestCoords[5] += boxTestCoords[2];

    // Define the coordinate indices that make up the box vertices
    static const uint8_t indices[8 * 3] = {
        0, 1, 2,
        3, 1, 2,
        0, 4, 2,
        0, 1, 5,
        3, 4, 2,
        3, 1, 5,
        0, 4, 5,
        3, 4, 5
    };

    // Update the clip matrix if necessary
    if (clipDirty) {
        S0P(S0Probe::clipRebuild(this, 1));
        geomMatMul(clip.data, coordinate.data, projection.data);
        clipDirty = false; GEOM_CLIP_STALE();
    }

    // Clear the busy bit if no more test commands are queued
    if ((testQueue -= 3) == 0)
        gxStat &= ~BIT(0);

    // Transform the 8 box corners with geomXformVertex, checking trivial accept (any corner inside) and
    // sound trivial reject (all 8 corners strictly outside one clip plane).
    Vertex vertices[8];
    uint32_t rejs[8];
    uint32_t allRej = 0x3Fu;
    for (int i = 0; i < 8; i++) {
        Vertex src;
        src.x = boxTestCoords[indices[i * 3 + 0]];
        src.y = boxTestCoords[indices[i * 3 + 1]];
        src.z = boxTestCoords[indices[i * 3 + 2]];
        geomXformVertex(&vertices[i], &src, clip.data);
        uint32_t rej;
        uint32_t oc = clipOutcode(&vertices[i], &rej);
        if (oc == 0) {
            gxStat |= BIT(1);
            return;
        }
        rejs[i] = rej;
        allRej &= rej;
    }
    if (allRej != 0) {
        gxStat &= ~BIT(1);
        return;
    }

    // Clip each face on demand (skipping faces whose 4 corners trivially reject)
    static const uint8_t faceIdx[6][4] = {
        { 0, 1, 4, 2 },
        { 3, 5, 7, 6 },
        { 3, 5, 1, 0 },
        { 6, 7, 4, 2 },
        { 0, 3, 6, 2 },
        { 1, 5, 7, 4 }
    };
    alignas(Vertex) uint8_t clipBuf[GEOM_CLIP_MAX * sizeof(Vertex)];
    Vertex *clipped = reinterpret_cast<Vertex*>(clipBuf);
    for (int i = 0; i < 6; i++) {
        const uint8_t *fi = faceIdx[i];
        if ((rejs[fi[0]] & rejs[fi[1]] & rejs[fi[2]] & rejs[fi[3]]) != 0)
            continue;
        Vertex face[4] = { vertices[fi[0]], vertices[fi[1]], vertices[fi[2]], vertices[fi[3]] };
        uint8_t size = 4;
        clipPolygon(face, clipped, &size);
        if (size > 0) {
            gxStat |= BIT(1);
            return;
        }
    }

    // Clear the result bit if none of the faces were in view
    gxStat &= ~BIT(1);
}

void Gpu3D::posTestCmd(const uint32_t *params) {
    // Set the X, Y, and Z coordinates, overwriting the saved vertex
    savedVertex.x = (int16_t)(params[0] >> 0);
    savedVertex.y = (int16_t)(params[0] >> 16);
    savedVertex.z = (int16_t)(params[1]);
    savedVertex.w = 1 << 12;

    // Update the clip matrix if necessary
    if (clipDirty) {
        S0P(S0Probe::clipRebuild(this, 2));
        geomMatMul(clip.data, coordinate.data, projection.data);
        clipDirty = false; GEOM_CLIP_STALE();
    }

    // Multiply the vertex with the clip matrix and set the result
    Vertex vertex;
    geomXformVertex(&vertex, &savedVertex, clip.data);
    posResult[0] = vertex.x;
    posResult[1] = vertex.y;
    posResult[2] = vertex.z;
    posResult[3] = vertex.w;

    // Clear the busy bit if no more test commands are queued
    if ((testQueue -= 2) == 0)
        gxStat &= ~BIT(0);
}

void Gpu3D::vecTestCmd(uint32_t param) {
    // Set the vector components
    Vertex vector;
    vector.x = ((int16_t)((param & 0x000003FF) << 6)) >> 3;
    vector.y = ((int16_t)((param & 0x000FFC00) >> 4)) >> 3;
    vector.z = ((int16_t)((param & 0x3FF00000) >> 14)) >> 3;

    // Multiply the vector with the directional matrix and set the result
    // The result has 4-bit signs and 12-bit fractions
    vector = vector * direction;
    vecResult[0] = ((int16_t)((uint32_t)vector.x << 3)) >> 3;
    vecResult[1] = ((int16_t)((uint32_t)vector.y << 3)) >> 3;
    vecResult[2] = ((int16_t)((uint32_t)vector.z << 3)) >> 3;

    // Clear the busy bit if no more test commands are queued
    if (--testQueue == 0)
        gxStat &= ~BIT(0);
}


// One FIFO entry (each GXFIFO parameter word, each named-port write). M6: inline into writeGxFifo, GXSTAT kept in
// a register, the rare paths (halt, matrix and test commands, idle start) after the common one.
__attribute__((always_inline)) inline void Gpu3D::addEntry(uint8_t command, uint32_t param) {
    // geom3 step 2: in skip mode the entry is appended to the recording (its tail is the FIFO): with room for it, and
    // with its command byte its group's when it is not the first of one (else built as usual from here)
    bool rec = __builtin_expect(geomFlags & GF_SKIP, 0);
    if (__builtin_expect(rec, 0)) {
        if (__builtin_expect(dlOpenWords, 0)) dlCloseOpen(); // (dec12-harvest: a run is open only in skip mode, gpu_3d.h)
        if (recNW[recIn] < GEOM_REC_WORDS && recNC[recIn] < GEOM_REC_CMDS && (groupRem == 0 || command == groupCmd)) {
            if (groupRem == 0) {
                recCmd[recIn][recNC[recIn]++] = (command == REC_CMD_DL_REF) ? 0 : command;
                groupCmd = command;
                uint32_t pc = paramCounts[command];
                groupRem = pc > 1 ? pc - 1 : 0;
            }
            else groupRem--;
            recWord[recIn][recNW[recIn]++] = param;
        }
        else { skipStats.recordFull++; materialiseIn(); rec = false; }
    }
    uint32_t size = fifo.size(), pipe = pipeSize, queued = size - pipe;
    uint32_t stat = gxStat;
    if (queued == 0 && pipe < 4) {
        // Move data directly into the pipe if the FIFO is empty and the pipe isn't full
        if (rec) fifo.count++; else fifo.push(command, param);
        pipeSize = pipe + 1;

        // Update the FIFO status
        stat |= BIT(27); // Commands executing
    }
    else {
        // If the FIFO is full, halt the CPU until space is free
        if (__builtin_expect(queued >= 256, 0))
            GX_HALT();

        // Move data into the FIFO
        if (rec) fifo.count++; else fifo.push(command, param);
        queued++;

        // Update the FIFO status: FIFO entries, FIFO not empty; if the FIFO is half full or more, disable GXFIFO DMA
        stat = (stat & ~(0x01FF0000 | BIT(26))) | (queued << 16);
        if (queued >= 128) stat &= ~BIT(25);
    }

    if (__builtin_expect((uint32_t)(command - 0x11) < 2, 0)) { // MTX_PUSH, MTX_POP
        // Track queued matrix commands and set the busy bit until they finish
        matrixQueue++;
        stat |= BIT(14);
    }
    else if (__builtin_expect((uint32_t)(command - 0x70) < 3, 0)) { // BOX_TEST, POS_TEST, VEC_TEST
        // Track queued test commands and set the busy bit until they finish
        testQueue++;
        stat |= BIT(0);
    }
    gxStat = stat;

    // Start executing commands if one is ready
    if (__builtin_expect(state == GX_IDLE, 0) && fifo.size() >= paramCounts[frontCmd()]) {
        GX_SCHEDULE(2);
        state = GX_RUNNING;
    }
}

// paramCounts for writeGxFifo's fast path: 0 where the full path is needed (no parameters, the matrix stack and
// test commands, whose entries count in matrixQueue/testQueue)
static const uint8_t fastCounts[0x100] = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, // 0x00-0x0F
    1, 0, 0, 1, 1, 0, 16, 12, 16, 12, 9, 3, 3, 0, 0, 0, // 0x10-0x1F (0x12 MTX_POP: full path)
    1, 1, 1, 2, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, // 0x20-0x2F
    1, 1, 1, 1, 32, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, // 0x30-0x3F
    1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, // 0x40-0x4F
    1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, // 0x50-0x5F
    1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, // 0x60-0x6F
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, // 0x70-0x7F (BOX/POS/VEC_TEST: full path)
};

__attribute__((always_inline)) inline void Gpu3D::writeGxFifoOne(uint32_t value) {
    // M6 fast path, a parameter word in the common case: the FIFO holds entries beyond the pipe (addEntry's second
    // branch) and is not full, the engine is not idle, the command is not a matrix stack or test command (no queue
    // counters), and after it either more parameters of the same command follow or the next packed command takes
    // parameters (no zero-parameter entries to add). Everything else: writeGxFifoSlow (NooDS's code).
    uint32_t packed = gxFifo;
    uint32_t command = packed & 0xFF;
    uint32_t size = fifo.count, queued = size - pipeSize;
    uint32_t pc = fastCounts[command]; // 0 for packed == 0 and for the commands that need the full path
    if (pc != 0 && queued - 1 < 255 && size < 512 && state != GX_IDLE) {
        uint32_t n = (uint8_t)(gxFifoCount + 1);
        uint32_t next = packed >> 8;
        if (n != pc ? pc != 0 : (next == 0 || paramCounts[next & 0xFF] != 0)) {
            Entry &e = fifo.buf[(fifo.head + size) & (fifo.cap - 1)];
            e.command = command;
            e.param = value;
            fifo.count = size + 1;
            queued++;
            uint32_t stat = (gxStat & ~(0x01FF0000 | BIT(26))) | (queued << 16);
            if (queued >= 128) stat &= ~BIT(25);
            gxStat = stat;
            if (n != pc) {
                gxFifoCount = n;
            }
            else {
                gxFifoCount = 0;
                gxFifo = next;
            }
            return;
        }
    }
    else if (pc != 0 && queued == 0 && pipeSize < 4) {
        // geom2: the same parameter word with no entry beyond the pipe and the pipe not full (addEntry's first branch:
        // into the pipe, GXSTAT bit 27), and an idle engine started when its first command is whole
        uint32_t n = (uint8_t)(gxFifoCount + 1);
        uint32_t next = packed >> 8;
        if (n != pc || next == 0 || paramCounts[next & 0xFF] != 0) {
            Entry &e = fifo.buf[(fifo.head + size) & (fifo.cap - 1)];
            e.command = command;
            e.param = value;
            fifo.count = size + 1;
            pipeSize++;
            gxStat |= BIT(27);
            if (n != pc) {
                gxFifoCount = n;
            }
            else {
                gxFifoCount = 0;
                gxFifo = next;
            }
            if (state == GX_IDLE && size + 1 >= paramCounts[fifo.frontCommand()]) {
                GX_SCHEDULE(2);
                state = GX_RUNNING;
            }
            return;
        }
    }
    else if (packed == 0 && paramCounts[value & 0xFF] != 0) {
        // A command word whose first command takes parameters: nothing to add yet
        gxFifo = value;
        return;
    }
    writeGxFifoSlow(value);
}

__attribute__((always_inline)) inline void Gpu3D::skipOne(uint32_t value) {
    // geom3 step 2: a CPU GXFIFO store in skip mode, the common cases as writeGxFifoOne's two fast paths have them, into
    // the recording: a parameter word of the packed command (not a matrix or test queue one, fastCounts) short of the
    // halt, its group in order and room for it, and after it either more of its parameters or a next packed command
    // that takes some; into the pipe while no entry is beyond it and it is not full (GXSTAT bit 27), else into the FIFO
    // (the count field, bits 26 and 25); an idle engine started when its first command is whole (addEntry's end). A
    // command word whose first command takes parameters. The rest: skipRun
    uint32_t packed = gxFifo, cmd = packed & 0xFF;
    uint32_t size = fifo.count, pipe = pipeSize, queued = size - pipe;
    uint32_t pc = fastCounts[cmd], cnt = gxFifoCount;
    if (pc != 0 && queued < 256 && cnt < pc && groupRem == (cnt ? pc - cnt : 0) && (cnt == 0 || groupCmd == cmd) &&
        recNW[recIn] < GEOM_REC_WORDS && recNC[recIn] < GEOM_REC_CMDS) {
        uint32_t n = cnt + 1, next = packed >> 8;
        if (n != pc || next == 0 || paramCounts[next & 0xFF] != 0) {
            if (cnt == 0) { recCmd[recIn][recNC[recIn]++] = (uint8_t)cmd; groupCmd = (uint8_t)cmd; }
            recWord[recIn][recNW[recIn]++] = value;
            fifo.count = size + 1;
            uint32_t stat = gxStat;
            if (queued == 0 && pipe < 4) { pipeSize = pipe + 1; stat |= BIT(27); }
            else {
                queued++;
                stat = (stat & ~(0x01FF0000 | BIT(26))) | (queued << 16);
                if (queued >= 128) stat &= ~BIT(25);
            }
            gxStat = stat;
            if (n != pc) { gxFifoCount = (uint8_t)n; groupRem = (uint8_t)(pc - n); }
            else { gxFifoCount = 0; gxFifo = next; groupRem = 0; }
            if (__builtin_expect(state == GX_IDLE, 0) && size + 1 >= paramCounts[recCmd[recIn][execC]]) {
                GX_SCHEDULE(2);
                state = GX_RUNNING;
            }
            return;
        }
    }
    else if (packed == 0 && paramCounts[value & 0xFF] != 0) { gxFifo = value; return; }
    skipRun(&value, 1);
}

void Gpu3D::GX_BODY(writeGxFifo)(uint32_t mask, uint32_t value) {
    if (__builtin_expect(gxqOpen, 0)) gxqClose(); // (geom-lazy: the stage's words first)
    PROF_FIFO_WORD();
    G3P(G3Probe::cpuWord(this, value & mask));
    if (__builtin_expect(geomFlags & GF_SKIP, 0)) {
        if (__builtin_expect(dlOpenWords, 0)) dlCloseOpen(); // (dec12-harvest: a run is open only in skip mode, gpu_3d.h)
        uint32_t v = value & mask;
        // (round 2, the fast timing while every stretch is recorded: writeGxFifoLazy; not part of this function,
        // which the calculator build keeps in its hot stretch: src/core/sram/hot_sections.ld). Review M3: only in the
        // fast timing; in the other it can take nothing (lazyFastOk; lazyPart is set only behind it and gxFast is
        // fixed when the engine is made), and the call alone cost 0.36 ms a DS frame at Twinleaf, 0.46 at MKDS
        if (geomLazy && gxFast == 2 && writeGxFifoLazy(v)) return;
        skipOne(v);
        if (__builtin_expect(gxPending, 0)) gxDrainSkipWord();
        return;
    } // (geom3: into the recording)
    writeGxFifoOne(value & mask); // (geom-eager: the ring path's push with direct mode too: directCatch)
    if (__builtin_expect(gxPending, 0) && gxNeedDrain()) gxDrain();
}

// gx1 (geom2: now only with gxfast=1, the paced drain): writeGxFifo(~0, words[i]) for i < n. writeGxFifoOne's fast path takes a parameter word when the engine is
// not idle, pipe < size (entries beyond the pipe), size - pipe < 256 and size < 512, the packed command is not one
// of the full path's (fastCounts 0) and, for a command's last parameter, the next packed command is none or takes
// parameters; a command word whose first command takes parameters only sets the packed word. Inside a run nothing
// but those pushes changes the pipe or the engine state (they change only in addEntry and runCommands, and no event
// runs between the words of one DMA run), and size only grows, so once the queue conditions hold they hold until
// size reaches min(pipe + 256, 512). GXSTAT: every fast push writes the FIFO count field from the new count,
// clears bit 26 and clears bit 25 at 128 or more; the count only grows, so one update from the last count is the
// same. The loop keeps the remaining parameter count of the current command (gxFifoCount = its parameters - rem);
// a state where gxFifoCount is not below the command's count (or not 0 between commands) only arises from a
// state file and takes writeGxFifoOne word by word. Every word the loop does not take goes to writeGxFifoOne with
// the state stored.
void Gpu3D::writeGxFifoRunPaced(const uint32_t *p, uint32_t n) {
    const uint32_t *const end = p + n;
    while (p != end) {
        uint32_t packed = gxFifo, cnt = gxFifoCount;
        uint32_t size = fifo.count, pipe = pipeSize;
        uint32_t limit = pipe + 256 < 512 ? pipe + 256 : 512;
        if (__builtin_expect(gxFast, 0)) {
            if (gxPending && size - pipe >= 64) { gxDrain(); continue; }
            limit = pipe + 128;
        }
        uint32_t pc = 0, rem = 0, next = 0;
        uint32_t cmd = 0;
        bool lastOk = false;
        if (state == GX_IDLE || size <= pipe || size >= limit) { writeGxFifoOne(*p++); continue; }
        if (packed) {
            cmd = packed & 0xFF;
            pc = fastCounts[cmd];
            if (pc == 0 || cnt >= pc) { writeGxFifoOne(*p++); continue; }
            rem = pc - cnt;
            next = packed >> 8;
            lastOk = next == 0 || paramCounts[next & 0xFF] != 0;
        }
        else if (cnt != 0) { writeGxFifoOne(*p++); continue; }
        // pushes go to e onwards; the loop stops after as many words as there is room for (limit - size) and as
        // there are slots before the ring wraps (command words count too, so it may stop early: the word there then
        // takes writeGxFifoOne, which is always right)
        uint32_t at = (fifo.head + size) & (fifo.cap - 1);
        uint32_t room = limit - size, wrap = fifo.cap - at;
        if (room > wrap) room = wrap;
        const uint32_t *const stop = (uint32_t)(end - p) > room ? p + room : end;
        Entry *const e0 = fifo.buf + at;
        Entry *e = e0;
        while (p != stop) {
            uint32_t w = *p;
            if (packed == 0) {
                // a command word: its first command must take parameters, and through the fast path
                if (paramCounts[w & 0xFF] == 0) break;
                p++;
                packed = w;
                cmd = w & 0xFF;
                pc = rem = fastCounts[cmd];
                if (pc == 0) break;
                next = packed >> 8;
                lastOk = next == 0 || paramCounts[next & 0xFF] != 0;
                continue;
            }
            if (rem == 1 && !lastOk) break;
            e->command = (uint8_t)cmd;
            e->param = w;
            e++;
            p++;
            if (--rem == 0) {
                packed = next;
                if (packed) {
                    cmd = packed & 0xFF;
                    pc = rem = fastCounts[cmd];
                    if (pc == 0) break;
                    next = packed >> 8;
                    lastOk = next == 0 || paramCounts[next & 0xFF] != 0;
                }
                else {
                    pc = 0;
                }
            }
        }
        gxFifo = packed;
        gxFifoCount = (uint8_t)(pc - rem);
        if (e != e0) {
            size += e - e0;
            fifo.count = size;
            uint32_t queued = size - pipe;
            uint32_t stat = (gxStat & ~(0x01FF0000 | BIT(26))) | (queued << 16);
            if (queued >= 128) stat &= ~BIT(25);
            gxStat = stat;
        }
        if (p != end) writeGxFifoOne(*p++);
    }
    if (__builtin_expect(gxPending, 0)) gxDrain();
}

// geom2: writeGxFifoRun's per-command table: the parameter count (paramCounts) in bits 0-5, bit 6 = the command's
// entries count in matrixQueue (MTX_PUSH, MTX_POP), bit 7 = in testQueue (BOX/POS/VEC_TEST); 0x80-0xFF take none
static const uint8_t runTab[0x100] = {
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x01, 0x40, 0x41, 0x01, 0x01, 0x00, 0x10, 0x0C, 0x10, 0x0C, 0x09, 0x03, 0x03, 0x00, 0x00, 0x00,
    0x01, 0x01, 0x01, 0x02, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00,
    0x01, 0x01, 0x01, 0x01, 0x20, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x83, 0x82, 0x81, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
};

// geom2 step 2: writeGxFifo(~0, words[i]) for i < n, every case of writeGxFifoOne/writeGxFifoSlow/addEntry in
// registers but an idle engine (addEntry's start of the engine), a FIFO that would reach the CPU halt or the ring's
// end, and a packed state that only a state file makes (each of those: one word by writeGxFifoOne, then on). Inside a
// run nothing but its own pushes changes the FIFO, the pipe or the engine state (no event runs between the words of
// one DMA run, gx1), and the FIFO only grows. Per push (addEntry): with no entry beyond the pipe and a pipe not full,
// into the pipe (GXSTAT bit 27); else into the FIFO (the count field, bit 26 clear, bit 25 clear at 128 or more:
// written once, from the last count, at the end of the stretch: the count only grows, so the result is the same);
// MTX_PUSH/MTX_POP entries count in matrixQueue (bit 14), the tests' in testQueue (bit 0). Per word (writeGxFifoSlow):
// a command word is kept (packed); a parameter word is pushed with the packed command and, after a command's last
// parameter, the packed word moves on; then every zero-parameter command at the packed word's bottom is pushed as an
// entry with parameter 0 (command 0x00 and unknown ones too, NooDS quirk). A word is taken only with room for the 4
// pushes it can make, so a word's pushes are never split.
// dec02-geom: writeGxFifoRun's ARMv5 fast loop over common packed commands (0-param, 1-param, 2-param VTX_16,
// none of the matrix/test queues). Preserves Entry padding bytes by storing command (byte 0) and param (word 4).
// Four one-word vertex commands (0x20..0x27 except the two-word VTX_16) fit
// in the minimum four-entry reservation at label 1. Test all four bytes for
// the shared opcode prefix and for 0x23 before consuming any parameters.
#define WRITERUN_ASM \
    "1:\n\t" \
    "cmp  %[e], %[el]\n\t" \
    "bhs  9f\n\t" \
    "cmp  %[pk], #0\n\t" \
    "bne  2f\n\t" \
    "cmp  %[p], %[we]\n\t" \
    "beq  9f\n\t" \
    "ldr  %[pk], [%[p]], #4\n\t" \
    "cmp  %[pk], #0\n\t" \
    "beq  1b\n\t" \
    "ldr  %[w0], 10f\n\t" \
    "and  %[w1], %[w0], %[pk]\n\t" \
    "ldr  %[w0], 11f\n\t" \
    "cmp  %[w1], %[w0]\n\t" \
    "bne  2f\n\t" \
    "ldr  %[w0], 12f\n\t" \
    "eor  %[ti], %[w0], %[pk]\n\t" \
    "ldr  %[w0], 13f\n\t" \
    "sub  %[w1], %[ti], %[w0]\n\t" \
    "bic  %[w1], %[w1], %[ti]\n\t" \
    "tst  %[w1], %[w0], lsl #7\n\t" \
    "bne  2f\n\t" \
    "sub  %[w0], %[we], %[p]\n\t" \
    "cmp  %[w0], #16\n\t" \
    "blo  2f\n\t" \
    "ldr  %[w0], [%[p]], #4\n\t" \
    "ldr  %[w1], [%[p]], #4\n\t" \
    "strb %[pk], [%[e]]\n\t" \
    "str  %[w0], [%[e], #4]\n\t" \
    "mov  %[pk], %[pk], lsr #8\n\t" \
    "strb %[pk], [%[e], #8]\n\t" \
    "str  %[w1], [%[e], #12]\n\t" \
    "ldr  %[w0], [%[p]], #4\n\t" \
    "ldr  %[w1], [%[p]], #4\n\t" \
    "mov  %[pk], %[pk], lsr #8\n\t" \
    "strb %[pk], [%[e], #16]\n\t" \
    "str  %[w0], [%[e], #20]\n\t" \
    "mov  %[pk], %[pk], lsr #8\n\t" \
    "strb %[pk], [%[e], #24]\n\t" \
    "str  %[w1], [%[e], #28]\n\t" \
    "add  %[e], %[e], #32\n\t" \
    "mov  %[pk], #0\n\t" \
    "b    1b\n\t" \
    "10: .word 0xf8f8f8f8\n\t" \
    "11: .word 0x20202020\n\t" \
    "12: .word 0x23232323\n\t" \
    "13: .word 0x01010101\n\t" \
    "2:\n\t" \
    "and  %[c], %[pk], #255\n\t" \
    "ldrb %[ti], [%[tab], %[c]]\n\t" \
    "cmp  %[ti], #1\n\t" \
    "bne  4f\n\t" \
    "cmp  %[p], %[we]\n\t" \
    "beq  9f\n\t" \
    "ldr  %[w0], [%[p]], #4\n\t" \
    "strb %[c], [%[e], #0]\n\t" \
    "str  %[w0], [%[e], #4]\n\t" \
    "add  %[e], %[e], #8\n\t" \
    "movs %[pk], %[pk], lsr #8\n\t" \
    "b    1b\n\t" \
    "4:\n\t" \
    "bhi  5f\n\t" \
    "mov  %[w0], #0\n\t" \
    "strb %[c], [%[e], #0]\n\t" \
    "str  %[w0], [%[e], #4]\n\t" \
    "add  %[e], %[e], #8\n\t" \
    "movs %[pk], %[pk], lsr #8\n\t" \
    "b    1b\n\t" \
    "5:\n\t" \
    "cmp  %[ti], #2\n\t" \
    "bne  6f\n\t" \
    "sub  %[w0], %[we], %[p]\n\t" \
    "cmp  %[w0], #8\n\t" \
    "blo  9f\n\t" \
    "sub  %[w0], %[el], %[e]\n\t" \
    "cmp  %[w0], #16\n\t" \
    "blo  9f\n\t" \
    "ldr  %[w0], [%[p]], #4\n\t" \
    "ldr  %[w1], [%[p]], #4\n\t" \
    "strb %[c], [%[e], #0]\n\t" \
    "str  %[w0], [%[e], #4]\n\t" \
    "strb %[c], [%[e], #8]\n\t" \
    "str  %[w1], [%[e], #12]\n\t" \
    "add  %[e], %[e], #16\n\t" \
    "movs %[pk], %[pk], lsr #8\n\t" \
    "b    1b\n\t" \
    "6:\n\t" \
    "cmp  %[ti], #64\n\t" \
    "bhs  9f\n\t" \
    "sub  %[w0], %[we], %[p]\n\t" \
    "cmp  %[w0], %[ti], lsl #2\n\t" \
    "blo  9f\n\t" \
    "sub  %[w0], %[el], %[e]\n\t" \
    "cmp  %[w0], %[ti], lsl #3\n\t" \
    "blo  9f\n\t" \
    "7:\n\t" \
    "ldr  %[w0], [%[p]], #4\n\t" \
    "strb %[c], [%[e], #0]\n\t" \
    "str  %[w0], [%[e], #4]\n\t" \
    "add  %[e], %[e], #8\n\t" \
    "subs %[ti], %[ti], #1\n\t" \
    "bne  7b\n\t" \
    "movs %[pk], %[pk], lsr #8\n\t" \
    "b    1b\n\t" \
    "9:\n\t"

void Gpu3D::GX_BODY(writeGxFifoRun)(const uint32_t *p, uint32_t n) {
    if (__builtin_expect(gxqOpen, 0)) gxqClose(); // (geom-lazy: the stage's words first)
    LZP((lzp.dmaRunCalls++, lzp.dmaRunWords += n));
    PROF_SCOPE(PB_GEOM); prof_count(PC_GX_WORDS, 1); // (fe/prof1; geom2: also the paced loop of gxfast=1)
    if (__builtin_expect(gxFast == 1, 0)) { writeGxFifoRunPaced(p, n); return; } // (no run is opened with gxfast=1)
    if (__builtin_expect(geomFlags & GF_SKIP, 0)) { // (geom3 step 2: into the recording)
        if (__builtin_expect(dlOpenWords, 0)) dlCloseOpen(); // (dec12-harvest: a run is open only in skip mode, gpu_3d.h)
        skipRun(p, n);
        return;
    }
    static_assert(sizeof(Entry) == 8 && offsetof(Entry, command) == 0 && offsetof(Entry, param) == 4, "Entry layout");
    const uint32_t *const end = p + n;
    while (p != end) {
        if (__builtin_expect(gxPending && fifo.count >= pipeSize + 192u, 0)) { gxDrain(); continue; }
        if (gxDirect) { const uint32_t *q = directRun(p, end); if (q != p) { p = q; continue; } } // (geom-eager)
        uint32_t packed = gxFifo, cmd = packed & 0xFF, pc = paramCounts[cmd], cnt = gxFifoCount;
        if (state == GX_IDLE || (packed ? cnt >= pc : cnt != 0)) { writeGxFifoOne(*p++); continue; }
        uint32_t size = fifo.count, pipe = pipeSize;
        uint32_t limit = (gxFast == 2 && gxPending) ? (pipe + 196u) : (pipe + 256u < 512u ? pipe + 256u : 512u);
        if (limit > fifo.cap) limit = fifo.cap;
        uint32_t at = (fifo.head + size) & (fifo.cap - 1);
        uint32_t room = limit > size ? limit - size : 0, wrap = fifo.cap - at;
        if (room > wrap) room = wrap;
        if (room < 4) { writeGxFifoOne(*p++); continue; }
        Entry *e = fifo.buf + at;
        Entry *const elim = e + room - 3; // (a word is taken while e < elim: room for its 4 pushes)
        uint32_t toPipe = size == pipe ? 4 - pipe : 0; // pushes still going into the pipe
        uint32_t rem = packed ? pc - cnt : 0;
        uint32_t q = runTab[cmd] >> 6; // the queue the current command's entries count in (1 matrix, 2 test)
        uint32_t mq = 0, tq = 0;
        Entry *const e0 = e;
#if defined(__arm__) && !defined(__thumb__) && !defined(GEOM_SKIP_C)
        // Drain any split-command remainder first so WRITERUN_ASM runs on the rest of the DMA/STM burst.
        if (cnt != 0) {
            while (rem && p != end && e < elim) {
                e->command = (uint8_t)cmd;
                e->param = *p++;
                e++;
                if (__builtin_expect(q, 0)) { if (q == 1) mq++; else tq++; }
                rem--;
            }
            if (rem == 0) packed >>= 8;
        }
        if (cnt == 0 || rem == 0) {
            for (;;) {
                if (p != end && e < elim) {
                    uint32_t c, ti, w0, w1;
                    __asm__ volatile(WRITERUN_ASM
                        : [pk] "+r"(packed), [p] "+r"(p), [e] "+r"(e),
                          [c] "=&r"(c), [ti] "=&r"(ti), [w0] "=&r"(w0), [w1] "=&r"(w1)
                        : [we] "r"(end), [el] "r"(elim), [tab] "r"(runTab)
                        : "cc", "memory");
                }
                while (packed) {
                    uint32_t c2 = packed & 0xFF, ti2 = runTab[c2];
                    if (ti2 & 63) { cmd = c2; rem = ti2 & 63; q = ti2 >> 6; break; }
                    e->command = (uint8_t)c2;
                    e->param = 0;
                    e++;
                    mq += ti2 >> 6;
                    packed >>= 8;
                }
                if (!packed || p == end || e >= elim) break;
                // Handle single special (MTX_POP / TEST) or boundary-straddling command, then re-enter WRITERUN_ASM
                while (rem && p != end && e < elim) {
                    e->command = (uint8_t)cmd;
                    e->param = *p++;
                    e++;
                    if (__builtin_expect(q, 0)) { if (q == 1) mq++; else tq++; }
                    rem--;
                }
                if (rem != 0) break;
                packed >>= 8;
            }
        }
#else
        do {
            uint32_t w = *p++;
            if (packed) {
                e->command = (uint8_t)cmd;
                e->param = w;
                e++;
                if (__builtin_expect(q, 0)) { if (q == 1) mq++; else tq++; }
                if (--rem) continue;
                packed >>= 8;
            }
            else packed = w;
            // the zero-parameter commands at the packed word's bottom, then the next one's count and queue
            while (packed) {
                uint32_t c = packed & 0xFF, ti = runTab[c];
                if (ti & 63) {
                    cmd = c;
                    rem = ti & 63;
                    q = ti >> 6;
                    break;
                }
                e->command = (uint8_t)c;
                e->param = 0;
                e++;
                mq += ti >> 6; // (MTX_PUSH)
                packed >>= 8;
            }
        } while (p != end && e < elim);
#endif
        uint32_t pushed = e - e0;
        size += pushed;
        fifo.count = size;
        gxFifo = packed;
        gxFifoCount = packed ? (uint8_t)(paramCounts[cmd] - rem) : 0;
        uint32_t stat = gxStat;
        uint32_t intoPipe = pushed < toPipe ? pushed : toPipe;
        if (intoPipe) { pipe += intoPipe; pipeSize = pipe; stat |= BIT(27); }
        if (pushed > intoPipe) {
            uint32_t queued = size - pipe;
            stat = (stat & ~(0x01FF0000 | BIT(26))) | (queued << 16);
            if (queued >= 128) stat &= ~BIT(25);
        }
        if (mq) { matrixQueue += mq; stat |= BIT(14); }
        if (tq) { testQueue += tq; stat |= BIT(0); }
        gxStat = stat;
        if (p != end && e >= elim && !(__builtin_expect(gxPending && fifo.count >= pipeSize + 192u, 0))) writeGxFifoOne(*p++); // (room for fewer than 4 pushes: one word by NooDS's code)
    }
    if (__builtin_expect(gxPending, 0) && gxNeedDrain()) gxDrain();
}

// ---- geom-eager: the direct loop (DEVNOTES "geom-eager") ----
// The fast timing's eager path executes a command when its last word comes, where the ring path puts its entries in
// the ring for runCommands to take at the next drain. What the machine sees is the ring path's, by construction:
// - the FIFO count, the pipe, GXSTAT and the packed state are kept as the ring path keeps them: a command's entries
//   are counted in fifo.count (the ones executed: gxDone, at the ring's front, passed over by runCommands at the
//   drain), so each drain comes at the same word with the same counts (batchEnd: the DMA requests, the IRQ, the
//   unhalt, the next state) and runs the commands the ring path's would not have run yet (none);
// - the words are taken in writeGxFifoRun's passes (directRun mirrors its loop: one word with the engine idle or the
//   ring's end near, else a chunk while the count stays under its limit, then one more word), so its drain tests fall
//   where they fall there, with WRITERUN_ASM's two differences from the C loop on ARM (DIRECT_ARMRUN): a command word
//   of four one-word vertex commands is taken with its 4 words after one room test, and a pass ends after an MTX_PUSH
//   that ends its packed word (its C tail breaks there: the next pass's limit is recomputed, the drain test made);
// - each command runs in order with the parameters runCommands would give it (from the delivery, or from the ring
//   where an earlier pass left a partial command: those entries are stored as the ring path stores them);
// - nothing sees the engine between a command's execution here and that drain: every reader, the swap, the state
//   save and the switch to skip mode drain first (gxDone > 0 implies gxPending).
// Direct mode holds while the ring's entries not executed are the packed command's own and the matrix and test queues
// count only those (directOk: NooDS's quirk, a port write inside a packed command's parameters, leaves the queues off
// for good, and GXSTAT's busy bits would then depend on when each entry runs). A command that halts the engine
// (SWAP_BUFFERS) or opens a skim ends it: the rest of that pass goes into the ring as the ring path puts it, and
// writeGxFifoRun's ring loop goes on from the next pass (a skim takes those entries at the drain).
// The passes: directFast a chunk (the common commands in line), directWord one word (a command word; a parameter
// word through directFast), directPass the rest (a command of several parameters not whole in its pass, SHININESS
// and the box and position tests, a partial command of another kind, and a pass's rest once direct mode has ended);
// directBook the pipe and GXSTAT's count after each pass, from its start.
#if defined(__arm__) && !defined(__thumb__) && !defined(GEOM_SKIP_C)
#define DIRECT_ARMRUN 1 // (writeGxFifoRun's ARM loop, WRITERUN_ASM and its C tail)
#else
#define DIRECT_ARMRUN 0
#endif

// directPass's commands of one entry but the common ones: MTX_PUSH's, MTX_POP's and VEC_TEST's entry counted in
// their queue as the ring's push counts it, then executed as runCommands executes it. True: the engine halted
// (SWAP_BUFFERS)
bool Gpu3D::directSlow(uint32_t command, uint32_t param) {
    uint32_t q = runTab[command] >> 6;
    if (q == 1) { matrixQueue++; gxStat |= BIT(14); }
    else if (q) { testQueue++; gxStat |= BIT(0); }
    execCommand(command, param, nullptr);
    return state == GX_HALTED;
}

// One pass of writeGxFifoRun's loop, or its rest from a word directFast hands over (mid: after the command that ended
// direct mode, before the zero-parameter commands left in its word): one word (elim == the FIFO count) or a chunk
// (the words while the count is under elim, the first one always). Live: each command executed as its last word
// comes; else (and from the command that halted the engine or opened a skim on) the entries put in the ring as
// writeGxFifoRun puts them. The FIFO count, the queues and the packed state after it as after writeGxFifoRun's pass
// (the pipe and GXSTAT's count: directBook, for the whole pass)
const uint32_t *Gpu3D::directPass(const uint32_t *p, const uint32_t *const end, uint32_t elim, bool &live, bool mid) {
    Entry *const buf = fifo.buf;
    const uint32_t msk = fifo.cap - 1, head = fifo.head, V0 = fifo.count;
    const bool single = elim == V0;
    uint32_t V = V0, packed = gxFifo, cnt = gxFifoCount, ncmd = 0, done = gxDone, c = 0, w = 0;
    bool idle = state == GX_IDLE;
    // (the ring path starts an idle engine at the push that makes its front command whole: this one's; GX_SCHEDULE's
    // in the fast timing, the only one with direct mode)
#define DIRECT_START() do { if (__builtin_expect(idle, 0)) { idle = false; GX_LOG(GFX_SCHED, 2); gxPending = true; \
        state = GX_RUNNING; } ncmd++; } while (0)
#define DIRECT_PUSH(c_, w_) do { Entry &e_ = buf[(head + V) & msk]; e_.command = (uint8_t)(c_); e_.param = (w_); \
        V++; uint32_t q_ = runTab[c_] >> 6; \
        if (__builtin_expect(q_, 0)) { if (q_ == 1) { matrixQueue++; gxStat |= BIT(14); } else { testQueue++; gxStat |= BIT(0); } } \
    } while (0)
    if (!live) {
        if (mid) goto restZeros;
        goto rest;
    }
    do {
        if (packed == 0) {
            w = *p++;
#if DIRECT_ARMRUN
            // four one-word commands but VTX_16 (WRITERUN_ASM's first test) with their 4 words here: taken whole
            if (!single && (w & 0xF8F8F8F8u) == 0x20202020u && end - p >= 4 && elim < V + 4) {
                uint32_t t = w ^ 0x23232323u;
                if (!((t - 0x01010101u) & ~t & 0x80808080u)) elim = V + 4;
            }
#endif
            packed = w;
        }
        else {
            c = packed & 0xFF;
            uint32_t pc = paramCounts[c];
            if (pc == 1) {
                w = *p++;
                V++;
                packed >>= 8;
                DIRECT_START();
                GEOM_PROBE_EV(c, w, 0);
                switch (c) { // (execCommand's; MTX_POP, VEC_TEST, SWAP_BUFFERS and the rare ones by directSlow)
                    case 0x20: savedVertex.color = rgb5ToRgb6(w); break; // COLOR
                    case 0x21: normalCmd(w); break; // NORMAL
                    case 0x22: texCoordCmd(w); break; // TEXCOORD
                    case 0x24: // VTX_10
                        savedVertex.x = (int16_t)((w & 0x000003FF) << 6);
                        savedVertex.y = (int16_t)((w & 0x000FFC00) >> 4);
                        savedVertex.z = (int16_t)((w & 0x3FF00000) >> 14);
                        goto vertex;
                    case 0x25: savedVertex.x = (int16_t)w; savedVertex.y = (int16_t)(w >> 16); goto vertex; // VTX_XY
                    case 0x26: savedVertex.x = (int16_t)w; savedVertex.z = (int16_t)(w >> 16); goto vertex; // VTX_XZ
                    case 0x27: savedVertex.y = (int16_t)w; savedVertex.z = (int16_t)(w >> 16); goto vertex; // VTX_YZ
                    case 0x28: vtxDiffCmd(w); if (__builtin_expect(skimPlane, 0)) goto stop; break; // VTX_DIFF
                    case 0x29: polygonAttr = w; break; // POLYGON_ATTR
                    case 0x2B: savedPolygon.paletteAddr = w & 0x00001FFF; break; // PLTT_BASE
                    case 0x10: mtxModeCmd(w); break; // MTX_MODE
                    case 0x13: mtxStoreCmd(w); break; // MTX_STORE
                    case 0x14: mtxRestoreCmd(w); break; // MTX_RESTORE
                    case 0x40: beginVtxsCmd(w); break; // BEGIN_VTXS
                    default: if (directSlow(c, w)) goto stop; break;
                }
                goto zeros;
            vertex:
                addVertex();
                if (__builtin_expect(skimPlane, 0)) goto stop; // (a dropped polygon opened a skim)
            }
            else { // VTX_16, the matrices, SHININESS, BOX_TEST, POS_TEST
                const uint32_t *q;
                uint32_t params[32];
                if (cnt == 0 && (uint32_t)(end - p) >= pc && V + pc <= elim) {
                    // all its words here and all taken in this pass (each one's room test passes): from the delivery
                    q = p;
                    p += pc;
                    V += pc;
                    if (__builtin_expect(runTab[c] & 0x80, 0)) { testQueue += pc; gxStat |= BIT(0); }
                }
                else {
                    // into the ring as the ring path puts it; executed from there at its last word
                    w = *p++;
                    DIRECT_PUSH(c, w);
                    if (++cnt < pc) continue;
                    cnt = 0;
                    for (uint32_t i = 0; i < pc; i++) params[i] = buf[(head + V - pc + i) & msk].param;
                    q = params;
                }
                packed >>= 8;
                DIRECT_START();
                if (c == 0x23) { // VTX_16
                    GEOM_PROBE_EV(c, q[0], q[1]);
                    savedVertex.x = (int16_t)q[0];
                    savedVertex.y = (int16_t)(q[0] >> 16);
                    savedVertex.z = (int16_t)q[1];
                    addVertex();
                    if (__builtin_expect(skimPlane, 0)) goto stop;
                }
                else { // (none of these halts the engine or makes a vertex)
                    GEOM_PROBE_EV(c, q[0], q[1]);
                    execCommandSlow(c, q[0], q);
                }
            }
        }
    zeros:
        // the parameterless commands at the packed word's bottom (each an entry with parameter 0: writeGxFifoSlow)
        if (__builtin_expect(packed && !paramCounts[packed & 0xFF], 0)) {
            bool push = false;
            do {
                c = packed & 0xFF;
                packed >>= 8;
                V++;
                DIRECT_START();
                push |= c == 0x11;
                directSlow(c, 0); // (none of these halts the engine or makes a vertex)
            } while (packed && !paramCounts[packed & 0xFF]);
            if (DIRECT_ARMRUN && push && !packed) break; // (WRITERUN_ASM's pass ends at an MTX_PUSH that ends its word)
        }
    } while (p != end && V < elim);
    goto out;
stop:
    // the engine halted or a skim opened: the executed entries end here, the rest of the pass is the ring path's
    live = false;
    done = V;
    goto restZeros;
rest:
    do {
        w = *p++;
        if (packed == 0) {
#if DIRECT_ARMRUN
            if (!single && (w & 0xF8F8F8F8u) == 0x20202020u && end - p >= 4 && elim < V + 4) {
                uint32_t t = w ^ 0x23232323u;
                if (!((t - 0x01010101u) & ~t & 0x80808080u)) elim = V + 4;
            }
#endif
            packed = w;
        }
        else {
            c = packed & 0xFF;
            DIRECT_PUSH(c, w);
            if (++cnt == paramCounts[c]) { cnt = 0; packed >>= 8; }
        }
    restZeros:
        if (__builtin_expect(packed && !paramCounts[packed & 0xFF], 0)) {
            bool push = false;
            do {
                c = packed & 0xFF;
                packed >>= 8;
                push |= c == 0x11;
                DIRECT_PUSH(c, 0);
            } while (packed && !paramCounts[packed & 0xFF]);
            if (DIRECT_ARMRUN && push && !packed) break; // (as above)
        }
    } while (p != end && V < elim);
out:
#undef DIRECT_START
#undef DIRECT_PUSH
    fifo.count = V;
    gxFifo = packed;
    gxFifoCount = (uint8_t)cnt;
    gxDone = (uint16_t)(live ? V - cnt : done);
    stretchCmds += ncmd; // (the lazy policy's count, as runCommands' at the drain; stretchRuns is counted there)
    return p;
}

// directPass's hot part: a chunk (elim above the FIFO count) with the engine running and direct mode live: the
// commands executed as directPass executes them, the common ones in line, from the pass's first word or, when a
// VTX_16 or a matrix command was left partly in the ring, from its completion. A command of several parameters not
// whole in this pass, the rest of a partial one of another kind, and the end of direct mode (a halt, a skim) go on in
// directPass from that word. The FIFO count, the packed state and the executed count written back (the entries
// are counted, not stored: none of these is read before the drain passes them). The words are taken as directPass
// takes them (each one while the count is under elim, the zero-parameter commands at a packed word's bottom with the
// word before them); left = elim - the count (at least -3: a word pushes at most 4 entries). The lazy policy's
// command count (stretchCmds) is the entries pushed, less the extra entries of the commands of several parameters
// (counted off where they run)
GEOM_REPLACED const uint32_t *Gpu3D::directFast(const uint32_t *p, const uint32_t *const end, uint32_t elim, bool &live) {
    GEOM_OPAQUE(p); uint32_t packed = gxFifo, c, w, cnt = 0;
    int32_t left = (int32_t)(elim - fifo.count);
    if (__builtin_expect(gxFifoCount, 0)) {
        // the rest of a command an earlier pass left in the ring (its cnt entries at the ring's end)
        uint32_t pc, need, i, V0 = fifo.count;
        uint32_t params[16];
        cnt = gxFifoCount;
        c = packed & 0xFF;
        pc = paramCounts[c];
        need = pc - cnt;
        if (c != 0x23 && c - 0x16u > 6) return directPass(p, end, elim, live, false);
        if ((uint32_t)(end - p) < need || (int32_t)need > left) goto partial; // (the pass's first word is taken)
        cnt = 0;
        for (i = 0; i < pc - need; i++) params[i] = fifo.buf[(fifo.head + V0 - (pc - need) + i) & (fifo.cap - 1)].param;
        for (; i < pc; i++) params[i] = *p++;
        left -= need;
        stretchCmds -= need - 1;
        packed >>= 8;
        gxFifoCount = 0;
        GEOM_PROBE_EV(c, params[0], params[1]);
        if (c == 0x23) {
            savedVertex.x = (int16_t)params[0];
            savedVertex.y = (int16_t)(params[0] >> 16);
            savedVertex.z = (int16_t)params[1];
            addVertex();
            if (__builtin_expect(skimPlane, 0)) goto stop;
        }
        else execCommandSlow(c, 0, params);
    }
    // (a parameter word: the command's first, taken while the count is under elim)
#define DIRECT_TAKE() do { if (__builtin_expect(p == end || left <= 0, 0)) goto out; w = *p++; packed >>= 8; left--; } while (0)
    for (;;) {
        if (packed == 0) { // a command word
            if (p == end || left <= 0) break;
            w = *p++;
            packed = w;
#if DIRECT_ARMRUN
            // four one-word commands but VTX_16 (WRITERUN_ASM's first test) with their 4 words here: taken whole
            if (__builtin_expect(left < 4, 0) && (w & 0xF8F8F8F8u) == 0x20202020u && end - p >= 4) {
                uint32_t t = w ^ 0x23232323u;
                if (!((t - 0x01010101u) & ~t & 0x80808080u)) { elim += 4 - left; left = 4; }
            }
#endif
            continue;
        }
        c = packed & 0xFF;
        switch (c) { // (execCommand's)
            case 0x20: DIRECT_TAKE(); GEOM_PROBE_EV(c, w, 0); savedVertex.color = rgb5ToRgb6(w); continue; // COLOR
            case 0x21: DIRECT_TAKE(); GEOM_PROBE_EV(c, w, 0); normalCmd(w); continue; // NORMAL
            case 0x22: // TEXCOORD (texCoordCmd's; the texture matrix's case by it)
                DIRECT_TAKE();
                GEOM_PROBE_EV(c, w, 0);
                if (__builtin_expect(textureCoordMode == 1, 0)) texCoordCmd(w);
                else {
                    s = (int16_t)w;
                    t = (int16_t)(w >> 16);
                    savedVertex.s = s;
                    savedVertex.t = t;
                }
                continue;
            case 0x23: // VTX_16: its second word here and taken in this pass, else its first stored
                if (__builtin_expect(left < 2 || end - p < 2, 0)) {
                    if (p == end || left <= 0) goto out;
                    goto partial;
                }
                packed >>= 8;
                left -= 2;
                stretchCmds--;
                w = p[0];
                GEOM_PROBE_EV(c, w, p[1]);
                savedVertex.x = (int16_t)w;
                savedVertex.y = (int16_t)(w >> 16);
                savedVertex.z = (int16_t)p[1];
                p += 2;
                goto vertex;
            case 0x24: // VTX_10
                DIRECT_TAKE();
                GEOM_PROBE_EV(c, w, 0);
                savedVertex.x = (int16_t)((w & 0x000003FF) << 6);
                savedVertex.y = (int16_t)((w & 0x000FFC00) >> 4);
                savedVertex.z = (int16_t)((w & 0x3FF00000) >> 14);
                goto vertex;
            case 0x25: DIRECT_TAKE(); GEOM_PROBE_EV(c, w, 0); savedVertex.x = (int16_t)w; savedVertex.y = (int16_t)(w >> 16); goto vertex;
            case 0x26: DIRECT_TAKE(); GEOM_PROBE_EV(c, w, 0); savedVertex.x = (int16_t)w; savedVertex.z = (int16_t)(w >> 16); goto vertex;
            case 0x27: DIRECT_TAKE(); GEOM_PROBE_EV(c, w, 0); savedVertex.y = (int16_t)w; savedVertex.z = (int16_t)(w >> 16); goto vertex;
            case 0x28: // VTX_DIFF
                DIRECT_TAKE();
                GEOM_PROBE_EV(c, w, 0);
                vtxDiffCmd(w);
                if (__builtin_expect(skimPlane, 0)) goto stop;
                continue;
            case 0x29: DIRECT_TAKE(); GEOM_PROBE_EV(c, w, 0); polygonAttr = w; continue; // POLYGON_ATTR
            case 0x2B: DIRECT_TAKE(); GEOM_PROBE_EV(c, w, 0); savedPolygon.paletteAddr = w & 0x00001FFF; continue; // PLTT_BASE
            case 0x10: DIRECT_TAKE(); GEOM_PROBE_EV(c, w, 0); mtxModeCmd(w); continue; // MTX_MODE
            case 0x13: DIRECT_TAKE(); GEOM_PROBE_EV(c, w, 0); mtxStoreCmd(w); continue; // MTX_STORE
            case 0x14: DIRECT_TAKE(); GEOM_PROBE_EV(c, w, 0); mtxRestoreCmd(w); continue; // MTX_RESTORE
            case 0x40: DIRECT_TAKE(); GEOM_PROBE_EV(c, w, 0); beginVtxsCmd(w); continue; // BEGIN_VTXS
            case 0x41: packed >>= 8; left--; continue; // END_VTXS: an entry, nothing done
            case 0x16: case 0x17: case 0x18: case 0x19: case 0x1A: case 0x1B: case 0x1C: { // the matrix commands: all
                uint32_t pc = paramCounts[c];                                          // their words here and taken
                if (__builtin_expect((int32_t)pc > left || (uint32_t)(end - p) < pc, 0)) {
                    if (p == end || left <= 0) goto out;
                    goto partial;
                }
                const uint32_t *q = p;
                p += pc;
                packed >>= 8;
                left -= pc;
                stretchCmds -= pc - 1;
                GEOM_PROBE_EV(c, q[0], q[1]);
                execCommandSlow(c, 0, q);
                continue;
            }
            case 0x34: case 0x70: case 0x71: // SHININESS, BOX_TEST, POS_TEST: directPass's, from their first word
                if (p == end || left <= 0) goto out;
                goto pass;
            case 0x12: case 0x2A: case 0x30: case 0x31: case 0x32: case 0x33: case 0x50: case 0x60: case 0x72:
                // the other commands of one parameter (MTX_POP, TEXIMAGE_PARAM, the lights, SWAP_BUFFERS, VIEWPORT,
                // VEC_TEST): directSlow's, which says when the engine halts
                DIRECT_TAKE();
                if (directSlow(c, w)) goto stop;
                continue;
            default: { // no parameter (MTX_PUSH, MTX_IDENTITY, the unknown ones), and the rest of the run of them
                bool push = false;
                do {
                    c = packed & 0xFF;
                    packed >>= 8;
                    left--;
                    push |= c == 0x11;
                    if (c != 0x41) directSlow(c, 0); // (none of these halts the engine or makes a vertex)
                } while (packed && !paramCounts[packed & 0xFF]);
                if (DIRECT_ARMRUN && push && !packed) goto out; // (WRITERUN_ASM's pass ends at an MTX_PUSH that ends its word)
                continue;
            }
        }
    vertex:
        addVertex();
        if (__builtin_expect(skimPlane, 0)) goto stop; // (a dropped polygon opened a skim)
    }
#undef DIRECT_TAKE
    uint32_t V;
    goto out;
partial: { // VTX_16 or a matrix command (c, cnt of its entries in the ring) not whole in this pass: its words here
           // (each taken while the count is under elim; at least one) into the ring as the ring path puts them (no
           // queue counts them), executed at its last word; they are not commands run
    Entry *const buf = fifo.buf;
    const uint32_t msk = fifo.cap - 1, at = fifo.head + (elim - left);
    uint32_t n = 0;
    do {
        Entry &e = buf[(at + n) & msk];
        e.command = (uint8_t)c;
        e.param = *p++;
        n++;
    } while (p != end && (int32_t)n < left);
    left -= n;
    cnt += n;
    V = elim - left;
    stretchCmds += V - fifo.count - n;
    fifo.count = V;
    gxFifo = packed;
    gxFifoCount = (uint8_t)cnt;
    gxDone = (uint16_t)(V - cnt);
    return p;
}
out:
    V = elim - left;
    stretchCmds += V - fifo.count;
    fifo.count = V;
    gxFifo = packed;
    gxDone = (uint16_t)V;
    return p;
pass: // (the command at packed's bottom, from its first word: directPass's)
    V = elim - left;
    stretchCmds += V - fifo.count;
    fifo.count = V;
    gxFifo = packed;
    gxDone = (uint16_t)V;
    return directPass(p, end, elim, live, false);
stop: // (the engine halted or a skim opened: the rest of the pass, the zero-parameter commands left in this word first,
      // goes into the ring)
    V = elim - left;
    stretchCmds += V - fifo.count;
    fifo.count = V;
    gxFifo = packed;
    gxDone = (uint16_t)V;
    live = false;
    return directPass(p, end, elim, live, true);
}

// One word (writeGxFifoOne's pass): a command word whose first command takes parameters only sets the packed state; a
// parameter word goes to directFast as a chunk of one entry (its first word taken, the zero-parameter commands after
// it with it, no further word) when the engine runs, or when it is idle and the word makes its front command whole
// (this one: the FIFO holds no other entry): the ring path starts the engine at that push (GX_SCHEDULE's, the fast
// timing's), before the command runs. The rest, and every word once direct mode has ended in this run (the word after
// a chunk that stopped at a halt or a skim): directPass
inline const uint32_t *Gpu3D::directWord(const uint32_t *p, const uint32_t *const end, bool &live) {
    uint32_t packed = gxFifo, V = fifo.count;
    if (live) {
        if (!packed) {
            uint32_t w = *p;
            if (paramCounts[w & 0xFF]) { gxFifo = w; return p + 1; }
        }
        else if (state != GX_IDLE) return directFast(p, end, V + 1, live);
        else {
            uint32_t c = packed & 0xFF, cnt = gxFifoCount;
            if (paramCounts[c] == cnt + 1u) {
                if (V == cnt) {
                    GX_LOG(GFX_SCHED, 2);
                    gxPending = true;
                    state = GX_RUNNING;
                    return directFast(p, end, V + 1, live);
                }
            }
            // (a word of VTX_16 or a matrix command that does not end it: stored by directFast, the engine left idle)
            else if (c == 0x23 || c - 0x16u <= 6) return directFast(p, end, V + 1, live);
        }
    }
    return directPass(p, end, V, live, false);
}

// The commands the CPU's port left whole in the ring (writeGxFifo keeps the ring path's push for single words: a pass
// a word costs more than the push and the drain's run) executed before a delivery's direct passes, in order and as
// runCommands would run them at the next drain, which passes over them (gxDone). Only while the ring holds what the
// pushes made (each command's entries in a row; NooDS's quirk, a port write inside a packed command's parameters,
// breaks that) and the queues count exactly the entries waiting (then GXSTAT's busy bits are the queues' counts, in any
// order of pushes and runs). Stops at a halt or a skim (the rest is the drain's, as after directFast's stop). True:
// direct mode holds after it (directOk)
#ifdef GEOM_STANDALONE
uint32_t gx_direct_catches; // (the tests' count of catch-ups that ran commands: tests/suites/gx_direct)
#define DIRECT_CATCH_COUNT() gx_direct_catches++
#else
#define DIRECT_CATCH_COUNT() do {} while (0)
#endif
bool Gpu3D::directCatch() {
    if (((geomFlags & GF_SKIP) | skimPlane) || state != GX_RUNNING || !gxPending) return false;
    Entry *const buf = fifo.buf;
    const uint32_t msk = fifo.cap - 1, head = fifo.head, V = fifo.count, cnt = gxFifoCount;
    uint32_t i = gxDone, j, tq = 0, mq = 0;
    if (V - i <= cnt) return false; // (nothing whole waits: directOk said no for another reason)
    const uint32_t wait = V - cnt;
    for (j = i; j < V;) { // (the entries waiting as the pushes made them, the partial command's last)
        uint32_t c = buf[(head + j) & msk].command, n = paramCounts[c];
        if (j == wait) n = cnt;
        else if (n == 0) n = 1;
        if (V - j < n || (j < wait && wait - j < n)) return false;
        for (uint32_t k = 1; k < n; k++) if (buf[(head + j + k) & msk].command != c) return false;
        uint32_t q = runTab[c] >> 6;
        if (q == 1) mq += n;
        else if (q) tq += n;
        j += n;
    }
    if (tq != testQueue || mq != matrixQueue || (cnt && buf[(head + wait) & msk].command != (gxFifo & 0xFF))) return false;
    DIRECT_CATCH_COUNT();
    do { // (runCommands' loop: the same calls, its pairs one by one)
        uint32_t c = buf[(head + i) & msk].command, pc = paramCounts[c];
        if (pc <= 1) {
            uint32_t w = buf[(head + i) & msk].param;
            i++;
            execCommand(c, w, nullptr);
        }
        else if (c == 0x23) {
            uint32_t p0 = buf[(head + i) & msk].param, p1 = buf[(head + i + 1) & msk].param;
            i += 2;
            GEOM_PROBE_EV(c, p0, p1);
            savedVertex.x = (int16_t)p0;
            savedVertex.y = (int16_t)(p0 >> 16);
            savedVertex.z = (int16_t)p1;
            addVertex();
        }
        else {
            uint32_t params[32];
            for (j = 0; j < pc; j++) params[j] = buf[(head + i + j) & msk].param;
            i += pc;
            GEOM_PROBE_EV(c, params[0], params[1]);
            execCommandSlow(c, params[0], params);
        }
        stretchCmds++;
        gxDone = (uint16_t)i;
        if (__builtin_expect(state == GX_HALTED || skimPlane, 0)) return false;
    } while (i != wait);
    return directOk();
}

// a pass's pushes' effects as writeGxFifoRun's pass leaves them (V0, pipe0: the FIFO count and the pipe at its
// start): into the pipe while it is all the FIFO holds and not full (GXSTAT bit 27), the rest into the FIFO (the count
// field, bit 26 clear, bit 25 clear at 128 or more)
inline void Gpu3D::directBook(uint32_t V0, uint32_t pipe0) {
    uint32_t V = fifo.count, pushed = V - V0, toPipe = V0 == pipe0 ? 4 - pipe0 : 0, intoPipe = pushed < toPipe ? pushed : toPipe;
    uint32_t stat = gxStat;
    if (intoPipe) { pipeSize = pipe0 + intoPipe; stat |= BIT(27); }
    if (pushed > intoPipe) {
        uint32_t queued = V - pipeSize;
        stat = (stat & ~(0x01FF0000 | BIT(26))) | (queued << 16);
        if (queued >= 128) stat &= ~BIT(25);
    }
    gxStat = stat;
}

// writeGxFifoRun's loop from a top where its drain test is made, in direct mode while directOk() holds: returns at
// the delivery's end, or at a top where the ring path goes on (p itself: direct mode does not hold here; else its
// drain test made unless a pass ended direct mode: writeGxFifoRun's loop makes it again)
const uint32_t *Gpu3D::directRun(const uint32_t *p, const uint32_t *const end) {
    if (!directOk() && !directCatch()) return p; // (the ring path's word)
    bool live = true;
    for (;;) {
        uint32_t V = fifo.count, pipe = pipeSize, elim = V;
        if (state != GX_IDLE) { // (else one word: writeGxFifoOne's)
            uint32_t limit = gxPending ? pipe + 196u : (pipe + 256u < 512u ? pipe + 256u : 512u);
            if (limit > fifo.cap) limit = fifo.cap;
            uint32_t at = (fifo.head + V) & (fifo.cap - 1);
            uint32_t room = limit > V ? limit - V : 0, wrap = fifo.cap - at;
            if (room > wrap) room = wrap;
            if (room >= 4) elim = V + room - 3; // (else one word)
        }
        if (elim != V) {
            p = directFast(p, end, elim, live);
            directBook(V, pipe);
            // (a chunk that filled its room: one more word, writeGxFifoOne's, unless the drain is due)
            if (p != end && fifo.count >= elim && !(gxPending && fifo.count >= pipeSize + 192u)) {
                V = fifo.count;
                pipe = pipeSize;
                p = directWord(p, end, live);
                directBook(V, pipe);
            }
        }
        else {
            p = directWord(p, end, live);
            directBook(V, pipe);
        }
        if (p == end || !live) return p;
        if (gxPending && fifo.count >= pipeSize + 192u) gxDrain();
        if (!directOk()) return p;
    }
}

GX_WRITE(writeMtxMode, 0x10)
GX_WRITE(writeMtxPush, 0x11)
GX_WRITE(writeMtxPop, 0x12)
GX_WRITE(writeMtxStore, 0x13)
GX_WRITE(writeMtxRestore, 0x14)
GX_WRITE(writeMtxIdentity, 0x15)
GX_WRITE(writeMtxLoad44, 0x16)
GX_WRITE(writeMtxLoad43, 0x17)
GX_WRITE(writeMtxMult44, 0x18)
GX_WRITE(writeMtxMult43, 0x19)
GX_WRITE(writeMtxMult33, 0x1A)
GX_WRITE(writeMtxScale, 0x1B)
GX_WRITE(writeMtxTrans, 0x1C)
GX_WRITE(writeColor, 0x20)
GX_WRITE(writeNormal, 0x21)
GX_WRITE(writeTexCoord, 0x22)
GX_WRITE(writeVtx16, 0x23)
GX_WRITE(writeVtx10, 0x24)
GX_WRITE(writeVtxXY, 0x25)
GX_WRITE(writeVtxXZ, 0x26)
GX_WRITE(writeVtxYZ, 0x27)
GX_WRITE(writeVtxDiff, 0x28)
GX_WRITE(writePolygonAttr, 0x29)
GX_WRITE(writeTexImageParam, 0x2A)
GX_WRITE(writePlttBase, 0x2B)
GX_WRITE(writeDifAmb, 0x30)
GX_WRITE(writeSpeEmi, 0x31)
GX_WRITE(writeLightVector, 0x32)
GX_WRITE(writeLightColor, 0x33)
GX_WRITE(writeShininess, 0x34)
GX_WRITE(writeBeginVtxs, 0x40)
GX_WRITE(writeEndVtxs, 0x41)
GX_WRITE(writeSwapBuffers, 0x50)
GX_WRITE(writeViewport, 0x60)
GX_WRITE(writeBoxTest, 0x70)
GX_WRITE(writePosTest, 0x71)
GX_WRITE(writeVecTest, 0x72)

void Gpu3D::gxIrqLevel() {
    LZP(lzp.irqLevel++);
    bool q = gxqOpen; // (geom-lazy: the stage's words first, and the stage open again after: nothing here closes it)
    if (__builtin_expect(q, 0)) gxqClose();
    if (__builtin_expect(gxPending, 0)) gxDrain();
    switch ((gxStat & 0xC0000000) >> 30) {
        case 1: if (gxStat & BIT(25)) GX_IRQ(); break;
        case 2: if (gxStat & BIT(26)) GX_IRQ(); break;
    }
    if (__builtin_expect(q, 0)) gxqMaybeOpen();
}

void Gpu3D::GX_BODY(writeGxStat)(uint32_t mask, uint32_t value) {
    if (__builtin_expect(gxqOpen, 0)) gxqClose(); // (geom-lazy: the stage's words first)
    if (__builtin_expect(dlOpenWords, 0)) dlCloseOpen();
    if (__builtin_expect(gxPending, 0)) gxDrain();
    // Clear the error bit and reset the projection stack pointer
    if (value & BIT(15)) {
        // geom3: while skipping, where it came is recorded: a replay clears bit 13 there too (the projection stack's
        // PUSH/POP read it); a recording with no room for it is built from here on
        if (__builtin_expect(geomFlags & GF_SKIP, 0)) {
            if (statClrN[recIn] == GEOM_STATCLR) materialiseIn();
            else { statClr[recIn][statClrN[recIn]++] = (uint16_t)execC; skipStats.statClrs++; }
        }
        gxStat &= ~0xA000;
    }

    // Write to the GXSTAT register
    mask &= 0xC0000000;
    gxStat = (gxStat & ~mask) | (value & mask);

    // gx1 phase 2, gxfast: the FIFO interrupt as with an always-empty FIFO (no batch end would send it)
    if (__builtin_expect(gxFast, 0) && mask)
        gxIrqLevel();
}

uint32_t Gpu3D::GX_BODY(readRamCount)() {
    if (__builtin_expect(gxqOpen, 0)) gxqClose(); // (geom-lazy: the stage's words first)
    if (__builtin_expect(dlOpenWords, 0)) dlCloseOpen();
    if (__builtin_expect(gxPending, 0)) gxDrain();
    // geom2: the counts depend on culling and clipping: skip mode builds the lists first
    skipStats.ramReads++;
    if (__builtin_expect(geomFlags & GF_SKIP, 0)) { skipStats.ramReplays++; materialiseIn(); }
    if (__builtin_expect(skimPlane, 0)) skimExit(); // dec05-geom: the vertices of the polygon being formed count
    // Read from the RAM_COUNT register
    uint32_t value = (vertexCountIn << 16) | polygonCountIn;
    // (round 2: the stretch is recorded again from here, the first few reads of a frame: each costs a snapshot)
    if (lazyOn() && !(geomFlags & GF_SKIP) && skipStats.swaps && lazyBuilds < 4) { lazyBuilds++; setSkip(true); }
    return value;
}

uint32_t Gpu3D::GX_BODY(readClipMtxResult)(int index) {
    if (__builtin_expect(gxqOpen, 0)) gxqClose(); // (geom-lazy: the stage's words first)
    if (__builtin_expect(dlOpenWords, 0)) dlCloseOpen();
    if (__builtin_expect(gxPending, 0)) gxDrain();
    // geom3: skip mode's matrices brought up to the last command executed
    if (__builtin_expect(geomFlags & GF_SKIP, 0)) {
        skipStats.skipMtxReads++;
        mtxCatchUp();
        // dec05-geom round 2: a read that computes the clip matrix changes the state (the product kept, the flag):
        // where it came is recorded, and a replay that builds this stretch computes it there too (replay), so the
        // state after it is NooDS's to the byte; a list with no room: the stretch is built from here on
        if (clipDirty) {
            if (clipRdN == GEOM_CLIPRD) materialiseIn();
            else clipRd[clipRdN++] = (uint16_t)execC;
        }
    }
    // Update the clip matrix if necessary
    S0P(S0Probe::mtxRead(this, 0));
    if (clipDirty) {
        S0P(S0Probe::clipRebuild(this, 3));
        geomMatMul(clip.data, coordinate.data, projection.data);
        clipDirty = false; GEOM_CLIP_STALE();
    }

    // Read from one of the CLIPMTX_RESULT registers
    return clip.data[index];
}

uint32_t Gpu3D::GX_BODY(readVecMtxResult)(int index) {
    if (__builtin_expect(gxqOpen, 0)) gxqClose(); // (geom-lazy: the stage's words first)
    if (__builtin_expect(dlOpenWords, 0)) dlCloseOpen();
    if (__builtin_expect(gxPending, 0)) gxDrain();
    if (__builtin_expect(geomFlags & GF_SKIP, 0)) { skipStats.skipMtxReads++; mtxCatchUp(); } // (geom3)
    S0P(S0Probe::mtxRead(this, 1));
    // Read from one of the VECMTX_RESULT registers
    return direction.data[(index / 3) * 4 + index % 3];
}

// (copy loops stay loops: a memcpy call costs more than the 6-word vertex copies it would replace)
__attribute__((optimize("no-tree-loop-distribute-patterns"))) void Gpu3D::clipPolygonSlow(int size) {
    // NooDS's path for a polygon that is not culled and not entirely inside (addPolygon, as it was)
    alignas(Vertex) uint8_t unclippedBuf[4 * sizeof(Vertex)];
    Vertex *unclipped = reinterpret_cast<Vertex*>(unclippedBuf);
    for (int i = 0; i < size; i++) unclipped[i] = verticesIn[savedPolygon.vertices + i]; // (no memcpy call)
    if (polygonType == 3)
        SWAP(unclipped[2], unclipped[3]);
    alignas(Vertex) uint8_t clipBuf[GEOM_CLIP_MAX * sizeof(Vertex)];
    Vertex *clipped = reinterpret_cast<Vertex*>(clipBuf);
    bool clip = clipPolygon(unclipped, clipped, &savedPolygon.size);

    // Discard polygons that are outside of the view area
    if (savedPolygon.size == 0) {
        switch (polygonType) {
        case 0: case 1: // Separate polygons
            // Discard the vertices (dec05-geom: as addPolygon's discard)
            vertexCountIn -= size;
            S0P(S0Probe::drop(this, skimArm));
            if (skimArm) { if (skimArm == 1) skimEnter(); else skimArm--; }
            return;

        case 2: // Triangle strips
            if (vertexCount == 3) { // First triangle in the strip
                // Discard the first vertex, but keep the other 2 for the next triangle
                verticesIn[vertexCountIn - 3] = verticesIn[vertexCountIn - 2];
                verticesIn[vertexCountIn - 2] = verticesIn[vertexCountIn - 1];
                vertexCountIn--;
                vertexCount--;
            }
            else if (vertexCountIn < 6144) {
                // End the previous strip, and start a new one with the last 2 vertices
                verticesIn[vertexCountIn - 0] = verticesIn[vertexCountIn - 1];
                verticesIn[vertexCountIn - 1] = verticesIn[vertexCountIn - 2];
                vertexCountIn++;
#ifdef V35_BYPASS
                live35::note(vertexCountIn, 1);
#endif
                vertexCount = 2;
            }
            return;

        case 3: // Quad strips
            if (vertexCount == 4) { // First quad in the strip
                // Discard the first 2 vertices, but keep the other 2 for the next quad
                verticesIn[vertexCountIn - 4] = verticesIn[vertexCountIn - 2];
                verticesIn[vertexCountIn - 3] = verticesIn[vertexCountIn - 1];
                vertexCountIn -= 2;
                vertexCount -= 2;
            }
            else {
                // End the previous strip, and start a new one with the last 2 vertices
                vertexCount = 2;
            }
            return;
        }
    }

#ifdef V35_BYPASS
    // Outline the clip writeback to keep the hot stretch within 16 pages.
    auto writeBack = [this](bool clip, int size, Vertex *clipped, Vertex *unclipped) __attribute__((noinline)) {
#endif
    // Update the vertices of clipped polygons
    if (clip) {
        switch (polygonType) {
        case 0: case 1: // Separate polygons
            // Remove the unclipped vertices
            vertexCountIn -= size;

            // Add the clipped vertices
            for (int i = 0; i < savedPolygon.size; i++) {
                if (vertexCountIn >= 6144) return;
                verticesIn[vertexCountIn] = clipped[i];
                vertexCountIn++;
            }
            break;

        case 2: // Triangle strips
            // Remove the unclipped vertices
            vertexCountIn -= (vertexCount == 3) ? 3 : 1;
            savedPolygon.vertices = vertexCountIn;

            // Add the clipped vertices
            for (int i = 0; i < savedPolygon.size; i++) {
                if (vertexCountIn >= 6144) return;
                verticesIn[vertexCountIn] = clipped[i];
                vertexCountIn++;
            }

            // End the previous strip, and start a new one with the last 2 vertices
            for (int i = 0; i < 2; i++) {
                if (vertexCountIn >= 6144) return;
                verticesIn[vertexCountIn] = unclipped[1 + i];
                vertexCountIn++;
            }
            vertexCount = 2;
            break;

        case 3: // Quad strips
            // Remove the unclipped vertices
            vertexCountIn -= (vertexCount == 4) ? 4 : 2;
            savedPolygon.vertices = vertexCountIn;

            // Add the clipped vertices
            for (int i = 0; i < savedPolygon.size; i++) {
                if (vertexCountIn >= 6144) return;
                verticesIn[vertexCountIn] = clipped[i];
                vertexCountIn++;
            }

            // End the previous strip, and start a new one with the last 2 vertices
            for (int i = 0; i < 2; i++) {
                if (vertexCountIn >= 6144) return;
                verticesIn[vertexCountIn] = unclipped[3 - i];
                vertexCountIn++;
            }
            vertexCount = 2;
            break;
        }
    }

    // Set the new polygon
    polygonsIn[polygonCountIn] = savedPolygon;
    polygonsIn[polygonCountIn].crossed = (polygonType == 3 && !clip);
    polygonsIn[polygonCountIn].paletteAddr <<= 4 - (savedPolygon.textureFmt == 2);
    wsAdd(); // (dec05-gasm)

    // Move to the next polygon
    polygonCountIn++;
#ifdef V35_BYPASS
    };
    // Even a partial write at the RAM limit extends the same contiguous
    // range. Reject a gap before the write, then record the final extent.
    if (vertexCountIn > live35::high) live35::high = ~0u;
    writeBack(clip, size, clipped, unclipped);
    if (vertexCountIn > live35::high) live35::high = vertexCountIn;
#endif
}

void Gpu3D::updateLightTerms() {
    // The colour products normalCmd adds per light and channel (derived from the colour registers)
    uint8_t sm = 0, dm = 0;
    for (int i = 0; i < 4; i++) {
        int32_t ssum = 0, dsum = 0;
        for (int c = 0; c < 3; c++) {
            int l = (lightColor[i] >> (c * 6)) & 0x3F;
            int32_t sp = (int32_t)((specularColor >> (c * 6)) & 0x3F) * l;
            int32_t df = (int32_t)((diffuseColor >> (c * 6)) & 0x3F) * l;
            lightTerm[i].spec[c] = (int16_t)sp;
            lightTerm[i].diff[c] = (int16_t)df;
            lightTerm[i].amb[c] = (int16_t)(((int32_t)((ambientColor >> (c * 6)) & 0x3F) * l) >> 6);
            ssum |= sp;
            dsum |= df;
        }
        if (ssum) sm |= BIT(i);
        if (dsum) dm |= BIT(i);
    }
    lightSpecMask = sm;
    lightDiffMask = dm; GEOM_LIGHT_STALE();
}


void Gpu3D::writeGxFifoSlow(uint32_t value) {
    if (gxFifo == 0) {
        // Read new packed commands
        gxFifo = value;
    }
    else {
        // Add a command parameter
        addEntry((uint8_t)gxFifo, value);
        gxFifoCount++;

        // Move to the next command once all parameters have been sent
        if (gxFifoCount == paramCounts[gxFifo & 0xFF]) {
            gxFifo >>= 8;
            gxFifoCount = 0;
        }
    }

    // Add entries for commands with no parameters
    while (gxFifo != 0 && paramCounts[gxFifo & 0xFF] == 0) {
        addEntry((uint8_t)gxFifo, 0);
        gxFifo >>= 8;
    }
}

// ---- geom2 step 1: geometry that is never shown (DEVNOTES "Geometry that is never shown"); geom3: what a skipped
// command still does (DEVNOTES "geom3") ----

void Gpu3D::snapTake(Snap &sn) {
#define GEOM_SNAP_TAKE(f) memcpy(&sn.f, &f, sizeof(f));
    GEOM_SNAP_FIELDS(GEOM_SNAP_TAKE)
#undef GEOM_SNAP_TAKE
}

void Gpu3D::snapRestore(const Snap &sn) {
#define GEOM_SNAP_PUT(f) memcpy(&f, &sn.f, sizeof(f));
    GEOM_SNAP_FIELDS(GEOM_SNAP_PUT) GEOM_LIGHT_STALE(); GEOM_DIR_STALE(); GEOM_CLIP_STALE();
#undef GEOM_SNAP_PUT
}

// The commands a replay must run again: the ones execCommand knows (the others do nothing but log)
static inline bool geomKnown(uint32_t c, uint32_t pc) { return pc != 0 || c == 0x11 || c == 0x15 || c == 0x41; }

// One skipped vertex (a vertex in the compaction or a state replay): no transform and no list. What a vertex changes
// beyond the lists is the polygon count of the strip and its parity: addVertex/addPolygon form a polygon at the same
// vertex numbers whether it is culled, clipped or kept (a culled or clipped strip restarts at 2 vertices, which keeps
// the pattern), and a triangle strip's parity flips at each polygon formed. (A list overflow stops NooDS's count:
// GF_CWUNSURE.)
__attribute__((always_inline)) static inline void geomSkipVertex(int &vertexCount, bool &clockwise, int polygonType) {
    int n = ++vertexCount;
    if (polygonType == 2 && n >= 3) clockwise = !clockwise;
}

// geom3: per command its FIFO entries (paramCounts, 1 for a command without parameters) in bits 0-5, and in bits 6-8
// what runCommandsSkip does for it besides the FIFO, the pipe, the cycles: 1 MTX_MODE (the mode the stack commands'
// GXSTAT effects depend on), 2 a matrix command (logged; MTX_PUSH/POP/STORE/RESTORE also GXSTAT's stack level, error
// and busy bits), 3 SWAP_BUFFERS (the engine halts until the swap; logged), 4 BOX/VEC_TEST (the matrices caught up, the
// test run: its result and busy bit), 5 POS_TEST (the same, logged), 6 a command whose state no vertex command sets
// (logged for the compaction); 0 nothing the game can see before the swap. (Words: one load and no shift in the
// batch loop; a byte table measured 6% more instructions and cycles there)
static const uint32_t skipEnt[0x100] = {
    0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, // 0x00-0x0F
    0x041, 0x081, 0x081, 0x081, 0x081, 0x081, 0x090, 0x08C, 0x090, 0x08C, 0x089, 0x083, 0x083, 0x001, 0x001, 0x001, // 0x10-0x1F
    0x001, 0x001, 0x001, 0x002, 0x001, 0x001, 0x001, 0x001, 0x001, 0x181, 0x181, 0x181, 0x001, 0x001, 0x001, 0x001, // 0x20-0x2F
    0x181, 0x181, 0x181, 0x181, 0x1A0, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, // 0x30-0x3F
    0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, // 0x40-0x4F
    0x0C1, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, // 0x50-0x5F
    0x181, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, // 0x60-0x6F
    0x103, 0x142, 0x101, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, // 0x70-0x7F
    0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, // 0x80-0x8F
    0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, // 0x90-0x9F
    0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, // 0xA0-0xAF
    0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, // 0xB0-0xBF
    0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, // 0xC0-0xCF
    0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, // 0xD0-0xDF
    0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, // 0xE0-0xEF
    0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, // 0xF0-0xFF
};

// dec02-geom: compact 256-byte table for runCommandsSkip's hot ARM loop (8 D-cache lines vs skipEnt's 32).
// Positive byte = entry count (1 or 2) for kind-0 commands; -1 (0xFF -> 0xFFFFFFFF via ldrsb) for all special
// commands so a single unsigned `cmp size, n; blo 2f` exits for BOTH insufficient FIFO entries AND special commands.
static const int8_t skipFast[0x100] = {
     1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1, // 0x00-0x0F
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,  1,  1,  1, // 0x10-0x1F
     1,  1,  1,  2,  1,  1,  1,  1,  1, -1, -1, -1,  1,  1,  1,  1, // 0x20-0x2F
    -1, -1, -1, -1, -1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1, // 0x30-0x3F
     1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1, // 0x40-0x4F
    -1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1, // 0x50-0x5F
    -1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1, // 0x60-0x6F
    -1, -1, -1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1, // 0x70-0x7F
     1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1, // 0x80-0x8F
     1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1, // 0x90-0x9F
     1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1, // 0xA0-0xAF
     1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1, // 0xB0-0xBF
     1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1, // 0xC0-0xCF
     1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1, // 0xD0-0xDF
     1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1, // 0xE0-0xEF
     1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1, // 0xF0-0xFF
};

void Gpu3D::runCommandsSkip() {
    // skip mode: runCommands' loop and batch end (the same FIFO, pipe, cycles, GXSTAT, DMA, IRQ and halt) over the
    // recording, which holds the FIFO (geom3 step 2: its commands appended as they came, so a batch reads only
    // their bytes); per command only what the game can see before the stretch's swap (skipEnt's kind). The first
    // command is whole (a batch is scheduled only then); a command whose entries are not all in ends the batch (a
    // command byte past the last one is read and ignored: the FIFO is empty then). The words and the pipe from the
    // entries taken: the pipe's refill (4 - ((pipe + count) & 1), at most the FIFO) keeps its parity the sum's while
    // the FIFO holds 4 or more, so it is computed per command only for a batch that leaves fewer
    const uint32_t maxCmds = (gxFast == 2) ? (GEOM_OPS - mtxOpN) : (GPU3D_BATCH / 2);
    const uint8_t *const rc0 = recCmd[recIn] + execC, *const lim = rc0 + maxCmds;
    const uint8_t *rc = rc0;
    const uint32_t *const tab = skipEnt;
    const int8_t *const ftab = skipFast;
    const uint32_t size0 = fifo.count, w0 = execW;
    uint32_t size = size0;
    for (;;) {
#if defined(__arm__) && !defined(GEOM_SKIP_C)
        // the commands with nothing to do but their entries, in assembler: stops at the batch's end, at a command
        // whose entries are not all in, or before one of skipEnt's kinds (ldrsb sign-extends -1 to 0xFFFFFFFF > size)
        {
            uint32_t c, n;
            __asm__ volatile(
                "1:\n\t"
                "ldrb  %[c], [%[rc]]\n\t"
                "ldrsb %[n], [%[ftab], %[c]]\n\t"
                "cmp   %[size], %[n]\n\t"
                "blo   2f\n\t"
                "add   %[rc], %[rc], #1\n\t"
                "sub   %[size], %[size], %[n]\n\t"
                "cmp   %[rc], %[lim]\n\t"
                "bne   1b\n\t"
                "2:\n\t"
                : [rc] "+r"(rc), [size] "+r"(size), [c] "=&r"(c), [n] "=&r"(n)
                : [ftab] "r"(ftab), [lim] "r"(lim)
                : "cc", "memory");
        }
        if (rc == lim) break;
#endif
        uint32_t command = *rc, t = tab[command], count = t & 63;
        if (size < count) break;
        rc++;
        size -= count;
#ifdef GEOM_CHECK
        { uint32_t at = w0 + size0 - size - count, *c = ckCmd[ckCmdPos++ & 15]; c[0] = command;
          c[1] = recWord[recIn][at]; c[2] = count > 1 ? recWord[recIn][at + 1] : 0; geomCheckStats.commands++; }
        if ((uint32_t)(command - 0x23) < 6) geomCheckStats.submitted++;
#endif
        if (__builtin_expect(t >= 64, 0)) {
            execC = rc - recCmd[recIn];
            skipCommand(command, t >> 6, w0 + size0 - size - count);
            if (gxFast == 2 && state == GX_HALTED) break;
        }
        if (rc == lim) break;
    }
    uint32_t done = rc - rc0;
    execC = rc - recCmd[recIn];
    execW = w0 + size0 - size;
    uint32_t pipe = pipeSize;
    if (size >= 4) pipe = 4 - ((pipe + size0 - size) & 1);
    else {
        uint32_t s = size0;
        for (const uint8_t *q = rc0; q != rc; q++) {
            uint32_t count = tab[*q] & 63;
            s -= count;
            pipe = 4 - ((pipe + count) & 1);
            if (pipe > s) pipe = s;
        }
    }
    if (gxFast == 2) pipe = size < 4 ? size : 4; // (round 2: as runCommands' batch end)
    batchEnd<true>(fifo.head, size, pipe, 2 * done);
}

GEOM_NOINLINE void Gpu3D::skipCommand(uint32_t command, uint32_t kind, uint32_t at) {
    // geom3: one command of runCommandsSkip beyond the FIFO: its kind as skipEnt has it (at: its first word)
    uint32_t *pw = recWord[recIn] + at, param = *pw;
    if (kind == 2) skipMatrix(command, param, at);
    else if (kind == 1) matrixMode = param & 0x00000003;
    else {
        if (kind == 3) state = GX_HALTED; // (its W-buffering bit: the compaction)
        else if (kind < 6) skipTest(command, param, pw);
        if (kind != 4) {
            if (stateN < GEOM_SLOG) stateLog[stateN++] = at << 16 | command;
            else stateFull = true;
        }
    }
}

void Gpu3D::skipMatrix(uint32_t command, uint32_t param, uint32_t word) {
    // geom3: a matrix command in skip mode: what mtxPushCmd/mtxPopCmd/mtxStoreCmd/mtxRestoreCmd do to GXSTAT and the
    // matrix queue, and the log entry (the mode, the slot the command used: what its replay from the log needs)
    uint32_t mode = matrixMode, slot = 0;
    switch (command) {
        case 0x11: // MTX_PUSH
            if (mode == 0) {
                if (!(gxStat & BIT(13))) gxStat |= BIT(13);
                else { gxStat |= BIT(15); slot = 63; }
            }
            else if (mode < 3) {
                uint8_t pointer = (gxStat >> 8) & 0x1F;
                if (pointer >= 30) gxStat |= BIT(15);
                if (pointer < 31) { slot = pointer; gxStat += BIT(8); }
                else slot = 63;
            }
            if (--matrixQueue == 0) gxStat &= ~BIT(14);
            break;
        case 0x12: // MTX_POP
            if (mode == 0) {
                if (gxStat & BIT(13)) gxStat &= ~BIT(13);
                else { gxStat |= BIT(15); slot = 63; }
            }
            else if (mode < 3) {
                uint8_t pointer = ((gxStat >> 8) & 0x1F) - ((int8_t)(param << 2) >> 2);
                if (pointer >= 30) gxStat |= BIT(15);
                if (pointer < 31) { gxStat = (gxStat & ~0x1F00) | (pointer << 8); slot = pointer; }
                else slot = 63;
            }
            if (--matrixQueue == 0) gxStat &= ~BIT(14);
            break;
        case 0x13: case 0x14: // MTX_STORE, MTX_RESTORE
            if (mode == 1 || mode == 2) {
                slot = param & 0x0000001F;
                if (slot == 31) gxStat |= BIT(15);
            }
            break;
    }
    mtxOps[mtxOpN++] = (command - 0x10) | mode << 4 | slot << 6 | word << 16;
}

void Gpu3D::mtxApply(uint32_t op, const uint32_t *params) {
    // geom3: a logged matrix command's effect on the matrices (the stack commands from the logged slot, the others by
    // their handlers in the logged mode): the matrices as the command left them when it ran
    uint32_t command = 0x10 + (op & 15), mode = (op >> 4) & 3, slot = (op >> 6) & 63;
    switch (command) {
        case 0x11: case 0x13: // MTX_PUSH, MTX_STORE
            if (slot == 63) break;
            if (mode == 0) projectionStack = projection;
            else if (mode < 3) { coordinateStack[slot] = coordinate; directionStack[slot] = direction; }
            else textureStack = texture;
            break;
        case 0x12: case 0x14: // MTX_POP, MTX_RESTORE
            if (slot == 63) break;
            if (mode == 0) { projection = projectionStack; clipDirty = true; }
            else if (mode < 3) { coordinate = coordinateStack[slot]; direction = directionStack[slot]; GEOM_DIR_STALE(); clipDirty = true; }
            else texture = textureStack;
            break;
        default: {
            uint8_t m = matrixMode;
            matrixMode = mode;
            execCommand(command, params[0], params);
            matrixMode = m;
            break;
        }
    }
}

void Gpu3D::mtxCatchUp() {
    // geom3: the live matrices (as they were when the stretch's state was last true) brought up to the last matrix
    // command executed: before a test and a CLIPMTX/VECMTX read in skip mode
    if (mtxOpDone == mtxOpN) return;
    skipStats.catchUps++;
    skipStats.catchUpOps += mtxOpN - mtxOpDone;
    const uint32_t *w = recWord[recIn];
    S0P(S0Probe::catchUp(this, true));
    for (uint32_t i = mtxOpDone; i < mtxOpN; i++) mtxApply(mtxOps[i], w + (mtxOps[i] >> 16));
    S0P(S0Probe::catchUp(this, false));
    mtxOpDone = mtxOpN;
}

void Gpu3D::skipTest(uint32_t command, uint32_t param, const uint32_t *params) {
    // geom3: a test in skip mode, on the matrices as they are at it; its results and busy bit as NooDS's (what the
    // tests change besides those, savedVertex for POS_TEST, lags with the rest: the compaction runs it again)
    skipStats.skipTests++;
    mtxCatchUp();
    switch (command) {
        case 0x70: boxTestCmd(params); break;
        case 0x71: posTestCmd(params); break;
        default: vecTestCmd(param); break;
    }
}

int Gpu3D::stripUse(int slot, uint32_t n) const {
    // geom3: whether the recording's first n commands use the strip state it started from (a vertex before any
    // BEGIN_VTXS: 1), set it again first (-1), or neither (0)
    const uint8_t *c = recCmd[slot];
    const uint32_t *w = recWord[slot];
    for (uint32_t i = 0; i < n; i++) {
        uint32_t x = c[i];
        if (recHasDlRef[slot] && isDlRef(x, *w)) { // (review F2: not a game's 0xFE; no entries without a reference)
            const DlEntry *e = &dlEntries[*w & ~DL_REF_TAG];
            if (e->flags & DL_F_BEGIN) return -1;
            if (e->flags & DL_F_VERTEX) return 1;
            w++;
            continue;
        }
        if (x == 0x40) return -1;
        if (x - 0x23 < 6) return 1;
        uint32_t pc = paramCounts[x];
        w += pc > 1 ? pc : 1;
    }
    return 0;
}

// geom3: the compaction's backward pass. The state is split into atoms; per command what it may write (def), what it
// surely overwrites (kill) and what it reads (use); a command is run when it may write an atom that is still read
// later (or is part of the state at the swap); a matrix command's atoms from its logged mode and slot (the stack
// slots in a second word: slot i = bit i, its position and direction matrices together)
enum : uint32_t {
    A_P = 1u << 0, A_PS = 1u << 1, A_C = 1u << 2, A_D = 1u << 3, A_T = 1u << 4, A_TS = 1u << 5, // the matrices
    A_X = 1u << 6, A_Y = 1u << 7, A_Z = 1u << 8, A_W = 1u << 9,                                // savedVertex x y z w
    A_ST = 1u << 10, A_COL = 1u << 11,                 // savedVertex s, t; its colour
    A_UST = 1u << 12,                                  // s, t as TEXCOORD gave them
    A_TEX = 1u << 13, A_PLT = 1u << 14, A_PAT = 1u << 15, // TEXIMAGE_PARAM (textureCoordMode with it), PLTT_BASE, POLYGON_ATTR
    A_BEG = 1u << 16,                                  // BEGIN_VTXS' results (polygonType, enabledLights, the polygon's
                                                       // attributes, the viewport and processCount: only it sets them)
    A_STRIP = 1u << 17,                                // (unused: the strip's count and parity are counted, below)
    A_VPN = 1u << 18,                                  // viewportNext
    A_SPECIAL = 1u << 19,                              // (always live, never killed; in liveDef: decided from the log or
                                                       // the parameter: the matrix commands, DIF_AMB, LIGHT_VECTOR/COLOR)
    A_WB = 1u << 20, A_DA = 1u << 21, A_SE = 1u << 22, A_SH = 1u << 23, // W-buffering, DIF_AMB, SPE_EMI (+ shininessEnabled), SHININESS
    A_LV0 = 1u << 24, A_LC0 = 1u << 28                 // the light vectors (and half vectors), the light colours: one atom each of 4
};
static const uint32_t A_LIGHTS = 0xFu * A_LV0 | 0xFu * A_LC0 | A_DA | A_SE | A_SH;
// the atoms only the per-vertex commands (COLOR, NORMAL, TEXCOORD, the vertices, BEGIN_VTXS) set: once none of them is
// live, going back, no per-vertex command is needed any more (they read nothing but each other's atoms and the
// logged ones), so the rest of the pass walks only the two logs. The strip's vertex count and parity are no atom: at
// the swap they are what the vertices since the last BEGIN_VTXS make of its type (or of the snapshot's, without one),
// counted, so a vertex is needed only for savedVertex
static const uint32_t A_PV = A_X | A_Y | A_Z | A_ST | A_COL | A_UST | A_BEG;
// per command: liveDef the atoms a per-vertex command may set (A_SPECIAL: a logged one), liveKill / liveUse; stDef the
// atoms a logged state command sets (all of them: kill = def; but DIF_AMB, LIGHT_VECTOR, LIGHT_COLOR: from the word)
static uint32_t liveDef[0x100], liveKill[0x100], liveUse[0x100], stDef[0x100];
// a logged matrix command's atoms by command and mode ((command - 0x10) * 4 + mode): def, kill, use, and whether it
// writes (PUSH, STORE in modes 1 and 2) or reads (POP, RESTORE) its logged stack slot
struct OpAtoms { uint32_t def, kill, use; uint8_t slotDef, slotUse; };
static OpAtoms opTab[16 * 4];
static void liveTabInit() {
    for (int mode = 0; mode < 4; mode++) {
        static const uint32_t M[4] = { A_P, A_C, A_C | A_D, A_T }, MS[4] = { A_P, A_C, A_C, A_T };
        OpAtoms push = { 0, 0, A_C | A_D, 1, 0 }, pop = { A_C | A_D, A_C | A_D, 0, 0, 1 };
        if (mode == 0) { push = { A_PS, A_PS, A_P, 0, 0 }; pop = { A_P, A_P, A_PS, 0, 0 }; }
        if (mode == 3) { push = { A_TS, A_TS, A_T, 0, 0 }; pop = { A_T, A_T, A_TS, 0, 0 }; }
        opTab[0x1 * 4 + mode] = opTab[0x3 * 4 + mode] = push;  // PUSH, STORE: the slot from the current matrix
        opTab[0x2 * 4 + mode] = opTab[0x4 * 4 + mode] = pop;   // POP, RESTORE: the current matrix from the slot
        for (int c = 0x5; c <= 0x7; c++) opTab[c * 4 + mode] = { M[mode], M[mode], 0, 0, 0 };   // IDENTITY, LOADs
        for (int c : { 0x8, 0x9, 0xA, 0xC }) opTab[c * 4 + mode] = { M[mode], 0, M[mode], 0, 0 }; // MULTs, TRANS
        opTab[0xB * 4 + mode] = { MS[mode], 0, MS[mode], 0, 0 };                                    // SCALE (not D)
    }
    for (int c = 0x11; c <= 0x1C; c++) liveDef[c] = A_SPECIAL;
    static const uint8_t logged[] = { 0x29, 0x2A, 0x2B, 0x30, 0x31, 0x32, 0x33, 0x34, 0x50, 0x60, 0x71 };
    for (uint8_t c : logged) liveDef[c] = A_SPECIAL;
    liveDef[0x20] = liveKill[0x20] = A_COL;
    liveDef[0x21] = A_COL | A_ST; liveKill[0x21] = A_COL; // (S and T only in texture coordinate mode 2)
    liveUse[0x21] = A_D | A_T | A_UST | A_TEX | A_BEG | A_LIGHTS; // (A_BEG: enabledLights, viewport[0] of the shininess quirk)
    liveDef[0x22] = liveKill[0x22] = A_UST | A_ST; liveUse[0x22] = A_TEX | A_T;
    static const uint32_t vxyz[6] = { A_X | A_Y | A_Z, A_X | A_Y | A_Z, A_X | A_Y, A_X | A_Z, A_Y | A_Z, A_X | A_Y | A_Z };
    for (int c = 0x23; c <= 0x28; c++) {
        liveDef[c] = vxyz[c - 0x23];
        liveKill[c] = c == 0x28 ? 0 : vxyz[c - 0x23];
        liveUse[c] = c == 0x28 ? A_X | A_Y | A_Z : 0;
    }
    liveDef[0x40] = liveKill[0x40] = A_BEG; liveUse[0x40] = A_PAT | A_VPN;
    stDef[0x29] = A_PAT; stDef[0x2A] = A_TEX; stDef[0x2B] = A_PLT; stDef[0x31] = A_SE; stDef[0x34] = A_SH;
    stDef[0x50] = A_WB; stDef[0x60] = A_VPN;
    stDef[0x71] = A_X | A_Y | A_Z | A_W; liveUse[0x71] = A_C | A_P;
}

bool Gpu3D::compactLive() {
    static bool init = false;
    if (!init) { liveTabInit(); init = true; }
    const uint8_t *c = recCmd[recIn];
    const uint32_t *w = recWord[recIn];
    // the needed commands' list in the other recording's words: its stretch's lists are dropped at this swap (a parity
    // it had to settle was settled before; the stretch's tail goes there after)
    uint32_t *const needList = recWord[recIn ^ 1];
    // backward: everything is part of the state at the swap
    uint32_t live = ~0u, liveS = ~0u, op = mtxOpN, sl = stateN, nn = 0;
    // a logged matrix command: its atoms from its command, mode and slot (opTab); needed: in the list with bit 15
    // and its index in the log
    auto stepOp = [&](uint32_t at) -> bool {
        uint32_t o = mtxOps[at], slot = (o >> 6) & 63;
        if (slot == 63) return true; // (a PUSH or POP that moved nothing)
        const OpAtoms &m = opTab[(o & 15) * 4 + ((o >> 4) & 3)];
        uint32_t sb = 1u << (slot & 31), dS = m.slotDef ? sb : 0, uS = m.slotUse ? sb : 0;
        if (!(m.def & live) && !(dS & liveS)) return true;
        if (nn >= needCap) return false;
        needList[nn++] = (o & 0xFFFF0000u) | 0x8000 | at;
        live = (live & ~m.kill) | m.use;
        liveS = (liveS & ~dS) | uS;
        return true;
    };
    // a logged state command (its first word << 16 | the command)
    auto stepState = [&](uint32_t e) -> bool {
        uint32_t cmd = e & 0xFF, at = e >> 16, d, use;
        if (cmd == REC_CMD_DL_REF) return false; // (a cached list's logged commands: dlCloseOpen)
        if (cmd == 0x30) { d = A_DA | (w[at] & BIT(15) ? A_COL : 0); use = 0; } // DIF_AMB (its colour bit)
        else if (cmd == 0x32) { d = A_LV0 << (w[at] >> 30); use = A_D; }      // LIGHT_VECTOR n
        else if (cmd == 0x33) { d = A_LC0 << (w[at] >> 30); use = 0; }        // LIGHT_COLOR n
        else { d = stDef[cmd]; use = liveUse[cmd]; }
        if (!(d & live)) return true;
        if (nn >= needCap) return false;
        needList[nn++] = e;
        live = (live & ~d) | use;
        return true;
    };
    // phase 1: every command, while a per-vertex atom is live (the logged ones through their logs); it reaches the
    // last BEGIN_VTXS (A_BEG is live until then): the vertices after it counted
    uint32_t i = recNC[recIn], wi = recNW[recIn], nv = 0;
    bool begun = false;
    while (i > 0 && (live & A_PV)) {
        uint32_t cmd = c[--i], pc = paramCounts[cmd];
        if (__builtin_expect(cmd == REC_CMD_DL_REF, 0)) return false; // fall back to REPLAY_STATE (O(1) exit apply)
        wi -= pc > 1 ? pc : 1;
        if (!begun) { if (cmd - 0x23 < 6) nv++; else if (cmd == 0x40) begun = true; }
        uint32_t d = liveDef[cmd];
        if (!(d & live)) continue;
        if (d == A_SPECIAL) {
            if (!(cmd - 0x11 < 12 ? stepOp(--op) : stepState(stateLog[--sl]))) return false;
            continue;
        }
        if (nn >= needCap) return false;
        needList[nn++] = wi << 16 | cmd;
        live = (live & ~liveKill[cmd]) | liveUse[cmd];
    }
    // phase 2: the rest of the two logs, merged by position
    while (op > 0 || sl > 0) {
        bool ok = op && (!sl || (mtxOps[op - 1] >> 16) > (stateLog[sl - 1] >> 16)) ? stepOp(--op) : stepState(stateLog[--sl]);
        if (!ok) return false;
    }
    // forward: from the stretch's snapshot, the needed commands in order (the matrix commands from the log), in skip
    // mode's semantics (no lists); what the game sees at once is kept as it is now
    uint32_t keepState = state, keepStat = gxStat, keepTq = testQueue, keepMq = matrixQueue;
    int32_t keepPos[4];
    int16_t keepVec[3];
    memcpy(keepPos, posResult, sizeof(keepPos));
    memcpy(keepVec, vecResult, sizeof(keepVec));
    uint8_t keepFlags = geomFlags, keepMode = matrixMode;
    snapRestore(snap[recIn]);
    geomFlags = GF_SKIP;
    for (uint32_t k = nn; k-- > 0;) {
        uint32_t e = needList[k], at = e >> 16;
        if (e & 0x8000) mtxApply(mtxOps[e & 0x1FFF], w + at);
        else execCommand(e & 0xFF, w[at], w + at);
    }
    skipStats.compactRun += nn;
    // the strip: the count and the parity geomSkipVertex gives nv vertices from the last BEGIN_VTXS (or from the
    // snapshot's count and parity); the parity flips at every vertex from the third on in a triangle strip
    {
        uint32_t vc0 = begun ? 0 : (uint32_t)snap[recIn].vertexCount;
        bool cw0 = begun ? false : snap[recIn].clockwise;
        uint32_t from = vc0 > 2 ? vc0 : 2, to = vc0 + nv, flips = to > from ? to - from : 0;
        vertexCount = (int)to;
        triRem = 3 - (uint8_t)(to % 3);
        clockwise = cw0 != (polygonType == 2 && (flips & 1));
    }
    geomFlags = keepFlags;
    matrixMode = keepMode;
    state = keepState;
    gxStat = keepStat;
    testQueue = keepTq;
    matrixQueue = keepMq;
    memcpy(posResult, keepPos, sizeof(keepPos));
    memcpy(vecResult, keepVec, sizeof(keepVec));
    clipDirty = true;   // (the clip matrix: computed from the two when read)
    updateLightTerms();
    return true;
}

void Gpu3D::compact() {
    // geom3: at a skipped swap, the state as NooDS has it there (but the lists): the stretch's snapshot and the
    // commands of the recording whose results are still visible at the swap (compactLive); a full state replay when
    // its list is full. The stretch's live state lagged until here
    if (recNC[recIn] != 0) {
        skipStats.compactions++;
        if (stateFull || !compactLive()) { skipStats.compactFull++; replay(recIn, REPLAY_STATE); }
    }
    mtxOpN = mtxOpDone = stateN = 0;
    stateFull = false;
}

bool Gpu3D::addVertexSlow() {
    // A strip parity left unsure by a skipped swap is settled before the first vertex that can use it
    if (geomFlags & GF_CWUNSURE) settleClockwise();
    if (!(geomFlags & GF_SKIP)) return false;
    // Skip mode (geom3: the compaction and a state replay): no transform and no list, the strip's count and parity
    geomSkipVertex(vertexCount, clockwise, polygonType);
    triRem = 3 - (uint8_t)((uint32_t)vertexCount % 3);
    return true;
}

void Gpu3D::settleClockwise() {
    // The flag is only set by a skipped swap, which leaves the out-lists pending: their replay ends with NooDS's
    // parity and puts it in place (replay); they are never dropped while it is set (swapBuffers settles first)
    if (outPending) materialiseOutSlow();
    geomFlags &= ~GF_CWUNSURE;
}

void Gpu3D::replay(int slot, int how) {
    PROF_SCOPE(PB_GEOM); // geom2: a replay is geometry time wherever it is asked (rasteriser, state save, RAM_COUNT)
    // Run a recording again from its snapshot. In: in full mode, the lists now as NooDS has them, and the state with
    // them. Out: the out-lists of a stretch swapped out unbuilt; the live state is put back after. State (geom3, the
    // compaction's fallback): in skip mode's semantics, the state at the recording's end without the lists. What
    // the replay must not change any way: the FIFO side (engine state, GXSTAT, the queues) and the test results.
    // geom3: GXSTAT's bit-15 writes made while the recording was made are made again where they came
    uint32_t keepState = state, keepStat = gxStat, keepTq = testQueue, keepMq = matrixQueue;
    int32_t keepPos[4];
    int16_t keepVec[3];
    memcpy(keepPos, posResult, sizeof(keepPos));
    memcpy(keepVec, vecResult, sizeof(keepVec));
    uint8_t keepFlags = geomFlags, keepMode = matrixMode;
    // dec05-geom: a state replay builds no polygon; in the others a dropped polygon may start a skim, which
    // skimStream runs over the recording itself (round 2)
    // (not while the live engine has a skim open, whose window it would take: an out-replay in full mode)
    uint8_t keepArm = skimArm;
    const bool skims = how != REPLAY_STATE && !skimPlane;
    if (!skims) skimArm = 0;
    if (how == REPLAY_OUT) {
        snapTake(snapCur);
        SWAP(verticesIn, verticesOut);
        SWAP(polygonsIn, polygonsOut);
    }
    snapRestore(snap[slot]);
    geomFlags = how == REPLAY_STATE ? GF_SKIP : 0;
    const uint8_t *c = recCmd[slot];
    const uint32_t *w = recWord[slot];
    uint32_t n = recNC[slot];
    uint32_t sc = 0, scN = statClrN[slot], next = scN ? statClr[slot][0] : 0xFFFFFFFFu;
    // (round 2: the CLIPMTX reads that computed the clip matrix while this stretch was recorded, where they came)
    uint32_t cr = 0, crN = how == REPLAY_IN ? clipRdN : 0, nextCr = crN ? clipRd[0] : 0xFFFFFFFFu;
    // (the commands in runs that end where one of those comes, or at the end: the loop over a run tests nothing else)
    const uint8_t *cp = c;
#ifdef V35_LIVE
#include "v35_replay.inc"
#endif
    G3P(G3Probe::replayBegin(this, slot, how));
    S0P(S0Probe::replay(this, how, true));
    for (;;) {
        const uint32_t i = (uint32_t)(cp - c);
        while (__builtin_expect(i == next, 0)) { gxStat &= ~0xA000; next = ++sc < scN ? statClr[slot][sc] : 0xFFFFFFFFu; }
        while (__builtin_expect(i == nextCr, 0)) {
            if (clipDirty) { S0P(S0Probe::clipRebuild(this, 4)); geomMatMul(clip.data, coordinate.data, projection.data); clipDirty = false; GEOM_CLIP_STALE(); }
            nextCr = ++cr < crN ? clipRd[cr] : 0xFFFFFFFFu;
        }
        if (i >= n) break;
#ifdef V35_LIVE
        uint32_t lim = next < nextCr ? next : nextCr;
        if (__builtin_expect(i == event35, 0)) {
            event35 = step35(i, w, lim);
            if (!event35) {
                cp = c + events35.cut;
                w += events35.view->m;
                event35 = ~0u;
                continue;
            }
        }
        if (event35 < lim) lim = event35;
#else
        const uint32_t lim = next < nextCr ? next : nextCr;
#endif
        const uint8_t *const seg = c + (lim < n ? lim : n);
        do {
            G3P(G3Probe::replayCmd(this, (uint32_t)(cp - c), w));
            uint32_t cmd = GEOM_REPLAY_NEXT(this, cp, w, seg), pc = paramCounts[cmd];
            if (__builtin_expect(cmd == REC_CMD_DL_REF && recHasDlRef[slot], 0) && (*w & DL_REF_TAG)) { // (review F2)
                uint32_t id = *w++ & ~DL_REF_TAG;
                replayDlRef(id, how, cp, c + n, w);
                continue;
            }
            if (geomKnown(cmd, pc)) execCommand(cmd, *w, w);
            w += pc > 1 ? pc : 1;
            if (__builtin_expect(skimPlane, 0)) cp = c + skimStream(c, w, (uint32_t)(cp - c), (uint32_t)(seg - c));
        } while (cp != seg);
    }
    skipStats.replayCmds += n;
    LZP((lzp.replayCmds += n, lzp.replays++));
    G3P(G3Probe::replayEnd(this));
    S0P(S0Probe::replay(this, how, false));
    if (how == REPLAY_OUT) {
        finishList();
        vertexCountOut = vertexCountIn;
        polygonCountOut = polygonCountIn;
        bool cw = clockwise;
        SWAP(verticesIn, verticesOut);
        SWAP(polygonsIn, polygonsOut);
        snapRestore(snapCur);
        if (keepFlags & GF_CWUNSURE) {
            // NooDS's parity at the swap; the stretch since has not set the strip again before using it (else the
            // flag would be clear), so it is the parity its snapshot must hold (geom3: the live one lags)
            clockwise = cw;
            if (keepFlags & GF_SKIP) snap[recIn].clockwise = cw;
        }
        geomFlags = keepFlags & ~GF_CWUNSURE;
    }
    else {
        geomFlags = how == REPLAY_IN ? keepFlags & ~GF_SKIP : keepFlags;
        matrixMode = keepMode;
        if (how == REPLAY_STATE) { clipDirty = true; updateLightTerms(); }
    }
    state = keepState;
    gxStat = keepStat;
    testQueue = keepTq;
    matrixQueue = keepMq;
    memcpy(posResult, keepPos, sizeof(keepPos));
    memcpy(vecResult, keepVec, sizeof(keepVec));
    if (!skims) skimArm = keepArm; // (else: as the replay's skims left the backoff)
}

#ifdef V35_LIVE
__attribute__((noinline, cold)) void Gpu3D::replayPrefix35(const void *vp, uint8_t ws, Vertex *vertDst,
                                                           _Polygon *polyDst, bool preserveTail) {
    if (!live35::mem || !vp) return;
    const live35::View &v = *static_cast<const live35::View *>(vp);
    static_assert(2 * sizeof(Snap) <= sizeof(live35::Pool::normalized), "replayPrefix35 snap scratch");
    Snap &keepSnap = reinterpret_cast<Snap *>(live35::mem->normalized)[0];
    Snap &initSnap = reinterpret_cast<Snap *>(live35::mem->normalized)[1];
    snapTake(keepSnap);
    Vertex *keepVertIn = verticesIn;
    _Polygon *keepPolyIn = polygonsIn, *keepPolyOut = polygonsOut;
    uint32_t keepState = state;
    uint8_t keepFlags = geomFlags, keepArm = skimArm, keepPlane = skimPlane;
    uint32_t keepHigh = live35::high;
    uint32_t wsN0 = wsSide.n[0], wsN1 = wsSide.n[1];

    memcpy(&initSnap, live35::mem->initial[v.input], 388);
    memcpy(&initSnap.gxStat, live35::mem->initial[v.input] + 388, 476);
#define INIT35(f)                                                                                                      \
    if (offsetof(Snap, f) < 388 || offsetof(Snap, f) >= 4548) memcpy(&f, &initSnap.f, sizeof(f));
    GEOM_SNAP_FIELDS(INIT35) GEOM_LIGHT_STALE(); GEOM_DIR_STALE(); GEOM_CLIP_STALE();
#undef INIT35
    gxStat = v.stat;
    geomFlags = 0;
    skimArm = 0;
    skimPlane = 0;
    live35::high = ~0u;

    // The replay writes exactly the vertices the prefix wrote, [0, e.high) (save35 kept only contiguous writes).
    // preserveTail: the live list's [pv, e.high) are the cut's raw tail as the rest of the list went on with it,
    // kept in the scratch after the two snapshots (save35 bounds the tail by maxTail35) and put back after.
    static_assert(2 * sizeof(Snap) + live35::maxTail35 * sizeof(Vertex) <= sizeof(live35::Pool::normalized),
                  "replayPrefix35 tail scratch");
    Vertex *const tailKeep = reinterpret_cast<Vertex *>(reinterpret_cast<Snap *>(live35::mem->normalized) + 2);
    uint32_t tailN = 0;
    if (preserveTail && live35::pref) {
        const live35::Entry35 &e = live35::pref->memo[&v - live35::mem->views];
        uint32_t hi = e.high > v.vc ? e.high : v.vc;
        tailN = hi > v.pv ? hi - v.pv : 0;
        if (tailN > live35::maxTail35) tailN = live35::maxTail35; // (never: save35 refuses a longer tail)
        memcpy(tailKeep, vertDst + v.pv, (size_t)tailN * sizeof(Vertex));
    }
    verticesIn = vertDst;
    polygonsIn = polyDst;
    polygonsOut = keepPolyIn;

    uint32_t tmpW[16];
    const uint16_t *r = reinterpret_cast<const uint16_t *>(v.offset);
    uint32_t cDone = 0;
    while (cDone < v.n) {
        live35::Block b = live35::mem->blocks[*r++];
        uint32_t np = *r++;
        const uint8_t *bc = b.start;
        const uint32_t *bw = live35::base(b);
        uint32_t pi = 0, wIdx = 0;
        uint32_t nextPatch = np ? r[0] : ~0u;
        for (uint32_t ci = 0; ci < b.n; ci++) {
            uint32_t cmd = bc[ci];
            uint32_t pc = paramCounts[cmd];
            uint32_t nw = pc > 1 ? pc : 1;
            if (__builtin_expect(cmd == REC_CMD_DL_REF, 0)) {
                uint32_t word = bw[wIdx];
                if (wIdx == nextPatch) {
                    word = r[pi * 3 + 1] | ((uint32_t)r[pi * 3 + 2] << 16);
                    pi++;
                    nextPatch = pi < np ? r[pi * 3] : ~0u;
                }
                live35::Witness wit = live35::mem->files[(word & ~DL_REF_TAG) - 1];
                replayDlRange(wit.at, 0, wit.n, reinterpret_cast<const uint32_t *>(wit.at + live35::round4(wit.n)), wit.n);
            } else {
                const uint32_t *wp = bw + wIdx;
                if (__builtin_expect(nextPatch < wIdx + nw, 0)) {
                    for (uint32_t k = 0; k < nw; k++) {
                        if (wIdx + k == nextPatch) {
                            tmpW[k] = r[pi * 3 + 1] | ((uint32_t)r[pi * 3 + 2] << 16);
                            pi++;
                            nextPatch = pi < np ? r[pi * 3] : ~0u;
                        } else {
                            tmpW[k] = bw[wIdx + k];
                        }
                    }
                    wp = tmpW;
                }
                if (geomKnown(cmd, pc)) execCommand(cmd, wp[0], wp);
            }
            wIdx += nw;
        }
        r += np * 3;
        cDone += b.n;
    }

    if (tailN) memcpy(vertDst + v.pv, tailKeep, (size_t)tailN * sizeof(Vertex));
    for (uint32_t i = 0; i < v.pre; i++) polyDst[i].wShift = (int8_t)ws;

    if (polyDst == keepPolyIn) {
        if (wsSide.buf[0] == keepPolyIn) wsSide.n[0] = wsN0;
        if (wsSide.buf[1] == keepPolyIn) wsSide.n[1] = wsN1;
    } else {
        for (int k = 0; k < 2; k++)
            if (wsSide.buf[k] == polyDst) { wsSide.buf[k] = nullptr; wsSide.n[k] = 0; }
    }
    verticesIn = keepVertIn;
    polygonsIn = keepPolyIn;
    polygonsOut = keepPolyOut;
    snapRestore(keepSnap);
    state = keepState;
    geomFlags = keepFlags;
    skimArm = keepArm;
    skimPlane = keepPlane;
    live35::high = keepHigh;
}
#endif

void Gpu3D::materialiseIn() {
    if (__builtin_expect(gxqOpen, 0)) gxqClose(); // (geom-lazy: the stage's words first)
    if (__builtin_expect(dlOpenWords, 0)) dlCloseOpen();
    // Leave skip mode: the stretch so far built as NooDS would have (nothing to do for an empty recording: the
    // state is the snapshot's). geom3: a parity left unsure at the last swap settled first if the stretch uses it
    if (!(geomFlags & GF_SKIP)) return;
    skipStats.replaysIn++;
    if (geomFlags & GF_CWUNSURE) {
        int u = stripUse(recIn, execC);
        if (u > 0) settleClockwise();
        else if (u < 0) geomFlags &= ~GF_CWUNSURE;
    }
    // geom3 step 2: the FIFO's entries back into the ring; the stretch is what ran
    recToRing();
    recNC[recIn] = execC;
    recNW[recIn] = execW;
    execC = execW = 0;
    if (recNC[recIn] == 0) geomFlags &= ~GF_SKIP;
    else { skipStats.replays++; replay(recIn, REPLAY_IN); }
    recHasDlRef[recIn] = false;
    mtxOpN = mtxOpDone = stateN = 0;
    stateFull = false;
#ifdef GEOM_CHECK
    if (ckInCall) ckPend |= 1;
    else { fx.clear(); ref->fx.clear(); geomCompare("materialiseIn", false); geomCompareLists("materialiseIn", false); }
#endif
}

static void (*gxqCloseFar)(Gpu3D *g); // geom-lazy: gxqClose, set by gxqAttach (below)
void Gpu3D::materialiseOutSlow() {
    // (geom-lazy: the stage's words first; through gxqAttach's pointer, so that a link with the renderer but no JIT,
    // the r3df suites, does not keep the engine's delivery and with it the whole core: open means attached)
    if (__builtin_expect(gxqOpen, 0)) gxqCloseFar(this);
    outPending = false;
    geomListGen++;
    skipStats.replaysOut++;
    skipStats.replays++;
    replay(recIn ^ 1, REPLAY_OUT);
    recHasDlRef[recIn ^ 1] = false;
#ifdef GEOM_CHECK
    if (ckInCall) ckPend |= 2;
    else { fx.clear(); ref->fx.clear(); geomCompare("materialiseOut", false); geomCompareLists("materialiseOut", true); }
#endif
}

void Gpu3D::setSkip(bool on) {
    if (__builtin_expect(gxqOpen, 0)) gxqClose(); // (geom-lazy: the stage's words first)
    if (__builtin_expect(dlOpenWords, 0)) dlCloseOpen();
    if (__builtin_expect(gxPending, 0)) gxDrain();
    if (on == skipping()) return;
    if (skimPlane) skimExit(); // dec05-geom: skip mode's snapshot is the engine's whole state
    if (!on) { materialiseIn(); return; }
    // (geom3: not with gxfast=1, whose drains depend on the ring's wrap; gxfast=2 drains first and works in skip mode)
    if (gxFast == 1 || (!recWord[0] && !recAlloc())) return;
    if (!ringToRec()) { skipStats.ringRefused++; return; } // (geom3 step 2: the FIFO into the recording, if it can be)
    if (!gxqSeen) gxqSeen = 1; // (geom-lazy: the stage's thunks from the next plan, geomPlan)
    recHasDlRef[recIn] = false;
    snapTake(snap[recIn]);
    statClrN[recIn] = 0;
    clipRdN = 0;
    mtxOpN = mtxOpDone = stateN = 0;
    stateFull = false;
    geomFlags |= GF_SKIP;
    stretchRecorded = true;
    skipStats.snaps++;
    G3P(G3Probe::recStart(this, recIn));
#ifdef GEOM_CHECK
    ckSkipSeen = true;
#endif
}

bool Gpu3D::ringToRec() {
    // geom3 step 2: skip mode starts: the ring's entries (from its head, a command's first entry) appended to the
    // recording as groups; false (nothing changed) when an entry inside a group has another command byte
    uint8_t *rc = recCmd[recIn];
    uint32_t *rw = recWord[recIn];
    uint32_t nc = 0, rem = 0;
    uint8_t gc = 0;
    uint32_t n = fifo.count;
    for (uint32_t i = 0; i < n; i++) {
        const Entry &x = fifo[i];
        if (rem == 0) {
            gc = x.command;
            rc[nc++] = gc;
            uint32_t pc = paramCounts[gc];
            rem = pc > 1 ? pc : 1;
        }
        else if (x.command != gc) return false;
        rw[i] = x.param;
        rem--;
    }
    recNC[recIn] = nc;
    recNW[recIn] = n;
    execC = execW = 0;
    groupCmd = gc;
    groupRem = (uint8_t)rem;
    return true;
}

void Gpu3D::recToRing() {
    // geom3 step 2: skip mode ends: the recording's entries not run yet back into the ring (each group's entries with
    // its command byte, which every one of them had: addEntry and skipRun keep no other)
    const uint8_t *rc = recCmd[recIn];
    const uint32_t *rw = recWord[recIn];
    uint32_t g = execC, wp = execW, end = recNW[recIn];
    fifo.clear();
    while (wp < end) {
        uint8_t c = rc[g++];
        uint32_t pc = paramCounts[c], k = pc > 1 ? pc : 1;
        for (uint32_t j = 0; j < k && wp < end; j++) fifo.push(c, rw[wp++]);
    }
    groupRem = 0;
}

// geom3 step 2: skipRun's assembler loop over a pass's common commands: a command of no parameter (its byte, a word
// 0), of one (its byte, its word), of two whole in the pass (VTX_16), none of the matrix or test queue (runTab bits
// 6-7); the next command word when the packed one is used up. Stops at the pass's end (packed 0, p == wend) or before
// any other command, its byte not stored (packed: that command at the bottom).
// Finish at 9 on exhaustion. At 6 the caller handles a special command.
// Label 3 copies one parameter already checked for room.
#define SKIPRUN_ASM \
    "1:\n\t" \
    "cmp %[pk], #0\n\t" \
    "bne 2f\n\t" \
    "cmp %[p], %[we]\n\t" \
    "beq 9f\n\t" \
    "ldr %[pk], [%[p]], #4\n\t" \
    "cmp %[pk], #0\n\t" \
    "beq 1b\n\t" \
    "2:\n\t" \
    "and %[c], %[pk], #255\n\t" \
    "ldrb %[ti], [%[tab], %[c]]\n\t" \
    "cmp %[ti], #1\n\t" \
    "bne 4f\n\t" \
    "cmp %[p], %[we]\n\t" \
    "beq 9f\n\t" \
    "3:\n\t" \
    "ldr %[w0], [%[p]], #4\n\t" \
    "strb %[c], [%[rc]], #1\n\t" \
    "str %[w0], [%[rw]], #4\n\t" \
    "movs %[pk], %[pk], lsr #8\n\t" \
    "bne 2b\n\t" \
    "b 1b\n\t" \
    "4:\n\t" \
    "bhi 5f\n\t" \
    "mov %[w0], #0\n\t" \
    "strb %[c], [%[rc]], #1\n\t" \
    "str %[w0], [%[rw]], #4\n\t" \
    "movs %[pk], %[pk], lsr #8\n\t" \
    "bne 2b\n\t" \
    "b 1b\n\t" \
    "5:\n\t" \
    "cmp %[ti], #2\n\t" \
    "bne 6f\n\t" \
    "sub %[w0], %[we], %[p]\n\t" \
    "cmp %[w0], #8\n\t" \
    "blo 9f\n\t" \
    "ldr %[w0], [%[p]], #4\n\t" \
    "ldr %[w1], [%[p]], #4\n\t" \
    "strb %[c], [%[rc]], #1\n\t" \
    "str %[w0], [%[rw]], #4\n\t" \
    "str %[w1], [%[rw]], #4\n\t" \
    "movs %[pk], %[pk], lsr #8\n\t" \
    "bne 2b\n\t" \
    "b 1b\n\t" \
    "6:\n\t"

// ---- dec05-geom round 2: delivery in the fast timing (gxfast=2) while every stretch is recorded (geomLazy) ----
// In the fast timing nothing of the FIFO is seen between two drains (every reader drains first, gpu_3d.h), and a
// drain takes every whole command: the engine may drain whenever it likes. Here it drains at every command's end:
// a delivered command goes into the recording and is done at once what runCommandsSkip does for it (nothing for the
// commands of kind 0, skipCommand for the others, in order), so the FIFO stays empty and neither it, the pipe nor
// GXSTAT's FIFO bits are touched (they are what a drain of everything leaves: lazyClean's condition); the GXFIFO
// interrupt is sent as a drain's end sends it (batchEnd: with a mode set in GXSTAT and the FIFO empty, always). Not
// while a drain's end does more than that: a DMA armed in GXFIFO mode (batchEnd's trigger starts it), the engine
// halted for the swap (the FIFO fills, the CPU halts at 256 entries): those run the code below as before.

// lazyTab: per command byte 0, 1 or 2 = a command of skipEnt's kind 0 with as many parameters (nothing to do but
// record it), 0xFF = any other (skipCommand's)
// logTab extends that classification for lazyRun only. A 3 logs a single
// state word, 4 sets matrix mode, 0x40 | n logs a non-stack matrix operation
// of n words. Stack, test, multiword state and swap commands stay in C++.
// writeGxFifoLazy still tests lazyTab for commands without state effects.
void Gpu3D::lazyTabInit() {
    for (int c = 0; c < 0x100; c++) {
        uint32_t kind = skipEnt[c] >> 6;
        logTab[c] = lazyTab[c] = kind ? 0xFF : paramCounts[c];
        if (kind == 6 && paramCounts[c] == 1) logTab[c] = 3;
        if (c == 0x10) logTab[c] = 4;
        if (c >= 0x16 && c <= 0x1C) logTab[c] = 0x40 | paramCounts[c];
    }
}

inline bool Gpu3D::lazyFastOk() const {
    if (!(geomLazy && gxFast == 2)) return false;
#ifdef GEOM_STANDALONE
    return true;
#else
    return !core->dma[0].gxArmed();
#endif
}

// The engine idle with an empty FIFO between two commands, as a drain of everything leaves it (GXSTAT: no entries,
// empty, less than half full, not busy), and nothing that forbids the merged delivery
inline bool Gpu3D::lazyClean() const {
    return fifo.count == 0 && (gxStat & 0x0FFF0000u) == 0x06000000u && state == GX_IDLE && !gxPending &&
           gxFifoCount == 0 && groupRem == 0 && lazyFastOk();
}

// GXFIFO words from p up to end, delivered and drained command by command (lazyClean() holds): returns where it
// stopped: end, or sooner before a command whose parameters are not all in the run (its command word is taken, the
// packed word holds it), after SWAP_BUFFERS (the engine halts), or where the recording or the matrix log may not
// have room; the caller's code takes the rest
__attribute__((optimize("O2,no-tree-loop-distribute-patterns")))
const uint32_t *Gpu3D::lazyRun(const uint32_t *p, const uint32_t *const end) {
    const uint32_t slot = recIn, words = (uint32_t)(end - p);
    LZP((lzp.runCalls++, lzp.runWordsIn += words, lzpCaller == 1 ? lzp.runFromW32++ : lzpCaller == 2 ? lzp.runFromEnd++ : (lzp.runFromSkip++, lzp.runWordsSkip += words)));
    // (a word makes at most 4 commands of one entry each; 3 more may wait in the packed word)
    if (recNW[slot] + 4 * words + 4 > GEOM_REC_WORDS || recNC[slot] + 4 * words + 4 > GEOM_REC_CMDS) return p;
    uint8_t *const rc0 = recCmd[slot], *rcp = rc0 + recNC[slot];
    uint32_t *const rw0 = recWord[slot], *rwp = rw0 + recNW[slot];
    uint32_t packed = gxFifo;
    const uint32_t *const p0 = p;
    const uint8_t *const rcStart = rcp;
#if defined(__arm__) && !defined(GEOM_SKIP_C)
    // A state command consumes at least one parameter. Even packed groups
    // of parameterless stack commands can add at most four operations per
    // remaining input word, plus the residual group. Reserve both logs once
    // including the batch headroom checked by the fallback. Otherwise use
    // the C++ per-command checks for the whole run, including stateFull.
    const uint8_t *table = nds_geomlogs && stateN + words <= GEOM_SLOG &&
        mtxOpN + 4 * words + 4 + GPU3D_BATCH / 2 <= GEOM_OPS ? logTab : lazyTab;
#endif
    for (;;) {
#if defined(__arm__) && !defined(GEOM_SKIP_C)
        {
            // Log directly from the decoded command. Preserve transfer order
            // in the three-register matrix copy. Gpu3D has mixed member
            // access, so ask GCC for the offsets in each build.
            register uint32_t c asm("r0"), w0 asm("r1"), w1 asm("r2");
            uint32_t ti;
            uint32_t *out = stateLog + stateN;
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
            __asm__ volatile(SKIPRUN_ASM
                "cmp %[ti], #255\n\t"
                "beq 9f\n\t"
                "cmp %[ti], #4\n\t"
                "bhi 7f\n\t"
                "cmp %[p], %[we]\n\t"
                "beq 9f\n\t"
                "cmp %[ti], #4\n\t"
                "beq 8f\n\t"
                // State entry = command | (word index << 16). rw - base
                // counts bytes, so both log writers shift by 14.
                "sub %[ti], %[rw], %[base]\n\t"
                "orr %[ti], %[c], %[ti], lsl #14\n\t"
                "str %[ti], [%[out]], #4\n\t"
                "b 3b\n\t"
                "8:\n\t"
                "ldr %[w0], [%[p]]\n\t"
                "and %[w0], %[w0], #3\n\t"
                "strb %[w0], [%[gpu], %[mode]]\n\t"
                "b 3b\n\t"
                // Matrix entry as in skipMatrix, with stack slot zero.
                // Check for a whole command before changing either log.
                "7:\n\t"
                "and %[ti], %[ti], #63\n\t"
                "sub %[w1], %[we], %[p]\n\t"
                "cmp %[w1], %[ti], lsl #2\n\t"
                "blo 9f\n\t"
                "strb %[c], [%[rc]], #1\n\t"
                "sub %[c], %[c], #16\n\t"
                "ldrb %[w1], [%[gpu], %[mode]]\n\t"
                "orr %[c], %[c], %[w1], lsl #4\n\t"
                "sub %[w1], %[rw], %[base]\n\t"
                "orr %[c], %[c], %[w1], lsl #14\n\t"
                "ldr %[w0], [%[gpu], %[mn]]\n\t"
                "ldr %[w1], [%[gpu], %[ml]]\n\t"
                "str %[c], [%[w1], %[w0], lsl #2]\n\t"
                "add %[w0], %[w0], #1\n\t"
                "str %[w0], [%[gpu], %[mn]]\n\t"
                // 3, 9, 12 or 16 words. Only a 4x4 has a tail word.
                "7:\n\t"
                "ldmia %[p]!, {%[c], %[w0], %[w1]}\n\t"
                "sub %[ti], %[ti], #3\n\t"
                "stmia %[rw]!, {%[c], %[w0], %[w1]}\n\t"
                "cmp %[ti], #3\n\t"
                "bhs 7b\n\t"
                "cmp %[ti], #0\n\t"
                "ldrne %[w1], [%[p]], #4\n\t"
                "strne %[w1], [%[rw]], #4\n\t"
                "movs %[pk], %[pk], lsr #8\n\t"
                "bne 2b\n\t"
                "b 1b\n\t"
                "9:\n\t"
                : [pk] "+&r"(packed), [p] "+&r"(p), [rc] "+&r"(rcp), [rw] "+&r"(rwp),
                  [c] "=&r"(c), [ti] "=&r"(ti), [w0] "=&r"(w0), [w1] "=&r"(w1),
                  [out] "+&r"(out)
                : [we] "r"(end), [tab] "r"(table), [gpu] "r"(this), [base] "r"(rw0),
                  [mn] "i"(offsetof(Gpu3D, mtxOpN)), [ml] "i"(offsetof(Gpu3D, mtxOps)),
                  [mode] "i"(offsetof(Gpu3D, matrixMode))
                : "cc", "memory");
#pragma GCC diagnostic pop
            stateN = out - stateLog;
        }
#endif
        if (!packed) {
            if (p == end) break;
            packed = *p++;
            if (!packed) continue; // (a command word of 0: nothing)
        }
        uint32_t c = packed & 0xFF, k = paramCounts[c], kind = skipEnt[c] >> 6;
        if ((uint32_t)(end - p) < k) break; // (its parameters are not all here)
        LZP((lzp.runCmdsKind++, lzpCaller == 0 ? lzp.runCmd[c]++ : 0));
        if (kind && GEOM_OPS - mtxOpN < GPU3D_BATCH / 2) break; // (runCommands' condition: the matrix log's room)
        uint32_t at = (uint32_t)(rwp - rw0);
        *rcp++ = (uint8_t)(c == REC_CMD_DL_REF ? 0 : c);
        if (k == 0) *rwp++ = 0;
        else for (uint32_t j = 0; j < k; j++) *rwp++ = *p++;
        packed >>= 8;
        if (kind == 0) continue;
        // a command with something to do at once: its entries counted as addEntry counts them, then runCommandsSkip's
        // part (the recording and the place in it as they are after the command)
        uint32_t q = runTab[c] >> 6, n = k ? k : 1;
        // geom-lazy: skipCommand's MTX_MODE and logged state commands (kind 1, 6; no queue) here, without the call
        if (!q && kind == 1) { matrixMode = rw0[at] & 0x00000003; continue; }
        if (!q && kind == 6) { if (stateN < GEOM_SLOG) stateLog[stateN++] = at << 16 | c; else stateFull = true; continue; }
        if (q == 1) { matrixQueue += n; gxStat |= BIT(14); }
        else if (q) { testQueue += n; gxStat |= BIT(0); }
        recNC[slot] = execC = (uint32_t)(rcp - rc0);
        recNW[slot] = execW = (uint32_t)(rwp - rw0);
        skipCommand(c, kind, at);
        if (state == GX_HALTED) break;
    }
    recNC[slot] = execC = (uint32_t)(rcp - rc0);
    recNW[slot] = execW = (uint32_t)(rwp - rw0);
    LZP((lzp.runCmds += (uint64_t)(rcp - rcStart), lzp.runWordsTaken += (uint64_t)(p - p0)));
    gxFifo = packed;
    // the drain's end (an empty FIFO: its status bits as they are; the CPU's FIFO-full halt cannot be on, the engine
    // was not halted; a SWAP_BUFFERS leaves it halted, as runCommandsSkip's batch end does)
    if (rcp != rcStart) batchEnd<true>(0, 0, 0, 0);
    (void)p0;
    return p;
}

// dec06-plat60: fused full-word CPU GXFIFO write (called directly by jit_tk_w_gxfifo).
// Eliminates the writeGxFifo -> writeGxFifoLazy -> lazyRun -> skipCommand chain for all
// common 1-param commands (kind 0, kind 1 MTX_MODE, kind 6 state commands) and multi-param gathering.
// (dec12-harvest: against writeGxFifo word for word in tests/suites/dl_cache passes 0 and 4)
extern "C" int nds_gx32; // (the A/B switch, defined with the cache's below)
extern "C" int nds_gxq;  // (geom-lazy: the stage's switch, the same place)
// geom-lazy: the JIT's flush (interp_glue.cpp gxq_jit_flush), given by gxqAttach: no link-time reference from the engine
// to the JIT (the unit suites that link the engine without it keep their sections collected)
static void (*gxqFlush)(uint32_t **p);

// ---- geom-lazy (DEVNOTES "geom-lazy"): the ARM9 JIT's GXFIFO word stage (gpu_3d.h gxqOpen) ----
// Exact because (1) nothing reads or changes the engine but its entry points, and each delivers the words held first;
// (2) delivered later they do what they did then: the engine's state is the same (nothing ran in between), the
// delivery reads no time (gxfast=2: GX_SCHEDULE only sets gxPending), IE bit 21 reads as then (0: the thunk's test,
// below), and GXFIFO DMA cannot have been armed in between (Dma::writeDmaCnt closes the stage first); (3) what they
// did to the machine was nothing: their GXFIFO interrupt (IF bit 21 already set, IE & IF zero: the thunk tests both
// at each word), their unhalt (the CPU was running), no GXFIFO DMA start (none armed: Dma::trigger returns) and no
// FIFO-full halt (the stage opens only with the FIFO empty and the engine not halted; 63 words make at most 252
// entries), so the delivery makes none (Interpreter::quietBegin). gxqClose takes them as writeGxFifo32Word takes them
// one at a time: a command's parameters gathered, the merged delivery in bulk (lazyRun) where a word at a time would
// have taken it (lazyClean, after an open run closed: none can be, the stage opens without one), the word path the rest
bool Gpu3D::gxqAttach(uint32_t **p, void (*flush)(uint32_t **p)) {
#ifdef GEOM_CHECK
    (void)p; (void)flush;
    return false;
#else
    if (gxFast != 2 || !nds_gxq) return false;
#ifndef GEOM_STANDALONE
    if (!gxqSeen) { gxqP = p; gxqFlush = flush; return false; } // (the plain thunk until the engine records: geomPlan)
#endif
    if (!gxqRaw && !(gxqRaw = static_cast<uint32_t *>(malloc(1024)))) return false;
    if (gxqOpen) gxqClose();
    gxqLive = 1;
    gxqCloseFar = [](Gpu3D *g) { g->gxqClose(); };
    gxqBuf = reinterpret_cast<uint32_t *>((reinterpret_cast<uintptr_t>(gxqRaw) + 511u) & ~uintptr_t(511)) + 65;
    gxqP = p;
    *p = gxqBuf + GXQ_N; // (closed: bit 8 clear)
    return true;
#endif
}

// The words held, delivered; the stage closed (the thunk's next word takes writeGxFifo32, which opens it again)
__attribute__((noinline)) void Gpu3D::gxqClose() {
    if (!gxqOpen) return; // (closed: the pointer is the full one, gxqBuf + GXQ_N)
    gxqOpen = 0;
    const uint32_t *const e = *gxqP, *w = gxqBuf;
    *gxqP = gxqBuf + GXQ_N;
    LZP(lzp.gxqCloses++);
    if (e <= w || e > gxqBuf + GXQ_N) return;
    LZP((lzp.gxqFlushes++, lzp.gxqWords += (uint64_t)(e - w)));
#ifndef GEOM_STANDALONE
    Interpreter::Quiet q;
    core->interpreter[0].quietBegin(q);
#endif
    do {
        uint32_t n = lazyPart;
        if (n) { // (writeGxFifo32Word's first case: a parameter of the command being gathered)
            lazyBuf[n++] = *w++;
            lazyPart = (uint8_t)n;
            if (n == lazyCount) lazyEnd(n);
            continue;
        }
        if ((geomFlags & GF_SKIP) && !dlOpenWords && lazyClean()) {
            const uint32_t *r = lazyRun(w, e);
            if (r != w) { w = r; continue; }
            uint32_t pc = paramCounts[gxFifo & 0xFF];
            if (gxFifo && pc > 1) { // (its multi-parameter command's first parameter: gathered)
                lazyBuf[0] = *w++;
                lazyCount = (uint8_t)pc;
                lazyPart = 1;
                gxPending = true;
                continue;
            }
        }
        writeGxFifo32Word(*w++);
    } while (w != e);
#ifndef GEOM_STANDALONE
    core->interpreter[0].quietEnd(q);
#endif
}

// Open where the next CPU words are a recorded stretch's, taken by the merged delivery or gathered (writeGxFifo32Word)
__attribute__((noinline)) void Gpu3D::gxqMaybeOpen() {
    if (gxqOpen || !gxqLive || !nds_gxq || dlOpenWords || fifo.count || state == GX_HALTED || !(gxStat & BIT(25)) ||
        !((geomFlags & GF_SKIP) && geomLazy && gxFast == 2 && nds_gx32))
        return;
#ifndef GEOM_STANDALONE
    if (core->dma[0].gxArmed()) return;
#endif
    *gxqP = gxqBuf;
    gxqOpen = 1;
    LZP(lzp.gxqOpens++);
}

// The CPU's word (jit_tk_w_gxfifo, the stage's thunk when it does not take it): the words held first, then this one,
// then the stage open again where it may be
void Gpu3D::writeGxFifo32(uint32_t v) {
    if (__builtin_expect(gxqOpen, 0)) gxqClose();
    writeGxFifo32Word(v);
    if (gxqLive) gxqMaybeOpen();
}

__attribute__((noinline)) void Gpu3D::writeGxFifo32Word(uint32_t v) {
    // A partial command was started in lazyClean. All observers, state saves
    // and other deliveries flush the gathering first. Keep the IRQ and status
    // update at the end of the complete command in lazyEnd.
    LZP((lzp.cpuWords++, (gxStat + 0x40000000u) >> 31 ? lzp.cpuWordsIrqMode++ : 0));
#if defined(GEOM_LZPROBE) && !defined(GEOM_STANDALONE)
    if ((core->interpreter[0].readIe(0) & BIT(21))) lzp.cpuWordsIe21++;
#endif
    if (lazyPart && nds_gx32) {
        LZP(lzp.w32Part++);
        PROF_FIFO_WORD();
        G3P(G3Probe::cpuWord(this, v));
        uint32_t n = lazyPart;
        lazyBuf[n++] = v;
        lazyPart = (uint8_t)n;
        if (n == lazyCount) lazyEnd(n);
        return;
    }
    if (!((geomFlags & GF_SKIP) && geomLazy && gxFast == 2) || !nds_gx32) { LZP(lzp.w32NotLazy++); writeGxFifo(0xFFFFFFFFu, v); return; }
    if (__builtin_expect(dlOpenWords, 0)) { LZP(lzp.w32Dl++); dlCloseOpen(); }
    PROF_FIFO_WORD();
    G3P(G3Probe::cpuWord(this, v));
    {
        if (lazyClean()) {
            uint32_t packed = gxFifo;
            if (packed == 0) {
                LZP(for (uint32_t q = v; q; q >>= 8) lzp.cpuCmd[q & 0xFF]++);
                if (paramCounts[v & 0xFF] != 0) { LZP(lzp.w32CmdWord++); gxFifo = v; return; }
                if (v == 0) { LZP(lzp.w32Nop++); return; } // NOP
            } else {
                uint32_t c = packed & 0xFF, pc = paramCounts[c];
                if (pc > 1) {
                    LZP(lzp.w32MultiStart++);
                    lazyBuf[0] = v;
                    lazyCount = (uint8_t)pc;
                    lazyPart = 1;
                    gxPending = true;
                    return;
                }
                uint32_t next = packed >> 8;
                if (pc == 1 && (next == 0 || paramCounts[next & 0xFF] != 0)) {
                    uint32_t slot = recIn, nc = recNC[slot], nw = recNW[slot];
                    uint32_t kind = skipEnt[c] >> 6;
                    if (nw < GEOM_REC_WORDS && nc < GEOM_REC_CMDS) {
                        if (kind == 0) {
                            recCmd[slot][nc] = (uint8_t)(c == REC_CMD_DL_REF ? 0 : c);
                            recWord[slot][nw] = v;
                            recNC[slot] = execC = nc + 1;
                            recNW[slot] = execW = nw + 1;
                            gxFifo = next;
                            LZP((lzp.w32K0++, (gxStat + 0x40000000u) >> 31 ? lzp.w32Irq++ : 0));
                            if ((gxStat + 0x40000000u) >> 31) GX_IRQ();
                            return;
                        }
                        if ((kind == 1 || kind == 6) && (GEOM_OPS - mtxOpN) >= GPU3D_BATCH / 2) {
                            recCmd[slot][nc] = (uint8_t)c;
                            recWord[slot][nw] = v;
                            recNC[slot] = execC = nc + 1;
                            recNW[slot] = execW = nw + 1;
                            gxFifo = next;
                            if (kind == 1) matrixMode = v & 0x00000003;
                            else if (stateN < GEOM_SLOG) stateLog[stateN++] = (nw << 16) | c;
                            else stateFull = true;
                            LZP((lzp.w32K16++, (gxStat + 0x40000000u) >> 31 ? lzp.w32Irq++ : 0));
                            if ((gxStat + 0x40000000u) >> 31) GX_IRQ();
                            return;
                        }
                    }
                }
            }
            LZP((lzp.w32Run++, lzpCaller = 1));
            const uint32_t *lzq = lazyRun(&v, &v + 1);
            LZP(lzpCaller = 0);
            if (lzq != &v) { LZP(lzp.w32RunTook++); return; }
        }
        else LZP(lzp.w32NotClean++);
        LZP(lzp.w32SkipOne++);
        skipOne(v);
        if (__builtin_expect(gxPending, 0)) gxDrainSkipWord();
    }
}

// One word written to GXFIFO while a stretch is recorded: true = taken here (the caller's code takes it otherwise)
__attribute__((noinline)) bool Gpu3D::writeGxFifoLazy(uint32_t v) {
    // dec05-geom round 2 (lazyRun's comment), the fast timing with the FIFO empty between two commands: a command
    // word waits for its parameters; a word that ends a command of kind 0 with one parameter is recorded and
    // done; the parameters of a command with more are gathered (lazyBuf: the engine's state stays as it is,
    // gxPending makes every reader and every other delivery put them in the FIFO first, lazyFlush) and the
    // command is delivered whole by lazyRun at its last one; anything else by lazyRun now
    if (lazyPart) {
        uint32_t n = lazyPart;
        lazyBuf[n++] = v;
        lazyPart = (uint8_t)n;
        if (n == paramCounts[gxFifo & 0xFF]) lazyEnd(n);
        return true;
    }
    if (lazyClean()) {
        uint32_t packed = gxFifo, c = packed & 0xFF, slot = recIn, nc = recNC[slot], nw = recNW[slot];
        if (packed == 0) {
            if (paramCounts[v & 0xFF] != 0) { gxFifo = v; return true; }
        }
        else if (paramCounts[c] > 1) {
            lazyBuf[0] = v;
            lazyCount = paramCounts[c];
            lazyPart = 1;
            gxPending = true;
            return true;
        }
        else if (lazyTab[c] == 1 && nw < GEOM_REC_WORDS && nc < GEOM_REC_CMDS) {
            uint32_t next = packed >> 8;
            if (next == 0 || paramCounts[next & 0xFF] != 0) {
                recCmd[slot][nc] = (uint8_t)c;
                recWord[slot][nw] = v;
                recNC[slot] = execC = nc + 1;
                recNW[slot] = execW = nw + 1;
                gxFifo = next;
                if ((gxStat + 0x40000000u) >> 31) GX_IRQ(); // (mode 1 or 2: batchEnd's, the FIFO empty)
                return true;
            }
        }
        if (lazyRun(&v, &v + 1) != &v) return true;
    }
    return false;
}

// The parameters writeGxFifo gathered (lazyBuf, lazyPart of them, the packed word's command not complete): into
// the FIFO as the words they are, by the code that takes a word when the merged delivery does not (the engine's
// state under them is still the one they came to: nothing has run since)
__attribute__((noinline)) void Gpu3D::lazyFlush() {
    uint32_t n = lazyPart;
    lazyPart = 0;
    gxPending = false;
    for (uint32_t i = 0; i < n; i++) skipOne(lazyBuf[i]);
}

// The last parameter of the command being gathered has come: the command delivered whole
__attribute__((noinline)) void Gpu3D::lazyEnd(uint32_t n) {
    lazyPart = 0;
    gxPending = false;
    // Matrix load, multiply, scale and translate have no stack, queue
    // or test effects. Keep lazyRun's capacity checks. A zero-parameter
    // command following in the same packed word must execute immediately.
    uint32_t c = gxFifo & 0xFF, next = gxFifo >> 8;
    uint32_t slot = recIn, nw = recNW[slot], nc = recNC[slot], reserve = 4 * n + 4;
    LZP(lzp.endCalls++);
    if (c - 0x16u <= 6u && (!next || paramCounts[next & 0xFF]) &&
        nw + reserve <= GEOM_REC_WORDS && nc + reserve <= GEOM_REC_CMDS &&
        GEOM_OPS - mtxOpN >= GPU3D_BATCH / 2 && nds_gx32 && nds_geomfold) {
        gxFifo = next;
        uint32_t *dst = recWord[slot] + nw;
        for (uint32_t i = 0; i < n; ++i) dst[i] = lazyBuf[i];
        recCmd[slot][nc] = (uint8_t)c;
        mtxOps[mtxOpN++] = (c - 0x10) | matrixMode << 4 | nw << 16;
        recNC[slot] = execC = nc + 1;
        recNW[slot] = execW = nw + n;
        LZP(lzp.endFold++);
        batchEnd<true>(0, 0, 0, 0);
        return;
    }
    LZP((lzp.endRun++, lzpCaller = 2));
    const uint32_t *lzq = lazyRun(lazyBuf, lazyBuf + n);
    LZP(lzpCaller = 0);
    if (lzq != lazyBuf + n) {
        LZP(lzp.endSkipRun++); // (no room in the recording or the matrix log: as before)
        skipRun(lazyBuf, n);
        if (__builtin_expect(gxPending, 0)) gxDrain();
    }
}

// skipRun's part of the merged delivery, at the top of its loop: *how = 0 (not the fast timing's merged delivery),
// 1 (it is, and a command is open or lazyRun took nothing: the code below takes words up to the command's end),
// 2 (something was done: a drain, or lazyRun took words up to the pointer returned)
__attribute__((noinline)) const uint32_t *Gpu3D::skipRunLazy(const uint32_t *p, const uint32_t *end, uint32_t *how) {
    *how = 0;
    if (!lazyFastOk()) return p;
    *how = 1;
    if (gxFifoCount == 0 && groupRem == 0) {
        if (gxPending) { gxDrain(); *how = 2; return p; }
        if (lazyClean()) {
            const uint32_t *q = lazyRun(p, end);
            if (q != p) { *how = 2; return q; }
        }
    }
    return p;
}

__attribute__((optimize("no-tree-loop-distribute-patterns"))) // (the word copies stay loops, not memcpy calls)
void Gpu3D::skipRun(const uint32_t *p, uint32_t n) {
    // geom3 step 2: GXFIFO words in skip mode, into the recording (its tail is the FIFO): NooDS's writeGxFifoSlow and
    // addEntry for every word in registers, a command at a time (its byte, its parameter words copied, a zero for one
    // without), but a packed state only a state file makes, a group a port write left open, a FIFO that would reach
    // the CPU halt, a recording without room (those: one word by writeGxFifoSlow, whose addEntry appends to the
    // recording too, or leaves skip mode). A pass takes at most room / 4 words (a word pushes at most 4 entries: the
    // halt is never reached inside it); its GXSTAT FIFO bits once from the last count (the count only grows); an idle
    // engine is started at the end when its first command is whole (the condition only grows true inside a run, and
    // nothing else happens in it). The common commands in assembler (SKIPRUN_ASM), from the packed word as it is
    // when no parameter of its current command came yet (the usual start: the CPU wrote the command word, a DMA
    // brings the parameters); the fields the pass does not change are read again at its end (no spills)
    const uint32_t *const end = p + n;
    LZP((lzp.skipRunCalls++, lzp.skipRunWords += n));
    if (__builtin_expect(lazyPart, 0)) lazyFlush(); // (round 2: parameters gathered by writeGxFifo come first)
    while (p != end) {
        if (__builtin_expect(!(geomFlags & GF_SKIP), 0)) { GX_BODY(writeGxFifoRun)(p, (uint32_t)(end - p)); return; }
        // dec05-geom round 2: between two commands the fast timing drains now and takes the run command by command
        // (lazyRun; a command left open by the run before gets its parameters below first)
        // (skipRunLazy: not part of this function, which the calculator build keeps in its hot stretch)
        // (review M3: only in the fast timing, as writeGxFifo's call: in the other it returns p with how = 0)
        bool lazy = false;
        if (geomLazy && gxFast == 2) {
            uint32_t how;
            p = skipRunLazy(p, end, &how);
            if (how == 2) continue;
            lazy = how != 0;
        }
        if (__builtin_expect(gxPending && fifo.count >= pipeSize + 192u, 0)) { gxDrain(); continue; }
        uint32_t packed = gxFifo, cnt = gxFifoCount, slot = recIn;
        uint32_t lim = (gxFast == 2 && gxPending) ? (pipeSize + 196u) : (pipeSize + 256u);
        int32_t room = (int32_t)(lim - fifo.count);
        uint32_t cmd = packed & 0xFF, pc = paramCounts[cmd];
        bool ok = cnt == 0 ? groupRem == 0 && (packed == 0 || pc != 0)
                           : cnt < pc && groupRem == pc - cnt && groupCmd == cmd;
        if (__builtin_expect(!ok || room < 4 || recNW[slot] + (uint32_t)room > GEOM_REC_WORDS ||
                             recNC[slot] + (uint32_t)room + 1 > GEOM_REC_CMDS, 0)) {
            writeGxFifoSlow(*p++);
            continue;
        }
        uint32_t words = (uint32_t)(end - p), wmax = (uint32_t)room >> 2;
        if (lazy && cnt && wmax > pc - cnt) wmax = pc - cnt; // (round 2: no further than the open command's end)
        const uint32_t *const wend = p + (words < wmax ? words : wmax);
        uint8_t *rcp = recCmd[slot] + recNC[slot];
        uint32_t *rwp = recWord[slot] + recNW[slot];
        uint32_t mq = 0, tq = 0, rem = 0;
        if (cnt) { // the rest of the parameters of a command some of whose came before (its group open)
            uint32_t q = runTab[cmd] >> 6;
            rem = pc - cnt;
            uint32_t avail = (uint32_t)(wend - p), k = rem < avail ? rem : avail;
            for (uint32_t j = 0; j < k; j++) rwp[j] = p[j];
            p += k;
            rwp += k;
            rem -= k;
            if (__builtin_expect(q, 0)) { if (q == 1) mq += k; else tq += k; }
            if (rem == 0) packed >>= 8;
        }
        if (rem == 0) for (;;) {
#if defined(__arm__) && !defined(GEOM_SKIP_C)
            {
                uint32_t c, ti, w0, w1;
                __asm__ volatile(SKIPRUN_ASM "9:\n\t"
                    : [pk] "+r"(packed), [p] "+r"(p), [rc] "+r"(rcp), [rw] "+r"(rwp),
                      [c] "=&r"(c), [ti] "=&r"(ti), [w0] "=&r"(w0), [w1] "=&r"(w1)
                    : [we] "r"(wend), [tab] "r"(runTab)
                    : "cc", "memory");
            }
#endif
            // packed: the rest of a command word (its bottom the next command) or 0: the next word is one
            if (!packed) {
                if (p == wend) break;
                packed = *p++;
                if (!packed) continue; // (a command word of 0: nothing)
            }
            uint32_t c = packed & 0xFF, ti = runTab[c], k = ti & 63;
            *rcp++ = (uint8_t)c;
            if (k == 0) { // a command without parameters: an entry (its group) now, word 0
                *rwp++ = 0;
                mq += ti >> 6; // (MTX_PUSH)
                packed >>= 8;
                continue;
            }
            cmd = c;
            pc = k;
            uint32_t avail = (uint32_t)(wend - p), m = k < avail ? k : avail;
            if (m == 0) { rcp--; rem = k; break; } // (none of its parameters in this pass: no group yet)
            for (uint32_t j = 0; j < m; j++) rwp[j] = p[j];
            p += m;
            rwp += m;
            if (__builtin_expect(ti >> 6, 0)) { if ((ti >> 6) == 1) mq += m; else tq += m; } // (MTX_POP, the tests)
            if (m < k) { rem = k - m; break; }
            packed >>= 8;
        }
        // the pass's end: the fields as they were at its start, read again
        uint32_t nw = recNW[slot], size0 = fifo.count, pipe0 = pipeSize;
        uint32_t pushed = (uint32_t)(rwp - recWord[slot]) - nw, size = size0 + pushed;
        fifo.count = size;
        gxFifo = packed;
        if (packed) {
            gxFifoCount = (uint8_t)(pc - rem);
            groupRem = rem != pc ? (uint8_t)rem : 0;
            groupCmd = (uint8_t)cmd;
        }
        else gxFifoCount = groupRem = 0;
        recNC[slot] = (uint32_t)(rcp - recCmd[slot]);
        recNW[slot] = nw + pushed;
        if (pushed) {
            uint32_t stat = gxStat, pipe = pipe0;
            uint32_t toPipe = size0 == pipe0 ? 4 - pipe0 : 0; // (pushes into the pipe while no entry is beyond it)
            uint32_t intoPipe = pushed < toPipe ? pushed : toPipe;
            if (intoPipe) { pipe += intoPipe; pipeSize = pipe; stat |= BIT(27); }
            if (pushed > intoPipe) {
                uint32_t queued = size - pipe;
                stat = (stat & ~(0x01FF0000 | BIT(26))) | (queued << 16);
                if (queued >= 128) stat &= ~BIT(25);
            }
            if (__builtin_expect(mq | tq, 0)) {
                if (mq) { matrixQueue += mq; stat |= BIT(14); }
                if (tq) { testQueue += tq; stat |= BIT(0); }
            }
            gxStat = stat;
            if (state == GX_IDLE && size >= paramCounts[recCmd[slot][execC]]) {
                GX_SCHEDULE(2); // (addEntry's start of an idle engine)
                state = GX_RUNNING;
            }
        }
    }
    if (__builtin_expect(gxPending, 0) && gxNeedDrain()) gxDrain();
}

#ifdef GEOM_CHECK
Entry Gpu3D::fifoAt(uint32_t i) {
    if (!(geomFlags & GF_SKIP)) return fifo[i];
    uint32_t g = execC, wp = execW;
    for (;;) {
        uint8_t c = recCmd[recIn][g++];
        uint32_t pc = paramCounts[c], k = pc > 1 ? pc : 1;
        if (i < k) return Entry(c, recWord[recIn][wp + i]);
        i -= k;
        wp += k;
    }
}
#endif

void Gpu3D::geomPlan(uint32_t need) {
    if (__builtin_expect(gxqOpen, 0)) gxqClose(); // (geom-lazy: the stage's words first)
#ifndef GEOM_STANDALONE
    // geom-lazy: the engine has recorded and a GXFIFO site has a plain thunk: the ARM9's translations made again once
    // (outside the run: the plan comes before each nds_core_run), the sites' thunks then the stage's (gxqAttach)
    if (__builtin_expect(gxqSeen == 1, 0) && gxqP && !gxqLive && gxqFlush) { gxqSeen = 2; gxqFlush(gxqP); }
#endif
    // The frame about to run is F; the stretch being built is swapped at the end of frame S, at the earliest F, as
    // the game's last swap period L has it, and shown from S + 1 to S + L. Skipped when none of those frames shows
    // the 3D; built otherwise (a wrong guess costs a replay, never a picture: the rasteriser builds what it reads)
    uint32_t f = ++planFrame;
    bool skip = false;
    if (geomAuto) {
        uint32_t l = swapPeriod, sw = lastSwapFrame + l;
        if ((int32_t)(sw - f) < 0) sw = f;
        uint32_t k = sw + 1 - f; // 1 .. 9
        skip = !((need >> k) & ((1u << l) - 1));
    }
    // dec05-geom round 2 (lazyOn: geomLazy and its policy): every stretch is recorded; the plan only says, at the swap, whether it is built
    // there (swapBuffers) or left to whoever reads its lists. A stretch that had to be built before its swap (a state
    // save, a full recording) is recorded again from here; not before the game's first swap (a game without 3D
    // takes no recording)
    planSkip = skip;
    if (lazyOn()) {
        lazyBuilds = 0;
        if (!(geomFlags & GF_SKIP) && skipStats.swaps) { PROF_SCOPE(PB_GEOM); setSkip(true); }
        return;
    }
    if (!geomAuto) return;
    PROF_SCOPE(PB_GEOM); // (a snapshot when a stretch starts skipped, a replay when the plan builds it after all)
    setSkip(skip);
}

// review F1: what readGxStat, readPosResult and readVecResult do when a run is open or words wait (gpu_3d.h:339): out
// of line, so the JIT's read thunks that inline them keep one test (their size moved MKDS's hot stretch)
__attribute__((noinline)) void Gpu3D::readSettle() {
    LZP(lzp.settles++);
    bool q = gxqOpen; // (geom-lazy: the stage's words first, and the stage open again after, where it may be)
    if (q) gxqClose();
    if (dlOpenWords) dlCloseOpen();
    if (gxPending) gxDrain();
    if (q) gxqMaybeOpen();
}

#ifdef GEOM_CHECK
// The dual run's entry points (geom_check.cpp compares): the oracle first, then this engine, then the comparison
void Gpu3D::saveState(FILE *file) { saveStateBody(file); }

void Gpu3D::loadState(FILE *file) {
    long at = ftell(file);
    loadStateBody(file);
    long end = ftell(file);
    fseek(file, at, SEEK_SET);
    ref->loadState(file);
    fseek(file, end, SEEK_SET);
    geomCheckPre();
    geomCompare("loadState", true);
}

void Gpu3D::runCommands() {
    geomRec(GREC_RUN, 0, 0);
    geomCheckPre();
    ref->runCommands();
    runCommandsBody();
    geomCompare("runCommands", false);
}

void Gpu3D::swapBuffers() {
    geomRec(GREC_SWAP, 0, 0);
    geomCheckPre();
    ref->swapBuffers();
    swapBuffersBody();
    geomCheckStats.swaps++;
    geomCheckStats.vertices += vertexCountOut;
    geomCheckStats.polygons += polygonCountOut;
    static const bool perSwap = getenv("GEOM_CHECK_SWAPS") != nullptr;
    static uint64_t lastSubmitted = 0;
    if (perSwap) {
        printf("geomswap %llu vertices %u polygons %u submitted %llu\n", (unsigned long long)geomCheckStats.swaps,
               vertexCountOut, polygonCountOut, (unsigned long long)(geomCheckStats.submitted - lastSubmitted));
        lastSubmitted = geomCheckStats.submitted;
    }
    geomCompare("swapBuffers", true);
    geomDumpSwap();
}

void Gpu3D::writeGxFifo(uint32_t mask, uint32_t value) {
    geomRec(GREC_GXFIFO, mask, value);
    geomCheckPre();
    ref->writeGxFifo(mask, value);
    writeGxFifoBody(mask, value);
    geomCompare("writeGxFifo", false);
}

// gx1: the run is recorded as n GXFIFO writes (the replay bench and its dumps are unchanged), the oracle takes them
// one by one, this engine in one call; then the usual comparison plus every FIFO entry the run can have added
void Gpu3D::writeGxFifoRun(const uint32_t *words, uint32_t n) {
    for (uint32_t i = 0; i < n; i++) geomRec(GREC_GXFIFO, ~0u, words[i]);
    geomCheckPre();
    uint32_t before = fifo.size();
    for (uint32_t i = 0; i < n; i++) ref->writeGxFifo(~0u, words[i]);
    writeGxFifoRunBody(words, n);
    geomCompare("writeGxFifoRun", false);
    geomCompareFifoFrom(before, "writeGxFifoRun");
}

void Gpu3D::writeGxStat(uint32_t mask, uint32_t value) {
    geomRec(GREC_GXSTAT, mask, value);
    geomCheckPre();
    ref->writeGxStat(mask, value);
    writeGxStatBody(mask, value);
    geomCompare("writeGxStat", false);
}

uint32_t Gpu3D::readGxStat() { if (dlOpenWords) dlCloseOpen(); geomRec(GREC_RD_GXSTAT, 0, gxStat); geomCheckRead("GXSTAT", gxStat, ref->gxStat); return gxStat; }
uint32_t Gpu3D::readPosResult(int index) {
    if (dlOpenWords) dlCloseOpen();
    geomRec(GREC_RD_POS, index, posResult[index]);
    geomCheckRead("POS_RESULT", posResult[index], ref->posResult[index]);
    return posResult[index];
}
uint32_t Gpu3D::readVecResult(int index) {
    if (dlOpenWords) dlCloseOpen();
    geomRec(GREC_RD_VEC, index, (uint32_t)vecResult[index]);
    geomCheckRead("VEC_RESULT", vecResult[index], ref->vecResult[index]);
    return vecResult[index];
}
uint32_t Gpu3D::readRamCount() { uint32_t v = readRamCountBody(); geomRec(GREC_RD_RAMCOUNT, 0, v); geomCheckRead("RAM_COUNT", v, ref->readRamCount()); return v; }
uint32_t Gpu3D::readClipMtxResult(int index) {
    uint32_t v = readClipMtxResultBody(index);
    geomRec(GREC_RD_CLIPMTX, index, v);
    geomCheckRead("CLIPMTX_RESULT", v, ref->readClipMtxResult(index));
    return v;
}
uint32_t Gpu3D::readVecMtxResult(int index) {
    uint32_t v = readVecMtxResultBody(index);
    geomRec(GREC_RD_VECMTX, index, v);
    geomCheckRead("VECMTX_RESULT", v, ref->readVecMtxResult(index));
    return v;
}
#endif

// ---- dec06-plat60: static Main-RAM DMA3 display-list cache + sub-chunk AABB frustum culling ----
extern "C" { int nds_gxq = 1; } // geom-lazy (headless gxq=0|1): the GXFIFO word stage (gxqAttach, read when a thunk is made)
extern "C" { int nds_dlcache = 1, nds_dlcull = 1, nds_gx32 = 1, nds_dlcoal = 1, nds_dlwatch = 1; uint32_t nds_dl_opens, nds_dl_extends, nds_dl_culled, nds_dl_cchunks, nds_dl_nomem; } // dec12 dlport A/B switches
extern "C" { int nds_dlretry = 1, nds_dlquads = 1, nds_dlreclaim = 1; }
// One last invalidation per 4 KiB Main RAM page, following the hash.
static constexpr size_t DL_AGES = Gpu3D::DL_AGES;
// The optional compiled runs live at the end of the display-list arena.
// They share its invalidation rules: a recording can still reference a
// retired entry until dlReset, which retires the entire bank at once.
Gpu3D::DlQuadBank *Gpu3D::quadBank() {
    static_assert(sizeof(DlQuad) == 32, "compiled quad size");
    static_assert((DL_HASH_N * sizeof(uint16_t) + DL_AGES) % alignof(DlQuadBank) == 0, "quad bank alignment");
    return reinterpret_cast<DlQuadBank *>(dlHash + DL_HASH_N + DL_AGES / sizeof(uint16_t));
}
bool Gpu3D::dlAlloc() {
    if (dlArena) return true;
    if (dlAllocFail) return false;
    size_t szEntries = (size_t)DL_MAX_ENTRIES * sizeof(DlEntry);
    size_t szChunks = (size_t)DL_MAX_CHUNKS * sizeof(DlChunk);
    size_t szCmds = (size_t)DL_CMD_ARENA + 16;
    size_t szWords = (size_t)DL_WORD_ARENA * sizeof(uint32_t);
    size_t szHash = (size_t)DL_HASH_N * sizeof(uint16_t) + DL_AGES;
    static_assert(dlHeapBytes() % 4 == 0, "the parts below, each rounded up to 16 bytes, and the quad bank");
    dlArena = malloc(dlHeapBytes());
    if (!dlArena) { dlAllocFail = true; nds_dl_nomem++; return false; }
    uint8_t *p = static_cast<uint8_t *>(dlArena);
    dlEntries = reinterpret_cast<DlEntry *>(p); p += ((szEntries + 15) & ~15u);
    dlChunks = reinterpret_cast<DlChunk *>(p); p += ((szChunks + 15) & ~15u);
    dlCmds = p; p += ((szCmds + 15) & ~15u);
    dlWords = reinterpret_cast<uint32_t *>(p); p += szWords;
    dlHash = reinterpret_cast<uint16_t *>(p);
    memset(dlHash, 0, szHash);
    quadBank()->used = 0;
    quadBank()->exhausted = false;
    dlN = dlChunkUsed = dlCmdUsed = dlWordUsed = 0;
    return true;
}

void Gpu3D::dlReset() {
#ifdef V35_LIVE
    live35::bank = nullptr;
#endif
    dlOpenWords = 0;
    if (!dlArena) return;
#if defined(NDS_CPU_BLOCK) && !defined(GEOM_STANDALONE)
    blk_dl_clear_pages(core);
#endif
    memset(dlHash, 0, (size_t)DL_HASH_N * sizeof(uint16_t) + DL_AGES);
    memset(dlSkipPages, 0, sizeof(dlSkipPages));
    quadBank()->used = 0;
    quadBank()->exhausted = false;
    dlN = dlChunkUsed = dlCmdUsed = dlWordUsed = 0;
    recHasDlRef[0] = recHasDlRef[1] = false;
}

extern "C" int nds_dlwatch;
void Gpu3D::invalidateDlPage(uint32_t memPage) {
#if defined(NDS_CPU_BLOCK) && !defined(GEOM_STANDALONE)
    // dec12-harvest: a store into the open run (DMAs whose words dlCloseOpen has not read yet). The block interpreter's
    // hook runs before the store (Memory::write): closing the run here reads the words the DMAs read. plat60 read
    // them at the close only, after whatever the CPU had stored there since (a game that fills the next list in the
    // buffer it has just sent would have had the new list cached for the old one's DMA, and drawn).
    if (dlOpenWords && nds_dlwatch) {
        const uint8_t *base = reinterpret_cast<const uint8_t *>(&core->memory);
        uint32_t p0 = (uint32_t)((reinterpret_cast<const uint8_t *>(dlOpenPtr) - base) >> 12);
        uint32_t p1 = (uint32_t)((reinterpret_cast<const uint8_t *>(dlOpenPtr + dlOpenWords - 1) - base) >> 12);
        if (memPage >= p0 && memPage <= p1) { dlWatchCloses++; LZP(lzp.dlWatchClose++); dlCloseOpen(); }
    }
#endif
    if (!dlArena || dlN == 0) return;
#if !defined(GEOM_STANDALONE)
    uint32_t ramP0 = (uint32_t)((core->memory.mainRamBase() - reinterpret_cast<const uint8_t *>(&core->memory)) >> 12);
    if (memPage >= ramP0 && memPage < ramP0 + 1024u) {
        uint32_t rp = memPage - ramP0;
        // A bulk upload can replace a whole region with new static meshes.
        // Retire a page only if it loses two watches within eight frames.
        // Stamp wrap can affect admission only. All writes invalidate below.
        uint16_t &last = dlHash[DL_HASH_N + rp];
        if (!nds_dlretry || (last && (uint16_t)(planFrame - last) <= 8))
            dlSkipPages[rp >> 5] |= 1u << (rp & 31);
        last = (uint16_t)planFrame;
    }
#endif
    // Remove any hash entries overlapping memPage (leave unpacked arena intact for any in-flight recCmd!)
    for (uint32_t s = 0; s < DL_HASH_N; s++) {
        uint16_t v = dlHash[s];
        if (v == 0 || v == 0xFFFFu) continue;
        DlEntry *e = &dlEntries[v - 1];
        if (memPage >= e->page0 && memPage <= e->page1) {
            dlHash[s] = 0xFFFFu;
        }
    }
}

// The frustum bound assumes all three input coordinates fit in int16_t.
// VTX_DIFF can walk beyond that range, so check whole lists and chunks.
// Half-open at the positive end so each accepted bound and exit position fits
// in int16_t. A VTX_DIFF that reaches +32768 goes through the ordinary replay.
static const int32_t DL_BOX_LIM = 0x8000;
// Returns: 1 = cached pure-mesh DL, 0 = rejected (non-cacheable cmds), -1 = arena full
int Gpu3D::dlBuild(DlEntry *e, uint32_t srcAddr, uint32_t initPacked, const uint32_t *words, uint32_t nWords) {
    const uint32_t *p = words;
    const uint32_t *const end = words + nWords;
    uint32_t packed = initPacked;
    uint32_t cmdStart = dlCmdUsed, wordStart = dlWordUsed;
    uint32_t nc = 0, nw = 0;

    int32_t vx = 0, vy = 0, vz = 0;
    int32_t minX = 0x7FFFFFFF, maxX = -0x7FFFFFFF;
    int32_t minY = 0x7FFFFFFF, maxY = -0x7FFFFFFF;
    int32_t minZ = 0x7FFFFFFF, maxZ = -0x7FFFFFFF;
    uint8_t haveXYZ = 0;
    bool aabbOk = true, hasBegin = false, hasVertex = false, hasTexMode3 = false, hasState = false;

    int32_t idxLastBegin = -1;
    uint32_t lastBeginType = 0, vtxAfterLastBegin = 0, nVtxAll = 0;
    bool shortStrip = false; // (a BEGIN_VTXS's vertices, or those before the first: 1 to a polygon's count less one)

    uint32_t chunkStart = dlChunkUsed;
    uint32_t nCh = 0;
    bool chunkOverflow = false;
    uint32_t chCmdStart = 0, chWordStart = 0;
    int32_t cMinX = 0x7FFFFFFF, cMaxX = -0x7FFFFFFF;
    int32_t cMinY = 0x7FFFFFFF, cMaxY = -0x7FFFFFFF;
    int32_t cMinZ = 0x7FFFFFFF, cMaxZ = -0x7FFFFFFF;
    bool cAabbOk = true, cHasBegin = false, cHasMat = false, cTexMode3 = false;
    uint16_t cVtx = 0;
    bool cMidPoly = false;

    // Track only writes within this range. A chunk with no TEXCOORD or colour
    // inherits the current one, even when the preceding chunk was drawn.
    int32_t lastColor = -1, lastTex = -1;
    uint32_t colorWord = 0, texWord = 0;
    bool normal = false;
    auto makeExit = [&](uint32_t start, bool begin) {
        DlExit x = {};
        x.flags = DLE_VALID;
        x.x = (int16_t)vx; x.y = (int16_t)vy; x.z = (int16_t)vz;
        if (begin) { x.flags |= DLE_BEGIN; x.begin = (uint8_t)lastBeginType; }
        if (lastColor >= (int32_t)start) {
            x.flags |= normal ? DLE_NORMAL : DLE_COLOR;
            x.color = colorWord;
        }
        if (lastTex >= (int32_t)start) { x.flags |= DLE_TEX; x.tex = texWord; }
        return x;
    };

    auto flushChunk = [&](uint32_t endCmd, uint32_t endWord) {
        if (endCmd <= chCmdStart) return;
        if (chunkStart + nCh >= DL_MAX_CHUNKS) { chunkOverflow = true; return; }
        DlChunk *ch = &dlChunks[chunkStart + nCh++];
        ch->quad = 0;
        ch->cmdOff = chCmdStart;
        ch->cmdEnd = endCmd;
        ch->wordOff = chWordStart;
        ch->nVtx = cVtx;
        bool okBox = cAabbOk && cVtx >= 6 &&
                     (!cMidPoly || (lastBeginType == 0 ? (cVtx % 3) == 0 : (cVtx & 3) == 0)) &&
                     cMinX >= -DL_BOX_LIM && cMaxX < DL_BOX_LIM &&
                     cMinY >= -DL_BOX_LIM && cMaxY < DL_BOX_LIM &&
                     cMinZ >= -DL_BOX_LIM && cMaxZ < DL_BOX_LIM;
        ch->exit.flags = 0;
        if (okBox) {
            ch->minX = cMinX; ch->maxX = cMaxX;
            ch->minY = cMinY; ch->maxY = cMaxY;
            ch->minZ = cMinZ; ch->maxZ = cMaxZ;
            // A BEGIN always starts a new chunk. A chunk with material
            // commands is replayed, even when its enclosing list is valid.
            if (!cHasMat) ch->exit = makeExit(chCmdStart, cHasBegin);
        }
        ch->flags = (okBox ? DLC_F_AABB : 0) |
                    (cHasBegin ? DLC_F_BEGIN : 0) |
                    (cHasMat ? DLC_F_MAT : 0) |
                    (cTexMode3 ? DLC_F_TEXMODE3 : 0) |
                    (cMidPoly ? DLC_F_MIDPOLY : 0);
        chCmdStart = endCmd;
        chWordStart = endWord;
        cMinX = cMinY = cMinZ = 0x7FFFFFFF;
        cMaxX = cMaxY = cMaxZ = -0x7FFFFFFF;
        cAabbOk = true; cHasBegin = false; cHasMat = false; cTexMode3 = false;
        cVtx = 0; cMidPoly = false;
    };

    while (packed != 0 || p < end) {
        if (!packed) {
            packed = *p++;
            if (!packed) continue;
        }
        uint32_t cmd = packed & 0xFF;
        if (cmd == 0) { packed >>= 8; continue; } // NOP
        // Pure-mesh allowlist (zero matrix-stack / GXSTAT / swap / test / light / viewport side effects)
        bool ok = (cmd >= 0x20 && cmd <= 0x2B) || cmd == 0x30 || cmd == 0x31 || cmd == 0x40 || cmd == 0x41;
        if (!ok) return 0;
        hasState |= (skipEnt[cmd] >> 6) == 6;
        uint32_t pc = paramCounts[cmd];
        if ((uint32_t)(end - p) < pc) {
            if (p == end) break; // clean boundary: leave remaining packed word in gxFifo!
            return 0; // partial params split across DMA boundary
        }
        packed >>= 8;
        uint32_t wStep = pc > 1 ? pc : 1;
        if (cmdStart + nc + 1 > DL_CMD_ARENA || wordStart + nw + wStep > DL_WORD_ARENA) return -1;

        if (cmd == 0x40 && nc > chCmdStart) flushChunk(nc, nw);

        uint32_t ci = nc;
        dlCmds[cmdStart + nc++] = (uint8_t)cmd;
        uint32_t w0 = 0, w1 = 0;
        if (pc == 0) {
            dlWords[wordStart + nw++] = 0;
        } else if (pc == 1) {
            w0 = *p++;
            dlWords[wordStart + nw++] = w0;
        } else {
            w0 = *p++;
            w1 = *p++;
            dlWords[wordStart + nw++] = w0;
            dlWords[wordStart + nw++] = w1;
            for (uint32_t j = 2; j < pc; j++) dlWords[wordStart + nw++] = *p++;
        }

        switch (cmd) {
            case 0x20: case 0x21:
                lastColor = (int32_t)ci; colorWord = w0; normal = cmd == 0x21;
                break;
            case 0x22:
                lastTex = (int32_t)ci; texWord = w0;
                break;
            case 0x29: case 0x2B: case 0x30: case 0x31: cHasMat = true; break;
            case 0x2A:
                cHasMat = true;
                if ((w0 >> 30) == 3) { hasTexMode3 = true; cTexMode3 = true; }
                break;
            case 0x40:
                if (vtxAfterLastBegin && vtxAfterLastBegin < (idxLastBegin >= 0 ? 3 + (lastBeginType & 1) : 4u)) shortStrip = true;
                if (!hasVertex) hasBegin = true;
                idxLastBegin = (int32_t)ci;
                lastBeginType = w0 & 3u;
                vtxAfterLastBegin = 0;
                cHasBegin = true;
                break;
            case 0x41:
                flushChunk(nc, nw);
                break;
            case 0x23: // VTX_16
                vx = (int16_t)(w0 & 0xFFFF); vy = (int16_t)(w0 >> 16); vz = (int16_t)(w1 & 0xFFFF);
                haveXYZ = 7;
                goto vtx_done;
            case 0x24: // VTX_10
                vx = (int16_t)((w0 & 0x000003FF) << 6);
                vy = (int16_t)((w0 & 0x000FFC00) >> 4);
                vz = (int16_t)((w0 & 0x3FF00000) >> 14);
                haveXYZ = 7;
                goto vtx_done;
            case 0x25: // VTX_XY
                vx = (int16_t)(w0 & 0xFFFF); vy = (int16_t)(w0 >> 16);
                haveXYZ |= 3;
                goto vtx_done;
            case 0x26: // VTX_XZ
                vx = (int16_t)(w0 & 0xFFFF); vz = (int16_t)(w0 >> 16);
                haveXYZ |= 5;
                goto vtx_done;
            case 0x27: // VTX_YZ
                vy = (int16_t)(w0 & 0xFFFF); vz = (int16_t)(w0 >> 16);
                haveXYZ |= 6;
                goto vtx_done;
            case 0x28: // VTX_DIFF
                vx += ((int16_t)((w0 & 0x000003FF) << 6) / 8) >> 3;
                vy += ((int16_t)((w0 & 0x000FFC00) >> 4) / 8) >> 3;
                vz += ((int16_t)((w0 & 0x3FF00000) >> 14) / 8) >> 3;
            vtx_done:
                hasVertex = true;
                vtxAfterLastBegin++;
                nVtxAll++;
                cVtx++;
                if (haveXYZ != 7) {
                    aabbOk = false;
                    cAabbOk = false;
                } else {
                    if (vx < minX) minX = vx;
                    if (vx > maxX) maxX = vx;
                    if (vy < minY) minY = vy;
                    if (vy > maxY) maxY = vy;
                    if (vz < minZ) minZ = vz;
                    if (vz > maxZ) maxZ = vz;
                    if (vx < cMinX) cMinX = vx;
                    if (vx > cMaxX) cMaxX = vx;
                    if (vy < cMinY) cMinY = vy;
                    if (vy > cMaxY) cMaxY = vy;
                    if (vz < cMinZ) cMinZ = vz;
                    if (vz > cMaxZ) cMaxZ = vz;
                }
                // Split large separate-triangle (type 0: 12 vtx = 4 tris) or separate-quad (type 1: 16 vtx = 4 quads)
                // batches into independent polygon-boundary sub-chunks so off-screen regions cull in O(1)!
                if (idxLastBegin >= 0 && (cHasBegin || cMidPoly) && !cHasMat && !cTexMode3 &&
                    ((lastBeginType == 0 && cVtx == 24) || (lastBeginType == 1 && cVtx == 32))) {
                    flushChunk(nc, nw);
                    cMidPoly = true;
                }
                break;
            default: break;
        }
    }
    flushChunk(nc, nw);

    if (vtxAfterLastBegin && vtxAfterLastBegin < (idxLastBegin >= 0 ? 3 + (lastBeginType & 1) : 4u)) shortStrip = true;
    bool endsStrip = false;
    if (idxLastBegin >= 0) {
        if (lastBeginType >= 2) endsStrip = true;
        else if (lastBeginType == 0 && (vtxAfterLastBegin % 3) != 0) endsStrip = true;
        else if (lastBeginType == 1 && (vtxAfterLastBegin & 3) != 0) endsStrip = true;
    } else if (hasVertex) {
        endsStrip = true;
    }

    // Check coordinate bounds for safe non-overflowing AABB test
    if (!hasVertex || minX < -DL_BOX_LIM || maxX >= DL_BOX_LIM || minY < -DL_BOX_LIM || maxY >= DL_BOX_LIM || minZ < -DL_BOX_LIM || maxZ >= DL_BOX_LIM)
        aabbOk = false;

    e->srcAddr = srcAddr;
    e->nWords = nWords;
    e->initPacked = initPacked;
    e->endPacked = packed;
    e->cmdOff = cmdStart;
    e->nCmds = nc;
    e->wordOff = wordStart;
    e->nWordsUnp = nw;
    if (!chunkOverflow && nCh > 1) {
        e->chunkOff = (uint16_t)chunkStart;
        e->nChunks = (uint16_t)nCh;
        dlChunkUsed = chunkStart + nCh;
    } else {
        e->chunkOff = 0;
        e->nChunks = 0;
    }
    e->exit.flags = 0;
    if (aabbOk) {
        e->minX = minX; e->maxX = maxX;
        e->minY = minY; e->maxY = maxY;
        e->minZ = minZ; e->maxZ = maxZ;
        if (!hasState && idxLastBegin <= 0) e->exit = makeExit(0, hasBegin);
    }
    e->shortStrip = shortStrip;
    e->nVtx = (uint16_t)(nVtxAll < 0xFFFFu ? nVtxAll : 0xFFFFu); // (DL_WORD_ARENA words: at most 49152)
    e->flags = DL_F_VALID |
               (aabbOk ? DL_F_AABB : 0) |
               (hasBegin ? DL_F_BEGIN : 0) |
               (hasVertex ? DL_F_VERTEX : 0) |
               (endsStrip ? DL_F_ENDS_STRIP : 0) |
               (hasTexMode3 ? DL_F_TEXMODE3 : 0) |
               (hasState ? DL_F_STATE : 0);

    dlCmdUsed = cmdStart + nc;
    dlWordUsed = wordStart + nw;
    // Keep 4 trailing zero bytes past active cmd arena for skimStream safety
    dlCmds[dlCmdUsed] = 0;
    return 1;
}

void Gpu3D::dlCloseOpen() {
    uint32_t nWords = dlOpenWords;
    if (!nWords) return;
    uint32_t keyAddr = dlOpenSrc;
    uint32_t initPk = dlOpenInitPk;
    const uint32_t *words = dlOpenPtr;
    uint32_t slot = recIn;
    uint32_t openIdx = dlOpenSlotIdx;
    dlOpenWords = 0;
    LZP((lzp.dlClose++, lzp.dlCloseWords += nWords));

    // A full arena can miss on the same tail forever when each recording
    // starts with a cache hit. Retry before the first reference of a later
    // recording. The open run has closed, and dlBuild will rearm its watch.
    if (nds_dlreclaim && dlArena && !recHasDlRef[0] && !recHasDlRef[1] && quadBank()->exhausted)
        dlReset();

    // Skip dynamic Main-RAM scratch pages that were previously written to
    bool skipPage = false;
    uint32_t rp0 = keyAddr >> 12, rp1 = (keyAddr + (nWords << 2) - 1) >> 12;
    for (uint32_t rp = rp0; rp <= rp1; rp++) {
        if ((dlSkipPages[rp >> 5] >> (rp & 31)) & 1u) { skipPage = true; break; }
    }

    uint32_t foundId = 0xFFFFFFFFu;
    if (!skipPage && (dlArena || dlAlloc())) {
        uint32_t h = (((keyAddr >> 2) * 2654435761u) ^ nWords ^ (initPk * 1597334677u)) & (DL_HASH_N - 1);
        uint32_t firstTomb = DL_HASH_N;
        for (uint32_t probe = 0; probe < DL_HASH_N; probe++) {
            uint32_t s = (h + probe) & (DL_HASH_N - 1);
            uint16_t v = dlHash[s];
            if (v == 0) {
                if (firstTomb == DL_HASH_N) firstTomb = s;
                break;
            }
            if (v == 0xFFFFu) {
                if (firstTomb == DL_HASH_N) firstTomb = s;
                continue;
            }
            DlEntry *e = &dlEntries[v - 1];
            if (e->srcAddr == keyAddr && e->nWords == nWords && e->initPacked == initPk) {
                foundId = v - 1;
                break;
            }
        }
        if (foundId == 0xFFFFFFFFu) {
            if (dlN >= DL_MAX_ENTRIES || firstTomb == DL_HASH_N) {
                if (!recHasDlRef[0] && !recHasDlRef[1]) {
                    dlReset();
                    firstTomb = h;
                } else quadBank()->exhausted = true;
            }
            if (dlN < DL_MAX_ENTRIES && firstTomb != DL_HASH_N) {
                DlEntry *e = &dlEntries[dlN];
                int res = dlBuild(e, keyAddr, initPk, words, nWords);
                if (res < 0 && !recHasDlRef[0] && !recHasDlRef[1]) {
                    dlReset();
                    firstTomb = h;
                    e = &dlEntries[0];
                    res = dlBuild(e, keyAddr, initPk, words, nWords);
                }
                // At most four entries per packed word, plus the initial group.
                // Avoid flushing repeatedly for an oversized single mesh.
                if (res < 0 && nWords <= (DL_WORD_ARENA - 4) / 4)
                    quadBank()->exhausted = true;
                if (res >= 0) {
                    LZP(res ? lzp.dlBuilt++ : 0);
                    if (res == 0) {
                        *e = DlEntry{}; // (review F2: nothing of the build left; a rejected entry is never replayed)
                        e->srcAddr = keyAddr;
                        e->nWords = nWords;
                        e->initPacked = initPk;
                        e->page0 = 0xFFFFu; e->page1 = 0;
                        e->flags = DL_F_REJECT;
                    } else {
#if defined(NDS_CPU_BLOCK) && !defined(GEOM_STANDALONE)
                        uint32_t p0 = (uint32_t)((reinterpret_cast<const uint8_t *>(words) - reinterpret_cast<const uint8_t *>(&core->memory)) >> 12);
                        uint32_t p1 = (uint32_t)((reinterpret_cast<const uint8_t *>(words + nWords - 1) - reinterpret_cast<const uint8_t *>(&core->memory)) >> 12);
                        e->page0 = (uint16_t)p0;
                        e->page1 = (uint16_t)p1;
                        blk_dl_mark_pages(core, p0, p1);
#endif
                    }
                    foundId = dlN++;
                    dlHash[firstTomb] = (uint16_t)(foundId + 1);
                }
            }
        }
    }

    if (foundId != 0xFFFFFFFFu && !(dlEntries[foundId].flags & DL_F_REJECT)) {
        DlEntry *e = &dlEntries[foundId];
        recWord[slot][openIdx] = foundId | DL_REF_TAG; // (review F2: what tells it from a game's 0xFE)
        recHasDlRef[slot] = true;
        LZP(lzp.dlHit++);
        // dec12-harvest: the list's logged commands (skipCommand logs each one in skip mode) are not logged one by
        // one: the reference takes their place in the state log, and compactLive gives up at it (a full state replay)
        if (e->flags & DL_F_STATE) {
            if (stateN < GEOM_SLOG) stateLog[stateN++] = openIdx << 16 | REC_CMD_DL_REF;
            else stateFull = true;
        }
        gxFifo = e->endPacked;
        return;
    }

    // Fallback: pop placeholder and replay raw words into skipRun/lazyRun
    LZP((lzp.dlFallbackWords += nWords, skipPage ? lzp.dlSkipPage++ : lzp.dlRejected++));
    recNC[slot]--;
    execC--;
    recNW[slot]--;
    execW--;
    gxFifo = initPk;
    // (review: the open and each extension ran batchEnd for these words, the GXFIFO IRQ included, when the DMA brought
    // them, as master's skipRun did; this skipRun's batches would raise it again now: its mode bits held off for it)
    const uint32_t irqMode = gxStat & 0xC0000000u;
    gxStat &= ~0xC0000000u;
    skipRun(words, nWords);
    gxStat |= irqMode;
}

extern "C" int nds_dlcoal; extern "C" uint32_t nds_dl_opens, nds_dl_extends;
// dec12-harvest: the pages of words an open run holds become write-watched now (codepages bit 0x04, the hook
// blk_on_code_write -> invalidateDlPage), not at dlCloseOpen
void Gpu3D::dlWatch(const uint32_t *words, uint32_t nWords) {
#if defined(NDS_CPU_BLOCK) && !defined(GEOM_STANDALONE)
    if (!nds_dlwatch) return;
    const uint8_t *base = reinterpret_cast<const uint8_t *>(&core->memory);
    blk_dl_mark_pages(core, (uint32_t)((reinterpret_cast<const uint8_t *>(words) - base) >> 12),
                      (uint32_t)((reinterpret_cast<const uint8_t *>(words + nWords - 1) - base) >> 12));
#else
    (void)words; (void)nWords;
#endif
}
bool Gpu3D::tryDlRef(uint32_t guestAddr, const uint32_t *words, uint32_t nWords) {
    if (__builtin_expect(gxqOpen, 0)) gxqClose(); // (geom-lazy: the stage's words first)
    uint32_t keyAddr = guestAddr & 0x3FFFFFu;
    LZP((lzp.dlCalls++, lzp.dlWordsIn += nWords));
    // Fast contiguous run extension: merge consecutive DMA3 chunks from the same Main-RAM DL!
    if (dlOpenWords) {
        if (keyAddr == dlOpenSrc + (dlOpenWords << 2) && (keyAddr + (nWords << 2)) <= 0x400000u &&
            recNW[recIn] == dlOpenSlotIdx + 1 && !lazyPart && !gxFifoCount && !groupRem && lazyFastOk()) {
            dlOpenWords += nWords;
            dlWatch(words, nWords);
            batchEnd<true>(0, 0, 0, 0);
            nds_dl_extends++;
            LZP(lzp.dlExtend++);
            return true;
        }
        dlCloseOpen();
    }
    if (!geomLazy || gxFast != 2 || !(geomFlags & GF_SKIP) || !lazyFastOk()) { LZP(lzp.dlRefuseLazy++); return false; }
    if (lazyPart || gxFifoCount || groupRem) { LZP(lzp.dlRefuseOpen++); return false; }
    if (gxPending) gxDrain();
    if (!(geomFlags & GF_SKIP) || !lazyClean()) { LZP(lzp.dlRefuseClean++); return false; }
    uint32_t slot = recIn;
    if (recNC[slot] >= GEOM_REC_CMDS || recNW[slot] >= GEOM_REC_WORDS) { LZP(lzp.dlRefuseFull++); return false; }
    // Don't even open a run on known dynamic scratch pages
    uint32_t rp0 = keyAddr >> 12, rp1 = (keyAddr + (nWords << 2) - 1) >> 12;
    for (uint32_t rp = rp0; rp <= rp1; rp++)
        if ((dlSkipPages[rp >> 5] >> (rp & 31)) & 1u) { LZP(lzp.dlRefusePage++); return false; }
    LZP(lzp.dlOpen++);

    uint32_t nc = recNC[slot], nw = recNW[slot];
    recCmd[slot][nc] = REC_CMD_DL_REF;
    recWord[slot][nw] = 0; // filled by dlCloseOpen()
    recNC[slot] = execC = nc + 1;
    recNW[slot] = execW = nw + 1;
    dlOpenSrc = keyAddr;
    dlOpenWords = nWords;
    dlOpenInitPk = gxFifo;
    dlOpenSlotIdx = nw;
    dlOpenPtr = words;
    dlWatch(words, nWords);
    gxFifo = 0;
    batchEnd<true>(0, 0, 0, 0);
    nds_dl_opens++;
    if (!nds_dlcoal) dlCloseOpen();
    return true;
}

void Gpu3D::dlBuildFrustum(DlFrustum &f) const {
    const int32_t *m = clip.data;
    uint32_t big = 0;
    // With |m| <= 2^25, even at -32768 each transformed coordinate
    // including W is bounded by (3 * 8 + 1) * 2^25 < 0x3FFFFFFF.
    // Thus intersectionPlane's signed val + W cannot wrap and turn
    // interpolation into extrapolation. Truncation preserves this bound.
    for (int i = 0; i < 16; i++) big |= (uint32_t)m[i] + 0x02000000u;
    if (big & 0xFC000000u) { f.valid = false; return; }
    f.valid = true;
    // Left (x + w), Right (w - x), Bottom (y + w), Top (w - y), Near (z + w), Far (w - z)
    f.A[0] = m[0] + m[3]; f.B[0] = m[4] + m[7]; f.C[0] = m[8]  + m[11]; f.D[0] = ((int64_t)m[12] + m[15]) * 4096;
    f.A[1] = m[3] - m[0]; f.B[1] = m[7] - m[4]; f.C[1] = m[11] - m[8];  f.D[1] = ((int64_t)m[15] - m[12]) * 4096;
    f.A[2] = m[1] + m[3]; f.B[2] = m[5] + m[7]; f.C[2] = m[9]  + m[11]; f.D[2] = ((int64_t)m[13] + m[15]) * 4096;
    f.A[3] = m[3] - m[1]; f.B[3] = m[7] - m[5]; f.C[3] = m[11] - m[9];  f.D[3] = ((int64_t)m[15] - m[13]) * 4096;
    f.A[4] = m[2] + m[3]; f.B[4] = m[6] + m[7]; f.C[4] = m[10] + m[11]; f.D[4] = ((int64_t)m[14] + m[15]) * 4096;
    f.A[5] = m[3] - m[2]; f.B[5] = m[7] - m[6]; f.C[5] = m[11] - m[10]; f.D[5] = ((int64_t)m[15] - m[14]) * 4096;
}

// A positive result proves the entire box is outside one plane. Intersecting
// and fully contained boxes both need replay, so only the maximum is tested.
int Gpu3D::dlTestAabb(const DlFrustum &f, int32_t x0, int32_t x1, int32_t y0, int32_t y1, int32_t z0, int32_t z1) {
    if (!f.valid) return 0;
    for (int i = 0; i < 6; i++) {
        int32_t A = f.A[i], B = f.B[i], C = f.C[i];
        int64_t D = f.D[i];
        int32_t px = A >= 0 ? x1 : x0;
        int32_t py = B >= 0 ? y1 : y0;
        int32_t pz = C >= 0 ? z1 : z0;
        int64_t maxF = (int64_t)A * px + (int64_t)B * py + (int64_t)C * pz + D;
        // Flooring W and the coordinate separately can raise W - coord
        // by <1. Leave clipOutcode's 12 more units for earlier planes
        // (at most five interpolations truncating two coordinates each).
        if (maxF < -13 * 4096) return 1;
    }
    return 0;
}

void Gpu3D::dlCountVtx(uint32_t nv) {
    // dec12-harvest review: a list that builds (not skip mode) leaves the vertex RAM, the strip's count and parity as
    // NooDS's addVertex / addPolygon do with every polygon discarded (replayDlRef culls only below the limits, where
    // no vertex or polygon is refused): separate polygons keep the vertices of the one not yet complete; a strip
    // keeps its last 2 (a quad strip's count past them, 3) and restarts at them, which the next BEGIN_VTXS discards.
    // So RAM_COUNT and the counts the limits test are NooDS's at every command. (The kept vertices' contents are not
    // formed: no polygon reads them, the strip ends before the next vertex: dlNextBreaksStrip.) In skip mode (a
    // state replay) the count of geomSkipVertex: no vertex RAM, the raw count
    uint32_t from = (uint32_t)vertexCount, to = from + nv;
    if (!(geomFlags & GF_SKIP)) {
        int32_t kept0, kept1; // (the vertices of this strip or polygon in vertex RAM before and after)
        switch (polygonType) {
            case 0: kept0 = 3 - triRem; kept1 = (int32_t)((kept0 + nv) % 3); triRem = (uint8_t)(3 - kept1); break;
            case 1: kept0 = (int32_t)(from & 3); kept1 = (int32_t)(to & 3); break;
            case 2: // a polygon at every vertex from the third, each discarded (a flip each)
                kept0 = (int32_t)from; kept1 = to < 2 ? (int32_t)to : 2;
                if (to >= 3 && ((to - 2) & 1)) clockwise = !clockwise;
                to = (uint32_t)kept1;
                break;
            default: // 3: a polygon at every even count from 4, each discarded back to 2
                kept0 = (int32_t)from; kept1 = to < 4 ? (int32_t)to : (int32_t)(2 + (to & 1));
                to = (uint32_t)kept1;
                break;
        }
        vertexCountIn = (uint16_t)(vertexCountIn + kept1 - kept0);
        vertexCount = (int)to;
        return;
    }
    if (polygonType == 2) {
        uint32_t a = from + 1 > 3 ? from + 1 : 3; // (geomSkipVertex: a flip at every count n >= 3)
        if (to >= a && ((to - a + 1) & 1)) clockwise = !clockwise;
    }
    vertexCount = (int)to;
    triRem = 3 - (uint8_t)(to % 3);
}

// In texture modes 0 and 1 NORMAL writes only colour, and TEXCOORD only
// coordinates. The last write to each wins. Recompute both from the current
// lights, direction and texture matrix at replay time. Modes 2 and 3 keep
// their command walk (a NORMAL or vertex can itself change coordinates).
bool Gpu3D::dlApplySummary(const DlExit &x, uint32_t nv) {
    if (!(x.flags & DLE_VALID) || textureCoordMode >= 2 || !nds_geomfold) return false;
    if (x.flags & DLE_BEGIN) beginVtxsCmd(x.begin);
    if (x.flags & DLE_NORMAL) normalCmd(x.color);
    else if (x.flags & DLE_COLOR) savedVertex.color = rgb5ToRgb6(x.color);
    if (x.flags & DLE_TEX) texCoordCmd(x.tex);
    savedVertex.x = x.x; savedVertex.y = x.y; savedVertex.z = x.z;
    dlCountVtx(nv);
    return true;
}

// dec12-harvest: a cached list (or chunk) the culling skips, or a list a state replay passes over: the state its
// commands leave, without its vertices (NooDS adds them; every one of them is culled, or the replay builds no list).
// plat60 applied a handful of recorded exit commands; their order lost texture coordinates a NORMAL makes in mode 2
// (tests/suites/dl_cache). Here every command runs in order, but for what nothing reads in this walk (no vertex is
// formed): a NORMAL waits until something reads or changes what it uses (its colour is dead under the next NORMAL,
// or a COLOR outside mode 2), a TEXCOORD the same (dead under the next one); the vertices are counted, not formed,
// their strip parity flipped in one step
void Gpu3D::dlSkipCmds(const uint8_t *dc, const uint8_t *dend, const uint32_t *dw) {
    uint32_t nrm = 0, tex = 0; // (the parameter of the NORMAL / TEXCOORD waiting)
    bool hasNrm = false, hasTex = false;
    uint32_t nv = 0;           // (vertices counted since the last flush)
    auto flushVtx = [&]() { if (nv) { dlCountVtx(nv); nv = 0; } };
    auto runNrm = [&]() { if (hasNrm) { hasNrm = false; normalCmd(nrm); } };
    auto runTex = [&]() { if (hasTex) { hasTex = false; texCoordCmd(tex); } };
    while (dc != dend) {
        uint32_t cmd = *dc++;
        uint32_t w0 = *dw;
        switch (cmd) {
            case 0x23:
                savedVertex.x = (int16_t)(w0 & 0xFFFF);
                savedVertex.y = (int16_t)(w0 >> 16);
                savedVertex.z = (int16_t)(dw[1]);
                dw += 2;
                nv++;
                continue;
            case 0x24:
                savedVertex.x = (int16_t)((w0 & 0x000003FF) << 6);
                savedVertex.y = (int16_t)((w0 & 0x000FFC00) >> 4);
                savedVertex.z = (int16_t)((w0 & 0x3FF00000) >> 14);
                dw++;
                nv++;
                continue;
            case 0x25: savedVertex.x = (int16_t)(w0 & 0xFFFF); savedVertex.y = (int16_t)(w0 >> 16); dw++; nv++; continue;
            case 0x26: savedVertex.x = (int16_t)(w0 & 0xFFFF); savedVertex.z = (int16_t)(w0 >> 16); dw++; nv++; continue;
            case 0x27: savedVertex.y = (int16_t)(w0 & 0xFFFF); savedVertex.z = (int16_t)(w0 >> 16); dw++; nv++; continue;
            case 0x28:
                savedVertex.x += ((int16_t)((w0 & 0x000003FF) << 6) / 8) >> 3;
                savedVertex.y += ((int16_t)((w0 & 0x000FFC00) >> 4) / 8) >> 3;
                savedVertex.z += ((int16_t)((w0 & 0x3FF00000) >> 14) / 8) >> 3;
                dw++;
                nv++;
                continue;
            case 0x21: // NORMAL: in mode 2 it reads the TEXCOORD's s and t (that one runs first)
                if (textureCoordMode == 2) runTex();
                nrm = w0; hasNrm = true; dw++;
                continue;
            case 0x22: // TEXCOORD: in mode 2 a NORMAL waiting read the s and t this one replaces
                if (textureCoordMode == 2) runNrm();
                tex = w0; hasTex = true; dw++;
                continue;
            case 0x20: // COLOR: the colour of a NORMAL waiting is dead (not its texture coordinates in mode 2)
                if (textureCoordMode == 2) runNrm(); else hasNrm = false;
                savedVertex.color = rgb5ToRgb6(w0); // (colorCmd)
                dw++;
                continue;
            case 0x30: case 0x31: case 0x40: // the material and the lights a NORMAL uses (BEGIN_VTXS: enabledLights)
                runNrm();
                break;
            case 0x2A: // the mode both use
                runNrm(); runTex();
                break;
            default: break;
        }
        flushVtx();
        uint32_t pc = paramCounts[cmd];
        execCommand(cmd, w0, dw);
        dw += pc > 1 ? pc : 1;
    }
    flushVtx();
    runNrm(); // (in mode 2 never both waiting: either order)
    runTex();
}

void Gpu3D::dlApplyExit(const DlEntry *e, bool isStateOnly) {
    if (!dlApplySummary(e->exit, e->nVtx))
        dlSkipCmds(dlCmds + e->cmdOff, dlCmds + e->cmdOff + e->nCmds, dlWords + e->wordOff);
    if (!isStateOnly && (e->flags & DL_F_VERTEX)) savedPolygon.size = 0;
}

// dec12-harvest review: whether the strip a culled list leaves open ends before any later vertex: the recording is
// scanned to its end (end = the recording's end, not the replay's segment: a GXSTAT write or a CLIPMTX read
// recorded mid-strip only splits the replay); a BEGIN_VTXS or SWAP_BUFFERS ends it, a vertex continues it. At the
// recording's end with neither (a stretch built mid-frame: a RAM_COUNT read, a state save) the next vertex may
// still come and read the vertices the walk never formed: not culled (tests/suites/dl_cache, scene 5)
bool Gpu3D::dlNextBreaksStrip(const uint8_t *cp, const uint8_t *end, const uint32_t *wp) const {
    for (const uint8_t *p = cp; p < end; p++) {
        uint8_t c = *p;
        if (c == 0x40 || c == 0x50) return true; // BEGIN_VTXS starts a new strip, SWAP_BUFFERS ends the lists
        if (c - 0x23u < 6u) return false; // bare vertex continues current strip!
        if (isDlRef(c, *wp)) { // (review F2: a game's 0xFE is a NOP here; a tag is written only with the entries there)
            const DlEntry *ne = &dlEntries[*wp & ~DL_REF_TAG];
            if (ne->flags & DL_F_BEGIN) return true;
            if (ne->flags & DL_F_VERTEX) return false;
            wp++;
            continue;
        }
        uint32_t pc = paramCounts[c];
        wp += pc > 1 ? pc : 1;
    }
    return false; // the recording's end: the strip may go on
}

// Store object-space corners only. A valid chunk summary guarantees all
// three coordinates at every vertex are supplied by this display list and
// fit in 16 bits. A partial command at its start can read the preceding
// chunk's exact exit, including when the preceding chunk was culled.
__attribute__((noinline)) bool Gpu3D::compileQuads(DlChunk *ch, const uint8_t *cmd, const uint32_t *word) {
    ch->quad = 0xffff;
    DlQuadBank *bank = quadBank();
    if (bank->used + ch->nVtx / 4 > sizeof(bank->data) / sizeof(DlQuad)) return false;
    DlQuad *q = &bank->data[bank->used];
    int x = savedVertex.x, y = savedVertex.y, z = savedVertex.z;
    int xs[4], ys[4], zs[4];
    uint32_t n = 0, tex = 0, normal = 0;
    bool haveTex = false;
    word += ch->wordOff;
    for (unsigned i = ch->cmdOff; i < ch->cmdEnd; ++i) {
        uint32_t w = *word++;
        switch (cmd[i]) {
        case 0x40: if (i != ch->cmdOff) return false; continue;
        case 0x41: continue;
        case 0x21:
            if ((n & 3) || n == ch->nVtx) return false;
            normal = (w & 0x3fffffff) | 0x80000000;
            continue;
        case 0x22: tex = w; haveTex = true; continue;
        case 0x23: x = (int16_t)w; y = (int16_t)(w >> 16); z = (int16_t)*word++; break;
        case 0x24: x = (int16_t)(w << 6); y = (int16_t)((w >> 10) << 6); z = (int16_t)((w >> 20) << 6); break;
        case 0x25: x = (int16_t)w; y = (int16_t)(w >> 16); break;
        case 0x26: x = (int16_t)w; z = (int16_t)(w >> 16); break;
        case 0x27: y = (int16_t)w; z = (int16_t)(w >> 16); break;
        default: return false;
        }
        if (!haveTex) return false;
        unsigned j = n++ & 3;
        xs[j] = x; ys[j] = y; zs[j] = z;
        q->tex[j] = tex;
        if (j != 3) continue;
        // Corners 0 and 2 are opposite. One neighbour of 0 shares its
        // X, the other its (Y,Z) pair. Preserve their submission order.
        const int a = xs[0] == xs[1] ? 3 : 1, b = 4 - a;
        if (xs[0] != xs[b] || xs[2] != xs[a] || ys[0] != ys[a] ||
            zs[0] != zs[a] || ys[2] != ys[b] || zs[2] != zs[b]) return false;
        q->x0 = xs[0]; q->x1 = xs[2];
        q->y0 = ys[0]; q->z0 = zs[0]; q->y1 = ys[2]; q->z1 = zs[2];
        q->normal = normal | (a == 3 ? 0x40000000 : 0);
        normal = 0;
        q++;
    }
    ch->quad = bank->used + 1;
    bank->used += n / 4;
    return true;
}

// Only reached with a valid frustum. Its 26-bit bound and signed 16-bit
// coordinates bound each shifted sum by 2^30 before the translation.
// When the matrix separates X from Y/Z, a quad needs just two X products
// and two (Y,Z,W) transforms. Leave room even for maximal clip expansion.
// Mode zero lets us replay NORMAL with the live lights and apply the last
// TEXCOORD to the registers once, independently of those normal writes.
GEOM_REPLACED_WEAK __attribute__((noinline)) bool Gpu3D::replayQuads(DlChunk *ch, const uint8_t *cmd, const uint32_t *word) {
    const int32_t *m = clip.data;
    if (textureCoordMode || geomFlags || skimPlane || !(ch->exit.flags & DLE_VALID) ||
        (ch->nVtx & 3) || ((ch->exit.flags & DLE_BEGIN) ? ch->exit.begin != 1 :
            (polygonType != 1 || (vertexCount & 3))) ||
        (m[1] | m[2] | m[3] | m[4] | m[8]) ||
        vertexCountIn + GEOM_CLIP_MAX * (ch->nVtx / 4) > 6144 ||
        polygonCountIn + ch->nVtx / 4 > 2048) return false;
    if (!ch->quad && !compileQuads(ch, cmd, word)) return false;
    if (ch->exit.flags & DLE_BEGIN) beginVtxsCmd(1);
    const DlQuad *q = &quadBank()->data[ch->quad - 1];
    const DlQuad *end = q + ch->nVtx / 4;
    // These are complete, independent quads. Only a command skim could
    // need the running count or the input registers between polygons.
    uint8_t arm = skimArm;
    skimArm = 0;
    for (; q != end; ++q) {
        if (q->normal & 0x80000000) normalCmd(q->normal);
        const int32_t x0 = mulRow3(q->x0, 0, 0, m[0], 0, 0) + m[12];
        const int32_t x1 = mulRow3(q->x1, 0, 0, m[0], 0, 0) + m[12];
        const int32_t w0 = mulRow3(0, q->y0, q->z0, 0, m[7], m[11]) + m[15];
        const int32_t w1 = mulRow3(0, q->y1, q->z1, 0, m[7], m[11]) + m[15];
        const int32_t y0 = mulRow3(0, q->y0, q->z0, 0, m[5], m[9]) + m[13];
        const int32_t y1 = mulRow3(0, q->y1, q->z1, 0, m[5], m[9]) + m[13];

        // Same X/Y plane proofs as geomOutsideXY. The next quad will
        // overwrite all four stale vertices and the polygon's transient
        // fields. Always emit the last one, including its stale slots.
        if (q + 1 != end && (w0 | w1) >= 0) {
            const int32_t hi = w0 > w1 ? w0 : w1, lo = w0 < w1 ? w0 : w1;
            if ((x0 < -hi && x1 < -hi) || (x0 > hi && x1 > hi)) continue;
            if (((y0 < -w0 && y1 < -w1) || (y0 > w0 && y1 > w1)) &&
                x0 >= -lo && x0 <= lo && x1 >= -lo && x1 <= lo) continue;
        }
        const int32_t z0 = mulRow3(0, q->y0, q->z0, 0, m[6], m[10]) + m[14];
        const int32_t z1 = mulRow3(0, q->y1, q->z1, 0, m[6], m[10]) + m[14];
        Vertex *v = &verticesIn[vertexCountIn];
        const int a = q->normal & 0x40000000 ? 3 : 1, b = 4 - a;
        v[0].x = v[b].x = x0;
        v[2].x = v[a].x = x1;
        v[0].y = v[a].y = y0;
        v[0].z = v[a].z = z0;
        v[0].w = v[a].w = w0;
        v[2].y = v[b].y = y1;
        v[2].z = v[b].z = z1;
        v[2].w = v[b].w = w1;
        const uint32_t color = savedVertex.color;
        for (int i = 0; i < 4; ++i) {
            const uint32_t st = q->tex[i];
            v[i].s = (int16_t)st;
            v[i].t = (int16_t)(st >> 16);
            v[i].color = color;
        }
        vertexCountIn += 4;
#ifdef V35_BYPASS
        live35::note(vertexCountIn, 4);
#endif
        addPolygon();
    }
    vertexCount += ch->nVtx;
#ifdef GEOM_CHECK
    geomCheckStats.submitted += ch->nVtx;
#endif
    skimArm = arm;
    savedVertex.x = ch->exit.x; savedVertex.y = ch->exit.y; savedVertex.z = ch->exit.z;
    texCoordCmd(ch->exit.tex);
    return true;
}

void Gpu3D::replayDlRange(const uint8_t *dc0, uint32_t cStart, uint32_t cEnd, const uint32_t *dw, uint32_t totalCmds) {
    const uint8_t *dc = dc0 + cStart;
    const uint8_t *const dend = dc0 + cEnd;
    while (dc != dend) {
        uint32_t cmd = GEOM_REPLAY_NEXT(this, dc, dw, dend), pc = paramCounts[cmd];
        execCommand(cmd, *dw, dw);
        dw += pc > 1 ? pc : 1;
        if (__builtin_expect(skimPlane, 0))
            dc = dc0 + skimStream(dc0, dw, (uint32_t)(dc - dc0), cEnd);
    }
    (void)totalCmds;
}

void Gpu3D::replayDlRef(uint32_t dlId, int how, const uint8_t *nextCp, const uint8_t *recEnd, const uint32_t *nextW) {
    const DlEntry *e = &dlEntries[dlId];
    LZP(lzp.replayDl++);
    if (how == REPLAY_STATE && (e->flags & DL_F_AABB)) {
        dlApplyExit(e, true);
        return;
    }
    const uint8_t *const dc0 = dlCmds + e->cmdOff;
    const uint32_t *const dw0 = dlWords + e->wordOff;
    if (how != REPLAY_STATE && (e->flags & DL_F_VERTEX)) {
        if (clipDirty) {
            S0P(S0Probe::clipRebuild(this, 0));
            geomMatMul(clip.data, coordinate.data, projection.data);
            clipDirty = false; GEOM_CLIP_STALE();
        }
        DlFrustum fr;
        dlBuildFrustum(fr);
        const bool noTex3 = (textureCoordMode != 3 && !(e->flags & DL_F_TEXMODE3));
        const bool nextBreaks = !(e->flags & DL_F_ENDS_STRIP) || dlNextBreaksStrip(nextCp, recEnd, nextW);
        // dec12-harvest review: the walk leaves the counts NooDS's discards leave (dlSkipCmds), which holds while no
        // vertex or polygon is refused: below the polygon limit (addPolygon returns before its discard there, and the
        // strip's vertices stay) and with room for every vertex of the run (addVertex refuses one at 6144). Else the
        // list runs as it is
        if (fr.valid && (e->flags & DL_F_AABB)) {
            int wres = dlTestAabb(fr, e->minX, e->maxX, e->minY, e->maxY, e->minZ, e->maxZ);
            // dec12-harvest (!shortStrip): BEGIN_VTXS drops the vertices of a strip too short for a polygon (beginVtxsCmd);
            // the walk counts the culled list's vertices without adding them, so a strip of 1 to 2 (3 for quads) would
            // drop vertices it never added, at a BEGIN_VTXS in the list or at the next one (tests/suites/dl_cache, scene 4).
            // Its chunks (6 vertices or more each) are still culled one by one
            if (wres == 1 && (nds_dlcull & 1) && noTex3 && !e->shortStrip && ((e->flags & DL_F_BEGIN) || vertexCount == 0) &&
                nextBreaks && polygonCountIn < 2048 && vertexCountIn + (uint32_t)e->nVtx <= 6144u) {
                if (__builtin_expect(skimPlane, 0)) skimExit(); // (the counts of a polygon a skim holds, first)
                nds_dl_culled++;
                LZP(lzp.replayDlCull++);
                dlApplyExit(e, false);
                return;
            }
        }
        if (fr.valid && e->nChunks > 1) {
            DlChunk *chs = &dlChunks[e->chunkOff];
            const uint32_t nCh = e->nChunks;
            LZP(lzp.replayDlChunks += nCh);
            for (uint32_t k = 0; k < nCh; k++) {
                DlChunk *ch = &chs[k];
                const uint8_t cf = ch->flags;
                const bool isBeginBox = (cf & (DLC_F_BEGIN | DLC_F_AABB | DLC_F_MAT | DLC_F_TEXMODE3)) == (DLC_F_BEGIN | DLC_F_AABB);
                const bool isMidBox   = (cf & (DLC_F_MIDPOLY | DLC_F_AABB | DLC_F_MAT | DLC_F_TEXMODE3)) == (DLC_F_MIDPOLY | DLC_F_AABB);
                // Recheck each chunk: an earlier one can fill polygon RAM. Keeping this local
                // also avoids a duplicate chunk loop with ARM GCC 14.
                const bool roomP = polygonCountIn < 2048;
                if (isBeginBox || isMidBox) {
                    int cres = dlTestAabb(fr, ch->minX, ch->maxX, ch->minY, ch->maxY, ch->minZ, ch->maxZ);
                    if (cres == 1 && (nds_dlcull & 1) && noTex3 && roomP &&
                        vertexCountIn + (uint32_t)ch->nVtx <= 6144u) {
                        bool canSkip = false;
                        if (isMidBox) {
                            // Mid-batch separate tris/quads: guaranteed complete polygon boundary if not last or next is midpoly/begin/end
                            canSkip = (k + 1 < nCh)
                                ? ((chs[k + 1].flags & (DLC_F_MIDPOLY | DLC_F_BEGIN)) != 0 ||
                                   (chs[k + 1].nVtx == 0 && (k + 2 == nCh ? nextBreaks : (chs[k + 2].flags & DLC_F_BEGIN) != 0)))
                                : nextBreaks;
                        } else {
                            canSkip = (k + 1 < nCh)
                                ? ((chs[k + 1].flags & (DLC_F_BEGIN | DLC_F_MIDPOLY)) != 0 ||
                                   (chs[k + 1].nVtx == 0 && (k + 2 == nCh ? nextBreaks : (chs[k + 2].flags & DLC_F_BEGIN) != 0)))
                                : nextBreaks;
                        }
                        if (canSkip) {
                            if (__builtin_expect(skimPlane, 0)) skimExit();
                            nds_dl_cchunks++;
                            LZP(lzp.replayDlChunkCull++);
                            if (!dlApplySummary(ch->exit, ch->nVtx))
                                dlSkipCmds(dc0 + ch->cmdOff, dc0 + ch->cmdEnd, dw0 + ch->wordOff);
                            savedPolygon.size = 0;
                            continue;
                        }
                    }
                }
                if (nds_dlquads && ch->quad != 0xffff && (isBeginBox || isMidBox) &&
                    replayQuads(ch, dc0, dw0)) continue;
                replayDlRange(dc0, ch->cmdOff, ch->cmdEnd, dw0 + ch->wordOff, e->nCmds);
            }
            return;
        }
    }
    replayDlRange(dc0, 0, e->nCmds, dw0, e->nCmds);
}

#ifdef V35_LIVE
#include "v35_same.inc"
#endif

#ifdef GEOM_ARM
// W1.2 (geom_arm.cpp): the bodies the kernels replace, and the names the kernels call them by
#pragma GCC diagnostic ignored "-Wattribute-alias"
__asm__(".weak _ZN5Gpu3D9normalCmdEj\n\t.weak _ZN5Gpu3D10directFastEPKjS1_jRb");
static_assert(offsetof(WsSide, n) == 8 && offsetof(WsSide, ws) == 16 && sizeof(wsSide.ws[0]) == 2048, "geom_poly");
extern "C" {
void geom_c_normalCmd(Gpu3D *, uint32_t) __attribute__((alias("_ZN5Gpu3D9normalCmdEj")));
void geom_c_addVertex(Gpu3D *) __attribute__((alias("_ZN5Gpu3D9addVertexEv")));
void geom_c_processVertices(Gpu3D *) __attribute__((alias("_ZN5Gpu3D15processVerticesEv")));
void geom_c_vertexSlow(Vertex *, uint16_t, uint16_t, uint16_t, uint16_t, uint16_t, uint16_t)
    __attribute__((alias("_ZL17processVertexSlowP6Vertextttttt")));
void geom_c_addPolygon(Gpu3D *) __attribute__((alias("_ZN5Gpu3D10addPolygonEv")));
bool geom_c_clipPolygon(Vertex *, Vertex *, uint8_t *)
    __attribute__((alias("_ZN5Gpu3D11clipPolygonEP6VertexS1_Ph")));
bool geom_c_replayQuads(Gpu3D *, void *, const uint8_t *, const uint32_t *)
    __attribute__((alias("_ZN5Gpu3D11replayQuadsEPNS_7DlChunkEPKhPKj")));
void geom_c_mtxTransCmd(Gpu3D *, const uint32_t *)
    __attribute__((alias("_ZN5Gpu3D11mtxTransCmdEPKj")));
const uint32_t *geom_c_directFast(Gpu3D *, const uint32_t *, const uint32_t *, uint32_t, bool &)
    __attribute__((alias("_ZN5Gpu3D10directFastEPKjS1_jRb")));
}
#endif

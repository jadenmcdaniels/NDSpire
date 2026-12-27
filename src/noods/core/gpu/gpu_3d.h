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
#include <cstring>
#include <queue>
#include <vector>

#include "../defines.h"
#include "../../../video/geom/geom_g3probe.h"
#include "../../../video/geom/geom_s0probe.h"
#include "../../../video/geom/geom_lzprobe.h"
#if defined(GEOM_CHECK) || defined(GEOM_STANDALONE)
#include "../../../video/geom/geom_fx.h"
class GeomRef;
#endif

class Core;

// The clipper's vertex buffers. NooDS had 10, enough for a convex quad against six planes (4 + 6), but a
// self-intersecting quad can come out with more and overran the stack; both engines (and the oracle) use 64.
#define GEOM_CLIP_MAX 64

// geom2: what one recording of skipped commands holds at most: a byte per command and its parameter words (one for a
// command without parameters). Two are kept, the stretch being built and the one whose lists were swapped out
// unbuilt. The largest stretch seen (NSMB's opening cutscene, one frame) took 38,671 FIFO entries in 26,349
// commands; a recording that would overflow is replayed and the rest of its stretch built as usual (slower, never
// different). geom3: with them the matrix commands of the stretch being skipped (GEOM_OPS, one word each; the most
// seen 4,718 a frame, minecraftds) and its other commands that set state a vertex does not (GEOM_SLOG; the intro
// 330); the compaction's list of the commands it runs lives in the other recording's words (GEOM_NEED: what it
// drops at that swap). 456 KB in all (geom2 took 464 KB)
#define GEOM_REC_CMDS 36864
#define GEOM_REC_WORDS 45056
#define GEOM_OPS 6144
#define GEOM_SLOG 2048
#define GEOM_NEED GEOM_REC_WORDS
#define GEOM_REC_BYTES (2 * (GEOM_REC_CMDS + 4 * GEOM_REC_WORDS) + 4 * (GEOM_OPS + GEOM_SLOG))

// GEOM=check: the checked public entry points are wrappers (gpu_3d.cpp's end) around these bodies
#ifdef GEOM_CHECK
#define GX_BODY(name) name##Body
#else
#define GX_BODY(name) name
#endif

enum GXState {
    GX_IDLE = 0,
    GX_RUNNING,
    GX_HALTED
};

struct Entry {
    uint8_t command;
    uint32_t param;

    Entry() {}
    Entry(uint8_t command, uint32_t param): command(command), param(param) {}
    Entry(const Entry &o) = default;
    // Copies the fields only, so the padding bytes of a stored entry stay as the zeroed ring left them (the state
    // file writes whole entries: its bytes then never depend on stack contents)
    Entry &operator=(const Entry &o) { command = o.command; param = o.param; return *this; }
};

// The GX FIFO (M2: was a std::deque, whose block allocation and iterator arithmetic cost ~1.7M host instructions
// per frame on MKDS). A ring that doubles when full (the FIFO halts the CPU at 256 entries, so it stays at 512: M6,
// was 1024: 4 KB of D-cache in place of 8 KB);
// same interface as the deque calls it replaces.
class GxRing {
public:
    GxRing() { buf = new Entry[cap = 512](); memset(buf, 0, cap * sizeof(Entry)); }
    ~GxRing() { delete[] buf; }
    GxRing(const GxRing &) = delete;
    GxRing &operator=(const GxRing &) = delete;

    uint32_t size() const { return count; }
    bool empty() const { return count == 0; }
    Entry &front() { return buf[head]; }
    Entry &operator[](uint32_t i) { return buf[(head + i) & (cap - 1)]; }
    void pop_front() { head = (head + 1) & (cap - 1); count--; }
    void push_back(const Entry &e) {
        if (count == cap) grow();
        buf[(head + count) & (cap - 1)] = e;
        count++;
    }
    void clear() { head = count = 0; }
    // M6 geometry: the fast paths' accessors (same effect as the calls above)
    void push(uint8_t command, uint32_t param) {
        if (count == cap) grow();
        Entry &e = buf[(head + count) & (cap - 1)];
        e.command = command;
        e.param = param;
        count++;
    }
    uint8_t frontCommand() const { return buf[head].command; }
    // the parameter words of the next n entries (their command bytes ignored, as Gpu3D::runCommands always did)
    void popParams(uint32_t *dst, uint32_t n) {
        uint32_t h = head, m = cap - 1;
        for (uint32_t i = 0; i < n; i++) { dst[i] = buf[h].param; h = (h + 1) & m; }
        head = h;
        count -= n;
    }

    // public for Gpu3D::writeGxFifo's fast path
    Entry *buf;
    uint32_t cap, head = 0, count = 0;

private:

    void grow() {
        Entry *nb = new Entry[cap * 2]();
        memset(nb, 0, cap * 2 * sizeof(Entry));
        for (uint32_t i = 0; i < count; i++) nb[i] = buf[(head + i) & (cap - 1)];
        delete[] buf;
        buf = nb;
        cap *= 2;
        head = 0;
    }
};

struct Matrix {
    int32_t data[4 * 4] = {
        1 << 12, 0 << 12, 0 << 12, 0 << 12,
        0 << 12, 1 << 12, 0 << 12, 0 << 12,
        0 << 12, 0 << 12, 1 << 12, 0 << 12,
        0 << 12, 0 << 12, 0 << 12, 1 << 12
    };

    Matrix operator*(Matrix &mtx);
};

struct Vector {
    int32_t x = 0, y = 0, z = 0;

    int32_t operator*(Vector &vtr);
    Vector operator*(Matrix &mtx);
};

struct Vertex: Vector {
    int32_t w = 0;
    int16_t s = 0, t = 0;
    uint32_t color = 0;

    Vertex operator*(Matrix &mtx);
};

struct _Polygon {
    uint32_t textureAddr = 0, paletteAddr = 0;
    uint16_t sizeS = 0, sizeT = 0;
    uint8_t textureFmt = 0;
    bool repeatS = false, repeatT = false;
    bool flipS = false, flipT = false;
    bool transparent0 = false;

    uint16_t vertices = 0;
    uint8_t size = 0;
    int8_t wShift = 0;
    bool wBuffer = false;
    bool crossed = false;
    bool clockwise = false;

    uint8_t mode = 0;
    uint8_t alpha = 0;
    uint8_t id = 0;
    bool transNewDepth = false;
    bool depthTestEqual = false;
    bool fog = false;
    uint8_t pad_ = 0; // deterministic zero padding so memcmp of _Polygon arrays is exact
};

class Gpu3D {
#ifdef GEOM3_PROBE
    friend struct G3Probe;
#endif
#ifdef GEOM_STANDALONE
    friend struct GeomPeek; // (tests/suites/dl_cache: the counts and the fields no command reads, compared apart)
#endif
#ifdef GEOM_S0PROBE
    friend struct S0Probe;
#endif
public: friend struct JitTplDev; // (EXP-0117: src/core/jit/jit_tpl_dev.cpp)
    _Polygon *polygonsOut = polygons2;
    Vertex *verticesOut = vertices2;
    uint16_t polygonCountOut = 0;
    uint16_t vertexCountOut = 0;
    uint32_t geomListGen = 1; // bumps whenever polygonsOut/verticesOut change (for exact 3D frame skip)

#ifdef GEOM_CHECK
    Gpu3D(Core *core): core(core) { geomCheckInit(); skimInit(); }
#elif defined(GEOM_STANDALONE)
    // (lazyTabInit: lazyRun's ARM loop, SKIPRUN_ASM, classifies commands by lazyTab; a zero table took every command
    // for a parameterless one. The emulator's and the check build's constructors make it in skimInit. tests/suites/geom_sa)
    Gpu3D(Core *core): core(core) { wsReset(); lazyTabInit(); }
#else
    Gpu3D(Core *core); // gpu_3d.cpp: reads nds_gx_fast
#endif
    // gx1 phase 2 (gxfast=1, legacy eager) and gxfast=2 (batched lazy drain, nds_gx_fast with slices=1; never in the
    // check builds): GPU3D_COMMANDS is replaced by gxPending. Mode 1 drains on every push; mode 2 batches in the
    // FIFO ring via WRITERUN_ASM and drains at queued >= 192, when GXFIFO IRQ is enabled, or before any observer.
    // Not in the state file: saveState drains before writing.
    uint8_t gxFast = 0;
    bool gxPending = false;
    // geom-lazy (DEVNOTES "geom-lazy"): the ARM9 JIT's GXFIFO word stage. While it is open (gxqOpen) the thunk of every
    // GXFIFO store site (jit_emit.c JIO_W_GXQ) appends the word at *gxqP, from gxqBuf, up to GXQ_N words, when the
    // word's GXFIFO interrupt would be nothing (IF bit 21 already set, IE & IF zero); each entry point of the engine
    // delivers the words held first (gxqClose: the words in order, as writeGxFifo32 takes them one by one, with no
    // interrupt or unhalt), and closes the stage; writeGxFifo32, readSettle and gxIrqLevel open it again where the
    // next words are a recorded stretch's (gxqMaybeOpen). gxqP: interp_cpu_t::jit_gxq of the ARM9 (gxqAttach, when its
    // first such thunk is made); its bit 8 set = open with room (gxqBuf is 0x104 past a 512-byte boundary, the full
    // and closed value gxqBuf + GXQ_N the next boundary; a null pointer reads as closed). Not state: saveState
    // delivers first. Off in the check build (no JIT; the standalone build's suite plays the thunk, dl_cache)
    // gxqSeen: 0 the engine never recorded, 1 it did (setSkip), 2 the JIT told (gxqLive follows). A site's thunk is
    // the stage's only once the engine has recorded (gxqAttach): the eager engine's games (MKDS, NSMB) keep the plain
    // thunk; the first plan after the first recording empties the ARM9's translations once (gxq_jit_flush), so the
    // sites made before it are made again as the stage's
    uint8_t gxqOpen = 0, gxqSeen = 0, gxqLive = 0;
    enum { GXQ_N = 63, GXQ_ROOM = 0x100 }; // (63 words make at most 252 FIFO entries: below the CPU's halt at 256)
    uint32_t **gxqP = nullptr;
    uint32_t *gxqBuf = nullptr;
    uint32_t *gxqRaw = nullptr; // (1 KB, taken by the first gxqAttach: the engine's fields where they were)
    bool gxqAttach(uint32_t **p, void (*flush)(uint32_t **p) = nullptr);
    __attribute__((noinline)) void gxqClose();
    __attribute__((noinline)) void gxqMaybeOpen();
    __attribute__((noinline)) void gxDrain();
    __attribute__((noinline)) void gxDrainIfNeed();
    void gxIrqLevel(); // gxfast: send the GXFIFO IRQ if GXSTAT's mode and the FIFO state ask for it
    void saveState(FILE *file);
    void loadState(FILE *file);

    // geom2 step 1 (DEVNOTES "Geometry that is never shown"). A stretch of commands whose lists will not be shown runs
    // in skip mode: the commands are recorded and replayed, from a snapshot of the state at the stretch's start, the
    // moment the lists are needed after all: the rasteriser reads them (materialiseOut, Gpu3DRenderer::drawScanline),
    // a state is saved, RAM_COUNT is read, the plan changes its mind (materialiseIn). So the lists, RAM_COUNT and the
    // state file's lists are always NooDS's.
    // geom3 (DEVNOTES "geom3"): in skip mode a command does only what the game can see at once: the FIFO, the pipe and
    // the timing, GXSTAT's stack level, error and busy bits (MTX_PUSH/POP/STORE/RESTORE, the matrix mode), the
    // SWAP_BUFFERS halt; a test (BOX/POS/VEC_TEST) and a CLIPMTX/VECMTX read first bring the matrices up to it from
    // the logged matrix commands (mtxCatchUp). Everything else (the matrices, the lights, the vertex and polygon
    // registers) lags until the stretch's swap, where the compaction (compact) computes the state at the swap from
    // the snapshot, running only the commands whose results are still visible there, or a replay builds it.
    // geomPlan: called once per frame before it runs (noods_core.cpp push_video -> Gpu::planGeometry); need bit k =
    // frame F + k will show the 3D picture, F the frame about to run (whose line 192 ends the run). geomAuto: off
    // (the default) = geomPlan never skips.
    void geomPlan(uint32_t need);
    void setSkip(bool on);
    void materialiseIn();
    void materialiseOut() { if (__builtin_expect(outPending, 0)) materialiseOutSlow(); }
    bool skipping() const { return geomFlags & GF_SKIP; }
    bool outPending = false; // the out-lists were swapped in unbuilt: replay them before anything reads them
    // dec05-geom round 2 (DEVNOTES "One geometry run a display list"): geomLazy = every stretch is recorded (skip
    // mode) and built in one run at its swap, or sooner where its lists or its registers are read (the state save,
    // RAM_COUNT, a full recording); planSkip = geomPlan's word on the stretch being recorded (true: left unbuilt at
    // its swap, as geom2); lazyBuilds = RAM_COUNT reads this frame that went back to recording. None is state.
    uint8_t geomLazy = 0;       // 0 off, 1 where the policy says it pays, 2 always (tests, tools)
    bool planSkip = false;
    uint8_t lazyBuilds = 0;
    // The policy (geomLazy 1; swapBuffers): recording pays when a stretch is long and the eager engine runs it in
    // short pieces. Measured (model ms of geometry a DS frame, lazy on - off): Twinleaf 17-20K commands a swap in
    // runs of 67 (fast timing) -0.45, of 7 (default) -0.77; MKDS 17-20K in runs of 9 (default) -1.67, of 133
    // (fast) +1.77; NSMB 2,855 in runs of 54 / 9: +0.29 / +0.27. None of this is state: not saved.
    enum { LAZY_MIN_CMDS = 8000, LAZY_RUN_CMDS = 96, LAZY_PROBE = 32 };
    bool lazyWant = false;      // the policy's word, from the last stretch that ran eager from swap to swap
    uint8_t lazyProbe = 0;      // recorded stretches left before one runs eager again to be counted
    bool stretchRecorded = false; // the stretch since the last swap was recorded, wholly or partly
    // geom-eager (DEVNOTES "geom-eager"; in the 3 bytes of alignment after stretchRecorded, so that no member of
    // Gpu3D or Core moves). gxDirect: the fast timing's direct loop on (headless geomdirect=0|1, nds_geom_direct,
    // read at construction; gxfast=2 only). gxDone: the FIFO's leading entries it has executed already (counted
    // in the FIFO as the ring path would hold them; runCommands passes over them at the next drain; never more than
    // the ring's 512). Not in the state file: saveState drains first
    uint8_t gxDirect = 0;
    uint16_t gxDone = 0;
    uint32_t stretchCmds = 0, stretchRuns = 0; // eager: commands run since the last swap, and batches that ran any
    bool lazyOn() const { return geomLazy > 1 || (geomLazy && lazyWant && lazyProbe); }
    bool geomAuto = false;
    struct SkipStats {
        uint32_t swaps, skippedSwaps, replaysIn, replaysOut, replayCmds, ramReads, ramReplays, recordFull, snaps;
        uint32_t recordFail; // the recordings could not be allocated: no skip
        uint32_t recordMax;  // the most entries a recording held at a swap
        uint32_t replays;    // replays that ran commands (in with a recording, out)
        // geom3: what skip mode answered at once: tests run, CLIPMTX/VECMTX reads; the catch-ups that applied matrix
        // commands and how many; the skipped swaps compacted, the commands those ran, the ones done by a full
        // state replay (the needed list full), GXSTAT bit-15 writes recorded
        uint32_t skipTests, skipMtxReads, catchUps, catchUpOps, compactions, compactRun, compactFull, statClrs;
        uint32_t tailEntries, ringRefused; // geom3 step 2: FIFO entries carried over skipped swaps; skips not started
                                           // (an entry in the FIFO with another byte than its group's)
    } skipStats = {};

    // dec05-geom (DEVNOTES "Geometry that never reaches the screen"): the skim. In a group of separate triangles or
    // quads, after a polygon the engine dropped because every vertex was beyond one clip plane, the batch loop tests
    // each following vertex against one X or Y plane (one exact linear form of its coordinates with the margin that
    // covers the transform's truncation: skimRun) instead of transforming it; a polygon whose vertices all pass would
    // have been dropped without a trace in the lists, so nothing is built for it. The commands of the last whole
    // polygon and of the one being formed are kept (the window). A vertex that fails the test: the polygon being formed
    // is executed from the state kept at its start and the commands after it as they come (the trail), and the skim
    // is over when that polygon is complete (it has overwritten every dead value the skimmed ones would have left).
    // Anything else (a command other than COLOR / NORMAL / TEXCOORD / VTX_16 / VTX_10 / VTX_XY / VTX_XZ / VTX_YZ, a
    // state save, a RAM_COUNT read, skip mode, a full window): the last whole polygon and the one being formed are
    // executed from the state kept at their start (skimExit): the lists' stale entries, savedPolygon and savedVertex
    // are then what full execution leaves. The FIFO, the pipe, the cycles and the batch ends are runCommands' own: a
    // skimmed command is taken from the ring and counted like an executed one.
    __attribute__((noinline)) void skimExit();
    struct SkimStats {
        uint32_t starts, refused;       // skims started; not started (matrix not tame, texture mode 2, coordinates, lists)
        uint32_t polys, verts;          // whole polygons skimmed, their vertices
        uint32_t trails;                // ended by a vertex that failed the test (the polygon it is in was executed)
        uint32_t exits;                 // ended by anything else (the window executed)
        uint32_t replayed;              // vertex commands executed from the window (a trail's start, an exit)
        uint32_t backoff;               // dropped polygons passed over after skims that skimmed nothing
    };

    void runCommands();
    void swapBuffers();
#ifdef GEOM_CHECK
    void saveStateBody(FILE *file);
    void loadStateBody(FILE *file);
    void runCommandsBody();
    void swapBuffersBody();
    void writeGxFifoBody(uint32_t mask, uint32_t value);
    void writeGxFifoRunBody(const uint32_t *words, uint32_t n);
    void writeGxStatBody(uint32_t mask, uint32_t value);
    uint32_t readRamCountBody();
    uint32_t readClipMtxResultBody(int index);
    uint32_t readVecMtxResultBody(int index);
#endif
    bool shouldSwap() { if (__builtin_expect(gxqOpen, 0)) gxqClose(); if (__builtin_expect(dlOpenWords, 0)) dlCloseOpen(); if (__builtin_expect(gxPending, 0)) gxDrain(); return state == GX_HALTED; }

#ifdef GEOM_CHECK
    // GEOM=check: every public call also runs on the oracle (geom_ref.cpp) and the two are compared (geom_check.cpp)
    GeomRef *ref = nullptr;
    uint32_t ckCmd[16][3] = {}; // the last commands executed: command, first two parameters
    uint32_t ckCmdPos = 0;
    uint16_t ckVtxLow = 0;      // the lowest vertex index the last call may have touched
    uint16_t ckPolyLow = 0;
    void geomCheckInit();
    void geomCheckPre();
    void geomCompare(const char *where, bool full);
    void geomCompareFifoFrom(uint32_t from, const char *where); // gx1: every FIFO entry from index from (a run's)
    void geomCheckRead(const char *what, uint32_t mine, uint32_t theirs);
    bool ckSkipSeen = false;    // geom2: skip mode was used: stale list entries differ, lists compared within counts
    bool ckInCall = false;      // geom2: inside a checked call (geomCheckPre .. geomCompare): the oracle is ahead
    uint8_t ckPend = 0;         // geom2: lists built by a replay inside a call, compared at its end (1 in, 2 out)
    void geomCompareLists(const char *where, bool out);
    void geomDumpSwap();
    static void geomRec(uint32_t kind, uint32_t a, uint32_t b);
    uint32_t readGxStat();
    uint32_t readPosResult(int index);
    uint32_t readVecResult(int index);
#else
    // (review F1: an open display-list run's commands first, as RAM_COUNT and the matrix reads do: the test results,
    // the stack level and its error, the busy bits are the list's; tests/suites/dl_cache scene 7)
    // (one test inline, the rest out of line: these are inlined into the JIT's read thunks in the hot stretch)
    uint32_t readGxStat() { if (__builtin_expect(gxPending | gxqOpen | (dlOpenWords != 0), 0)) readSettle(); return gxStat; }
    uint32_t readPosResult(int index) { if (__builtin_expect(gxPending | gxqOpen | (dlOpenWords != 0), 0)) readSettle(); return posResult[index]; }
    uint32_t readVecResult(int index) { if (__builtin_expect(gxPending | gxqOpen | (dlOpenWords != 0), 0)) readSettle(); return vecResult[index]; }
#endif
    void readSettle(); // an open run closed, then pending words drained (gpu_3d.cpp)
    // GXSTAT for the GXFIFO DMA's own tests (bit 25, the FIFO less than half full: the same with a run open, whose
    // words left the FIFO empty): no close, so that the DMA's next chunk can still extend the run (Dma::transfer)
    uint32_t gxStatForDma() { if (__builtin_expect(gxqOpen, 0)) gxqClose(); if (__builtin_expect(gxPending, 0)) gxDrain(); return gxStat; }
#if defined(GEOM_CHECK) || defined(GEOM_STANDALONE)
    GeomFx fx;
#endif
    uint32_t readRamCount();
    uint32_t fifoSize() const { return fifo.size(); } // tests: the GX FIFO's entry count
    uint32_t readClipMtxResult(int index);
    uint32_t readVecMtxResult(int index);

    void writeGxFifo(uint32_t mask, uint32_t value);
    void writeGxFifo32(uint32_t value); // dec06-plat60: fused full-word CPU GXFIFO write (no mask / no double hop)
    __attribute__((noinline)) void writeGxFifo32Word(uint32_t value); // geom-lazy: its word (writeGxFifo32 = the stage's close, this, its open)
    // gx1: n GXFIFO words in one call (the GXFIFO DMA's run from host memory): the same state as n writeGxFifo(~0, w)
    void writeGxFifoRun(const uint32_t *words, uint32_t n);
    // dec06-plat60: static Main-RAM DMA3 display-list cache + local AABB frustum culling
    static constexpr uint8_t REC_CMD_DL_REF = 0xFE;
    // review F2: a game can send command 0xFE too (an unknown command: no parameters, nothing done; its entry's word is
    // 0 on every path into the recording). A reference is 0xFE with this bit in its word (the entry's index below it,
    // dlCloseOpen); the word of a run still open, and a game's own 0xFE, have it clear: neither is a reference
    static constexpr uint32_t DL_REF_TAG = 0x80000000u;
    static bool isDlRef(uint32_t cmd, uint32_t word) { return cmd == REC_CMD_DL_REF && (word & DL_REF_TAG); }
    bool tryDlRef(uint32_t guestAddr, const uint32_t *words, uint32_t nWords);
    // dec12-harvest: whether tryDlRef can take a run: a stretch recorded (a run is open only then: dlOpenWords).
    // Dma::gxFifoFast calls the cache only then, so a game that draws every frame (MKDS) keeps master's path
    bool dlWants() const { return geomFlags & GF_SKIP; }
    void invalidateDlPage(uint32_t memPage);
    void dlWatch(const uint32_t *words, uint32_t nWords); // dec12-harvest: an open run's pages write-watched
    void dlReset();
    void writeMtxMode(uint32_t mask, uint32_t value);
    void writeMtxPush(uint32_t mask, uint32_t value);
    void writeMtxPop(uint32_t mask, uint32_t value);
    void writeMtxStore(uint32_t mask, uint32_t value);
    void writeMtxRestore(uint32_t mask, uint32_t value);
    void writeMtxIdentity(uint32_t mask, uint32_t value);
    void writeMtxLoad44(uint32_t mask, uint32_t value);
    void writeMtxLoad43(uint32_t mask, uint32_t value);
    void writeMtxMult44(uint32_t mask, uint32_t value);
    void writeMtxMult43(uint32_t mask, uint32_t value);
    void writeMtxMult33(uint32_t mask, uint32_t value);
    void writeMtxScale(uint32_t mask, uint32_t value);
    void writeMtxTrans(uint32_t mask, uint32_t value);
    void writeColor(uint32_t mask, uint32_t value);
    void writeNormal(uint32_t mask, uint32_t value);
    void writeTexCoord(uint32_t mask, uint32_t value);
    void writeVtx16(uint32_t mask, uint32_t value);
    void writeVtx10(uint32_t mask, uint32_t value);
    void writeVtxXY(uint32_t mask, uint32_t value);
    void writeVtxXZ(uint32_t mask, uint32_t value);
    void writeVtxYZ(uint32_t mask, uint32_t value);
    void writeVtxDiff(uint32_t mask, uint32_t value);
    void writePolygonAttr(uint32_t mask, uint32_t value);
    void writeTexImageParam(uint32_t mask, uint32_t value);
    void writePlttBase(uint32_t mask, uint32_t value);
    void writeDifAmb(uint32_t mask, uint32_t value);
    void writeSpeEmi(uint32_t mask, uint32_t value);
    void writeLightVector(uint32_t mask, uint32_t value);
    void writeLightColor(uint32_t mask, uint32_t value);
    void writeShininess(uint32_t mask, uint32_t value);
    void writeBeginVtxs(uint32_t mask, uint32_t value);
    void writeEndVtxs(uint32_t mask, uint32_t value);
    void writeSwapBuffers(uint32_t mask, uint32_t value);
    void writeViewport(uint32_t mask, uint32_t value);
    void writeBoxTest(uint32_t mask, uint32_t value);
    void writePosTest(uint32_t mask, uint32_t value);
    void writeVecTest(uint32_t mask, uint32_t value);
    void writeGxStat(uint32_t mask, uint32_t value);

private:
    Core *core;

    // M6: the FIFO path's state first (one cache line, small offsets); the big arrays at the end. The state file
    // writes fields by name (saveState), so the member order is free.
    uint32_t state = GX_IDLE; // GXState; 32 bits so the state format is the same on x86 and ARM (short enums)
    uint32_t gxFifo = 0x00000000;
    uint32_t gxStat = 0x04000000;
    uint8_t gxFifoCount = 0;
    // geom2 (not in the state file): GF_SKIP = skip mode; GF_CWUNSURE = the triangle strip parity carried over a
    // skipped swap may be off (only after a list overflow, which skip mode cannot see): settled before it is used
    enum { GF_SKIP = 1, GF_CWUNSURE = 2 };
    uint8_t geomFlags = 0;
    // dec05-geom (in the two bytes the ring's alignment left free, so no member moves; not in the state file).
    // skimPlane: 0 = no skim open, else 1 + the plane its vertices are tested against (0 x < -w, 1 x > w, 2 y < -w,
    // 3 y > w). skimArm: 0 = no skim starts (the switch; also while a replay executes), 1 = the next dropped
    // polygon may start one, 1 + n = after n more of them (the backoff)
    uint8_t skimPlane = 0;
public:
    uint8_t skimArm = 1;                // (headless geomskim=0|1, nds_geom_skim; default on)
private:

    GxRing fifo;
    uint32_t pipeSize = 0;
    uint32_t testQueue = 0;
    uint32_t matrixQueue = 0;
    // geom3: skip mode's FIFO side (the recordings, their cursors, the logs: described below), here for small offsets
    uint8_t *recCmd[2] = {};    // the recordings: each command's byte and its parameters (GEOM_REC_BYTES, taken at
    uint32_t *recWord[2] = {};  // the first skip)
    uint32_t recNC[2] = {}, recNW[2] = {};
    uint32_t execC = 0, execW = 0;
    uint8_t recIn = 0, groupCmd = 0, groupRem = 0;
    bool stateFull = false;
    uint32_t *mtxOps = nullptr, *stateLog = nullptr;
    uint32_t mtxOpN = 0, mtxOpDone = 0, stateN = 0; // logged; applied to the live matrices (mtxCatchUp); state log

    static const uint8_t paramCounts[0x100];

    uint8_t matrixMode = 0;
    bool clipDirty = false;

    Matrix projection, projectionStack;
    Matrix coordinate;
    Matrix direction;
    Matrix texture, textureStack;
    Matrix clip;

    Vertex *verticesIn = vertices1;
    uint16_t vertexCountIn = 0;
    uint16_t processCount = 0;

    _Polygon *polygonsIn = polygons1;
    uint16_t polygonCountIn = 0;

    Vertex savedVertex;
    _Polygon savedPolygon;
    int16_t s = 0, t = 0; // cpu-stubs: set (a state saved these 4 bytes; unset, they were the heap's old bytes)

    int vertexCount = 0;
    bool clockwise = false;
    int polygonType = 0;
    int textureCoordMode = 0;

    uint32_t polygonAttr = 0;
    uint8_t enabledLights = 0;
    bool renderBack = false, renderFront = false;

    uint32_t diffuseColor = 0, ambientColor = 0;
    uint32_t specularColor = 0, emissionColor = 0;
    bool shininessEnabled = false;
    // The two lighting masks and triangle countdown use the three bytes before the aligned vector arrays.
    // Bits 0..3 mark lights with nonzero specular and diffuse products.
    // Bit 7 in lightDiffMask invalidates both sets of products in a snapshot.
    enum { LIGHT_DIRTY = 128 };
    uint8_t lightSpecMask = 0, lightDiffMask = 0; // bit i = 1 iff light i has non-zero specular / diffuse product
    uint8_t triRem = 3; // separate-triangles countdown (3 - vertexCount % 3); avoids % 3 in addVertex
    Vector lightVector[4], halfVector[4];
    uint32_t lightColor[4] = {};
    uint8_t shininess[128] = {};

    uint16_t viewport[4] = { 0, 0, 256, 192 };
    uint16_t viewportNext[4] = { 0, 0, 256, 192 };

    int32_t posResult[4] = {};
    int16_t vecResult[3] = {};


    static uint32_t rgb5ToRgb6(uint16_t color);
    static Vertex intersection(Vertex *vtx1, Vertex *vtx2, int32_t val1, int32_t val2);
    static bool clipPolygon(Vertex *unclipped, Vertex *clipped, uint8_t *size);

    void processVertices();
    void addVertex();
    void addPolygon();
    void wsReset(); // (dec05-gasm, gpu_3d.cpp "wsSide": forget this engine's two polygon buffers' W shifts)
    void wsAdd();   // (the same: record the shift of the polygon going in now)

    void mtxModeCmd(uint32_t param);
    void mtxPushCmd();
    void mtxPopCmd(uint32_t param);
    void mtxStoreCmd(uint32_t param);
    void mtxRestoreCmd(uint32_t param);
    void mtxIdentityCmd();
    void mtxLoad44Cmd(const uint32_t *params);
    void mtxLoad43Cmd(const uint32_t *params);
    void mtxMult44Cmd(const uint32_t *params);
    void mtxMult43Cmd(const uint32_t *params);
    void mtxMult33Cmd(const uint32_t *params);
    void mtxScaleCmd(const uint32_t *params);
    void mtxTransCmd(const uint32_t *params);
    void colorCmd(uint32_t param);
    void normalCmd(uint32_t param); void geomNormalSlow(uint32_t param); void geomVertexSlow(Vertex *v); static void geomArmCode(); // (W1.2, geom_arm.cpp)
    void texCoordCmd(uint32_t param);
    void vtx16Cmd(const uint32_t *params);
    void vtx10Cmd(uint32_t param);
    void vtxXYCmd(uint32_t param);
    void vtxXZCmd(uint32_t param);
    void vtxYZCmd(uint32_t param);
    void vtxDiffCmd(uint32_t param);
    void polygonAttrCmd(uint32_t param);
    void texImageParamCmd(uint32_t param);
    void plttBaseCmd(uint32_t param);
    void difAmbCmd(uint32_t param);
    void speEmiCmd(uint32_t param);
    void lightVectorCmd(uint32_t param);
    void lightColorCmd(uint32_t param);
    void shininessCmd(const uint32_t *params);
    void beginVtxsCmd(uint32_t param);
    void swapBuffersCmd(uint32_t param);
    void viewportCmd(uint32_t param);
    void boxTestCmd(const uint32_t *params);
    void posTestCmd(const uint32_t *params);
    void vecTestCmd(uint32_t param);

    void addEntry(uint8_t command, uint32_t param);
    __attribute__((noinline)) void addEntry(Entry entry) { addEntry(entry.command, entry.param); }

    // M6 geometry: state derived from the registers above (not in the state file; rebuilt by loadState)
    struct LightTerm { int16_t amb[3], diff[3], spec[3]; };
    LightTerm lightTerm[4] = {}; // packed per-light colour products (72 B = 2.25 D-cache lines)
    void updateLightTerms();
    void clipPolygonSlow(int size);
    __attribute__((noinline)) void writeGxFifoSlow(uint32_t value);
    void writeGxFifoOne(uint32_t value); // writeGxFifo's body (gx1: shared with writeGxFifoRun)
    bool gxNeedDrain() const;
    void writeGxFifoRunPaced(const uint32_t *words, uint32_t n); // gx1's writeGxFifoRun: with gxfast=1 only

    // geom2: one command's work (runCommands and the replay); the skip-mode pieces
    uint32_t runVertexPairs(const Entry *first, uint32_t n);
    void execCommand(uint32_t command, uint32_t param, const uint32_t *params);
    __attribute__((noinline)) void execCommandSlow(uint32_t command, uint32_t param, const uint32_t *params);
    __attribute__((noinline)) void normalTexCoord(int32_t nx, int32_t ny, int32_t nz);
    uint32_t lightOf(int32_t tx, int32_t ty, int32_t tz) const; // normalCmd's lighting of a transformed normal
    __attribute__((noinline)) uint32_t lightOfSpec(int32_t tx, int32_t ty, int32_t tz) const;
    __attribute__((noinline)) void runCommandsSkip();
    // geom3: skip mode's matrix commands: their GXSTAT effects and the log (skipMatrix), one logged command's effect
    // on the matrices (mtxApply), the live matrices brought up to the last one executed (mtxCatchUp), a test
    void skipMatrix(uint32_t command, uint32_t param, uint32_t word);
    void mtxApply(uint32_t op, const uint32_t *params);
    void mtxCatchUp();
    __attribute__((noinline)) void skipTest(uint32_t command, uint32_t param, const uint32_t *params);
    __attribute__((noinline)) void compact();
    bool compactLive();         // compact's backward pass and its run of what it found (false: the lists were full)
    int stripUse(int slot, uint32_t n) const; // 1: a vertex before any BEGIN_VTXS in its first n commands, -1: a
                                              // BEGIN_VTXS first, 0: neither
    template <bool InSkip>
    void batchEnd(uint32_t head, uint32_t size, uint32_t pipe, uint32_t cycles);
    __attribute__((noinline)) bool addVertexSlow();
    __attribute__((noinline)) void materialiseOutSlow();
    void settleClockwise();
    void finishList();          // swapBuffers' work on the finished in-lists (the last vertices, the W shifts)
    bool recAlloc();

    // dec05-geom: the skim's state is static (gpu_3d.cpp skimSt: one open skim at a time, the emulator's one engine's;
    // a second engine in a test program starts none while another's is open), so that this class keeps its layout
    enum { SKIM_WIN = 24 };             // entries kept per polygon of the window (a quad of NORMAL + COLOR + TEXCOORD +
                                        // VTX_16 vertices is 20)
    struct SkimSlot {                   // one polygon of the window: the state at its start and its commands' entries
        int32_t x, y, z;                // savedVertex's coordinates
        uint32_t tex, col;              // the last TEXCOORD word and COLOR / NORMAL word of the skim before it
        uint32_t hasTex, colCmd;        // (hasTex: non-zero when there is one; colCmd: 0x20, 0x21 or 0 for none)
        uint32_t *end;                  // past its last entry (the slot being filled: sk.w)
        uint32_t ent[SKIM_WIN][2];      // (command, word) per FIFO entry
    };
    struct alignas(8) SkimCtx {         // the loop's registers (geom_skim_loop reads and writes them by offset)
        int32_t x, y, z;                //  0: the coordinates the next vertex command starts from
        int32_t a, b, c;                // 12: the plane's form: a vertex is beyond the plane when
        int64_t nthr;                   // 24: nthr + a x + b y + c z < 0
        uint32_t tex, col;              // 32: the skim's last TEXCOORD and COLOR / NORMAL so far (applied when it ends),
        uint32_t hasTex, colCmd;        // 40: as SkimSlot's
        uint32_t *w;                    // 48: where the next entry is kept
        uint32_t k;                     // 52: vertices still to come of the polygon being formed
        uint32_t size;                  // 56: 3 or 4: the vertices of a polygon
        SkimSlot *cur;                  // 60: the window's slot of the polygon being formed
        uintptr_t sum;                  // 64: the two slots' addresses added (the other slot: sum - cur)
        uint32_t polys;                 // 68: whole polygons skimmed since the skim's start
        const Entry *eEnd;              // 72: the end of the loop's run of entries (the loop's third argument)
        uint32_t n16;                   // 76: the VTX_16 commands the loop took (two entries each)
        const Entry *e;                 // 80: where the loop stopped
    };
    struct SkimState {
        SkimCtx sk;
        SkimSlot win[2];
        Gpu3D *owner;                   // the engine whose skim is open
        uint8_t trail;                  // the polygon being formed is executed as it comes,
        uint8_t k;                      // this many of its vertices so far
        uint8_t backoff, pad_;          // dropped polygons passed over before the next try (after skims that
                                        // did not pay: 1, 3, 7, ... 127, 254; counted down in skimArm)
        int16_t s0, t0, svS0, svT0;     // at the skim's start: s, t, savedVertex.s / .t
        uint32_t color0;                // and savedVertex.color
        int vc0;                        // vertexCount at its start
    };
    static SkimState skimSt;
    void skimInit();                    // skimArm from the switch (the standalone builds: theirs to set)
    void skimEnter();
    void skimFlip();
    void skimTrailBegin();
    void skimPlay(const SkimSlot *slot);
    void skimExec(uint32_t command, uint32_t param, uint32_t param1);
    uint32_t skimLoopC(const Entry *buf, uint32_t &i, uint32_t msk, uint32_t &avail, uint32_t &left, bool one);
    uint32_t skimSlow(uint32_t budget, uint32_t stop, uint32_t n);
    uint32_t skimStream(const uint8_t *c, const uint32_t *&wr, uint32_t i, uint32_t lim);
    uint32_t skimRun(uint32_t budget);
public:
    static SkimStats skimStats;
    bool skimming() const { return skimPlane != 0; }
private:
    // the big arrays, after everything the hot paths touch
    Matrix coordinateStack[32], directionStack[32];
    Vertex vertices1[6144], vertices2[6144];
    _Polygon polygons1[2048], polygons2[2048];

    // geom2: the state a replay starts from. Everything the command handlers read or write but the FIFO and the
    // lists themselves (the lists' counts are in it: a stretch can start mid-frame, on top of a partly built list)
#define GEOM_SNAP_FIELDS(X) \
    X(matrixMode) X(clipDirty) X(projection) X(projectionStack) X(coordinate) X(direction) X(texture) \
    X(textureStack) X(clip) X(coordinateStack) X(directionStack) X(gxStat) X(testQueue) X(matrixQueue) \
    X(vertexCountIn) X(processCount) X(polygonCountIn) X(savedVertex) X(savedPolygon) X(s) X(t) X(vertexCount) \
    X(clockwise) X(polygonType) X(textureCoordMode) X(polygonAttr) X(enabledLights) X(renderBack) X(renderFront) \
    X(diffuseColor) X(ambientColor) X(specularColor) X(emissionColor) X(shininessEnabled) X(lightSpecMask) X(lightDiffMask) X(triRem) X(lightVector) \
    X(halfVector) X(lightColor) X(shininess) X(viewport) X(viewportNext) X(posResult) X(vecResult) X(lightTerm)
#define GEOM_SNAP_DECL(f) decltype(Gpu3D::f) f;
    struct Snap { GEOM_SNAP_FIELDS(GEOM_SNAP_DECL) };
#undef GEOM_SNAP_DECL
    Snap snap[2], snapCur;      // snap[recIn]: the stretch being skipped; snap[recIn ^ 1]: the pending out-lists'
    uint32_t planFrame = 0, lastSwapFrame = 0, swapPeriod = 1;
    // geom3: the matrix commands executed in the stretch being skipped, in order, one word each: bits 0-3 the command
    // - 0x10 (0x11-0x1C), 4-5 the matrix mode it ran in, 6-11 the stack slot it used (63: a PUSH/POP that moved
    // nothing; 0 for the one-slot stacks), 16-31 its first word in the recording
    // (mtxOps, mtxOpN, mtxOpDone: with the FIFO's state above)
    // geom3: the stretch's commands that set state no vertex command sets (POLYGON_ATTR, TEXIMAGE_PARAM, PLTT_BASE,
    // the material and the lights, SWAP_BUFFERS, VIEWPORT, POS_TEST): its first word << 16 | the command. Full: the
    // compaction replays the whole stretch instead (stateFull)
    // (stateLog, stateN, stateFull: with the FIFO's state above)
    // geom3 step 2: in skip mode the FIFO is the recording's tail, the ring is not used (fifo.count still counts the
    // entries, the pipe as before): every entry is appended to the recording as it comes (skipRun, addEntry), the
    // batches walk it (runCommandsSkip). execC / execW: the commands and words executed; groupCmd / groupRem: the
    // last command's byte and the entries still to come when its entries are not all in (a group: a command's first
    // entry and as many after it as it takes parameters, whatever their command bytes; a byte that differs from the
    // group's cannot be kept so: built as usual from there). Moved to the ring and back when skip mode ends and starts
    // (execC, execW, groupCmd, groupRem: with the FIFO's state above)
    bool ringToRec();
    void recToRing();
    void skipRun(const uint32_t *p, uint32_t n);
    // dec05-geom round 2: the fast timing's delivery while every stretch is recorded (gpu_3d.cpp "lazyRun")
    static void lazyTabInit();
    bool lazyFastOk() const;
    bool lazyClean() const;
    const uint32_t *lazyRun(const uint32_t *p, const uint32_t *end);
    void lazyFlush();
    bool writeGxFifoLazy(uint32_t v);
    void gxDrainSkipWord();
    const uint32_t *skipRunLazy(const uint32_t *p, const uint32_t *end, uint32_t *how);
    void lazyEnd(uint32_t n);
    uint8_t lazyPart = 0, lazyCount = 0;       // parameters of the packed word's command gathered in lazyBuf (gxPending set with it)
    // the CLIPMTX reads that computed the clip matrix in the stretch being recorded: the commands executed before each
    enum { GEOM_CLIPRD = 512 };
    uint16_t clipRdN = 0;
    uint16_t clipRd[GEOM_CLIPRD];
    uint32_t lazyBuf[32];
    void skipOne(uint32_t value); // a CPU GXFIFO store in skip mode
    void skipCommand(uint32_t command, uint32_t kind, uint32_t at);
    uint32_t frontCmd() const { return (geomFlags & GF_SKIP) ? recCmd[recIn][execC] : fifo.frontCommand(); }
#ifdef GEOM_CHECK
public:
    Entry fifoAt(uint32_t i);   // the FIFO's entry i in either form (the check build's comparisons)
private:
#endif
public:
    uint32_t needCap = GEOM_NEED;       // geom3: the compaction's list (tests: 0 = always the full state replay)
private:
    // geom3: GXSTAT written with bit 15 while skipping (bits 13 and 15 cleared): the index of the command after it, per
    // recording (a replay clears them there: the projection stack's PUSH/POP read bit 13); more: built as usual
    enum { GEOM_STATCLR = 16 };
    uint16_t statClr[2][GEOM_STATCLR] = {};
    uint8_t statClrN[2] = {};
    void snapTake(Snap &s);
    void snapRestore(const Snap &s);
    enum { REPLAY_IN, REPLAY_OUT, REPLAY_STATE };
    void replay(int slot, int how);
#ifdef V35_LIVE
public:
    void replayPrefix35(const void *vp, uint8_t ws, Vertex *vertDst, _Polygon *polyDst, bool preserveTail);
    void replayPrefixFast35(const void *vp, uint8_t ws, Vertex *vertDst, _Polygon *polyDst);
    void *saveScratch35() const { return recWord[0]; }
private:
#endif
    // dec06-plat60: static DMA3 display-list cache (lazily allocated; zero overhead when unused)
    enum {
        DL_MAX_ENTRIES = 256,
        DL_HASH_N = 512,
        DL_CMD_ARENA = 49152,
        DL_WORD_ARENA = 49152,
        DL_MAX_CHUNKS = 3072,
        DL_F_VALID = 1,
        DL_F_REJECT = 2,
        DL_F_AABB = 4,
        DL_F_BEGIN = 8,
        DL_F_VERTEX = 16,
        DL_F_ENDS_STRIP = 32,
        DL_F_TEXMODE3 = 64,
        DL_F_STATE = 128, // a command skip mode logs for the compaction (skipEnt kind 6: POLYGON_ATTR .. SPE_EMI)
        DLC_F_AABB = 1,
        DLC_F_BEGIN = 2,
        DLC_F_MAT = 4,
        DLC_F_TEXMODE3 = 8,
        DLC_F_MIDPOLY = 16,
        DLE_VALID = 1, DLE_BEGIN = 2, DLE_TEX = 4, DLE_COLOR = 8, DLE_NORMAL = 16
    };
    // A mesh with no change to materials and at most one BEGIN, first, can leave
    // its final registers directly when culled (dlApplySummary). Offsets fit in
    // the fixed arenas, and only boxes that fit in int16 are tested (dlBuild).
    static_assert(DL_CMD_ARENA <= 0xFFFF && DL_WORD_ARENA <= 0xFFFF, "display list offsets");
    struct DlExit {
        uint32_t tex, color;
        int16_t x, y, z;
        uint8_t flags, begin;
    };
    struct DlChunk {
        uint16_t cmdOff, cmdEnd, wordOff, nVtx;
        int16_t  minX, maxX, minY, maxY, minZ, maxZ;
        uint8_t  flags;
        uint16_t quad; // 0 = untried, 0xffff = ordinary replay, otherwise bank index + 1
        DlExit   exit;
    };
    struct DlQuad {
        int16_t x0, x1, y0, z0, y1, z1;
        uint32_t normal; // bit 31 = write NORMAL, bit 30 = first edge along Y/Z
        uint32_t tex[4];
    };
    struct DlQuadBank {
        uint32_t used;
        DlQuad data[2048];
        bool exhausted; // retry after the last recording releases its references
    };
    DlQuadBank *quadBank();
    bool compileQuads(DlChunk *ch, const uint8_t *cmd, const uint32_t *word);
    bool replayQuads(DlChunk *ch, const uint8_t *cmd, const uint32_t *word);
    struct DlEntry {
        uint32_t srcAddr, nWords;
        uint32_t initPacked, endPacked;
        uint16_t cmdOff, nCmds;
        uint16_t wordOff, nWordsUnp;
        uint16_t page0, page1;
        uint16_t chunkOff, nChunks;
        int16_t  minX, maxX, minY, maxY, minZ, maxZ;
        DlExit   exit;
        uint8_t  flags;
        bool     shortStrip; // dec12-harvest: never culled whole (Gpu3D::replayDlRef)
        uint16_t nVtx;       // dec12-harvest: its vertex commands (the vertex RAM a culled walk may fill: replayDlRef)
    };
    static_assert(sizeof(DlChunk) <= 40 && sizeof(DlEntry) <= 68, "display list arena budget");
    struct DlFrustum {
        int32_t A[6], B[6], C[6];
        int64_t D[6];
        bool valid;
    };
    void     *dlArena = nullptr;
    DlEntry  *dlEntries = nullptr;
    DlChunk  *dlChunks = nullptr;
    uint8_t  *dlCmds = nullptr;
    uint32_t *dlWords = nullptr;
    uint16_t *dlHash = nullptr; // 0 = empty, 0xFFFF = tombstone, 1..DL_MAX_ENTRIES = entry index + 1
    uint32_t  dlN = 0, dlChunkUsed = 0, dlCmdUsed = 0, dlWordUsed = 0;
    uint32_t  dlSkipPages[32] = {}; // Main RAM 4KB pages seen written dynamically (never write-guard again)
    // Open contiguous Main-RAM DMA3 run being coalesced before resolving into dlHash. dec12-harvest: open only while a
    // stretch is recorded (GF_SKIP): tryDlRef opens one only then, and skip mode ends only in materialiseIn, which
    // closes it first, and in loadState (dlReset); replay and the compaction put the flags back. So the GXFIFO paths
    // (addEntry, writeGxFifo, writeGxFifoRun) test it inside their skip branch only (tests/suites/dl_cache checks it)
    uint32_t  dlOpenSrc = 0, dlOpenWords = 0, dlOpenInitPk = 0, dlOpenSlotIdx = 0;
    const uint32_t *dlOpenPtr = nullptr;
    bool      dlAllocFail = false;
    bool      recHasDlRef[2] = {};
    bool dlAlloc(); public: static constexpr size_t DL_AGES = 1024 * sizeof(uint16_t); static constexpr size_t dlHeapBytes() { return (((size_t)DL_MAX_ENTRIES * sizeof(DlEntry) + 15) & ~15u) + (((size_t)DL_MAX_CHUNKS * sizeof(DlChunk) + 15) & ~15u) + (((size_t)DL_CMD_ARENA + 16 + 15) & ~15u) + (size_t)DL_WORD_ARENA * sizeof(uint32_t) + (size_t)DL_HASH_N * sizeof(uint16_t) + DL_AGES + sizeof(DlQuadBank); } private:   /* (dlAlloc's block, devices.h nds_dl_cache_heap_bytes. One line: the PGO profile of gpu_3d.cpp holds line numbers) */
    void dlCloseOpen();
    int  dlBuild(DlEntry *e, uint32_t srcAddr, uint32_t initPacked, const uint32_t *words, uint32_t nWords);
    void dlBuildFrustum(DlFrustum &f) const;
    static int dlTestAabb(const DlFrustum &f, int32_t x0, int32_t x1, int32_t y0, int32_t y1, int32_t z0, int32_t z1);
    void dlCountVtx(uint32_t nv);
    bool dlApplySummary(const DlExit &x, uint32_t nv);
    void dlApplyExit(const DlEntry *e, bool isStateOnly);
    void dlSkipCmds(const uint8_t *dc, const uint8_t *dend, const uint32_t *dw); // dec12-harvest: a culled list's commands but its vertices
    bool dlNextBreaksStrip(const uint8_t *cp, const uint8_t *end, const uint32_t *wp) const;
    void replayDlRange(const uint8_t *dc0, uint32_t cStart, uint32_t cEnd, const uint32_t *dw, uint32_t totalCmds);
    void replayDlRef(uint32_t dlId, int how, const uint8_t *nextCp, const uint8_t *recEnd, const uint32_t *nextW);
public:
    // dec12-harvest: open runs closed by a store into them (tests). Last, with the cache's fields: a member added
    // in front of the others moves their offsets and changed the code of untouched functions (addPolygon +9.8K
    // instructions a frame on MKDS, DEVNOTES dec12-harvest)
    uint32_t dlWatchCloses = 0;
    // geom-eager (DEVNOTES "geom-eager"): the fast timing's direct loop (its two fields: after stretchRecorded)
    bool directOk() const;
    __attribute__((noinline)) const uint32_t *directRun(const uint32_t *p, const uint32_t *end);
    __attribute__((noinline)) const uint32_t *directPass(const uint32_t *p, const uint32_t *end, uint32_t elim, bool &live, bool mid);
    __attribute__((noinline)) const uint32_t *directFast(const uint32_t *p, const uint32_t *end, uint32_t elim, bool &live);
    void directBook(uint32_t V0, uint32_t pipe0);
    const uint32_t *directWord(const uint32_t *p, const uint32_t *end, bool &live);
    __attribute__((noinline)) bool directCatch();
    __attribute__((noinline, noclone)) bool directSlow(uint32_t command, uint32_t param);
    __attribute__((noinline)) bool directSkip();
    ~Gpu3D();
};

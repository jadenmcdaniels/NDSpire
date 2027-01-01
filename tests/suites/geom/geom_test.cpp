/* tests/suites/geom: the M6 geometry kernels (geom_kernels.h) against their 64-bit references, plus (when built with
 * GEOM_CHECK via NDSPIRE_GEOM_REF) the geometry engine (Gpu3D) against the oracle (NDSPIRE_GEOM_REF/geom_ref.cpp,
 * NooDS's code as it was) on synthetic command streams: every call goes to both engines and geom_check.cpp compares
 * everything after it (side effects, registers, matrices, stacks, lists; whole buffers and FIFO at every swap). */
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
/* fast-gates: the ARM run's fixture files carry an "arm-" prefix, so the host and ARM targets can run at the same
 * time (SUITE_<name>_SPLIT in the .mk; the host's paths are unchanged) */
#ifdef __arm__
#define TGT "arm-"
#else
#define TGT ""
#endif
#include "../../../src/noods/core/gpu/gpu_3d.h"
#ifdef GEOM_CHECK
#include "geom_ref.h"
#include "../../../src/video/geom/geom_check.h"
#include "../../../src/prof/prof.h"
#endif
#include "../../../src/video/geom/geom_kernels.h"
#include "../../../src/noods/core/settings.h"
extern "C" {
#include "check.h"
}

int Settings::highRes3D = 0;

static uint32_t rng = 1;
static uint32_t rnd() { rng = rng * 1664525u + 1013904223u; return rng ^ (rng >> 15); }
static uint64_t rnd64() { return ((uint64_t)rnd() << 32) | rnd(); }

#ifdef GEOM_CHECK
static Gpu3D *g;

static const uint8_t counts[0x80] = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 1, 1, 1, 0, 16, 12, 16, 12, 9, 3, 3, 0, 0, 0,
    1, 1, 1, 2, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 1, 1, 1, 1, 32, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 3, 2, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
};

// The machine around the engine: a pending GPU3D_COMMANDS event, the CPU halt bit
static bool pending, halted;
static uint64_t swaps, halts;
static void effects() {
    for (uint32_t i = 0; i < g->fx.n && i < 64; i++) {
        uint32_t c = g->fx.ev[i] >> 24;
        if (c == GFX_SCHED) pending = true;
        if (c == GFX_HALT) { halted = true; halts++; }
        if (c == GFX_UNHALT) halted = false;
    }
}
// geom2: skip mode under the oracle (skipChaos): after calls, skip mode switched on or off at random, the lists
// swapped out unbuilt built at random (as the rasteriser would read them), each frame after its swap skipped with
// probability 2/3; the check build compares every call and every list a replay builds
static int skipChaos;
static uint64_t skipToggles;
static void chaos(bool swapped) {
    if (!skipChaos) return;
    uint32_t r = rnd();
    if (swapped) { g->setSkip(r % 3 != 0); if ((r >> 8) % 4 == 0) g->materialiseOut(); return; }
    if (r % (uint32_t)skipChaos == 0) { g->setSkip(!g->skipping()); skipToggles++; }
    else if (r % 61 == 1) g->materialiseOut();
}
// dec05-geom round 2: the lazy path under the oracle (lazyOn; lazyOn 2: one plan in four leaves the stretch unbuilt
// at its swap). The engine records every stretch and builds it at its swap; a frame's plan comes after every swap and
// after anything that built the stretch early (a state save), as the emulator's comes before every frame.
static int lazyOn;
static uint64_t lazyPlans, lazySaves, lazyReads, lazySkipped;
static void lazyPlan() {
    if (!lazyOn) return;
    g->geomAuto = lazyOn == 2 && rnd() % 4 == 0;
    g->geomPlan(g->geomAuto ? rnd() : ~0u);
    lazyPlans++;
}
static void run() { // one scheduled batch, and the swap at V-blank when the engine halted on SWAP_BUFFERS
    if (pending) { pending = false; g->runCommands(); effects(); chaos(false); }
    if (g->shouldSwap()) {
        uint32_t k0 = g->skipStats.skippedSwaps;
        g->swapBuffers(); effects(); swaps++; chaos(true);
        lazySkipped += g->skipStats.skippedSwaps - k0;
        if (lazyOn == 2 && rnd() % 3 == 0) g->materialiseOut(); // (the rasteriser reads some of the unbuilt ones)
        lazyPlan();
    }
}
static void drain() { for (int i = 0; i < 100000 && (pending || g->shouldSwap()); i++) run(); }
static int runProb = 2; // 1 in runProb writes is followed by a batch (FIFO fill levels)
static bool sameState();
static int lazyEvery; // round 2: after every write, the registers read (1) and the state saved against the oracle's (2)
static uint64_t lazyStateBad;
static void afterWrite() {
    effects();
    chaos(false);
    while (halted && (pending || g->shouldSwap())) run();
    if (rnd() % runProb == 0) run();
    if (lazyEvery) {
        g->readGxStat();
        g->readPosResult(rnd() & 3);
        g->readVecResult(rnd() % 3);
        g->readClipMtxResult(rnd() & 15);
        g->readVecMtxResult(rnd() % 9);
        if (rnd() % 16 == 0) g->readRamCount();
        lazyReads++;
        if (lazyEvery == 2) {
            if (!sameState()) lazyStateBad++;
            lazySaves++;
            lazyPlan(); // (the save built the stretch: recorded again from here)
        }
    }
}

// gx1: runMode 1 sends the GXFIFO words as a DMA would, through Gpu3D::writeGxFifoRun in runs of 1-300 words with
// no batch between the words of a run (the check wrapper feeds the oracle word by word and compares after the run)
static int runMode;
static uint32_t rbuf[4096];
static uint32_t rlen;
static uint64_t runCalls;
static void flushRun() {
    uint32_t at = 0;
    while (at < rlen) {
        uint32_t n = 1 + rnd() % ((rnd() & 3) ? 300 : 8);
        if (n > rlen - at) n = rlen - at;
        g->writeGxFifoRun(rbuf + at, n);
        runCalls++;
        at += n;
        afterWrite();
    }
    rlen = 0;
}
static void gxfifo(uint32_t v) {
    if (!runMode) { g->writeGxFifo(~0u, v); afterWrite(); return; }
    rbuf[rlen++] = v;
    if (rlen == 4096) flushRun();
}

// Send one command: through the packed GXFIFO port or the command's own port (both paths), parameters after it
static void port(uint8_t c, uint32_t v) {
    if (runMode) flushRun();
    switch (c) {
        case 0x10: g->writeMtxMode(~0u, v); break; case 0x11: g->writeMtxPush(~0u, v); break;
        case 0x12: g->writeMtxPop(~0u, v); break; case 0x13: g->writeMtxStore(~0u, v); break;
        case 0x14: g->writeMtxRestore(~0u, v); break; case 0x15: g->writeMtxIdentity(~0u, v); break;
        case 0x16: g->writeMtxLoad44(~0u, v); break; case 0x17: g->writeMtxLoad43(~0u, v); break;
        case 0x18: g->writeMtxMult44(~0u, v); break; case 0x19: g->writeMtxMult43(~0u, v); break;
        case 0x1A: g->writeMtxMult33(~0u, v); break; case 0x1B: g->writeMtxScale(~0u, v); break;
        case 0x1C: g->writeMtxTrans(~0u, v); break; case 0x20: g->writeColor(~0u, v); break;
        case 0x21: g->writeNormal(~0u, v); break; case 0x22: g->writeTexCoord(~0u, v); break;
        case 0x23: g->writeVtx16(~0u, v); break; case 0x24: g->writeVtx10(~0u, v); break;
        case 0x25: g->writeVtxXY(~0u, v); break; case 0x26: g->writeVtxXZ(~0u, v); break;
        case 0x27: g->writeVtxYZ(~0u, v); break; case 0x28: g->writeVtxDiff(~0u, v); break;
        case 0x29: g->writePolygonAttr(~0u, v); break; case 0x2A: g->writeTexImageParam(~0u, v); break;
        case 0x2B: g->writePlttBase(~0u, v); break; case 0x30: g->writeDifAmb(~0u, v); break;
        case 0x31: g->writeSpeEmi(~0u, v); break; case 0x32: g->writeLightVector(~0u, v); break;
        case 0x33: g->writeLightColor(~0u, v); break; case 0x34: g->writeShininess(~0u, v); break;
        case 0x40: g->writeBeginVtxs(~0u, v); break; case 0x41: g->writeEndVtxs(~0u, v); break;
        case 0x50: g->writeSwapBuffers(~0u, v); break; case 0x60: g->writeViewport(~0u, v); break;
        case 0x70: g->writeBoxTest(~0u, v); break; case 0x71: g->writePosTest(~0u, v); break;
        case 0x72: g->writeVecTest(~0u, v); break;
        default: g->writeGxFifo(~0u, v); break;
    }
    afterWrite();
}
static uint32_t pk[4];
static uint32_t pp[4][32];
static int npk;
static void flushPacked() {
    if (!npk) return;
    uint32_t word = 0;
    for (int i = 0; i < npk; i++) word |= pk[i] << (8 * i);
    gxfifo(word);
    for (int i = 0; i < npk; i++)
        for (int j = 0; j < counts[pk[i] & 0x7F]; j++) gxfifo(pp[i][j]);
    npk = 0;
}
static void cmd(uint8_t c, const uint32_t *p) {
    int n = c < 0x80 ? counts[c] : 0;
    if (rnd() & (runMode ? 7 : 1)) { // the command's own port (a zero-parameter command takes one write of anything)
        flushPacked();
        if (n == 0) port(c, rnd());
        for (int i = 0; i < n; i++) port(c, p[i]);
    }
    else {           // packed: up to four commands per word
        pk[npk] = c;
        for (int i = 0; i < n; i++) pp[npk][i] = p[i];
        if (++npk == 4 || (rnd() & 3) == 0) flushPacked();
    }
}
static void cmd0(uint8_t c) { cmd(c, nullptr); }
static void cmd1(uint8_t c, uint32_t a) { cmd(c, &a); }
static void cmd2(uint8_t c, uint32_t a, uint32_t b) { uint32_t p[2] = { a, b }; cmd(c, p); }
static void cmd3(uint8_t c, uint32_t a, uint32_t b, uint32_t d) { uint32_t p[3] = { a, b, d }; cmd(c, p); }
static void finish() { flushPacked(); if (runMode) flushRun(); drain(); }

static bool readRam = true; // geom3: off: no RAM_COUNT in the random reads (whole frames stay skipped)
static void reads() {
    if (runMode) flushRun();
    g->readGxStat();
    for (int i = 0; i < 4; i++) g->readPosResult(i);
    for (int i = 0; i < 3; i++) g->readVecResult(i);
    for (int i = 0; i < 16; i++) g->readClipMtxResult(i);
    for (int i = 0; i < 9; i++) g->readVecMtxResult(i);
    if (readRam) g->readRamCount(); // (geom3: last: in skip mode it builds the lists, the matrix reads catch up)
}

static void drop(Gpu3D *e) { e->ref->~GeomRef(); free(e->ref); e->~Gpu3D(); free(e); }
static bool needFull; // geom3: every compaction through the full state replay
static void fresh() {
    if (g) drop(g);
    g = new (calloc(1, sizeof(Gpu3D))) Gpu3D(nullptr); // zeroed, as the emulator's Core is
    g->geomLazy = lazyOn ? (lazyOn == 3 ? 1 : 2) : 0; // (2: always; lazyOn 3: the policy, geomLazy 1)
    if (needFull) g->needCap = 0;
    pending = halted = false;
    npk = 0;
}

static uint32_t fx12(int v) { return (uint32_t)v; }
static int32_t smallM() { return (int32_t)(rnd() % 0x2001) - 0x1000; }
static int32_t anyM() {
    switch (rnd() % 4) {
        case 0: return smallM();
        case 1: return (int32_t)(rnd() % 0x40001) - 0x20000;
        case 2: return (int32_t)rnd();
        default: { static const int32_t e[] = { 0, 1, -1, 0x1000, -0x1000, 0x7FFFFFFF, (int32_t)0x80000000, 0x10000, 0x7FFF };
                   return e[rnd() % 9]; }
    }
}
static void loadMatrix(bool extreme) {
    uint32_t p[16];
    for (int i = 0; i < 16; i++) p[i] = fx12(extreme ? anyM() : smallM());
    if (!extreme) { p[0] = 0x1000 + smallM() / 4; p[5] = 0x1000 + smallM() / 4; p[10] = 0x1000; p[15] = 0x1000; }
    cmd(0x16, p);
}
static uint32_t vtx16a() { return (uint32_t)(uint16_t)(int16_t)(rnd() % 0x4000 - 0x2000) | (uint32_t)(uint16_t)(int16_t)(rnd() % 0x4000 - 0x2000) << 16; }

// A perspective projection with near/far planes that put vertices on both sides of every plane
static void perspective() {
    cmd1(0x10, 0); // projection
    uint32_t p[16] = { 0x1000, 0, 0, 0,  0, 0x1555, 0, 0,  0, 0, (uint32_t)-0x1020, (uint32_t)-0x1000,
                       0, 0, (uint32_t)-0x100, 0 };
    cmd(0x16, p);
    cmd1(0x10, 2); // position and vector
    cmd0(0x15);
    cmd3(0x1C, fx12(0), fx12(0), fx12(-0x3000));
}

static void someVertices(int n, int fmt) {
    for (int i = 0; i < n; i++) {
        if (rnd() % 3 == 0) cmd1(0x20, rnd() & 0x7FFF);
        if (rnd() % 2 == 0) cmd1(0x21, rnd() & 0x3FFFFFFF);
        if (rnd() % 2 == 0) cmd1(0x22, rnd());
        int f = fmt >= 0 ? fmt : (int)(rnd() % 6);
        switch (f) {
            case 0: cmd2(0x23, vtx16a(), rnd() % 0x4000 - 0x2000); break;
            case 1: cmd1(0x24, rnd() & 0x3FFFFFFF); break;
            case 2: cmd1(0x25, vtx16a()); break;
            case 3: cmd1(0x26, vtx16a()); break;
            case 4: cmd1(0x27, vtx16a()); break;
            default: cmd1(0x28, rnd() & 0x3FFFFFFF); break;
        }
    }
}

static uint64_t diffsBefore;
static void scenario(const char *name) {
    finish();
    reads();
    bool ok = geomCheckStats.diffs == diffsBefore;
    if (!ok) printf("geom: scenario %s: %llu differences\n", name, (unsigned long long)(geomCheckStats.diffs - diffsBefore));
    CHECK(ok);
    diffsBefore = geomCheckStats.diffs;
}

static void testMatrices() {
    fresh();
    for (int mode = 0; mode < 4; mode++) {
        cmd1(0x10, mode);
        for (int i = 0; i < 34; i++) { loadMatrix(i & 1); cmd0(0x11); reads(); } // push past the end: overflow
        for (int i = 0; i < 36; i++) { cmd1(0x12, (rnd() % 64)); reads(); }        // pop, offsets -32..31: underflow
        for (int i = 0; i < 40; i++) { cmd1(0x13, rnd() & 0x3F); cmd1(0x14, rnd() & 0x3F); }
        g->writeGxStat(0xFFFFFFFF, BIT(15)); afterWrite();                     // clear the error bit
        cmd0(0x15);
        loadMatrix(true);
        uint32_t p[16];
        for (int k = 0; k < 6; k++) {
            for (int i = 0; i < 16; i++) p[i] = fx12(anyM());
            cmd(0x17, p); cmd(0x18, p); cmd(0x19, p); cmd(0x1A, p);
            cmd3(0x1B, fx12(anyM()), fx12(anyM()), fx12(anyM()));
            cmd3(0x1C, fx12(anyM()), fx12(anyM()), fx12(anyM()));
            reads();
        }
        g->writeGxStat(0xFFFFFFFF, rnd()); afterWrite();
    }
    scenario("matrices");
    CHECK(g->readGxStat() != 0x12345678); // (the reads ran on both engines)
}

static uint64_t clippedSeen;
// A packed group can contain a two-word VTX_16 at any byte, and a DMA
// burst can end between any two parameter words.
static void testPackedVertices() {
    fresh();
    uint64_t submitted = geomCheckStats.submitted;
    const uint32_t groups[] = {
        0x27222622, 0x25222522, 0x27222623, 0x27222322, 0x27232622, 0x23222622,
    };
    for (unsigned burst = 1; burst <= 7; ++burst) {
        uint32_t words[48];
        unsigned n = 0;
        for (uint32_t group : groups) {
            words[n++] = group;
            for (unsigned shift = 0; shift < 32; shift += 8) {
                uint8_t op = group >> shift;
                for (unsigned i = 0; i < counts[op]; ++i)
                    words[n++] = 0x10500u + 17u * shift + i;
            }
        }
        for (unsigned i = 0; i < n; i += burst) {
            g->writeGxFifoRun(words + i, std::min(n - i, burst));
            effects();
        }
        drain();
    }
    cmd1(0x50, 0);
    scenario("packed one- and two-word vertex commands split across bursts");
    // The first two groups submit two vertices, the other four submit 3, 2, 3, 2.
    CHECK_EQ_U32(geomCheckStats.submitted - submitted, 7 * 14);
}

static void testPolygons() {
    fresh();
    perspective();
    for (int lights = 0; lights <= 4; lights++)
    for (int type = 0; type < 4; type++)
    for (int cull = 0; cull < 4; cull++)
    for (int tmode = 0; tmode < 4; tmode++) {
        cmd1(0x29, ((1u << lights) - 1) | (cull << 6) | (rnd() & 0x3F3F8830u));
        cmd1(0x2A, (rnd() & 0x3FFFFFFF) | (uint32_t)tmode << 30);
        cmd1(0x2B, rnd());
        cmd1(0x30, rnd()); cmd1(0x31, rnd());
        for (int l = 0; l < 4; l++) { cmd1(0x32, (rnd() & 0x3FFFFFFF) | l << 30); cmd1(0x33, (rnd() & 0x7FFF) | l << 30); }
        if (rnd() & 1) { uint32_t sh[32]; for (int i = 0; i < 32; i++) sh[i] = rnd(); cmd(0x34, sh); }
        cmd1(0x10, 3); loadMatrix(rnd() & 1); cmd1(0x10, 2);
        if (rnd() & 1) cmd3(0x1C, fx12(smallM()), fx12(smallM()), fx12(smallM() * 4));
        cmd1(0x40, type);
        someVertices(3 + rnd() % 12, (lights + cull) % 7 == 6 ? -1 : (int)(rnd() % 6));
        if (rnd() & 1) cmd0(0x41);
    }
    cmd1(0x50, rnd() & 3);
    scenario("polygon types x culling x lights x texture coordinate modes");
}

static void testClip() {
    // Coordinates spread far past every plane, strips of both kinds, projections that give W = 0 and W < 0
    fresh();
    for (int frame = 0; frame < 6; frame++) {
        if (frame < 3) perspective();
        else { cmd1(0x10, 0); loadMatrix(true); cmd1(0x10, 2); loadMatrix(frame == 5); }
        if (frame == 4) { cmd1(0x10, 0); uint32_t p[16] = {}; p[0] = 0x1000; p[5] = 0x1000; p[10] = 0x1000; cmd(0x16, p); cmd1(0x10, 1); } // W = 0
        for (int k = 0; k < 120; k++) {
            cmd1(0x29, (rnd() & 0x3F3F8800u) | 0xC0 | (rnd() & 0xF));
            cmd1(0x40, rnd() & 3);
            for (int i = 0, n = 3 + rnd() % 10; i < n; i++) {
                int32_t s = (rnd() & 1) ? 0x7FFF : 0x1800;
                uint32_t xy = (uint32_t)(uint16_t)(int16_t)(rnd() % (2 * s) - s) | (uint32_t)(uint16_t)(int16_t)(rnd() % (2 * s) - s) << 16;
                cmd2(0x23, xy, rnd() % (2 * s) - s);
            }
        }
        // box tests on both sides of the planes, position and vector tests
        for (int k = 0; k < 40; k++) {
            cmd3(0x70, rnd(), rnd(), rnd());
            cmd2(0x71, rnd(), rnd());
            cmd1(0x72, rnd());
            reads();
        }
        cmd1(0x60, rnd()); // viewport, any (x1 < x0 wraps)
        cmd1(0x50, rnd() & 3);
        finish();
        clippedSeen += g->vertexCountOut;
    }
    scenario("clipping, W = 0 and W < 0, tests, viewports");
    CHECK(clippedSeen > 0);
}

static void testOverflow() {
    // More than 2048 polygons and 6144 vertices in one frame (lists full), the FIFO filling to the halt
    fresh();
    halts = 0;
    perspective();
    cmd1(0x29, 0xC0 | 0x1F0000);
    runProb = 64;
    for (int k = 0; k < 2600; k++) {
        cmd1(0x40, k & 3);
        someVertices(4, 0);
        if ((k & 7) == 0) g->readRamCount();
    }
    runProb = 2;
    cmd1(0x50, 0);
    scenario("list overflow, FIFO full");
    CHECK(halts > 0);
}

static void testState() {
    // A state saved mid-frame and loaded into a fresh engine (derived state rebuilt), then more frames
    fresh();
    perspective();
    cmd1(0x30, 0x7FFF7FFF); cmd1(0x31, 0x7FFF7FFF); cmd1(0x33, 0x7FFF); cmd1(0x29, 0xC1);
    cmd1(0x40, 0); someVertices(30, -1);
    finish();
    const char *path = "build/" TGT "geom_test_state.bin";
    FILE *f = fopen(path, "wb");
    CHECK(f != nullptr);
    if (!f) return;
    g->saveState(f);
    fclose(f);
    Gpu3D *old = g; g = nullptr;
    fresh();
    f = fopen(path, "rb");
    g->loadState(f); // (the check wrapper loads the oracle from the same bytes and compares everything)
    fclose(f);
    drop(old);
    someVertices(60, -1);
    cmd1(0x50, 1);
    scenario("state save and load");
}

static void testRandom(int frames, uint64_t *polys) {
    // Seeded random command streams across random states
    fresh();
    static const uint8_t cmds[] = { 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x1A, 0x1B, 0x1C,
        0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2A, 0x2B, 0x30, 0x31, 0x32, 0x33, 0x34,
        0x40, 0x41, 0x60, 0x70, 0x71, 0x72, 0x00, 0x42 };
    for (int f = 0; f < frames; f++) {
        if (rnd() % 3) perspective();
        for (int k = 0, n = 200 + rnd() % 400; k < n; k++) {
            uint32_t r = rnd() % 100;
            uint8_t c;
            if (r < 55) c = 0x23 + rnd() % 6;               // vertices
            else if (r < 70) c = 0x20 + rnd() % 3;          // colour, normal, texture coordinates
            else if (r < 76) c = 0x40;
            else c = cmds[rnd() % sizeof cmds];
            uint32_t p[32];
            for (int i = 0; i < 32; i++) p[i] = rnd();
            if (c == 0x23) { p[0] = vtx16a(); p[1] = rnd() % 0x4000 - 0x2000; }
            if (c >= 0x16 && c <= 0x1C && (rnd() & 3)) for (int i = 0; i < 16; i++) p[i] = fx12(smallM());
            if (c == 0x10) p[0] = rnd() & 3;
            if (c == 0x29 && (rnd() & 7)) p[0] |= 0xC0;
            if (c >= 0x16 && c <= 0x1C && (rnd() & 7) && f % 4 != 3) continue; // mostly keep the perspective
            cmd(c, p);
            if ((rnd() & 63) == 0) reads();
        }
        cmd1(0x50, rnd() & 3);
        finish();
        *polys += g->polygonCountOut;
    }
}

static void testSkipState() {
    // geom2: a state saved while skipping (saveState builds the lists first) and loaded into a fresh engine
    fresh();
    perspective();
    cmd1(0x30, 0x7FFF7FFF); cmd1(0x31, 0x7FFF7FFF); cmd1(0x33, 0x7FFF); cmd1(0x29, 0xC1);
    cmd1(0x40, 2); someVertices(20, -1);
    cmd1(0x50, 0);
    finish();
    g->setSkip(true);   // the next frame skipped from its start, the one before swapped out unbuilt
    cmd1(0x40, 0); someVertices(30, -1);
    cmd1(0x10, 2); cmd3(0x1C, fx12(smallM()), fx12(smallM()), fx12(smallM()));
    someVertices(12, -1);
    flushPacked(); if (runMode) flushRun();
    while (pending) run();
    const char *path = "build/" TGT "geom_test_skipstate.bin";
    FILE *f = fopen(path, "wb");
    CHECK(f != nullptr);
    if (!f) return;
    g->saveState(f);
    fclose(f);
    CHECK(!g->skipping() && !g->outPending); // (built for the save)
    Gpu3D *old = g; g = nullptr;
    fresh();
    f = fopen(path, "rb");
    g->loadState(f); // (the check wrapper loads the oracle from the same bytes and compares everything)
    fclose(f);
    drop(old);
    someVertices(60, -1);
    cmd1(0x50, 1);
    scenario("state saved while skipping");
}

static uint64_t parityKept;
static void stripVertex(int i) { // a zig-zag strip of one orientation (every triangle kept or every one culled)
    int32_t x = -0x400 + ((i >> 1) % 512) * 4, y = (i & 1) ? 0x100 : -0x100;
    cmd2(0x23, (uint32_t)(uint16_t)(int16_t)x | (uint32_t)(uint16_t)(int16_t)y << 16, 0);
}
static void testSkipParity() {
    // geom2: a triangle strip that overflows the polygon list in skip mode (NooDS stops flipping the strip's parity
    // at the overflow, skip mode cannot see it), swapped with the strip still open, and continued in the next frame
    // without BEGIN_VTXS: the parity is settled from the replayed out-lists at the first vertex. Back faces only
    // (the strip is back-facing: all of it is kept until the list is full); an odd number of flips past the
    // overflow (NooDS then culls the continuation, a parity counted on would keep it) and an even one (kept); the
    // next frame built or skipped
    fresh();
    perspective();
    uint64_t outBefore = g->skipStats.replaysOut;
    for (int pass = 0; pass < 4; pass++) {
        cmd1(0x29, 0x40 | 0x1F0000);
        g->setSkip(true);
        cmd1(0x40, 2);
        int n = 2048 + 2 + 21 + (pass & 1);
        for (int i = 0; i < n; i++) stripVertex(i);
        cmd1(0x50, 0);
        finish();                 // swapped in skip mode with the strip open
        g->setSkip(pass >= 2);    // the next frame built or skipped
        for (int i = n; i < n + 9; i++) stripVertex(i); // no BEGIN_VTXS
        cmd1(0x50, 0);
        finish();
        g->materialiseOut(); // (geom3: the second frame's lists, built from the parity its compaction started from)
        if (pass == 1) parityKept += g->polygonCountOut;
        g->setSkip(false);
    }
    scenario("strip parity across a skipped swap after a list overflow");
    CHECK(g->skipStats.replaysOut >= outBefore + 4);
}

// geom3: GXSTAT written with bit 15 while skipping (it clears the projection stack's pointer, bit 13, and the error
// bit): a projection PUSH after it moves the matrix where one before it overflowed. Every replay of the stretch (in,
// out, the compaction at its swap) must see the write between the two; the games write bit 15 twice a frame
static void testSkipStat() {
    for (int k = 0; k < 3; k++) {
        fresh();
        perspective();
        finish();
        g->setSkip(true);
        cmd1(0x10, 0); loadMatrix(false); cmd0(0x11);   // P pushed: bit 13 set
        loadMatrix(true); cmd0(0x11);                   // the slot taken: overflow (bit 15), nothing moved
        finish();
        g->writeGxStat(~0u, BIT(15)); afterWrite();     // bits 13 and 15 cleared
        loadMatrix(true); cmd0(0x11);                   // moved now
        cmd1(0x10, 2); cmd1(0x40, 0); someVertices(9, 0);
        if (k == 1) { cmd1(0x50, 0); finish(); g->materialiseOut(); }   // swapped out unbuilt, then built
        if (k == 2) { cmd1(0x50, 0); finish(); }                         // swapped and skipped on: the compaction
        cmd1(0x10, 0); cmd1(0x12, 0);                   // P popped from the slot
        finish();
        g->setSkip(false);                              // the replay of what is left
        reads();
        scenario(k == 0 ? "GXSTAT bit 15 while skipping, built after" : k == 1 ? "GXSTAT bit 15 while skipping, out-lists built"
                 : "GXSTAT bit 15 while skipping, across a skipped swap");
    }
}

// geom3: the compaction's liveness rules one by one: a skipped frame whose state at the swap depends on a command
// that a later one hides (the check compares the whole state at the swap, then the next frame is built from it and its
// lists compared); each case once with the needed list and once by the full state replay
static void mtx16(uint8_t c) { uint32_t p[16]; for (int i = 0; i < 16; i++) p[i] = fx12(smallM()); cmd(c, p); }
static void lightsOn() {
    cmd1(0x29, 0xCF | 0x1F0000);
    cmd1(0x30, 0x7FFF7FFF & rnd()); cmd1(0x31, 0x7FFF7FFF & rnd());
    for (int l = 0; l < 4; l++) { cmd1(0x32, (rnd() & 0x3FFFFFFF) | l << 30); cmd1(0x33, (rnd() & 0x7FFF) | l << 30); }
    cmd1(0x40, 0);
}
static void testCompact() {
    for (int full = 0; full < 2; full++)
    for (int k = 0; k < 15; k++) {
        needFull = full;
        fresh();
        perspective();
        lightsOn();
        someVertices(6, 0);
        cmd1(0x50, 0);
        finish();
        g->setSkip(true);   // this frame skipped, compacted at its swap
        lightsOn();
        switch (k) {
            case 0: { // NORMAL, then D replaced: one light at -Z, a +X normal turned to +Z by D (lit only through D)
                cmd1(0x29, 0xC1 | 0x1F0000); cmd1(0x30, 0x3DEF); cmd1(0x31, 0); cmd1(0x32, 0x300u << 20);
                cmd1(0x33, 0x7FFF); cmd1(0x40, 0);
                uint32_t p[16] = { 0, 0, 0x1000, 0, 0, 0x1000, 0, 0, (uint32_t)-0x1000, 0, 0, 0, 0, 0, 0, 0x1000 };
                cmd1(0x10, 2); cmd(0x16, p); cmd1(0x21, 0x100); cmd0(0x15); break;
            }
            case 1: cmd2(0x23, vtx16a(), 0x123); cmd1(0x40, 1); cmd1(0x28, rnd() & 0x3FFFFFFF); break; // VTX_DIFF after a BEGIN
            case 2: cmd1(0x10, 2); mtx16(0x16); cmd1(0x32, (rnd() & 0x3FFFFFFF) | 2u << 30); cmd0(0x15); break; // LIGHT_VECTOR, D replaced
            case 3: cmd1(0x10, 3); mtx16(0x16); cmd1(0x2A, (rnd() & 0x3FFFFFFF) | 1u << 30); cmd1(0x22, rnd());
                    cmd0(0x15); cmd1(0x10, 2); break;                                                      // TEXCOORD mode 1, T replaced
            case 4: cmd1(0x2A, (rnd() & 0x3FFFFFFF) | 2u << 30); cmd1(0x22, rnd()); cmd1(0x10, 3); mtx16(0x16);
                    cmd1(0x21, rnd() & 0x3FFFFFFF); cmd0(0x15); cmd1(0x10, 2); break;                     // NORMAL mode 2, T replaced
            case 5: cmd1(0x10, 1); mtx16(0x16); cmd2(0x71, vtx16a(), rnd()); cmd0(0x15); cmd1(0x10, 2); break; // POS_TEST, C replaced
            case 6: cmd1(0x21, rnd() & 0x3FFFFFFF); cmd1(0x30, (rnd() & 0x7FFF7FFF) | BIT(15)); break;    // DIF_AMB colour last
            case 7: cmd1(0x21, rnd() & 0x3FFFFFFF); cmd1(0x30, rnd() & 0x7FFF7FFF & ~BIT(15)); break;     // DIF_AMB, colour stays
            case 8: cmd1(0x10, 2); mtx16(0x16); cmd0(0x11); mtx16(0x16); mtx16(0x18); cmd1(0x12, 1); break; // the stack
            case 9: cmd1(0x10, 2); mtx16(0x17); cmd1(0x13, 31); mtx16(0x16); cmd1(0x14, 31); cmd1(0x13, 5);
                    mtx16(0x19); cmd1(0x14, 5); break;                                                     // STORE/RESTORE 31, 5
            case 10: cmd1(0x10, 2); mtx16(0x16); cmd3(0x1B, fx12(smallM()), fx12(smallM()), fx12(smallM()));
                     cmd1(0x21, rnd() & 0x3FFFFFFF); cmd1(0x10, 1); cmd0(0x15); cmd1(0x10, 2); break;     // SCALE keeps D
            case 11: cmd1(0x10, 0); cmd0(0x11); mtx16(0x16); cmd0(0x11); cmd1(0x12, 0); cmd1(0x12, 0);
                     cmd1(0x10, 2); break;                                                                 // projection stack
            case 12: cmd1(0x21, rnd() & 0x3FFFFFFF); cmd1(0x33, (rnd() & 0x7FFF) | 1u << 30); break;      // LIGHT_COLOR after
            case 14: { // a POP's slot written by the PUSH before it and again after: the lit NORMAL reads the
                       // popped D (the light at -Z, the normal +X, D turning +X to +Z)
                cmd1(0x29, 0xC1 | 0x1F0000); cmd1(0x30, 0x3DEF); cmd1(0x31, 0); cmd1(0x32, 0x300u << 20);
                cmd1(0x33, 0x7FFF); cmd1(0x40, 0);
                uint32_t p[16] = { 0, 0, 0x1000, 0, 0, 0x1000, 0, 0, (uint32_t)-0x1000, 0, 0, 0, 0, 0, 0, 0x1000 };
                cmd1(0x10, 2); cmd(0x16, p); cmd0(0x11); cmd0(0x15); cmd1(0x12, 1); cmd1(0x21, 0x100);
                mtx16(0x16); cmd0(0x11); break;
            }
            default: { // the shininess quirk: a level of 1.0 reads viewport[0], which the BEGIN_VTXS set from the
                       // VIEWPORT before it (another VIEWPORT after): the direction matrix 2.0, light 0 at -Z, a +Z normal
                uint32_t p[16] = { 0x2000, 0, 0, 0, 0, 0x2000, 0, 0, 0, 0, 0x2000, 0, 0, 0, 0, 0x1000 };
                cmd1(0x10, 2); cmd(0x16, p);
                cmd1(0x32, 0x200u << 20); cmd1(0x33, 0x7FFF); cmd1(0x31, 0x7FFF | BIT(15));
                uint32_t sh[32]; for (int i = 0; i < 32; i++) sh[i] = 0x01010101u * (i + 1); cmd(0x34, sh);
                cmd1(0x29, 0xC1);
                cmd1(0x60, 0x5A); cmd1(0x40, 2); cmd1(0x60, 0x33);
                cmd1(0x21, 0x1FFu << 20); break;
            }
        }
        cmd1(0x50, 0);
        finish();            // the swap: the state compacted, compared
        g->setSkip(false);   // the next frame built from it
        if (k == 1 || k == 9) cmd1(0x28, rnd() & 0x3FFFFFFF);
        someVertices(9, -1);
        cmd1(0x50, 0);
        finish();
        char name[64];
        snprintf(name, sizeof name, "compaction case %d%s", k, full ? ", full state replay" : "");
        scenario(name);
    }
    needFull = false;
}

// geom3 step 2: in skip mode the FIFO is the recording's tail. The next frame's first commands written after
// SWAP_BUFFERS wait in the FIFO over the swap (carried into the next recording); a FIFO holding a group whose entries
// have other command bytes (a port write of one command, then of another, inside its parameters) does not start skip
// mode; such an entry while skipping leaves it (the FIFO back into the ring)
static void testSkipFifo() {
    fresh();
    perspective();
    finish();
    uint32_t tail0 = g->skipStats.tailEntries;
    runProb = 64; // (batches seldom: the FIFO holds what comes after SWAP_BUFFERS when it runs)
    for (int f = 0; f < 12; f++) {
        g->setSkip(f % 4 != 3);
        cmd1(0x40, f & 3); someVertices(20, -1);
        cmd1(0x50, 0);
        cmd1(0x10, 2); loadMatrix(false); someVertices(30, -1); // (waiting: the engine halts on SWAP_BUFFERS)
        finish();
        if (f == 5) g->materialiseOut();
    }
    runProb = 2;
    scenario("commands waiting in the FIFO over skipped swaps");
    CHECK(g->skipStats.tailEntries > tail0 + 100);
    // a group of mixed bytes in the FIFO: skip mode not started; then inside skip mode: left
    uint32_t ref0 = g->skipStats.ringRefused, in0 = g->skipStats.replaysIn;
    g->setSkip(false);
    if (runMode) flushRun();
    g->writeMtxMult44(~0u, 0x1000); afterWrite();       // (MULT_4x4's first entry: a group of 16)
    g->writeMtxLoad44(~0u, 0x1000); afterWrite();       // (its second, with LOAD_4x4's byte)
    g->setSkip(true);
    CHECK(!g->skipping() && g->skipStats.ringRefused == ref0 + 1);
    for (int i = 0; i < 14; i++) { g->writeMtxMult44(~0u, 0x800); afterWrite(); }
    finish();
    g->setSkip(true);
    CHECK(g->skipping());
    g->writeMtxMult44(~0u, 0x1000); afterWrite();       // a group opened in the recording
    g->writeMtxTrans(~0u, 0x1000); afterWrite();        // another byte inside it: skip mode left
    CHECK(!g->skipping() && g->skipStats.replaysIn > in0);
    for (int i = 0; i < 14; i++) { g->writeMtxMult44(~0u, 0x800); afterWrite(); }
    cmd1(0x40, 0); someVertices(9, -1); cmd1(0x50, 0);
    finish();
    scenario("a FIFO group with other bytes and skip mode");
}

// geom2 + fe/prof1: a replay is geometry time wherever it is asked (Gpu3D::replay's PB_GEOM): the out-lists built from
// inside the 3D raster bucket (as Gpu3DRenderer::drawScanline does) and a skipped stretch's batches charge PB_GEOM only.
// The clock: the replayed commands so far, so a bucket's time is the commands replayed while it ran
static Gpu3D *gProf;
static uint32_t profClock() { return gProf->skipStats.replayCmds + (uint32_t)geomCheckStats.commands; }
static void testSkipBuckets() {
    fresh();
    gProf = g;
    perspective();
    g->setSkip(true);
    cmd1(0x40, 0); someVertices(30, 0);
    cmd1(0x50, 0);
    finish();                               // skipped and swapped out unbuilt
    CHECK(g->outPending);
    uint32_t t[PB_COUNT];
    prof_start(profClock, 1000, PB_3DRAST);
    uint32_t before = g->skipStats.replayCmds;
    g->materialiseOut();                    // (as drawScanline would, inside the 3D raster bucket)
    prof_take(t, nullptr);
    CHECK(g->skipStats.replayCmds > before);
    CHECK_EQ_U32(t[PB_GEOM], g->skipStats.replayCmds - before);
    CHECK_EQ_U32(t[PB_3DRAST], 0);
    prof_start(nullptr, 0, PB_CPU);
    scenario("skip mode's replay in the geometry bucket");
}
#endif

// The kernels against their 64-bit references
static void testKernels(uint32_t n) {
    Vertex quad[4];
    for (auto &v : quad) { v.w = 100; v.x = -101; }
    CHECK(geomOutsideXY(quad, 4));
    for (auto &v : quad) v.x = 101;
    CHECK(geomOutsideXY(quad, 4));
    for (auto &v : quad) v.x = -101;
    quad[3].x = -100;
    CHECK(!geomOutsideXY(quad, 4)); // exactly on the plane
    for (auto &v : quad) { v.x = 0; v.y = 101; }
    CHECK(geomOutsideXY(quad, 4));
    for (auto &v : quad) v.y = -101;
    CHECK(geomOutsideXY(quad, 4));
    quad[2].x = 101;
    CHECK(!geomOutsideXY(quad, 4)); // X clipping comes before Y
    quad[2].w = INT32_MIN;
    CHECK(!geomOutsideXY(quad, 4));
    uint32_t bad = 0;
    static const int32_t ex[] = { 0, 1, -1, 0x7FFFFFFF, (int32_t)0x80000000, 0x1000, -0x1000, 0x7FFF, -0x8000, 0x12345678 };
    for (uint32_t i = 0; i < n; i++) {
        int32_t v[7];
        // x, y, z as the vertex and normal paths give them (16-bit), the matrix entries any 32-bit value
        for (int k = 0; k < 7; k++) v[k] = (i < 100000) ? ex[rnd() % 10] : (int32_t)rnd();
        for (int k = 0; k < 3; k++) v[k] = (int16_t)v[k];
        int64_t ref = ((int64_t)v[0] * v[3] + (int64_t)v[1] * v[4] + (int64_t)v[2] * v[5] + (int64_t)4096 * v[6]) >> 12;
        int64_t ref3 = ((int64_t)v[0] * v[3] + (int64_t)v[1] * v[4] + (int64_t)v[2] * v[5]) >> 12;
        bad += mulRow(v[0], v[1], v[2], v[3], v[4], v[5], v[6]) != (int32_t)ref;
        bad += mulRow3(v[0], v[1], v[2], v[3], v[4], v[5]) != (int32_t)ref3;
    }
    CHECK_EQ_U32(bad, 0);
    // geomDivSmall: d = 2w for w in [2^14, 2^31), n up to the largest quotient the vertex path asks (2^14)
    bad = 0;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t w = (1u << 14) + (uint32_t)(rnd64() % ((1u << 31) - (1u << 14)));
        if (i < 1000) w = (i & 1) ? (1u << 14) + i : 0x7FFFFFFF - i;
        if ((i & 7) == 1) w = (1u << (14 + rnd() % 17)) + (rnd() % 3) - 1;
        if (w < (1u << 14)) w = 1u << 14;
        uint32_t d = 2 * w;
        int l = 32 - __builtin_clz(d);
        uint32_t m = geomRecip16(d >> (l - 16));
        uint64_t num;
        switch (rnd() % 4) {
            case 0: num = (uint64_t)(rnd64() % ((uint64_t)d + 1)) * (rnd() % 1024); break; // x, y: (x + w) * width
            case 1: num = (uint64_t)(rnd64() % ((uint64_t)w + 1)) << 15; break;            // z
            case 2: num = (uint64_t)d * (rnd() % 1024); break;                             // exact multiples
            default: num = (uint64_t)d * (rnd() % 1024) + (rnd() & 1 ? d - 1 : 0); break;
        }
        bad += geomDivSmall(num, d, m, l - 16) != (uint32_t)(num / d);
    }
    CHECK_EQ_U32(bad, 0);
    // GeomRecipS64 against the plain 64-bit division (numerators and divisors of every size and sign, both ranges)
    bad = 0;
    for (uint32_t i = 0; i < n; i++) {
        int64_t d = (int64_t)(rnd64() >> (1 + rnd() % 63));
        int64_t num = (int64_t)(rnd64() >> (1 + rnd() % 63));
        if (rnd() & 1) d = -d;
        if (rnd() & 1) num = -num;
        if (d == 0) d = 1;
        GeomRecipS64 r;
        r.set(d);
        bad += r.div(num) != num / d;
    }
    CHECK_EQ_U32(bad, 0);
    // GeomDiv32 on the clipper's domain: (d2 * a - d1 * b) / (d2 - d1), d1 >= 0 > d2 (or the reverse), all 32-bit
    bad = 0;
    for (uint32_t i = 0; i < n; i++) {
        int64_t d1 = (int64_t)(rnd() >> (rnd() % 31 + 1)), d2 = -(int64_t)(rnd() >> (rnd() % 31 + 1));
        if (i & 1) { int64_t x = d1; d1 = -d2; d2 = -x; }
        if (d1 == d2) continue;
        int64_t a = (int32_t)rnd() >> (rnd() % 31), b = (int32_t)rnd() >> (rnd() % 31);
        if ((i & 3) == 2) { a = (int32_t)0x7FFFFFFF; b = (int32_t)0x80000000; }
        int64_t num = d2 * a - d1 * b;
        GeomDiv32 r;
        r.set(d2 - d1);
        bad += r.div(num) != num / (d2 - d1);
    }
    CHECK_EQ_U32(bad, 0);
    // geom2: geomMatMul / geomMatMulIn (asm on ARM), geomScaleRows, geomTransRow against Matrix::operator* (NooDS's)
    bad = 0;
    for (uint32_t i = 0; i < n / 64 + 1000; i++) {
        Matrix a, b, s, t;
        for (int k = 0; k < 16; k++) {
            a.data[k] = (i & 1) ? (int32_t)rnd() : (int32_t)(rnd() % 0x4001) - 0x2000;
            b.data[k] = (i & 2) ? (int32_t)rnd() : (int32_t)(rnd() % 0x4001) - 0x2000;
        }
        if (i < 9) for (int k = 0; k < 16; k++) { a.data[k] = ex[(i + k) % 10]; b.data[k] = ex[(i * 3 + k) % 10]; }
        Matrix r = a * b, d;
        geomMatMul(d.data, a.data, b.data);
        bad += memcmp(&r, &d, sizeof r) != 0;
        Matrix bb = b;
        geomMatMulIn(bb.data, a.data);
        bad += memcmp(&r, &bb, sizeof r) != 0;
        // Packed matrix products include full-range inputs. Sum with unsigned arithmetic
        // so the reference also models the accumulator's wrap at 64 bits.
        uint32_t packed[12];
        for (int k = 0; k < 12; k++) packed[k] = (uint32_t)a.data[k];
        for (int rows = 3; rows <= 4; rows++) {
            Matrix lhs, product = b;
            for (int y = 0; y < rows; y++)
                for (int x = 0; x < 3; x++) lhs.data[4 * y + x] = a.data[3 * y + x];
            if (rows == 3) geomMatMul33In(product.data, packed);
            else geomMatMul43In(product.data, packed);
            for (int y = 0; y < 4; y++) for (int x = 0; x < 4; x++) {
                uint64_t sum = 0;
                for (int k = 0; k < 4; k++) sum += (uint64_t)((int64_t)lhs.data[4 * y + k] * b.data[4 * k + x]);
                bad += (uint32_t)product.data[4 * y + x] != (uint32_t)(sum >> 12);
            }
        }
        for (int k = 0; k < 3; k++) { s.data[k * 5] = a.data[k]; t.data[12 + k] = a.data[4 + k]; }
        Matrix rs = s * b, rt = t * b, ms = b, mt = b;
        geomScaleRows(ms.data, a.data[0], a.data[1], a.data[2]);
        geomTransRow(mt.data, a.data[4], a.data[5], a.data[6]);
        bad += memcmp(&rs, &ms, sizeof rs) != 0;
        bad += memcmp(&rt, &mt, sizeof rt) != 0;
    }
    CHECK_EQ_U32(bad, 0);
    // geomRecip16 for every 16-bit dh: within 8 of floor((2^32 - 1) / dh) and below 2^17
    bad = 0;
    for (uint32_t dh = 1u << 15; dh < (1u << 16); dh++) {
        uint32_t m = geomRecip16(dh), e = 0xFFFFFFFFu / dh;
        bad += (m + 8 < e || m > e + 8 || m >= (1u << 17));
    }
    CHECK_EQ_U32(bad, 0);
    // dec02-geom: geomDivSmall32 for d = 2w, w in [1, 2^14), n < 2^29
    bad = 0;
    for (uint32_t i = 0; i < n / 4 + 10000; i++) {
        uint32_t w = (i < 16383) ? (i + 1) : (1u + (rnd() & 0x3FFFu));
        if (w >= (1u << 14)) w = (1u << 14) - 1;
        uint32_t d = 2 * w;
        int l = 32 - __builtin_clz(d);
        uint32_t m = geomRecip16(d << (16 - l));
        int sh = l + 16, s32 = 16 - l;
        uint32_t num;
        switch (i & 3) {
            case 0: num = (rnd() % (d + 1)) * (rnd() % 513); break;
            case 1: num = (rnd() % (w + 1)) << 15; break;
            case 2: num = w << 15; break; // max z numerator
            default: num = d * (rnd() % 513) + ((rnd() & 1) ? d - 1 : 0); break;
        }
        bad += geomDivSmall32(num, d, m, sh, s32) != num / d;
    }
    CHECK_EQ_U32(bad, 0);
    // dec02-geom: geomXformVertex, geomNormalXform, geomPolyDot against 64-bit / NooDS references
    bad = 0;
    for (uint32_t i = 0; i < n / 32 + 10000; i++) {
        Matrix m;
        for (int k = 0; k < 16; k++) m.data[k] = (i < 1000) ? ex[rnd() % 10] : (int32_t)rnd();
        Vertex sv = {};
        sv.x = (int16_t)((i < 1000) ? ex[rnd() % 10] : (int32_t)rnd());
        sv.y = (int16_t)((i < 1000) ? ex[rnd() % 10] : (int32_t)rnd());
        sv.z = (int16_t)((i < 1000) ? ex[rnd() % 10] : (int32_t)rnd());
        sv.w = 1 << 12;
        sv.s = (int16_t)rnd();
        sv.t = (int16_t)rnd();
        sv.color = rnd() & 0x3FFFFu;
        Vertex refV = sv * m, gotV = {};
        geomXformVertex(&gotV, &sv, m.data);
        bad += (gotV.x != refV.x || gotV.y != refV.y || gotV.z != refV.z || gotV.w != refV.w ||
                gotV.s != sv.s || gotV.t != sv.t || gotV.color != sv.color);
        Vector nv = { sv.x, sv.y, sv.z };
        Vector refN = nv * m;
        int32_t nx = nv.x, ny = nv.y, nz = nv.z;
        geomNormalXform(m.data, nx, ny, nz);
        bad += (nx != refN.x || ny != refN.y || nz != refN.z);
        Vertex u[3] = {};
        for (int k = 0; k < 3; k++) {
            u[k].x = (i < 1000) ? ex[rnd() % 10] : (int32_t)rnd();
            u[k].y = (i < 1000) ? ex[rnd() % 10] : (int32_t)rnd();
            u[k].w = (i < 1000) ? ex[rnd() % 10] : (int32_t)rnd();
        }
        for (int horizontal = 0; horizontal <= 1; ++horizontal) {
            if (horizontal) {
                u[1].y = u[0].y;
                u[1].w = u[0].w;
            }
            int64_t x1 = (int32_t)((uint32_t)u[1].x - (uint32_t)u[0].x);
            int64_t y1 = (int32_t)((uint32_t)u[1].y - (uint32_t)u[0].y);
            int64_t w1 = (int32_t)((uint32_t)u[1].w - (uint32_t)u[0].w);
            int64_t x2 = (int32_t)((uint32_t)u[2].x - (uint32_t)u[0].x);
            int64_t y2 = (int32_t)((uint32_t)u[2].y - (uint32_t)u[0].y);
            int64_t w2 = (int32_t)((uint32_t)u[2].w - (uint32_t)u[0].w);
            int64_t xc = y1 * w2 - w1 * y2, yc = w1 * x2 - x1 * w2, wc = x1 * y2 - y1 * x2;
            while (xc != (int32_t)xc || yc != (int32_t)yc || wc != (int32_t)wc) { xc >>= 4; yc >>= 4; wc >>= 4; }
            uint64_t acc = (uint64_t)((int64_t)(int32_t)xc * u[0].x);
            acc += (uint64_t)((int64_t)(int32_t)yc * u[0].y);
            acc += (uint64_t)((int64_t)(int32_t)wc * u[0].w);
            bad += geomPolyDot(&u[0], &u[1], &u[2]) != (int64_t)acc;
        }
    }
    // 64-bit dot-sum wrap parity between ARM SMLAL and C fallback
    {
        Vertex u[3] = {};
        u[0].x = 0x7FFFFFFF; u[0].y = 0x7FFFFFFF; u[0].w = 0x7FFFFFFF;
        u[1].x = (int32_t)((uint32_t)u[0].x + 46340u); u[1].y = u[0].y - 46340; u[1].w = u[0].w;
        u[2].x = u[0].x; u[2].y = (int32_t)((uint32_t)u[0].y + 46340u); u[2].w = u[0].w - 46340;
        int64_t c = 46340LL * 46340LL;
        uint64_t exp = (uint64_t)(c * u[0].x) + (uint64_t)(c * u[0].y) + (uint64_t)(c * u[0].w);
        bad += geomPolyDot(&u[0], &u[1], &u[2]) != (int64_t)exp;
    }
    CHECK_EQ_U32(bad, 0);
}

#ifdef GEOM_CHECK
// dec02-geom: clip-volume boundary values (w = 1, 2, 16383, 16384, 0, -1, 0x3FFFFFFF, 0x40000000, 0x7FFFFFFF,
// -0x7FFFFFFF with extreme x/y/z including INT_MAX and INT_MIN) and lighting edge cases (zero specular/diffuse,
// zero lights, and texCoordMode == 2 with zero lights).
static void testEdgeBounds() {
    fresh();
    static const int32_t ws[] = { 1, 2, 16383, 16384, 0, -1, 0x3FFFFFFF, 0x40000000, 0x7FFFFFFF, -0x7FFFFFFF };
    static const int32_t cs[] = { 0, 1, -1, 2, -2, 0x3FFFFFFF, -0x3FFFFFFF, 0x40000000, 0x7FFFFFFF, (int32_t)0x80000000 };
    cmd1(0x10, 0); // projection
    cmd0(0x15);
    cmd1(0x10, 2); // pos+vec
    cmd1(0x29, 0xC0 | 0x1F0000);
    for (int wi = 0; wi < 10; wi++) {
        for (int ci = 0; ci < 10; ci++) {
            uint32_t p[16] = {};
            p[0] = 0x1000; p[5] = 0x1000; p[10] = 0x1000;
            p[12] = (uint32_t)cs[ci];
            p[13] = (uint32_t)cs[(ci + 3) % 10];
            p[14] = (uint32_t)cs[(ci + 5) % 10];
            p[15] = (uint32_t)ws[wi];
            cmd(0x16, p);
            cmd1(0x40, 0);
            cmd2(0x23, 0, 0);
            cmd2(0x23, 0x00100000u | 0x0010u, 0);
            cmd2(0x23, 0x00000020u, 0x0010u);
        }
    }
    // Zero-lights, zero-specular, zero-diffuse, and texCoordMode==2 with zero lights
    cmd1(0x30, 0x7FFF0000u); cmd1(0x31, 0x00000000u);
    cmd1(0x2A, 2u << 30);
    cmd1(0x29, 0xC0); cmd1(0x40, 0); cmd1(0x21, 0x12345678u);
    cmd1(0x2A, 0);
    cmd1(0x29, 0xC0); cmd1(0x40, 0); cmd1(0x21, 0x12345678u);
    cmd1(0x29, 0xCF); cmd1(0x40, 0); cmd1(0x21, 0x12345678u);
    cmd1(0x50, 0);
    scenario("clip boundaries and lighting edge cases");
}

// ---- dec05-geom: the skim (Gpu3D::skimRun) under the oracle ----
// perspective() puts clip x = x, clip y = 4/3 y, clip w = 3.0 - z (4.12 coordinates, 0x1000 = 1.0): at z = 0 a vertex
// is beyond the left plane when x < -3.0, the right when x > 3.0, the bottom when y < -2.25, the top when y > 2.25
static uint32_t v16(int x, int y) { return (uint32_t)(uint16_t)(int16_t)x | (uint32_t)(uint16_t)(int16_t)y << 16; }
// One polygon of n vertices at (cx, cy, cz), 1/16 wide; fmt: bits 0-2 the vertex command (0 VTX_16, 1 VTX_10, 2 XY,
// 3 XZ, 4 YZ: the last two keep y / x of the vertex before, so they are sent after one that set it; 5 VTX_DIFF from the
// vertex before, z moved by up to 30 too), 0x10 TEXCOORD, 0x20 COLOR, 0x40 NORMAL before each vertex
static void skimPoly(int n, int cx, int cy, int cz, int fmt) {
    static const int dx[4] = { 0, 0x100, 0x100, 0 }, dy[4] = { 0, 0, 0x100, 0x100 };
    for (int i = 0; i < n; i++) {
        int x = cx + dx[i], y = cy + dy[i], f = fmt & 7;
        if (fmt & 0x10) cmd1(0x22, rnd());
        if (fmt & 0x20) cmd1(0x20, rnd() & 0x7FFF);
        if (fmt & 0x40) cmd1(0x21, rnd() & 0x3FFFFFFF);
        if (i == 0 && f >= 3) f = 0;
        switch (f) {
            case 0: cmd2(0x23, v16(x, y), (uint32_t)(uint16_t)(int16_t)cz); break;
            case 1: cmd1(0x24, ((uint32_t)(x >> 6) & 0x3FF) | ((uint32_t)(y >> 6) & 0x3FF) << 10 | ((uint32_t)(cz >> 6) & 0x3FF) << 20); break;
            case 2: cmd1(0x25, v16(x, y)); break;
            case 3: cmd1(0x26, v16(x, cz)); break;
            case 4: cmd1(0x27, v16(y, cz)); break;
            default: { // VTX_DIFF: each offset a signed 10-bit field
                int ox = dx[i] - dx[i - 1], oy = dy[i] - dy[i - 1], oz = (int)(rnd() % 61) - 30;
                cmd1(0x28, ((uint32_t)ox & 0x3FF) | ((uint32_t)oy & 0x3FF) << 10 | ((uint32_t)oz & 0x3FF) << 20);
                break;
            }
        }
    }
}
static void skimSetup(int type);
static void skimBegin(int type) {
    fresh();
    skimSetup(type);
}
static void skimSetup(int type) {
    perspective();
    cmd1(0x30, 0x7FFF7FFF); cmd1(0x31, 0x7FFF7FFF); cmd1(0x33, 0x7FFF);
    cmd1(0x29, 0x001F00C1); // both faces, light 0
    cmd1(0x40, type);
    cmd2(0x23, v16(0, 0), 0); cmd2(0x23, v16(0x100, 0), 0); cmd2(0x23, v16(0x100, 0x100), 0); // z = 0 for the XY forms
    if (type & 1) cmd2(0x23, v16(0, 0x100), 0);
}
bool sameState() { // the engine's state file against the oracle's, byte for byte (a save ends an open skim)
    static uint8_t a[1 << 20], b[1 << 20];
    FILE *fa = fmemopen(a, sizeof a, "wb"), *fb = fmemopen(b, sizeof b, "wb");
    g->saveState(fa);
    g->ref->saveState(fb);
    long na = ftell(fa), nb = ftell(fb);
    fclose(fa); fclose(fb);
    return na == nb && na > 400000 && !memcmp(a, b, (size_t)na);
}

static int skimLagNow;
static void skimCheck(bool ok, int line, const char *what) {
    const Gpu3D::SkimStats &k = Gpu3D::skimStats;
    if (!ok) printf("  skim check failed, line %d (lag %d): %s; %u started, %u refused, %u polygons, %u by a vertex, %u by "
                    "anything else, %u passed over\n", line, skimLagNow, what, k.starts, k.refused, k.polys, k.trails, k.exits, k.backoff);
    CHECK(ok);
}
#define SKCHECK(c) skimCheck((c), __LINE__, #c)

// A vertex's clip coordinate j by the oracle's arithmetic (m: the clip matrix, no entry large enough to wrap), and how
// far inside plane p (0 left, 1 right, 2 bottom, 3 top) it is: w + c or w - c
static int64_t skimClip(const int32_t *m, int j, int x, int y, int z) {
    return (((int64_t)x * m[j] + (int64_t)y * m[4 + j] + (int64_t)z * m[8 + j]) >> 12) + m[12 + j];
}
static int64_t skimDist(const int32_t *m, int p, int x, int y, int z) {
    int64_t c = skimClip(m, p >> 1, x, y, z), w = skimClip(m, 3, x, y, z);
    return (p & 1) ? w - c : w + c;
}

static void testSkim() {
    const Gpu3D::SkimStats &k = Gpu3D::skimStats;
    for (int lag = 0; lag < 2; lag++) {
        geomCheckSkimLag = skimLagNow = lag;
        // 1. Polygons beyond each X and Y plane, as quads and as triangles, in every vertex and attribute form: all
        // skimmed after the first, the lists as the oracle's
        for (int type = 0; type < 2; type++)
            for (int plane = 0; plane < 4; plane++) {
                static const int px[4] = { -0x5000, 0x5000, 0, 0 }, py[4] = { 0, 0, -0x5000, 0x5000 };
                uint32_t p0 = k.polys, s0 = k.starts;
                skimBegin(type);
                for (int i = 0; i < 40; i++)
                    skimPoly(3 + type, px[plane] + (int)(rnd() % 0x200), py[plane] + (int)(rnd() % 0x200), 0,
                             (int)(rnd() % 5) | (int)(rnd() & 0x70));
                skimPoly(3 + type, 0x200, 0x200, 0, 0x10); // one that is kept
                cmd0(0x41);
                cmd1(0x50, 0);
                scenario("skim: polygons beyond one plane");
                SKCHECK(k.starts > s0 && (!lag || k.polys - p0 >= 30)); // (lag 0: ended at every compared call)
                SKCHECK(sameState());
            }
        // 2. A polygon that straddles the plane, or lies inside, among polygons beyond it: its first vertex inside
        // at each position (the trail starts at every vertex index), and the straddler as the last polygon
        for (int type = 0; type < 2; type++)
            for (int at = 0; at < 4 + type; at++) {
                uint32_t t0 = k.trails;
                skimBegin(type);
                for (int i = 0; i < 12; i++) skimPoly(3 + type, -0x5000, (int)(rnd() % 0x400), 0, (int)(rnd() % 3) | 0x10);
                // vertices 0 .. at-1 beyond the plane, the rest inside (at == size: all beyond, then the group ends)
                for (int j = 0; j < 3 + type; j++) {
                    cmd1(0x22, rnd());
                    cmd2(0x23, v16(j < at ? -0x5000 - j * 0x80 : -0x2000 + j * 0x80, j * 0x100), 0);
                }
                for (int i = 0; i < 6; i++) skimPoly(3 + type, -0x5000, 0, 0, 2 | 0x10);
                cmd0(0x41);
                cmd1(0x50, 0);
                scenario("skim: a polygon across the plane");
                if (lag && at < 3 + type) SKCHECK(k.trails > t0);
                SKCHECK(sameState());
            }
        // 3. The same stream on three frames, one polygon moved inside on the second: what was skimmed on the first
        // is executed on the second and skimmed again on the third
        skimBegin(1);
        for (int f = 0; f < 3; f++) {
            if (f) { cmd1(0x40, 1); }
            for (int i = 0; i < 20; i++) skimPoly(4, (f == 1 && i == 9) ? -0x800 : -0x5000, 0x80 * i - 0x600, 0, 2 | 0x10);
            cmd0(0x41);
            cmd1(0x50, 0);
            finish();
            CHECK_EQ_U32(g->polygonCountOut, f == 2 ? 0u : 1u); // (skimBegin's own polygon; the one moved inside)
        }
        scenario("skim: a polygon changes between frames");
        // 4. Commands that end a skim inside a polygon: a matrix command (the vertices after it are inside), a
        // BEGIN_VTXS, VTX_DIFF, a material command, a test, POLYGON_ATTR; then strips beyond the plane (never skimmed)
        static const uint8_t enders[] = { 0x1C, 0x40, 0x28, 0x30, 0x71, 0x29, 0x2A, 0x10, 0x60, 0x41, 0x11, 0x00 };
        for (unsigned e = 0; e < sizeof enders; e++)
            for (int cut = 0; cut < 5; cut++) {
                uint32_t x0 = k.exits;
                skimBegin(1);
                for (int i = 0; i < 8; i++) skimPoly(4, -0x5000, 0, 0, 2 | 0x10 | 0x40);
                skimPoly(cut & 3, -0x5000, 0, 0, 2 | 0x10); // a part of a polygon (after 4: a whole one)
                uint32_t p[32];
                for (int i = 0; i < 32; i++) p[i] = rnd() & 0x3FF;
                if (enders[e] == 0x1C) { p[0] = 0x4000; p[1] = 0; p[2] = 0; }
                if (enders[e] == 0x40) p[0] = cut == 4 ? 2 : 1;
                if (enders[e] == 0x10) p[0] = 2;
                cmd(enders[e], p);
                for (int i = 0; i < 6; i++) skimPoly(4, -0x5000, 0, 0, (int)(rnd() % 3) | 0x10);
                cmd1(0x40, 2 + (cut & 1)); // a strip beyond the plane, then one across it
                for (int i = 0; i < 9; i++) { cmd1(0x22, rnd()); cmd2(0x23, v16(-0x5000 + i * 0x10, (i & 1) * 0x100), 0); }
                for (int i = 0; i < 9; i++) { cmd1(0x22, rnd()); cmd2(0x23, v16(-0x3400 + i * 0x100, (i & 1) * 0x100), 0); }
                cmd1(0x40, 1);
                for (int i = 0; i < 6; i++) skimPoly(4, 0x5000, 0, 0, 2);
                cmd1(0x50, 0);
                scenario("skim: a command that ends it");
                if (lag) SKCHECK(k.exits > x0);
                SKCHECK(sameState());
            }
        // 5. Full lists. Vertices: 1535 kept quads (6140 vertices), then quads beyond the plane (4 more fit: skimmed);
        // then one kept triangle (6143) and triangles beyond the plane: one more vertex fits, no polygon is ever
        // complete, so none is dropped and no skim starts (a skim cannot meet a full vertex list: the polygon it
        // starts after had room, and what it skims adds nothing). Polygons: 2048 kept triangles, then triangles
        // beyond the plane (addPolygon refuses them before it looks: no skim)
        {
            skimBegin(1);
            for (int i = 0; i < 1534; i++) skimPoly(4, (i % 40) * 0x80 - 0x1000, (i / 40) * 0x80 - 0x1000, 0, 2);
            uint32_t p0 = k.polys;
            for (int i = 0; i < 30; i++) skimPoly(4, -0x5000, 0, 0, 2 | 0x10);
            finish();
            CHECK_EQ_U32(g->readRamCount(), 6140u << 16 | 1535u); // (the read ends the skim: its polygons are counted)
            if (lag) SKCHECK(k.polys - p0 >= 25);
            cmd1(0x40, 0);
            skimPoly(3, 0, 0, 0, 0);
            p0 = k.polys;
            uint32_t s0 = k.starts;
            for (int i = 0; i < 30; i++) skimPoly(3, -0x5000, 0, 0, 2 | 0x10);
            for (int i = 0; i < 4; i++) skimPoly(3, 0, 0, 0, 2 | 0x10);
            finish();
            CHECK_EQ_U32(g->readRamCount(), 6144u << 16 | 1536u);
            SKCHECK(k.polys == p0 && k.starts == s0);
            SKCHECK(sameState());
            cmd1(0x50, 0);
            scenario("skim: the vertex list full");
            skimBegin(0);
            for (int i = 0; i < 2047; i++) skimPoly(3, (i % 40) * 0x80 - 0x1000, (i / 40) * 0x80 - 0x1000, 0, 2);
            finish();
            CHECK_EQ_U32(g->readRamCount() & 0xFFFF, 2048);
            p0 = k.polys;
            s0 = k.starts;
            for (int i = 0; i < 30; i++) skimPoly(3, -0x5000, 0, 0, 2 | 0x10);
            finish();
            SKCHECK(k.polys == p0 && k.starts == s0);
            SKCHECK(sameState());
            cmd1(0x50, 0);
            scenario("skim: the polygon list full");
        }
        // 6. What a skim refuses: texture coordinates from the normal (mode 2), a clip matrix whose products could
        // wrap, coordinates outside VTX_16's range (VTX_DIFF steps past it; VTX_XY keeps the z)
        for (int why = 0; why < 3; why++) {
            skimBegin(1);
            if (why == 0) cmd1(0x2A, 0x80000000u);
            if (why == 1) { cmd1(0x10, 0); cmd3(0x1B, 0x7FFFFFF, 0x7FFFFFF, 0x1000); cmd1(0x10, 2); }
            if (why == 2) {
                cmd1(0x40, 1);
                cmd2(0x23, v16(0, 0), 0x7FFF);
                for (int i = 0; i < 7; i++) cmd1(0x28, 0x1FFu << 20); // z: 0x7FFF + 7 * 0x1FF / 8 ... past 32767
            }
            uint32_t s0 = k.starts, r0 = k.refused, w0 = k.backoff;
            for (int i = 0; i < 40; i++) skimPoly(4, why == 1 ? -0x7000 : -0x5000, 0, 0, 2 | 0x10 | 0x40);
            cmd1(0x50, 0);
            scenario("skim: refused");
            SKCHECK(k.starts == s0);
            SKCHECK(k.refused > r0 || k.backoff > w0 || why == 1); // (why 1: the polygons may not even be dropped)
        }
        // 7. The stream cut at every word: a batch (and, by turns, nothing, a RAM_COUNT read, a state save compared
        // with the oracle's, skip mode on and off) after each word in turn, with no batch before it but the FIFO's
        // own (full); packed words, so a cut also falls between a packed command word and its parameters
        {
            static uint32_t w[512];
            uint32_t n = 0;
            #define PK4(a, b, c, d) ((uint32_t)(a) | (uint32_t)(b) << 8 | (uint32_t)(c) << 16 | (uint32_t)(d) << 24)
            w[n++] = PK4(0x29, 0x40, 0, 0); w[n++] = 0x001F00C0; w[n++] = 1;
            for (int q = 0; q < 14; q++) {
                int cx = (q == 9) ? -0x3080 : (q == 12) ? -0x800 : -0x5000; // 9 straddles, 12 is inside
                if (q % 3 == 0) { // TEXCOORD + VTX_16 pairs
                    for (int i = 0; i < 4; i += 2) {
                        w[n++] = PK4(0x22, 0x23, 0x22, 0x23);
                        w[n++] = rnd(); w[n++] = v16(cx + (i & 1 ? 0x100 : 0), i & 2 ? 0x100 : 0); w[n++] = 0;
                        w[n++] = rnd(); w[n++] = v16(cx + ((i + 1) & 1 ? 0x100 : 0), (i + 1) & 2 ? 0x100 : 0); w[n++] = 0;
                    }
                }
                else if (q % 3 == 1) { // NORMAL, TEXCOORD + VTX_XY
                    w[n++] = PK4(0x21, 0x22, 0x25, 0x22); w[n++] = rnd() & 0x3FFFFFFF; w[n++] = rnd(); w[n++] = v16(cx, 0); w[n++] = rnd();
                    w[n++] = PK4(0x25, 0x22, 0x25, 0x22); w[n++] = v16(cx + 0x100, 0); w[n++] = rnd(); w[n++] = v16(cx + 0x100, 0x100); w[n++] = rnd();
                    w[n++] = PK4(0x25, 0, 0, 0); w[n++] = v16(cx, 0x100);
                }
                else { // COLOR + VTX_10, one command a word
                    for (int i = 0; i < 4; i++) {
                        int x = cx + ((i == 1 || i == 2) ? 0x100 : 0), y = i >= 2 ? 0x100 : 0;
                        w[n++] = 0x20; w[n++] = rnd() & 0x7FFF;
                        w[n++] = 0x24; w[n++] = ((uint32_t)(x >> 6) & 0x3FF) | ((uint32_t)(y >> 6) & 0x3FF) << 10;
                    }
                }
            }
            w[n++] = PK4(0x41, 0x50, 0, 0); w[n++] = 0;
            #undef PK4
            uint32_t trails0 = k.trails, polys0 = k.polys;
            for (uint32_t cut = 0; cut <= n; cut++) {
                fresh();
                perspective();
                cmd1(0x40, 1);
                skimPoly(4, -0x5000, 0, 0, 0); // (the dropped polygon the skim starts after)
                finish();
                for (uint32_t i = 0; i < n; i++) {
                    if (i == cut) {
                        drain();
                        switch (cut % 4) {
                            case 1: g->readRamCount(); break;
                            case 2: SKCHECK(sameState()); break;
                            case 3: g->setSkip(true); g->setSkip(false); break;
                        }
                    }
                    g->writeGxFifo(~0u, w[i]);
                    effects();
                    while (halted && (pending || g->shouldSwap())) run();
                }
                drain();
                SKCHECK(sameState());
            }
            scenario("skim: cut at every word");
            // (a skim ended by the cut's read, save or skip switch before it paid makes the engine pass over polygons)
            if (lag) printf("geom: skim cut at every word: %u words, %u polygons skimmed, %u skims ended by a vertex\n", n, k.polys - polys0, k.trails - trails0);
            if (lag) SKCHECK(k.trails - trails0 >= n / 2 && k.polys - polys0 >= 4 * n);
        }
        // 8. Random frames of separate polygons around the planes with skip mode switched at random, RAM_COUNT reads
        // and state saves anywhere, through both FIFO paths
        for (int m = 0; m < 2; m++) {
            runMode = m;
            skipChaos = m ? 0 : 23;
            rng = 977 + m + 2 * lag;
            fresh();
            for (int f = 0; f < 60; f++) {
                perspective();
                if (rnd() % 4 == 0) { cmd1(0x10, rnd() % 3); loadMatrix(false); cmd1(0x10, 2); }
                // texture coordinates as sent, through the texture matrix, from the normal (no skim), from the vertex
                if (rnd() % 2) { cmd1(0x10, 3); loadMatrix(false); cmd1(0x10, 2); }
                cmd1(0x2A, (rnd() % 8 < 2 ? 0u : rnd() & 3u) << 30);
                cmd1(0x29, 0x001F0001 | (rnd() & 0xC0));
                for (int grp = 0; grp < 6; grp++) {
                    int type = rnd() % 8 < 6 ? (int)(rnd() & 1) : (int)(rnd() & 3);
                    cmd1(0x40, type);
                    int side = rnd() % 5; // beyond left, right, bottom, top, or around the middle
                    static const int px[5] = { -0x4000, 0x4000, 0, 0, 0 }, py[5] = { 0, 0, -0x3400, 0x3400, 0 };
                    for (int i = 0, np = 4 + rnd() % 30; i < np; i++) {
                        int spread = rnd() % 6 ? 0x400 : 0x3000; // (now and then a polygon far from the others)
                        skimPoly(3 + (type & 1), px[side] + (int)(rnd() % (2 * spread)) - spread,
                                 py[side] + (int)(rnd() % (2 * spread)) - spread, (int)(rnd() % 0x800) - 0x400,
                                 (int)(rnd() % 5) | (int)(rnd() & 0x70));
                        if (rnd() % 64 == 0) reads();
                        if (rnd() % 97 == 0) { finish(); SKCHECK(sameState()); }
                    }
                }
                cmd1(0x50, rnd() & 3);
                finish();
            }
            scenario(m ? "skim: random polygons, runs" : "skim: random polygons, skip mode toggled");
            skipChaos = 0;
            runMode = 0;
        }
        // 9. Vertices at the planes, under random clip matrices: every polygon has its vertices well beyond one
        // plane but one, which is within a few units of the plane on either side (the x where the oracle's own
        // arithmetic changes sign, found by bisection, and steps around it): the form may skim a polygon only when
        // the engine drops it
        {
            uint32_t p0 = k.polys, t0 = k.trails, made = 0;
            for (int it = 0; it < 240; it++) {
                int type = it & 1, n = 3 + type, p = (it >> 1) & 3;
                skimBegin(type);
                if (it % 3) { loadMatrix(false); }
                if (it % 5 == 4) { uint32_t f = 0x400u << (rnd() % 9); cmd3(0x1B, f, f, f); } // scale 1/4 .. 64
                finish();
                int32_t m[16];
                for (int i = 0; i < 16; i++) m[i] = (int32_t)g->readClipMtxResult(i);
                int z = (int)(rnd() % 0x800) - 0x400;
                int32_t A = (p & 1) ? m[3] - m[p >> 1] : m[3] + m[p >> 1];
                int step = A ? 4096 / (A < 0 ? -A : A) : 1;
                step = step < 1 ? 1 : step > 64 ? 64 : step;
                // x at the plane for a given y (the first x on the far side), and which way "beyond" is
                auto edge = [&](int y, int &dir) -> int {
                    int lo = -32768, hi = 32767;
                    bool bl = skimDist(m, p, lo, y, z) < 0, bh = skimDist(m, p, hi, y, z) < 0;
                    if (bl == bh) return 0x10000;
                    while (hi - lo > 1) { int mid = (lo + hi) / 2; if ((skimDist(m, p, mid, y, z) < 0) == bl) lo = mid; else hi = mid; }
                    dir = bl ? -1 : 1;
                    return bl ? lo : hi;
                };
                bool ok = true;
                for (int q = 0; q < 26 && ok; q++) {
                    int near = (q == 0 || rnd() % 3) ? -1 : (int)(rnd() % (uint32_t)n); // (the first: dropped, starts the skim)
                    int vx[4], vy[4];
                    for (int i = 0; i < n; i++) {
                        int dir = 0;
                        vy[i] = (int)(rnd() % 0x800) - 0x400;
                        int e = edge(vy[i], dir);
                        if (e == 0x10000) { ok = false; break; }
                        int d = i == near ? ((int)(rnd() % 41) - 20) * ((rnd() & 1) ? step : 1)
                                          : dir * (0x200 + (int)(rnd() % 0x200)) * (step > 8 ? 8 : step);
                        vx[i] = e + d;
                        if (vx[i] < -32768 || vx[i] > 32767) { ok = false; break; }
                        if (i != near && skimDist(m, p, vx[i], vy[i], z) >= -100) { ok = false; break; }
                    }
                    if (!ok) break;
                    for (int i = 0; i < n; i++) {
                        if (rnd() & 1) cmd1(0x22, rnd());
                        if (i || q) { if (rnd() & 1) cmd1(0x25, v16(vx[i], vy[i])); else cmd2(0x23, v16(vx[i], vy[i]), (uint32_t)(uint16_t)(int16_t)z); }
                        else cmd2(0x23, v16(vx[i], vy[i]), (uint32_t)(uint16_t)(int16_t)z);
                    }
                    made++;
                }
                cmd1(0x50, 0);
                scenario("skim: vertices at the plane");
                SKCHECK(sameState());
            }
            if (lag) SKCHECK(made > 3000 && k.polys - p0 > 400 && k.trails - t0 > 250);
            if (lag) printf("geom: skim at the planes: %u polygons made, %u skimmed, %u skims ended by a vertex\n", made, k.polys - p0, k.trails - t0);
        }
    }
    geomCheckSkimLag = 0;
    printf("geom: skim: %u started, %u refused, %u polygons skimmed (%u vertices), %u ended by a vertex, %u by anything "
           "else, %u vertices executed from the window\n", k.starts, k.refused, k.polys, k.verts, k.trails, k.exits, k.replayed);
    SKCHECK(k.polys > 5000 && k.trails > 500 && k.exits > 500 && k.refused > 0);
}

// dec05-geom round 2: the lazy path (Gpu3D::geomLazy; DEVNOTES "One geometry run a display list"): every stretch
// recorded, built in one run at its swap, with the registers read and the state saved in between; the skim inside
// the replays. Everything against the oracle (the check build compares every call, every list a replay builds, and
// here the state files byte for byte)
static void testLazy() {
    const Gpu3D::SkimStats &k = Gpu3D::skimStats;
    Gpu3D::SkipStats s0 = {};
    uint64_t polys = 0, d0 = geomCheckStats.diffs;
    auto add = [&]() {
        const Gpu3D::SkipStats &q = g->skipStats;
        s0.swaps += q.swaps; s0.skippedSwaps += q.skippedSwaps; s0.replaysIn += q.replaysIn; s0.replaysOut += q.replaysOut;
        s0.replayCmds += q.replayCmds; s0.ramReplays += q.ramReplays; s0.snaps += q.snaps; s0.catchUps += q.catchUps;
        s0.skipTests += q.skipTests; s0.skipMtxReads += q.skipMtxReads; s0.recordFull += q.recordFull;
    };
    // 1. random streams, the registers read at random: every stretch built at its swap; then with plans that leave
    // one stretch in four unbuilt (some of those read by the rasteriser)
    for (int seed = 31; seed <= 42; seed++) {
        rng = seed * 7919;
        runMode = seed & 1;
        runProb = seed % 3 == 0 ? 8 : 2;
        lazyOn = seed > 38 ? 2 : 1;
        readRam = seed % 4 != 3;
        testRandom(30, &polys);
        add();
        char name[48];
        snprintf(name, sizeof name, "random stream %d, lazy", seed);
        scenario(name);
    }
    readRam = true;
    CHECK(s0.swaps > 300 && s0.replaysIn > 300 && s0.replayCmds > 20000);
    CHECK(lazySkipped > 10 && s0.replaysOut > 3);
    CHECK(s0.skipTests > 100 && s0.skipMtxReads > 1000 && s0.ramReplays > 50);
    // 2. the registers read after every write, and the state saved against the oracle's after every write
    uint64_t r0 = lazyReads;
    for (int seed = 43; seed <= 48; seed++) {
        rng = seed * 7919;
        runMode = seed & 1;
        runProb = 2;
        lazyOn = 1;
        lazyEvery = seed > 46 ? 2 : 1;
        testRandom(seed > 46 ? 3 : 12, &polys);
        add();
        char name[48];
        snprintf(name, sizeof name, "random stream %d, lazy, %s at every write", seed, lazyEvery == 2 ? "saves" : "reads");
        scenario(name);
    }
    lazyEvery = 0;
    CHECK(lazyReads - r0 > 20000 && lazySaves > 1500);
    CHECK_EQ_U32((uint32_t)lazyStateBad, 0);
    // 3. the lists and the FIFO full
    for (int m = 0; m < 2; m++) {
        runMode = m;
        rng = 5150 + m;
        lazyOn = 1;
        testOverflow(); // (it counts its halts from 0)
        add();
        scenario(m ? "list overflow, FIFO full, runs, lazy" : "list overflow, FIFO full, lazy");
        CHECK(halts > 0);
        testState();
        testSkipStat();
    }
    runMode = 0;
    // 4. the skim inside the replays (skimStream): stretches whose polygons are beyond one plane in long runs, with
    // commands of other kinds, vertices that come back inside, strips and polygons cut short between them; both lag
    // modes of the comparison (with the lag off the check ends a live skim at every call: a replay's are not touched)
    for (int pass = 0; pass < 4; pass++) {
        lazyOn = 1;
        runMode = pass & 1;
        geomCheckSkimLag = skimLagNow = pass >> 1;
        rng = 777 + pass;
        uint32_t p0 = k.polys, st0 = k.starts, ex0 = k.exits;
        fresh();
        g->skimArm = 1;
        cmd1(0x50, 0); // (one engine for the pass: recorded from its first swap on)
        finish();
        CHECK(g->skipping());
        for (int f = 0; f < 12; f++) {
            skimSetup(f & 1);
            for (int i = 0, n = 30 + rnd() % 30; i < n; i++) {
                uint32_t r = rnd() % 100;
                int fmt = (int)(rnd() % 5) | (int)((rnd() & 7) << 4);
                if (r < 70) { // a run of polygons beyond the right plane
                    for (int j = 0, m = 1 + (int)(rnd() % 40); j < m; j++)
                        skimPoly(3 + (f & 1), 0x3100 + (int)(rnd() % 0x800), (int)(rnd() % 0x400) - 0x200, 0, (int)(rnd() % 5) | (fmt & 0x70));
                }
                else if (r < 80) skimPoly(3 + (f & 1), (int)(rnd() % 0x200) - 0x100, (int)(rnd() % 0x200) - 0x100, 0, fmt); // inside
                else if (r < 85) { cmd1(0x29, 0x001F00C1 | (rnd() & 0x30)); cmd1(0x40, f & 1); }
                else if (r < 90) { cmd1(0x10, 2); cmd3(0x1C, fx12(smallM() / 16), fx12(smallM() / 16), 0); }
                else if (r < 93) cmd1(0x40, 2 + (rnd() & 1)); // a strip (no skim), then back
                else if (r < 96) { cmd2(0x23, v16(0x3000, 0), 0); cmd1(0x40, f & 1); } // a polygon cut short
                else if (r < 98) reads();
                else cmd1(0x2A, rnd());
                if (r >= 90 && r < 93) { someVertices(5, -1); cmd1(0x40, f & 1); }
            }
            if (f % 5 == 4) SKCHECK(sameState()); else cmd1(0x50, rnd() & 3);
            finish();
            lazyPlan();
        }
        add();
        scenario("skims inside the replays");
        SKCHECK(k.starts - st0 > 20 && k.polys - p0 > 200 && k.exits - ex0 > 20);
    }
    geomCheckSkimLag = skimLagNow = 0;
    // 5. the policy (geomLazy 1): long stretches in the default timing's short runs are recorded after the first one
    // has run eager, and one in LAZY_PROBE runs eager again; short stretches never are
    {
        lazyOn = 3;
        runMode = 0;
        rng = 4242;
        fresh();
        for (int f = 0; f < 80; f++) {
            skimSetup(f & 1);
            for (int i = 0; i < 3000; i++) skimPoly(3 + (f & 1), (int)(rnd() % 0x4000) - 0x2000, (int)(rnd() % 0x400) - 0x200, 0, (int)(rnd() % 5));
            cmd1(0x50, 0);
            finish();
            lazyPlan();
        }
        uint32_t in = g->skipStats.replaysIn, sw = g->skipStats.swaps;
        CHECK(sw == 80 && in >= 72 && in <= 77); // (80 swaps: the first and two probes eager, and the swap each follows)
        CHECK(g->lazyWant && g->skipping());
        add();
        scenario("the policy: long stretches recorded");
        fresh();
        for (int f = 0; f < 40; f++) {
            skimSetup(f & 1);
            for (int i = 0; i < 300; i++) skimPoly(3 + (f & 1), (int)(rnd() % 0x4000) - 0x2000, (int)(rnd() % 0x400) - 0x200, 0, (int)(rnd() % 5));
            cmd1(0x50, 0);
            finish();
            lazyPlan();
        }
        CHECK(g->skipStats.swaps == 40 && g->skipStats.replaysIn == 0 && !g->lazyWant && !g->skipping());
        scenario("the policy: short stretches eager");
    }
    lazyOn = 0;
    runProb = 2;
    printf("geom: lazy: %u swaps (%u left unbuilt), %u/%u replays (in/out) of %u commands, %u snapshots, %u RAM_COUNT "
           "builds, %u tests and %u matrix reads while recording, %llu plans, %llu writes with reads, %llu states saved; "
           "%llu polygons; %llu differences\n", s0.swaps, s0.skippedSwaps, s0.replaysIn, s0.replaysOut, s0.replayCmds, s0.snaps,
           s0.ramReplays, s0.skipTests, s0.skipMtxReads, (unsigned long long)lazyPlans, (unsigned long long)lazyReads,
           (unsigned long long)lazySaves, (unsigned long long)polys, (unsigned long long)(geomCheckStats.diffs - d0));
    CHECK_EQ_U32((uint32_t)(geomCheckStats.diffs - d0), 0);
}

// dec06-geomcuts: the skim over a recording (skimStream) takes VTX_DIFF (nds_geom_skim_diff) while the coordinates
// stay in VTX_16's range, and passes over the next dropped polygons only after a skim of fewer than
// nds_geom_skim_pays polygons. Recorded stretches of polygons beyond the right plane whose vertices after the first are
// VTX_DIFF (some of them leave VTX_16's range: x past 0x7FFF), mixed with the other forms, polygons inside, strips and
// polygons cut short, built at their swaps against the oracle with each pair of values (both lag modes, both FIFO
// paths). Then the counts: with VTX_DIFF taken the skims cover those polygons (off: each skim ends at the first
// VTX_DIFF, none skimmed); with pays 0 no dropped polygon is passed over after a skim of the recording (those passed
// over come from the eager skims of stretches that ran eager) and many more skims start
extern "C" int nds_geom_skim_pays, nds_geom_skim_diff;
static void testSkimStream() {
    const Gpu3D::SkimStats &k = Gpu3D::skimStats;
    uint32_t polys[4], passed[4], starts[4];
    for (int pass = 0; pass < 4; pass++) {
        nds_geom_skim_diff = pass & 1;
        nds_geom_skim_pays = pass & 2 ? 0 : 8;
        lazyOn = 1;
        runMode = pass & 1;
        geomCheckSkimLag = skimLagNow = pass >> 1;
        rng = 9001; // (the same stream in every pass)
        uint32_t p0 = k.polys, b0 = k.backoff, s0 = k.starts;
        fresh();
        g->skimArm = 1;
        cmd1(0x50, 0);
        finish();
        CHECK(g->skipping());
        for (int f = 0; f < 12; f++) {
            skimSetup(f & 1);
            for (int i = 0, n = 30 + rnd() % 30; i < n; i++) {
                uint32_t r = rnd() % 100;
                int attrs = (int)(rnd() & 7) << 4;
                if (r < 60) { // a run of polygons beyond the right plane, by VTX_DIFF
                    for (int j = 0, m = 1 + (int)(rnd() % 40); j < m; j++)
                        skimPoly(3 + (f & 1), 0x3100 + (int)(rnd() % 0x800), (int)(rnd() % 0x400) - 0x200, 0, 5 | attrs);
                }
                else if (r < 68) { // the same where VTX_DIFF leaves VTX_16's range
                    for (int j = 0, m = 1 + (int)(rnd() % 8); j < m; j++)
                        skimPoly(3 + (f & 1), 0x7E80 + (int)(rnd() % 0x100), (int)(rnd() % 0x400) - 0x200, 0, 5 | attrs);
                }
                else if (r < 76) { // other forms
                    for (int j = 0, m = 1 + (int)(rnd() % 10); j < m; j++)
                        skimPoly(3 + (f & 1), 0x3100 + (int)(rnd() % 0x800), (int)(rnd() % 0x400) - 0x200, 0, (int)(rnd() % 6) | attrs);
                }
                else if (r < 84) skimPoly(3 + (f & 1), (int)(rnd() % 0x200) - 0x100, (int)(rnd() % 0x200) - 0x100, 0, (int)(rnd() % 6) | attrs); // inside
                else if (r < 88) { cmd1(0x29, 0x001F00C1 | (rnd() & 0x30)); cmd1(0x40, f & 1); }
                else if (r < 91) { cmd1(0x10, 2); cmd3(0x1C, fx12(smallM() / 16), fx12(smallM() / 16), 0); }
                else if (r < 94) { cmd1(0x40, 2 + (rnd() & 1)); someVertices(5, -1); cmd1(0x40, f & 1); } // a strip, then back
                else if (r < 97) { cmd2(0x23, v16(0x3000, 0), 0); cmd1(0x28, rnd() & 0x3FFFFFFF); cmd1(0x40, f & 1); } // cut short
                else reads();
            }
            if (f % 5 == 4) SKCHECK(sameState()); else cmd1(0x50, rnd() & 3);
            finish();
            lazyPlan();
        }
        scenario("skims inside the replays, VTX_DIFF");
        polys[pass] = k.polys - p0; passed[pass] = k.backoff - b0; starts[pass] = k.starts - s0;
    }
    printf("geom: skimStream: polygons skimmed (VTX_DIFF off / on, pays 8) %u / %u, (pays 0) %u / %u; skims %u / %u, "
           "%u / %u; dropped polygons passed over %u / %u, %u / %u\n", polys[0], polys[1], polys[2], polys[3], starts[0],
           starts[1], starts[2], starts[3], passed[0], passed[1], passed[2], passed[3]);
    SKCHECK(polys[1] > 500 && polys[1] > 4 * polys[0] && polys[3] > 4 * polys[2]);
    SKCHECK(passed[0] > 1000 && 4 * passed[2] < passed[0] && starts[2] > 10 * starts[0]); // (the rest: eager skims)
    nds_geom_skim_diff = 1;
    nds_geom_skim_pays = 1;
    geomCheckSkimLag = skimLagNow = 0;
    lazyOn = 0;
    runMode = 0;
}

// dec05-gasm: finishList's W shifts made when the polygons are added (gpu_3d.cpp wsSide), behind nds_geom_ws. Lazy
// streams (every stretch recorded and built at its swap, the out-lists too) and eager ones against the oracle with the
// switch on, then off: polygons of the four kinds whose neighbours are culled, wholly outside or clipped (the discards
// and the clipper move vertices of the polygon being made), BEGIN_VTXS and matrix commands between a polygon's
// vertices, the state saved against the oracle's and loaded again in the middle of stretches (loadState empties the
// slots). The check build compares every recorded shift finishList takes with the one its vertices give
// (geomCheckStats.diffs). On: finishList took recorded shifts; off: none
extern "C" int nds_geom_ws;
extern "C" uint64_t geom_ws_used;
static bool reloadState() { // the engine's state saved and loaded back (the lists from the file)
    static uint8_t buf[1 << 20];
    FILE *f = fmemopen(buf, sizeof buf, "wb");
    if (!f) return false;
    g->saveState(f);
    long n = ftell(f);
    fclose(f);
    if (n < 400000 || !(f = fmemopen(buf, (size_t)n, "rb"))) return false;
    g->loadState(f);
    fclose(f);
    return true;
}
static void testWs() {
    for (int on = 1; on >= 0; on--) {
        nds_geom_ws = on;
        uint64_t u0 = geom_ws_used;
        int saves = 0, loads = 0;
        for (int seed = 0; seed < 8; seed++) {
            rng = 9001 + seed * 131 + on;
            lazyOn = seed < 6 ? 1 : 0;
            runMode = seed & 1;
            fresh();
            for (int f = 0; f < 8; f++) {
                perspective();
                for (int k = 0; k < 40; k++) {
                    // (a depth per group, from near the near plane to near the far one: W shifts of -8 to 0 and
                    // past, so that a shift taken from another polygon shows)
                    static const int depth[] = { 0x180, 0x500, 0x1800, 0x3000, 0x6000, 0x7800 };
                    cmd0(0x15);
                    cmd3(0x1C, fx12(smallM() / 8), fx12(smallM() / 8), fx12(-depth[rnd() % 6]));
                    cmd1(0x29, (uint32_t)(rnd() % 4) << 6 | 0x1F0000);
                    cmd1(0x40, rnd() % 4);
                    for (int i = 0, n = 3 + (int)(rnd() % 14); i < n; i++) {
                        uint32_t r = rnd() % 100;
                        if (r < 3) cmd1(0x40, rnd() % 4);                                        // a new list
                        else if (r < 6) cmd3(0x1C, fx12(smallM() / 8), fx12(smallM() / 8), 0);    // a matrix command
                        else if (r < 7 && saves < 60) { CHECK(sameState()); saves++; }
                        else if (r < 8 && loads < 60) { CHECK(reloadState()); loads++; }
                        int span = rnd() % 8 == 0 ? 0x7000 : 0x800; // (now and then beyond the planes)
                        int x = (int)(rnd() % (2 * span)) - span, y = (int)(rnd() % (2 * span)) - span;
                        cmd2(0x23, v16(x, y), (uint32_t)(uint16_t)(int16_t)((int)(rnd() % 0x200) - 0x100));
                    }
                }
                cmd1(0x50, rnd() & 3);
                finish();
                if (f & 1) lazyPlan();
            }
            char name[64];
            snprintf(name, sizeof name, "recorded W shifts %s, seed %d", on ? "on" : "off", seed);
            scenario(name);
        }
        uint64_t used = geom_ws_used - u0;
        printf("geom: recorded W shifts %s: %llu taken by finishList; %d states compared, %d loaded back\n", on ? "on" : "off",
               (unsigned long long)used, saves, loads);
        if (on) CHECK(used > 2000 && saves >= 30 && loads >= 30);
        else CHECK(used == 0);
    }
    nds_geom_ws = 1;
    lazyOn = 0;
    runMode = 0;
}
#endif

extern "C" void suite_run(void) {
#ifdef GEOM_CHECK
    setenv("GEOM_CHECK_QUIET", "1", 1);
    geomCheckStats.maxReports = 3;
#endif
    testKernels(check_argv && getenv("GEOM_KERNEL_N") ? (uint32_t)atoi(getenv("GEOM_KERNEL_N")) : 10000000u);
#ifndef GEOM_CHECK
    printf("geom: GEOM_CHECK oracle scenarios skipped (set NDSPIRE_GEOM_REF for geom_ref.cpp/.h)\n");
#else
    testMatrices();
    testPolygons();
    testPackedVertices();
    testClip();
    testEdgeBounds();
    testOverflow();
    testState();
    testSkim();
    testLazy();
    testSkimStream();
    testWs();
    uint64_t polys = 0;
    for (int seed = 1; seed <= 8; seed++) {
        rng = seed * 7919;
        testRandom(44, &polys);
        char name[32];
        snprintf(name, sizeof name, "random stream %d", seed);
        scenario(name);
    }
    // gx1: the same through writeGxFifoRun (packed words mostly; runs of random length, batches only between runs)
    runMode = 1;
    testOverflow(); // (it counts its halts from 0)
    scenario("list overflow, FIFO full, runs");
    CHECK(halts > 0);
    uint64_t polysRun = 0;
    for (int seed = 9; seed <= 14; seed++) {
        rng = seed * 7919;
        runProb = seed & 1 ? 2 : 8;
        testRandom(44, &polysRun);
        char name[32];
        snprintf(name, sizeof name, "random stream %d, runs", seed);
        scenario(name);
    }
    runProb = 2;
    runMode = 0;
    printf("geom: %llu writeGxFifoRun calls, %llu random-stream polygons\n", (unsigned long long)runCalls,
           (unsigned long long)polysRun);
    // geom2: skip mode (Gpu3D::setSkip, materialiseOut) on and off at random over the same kinds of streams, through
    // both FIFO paths; every observation and every list a replay builds against the oracle
    Gpu3D::SkipStats k0 = {};
    uint64_t polysSkip = 0;
    for (int seed = 15; seed <= 30; seed++) {
        rng = seed * 7919;
        runMode = seed & 1;
        // (geom3: seeds 27-30 decide at the swaps only: whole frames skipped, compacted at their swap)
        skipChaos = seed > 26 ? 1000000 : seed % 3 == 0 ? 7 : 37;
        readRam = seed <= 26;
        needFull = seed % 4 == 1; // geom3: the compaction by a full state replay (its list "full") in a quarter
        testRandom(40, &polysSkip);
        const Gpu3D::SkipStats &k = g->skipStats;
        k0.skippedSwaps += k.skippedSwaps; k0.replaysIn += k.replaysIn; k0.replaysOut += k.replaysOut;
        k0.replayCmds += k.replayCmds; k0.ramReplays += k.ramReplays;
        k0.compactions += k.compactions; k0.compactRun += k.compactRun; k0.compactFull += k.compactFull;
        k0.catchUps += k.catchUps; k0.catchUpOps += k.catchUpOps; k0.skipTests += k.skipTests;
        k0.skipMtxReads += k.skipMtxReads;
        char name[40];
        snprintf(name, sizeof name, "random stream %d, skip mode", seed);
        scenario(name);
    }
    for (int m = 0; m < 2; m++) {
        runMode = m;
        rng = 4242 + m;
        skipChaos = 0;
        testSkipState();
        testSkipParity();
        testSkipBuckets();
        testSkipStat();
        testSkipFifo();
        if (m == 0) testCompact();
        skipChaos = 37;
        testOverflow();
        scenario(m ? "list overflow, FIFO full, runs, skip mode" : "list overflow, FIFO full, skip mode");
    }
    skipChaos = 0;
    runMode = 0;
    needFull = false;
    readRam = true;
    printf("geom: skip mode: %llu toggles, %u swaps skipped, %u/%u replays (in/out), %u commands replayed, %u RAM_COUNT "
           "replays, %llu polygons\n", (unsigned long long)skipToggles, k0.skippedSwaps, k0.replaysIn, k0.replaysOut,
           k0.replayCmds, k0.ramReplays, (unsigned long long)polysSkip);
    printf("geom: geom3: %u compactions (%u by a full state replay) running %u commands, %u catch-ups of %u matrix "
           "commands, %u tests and %u CLIPMTX/VECMTX reads in skip mode\n", k0.compactions, k0.compactFull, k0.compactRun,
           k0.catchUps, k0.catchUpOps, k0.skipTests, k0.skipMtxReads);
    CHECK(k0.compactions > 50 && k0.compactFull > 10 && k0.compactFull < k0.compactions && k0.compactRun > 1000);
    CHECK(k0.catchUps > 100 && k0.catchUpOps > 1000 && k0.skipTests > 1000 && k0.skipMtxReads > 1000);
    CHECK(k0.skippedSwaps > 100);
    CHECK(k0.replaysIn > 1000 && k0.replaysOut > 50 && k0.replayCmds > 10000 && k0.ramReplays > 50);
    CHECK(parityKept > 0); // (the strip continued after the overflow was kept in one of the built frames)
    CHECK(runCalls > 1000);
    CHECK(polysRun >= 5000);
    printf("geom: %llu calls compared, %llu commands, %llu swaps, %llu vertices submitted, %llu random-stream polygons "
           "swapped out, %llu halts; %llu differences\n", (unsigned long long)geomCheckStats.calls,
           (unsigned long long)geomCheckStats.commands, (unsigned long long)geomCheckStats.swaps,
           (unsigned long long)geomCheckStats.submitted, (unsigned long long)polys, (unsigned long long)halts,
           (unsigned long long)geomCheckStats.diffs);
    CHECK(polys >= 10000);
    CHECK_EQ_U32((uint32_t)geomCheckStats.diffs, 0);
#endif
}

/* gx_direct (geom-eager; DEVNOTES "geom-eager"): the fast timing's direct loop (Gpu3D::directRun: a command executed
 * when its last word comes) against the ring path it stands in for (gxDirect 0, the referee). Two GEOM_STANDALONE
 * engines in the calculator's fast timing (gxFast 2, eager: geomLazy 0), built with GEOM_FXLOG so that each logs its
 * side effects on the machine (GX_SCHEDULE, the GXFIFO DMA requests, the IRQ, the CPU halt and unhalt, the 3D
 * invalidation: src/video/geom/geom_fx.h). Random frames (matrix, state, test and vertex commands, packed four to a
 * word and fewer, with parameters) go to both through writeGxFifoRun in runs of random length (up to 2002 words, so
 * that the drains fall inside the runs, at the ring's wrap, on WRITERUN_ASM's four-vertex steps and after its MTX_PUSH
 * breaks on ARM) and through writeGxFifo word by word; between them port writes (whole commands between the delivery's
 * commands), GXSTAT writes (the IRQ modes, with IE bit 21 on in some frames: then the engines drain after every word),
 * every register read, the state file of both compared, a state saved and loaded into both, and words delivered
 * behind a SWAP_BUFFERS before the V-blank's swap. After every call: the side-effect logs equal (the same drains with
 * the same effects in the same order) and the FIFO's state the machine sees (the count, the pipe, GXSTAT's FIFO bits,
 * the packed word; with both FIFOs empty all of GXSTAT and the queues), every read equal; at the swaps the built
 * lists. Six passes: the skim on the direct engine only (its skims end direct mode: the rest of the pass goes into
 * the ring), on the referee only, on neither (the skim's window is the program's: one engine at a time), port
 * writes of one entry anywhere (inside a packed command's parameters, a NooDS quirk that puts the queues off: the
 * direct loop stays off), the same with commands that leave the queues alone (the entries out of their rows: the
 * catch-up must leave them to the ring), and frames of 8,000 commands and more for the lazy policy (geomLazy 1: its counts of
 * commands and runs compared when both FIFOs are empty, and both kinds of stretch seen). Words written one by one take
 * the ring path's push in both engines; the direct loop runs their whole commands before a run's passes (directCatch).
 * A harness check first: one word more to one engine must be seen. Counts that the direct loop ran (and stopped at a
 * halt and at a skim), caught up with the port's commands, and that drains fell inside runs are checked too. */
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <vector>
#define private public // (the FIFO's state, to count what the direct loop did)
#include "../../../src/noods/core/gpu/gpu_3d.h"
#undef private
#include "../../../src/noods/core/settings.h"
extern "C" {
#include "check.h"
}
extern "C" { extern int geom_standalone_ie; }

int Settings::highRes3D = 0;

static uint32_t rng = 1;
static uint32_t rnd() { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }
static int32_t crd(int range) { return (int32_t)(rnd() % (2 * range + 1)) - range; }
static uint32_t v16(int32_t x, int32_t y) { return (uint32_t)(uint16_t)x | (uint32_t)(uint16_t)y << 16; }
// (two random coordinates in this order: as one call's arguments their order is the compiler's, geom_sa)
static uint32_t rv16(int32_t ox, int rx, int32_t oy, int ry) { int32_t x = ox + crd(rx); int32_t y = oy + crd(ry); return v16(x, y); }

static const uint8_t counts[0x80] = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 1, 1, 1, 0, 16, 12, 16, 12, 9, 3, 3, 0, 0, 0,
    1, 1, 1, 2, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 1, 1, 1, 1, 32, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 3, 2, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
};

// a packed GXFIFO stream: up to four commands a word (parameterless ones anywhere in it, unknown bytes too), their
// parameters after it
struct Stream {
    uint32_t w[32768];
    uint32_t n = 0;
    uint8_t c[4];
    uint32_t p[4][32];
    int nc = 0;
    void flush() {
        if (!nc) return;
        uint32_t word = 0;
        for (int i = 0; i < nc; i++) word |= (uint32_t)c[i] << (8 * i);
        w[n++] = word;
        for (int i = 0; i < nc; i++)
            for (int j = 0; j < counts[c[i] & 0x7F]; j++) w[n++] = p[i][j];
        nc = 0;
    }
    void cmd(uint8_t k, const uint32_t *q = nullptr) {
        c[nc] = k;
        for (int j = 0; j < counts[k & 0x7F]; j++) p[nc][j] = q ? q[j] : rnd();
        if (++nc == 4 || rnd() % 3 == 0) flush();
    }
    void cmd1(uint8_t k, uint32_t a) { cmd(k, &a); }
};

static Gpu3D *R, *D; // R: the ring path (gxDirect 0), D: the direct loop (gxDirect 1)
static uint8_t lazyMode;
static Gpu3D *mk(uint8_t direct) {
    Gpu3D *e = new (calloc(1, sizeof(Gpu3D))) Gpu3D(nullptr); // zeroed, as the emulator's Core is
    e->geomLazy = lazyMode;
    e->gxFast = 2;
    e->gxDirect = direct;
    return e;
}
static void drop(Gpu3D *e) { e->~Gpu3D(); free(e); }

static uint32_t fxBad, readBad, stateBad, listBad, swapBad, calls, fxEvents, directCalls, haltStops, skimStops, runDrains;
extern uint32_t gx_direct_catches; // (gpu_3d.cpp directCatch: the port's whole commands run before a delivery's passes)
static const char *pass = "";

// the two engines' side effects since the last call: equal, then cleared
// (on a difference: the last calls and both engines' FIFO state after each)
struct Snap { const char *what; uint32_t word, st[2][9]; };
static Snap hist[8];
static uint32_t lastWord;
static void snap(Snap &h, const char *what) {
    h.what = what;
    h.word = lastWord;
    for (int j = 0; j < 2; j++) {
        Gpu3D *e = j ? D : R;
        uint32_t v[9] = { e->state, e->gxPending, e->fifo.count, e->gxDone, e->gxFifo, e->gxFifoCount, e->pipeSize, e->gxStat,
                          (e->fifo.count ? e->fifo.buf[e->fifo.head].command : 0xFFu) | (e->testQueue & 0xFF) << 8 |
                          (e->matrixQueue & 0xFF) << 16 };
        memcpy(h.st[j], v, sizeof v);
    }
}
static void fx(const char *what) {
    calls++;
    const GeomFx &a = R->fx, &b = D->fx;
    bool same = a.n == b.n && !memcmp(a.ev, b.ev, 4 * (a.n < 64 ? a.n : 64));
    snap(hist[calls & 7], what);
    // the FIFO's state (the count, the pipe, GXSTAT's FIFO bits 16-27 and IRQ mode, the packed word, the drain due):
    // the same after every call whatever the engines executed so far (the queues, the busy bits and the matrix
    // stack's bits follow the commands executed: equal at the drains, which every reader makes)
    same = same && R->fifo.count == D->fifo.count && R->pipeSize == D->pipeSize &&
           (R->gxStat & 0xCFFF0000u) == (D->gxStat & 0xCFFF0000u) && R->gxFifo == D->gxFifo &&
           R->gxFifoCount == D->gxFifoCount && R->gxPending == D->gxPending;
    // (with both FIFOs empty, all of GXSTAT and the queues)
    // (with both FIFOs empty, all of GXSTAT, the queues and the lazy policy's counts: commands run and runs since the
    // swap, which the direct loop counts as it executes)
    if (!R->fifo.count && !D->fifo.count)
        same = same && R->gxStat == D->gxStat && R->testQueue == D->testQueue && R->matrixQueue == D->matrixQueue &&
               R->stretchCmds == D->stretchCmds && R->stretchRuns == D->stretchRuns;
    if (!same && fxBad++ < 5) {
        printf("gx_direct %s: call %u (%s): the side effects or the FIFO's state differ (%u / %u events)\n", pass, calls, what, a.n, b.n);
        for (uint32_t i = 0; i < 64 && (i < a.n || i < b.n); i++)
            if (i >= a.n || i >= b.n || a.ev[i] != b.ev[i])
                printf("  event %u: %08x / %08x\n", i, i < a.n ? a.ev[i] : 0, i < b.n ? b.ev[i] : 0);
        for (uint32_t k = calls - 7; k != calls + 1; k++) {
            const Snap &h = hist[k & 7];
            printf("  call %u %s (word %08x): state pending count done packed cnt pipe stat mq.tq.front\n", k, h.what ? h.what : "", h.word);
            for (int j = 0; j < 2; j++)
                printf("    %c %u %u %u %u %08x %u %u %08x %06x\n", j ? 'D' : 'R', h.st[j][0], h.st[j][1], h.st[j][2], h.st[j][3],
                       h.st[j][4], h.st[j][5], h.st[j][6], h.st[j][7], h.st[j][8]);
        }
    }
    fxEvents += a.n;
    R->fx.clear();
    D->fx.clear();
    if (D->gxDone) directCalls++;
    if (D->gxDone && D->fifo.count > D->gxDone + D->gxFifoCount) {
        if (D->state == GX_HALTED) haltStops++;
        else if (D->skimPlane) skimStops++;
    }
    CHECK_EQ_U32(R->gxDone, 0);
}

static void reads(const char *where) {
    uint32_t a[34], b[34];
    Gpu3D *e[2] = { R, D };
    for (int j = 0; j < 2; j++) {
        uint32_t *q = j ? b : a;
        *q++ = e[j]->readGxStat();
        for (int x = 0; x < 4; x++) *q++ = e[j]->readPosResult(x);
        for (int x = 0; x < 3; x++) *q++ = e[j]->readVecResult(x);
        for (int x = 0; x < 16; x++) *q++ = e[j]->readClipMtxResult(x);
        for (int x = 0; x < 9; x++) *q++ = e[j]->readVecMtxResult(x);
        *q++ = e[j]->readRamCount();
    }
    if (memcmp(a, b, sizeof a) && readBad++ < 5) {
        printf("gx_direct %s: call %u %s: a register read differs\n", pass, calls, where);
        for (int i = 0; i < 34; i++) if (a[i] != b[i]) printf("  read %d: %08x / %08x\n", i, a[i], b[i]);
    }
    fx(where);
}

static uint8_t *bufA, *bufB;
enum { STATE_MAX = 4 << 20 };
static long stateOf(Gpu3D *e, uint8_t *buf) {
    FILE *f = fmemopen(buf, STATE_MAX, "wb");
    e->saveState(f);
    long n = ftell(f);
    fclose(f);
    return n;
}
static void states(bool reload) {
    long na = stateOf(R, bufA), nb = stateOf(D, bufB);
    if ((na != nb || na < 100000 || memcmp(bufA, bufB, (size_t)na)) && stateBad++ < 5)
        printf("gx_direct %s: call %u: the state files differ (%ld / %ld bytes)\n", pass, calls, na, nb);
    fx("state save");
    if (!reload) return;
    // a state saved and loaded into both (the referee's file: equal to the other's)
    for (int j = 0; j < 2; j++) {
        Gpu3D *e = j ? D : R;
        FILE *f = fmemopen(bufA, (size_t)na, "rb");
        e->loadState(f);
        fclose(f);
    }
    fx("state load");
}

static void lists(int frame) {
    bool ok = R->polygonCountOut == D->polygonCountOut && R->vertexCountOut == D->vertexCountOut;
    for (uint32_t i = 0; ok && i < R->polygonCountOut; i++) {
        const _Polygon &p = R->polygonsOut[i], &q = D->polygonsOut[i];
        ok = !memcmp(&p, &q, sizeof p) && !memcmp(&R->verticesOut[p.vertices], &D->verticesOut[q.vertices], p.size * sizeof(Vertex));
    }
    if (!ok && listBad++ < 5) printf("gx_direct %s: frame %d: the lists differ (%u / %u polygons, %u / %u vertices)\n", pass, frame,
                                     R->polygonCountOut, D->polygonCountOut, R->vertexCountOut, D->vertexCountOut);
}

// a port write (one entry: a command of n parameters takes n of them, as games write them)
static void port(Gpu3D *e, uint32_t cmd, uint32_t v) {
    switch (cmd) {
        case 0: e->writeMtxPush(~0u, v); break;
        case 1: e->writeMtxPop(~0u, 1); break;
        case 2: e->writeMtxIdentity(~0u, v); break;
        case 3: e->writeColor(~0u, v); break;
        case 4: e->writeTexCoord(~0u, v); break;
        case 5: e->writeVtx16(~0u, v); break;
        case 6: e->writeVtxXY(~0u, v); break;
        case 7: e->writeMtxTrans(~0u, v & 0xFFFF); break;
        case 8: e->writeVecTest(~0u, v & 0x3FFFFFFF); break;
        case 9: e->writeBoxTest(~0u, v & 0x0FFF0FFF); break;
        default: e->writeEndVtxs(~0u, v); break;
    }
}
static const uint8_t portWords[11] = { 1, 1, 1, 1, 1, 2, 1, 3, 1, 3, 1 };
// port writes anywhere, one entry (inside a packed command's parameters: NooDS's quirk). 1: any command; 2: only
// commands that leave the test and matrix queues alone, so the queues stay balanced and only directCatch's row test
// keeps the direct loop off such entries
static int quirks;
static const uint8_t noQueue[7] = { 2, 3, 4, 5, 6, 7, 10 };

// the words [i, end) to both engines: runs of random length (a DMA's, up to kmax words) or word by word (the CPU's),
// with port writes, GXSTAT writes and reads between them
static uint32_t kmax;
static void deliver(const Stream &s, uint32_t i, uint32_t end) {
    while (i < end) {
        uint32_t k = 1 + rnd() % kmax;
        if (k > 2000) k = 2000 + rnd() % 3; // (and some to the frame's end)
        if (k > end - i) k = end - i;
        if (rnd() % 3) {
            lastWord = k;
            R->writeGxFifoRun(s.w + i, k);
            D->writeGxFifoRun(s.w + i, k);
            // (each drain's batchEnd logs one unhalt: more than one in a run, a drain inside it)
            uint32_t un = 0;
            for (uint32_t x = 0; x < (R->fx.n < 64 ? R->fx.n : 64); x++) un += (R->fx.ev[x] >> 24) == GFX_UNHALT;
            if (un > 1) runDrains += un - 1;
            fx("run");
        }
        else for (uint32_t j = 0; j < k; j++) {
            lastWord = s.w[i + j];
            R->writeGxFifo(~0u, s.w[i + j]);
            D->writeGxFifo(~0u, s.w[i + j]);
            fx("word");
        }
        i += k;
        uint32_t r = rnd() % 64;
        if (r == 0 && quirks && (quirks == 1 || rnd() % 8 == 0)) { // (2: rarer, so the direct loop runs between them)
            uint32_t c = quirks == 2 ? noQueue[rnd() % 7] : rnd() % 11, v = rnd();
            port(R, c, v); port(D, c, v); fx("port");
        }
        else if (r == 0 && !R->gxFifoCount) // (a whole command between the delivery's)
            for (uint32_t c = rnd() % 11, j = 0; j < portWords[c]; j++) { uint32_t v = rnd(); port(R, c, v); port(D, c, v); fx("port"); }
        else if (r == 1) { uint32_t v = rnd() & 0xC0008000u; R->writeGxStat(~0u, v); D->writeGxStat(~0u, v); fx("GXSTAT write"); }
        else if (r == 2) reads("between deliveries");
        else if (r == 3) states(rnd() & 1);
    }
}

static void matrices(Stream &s) {
    s.cmd1(0x10, 0);
    static const int32_t proj[16] = { 0x1000, 0, 0, 0,  0, 0x1555, 0, 0,  0, 0, -0x1020, -0x1000,  0, 0, -0x100, 0 };
    uint32_t q[16];
    for (int i = 0; i < 16; i++) q[i] = (uint32_t)proj[i];
    s.cmd(0x16, q);
    s.cmd1(0x10, 2);
    s.cmd(0x15);
    uint32_t t[3] = { (uint32_t)crd(0x2000), (uint32_t)crd(0x2000), (uint32_t)(-0x3000 + crd(0x800)) };
    s.cmd(0x1C, t);
    for (int k = 0, n = (int)(rnd() % 5); k < n; k++) {
        switch (rnd() % 8) {
            case 0: s.cmd(0x11); break;                                     // MTX_PUSH
            case 1: s.cmd1(0x12, 1); break;                                 // MTX_POP 1
            case 2: s.cmd1(0x13, rnd() & 31); break;                        // MTX_STORE
            case 3: s.cmd1(0x14, rnd() & 31); break;                        // MTX_RESTORE
            case 4: { uint32_t sc[3] = { 0x1000 + (uint32_t)crd(0x400), 0x1000, 0x1000 + (uint32_t)crd(0x400) }; s.cmd(0x1B, sc); } break;
            case 5: { uint32_t m[12]; for (int i = 0; i < 12; i++) m[i] = (uint32_t)crd(0x1000); s.cmd(0x19, m); } break; // MTX_MULT_4x3
            case 6: s.cmd(0x00); break;                                     // an unknown byte: an entry of its own
            default: { uint32_t m[9]; for (int i = 0; i < 9; i++) m[i] = (uint32_t)crd(0x1000); s.cmd(0x1A, m); } break; // MTX_MULT_3x3
        }
    }
}
static void attrs(Stream &s) {
    s.cmd1(0x29, 0x1F00C0 | (rnd() & 0xF));
    if (rnd() & 1) s.cmd1(0x2A, rnd() & 0xBFFFFFFF);
    if (rnd() & 1) s.cmd1(0x2B, rnd() & 0x1FFF);
    if (rnd() & 1) s.cmd1(0x30, rnd() & 0xFFFF7FFF);
    if (rnd() & 1) s.cmd1(0x31, rnd() & 0xFFFF7FFF);
    for (uint32_t l = 0; l < 4; l++) if (rnd() & 1) { s.cmd1(0x32, (l << 30) | (rnd() & 0x3FFFFFFF)); s.cmd1(0x33, (l << 30) | (rnd() & 0x7FFF)); }
    if (rnd() % 4 == 0) s.cmd(0x34);
    if (rnd() % 3 == 0) { uint32_t q[3] = { rv16(0, 0x1000, 0, 0x1000), (uint32_t)(uint16_t)crd(0x1000), 0 }; s.cmd(0x71, q); } // POS_TEST
    if (rnd() % 3 == 0) s.cmd1(0x72, rnd() & 0x3FFFFFFF);                                                                         // VEC_TEST
    if (rnd() % 3 == 0) { uint32_t q[3] = { rv16(0, 0x1000, 0, 0x1000), v16(crd(0x1000), 0x400), v16(0x400, 0x400) }; s.cmd(0x70, q); } // BOX_TEST
    if (rnd() % 8 == 0) s.cmd1(0x60, 0xBFFF0000);                                                                                 // VIEWPORT
}
// a mesh; far ones lie wholly outside the view (their polygons dropped: the skim's starts)
static void mesh(Stream &s) {
    s.cmd1(0x40, rnd() & 3);
    bool far = rnd() % 3 == 0;
    int32_t cx = far ? (rnd() & 1 ? 0x6000 : -0x6000) : crd(0x2000), cy = crd(0x2000), cz = crd(0x2000);
    int r16 = far ? 0x400 : 0x800;
    for (int i = 0, nv = 3 + (int)(rnd() % 60); i < nv; i++) {
        uint32_t r = rnd();
        if (r % 5 == 0) s.cmd1(0x20, rnd() & 0x7FFF);
        if (r % 7 == 1) s.cmd1(0x21, rnd() & 0x3FFFFFFF);
        if (r % 4 == 2) s.cmd1(0x22, rnd());
        switch (rnd() % 7) {
            case 0: { uint32_t q[2] = { rv16(cx, r16, cy, r16), (uint32_t)(uint16_t)(cz + crd(r16)) }; s.cmd(0x23, q); } break;
            case 1: s.cmd1(0x24, rnd() & 0x3FFFFFFF); break;
            case 2: case 6: s.cmd1(0x25, rv16(cx, r16, cy, r16)); break;
            case 3: s.cmd1(0x26, rv16(cx, r16, cz, r16)); break;
            case 4: s.cmd1(0x27, rv16(cy, r16, cz, r16)); break;
            default: s.cmd1(0x28, rnd() & 0x3FFFFFFF); break;
        }
    }
    if (rnd() & 1) s.cmd(0x41);
}

// one pass: frames to both engines; behind is the next frame's start delivered before the swap (the engine halted)
static void run(const char *name, uint8_t skimR, uint8_t skimD, int nframes, int quirk = 0, uint8_t lazy = 0) {
    pass = name;
    rng = 0x2545F491u; // (each pass its own stream: one pass's draws do not move another's)
    for (const char *c = name; *c; c++) rng = (rng ^ (uint8_t)*c) * 16777619u;
    quirks = quirk;
    lazyMode = lazy;
    R = mk(0);
    D = mk(1);
    R->skimArm = skimR;
    D->skimArm = skimD;
    uint32_t starts0 = Gpu3D::skimStats.starts;
    calls = fxEvents = directCalls = haltStops = skimStops = runDrains = gx_direct_catches = 0;
    static Stream s;
    uint32_t behind = 0;
    for (int f = 0; f < nframes; f++) {
        static const uint32_t kmaxes[] = { 4, 16, 48, 300, 700, 2000, 2000, 4000 };
        kmax = kmaxes[rnd() % 8];
        // (the lazy pass: frames of 8,000 commands and more, in stretches of short runs and of long ones by turns, so
        // that the policy records some and runs others eager)
        bool big = lazy && (f / 40) % 2 == 0;
        if (lazy) kmax = big ? 16 + rnd() % 32 : 2000;
        geom_standalone_ie = rnd() % 4 == 0;
        if (behind) { memmove(s.w, s.w + s.n - behind, 4 * behind); s.n = behind; }
        else s.n = 0;
        s.nc = 0;
        uint32_t from = behind;
        behind = 0;
        if (from) deliver(s, 0, from); // (the rest of the words that came behind the last swap)
        matrices(s);
        attrs(s);
        for (int m = 0, nm = lazy ? 150 + (int)(rnd() % 60) : 2 + (int)(rnd() % 24); m < nm; m++) {
            mesh(s);
            if (rnd() % 4 == 0) attrs(s);
            if (rnd() % 3 == 0) matrices(s);
        }
        s.cmd1(0x50, rnd() & 3);
        s.flush();
        // words of the next frame's start after the SWAP_BUFFERS, delivered before the swap (some of them)
        uint32_t mark = s.n, after = 0;
        if (rnd() % 3 == 0) { matrices(s); s.flush(); after = s.n - mark; }
        uint32_t early = after ? rnd() % (after + 1) : 0;
        deliver(s, from, mark + early);
        behind = after - early;
        bool wr = R->shouldSwap(), wd = D->shouldSwap();
        fx("shouldSwap");
        if (wr != wd && swapBad++ < 5) printf("gx_direct %s: frame %d: waits for the swap: %d / %d\n", pass, f, wr, wd);
        if (wr) R->swapBuffers();
        if (wd) D->swapBuffers();
        fx("swap");
        if (rnd() % 4 == 0) reads("after the swap");
        if (rnd() % 8 == 0) states(rnd() & 1);
        lists(f);
    }
    printf("gx_direct %s: %u calls, %u side effects; %u calls left entries executed by the direct loop (%u behind a halt, "
           "%u behind a skim; %u catch-ups of the port's commands), %u drains inside runs; %u skims started; %u/%u/%u/%u/%u "
           "differences so far (effects, reads, states, lists, swaps)\n", pass, calls, fxEvents, directCalls, haltStops,
           skimStops, gx_direct_catches, runDrains, Gpu3D::skimStats.starts - starts0, fxBad, readBad, stateBad, listBad, swapBad);
    uint32_t lazySwaps = D->skipStats.snaps, swapsSeen = D->skipStats.swaps;
    if (lazy) printf("  lazy policy: %u stretches recorded in %u swaps on the direct engine (%u on the referee; %u, %u "
                     "allocations failed)\n", lazySwaps, swapsSeen, R->skipStats.snaps, D->skipStats.recordFail,
                     R->skipStats.recordFail);
    drop(R);
    drop(D);
    // what each pass must have exercised: the direct loop left executed entries after most calls, stopped behind a
    // halt (a SWAP_BUFFERS with words after it) and, with the skim on the direct engine, behind a skim; drains inside
    // runs (the ones the direct loop's passes must place where the ring path's do). With the quirk, the direct loop
    // stops for good once a port write inside a command's parameters has put the queues off (directOk); with the
    // queues balanced it goes on, and catches up wherever the waiting entries lie in their rows
    if (quirk == 1) { CHECK(directCalls * 10 < calls); return; }
    if (quirk == 2) { CHECK(directCalls * 20 > calls); CHECK(gx_direct_catches > 100); return; }
    if (lazy) { CHECK(lazySwaps > 10 && lazySwaps + 10 < swapsSeen); CHECK(directCalls * 8 > calls); return; } // (both kinds of frame)
    CHECK(directCalls * 4 > calls);
    CHECK(gx_direct_catches > 1000);
    CHECK(haltStops > 20);
    CHECK(skimD ? skimStops > 1000 : skimStops == 0);
    CHECK(runDrains > 100);
}

void suite_run(void) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    bufA = (uint8_t *)malloc(STATE_MAX);
    bufB = (uint8_t *)malloc(STATE_MAX);
    // the harness sees a difference: one word more to the direct engine
    {
        R = mk(0);
        D = mk(1);
        static const uint32_t w[3] = { 0x00000020, 0x00007FFF, 0x00000020 }; // (D: COLOR packed, waiting)
        R->writeGxFifoRun(w, 2);
        D->writeGxFifoRun(w, 3);
        check_push();
        long na = stateOf(R, bufA), nb = stateOf(D, bufB);
        CHECK(na == nb && !memcmp(bufA, bufB, (size_t)na));
        check_counts_t c = check_pop();
        CHECK_EQ_U32(c.failed, 1);
        drop(R);
        drop(D);
    }
    run("skim direct", 0, 1, 300);
    run("skim referee", 1, 0, 150);
    run("no skim", 0, 0, 150);
    run("port writes inside commands", 0, 1, 100, 1);
    run("port writes inside commands, queues balanced", 0, 1, 150, 2);
    run("lazy policy", 1, 1, 200, 0, 1);
    CHECK_EQ_U32(fxBad, 0);
    CHECK_EQ_U32(readBad, 0);
    CHECK_EQ_U32(stateBad, 0);
    CHECK_EQ_U32(listBad, 0);
    CHECK_EQ_U32(swapBad, 0);
    free(bufA);
    free(bufB);
}

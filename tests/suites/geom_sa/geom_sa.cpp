/* geom_sa (dec12-harvest; DEVNOTES "dec12-harvest", item 1): a GEOM_STANDALONE engine (no GEOM_CHECK: the build of
 * tests/suites/dl_cache, tools/geombench, tools/geom) in the fast timing with every stretch recorded (geomLazy 2,
 * gxFast 2: lazyRun, writeGxFifoLazy) against the same engine delivering at once (geomLazy 0). Random frames (matrix,
 * state, test and vertex commands, packed, with their parameters) go to both through writeGxFifoRun in runs of random
 * length (a DMA) and through writeGxFifo word by word (the CPU's port). After every SWAP_BUFFERS both must wait for
 * the swap; then every register read (GXSTAT, the test results, CLIPMTX, VECMTX, RAM_COUNT) and the built lists
 * polygon by polygon must be equal, and in a frame of three a RAM_COUNT and a CLIPMTX read come mid-frame (the lazy
 * engine builds its recording there). On ARM lazyRun's assembler (SKIPRUN_ASM) classifies commands by lazyTab, which
 * only skimInit made: the standalone constructor (gpu_3d.h) never called it, so on ARM every command was taken as a
 * parameterless one (its parameters as command words) and SWAP_BUFFERS stayed in the FIFO. The host's C loop reads
 * paramCounts and skipEnt instead (lazyTab only gates writeGxFifoLazy's shortcut there), so only ARM failed.
 * geom-eager: a second pass with the eager engine's direct loop on (gxDirect 1, DEVNOTES "geom-eager"). */
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include "../../../src/noods/core/gpu/gpu_3d.h"
#include "../../../src/noods/core/settings.h"
extern "C" {
#include "check.h"
}

int Settings::highRes3D = 0;

static uint32_t rng = 1;
static uint32_t rnd() { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }
static int32_t crd(int range) { return (int32_t)(rnd() % (2 * range + 1)) - range; }
static uint32_t v16(int32_t x, int32_t y) { return (uint32_t)(uint16_t)x | (uint32_t)(uint16_t)y << 16; }
// two random coordinates in this order (as arguments of one call their order is the compiler's: GCC takes them the
// other way on ARM than on x86, and the host and qemu legs would test other frames)
static uint32_t rv16(int32_t ox, int rx, int32_t oy, int ry) { int32_t x = ox + crd(rx); int32_t y = oy + crd(ry); return v16(x, y); }

static const uint8_t counts[0x80] = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 1, 1, 1, 0, 16, 12, 16, 12, 9, 3, 3, 0, 0, 0,
    1, 1, 1, 2, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 1, 1, 1, 1, 32, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 3, 2, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
};

// a packed GXFIFO stream: up to four commands a word, their parameters after it
struct Stream {
    uint32_t w[16384];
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
            for (int j = 0; j < counts[c[i]]; j++) w[n++] = p[i][j];
        nc = 0;
    }
    void cmd(uint8_t k, const uint32_t *q = nullptr) {
        c[nc] = k;
        for (int j = 0; j < counts[k]; j++) p[nc][j] = q ? q[j] : rnd();
        if (++nc == 4 || rnd() % 3 == 0) flush();
    }
    void cmd1(uint8_t k, uint32_t a) { cmd(k, &a); }
};

static Gpu3D *E, *L; // E delivers at once (geomLazy 0), L records every stretch (geomLazy 2)
static Gpu3D *mk(uint8_t lazy) {
    Gpu3D *e = new (calloc(1, sizeof(Gpu3D))) Gpu3D(nullptr); // zeroed, as the emulator's Core is
    e->geomLazy = lazy;
    e->gxFast = 2;
    return e;
}
static void drop(Gpu3D *e) { e->~Gpu3D(); free(e); }

static uint32_t readBad, listBad, swapBad, frames, midReads;
static void reads(const char *where, int frame) {
    uint32_t a[34], b[34];
    Gpu3D *e[2] = { E, L };
    for (int j = 0; j < 2; j++) {
        uint32_t *q = j ? b : a;
        *q++ = e[j]->readGxStat();
        for (int x = 0; x < 4; x++) *q++ = e[j]->readPosResult(x);
        for (int x = 0; x < 3; x++) *q++ = e[j]->readVecResult(x);
        for (int x = 0; x < 16; x++) *q++ = e[j]->readClipMtxResult(x);
        for (int x = 0; x < 9; x++) *q++ = e[j]->readVecMtxResult(x);
        *q++ = e[j]->readRamCount();
    }
    if (memcmp(a, b, sizeof a)) {
        if (readBad++ < 5) {
            printf("geom_sa: frame %d %s: a register read differs\n", frame, where);
            for (int i = 0; i < 34; i++) if (a[i] != b[i]) printf("  read %d: %08x / %08x\n", i, a[i], b[i]);
        }
    }
}
static void lists(int frame) {
    E->materialiseOut(); L->materialiseOut();
    bool ok = E->polygonCountOut == L->polygonCountOut && E->vertexCountOut == L->vertexCountOut;
    for (uint32_t i = 0; ok && i < E->polygonCountOut; i++) {
        const _Polygon &p = E->polygonsOut[i], &q = L->polygonsOut[i];
        ok = !memcmp(&p, &q, sizeof p) && !memcmp(&E->verticesOut[p.vertices], &L->verticesOut[q.vertices], p.size * sizeof(Vertex));
    }
    if (!ok && listBad++ < 5) printf("geom_sa: frame %d: the lists differ (%u / %u polygons, %u / %u vertices)\n", frame,
                                     E->polygonCountOut, L->polygonCountOut, E->vertexCountOut, L->vertexCountOut);
}

// the words to both engines: a DMA's run of random length or the CPU's port word by word
static uint32_t directLeft; // (geom-eager: deliveries after which E's direct loop held executed entries)
static void deliver(const Stream &s) {
    uint32_t i = 0;
    while (i < s.n) {
        uint32_t k = 1 + rnd() % 48;
        if (k > s.n - i) k = s.n - i;
        if (rnd() & 1) { E->writeGxFifoRun(s.w + i, k); L->writeGxFifoRun(s.w + i, k); }
        else for (uint32_t j = 0; j < k; j++) { E->writeGxFifo(~0u, s.w[i + j]); L->writeGxFifo(~0u, s.w[i + j]); }
        directLeft += E->gxDone != 0;
        i += k;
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
    for (int k = 0, n = (int)(rnd() % 4); k < n; k++) {
        switch (rnd() % 6) {
            case 0: s.cmd(0x11); break;                                     // MTX_PUSH
            case 1: s.cmd1(0x12, 1); break;                                 // MTX_POP 1
            case 2: s.cmd1(0x13, rnd() & 31); break;                        // MTX_STORE
            case 3: s.cmd1(0x14, rnd() & 31); break;                        // MTX_RESTORE
            case 4: { uint32_t sc[3] = { 0x1000 + (uint32_t)crd(0x400), 0x1000, 0x1000 + (uint32_t)crd(0x400) }; s.cmd(0x1B, sc); } break;
            default: { uint32_t m[9]; for (int i = 0; i < 9; i++) m[i] = (uint32_t)crd(0x1000); s.cmd(0x1A, m); } break; // MTX_MULT_3x3
        }
    }
}
static void states(Stream &s) {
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
static void mesh(Stream &s) {
    s.cmd1(0x40, rnd() & 3);
    int32_t cx = crd(0x2000), cy = crd(0x2000), cz = crd(0x2000);
    for (int i = 0, nv = 3 + (int)(rnd() % 30); i < nv; i++) {
        uint32_t r = rnd();
        if (r % 5 == 0) s.cmd1(0x20, rnd() & 0x7FFF);
        if (r % 7 == 1) s.cmd1(0x21, rnd() & 0x3FFFFFFF);
        if (r % 4 == 2) s.cmd1(0x22, rnd());
        switch (rnd() % 6) {
            case 0: { uint32_t q[2] = { rv16(cx, 0x800, cy, 0x800), (uint32_t)(uint16_t)(cz + crd(0x800)) }; s.cmd(0x23, q); } break;
            case 1: s.cmd1(0x24, rnd() & 0x3FFFFFFF); break;
            case 2: s.cmd1(0x25, rv16(cx, 0x800, cy, 0x800)); break;
            case 3: s.cmd1(0x26, rv16(cx, 0x800, cz, 0x800)); break;
            case 4: s.cmd1(0x27, rv16(cy, 0x800, cz, 0x800)); break;
            default: s.cmd1(0x28, rnd() & 0x3FFFFFFF); break;
        }
    }
    if (rnd() & 1) s.cmd(0x41);
}

// geom-eager: the same frames with E's direct loop on (gxDirect 1: the commands executed as their last word comes,
// DEVNOTES "geom-eager") against the recording engine
static void pass(uint8_t direct) {
    E = mk(0);
    L = mk(2);
    E->gxDirect = direct;
    frames = midReads = readBad = listBad = swapBad = directLeft = 0;
    static Stream s;
    for (int f = 0; f < 240; f++) {
        s.n = 0;
        s.nc = 0;
        matrices(s);
        states(s);
        int nm = 2 + (int)(rnd() % 12), mid = rnd() % 3 == 0 ? (int)(rnd() % nm) : -1;
        for (int m = 0; m < nm; m++) {
            mesh(s);
            if (m == mid) { // a read mid-frame: what was delivered so far, then the rest
                s.flush();
                deliver(s);
                s.n = 0;
                reads("mid-frame", f);
                midReads++;
            }
        }
        s.cmd1(0x50, rnd() & 3);
        s.flush();
        deliver(s);
        bool we = E->shouldSwap(), wl = L->shouldSwap();
        if (!we || !wl) { if (swapBad++ < 5) printf("geom_sa: frame %d: waits for the swap: %d / %d (GXSTAT %08x / %08x)\n", f, we, wl, E->readGxStat(), L->readGxStat()); }
        if (we) E->swapBuffers();
        if (wl) L->swapBuffers();
        E->geomPlan(~0u);
        L->geomPlan(~0u);
        reads("after the swap", f);
        lists(f);
        frames++;
    }
    CHECK_EQ_U32(swapBad, 0);
    CHECK_EQ_U32(readBad, 0);
    CHECK_EQ_U32(listBad, 0);
    CHECK(L->skipStats.replaysIn > 100); // (the lazy engine recorded and built its stretches)
    CHECK(midReads > 40);
    printf("geom_sa%s: %u frames, %u mid-frame reads, %u stretches built from the recording; %u swap, %u read, %u list "
           "differences; %u deliveries left entries executed by the direct loop\n", direct ? " (direct loop)" : "",
           frames, midReads, L->skipStats.replaysIn, swapBad, readBad, listBad, directLeft);
    CHECK(direct ? directLeft > 1000 : directLeft == 0);
    drop(E);
    drop(L);
}

void suite_run(void) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    pass(0);
    pass(1);
}

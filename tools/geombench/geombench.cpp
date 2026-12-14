/* tools/geombench: replays GX call streams dumped by the check build (GEOM_DUMP=FROM:N:PATH, geom_check.h) through
 * the geometry engine alone (src/noods/core/gpu/gpu_3d.cpp built GEOM_STANDALONE: no machine around it), between
 * plugin marks, and checks the result against the oracle (src/video/geom/geom_ref.cpp) replayed on the same stream:
 *   - every register read in the dump returns what the game got (both engines);
 *   - at every swap, the polygon and vertex lists handed to the rasteriser, their counts and GXSTAT (FNV-1a);
 *   - at the end, the whole state file of both engines, byte for byte.
 * Usage: tools/geombench/geombench.sh DUMP... (builds build/geombench/geombench.elf, runs it under the ARM926 plugin;
 * prints instructions and model cycles per replayed swap, then the busiest functions). Seconds per run.
 * geom2: `geombench skipN DUMP RESULT` replays with the geometry skip (Gpu3D::setSkip): the frame ending at swap k is
 * built only when k % N == 0 (N = 0: never), as a frontend drawing one frame in N would ask; every read must still
 * return what the game got, and every built swap's lists must hash as the oracle's. `skipx`: every frame skipped and
 * every swapped-out list built afterwards by the replay (Gpu3D::materialiseOut), each compared. The state file is not
 * compared in these modes (skip mode leaves stale list entries past the counts as they were). */
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <vector>
#include "../../src/noods/core/gpu/gpu_3d.h"
#include "../../src/video/geom/geom_ref.h"
#include "../../src/video/geom/geom_check.h"
#include "../../src/noods/core/settings.h"

int Settings::highRes3D = 0;

extern "C" void __attribute__((noinline)) bench_mark(void) { __asm__ volatile("" ::: "memory"); }

static uint32_t fnv(uint32_t h, const void *p, size_t n) {
    const uint8_t *b = (const uint8_t*)p;
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 16777619u;
    return h;
}

template <class G> static uint32_t outHash(G &g) {
    uint32_t h = 2166136261u;
    uint32_t hdr[3] = { g.polygonCountOut, g.vertexCountOut, g.readGxStat() };
    h = fnv(h, hdr, sizeof hdr);
    h = fnv(h, g.polygonsOut, g.polygonCountOut * sizeof(_Polygon));
    h = fnv(h, g.verticesOut, g.vertexCountOut * sizeof(Vertex));
    return h;
}

template <class G> static void writePort(G &g, uint32_t cmd, uint32_t mask, uint32_t value) {
    switch (cmd) {
        case 0x10: g.writeMtxMode(mask, value); break;
        case 0x11: g.writeMtxPush(mask, value); break;
        case 0x12: g.writeMtxPop(mask, value); break;
        case 0x13: g.writeMtxStore(mask, value); break;
        case 0x14: g.writeMtxRestore(mask, value); break;
        case 0x15: g.writeMtxIdentity(mask, value); break;
        case 0x16: g.writeMtxLoad44(mask, value); break;
        case 0x17: g.writeMtxLoad43(mask, value); break;
        case 0x18: g.writeMtxMult44(mask, value); break;
        case 0x19: g.writeMtxMult43(mask, value); break;
        case 0x1A: g.writeMtxMult33(mask, value); break;
        case 0x1B: g.writeMtxScale(mask, value); break;
        case 0x1C: g.writeMtxTrans(mask, value); break;
        case 0x20: g.writeColor(mask, value); break;
        case 0x21: g.writeNormal(mask, value); break;
        case 0x22: g.writeTexCoord(mask, value); break;
        case 0x23: g.writeVtx16(mask, value); break;
        case 0x24: g.writeVtx10(mask, value); break;
        case 0x25: g.writeVtxXY(mask, value); break;
        case 0x26: g.writeVtxXZ(mask, value); break;
        case 0x27: g.writeVtxYZ(mask, value); break;
        case 0x28: g.writeVtxDiff(mask, value); break;
        case 0x29: g.writePolygonAttr(mask, value); break;
        case 0x2A: g.writeTexImageParam(mask, value); break;
        case 0x2B: g.writePlttBase(mask, value); break;
        case 0x30: g.writeDifAmb(mask, value); break;
        case 0x31: g.writeSpeEmi(mask, value); break;
        case 0x32: g.writeLightVector(mask, value); break;
        case 0x33: g.writeLightColor(mask, value); break;
        case 0x34: g.writeShininess(mask, value); break;
        case 0x40: g.writeBeginVtxs(mask, value); break;
        case 0x41: g.writeEndVtxs(mask, value); break;
        case 0x50: g.writeSwapBuffers(mask, value); break;
        case 0x60: g.writeViewport(mask, value); break;
        case 0x70: g.writeBoxTest(mask, value); break;
        case 0x71: g.writePosTest(mask, value); break;
        case 0x72: g.writeVecTest(mask, value); break;
    }
}

static uint64_t readBad;

// geom2: the skip pattern (skipMode: 0 off, 1 skipN, 2 skipx) and what it compared
static int skipMode, skipN;
static std::vector<uint32_t> refHashes;
static uint32_t skipCompared, skipBad;
static void skipStart(Gpu3D &g, uint32_t k) { // the frame that ends at swap k starts
    if (skipMode == 2) g.setSkip(true);
    else if (skipMode == 1) g.setSkip(skipN == 0 || k % skipN != 0);
}
static void skipSwap(Gpu3D &g, uint32_t k, uint32_t h) {
    if (skipMode == 2) { g.materialiseOut(); h = outHash(g); }
    else if (g.outPending) return;
    skipCompared++;
    if (k - 1 >= refHashes.size() || refHashes[k - 1] != h) skipBad++;
}
static void skipStart(GeomRef &, uint32_t) {}
static void skipSwap(GeomRef &, uint32_t, uint32_t) {}

// geom2: GEOM_RUNS=N (default 112, the GXFIFO DMA's run; 0 = off): consecutive whole-word GXFIFO writes go to Gpu3D in
// runs of up to N words through writeGxFifoRun, as the DMA's do (the oracle takes them one by one; nothing runs between)
static uint32_t runMax = 112;
static void flushWords(Gpu3D &g, const uint32_t *w, uint32_t n) { if (n) g.writeGxFifoRun(w, n); }
static void flushWords(GeomRef &g, const uint32_t *w, uint32_t n) { for (uint32_t i = 0; i < n; i++) g.writeGxFifo(~0u, w[i]); }

/* Replays recs on g; timed: plugin marks around each swap's span (and the hash outside them) */
template <class G> static void replay(G &g, const std::vector<uint32_t> &recs, std::vector<uint32_t> &hashes, bool timed) {
    size_t n = recs.size() / 3;
    skipStart(g, 1);
    if (timed) bench_mark();
    uint32_t wbuf[256], wn = 0;
    for (size_t i = 0; i < n; i++) {
        uint32_t k = recs[i * 3], a = recs[i * 3 + 1], b = recs[i * 3 + 2], v = b;
        if (runMax && k == GREC_GXFIFO && a == ~0u) {
            wbuf[wn++] = b;
            if (wn == runMax) { flushWords(g, wbuf, wn); wn = 0; }
            continue;
        }
        if (wn) { flushWords(g, wbuf, wn); wn = 0; }
        switch (k) {
            case GREC_GXFIFO: g.writeGxFifo(a, b); break;
            case GREC_GXSTAT: g.writeGxStat(a, b); break;
            case GREC_RUN: g.runCommands(); break;
            case GREC_SWAP:
                g.swapBuffers();
                if (timed) bench_mark();
                hashes.push_back(outHash(g));
                skipSwap(g, (uint32_t)hashes.size(), hashes.back());
                skipStart(g, (uint32_t)hashes.size() + 1);
                if (timed) bench_mark();
                break;
            case GREC_RD_GXSTAT: v = g.readGxStat(); break;
            case GREC_RD_POS: v = g.readPosResult(a); break;
            case GREC_RD_VEC: v = g.readVecResult(a); break;
            case GREC_RD_RAMCOUNT: v = g.readRamCount(); break;
            case GREC_RD_CLIPMTX: v = g.readClipMtxResult(a); break;
            case GREC_RD_VECMTX: v = g.readVecMtxResult(a); break;
            default: writePort(g, k & 0xFF, a, b); break;
        }
        if (v != b) readBad++;
    }
    if (wn) flushWords(g, wbuf, wn);
    if (timed) bench_mark();
}

static Gpu3D *fast;
static GeomRef *ref;

static void saveFast(FILE *f) { fast->saveState(f); }
static void saveRef(FILE *f) { ref->saveState(f); }

/* geombench ref|fast DUMP RESULT: replays DUMP on the oracle or on Gpu3D. ref writes RESULT (the swap hashes, the
 * read mismatches, then the state file); fast reads it and compares (the plugin run then holds only Gpu3D's work
 * and the replay loop) */
int main(int argc, char **argv) {
    // dec05-geom: noskim = fast without the skim (Gpu3D::skimArm; on by default, as in the emulator)
    static char fastWord[] = "fast";
    bool noSkim = argc == 4 && !strcmp(argv[1], "noskim");
    if (noSkim) argv[1] = fastWord;
    if (argc != 4 || (strcmp(argv[1], "ref") && strcmp(argv[1], "fast") && strncmp(argv[1], "skip", 4))) {
        printf("usage: geombench ref|fast|noskim|skipN|skipx DUMP RESULT\n");
        return 2;
    }
    bool isRef = !strcmp(argv[1], "ref");
    if (getenv("GEOM_RUNS")) { runMax = (uint32_t)atoi(getenv("GEOM_RUNS")); if (runMax > 256) runMax = 256; }
    if (!strncmp(argv[1], "skip", 4)) {
        skipMode = argv[1][4] == 'x' ? 2 : 1;
        skipN = atoi(argv[1] + 4);
        // the oracle's swap hashes from the ref run's result
        char rp[512];
        snprintf(rp, sizeof rp, "%s.ref", argv[3]);
        FILE *r = fopen(rp, "rb");
        uint32_t hdr[2];
        if (!r || fread(hdr, 4, 2, r) != 2) { printf("%s: no ref result (run ref first)\n", rp); return 1; }
        refHashes.resize(hdr[0]);
        if (fread(refHashes.data(), 4, hdr[0], r) != hdr[0]) { printf("%s: short\n", rp); return 1; }
        fclose(r);
    }
    // zeroed, as the emulator's Core is (noods_core.cpp)
    if (isRef) ref = new (calloc(1, sizeof(GeomRef))) GeomRef(); else fast = new (calloc(1, sizeof(Gpu3D))) Gpu3D(nullptr);
    if (!isRef && noSkim) fast->skimArm = 0;
    FILE *f = fopen(argv[2], "rb");
    if (!f) { printf("cannot open %s\n", argv[2]); return 1; }
    uint32_t magic = 0;
    if (fread(&magic, 4, 1, f) != 1 || magic != GEOM_DUMP_MAGIC) { printf("%s: not a geometry dump\n", argv[2]); return 1; }
    if (isRef) ref->loadState(f); else fast->loadState(f);
    std::vector<uint32_t> recs;
    static uint32_t buf[4096];
    size_t got;
    while ((got = fread(buf, 4, 4096, f)) > 0) recs.insert(recs.end(), buf, buf + got);
    fclose(f);
    std::vector<uint32_t> h;
    readBad = 0;
    if (isRef) replay(*ref, recs, h, false); else replay(*fast, recs, h, true);
    // the result: swap count, read mismatches, hashes, then the state file
    if (skipMode) {
        printf("%s %s: %u calls, %u swaps, %u reads differ from the dump; %u swaps' lists compared with the oracle's, %u "
               "differ; %u/%u replays (in/out), %u commands replayed\n", argv[1], argv[2], (unsigned)(recs.size() / 3),
               (unsigned)h.size(), (unsigned)readBad, skipCompared, skipBad, fast->skipStats.replaysIn,
               fast->skipStats.replaysOut, fast->skipStats.replayCmds);
        return readBad || skipBad || !skipCompared ? 1 : 0;
    }
    char tmp[512];
    snprintf(tmp, sizeof tmp, "%s.%s", argv[3], argv[1]);
    FILE *o = fopen(tmp, "wb");
    uint32_t hdr[2] = { (uint32_t)h.size(), (uint32_t)readBad };
    fwrite(hdr, 4, 2, o);
    fwrite(h.data(), 4, h.size(), o);
    if (isRef) saveRef(o); else saveFast(o);
    fclose(o);
    printf("%s %s: %u calls, %u swaps, %u reads differ from the dump; last swap %u polygons %u vertices\n", argv[1],
           argv[2], (unsigned)(recs.size() / 3), (unsigned)h.size(), (unsigned)readBad,
           isRef ? ref->polygonCountOut : fast->polygonCountOut, isRef ? ref->vertexCountOut : fast->vertexCountOut);
    if (!isRef) {
        const Gpu3D::SkimStats &k = fast->skimStats;
        printf("skim %s: %u started (%u refused, %u dropped polygons passed over), %u polygons = %u vertices skimmed, %u "
               "ended by a vertex, %u by anything else, %u vertices executed from the window\n",
               fast->skimArm ? "on" : "off", k.starts, k.refused, k.backoff, k.polys, k.verts, k.trails, k.exits, k.replayed);
    }
    return readBad ? 1 : 0;
}

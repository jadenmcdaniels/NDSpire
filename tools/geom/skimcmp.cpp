/* tools/geom/skimcmp: dec05-geom, the skim on against the skim off in one program. Replays a GX call stream dumped by
 * the check build (GEOM_DUMP=FROM:N:PATH, as tools/geombench) on two Gpu3D engines in step, one with Gpu3D::skimArm
 * off, and compares every value a read returns, the whole state file after every swap, and (EVERY=N) the whole state
 * file after every Nth call as well (a state save ends an open skim: with a small N the skim's recovery runs at
 * every kind of place a stream has). RUNS=N: consecutive whole-word GXFIFO writes go in as runs of up to N words
 * (writeGxFifoRun, as the DMA's do; default 112, 0 = one by one).
 * Round 2, LAZY=1: the lazy path on against it off instead (Gpu3D::geomLazy 2 on the second engine, LAZY=2: geomLazy 1,
 * the policy; the skim on both;
 * a plan after every swap and after every state compared, which builds the stretch). FAST=1: both engines in the
 * fast timing (gxFast 2: they drain themselves, so the dump's runCommands calls are dropped; a swap comes at the
 * dump's swap when the engine waits for it, or sooner when the FIFO behind a SWAP_BUFFERS holds 128 entries, as a
 * V-blank that came then); IE=1: with the GXFIFO interrupt enabled in IE (the drains then follow GXSTAT's mode
 * bits). READS=1: every register read on both engines after every call (GXSTAT, the test results, the clip and
 * vector matrices), compared.
 * geom-eager, DIRECT=1: the fast timing's direct loop on the second engine against the ring path (Gpu3D::gxDirect 1 /
 * 0, both FAST and eager with the skim on), built with GEOM_FXLOG: after every call the side effects asked of the
 * machine (schedule, DMA, IRQ, halt, unhalt, invalidate, in order) and the FIFO's state the machine sees (the count,
 * the pipe, GXSTAT's FIFO bits, the packed word) compared too. DIRECT=2: the skim on the direct engine only.
 * Usage: tools/geom/skimcmp.sh DUMP... (builds build/geomprobe/skimcmp). Exit status 1 on any difference. */
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <vector>
#define private public // (DIRECT: the FIFO's state)
#include "../../src/noods/core/gpu/gpu_3d.h"
#undef private
#include "../../src/video/geom/geom_check.h"
#include "../../src/noods/core/settings.h"

int Settings::highRes3D = 0;
extern "C" { extern int geom_standalone_ie; }
static int lazyMode, fastMode, readsMode, directMode;

static void writePort(Gpu3D &g, uint32_t cmd, uint32_t mask, uint32_t value) {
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

static std::vector<uint8_t> stateOf(Gpu3D *g) {
    char *p = nullptr;
    size_t n = 0;
    FILE *m = open_memstream(&p, &n);
    g->saveState(m);
    fclose(m);
    std::vector<uint8_t> v(p, p + n);
    free(p);
    return v;
}

static uint32_t step(Gpu3D *g, uint32_t k, uint32_t a, uint32_t b) {
    uint32_t v = b;
    switch (k) {
        case GREC_GXFIFO: g->writeGxFifo(a, b); break;
        case GREC_GXSTAT: g->writeGxStat(a, b); break;
        case GREC_RUN: if (!fastMode) g->runCommands(); break;
        case GREC_SWAP: if (!fastMode) g->swapBuffers(); else if (g->shouldSwap()) { g->swapBuffers(); v = 1; } else v = 0; break;
        case GREC_RD_GXSTAT: v = g->readGxStat(); break;
        case GREC_RD_POS: v = g->readPosResult(a); break;
        case GREC_RD_VEC: v = g->readVecResult(a); break;
        case GREC_RD_RAMCOUNT: v = g->readRamCount(); break;
        case GREC_RD_CLIPMTX: v = g->readClipMtxResult(a); break;
        case GREC_RD_VECMTX: v = g->readVecMtxResult(a); break;
        default: writePort(*g, k & 0xFF, a, b); break;
    }
    return v;
}

// (an option: NAME=VALUE after the dump, else the environment's: the ARM build under qemu-arm has no environment)
static int optc;
static char **optv;
static const char *opt(const char *name) {
    size_t n = strlen(name);
    for (int i = 2; i < optc; i++) if (!strncmp(optv[i], name, n) && optv[i][n] == '=') return optv[i] + n + 1;
    return getenv(name);
}

int main(int argc, char **argv) {
    if (argc < 2) { printf("usage: skimcmp DUMP [NAME=VALUE...]\n"); return 2; }
    optc = argc;
    optv = argv;
    Gpu3D *g[2];
    FILE *f = fopen(argv[1], "rb");
    if (!f) { printf("cannot open %s\n", argv[1]); return 1; }
    uint32_t magic = 0;
    if (fread(&magic, 4, 1, f) != 1 || magic != GEOM_DUMP_MAGIC) { printf("%s: not a geometry dump\n", argv[1]); return 1; }
    long at = ftell(f);
    lazyMode = opt("LAZY") ? atoi(opt("LAZY")) : 0;
    fastMode = opt("FAST") ? atoi(opt("FAST")) : 0;
    readsMode = opt("READS") ? atoi(opt("READS")) : 0;
    directMode = opt("DIRECT") ? atoi(opt("DIRECT")) : 0;
    if (directMode) { fastMode = 1; lazyMode = 0; }
    geom_standalone_ie = opt("IE") ? atoi(opt("IE")) : 0;
    for (int i = 0; i < 2; i++) {
        g[i] = new (calloc(1, sizeof(Gpu3D))) Gpu3D(nullptr);
        fseek(f, at, SEEK_SET);
        g[i]->loadState(f);
        g[i]->skimArm = lazyMode ? 1 : (uint8_t)i;
        g[i]->geomLazy = lazyMode && i ? (lazyMode == 2 ? 1 : 2) : 0; // (LAZY=1: always; LAZY=2: by the policy)
        g[i]->gxFast = fastMode ? 2 : 0;
        if (directMode) { g[i]->gxDirect = (uint8_t)i; g[i]->skimArm = directMode == 2 ? (uint8_t)i : 1; }
    }
    size_t fxEvents = 0, directCalls = 0;
    std::vector<uint32_t> recs;
    static uint32_t buf[4098];
    size_t got;
    while ((got = fread(buf, 4, 4098, f)) > 0) recs.insert(recs.end(), buf, buf + got);
    fclose(f);
    uint32_t every = opt("EVERY") ? (uint32_t)atoi(opt("EVERY")) : 0;
    uint32_t runMax = opt("RUNS") ? (uint32_t)atoi(opt("RUNS")) : 112;
    if (runMax > 256) runMax = 256;
    size_t n = recs.size() / 3, swaps = 0, compared = 0, bad = 0, reads = 0, early = 0, late = 0, allReads = 0;
    // one swap on both engines (FAST: wherever it comes), the state files compared, the lazy engine's plan after it
    auto cmpState = [&](size_t i, uint32_t k) {
        std::vector<uint8_t> s0 = stateOf(g[0]), s1 = stateOf(g[1]);
        compared++;
        if (s0 != s1) {
            size_t d = 0, nd = 0;
            for (size_t j = 0; j < s0.size() && j < s1.size(); j++) if (s0[j] != s1[j]) { if (!nd) d = j; nd++; }
            printf("%s: call %lu (kind %x, swap %lu): the state files differ in %lu bytes, the first at %lu of %lu / %lu\n",
                   argv[1], i, k, swaps, nd, d, s0.size(), s1.size());
            bad++;
        }
        if (lazyMode) g[1]->geomPlan(~0u); // (a save builds the stretch: recorded again from here)
    };
    auto readAll = [&](size_t i, uint32_t k) {
        allReads++;
        uint32_t a[2][33];
        for (int j = 0; j < 2; j++) {
            uint32_t *q = a[j];
            *q++ = g[j]->readGxStat();
            for (int x = 0; x < 4; x++) *q++ = g[j]->readPosResult(x);
            for (int x = 0; x < 3; x++) *q++ = g[j]->readVecResult(x);
            for (int x = 0; x < 16; x++) *q++ = g[j]->readClipMtxResult(x);
            for (int x = 0; x < 9; x++) *q++ = g[j]->readVecMtxResult(x);
        }
        if (memcmp(a[0], a[1], sizeof(a[0]))) {
            int x = 0;
            while (a[0][x] == a[1][x]) x++;
            printf("%s: call %lu (kind %x): register read %d after it returns %08x / %08x\n", argv[1], i, k, x, a[0][x], a[1][x]);
            bad++;
        }
    };
    // DIRECT: the side effects of the call and the FIFO's state after it
    auto cmpFx = [&](size_t i, uint32_t k) {
        if (!directMode) return;
        const GeomFx &a = g[0]->fx, &b = g[1]->fx;
        const Gpu3D &r = *g[0], &d = *g[1];
        fxEvents += a.n;
        if (d.gxDone) directCalls++;
        if (a.n != b.n || memcmp(a.ev, b.ev, 4 * (a.n < 64 ? a.n : 64)) || r.fifo.count != d.fifo.count ||
            r.pipeSize != d.pipeSize || (r.gxStat & 0xCFFF0000u) != (d.gxStat & 0xCFFF0000u) || r.gxFifo != d.gxFifo ||
            r.gxFifoCount != d.gxFifoCount || r.gxPending != d.gxPending) {
            printf("%s: call %lu (kind %x): the side effects (%u / %u) or the FIFO's state differ (count %u / %u, GXSTAT %08x / "
                   "%08x, packed %08x / %08x)\n", argv[1], i, k, a.n, b.n, r.fifo.count, d.fifo.count, r.gxStat, d.gxStat,
                   r.gxFifo, d.gxFifo);
            bad++;
        }
        g[0]->fx.clear();
        g[1]->fx.clear();
    };
    auto earlySwap = [&](size_t i) { // FAST: the engine waits for the swap with the FIFO filling behind it
        if (!fastMode) return;
        bool w0 = g[0]->shouldSwap(), w1 = g[1]->shouldSwap();
        cmpFx(i, GREC_SWAP);
        if (w0 != w1) { printf("%s: call %lu: one engine waits for the swap, the other does not\n", argv[1], i); bad++; return; }
        if (!w0) return;
        uint32_t st = g[0]->readGxStat();
        if (directMode && g[1]->readGxStat() != st) { printf("%s: call %lu: GXSTAT differs\n", argv[1], i); bad++; }
        cmpFx(i, GREC_RD_GXSTAT);
        if (((st >> 16) & 0x1FF) < 128) return;
        g[0]->swapBuffers(); g[1]->swapBuffers();
        cmpFx(i, GREC_SWAP);
        swaps++; early++;
        cmpState(i, GREC_SWAP);
    };
    uint32_t wbuf[256], wn = 0;
    size_t kinds[16] = {}, segs[16] = {};
    bool wordsSince = false;
    for (size_t i = 0; i < n && bad < 5; i++) {
        uint32_t k = recs[i * 3], a = recs[i * 3 + 1], b = recs[i * 3 + 2];
        bool cmp = k == GREC_SWAP || (every && i % every == 0);
        // (KINDS=1: the calls by kind, and the runs of FIFO words that end at a read: what a lazy engine must execute)
        if (k < 16) kinds[k]++;
        if (k == GREC_GXFIFO || k == GREC_RUN) wordsSince = true;
        else if (k >= GREC_RD_GXSTAT && k < 16 && wordsSince) { wordsSince = false; segs[k]++; }
        else if (k == GREC_SWAP) wordsSince = false;
        if (fastMode && k == GREC_RUN) continue;
        if (runMax && k == GREC_GXFIFO && a == ~0u && !cmp) {
            wbuf[wn++] = b;
            if (wn == runMax) {
                earlySwap(i);
                for (int j = 0; j < 2; j++) g[j]->writeGxFifoRun(wbuf, wn);
                cmpFx(i, GREC_RUN);
                wn = 0;
                if (readsMode) readAll(i, k);
            }
            continue;
        }
        if (wn) {
            earlySwap(i);
            for (int j = 0; j < 2; j++) g[j]->writeGxFifoRun(wbuf, wn);
            cmpFx(i, GREC_RUN);
            wn = 0;
            if (readsMode) readAll(i, k);
        }
        if (k != GREC_SWAP && k < GREC_RD_GXSTAT) earlySwap(i);
        uint32_t v0 = step(g[0], k, a, b), v1 = step(g[1], k, a, b);
        cmpFx(i, k);
        if (fastMode && k == GREC_SWAP && !v0 && !v1) { late++; continue; } // (it came sooner)
        if (readsMode && k != GREC_SWAP) readAll(i, k);
        if (k >= GREC_RD_GXSTAT && k <= GREC_RD_VECMTX) reads++;
        if (v0 != v1) { printf("%s: call %lu (kind %x): the read returns %08x without the skim, %08x with it\n", argv[1], i, k, v0, v1); bad++; }
        if (k == GREC_SWAP) swaps++;
        if (cmp) cmpState(i, k);
    }
    const Gpu3D::SkimStats &s = g[1]->skimStats;
    printf("%s%s%s%s: %lu calls, %lu swaps, %lu reads, %lu state files compared: %lu differences; skim: %u started, %u polygons "
           "= %u vertices skimmed, %u ended by a vertex, %u by anything else, %u vertices executed from the window\n",
           argv[1], lazyMode ? " LAZY" : "", fastMode ? " FAST" : "", geom_standalone_ie ? " IE" : "", n, swaps, reads, compared, bad,
           s.starts, s.polys, s.verts, s.trails, s.exits, s.replayed);
    if (directMode)
        printf("  direct: %lu side effects compared, %lu calls left entries executed by the direct loop\n", fxEvents, directCalls);
    if (lazyMode || fastMode) {
        const Gpu3D::SkipStats &q = g[1]->skipStats;
        printf("  lazy engine: %u swaps, %u/%u replays (in/out) of %u commands, %u snapshots, %u RAM_COUNT builds, %u tests and %u "
               "matrix reads while recording; %lu swaps came sooner than the dump's (%lu of the dump's dropped), %lu "
               "calls followed by all the register reads\n", q.swaps, q.replaysIn, q.replaysOut, q.replayCmds, q.snaps, q.ramReplays,
               q.skipTests, q.skipMtxReads, early, late, allReads);
    }
    if (opt("KINDS")) {
        static const char *nm[] = { "", "GXFIFO word", "GXSTAT write", "run", "swap", "GXSTAT read", "POS read", "VEC read", "RAM_COUNT read", "CLIPMTX read", "VECMTX read" };
        for (int k = 1; k <= GREC_RD_VECMTX; k++)
            printf("  %-15s %9zu calls, %7zu after new FIFO words (%.1f a swap)\n", nm[k], kinds[k], segs[k], (double)segs[k] / (swaps ? swaps : 1));
    }
    return bad ? 1 : 0;
}

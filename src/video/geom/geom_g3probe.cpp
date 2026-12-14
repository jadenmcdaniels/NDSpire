// dec05-geom3 stage 0: the probe (geom_g3probe.h). PC build with GEOMPROBE=1 only; prints its tables at exit to
// stderr (and to $G3P_OUT when set). G3P_WATCH=1: the 4 KB pages runs were delivered from are watched as code pages
// are (write-slow in both CPUs' TLBs, Memory::write's code-page branch), to count the stores a write generation per
// page would see; a store that changes a watched page's bytes ends its watch until the next delivery from it.
#ifdef GEOM3_PROBE
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unordered_map>
#include <vector>
#include "../../noods/core/core.h"
#include "geom_g3probe.h"
#include "geom_kernels.h"
extern "C" {
#include "../../core/cpu/interp.h"
}

bool g3p_store_on = false;

namespace {
struct Last { uint32_t t, swap; std::vector<uint32_t> words; };
struct RecRun { uint32_t gen, cBeg, cEnd, wBeg, wEnd, src, k; bool same; };
struct Box { int32_t lo[3], hi[3]; uint32_t n; bool ok; };
struct Tot {
    uint64_t swaps, dmaRuns, dmaWords, otherWords, cpuWords, cpuWordsSkip;
    uint64_t wSame, wSamePrev, wSameThis, wChanged, wNew;          // words: identical to the last delivery of (src, k)
    uint64_t wHit4, wHit16, wHit4Pure, wHit4PureClean;              // and the 4 KB page / 16 KB region unchanged
    uint64_t wSameButPage4, wSameButReg16;                          // identical words, the page / region changed
    uint64_t rSame, rHit4, rHit16;
    uint64_t wPure, wClean, wMid, wMatrix, wTest, wState, wSwapC;   // composition, entry state
    uint64_t wInRec;                                                // words whose run went into a recording
    uint64_t pagesWatched, st4, st4chg, st16, st4arm7, unwatch;     // G3P_WATCH: stores
    uint64_t rpl, rplCmds, rplRuns, rplRunsTested, rplRunsTame;     // the replay side
    uint64_t vAll, vRun, vSkim, vRunSkim, vBox, vBoxSkim, vBoxNotSkim, vBoxPlane[4], vRunImpure, vRunDiff;
    uint64_t vBox8, vBox32, vBox8Skim, vBox32Skim;
    uint64_t runsBox, cpuSame, cpuSameLen, cpuAllSame, vBoxLead, vBoxGap, vBoxTail, vBoxNone;
    uint64_t vClipSame, vStateSame, vStateSameVis, vClipSameVis, runsStateSame, rplRunsKeyed;
} T;
std::vector<uint32_t> cpuSeq[2];

std::unordered_map<uint64_t, Last> last;
uint32_t now, swapNo;
uint8_t *mirror;                                    // main RAM as last compared, per page
uint32_t lastChange4[1024], lastCheck4[1024];
std::vector<RecRun> recRuns[2];
uint32_t recGen[2];
// the run being delivered
bool inRun, runSame; uint32_t runSlot, runGen, runCBeg, runWBeg, runWords, runSrc;
// replay
Gpu3D *rg; uint32_t rslot; std::vector<uint8_t> skimmedMap;
struct RunInfo { uint64_t key; uint64_t clipH, stateH; bool same; uint32_t cBeg, cEnd; bool tested, rejected; uint32_t nV; Box box; std::vector<Box> b8, b32; bool impure, diff; uint8_t planes; uint8_t rej8[64], rej32[16]; };
std::vector<RunInfo> rinfo; size_t rnext;
uint8_t watched[1024];
uint16_t regionWatched[256];
const uint8_t *ramBase;
Core *pcore;

bool inRam(uint32_t a) { return (a >> 24) == 2; }
uint64_t fnv(const void *p, size_t n, uint64_t h) {
    const uint8_t *b = (const uint8_t *)p;
    for (size_t i = 0; i < n; i++) { h ^= b[i]; h *= 1099511628211ull; }
    return h;
}
struct MemoPrev { uint64_t clipH, stateH; };
std::unordered_map<uint64_t, MemoPrev> memoPrev, memoCur;

void boxAdd(Box &b, int32_t x, int32_t y, int32_t z) {
    int32_t v[3] = { x, y, z };
    for (int j = 0; j < 3; j++) {
        if (!b.n || v[j] < b.lo[j]) b.lo[j] = v[j];
        if (!b.n || v[j] > b.hi[j]) b.hi[j] = v[j];
        if (v[j] < -32768 || v[j] > 32767) b.ok = false;
    }
    b.n++;
}

// the planes (bit P: 0 x < -w, 1 x > w, 2 y < -w, 3 y > w) every point of the box is beyond by the skim's test
uint32_t boxPlanes(const Box &b, const int32_t *m) {
    if (!b.n || !b.ok) return 0;
    uint32_t big = 0;
    for (int j = 0; j < 16; j++) big |= (uint32_t)(m[j] ^ (m[j] >> 31));
    if (big >= 0x1000000u) return 0;
    uint32_t r = 0;
    for (int p = 0; p < 4; p++) {
        int a = p >> 1;
        int32_t sg = (p & 1) ? -1 : 1;
        int64_t A = m[3] + sg * m[a], B = m[7] + sg * m[4 + a], C = m[11] + sg * m[8 + a];
        int64_t t = (int64_t)(m[15] + sg * m[12 + a] + (p == 0 ? 0 : p & 1 ? 13 : 12)) * 4096;
        t += A > 0 ? A * b.hi[0] : A * b.lo[0];
        t += B > 0 ? B * b.hi[1] : B * b.lo[1];
        t += C > 0 ? C * b.hi[2] : C * b.lo[2];
        if (t < 0) r |= 1u << p;
    }
    return r;
}

void report() {
    FILE *outs[2] = { stderr, nullptr };
    const char *op = getenv("G3P_OUT");
    if (op) outs[1] = fopen(op, "w");
    double s = T.swaps ? (double)T.swaps : 1;
    for (FILE *f : outs) {
        if (!f) continue;
        fprintf(f, "g3probe: swaps %llu (per swap below)\n", (unsigned long long)T.swaps);
        fprintf(f, "delivery: DMA runs %.1f, DMA words %.1f (main RAM), other-source DMA words %.1f, CPU words %.1f (%.1f while recording)\n",
                T.dmaRuns / s, T.dmaWords / s, T.otherWords / s, T.cpuWords / s, T.cpuWordsSkip / s);
        fprintf(f, "CPU words equal to the swap before's at the same place %.1f; swaps with as many CPU words as the one before %llu, with all of them equal %llu\n",
                T.cpuSame / s, (unsigned long long)T.cpuSameLen, (unsigned long long)T.cpuAllSame);
        fprintf(f, "DMA words: identical to the last delivery of (src, n) %.1f (%.1f%%; last in the swap before %.1f, earlier in this swap %.1f), changed %.1f, new %.1f\n",
                T.wSame / s, 100.0 * T.wSame / (T.dmaWords ? T.dmaWords : 1), T.wSamePrev / s, T.wSameThis / s, T.wChanged / s, T.wNew / s);
        fprintf(f, "  identical and the 4 KB page unchanged since %.1f (%.1f%%), the 16 KB region unchanged %.1f (%.1f%%); identical but page changed %.1f, region changed %.1f\n",
                T.wHit4 / s, 100.0 * T.wHit4 / (T.dmaWords ? T.dmaWords : 1), T.wHit16 / s, 100.0 * T.wHit16 / (T.dmaWords ? T.dmaWords : 1),
                T.wSameButPage4 / s, T.wSameButReg16 / s);
        fprintf(f, "  of the 4 KB hits: runs of kind-0 commands only %.1f, and delivered with the FIFO clean (lazyRun) %.1f\n", T.wHit4Pure / s, T.wHit4PureClean / s);
        fprintf(f, "  runs: identical %.1f, 4 KB hits %.1f, 16 KB hits %.1f\n", T.rSame / s, T.rHit4 / s, T.rHit16 / s);
        fprintf(f, "composition (DMA words): kind-0 only %.1f, runs with matrix %.1f / test %.1f / state %.1f / swap %.1f commands; entry clean %.1f, mid-command %.1f; into a recording %.1f\n",
                T.wPure / s, T.wMatrix / s, T.wTest / s, T.wState / s, T.wSwapC / s, T.wClean / s, T.wMid / s, T.wInRec / s);
        if (T.pagesWatched)
            fprintf(f, "watch: pages watched %llu in all; stores into watched 4 KB pages %.1f (ARM7 %.1f), of them changing bytes %.1f (watches ended %.1f); other stores into their 16 KB TLB entries %.1f\n",
                    (unsigned long long)T.pagesWatched, T.st4 / s, T.st4arm7 / s, T.st4chg / s, T.unwatch / s, T.st16 / s);
        fprintf(f, "replay: %.2f a swap, commands %.1f; DMA runs in them %.1f, tested %.1f, with a tame matrix %.1f\n",
                T.rpl / s, T.rplCmds / s, T.rplRuns / s, T.rplRunsTested / s, T.rplRunsTame / s);
        fprintf(f, "vertices: all %.1f, in DMA runs %.1f (runs with a matrix command %.1f, with VTX_DIFF %.1f); skimmed %.1f (in DMA runs %.1f)\n",
                T.vAll / s, T.vRun / s, T.vRunImpure / s, T.vRunDiff / s, T.vSkim / s, T.vRunSkim / s);
        fprintf(f, "box per run: vertices in runs whose box is beyond a plane %.1f (%.1f%% of all; runs %.1f): skimmed by the skim %.1f, not %.1f; by first plane x<-w %.1f x>w %.1f y<-w %.1f y>w %.1f\n",
                T.vBox / s, 100.0 * T.vBox / (T.vAll ? T.vAll : 1), T.runsBox / s, T.vBoxSkim / s, T.vBoxNotSkim / s,
                T.vBoxPlane[0] / s, T.vBoxPlane[1] / s, T.vBoxPlane[2] / s, T.vBoxPlane[3] / s);
        fprintf(f, "box runs' vertices the skim did not take: before its first %.1f, between %.1f, after its last %.1f, in runs it took none of %.1f\n",
                T.vBoxLead / s, T.vBoxGap / s, T.vBoxTail / s, T.vBoxNone / s);
        fprintf(f, "memo: runs keyed against the replay before (src, n, occurrence) %.1f; vertices in runs with the same words and clip matrix %.1f (not box-rejected %.1f), the same words and whole input state %.1f (not box-rejected %.1f; runs %.1f)\n",
                T.rplRunsKeyed / s, T.vClipSame / s, T.vClipSameVis / s, T.vStateSame / s, T.vStateSameVis / s, T.runsStateSame / s);
        fprintf(f, "box per piece of a run: 8 vertices %.1f (skimmed %.1f), 32 vertices %.1f (skimmed %.1f)\n",
                T.vBox8 / s, T.vBox8Skim / s, T.vBox32 / s, T.vBox32Skim / s);
        if (f != stderr) fclose(f);
    }
}

// main RAM's 16 KB region of page p compared with the mirror (each of its pages): changes stamped now
void checkRegion(uint32_t p) {
    uint32_t r0 = p & ~3u;
    for (uint32_t q = r0; q < r0 + 4; q++) {
        if (memcmp(mirror + (q << 12), ramBase + (q << 12), 4096)) {
            lastChange4[q] = now;
            memcpy(mirror + (q << 12), ramBase + (q << 12), 4096);
        }
        lastCheck4[q] = now;
    }
}

void watch(uint32_t p, bool on) {
    Memory &m = pcore->memory;
    if (!m.blkCodePages || !pcore->blk) return;
    uint32_t hp = (uint32_t)((ramBase + (p << 12)) - (const uint8_t *)&m) >> 12;
    uint8_t before = m.blkCodePages[hp];
    if (on) m.blkCodePages[hp] |= 0x80; else m.blkCodePages[hp] &= 0x7F;
    if ((before == 0) != (m.blkCodePages[hp] == 0)) interp_g_code_page((interp_ctx_t *)pcore->blk, hp);
    watched[p] = on;
    if (on) { regionWatched[p >> 2]++; T.pagesWatched++; } else regionWatched[p >> 2]--;
}

}

void g3p_store(Memory *m, bool arm7, uint32_t address, int size, uint32_t value, const uint8_t *data) {
    (void)m; (void)address;
    uint32_t off = (uint32_t)(data - ramBase);
    if (!ramBase || off >= 0x400000u) return;
    uint32_t p = off >> 12;
    if (watched[p]) {
        T.st4++;
        if (arm7) T.st4arm7++;
        uint32_t old = 0;
        for (int i = 0; i < size; i++) old |= (uint32_t)data[i] << (8 * i);
        uint32_t mask = size == 4 ? 0xFFFFFFFFu : (1u << (8 * size)) - 1;
        if ((old ^ value) & mask) { T.st4chg++; T.unwatch++; watch(p, false); }
    }
    else if (regionWatched[p >> 2]) T.st16++;
}

void G3Probe::dmaBegin(Core *core, uint32_t src, const uint32_t *p, uint32_t k) {
    static bool init = false;
    if (!init) {
        init = true;
        atexit(report);
        pcore = core;
        ramBase = core->memory.ram;
        mirror = (uint8_t *)malloc(0x400000);
        memcpy(mirror, ramBase, 0x400000);
        const char *wv = getenv("G3P_WATCH");
        g3p_store_on = wv && *wv && strcmp(wv, "0") != 0;
    }
    Gpu3D &g = core->gpu3D;
    now++;
    inRun = false;
    if (!inRam(src)) { T.otherWords += k; return; }
    T.dmaRuns++;
    T.dmaWords += k;
    uint32_t page = (src & 0x3FFFFF) >> 12;
    checkRegion(page);
    // the run's commands from the entry state
    uint32_t packed = g.gxFifo, cnt = g.gxFifoCount, rem = packed ? Gpu3D::paramCounts[packed & 0xFF] - cnt : 0;
    bool clean = g.fifo.count == 0 && (g.gxStat & 0x0FFF0000u) == 0x06000000u && g.state == GX_IDLE && !g.gxPending &&
                 g.gxFifoCount == 0 && g.groupRem == 0 && g.geomLazy && g.gxFast == 2 && !core->dma[0].gxArmed() &&
                 (g.geomFlags & Gpu3D::GF_SKIP);
    bool mid = cnt != 0;
    uint32_t kinds = 0; // 1 matrix, 2 test, 4 state, 8 swap
    for (uint32_t i = 0; i < k; i++) {
        uint32_t w = p[i];
        if (rem) { if (--rem == 0) packed >>= 8; }
        else packed = w;
        while (!rem && packed) {
            uint32_t c = packed & 0xFF, n = Gpu3D::paramCounts[c];
            if (c >= 0x10 && c <= 0x1C) kinds |= 1;
            else if (c >= 0x70 && c <= 0x72) kinds |= 2;
            else if (c == 0x29 || c == 0x2A || c == 0x2B || (c >= 0x30 && c <= 0x34) || c == 0x60) kinds |= 4;
            else if (c == 0x50) kinds |= 8;
            if (n) { rem = n; break; }
            packed >>= 8;
        }
    }
    if (!kinds) T.wPure += k;
    if (kinds & 1) T.wMatrix += k;
    if (kinds & 2) T.wTest += k;
    if (kinds & 4) T.wState += k;
    if (kinds & 8) T.wSwapC += k;
    if (clean) T.wClean += k;
    if (mid) T.wMid += k;
    // the last delivery of the same range
    uint64_t key = (uint64_t)src << 32 | k;
    runSame = false;
    auto it = last.find(key);
    if (it == last.end()) T.wNew += k;
    else {
        Last &l = it->second;
        if (memcmp(l.words.data(), p, 4 * k) == 0) {
            runSame = true;
            T.wSame += k;
            T.rSame++;
            if (l.swap == swapNo) T.wSameThis += k; else if (l.swap + 1 == swapNo) T.wSamePrev += k;
            bool h4 = lastChange4[page] <= l.t, h16 = true;
            for (uint32_t q = page & ~3u; q < (page & ~3u) + 4; q++) if (lastChange4[q] > l.t) h16 = false;
            if (h4) { T.wHit4 += k; T.rHit4++; if (!kinds) { T.wHit4Pure += k; if (clean) T.wHit4PureClean += k; } }
            else T.wSameButPage4 += k;
            if (h16) { T.wHit16 += k; T.rHit16++; } else T.wSameButReg16 += k;
        }
        else T.wChanged += k;
    }
    Last &l = last[key];
    l.t = now;
    l.swap = swapNo;
    l.words.assign(p, p + k);
    if (g3p_store_on && !watched[page]) watch(page, true);
    // where it goes in the recording
    if (g.geomFlags & Gpu3D::GF_SKIP) {
        inRun = true;
        runSlot = g.recIn;
        runGen = recGen[runSlot];
        runCBeg = g.recNC[runSlot];
        runWBeg = g.recNW[runSlot];
        runWords = k;
        runSrc = src;
    }
}

void G3Probe::dmaEnd(Core *core) {
    if (!inRun) return;
    inRun = false;
    Gpu3D &g = core->gpu3D;
    if (!(g.geomFlags & Gpu3D::GF_SKIP) || g.recIn != runSlot || recGen[runSlot] != runGen) return;
    uint32_t ce = g.recNC[runSlot], we = g.recNW[runSlot];
    if (ce <= runCBeg) return;
    T.wInRec += runWords;
    recRuns[runSlot].push_back({ runGen, runCBeg, ce, runWBeg, we, runSrc, runWords, runSame });
}

void G3Probe::cpuWord(Gpu3D *g, uint32_t v) {
    T.cpuWords++;
    cpuSeq[swapNo & 1].push_back(v);
    if (g->geomFlags & Gpu3D::GF_SKIP) T.cpuWordsSkip++;
}

void G3Probe::swap(Gpu3D *g) {
    (void)g;
    T.swaps++;
    {   // the CPU's words of this swap against the swap before's, position by position
        std::vector<uint32_t> &a = cpuSeq[swapNo & 1], &b = cpuSeq[(swapNo & 1) ^ 1];
        size_t eq = 0;
        for (size_t i = 0; i < a.size() && i < b.size(); i++) eq += a[i] == b[i];
        T.cpuSame += eq;
        if (a.size() == b.size()) { T.cpuSameLen++; if (eq == a.size()) T.cpuAllSame++; }
        b.clear();
    }
    swapNo++;
}

void G3Probe::recStart(Gpu3D *g, uint32_t slot) {
    (void)g;
    recGen[slot]++;
    recRuns[slot].clear();
}

void G3Probe::replayBegin(Gpu3D *g, uint32_t slot, int how) {
    rg = g;
    rslot = slot;
    T.rpl++;
    const uint8_t *c = g->recCmd[slot];
    const uint32_t *w = g->recWord[slot];
    uint32_t n = g->recNC[slot];
    T.rplCmds += n;
    skimmedMap.assign(n + 1, 0);
    rinfo.clear();
    rnext = 0;
    std::vector<RecRun> &rr = recRuns[slot];
    // the coordinates through the recording from the snapshot's
    int32_t x = g->snap[slot].savedVertex.x, y = g->snap[slot].savedVertex.y, z = g->snap[slot].savedVertex.z;
    size_t ri = 0;
    RunInfo *cur = nullptr;
    uint32_t wi = 0;
    for (uint32_t i = 0; i < n; i++) {
        while (ri < rr.size() && (rr[ri].gen != recGen[slot] || rr[ri].cEnd <= i)) ri++;
        if (ri < rr.size() && rr[ri].cBeg == i) {
            rinfo.push_back(RunInfo());
            cur = &rinfo.back();
            cur->cBeg = rr[ri].cBeg; cur->cEnd = rr[ri].cEnd;
            cur->key = (uint64_t)rr[ri].src << 32 | rr[ri].k << 8; cur->same = rr[ri].same;
            cur->clipH = cur->stateH = 0;
            cur->tested = cur->rejected = cur->impure = cur->diff = false;
            cur->nV = 0; cur->box = Box(); cur->box.n = 0; cur->box.ok = true; cur->planes = 0;
        }
        if (cur && i >= cur->cEnd) cur = nullptr;
        uint32_t cmd = c[i], pc = Gpu3D::paramCounts[cmd];
        const uint32_t *pw = w + wi;
        bool vtx = true;
        switch (cmd) {
            case 0x23: x = (int16_t)pw[0]; y = (int16_t)(pw[0] >> 16); z = (int16_t)pw[1]; break;
            case 0x24: x = (int16_t)((pw[0] & 0x3FF) << 6); y = (int16_t)((pw[0] & 0xFFC00) >> 4); z = (int16_t)((pw[0] & 0x3FF00000) >> 14); break;
            case 0x25: x = (int16_t)pw[0]; y = (int16_t)(pw[0] >> 16); break;
            case 0x26: x = (int16_t)pw[0]; z = (int16_t)(pw[0] >> 16); break;
            case 0x27: y = (int16_t)pw[0]; z = (int16_t)(pw[0] >> 16); break;
            case 0x28:
                x += ((int16_t)((pw[0] & 0x3FF) << 6) / 8) >> 3;
                y += ((int16_t)((pw[0] & 0xFFC00) >> 4) / 8) >> 3;
                z += ((int16_t)((pw[0] & 0x3FF00000) >> 14) / 8) >> 3;
                if (cur) cur->diff = true;
                break;
            case 0x71: x = (int16_t)pw[0]; y = (int16_t)(pw[0] >> 16); z = (int16_t)pw[1]; vtx = false; break;
            default: vtx = false; break;
        }
        if (cur) {
            if (cmd >= 0x10 && cmd <= 0x1C) cur->impure = true;
            if (vtx) {
                if (cur->nV % 8 == 0) { cur->b8.push_back(Box()); cur->b8.back().n = 0; cur->b8.back().ok = true; }
                if (cur->nV % 32 == 0) { cur->b32.push_back(Box()); cur->b32.back().n = 0; cur->b32.back().ok = true; }
                boxAdd(cur->box, x, y, z);
                boxAdd(cur->b8.back(), x, y, z);
                boxAdd(cur->b32.back(), x, y, z);
                cur->nV++;
            }
        }
        wi += pc > 1 ? pc : 1;
    }
    (void)how;
}

void G3Probe::testUpTo(Gpu3D *g, uint32_t i) {
    while (rnext < rinfo.size() && rinfo[rnext].cBeg <= i) {
        RunInfo &r = rinfo[rnext++];
        r.tested = true;
        T.rplRunsTested++;
        int32_t m[16];
        if (g->clipDirty) geomMatMul(m, g->coordinate.data, g->projection.data);
        else memcpy(m, g->clip.data, sizeof m);
        uint32_t big = 0;
        for (int j = 0; j < 16; j++) big |= (uint32_t)(m[j] ^ (m[j] >> 31));
        if (big < 0x1000000u) T.rplRunsTame++;
        r.clipH = fnv(m, sizeof m, 1469598103934665603ull);
        uint64_t h = r.clipH;
#define G3H(f) h = fnv(&g->f, sizeof g->f, h);
        G3H(direction) G3H(texture) G3H(lightVector) G3H(halfVector) G3H(lightColor) G3H(diffuseColor) G3H(ambientColor)
        G3H(specularColor) G3H(emissionColor) G3H(shininessEnabled) G3H(shininess) G3H(polygonAttr) G3H(enabledLights)
        G3H(renderBack) G3H(renderFront) G3H(textureCoordMode) G3H(polygonType) G3H(vertexCount) G3H(clockwise) G3H(triRem)
        G3H(savedVertex) G3H(savedPolygon) G3H(s) G3H(t) G3H(vertexCountIn) G3H(polygonCountIn) G3H(processCount)
        G3H(viewport) G3H(viewportNext)
#undef G3H
        r.stateH = h;
        if (r.impure || r.diff) continue;
        r.planes = (uint8_t)boxPlanes(r.box, m);
        for (size_t j = 0; j < r.b8.size() && j < 64; j++) r.rej8[j] = boxPlanes(r.b8[j], m) != 0;
        for (size_t j = 0; j < r.b32.size() && j < 16; j++) r.rej32[j] = boxPlanes(r.b32[j], m) != 0;
    }
}

void G3Probe::replayCmd(Gpu3D *g, uint32_t i, const uint32_t *w) {
    (void)w;
    testUpTo(g, i);
}

void G3Probe::skimmed(Gpu3D *g, uint32_t i0, uint32_t i1) {
    (void)g;
    for (uint32_t i = i0; i < i1 && i < skimmedMap.size(); i++) skimmedMap[i] = 1;
}

void G3Probe::replayEnd(Gpu3D *g) {
    testUpTo(g, 0xFFFFFFFFu);
    const uint8_t *c = g->recCmd[rslot];
    uint32_t n = g->recNC[rslot];
    for (uint32_t i = 0; i < n; i++) {
        uint32_t cmd = c[i];
        if (cmd >= 0x23 && cmd <= 0x28) { T.vAll++; if (skimmedMap[i]) T.vSkim++; }
    }
    T.rplRuns += rinfo.size();
    memoCur.clear();
    {
        std::unordered_map<uint64_t, uint32_t> occ;
        for (RunInfo &r : rinfo) r.key |= occ[r.key]++ & 0xFF;
    }
    for (RunInfo &r : rinfo) {
        uint32_t nv = 0, ns = 0, k8 = 0, k32 = 0, lead = 0, gap = 0, pend = 0;
        for (uint32_t i = r.cBeg; i < r.cEnd && i < n; i++) {
            uint32_t cmd = c[i];
            if (cmd < 0x23 || cmd > 0x28) continue;
            bool sk = skimmedMap[i];
            nv++;
            if (sk) { if (ns == 0) lead = pend; else gap += pend; pend = 0; ns++; }
            else pend++;
            uint32_t j8 = k8 / 8, j32 = k32 / 32;
            if (!r.impure && !r.diff && j8 < 64 && r.rej8[j8]) { T.vBox8++; if (sk) T.vBox8Skim++; }
            if (!r.impure && !r.diff && j32 < 16 && r.rej32[j32]) { T.vBox32++; if (sk) T.vBox32Skim++; }
            k8++; k32++;
        }
        T.vRun += nv;
        T.vRunSkim += ns;
        if (r.impure) T.vRunImpure += nv;
        if (r.diff) T.vRunDiff += nv;
        memoCur[r.key] = { r.clipH, r.stateH };
        auto mp = memoPrev.find(r.key);
        if (mp != memoPrev.end() && r.same) {
            T.rplRunsKeyed++;
            if (mp->second.clipH == r.clipH) { T.vClipSame += nv; if (!r.planes) T.vClipSameVis += nv; }
            if (mp->second.stateH == r.stateH) { T.vStateSame += nv; T.runsStateSame++; if (!r.planes) T.vStateSameVis += nv; }
        }
        if (r.planes) {
            T.runsBox++;
            T.vBox += nv;
            T.vBoxSkim += ns;
            T.vBoxNotSkim += nv - ns;
            if (ns) { T.vBoxLead += lead; T.vBoxGap += gap; T.vBoxTail += pend; } else T.vBoxNone += nv;
            T.vBoxPlane[__builtin_ctz(r.planes)] += nv;
        }
    }
    memoPrev.swap(memoCur);
}
#endif

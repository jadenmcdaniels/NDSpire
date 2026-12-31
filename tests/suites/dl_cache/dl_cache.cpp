/* dl_cache (dec12-harvest; DEVNOTES "dec12-harvest"): the display-list cache and its frustum culling (Gpu3D::tryDlRef,
 * dlCloseOpen, replayDlRef; taken from perf/dec06-plat60) against the same engine without them. Two GEOM_STANDALONE
 * engines in the calculator's timing (geomLazy 2, gxFast 2, a plan after every swap) get the same random frames: the
 * setup (matrices, lights, materials, the tests; each state command in one frame of two) through writeGxFifoRun on
 * both, then display lists as Dma::gxFifoFast hands them over: engine B through tryDlRef (else writeGxFifoRun),
 * engine A through writeGxFifoRun. A list keeps its address while its words stay the same (a changed list is a new
 * address here: the standalone engine has no page watch, tests/suites/dl_watch has), so later frames take it from the
 * cache under other matrices: culled whole, culled by chunk, kept, across every plane.
 * Pass 1: the cache without the culling (nds_dlcull 0): the whole state files equal after every swap. Pass 2: the
 * culling (1): the built lists polygon by polygon, the register reads (RAM_COUNT whole), RAM_COUNT and the strip's
 * counts mid-frame, and the state files after every swap but the fields no command reads (GeomPeek::deadFrom: the
 * vertex RAM no polygon uses, savedPolygon's size / vertices / clockwise). Pass 3: as 2 with frames the plan skips
 * at random (the compaction; no reads mid-frame, no state files). Passes 0 and 4 (gx32):
 * no cache, every word through the CPU's port, A by writeGxFifo, B by writeGxFifo32 (the JIT's store thunk), state
 * files after every swap (0) and lists with skipped frames (4); after every stream the recordings, the state and
 * matrix logs and the packed word (GeomPeek::recSame: what only a skipped swap's compaction reads; the setup sends
 * MTX_MODE of every value before a matrix command so that the port's one-parameter path logs it).
 * Scenes: 1 a perspective camera that moves, 2 extreme clip matrices (entries up to 2^26), 3 a strip whose VTX_DIFF
 * steps walk past the int16 range under a large matrix (plat60's box bound of +-0x10000 culled boxes whose vertices
 * the 32-bit transform wraps into view: DL_BOX_LIM), 4 lists the cache rejects (a matrix command inside), short ones
 * (under 8 words: no DMA path) and lists behind the camera ending in a strip too short for a polygon (shortStrip),
 * 5 culled lists ending mid-strip (strips, separate polygons with one or two vertices over) whose strip the next
 * vertices continue into view, after a RAM_COUNT read (the stretch built mid-frame), a CLIPMTX read (a replay
 * segment's end) or nothing (dlNextBreaksStrip), 6 the vertex and polygon limits (6144, 2048): 64 lists a frame,
 * kept quads and strips filling the lists past both with culled lists among them (replayDlRef culls only below
 * them), RAM_COUNT read mid-frame on the way. After every list, stream, mid-frame read and swap: engine B's run is
 * open only while a stretch is recorded (GeomPeek::runOpen; the GXFIFO paths test for one only in skip mode). */
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <initializer_list>
#include "../../../src/noods/core/gpu/gpu_3d.h"
#include "../../../src/noods/core/settings.h"
extern "C" {
#include "check.h"
}

int Settings::highRes3D = 0;
extern "C" int nds_dlcache, nds_dlcull, nds_gxq, nds_geomlogs;
extern "C" uint32_t nds_dl_culled, nds_dl_cchunks;

enum QuadCase {
    Ordinary, Skewed, CornerNormal, InheritedTex, TexMatrix, Rotated, VertexLimit, PolygonLimit, BankFull, ModeSwitch
};

// (gpu_3d.h: a friend in the standalone builds) what a culled list leaves that no register shows
struct GeomPeek {
    static void clipBounds(Gpu3D *cached, Gpu3D *raw, const uint32_t *words, uint32_t nw, int gap);
    static void quads(Gpu3D *a, Gpu3D *b, const uint32_t *words, uint32_t nw, QuadCase scenario);
    // the counts NooDS keeps for the vertex RAM and the strip (RAM_COUNT is two of them)
    static void counts(const Gpu3D *e, uint32_t *o) {
        o[0] = e->vertexCountIn; o[1] = e->polygonCountIn; o[2] = (uint32_t)e->vertexCount; o[3] = e->clockwise;
        o[4] = e->triRem; o[5] = e->polygonType; o[6] = e->processCount;
    }
    static void lighting(Gpu3D *a, Gpu3D *b) {
        a->enabledLights = b->enabledLights = 15;
        for (unsigned i = 0; i < 32; ++i) {
            for (auto e : {a, b}) {
                e->difAmbCmd(0x7FFF8000u + i);
                e->speEmiCmd(i * 0x123401u);
                e->lightColorCmd((i << 30) | (0x7FFF - i));
                e->lightVectorCmd((i << 30) | 0x1FF00000);
            }
            CHECK(a->lightDiffMask & Gpu3D::LIGHT_DIRTY);
            b->updateLightTerms();
            a->normalCmd(0x20100000);
            b->normalCmd(0x20100000);
            CHECK(a->savedVertex.color == b->savedVertex.color);
            CHECK(a->lightDiffMask == b->lightDiffMask && a->lightSpecMask == b->lightSpecMask);
        }
    }

    static void polygonLimit(Gpu3D *cached, Gpu3D *raw, const uint32_t *words, uint32_t n,
                             unsigned polygons, uint32_t expected, unsigned culls) {
        CHECK(cached->dlAlloc());
        if (!cached->dlEntries) return;
        Gpu3D::DlEntry *e = cached->dlEntries;
        CHECK(cached->dlBuild(e, 0, 0, words, n) == 1);
        CHECK_EQ_U32(e->nChunks, 2);
        for (auto gpu : {cached, raw}) {
            gpu->polygonCountIn = polygons;
            gpu->vertexCountIn = gpu->processCount = 2049;
            gpu->polygonAttr = 0x1F00C0;
        }
        const uint32_t before = nds_dl_cchunks;
        cached->replayDlRef(0, Gpu3D::REPLAY_IN, nullptr, nullptr, nullptr);
        raw->replayDlRange(cached->dlCmds + e->cmdOff, 0, e->nCmds, cached->dlWords + e->wordOff, e->nCmds);
        CHECK_EQ_U32(raw->readRamCount(), expected);
        CHECK_EQ_U32(cached->readRamCount(), expected);
        CHECK_EQ_U32(nds_dl_cchunks - before, culls);
    }

    // Test a summary against the existing culled walk. The first partial vertex
    // of a later chunk can use the preceding chunk's Z. A missing colour or
    // texture write in it must preserve whatever the caller supplied.
    static void exits(Gpu3D *a, Gpu3D *b, const uint32_t *words, uint32_t nw,
                      int mode, bool stateOnly, bool eligible, bool chunks) {
        CHECK(a->dlAlloc());
        if (!a->dlEntries) return;
        Gpu3D::DlEntry *e = a->dlEntries;
        CHECK(a->dlBuild(e, 0, 0, words, nw) == 1);
        a->textureCoordMode = b->textureCoordMode = mode;
        if (stateOnly) { a->geomFlags |= Gpu3D::GF_SKIP; b->geomFlags |= Gpu3D::GF_SKIP; }
        const uint8_t *dc = a->dlCmds + e->cmdOff;
        const uint32_t *dw = a->dlWords + e->wordOff;
        if (chunks) CHECK(e->nChunks == 2);
        for (int i = 0; i < (chunks ? e->nChunks : 1); ++i) {
            const Gpu3D::DlChunk *c = chunks ? &a->dlChunks[e->chunkOff + i] : nullptr;
            if (i) {
                a->savedVertex.color = b->savedVertex.color = 0x1A20;
                a->texCoordCmd(0xFFE01234u);
                b->texCoordCmd(0xFFE01234u);
            }
            bool used = c ? a->dlApplySummary(c->exit, c->nVtx) : a->dlApplySummary(e->exit, e->nVtx);
            CHECK(used == (eligible && mode < 2));
            if (!used) return;
            if (c) b->dlSkipCmds(dc + c->cmdOff, dc + c->cmdEnd, dw + c->wordOff);
            else b->dlSkipCmds(dc, dc + e->nCmds, dw);
            CHECK(!memcmp(&a->savedVertex, &b->savedVertex, sizeof(Vertex)));
            CHECK(a->s == b->s && a->t == b->t && a->enabledLights == b->enabledLights);
            uint32_t ca[7], cb[7];
            counts(a, ca); counts(b, cb);
            CHECK(!memcmp(ca, cb, sizeof ca));
        }
    }
    // passes 0 and 4 (gx32): what the port leaves for a skipped swap (the compaction's input, in no state file and in no
    // list until a skipped swap uses it): the recording from (c0, w0) on, the state and matrix logs, the gathered
    // parameters and the packed word. 1 = the same; *rec: a stretch was being recorded
    static void dumpDiff(const Gpu3D *a, const Gpu3D *b) {
        printf("  flags %x/%x recIn %u/%u gxFifo %08x/%08x cnt %u/%u pend %u/%u part %u/%u mode %u/%u fifo %u/%u state %u/%u stat %08x/%08x\n",
               a->geomFlags, b->geomFlags, a->recIn, b->recIn, a->gxFifo, b->gxFifo, a->gxFifoCount, b->gxFifoCount, a->gxPending, b->gxPending,
               a->lazyPart, b->lazyPart, a->matrixMode, b->matrixMode, a->fifo.count, b->fifo.count, a->state, b->state, a->gxStat, b->gxStat);
    }
    static bool recSame(const Gpu3D *a, const Gpu3D *b, uint32_t c0, uint32_t w0, bool *rec) {
        *rec = (a->geomFlags & Gpu3D::GF_SKIP) != 0;
        if (a->geomFlags != b->geomFlags || a->recIn != b->recIn || a->gxFifo != b->gxFifo || a->gxFifoCount != b->gxFifoCount ||
            a->gxPending != b->gxPending || a->lazyPart != b->lazyPart || a->matrixMode != b->matrixMode)
            return false;
        if (memcmp(a->lazyBuf, b->lazyBuf, a->lazyPart * 4)) return false;
        if (!*rec || !a->recCmd[0]) return true;
        const uint32_t s = a->recIn, nc = a->recNC[s], nw = a->recNW[s];
        if (nc != b->recNC[s] || nw != b->recNW[s] || a->execC != b->execC || a->execW != b->execW) return false;
        if (a->stateN != b->stateN || a->stateFull != b->stateFull || a->mtxOpN != b->mtxOpN) return false;
        if (c0 < nc && memcmp(a->recCmd[s] + c0, b->recCmd[s] + c0, nc - c0)) return false;
        if (w0 < nw && memcmp(a->recWord[s] + w0, b->recWord[s] + w0, (nw - w0) * 4)) return false;
        return !memcmp(a->stateLog, b->stateLog, a->stateN * 4) && !memcmp(a->mtxOps, b->mtxOps, a->mtxOpN * 4);
    }
    // Compare the old decoder with the fused ARM recorder, including partial
    // packed groups. Use lazyRun directly to see where the log reserve stops it.
    static void logs(Gpu3D *a, Gpu3D *b, const uint32_t *p, uint32_t n, uint32_t states, uint32_t matrices) {
        for (auto e : {a, b}) {
            e->setSkip(true);
            e->gxStat = 0x06000000u;
            CHECK(e->skipping());
            e->stateN = states;
            e->mtxOpN = matrices;
            memset(e->stateLog, 0, states * 4);
            memset(e->mtxOps, 0, matrices * 4);
        }
        nds_geomlogs = 0;
        auto left = a->lazyRun(p, p + n);
        nds_geomlogs = 1;
        CHECK(left == b->lazyRun(p, p + n));
        bool recorded;
        CHECK(recSame(a, b, 0, 0, &recorded) && recorded);
        CHECK(a->gxStat == b->gxStat && a->matrixQueue == b->matrixQueue && a->testQueue == b->testQueue);
    }
    // a run open (1), and open outside skip mode (2): the GXFIFO paths test it only in skip mode (gpu_3d.h, dlOpenWords)
    static int runOpen(const Gpu3D *e) { return !e->dlOpenWords ? 0 : (e->geomFlags & Gpu3D::GF_SKIP) ? 1 : 2; }
    // the strip state the recording's commands so far use (review F2: walked by a swap after a skipped one)
    static int stripUse(const Gpu3D *e) { return e->stripUse(e->recIn, e->recNC[e->recIn]); }
    static bool hasCache(const Gpu3D *e) { return e->dlEntries != nullptr; }
    static uint32_t recC(const Gpu3D *e) { return e->recCmd[0] ? e->recNC[e->recIn] : 0; }
    static uint32_t recW(const Gpu3D *e) { return e->recCmd[0] ? e->recNW[e->recIn] : 0; }
    static uint32_t statesLogged(const Gpu3D *e) { return e->stateN; }
    // the entries the engine holds unexecuted (the ring, or the recording past its executed part in skip mode)
    static uint32_t queued(const Gpu3D *e) { return e->fifo.count + (e->skipping() && e->recCmd[0] ? e->recNW[e->recIn] - e->execW : 0); }
    static uint32_t polygonsIn(const Gpu3D *e) { return e->polygonCountIn; }
    static uint32_t verticesIn(const Gpu3D *e) { return e->vertexCountIn; }
    // the fields no command reads, from src: the vertex RAM no polygon uses (a culled strip's last vertices are
    // counted, not formed; slots past the count hold what was there) and savedPolygon's size, first vertex and
    // winding (addPolygon sets them before it reads them)
    static void deadFrom(Gpu3D *dst, const Gpu3D *src) {
        static uint8_t used[6144];
        const Vertex *sv[2] = { src->verticesIn, src->verticesOut };
        Vertex *dv[2] = { dst->verticesIn, dst->verticesOut };
        const _Polygon *dp[2] = { dst->polygonsIn, dst->polygonsOut };
        uint32_t np[2] = { dst->polygonCountIn, dst->polygonCountOut };
        for (int k = 0; k < 2; k++) {
            memset(used, 0, sizeof used);
            for (uint32_t i = 0; i < np[k]; i++)
                for (int j = 0; j < dp[k][i].size && dp[k][i].vertices + j < 6144; j++) used[dp[k][i].vertices + j] = 1;
            for (int i = 0; i < 6144; i++) if (!used[i]) dv[k][i] = sv[k][i];
        }
        dst->savedPolygon.size = src->savedPolygon.size;
        dst->savedPolygon.vertices = src->savedPolygon.vertices;
        dst->savedPolygon.clockwise = src->savedPolygon.clockwise;
    }
};

static uint32_t rng = 7;
static uint32_t rnd() { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }

static const uint8_t counts[0x80] = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 1, 1, 1, 0, 16, 12, 16, 12, 9, 3, 3, 0, 0, 0,
    1, 1, 1, 2, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 1, 1, 1, 1, 32, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 3, 2, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
};

// A packed GXFIFO stream: up to four commands a word, their parameters after it
struct Stream {
    uint32_t w[8192];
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
        for (int j = 0; j < counts[k]; j++) p[nc][j] = q ? q[j] : 0;
        if (++nc == 4) flush();
    }
    void cmd1(uint8_t k, uint32_t a) { cmd(k, &a); }
    void done() { flush(); }
    void clear() { n = 0; nc = 0; }
};

static Gpu3D *A, *B;
static Gpu3D *mk() {
    Gpu3D *e = new (calloc(1, sizeof(Gpu3D))) Gpu3D(nullptr); // zeroed, as the emulator's Core is
    e->geomLazy = 2;
    e->gxFast = 2;
    return e;
}
static void drop(Gpu3D *e) { e->~Gpu3D(); free(e); }

// Both quads lie above the top plane. With the large matrix, x + w
// wraps on the first plane and the ordinary clipper keeps both polygons.
void GeomPeek::clipBounds(Gpu3D *cached, Gpu3D *raw, const uint32_t *words, uint32_t nw, int gap) {
    CHECK(cached->dlAlloc());
    if (!cached->dlEntries) return;
    auto e = cached->dlEntries;
    CHECK(cached->dlBuild(e, 0, 0, words, nw) == 1);
    const int32_t large[] = {45000000, 40904000, 0, 45000000, 45000000, 45000000, 0, 45000000,
                             45000000, 45000000, 0, 45000000, 0, 32000000, 0, 0};
    const int32_t near[] = {4096, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 4096 + gap, 0, 4096};
    for (auto gpu : {cached, raw}) {
        gpu->polygonAttr = 0x1F00C0;
        gpu->clipDirty = false;
        memcpy(gpu->clip.data, gap ? near : large, sizeof(large));
    }
    uint32_t before = nds_dl_culled;
    cached->replayDlRef(0, Gpu3D::REPLAY_IN, nullptr, nullptr, nullptr);
    raw->replayDlRange(cached->dlCmds + e->cmdOff, 0, e->nCmds, cached->dlWords + e->wordOff, e->nCmds);
    CHECK_EQ_U32(raw->readRamCount(), gap ? 0 : 0x100002);
    CHECK_EQ_U32(cached->readRamCount(), raw->readRamCount());
    CHECK_EQ_U32(nds_dl_culled - before, gap > 13);
}

static void testClipBounds() {
    Stream s;
    s.cmd1(0x40, 1);
    s.flush();
    for (int q = 0; q < 2; ++q) {
        for (int x : {-32768, 22000, -32768, 22000}) {
            uint32_t v[] = {(uint32_t(x) << 16) | uint16_t(x), uint16_t(x)};
            s.cmd(0x23, v);
        }
    }
    s.cmd(0x41);
    s.done();
    nds_dlcull = 1;
    for (int gap : {0, 13, 14}) {
        Gpu3D *a = mk(), *b = mk();
        GeomPeek::clipBounds(a, b, s.w, s.n, gap);
        drop(a); drop(b);
    }
}

// One visible quad, then a second BEGIN with two offscreen quads. At 2047 the
// first chunk fills polygon RAM, so the next eight vertices stay in vertex RAM.
static void testPolygonLimit() {
    Stream s;
    for (int left : {-500, 6000}) {
        s.cmd1(0x40, 1);
        s.flush();
        for (int q = 0; q < (left < 0 ? 1 : 2); ++q) {
            for (int i = 0; i < 4; ++i) {
                int x = left + (i == 1 || i == 2 ? 1000 : 0);
                int y = i < 2 ? -500 : 500;
                uint32_t v[] = {(uint32_t(y) << 16) | uint16_t(x), 0};
                s.cmd(0x23, v);
            }
        }
        s.cmd(0x41);
        s.flush();
    }
    nds_dlcull = 1;
    auto run = [&](unsigned polygons, uint32_t expected, unsigned culls) {
        Gpu3D *a = mk(), *b = mk();
        GeomPeek::polygonLimit(a, b, s.w, s.n, polygons, expected, culls);
        drop(a); drop(b);
    };
    run(2046, 0x080507FF, 1);
    run(2047, 0x080D0800, 0);
    run(2048, 0x080D0800, 0);
}

static void testLogs() {
    Stream stream;
    uint32_t args[32];
    for (unsigned i = 0; i < 32; ++i) args[i] = 0x12345678u * (i + 1);
    for (unsigned i = 0x16; i <= 0x1C; ++i) {
        stream.cmd1(0x10, i);
        stream.cmd1(0x29, i);
        stream.cmd(i, args);
        stream.cmd1(0x33, i);
    }
    for (unsigned i : {0x11, 0x12, 0x13, 0x14, 0x15, 0x22, 0x23, 0x41, 0x30, 0x31, 0x32, 0x34})
        stream.cmd(i, args);
    stream.done();
    auto run = [&](unsigned count, unsigned states, unsigned matrices) {
        Gpu3D *a = mk(), *b = mk();
        GeomPeek::logs(a, b, stream.w, count, states, matrices);
        drop(a);
        drop(b);
    };
    for (unsigned i = 0; i <= stream.n; ++i) run(i, 0, 0);
    run(stream.n, GEOM_SLOG - stream.n, GEOM_OPS - GPU3D_BATCH / 2 - 4 * stream.n - 4);
    run(stream.n, GEOM_SLOG - 1, 0);
    run(stream.n, 0, GEOM_OPS - GPU3D_BATCH / 2);
}

static void testExits() {
    Stream s;
    const uint32_t v[2] = {0xC3F00100u, 0x1337u};
    auto compare = [&](int mode, bool stateOnly, bool ok, bool chunks) {
        s.done();
        Gpu3D *a = mk(), *b = mk();
        GeomPeek::exits(a, b, s.w, s.n, mode, stateOnly, ok, chunks);
        drop(a); drop(b);
    };
    for (int type = 0; type < 4; ++type) {
        s.clear();
        s.cmd1(0x40, type);
        s.cmd1(0x21, 0x3FF);
        s.cmd1(0x22, 0xF0000210u);
        s.cmd(0x23, v);
        s.cmd1(0x20, 0x6353);
        if (type & 1) s.cmd1(0x21, 0x38000210);
        for (int i = 1; i < (type == 0 ? 30 : type == 1 ? 40 : 11); ++i)
            s.cmd1(0x25, (uint32_t)i * 0x800001u);
        s.cmd1(0x28, 0x001FFC01u);
        s.cmd1(0x22, 0x2190FFFFu);
        s.cmd(0x41);
        for (int mode = 0; mode < 4; ++mode)
            for (int state = 0; state <= 1; ++state) compare(mode, state, true, false);
        if (type < 2) {
            s.clear();
            s.cmd1(0x40, type);
            s.cmd1(0x22, 0xF12E031Au);
            s.cmd1(0x20, 0x1377);
            s.cmd(0x23, v);
            for (int i = 1; i < (type ? 40 : 30); ++i) s.cmd1(0x25, (uint32_t)i * 27);
            s.cmd(0x41);
            compare(0, false, true, true);
        }
    }
    s.clear();
    s.cmd(0x23, v);                         // no BEGIN
    compare(0, false, true, false);
    s.cmd1(0x40, 2);                        // BEGIN in the middle
    compare(0, false, false, false);
    s.clear();
    s.cmd1(0x40, 1); s.cmd1(0x30, 0); s.cmd(0x23, v); // a material change
    compare(0, false, false, false);
    s.clear();
    const uint32_t edge[2] = {0x7FFF, 0};
    s.cmd(0x23, edge); s.cmd1(0x28, 1);     // VTX_DIFF to +32768
    compare(0, false, false, false);
}

static uint8_t *stateOf(Gpu3D *e, long *size) {
    FILE *f = tmpfile();
    if (!f) return nullptr;
    e->saveState(f);
    *size = ftell(f);
    rewind(f);
    uint8_t *b = (uint8_t *)malloc(*size > 0 ? *size : 1);
    if (b && fread(b, 1, *size, f) != (size_t)*size) { free(b); b = nullptr; }
    fclose(f);
    return b;
}

// Compare the complete serialized state against ordinary command replay,
// including the unused vertex slots left by consecutive off-screen quads.
void GeomPeek::quads(Gpu3D *a, Gpu3D *b, const uint32_t *words, uint32_t nw, QuadCase scenario) {
    CHECK(a->dlAlloc());
    if (!a->dlEntries) return;
    auto e = a->dlEntries;
    CHECK(a->dlBuild(e, 0, 0, words, nw) == 1);
    CHECK(e->nChunks == 2);
    unsigned expected = 0;
    if (scenario == Ordinary || scenario == ModeSwitch) expected = 10;
    if (scenario == Skewed || scenario == CornerNormal || scenario == InheritedTex) expected = 2;
    if (scenario == BankFull) expected = a->quadBank()->used = 2048;
    for (int pass = 0; pass < 4; ++pass) {
        for (auto g : {a, b}) {
            g->skimArm = 0;
            g->polygonAttr = 0x1f0001 | ((pass & 3) << 6);
            g->lightColorCmd(0x73ac - pass);
            g->lightVectorCmd(0x201ff);
            g->difAmbCmd(0x12347fff);
            g->speEmiCmd(0x1f0000 * pass);
            g->textureCoordMode = scenario == TexMatrix ? 1 : 0;
            if (scenario == ModeSwitch) g->textureCoordMode = pass;
            g->clip.data[4] = scenario == Rotated ? 1 : 0;
            g->clip.data[7] = pass * -91;
            g->clip.data[9] = 105 + pass;
            g->clip.data[11] = pass * 243;
            g->clip.data[12] = pass * 973;
            g->clip.data[13] = pass * 337;
            if (scenario == Ordinary && pass == 2) g->clip.data[15] = -4096;
            else g->clip.data[15] = 4096;
            if (scenario == VertexLimit) g->vertexCountIn = 6130;
            if (scenario == PolygonLimit) g->polygonCountIn = 2047;
        }
        a->replayDlRef(0, Gpu3D::REPLAY_IN, nullptr, nullptr, nullptr);
        b->replayDlRange(a->dlCmds, 0, e->nCmds, a->dlWords, e->nCmds);
        CHECK(a->quadBank()->used == expected);
        long an = 0, bn = 0;
        uint8_t *as = stateOf(a, &an), *bs = stateOf(b, &bn);
        CHECK(as && bs && an == bn && !memcmp(as, bs, an));
        free(as); free(bs);
    }
    a->dlReset();
    CHECK(!a->quadBank()->used);
}

static void testQuads() {
    int old = nds_dlcull;
    nds_dlcull = 0;
    for (QuadCase scenario : {Ordinary, Skewed, CornerNormal, InheritedTex, TexMatrix, Rotated,
                              VertexLimit, PolygonLimit, BankFull, ModeSwitch}) {
        Stream s;
        s.cmd1(0x40, 1);
        for (int i = 0; i < 10; ++i) {
            if (i % 3 == 0) s.cmd1(0x21, 0xc007fc00u + i);
            int x = (i == 1 || i == 2) ? -9000 : i * 640 - 2304;
            int y = (i == 3 || i == 4) ? 6400 : -1024;
            for (int j = 0; j < 4; ++j) {
                int k = i & 1 ? (4 - j) & 3 : j;
                int dx = k == 1 || k == 2 ? 1536 : 0;
                int dy = k >= 2 ? 2048 : 0;
                if (scenario == Skewed && i == 5 && j == 2) dx++;
                if (scenario == CornerNormal && i == 0 && j == 1) s.cmd1(0x21, 0x1234);
                if (scenario != InheritedTex || i || j) s.cmd1(0x22, 0x80011234u + j * 0x1234567u + i);
                uint32_t v[] = {(uint16_t)(x + dx) | ((uint32_t)(y + dy) << 16), 128};
                if (!i && !j) s.cmd1(0x24, (((v[0] >> 6) & 1023) | (v[0] >> 22 << 10) | (2 << 20)));
                else if (j == 1 && (i & 1)) s.cmd1(0x27, (v[0] >> 16) | (v[1] << 16));
                else if (j == 1) s.cmd1(0x26, (v[0] & 0xffff) | (v[1] << 16));
                else if (j || i == 8) s.cmd1(0x25, v[0]); // second chunk inherits Z
                else s.cmd(0x23, v);
            }
        }
        s.cmd1(0x22, 0x13579bdf);
        s.cmd(0x41);
        s.done();
        Gpu3D *a = mk(), *b = mk();
        GeomPeek::quads(a, b, s.w, s.n, scenario);
        drop(a); drop(b);
    }
    nds_dlcull = old;
}

static uint32_t compares, bad, semBad, vtxDiff;
// the lists as the rasteriser sees them: the same polygons in the same order, each with the same fields (but where
// its vertices sit in the vertex list) and the same vertices
static bool sameLists(int *why) {
    A->materialiseOut(); B->materialiseOut();
    if (A->polygonCountOut != B->polygonCountOut) { *why = 1; return false; }
    for (uint32_t i = 0; i < A->polygonCountOut; i++) {
        _Polygon p = A->polygonsOut[i], q = B->polygonsOut[i];
        uint16_t va = p.vertices, vb = q.vertices;
        p.vertices = q.vertices = 0;
        if (memcmp(&p, &q, sizeof p)) { *why = 2; return false; }
        if (va + p.size > A->vertexCountOut || vb + q.size > B->vertexCountOut) { *why = 3; return false; }
        if (memcmp(&A->verticesOut[va], &B->verticesOut[vb], p.size * sizeof(Vertex))) {
            *why = 4;
            if (getenv("DLDIFF") && semBad < 5)
                for (int k = 0; k < p.size; k++) {
                    const Vertex &x = A->verticesOut[va + k], &y = B->verticesOut[vb + k];
                    printf("  poly %u v%d: A %d %d %d %d s%d t%d c%05x | B %d %d %d %d s%d t%d c%05x\n", i, k, x.x, x.y, x.z, x.w, x.s, x.t, x.color,
                           y.x, y.y, y.z, y.w, y.s, y.t, y.color);
                }
            return false;
        }
    }
    return true;
}
static bool exactState; // passes 0 and 1 (no culling): the whole state files equal
static bool deadState;  // pass 2 (culling): equal but the fields no command reads (GeomPeek::deadFrom)
// pass 3: the plan skips frames at random (geomAuto; the same plan on both engines): stretches compacted without
// their lists (REPLAY_STATE: a culled list's commands but its vertices, dlApplyExit)
static bool planSkips;
static uint32_t prng = 99, planSkipped;
static void plan() {
    uint32_t need = ~0u;
    bool aut = false;
    if (planSkips) { prng = prng * 1664525u + 1013904223u; aut = (prng >> 28) % 4 != 0; need = prng * 2654435761u; }
    A->geomAuto = B->geomAuto = aut;
    A->geomPlan(need); B->geomPlan(need);
}
static uint32_t regBad;
static void compareReads(const char *what, int frame) {
    uint32_t a[34], b[34];
    Gpu3D *e[2] = { A, B };
    for (int j = 0; j < 2; j++) {
        uint32_t *q = j ? b : a;
        *q++ = e[j]->readGxStat();
        for (int x = 0; x < 4; x++) *q++ = e[j]->readPosResult(x);
        for (int x = 0; x < 3; x++) *q++ = e[j]->readVecResult(x);
        for (int x = 0; x < 16; x++) *q++ = e[j]->readClipMtxResult(x);
        for (int x = 0; x < 9; x++) *q++ = e[j]->readVecMtxResult(x);
        *q++ = e[j]->readRamCount(); // (both counts: a culled list leaves NooDS's vertex count, dlSkipCmds)
    }
    if (memcmp(a, b, sizeof a)) { if (regBad++ < 5) printf("dl_cache: %s frame %d: a register read differs\n", what, frame); }
}
static void compare(const char *what, int frame) {
    int why = 0;
    if (!sameLists(&why)) { if (semBad++ < 5) printf("dl_cache: %s frame %d: the lists differ (%d; %u / %u polygons)\n", what, frame, why, A->polygonCountOut, B->polygonCountOut); }
    vtxDiff += A->vertexCountOut != B->vertexCountOut;
    if (getenv("DLVTX") && A->vertexCountOut != B->vertexCountOut && vtxDiff < 12) printf("  frame %d: vertices %u / %u, polygons %u / %u\n", frame, A->vertexCountOut, B->vertexCountOut, A->polygonCountOut, B->polygonCountOut);
    compares++;
    if (!exactState && !deadState) return; // (a state save builds the stretch: pass 3's skipped frames would never be)
    if (deadState) { A->readRamCount(); B->readRamCount(); GeomPeek::deadFrom(B, A); } // (both stretches built first)
    long na = 0, nb = 0;
    uint8_t *a = stateOf(A, &na), *b = stateOf(B, &nb);
    plan(); // (a save builds the stretch: recorded again from here)
    long at = -1;
    if (a && b && na == nb) { for (long i = 0; i < na; i++) if (a[i] != b[i]) { at = i; break; } }
    if (!a || !b || na != nb || at >= 0) {
        if (bad++ < 5) {
            printf("dl_cache: %s frame %d: the state files differ (%ld / %ld bytes, first at %ld)\n", what, frame, na, nb, at);
            if (getenv("DLDIFF") && at >= 0) { int k = 0; for (long i = at; i < na && k < 24; i++) if (a[i] != b[i]) { printf("  %ld: %02x %02x\n", i, a[i], b[i]); k++; } }
        }
    }
    free(a);
    free(b);
}

// (B's run open only while a stretch is recorded: checked after every list, stream, mid-frame read and swap)
static uint32_t runOpenSeen, runOutside;
static void runCheck() { int r = GeomPeek::runOpen(B); runOpenSeen += r != 0; if (r == 2 && runOutside++ < 5) printf("dl_cache: a run open outside skip mode\n"); }
// pass 0 (gx32): every word through the CPU's GXFIFO port, A by writeGxFifo (NooDS's 32-bit store), B by
// writeGxFifo32 (the JIT's store thunk, jit_tk_w_gxfifo)
static bool gx32Mode;
static uint32_t gx32Words;
// both engines: the same words through writeGxFifoRun (pass 0: word by word through the two ports)
// (and after each stream, the recordings: GeomPeek::recSame from where the last check left them; recFrom 0 after
// every swap: a new stretch)
static uint32_t recBad, recChecks, recStates, recFromC, recFromW;
// passes 5 and 6 (geom-lazy, gxq): as 0 and 4, but A's words go through writeGxFifo32 (the JIT's store thunk's function
// on master) and B's as the JIT's stage thunk takes them (jit_emit.c JIO_W_GXQ): into the stage while it is open and
// not full, else writeGxFifo32; B's entry points deliver them (gxqClose). GXQ0=1: B's stage never opens (the referee).
// Between words, at random: GXSTAT read on both (the stage settled and kept open), B's stage closed alone, a CLIPMTX
// read on both; in pass 5 also the state files of both mid-stream (the stage's words in them: a save with words held),
// and both loaded from A's file of a few words before (B loads with words held: they go before the load)
static bool gxqMode;
static uint32_t *gxqPtr;
static uint32_t gxqStaged, gxqReads, gxqReadBad, gxqSaves, gxqLoads, gxqStateBad, gxqHeldAtSave, gxqHeldAtLoad;
static uint32_t gxqRng = 5;
static uint8_t *gxqSaved;
static long gxqSavedN;
static void gxqWord(uint32_t w) {
    if ((uintptr_t)gxqPtr & Gpu3D::GXQ_ROOM) { *gxqPtr++ = w; gxqStaged++; } // (the thunk: open and not full)
    else B->writeGxFifo32(w);
}
static uint32_t gxqHeld() { return B->gxqOpen ? (uint32_t)(gxqPtr - B->gxqBuf) : 0; }
static uint32_t gxqLog[256], gxqLogN; // (the words since the last mid-stream save: fed again after a load)
static void gxqBetween(uint32_t w) {
    if (gxqSaved && gxqLogN < 256) gxqLog[gxqLogN++] = w;
    else if (gxqSaved) { free(gxqSaved); gxqSaved = nullptr; }
    gxqRng = gxqRng * 1664525u + 1013904223u;
    uint32_t r = gxqRng >> 16;
    if (r % 16 == 0) { gxqReads++; if (A->readGxStat() != B->readGxStat()) gxqReadBad++; }
    else if (r % 64 == 1) B->gxqClose();
    else if (r % 256 == 2) { gxqReads++; if (A->readClipMtxResult(5) != B->readClipMtxResult(5)) gxqReadBad++; }
    // (a save where the emulator could make one: its CPU halts at 256 entries; this suite runs no commands mid-frame)
    else if (exactState && (r % 1024 == 3 || (gxqHeld() && r % 128 == 5)) && GeomPeek::queued(A) < 256) {
        gxqHeldAtSave += gxqHeld() != 0;
        long na = 0, nb = 0;
        uint8_t *a = stateOf(A, &na), *b = stateOf(B, &nb);
        gxqSaves++;
        if (!a || !b || na != nb || memcmp(a, b, na)) gxqStateBad++;
        free(gxqSaved);
        gxqSaved = a; gxqSavedN = na; gxqLogN = 0;
        free(b);
        plan(); // (as the emulator: a save between two nds_core_run, each of which plans first: noods_core.cpp push_video)
    }
    else if (exactState && gxqSaved && gxqLogN && (r % 1024 == 4 || (gxqHeld() && r % 128 == 6))) {
        // both back to the save (B with the stage's words held: delivered before the load), then the words since
        gxqHeldAtLoad += gxqHeld() != 0;
        for (Gpu3D *e : { A, B }) {
            FILE *f = tmpfile();
            if (!f) continue;
            fwrite(gxqSaved, 1, gxqSavedN, f);
            rewind(f);
            e->loadState(f);
            fclose(f);
        }
        gxqLoads++;
        free(gxqSaved);
        gxqSaved = nullptr;
        plan();
        for (uint32_t k = 0; k < gxqLogN; k++) { A->writeGxFifo32(gxqLog[k]); gxqWord(gxqLog[k]); }
        long na = 0, nb = 0;
        uint8_t *a = stateOf(A, &na), *b = stateOf(B, &nb);
        if (!a || !b || na != nb || memcmp(a, b, na)) gxqStateBad++;
        free(a); free(b);
    }
}
static void both(const Stream &s) {
    if (gx32Mode) {
        const uint32_t n0 = GeomPeek::statesLogged(B);
        for (uint32_t i = 0; i < s.n; i++) {
            if (gxqMode) { A->writeGxFifo32(s.w[i]); gxqWord(s.w[i]); gxqBetween(s.w[i]); } // (A: master's CPU word)
            else { A->writeGxFifo(~0u, s.w[i]); B->writeGxFifo32(s.w[i]); }
        }
        if (gxqMode && B->gxqOpen) B->gxqClose(); // (the recording compared below: the stage's words in it)
        gx32Words += s.n;
        const uint32_t nc = GeomPeek::recC(A), nw = GeomPeek::recW(A);
        if (nc < recFromC || nw < recFromW) recFromC = recFromW = 0;
        bool rec = false;
        if (!GeomPeek::recSame(A, B, recFromC, recFromW, &rec)) {
            if (getenv("GXQDBG")) GeomPeek::dumpDiff(A, B);
            if (recBad++ < 5) printf("dl_cache: the recordings differ after a stream of %u words (%u / %u commands, %u / %u states logged)\n",
                                     s.n, nc, GeomPeek::recC(B), GeomPeek::statesLogged(A), GeomPeek::statesLogged(B));
        }
        recChecks += rec;
        recStates += rec && GeomPeek::statesLogged(B) > n0;
        recFromC = nc;
        recFromW = nw;
        return;
    }
    A->writeGxFifoRun(s.w, s.n); B->writeGxFifoRun(s.w, s.n);
    runCheck();
}
static uint32_t dlTaken, dlOffered;
// a display list as the DMA hands it over: B through the cache when it takes it
static void list(uint32_t addr, const Stream &s) {
    if (gx32Mode) { both(s); return; }
    A->writeGxFifoRun(s.w, s.n);
    if (s.n >= 8) {
        dlOffered++;
        if (B->tryDlRef(addr, s.w, s.n)) { dlTaken++; runCheck(); return; }
    }
    B->writeGxFifoRun(s.w, s.n);
    runCheck();
}
// mid-frame (passes 1, 2): RAM_COUNT read on both (the stretch built there), then the counts behind it
static uint32_t midReads, midBad;
static void midRead(const char *what, int frame) {
    uint32_t ra = A->readRamCount(), rb = B->readRamCount(), ca[7], cb[7];
    runCheck();
    GeomPeek::counts(A, ca);
    GeomPeek::counts(B, cb);
    midReads++;
    if (ra != rb || memcmp(ca, cb, sizeof ca)) {
        if (midBad++ < 5) printf("dl_cache: %s frame %d: mid-frame RAM_COUNT %08x / %08x, counts %u %u %u %u %u / %u %u %u %u %u\n", what, frame,
                                 ra, rb, ca[0], ca[1], ca[2], ca[3], ca[4], cb[0], cb[1], cb[2], cb[3], cb[4]);
    }
}
static bool rawFE; // scene 7: a game's own command byte 0xFE (an unknown command: a NOP) after the SWAP in its run
static void swap(const char *what, int frame) {
    Stream s;
    s.cmd1(0x50, rnd() & 3);
    s.done();
    if (rawFE) s.w[s.n++] = 0xFEu;
    both(s);
    if (!planSkips) compareReads(what, frame); // (RAM_COUNT builds the stretch: pass 3 reads none)
    bool wa = A->shouldSwap(), wb = B->shouldSwap();
    if (wa != wb) { if (bad++ < 5) printf("dl_cache: %s frame %d: one engine waits for the swap, the other not\n", what, frame); }
    uint32_t k0 = A->skipStats.skippedSwaps;
    if (wa) A->swapBuffers();
    planSkipped += planSkips ? A->skipStats.skippedSwaps - k0 : 0;
    if (wb) B->swapBuffers();
    plan();
    runCheck();
    compare(what, frame);
    recFromC = recFromW = 0;
}

static uint32_t v16(int32_t x, int32_t y) { return (uint32_t)(uint16_t)x | (uint32_t)(uint16_t)y << 16; }
// two random coordinates in this order (as arguments of one call their order is the compiler's: GCC takes them the
// other way on ARM than on x86, and the host and qemu legs would test other frames)
static int32_t crd(int range) { return (int32_t)(rnd() % (2 * range + 1)) - range; }
static uint32_t rv16(int32_t ox, int rx, int32_t oy, int ry) { int32_t x = ox + crd(rx); int32_t y = oy + crd(ry); return v16(x, y); }

// a mesh display list: BEGIN_VTXS of a type, vertices of every format (around a centre, of a size), colours,
// normals and texture coordinates between them, now and then a material command, END_VTXS or not
static void mesh(Stream &s, int type, int nv, int32_t cx, int32_t cy, int32_t cz, int size, bool texMode3) {
    s.clear();
    if (rnd() % 3 == 0) { uint32_t a = rnd() & 0x3F00F, b = (rnd() & 3) << 6; s.cmd1(0x29, a | 0x1F0000 | b); }
    if (texMode3) s.cmd1(0x2A, (3u << 30) | (rnd() & 0x3FFFFFFF));
    else if (rnd() % 3 == 0) s.cmd1(0x2A, rnd() & 0xBFFFFFFF);
    s.cmd1(0x40, (uint32_t)type);
    int32_t x = cx, y = cy, z = cz;
    for (int i = 0; i < nv; i++) {
        uint32_t r = rnd();
        if (r % 5 == 0) s.cmd1(0x20, rnd() & 0x7FFF);
        if (r % 7 == 1) s.cmd1(0x21, rnd() & 0x3FFFFFFF);
        if (r % 4 == 2) s.cmd1(0x22, rnd());
        if (r % 29 == 3) s.cmd1(0x30, rnd() & 0x7FFF7FFF);
        if (r % 31 == 4) s.cmd1(0x31, rnd() & 0x7FFF7FFF);
        int f = i == 0 ? (int)(rnd() % 2) : (int)(rnd() % 6);
        switch (f) {
            case 0: x = cx + crd(size); y = cy + crd(size); z = cz + crd(size);
                    { uint32_t q[2] = { v16(x, y), (uint32_t)(uint16_t)z }; s.cmd(0x23, q); } break;
            case 1: { int32_t a = (cx + crd(size)) >> 6, b = (cy + crd(size)) >> 6, c = (cz + crd(size)) >> 6;
                      x = (int16_t)((uint32_t)a << 6); y = (int16_t)((uint32_t)b << 6); z = (int16_t)((uint32_t)c << 6);
                      s.cmd1(0x24, (uint32_t)(a & 0x3FF) | (uint32_t)(b & 0x3FF) << 10 | (uint32_t)(c & 0x3FF) << 20);
                      // (the engine's own decoding: VTX_10 is s3.6, the low six bits zero)
                      x = (int16_t)(((uint32_t)(a & 0x3FF)) << 6); y = (int16_t)(((uint32_t)(b & 0x3FF)) << 6);
                      z = (int16_t)(((uint32_t)(c & 0x3FF)) << 6); } break;
            case 2: x = cx + crd(size); y = cy + crd(size); s.cmd1(0x25, v16(x, y)); break;
            case 3: x = cx + crd(size); z = cz + crd(size); s.cmd1(0x26, v16(x, z)); break;
            case 4: y = cy + crd(size); z = cz + crd(size); s.cmd1(0x27, v16(y, z)); break;
            default: s.cmd1(0x28, rnd() & 0x3FFFFFFF); break;
        }
    }
    if (rnd() & 1) s.cmd(0x41);
    s.done();
}

static void loadProjection(Stream &s, bool extreme) {
    s.cmd1(0x10, 0);
    uint32_t p[16];
    if (!extreme) {
        // a perspective projection with near and far planes the scene crosses
        static const int32_t q[16] = { 0x1000, 0, 0, 0,  0, 0x1555, 0, 0,  0, 0, -0x1020, -0x1000,  0, 0, -0x100, 0 };
        for (int i = 0; i < 16; i++) p[i] = (uint32_t)q[i];
    } else {
        for (int i = 0; i < 16; i++) {
            switch (rnd() % 4) {
                case 0: p[i] = (uint32_t)crd(0x1000); break;
                case 1: p[i] = (uint32_t)crd(0x3FFFFFF); break;         // up to 2^26 (dlBuildFrustum's limit)
                case 2: p[i] = (uint32_t)(rnd() & 1 ? 0x3FFFFFF : -0x3FFFFFF); break;
                default: p[i] = (uint32_t)crd(0x40000); break;
            }
        }
    }
    s.cmd(0x16, p);
    s.cmd1(0x10, 2);
    s.cmd(0x15);
}

static void setup(Stream &s, int scene, int frame) {
    s.clear();
    loadProjection(s, scene == 2 || scene == 3);
    if (scene >= 5) { uint32_t t[3] = { 0, 0, (uint32_t)-0x3000 }; s.cmd(0x1C, t); } // (lists at z 0 in view, 0x6000 behind)
    if (scene == 1) { // the camera walks: the same lists culled, clipped and inside in turn
        uint32_t t[3] = { (uint32_t)(crd(0x800) + (frame % 16 - 8) * 0x400), (uint32_t)crd(0x800),
                          (uint32_t)(-0x3000 + (frame % 8) * 0x500) };
        s.cmd(0x1C, t);
        if (frame & 1) { uint32_t sc[3] = { 0x1000 + (uint32_t)crd(0x800), 0x1000, 0x1000 + (uint32_t)crd(0x800) }; s.cmd(0x1B, sc); }
    }
    // the state commands each in one frame of two (but the first): a frame starts from the state the last one left
    // (after a skipped frame: the compaction's)
    const bool all = frame == 0;
    if (all || (rnd() & 1)) { uint32_t a = rnd() & 0xF, b = (rnd() & 1) << 11; s.cmd1(0x29, 0x1F00C0 | a | b); } // both sides, lights, alpha 31
    if (all || (rnd() & 1)) s.cmd1(0x30, rnd() & 0x7FFF7FFF);
    if (all || (rnd() & 1)) s.cmd1(0x31, rnd() & 0x7FFF7FFF);
    for (uint32_t l = 0; l < 4; l++) {
        if (all || (rnd() & 1)) s.cmd1(0x32, (l << 30) | (rnd() & 0x3FFFFFFF));
        if (all || (rnd() & 1)) s.cmd1(0x33, (l << 30) | (rnd() & 0x7FFF));
    }
    if (all || (rnd() & 1)) s.cmd1(0x2A, rnd() & 0x3FFFFFFF); // texture coordinate mode 0..2 (3 only in some lists)
    if (rnd() & 1) s.cmd1(0x20, rnd() & 0x7FFF);
    // a matrix mode of every value with a matrix command after it (the JIT port's one-parameter path takes MTX_MODE
    // when the next packed command has parameters: mtxOps logs the scale with the mode; a unit scale leaves the matrices)
    { uint32_t m = rnd() & 3, q[3] = { 0x1000, 0x1000, 0x1000 }; s.cmd1(0x10, m); s.cmd(0x1B, q); s.cmd1(0x10, 2); }
    // the tests (their results read back after the swap: compareReads), now and then
    if (rnd() % 3 == 0) { uint32_t q[3] = { rv16(0, 0x1000, 0, 0x1000), (uint32_t)(uint16_t)crd(0x1000), 0 }; s.cmd(0x71, q); }
    if (rnd() % 3 == 0) s.cmd1(0x72, rnd() & 0x3FFFFFFF);
    if (rnd() % 3 == 0) { uint32_t q[3] = { rv16(0, 0x1000, 0, 0x1000), v16(crd(0x1000), 0x400), v16(0x400, 0x400) }; s.cmd(0x70, q); }
    s.done();
}

struct Dl { uint32_t addr; Stream s; };
// every new list a new address, once in a pass (the standalone engine has no page watch: a list at an address the
// cache already holds with as many words would be taken for that one), 2 KB apart (a list is under 2 KB: never one
// at the end of the last, which tryDlRef would join to it as one DMA's continuation)
static uint32_t addrN;
static uint32_t newAddr() {
    uint32_t a = 0x02000000u + (addrN++ & 2047u) * 0x800u;
    return a;
}
static Dl dls[64];
static bool readsMid; // passes 1 and 2
static uint32_t limitPolys, limitVerts; // scene 6's swaps at the polygon limit, at the vertex limit

// scene 5's culled list: behind the camera, ending mid-strip (a strip, or separate polygons with 1-2 vertices over)
static void openEnded(Stream &s) {
    s.clear();
    uint32_t type = rnd() & 3;
    s.cmd1(0x40, type);
    int nv;
    if (type == 0) { nv = 3 * (2 + (int)(rnd() % 4)); nv += 1 + (int)(rnd() & 1); }
    else if (type == 1) { nv = 4 * (2 + (int)(rnd() % 3)); nv += 1 + (int)(rnd() % 3); }
    else nv = 6 + (int)(rnd() % 9);
    for (int k = 0; k < nv; k++) {
        if (rnd() % 4 == 0) s.cmd1(0x20, rnd() & 0x7FFF);
        uint32_t q[2] = { rv16(-0x800, 0x600, -0x800, 0x600), (uint32_t)(uint16_t)(0x6000 + crd(0x800)) };
        s.cmd(0x23, q);
    }
    s.done();
}
// scene 6's lists: kept separate quads (4 vertices a polygon: the vertex limit first) or strips (one a polygon: the
// polygon limit), in view; or culled ones behind the camera
static void limitList(Stream &s, int kind) {
    s.clear();
    if (kind == 2) { openEnded(s); return; }
    s.cmd1(0x40, kind == 0 ? 1 : 2);
    int32_t cx = crd(0x600), cy = crd(0x600);
    int nv = kind == 0 ? 4 * (30 + (int)(rnd() % 20)) : 40 + (int)(rnd() % 40);
    for (int k = 0; k < nv; k++) {
        uint32_t q[2] = { rv16(cx, 0x100, cy, 0x100), (uint32_t)(uint16_t)crd(0x100) };
        s.cmd(0x23, q);
    }
    s.done();
}

// scene 7: what a list leaves for the registers, read at once after it (GXSTAT: the test and matrix-stack busy bits, the
// stack level and its error; POS_RESULT, VEC_RESULT): nothing between the list and the read closes B's run
static uint32_t readNow, readNowBad;
static void readsNow(const char *what, int frame) {
    uint32_t a[8], b[8];
    Gpu3D *e[2] = { A, B };
    for (int j = 0; j < 2; j++) {
        uint32_t *q = j ? b : a;
        *q++ = e[j]->readGxStat();
        for (int x = 0; x < 4; x++) *q++ = e[j]->readPosResult(x);
        for (int x = 0; x < 3; x++) *q++ = e[j]->readVecResult(x);
    }
    readNow++;
    if (memcmp(a, b, sizeof a) && readNowBad++ < 5)
        printf("dl_cache: %s frame %d: read after a list: GXSTAT %08x / %08x, POS_RESULT.w %08x / %08x, VEC_RESULT.x %04x / %04x\n",
               what, frame, a[0], b[0], a[4], b[4], a[5], b[5]);
}
// scene 7's lists: a mesh (the cache keeps it), or the test and stack commands between vertices (the cache rejects
// the list at its close), or a mesh with a game's own 0xFE inside (rejected too)
static void testList(Stream &s) {
    s.clear();
    uint32_t kind = rnd() % 3;
    int32_t cx = crd(0x1000), cy = crd(0x1000), cz = crd(0x1000);
    if (kind == 0) { mesh(s, 2, 6 + (int)(rnd() % 20), cx, cy, cz, 0x400, false); return; }
    s.cmd1(0x40, 2);
    int n = 4 + (int)(rnd() % 8);
    for (int k = 0; k < n; k++) {
        uint32_t q[3];
        switch (rnd() % 6) {
            case 0: s.cmd(0x11); break;                                          // MTX_PUSH
            case 1: s.cmd1(0x12, 1 + (rnd() & 1)); break;                        // MTX_POP
            case 2: q[0] = rv16(cx, 0x400, cy, 0x400); q[1] = (uint32_t)(uint16_t)(cz + crd(0x400)); s.cmd(0x71, q); break; // POS_TEST
            case 3: s.cmd1(0x72, rnd() & 0x3FFFFFFF); break;                     // VEC_TEST
            case 4: q[0] = rv16(cx, 0x400, cy, 0x400); q[1] = rv16(cz, 0x400, 0x100, 0xFF); q[2] = rv16(0x100, 0xFF, 0x100, 0xFF); s.cmd(0x70, q); break; // BOX_TEST
            default: q[0] = rv16(cx, 0x400, cy, 0x400); q[1] = (uint32_t)(uint16_t)(cz + crd(0x400)); s.cmd(0x23, q); break;
        }
    }
    s.done();
    if (kind == 2) { s.w[s.n++] = 0xFEu; s.w[s.n++] = 0x0000FE41u; } // (END_VTXS between two of the game's 0xFE)
}

static void scene(const char *name, int sc, int frames) {
    uint32_t taken0 = dlTaken, bad0 = bad;
    int nl = sc == 3 ? 4 : sc == 6 ? 64 : 16;
    for (int f = 0; f < frames; f++) {
        if (gx32Mode && recBad) break; // (a skipped swap would compact the wrong log: a crash instead of the checks below)
        Stream st;
        setup(st, sc, f);
        both(st);
        const int midAt = readsMid && rnd() % 3 == 0 ? (int)(rnd() % nl) : -1;
        for (int i = 0; i < nl; i++) {
            Dl &d = dls[i];
            // a new list (new address) at first and now and then; else the same words from the same address
            if (f == 0 || rnd() % 11 == 0) {
                d.addr = newAddr();
                int type = (int)(rnd() % 4), nv = 6 + (int)(rnd() % 40);
                if (sc == 5) openEnded(d.s);
                else if (sc == 7) testList(d.s);
                else if (sc == 6) limitList(d.s, rnd() % 5 < 3 ? 0 : rnd() % 3 ? 1 : 2);
                else if (sc == 3) {
                    // a strip from near the int16 edge walking past it in VTX_DIFF steps of up to 511 units
                    d.s.clear();
                    d.s.cmd1(0x40, 2);
                    int32_t x = 0x7000 + crd(0x800), y = 0x7000 + crd(0x800), z = 0x7000 + crd(0x800);
                    uint32_t q[2] = { v16(x, y), (uint32_t)(uint16_t)z };
                    d.s.cmd(0x23, q);
                    for (int k = 0; k < 60; k++) {
                        uint32_t dx = 0x100 + (rnd() & 0xFF), dy = 0x100 + (rnd() & 0xFF), dz = 0x100 + (rnd() & 0xFF);
                        if (rnd() % 5 == 0) dx = (uint32_t)(-(int32_t)dx) & 0x3FF;
                        d.s.cmd1(0x28, (dx & 0x3FF) | (dy & 0x3FF) << 10 | (dz & 0x3FF) << 20);
                    }
                    d.s.done();
                } else if (sc == 4 && rnd() % 3 == 0) {
                    int32_t mx = crd(0x2000), my = crd(0x2000), mz = crd(0x2000);
                    mesh(d.s, type, nv, mx, my, mz, 0x800, false);
                    // a matrix command inside: the cache rejects the list (dlBuild returns 0)
                    Stream t = d.s;
                    d.s.clear();
                    for (uint32_t k = 0; k < t.n; k++) d.s.w[d.s.n++] = t.w[k];
                    d.s.w[d.s.n++] = 0x11; // MTX_PUSH
                    d.s.w[d.s.n++] = 0x12; d.s.w[d.s.n++] = 1; // MTX_POP 1
                } else if (sc == 4 && rnd() % 3 == 1) {
                    d.s.clear();
                    d.s.cmd1(0x40, 0);
                    uint32_t q[2] = { rv16(0, 0x1000, 0, 0x1000), (uint32_t)(uint16_t)crd(0x1000) };
                    d.s.cmd(0x23, q); d.s.cmd(0x23, q); d.s.cmd(0x23, q);
                    d.s.done(); // (under 8 words: never offered)
                } else if (sc == 4 && rnd() % 2 == 0) {
                    // behind the camera (all culled): a strip, then a strip of 1 or 2 vertices (no polygon)
                    d.s.clear();
                    d.s.cmd1(0x40, 2);
                    for (int k = 0; k < 6; k++) { uint32_t q[2] = { v16(0x6000 + 0x100 * k, 0x6000 + 0x200 * (k & 1)), 0x7000 }; d.s.cmd(0x23, q); }
                    d.s.cmd1(0x40, rnd() & 3);
                    for (int k = 0, n = 1 + (int)(rnd() & 1); k < n; k++) { uint32_t q[2] = { v16(0x6100, 0x6100 + 0x100 * k), 0x7000 }; d.s.cmd(0x23, q); }
                    d.s.done();
                } else {
                    int32_t size = sc == 2 ? 0x7000 : (rnd() & 1 ? 0x400 : 0x1800);
                    int32_t lim = 0x7FFF - size;
                    int32_t cx = crd(sc == 2 ? 0x400 : 0x4000), cy = crd(sc == 2 ? 0x400 : 0x4000), cz = crd(sc == 2 ? 0x400 : 0x4000);
                    if (cx > lim) cx = lim; if (cx < -lim) cx = -lim;
                    if (cy > lim) cy = lim; if (cy < -lim) cy = -lim;
                    if (cz > lim) cz = lim; if (cz < -lim) cz = -lim;
                    mesh(d.s, type, nv, cx, cy, cz, size, rnd() % 13 == 0);
                }
            }
            list(d.addr, d.s);
            if (sc == 5 && !gx32Mode) {
                // the strip the list left open, continued into view: after a RAM_COUNT read (the stretch built here:
                // the vertices may still come), a CLIPMTX read (a replay segment ends here) or nothing
                uint32_t how = rnd() % 4;
                if (how == 0 && readsMid) midRead(name, f);
                else if (how == 1) { A->readClipMtxResult(0); B->readClipMtxResult(0); }
                Stream c;
                if (how != 3) { // (3: the next list's BEGIN_VTXS ends it: culled)
                    for (int k = 0, n = 1 + (int)(rnd() % 3); k < n; k++) {
                        uint32_t q[2] = { rv16(0, 0x400, 0, 0x400), (uint32_t)(uint16_t)crd(0x400) };
                        c.cmd(0x23, q);
                    }
                    c.done();
                    both(c);
                }
            }
            if (sc == 7) {
                if (rnd() & 1) readsNow(name, f);
                if (rnd() % 4 == 0) {
                    // MTX_SCALE by the port (the command and one parameter), the rest and a game's 0xFE by a run
                    if (gx32Mode) { A->writeGxFifo(~0u, 0x1B); B->writeGxFifo32(0x1B); A->writeGxFifo(~0u, 0x1000); B->writeGxFifo32(0x1000); }
                    else { A->writeGxFifo(~0u, 0x1B); B->writeGxFifo(~0u, 0x1B); A->writeGxFifo(~0u, 0x1000); B->writeGxFifo(~0u, 0x1000); }
                    Stream r;
                    r.w[r.n++] = 0x1000; r.w[r.n++] = 0x1000; r.w[r.n++] = 0xFEu;
                    both(r);
                }
            }
            if (i == midAt) midRead(name, f);
        }
        if (sc == 7) { // a strip open at the swap (the parity a skipped swap leaves unsure: stripUse after it)
            Stream t;
            t.cmd1(0x40, 2);
            for (int k = 0, n = 3 + (int)(rnd() % 3); k < n; k++) { uint32_t q[2] = { rv16(0, 0x400, 0, 0x400), (uint32_t)(uint16_t)crd(0x400) }; t.cmd(0x23, q); }
            t.done();
            both(t);
        }
        if (gx32Mode && recBad) break;
        rawFE = sc == 7;
        swap(name, f);
        rawFE = false;
        if (sc == 6) { limitPolys += A->polygonCountOut >= 2048; limitVerts += A->vertexCountOut >= 6140; }
    }
    uint32_t taken = dlTaken - taken0;
    printf("dl_cache: %s: %d frames, %u lists through the cache\n", name, frames, taken);
    (void)bad0;
    if (sc != 4 && !gx32Mode) CHECK(taken > (uint32_t)(frames * nl) / 4); // (the cache is in the path)
}

void suite_run(void) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    testQuads();
    testLogs();
    testExits();
    { Gpu3D *a = mk(), *b = mk(); GeomPeek::lighting(a, b); drop(a); drop(b); }
    testPolygonLimit();
    testClipBounds();
    // pass 1: the cache without the culling (nds_dlcull 0): the state files equal after every swap. Pass 2: with the
    // culling (1): what a game and the rasteriser can see equal (the built lists polygon by polygon, the register
    // reads, RAM_COUNT mid-frame and the strip's counts behind it) and the state files but the fields no command
    // reads (GeomPeek::deadFrom). Pass 0 (gx32): no cache, every word through the CPU port (writeGxFifo against
    // writeGxFifo32), state files. Pass 4: gx32 again with the plan's skipped frames (the compaction reads what the
    // port logged)
    uint32_t culled[8] = {}, cchunks = 0;
    for (int pass = 0; pass <= 6; pass++) {
        rng = 7;
        addrN = 0;
        gx32Mode = pass == 0 || pass >= 4;
        gxqMode = pass >= 5;
        exactState = pass <= 1 || pass == 5;
        deadState = pass == 2;
        readsMid = pass == 1 || pass == 2;
        planSkips = pass == 3 || pass == 4 || pass == 6;
        nds_dlcull = pass == 1 ? 0 : 1;
        uint32_t b0 = bad, s0 = semBad, r0 = regBad, v0 = vtxDiff, m0 = midBad, c0 = nds_dl_cchunks;
        uint32_t n0 = readNowBad;
        A = mk();
        B = mk();
        if (gxqMode && getenv("GXQ0")) nds_gxq = 0;
        if (gxqMode && !getenv("GXQ0")) CHECK(B->gxqAttach(&gxqPtr) && !B->gxqOpen && !((uintptr_t)gxqPtr & Gpu3D::GXQ_ROOM));
        if (gxqMode && getenv("GXQ0")) gxqPtr = nullptr;
        printf("dl_cache: pass %d (%s)\n", pass, pass == 0 ? "gx32: the CPU port word by word, state files" : pass == 1 ? "no culling, state files" : pass == 2 ? "culling, lists, reads, counts, state files but the dead fields" : pass == 3 ? "culling, frames skipped by the plan" : pass == 4 ? "gx32, frames skipped by the plan" : pass == 5 ? "gxq: B's words through the stage, state files, saves and loads mid-stream" : "gxq, frames skipped by the plan");
        static const char *const names[8] = { "", "moving camera", "extreme matrices", "VTX_DIFF past int16", "rejected and short lists", "strips continued", "the limits", "tests, stack and a game's 0xFE" };
        static const int nframes[8] = { 0, 160, 160, 160, 80, 120, 40, 120 };
        for (int sc = 1; sc <= 7; sc++) {
            uint32_t k0 = nds_dl_culled;
            scene(names[sc], sc, nframes[sc]);
            if (pass == 2) culled[sc] = nds_dl_culled - k0;
        }
        if (pass == 2) cchunks = nds_dl_cchunks - c0;
        drop(A);
        drop(B);
        CHECK_EQ_U32(bad - b0, 0);
        CHECK_EQ_U32(semBad - s0, 0);
        CHECK_EQ_U32(regBad - r0, 0);
        CHECK_EQ_U32(vtxDiff - v0, 0); // (every pass: a culled list leaves NooDS's vertex count)
        CHECK_EQ_U32(midBad - m0, 0);
        printf("dl_cache: pass %d: %u state, %u list, %u read, %u mid-frame, %u read-at-once differences; %u swaps with another vertex count\n", pass,
               bad - b0, semBad - s0, regBad - r0, midBad - m0, readNowBad - n0, vtxDiff - v0);
    }
    nds_dlcull = 1;
    // (passes 5 and 6: the stage took most words, and was settled by reads, closes, saves and loads with words held)
    printf("dl_cache: gxq: %u words staged, %u reads (%u differ), %u state saves mid-stream (%u with words held, %u differ), %u loads (%u with words held)\n",
           gxqStaged, gxqReads, gxqReadBad, gxqSaves, gxqHeldAtSave, gxqStateBad, gxqLoads, gxqHeldAtLoad);
    CHECK(gxqStaged > 100000);
    CHECK_EQ_U32(gxqReadBad, 0);
    CHECK_EQ_U32(gxqStateBad, 0);
    CHECK(gxqHeldAtSave > 20 && gxqHeldAtLoad > 20);
    free(gxqSaved);
    CHECK(gx32Words > 100000);
    printf("dl_cache: %u words through writeGxFifo32 in passes 0 and 4\n", gx32Words);
    // (passes 0 and 4: writeGxFifo32 records what writeGxFifo records, logs included: a state command it took without
    // its stateLog entry, a wrong MTX_MODE mask, a word recorded wrong each fail here)
    CHECK_EQ_U32(recBad, 0);
    CHECK(recChecks > 20000 && recStates > 2000);
    printf("dl_cache: %u recording differences in %u checks while recording (%u with a state command logged)\n", recBad, recChecks, recStates);
    CHECK(planSkipped > 50); // (pass 3 compacted stretches)
    printf("dl_cache: %u swaps skipped by the plan in pass 3\n", planSkipped);
    CHECK(midReads > 200);
    printf("dl_cache: %u mid-frame RAM_COUNT reads\n", midReads);
    // (the culling ran where it is tested: lists culled whole in each scene of pass 2, chunks too; scene 6 at both limits)
    printf("dl_cache: pass 2 culled %u / %u / %u / %u / %u / %u lists (scenes 1-6), %u chunks\n", culled[1], culled[2], culled[3],
           culled[4], culled[5], culled[6], cchunks);
    CHECK(culled[1] > 100 && culled[5] > 50 && culled[6] > 50);
    CHECK(cchunks > 100);
    printf("dl_cache: scene 6: %u swaps at the polygon limit, %u at the vertex limit (all passes)\n", limitPolys, limitVerts);
    CHECK(limitPolys > 20 && limitVerts > 20);
    // (review F2: a game's 0xFE before BEGIN_VTXS in an engine that never made its cache: the walk takes it for the NOP
    // it is, and reads no entry; it read entry 0 of a table that was not there)
    {
        Gpu3D *e = mk();
        // (after a SWAP in its run: the engine halts there and skipRun records the rest as it came; the swap moves it
        // to the next stretch's start)
        uint32_t sw[2] = { 0x50, 0 }, w[4] = { 0x50, 0, 0x000040FEu, 2 };
        e->geomPlan(~0u);
        e->writeGxFifoRun(sw, 2);
        if (e->shouldSwap()) e->swapBuffers();
        e->geomPlan(~0u);
        e->writeGxFifoRun(w, 4);
        if (e->shouldSwap()) e->swapBuffers();
        e->geomPlan(~0u);
        CHECK(e->skipping() && !GeomPeek::hasCache(e));
        CHECK(GeomPeek::stripUse(e) == -1);
        drop(e);
    }
    // (scene 7: the registers read at once after a list equal NooDS's; a game's 0xFE replayed as what it is)
    CHECK_EQ_U32(readNowBad, 0);
    CHECK(readNow > 1000);
    printf("dl_cache: scene 7: %u reads at once after a list, %u differ\n", readNow, readNowBad);
    // (a run is open only while a stretch is recorded: addEntry, writeGxFifo and writeGxFifoRun test it there only)
    CHECK_EQ_U32(runOutside, 0);
    CHECK(runOpenSeen > 1000);
    printf("dl_cache: a run open at %u checks, outside skip mode at %u\n", runOpenSeen, runOutside);
    printf("dl_cache: %u swaps compared, %u of %u lists through the cache\n", compares, dlTaken, dlOffered);
}

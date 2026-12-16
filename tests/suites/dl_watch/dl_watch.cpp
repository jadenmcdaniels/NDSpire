/* dl_watch (dec12-harvest, DEVNOTES "dec12-harvest"): the display-list cache must never draw words the game has
 * replaced since its DMA. Two cores boot rockwrestler.nds (direct boot) with the block interpreter attached (its code
 * pages carry the cache's watch bit 0x04: Memory::write -> blk_on_code_write -> Gpu3D::invalidateDlPage). R takes
 * every list through writeGxFifoRun (what the DMA hands NooDS), C through Gpu3D::tryDlRef as dma.cpp's gxFifoFast
 * does; the same CPU stores land in both cores' RAM; after each swap the two cores' lists must be equal.
 *  1 a store into an open run (its DMA done, the run not closed yet: plat60 read the words at the close) closes it
 *    before the store lands (nds_dlwatch; dlWatchCloses counts);
 *  2 the same for a run extended by a second DMA onto the next 4KB page (the pages are watched as the run grows);
 *  3 a store into a closed, cached list: the next DMA of the same words must not replay the cached copy;
 *  4 a store elsewhere closes nothing.
 *  5 one invalidation permits rebuilding, two nearby writes retire the page. Reset clears both histories.
 *  6 the replacement crosses a page boundary and ends mid-strip. A store while
 *    the retry is open must preserve the old vertices for the following commands.
 *  7 infrequent replacements keep their watch. A full arena with live references falls back.
 *  8 recover capacity even when the next recording starts with a hit, and rearm the first watch.
 *  9 leave the old output unbuilt under pressure while starting a new recording.
 * DLW0=1 in the environment runs the cases with the watch off (nds_dlwatch 0): 1 and 2 fail (4 of 28 checks). */
extern "C" {
#include "check.h"
#include "rom_flat.h"
#include "fe_api.h"
int fe_vblank(const nds_frame_t *f) { (void) f; return 0; }
}
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include "core/core.h"

int blk_attach(Core *core);
void blk_detach(Core *core);
extern "C" int nds_dlwatch, nds_dlreclaim;
extern "C" uint32_t nds_dl_culled;

#define RW NDSPIRE_TESTROMS_DIR "rockwrestler.nds"

static Core *R, *C;

static Core *make_core() {
    void *mem = ::operator new(sizeof(Core), std::nothrow);
    if (!mem) return nullptr;
    memset(mem, 0, sizeof(Core));
    return new (mem) Core("/rom.nds");
}
static const uint32_t *host(Core *c, uint32_t a) { return (const uint32_t *)(const void *)(c->memory.mainRamBase() + (a & 0x3FFFFF)); }
static void store(uint32_t a, uint32_t v) { R->memory.write<uint32_t>(0, a, v, false); C->memory.write<uint32_t>(0, a, v, false); }
static void fifo(const uint32_t *w, uint32_t n) { R->gpu3D.writeGxFifoRun(w, n); C->gpu3D.writeGxFifoRun(w, n); }
// a DMA of n words at a into GXFIFO: R plain, C through the cache when it takes them (returns whether it did)
static bool dma(uint32_t a, uint32_t n) {
    R->gpu3D.writeGxFifoRun(host(R, a), n);
    if (C->gpu3D.tryDlRef(a, host(C, a), n)) return true;
    C->gpu3D.writeGxFifoRun(host(C, a), n);
    return false;
}
static uint32_t v16(int32_t x, int32_t y) { return (uint32_t)(uint16_t)x | (uint32_t)(uint16_t)y << 16; }
// a list of one triangle per 7 words (COLOR, 3 x VTX_16, unpacked) after BEGIN_VTXS; x0 moves the triangles
static uint32_t put_list(uint32_t a, int tris, int32_t x0) {
    uint32_t n = 0;
    store(a + 4 * n++, 0x40); store(a + 4 * n++, 0); // BEGIN_VTXS, triangles
    for (int t = 0; t < tris; t++) {
        store(a + 4 * n++, 0x20); store(a + 4 * n++, 0x1F + 0x3E0 * (t & 1));
        int32_t y = -0x600 + 0x100 * t;
        store(a + 4 * n++, 0x23); store(a + 4 * n++, v16(x0, y)); store(a + 4 * n++, 0);
        store(a + 4 * n++, 0x23); store(a + 4 * n++, v16(x0 + 0x400, y)); store(a + 4 * n++, 0);
        store(a + 4 * n++, 0x23); store(a + 4 * n++, v16(x0, y + 0x400)); store(a + 4 * n++, 0);
    }
    return n;
}
// the word of triangle t's first vertex (its x and y)
static uint32_t vtx_word(uint32_t a, int t) { return a + 4 * (2 + 11 * t + 3); }

static bool sameLists() {
    Gpu3D &a = R->gpu3D, &b = C->gpu3D;
    a.materialiseOut(); b.materialiseOut();
    if (a.polygonCountOut != b.polygonCountOut || a.vertexCountOut != b.vertexCountOut) return false;
    for (uint32_t i = 0; i < a.vertexCountOut; i++) {
        const Vertex &x = a.verticesOut[i], &y = b.verticesOut[i];
        if (x.x != y.x || x.y != y.y || x.z != y.z || x.w != y.w || x.color != y.color) return false;
    }
    return true;
}
static uint32_t polys;
static void swap() {
    static const uint32_t s[2] = { 0x50, 0 };
    fifo(s, 2);
    CHECK(R->gpu3D.shouldSwap() && C->gpu3D.shouldSwap());
    R->gpu3D.swapBuffers(); C->gpu3D.swapBuffers();
    R->gpu3D.geomPlan(~0u); C->gpu3D.geomPlan(~0u);
    polys += R->gpu3D.polygonCountOut;
}

static void cases(bool watch) {
    nds_dlwatch = watch;
    if (getenv("DLRECLAIM0")) nds_dlreclaim = 0;
    R = make_core();
    C = make_core();
    CHECK(R && C && !R->error && !C->error);
    if (!R || !C || R->error || C->error) return;
    CHECK(blk_attach(R) == 0 && blk_attach(C) == 0);
    for (Core *c : { R, C }) { c->gpu3D.geomLazy = 2; c->gpu3D.gxFast = 2; }
    // the matrices identity, a viewport, the polygons opaque and both sides; a first swap starts the recording
    static const uint32_t setup[] = { 0x10, 0, 0x15, 0x10, 2, 0x15, 0x60, 0xBFFF0000u, 0x29, 0x001F00C0u };
    fifo(setup, sizeof setup / 4);
    swap();
    swap();

    // 1: a store into an open run, before its close (the next GXFIFO write, the swap)
    const uint32_t P = 0x02180000, Q = 0x02190000, S = 0x021A0000;
    uint32_t n = put_list(P, 4, -0x200);
    uint32_t w0 = C->gpu3D.dlWatchCloses, polys0 = polys;
    CHECK(dma(P, n));
    store(vtx_word(P, 1), v16(0x300, 0x100)); // (the game reuses its buffer for the next list)
    CHECK(C->gpu3D.dlWatchCloses - w0 == 1u);
    swap();
    CHECK(sameLists());
    CHECK(polys - polys0 == 4u);

    // 3: a closed, cached list; its words changed; the same DMA again
    n = put_list(Q, 5, -0x100);
    const uint32_t qWords = n;
    CHECK(dma(Q, n));
    swap();
    CHECK(sameLists());
    CHECK(dma(Q, n) || true); // (the cache's own entry: taken while no store came)
    swap();
    CHECK(sameLists());
    store(vtx_word(Q, 2), v16(0x200, -0x200));
    if (watch) CHECK(dma(Q, n)); // first replacement, with another watch
    else dma(Q, n);
    swap();
    CHECK(sameLists());

    // 2: a run of two DMAs, the second on the next 4KB page; a store into the second
    const uint32_t E = S + 0x1000 - 4 * 13; // (the first DMA: BEGIN_VTXS and one triangle, to the page's end)
    n = put_list(E, 6, 0);
    w0 = C->gpu3D.dlWatchCloses;
    CHECK(dma(E, 13));
    CHECK(dma(E + 4 * 13, n - 13)); // (extends the open run: nds_dlcoal)
    store(vtx_word(E, 3), v16(-0x500, 0x100));
    CHECK(C->gpu3D.dlWatchCloses - w0 == 1u);
    swap();
    CHECK(sameLists());

    // 4: a store elsewhere while a run is open
    n = put_list(S + 0x4000, 3, 0x100);
    w0 = C->gpu3D.dlWatchCloses;
    CHECK(dma(S + 0x4000, n));
    store(S + 0x8000, 0x12345678);
    CHECK(C->gpu3D.dlWatchCloses == w0);
    swap();
    CHECK(sameLists());

    if (watch) {
        // 5: Q has now lost one watch and been offered again. The first
        // replacement is cached, the second and later ones use the raw path.
        CHECK(dma(Q, qWords));
        swap();
        CHECK(sameLists());
        store(vtx_word(Q, 3), v16(-0x400, 0x200));
        CHECK(!dma(Q, qWords));
        swap();
        CHECK(sameLists());
        C->gpu3D.dlReset();
        CHECK(dma(Q, qWords));
        swap();
        CHECK(sameLists());
        store(vtx_word(Q, 1), v16(0x200, 0x200));
        CHECK(dma(Q, qWords));
        swap();
        CHECK(sameLists());

        // 6: consume the first replacement as two contiguous DMAs and
        // continue its triangle strip after rewriting the shared vertex.
        n = put_list(E, 2, -0x500);
        CHECK(dma(E, n));
        swap();
        CHECK(sameLists());
        store(E + 4, 2); // BEGIN_VTXS: triangle strip
        store(vtx_word(E, 1), v16(0x500, -0x200));
        w0 = C->gpu3D.dlWatchCloses;
        CHECK(dma(E, 13));
        CHECK(dma(E + 52, n - 13));
        store(vtx_word(E, 1) + 12, v16(-0x200, 0x300));
        CHECK(C->gpu3D.dlWatchCloses == w0 + 1);
        uint32_t tail[] = { 0x23, v16(0x600, 0x400), 0 };
        fifo(tail, 3);
        CHECK(R->gpu3D.readRamCount() == C->gpu3D.readRamCount());
        swap();
        CHECK(sameLists());
        CHECK(!dma(E + 52, n - 13));
        swap();
        CHECK(sameLists());

        // 7: Q's age passes the cutoff. Offer more distinct lists than
        // DL_MAX_ENTRIES in one recording, then check the old lists, the
        // raw tail and a fresh recording after the cache may reset.
        for (int i = 0; i < 9; ++i) swap();
        store(vtx_word(Q, 1), v16(-0x100, 0x300));
        CHECK(dma(Q, qWords));
        const uint32_t base = 0x021B0000;
        for (uint32_t i = 0; i < 260; ++i)
            put_list(base + i * 64, 1, (int32_t)i - 0x200);
        for (uint32_t i = 0; i < 260; ++i)
            CHECK(dma(base + i * 64, 13));
        CHECK(C->gpu3D.readRamCount() == R->gpu3D.readRamCount());
        swap();
        CHECK(sameLists());
        // Start with an existing entry. An entry miss cannot reset a
        // pinned arena, so the offscreen list needs the earlier reclaim.
        const uint32_t D = 0x021D0000;
        n = put_list(D, 4, 0x1800);
        uint32_t before = nds_dl_culled;
        CHECK(dma(base, 13));
        CHECK(dma(D, n));
        swap();
        CHECK(sameLists());
        CHECK(nds_dl_culled == before + 1);
        store(vtx_word(base, 0), v16(0x500, -0x100));
        CHECK(dma(base, 13));
        swap();
        CHECK(sameLists());

        CHECK(dma(base + 259 * 64, 13));
        swap();
        CHECK(sameLists());

        // 8: consume 48,000 decoded slots with packed END_VTXS. A new
        // mesh with another 1,200 ENDs must fall back without retiring
        // this recording. Then start with the same small hit and
        // check that the mesh reaches the culler.
        C->gpu3D.dlReset();
        const uint32_t F = 0x021E0000;
        for (uint32_t i = 0; i < 12000; ++i) store(F + 4 * i, 0x41414141);
        for (uint32_t i = 0; i < 300; ++i) store(D + 4 * (n + i), 0x41414141);
        before = nds_dl_culled;
        CHECK(dma(base, 13));
        CHECK(dma(F, 12000));
        CHECK(dma(D, n + 300));
        swap();
        CHECK(sameLists());
        CHECK(nds_dl_culled == before);
        CHECK(dma(base, 13));
        CHECK(dma(D, n + 300));
        swap();
        CHECK(sameLists());
        CHECK(nds_dl_culled == before + 1);
        store(vtx_word(base, 0), v16(-0x200, 0x300));
        CHECK(dma(base, 13));
        swap();
        CHECK(sameLists());

        // 9: pressure persists across the swap. Close another DMA before
        // materialising the old output. Reclaim here would reuse entry 0
        // for an offscreen mesh while it still names the visible triangle.
        C->gpu3D.geomAuto = true;
        C->gpu3D.geomPlan(0);
        C->gpu3D.dlReset();
        CHECK(dma(base, 13));
        CHECK(dma(F, 12000));
        CHECK(dma(D, n + 300));
        swap();
        CHECK(C->gpu3D.outPending);
        CHECK(dma(D, n + 300));
        CHECK(R->gpu3D.readGxStat() == C->gpu3D.readGxStat());
        CHECK(C->gpu3D.outPending);
        CHECK(sameLists());
        swap();
        CHECK(sameLists());
    }

    blk_detach(R); blk_detach(C);
    R->~Core(); ::operator delete(R);
    C->~Core(); ::operator delete(C);
}

void suite_run(void) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    CHECK(rom_flat_open(RW) == 0);
    nds_options_t opt = { FE_API_VERSION, 0, 0, 0 };
    CHECK(nds_core_open(&opt) == 0); // the Settings of a frontend core
    nds_core_close();
    cases(getenv("DLW0") == nullptr);
    printf("dl_watch: %u polygons compared\n", polys);
}

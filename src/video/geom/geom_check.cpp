/* GEOM=check (and tests/suites/geom): the dual run of the geometry engine. Gpu3D (src/noods/core/gpu/gpu_3d.cpp)
 * forwards every public call (FIFO and register writes, register reads, runCommands, swapBuffers, state load) to the
 * oracle GeomRef (geom_ref.cpp, NooDS's code as it was), runs its own, then compares here:
 *  - after every call: the side effects asked of the machine (schedule/DMA/IRQ/halt/unhalt/invalidate, in order),
 *    every scalar register and latch, the FIFO (size, head, newest entry), the current matrices and both stacks,
 *    the light/material state, the polygon and vertex counts, the vertices the call may have touched and the new
 *    polygons;
 *  - at every swap and state load: everything, both whole vertex and polygon buffers (stale entries included: they
 *    are in the state file) and the whole FIFO;
 *  - every register read: both engines' values.
 * The first difference is printed with the call, the last 16 commands and both values; later ones are counted.
 * Totals are printed at exit ("geomcheck: ..."). */
#ifdef GEOM_CHECK
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include "../../noods/core/gpu/gpu_3d.h"
#include "geom_ref.h"
#include "geom_check.h"

GeomCheckStats geomCheckStats;

static FILE *geomDumpFile;
static bool geomDumpOn;
static uint64_t geomDumpFrom, geomDumpTo;

void Gpu3D::geomRec(uint32_t kind, uint32_t a, uint32_t b) {
    if (!geomDumpOn) return;
    uint32_t w[3] = { kind, a, b };
    fwrite(w, 4, 3, geomDumpFile);
}

void Gpu3D::geomDumpSwap() {
    if (geomDumpOn && geomCheckStats.swaps >= geomDumpTo) {
        fclose(geomDumpFile);
        geomDumpOn = false;
        geomDumpFile = nullptr;
        printf("geomcheck: dump written (swaps %llu-%llu)\n", (unsigned long long)geomDumpFrom, (unsigned long long)geomDumpTo);
    }
    if (!geomDumpFile && geomDumpFrom && geomCheckStats.swaps == geomDumpFrom) {
        const char *spec = getenv("GEOM_DUMP");
        const char *path = strchr(strchr(spec, ':') + 1, ':') + 1;
        geomDumpFile = fopen(path, "wb");
        if (!geomDumpFile) { printf("geomcheck: cannot write %s\n", path); geomDumpFrom = 0; return; }
        uint32_t magic = GEOM_DUMP_MAGIC;
        fwrite(&magic, 4, 1, geomDumpFile);
        saveStateBody(geomDumpFile);
        geomDumpOn = true;
    }
}

static void geomCheckSummary() {
    GeomCheckStats &s = geomCheckStats;
    printf("geomcheck: %llu calls compared, %llu commands, %llu swaps, %llu reads, %llu vertices and %llu polygons "
           "swapped out, %llu vertices submitted; %llu differences\n", (unsigned long long)s.calls, (unsigned long long)s.commands,
           (unsigned long long)s.swaps, (unsigned long long)s.reads, (unsigned long long)s.vertices,
           (unsigned long long)s.polygons, (unsigned long long)s.submitted, (unsigned long long)s.diffs);
    fflush(stdout);
}

int geomCheckSkimLag;

void Gpu3D::geomCheckInit() {
    static bool registered = false;
    // zeroed like the Core that holds Gpu3D (noods_core.cpp callocs it): s, t and the struct padding start at 0
    ref = new (calloc(1, sizeof(GeomRef))) GeomRef();
    const char *spec = getenv("GEOM_DUMP");
    unsigned long long from = 0, n = 0;
    if (spec && sscanf(spec, "%llu:%llu:", &from, &n) == 2 && strchr(spec, ':') && strchr(strchr(spec, ':') + 1, ':')) {
        geomDumpFrom = from; geomDumpTo = from + n;
    }
    if (getenv("GEOM_CHECK_SKIMLAG")) geomCheckSkimLag = atoi(getenv("GEOM_CHECK_SKIMLAG"));
    const char *mr = getenv("GEOM_CHECK_REPORTS");
    if (mr) geomCheckStats.maxReports = (uint32_t)atoi(mr);
    if (!registered && !getenv("GEOM_CHECK_QUIET")) { atexit(geomCheckSummary); registered = true; }
}

void Gpu3D::geomCheckPre() {
    ckInCall = true;
    fx.clear();
    ref->fx.clear();
    uint16_t lo = ref->processCount < ref->vertexCountIn ? ref->processCount : ref->vertexCountIn;
    ckVtxLow = lo > 4 ? lo - 4 : 0;
    ckPolyLow = ref->polygonCountIn;
}

static int geomFirst(const void *a, const void *b, size_t n) {
    const uint8_t *x = (const uint8_t*)a, *y = (const uint8_t*)b;
    for (size_t i = 0; i < n; i++) if (x[i] != y[i]) return (int)i;
    return -1;
}

static bool geomReport(Gpu3D *g, const char *where, const char *field, const void *mine, const void *theirs,
                       size_t n, uint32_t ckCmd[16][3], uint32_t ckCmdPos) {
    int at = geomFirst(mine, theirs, n);
    if (at < 0) return false;
    GeomCheckStats &s = geomCheckStats;
    if (s.diffs++ < (s.maxReports ? s.maxReports : 1)) {
        printf("geomcheck: DIFFERENCE after %s (call %llu, swap %llu): %s byte %d of %u\n", where,
               (unsigned long long)s.calls, (unsigned long long)s.swaps, field, at, (unsigned)n);
        int w0 = (at / 4) * 4;
        printf("  mine  :"); for (int i = w0; i < (int)n && i < w0 + 32; i++) printf(" %02x", ((const uint8_t*)mine)[i]);
        printf("\n  oracle:"); for (int i = w0; i < (int)n && i < w0 + 32; i++) printf(" %02x", ((const uint8_t*)theirs)[i]);
        printf("\n  last commands (oldest first):");
        for (uint32_t i = 0; i < 16; i++) {
            uint32_t *c = ckCmd[(ckCmdPos + i) & 15];
            if (c[0]) printf(" %02x(%08x,%08x)", c[0], c[1], c[2]);
        }
        printf("\n");
        fflush(stdout);
    }
    (void)g;
    return true;
}

#define CK(field) bad |= geomReport(this, where, #field, &(field), &(ref->field), sizeof(field), ckCmd, ckCmdPos)
#define CKN(name, a, b, n) bad |= geomReport(this, where, name, (a), (b), (n), ckCmd, ckCmdPos)

void Gpu3D::geomCompare(const char *where, bool full) {
    geomCheckStats.calls++;
    bool bad = false;
    ckInCall = false;
    // dec05-geom: an open skim has left undone what its end restores (the vertex count and strip counter, the saved
    // vertex and polygon, s and t). By default it is ended here, before every comparison: the recovery then runs at
    // every call boundary the game has and all of it is compared. GEOM_CHECK_SKIMLAG=1: left open (as the emulator
    // runs it) and those fields compared when it has ended
    if (skimPlane && (full || !geomCheckSkimLag)) skimExit();
    bool skim = skimPlane != 0;
    if (ckPend) {
        if ((ckPend & 1) && !(geomFlags & GF_SKIP)) geomCompareLists(where, false);
        if ((ckPend & 2) && !outPending) geomCompareLists(where, true);
        ckPend = 0;
    }
    // side effects, in order
    if (fx.n != ref->fx.n) { uint32_t a = fx.n, b = ref->fx.n; CKN("side effect count", &a, &b, 4); }
    else CKN("side effects", fx.ev, ref->fx.ev, (fx.n < 64 ? fx.n : 64) * 4);
    // geom2 skip mode: what it leaves undone is not compared (the lists, their counts, the strip counter, the clip
    // matrix it computes later); unbuilt out-lists after their replay (geomCompareLists). geom3: while a skipped
    // stretch has run commands its state lags (all but what the game sees at once: the engine state, the FIFO and
    // GXSTAT side, the test results); the matrices are compared when caught up (mtxCatchUp), everything at the swap
    // (the compaction) and after a replay
    bool skip = geomFlags & GF_SKIP;
    bool lag = skip && recNC[recIn] != 0, mlag = lag && mtxOpDone != mtxOpN;
    CK(state); CK(pipeSize); CK(testQueue); CK(matrixQueue); CK(matrixMode);
    CK(gxFifo); CK(gxStat); CK(gxFifoCount); CK(posResult); CK(vecResult);
    if (!mlag) {
    CK(projection); CK(coordinate); CK(direction); CK(texture);
    CK(projectionStack); CK(textureStack);
    // Once skip mode has run, two kinds of dead values may differ until they are next written: the clip matrix (skip
    // mode computes coordinate x projection only when something reads it; compared as it would be read) and the
    // last polygon's size, first vertex and orientation in savedPolygon (addPolygon writes them before any use)
    if (!ckSkipSeen) { CK(clipDirty); CK(clip); }
    else {
        Matrix a = clipDirty ? coordinate * projection : clip;
        Matrix b = ref->clipDirty ? ref->coordinate * ref->projection : ref->clip;
        CKN("clip (as read)", &a, &b, sizeof(a));
    }
    }
    if (!skip) { if (!skim) CK(vertexCountIn); CK(processCount); CK(polygonCountIn); if (!skim) CK(vertexCount); }
    if (!skip && !(geomFlags & GF_CWUNSURE)) CK(clockwise); // (unsure: settled before anything reads it)
    if (!outPending) { CK(vertexCountOut); CK(polygonCountOut); }
    if (!lag) {
    if (!skim) CKN("savedVertex", &savedVertex, &ref->savedVertex, sizeof(savedVertex));
    { _Polygon p = savedPolygon;
      if (ckSkipSeen || skim) { p.size = ref->savedPolygon.size; p.vertices = ref->savedPolygon.vertices; p.clockwise = ref->savedPolygon.clockwise; }
      CKN("savedPolygon", &p, &ref->savedPolygon, sizeof(p)); }
    if (!skim) { CK(s); CK(t); }
    CK(polygonType);
    CK(textureCoordMode); CK(polygonAttr); CK(enabledLights); CK(renderBack); CK(renderFront);
    CK(diffuseColor); CK(ambientColor); CK(specularColor); CK(emissionColor); CK(shininessEnabled);
    CK(lightVector); CK(halfVector); CK(lightColor); CK(viewport); CK(viewportNext);
    if (skip && !(geomFlags & GF_CWUNSURE)) CK(clockwise); // (geom3: the compaction's parity at a skipped swap)
    }
    { uint32_t a = (verticesIn == vertices1) | (polygonsIn == polygons1) << 1 | (verticesOut == vertices1) << 2 |
                   (polygonsOut == polygons1) << 3;
      uint32_t b = (ref->verticesIn == ref->vertices1) | (ref->polygonsIn == ref->polygons1) << 1 |
                   (ref->verticesOut == ref->vertices1) << 2 | (ref->polygonsOut == ref->polygons1) << 3;
      CKN("buffer selection", &a, &b, 4); }
    { uint32_t a = fifo.size(), b = ref->fifo.size(); CKN("fifo size", &a, &b, 4);
      if (a == b && a) {
          Entry e1 = fifoAt(0), e2 = ref->fifo[0]; // (geom3: in skip mode the FIFO is the recording's tail)
          uint32_t x[2] = { e1.command, e1.param }, y[2] = { e2.command, e2.param };
          CKN("fifo head", x, y, 8);
          e1 = fifoAt(a - 1); e2 = ref->fifo[a - 1];
          uint32_t x2[2] = { e1.command, e1.param }, y2[2] = { e2.command, e2.param };
          CKN("fifo tail", x2, y2, 8);
      } }
    if (full) {
        if (!mlag) { CK(coordinateStack); CK(directionStack); }
        if (!lag) CK(shininess);
        if (!ckSkipSeen) {
            CKN("vertices1", vertices1, ref->vertices1, sizeof(vertices1));
            CKN("vertices2", vertices2, ref->vertices2, sizeof(vertices2));
            CKN("polygons1", polygons1, ref->polygons1, sizeof(polygons1));
            CKN("polygons2", polygons2, ref->polygons2, sizeof(polygons2));
        }
        else { // (skip mode left the stale entries of both buffers as they were: the lists within their counts)
            if (!skip) geomCompareLists(where, false);
            if (!outPending) geomCompareLists(where, true);
        }
        uint32_t n = fifo.size() == ref->fifo.size() ? fifo.size() : 0;
        for (uint32_t i = 0; i < n; i++) {
            Entry e1 = fifoAt(i), e2 = ref->fifo[i];
            uint32_t x[2] = { e1.command, e1.param }, y[2] = { e2.command, e2.param };
            CKN("fifo entry", x, y, 8);
        }
    }
    else if (skip) {
        if (!mlag) { CK(coordinateStack); CK(directionStack); }
        if (!lag) CK(shininess);
    }
    else {
        // the slots a call can write: the stack slots (only matrix commands, cheap enough to compare every call),
        // vertices from just below the first unprocessed one, polygons from the count before the call
        CK(coordinateStack); CK(directionStack); CK(shininess);
        uint32_t hi = vertexCountIn > ref->vertexCountIn ? vertexCountIn : ref->vertexCountIn;
        if (!ckSkipSeen) hi = hi + 2 < 6144 ? hi + 2 : 6144; // strip restarts write one slot past the count (but
        // skip mode leaves the stale entries past the count as they were: then compared within it)
        if (skim) hi = vertexCountIn; // (dec05-geom: an open skim has not written the entries past its count yet)
        if (hi > ckVtxLow)
            CKN("verticesIn (touched)", verticesIn + ckVtxLow, ref->verticesIn + ckVtxLow, (hi - ckVtxLow) * sizeof(Vertex));
        uint32_t ph = polygonCountIn > ref->polygonCountIn ? polygonCountIn : ref->polygonCountIn;
        if (ph > ckPolyLow)
            CKN("polygonsIn (new)", polygonsIn + ckPolyLow, ref->polygonsIn + ckPolyLow, (ph - ckPolyLow) * sizeof(_Polygon));
    }
    (void)bad;
}

void Gpu3D::geomCompareLists(const char *where, bool out) {
    // geom2: a list built by a replay (or any list once skip mode has run) against the oracle's, within its counts
    bool bad = false;
    if (out) {
        CK(vertexCountOut); CK(polygonCountOut);
        if (vertexCountOut == ref->vertexCountOut)
            CKN("verticesOut", verticesOut, ref->verticesOut, vertexCountOut * sizeof(Vertex));
        if (polygonCountOut == ref->polygonCountOut)
            CKN("polygonsOut", polygonsOut, ref->polygonsOut, polygonCountOut * sizeof(_Polygon));
    }
    else {
        CK(vertexCountIn); CK(polygonCountIn); CK(processCount); CK(vertexCount);
        if (!(geomFlags & GF_CWUNSURE)) CK(clockwise);
        if (vertexCountIn == ref->vertexCountIn)
            CKN("verticesIn", verticesIn, ref->verticesIn, vertexCountIn * sizeof(Vertex));
        if (polygonCountIn == ref->polygonCountIn)
            CKN("polygonsIn", polygonsIn, ref->polygonsIn, polygonCountIn * sizeof(_Polygon));
    }
    (void)bad;
}

void Gpu3D::geomCompareFifoFrom(uint32_t from, const char *where) {
    bool bad = false;
    uint32_t n = fifo.size() == ref->fifo.size() ? fifo.size() : 0;
    // entries a batch of writes can have added (the ring holds at most 512 between two runCommands)
    for (uint32_t i = from < n ? from : n; i < n; i++) {
        Entry e1 = fifoAt(i), e2 = ref->fifo[i];
        uint32_t x[2] = { e1.command, e1.param }, y[2] = { e2.command, e2.param };
        CKN("fifo entry (run)", x, y, 8);
        if (bad) break;
    }
    (void)bad;
}

void Gpu3D::geomCheckRead(const char *what, uint32_t mine, uint32_t theirs) {
    geomCheckStats.reads++;
    if (mine != theirs) {
        const char *where = what;
        bool bad = false;
        CKN("register read", &mine, &theirs, 4);
        (void)bad;
    }
}
#endif

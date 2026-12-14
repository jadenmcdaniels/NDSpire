/* tools/geom/geomprobe: dec05-geom step 1, the ceiling measurement. Replays a GX call stream dumped by the check build
 * (GEOM_DUMP=FROM:N:PATH, as tools/geombench) through Gpu3D built GEOM_STANDALONE + GEOM_PROBE and writes what the
 * engine did as a flat trace of 32-bit words for tools/geom/geomprobe.py:
 *   (kind, a, b) triples: kind < 0x100 an executed command (a, b: its first two parameter words), 0x200 a polygon's
 *   outcome (a: 0 kept inside, 1 culled, 2 outside one X/Y plane, 3 clipped to nothing, 4 clipped and kept, 6 list
 *   full), 0x201 a vertex dropped (list full), 0x202 a swap, 0x203 the clip matrix the next vertex is transformed
 *   with (followed by its 16 words, as 6 more triples; written when it differs from the last one written), 0x206 the end
 *   of a stretch of GXFIFO words with no other call between them (a: entries pushed so far, b: its words), 0x207 the
 *   entries in the FIFO at the start.
 * Usage: tools/geom/geomprobe.sh DUMP... (builds build/geomprobe/geomprobe, writes build/geomprobe/NAME.tr). */
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <vector>
#include "../../src/noods/core/gpu/gpu_3d.h"
#include "../../src/video/geom/geom_check.h"
#include "../../src/noods/core/settings.h"

int Settings::highRes3D = 0;

static std::vector<uint32_t> tr;
static int32_t lastClip[16];
static bool haveClip;

void geomProbe(uint32_t kind, uint32_t a, uint32_t b) { tr.push_back(kind); tr.push_back(a); tr.push_back(b); }
void geomProbeClip(const int32_t *clip) {
    if (haveClip && !memcmp(lastClip, clip, sizeof lastClip)) return;
    memcpy(lastClip, clip, sizeof lastClip);
    haveClip = true;
    tr.push_back(0x203); tr.push_back(0); tr.push_back(0);
    for (int i = 0; i < 16; i++) tr.push_back((uint32_t)clip[i]);
    tr.push_back(0); tr.push_back(0);
}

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

int main(int argc, char **argv) {
    if (argc != 3) { printf("usage: geomprobe DUMP TRACE\n"); return 2; }
    Gpu3D *g = new (calloc(1, sizeof(Gpu3D))) Gpu3D(nullptr);
    g->skimArm = 0; // (the probe measures what full execution does)
    FILE *f = fopen(argv[1], "rb");
    if (!f) { printf("cannot open %s\n", argv[1]); return 1; }
    uint32_t magic = 0;
    if (fread(&magic, 4, 1, f) != 1 || magic != GEOM_DUMP_MAGIC) { printf("%s: not a geometry dump\n", argv[1]); return 1; }
    g->loadState(f);
    std::vector<uint32_t> recs;
    static uint32_t buf[4098];
    size_t got;
    while ((got = fread(buf, 4, 4098, f)) > 0) recs.insert(recs.end(), buf, buf + got);
    fclose(f);
    size_t n = recs.size() / 3, swaps = 0, words = 0;
    uint64_t readBad = 0;
    // the stretches: a maximal run of GXFIFO words with no other call between them (one DMA chunk, or CPU stores in a
    // row); 0x206 at its end: a = the FIFO entries pushed since the trace's start, b = its words. 0x207: the entries
    // already in the FIFO at the start
    uint32_t pushed = 0, run = 0;
    geomProbe(0x207, g->fifoSize(), 0);
    for (size_t i = 0; i < n; i++) {
        uint32_t k = recs[i * 3], a = recs[i * 3 + 1], b = recs[i * 3 + 2], v = b;
        if (k != GREC_GXFIFO && run) { geomProbe(0x206, pushed, run); run = 0; }
        switch (k) {
            case GREC_GXFIFO: { uint32_t s0 = g->fifoSize(); g->writeGxFifo(a, b); pushed += g->fifoSize() - s0; run++; words++; break; }
            case GREC_GXSTAT: g->writeGxStat(a, b); break;
            case GREC_RUN: g->runCommands(); break;
            case GREC_SWAP: g->swapBuffers(); swaps++; break;
            case GREC_RD_GXSTAT: v = g->readGxStat(); break;
            case GREC_RD_POS: v = g->readPosResult(a); break;
            case GREC_RD_VEC: v = g->readVecResult(a); break;
            case GREC_RD_RAMCOUNT: v = g->readRamCount(); break;
            case GREC_RD_CLIPMTX: v = g->readClipMtxResult(a); break;
            case GREC_RD_VECMTX: v = g->readVecMtxResult(a); break;
            default: { uint32_t s0 = g->fifoSize(); writePort(*g, k & 0xFF, a, b); pushed += g->fifoSize() - s0; words++; break; }
        }
        if (v != b) readBad++;
    }
    if (run) geomProbe(0x206, pushed, run);
    FILE *o = fopen(argv[2], "wb");
    if (!o) { printf("cannot write %s\n", argv[2]); return 1; }
    fwrite(tr.data(), 4, tr.size(), o);
    fclose(o);
    printf("%s: %zu calls, %zu swaps, %zu FIFO words, %llu reads differ from the dump, %zu trace words\n", argv[1], n, swaps,
           words, (unsigned long long)readBad, tr.size());
    return readBad ? 1 : 0;
}

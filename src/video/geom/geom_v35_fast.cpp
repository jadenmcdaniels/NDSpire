#ifdef V35_LIVE
#include "../../noods/core/gpu/gpu_3d.h"
#include "geom_v35_fast.h"
#include <string.h>

extern "C" {
extern uint32_t nds_dl_culled, nds_dl_cchunks;
}

#ifdef __arm__
#define V35_FAST_ATTR __attribute__((noinline, section(".palext")))
#else
#define V35_FAST_ATTR __attribute__((noinline))
#endif

static inline uint32_t round4_35(uint32_t a) { return (a + 3u) & ~3u; }
static inline bool geomKnown35(uint32_t c, uint32_t pc) { return pc != 0 || c == 0x11 || c == 0x15 || c == 0x41; }

V35_FAST_ATTR void Gpu3D::replayPrefixFast35(const void *ap, uint8_t ws, Vertex *vertDst, _Polygon *polyDst) {
    if (!ap) return;
    const Fast35Args &a = *static_cast<const Fast35Args *>(ap);
    Snap &keepSnap = reinterpret_cast<Snap *>(a.snapScratch)[0];
    Snap &initSnap = reinterpret_cast<Snap *>(a.snapScratch)[1];
    snapTake(keepSnap);
    Vertex *keepVertIn = verticesIn;
    _Polygon *keepPolyIn = polygonsIn, *keepPolyOut = polygonsOut;
    uint32_t keepState = state;
    uint8_t keepFlags = geomFlags, keepArm = skimArm, keepPlane = skimPlane;
    uint32_t keepCulled = nds_dl_culled, keepCChunks = nds_dl_cchunks;

    // Map live35 witness file code (1..96) back to live dlEntries index when dlReset() has not occurred.
    uint16_t dlOf[97];
    memset(dlOf, 0, sizeof dlOf);
    if (a.bankOk) {
        uint32_t lim = dlN < 256u ? dlN : 256u;
        for (uint32_t d = 0; d < lim; d++) {
            uint32_t code = a.slots[d];
            if (code && code <= 96u) dlOf[code] = (uint16_t)(d + 1u);
        }
    }

    memcpy(&initSnap, a.initState, 388);
    memcpy((uint8_t *)&initSnap + 388, (const uint8_t *)&keepSnap + 388, 4548 - 388);
    memcpy(&initSnap.gxStat, a.initState + 388, 476);
    snapRestore(initSnap);
    gxStat = a.vstat;
    geomFlags = 0;
    skimArm = 0;
    skimPlane = 0;
    verticesIn = vertDst;
    polygonsIn = polyDst;
    polygonsOut = keepPolyIn;

    uint32_t tmpW[16];
    const uint8_t beginCmd = 0x40;
    const uint16_t *r = a.offset;
    uint32_t cDone = 0;
    while (cDone < a.vn) {
        const Fast35Block b = a.blocks[*r++];
        uint32_t np = *r++;
        const uint8_t *bc = b.start;
        const uint32_t *bw = reinterpret_cast<const uint32_t *>(bc + round4_35(b.n));
        uint32_t pi = 0, wIdx = 0;
        uint32_t nextPatch = np ? r[0] : ~0u;
        for (uint32_t ci = 0; ci < b.n; ci++) {
            uint32_t cmd = bc[ci];
            uint32_t pc = paramCounts[cmd];
            uint32_t nw = pc > 1 ? pc : 1;
            if (__builtin_expect(cmd == REC_CMD_DL_REF, 0)) {
                uint32_t word = bw[wIdx];
                if (wIdx == nextPatch) {
                    word = r[pi * 3 + 1] | ((uint32_t)r[pi * 3 + 2] << 16);
                    pi++;
                    nextPatch = pi < np ? r[pi * 3] : ~0u;
                }
                uint32_t code = word & ~DL_REF_TAG;
                uint32_t dlSlot = code <= 96u ? dlOf[code] : 0;
                if (dlSlot) {
                    bool breaks = false;
                    for (uint32_t k = ci + 1; k < b.n; k++) {
                        uint8_t nc = bc[k];
                        if (nc == 0x40 || nc == 0x50) { breaks = true; break; }
                        if (nc - 0x23u < 6u || nc == REC_CMD_DL_REF) break;
                    }
                    replayDlRef(dlSlot - 1u, REPLAY_IN, breaks ? &beginCmd : nullptr,
                                breaks ? &beginCmd + 1 : nullptr, nullptr);
                } else {
                    const Fast35Witness wit = a.files[code - 1u];
                    replayDlRange(wit.at, 0, wit.n,
                                  reinterpret_cast<const uint32_t *>(wit.at + round4_35(wit.n)), wit.n);
                }
            } else {
                const uint32_t *wp = bw + wIdx;
                if (__builtin_expect(nextPatch < wIdx + nw, 0)) {
                    for (uint32_t k = 0; k < nw; k++) {
                        if (wIdx + k == nextPatch) {
                            tmpW[k] = r[pi * 3 + 1] | ((uint32_t)r[pi * 3 + 2] << 16);
                            pi++;
                            nextPatch = pi < np ? r[pi * 3] : ~0u;
                        } else {
                            tmpW[k] = bw[wIdx + k];
                        }
                    }
                    wp = tmpW;
                }
                if (geomKnown35(cmd, pc)) {
                    uint32_t p0 = wp[0];
                    switch (cmd) {
                        case 0x10: matrixMode = p0 & 3; break;
                        case 0x11: mtxPushCmd(); break;
                        case 0x12: mtxPopCmd(p0); break;
                        case 0x13: mtxStoreCmd(p0); break;
                        case 0x14: mtxRestoreCmd(p0); break;
                        case 0x15: mtxIdentityCmd(); break;
                        case 0x20: savedVertex.color = rgb5ToRgb6(p0); break;
                        case 0x21: normalCmd(p0); break;
                        case 0x22: texCoordCmd(p0); break;
                        case 0x23:
                            savedVertex.x = (int16_t)(wp[0] >> 0);
                            savedVertex.y = (int16_t)(wp[0] >> 16);
                            savedVertex.z = (int16_t)(wp[1]);
                            addVertex();
                            break;
                        case 0x24:
                            savedVertex.x = (int16_t)((p0 & 0x000003FF) << 6);
                            savedVertex.y = (int16_t)((p0 & 0x000FFC00) >> 4);
                            savedVertex.z = (int16_t)((p0 & 0x3FF00000) >> 14);
                            addVertex();
                            break;
                        case 0x25:
                            savedVertex.x = (int16_t)(p0 >> 0);
                            savedVertex.y = (int16_t)(p0 >> 16);
                            addVertex();
                            break;
                        case 0x26:
                            savedVertex.x = (int16_t)(p0 >> 0);
                            savedVertex.z = (int16_t)(p0 >> 16);
                            addVertex();
                            break;
                        case 0x27:
                            savedVertex.y = (int16_t)(p0 >> 0);
                            savedVertex.z = (int16_t)(p0 >> 16);
                            addVertex();
                            break;
                        case 0x28: vtxDiffCmd(p0); break;
                        case 0x29: polygonAttr = p0; break;
                        case 0x2B: savedPolygon.paletteAddr = p0 & 0x00001FFF; break;
                        case 0x40: beginVtxsCmd(p0); break;
                        case 0x41: break;
                        default: execCommandSlow(cmd, p0, wp); break;
                    }
                }
            }
            wIdx += nw;
        }
        r += np * 3;
        cDone += b.n;
    }

    for (uint32_t i = 0; i < a.vpre; i++) polyDst[i].wShift = (int8_t)ws;
    verticesIn = keepVertIn;
    polygonsIn = keepPolyIn;
    polygonsOut = keepPolyOut;
    snapRestore(keepSnap);
    state = keepState;
    geomFlags = keepFlags;
    skimArm = keepArm;
    skimPlane = keepPlane;
    nds_dl_culled = keepCulled;
    nds_dl_cchunks = keepCChunks;
}
#endif

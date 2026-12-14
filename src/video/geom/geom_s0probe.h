// dec06-geom stage 0 (notes/dec06-geom.md): where the build's work goes, by GX command and by what becomes of it.
// Built only with GEOMS0=1 (make pc GEOMS0=1: -DGEOM_S0PROBE, under build/s0probe); every hook is empty in every
// other build. It counts, it changes nothing: tables at exit on stderr (and in $S0P_OUT when set).
//   - the commands the build executes (replays in and out; the eager runCommands apart), by command byte;
//   - every executed vertex's fate: in a drawn polygon (kept whole or clipped and kept) or in none, and why not
//     (its polygon(s) culled by winding, beyond one X/Y plane, clipped to nothing, the list full);
//   - each lit NORMAL (lightOf / lightOfSpec ran) and each transformed TEXCOORD: used by a vertex of a drawn polygon
//     or by none;
//   - each matrix command: read before it is replaced (by a vertex, a test, a CLIPMTX / VECMTX read, a push or store,
//     a lit normal, a transformed texture coordinate) or never ("dead"), and the clip matrix's rebuilds.
#pragma once
#include <cstdint>

#ifdef GEOM_S0PROBE
class Gpu3D;
struct S0Probe {
    static void ev(Gpu3D *g, uint32_t kind, uint32_t a, uint32_t b); // GEOM_PROBE_EV's events (commands, outcomes)
    static void vertex(Gpu3D *g);                // addVertex, before the transform (GEOM_PROBE_CLIP's place)
    static void clipRebuild(Gpu3D *g, int site); // 0 addVertex, 1 BOX_TEST, 2 POS_TEST, 3 CLIPMTX read, 4 replay
    static void replay(Gpu3D *g, int how, bool begin);
    static void catchUp(Gpu3D *g, bool begin);   // mtxCatchUp (skip mode's matrices brought up for a test or read)
    static void mtxRead(Gpu3D *g, int which);    // 0 CLIPMTX, 1 VECMTX read
    static void drop(Gpu3D *g, uint32_t arm);    // a separate polygon dropped (not culled): skimArm at the drop
    static void skimEnd(Gpu3D *g, uint32_t code, uint32_t cmd, uint32_t polys, uint32_t exec); // skimStream's end
};
#define S0P(x) x
#else
#define S0P(x) ((void)0)
#endif

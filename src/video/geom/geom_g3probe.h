// dec05-geom3 stage 0 (notes/dec05-geom3.md): the probe that sizes "lists that did not change are not read again"
// and "off-screen runs rejected by their box". Built only with GEOMPROBE=1 (make pc GEOMPROBE=1: -DGEOM3_PROBE,
// under build/g3probe); every hook below is empty in every other build. It observes, it changes nothing a game can
// see (with G3P_WATCH=1 it makes the pages it watches write-slow, as code pages are: time only).
#pragma once
#include <cstdint>

#ifdef GEOM3_PROBE
class Core;
class Gpu3D;
class Memory;
struct G3Probe {
    static void dmaBegin(Core *core, uint32_t src, const uint32_t *p, uint32_t k);
    static void dmaEnd(Core *core);
    static void cpuWord(Gpu3D *g, uint32_t v);
    static void swap(Gpu3D *g);
    static void recStart(Gpu3D *g, uint32_t slot);
    static void replayBegin(Gpu3D *g, uint32_t slot, int how);
    static void replayCmd(Gpu3D *g, uint32_t i, const uint32_t *w);
    static void replayEnd(Gpu3D *g);
    static void skimmed(Gpu3D *g, uint32_t i0, uint32_t i1);
    static void testUpTo(Gpu3D *g, uint32_t i);
};
extern bool g3p_store_on;
void g3p_store(Memory *m, bool arm7, uint32_t address, int size, uint32_t value, const uint8_t *data);
#define G3P(x) x
#else
#define G3P(x) ((void)0)
#endif

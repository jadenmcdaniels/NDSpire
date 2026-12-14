/* The geometry engine's side effects on the rest of the machine, as a log (GEOM=check and the geom suite): the
 * oracle (geom_ref.cpp) only logs them; Gpu3D performs them and, in the check build, logs them too, so the dual
 * run compares what each engine asked of the scheduler, the DMA, the interrupt controller and the CPU. */
#pragma once
#include <cstdint>

enum { GFX_SCHED = 1, GFX_DMA, GFX_IRQ, GFX_HALT, GFX_UNHALT, GFX_INVAL };

struct GeomFx {
    uint32_t n = 0;
    uint32_t ev[64];
    void add(uint32_t code, uint32_t arg) { if (n < 64) ev[n] = (code << 24) | (arg & 0xFFFFFF); n++; }
    void clear() { n = 0; }
};

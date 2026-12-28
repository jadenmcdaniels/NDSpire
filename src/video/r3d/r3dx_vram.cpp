// r3dx_vram.cpp (EXP-0118): the renderer's calls into the fast rasteriser, with what r3dx_texgen.c asks the memory: where
// its VRAM banks are and how often each was mapped anew. Here and not in Gpu3DRenderer::syncR3d, which is inlined in
// functions of the profile's link order: those keep their size, and what lies behind them its place.
#include "../../noods/core/core.h"
#include "r3df.h"

#pragma GCC diagnostic ignored "-Winvalid-offsetof"
#if defined(__arm__)
#define VR_FN __attribute__((noinline, section(".palext")))
#else
#define VR_FN __attribute__((noinline))
#endif

extern "C" { uint32_t nds_vram_gen[9]; } // (r3dx_vram.h; Memory::writeVramCnt counts)

struct R3dxVram {
    // c is a Gpu3DRenderer's member (its only callers pass their own)
    static void of(const r3d_ctx *c) {
        const Gpu3DRenderer *const r = (const Gpu3DRenderer *)((const char *)c - offsetof(Gpu3DRenderer, r3d));
        r3df_vram.banks = r->core->memory.vramBanks();
        r3df_vram.gen = nds_vram_gen;
    }
};

extern "C" VR_FN int r3dx_frame(const r3d_ctx *c, int polyCount, int firstLine) {
    const struct r3df_vram prev = r3df_vram;
    R3dxVram::of(c);
    const int r = r3df_frame(c, polyCount, firstLine);
    r3df_vram = prev;
    return r;
}

extern "C" VR_FN int r3dx_same_textures(const r3d_ctx *c) {
    const struct r3df_vram prev = r3df_vram;
    R3dxVram::of(c);
    const int r = r3df_same_textures_now(c);
    r3df_vram = prev;
    return r;
}

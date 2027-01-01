// The device side of the NitroSDK templates (jit_tpl_arm.S, EXP-0117): the addresses they hold, and the words they send to
// the GXFIFO. Empty but on the ARM builds. All in .coldend, after the code whose place in the link is fixed.
#include <cstddef>
#include "core/core.h"
extern "C" {
#include "../cpu/interp.h"
#include "jit_int.h"
#include "../cpu/irq_memo.h"
#include "jit_tpl.h"
uint32_t jit_tpl_addr(interp_cpu_t *st, uint32_t k);
int jit_tpl_guard(interp_cpu_t *st, uint32_t *v);
uint32_t jit_tpl_gxsend(interp_cpu_t *st, const uint32_t *p, uint32_t bytes, uint32_t guest);
uint32_t jit_tpl_gxsend_arm(interp_cpu_t *st, const uint32_t *p, uint32_t bytes, uint32_t guest);
void jit_tpl_gxsend_slow(interp_cpu_t *st, uint32_t w);
}
#ifdef __arm__
#define TPL_FN __attribute__((noinline, section(".coldend")))
extern "C" void tpl_dma_cnt(void *dma, int channel, uint32_t mask, uint32_t value) __asm__("_ZN3Dma11writeDmaCntEijj");

struct JitTplDev {
    static uint32_t *sad(Dma &d)
    {
        static_assert(offsetof(Dma, dmaDad) == offsetof(Dma, dmaSad) + 16, "jit_tpl_arm.S dma_a: DAD 16 bytes after SAD");
        return d.dmaSad;
    }
    static uint32_t *stat(Gpu3D &g) { return &g.gxStat; }
    static bool partial(Gpu3D &g) { return g.gxFifo || g.gxFifoCount; }   // (tests: a command has words to come)
    static constexpr uint32_t gstate_off()
    {
#if !defined(GEOM_CHECK) && !defined(G3PROBE)
        static_assert(offsetof(interp_cpu_t, core) == 140, "gxsend_arm st->core");
        static_assert(offsetof(Gpu3D, gxFifo) == offsetof(Gpu3D, state) + 4, "gxsend_arm gxFifo");
        static_assert(offsetof(Gpu3D, gxStat) == offsetof(Gpu3D, state) + 8, "gxsend_arm gxStat");
        static_assert(offsetof(Gpu3D, gxFifoCount) == offsetof(Gpu3D, state) + 12, "gxsend_arm gxFifoCount");
        static_assert(offsetof(Gpu3D, geomFlags) == offsetof(Gpu3D, state) + 13, "gxsend_arm geomFlags");
        static_assert(offsetof(Gpu3D, fifo) + offsetof(GxRing, buf) == offsetof(Gpu3D, state) + 16, "gxsend_arm fifo.buf");
        static_assert(offsetof(Gpu3D, fifo) + offsetof(GxRing, cap) == offsetof(Gpu3D, state) + 20, "gxsend_arm fifo.cap");
        static_assert(offsetof(Gpu3D, fifo) + offsetof(GxRing, head) == offsetof(Gpu3D, state) + 24, "gxsend_arm fifo.head");
        static_assert(offsetof(Gpu3D, fifo) + offsetof(GxRing, count) == offsetof(Gpu3D, state) + 28, "gxsend_arm fifo.count");
        static_assert(offsetof(Gpu3D, pipeSize) == offsetof(Gpu3D, state) + 32, "gxsend_arm pipeSize");
        static_assert(offsetof(Gpu3D, gxFast) == offsetof(Gpu3D, state) - 136, "gxsend_arm gxFast");
        static_assert(offsetof(Gpu3D, gxPending) == offsetof(Gpu3D, state) - 135, "gxsend_arm gxPending");
        static_assert(offsetof(Gpu3D, gxqOpen) == offsetof(Gpu3D, state) - 134, "gxsend_arm gxqOpen");
        static_assert(sizeof(Entry) == 8 && offsetof(Entry, command) == 0 && offsetof(Entry, param) == 4, "gxsend_arm Entry");
        static_assert(offsetof(Core, gpu3D) + offsetof(Gpu3D, state) == 0x000F1788u, "gxsend_arm Core::gpu3D.state");
#endif
        return 0;
    }
};
extern "C" const uint32_t jit_tpl_zero[];
extern "C" TPL_FN void jit_tpl_gxsend_slow(interp_cpu_t *st, uint32_t w)
{
    enum { PASS = 7, STORE = 3 };
    Core &c = *(Core *) st->core;
    Gpu3D &g = c.gpu3D;
    uint32_t lim = st->jit_lim;
    int32_t bud = (int32_t) st->jit_budget;
    c.globalCycles = lim - (uint32_t) bud + STORE - 1u;
#ifdef GEOM_CHECK
    g.writeGxFifo(0xFFFFFFFFu, w);
#else
    if (g.skipping()) g.writeGxFifo32(w); else g.writeGxFifo(0xFFFFFFFFu, w);
#endif
    uint32_t nlim = *st->ev < st->dl ? *st->ev : st->dl;
    st->jit_budget = bud + (int32_t) (nlim - lim) - PASS;
    st->jit_lim = nlim;
}
extern "C" TPL_FN uint32_t jit_tpl_addr(interp_cpu_t *st, uint32_t k)
{
    Core &c = *(Core *) st->core;
    const void *p = 0;
    switch (k) {
    case TK_MEMO_GEN: p = &nds_memo_gen; break;
    case TK_GUARD: p = (const void *) jit_tpl_guard; break;
    case TK_GXPENDING: p = c.gpu3D.gxFast ? (const void *) &c.gpu3D.gxPending : (const void *) jit_tpl_zero; break;
    case TK_GXQOPEN: p = &c.gpu3D.gxqOpen; break;
    case TK_GXSTAT: p = c.gpu3D.gxFast ? (const void *) JitTplDev::stat(c.gpu3D) : (const void *) jit_tpl_zero; break;
    case TK_DMASAD: p = JitTplDev::sad(c.dma[0]); break;
    case TK_DMA: p = &c.dma[0]; break;
    case TK_DMACNT: p = (const void *) tpl_dma_cnt; break;
    case TK_OAM: p = c.memory.oam; break;
    case TK_OAMGEN: p = c.memory.oamGen; break;
    case TK_G2DDUE: p = &c.memory.g2dDue; break;
#if !defined(GEOM_CHECK) && !defined(G3PROBE)
    case TK_GXSEND: (void) JitTplDev::gstate_off(); p = (const void *) jit_tpl_gxsend_arm; break;
#else
    case TK_GXSEND: p = (const void *) jit_tpl_gxsend; break;
#endif
    case TK_IRQ_CHECK: p = (const void *) interp_g_irq_check; break;
    case TK_W_IME: case TK_W_IE: case TK_W_IF: {
        uint32_t f[3];
        jit_sdk_fns(&f[0], &f[1], &f[2]);
        return f[k - TK_W_IME];
    }
    }
    return (uint32_t) (uintptr_t) p;
}

#if defined(GEOM_CHECK) || defined(G3PROBE)
extern "C" TPL_FN uint32_t jit_tpl_gxsend(interp_cpu_t *st, const uint32_t *p, uint32_t bytes, uint32_t guest)
{
    uint32_t n = (bytes + 3u) >> 2, page = (0x4000u - (guest & 0x3FFFu)) >> 2;
    if (n > page) n = page;
    const uint32_t *q = p, *end = p + n;
    uint32_t w;
    do {
        w = *q++;
        jit_tpl_gxsend_slow(st, w);
    } while (q != end && (int32_t) st->jit_budget >= 0);
    st->r[2] = w;
    return (uint32_t) (q - p);
}
#endif

#if !defined(_TINSPIRE) && !defined(NDS_TNS_PARITY)
// tests (suite jit_tpl): OAM's change counts, whether a 2D line is due, the FIFO's batch and stage, the events (a hash of
// each one's task and time). With `back` the time goes back to 0 first (the run's start: what it scheduled lies ahead);
// open 1: the stage, given its first words by blk_test_gxq, is the engine's (it delivers them before anything else)
extern "C" uint32_t jit_tpl_test_open(void *core, int how, uint32_t words)
{
    Gpu3D &g = ((Core *) core)->gpu3D;
    if (how == 1) { g.gxqOpen = 1; return 1; }
    if (how == 3) {                                            // the V-blank's swap, when the words asked for one
        if (!g.shouldSwap()) return 0;
        if (g.geomLazy == 1) g.geomLazy = 0;                   // (it draws until 2 is asked for: not its own choice)
        g.swapBuffers();
        return 1;
    }
    for (int i = 0; how == 2 && i < 64 && JitTplDev::partial(g); i++) g.writeGxFifo(0xFFFFFFFFu, 0);   // (a command left open)
    g.geomLazy = 2;                                            // 2: the engine records, its stage open with NOPs in it; 0: no more
    g.setSkip(how == 2);
    if (how == 2) g.writeGxFifo32(0);
    if (how == 2 && g.gxqOpen) for (uint32_t i = 0; i < words; i++) *(*g.gxqP)++ = 0;
    return g.gxqOpen + 2u * g.skipping();
}
extern "C" void jit_tpl_test_dev(void *core, uint32_t *o, int back)
{
    Core &c = *(Core *) core;
    if (back) c.globalCycles = 0;
    o[0] = c.memory.oamGen[0]; o[1] = c.memory.oamGen[1]; o[2] = c.memory.g2dDue;
    o[3] = c.gpu3D.gxPending; o[4] = c.gpu3D.gxqOpen; o[5] = (uint32_t) c.events.size(); o[6] = o[7] = 0;
    for (uint32_t i = 0; i < c.events.size(); i++) {
        o[6] = (o[6] + c.events[i].cycles) * 0x9E3779B1u;
        o[7] = (o[7] + (uint32_t) c.events[i].task) * 0x9E3779B1u;
    }
}
#endif
#endif

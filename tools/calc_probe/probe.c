/* calc_probe.tns: the Ndless platform for probe_core. Writes nds4nspire_probe.txt.tns next to itself.
 * Platform bits adapted from pocketsnes-files/frontend/platform_nspire.cpp (timer 64-128, cache helpers,
 * MMU walk 129-165, DMA 177-335). Read-only use of CP15 and the MMU tables; no page-table writes, no SRAM
 * access: every address handed to the DMA controller is checked against 0xA4000000-0xA4007FFF. */
#include <os.h>
#include <libndls.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "probe_core.h"

#define REG(a) (*(volatile uint32_t *) (a))
#define T1(off) REG(0x900C0000 + (off))
#define SRAM_LO 0xA4000000u
#define SRAM_HI 0xA4007FFFu
/* True if [a, a+n) overlaps the forbidden on-chip SRAM range. */
static int in_forbidden(uint32_t a, uint32_t n) { return a <= SRAM_HI && a + n - 1 >= SRAM_LO; }

static uint32_t saved_load, saved_control, saved_speed;
static void timer_start(void)
{
    saved_load = T1(0x00); saved_control = T1(0x08); saved_speed = T1(0x80);
    T1(0x08) = 0; T1(0x80) = 0xA; T1(0x00) = 0xFFFFFFFF; T1(0x08) = 0x82;
}
static void timer_stop(void)
{
    T1(0x08) = 0; T1(0x80) = saved_speed; T1(0x00) = saved_load; T1(0x08) = saved_control;
}
static uint32_t p_ticks(void *u) { (void) u; return ~T1(0x04); }

static uint32_t measure_mhz(void)
{
    uint32_t first = T1(0x04), mhz = 0;
    for (int i = 0; i < 4000000 && T1(0x04) == first; i++) ;
    if (T1(0x04) != first) {
        uint32_t loops = 4000000, cpsr, off;
        __asm__ volatile ("mrs %0, cpsr\n\torr %1, %0, #0xC0\n\tmsr cpsr_c, %1" : "=r" (cpsr), "=r" (off) : : "memory");
        uint32_t start = ~T1(0x04);
        __asm__ volatile ("1: subs %0, %0, #1\n\tbne 1b" : "+r" (loops) : : "cc");
        uint32_t elapsed = ~T1(0x04) - start;
        __asm__ volatile ("msr cpsr_c, %0" : : "r" (cpsr) : "memory");
        if (elapsed) mhz = (uint32_t) ((16000000ull * 32768 + elapsed * 500000ull) / elapsed / 1000000);
    }
    return mhz;
}

static void *p_alloc(void *u, uint32_t n) { (void) u; return malloc(n); }
static void p_release(void *u, void *p) { (void) u; free(p); }
static void p_scan(void *u) { (void) u; touchpad_report_t rep; touchpad_scan(&rep); }
static int p_size(void *u, uint32_t *w, uint32_t *h)
{
    (void) u;
    touchpad_info_t *i = touchpad_getinfo();
    if (!i) return 0;
    *w = i->width; *h = i->height;
    return 1;
}

/* ---- DMA: copy between two normal-memory buffers (never the LCD buffer), channel 1, polled ---- */
#define DMA_BASE 0xBC000000u
#define DMA_REG(o) (*(volatile uint32_t *) (DMA_BASE + (o)))
#define DMA_CH(o)  DMA_REG(0x100 + 1 * 0x20 + (o))
#define DMA_CONTROL ((1u << 1) | (1u << 2) | (2u << 8) | (2u << 11) | (2u << 16))   /* 32-bit, AHB1, 8-word bursts */

static uint32_t mmu_lookup(uint32_t va)
{
    uint32_t ttb;
    __asm__ volatile ("mrc p15, 0, %0, c2, c0, 0" : "=r" (ttb));
    const uint32_t *table = (const uint32_t *) (ttb & 0xFFFFC000);
    uint32_t d1 = table[va >> 20];
    switch (d1 & 3) {
    case 2: return (d1 & 0xFFF00000) | (va & 0xFFFFF);
    case 0: return 0xFFFFFFFF;
    }
    uint32_t pt = (d1 & 3) == 1 ? (d1 & 0xFFFFFC00) : (d1 & 0xFFFFF000);
    uint32_t pts = table[pt >> 20];
    if ((pts & 3) != 2 || (pts & 0xFFF00000) != (pt & 0xFFF00000)) return 0xFFFFFFFE;
    uint32_t d2 = (d1 & 3) == 1 ? ((const uint32_t *) pt)[(va >> 12) & 0xFF] : ((const uint32_t *) pt)[(va >> 10) & 0x3FF];
    switch (d2 & 3) {
    case 1: return (d2 & 0xFFFF0000) | (va & 0xFFFF);
    case 2: return (d2 & 0xFFFFF000) | (va & 0xFFF);
    case 3: return (d2 & 0xFFFFFC00) | (va & 0x3FF);
    }
    return 0xFFFFFFFF;
}
static uint32_t physical_contiguous(const void *p, uint32_t size)
{
    uint32_t va = (uint32_t) p, pa = mmu_lookup(va);
    if (pa >= 0xFFFFFFFE) return 0;
    for (uint32_t o = 1024; o < size; o += 1024)
        if (mmu_lookup(va + o) != pa + o) return 0;
    return pa;
}
static void cache_op(const void *start, uint32_t size, int invalidate)
{
    uint32_t a = (uint32_t) start & ~31u, end = (uint32_t) start + size;
    for (; a < end; a += 32) {
        if (invalidate) __asm__ volatile ("mcr p15, 0, %0, c7, c14, 1" : : "r" (a));   /* clean + invalidate */
        else __asm__ volatile ("mcr p15, 0, %0, c7, c10, 1" : : "r" (a));              /* clean */
    }
    __asm__ volatile ("mcr p15, 0, %0, c7, c10, 4" : : "r" (0));
}
static int dma_state;   /* 0 untried, 1 ready, -1 unusable */
static uint32_t dma_saved_config;
static int p_dma(void *u, void *dst, const void *src, uint32_t n)
{
    (void) u;
    if (dma_state < 0) return 0;
    uint32_t sp = physical_contiguous(src, n), dp = physical_contiguous(dst, n);
    if (!sp || !dp || in_forbidden(sp, n) || in_forbidden(dp, n) || in_forbidden((uint32_t) src, n) || in_forbidden((uint32_t) dst, n)) return 0;
    if (!dma_state) {
        if (mmu_lookup(DMA_BASE) != DMA_BASE) { dma_state = -1; return 0; }
        dma_saved_config = DMA_REG(0x24);
        if ((dma_saved_config & 6) || (DMA_CH(0x00) & 1)) { dma_state = -1; return 0; }
        DMA_REG(0x24) = dma_saved_config | 1;
        dma_state = 1;
    }
    cache_op(src, n, 0);
    cache_op(dst, n, 1);
    DMA_REG(0x08) = 1u << 1;            /* clear TC */
    DMA_REG(0x10) = 0x10001u << 1;      /* clear error/abort */
    DMA_CH(0x04) = 7;
    DMA_CH(0x08) = sp; DMA_CH(0x0C) = dp; DMA_CH(0x10) = 0; DMA_CH(0x14) = n / 4;
    DMA_CH(0x00) = DMA_CONTROL | 1;
    for (int polls = 0; DMA_CH(0x00) & 1; polls++)
        if (polls == 4000000) { DMA_CH(0x00) |= 1u << 15; dma_state = -1; return 0; }
    if (DMA_REG(0x18) & (0x10001u << 1)) { dma_state = -1; return 0; }
    return 1;
}

int main(void)
{
    static probe_results_t r;
    static char text[2048];
    probe_platform_t p;
    memset(&p, 0, sizeof p);
    p.ticks = p_ticks; p.alloc = p_alloc; p.release = p_release; p.touch_scan = p_scan; p.touch_size = p_size;
    p.dma_copy = p_dma;
    p.cx2 = is_cx2 ? 1 : 0;
    p.lcd = (uint32_t) lcd_type();
    p.read_path = "nds4nspire_probe_read.bin.tns";
    p.scratch_path = "nds4nspire_probe_scratch.tmp.tns";
    p.write_cap_mb = 48;
    if (!is_cx2) {
        show_msgbox("nds4nspire probe", "This needs a TI-Nspire CX II.");
        return 0;
    }
    timer_start();
    p.mhz = measure_mhz();
    probe_run(&p, &r);
    timer_stop();
    if (dma_state == 1 && !(dma_saved_config & 1)) DMA_REG(0x24) = dma_saved_config;
    size_t n = probe_format(&r, text, sizeof text);
    FILE *f = n ? fopen("nds4nspire_probe.txt.tns", "wb") : NULL;
    if (!f || fwrite(text, 1, n, f) != n) {
        show_msgbox("nds4nspire probe", "Could not write nds4nspire_probe.txt.tns.");
        if (f) fclose(f);
        return 1;
    }
    fclose(f);
    show_msgbox("nds4nspire probe", "Done. Copy nds4nspire_probe.txt.tns back to the PC.");
    return 0;
}

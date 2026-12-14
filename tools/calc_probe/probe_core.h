/* calc_probe core: the measurement steps, arithmetic and results-file format, platform-independent.
 * The Ndless platform is probe.c, the fake one probe_host.c. No float. Never touches SRAM or page tables. */
#ifndef PROBE_CORE_H
#define PROBE_CORE_H
#include <stddef.h>
#include <stdint.h>

#define PROBE_TICK_HZ 32768u

/* ---- arithmetic (probe_math tests) ---- */
uint32_t probe_elapsed(uint32_t start, uint32_t end);                 /* wrap-safe */
uint32_t probe_ticks_to_us(uint32_t ticks);                           /* rounded */
uint32_t probe_ticks_to_ms_x100(uint32_t ticks);                      /* ms * 100, rounded */
uint32_t probe_mbps_x100(uint64_t bytes, uint32_t ticks);             /* MiB/s * 100, rounded; 0 if ticks==0 */
const char *probe_profile(uint32_t largest_mb);                       /* "A" >= 12, "B" >= 8, else "C" */

/* ---- platform ---- */
typedef struct probe_platform {
    void *user;
    uint32_t (*ticks)(void *user);                         /* free-running 32768 Hz up-counter */
    void *(*alloc)(void *user, uint32_t bytes);
    void (*release)(void *user, void *p);
    void (*touch_scan)(void *user);                        /* one touchpad_scan */
    int (*touch_size)(void *user, uint32_t *w, uint32_t *h);   /* touchpad_getinfo; 0 if none */
    int (*dma_copy)(void *user, void *dst, const void *src, uint32_t bytes);  /* 1 ok; NULL or 0 = unavailable */
    uint32_t mhz, cx2, lcd;
    const char *read_path;      /* user-supplied file of 32 MB or more (may be absent) */
    const char *scratch_path;   /* written, rewritten and deleted by the probe */
    uint32_t write_cap_mb;      /* the write test stops here (default 48) */
} probe_platform_t;

/* ---- results ---- */
typedef struct {
    uint32_t heap_largest_mb, heap_total_mb;
    char profile[4];
    uint32_t touch_scan_total_us, touch_scan_us_x10;   /* 1000 calls; per call in us*10 */
    uint32_t touch_w, touch_h;
    uint32_t read_done, read_bytes, read_mbps_x100;
    uint32_t rand_reads, rand_avg_ms_x100, rand_max_ms_x100;
    uint32_t write_done, write_mbps_x100, write_max_mb;
    uint32_t sector_done, sector_ok;
    uint32_t turn320_ms_x100, turn256_ms_x100;
    uint32_t dma_done, dma_ok, dma_ms_x100;
    uint32_t mhz, cx2, lcd;
} probe_results_t;

void probe_run(const probe_platform_t *p, probe_results_t *r);
/* "key value" lines; returns length written (excluding NUL), or 0 if cap is too small. */
size_t probe_format(const probe_results_t *r, char *out, size_t cap);
/* Parses probe_format output; returns 1 if every key was present exactly once and well-formed. */
int probe_parse(const char *text, probe_results_t *r);
/* The strip turn used for the timing: src is w*h RGB565 rows, dst is h*w with dst[x*h + (h-1-y)] = src[y*w + x]. */
void probe_turn(uint16_t *dst, const uint16_t *src, uint32_t w, uint32_t h);
#endif

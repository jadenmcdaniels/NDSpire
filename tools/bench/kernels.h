/* Video kernels (docs/DESIGN.md section 5, WI-3): the per-pixel loops whose instruction counts the cost model
 * uses. Each kernel has a tuned version k_NAME (what the core would run) and a plain reference r_NAME; both
 * read the inputs set by bench_init() and write the output named by kernel_out(). Frame = 256 x 192 px
 * (xform: 6,400 vertices). Integer only, no float, no 64-bit division. */
#ifndef BENCH_KERNELS_H
#define BENCH_KERNELS_H
#include <stdint.h>

#define W 256
#define H 192

typedef struct {
    const char *name;
    void (*fast)(void);
    void (*ref)(void);
    const void *(*out)(void);   /* the output buffer */
    uint32_t out_bytes;
    void (*prep)(void);         /* sets up the output before a run (may be NULL); not part of the count */
} kernel_t;

extern const kernel_t kernels[];
extern const int n_kernels;
void bench_init(void);                          /* deterministic inputs (LCG), clears all outputs */
void bench_clear_out(const kernel_t *k);     /* fills the output with 0xA5 and runs prep */
uint32_t fnv_bytes(const void *p, uint32_t n);
#endif

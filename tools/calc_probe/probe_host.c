/* Fake platform for calc_probe on the host: every measurement is deterministic.
 * ticks() returns a counter that advances by 100 per call; a touchpad_scan adds 2, a DMA copy adds 5.
 * The heap is 14 MB. Used by probe_format (with PROBE_NO_MAIN) and as `make -C tools/calc_probe host`. */
#include "probe_core.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { uint32_t now, live, limit; } fake_t;
static uint32_t f_ticks(void *u) { fake_t *f = u; uint32_t t = f->now; f->now += 100; return t; }
static void *f_alloc(void *u, uint32_t n)
{
    fake_t *f = u;
    if (f->live + n > f->limit) return NULL;
    void *p = malloc(n + 16);
    if (!p) return NULL;
    *(uint32_t *) p = n;
    f->live += n;
    return (char *) p + 16;
}
static void f_release(void *u, void *q) { fake_t *f = u; char *p = (char *) q - 16; f->live -= *(uint32_t *) p; free(p); }
static void f_scan(void *u) { ((fake_t *) u)->now += 2; }
static int f_size(void *u, uint32_t *w, uint32_t *h) { (void) u; *w = 2048; *h = 1536; return 1; }
static int f_dma(void *u, void *d, const void *s, uint32_t n) { ((fake_t *) u)->now += 5; memcpy(d, s, n); return 1; }

void probe_fake_platform(probe_platform_t *p, const char *read_path, const char *scratch_path)
{
    static fake_t f;
    f.now = 0; f.live = 0; f.limit = 14u << 20;
    memset(p, 0, sizeof *p);
    p->user = &f; p->ticks = f_ticks; p->alloc = f_alloc; p->release = f_release;
    p->touch_scan = f_scan; p->touch_size = f_size; p->dma_copy = f_dma;
    p->mhz = 396; p->cx2 = 1; p->lcd = 5;
    p->read_path = read_path; p->scratch_path = scratch_path; p->write_cap_mb = 48;
}

#ifndef PROBE_NO_MAIN
int main(int argc, char **argv)
{
    const char *out = argc > 1 ? argv[1] : "nds4nspire_probe.txt.tns";
    probe_platform_t p; probe_results_t r; char text[2048];
    probe_fake_platform(&p, argc > 2 ? argv[2] : NULL, "nds4nspire_probe_scratch.tmp");
    probe_run(&p, &r);
    size_t n = probe_format(&r, text, sizeof text);
    FILE *f = n ? fopen(out, "wb") : NULL;
    if (!f || fwrite(text, 1, n, f) != n) { fprintf(stderr, "cannot write %s\n", out); return 1; }
    fclose(f);
    probe_results_t back;
    if (!probe_parse(text, &back)) { fprintf(stderr, "results file does not parse\n"); return 1; }
    printf("wrote %s (%zu bytes)\n", out, n);
    return 0;
}
#endif

/* The autotest server's own memory, known block by block. On the calculator malloc is the OS's heap itself (Ndless's
 * syscall), and Ndless frees only a program's code at its end: a block the program did not free stays taken until the
 * calculator is restarted. So every block is noted here (the malloc family's wrappers of core_stack_wrap.c, built with
 * CS_TRACK, and newlib's own _malloc_r and its like), and what is left at the very end (_exit: after the exit handlers,
 * the C++ destructors and stdio's closing) goes back to the OS.
 * A table beside the blocks, not a header in them: a block that is not in it (the table was full) is freed as before. */
#include <reent.h>
#include <stddef.h>
#include <stdint.h>
#include "heap_track.h"

#define SLOTS 8192u   /* (a power of two; at most 3/4 used) */
static struct { void *p; uint32_t n; } slot[SLOTS];
static uint32_t blocks, bytes, unknown;
int heap_track_keep;

static uint32_t at_of(const void *p) { return ((uint32_t) (uintptr_t) p >> 3) * 2654435761u >> 19; }
static void note(void *p, size_t n)
{
    if (!p) return;
    if (blocks >= SLOTS / 4 * 3) { unknown++; return; }
    uint32_t i = at_of(p);
    while (slot[i].p) i = (i + 1) % SLOTS;
    slot[i].p = p;
    slot[i].n = (uint32_t) n;
    blocks++;
    bytes += (uint32_t) n;
}
static void drop(void *p)
{
    if (!p) return;
    uint32_t i = at_of(p);
    while (slot[i].p != p) { if (!slot[i].p) return; i = (i + 1) % SLOTS; }
    blocks--;
    bytes -= slot[i].n;
    /* the ones after it that would no longer be found move up */
    for (uint32_t k = (i + 1) % SLOTS; slot[k].p; k = (k + 1) % SLOTS) {
        uint32_t home = at_of(slot[k].p);
        if ((k - home) % SLOTS >= (k - i) % SLOTS) { slot[i] = slot[k]; i = k; }
    }
    slot[i].p = NULL;
}

void *__real_malloc(size_t n);
void *__real_calloc(size_t k, size_t n);
void *__real_realloc(void *p, size_t n);
void __real_free(void *p);
void *heap_track_malloc(size_t n) { void *p = __real_malloc(n); note(p, n); return p; }
void *heap_track_calloc(size_t k, size_t n) { void *p = __real_calloc(k, n); note(p, k * n); return p; }
void heap_track_free(void *p) { drop(p); __real_free(p); }
void *heap_track_realloc(void *p, size_t n)
{
    void *q = __real_realloc(p, n);
    if (q || !n) { drop(p); note(q, n); }   /* (refused: the old block is still there) */
    return q;
}
void *__wrap__malloc_r(struct _reent *r, size_t n) { (void) r; return heap_track_malloc(n); }
void *__wrap__calloc_r(struct _reent *r, size_t k, size_t n) { (void) r; return heap_track_calloc(k, n); }
void *__wrap__realloc_r(struct _reent *r, void *p, size_t n) { (void) r; return heap_track_realloc(p, n); }
void __wrap__free_r(struct _reent *r, void *p) { (void) r; heap_track_free(p); }

void heap_track_now(uint32_t *n, uint32_t *kb) { *n = blocks + unknown; *kb = (bytes + 1023) >> 10; }

/* The free memory: the largest block, and all of it in pieces of 64 KB (taken and given back; nothing sleeps between) */
void heap_track_free_kb(uint32_t *largest, uint32_t *all)
{
    static void *piece[1024];
    uint32_t lo = 0, hi = 65536 / 64, n = 0;
    while (lo + 1 < hi) {
        uint32_t mid = (lo + hi) / 2;
        void *p = __real_malloc((size_t) mid << 16);
        if (p) { __real_free(p); lo = mid; } else hi = mid;
    }
    while (n < 1024 && (piece[n] = __real_malloc(65536 - 64))) n++;
    *largest = lo * 64;
    *all = n * 64;
    while (n) __real_free(piece[--n]);
}

/* In place of libsyscalls' _exit, which only frees the C and C++ libraries' own blocks (they are in the table too) and
 * then does the same jump (crt0.S). (--wrap=__crt0_exit does not take: its one use goes through the GOT.) */
void __crt0_exit(int rc) __attribute__((noreturn));
void __wrap__exit(int rc) __attribute__((noreturn));
void __wrap__exit(int rc)
{
    if (!heap_track_keep)
        for (uint32_t i = 0; i < SLOTS; i++)
            if (slot[i].p) { void *p = slot[i].p; slot[i].p = NULL; __real_free(p); }
    __crt0_exit(rc);
}

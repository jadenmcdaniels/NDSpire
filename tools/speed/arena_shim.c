/* A bigger heap for the ARM builds under qemu-arm (linked with --wrap=_sbrk).
 * qemu-arm's semihosting gives a newlib program a heap of 128 MB at most
 * (COMMON_SEMI_HEAP_SIZE, qemu semihosting/arm-compat-semi.c, SYS_HEAPINFO), and NooDS
 * needs about 50 MB for its Core plus the whole ROM with romInRam=1: Pokemon Platinum's is
 * 128 MB. So speed/newlib_shim.c's malloc gets its memory from this zero-filled array
 * instead (ARENA_MB, default 448), which qemu-arm maps lazily with the program's .bss.
 * Nothing here runs inside measured frames unless NooDS allocates there. */
#include <errno.h>
#include <stddef.h>

#ifndef ARENA_MB
#define ARENA_MB 448
#endif

static char arena[(size_t) ARENA_MB << 20] __attribute__((aligned(4096)));
static size_t arena_used;

void *__wrap__sbrk(ptrdiff_t incr)
{
    if (incr < 0 ? (size_t) -incr > arena_used : (size_t) incr > sizeof(arena) - arena_used)
    {
        errno = ENOMEM;
        return (void *) -1;
    }
    void *p = arena + arena_used;
    arena_used += incr;
    return p;
}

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

/* (global, as arena_shim_heap: the JIT's arenas are heap memory, and tools/speed/calc_speed.sh / tools/cpu/
 * jit_stale.sh give the plugin's stale-fetch counter this whole array as its range. Executable: qemu-arm runs code
 * only from pages whose segment has PF_X, and the JIT runs its arenas from here, as the calculator runs them from
 * the OS's malloc'd SDRAM. A nobits "awx" section, so the segment that holds it is RWX; GCC has no attribute for
 * the x flag, hence the assembler.) */
#define ARENA_STR2(x) #x
#define ARENA_STR(x) ARENA_STR2(x)
__asm__(".section .bss.arena_shim_heap,\"awx\",%nobits\n"
        "\t.balign 4096\n"
        "\t.global arena_shim_heap\n"
        "arena_shim_heap:\n"
        "\t.space " ARENA_STR(ARENA_MB) " << 20\n"
        "\t.size arena_shim_heap, . - arena_shim_heap\n"
        "\t.type arena_shim_heap, %object\n"
        "\t.previous\n");
extern char arena_shim_heap[(size_t) ARENA_MB << 20];
#define arena arena_shim_heap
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

/* The heap top so far (the allocator rarely returns memory): the NooDS shim logs it as the high-water mark */
size_t arena_used_bytes(void) { return arena_used; }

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

/* EXP-0116: the Level-3 block (src/core/sram/hot_sections.ld) holds hot data beside the hot code, so in .text. Ndless
 * loads the calculator's program into one writable allocation; here the text segment is read-only: the pages with that
 * data are made writable before any other constructor runs, the rest of the code stays as it was, so a stray write to it
 * still faults. A link without the block (the unit suites') has neither symbol. */
extern char nds_l3_data[] __attribute__((weak)), nds_l3_end[] __attribute__((weak));
__attribute__((constructor(101))) static void l3_block_writable(void)
{
    if (!nds_l3_data || !nds_l3_end) return;
    register unsigned long r0 __asm__("r0") = (unsigned long) nds_l3_data & ~4095ul;
    register unsigned long r1 __asm__("r1") = (((unsigned long) nds_l3_end + 4095ul) & ~4095ul) - r0;
    register unsigned long r2 __asm__("r2") = 7;       /* PROT_READ | PROT_WRITE | PROT_EXEC */
    register unsigned long r7 __asm__("r7") = 125;     /* mprotect (qemu-arm's Linux ABI) */
    __asm__ volatile ("svc 0" : "+r" (r0) : "r" (r1), "r" (r2), "r" (r7) : "memory");
    if (r0) __builtin_trap();
}

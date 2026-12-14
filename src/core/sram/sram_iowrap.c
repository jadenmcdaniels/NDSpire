/* M7 (review-sram1 L2-1): fwrite and fread checked against the on-chip SRAM mover's moved pages (sram.c
 * sram_io_check): no OS call is ever handed an address inside one. Linked, with -Wl,--wrap=fwrite,--wrap=fread, into
 * the builds that are not the calculator's: the PC program and its headless runner (Makefile PC_LDEXTRA, mk/host.mk),
 * the arm-qemu program (mk/arm-qemu.mk) and the suite jit_determinism. perf/core-stack: made from the core's stack, the
 * call goes back to the OS's stack first (core_stack.h; the calculator's wrappers: core_stack_wrap.c). */
#include <stdio.h>
#include "sram.h"
#include "core_stack.h"

size_t __real_fwrite(const void *p, size_t s, size_t n, FILE *f);
size_t __real_fread(void *p, size_t s, size_t n, FILE *f);
size_t __wrap_fwrite(const void *p, size_t s, size_t n, FILE *f)
{
    sram_io_check(p, s * n, "fwrite");
    return CS_OS4(size_t, __real_fwrite, p, s, n, f);
}
size_t __wrap_fread(void *p, size_t s, size_t n, FILE *f)
{
    sram_io_check(p, s * n, "fread");
    return CS_OS4(size_t, __real_fread, p, s, n, f);
}

/* perf/core-stack (core_stack.h; DEVNOTES "core-stack"): the C library's calls that reach the OS, made from the core's
 * stack, go back to the OS's stack first (review-sram1 L2-1: no OS call ever runs on a moved page). Linked with
 * -Wl,--wrap=NAME for each NAME below (Makefile CS_WRAP_NAMES / CS_WRAP_LD) into every ARM program: the calculator's
 * (mk/tns.mk), the arm-qemu, present-model and calib-model programs (mk/arm-qemu.mk, mk/present-model.mk) and the
 * core_stack suite.
 * Which calls: every C library function a core object (or the C++ runtime the core uses) calls that ends in an OS call
 * on the calculator (Ndless's svc): the malloc family, and with it C++'s new and delete and the exceptions'
 * allocation; stdio's file calls; mkdir; snprintf and vsnprintf (newlib's formatter asks the allocator for a float's
 * digits or a wide string only, neither of which the core formats, gated all the same). The pure ones are not here:
 * memcpy and the str* functions, feof and ferror (a flag), getenv (environ), time and localtime (Ndless's
 * _gettimeofday reads the RTC at 0x90090000 directly; their one core caller, rtc.cpp, goes through the gate anyway as
 * localtime's time-zone code may allocate). fwrite and fread: here on the calculator; the other builds wrap them in
 * sram_iowrap.c (with sram_io_check). The audit of every path from a frame to an svc: DEVNOTES "core-stack".
 * Each fixed-argument wrapper is two instructions and a word: the function's real entry into r12 and a branch to the
 * gate (core_stack_arm.S cs_gate), which calls it where it is off the core's stack (a tail call) and on the OS's stack
 * on it. Every wrapper in its own section: --gc-sections drops the ones a program never calls (mkdir off the
 * calculator, where qemu's semihosting library has none). */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "core_stack.h"

#ifndef __arm__
#error "core_stack_wrap.c is for the ARM links (the gate is ARM code)"
#endif

#define CS_WRAP(name) CS_WRAP_TO(name, __real_##name)
#define CS_WRAP_TO(name, real) __asm__(                                                               \
    "\t.section .text.__wrap_" #name ",\"ax\",%progbits\n"                                  \
    "\t.global __wrap_" #name "\n\t.type __wrap_" #name ", %function\n\t.balign 4\n"        \
    "__wrap_" #name ":\n\tldr r12, 1f\n\tb cs_gate\n1:\t.word " #real "\n"          \
    "\t.size __wrap_" #name ", . - __wrap_" #name "\n\t.previous\n");
#ifdef CS_TRACK   /* the autotest's server: its blocks noted on the way (src/fe/heap_track.c) */
CS_WRAP_TO(malloc, heap_track_malloc)
CS_WRAP_TO(free, heap_track_free)
CS_WRAP_TO(calloc, heap_track_calloc)
CS_WRAP_TO(realloc, heap_track_realloc)
#else
CS_WRAP(malloc)
CS_WRAP(free)
CS_WRAP(calloc)
CS_WRAP(realloc)
#endif
CS_WRAP(fopen)
CS_WRAP(fclose)
CS_WRAP(fseek)
CS_WRAP(ftell)
CS_WRAP(fflush)
CS_WRAP(fgets)
CS_WRAP(fputc)
CS_WRAP(fputs)
CS_WRAP(puts)
CS_WRAP(putchar)
CS_WRAP(setvbuf)
CS_WRAP(mkdir)
#ifdef _TINSPIRE
CS_WRAP(fwrite)
CS_WRAP(fread)
#endif

/* the variadic ones through their va_list forms: the va_list (one word on ARM: a pointer into the caller's argument
 * area, read by the CPU, never handed to the OS) as a word argument */
_Static_assert(sizeof(va_list) == sizeof(uintptr_t), "va_list is one word (AAPCS)");
int __real_vsnprintf(char *s, size_t n, const char *fmt, va_list ap);
static int vfprintf_word(FILE *f, const char *fmt, uintptr_t w)
{
    va_list ap;
    memcpy(&ap, &w, sizeof ap);
    return vfprintf(f, fmt, ap);
}
static int vsnprintf_word(char *s, size_t n, const char *fmt, uintptr_t w)
{
    va_list ap;
    memcpy(&ap, &w, sizeof ap);
    return __real_vsnprintf(s, n, fmt, ap);
}
static uintptr_t ap_word(va_list ap)
{
    uintptr_t w;
    memcpy(&w, &ap, sizeof w);
    return w;
}
int __wrap_vsnprintf(char *s, size_t n, const char *fmt, va_list ap)
{
    return (int) cs_os_call((const void *) vsnprintf_word, (uintptr_t) s, n, (uintptr_t) fmt, ap_word(ap));
}
int __wrap_snprintf(char *s, size_t n, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int r = (int) cs_os_call((const void *) vsnprintf_word, (uintptr_t) s, n, (uintptr_t) fmt, ap_word(ap));
    va_end(ap);
    return r;
}
int __wrap_fprintf(FILE *f, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int r = (int) cs_os_call((const void *) vfprintf_word, (uintptr_t) f, (uintptr_t) fmt, ap_word(ap), 0);
    va_end(ap);
    return r;
}
int __wrap_printf(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int r = (int) cs_os_call((const void *) vfprintf_word, (uintptr_t) stdout, (uintptr_t) fmt, ap_word(ap), 0);
    va_end(ap);
    return r;
}

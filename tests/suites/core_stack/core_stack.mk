# perf/core-stack (DEVNOTES "core-stack"): the core's own stack, the gate back to the OS's stack and the guard
# (src/core/sram/core_stack.h) under qemu-arm: the switch and the gate on probes, the C library's OS calls through
# core_stack_wrap.c / sram_iowrap.c (linked with the programs' wraps, Makefile CS_WRAP_LD), the frontend callbacks from
# real frames of the core on a made-up ROM, the guard's count and abort (probe guard: 134), cs_leave (probe leave: 42).
# ARM only: the other builds do not switch.
SUITE_core_stack_SRCS     := tests/suites/core_stack/core_stack.c src/core/sram/core_stack_wrap.c src/core/sram/sram_iowrap.c
SUITE_core_stack_TARGET   := arm
SUITE_core_stack_ARMOBJS   = $(NOODS_ARM_OBJS)
SUITE_core_stack_LIBS     := -lstdc++
SUITE_core_stack_CFLAGS    = -Wl,--wrap=fwrite,--wrap=fread $(CS_WRAP_LD)
SUITE_core_stack_BIGHEAP  := 1
SUITE_core_stack_INC      := src/core/sram src/noods src/prof
SUITE_core_stack_PROBES   := guard:134 leave:42

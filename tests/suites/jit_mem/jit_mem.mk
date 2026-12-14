# M4: the JIT's memory stubs (the assembler fast paths and their C paths) against the block interpreter: every load
# and store form, every alignment, the 16 KB page edges, every region of both CPUs, WRAMCNT and VRAMCNT remaps:
# registers, the slow-path counter and the memory read back (block_interp.c built with -DBI_JIT -DBI_JIT_MEM).
# ARM; the objects of jit_fuzz (tests/suites/jit_fuzz/jit_fuzz.mk).
SUITE_jit_mem_SRCS     := tests/suites/block_interp/block_interp.c src/fe/rom_flat.c
SUITE_jit_mem_TARGET   := arm
SUITE_jit_mem_ARMOBJS   = $(JF_OBJS)
SUITE_jit_mem_LIBS     := -lstdc++
SUITE_jit_mem_CFLAGS   := -DBI_JIT -DBI_JIT_MEM -Wl,--wrap=time,--wrap=localtime
SUITE_jit_mem_BIGHEAP  := 1
SUITE_jit_mem_INC      := tests/suites/block_interp src/core/cpu src/noods
SUITE_jit_mem_ROMS := testroms

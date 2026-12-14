# M4: the JIT's results do not depend on its caches (arena size, lookaside, links, block cuts, state loads): frames,
# PCM and state files against the slice-mode interpreter on homebrew ROMs. ARM: the arm-qemu objects (translated code
# runs under qemu-arm -cpu arm926); host: the CPU=block objects (the PC build's JIT, everything but the emitted code).
SUITE_jit_determinism_SRCS     := tests/suites/jit_determinism/jit_determinism.c src/fe/rom_flat.c src/core/sram/sram_iowrap.c
SUITE_jit_determinism_TARGET   := host arm
SUITE_jit_determinism_SPLIT := 1   # fast-gates: host and ARM write different files (or none): the runner runs them at the same time
SUITE_jit_determinism_HOSTOBJS  = $(BI_BLOCK_OBJS)
SUITE_jit_determinism_ARMOBJS   = $(NOODS_ARM_OBJS)
SUITE_jit_determinism_LIBS     := -lstdc++
SUITE_jit_determinism_CFLAGS   := -Wl,--wrap=time,--wrap=localtime,--wrap=fwrite,--wrap=fread   # (M7 L2-1: sram_io_check)
SUITE_jit_determinism_BIGHEAP  := 1
SUITE_jit_determinism_INC      := src/core/cpu src/noods
SUITE_jit_determinism_ROMS := testroms

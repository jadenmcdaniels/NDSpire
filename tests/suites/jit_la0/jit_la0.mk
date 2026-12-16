# ARM9 fused indirect probe front cache against the interpreter
# ARM (translated code under qemu-arm -cpu arm926); the arm-qemu objects.
SUITE_jit_la0_SRCS     := tests/suites/jit_la0/jit_la0.c src/fe/rom_flat.c
SUITE_jit_la0_TARGET   := arm
SUITE_jit_la0_ARMOBJS   = $(NOODS_ARM_OBJS)
SUITE_jit_la0_LIBS     := -lstdc++
SUITE_jit_la0_CFLAGS   := -Wl,--wrap=time,--wrap=localtime
SUITE_jit_la0_BIGHEAP  := 1
SUITE_jit_la0_INC      := tests/suites/block_interp src/core/cpu src/core/jit src/noods
SUITE_jit_la0_ROMS     := testroms

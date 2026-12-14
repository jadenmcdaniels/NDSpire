# M4: self-modifying code under the JIT (code_invalidate.c built with -DCI_JIT): code rewritten by str/strh/strb/
# stm/swp, Thumb, the ARM7 bus (cheats), the other CPU, HLE CpuSet, DMA, a state load; identical rewrites; stores
# into NooDS's pipeline; a block that rewrites itself (whole blocks, links on). Against NooDS's interpreter on a
# second core. ARM (translated code under qemu-arm -cpu arm926); the arm-qemu objects.
SUITE_jit_smc_SRCS     := tests/suites/code_invalidate/code_invalidate.c src/fe/rom_flat.c
SUITE_jit_smc_TARGET   := arm
SUITE_jit_smc_ARMOBJS   = $(NOODS_ARM_OBJS)
SUITE_jit_smc_LIBS     := -lstdc++
SUITE_jit_smc_CFLAGS   := -DCI_JIT -Wl,--wrap=time,--wrap=localtime
SUITE_jit_smc_BIGHEAP  := 1
SUITE_jit_smc_INC      := tests/suites/block_interp src/core/cpu src/noods
SUITE_jit_smc_RESOURCE := code_invalidate_states
SUITE_jit_smc_ROMS := testroms

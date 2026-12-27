# EXP-0117: OS_DisableInterrupts / OS_RestoreInterrupts done whole in one block (jit_tpl_arm.S
# cpsr_dis / cpsr_res, sdkleaf bit 8) against NooDS's interpreter and against the JIT's translation (the bit off): results,
# cycles, the interrupt that a cleared I lets in, near misses, any word rewritten, what must decline. ARM (translated
# code under qemu-arm -cpu arm926); the arm-qemu objects.
SUITE_jit_cpsr_SRCS     := tests/suites/jit_cpsr/jit_cpsr.c src/fe/rom_flat.c
SUITE_jit_cpsr_TARGET   := arm
SUITE_jit_cpsr_ARMOBJS   = $(NOODS_ARM_OBJS)
SUITE_jit_cpsr_LIBS     := -lstdc++
SUITE_jit_cpsr_CFLAGS   := -Wl,--wrap=time,--wrap=localtime
SUITE_jit_cpsr_BIGHEAP  := 1
SUITE_jit_cpsr_INC      := tests/suites/block_interp src/core/cpu src/noods
SUITE_jit_cpsr_ROMS := testroms

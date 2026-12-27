# EXP-0117: the NitroSDK routines done whole (src/core/jit/jit_tpl_arm.S, jit_tpl.c, jit_tpl_dev.cpp; sdkleaf) against NooDS's
# interpreter and against the JIT's own translation of them, stopped at every cycle of the routine: registers, memory,
# device registers, time, events. ARM (translated code under qemu-arm -cpu arm926); the arm-qemu objects.
SUITE_jit_tpl_SRCS     := tests/suites/jit_tpl/jit_tpl.c src/fe/rom_flat.c
SUITE_jit_tpl_TARGET   := arm
SUITE_jit_tpl_ARMOBJS   = $(NOODS_ARM_OBJS)
SUITE_jit_tpl_LIBS     := -lstdc++
SUITE_jit_tpl_CFLAGS   := -Wl,--wrap=time,--wrap=localtime
SUITE_jit_tpl_BIGHEAP  := 1
SUITE_jit_tpl_INC      := tests/suites/block_interp src/core/cpu src/noods src/core/jit
SUITE_jit_tpl_ROMS := testroms

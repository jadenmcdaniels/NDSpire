# Written for NDSpire (#115) from Makefile suite conventions.
# EXP-0117: the NitroSDK routines done whole (src/core/jit/jit_tpl_arm.S, jit_tpl.c, jit_tpl_dev.cpp; sdkleaf) against NooDS's
# interpreter and against the JIT's own translation of them, stopped at every cycle of the routine: registers, memory,
# device registers, time, events. The routines come out of your own games by their hashes (#115), so it is a suite of make
# test-games; jit_tpl tests the same machinery with made-up routines. ARM (translated code under qemu-arm -cpu arm926).
SUITE_jit_tpl_sdk_SRCS     := tests/suites/jit_tpl_sdk/jit_tpl_sdk.c src/fe/rom_flat.c
SUITE_jit_tpl_sdk_TARGET   := arm
SUITE_jit_tpl_sdk_ARMOBJS   = $(NOODS_ARM_OBJS)
SUITE_jit_tpl_sdk_LIBS     := -lstdc++
SUITE_jit_tpl_sdk_CFLAGS   := -Wl,--wrap=time,--wrap=localtime
SUITE_jit_tpl_sdk_BIGHEAP  := 1
SUITE_jit_tpl_sdk_INC      := tests/suites/block_interp src/core/cpu src/noods src/core/jit
SUITE_jit_tpl_sdk_GAMES    := 1
SUITE_jit_tpl_sdk_ROMS     := testroms

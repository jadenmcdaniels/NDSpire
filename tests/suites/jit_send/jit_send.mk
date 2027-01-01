# EXP-0102: a branch around one instruction joined into its block (analyze.h an_scan_block_join, jit_emit.c jit_join_at) against
# NooDS's interpreter, and the GXFIFO word-send loop's runs (jit_emit.c jit_send_emit, sdkleaf bit 2) against the loop
# word by word. ARM (translated code under qemu-arm -cpu arm926); the arm-qemu objects.
SUITE_jit_send_SRCS     := tests/suites/jit_send/jit_send.c src/fe/rom_flat.c
SUITE_jit_send_TARGET   := arm
SUITE_jit_send_ARMOBJS   = $(NOODS_ARM_OBJS)
SUITE_jit_send_LIBS     := -lstdc++
SUITE_jit_send_CFLAGS   := -Wl,--wrap=time,--wrap=localtime
SUITE_jit_send_BIGHEAP  := 1
SUITE_jit_send_INC      := tests/suites/block_interp src/core/cpu src/noods
SUITE_jit_send_ROMS := testroms

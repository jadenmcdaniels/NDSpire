# dec09 arm7hle: unit tests for silent ARM7 fast-path (Timers::setScale, VCount/VBlank IRQ gating,
# NitroSDK IPC touch/PM fast-reply, NitroSDK SND Tag 7 HLE, CARD unthrottle, trailer save/load, audio toggle).
SUITE_arm7_fast_SRCS     := tests/suites/arm7_fast/arm7_fast.cpp src/fe/rom_flat.c
SUITE_arm7_fast_TARGET   := host arm
SUITE_arm7_fast_HOSTOBJS  = $(NOODS_PC_OBJS)
SUITE_arm7_fast_ARMOBJS   = $(NOODS_ARM_OBJS)
SUITE_arm7_fast_LIBS     := -lstdc++
SUITE_arm7_fast_INC      := src
SUITE_arm7_fast_CFLAGS    = -Wl,--wrap=time,--wrap=localtime $(INCLUDES)
SUITE_arm7_fast_BIGHEAP  := 1
SUITE_arm7_fast_ROMS := testroms

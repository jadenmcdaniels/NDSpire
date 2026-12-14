SUITE_r3d_SRCS     := tests/suites/r3d/r3d_test.c src/fe/rom_flat.c
SUITE_r3d_TARGET   := host arm
SUITE_r3d_SPLIT := 1   # fast-gates: host and ARM write different files (or none): the runner runs them at the same time
SUITE_r3d_HOSTOBJS  = $(NOODS_PC_OBJS)
SUITE_r3d_ARMOBJS   = $(NOODS_ARM_OBJS)
SUITE_r3d_LIBS     := -lstdc++
SUITE_r3d_CFLAGS   := -Wl,--wrap=time,--wrap=localtime
SUITE_r3d_INC      := src/video/r3d
SUITE_r3d_BIGHEAP  := 1

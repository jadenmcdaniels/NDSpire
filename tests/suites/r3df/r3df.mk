SUITE_r3df_SRCS     := tests/suites/r3df/r3df_test.c src/fe/rom_flat.c
SUITE_r3df_TARGET   := host arm
SUITE_r3df_SPLIT := 1   # fast-gates: host and ARM write different files (or none): the runner runs them at the same time
SUITE_r3df_HOSTOBJS  = $(NOODS_PC_OBJS)
SUITE_r3df_ARMOBJS   = $(NOODS_ARM_OBJS)
SUITE_r3df_LIBS     := -lstdc++
SUITE_r3df_CFLAGS   := -Wl,--wrap=time,--wrap=localtime,--wrap=r3df_scan_slow -Wno-unused-function
SUITE_r3df_INC      := src/video/r3d
SUITE_r3df_BIGHEAP  := 1

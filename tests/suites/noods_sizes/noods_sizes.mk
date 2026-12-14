SUITE_noods_sizes_SRCS    := tests/suites/noods_sizes/noods_sizes.c src/fe/rom_flat.c
SUITE_noods_sizes_TARGET  := host arm
SUITE_noods_sizes_HOSTOBJS = $(NOODS_PC_OBJS)
SUITE_noods_sizes_ARMOBJS  = $(NOODS_ARM_OBJS)
SUITE_noods_sizes_LIBS    := -lstdc++
SUITE_noods_sizes_CFLAGS  := -Wl,--wrap=time,--wrap=localtime
SUITE_noods_sizes_BIGHEAP := 1
SUITE_noods_sizes_INC := src/noods
SUITE_noods_sizes_CFLAGS  += -DNOODS_ARM_OBJS='"$(NOODS_ARM_OBJS)"'
SUITE_noods_sizes_ROMS := testroms

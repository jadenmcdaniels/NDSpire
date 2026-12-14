SUITE_noods_state_SRCS    := tests/suites/noods_state/noods_state.c src/fe/rom_flat.c
SUITE_noods_state_TARGET  := host arm
SUITE_noods_state_SPLIT := 1   # fast-gates: host and ARM write different files (or none): the runner runs them at the same time
SUITE_noods_state_HOSTOBJS = $(NOODS_PC_OBJS)
SUITE_noods_state_ARMOBJS  = $(NOODS_ARM_OBJS)
SUITE_noods_state_LIBS    := -lstdc++
SUITE_noods_state_CFLAGS  := -Wl,--wrap=time,--wrap=localtime
SUITE_noods_state_BIGHEAP := 1
SUITE_noods_state_INC := src/noods
SUITE_noods_state_ROMS := testroms

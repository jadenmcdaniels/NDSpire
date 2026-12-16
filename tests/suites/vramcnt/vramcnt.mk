# Compare bank A-I remapping against full rebuilds on both targets.
SUITE_vramcnt_SRCS     := tests/suites/vramcnt/vramcnt.cpp
SUITE_vramcnt_TARGET   := host arm
SUITE_vramcnt_SPLIT    := 1
SUITE_vramcnt_HOSTOBJS  = $(NOODS_PC_OBJS)
SUITE_vramcnt_ARMOBJS   = $(NOODS_ARM_OBJS)
SUITE_vramcnt_LIBS     := -lstdc++
SUITE_vramcnt_CFLAGS    = -Wl,--wrap=time,--wrap=localtime $(INCLUDES)
SUITE_vramcnt_INC      := src
SUITE_vramcnt_BIGHEAP  := 1

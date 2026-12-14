# ev1: the scanline events' quick paths (Gpu::scanline256 / scanline355) against NooDS's full functions on the same
# inputs: two cores, one with the quick paths off (Gpu::lineQuickOff), the same scripted register settings and events,
# whole state files and the line bookkeeping compared. Links the program's NooDS objects (as gx_dma).
SUITE_line_quick_SRCS     := tests/suites/line_quick/line_quick.cpp src/fe/rom_flat.c
SUITE_line_quick_TARGET   := host arm
SUITE_line_quick_HOSTOBJS  = $(NOODS_PC_OBJS)
SUITE_line_quick_ARMOBJS   = $(NOODS_ARM_OBJS)
SUITE_line_quick_LIBS     := -lstdc++
SUITE_line_quick_CFLAGS    = -Wl,--wrap=time,--wrap=localtime $(INCLUDES)
SUITE_line_quick_BIGHEAP  := 1
SUITE_line_quick_ROMS := testroms

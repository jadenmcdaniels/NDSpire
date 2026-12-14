# ev1: the class S switches' mechanics (Dma::startDelay for dmanow, Spu::setLate for spuev): where the DMA starts are
# queued, the SPU's events and samples, a read's catch-up, a state saved and loaded going on the same way. Links the
# program's NooDS objects (as gx_dma).
SUITE_ev_switch_SRCS     := tests/suites/ev_switch/ev_switch.cpp src/fe/rom_flat.c
SUITE_ev_switch_TARGET   := host arm
SUITE_ev_switch_HOSTOBJS  = $(NOODS_PC_OBJS)
SUITE_ev_switch_ARMOBJS   = $(NOODS_ARM_OBJS)
SUITE_ev_switch_LIBS     := -lstdc++
SUITE_ev_switch_CFLAGS    = -Wl,--wrap=time,--wrap=localtime $(INCLUDES)
SUITE_ev_switch_BIGHEAP  := 1
SUITE_ev_switch_ROMS := testroms

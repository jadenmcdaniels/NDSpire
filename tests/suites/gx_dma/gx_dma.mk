# gx1: the device-traffic fast paths (DMA into GXFIFO, Gpu3D::writeGxFifoRun, ...) against the generic code on the
# same inputs: two cores, one with the fast paths off (Dma::fastOff), the same scripted transfers and events, whole
# state files compared. Links the program's NooDS objects; the core's headers with the program's own defines.
SUITE_gx_dma_SRCS     := tests/suites/gx_dma/gx_dma.cpp src/fe/rom_flat.c
SUITE_gx_dma_TARGET   := host arm
SUITE_gx_dma_HOSTOBJS  = $(NOODS_PC_OBJS)
SUITE_gx_dma_ARMOBJS   = $(NOODS_ARM_OBJS)
SUITE_gx_dma_LIBS     := -lstdc++
SUITE_gx_dma_CFLAGS    = -Wl,--wrap=time,--wrap=localtime $(INCLUDES)
SUITE_gx_dma_BIGHEAP  := 1
SUITE_gx_dma_ROMS := testroms

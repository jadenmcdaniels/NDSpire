# dec12-harvest: the display-list cache's write watch (Gpu3D::dlWatch, invalidateDlPage) in a whole core with the
# block interpreter attached: stores into an open run's words and into a cached list's words. Links the program's
# NooDS objects; the core's headers with the program's own defines (as gx_dma).
SUITE_dl_watch_SRCS     := tests/suites/dl_watch/dl_watch.cpp src/fe/rom_flat.c
SUITE_dl_watch_TARGET   := host
SUITE_dl_watch_HOSTOBJS  = $(NOODS_PC_OBJS)
SUITE_dl_watch_LIBS     := -lstdc++
SUITE_dl_watch_CFLAGS    = -Wl,--wrap=time,--wrap=localtime $(INCLUDES)
SUITE_dl_watch_BIGHEAP  := 1
SUITE_dl_watch_ROMS := testroms

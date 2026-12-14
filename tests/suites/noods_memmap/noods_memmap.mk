SUITE_noods_memmap_SRCS    := tests/suites/noods_memmap/noods_memmap.c src/fe/rom_flat.c
SUITE_noods_memmap_TARGET  := host
SUITE_noods_memmap_HOSTOBJS = $(NOODS_PC_OBJS)
SUITE_noods_memmap_LIBS    := -lstdc++
SUITE_noods_memmap_CFLAGS  := -Wl,--wrap=time,--wrap=localtime
SUITE_noods_memmap_INC     := src/noods
SUITE_noods_memmap_ROMS := testroms ref

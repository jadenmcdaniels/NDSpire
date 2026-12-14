# M3c-2: block slices are deterministic: the same run twice, state save/load at two frames, a 64-block cache against
# the standard one, all frame- and PCM-identical; exact mode undisturbed. Homebrew ROMs. Host; links the CPU=block
# objects that block_interp builds (tests/suites/block_interp/block_interp.mk).
SUITE_slice_det_SRCS     := tests/suites/slice_det/slice_det.c src/fe/rom_flat.c
SUITE_slice_det_TARGET   := host
SUITE_slice_det_HOSTOBJS  = $(BI_BLOCK_OBJS)
SUITE_slice_det_LIBS     := -lstdc++
SUITE_slice_det_CFLAGS   := -Wl,--wrap=time,--wrap=localtime
SUITE_slice_det_INC      := src/core/cpu
SUITE_slice_det_ROMS := testroms

# draw5: the shown screens handed over as RGB565 (Gpu::out565) against the framebuffers: two cores, the same scripted
# video memory and writes at every line; at every frame end the RGB565 picture (or the strip sink's) must be the
# other core's framebuffer converted with the frontend's formula. Links the program's NooDS objects (as line_quick).
SUITE_out565_SRCS     := tests/suites/out565/out565.cpp src/fe/rom_flat.c
SUITE_out565_TARGET   := host arm
SUITE_out565_SPLIT := 1   # fast-gates: host and ARM write different files (or none): the runner runs them at the same time
SUITE_out565_HOSTOBJS  = $(NOODS_PC_OBJS)
SUITE_out565_ARMOBJS   = $(NOODS_ARM_OBJS)
SUITE_out565_LIBS     := -lstdc++
SUITE_out565_CFLAGS    = -Wl,--wrap=time,--wrap=localtime $(INCLUDES)
SUITE_out565_BIGHEAP  := 1
SUITE_out565_ROMS := testroms

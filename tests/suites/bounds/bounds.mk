# bounds: the places that read or wrote behind an array (issues #93, #94, #98, #107), at their ends and past them, on
# real objects of the core and on a small program that draws quads of up to 16 corners (quad.c, built here). No ROM is
# needed: CI runs it, and once more with the sanitizers. (#97's slots are in tests/suites/r3d.)
SUITE_bounds_SRCS    := tests/suites/bounds/bounds.c
SUITE_bounds_TARGET  := host arm
BOUNDS_QUAD          := $(BUILD)/tests/obj/bounds/quad.bin
BOUNDS_PC            := $(BUILD)/tests/obj/bounds/host/bounds_core.o
BOUNDS_ARM           := $(BUILD)/tests/obj/bounds/arm/bounds_core.o
SUITE_bounds_HOSTOBJS = $(NOODS_PC_OBJS) $(BOUNDS_PC)
SUITE_bounds_ARMOBJS  = $(NOODS_ARM_OBJS) $(BOUNDS_ARM)
SUITE_bounds_LIBS    := -lstdc++
SUITE_bounds_CFLAGS   = -Wl,--wrap=time,--wrap=localtime -DQUAD_BIN='"$(BOUNDS_QUAD)"'
SUITE_bounds_BIGHEAP := 1
SUITE_bounds_INC     := src/noods
BOUNDS_HDRS          := $(wildcard src/noods/core/*.h src/noods/core/*/*.h src/video/r3d/*.h src/core/cpu/*.h src/noods/*.h)
$(BOUNDS_PC): tests/suites/bounds/bounds_core.cpp $(BOUNDS_HDRS) $(BUILD)/pc/cpu.txt
	@mkdir -p $(dir $@)
	$(PC_CXX) $(PC_CXXFLAGS) -c $< -o $@
$(BOUNDS_ARM): tests/suites/bounds/bounds_core.cpp $(BOUNDS_HDRS) $(BUILD)/arm-qemu/cpu.txt
	@mkdir -p $(dir $@)
	$(ARM_CXX) $(ARM_CXXFLAGS) $(INCLUDES) -c $< -o $@
$(BOUNDS_QUAD): tests/suites/bounds/quad.c
	@mkdir -p $(dir $@)
	$(ARM_CC) -marm -march=armv5te -Os -ffreestanding -fno-builtin -Wall -Wextra -nostdlib -static -Wl,-Ttext=0x02000100,--section-start=.start=0x02000000 -Wl,-e,_start $< -o $(@:.bin=.elf)
	arm-none-eabi-objcopy -O binary $(@:.bin=.elf) $@
$(BUILD)/tests/host/bounds/bounds $(BUILD)/tests/arm/bounds/bounds.elf: $(BOUNDS_QUAD)

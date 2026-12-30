# v2d: g2d vs NooDS Gpu2D on synthetic engine states (TESTING.md "g2d"). The C++ half is built here with the
# NooDS flags and linked with the NooDS objects (which include g2d).
SUITE_v2d_SRCS    := tests/suites/v2d/v2d.c src/fe/rom_flat.c
SUITE_v2d_TARGET  := host arm
V2D_ORACLE_PC     := $(BUILD)/tests/obj/v2d/host/v2d_oracle.o
V2D_ORACLE_ARM    := $(BUILD)/tests/obj/v2d/arm/v2d_oracle.o
SUITE_v2d_HOSTOBJS = $(NOODS_PC_OBJS) $(V2D_ORACLE_PC)
SUITE_v2d_ARMOBJS  = $(NOODS_ARM_OBJS) $(V2D_ORACLE_ARM)
SUITE_v2d_LIBS    := -lstdc++
SUITE_v2d_CFLAGS  := -Wl,--wrap=time,--wrap=localtime
SUITE_v2d_BIGHEAP := 1
SUITE_v2d_INC     := src/video
# The oracle includes core.h, so it must be rebuilt whenever any core header changes Core's layout (a stale object
# allocates the wrong sizeof(Core) and crashes in the constructor), and when the CPU variant changes
V2D_CORE_HDRS     := $(wildcard src/noods/core/*.h src/noods/core/*/*.h src/video/*.h src/video/r3d/*.h src/core/cpu/*.h src/noods/*.h)
$(V2D_ORACLE_PC): tests/suites/v2d/v2d_oracle.cpp $(V2D_CORE_HDRS) $(BUILD)/pc/cpu.txt $(PC_OBJ)/.cxxflags
	@mkdir -p $(dir $@)
	$(PC_CXX) $(PC_CXXFLAGS) -c $< -o $@
$(V2D_ORACLE_ARM): tests/suites/v2d/v2d_oracle.cpp $(V2D_CORE_HDRS) $(BUILD)/arm-qemu/cpu.txt $(ARM_OBJ)/.cxxflags
	@mkdir -p $(dir $@)
	$(ARM_CXX) $(ARM_CXXFLAGS) $(INCLUDES) -c $< -o $@
SUITE_v2d_ROMS := testroms

# Headless NooDS builds for speed measurements (tools/speed/headless.cpp).
# From the repository root:
#   make -f tools/speed/Makefile pc     build/speed-pc/headless, headless_split (g++)
#   make -f tools/speed/Makefile arm    build/speed-arm/game_test, game_split (Ndless toolchain,
#                                 newlib + semihosting, for qemu-arm; . "$NSPIRE_TOOLS" first)
#   make -f tools/speed/Makefile plugin build/speed-arm/arm926.so (the ARM926 model for qemu-arm)
# game_test/headless run NooDS's loop as is; the *_split builds also count
# guest instructions per CPU and bracket one CPU's instructions (the harness's
# bracket=7|9) for the plugin (tools/speed/speed_hooks.h). tools/speed/bench.sh runs it all.

# The NooDS being measured: read in place (a reference tree, never modified), built into build/speed-*.
# NOODS=DIR for another checkout (it needs src/core).
NOODS     ?= $(NDSPIRE_REF)/nds-nspire
CORE_SRCS := $(patsubst $(NOODS)/%,%,$(wildcard $(NOODS)/src/core/*.cpp $(NOODS)/src/core/arm/*.cpp \
                        $(NOODS)/src/core/gpu/*.cpp $(NOODS)/src/core/hle/*.cpp \
                        $(NOODS)/src/core/io/*.cpp $(NOODS)/src/core/memory/*.cpp))
HDRS      := $(wildcard $(NOODS)/src/core/*.h $(NOODS)/src/core/*/*.h tools/speed/*.h) tools/speed/Makefile
INC       := -I$(NOODS)/src

# --- PC ---------------------------------------------------------------------
PC_BUILD  := build/speed-pc
PC_CXX    ?= g++
PC_FLAGS  := $(INC) -O2 -std=c++11 -DLOG_LEVEL=0 -w
PC_LINK   := -Wl,--wrap=time,--wrap=localtime -lpthread

# --- ARM (TI-Nspire CX II CPU) ------------------------------------------------
ARM_BUILD := build/speed-arm
ARM_CXX   := arm-none-eabi-g++
ARM_CC    := arm-none-eabi-gcc
ARCH      := -marm -march=armv5te -mtune=arm926ej-s
# This toolchain's newlib makes uint32_t/int32_t (unsigned) long; devkitPro's, which NooDS is
# written against, (unsigned) int. NooDS's std::min/std::max calls mixing the two don't compile
# with long (23 of them), so use int: the same size and calling convention on ARM.
INT32     := -U__INT32_TYPE__ -D__INT32_TYPE__=int -U__UINT32_TYPE__ '-D__UINT32_TYPE__=unsigned int'
# The calculator build's flags (pocketsnes-files/tests/calc_speed.sh), C++11 as NooDS's Makefile
ARM_FLAGS := $(INC) $(ARCH) -O3 -fomit-frame-pointer -fno-strict-aliasing -ffunction-sections -fdata-sections \
             -std=c++11 -DLOG_LEVEL=0 -DNO_THREADS -DNO_FDOPEN -include tools/speed/nothreads.h -w $(INT32)
# --wrap=_sbrk: the heap comes from tools/speed/arena_shim.c (qemu's semihosting heap is 128 MB at most)
ARM_LINK  := $(ARCH) -specs=rdimon.specs -Wl,--gc-sections -Wl,--wrap=time,--wrap=localtime,--wrap=_sbrk

QEMU      ?= $(HOME)/nspire/build/tools/qemu-plugins/qemu-10.2.1/build/qemu-arm
QEMU_INC  ?= $(dir $(QEMU))../include/qemu
PLUGIN_SRC ?= tools/calc_speed/arm926.c

PC_OBJS        := $(patsubst %.cpp,$(PC_BUILD)/plain/%.o,$(CORE_SRCS) tools/speed/headless.cpp)
PC_SPLIT_OBJS  := $(patsubst %.cpp,$(PC_BUILD)/split/%.o,$(CORE_SRCS) tools/speed/headless.cpp)
ARM_OBJS       := $(patsubst %.cpp,$(ARM_BUILD)/plain/%.o,$(CORE_SRCS) tools/speed/headless.cpp)
ARM_SPLIT_OBJS := $(patsubst %.cpp,$(ARM_BUILD)/split/%.o,$(CORE_SRCS) tools/speed/headless.cpp)

pc: $(PC_BUILD)/headless $(PC_BUILD)/headless_split
arm: $(ARM_BUILD)/game_test $(ARM_BUILD)/game_split
plugin: $(ARM_BUILD)/arm926.so

$(PC_BUILD)/plain/%.o: %.cpp $(HDRS)
	@mkdir -p $(dir $@)
	$(PC_CXX) $(PC_FLAGS) -c $< -o $@

$(PC_BUILD)/split/%.o: %.cpp $(HDRS)
	@mkdir -p $(dir $@)
	$(PC_CXX) $(PC_FLAGS) -include tools/speed/speed_hooks.h -c $< -o $@

$(PC_BUILD)/headless: $(PC_OBJS)
	$(PC_CXX) $^ $(PC_LINK) -o $@

$(PC_BUILD)/headless_split: $(PC_SPLIT_OBJS)
	$(PC_CXX) $^ $(PC_LINK) -o $@

$(ARM_BUILD)/plain/%.o: %.cpp $(HDRS)
	@mkdir -p $(dir $@)
	$(ARM_CXX) $(ARM_FLAGS) -c $< -o $@

$(ARM_BUILD)/split/%.o: %.cpp $(HDRS)
	@mkdir -p $(dir $@)
	$(ARM_CXX) $(ARM_FLAGS) -include tools/speed/speed_hooks.h -c $< -o $@

# malloc and friends for newlib under qemu (Ndless provides them on the calculator)
$(ARM_BUILD)/newlib_shim.o: tools/speed/newlib_shim.c
	@mkdir -p $(dir $@)
	$(ARM_CC) $(ARCH) -O2 -fno-builtin -c $< -o $@

# std::atomic exchange helpers (no libatomic in this toolchain)
$(ARM_BUILD)/atomic_shim.o: tools/speed/atomic_shim.c
	@mkdir -p $(dir $@)
	$(ARM_CC) $(ARCH) -O2 -c $< -o $@

# The heap: a static array in .bss (more than qemu's 128 MB semihosting heap: Platinum's ROM is 128 MB)
$(ARM_BUILD)/arena_shim.o: tools/speed/arena_shim.c tools/speed/Makefile
	@mkdir -p $(dir $@)
	$(ARM_CC) $(ARCH) -O2 -c $< -o $@

SHIMS := $(ARM_BUILD)/newlib_shim.o $(ARM_BUILD)/atomic_shim.o $(ARM_BUILD)/arena_shim.o

$(ARM_BUILD)/game_test: $(ARM_OBJS) $(SHIMS)
	$(ARM_CXX) $(ARM_LINK) $^ -o $@

$(ARM_BUILD)/game_split: $(ARM_SPLIT_OBJS) $(SHIMS)
	$(ARM_CXX) $(ARM_LINK) $^ -o $@

$(ARM_BUILD)/arm926.so: $(PLUGIN_SRC)
	@mkdir -p $(dir $@)
	gcc -O2 -shared -fPIC -I$(QEMU_INC) $$(pkg-config --cflags glib-2.0) $< -o $@ $$(pkg-config --libs glib-2.0)

# NooDS sources live outside the tree: same recipes, the prerequisite is under $(NOODS)
$(PC_BUILD)/plain/src/%.o: $(NOODS)/src/%.cpp $(HDRS)
	@mkdir -p $(dir $@)
	$(PC_CXX) $(PC_FLAGS) -c $< -o $@
$(PC_BUILD)/split/src/%.o: $(NOODS)/src/%.cpp $(HDRS)
	@mkdir -p $(dir $@)
	$(PC_CXX) $(PC_FLAGS) -include tools/speed/speed_hooks.h -c $< -o $@
$(ARM_BUILD)/plain/src/%.o: $(NOODS)/src/%.cpp $(HDRS)
	@mkdir -p $(dir $@)
	$(ARM_CXX) $(ARM_FLAGS) -c $< -o $@
$(ARM_BUILD)/split/src/%.o: $(NOODS)/src/%.cpp $(HDRS)
	@mkdir -p $(dir $@)
	$(ARM_CXX) $(ARM_FLAGS) -include tools/speed/speed_hooks.h -c $< -o $@

clean:
	rm -rf $(PC_BUILD) $(ARM_BUILD)

.PHONY: pc arm plugin clean

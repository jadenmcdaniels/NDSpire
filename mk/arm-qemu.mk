# make arm-qemu: the same program built with the calculator's flags for qemu-arm -cpu arm926
# (newlib + semihosting). Flags as nds-nspire/speed/Makefile (1ee2cbf). Needs the ARM toolchain (arm-none-eabi GCC) on PATH
ARM_CC  ?= arm-none-eabi-gcc
ARM_CXX ?= arm-none-eabi-g++
ARCH    := -marm -march=armv5te -mtune=arm926ej-s
# This toolchain's newlib makes uint32_t/int32_t (unsigned) long; devkitPro's, which NooDS is written
# against, (unsigned) int. int is the same size and calling convention on ARM (mixed std::min/max need it).
INT32   := -U__INT32_TYPE__ -D__INT32_TYPE__=int -U__UINT32_TYPE__ '-D__UINT32_TYPE__=unsigned int'
ARM_OPT := -O3 -fomit-frame-pointer -fno-strict-aliasing -ffunction-sections -fdata-sections
ARM_CFLAGS   = $(ARCH) $(ARM_OPT) $(INT32) $(if $(LOCKSTEP),-DNDS_LOCKSTEP)
ARM_CXXFLAGS_BASE = $(ARM_CFLAGS) -std=c++11 -DNO_THREADS -DNO_FDOPEN
ARM_CXXFLAGS = $(ARM_CXXFLAGS_BASE) -w   # (mk/pgo.mk: the profiled objects use the base without -w)
# --wrap=_sbrk: the heap comes from arena_shim.c (qemu's semihosting heap is 128 MB at most)
# M7: -Wl,--section-ordering-file puts the hot stretch first in .text (src/core/sram/hot_sections.ld; ld 2.43+)
ARM_LDFLAGS := $(ARCH) -specs=rdimon.specs -Wl,--gc-sections -Wl,--wrap=time,--wrap=localtime,--wrap=_sbrk \
               -Wl,--section-ordering-file=$(HOT_LD_ARM)
SHIM_DIR := src/platform/arm_qemu
ARM_OBJS := $(patsubst %.c,$(ARM_OBJ)/%.o,$(filter %.c,$(APP_SRCS))) \
            $(patsubst %.cpp,$(ARM_OBJ)/%.o,$(filter %.cpp,$(APP_SRCS))) \
            $(patsubst %.S,$(ARM_OBJ)/%.o,$(filter %.S,$(APP_SRCS))) \
            $(if $(filter stub,$(CORE)),,$(if $(GEOM_REF_SRC),$(ARM_OBJ)/ext/geom_ref.o))
ARM_LINK := $(if $(filter %.cpp,$(APP_SRCS)),$(ARM_CXX),$(ARM_CC))
# The heap: the program build gets 448 MB (Platinum's ROM is 128 MB); unit tests 16 MB (qemu maps .bss lazily)
SHIMS      := $(BUILD)/arm-qemu/shim/newlib_shim.o $(BUILD)/arm-qemu/shim/atomic_shim.o $(BUILD)/arm-qemu/shim/arena_shim.o
TEST_SHIMS := $(BUILD)/arm-qemu/shim/newlib_shim.o $(BUILD)/arm-qemu/shim/atomic_shim.o $(BUILD)/arm-qemu/shim/arena_shim_test.o

arm-qemu: $(BUILD)/arm-qemu/nds4nspire.elf
$(ARM_OBJ)/%.o: %.c $(ARM_OBJ)/.cflags
	@mkdir -p $(dir $@)
	$(ARM_CC) -std=gnu11 $(ARM_CFLAGS) -Wall -Wextra -Wno-unused-parameter $(INCLUDES) -MMD -MP -c $< -o $@
$(ARM_OBJ)/%.o: %.S $(ARM_OBJ)/.asflags
	@mkdir -p $(dir $@)
	$(ARM_CC) $(ARCH) -I$(BUILD)/gen -Isrc/core/jit -MMD -MP -c $< -o $@
# M4 JIT: the offsets jit_stubs.S uses, generated from interp_cpu_t (src/core/jit/jit_offsets.c is compiled to
# assembly only; its JITDEF lines become #defines). One header for the arm-qemu and the calculator builds (same ABI).
$(BUILD)/gen/jit_offsets.h: src/core/jit/jit_offsets.c src/core/cpu/interp.h src/core/cpu/analyze.h src/core/jit/jit.h src/core/jit/jit_config.h src/core/jit/jit_int.h
	@mkdir -p $(dir $@)
	$(ARM_CC) -std=gnu11 $(ARCH) -O2 $(INT32) -S -o - $< | sed -n 's/^JITDEF \([A-Z_0-9]*\) #\{0,1\}\(-\{0,1\}[0-9]*\)$$/#define \1 \2/p' > $@.tmp
	@test -s $@.tmp && mv $@.tmp $@
$(ARM_OBJ)/src/core/jit/jit_stubs.o $(ARM_OBJ)/src/core/jit/jit_tpl_arm.o: $(BUILD)/gen/jit_offsets.h src/core/jit/jit_config.h src/core/jit/jit_tpl.h
$(ARM_OBJ)/%.o: %.cpp $(ARM_OBJ)/.cxxflags
	@mkdir -p $(dir $@)
	$(ARM_CXX) $(ARM_CXXFLAGS) $(INCLUDES) -MMD -MP -c $< -o $@
ifneq ($(GEOM_REF_SRC),)
$(ARM_OBJ)/ext/geom_ref.o: $(GEOM_REF_SRC) $(GEOM_REF_DIR)/geom_ref.h $(ARM_OBJ)/.cxxflags
	@mkdir -p $(dir $@)
	$(ARM_CXX) $(ARM_CXXFLAGS) $(INCLUDES) -MMD -MP -c $< -o $@
endif
# malloc and friends for newlib under qemu (Ndless provides them on the calculator): no builtins
$(BUILD)/arm-qemu/shim/newlib_shim.o: $(SHIM_DIR)/newlib_shim.c $(BUILD)/arm-qemu/shim/.cflags
	@mkdir -p $(dir $@)
	$(ARM_CC) $(ARCH) -O2 -fno-builtin -c $< -o $@
$(BUILD)/arm-qemu/shim/atomic_shim.o: $(SHIM_DIR)/atomic_shim.c $(BUILD)/arm-qemu/shim/.cflags
	@mkdir -p $(dir $@)
	$(ARM_CC) $(ARCH) -O2 -c $< -o $@
$(BUILD)/arm-qemu/shim/arena_shim.o: $(SHIM_DIR)/arena_shim.c $(BUILD)/arm-qemu/shim/.cflags
	@mkdir -p $(dir $@)
	$(ARM_CC) $(ARCH) -O2 -c $< -o $@
$(BUILD)/arm-qemu/shim/arena_shim_test.o: $(SHIM_DIR)/arena_shim.c $(BUILD)/arm-qemu/shim/.cflags
	@mkdir -p $(dir $@)
	$(ARM_CC) $(ARCH) -O2 -DARENA_MB=16 -c $< -o $@
# perf/core-stack: the C library's OS calls from the core's stack go back to the OS's (core_stack_wrap.c, CS_WRAP_LD)
CS_WRAP_OBJ := $(ARM_OBJ)/src/core/sram/core_stack_wrap.o
# Issue #11: LAYOUT_SEED=N (N > 0) links the same objects in another order, a shuffle seeded with N, for the bench's
# noise band (tools/speed/noise_band.sh): what moves is what the ordering file leaves to the default script, so the
# same source gets another code and data placement. The cold SND objects and r3dx_* stay last (Makefile SND_COLD_SRCS, R3DX_SRCS). Empty or
# 0: the normal order. The program is relinked when the seed changes (build/arm-qemu/layout.txt).
LAYOUT_SEED ?=
ARM_COLD_OBJS := $(filter $(patsubst %,$(ARM_OBJ)/%.o,$(basename $(SND_COLD_SRCS) $(JIT_TPL_SRCS) $(R3DX_SRCS) $(R3DX_ARM_ASM) src/core/jit/jit_tpl_arm.S)),$(ARM_OBJS))
ifneq ($(filter-out 0,$(LAYOUT_SEED)),)
ifneq ($(shell echo '$(LAYOUT_SEED)' | grep -Ex '[0-9]+'),$(LAYOUT_SEED))
$(error LAYOUT_SEED must be a non-negative integer)
endif
ARM_LINK_OBJS := $(shell python3 -c 'import random, sys; a = sys.argv[2:]; random.Random(int(sys.argv[1])).shuffle(a); print(" ".join(a))' \
                   $(LAYOUT_SEED) $(filter-out $(ARM_COLD_OBJS),$(ARM_OBJS))) $(ARM_COLD_OBJS)
else
ARM_LINK_OBJS := $(ARM_OBJS)
endif
$(BUILD)/arm-qemu/nds4nspire.elf: $(ARM_OBJS) $(CS_WRAP_OBJ) $(SHIMS) $(BUILD)/arm-qemu/cpu.txt $(BUILD)/arm-qemu/layout.txt $(HOT_LD_ARM) $(BUILD)/arm-qemu/nds4nspire.elf.link
	$(ARM_LINK) $(ARM_LINK_OBJS) $(CS_WRAP_OBJ) $(SHIMS) $(ARM_LDFLAGS) -Wl,--wrap=fwrite,--wrap=fread $(CS_WRAP_LD) -o $@   # (M7 L2-1: sram_io_check)
-include $(ARM_OBJS:.o=.d)

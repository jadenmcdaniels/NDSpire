# M4: the emitter fuzz. block_interp's generator (tests/suites/block_interp/block_interp.c built with -DBI_JIT) on
# ARM: about 300K single instructions with random operands, each compiled by the JIT as a one-record block and run
# as translated code under qemu-arm -cpu arm926, against NooDS's interpreter on a second core: all registers and
# banks, CPSR/SPSRs, next PC, cycles and stores compared. It links the arm-qemu objects built with -DNDS_LOCKSTEP
# (build/arm-qemu/obj-block-ls, the objects of `make arm-qemu LOCKSTEP=1`): the interpreter's fast stores are logged
# there, so records the JIT hands to the interpreter compare too.
JF_OBJ  := $(BUILD)/arm-qemu/obj-block-ls
JF_OBJS := $(patsubst %,$(JF_OBJ)/%.o,$(basename $(NOODS_SRCS))) $(patsubst %.S,$(JF_OBJ)/%.o,$(G2D_ARM_ASM) $(JIT_ARM_ASM) $(CPU_ARM_ASM) $(R3DX_ARM_ASM))
ifneq ($(ARM_OBJ),$(JF_OBJ))
$(JF_OBJ)/%.o: %.c $(JF_OBJ)/.cflags
	@mkdir -p $(dir $@)
	$(ARM_CC) -std=gnu11 $(ARM_CFLAGS) -DNDS_LOCKSTEP -Wall -Wextra -Wno-unused-parameter $(INCLUDES) -MMD -MP -c $< -o $@
$(JF_OBJ)/%.o: %.cpp $(JF_OBJ)/.cxxflags
	@mkdir -p $(dir $@)
	$(ARM_CXX) $(ARM_CXXFLAGS) -DNDS_LOCKSTEP $(INCLUDES) -MMD -MP -c $< -o $@
$(JF_OBJ)/%.o: %.S $(JF_OBJ)/.asflags
	@mkdir -p $(dir $@)
	$(ARM_CC) $(ARCH) -I$(BUILD)/gen -Isrc/core/jit -MMD -MP -c $< -o $@
$(JF_OBJ)/src/core/jit/jit_stubs.o $(JF_OBJ)/src/core/jit/jit_tpl_arm.o: $(BUILD)/gen/jit_offsets.h src/core/jit/jit_config.h src/core/jit/jit_tpl.h
-include $(JF_OBJS:.o=.d)
endif
SUITE_jit_fuzz_SRCS     := tests/suites/block_interp/block_interp.c src/fe/rom_flat.c
SUITE_jit_fuzz_TARGET   := arm
SUITE_jit_fuzz_ARMOBJS   = $(JF_OBJS)
SUITE_jit_fuzz_LIBS     := -lstdc++
SUITE_jit_fuzz_CFLAGS   := -DBI_JIT -Wl,--wrap=time,--wrap=localtime
SUITE_jit_fuzz_BIGHEAP  := 1
SUITE_jit_fuzz_INC      := tests/suites/block_interp src/core/cpu src/noods
SUITE_jit_fuzz_ROMS := testroms

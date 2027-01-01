# WI-6: thumb2arm (1,179,648 cases). ARM only (qemu-arm -cpu arm926): the sandbox executes real ARM/Thumb code.
# The melonDS interpreter oracle (NDSPIRE_MELONDS, C++) is built into an archive by the rule below and linked in;
# without NDSPIRE_MELONDS the suite is skipped (SUITE_thumb2arm_ROMS := melonds).
ORA_DIR   := $(MELONDS_DIR)
ORA_CPP   := ARMInterpreter ARMInterpreter_ALU ARMInterpreter_Branch ARMInterpreter_LoadStore mel_oracle
ORA_LIB   := $(BUILD)/tests/arm/oracle/melonds_arm.a
ifeq ($(HAVE_melonds),1)
ORA_HDRS  := $(wildcard $(ORA_DIR)/*.h $(ORA_DIR)/shim/*.h)
$(ORA_LIB): $(addprefix $(ORA_DIR)/,$(addsuffix .cpp,$(ORA_CPP))) $(ORA_HDRS)
	@mkdir -p $(dir $@)/obj
	@for f in $(ORA_CPP); do $(ARM_CXX) -std=c++17 $(ARCH) -O2 -fno-exceptions -fno-rtti -w \
	    -I$(ORA_DIR)/shim -I$(ORA_DIR) -c $(ORA_DIR)/$$f.cpp -o $(dir $@)/obj/$$f.o || exit 1; done
	@rm -f $@ && arm-none-eabi-ar rcs $@ $(foreach f,$(ORA_CPP),$(dir $@)/obj/$(f).o)
endif

T2A_COMMON_INC := src/core/cpu $(if $(HAVE_melonds),$(ORA_DIR))

SUITE_thumb2arm_SRCS   := tests/suites/thumb2arm/thumb2arm.c tests/suites/thumb2arm/sandbox.S \
                          src/core/cpu/thumb2arm.c src/core/cpu/thumb2arm_arm.S $(if $(HAVE_melonds),$(ORA_LIB))
SUITE_thumb2arm_TARGET := arm
SUITE_thumb2arm_INC    := $(T2A_COMMON_INC)
SUITE_thumb2arm_ROMS   := melonds

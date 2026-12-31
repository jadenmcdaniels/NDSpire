# M3a: the block interpreter (src/core/cpu/interp*.c) against NooDS's interpreter, one instruction at a time on two
# cores (rockwrestler.nds direct-booted, then synthetic code and states), and (when NDSPIRE_MELONDS is set) against
# the melonDS interpreter for register-only ARM instructions. Host only. It links the CPU=block objects
# (build/pc/obj-block), built here whatever CPU= says.
BI_ORA_DIR := $(MELONDS_DIR)
BI_ORA_CPP := ARMInterpreter ARMInterpreter_ALU ARMInterpreter_Branch ARMInterpreter_LoadStore mel_oracle
BI_ORA_LIB := $(BUILD)/tests/host/oracle/melonds_arm.a
BI_CPU_SRCS := src/core/cpu/interp.c src/core/cpu/analyze.c src/core/cpu/scan_join.c src/core/cpu/thumb2arm.c \
               src/core/cpu/interp_glue.cpp src/core/jit/jit.c src/core/jit/jit_emit.c \
               src/core/jit/jit_tpl.c src/core/jit/jit_tpl_dev.cpp
BI_SRCS := $(filter-out $(BI_CPU_SRCS),$(NOODS_SRCS)) $(BI_CPU_SRCS)
BI_BLOCK_OBJS := $(patsubst %,$(BUILD)/pc/obj-block/%.o,$(basename $(BI_SRCS)))
ifneq ($(CPU),block)
BI_INC := $(filter-out -DNDS_CPU_BLOCK,$(INCLUDES)) -DNDS_CPU_BLOCK -DNDS_LOCKSTEP
$(BUILD)/pc/obj-block/%.o: %.cpp
	@mkdir -p $(dir $@)
	$(PC_CXX) $(PC_OPT) -std=c++11 -w $(BI_INC) -MMD -MP -c $< -o $@
$(BUILD)/pc/obj-block/%.o: %.c
	@mkdir -p $(dir $@)
	$(PC_CC) -std=gnu11 $(PC_OPT) -w $(BI_INC) -MMD -MP -c $< -o $@
-include $(BI_BLOCK_OBJS:.o=.d)
endif
ifeq ($(HAVE_melonds),1)
$(BI_ORA_LIB): $(addprefix $(BI_ORA_DIR)/,$(addsuffix .cpp,$(BI_ORA_CPP))) $(wildcard $(BI_ORA_DIR)/*.h $(BI_ORA_DIR)/shim/*.h) $(MELONDS_STAMP)
	@mkdir -p $(dir $@)/obj
	@for f in $(BI_ORA_CPP); do g++ -std=c++17 -O2 -fno-exceptions -fno-rtti -fpermissive -w \
	    -I$(BI_ORA_DIR)/shim -I$(BI_ORA_DIR) -c $(BI_ORA_DIR)/$$f.cpp -o $(dir $@)/obj/$$f.o || exit 1; done
	@rm -f $@ && ar rcs $@ $(foreach f,$(BI_ORA_CPP),$(dir $@)/obj/$(f).o)
endif
SUITE_block_interp_SRCS     := tests/suites/block_interp/block_interp.c src/fe/rom_flat.c
SUITE_block_interp_TARGET   := host
SUITE_block_interp_HOSTOBJS  = $(BI_BLOCK_OBJS) $(if $(HAVE_melonds),$(BI_ORA_LIB))
SUITE_block_interp_LIBS     := -lstdc++
SUITE_block_interp_CFLAGS   := -Wl,--wrap=time,--wrap=localtime $(if $(HAVE_melonds),-DHAVE_MELONDS_ORACLE=1)
SUITE_block_interp_INC      := tests/suites/block_interp $(if $(HAVE_melonds),$(BI_ORA_DIR)) src/core/cpu
SUITE_block_interp_ROMS := testroms
$(BUILD)/tests/host/block_interp/block_interp: $(MELONDS_STAMP)

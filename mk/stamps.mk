# Issue #102 (T3): make does not see a changed flag or a file that left a list. So each object directory has a stamp
# with the flags its objects are compiled with, each program one with its object list and link flags, and the objects
# and programs depend on them. A stamp is rewritten only when its text changes: a second make does nothing.
#
# The stamps are written while make reads this file (as cpu.txt and layout.txt), not by FORCE rules, so that `make -q`
# still says "up to date" (tests/check_gpu_deps.sh). A dry run (-n, -q) writes nothing: a stamp that would change gets
# FORCE as a prerequisite instead, so -n shows what a real make would do and leaves the tree as it was. The rules with
# STAMP_RECIPE below only run when a stamp is missing (`make clean pc`: clean takes away what was written above it).
# Each write goes through a file of its own and a rename: two makes in one checkout do not collide.
#
# What a stamp holds:
#   - the flags every object of the directory gets, with := after all of mk/*.mk (and VIEW_DEFS), so that a flag of one
#     object only can not leak into it under make -j;
#   - the flags only some objects get ($(ARM_OBJ)/x.o: ARM_CFLAGS += ...), and which objects: STAMP_RULES. They are in
#     the stamp of the whole directory because a file that leaves such a list is in no list that could name it;
#   - the compile recipes themselves: STAMP_CC.
# Not in it: pgo/profile.mk (its objects depend on the file, mk/pgo.mk). tests/check_stamps.sh checks all this.

STAMP_SQ = '$(subst ','\'',$(1))'
STAMP_WRITE_SH = f=$$1; v=$$2; mkdir -p "$${f%/*}"; t="$$f.tmp.$$$$"; printf '%s\n' "$$v" > "$$t" && \
    if cmp -s "$$t" "$$f" 2>/dev/null; then rm -f "$$t"; else mv -f "$$t" "$$f"; fi
STAMP_STALE_SH = printf '%s\n' "$$2" | cmp -s - "$$1" 2>/dev/null || printf '%s ' "$$1"
STAMP_CMD = u $(call STAMP_SQ,$(1)) $(call STAMP_SQ,$(2));
define STAMP_RECIPE
	@w() { $(STAMP_WRITE_SH); }; w $@ $(call STAMP_SQ,$(1))
endef

STAMP_MKS := Makefile $(filter-out mk/stamps.mk,$(wildcard mk/*.mk)) $(wildcard tests/suites/*/*.mk)
# $(call STAMP_RULES,VAR[,PATTERN]): every rule in the makefiles that sets VAR for some targets only (those whose line
# has PATTERN), with its variables expanded: the objects and the flags. A new rule of that kind is in without being
# named here.
STAMP_RULES = $(eval STAMP_RULES_ := $(shell sed -nE 's/[[:space:]]+\#.*//; /^[^\#[:space:]].*: *(private +)?$(1) *[+:?]?=/{/$(2)/p}' $(STAMP_MKS)))$(STAMP_RULES_)
# $(call STAMP_CC,FILE...): the compile recipes in these makefiles, as written
STAMP_CC = $(shell sed -nE 's/^\t(.* -c .*)/\1/p' $(1))
STAMP_ARM_C_RULES   := $(call STAMP_RULES,ARM_CFLAGS)
STAMP_ARM_CXX_RULES := $(call STAMP_RULES,ARM_CXXFLAGS)
STAMP_TNS_C_RULES   := $(call STAMP_RULES,TNS_CFLAGS) $(call STAMP_RULES,XFLAGS,TNS_OBJ)
STAMP_PC_X_RULES    := $(call STAMP_RULES,XFLAGS,pc.app)

# ---- PC (mk/host.mk, mk/app.mk) ----
STAMP_PC_CC           := $(call STAMP_CC,mk/host.mk)
STAMP_PC_CFLAGS       := $(PC_CC) $(PC_CFLAGS) $(STAMP_PC_CC)
STAMP_PC_CXXFLAGS     := $(PC_CXX) $(PC_CXXFLAGS) $(STAMP_PC_CC)
STAMP_APP_PC_CFLAGS   := $(PC_CC) $(PC_CFLAGS) $(APP_INCLUDES) $(STAMP_PC_X_RULES) $(call STAMP_CC,mk/app.mk)
STAMP_PC_HEADLESS_LNK := $(PC_LINK) $(PC_SAN) $(PC_OBJS) $(PC_LDEXTRA)
STAMP_PC_APP_LNK      := $(PC_LINK) $(PC_SAN) $(APP_PC_OBJS) $(PC_CORE_OBJS) $(PC_OBJ)/src/core/sram/sram_iowrap.o $(PC_LDEXTRA) $(APP_PC_LD)

STAMP_CMDS := \
    $(call STAMP_CMD,$(PC_OBJ)/.cflags,$(STAMP_PC_CFLAGS)) \
    $(call STAMP_CMD,$(PC_OBJ)/.cxxflags,$(STAMP_PC_CXXFLAGS)) \
    $(call STAMP_CMD,$(BUILD)/pc/app/.cflags,$(STAMP_APP_PC_CFLAGS)) \
    $(call STAMP_CMD,$(BUILD)/pc/nds4nspire-headless.link,$(STAMP_PC_HEADLESS_LNK)) \
    $(call STAMP_CMD,$(BUILD)/pc/nds4nspire.link,$(STAMP_PC_APP_LNK))

$(PC_OBJ)/.cflags:
	$(call STAMP_RECIPE,$(STAMP_PC_CFLAGS))
$(PC_OBJ)/.cxxflags:
	$(call STAMP_RECIPE,$(STAMP_PC_CXXFLAGS))
$(BUILD)/pc/app/.cflags:
	$(call STAMP_RECIPE,$(STAMP_APP_PC_CFLAGS))
$(BUILD)/pc/nds4nspire-headless.link:
	$(call STAMP_RECIPE,$(STAMP_PC_HEADLESS_LNK))
$(BUILD)/pc/nds4nspire.link:
	$(call STAMP_RECIPE,$(STAMP_PC_APP_LNK))

# ---- ARM QEMU (mk/arm-qemu.mk) ----
STAMP_ARM_CC          := $(call STAMP_CC,mk/arm-qemu.mk)
STAMP_ARM_CFLAGS      := $(ARM_CC) $(ARM_CFLAGS) $(INCLUDES) $(STAMP_ARM_C_RULES) $(STAMP_ARM_CC)
STAMP_ARM_CXXFLAGS    := $(ARM_CXX) $(ARM_CXXFLAGS) $(INCLUDES) $(STAMP_ARM_CXX_RULES) $(STAMP_ARM_CC)
STAMP_ARM_ASFLAGS     := $(ARM_CC) $(ARCH) $(STAMP_ARM_CC)
STAMP_ARM_SHIM_CFLAGS := $(ARM_CC) $(ARM_CXX) $(ARCH) $(STAMP_ARM_CC)
STAMP_ARM_LNK         := $(ARM_LINK) $(ARM_LINK_OBJS) $(CS_WRAP_OBJ) $(SHIMS) $(ARM_LDFLAGS) $(CS_WRAP_LD)

STAMP_CMDS += \
    $(call STAMP_CMD,$(ARM_OBJ)/.cflags,$(STAMP_ARM_CFLAGS)) \
    $(call STAMP_CMD,$(ARM_OBJ)/.cxxflags,$(STAMP_ARM_CXXFLAGS)) \
    $(call STAMP_CMD,$(ARM_OBJ)/.asflags,$(STAMP_ARM_ASFLAGS)) \
    $(call STAMP_CMD,$(BUILD)/arm-qemu/shim/.cflags,$(STAMP_ARM_SHIM_CFLAGS)) \
    $(call STAMP_CMD,$(BUILD)/arm-qemu/nds4nspire.elf.link,$(STAMP_ARM_LNK))

$(ARM_OBJ)/.cflags:
	$(call STAMP_RECIPE,$(STAMP_ARM_CFLAGS))
$(ARM_OBJ)/.cxxflags:
	$(call STAMP_RECIPE,$(STAMP_ARM_CXXFLAGS))
$(ARM_OBJ)/.asflags:
	$(call STAMP_RECIPE,$(STAMP_ARM_ASFLAGS))
$(BUILD)/arm-qemu/shim/.cflags:
	$(call STAMP_RECIPE,$(STAMP_ARM_SHIM_CFLAGS))
$(BUILD)/arm-qemu/nds4nspire.elf.link:
	$(call STAMP_RECIPE,$(STAMP_ARM_LNK))

# ---- ARM PGO & arm-autotest (mk/arm-pgo.mk) ----
ifneq ($(ARMP_OBJ),)
STAMP_ARMP_CC       := $(call STAMP_CC,mk/arm-pgo.mk)
STAMP_ARMP_CFLAGS   := PGO=$(PGO) $(ARM_CC) $(ARM_CFLAGS) $(INCLUDES) $(STAMP_ARM_C_RULES) $(STAMP_ARMP_CC)
STAMP_ARMP_CXXFLAGS := PGO=$(PGO) $(ARM_CXX) $(ARM_CXXFLAGS) $(INCLUDES) $(STAMP_ARM_CXX_RULES) $(STAMP_ARMP_CC)
STAMP_ARMP_ASFLAGS  := $(ARM_CC) $(ARCH) $(STAMP_ARMP_CC)
STAMP_ARMP_LNK      := $(ARM_LINK) $(ARMP_LINK_OBJS) $(ARMP_WRAP_OBJ) $(SHIMS) $(subst $(HOT_LD_ARM),$(HOT_LD_ARMP),$(ARM_LDFLAGS)) $(CS_WRAP_LD)
STAMP_ARMA_CFLAGS   := $(ARM_CC) $(ARM_CFLAGS) $(INCLUDES) $(APP_INCLUDES) $(STAMP_ARMP_CC)
STAMP_ARMA_LNK      := $(ARM_LINK) $(ARMA_ROM) $(ARMA_LINK) $(ARMP_WRAP_OBJ) $(SHIMS) $(subst $(HOT_LD_ARM),$(HOT_LD_ARMP),$(ARM_LDFLAGS)) $(CS_WRAP_LD)

STAMP_CMDS += \
    $(call STAMP_CMD,$(ARMP_OBJ)/.cflags,$(STAMP_ARMP_CFLAGS)) \
    $(call STAMP_CMD,$(ARMP_OBJ)/.cxxflags,$(STAMP_ARMP_CXXFLAGS)) \
    $(call STAMP_CMD,$(ARMP_OBJ)/.asflags,$(STAMP_ARMP_ASFLAGS)) \
    $(call STAMP_CMD,$(BUILD)/arm-pgo/nds4nspire.elf.link,$(STAMP_ARMP_LNK)) \
    $(call STAMP_CMD,$(ARMA_DIR)/.cflags,$(STAMP_ARMA_CFLAGS)) \
    $(call STAMP_CMD,$(ARMA_DIR)/nds4nspire.elf.link,$(STAMP_ARMA_LNK))

$(ARMP_OBJ)/.cflags:
	$(call STAMP_RECIPE,$(STAMP_ARMP_CFLAGS))
$(ARMP_OBJ)/.cxxflags:
	$(call STAMP_RECIPE,$(STAMP_ARMP_CXXFLAGS))
$(ARMP_OBJ)/.asflags:
	$(call STAMP_RECIPE,$(STAMP_ARMP_ASFLAGS))
$(BUILD)/arm-pgo/nds4nspire.elf.link:
	$(call STAMP_RECIPE,$(STAMP_ARMP_LNK))
$(ARMA_DIR)/.cflags:
	$(call STAMP_RECIPE,$(STAMP_ARMA_CFLAGS))
$(ARMA_DIR)/nds4nspire.elf.link:
	$(call STAMP_RECIPE,$(STAMP_ARMA_LNK))
endif

# ---- Calculator TNS & tns-autotest (mk/tns.mk) ----
STAMP_TNS_CC        := $(call STAMP_CC,mk/tns.mk)
STAMP_TNS_CFLAGS    := PGO=$(PGO) $(TNS_CC) $(TNS_CFLAGS) $(STAMP_TNS_C_RULES) $(STAMP_TNS_CC)
STAMP_TNS_CXXFLAGS  := PGO=$(PGO) $(TNS_CXX) $(ARM_CXXFLAGS) $(INCLUDES) $(STAMP_ARM_CXX_RULES) $(STAMP_TNS_CC)
STAMP_TNS_ASFLAGS   := $(TNS_CC) $(ARCH) $(STAMP_TNS_CC)
STAMP_TNS_LNK       := PGO=$(PGO) $(TNS_LD) $(TNS_OBJS) $(TNS_LDFLAGS) $(HOT_LD_TNS)
STAMP_AUTOTEST_LNK  := PGO=$(PGO) $(TNS_LD) $(AUTOTEST_OBJS) $(TNS_LDFLAGS) $(HOT_LD_TNS)

# .sound (tests read it): SOUND's own stamp, which had a FORCE rule before, so that -n and -q took every object of the
# frontend for out of date
STAMP_CMDS += $(foreach f,$(BUILD)/pc/app/.sound $(BUILD)/tns/.sound,$(call STAMP_CMD,$(f),SOUND=$(SOUND)))
$(BUILD)/pc/app/.sound $(BUILD)/tns/.sound:
	$(call STAMP_RECIPE,SOUND=$(SOUND))

STAMP_CMDS += \
    $(call STAMP_CMD,$(TNS_OBJ)/.cflags,$(STAMP_TNS_CFLAGS)) \
    $(call STAMP_CMD,$(TNS_OBJ)/.cxxflags,$(STAMP_TNS_CXXFLAGS)) \
    $(call STAMP_CMD,$(TNS_OBJ)/.asflags,$(STAMP_TNS_ASFLAGS)) \
    $(call STAMP_CMD,$(BUILD)/tns/nds4nspire.elf.link,$(STAMP_TNS_LNK)) \
    $(call STAMP_CMD,$(BUILD)/tns/autotest.elf.link,$(STAMP_AUTOTEST_LNK))

$(TNS_OBJ)/.cflags:
	$(call STAMP_RECIPE,$(STAMP_TNS_CFLAGS))
$(TNS_OBJ)/.cxxflags:
	$(call STAMP_RECIPE,$(STAMP_TNS_CXXFLAGS))
$(TNS_OBJ)/.asflags:
	$(call STAMP_RECIPE,$(STAMP_TNS_ASFLAGS))
$(BUILD)/tns/nds4nspire.elf.link:
	$(call STAMP_RECIPE,$(STAMP_TNS_LNK))
$(BUILD)/tns/autotest.elf.link:
	$(call STAMP_RECIPE,$(STAMP_AUTOTEST_LNK))

# ---- Present & calibration models (mk/present-model.mk) ----
STAMP_MODEL_CC         := $(call STAMP_CC,mk/present-model.mk)
STAMP_PRESENT_CFLAGS   := $(ARM_CC) $(ARM_CFLAGS) $(INCLUDES) $(APP_INCLUDES) $(STAMP_MODEL_CC)
STAMP_PRESENT_LNK      := $(ARM_LINK) $(PRESENT_OBJS) $(filter-out $(ARM_OBJ)/src/fe/headless_main.o,$(ARM_OBJS)) $(CS_WRAP_OBJ) $(SHIMS) $(ARM_LDFLAGS) $(CS_WRAP_LD)
STAMP_CALIB_PC_CFLAGS  := $(PC_CC) $(PC_CFLAGS) $(APP_INCLUDES) $(STAMP_MODEL_CC)
STAMP_CALIB_ARM_CFLAGS := $(ARM_CC) $(ARM_CFLAGS) $(INCLUDES) $(APP_INCLUDES) $(STAMP_MODEL_CC)
STAMP_CALIB_PC_LNK     := $(PC_LINK) $(PC_SAN) $(CALIB_PC_OBJS) $(filter-out $(addprefix $(PC_OBJ)/,$(CALIB_FILTER)),$(PC_OBJS)) $(PC_LDEXTRA)
STAMP_CALIB_ARM_LNK    := $(ARM_LINK) $(CALIB_ARM_OBJS) $(filter-out $(PRESENT_DIR)/src/fe/headless_main.o,$(PRESENT_OBJS)) $(filter-out $(addprefix $(ARM_OBJ)/,$(CALIB_FILTER)),$(ARM_OBJS)) $(CS_WRAP_OBJ) $(SHIMS) $(ARM_LDFLAGS) $(CS_WRAP_LD)

STAMP_CMDS += \
    $(call STAMP_CMD,$(PRESENT_DIR)/.cflags,$(STAMP_PRESENT_CFLAGS)) \
    $(call STAMP_CMD,$(PRESENT_DIR)/nds4nspire.elf.link,$(STAMP_PRESENT_LNK)) \
    $(call STAMP_CMD,$(CALIB_DIR)/pc/.cflags,$(STAMP_CALIB_PC_CFLAGS)) \
    $(call STAMP_CMD,$(CALIB_DIR)/arm/.cflags,$(STAMP_CALIB_ARM_CFLAGS)) \
    $(call STAMP_CMD,$(CALIB_DIR)/headless.link,$(STAMP_CALIB_PC_LNK)) \
    $(call STAMP_CMD,$(CALIB_DIR)/nds4nspire.elf.link,$(STAMP_CALIB_ARM_LNK))

$(PRESENT_DIR)/.cflags:
	$(call STAMP_RECIPE,$(STAMP_PRESENT_CFLAGS))
$(PRESENT_DIR)/nds4nspire.elf.link:
	$(call STAMP_RECIPE,$(STAMP_PRESENT_LNK))
$(CALIB_DIR)/pc/.cflags:
	$(call STAMP_RECIPE,$(STAMP_CALIB_PC_CFLAGS))
$(CALIB_DIR)/arm/.cflags:
	$(call STAMP_RECIPE,$(STAMP_CALIB_ARM_CFLAGS))
$(CALIB_DIR)/headless.link:
	$(call STAMP_RECIPE,$(STAMP_CALIB_PC_LNK))
$(CALIB_DIR)/nds4nspire.elf.link:
	$(call STAMP_RECIPE,$(STAMP_CALIB_ARM_LNK))

# ---- Suite-private object builds (jit_fuzz.mk, block_interp.mk) ----
ifneq ($(ARM_OBJ),$(JF_OBJ))
STAMP_JF_CC       := $(call STAMP_CC,tests/suites/jit_fuzz/jit_fuzz.mk)
STAMP_JF_CFLAGS   := $(ARM_CC) $(ARM_CFLAGS) $(INCLUDES) $(STAMP_ARM_C_RULES) $(STAMP_JF_CC)
STAMP_JF_CXXFLAGS := $(ARM_CXX) $(ARM_CXXFLAGS) $(INCLUDES) $(STAMP_ARM_CXX_RULES) $(STAMP_JF_CC)
STAMP_JF_ASFLAGS  := $(ARM_CC) $(ARCH) $(STAMP_JF_CC)
ifneq ($(filter test-build $(BUILD)/tests/% $(JF_OBJ)/%,$(MAKECMDGOALS)),)
STAMP_CMDS += \
    $(call STAMP_CMD,$(JF_OBJ)/.cflags,$(STAMP_JF_CFLAGS)) \
    $(call STAMP_CMD,$(JF_OBJ)/.cxxflags,$(STAMP_JF_CXXFLAGS)) \
    $(call STAMP_CMD,$(JF_OBJ)/.asflags,$(STAMP_JF_ASFLAGS))
endif
$(JF_OBJ)/.cflags:
	$(call STAMP_RECIPE,$(STAMP_JF_CFLAGS))
$(JF_OBJ)/.cxxflags:
	$(call STAMP_RECIPE,$(STAMP_JF_CXXFLAGS))
$(JF_OBJ)/.asflags:
	$(call STAMP_RECIPE,$(STAMP_JF_ASFLAGS))
endif

ifneq ($(CPU),block)
STAMP_BI_CC       := $(call STAMP_CC,tests/suites/block_interp/block_interp.mk)
STAMP_BI_CFLAGS   := $(PC_CC) $(PC_OPT) $(PC_SAN) $(BI_INC) $(STAMP_BI_CC)
STAMP_BI_CXXFLAGS := $(PC_CXX) $(PC_OPT) $(PC_SAN) $(BI_INC) $(STAMP_BI_CC)
$(patsubst %.c,$(BUILD)/pc/obj-block/%.o,$(filter %.c,$(BI_SRCS))): $(BUILD)/pc/obj-block/.cflags
$(patsubst %.cpp,$(BUILD)/pc/obj-block/%.o,$(filter %.cpp,$(BI_SRCS))): $(BUILD)/pc/obj-block/.cxxflags
ifneq ($(filter test-build $(BUILD)/tests/% $(BUILD)/pc/obj-block/%,$(MAKECMDGOALS)),)
STAMP_CMDS += \
    $(call STAMP_CMD,$(BUILD)/pc/obj-block/.cflags,$(STAMP_BI_CFLAGS)) \
    $(call STAMP_CMD,$(BUILD)/pc/obj-block/.cxxflags,$(STAMP_BI_CXXFLAGS))
endif
$(BUILD)/pc/obj-block/.cflags:
	$(call STAMP_RECIPE,$(STAMP_BI_CFLAGS))
$(BUILD)/pc/obj-block/.cxxflags:
	$(call STAMP_RECIPE,$(STAMP_BI_CXXFLAGS))
endif

# Objects a suite compiles for itself, with the core's flags (SUITE_<name>_HOSTOBJS / _ARMOBJS under $(BUILD)/tests/obj)
STAMP_OWN_HOST := $(sort $(filter $(BUILD)/tests/obj/%,$(foreach s,$(ALL_SUITES),$(SUITE_$(s)_HOSTOBJS))))
STAMP_OWN_ARM  := $(sort $(filter $(BUILD)/tests/obj/%,$(foreach s,$(ALL_SUITES),$(SUITE_$(s)_ARMOBJS))))
ifneq ($(STAMP_OWN_HOST),)
$(STAMP_OWN_HOST): $(PC_OBJ)/.cflags $(PC_OBJ)/.cxxflags
endif
ifneq ($(STAMP_OWN_ARM),)
$(STAMP_OWN_ARM): $(ARM_OBJ)/.cflags $(ARM_OBJ)/.cxxflags
endif
$(ORA_LIB): $(BUILD)/arm-qemu/shim/.cflags   # (the melonDS interpreter, tests/suites/thumb2arm: ARM_CXX and ARCH)

# ---- The bench programs, each compiled and linked by one command (mk/app.mk, tools/bench/bench.mk) ----
STAMP_BENCH := $(ARM_CC) $(ARM_CXX) $(ARM_CFLAGS) $(ARM_CXXFLAGS) $(ARM_LDFLAGS) $(R3D_BENCH_DEFS) $(UA_DIR) \
    $(sort $(wildcard src/video/*.c src/video/*.S)) $(R3D_BENCH_SRCS) $(GEOM_BENCH_SRCS)
STAMP_CMDS += $(call STAMP_CMD,$(BUILD)/bench/.flags,$(STAMP_BENCH))
$(BUILD)/bench/.flags:
	$(call STAMP_RECIPE,$(STAMP_BENCH))
$(BUILD)/bench/fe_bench.elf $(BUILD)/bench/snd_bench.elf $(BUILD)/bench/bench.elf $(BUILD)/bench/g2d_bench.elf \
$(BUILD)/r3dbench/r3dbench.elf $(BUILD)/geombench/geombench.elf: $(BUILD)/bench/.flags

# ---- Per-suite link/compile stamps (Makefile SUITE_RULES) ----
# Sync only the suites requested by MAKECMDGOALS so `make pc` does not create 70+ test directories.
STAMP_GOAL_SUITES := $(foreach g,$(filter $(BUILD)/tests/host/% $(BUILD)/tests/arm/%,$(MAKECMDGOALS)),$(word 4,$(subst /, ,$(patsubst $(BUILD)/%,x/%,$(g)))))
STAMP_SUITES := $(sort $(if $(filter test-build,$(MAKECMDGOALS)),$(SEL_SET)) $(filter $(ALL_SUITES),$(STAMP_GOAL_SUITES)))
STAMP_CMDS += $(foreach s,$(STAMP_SUITES),\
    $(if $(filter host,$(SUITE_$(s)_TARGET)),$(call STAMP_CMD,$(BUILD)/tests/host/$(s)/.flags,$(HOST_TEST_CFLAGS) $(SUITE_$(s)_CFLAGS) $(SUITE_$(s)_INC) $(SUITE_$(s)_SRCS) $(SUITE_$(s)_HOSTOBJS) $(SUITE_$(s)_LIBS))) \
    $(if $(filter arm,$(SUITE_$(s)_TARGET)),$(call STAMP_CMD,$(BUILD)/tests/arm/$(s)/.flags,$(ARM_CC) $(ARM_CFLAGS) $(TEST_ROM_DEFS) $(SUITE_$(s)_CFLAGS) $(SUITE_$(s)_INC) $(SUITE_$(s)_SRCS) $(SUITE_$(s)_ARMOBJS) $(SUITE_$(s)_BIGHEAP) $(ARM_LDFLAGS) $(SUITE_$(s)_LIBS))))

# -n or -q among make's one-letter options (its first word: the manual's idiom)
STAMP_DRY := $(findstring n,$(firstword -$(MAKEFLAGS)))$(findstring q,$(firstword -$(MAKEFLAGS)))
ifneq ($(strip $(MAKECMDGOALS)),clean)
ifeq ($(STAMP_DRY),)
$(shell u() { $(STAMP_WRITE_SH); }; $(STAMP_CMDS))
else
STAMP_STALE := $(shell u() { $(STAMP_STALE_SH); }; $(STAMP_CMDS))
ifneq ($(strip $(STAMP_STALE)),)
$(STAMP_STALE): FORCE
endif
endif
endif

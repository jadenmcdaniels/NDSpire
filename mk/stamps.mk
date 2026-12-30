# Issue #102 (T3): track compiler flags and link object lists in stamp files touched only when they change.
# Objects depend on their flags stamp; each linked binary depends on its link stamp (object list + flags).
# Stamps are synced at parse time via $(shell ...) (like cpu.txt / layout.txt) rather than FORCE prerequisites so
# `make -q` still reports up-to-date targets cleanly (tests/check_gpu_deps.sh). Each write uses a process-unique
# temp file ($f.tmp.$$) and atomic rename so parallel makes in one checkout never collide.
# Snapshotted here with := after all mk/*.mk, suite rules, and global flag appends so per-object target-specific
# overrides elsewhere can never leak into a stamp.

STAMP_SQ = '$(subst ','\'',$(1))'
define STAMP_SYNC_SH
u() { \
  f=$$1; v=$$2; \
  mkdir -p "$${f%/*}"; \
  t="$$f.tmp.$$$$"; \
  printf '%s\n' "$$v" > "$$t" && \
  if cmp -s "$$t" "$$f" 2>/dev/null; then rm -f "$$t"; else mv -f "$$t" "$$f"; fi; \
};
endef
STAMP_CMD = u $(call STAMP_SQ,$(1)) $(call STAMP_SQ,$(2));
define STAMP_RECIPE
	@mkdir -p $(dir $@)
	@t="$@.tmp.$$$$"; printf '%s\n' $(call STAMP_SQ,$(1)) > "$$t" && \
	    (cmp -s "$$t" $@ 2>/dev/null && rm -f "$$t" || mv -f "$$t" $@)
endef

# ---- PC (mk/host.mk, mk/app.mk) ----
STAMP_PC_CFLAGS       := $(PC_CC) $(PC_CFLAGS)
STAMP_PC_CXXFLAGS     := $(PC_CXX) $(PC_CXXFLAGS)
STAMP_APP_PC_CFLAGS   := $(PC_CC) $(PC_CFLAGS) $(APP_INCLUDES)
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
STAMP_ARM_CFLAGS      := $(ARM_CC) $(ARM_CFLAGS) $(INCLUDES)
STAMP_ARM_CXXFLAGS    := $(ARM_CXX) $(ARM_CXXFLAGS) $(INCLUDES)
STAMP_ARM_ASFLAGS     := $(ARM_CC) $(ARCH)
STAMP_ARM_SHIM_CFLAGS := $(ARM_CC) $(ARCH)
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
STAMP_ARMP_CFLAGS   := PGO=$(PGO) $(ARM_CC) $(ARM_CFLAGS) $(INCLUDES)
STAMP_ARMP_CXXFLAGS := PGO=$(PGO) $(ARM_CXX) $(ARM_CXXFLAGS) $(INCLUDES)
STAMP_ARMP_ASFLAGS  := $(ARM_CC) $(ARCH)
STAMP_ARMP_LNK      := $(ARM_LINK) $(ARMP_LINK_OBJS) $(ARMP_WRAP_OBJ) $(SHIMS) $(subst $(HOT_LD_ARM),$(HOT_LD_ARMP),$(ARM_LDFLAGS)) $(CS_WRAP_LD)
STAMP_ARMA_CFLAGS   := $(ARM_CC) $(ARM_CFLAGS) $(INCLUDES) $(APP_INCLUDES)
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
STAMP_TNS_CFLAGS    := PGO=$(PGO) RELEASE=$(RELEASE) $(TNS_CC) $(TNS_CFLAGS)
STAMP_TNS_CXXFLAGS  := PGO=$(PGO) RELEASE=$(RELEASE) $(TNS_CXX) $(ARM_CXXFLAGS) $(INCLUDES)
STAMP_TNS_ASFLAGS   := $(TNS_CC) $(ARCH)
STAMP_TNS_LNK       := PGO=$(PGO) $(TNS_LD) $(TNS_OBJS) $(TNS_LDFLAGS) $(HOT_LD_TNS)
STAMP_AUTOTEST_LNK  := PGO=$(PGO) $(TNS_LD) $(AUTOTEST_OBJS) $(TNS_LDFLAGS) $(HOT_LD_TNS)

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
STAMP_PRESENT_CFLAGS   := $(ARM_CC) $(ARM_CFLAGS) $(INCLUDES) $(APP_INCLUDES)
STAMP_PRESENT_LNK      := $(ARM_LINK) $(PRESENT_OBJS) $(filter-out $(ARM_OBJ)/src/fe/headless_main.o,$(ARM_OBJS)) $(CS_WRAP_OBJ) $(SHIMS) $(ARM_LDFLAGS) $(CS_WRAP_LD)
STAMP_CALIB_PC_CFLAGS  := $(PC_CC) $(PC_CFLAGS) $(APP_INCLUDES)
STAMP_CALIB_ARM_CFLAGS := $(ARM_CC) $(ARM_CFLAGS) $(INCLUDES) $(APP_INCLUDES)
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
STAMP_JF_CFLAGS   := $(ARM_CC) $(ARM_CFLAGS) -DNDS_LOCKSTEP $(INCLUDES)
STAMP_JF_CXXFLAGS := $(ARM_CXX) $(ARM_CXXFLAGS) -DNDS_LOCKSTEP $(INCLUDES)
STAMP_JF_ASFLAGS  := $(ARM_CC) $(ARCH)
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
STAMP_BI_CFLAGS   := $(PC_CC) -std=gnu11 $(PC_OPT) -w $(BI_INC)
STAMP_BI_CXXFLAGS := $(PC_CXX) $(PC_OPT) -std=c++11 -w $(BI_INC)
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

# ---- Per-suite link/compile stamps (Makefile SUITE_RULES) ----
# Sync only the suites requested by MAKECMDGOALS so `make pc` does not create 70+ test directories.
STAMP_GOAL_SUITES := $(foreach g,$(filter $(BUILD)/tests/host/% $(BUILD)/tests/arm/%,$(MAKECMDGOALS)),$(word 4,$(subst /, ,$(patsubst $(BUILD)/%,x/%,$(g)))))
STAMP_SUITES := $(sort $(if $(filter test-build,$(MAKECMDGOALS)),$(SEL_SET)) $(filter $(ALL_SUITES),$(STAMP_GOAL_SUITES)))
STAMP_CMDS += $(foreach s,$(STAMP_SUITES),\
    $(if $(filter host,$(SUITE_$(s)_TARGET)),$(call STAMP_CMD,$(BUILD)/tests/host/$(s)/.flags,$(HOST_TEST_CFLAGS) $(SUITE_$(s)_CFLAGS) $(SUITE_$(s)_INC) $(SUITE_$(s)_SRCS) $(SUITE_$(s)_HOSTOBJS) $(SUITE_$(s)_LIBS))) \
    $(if $(filter arm,$(SUITE_$(s)_TARGET)),$(call STAMP_CMD,$(BUILD)/tests/arm/$(s)/.flags,$(ARM_CC) $(ARM_CFLAGS) $(TEST_ROM_DEFS) $(SUITE_$(s)_CFLAGS) $(SUITE_$(s)_INC) $(SUITE_$(s)_SRCS) $(SUITE_$(s)_ARMOBJS) $(SUITE_$(s)_BIGHEAP) $(ARM_LDFLAGS) $(SUITE_$(s)_LIBS))))

ifneq ($(strip $(MAKECMDGOALS)),clean)
$(shell $(STAMP_SYNC_SH) $(STAMP_CMDS))
endif

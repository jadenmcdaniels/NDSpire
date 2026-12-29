# Issue #102 (T3): track compiler flags and link object lists in stamp files touched only when they change.
# Objects depend on their flags stamp; each linked binary depends on its link stamp (object list + flags).
# Snapshotted here with := after all mk/*.mk and global flag appends (e.g. VIEW_DEFS) so per-object
# target-specific overrides elsewhere can never leak into a stamp recipe under parallel make.

STAMP_SQ = '$(subst ','\'',$(1))'
define STAMP_UPDATE
	@mkdir -p $(dir $@)
	@printf '%s\n' $(call STAMP_SQ,$(1)) > $@.new && (cmp -s $@.new $@ && rm -f $@.new || mv -f $@.new $@)
endef

# ---- PC (mk/host.mk, mk/app.mk) ----
STAMP_PC_CFLAGS       := $(PC_CC) $(PC_CFLAGS)
STAMP_PC_CXXFLAGS     := $(PC_CXX) $(PC_CXXFLAGS)
STAMP_APP_PC_CFLAGS   := $(PC_CC) $(PC_CFLAGS) $(APP_INCLUDES)
STAMP_PC_HEADLESS_LNK := $(PC_LINK) $(PC_SAN) $(PC_OBJS) $(PC_LDEXTRA)
STAMP_PC_APP_LNK      := $(PC_LINK) $(PC_SAN) $(APP_PC_OBJS) $(PC_CORE_OBJS) $(PC_OBJ)/src/core/sram/sram_iowrap.o $(PC_LDEXTRA) $(APP_PC_LD)

$(PC_OBJ)/.cflags: FORCE
	$(call STAMP_UPDATE,$(STAMP_PC_CFLAGS))
$(PC_OBJ)/.cxxflags: FORCE
	$(call STAMP_UPDATE,$(STAMP_PC_CXXFLAGS))
$(BUILD)/pc/app/.cflags: FORCE
	$(call STAMP_UPDATE,$(STAMP_APP_PC_CFLAGS))
$(BUILD)/pc/nds4nspire-headless.link: FORCE
	$(call STAMP_UPDATE,$(STAMP_PC_HEADLESS_LNK))
$(BUILD)/pc/nds4nspire.link: FORCE
	$(call STAMP_UPDATE,$(STAMP_PC_APP_LNK))

# ---- ARM QEMU (mk/arm-qemu.mk) ----
STAMP_ARM_CFLAGS   := $(ARM_CC) $(ARM_CFLAGS) $(INCLUDES)
STAMP_ARM_CXXFLAGS := $(ARM_CXX) $(ARM_CXXFLAGS) $(INCLUDES)
STAMP_ARM_ASFLAGS  := $(ARM_CC) $(ARCH)
STAMP_ARM_LNK      := $(ARM_LINK) $(ARM_LINK_OBJS) $(CS_WRAP_OBJ) $(SHIMS) $(ARM_LDFLAGS) $(CS_WRAP_LD)

$(ARM_OBJ)/.cflags: FORCE
	$(call STAMP_UPDATE,$(STAMP_ARM_CFLAGS))
$(ARM_OBJ)/.cxxflags: FORCE
	$(call STAMP_UPDATE,$(STAMP_ARM_CXXFLAGS))
$(ARM_OBJ)/.asflags: FORCE
	$(call STAMP_UPDATE,$(STAMP_ARM_ASFLAGS))
$(BUILD)/arm-qemu/nds4nspire.elf.link: FORCE
	$(call STAMP_UPDATE,$(STAMP_ARM_LNK))

# ---- ARM PGO & arm-autotest (mk/arm-pgo.mk) ----
ifneq ($(ARMP_OBJ),)
STAMP_ARMP_CFLAGS   := PGO=$(PGO) $(ARM_CC) $(ARM_CFLAGS) $(INCLUDES)
STAMP_ARMP_CXXFLAGS := PGO=$(PGO) $(ARM_CXX) $(ARM_CXXFLAGS) $(INCLUDES)
STAMP_ARMP_ASFLAGS  := $(ARM_CC) $(ARCH)
STAMP_ARMP_LNK      := $(ARM_LINK) $(ARMP_LINK_OBJS) $(ARMP_WRAP_OBJ) $(SHIMS) $(subst $(HOT_LD_ARM),$(HOT_LD_ARMP),$(ARM_LDFLAGS)) $(CS_WRAP_LD)
STAMP_ARMA_CFLAGS   := $(ARM_CC) $(ARM_CFLAGS) $(INCLUDES) $(APP_INCLUDES)
STAMP_ARMA_LNK      := $(ARM_LINK) $(ARMA_ROM) $(ARMA_LINK) $(ARMP_WRAP_OBJ) $(SHIMS) $(subst $(HOT_LD_ARM),$(HOT_LD_ARMP),$(ARM_LDFLAGS)) $(CS_WRAP_LD)

$(ARMP_OBJ)/.cflags: FORCE
	$(call STAMP_UPDATE,$(STAMP_ARMP_CFLAGS))
$(ARMP_OBJ)/.cxxflags: FORCE
	$(call STAMP_UPDATE,$(STAMP_ARMP_CXXFLAGS))
$(ARMP_OBJ)/.asflags: FORCE
	$(call STAMP_UPDATE,$(STAMP_ARMP_ASFLAGS))
$(BUILD)/arm-pgo/nds4nspire.elf.link: FORCE
	$(call STAMP_UPDATE,$(STAMP_ARMP_LNK))
$(ARMA_DIR)/.cflags: FORCE
	$(call STAMP_UPDATE,$(STAMP_ARMA_CFLAGS))
$(ARMA_DIR)/nds4nspire.elf.link: FORCE
	$(call STAMP_UPDATE,$(STAMP_ARMA_LNK))
endif

# ---- Calculator TNS & tns-autotest (mk/tns.mk) ----
STAMP_TNS_CFLAGS    := PGO=$(PGO) RELEASE=$(RELEASE) $(TNS_CC) $(TNS_CFLAGS)
STAMP_TNS_CXXFLAGS  := PGO=$(PGO) RELEASE=$(RELEASE) $(TNS_CXX) $(ARM_CXXFLAGS) $(INCLUDES)
STAMP_TNS_ASFLAGS   := $(TNS_CC) $(ARCH)
STAMP_TNS_LNK       := PGO=$(PGO) $(TNS_LD) $(TNS_OBJS) $(TNS_LDFLAGS) $(HOT_LD_TNS)
STAMP_AUTOTEST_LNK  := PGO=$(PGO) $(TNS_LD) $(AUTOTEST_OBJS) $(TNS_LDFLAGS) $(HOT_LD_TNS)

$(TNS_OBJ)/.cflags: FORCE
	$(call STAMP_UPDATE,$(STAMP_TNS_CFLAGS))
$(TNS_OBJ)/.cxxflags: FORCE
	$(call STAMP_UPDATE,$(STAMP_TNS_CXXFLAGS))
$(TNS_OBJ)/.asflags: FORCE
	$(call STAMP_UPDATE,$(STAMP_TNS_ASFLAGS))
$(BUILD)/tns/nds4nspire.elf.link: FORCE
	$(call STAMP_UPDATE,$(STAMP_TNS_LNK))
$(BUILD)/tns/autotest.elf.link: FORCE
	$(call STAMP_UPDATE,$(STAMP_AUTOTEST_LNK))

# ---- Present & calibration models (mk/present-model.mk) ----
STAMP_PRESENT_CFLAGS   := $(ARM_CC) $(ARM_CFLAGS) $(INCLUDES) $(APP_INCLUDES)
STAMP_PRESENT_LNK      := $(ARM_LINK) $(PRESENT_OBJS) $(filter-out $(ARM_OBJ)/src/fe/headless_main.o,$(ARM_OBJS)) $(CS_WRAP_OBJ) $(SHIMS) $(ARM_LDFLAGS) $(CS_WRAP_LD)
STAMP_CALIB_PC_CFLAGS  := $(PC_CC) $(PC_CFLAGS) $(APP_INCLUDES)
STAMP_CALIB_ARM_CFLAGS := $(ARM_CC) $(ARM_CFLAGS) $(INCLUDES) $(APP_INCLUDES)
STAMP_CALIB_PC_LNK     := $(PC_LINK) $(PC_SAN) $(CALIB_PC_OBJS) $(filter-out $(addprefix $(PC_OBJ)/,$(CALIB_FILTER)),$(PC_OBJS)) $(PC_LDEXTRA)
STAMP_CALIB_ARM_LNK    := $(ARM_LINK) $(CALIB_ARM_OBJS) $(filter-out $(PRESENT_DIR)/src/fe/headless_main.o,$(PRESENT_OBJS)) $(filter-out $(addprefix $(ARM_OBJ)/,$(CALIB_FILTER)),$(ARM_OBJS)) $(CS_WRAP_OBJ) $(SHIMS) $(ARM_LDFLAGS) $(CS_WRAP_LD)

$(PRESENT_DIR)/.cflags: FORCE
	$(call STAMP_UPDATE,$(STAMP_PRESENT_CFLAGS))
$(PRESENT_DIR)/nds4nspire.elf.link: FORCE
	$(call STAMP_UPDATE,$(STAMP_PRESENT_LNK))
$(CALIB_DIR)/pc/.cflags: FORCE
	$(call STAMP_UPDATE,$(STAMP_CALIB_PC_CFLAGS))
$(CALIB_DIR)/arm/.cflags: FORCE
	$(call STAMP_UPDATE,$(STAMP_CALIB_ARM_CFLAGS))
$(CALIB_DIR)/headless.link: FORCE
	$(call STAMP_UPDATE,$(STAMP_CALIB_PC_LNK))
$(CALIB_DIR)/nds4nspire.elf.link: FORCE
	$(call STAMP_UPDATE,$(STAMP_CALIB_ARM_LNK))

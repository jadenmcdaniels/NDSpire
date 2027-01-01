# Issue #102 (T3): make does not see a changed flag or a file that left a list. So each object directory has a stamp
# with the flags its objects are compiled with, each program one with its object list and link flags, and the objects
# and programs depend on them. A stamp is rewritten only when its text changes: a second make does nothing.
#
# The stamps (including cpu.txt, layout.txt and sram_l3.txt) are written while make reads this file, not by FORCE
# rules, so that `make -q` still says "up to date" (tests/check_gpu_deps.sh). A dry run (-n, -q, -t) writes nothing:
# a stamp or generated file that would change gets FORCE as a prerequisite instead, so -n shows what a real make would
# do and leaves the tree as it was. Pure query/clean-only goals (help, suite-list, clean, ...) skip stamp work
# entirely. The rules with STAMP_RECIPE below only run when a stamp is missing (`make clean pc`: clean takes away what
# was written above it). Each write goes through a PID-unique temp file and a rename: two makes do not collide.
#
# What a stamp holds:
#   - the flags every object of the directory gets, with := after all of mk/*.mk (and VIEW_DEFS, tools/bench/bench.mk),
#     so that a flag of one object only can not leak into it under make -j;
#   - the active target-specific variable assignments for that directory (mk/stamp_rules.awk, evaluated with make's
#     own conditionals, filtered per object directory so PGO=0 cannot contaminate arm-qemu);
#   - the active PGO object lists ($(PGO_OBJS) / $(ARMP_PGO_OBJS)), so removing a module from pgo/profile.mk
#     recompiles it without PGO flags;
#   - the recipes themselves (mk/stamp_cc.awk), those that compile, link and pack: a flag typed into one counts as well.
# tests/check_stamps.sh checks all this.

STAMP_SQ = '$(subst ','\'',$(1))'
STAMP_STALE_SH = printf '%s\n' "$$2" | cmp -s - "$$1" 2>/dev/null || printf '%s ' "$$1"
STAMP_CMD = u $(call STAMP_SQ,$(1)) $(call STAMP_SQ,$(2));
define STAMP_RECIPE
	@w() { $(STAMP_WRITE_SH); }; w $@ $(call STAMP_SQ,$(1))
endef

# Skip all stamp analysis/sync on pure query or clean-only goals (e.g. `make help`, `make suite-list`, `make clean`).
ifeq ($(if $(STAMP_DRY),,$(STAMP_NO_WRITE)),)

STAMP_MKS := Makefile $(filter-out mk/stamps.mk,$(wildcard mk/*.mk)) tools/bench/bench.mk $(wildcard tests/suites/*/*.mk)
# Evaluate all active target-specific variable assignments across $(STAMP_MKS) in one pass, preserving conditionals.
define _STAMP_ADD_TSV
STAMP_TSV_TARGETS_$(1) += $(2)
STAMP_TSV_$(1)__$(2) := $$(STAMP_TSV_$(1)__$(2)) $$(value _TSV_V)
endef
_STAMP_TSV_CODE := $(subst @NL@,$(_STAMP_NL),$(shell awk -f mk/stamp_rules.awk $(STAMP_MKS)))
$(eval $(value _STAMP_TSV_CODE))
# $(call STAMP_RULES_FOR,VAR,PATTERN): active target-specific rules for VAR whose targets match PATTERN.
STAMP_RULES_FOR = $(foreach _t,$(sort $(filter $(2),$(STAMP_TSV_TARGETS_$(1)))),$(_t): $(STAMP_TSV_$(1)__$(_t));)
# $(call STAMP_CC,FILES[,TARGET_REGEX[,EXCLUDE_REGEX]]): compile recipes in FILES, joining '\' continuations.
STAMP_CC = $(shell awk $(if $(2),-v inc=$(call STAMP_SQ,$(2))) $(if $(3),-v exc=$(call STAMP_SQ,$(3))) -f mk/stamp_cc.awk $(1))
# $(call STAMP_LNK,FILE): the recipes in FILE that link a program from its objects.
STAMP_LNK = $(shell awk -v kind=link -f mk/stamp_cc.awk $(1))
# $(eval $(value STAMP_FLUSH)): write the stamps collected in STAMP_CMDS (a dry run: note the stale ones), and collect
# anew. Not one command for all: Linux takes 128 KB in one argument, make test's stamps are 450 (Debian's make alone
# splits a longer one).
define STAMP_FLUSH
ifeq ($(STAMP_DRY),)
$(shell u() { $(STAMP_WRITE_SH); }; $(STAMP_CMDS))
else
STAMP_STALE += $(shell u() { $(STAMP_STALE_SH); }; $(STAMP_CMDS))
endif
STAMP_CMDS :=
endef
STAMP_STALE := $(STAMP_GEN_STALE)

# ---- Core variant/layout text stamps (cpu.txt, layout.txt, sram_l3.txt) ----
STAMP_CMDS := \
    $(call STAMP_CMD,$(BUILD)/gen/sram_l3.txt,$(SRAM_L3)) \
    $(call STAMP_CMD,$(BUILD)/pc/cpu.txt,$(PC_VARIANT)) \
    $(call STAMP_CMD,$(BUILD)/arm-qemu/cpu.txt,$(CPU)$(if $(LOCKSTEP),-ls)) \
    $(call STAMP_CMD,$(BUILD)/tns/cpu.txt,$(CPU)) \
    $(call STAMP_CMD,$(BUILD)/arm-qemu/layout.txt,$(filter-out 0,$(LAYOUT_SEED)))

$(BUILD)/gen/sram_l3.txt:
	$(call STAMP_RECIPE,$(SRAM_L3))
$(BUILD)/pc/cpu.txt:
	$(call STAMP_RECIPE,$(PC_VARIANT))
$(BUILD)/arm-qemu/cpu.txt:
	$(call STAMP_RECIPE,$(CPU)$(if $(LOCKSTEP),-ls))
$(BUILD)/tns/cpu.txt:
	$(call STAMP_RECIPE,$(CPU))
$(BUILD)/arm-qemu/layout.txt:
	$(call STAMP_RECIPE,$(filter-out 0,$(LAYOUT_SEED)))

# ---- PC (mk/host.mk, mk/app.mk, tests/suites/block_interp/block_interp.mk) ----
STAMP_PC_CC              := $(call STAMP_CC,mk/host.mk)
STAMP_BI_CC              := $(call STAMP_CC,tests/suites/block_interp/block_interp.mk,obj-block)
STAMP_PC_BLOCK_INC       := $(filter-out -DNDS_CPU_BLOCK,$(INCLUDES)) -DNDS_CPU_BLOCK -DNDS_LOCKSTEP
STAMP_PC_BLOCK_C_RULES   := $(call STAMP_RULES_FOR,PC_CFLAGS,$(BUILD)/pc/obj-block/%) $(call STAMP_RULES_FOR,INCLUDES,$(BUILD)/pc/obj-block/%)
STAMP_PC_BLOCK_CXX_RULES := $(call STAMP_RULES_FOR,PC_CXXFLAGS,$(BUILD)/pc/obj-block/%) $(call STAMP_RULES_FOR,INCLUDES,$(BUILD)/pc/obj-block/%)
STAMP_PC_BLOCK_CFLAGS    := $(PC_CC) $(PC_OPT) $(PC_SAN) $(STAMP_PC_BLOCK_INC) $(STAMP_PC_BLOCK_C_RULES) $(STAMP_PC_CC) $(STAMP_BI_CC)
STAMP_PC_BLOCK_CXXFLAGS  := $(PC_CXX) $(PC_OPT) $(PC_SAN) $(STAMP_PC_BLOCK_INC) $(STAMP_PC_BLOCK_CXX_RULES) $(STAMP_PC_CC) $(STAMP_BI_CC)

ifeq ($(PC_OBJ),$(BUILD)/pc/obj-block)
STAMP_PC_CFLAGS   := $(STAMP_PC_BLOCK_CFLAGS)
STAMP_PC_CXXFLAGS := $(STAMP_PC_BLOCK_CXXFLAGS)
else
STAMP_PC_CFLAGS   := $(PC_CC) $(PC_CFLAGS) $(call STAMP_RULES_FOR,PC_CFLAGS,$(PC_OBJ)/%) $(call STAMP_RULES_FOR,INCLUDES,$(PC_OBJ)/%) $(STAMP_PC_CC)
STAMP_PC_CXXFLAGS := $(PC_CXX) $(PC_CXXFLAGS) $(call STAMP_RULES_FOR,PC_CXXFLAGS,$(PC_OBJ)/%) $(call STAMP_RULES_FOR,INCLUDES,$(PC_OBJ)/%) $(STAMP_PC_CC)
endif

STAMP_APP_PC_RULES    := $(call STAMP_RULES_FOR,XFLAGS,$(BUILD)/pc/app/%) $(call STAMP_RULES_FOR,PC_APP_CFLAGS,$(BUILD)/pc/app/%) $(call STAMP_RULES_FOR,APP_INCLUDES,$(BUILD)/pc/app/%)
STAMP_APP_PC_CFLAGS   := $(PC_CC) $(PC_APP_CFLAGS) $(APP_INCLUDES) $(STAMP_APP_PC_RULES) $(call STAMP_CC,mk/app.mk,pc/app)
STAMP_PC_HEADLESS_LNK := $(PC_LINK) $(PC_SAN) $(PC_OBJS) $(PC_LDEXTRA) $(call STAMP_LNK,mk/host.mk)
STAMP_PC_APP_LNK      := $(PC_LINK) $(PC_SAN) $(APP_PC_OBJS) $(PC_CORE_OBJS) $(PC_OBJ)/src/core/sram/sram_iowrap.o $(PC_LDEXTRA) $(APP_PC_LD) $(call STAMP_LNK,mk/host.mk)

STAMP_CMDS += \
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

# ---- ARM QEMU & jit_fuzz lockstep objects (mk/arm-qemu.mk, tests/suites/jit_fuzz/jit_fuzz.mk) ----
STAMP_ARM_CC       := $(call STAMP_CC,mk/arm-qemu.mk,,arm-qemu/shim/)
STAMP_JF_CC        := $(call STAMP_CC,tests/suites/jit_fuzz/jit_fuzz.mk)
STAMP_LS_C_RULES   := $(call STAMP_RULES_FOR,ARM_CFLAGS,$(JF_OBJ)/%) $(call STAMP_RULES_FOR,INCLUDES,$(JF_OBJ)/%)
STAMP_LS_CXX_RULES := $(call STAMP_RULES_FOR,ARM_CXXFLAGS,$(JF_OBJ)/%) $(call STAMP_RULES_FOR,INCLUDES,$(JF_OBJ)/%)
STAMP_LS_CFLAGS    := $(ARM_CC) $(filter-out -DNDS_LOCKSTEP,$(ARM_CFLAGS)) -DNDS_LOCKSTEP $(INCLUDES) $(STAMP_LS_C_RULES) $(STAMP_ARM_CC) $(STAMP_JF_CC)
STAMP_LS_CXXFLAGS  := $(ARM_CXX) $(filter-out -DNDS_LOCKSTEP,$(ARM_CXXFLAGS)) -DNDS_LOCKSTEP $(INCLUDES) $(STAMP_LS_CXX_RULES) $(STAMP_ARM_CC) $(STAMP_JF_CC)
STAMP_LS_ASFLAGS   := $(ARM_CC) $(ARCH) $(STAMP_ARM_CC) $(STAMP_JF_CC)

ifeq ($(ARM_OBJ),$(JF_OBJ))
STAMP_ARM_CFLAGS   := $(STAMP_LS_CFLAGS)
STAMP_ARM_CXXFLAGS := $(STAMP_LS_CXXFLAGS)
STAMP_ARM_ASFLAGS  := $(STAMP_LS_ASFLAGS)
else
STAMP_ARM_C_RULES   := $(call STAMP_RULES_FOR,ARM_CFLAGS,$(ARM_OBJ)/%) $(call STAMP_RULES_FOR,INCLUDES,$(ARM_OBJ)/%)
STAMP_ARM_CXX_RULES := $(call STAMP_RULES_FOR,ARM_CXXFLAGS,$(ARM_OBJ)/%) $(call STAMP_RULES_FOR,INCLUDES,$(ARM_OBJ)/%)
STAMP_ARM_CFLAGS    := $(ARM_CC) $(ARM_CFLAGS) $(INCLUDES) $(STAMP_ARM_C_RULES) $(STAMP_ARM_CC)
STAMP_ARM_CXXFLAGS  := $(ARM_CXX) $(ARM_CXXFLAGS) $(INCLUDES) $(STAMP_ARM_CXX_RULES) $(STAMP_ARM_CC)
STAMP_ARM_ASFLAGS   := $(ARM_CC) $(ARCH) $(STAMP_ARM_CC)
endif

STAMP_ARM_SHIM_CFLAGS := $(ARM_CC) $(ARM_CXX) $(ARCH) $(call STAMP_CC,mk/arm-qemu.mk,arm-qemu/shim/)
STAMP_ARM_LNK         := $(ARM_LINK) $(ARM_LINK_OBJS) $(CS_WRAP_OBJ) $(SHIMS) $(ARM_LDFLAGS) $(CS_WRAP_LD) $(call STAMP_LNK,mk/arm-qemu.mk)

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

$(eval $(value STAMP_FLUSH))

# ---- ARM PGO & arm-autotest (mk/arm-pgo.mk) ----
ifneq ($(ARMP_OBJ),)
STAMP_ARMP_CC        := $(call STAMP_CC,mk/arm-pgo.mk)
STAMP_ARMP_C_RULES   := $(call STAMP_RULES_FOR,ARM_CFLAGS,$(ARMP_OBJ)/%) $(call STAMP_RULES_FOR,INCLUDES,$(ARMP_OBJ)/%)
STAMP_ARMP_CXX_RULES := $(call STAMP_RULES_FOR,ARM_CXXFLAGS,$(ARMP_OBJ)/%) $(call STAMP_RULES_FOR,INCLUDES,$(ARMP_OBJ)/%)
STAMP_ARMP_CFLAGS    := PGO=$(PGO) $(ARM_CC) $(ARM_CFLAGS) $(INCLUDES) $(ARMP_PGO_OBJS) $(STAMP_ARMP_C_RULES) $(STAMP_ARMP_CC)
STAMP_ARMP_CXXFLAGS  := PGO=$(PGO) $(ARM_CXX) $(ARM_CXXFLAGS) $(INCLUDES) $(ARMP_PGO_OBJS) $(STAMP_ARMP_CXX_RULES) $(STAMP_ARMP_CC)
STAMP_ARMP_ASFLAGS   := $(ARM_CC) $(ARCH) $(STAMP_ARMP_CC)
STAMP_ARMP_LNK       := $(ARM_LINK) $(ARMP_LINK_OBJS) $(ARMP_WRAP_OBJ) $(SHIMS) $(subst $(HOT_LD_ARM),$(HOT_LD_ARMP),$(ARM_LDFLAGS)) $(CS_WRAP_LD) $(call STAMP_LNK,mk/arm-pgo.mk)
STAMP_ARMA_CFLAGS    := $(ARM_CC) $(ARM_CFLAGS) $(INCLUDES) $(APP_INCLUDES) $(call STAMP_CC,mk/arm-pgo.mk,ARMA_DIR)
STAMP_ARMA_LNK       := $(ARM_LINK) $(ARMA_ROM) $(ARMA_LINK) $(ARMP_WRAP_OBJ) $(SHIMS) $(subst $(HOT_LD_ARM),$(HOT_LD_ARMP),$(ARM_LDFLAGS)) $(CS_WRAP_LD) $(call STAMP_LNK,mk/arm-pgo.mk)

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

$(eval $(value STAMP_FLUSH))

# ---- Calculator TNS & tns-autotest (mk/tns.mk) ----
STAMP_TNS_CC        := $(call STAMP_CC,mk/tns.mk,TNS_OBJ,sram3_job)
STAMP_TNS_C_RULES   := $(call STAMP_RULES_FOR,TNS_CFLAGS,$(TNS_OBJ)/%) $(call STAMP_RULES_FOR,XFLAGS,$(TNS_OBJ)/%) $(call STAMP_RULES_FOR,INCLUDES,$(TNS_OBJ)/%) $(call STAMP_RULES_FOR,APP_INCLUDES,$(TNS_OBJ)/%)
STAMP_TNS_CXX_RULES := $(call STAMP_RULES_FOR,ARM_CXXFLAGS,$(TNS_OBJ)/%) $(call STAMP_RULES_FOR,INCLUDES,$(TNS_OBJ)/%)
STAMP_TNS_CFLAGS    := PGO=$(PGO) SRAM_PROBE=$(SRAM_PROBE) $(TNS_CC) $(TNS_CFLAGS) $(PGO_OBJS) $(STAMP_TNS_C_RULES) $(STAMP_TNS_CC)
STAMP_TNS_CXXFLAGS  := PGO=$(PGO) $(TNS_CXX) $(ARM_CXXFLAGS) $(INCLUDES) $(PGO_OBJS) $(STAMP_TNS_CXX_RULES) $(STAMP_TNS_CC)
STAMP_TNS_ASFLAGS   := $(TNS_CC) $(ARCH) $(STAMP_TNS_CC)
STAMP_TNS_LNK       := PGO=$(PGO) $(TNS_LD) $(TNS_OBJS) $(TNS_LDFLAGS) $(HOT_LD_TNS) $(call STAMP_LNK,mk/tns.mk)
STAMP_AUTOTEST_LNK  := PGO=$(PGO) $(TNS_LD) $(AUTOTEST_OBJS) $(TNS_LDFLAGS) $(HOT_LD_TNS) $(call STAMP_LNK,mk/tns.mk)
STAMP_TNS_ZEHN      := $(TNS_ZEHN) $(value ZEHN_CX2) $(call STAMP_CC,mk/tns.mk,_NDSpire_loop) $(shell awk -v kind=zehn -f mk/stamp_cc.awk mk/tns.mk)
STAMP_SRAM3_JOB     := $(SRAM3_JOB_CC) $(SRAM3_WEAK) $(call STAMP_CC,mk/tns.mk,sram3_job)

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
    $(call STAMP_CMD,$(BUILD)/tns/autotest.elf.link,$(STAMP_AUTOTEST_LNK)) \
    $(call STAMP_CMD,$(BUILD)/tns/.zehn,$(STAMP_TNS_ZEHN))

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
$(BUILD)/tns/.zehn:
	$(call STAMP_RECIPE,$(STAMP_TNS_ZEHN))
$(TNS_OUT) $(AUTOTEST_OUT) $(BUILD)/tns/_NDSpire_loop.tns: $(BUILD)/tns/.zehn

ifneq ($(or $(filter 1,$(SRAM_PROBE)),$(filter tns-autotest $(TNS_OBJ)/autotest/sram3_job.o $(BUILD)/tns/autotest.elf $(AUTOTEST_OUT),$(MAKECMDGOALS))),)
STAMP_CMDS += $(call STAMP_CMD,$(TNS_OBJ)/autotest/.sram3_job.flags,$(STAMP_SRAM3_JOB))
endif
$(TNS_OBJ)/autotest/.sram3_job.flags:
	$(call STAMP_RECIPE,$(STAMP_SRAM3_JOB))
$(TNS_OBJ)/autotest/sram3_job.o: $(TNS_OBJ)/autotest/.sram3_job.flags

$(eval $(value STAMP_FLUSH))

# ---- Present & calibration models (mk/present-model.mk) ----
STAMP_PRESENT_CFLAGS   := $(ARM_CC) $(ARM_CFLAGS) $(INCLUDES) $(APP_INCLUDES) $(call STAMP_CC,mk/present-model.mk,PRESENT_DIR.*%)
STAMP_PRESENT_LNK      := $(ARM_LINK) $(PRESENT_OBJS) $(filter-out $(ARM_OBJ)/src/fe/headless_main.o,$(ARM_OBJS)) $(CS_WRAP_OBJ) $(SHIMS) $(ARM_LDFLAGS) $(CS_WRAP_LD) $(call STAMP_LNK,mk/present-model.mk)
STAMP_CHECK_PACER      := $(PC_CC) $(call STAMP_CC,mk/present-model.mk,check-pacer)
STAMP_CALIB_PC_CFLAGS  := $(PC_CC) $(PC_CFLAGS) $(APP_INCLUDES) $(call STAMP_CC,mk/present-model.mk,CALIB_DIR./pc/)
STAMP_CALIB_ARM_CFLAGS := $(ARM_CC) $(ARM_CFLAGS) $(INCLUDES) $(APP_INCLUDES) $(call STAMP_CC,mk/present-model.mk,CALIB_DIR./arm/)
STAMP_CALIB_PC_LNK     := $(PC_LINK) $(PC_SAN) $(CALIB_PC_OBJS) $(filter-out $(addprefix $(PC_OBJ)/,$(CALIB_FILTER)),$(PC_OBJS)) $(PC_LDEXTRA) $(call STAMP_LNK,mk/present-model.mk)
STAMP_CALIB_ARM_LNK    := $(ARM_LINK) $(CALIB_ARM_OBJS) $(filter-out $(PRESENT_DIR)/src/fe/headless_main.o,$(PRESENT_OBJS)) $(filter-out $(addprefix $(ARM_OBJ)/,$(CALIB_FILTER)),$(ARM_OBJS)) $(CS_WRAP_OBJ) $(SHIMS) $(ARM_LDFLAGS) $(CS_WRAP_LD) $(call STAMP_LNK,mk/present-model.mk)

STAMP_CMDS += \
    $(call STAMP_CMD,$(PRESENT_DIR)/.cflags,$(STAMP_PRESENT_CFLAGS)) \
    $(call STAMP_CMD,$(PRESENT_DIR)/nds4nspire.elf.link,$(STAMP_PRESENT_LNK)) \
    $(call STAMP_CMD,$(PRESENT_DIR)/.check-pacer.flags,$(STAMP_CHECK_PACER)) \
    $(call STAMP_CMD,$(CALIB_DIR)/pc/.cflags,$(STAMP_CALIB_PC_CFLAGS)) \
    $(call STAMP_CMD,$(CALIB_DIR)/arm/.cflags,$(STAMP_CALIB_ARM_CFLAGS)) \
    $(call STAMP_CMD,$(CALIB_DIR)/headless.link,$(STAMP_CALIB_PC_LNK)) \
    $(call STAMP_CMD,$(CALIB_DIR)/nds4nspire.elf.link,$(STAMP_CALIB_ARM_LNK))

$(PRESENT_DIR)/.cflags:
	$(call STAMP_RECIPE,$(STAMP_PRESENT_CFLAGS))
$(PRESENT_DIR)/nds4nspire.elf.link:
	$(call STAMP_RECIPE,$(STAMP_PRESENT_LNK))
$(PRESENT_DIR)/.check-pacer.flags:
	$(call STAMP_RECIPE,$(STAMP_CHECK_PACER))
$(PRESENT_DIR)/check-pacer: $(PRESENT_DIR)/.check-pacer.flags
$(CALIB_DIR)/pc/.cflags:
	$(call STAMP_RECIPE,$(STAMP_CALIB_PC_CFLAGS))
$(CALIB_DIR)/arm/.cflags:
	$(call STAMP_RECIPE,$(STAMP_CALIB_ARM_CFLAGS))
$(CALIB_DIR)/headless.link:
	$(call STAMP_RECIPE,$(STAMP_CALIB_PC_LNK))
$(CALIB_DIR)/nds4nspire.elf.link:
	$(call STAMP_RECIPE,$(STAMP_CALIB_ARM_LNK))

$(eval $(value STAMP_FLUSH))

# ---- Suite-private object builds (jit_fuzz.mk, block_interp.mk) ----
ifneq ($(ARM_OBJ),$(JF_OBJ))
ifneq ($(filter test-build $(BUILD)/tests/% $(JF_OBJ)/%,$(MAKECMDGOALS)),)
STAMP_CMDS += \
    $(call STAMP_CMD,$(JF_OBJ)/.cflags,$(STAMP_LS_CFLAGS)) \
    $(call STAMP_CMD,$(JF_OBJ)/.cxxflags,$(STAMP_LS_CXXFLAGS)) \
    $(call STAMP_CMD,$(JF_OBJ)/.asflags,$(STAMP_LS_ASFLAGS))
endif
$(JF_OBJ)/.cflags:
	$(call STAMP_RECIPE,$(STAMP_LS_CFLAGS))
$(JF_OBJ)/.cxxflags:
	$(call STAMP_RECIPE,$(STAMP_LS_CXXFLAGS))
$(JF_OBJ)/.asflags:
	$(call STAMP_RECIPE,$(STAMP_LS_ASFLAGS))
endif

ifneq ($(CPU),block)
$(patsubst %.c,$(BUILD)/pc/obj-block/%.o,$(filter %.c,$(BI_SRCS))): $(BUILD)/pc/obj-block/.cflags
$(patsubst %.cpp,$(BUILD)/pc/obj-block/%.o,$(filter %.cpp,$(BI_SRCS))): $(BUILD)/pc/obj-block/.cxxflags
ifneq ($(filter test-build $(BUILD)/tests/% $(BUILD)/pc/obj-block/%,$(MAKECMDGOALS)),)
STAMP_CMDS += \
    $(call STAMP_CMD,$(BUILD)/pc/obj-block/.cflags,$(STAMP_PC_BLOCK_CFLAGS)) \
    $(call STAMP_CMD,$(BUILD)/pc/obj-block/.cxxflags,$(STAMP_PC_BLOCK_CXXFLAGS))
endif
$(BUILD)/pc/obj-block/.cflags:
	$(call STAMP_RECIPE,$(STAMP_PC_BLOCK_CFLAGS))
$(BUILD)/pc/obj-block/.cxxflags:
	$(call STAMP_RECIPE,$(STAMP_PC_BLOCK_CXXFLAGS))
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

# Oracle archives (tests/suites/thumb2arm, tests/suites/block_interp)
STAMP_ORA_ARM  := $(ARM_CXX) $(ARCH) $(ORA_DIR) $(ORA_CPP) $(call STAMP_CC,tests/suites/thumb2arm/thumb2arm.mk)
STAMP_ORA_HOST := $(BI_ORA_DIR) $(BI_ORA_CPP) $(call STAMP_CC,tests/suites/block_interp/block_interp.mk,BI_ORA_LIB)
ifneq ($(filter test-build $(BUILD)/tests/%,$(MAKECMDGOALS)),)
STAMP_CMDS += \
    $(call STAMP_CMD,$(dir $(ORA_LIB)).flags,$(STAMP_ORA_ARM)) \
    $(call STAMP_CMD,$(dir $(BI_ORA_LIB)).flags,$(STAMP_ORA_HOST))
endif
$(dir $(ORA_LIB)).flags:
	$(call STAMP_RECIPE,$(STAMP_ORA_ARM))
$(ORA_LIB): $(dir $(ORA_LIB)).flags
$(dir $(BI_ORA_LIB)).flags:
	$(call STAMP_RECIPE,$(STAMP_ORA_HOST))
$(BI_ORA_LIB): $(dir $(BI_ORA_LIB)).flags

# ---- Secondary tool targets (plugin, layout-sim, plugin_tests) ----
STAMP_PLUGIN     := $(QEMU_INC) $(PLUGIN_SRC) $(call STAMP_CC,Makefile,arm926\.so)
STAMP_LAYOUT_SIM := $(call STAMP_CC,Makefile,layout_sim)
STAMP_PROGS      := $(ARM_CC) $(call STAMP_CC,Makefile,progs\.elf)
ifneq ($(filter plugin present-model calib-model $(BUILD)/speed/%,$(MAKECMDGOALS)),)
STAMP_CMDS += $(call STAMP_CMD,$(BUILD)/speed/.arm926.flags,$(STAMP_PLUGIN))
endif
$(BUILD)/speed/.arm926.flags:
	$(call STAMP_RECIPE,$(STAMP_PLUGIN))
$(BUILD)/speed/arm926.so: $(BUILD)/speed/.arm926.flags

ifneq ($(filter layout-sim $(BUILD)/sim/%,$(MAKECMDGOALS)),)
STAMP_CMDS += $(call STAMP_CMD,$(BUILD)/sim/.layout_sim.flags,$(STAMP_LAYOUT_SIM))
endif
$(BUILD)/sim/.layout_sim.flags:
	$(call STAMP_RECIPE,$(STAMP_LAYOUT_SIM))
$(BUILD)/sim/layout_sim: $(BUILD)/sim/.layout_sim.flags

ifneq ($(filter test-build $(BUILD)/plugin_tests/%,$(MAKECMDGOALS)),)
STAMP_CMDS += $(call STAMP_CMD,$(BUILD)/plugin_tests/.progs.flags,$(STAMP_PROGS))
endif
$(BUILD)/plugin_tests/.progs.flags:
	$(call STAMP_RECIPE,$(STAMP_PROGS))
$(BUILD)/plugin_tests/progs.elf: $(BUILD)/plugin_tests/.progs.flags

# ---- The bench programs, each compiled and linked by one command (mk/app.mk, tools/bench/bench.mk) ----
STAMP_BENCH := $(ARM_CC) $(ARM_CXX) $(ARM_CFLAGS) $(ARM_CXXFLAGS) $(ARM_LDFLAGS) $(R3D_BENCH_DEFS) $(UA_DIR) \
    $(sort $(wildcard src/video/*.c src/video/*.S)) $(sort $(wildcard src/video/geom/*.S)) \
    $(R3D_BENCH_SRCS) $(GEOM_BENCH_SRCS) \
    $(call STAMP_CC,mk/app.mk,bench/) $(call STAMP_CC,tools/bench/bench.mk)
STAMP_CMDS += $(call STAMP_CMD,$(BUILD)/bench/.flags,$(STAMP_BENCH))
$(BUILD)/bench/.flags:
	$(call STAMP_RECIPE,$(STAMP_BENCH))
$(BUILD)/bench/fe_bench.elf $(BUILD)/bench/snd_bench.elf $(BUILD)/bench/bench.elf $(BUILD)/bench/g2d_bench.elf \
$(BUILD)/r3dbench/r3dbench.elf $(BUILD)/geombench/geombench.elf: $(HOT_LD_ARM) $(BUILD)/bench/.flags

$(eval $(value STAMP_FLUSH))

# ---- Per-suite link/compile stamps (Makefile SUITE_RULES) ----
STAMP_SUITE_CC  := $(shell awk -v def=SUITE_RULES -f mk/stamp_cc.awk Makefile)
SUITE_HOST_FLAGS = $(STAMP_SUITE_CC) $(HOST_TEST_CFLAGS) $(SUITE_$(1)_CFLAGS) $(SUITE_$(1)_INC) $(SUITE_$(1)_SRCS) $(SUITE_$(1)_HOSTOBJS) $(SUITE_$(1)_LIBS)
SUITE_ARM_FLAGS  = $(STAMP_SUITE_CC) $(ARM_CC) $(ARM_CFLAGS) $(TEST_INC) $(TEST_ROM_DEFS) $(SUITE_$(1)_CFLAGS) $(SUITE_$(1)_INC) $(SUITE_$(1)_SRCS) $(SUITE_$(1)_ARMOBJS) $(SUITE_$(1)_BIGHEAP) $(ARM_LDFLAGS) $(SUITE_$(1)_LIBS)
# Sync only the suites requested by MAKECMDGOALS so `make pc` does not create 70+ test directories.
STAMP_GOAL_SUITES := $(foreach g,$(filter $(BUILD)/tests/host/% $(BUILD)/tests/arm/%,$(MAKECMDGOALS)),$(word 4,$(subst /, ,$(patsubst $(BUILD)/%,x/%,$(g)))))
STAMP_SUITES := $(sort $(if $(filter test-build,$(MAKECMDGOALS)),$(SEL_SET)) $(filter $(ALL_SUITES),$(STAMP_GOAL_SUITES)))
STAMP_SUITE_CMDS = $(if $(filter host,$(SUITE_$(1)_TARGET)),$(call STAMP_CMD,$(BUILD)/tests/host/$(1)/.flags,$(call SUITE_HOST_FLAGS,$(1)))) \
    $(if $(filter arm,$(SUITE_$(1)_TARGET)),$(call STAMP_CMD,$(BUILD)/tests/arm/$(1)/.flags,$(call SUITE_ARM_FLAGS,$(1))))

ifeq ($(STAMP_DRY),)
$(foreach s,$(STAMP_SUITES),$(shell u() { $(STAMP_WRITE_SH); }; $(call STAMP_SUITE_CMDS,$(s))))
else
STAMP_STALE += $(foreach s,$(STAMP_SUITES),$(shell u() { $(STAMP_STALE_SH); }; $(call STAMP_SUITE_CMDS,$(s))))
ifneq ($(strip $(STAMP_STALE)),)
$(STAMP_STALE): FORCE
endif
endif

endif

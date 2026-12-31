# make arm-pgo: build/arm-pgo/nds4nspire.elf, the arm-qemu program compiled as make tns compiles the calculator's: the
# modules pgo/profile.mk names with its counters, and the profile's link order (mk/pgo.mk). tools/speed/bench.sh times
# this one (ENGINE=core), so that the bench measures the code that ships; make arm-qemu stays without the profile, for
# the unit suites, which link its objects. Only the default configuration has it (VIEWCACHE=1, CPU=block, PGO=1), as
# make tns. A module the counters do not match is compiled without them, with a warning, as in make tns.
# The autotest runner's ROM reader (here and mk/tns.mk): the frontend's, so a job's ROM may be a packed .ndz.
AUTOTEST_ROM := src/fe/autotest_rom.c src/fe/autotest_probe.c src/app/romsrc.c src/rom/rom_cache.c src/rom/ndz.c src/rom/inflate.c
ifneq ($(PGO_OBJS),)
ARMP_OBJ  := $(BUILD)/arm-pgo/obj$(OBJ_SUFFIX)
ARMP_OBJS := $(patsubst $(ARM_OBJ)/%,$(ARMP_OBJ)/%,$(ARM_OBJS))
ARMP_MK   := $(BUILD)/gen/arm_pgo.mk
HOT_LD_ARMP := $(BUILD)/gen/hot_arm_pgo.ld
ARMP_MK_SED = sed -e 's/PGO_TNS_OBJ/ARMP_OBJ/g; s/PGO_OBJS/ARMP_PGO_OBJS/g; s/TNS_CFLAGS/ARM_CFLAGS/g' pgo/profile.mk
HOT_LD_ARMP_GEN = { sed $(L3_ORDER) -e '/perf\/snd-hle2: the cold tail of the calculator/,$$d' pgo/hot_tns.ld; \
    sed 's|^    nds_small_end = .;$$|&\n    *(.jitcold)|' src/core/sram/cold_tail_arm.ld; }
# profile.mk's rules for these objects, and its link order with the arm-qemu link's cold tail in place of Ndless's
# (both end the file; rewritten only when they change, as the other ordering files in the Makefile)
ifeq ($(STAMP_NO_WRITE),)
$(shell mkdir -p $(BUILD)/gen; \
        p1="$(ARMP_MK).tmp.$$$$"; $(ARMP_MK_SED) > "$$p1" && \
        if cmp -s "$$p1" "$(ARMP_MK)" 2>/dev/null; then rm -f "$$p1"; else mv -f "$$p1" "$(ARMP_MK)"; fi; \
        p2="$(HOT_LD_ARMP).tmp.$$$$"; $(HOT_LD_ARMP_GEN) > "$$p2" && \
        if cmp -s "$$p2" "$(HOT_LD_ARMP)" 2>/dev/null; then rm -f "$$p2"; else mv -f "$$p2" "$(HOT_LD_ARMP)"; fi)
include $(ARMP_MK)
else
_ARMP_MK_TXT := $(subst @NL@,$(_STAMP_NL),$(shell $(ARMP_MK_SED) | sed 's/$$/@NL@/'))
$(eval $(value _ARMP_MK_TXT))
ifneq ($(STAMP_DRY),)
STAMP_GEN_STALE += $(shell $(ARMP_MK_SED) | cmp -s - "$(ARMP_MK)" 2>/dev/null || printf '%s ' "$(ARMP_MK)"; \
        $(HOT_LD_ARMP_GEN) | cmp -s - "$(HOT_LD_ARMP)" 2>/dev/null || printf '%s ' "$(HOT_LD_ARMP)")
endif
endif
$(ARMP_MK):
	@mkdir -p $(dir $@); p="$@.tmp.$$$$"; $(ARMP_MK_SED) > "$$p" && if cmp -s "$$p" "$@" 2>/dev/null; then rm -f "$$p"; else mv -f "$$p" "$@"; fi
$(HOT_LD_ARMP):
	@mkdir -p $(dir $@); p="$@.tmp.$$$$"; $(HOT_LD_ARMP_GEN) > "$$p" && if cmp -s "$$p" "$@" 2>/dev/null; then rm -f "$$p"; else mv -f "$$p" "$@"; fi
$(ARMP_OBJ)/src/video/r3d/r3df_raster.o: ARM_CFLAGS += -DNDS_TNS_PARITY
$(ARMP_OBJ)/src/core/cpu/interp_glue.o: ARM_CXXFLAGS += -DNDS_TNS_PARITY
$(ARMP_OBJ)/src/core/jit/jit_tpl.o: ARM_CFLAGS += -DNDS_TNS_PARITY
$(ARMP_PGO_OBJS): $(ARMP_MK)   # (as mk/pgo.mk: a flag changed in profile.mk compiles them again)
$(ARMP_PGO_OBJS): private PGO_CC = tools/pgo_cc.sh lenient $(if $(filter %.cpp,$<),-w) --
$(ARMP_OBJ)/%.o: %.c $(ARMP_OBJ)/.cflags
	@mkdir -p $(dir $@)
	$(PGO_CC) $(ARM_CC) -std=gnu11 $(ARM_CFLAGS) -Wall -Wextra -Wno-unused-parameter $(INCLUDES) -MMD -MP -c $< -o $@
$(ARMP_OBJ)/%.o: %.cpp $(ARMP_OBJ)/.cxxflags
	@mkdir -p $(dir $@)
	$(PGO_CC) $(ARM_CXX) $(ARM_CXXFLAGS) $(INCLUDES) -MMD -MP -c $< -o $@
ifneq ($(GEOM_REF_SRC),)
$(ARMP_OBJ)/ext/geom_ref.o: $(GEOM_REF_SRC) $(GEOM_REF_DIR)/geom_ref.h $(ARMP_OBJ)/.cxxflags
	@mkdir -p $(dir $@)
	$(ARM_CXX) $(ARM_CXXFLAGS) $(INCLUDES) -MMD -MP -c $< -o $@
endif
$(ARMP_OBJ)/src/core/jit/jit_stubs.o $(ARMP_OBJ)/src/core/jit/jit_tpl_arm.o: $(BUILD)/gen/jit_offsets.h src/core/jit/jit_config.h src/core/jit/jit_tpl.h
$(ARMP_OBJ)/%.o: %.S $(ARMP_OBJ)/.asflags
	@mkdir -p $(dir $@)
	$(ARM_CC) $(ARCH) -I$(BUILD)/gen -Isrc/core/jit -MMD -MP -c $< -o $@
ARMP_WRAP_OBJ  := $(patsubst $(ARM_OBJ)/%,$(ARMP_OBJ)/%,$(CS_WRAP_OBJ))
ARMP_LINK_OBJS := $(patsubst $(ARM_OBJ)/%,$(ARMP_OBJ)/%,$(ARM_LINK_OBJS))   # (in LAYOUT_SEED's order)
$(BUILD)/arm-pgo/nds4nspire.elf: $(ARMP_OBJS) $(ARMP_WRAP_OBJ) $(SHIMS) $(BUILD)/arm-qemu/cpu.txt $(BUILD)/arm-qemu/layout.txt $(HOT_LD_ARMP) $(BUILD)/arm-pgo/nds4nspire.elf.link
	$(ARM_LINK) $(ARMP_LINK_OBJS) $(ARMP_WRAP_OBJ) $(SHIMS) $(subst $(HOT_LD_ARM),$(HOT_LD_ARMP),$(ARM_LDFLAGS)) \
	    -Wl,--wrap=fwrite,--wrap=fread $(CS_WRAP_LD) -o $@
.PHONY: arm-pgo
arm-pgo: $(BUILD)/arm-pgo/nds4nspire.elf
	@tools/pgo_cc.sh report $(ARMP_PGO_OBJS)
	@tools/pgo_cc.sh stale $(ARMP_PGO_OBJS) > $(BUILD)/arm-pgo/nopgo.txt   # (bench.sh names them in its table)
-include $(ARMP_OBJS:.o=.d)

# make arm-autotest: the same program with the calculator autotest's runner (NDS_AUTOTEST: timed jobs, the frontend's
# ROM reader), for the model's side of a timed job (docs/CALC-AUTOTEST.md). The bench's own binary is arm-pgo's.
ARMA_DIR  := $(BUILD)/arm-autotest
ARMA_ROM  := $(patsubst %.c,$(ARMA_DIR)/%.o,src/fe/headless_main.c $(AUTOTEST_ROM))
ARMA_LINK := $(filter-out $(ARMP_OBJ)/src/fe/headless_main.o $(ARMP_OBJ)/src/fe/rom_flat.o,$(ARMP_LINK_OBJS))
$(ARMA_DIR)/%.o: %.c $(ARMA_DIR)/.cflags
	@mkdir -p $(dir $@)
	$(ARM_CC) -std=gnu11 $(ARM_CFLAGS) -Wall -Wextra -Wno-unused-parameter $(INCLUDES) $(APP_INCLUDES) -DNDS_AUTOTEST -MMD -MP -c $< -o $@
.PHONY: arm-autotest
arm-autotest: $(ARMA_DIR)/nds4nspire.elf
$(ARMA_DIR)/nds4nspire.elf: $(ARMP_OBJS) $(ARMP_WRAP_OBJ) $(SHIMS) $(HOT_LD_ARMP) $(ARMA_ROM) $(ARMA_DIR)/nds4nspire.elf.link
	$(ARM_LINK) $(ARMA_ROM) $(ARMA_LINK) $(ARMP_WRAP_OBJ) $(SHIMS) $(subst $(HOT_LD_ARM),$(HOT_LD_ARMP),$(ARM_LDFLAGS)) \
	    -Wl,--wrap=fwrite,--wrap=fread $(CS_WRAP_LD) -o $@
-include $(wildcard $(ARMA_DIR)/src/*/*.d)
else
.PHONY: arm-pgo
arm-pgo:
	@echo "make arm-pgo needs the profile: PGO=1 (and pgo/profile.mk), VIEWCACHE=1, CPU=block" >&2; exit 1
endif

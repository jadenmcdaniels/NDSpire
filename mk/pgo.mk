# Profile-guided calculator build (tools/calib/pgo.py --export; FINDINGS Part 107 for the method).
# make tns compiles the profiled core modules with the counters in pgo/ and links in the order the profile was
# trained with, when the view cache is on (the profile's configuration). PGO=0 builds without it. A profiled module
# the counters no longer match (it was changed, or another GCC version reads them: -Werror=coverage-mismatch or
# -Werror=missing-profile) is compiled without the profile, as PGO=0 would, with a warning, and make tns names those
# modules at the end (tools/pgo_cc.sh). RELEASE=1 (a release) stops at the error instead: retrain (pgo.py --export).
PGO ?= $(if $(wildcard pgo/profile.mk),1,0)
RELEASE ?= 0
ifeq ($(PGO)-$(VIEWCACHE)-$(CPU),1-1-block)
PGO_TNS_OBJ := $(BUILD)/tns/obj$(OBJ_SUFFIX)
include pgo/profile.mk
HOT_LD_TNS := pgo/hot_tns.ld
ifneq ($(L3_ORDER),)
HOT_LD_TNS := $(BUILD)/gen/hot_tns_l3.ld
ifeq ($(STAMP_NO_WRITE),)
$(shell mkdir -p $(BUILD)/gen; p="$(HOT_LD_TNS).tmp.$$$$"; sed $(L3_ORDER) pgo/hot_tns.ld > "$$p" && \
        if cmp -s "$$p" "$(HOT_LD_TNS)" 2>/dev/null; then rm -f "$$p"; else mv -f "$$p" "$(HOT_LD_TNS)"; fi)
else ifneq ($(STAMP_DRY),)
STAMP_GEN_STALE += $(shell sed $(L3_ORDER) pgo/hot_tns.ld | cmp -s - "$(HOT_LD_TNS)" 2>/dev/null || printf '%s ' "$(HOT_LD_TNS)")
endif
$(BUILD)/gen/hot_tns_l3.ld:
	@mkdir -p $(dir $@); p="$@.tmp.$$$$"; sed $(L3_ORDER) pgo/hot_tns.ld > "$$p" && if cmp -s "$$p" "$@" 2>/dev/null; then rm -f "$$p"; else mv -f "$$p" "$@"; fi
endif
# the counters where the training's dump path names them (GCC keys local functions on it)
$(PGO_DUMPDIR)%.gcda: pgo/%.gcda
	@mkdir -p $(@D)
	cp $< $@
$(PGO_OBJS): pgo/profile.mk
# What profile.mk adds to a module's flags besides -dumpdir (pgo.py USE, SMALL and GROWTH; test_pgo.py Export checks the two
# agree), taken off again for the compile without the profile; the C++ modules get back the core's -w (mk/arm-qemu.mk)
# for profile.mk's -Wno-invalid-offsetof.
export PGO_USE_FLAGS := -fprofile-use -fprofile-partial-training -fno-reorder-functions -fno-unroll-loops -fno-peel-loops \
                 -fno-ipa-cp-clone -fno-reorder-blocks-and-partition -Werror=missing-profile -Werror=coverage-mismatch \
                 -fno-tracer --param=inline-unit-growth=8 --param=inline-unit-growth=9 --param=large-unit-insns=0 --param=inline-min-speedup=65 \
                 -fno-inline-functions-called-once
$(PGO_OBJS): private PGO_CC = tools/pgo_cc.sh $(if $(filter 1,$(RELEASE)),strict,lenient $(if $(filter %.cpp,$<),-w)) --
ifeq ($(RELEASE),1)
# a module an earlier build compiled without its profile is compiled again, with it
$(patsubst %.nopgo,%.o,$(wildcard $(PGO_OBJS:.o=.nopgo))): FORCE
endif
tns:
	@tools/pgo_cc.sh report $(PGO_OBJS)
endif

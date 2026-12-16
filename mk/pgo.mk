# Profile-guided calculator build (tools/calib/pgo.py --export; FINDINGS Part 107 for the method).
# make tns compiles the profiled core modules with the counters in pgo/ and links in the order the profile was
# trained with, when the view cache is on (the profile's configuration). PGO=0 builds without it. After a change to
# a profiled module the build stops at -Werror=coverage-mismatch: retrain (pgo.py --export) or build with PGO=0.
PGO ?= $(if $(wildcard pgo/profile.mk),1,0)
ifeq ($(PGO)-$(VIEWCACHE)-$(CPU),1-1-block)
PGO_TNS_OBJ := $(BUILD)/tns/obj$(OBJ_SUFFIX)
include pgo/profile.mk
HOT_LD_TNS := pgo/hot_tns.ld
# the counters where the training's dump path names them (GCC keys local functions on it)
$(PGO_DUMPDIR)%.gcda: pgo/%.gcda
	@mkdir -p $(@D)
	cp $< $@
$(PGO_OBJS): pgo/profile.mk
endif

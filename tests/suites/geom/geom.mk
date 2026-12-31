# tests/suites/geom: the M6 geometry kernels on 10M operands, plus (when NDSPIRE_GEOM_REF is set) the geometry
# engine (Gpu3D) against NooDS's original (NDSPIRE_GEOM_REF/geom_ref.cpp) on synthetic command streams, both engines
# on every call (GEOM_STANDALONE + GEOM_CHECK).
SUITE_geom_SRCS   := tests/suites/geom/geom_test.cpp src/noods/core/gpu/gpu_3d.cpp src/prof/prof.c \
                     src/noods/core/gpu/exact_div.cpp src/video/geom/geom_core_arm.S src/video/geom/geom_arm.cpp
SUITE_geom_TARGET := host arm
SUITE_geom_SPLIT := 1   # fast-gates: host and ARM write different files (or none): the runner runs them at the same time
# (the standalone engine has no Core: no view cache, whatever VIEWCACHE says)
SUITE_geom_CFLAGS := -DGEOM_STANDALONE=1 -UV35_POOL -UV35_VIDEO_POOL -UV35_LIVE -DLOG_LEVEL=0 -Isrc/noods -Wno-unused-parameter -Wno-misleading-indentation
ifeq ($(HAVE_geom_ref),1)
SUITE_geom_SRCS   += $(GEOM_REF_DIR)/geom_ref.cpp src/video/geom/geom_check.cpp
SUITE_geom_CFLAGS += -DGEOM_CHECK=1 -I$(GEOM_REF_DIR) -Isrc/video/geom
endif
SUITE_geom_LIBS   := -lstdc++
SUITE_geom_BIGHEAP := 1
$(BUILD)/tests/host/geom/geom $(BUILD)/tests/arm/geom/geom.elf: $(GEOM_REF_STAMP)

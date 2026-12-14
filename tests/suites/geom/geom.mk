# tests/suites/geom: the geometry engine (Gpu3D) against NooDS's original (src/video/geom/geom_ref.cpp) on synthetic
# command streams, both engines on every call (GEOM_STANDALONE + GEOM_CHECK), plus the M6 kernels on 10M operands
SUITE_geom_SRCS   := tests/suites/geom/geom_test.cpp src/noods/core/gpu/gpu_3d.cpp src/prof/prof.c src/video/geom/geom_ref.cpp \
                     src/video/geom/geom_check.cpp src/noods/core/gpu/exact_div.cpp
SUITE_geom_TARGET := host arm
SUITE_geom_SPLIT := 1   # fast-gates: host and ARM write different files (or none): the runner runs them at the same time
SUITE_geom_CFLAGS := -DGEOM_STANDALONE=1 -DGEOM_CHECK=1 -DLOG_LEVEL=0 -Isrc/noods -Wno-unused-parameter -Wno-misleading-indentation
SUITE_geom_LIBS   := -lstdc++
SUITE_geom_BIGHEAP := 1

# geom-eager: the fast timing's direct loop (Gpu3D::directRun) against the ring path (gxDirect 0, the referee): two
# GEOM_STANDALONE engines with their side effects logged (GEOM_FXLOG), random frames through runs, words, ports,
# GXSTAT writes, reads, state saves and loads; every call's effects, every read, the state files and the lists equal.
# On ARM the ring path's WRITERUN_ASM takes four one-word vertex commands in one step, which the direct loop follows
SUITE_gx_direct_SRCS    := tests/suites/gx_direct/gx_direct.cpp src/noods/core/gpu/gpu_3d.cpp src/prof/prof.c \
                           src/video/geom/geom_ref.cpp src/noods/core/gpu/exact_div.cpp src/video/geom/geom_core_arm.S src/video/geom/geom_arm.cpp
SUITE_gx_direct_TARGET  := host arm
# (the standalone engine has no Core: no view cache, whatever VIEWCACHE says)
SUITE_gx_direct_CFLAGS  := -DGEOM_STANDALONE=1 -UV35_POOL -UV35_VIDEO_POOL -UV35_LIVE -DGEOM_FXLOG=1 -DLOG_LEVEL=0 -Isrc/noods -Wno-unused-parameter -Wno-misleading-indentation
SUITE_gx_direct_LIBS    := -lstdc++
SUITE_gx_direct_BIGHEAP := 1

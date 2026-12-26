# dec12-harvest: the display-list cache (Gpu3D::tryDlRef, from perf/dec06-plat60) against the same engine without it:
# two GEOM_STANDALONE engines in the lazy fast timing (geomLazy, gxFast 2, skip mode), the same random frames, one
# taking the lists as DMAs do with the cache (tryDlRef, else writeGxFifoRun), the other through writeGxFifoRun;
# every swap's built lists compared polygon by polygon (fields and vertex contents). Lists culled whole, culled by
# chunk, kept, crossing every plane, extreme matrices, VTX_DIFF walking out of the int16 range.
SUITE_dl_cache_SRCS    := tests/suites/dl_cache/dl_cache.cpp src/noods/core/gpu/gpu_3d.cpp src/prof/prof.c \
                          src/video/geom/geom_ref.cpp src/noods/core/gpu/exact_div.cpp src/video/geom/geom_core_arm.S src/video/geom/geom_arm.cpp
# (host and arm: the ARM leg failed until the standalone constructor made lazyTab, gpu_3d.h:204, tests/suites/geom_sa)
SUITE_dl_cache_TARGET  := host arm
# (the standalone engine has no Core: no view cache, whatever VIEWCACHE says)
SUITE_dl_cache_CFLAGS  := -DGEOM_STANDALONE=1 -UV35_POOL -UV35_VIDEO_POOL -UV35_LIVE -DLOG_LEVEL=0 -Isrc/noods -Wno-unused-parameter -Wno-misleading-indentation
SUITE_dl_cache_LIBS    := -lstdc++
SUITE_dl_cache_BIGHEAP := 1

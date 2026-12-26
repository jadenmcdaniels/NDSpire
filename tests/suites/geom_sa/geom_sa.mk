# dec12-harvest: a GEOM_STANDALONE engine (as tests/suites/dl_cache and the tools build it: no GEOM_CHECK, so no
# skimInit) in the calculator's fast timing with every stretch recorded (geomLazy 2, gxFast 2) against the same engine
# delivering at once (geomLazy 0): random frames through writeGxFifoRun and writeGxFifo, the reads after every swap
# and in between, the built lists polygon by polygon. On ARM lazyRun's assembler (SKIPRUN_ASM) takes its command
# classes from lazyTab, which only skimInit filled: a standalone engine had it zero (every command a parameterless
# one), recorded each word as a command and left SWAP_BUFFERS in the FIFO (DEVNOTES dec12-harvest, item 1)
SUITE_geom_sa_SRCS    := tests/suites/geom_sa/geom_sa.cpp src/noods/core/gpu/gpu_3d.cpp src/prof/prof.c \
                         src/video/geom/geom_ref.cpp src/noods/core/gpu/exact_div.cpp src/video/geom/geom_core_arm.S src/video/geom/geom_arm.cpp
SUITE_geom_sa_TARGET  := host arm
# (the standalone engine has no Core: no view cache, whatever VIEWCACHE says)
SUITE_geom_sa_CFLAGS  := -DGEOM_STANDALONE=1 -UV35_POOL -UV35_VIDEO_POOL -UV35_LIVE -DLOG_LEVEL=0 -Isrc/noods -Wno-unused-parameter -Wno-misleading-indentation
SUITE_geom_sa_LIBS    := -lstdc++
SUITE_geom_sa_BIGHEAP := 1

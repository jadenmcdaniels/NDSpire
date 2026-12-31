# Kernel bench (WI-3): build/bench/bench.elf runs every kernel of tools/bench/kernels.c between plugin marks;
# tools/bench/bench.sh runs it under the plugin and prints the counts.
$(BUILD)/bench/bench.elf: tools/bench/bench_main.c tools/bench/kernels.c tools/bench/kernels.h $(TEST_SHIMS)
	@mkdir -p $(dir $@)
	$(ARM_CC) $(ARM_CFLAGS) -std=gnu11 -Wall -Wno-unused-parameter -Itools/bench tools/bench/bench_main.c \
	    tools/bench/kernels.c $(TEST_SHIMS) $(ARM_LDFLAGS) -o $@
# g2d kernel bench (M5 2D): tools/bench/g2d_bench.c against src/video, run by tools/bench/g2d_bench.sh
$(BUILD)/bench/g2d_bench.elf: tools/bench/g2d_bench.c $(wildcard src/video/*.c src/video/*.S src/video/*.h) $(TEST_SHIMS)
	@mkdir -p $(dir $@)
	$(ARM_CC) $(ARM_CFLAGS) -std=gnu11 -Wall -Wno-unused-parameter -Isrc/video tools/bench/g2d_bench.c \
	    $(wildcard src/video/*.c src/video/*.S) $(TEST_SHIMS) $(ARM_LDFLAGS) -o $@
# tools/r3dbench: the 3D rasteriser on dumped frames (DEVNOTES "3D rasteriser (r3d)")
R3D_BENCH_DEFS ?=
R3D_BENCH_SRCS := tools/r3dbench/r3dbench.c $(sort $(wildcard src/video/r3d/r3d_*.c src/video/r3d/r3df_*.c src/video/r3d/r3dx_*.c src/video/r3d/r3df_*.S src/video/r3d/r3dx_*.S))
$(BUILD)/r3dbench/r3dbench.elf: $(R3D_BENCH_SRCS) $(wildcard src/video/r3d/*.h) $(SHIMS)
	@mkdir -p $(dir $@)
	$(ARM_CC) $(ARM_CFLAGS) $(R3D_BENCH_DEFS) -g -std=gnu11 -Wall -Wno-unused-parameter -Isrc/video/r3d $(R3D_BENCH_SRCS) $(SHIMS) $(ARM_LDFLAGS) -o $@
# tools/geombench: the geometry engine alone on dumped GX call streams (DEVNOTES "3D geometry speed");
# needs NDSPIRE_GEOM_REF pointing to a folder with geom_ref.cpp and geom_ref.h
GEOM_BENCH_SRCS := tools/geombench/geombench.cpp src/noods/core/gpu/gpu_3d.cpp src/prof/prof.c \
                   $(if $(HAVE_geom_ref),$(GEOM_REF_DIR)/geom_ref.cpp) \
                   src/noods/core/gpu/exact_div.cpp src/video/geom/geom_arm.cpp
$(BUILD)/geombench/geombench.elf: $(GEOM_BENCH_SRCS) $(wildcard src/noods/core/gpu/gpu_3d.h src/video/geom/*.h src/video/geom/*.S) $(SHIMS)
	@test -n "$(HAVE_geom_ref)" || { echo "geombench needs NDSPIRE_GEOM_REF pointing to a folder with geom_ref.cpp and geom_ref.h" >&2; exit 1; }
	@mkdir -p $(dir $@)
	$(ARM_CXX) $(ARM_CXXFLAGS) -g -DGEOM_STANDALONE=1 -UV35_POOL -UV35_VIDEO_POOL -UV35_LIVE -DLOG_LEVEL=0 -Isrc/noods -I$(GEOM_REF_DIR) -Isrc/video/geom $(GEOM_BENCH_SRCS) $(wildcard src/video/geom/*.S) \
	    $(SHIMS) $(ARM_LDFLAGS) -o $@

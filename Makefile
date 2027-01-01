# NDSpire (nds4nspire) root Makefile. Usage: README.md "Building from source".
#   the Ndless SDK and arm-none-eabi GCC on PATH (or . "$NSPIRE_TOOLS", a script that puts them there)
#   make pc | arm-qemu | tns | plugin
#   make test [SUITE=a,b]          unit suites (tests/run_all.sh)
#   make test-games                suites that need your own game dumps (NDSPIRE_GAMES)
#   make clean

SHELL := /bin/bash
# The shared compiler cache when ccache is installed (mk/ccache.mk; sets the compilers before mk/*.mk default them)
include mk/ccache.mk
# Dry-run (-n, -q, -t) or query/clean-only goals: never create or mutate files during parse (mk/stamps.mk).
STAMP_DRY := $(findstring n,$(firstword -$(MAKEFLAGS)))$(findstring q,$(firstword -$(MAKEFLAGS)))$(findstring t,$(firstword -$(MAKEFLAGS)))
STAMP_QUERY_GOALS := help suite-list suite-skip-list suite-info suite-run-plan docs-check clean
STAMP_NO_WRITE := $(or $(STAMP_DRY),$(if $(strip $(MAKECMDGOALS)),$(if $(filter-out $(STAMP_QUERY_GOALS),$(MAKECMDGOALS)),,1)))
STAMP_WRITE_SH = f=$$1; v=$$2; mkdir -p "$${f%/*}"; t="$$f.tmp.$$$$"; printf '%s\n' "$$v" > "$$t" && \
    if cmp -s "$$t" "$$f" 2>/dev/null; then rm -f "$$t"; else mv -f "$$t" "$$f"; fi
STAMP_GEN_STALE :=
define _STAMP_NL


endef
# V2D=check: both 2D renderers on every line, differences reported (TESTING.md "g2d check build"), built under
# build/v2dcheck; V2D=noods: NooDS's 2D renderer only (A/B), under build/v2dnoods; V2D=defer: lines drawn late checked
# against their moment (build/v2ddefer)
ifeq ($(V2D),check)
BUILD := build/v2dcheck
G2D_DEFS := -DG2D_CHECK=1
else ifeq ($(V2D),noods)
BUILD := build/v2dnoods
G2D_DEFS := -DG2D_OFF=1
else ifeq ($(V2D),defer)
# v2d3: every due 2D line also drawn at its moment and compared with its late draw (TESTING.md "g2d check build")
BUILD := build/v2ddefer
G2D_DEFS := -DG2D_DEFER_CHECK=1
else
BUILD := build
G2D_DEFS :=
endif
# SPU=check: the fast mixer with the reference model of tests/suites/spu_mix beside it, compared every sample (PC;
# TESTING.md "SPU mixer"), under build/spucheck;
# SPU=stats: the SPU's register traffic against its samples on stderr (spu2), under build/spustats
ifeq ($(SPU),check)
BUILD := build/spucheck
SPU_DEFS := -DSPU_CHECK
SPU_REF_SRC := tests/suites/spu_mix/spu_ref.cpp
else ifeq ($(SPU),stats)
BUILD := build/spustats
SPU_DEFS := -DSPU_STATS
endif
# R3D=check: both 3D rasterisers (r3d and NooDS's) on every line, differences reported (TESTING.md "r3d check
# build"), under build/r3dcheck; R3D=stats: r3d's per-kernel pixel counters only, under build/r3dstats
ifeq ($(R3D),check)
BUILD := build/r3dcheck
R3D_DEFS := -DR3D_CHECK=1 -DR3D_STATS=1
else ifeq ($(R3D),stats)
BUILD := build/r3dstats
R3D_DEFS := -DR3D_STATS=1
else ifeq ($(R3D),walkcheck)
# R3D=walkcheck: the fast mode's band walker checked against the per-line reference walk on every line drawn
# (r3dstats=1 prints walk_diff=), under build/r3dfwalk
BUILD := build/r3dfwalk
R3D_DEFS := -DR3DF_WALK_CHECK=1
else
R3D_DEFS :=
endif
# External reference paths (not part of the tree; tools/oracles.sh DIR fetches both from this repository's history):
#   NDSPIRE_GEOM_REF: folder holding NooDS's geometry oracle (geom_ref.cpp, geom_ref.h)
#   NDSPIRE_MELONDS:  folder holding the melonDS ARM interpreter test oracle (ARMInterpreter*.cpp/.h,
#                     ARM_InstrTable.h, shim/, mel_oracle.cpp/.h)
NDSPIRE_GEOM_REF ?=
NDSPIRE_MELONDS  ?=
HAVE_geom_ref := $(if $(strip $(NDSPIRE_GEOM_REF)),$(if $(wildcard $(NDSPIRE_GEOM_REF)/geom_ref.cpp),$(if $(wildcard $(NDSPIRE_GEOM_REF)/geom_ref.h),1)))
HAVE_melonds  := $(if $(strip $(NDSPIRE_MELONDS)),$(if $(wildcard $(NDSPIRE_MELONDS)/ARMInterpreter.cpp),$(if $(wildcard $(NDSPIRE_MELONDS)/mel_oracle.cpp),1)))
GEOM_REF_DIR  := $(if $(HAVE_geom_ref),$(abspath $(NDSPIRE_GEOM_REF)))
MELONDS_DIR   := $(if $(HAVE_melonds),$(abspath $(NDSPIRE_MELONDS)))
# GEOM=check: the geometry engine (Gpu3D) with NooDS's original beside it as the oracle
# (NDSPIRE_GEOM_REF/geom_ref.cpp), compared after every call (TESTING.md "geometry check build"),
# under build/geomcheck
ifeq ($(GEOM),check)
ifeq ($(HAVE_geom_ref),)
$(error GEOM=check needs NDSPIRE_GEOM_REF pointing to a folder with geom_ref.cpp and geom_ref.h)
endif
BUILD := build/geomcheck
GEOM_DEFS := -DGEOM_CHECK=1 -I$(GEOM_REF_DIR) -Isrc/video/geom
GEOM_REF_SRC := $(GEOM_REF_DIR)/geom_ref.cpp
else
GEOM_DEFS :=
GEOM_REF_SRC :=
endif
# JITPROF=1: the JIT's profiling counters (src/core/jit/jit_prof.h: per-frame slices, slice ends, dispatcher turns,
# lookaside misses, I/O accesses by register, C cases, block entries and the per-frame working set), printed at exit
# as "jitprof:" lines; built under build/jitprof, run with plain qemu-arm (TESTING.md section 19). Never benched.
ifeq ($(JITPROF),1)
BUILD := build/jitprof
JIT_DEFS := -DJIT_PROF=1
else
JIT_DEFS :=
endif
# MEMSIM=1 (dec05-mem): the PC build sizes guard groups for direct memory accesses (src/core/jit/jit_emit.c
# jit_memsim_*: "memsim:" lines at exit), under build/memsim
ifeq ($(MEMSIM),1)
BUILD := build/memsim
JIT_DEFS += -DJIT_MEMSIM=1
endif
# IO7BISECT=1 (dec05 arm7-io): headless jitio7skip=A[,B,C,D] sends every ARM7 access touching those addresses through
# interp_g_read / interp_g_write, past the direct path and the thunks (src/core/cpu/interp_glue.cpp JIO7_SKIP), to find
# which register a difference between jitio7=0 and the default comes from; under build/io7bisect. Never benched.
ifeq ($(IO7BISECT),1)
BUILD := build/io7bisect
JIT_DEFS += -DJIT_IO7_BISECT=1
endif

# GEOMPROBE=1 (dec05-geom3 stage 0): the PC build with the probe that sizes cached display-list runs and their boxes
# (src/video/geom/geom_g3probe.cpp: "g3probe" tables at exit; G3P_WATCH=1, G3P_OUT=FILE), under build/g3probe
ifeq ($(GEOMPROBE),1)
BUILD := build/g3probe
GEOM_DEFS += -DGEOM3_PROBE=1
endif

# LAZYPROBE=1 (geom-lazy): the PC build with the lazy path's delivery counters (src/video/geom/geom_lzprobe.h: "lzp"
# lines at exit; LZP_OUT=FILE), under build/lzprobe
ifeq ($(LAZYPROBE),1)
BUILD := build/lzprobe
GEOM_DEFS += -DGEOM_LZPROBE=1
endif

# GEOMS0=1 (dec06-geom stage 0): the PC build with the probe that counts the build's commands, the vertices' fates, the
# lit normals and the matrix commands read or not (src/video/geom/geom_s0probe.cpp: tables at exit; S0P_OUT=FILE),
# under build/s0probe
ifeq ($(GEOMS0),1)
BUILD := build/s0probe
GEOM_DEFS += -DGEOM_S0PROBE=1
endif

# EVPROBE=1 (ev1): the event-pricing build (src/noods/core/core.cpp nds_ev_probe: headless evprobe=N adds no-op
# events; the PC build counts the events by task, EVSTAT=FRAME,... in the environment prints them), under build/evprobe
ifeq ($(EVPROBE),1)
BUILD := build/evprobe
EV_DEFS := -DNDS_EV_PROBE
else
EV_DEFS :=
endif

# Packed view reuse (the V35 view cache), on by default. VIEWCACHE=0 builds without it, with its own objects and
# package under build/nocache.
VIEWCACHE ?= 1
ifeq ($(VIEWCACHE),1)
VIEW_ORDER := -f src/video/r3d/v35_order.sed
else
BUILD := $(BUILD)/nocache
endif

# ---- what the program is made of (later work items append here) ---------------------------------
FE_SRCS   := src/fe/headless_main.c src/fe/rom_flat.c src/core/sram/sram_iowrap.c   # (M7 L2-1: with --wrap=fwrite,fread)
# CORE=stub builds the WI-1 stand-in core instead of NooDS (WI-2): make pc CORE=stub
NOODS_SRCS := $(sort $(wildcard src/noods/core/*.cpp src/noods/core/arm/*.cpp src/noods/core/gpu/*.cpp \
                src/noods/core/hle/*.cpp src/noods/core/io/*.cpp src/noods/core/memory/*.cpp)) src/noods/noods_core.cpp src/noods/rtc_fixed.cpp
# M7: the on-chip SRAM mover (gpSP r19's) and the hot stretch it remaps: hot_sections.ld orders .text on the ARM links
NOODS_SRCS += src/core/sram/sram.c
# perf/core-stack: the core's own stack (src/core/sram/core_stack.h; its switches in core_stack_arm.S, ARM builds only)
# and the C library's OS calls sent back to the OS's stack from it (core_stack_wrap.c with CS_WRAP_LD, on every ARM
# program's link: the calculator's, arm-qemu, present-model, calib-model)
NOODS_SRCS += src/core/sram/core_stack.c
CS_WRAP_NAMES := malloc free calloc realloc fopen fclose fseek ftell fflush fgets fputc fputs puts putchar setvbuf mkdir fprintf printf snprintf vsnprintf
CS_WRAP_LD := $(foreach n,$(CS_WRAP_NAMES),-Wl,--wrap=$(n))
HOT_LD := src/core/sram/hot_sections.ld
# perf/snd-hle2: the audible ARM7 SND HLE's objects ("cold": they run only with the hidden key sndhle on) go after
# everything else in every ARM link, so that with the key off every other function and table lies where it would
# without them: last in the object lists (C++ inline copies are taken from the other objects) and placed last by the
# ordering file's tail (src/core/sram/cold_tail_arm.ld for ld's default script, cold_tail_tns.ld for Ndless's), padded
# to whole 4 KB pages; compiled without unwind tables (no .ARM.exidx entries to move .data).
SND_COLD_SRCS := src/noods/core/hle/snd_drv.cpp src/noods/core/hle/snd_hle.cpp src/noods/core/hle/snd_shadow.cpp
SND_COLD_FLAGS := -fno-exceptions -fno-unwind-tables -fno-asynchronous-unwind-tables -fno-merge-constants
NOODS_SRCS := $(filter-out $(SND_COLD_SRCS),$(NOODS_SRCS))
# EXP-0116: SRAM_L3=MASK builds for the on-chip SRAM's level 3 with those of its 13 pages (hex, bit n: sram.c sram_page[35 + n];
# 1fff: all): the calculator's switch then goes to level 3, and every ARM link takes the hot static data next to the hot
# stretch (src/core/sram/l3_order.sed, l3_block.ld). 0, the default: level 2, and the link order without the block,
# which costs level 2 0.1-0.6 ms a frame. tools/sram_probe's sram3_probe says a calculator's mask (1fff on the one it ran on).
SRAM_L3 ?= 0
ifneq ($(SRAM_L3),0)
L3_ORDER := -f src/core/sram/l3_order.sed
L3_DEF   := -DNDS_SRAM_LEVEL3=1
endif
HOT_LD_ARM := $(BUILD)/gen/hot_sections_arm.ld
HOT_LD_TNS := $(BUILD)/gen/hot_sections_tns.ld
HOT_LD_GEN = { sed $(VIEW_ORDER) $(L3_ORDER) -e '$$d' $(HOT_LD); cat src/core/sram/cold_tail_$(1).ld; }
# (made when make reads this file, as stamps in mk/stamps.mk: every ARM link names them; rewritten only when they change)
ifeq ($(STAMP_NO_WRITE),)
$(shell mkdir -p $(BUILD)/gen; for t in arm tns; do o=$(BUILD)/gen/hot_sections_$$t.ld; p="$$o.tmp.$$$$"; \
        { sed $(VIEW_ORDER) $(L3_ORDER) -e '$$d' $(HOT_LD); cat src/core/sram/cold_tail_$$t.ld; } > "$$p" && \
        if cmp -s "$$p" "$$o" 2>/dev/null; then rm -f "$$p"; else mv -f "$$p" "$$o"; fi; done)
else ifneq ($(STAMP_DRY),)
STAMP_GEN_STALE += $(shell for t in arm tns; do o=$(BUILD)/gen/hot_sections_$$t.ld; \
        { sed $(VIEW_ORDER) $(L3_ORDER) -e '$$d' $(HOT_LD); cat src/core/sram/cold_tail_$$t.ld; } | \
        cmp -s - "$$o" 2>/dev/null || printf '%s ' "$$o"; done)
endif
$(BUILD)/gen/hot_sections_arm.ld:
	@mkdir -p $(dir $@); p="$@.tmp.$$$$"; $(call HOT_LD_GEN,arm) > "$$p" && if cmp -s "$$p" "$@" 2>/dev/null; then rm -f "$$p"; else mv -f "$$p" "$@"; fi
$(BUILD)/gen/hot_sections_tns.ld:
	@mkdir -p $(dir $@); p="$@.tmp.$$$$"; $(call HOT_LD_GEN,tns) > "$$p" && if cmp -s "$$p" "$@" 2>/dev/null; then rm -f "$$p"; else mv -f "$$p" "$@"; fi
# CPU=block (M3a) adds the block interpreter (src/core/cpu, -DNDS_CPU_BLOCK; NooDS's interpreter stays as the oracle,
# selected at run time with cpu=noods); CPU=noods builds NooDS's interpreter only. Each variant has its own object
# directory (build/pc/obj, build/pc/obj-block) and the program is relinked when CPU changes (build/<target>/cpu.txt).
CPU ?= block
ifeq ($(CPU),block)
CPU_SRCS   := src/core/cpu/interp.c src/core/cpu/analyze.c src/core/cpu/scan_join.c src/core/cpu/thumb2arm.c src/core/cpu/interp_glue.cpp
# M4: the JIT (src/core/jit): C on every build (the PC build emits and links but never runs the code), the stubs and
# the arenas only on the ARM builds; LOCKSTEP=1 (arm-qemu) adds the store log for jitlock=1 (own objects)
CPU_SRCS   += src/core/jit/jit.c src/core/jit/jit_cache.c src/core/jit/jit_emit.c
JIT_ARM_ASM := src/core/jit/jit_stubs.S src/core/jit/jit_tpl_arm.S
CPU_ARM_ASM := src/core/cpu/analyze_arm.S src/core/cpu/thumb2arm_arm.S src/core/cpu/scan_join_arm.S
# EXP-0117: the NitroSDK templates' code, all in section .coldend (the cold tail's last pages): last in the object lists
# and outside LAYOUT_SEED's shuffle, so that every other object keeps its place in both
JIT_TPL_SRCS := src/core/jit/jit_tpl.c src/core/jit/jit_tpl_dev.cpp
CPU_DEFS   := -DNDS_CPU_BLOCK
OBJ_SUFFIX := -block$(if $(LOCKSTEP),-ls)
else ifneq ($(CPU),noods)
$(error CPU must be noods or block)
endif
# STATS=1 (CPU=block, PC only): the block interpreter's statistics for the M3 report (IP_STATS), own objects
PC_VARIANT := $(CPU)$(if $(and $(CPU_DEFS),$(STATS)),-stats)
PC_OBJ  := $(BUILD)/pc/obj$(OBJ_SUFFIX)$(if $(and $(CPU_DEFS),$(STATS)),-stats)
ARM_OBJ := $(BUILD)/arm-qemu/obj$(OBJ_SUFFIX)
# the 2D renderer (src/video, M5): C kernels for every build, ARM asm kernels only in the ARM builds
G2D_SRCS     := $(sort $(wildcard src/video/*.c))
G2D_ARM_ASM  := $(sort $(wildcard src/video/*.S)) src/noods/core/io/spu_arm.S src/video/r3d/r3df_arm.S src/video/r3d/r3df_w3_arm.S \
                src/video/r3d/r3df_spw_arm.S src/video/r3d/r3df_scan_arm.S src/video/r3d/r3df_palette_arm.S src/video/r3d/r3df_pal_finish_arm.S src/video/r3d/r3df_lcd_arm.S src/video/geom/geom_core_arm.S src/core/sram/core_stack_arm.S
NOODS_SRCS += $(CPU_SRCS) $(G2D_SRCS)
# the 3D span rasteriser (src/video/r3d, M5)
R3D_SRCS   := $(sort $(wildcard src/video/r3d/r3d_*.c src/video/r3d/r3df_*.c))
ifeq ($(VIEWCACHE)-$(CPU),1-block)
R3D_SRCS += src/video/r3d/v35_codec.c
# Only the native JIT supplies leases. PC and CPU=noods use the ordinary renderer.
VIEW_DEFS := -DV35_POOL -DV35_VIDEO_POOL -DV35_LIVE
endif
NOODS_SRCS += $(R3D_SRCS)
# the geometry engine's helpers and checker (src/video/geom, M6; the checker compiles to nothing outside GEOM=check;
# the oracle geom_ref.cpp lives outside the tree in NDSPIRE_GEOM_REF)
GEOM_SRCS  := $(sort $(wildcard src/video/geom/geom_*.c src/video/geom/geom_*.cpp))
NOODS_SRCS += $(GEOM_SRCS)
NOODS_SRCS += $(SPU_REF_SRC)
# fe/prof1: the time buckets (src/prof; off unless the frontend sets a clock)
NOODS_SRCS += src/prof/prof.c src/prof/prof_core.cpp
NOODS_SRCS += $(SND_COLD_SRCS)   # (last: see SND_COLD_SRCS)
NOODS_SRCS += $(JIT_TPL_SRCS)
# EXP-0118: the rasteriser's parts that came after r3df_raster.c's profile, all their code in .palext. Last in the object
# lists, outside LAYOUT_SEED's shuffle (mk/arm-qemu.mk ARM_COLD_OBJS), and their data behind everything else's
# (src/core/sram/cold_tail_*.ld): what they hold moves no other object
R3DX_SRCS    := $(sort $(wildcard src/video/r3d/r3dx_*.c src/video/r3d/r3dx_*.cpp))
R3DX_ARM_ASM := $(sort $(wildcard src/video/r3d/r3dx_*.S))
NOODS_SRCS   += $(R3DX_SRCS)
NOODS_PC_OBJS  := $(patsubst %,$(PC_OBJ)/%.o,$(basename $(NOODS_SRCS))) $(if $(GEOM_REF_SRC),$(PC_OBJ)/ext/geom_ref.o)
NOODS_ARM_OBJS := $(patsubst %,$(ARM_OBJ)/%.o,$(basename $(NOODS_SRCS))) $(patsubst %.S,$(ARM_OBJ)/%.o,$(G2D_ARM_ASM) $(JIT_ARM_ASM) $(CPU_ARM_ASM) $(R3DX_ARM_ASM)) $(if $(GEOM_REF_SRC),$(ARM_OBJ)/ext/geom_ref.o)
FE_INCLUDES := -Isrc/fe -Isrc/common
ifeq ($(CORE),stub)
CORE_SRCS ?= src/core_stub/core_stub.c src/core/sram/sram.c src/core/sram/core_stack.c src/prof/prof.c
PC_LDEXTRA := -Wl,--wrap=fwrite,--wrap=fread
INCLUDES  := $(FE_INCLUDES)
else
CORE_SRCS ?= $(NOODS_SRCS) $(G2D_ARM_ASM) $(JIT_ARM_ASM) $(CPU_ARM_ASM) $(R3DX_ARM_ASM)
PC_LDEXTRA := -Wl,--wrap=time,--wrap=localtime,--wrap=fwrite,--wrap=fread   # (M7 L2-1: sram_io_check)
# nothreads.h: no-op std::mutex/condition_variable for the single-thread libstdc++ (src/noods/PROVENANCE.md)
INCLUDES  := $(FE_INCLUDES) -Isrc/noods -DNO_THREADS -DLOG_LEVEL=0 -include src/noods/nothreads.h $(CPU_DEFS) $(G2D_DEFS) $(SPU_DEFS) $(R3D_DEFS) $(GEOM_DEFS) $(JIT_DEFS) $(EV_DEFS)
endif
APP_SRCS  := $(FE_SRCS) $(CORE_SRCS)

.PHONY: all pc arm-qemu tns plugin test test-games test-build suite-list suite-skip-list suite-info clean help
all: pc arm-qemu
help:
	@sed -n '2,8p' Makefile

include mk/app.mk
include mk/host.mk
include mk/arm-qemu.mk
include mk/pgo.mk   # (before tns.mk: it can name the calculator's link order)
include mk/arm-pgo.mk   # (after pgo.mk: the same modules and order for the bench's model binary)
include mk/tns.mk
include mk/present-model.mk
ifneq ($(VIEW_DEFS),)
ARM_CFLAGS += $(VIEW_DEFS)
TNS_CFLAGS += $(VIEW_DEFS)
endif
# perf/snd-hle2: the cold objects without unwind tables (SND_COLD_SRCS)
$(addprefix $(ARM_OBJ)/,$(SND_COLD_SRCS:.cpp=.o)) $(if $(ARMP_OBJ),$(addprefix $(ARMP_OBJ)/,$(SND_COLD_SRCS:.cpp=.o))) $(addprefix $(TNS_OBJ)/,$(SND_COLD_SRCS:.cpp=.o)): ARM_CXXFLAGS += $(SND_COLD_FLAGS)
# -Os for the driver model (perf/snd-hle2 4): its iteration every 5.33 ms finds the caches cold, and at -O3 its code was
# 2.7 times the size (51 KB against 19 KB). Not snd_hle.cpp: at -Os it calls Memory::read<uint8_t> out of line, and
# the linker then keeps an earlier object's copy of it inside the hot stretch (+128 bytes there with the key off).
SND_OS_SRCS := src/noods/core/hle/snd_drv.cpp src/noods/core/hle/snd_shadow.cpp
$(addprefix $(ARM_OBJ)/,$(SND_OS_SRCS:.cpp=.o)) $(if $(ARMP_OBJ),$(addprefix $(ARMP_OBJ)/,$(SND_OS_SRCS:.cpp=.o))) $(addprefix $(TNS_OBJ)/,$(SND_OS_SRCS:.cpp=.o)): ARM_CXXFLAGS += -Os
# W1.4 view-match fast prefix replay: cold .palext code compiled at -Os without unwind tables so nothing else moves.
V35_FAST_SRC := src/video/geom/geom_v35_fast.cpp
$(addprefix $(ARM_OBJ)/,$(V35_FAST_SRC:.cpp=.o)) $(if $(ARMP_OBJ),$(addprefix $(ARMP_OBJ)/,$(V35_FAST_SRC:.cpp=.o))) $(addprefix $(TNS_OBJ)/,$(V35_FAST_SRC:.cpp=.o)): ARM_CXXFLAGS += $(SND_COLD_FLAGS) -Os -fno-jump-tables
# EXP-0117: the templates' C++ side, the same (no .ARM.exidx entries)
TPL_CXX_OBJ := src/core/jit/jit_tpl_dev.o
$(ARM_OBJ)/$(TPL_CXX_OBJ) $(if $(ARMP_OBJ),$(ARMP_OBJ)/$(TPL_CXX_OBJ)) $(TNS_OBJ)/$(TPL_CXX_OBJ): ARM_CXXFLAGS += $(SND_COLD_FLAGS) -Os -fno-jump-tables -fno-tree-switch-conversion
# and their C side (no tables in .rodata: what follows there keeps its cache lines)
TPL_C_OBJ := src/core/jit/jit_tpl.o
$(ARM_OBJ)/$(TPL_C_OBJ) $(if $(ARMP_OBJ),$(ARMP_OBJ)/$(TPL_C_OBJ)): ARM_CFLAGS += -Os -fno-jump-tables -fno-tree-switch-conversion
$(TNS_OBJ)/$(TPL_C_OBJ): TNS_CFLAGS += -Os -fno-jump-tables -fno-tree-switch-conversion
# (sound/r4) the same flags for the lockstep objects jit_fuzz and jit_mem link (tests/suites/jit_fuzz/jit_fuzz.mk has
# its own rules for them): at -O3 with unwind tables their cold code took 60,888 of the cold tail's fixed 61,440 bytes
# at master cf022e0, and the snd-games merge passed it (cold_tail_arm.ld's ASSERT stopped both links)
LS_OBJ := $(BUILD)/arm-qemu/obj-block-ls
ifneq ($(ARM_OBJ),$(LS_OBJ))
$(addprefix $(LS_OBJ)/,$(SND_COLD_SRCS:.cpp=.o)): ARM_CXXFLAGS += $(SND_COLD_FLAGS)
$(addprefix $(LS_OBJ)/,$(SND_OS_SRCS:.cpp=.o)): ARM_CXXFLAGS += -Os
$(LS_OBJ)/$(V35_FAST_SRC:.cpp=.o): ARM_CXXFLAGS += $(SND_COLD_FLAGS) -Os -fno-jump-tables
$(LS_OBJ)/$(TPL_CXX_OBJ): ARM_CXXFLAGS += $(SND_COLD_FLAGS) -Os -fno-jump-tables -fno-tree-switch-conversion
$(LS_OBJ)/$(TPL_C_OBJ): ARM_CFLAGS += -Os -fno-jump-tables -fno-tree-switch-conversion
endif

# An existing C++ object with no depfile has lost its header dependencies.
# Recompile it to restore those dependencies before it can be linked again.
CORE_CXX := $(patsubst %.cpp,%.o,$(filter %.cpp,$(APP_SRCS)))
CORE_CXX_OBJS := $(addprefix $(PC_OBJ)/,$(CORE_CXX)) $(addprefix $(ARM_OBJ)/,$(CORE_CXX)) \
                 $(patsubst %.cpp,$(TNS_OBJ)/%.o,$(TNS_CORE))
CORE_CXX_DEPS := $(wildcard $(CORE_CXX_OBJS:.o=.d))
$(filter-out $(CORE_CXX_DEPS:.d=.o),$(wildcard $(CORE_CXX_OBJS))): FORCE

# Assembly rules do not generate header dependencies.
$(ARM_OBJ)/src/video/r3d/r3df_scan_arm.o $(if $(ARMP_OBJ),$(ARMP_OBJ)/src/video/r3d/r3df_scan_arm.o) $(TNS_OBJ)/src/video/r3d/r3df_scan_arm.o: src/video/r3d/r3df_scan_job.h
$(ARM_OBJ)/src/video/r3d/r3df_palette_arm.o $(if $(ARMP_OBJ),$(ARMP_OBJ)/src/video/r3d/r3df_palette_arm.o) $(TNS_OBJ)/src/video/r3d/r3df_palette_arm.o: src/video/r3d/r3df_scan_job.h

# EXP-0116: level 3 of the SRAM mover, only in a build made with SRAM_L3 (the calculator's: mk/tns.mk)
ARM_L3_OBJS := $(ARM_OBJ)/src/core/sram/sram.o $(if $(ARMP_OBJ),$(ARMP_OBJ)/src/core/sram/sram.o) $(if $(filter-out $(ARM_OBJ),$(LS_OBJ)),$(LS_OBJ)/src/core/sram/sram.o)
$(ARM_L3_OBJS): private ARM_CFLAGS += $(L3_DEF)
$(ARM_L3_OBJS): $(BUILD)/gen/sram_l3.txt

# ---- the ARM926 cache-model plugin for qemu-arm (tools/calc_speed/arm926.c, forked in WI-3) ------
QEMU_PLUGIN_DIR ?= $(HOME)/nspire/build/tools/qemu-plugins/qemu-10.2.1/build
QEMU_INC        ?= $(QEMU_PLUGIN_DIR)/../include/qemu
PLUGIN_SRC      ?= tools/calc_speed/arm926.c
# the plugin-enabled qemu-arm (tools/calc_speed/plugtest.h, tools/bench/bench.sh); without it and QEMU_INC the
# suites that load the plugin (SUITE_<name>_ROMS plugin) are skipped
PT_QEMU         ?= $(QEMU_PLUGIN_DIR)/qemu-arm
export PT_QEMU
plugin: $(BUILD)/speed/arm926.so
$(BUILD)/speed/arm926.so: $(PLUGIN_SRC) tools/calc_speed/present_observer.h
	@mkdir -p $(dir $@)
	gcc -O2 -shared -fPIC -I$(QEMU_INC) $$(pkg-config --cflags glib-2.0) $< -o $@ $$(pkg-config --libs glib-2.0)
# Reference plugin commit for A/B checks (tools/speed/plugin_ab.sh): defaults to v1.0 (fb6963b, the earliest
# public commit in this repo, before the EXP-0100/0101 measured-timing options); make plugin-check compares the two.
PLUGIN_REF ?= fb6963b
.PHONY: plugin-ref plugin-check
plugin-ref:
	@mkdir -p $(BUILD)/speed/ref
	git show $(PLUGIN_REF):tools/calc_speed/arm926.c > $(BUILD)/speed/ref/arm926.c
	git show $(PLUGIN_REF):tools/calc_speed/present_observer.h > $(BUILD)/speed/ref/present_observer.h
	gcc -O2 -shared -fPIC -I$(QEMU_INC) $$(pkg-config --cflags glib-2.0) $(BUILD)/speed/ref/arm926.c \
	    -o $(BUILD)/speed/arm926-ref.so $$(pkg-config --libs glib-2.0)
plugin-check:
	tools/speed/plugin_ab.sh
# perf/layout: the plugin's instruction cache and TLB replayed from an itrace= trace at another code layout
# (tools/speed/layout_eval.py drives it)
.PHONY: layout-sim
layout-sim: $(BUILD)/sim/layout_sim
$(BUILD)/sim/layout_sim: tools/speed/layout_sim.c
	@mkdir -p $(dir $@)
	gcc -O2 -Wall -o $@ $<

# ---- unit suites -------------------------------------------------------------------------------
# A suite is tests/suites/<name>/<name>.mk defining (paths relative to the repo root):
#   SUITE_<name>_SRCS    C/asm sources (tests/harness/main.c is added)
#   SUITE_<name>_TARGET  host, arm, or both (host arm)
#   SUITE_<name>_CFLAGS  optional extra flags     SUITE_<name>_INC  optional extra -I dirs
#   SUITE_<name>_PROBES  optional, arm only: "arg:exit" pairs, extra runs of the binary that must exit so
#   SUITE_<name>_GAMES   1 = needs your own game dumps (NDSPIRE_GAMES): run by make test-games, not make test
#   SUITE_<name>_ROMS    what else it reads: testroms (NDSPIRE_TESTROMS), games (NDSPIRE_GAMES), ref (REF_REPO),
#                        plugin (PT_QEMU and QEMU_INC), melonds (NDSPIRE_MELONDS), geom_ref (NDSPIRE_GEOM_REF);
#                        a suite whose folders are not set is skipped with a message (tests/run_all.sh)
#   SUITE_<name>_HOSTOBJS / _ARMOBJS  prebuilt objects to link (WI-2: NOODS_PC_OBJS / NOODS_ARM_OBJS), _LIBS e.g. -lstdc++
#   SUITE_<name>_RESOURCE  optional, shared writable fixture: suites with the same resource run one at a time
#   SUITE_<name>_BIGHEAP 1 = arm: the program's 448 MB arena instead of the unit tests' 16 MB
#   SUITE_<name>_SPLIT   1 = host and arm write different files (or none): tests/run_all.sh runs them at the same time
SUITE_MKS  := $(wildcard tests/suites/*/*.mk)
ALL_SUITES := $(sort $(basename $(notdir $(SUITE_MKS))))
-include $(SUITE_MKS)
comma := ,
SEL      := $(if $(SUITE),$(subst $(comma), ,$(SUITE)),$(ALL_SUITES))
MODE     ?= unit
MODE_SET := $(foreach s,$(SEL),$(if $(filter $(MODE),$(if $(SUITE_$(s)_GAMES),games,unit)),$(s)))
# The ROM folders are not part of the tree. NDSPIRE_TESTROMS: the freely published homebrew test ROMs
# (docs/BASELINE.md section 7.2: rockwrestler.nds, delve.nds, ...). NDSPIRE_GAMES: your own dumps of the bench games
# (mkds.nds, nsmb.nds, platinum.nds). Unset or empty: the suites that need them are skipped.
NDSPIRE_TESTROMS ?=
NDSPIRE_GAMES    ?=
REF_REPO ?= $(if $(strip $(NDSPIRE_REF)),$(NDSPIRE_REF)/nds-nspire)
HAVE_testroms := $(if $(strip $(NDSPIRE_TESTROMS)),$(if $(wildcard $(NDSPIRE_TESTROMS)/*.nds),1))
HAVE_games    := $(if $(strip $(NDSPIRE_GAMES)),$(if $(wildcard $(NDSPIRE_GAMES)/*.nds),1))
HAVE_plugin    = $(if $(wildcard $(QEMU_INC)/qemu-plugin.h),$(if $(wildcard $(PT_QEMU)),1))
HAVE_ref       = $(if $(strip $(REF_REPO)),$(if $(wildcard $(REF_REPO)/.git),1))
SUITE_NEEDS    = $(sort $(SUITE_$(1)_ROMS) $(if $(SUITE_$(1)_GAMES),games))
SUITE_MISSING  = $(strip $(foreach n,$(call SUITE_NEEDS,$(1)),$(if $(HAVE_$(n)),,$(n))))
SEL_SET   = $(foreach s,$(MODE_SET),$(if $(call SUITE_MISSING,$(s)),,$(s)))
SKIP_SET  = $(foreach s,$(MODE_SET),$(if $(call SUITE_MISSING,$(s)),$(s)))
TEST_ROM_DEFS = -DNDSPIRE_TESTROMS_DIR='"$(if $(strip $(NDSPIRE_TESTROMS)),$(abspath $(NDSPIRE_TESTROMS))/)"' \
                -DNDSPIRE_GAMES_DIR='"$(if $(strip $(NDSPIRE_GAMES)),$(abspath $(NDSPIRE_GAMES))/)"'
# (TEST_ROM_DEFS is tracked in each suite's .flags stamp in mk/stamps.mk)
HARNESS_SRC := tests/harness/main.c
TEST_INC := -Itests/harness -Isrc/common -Isrc/fe
HOST_TEST_CFLAGS = -std=gnu11 -O2 -g $(PC_SAN) -Wall -Wextra -Wno-unused-parameter $(TEST_INC) $(TEST_ROM_DEFS) -DNDSPIRE_BUILD_DIR='"$(BUILD)"'
TEST_TARGETS := $(if $(strip $(TARGETS)),$(subst $(comma), ,$(TARGETS)),host arm)
HOST_BINS = $(if $(filter host,$(TEST_TARGETS)),$(foreach s,$(SEL_SET),$(if $(filter host,$(SUITE_$(s)_TARGET)),$(BUILD)/tests/host/$(s)/$(s))))
ARM_BINS  = $(if $(filter arm,$(TEST_TARGETS)),$(foreach s,$(SEL_SET),$(if $(filter arm,$(SUITE_$(s)_TARGET)),$(BUILD)/tests/arm/$(s)/$(s).elf)))

define SUITE_RULES
$$(BUILD)/tests/host/$(1)/.flags:
	$$(call STAMP_RECIPE,$$(call SUITE_HOST_FLAGS,$(1)))
$$(BUILD)/tests/host/$(1)/$(1): $$(SUITE_$(1)_SRCS) $$(HARNESS_SRC) tests/harness/check.h $$(SUITE_$(1)_HOSTOBJS) $$(BUILD)/tests/host/$(1)/.flags
	@mkdir -p $$(dir $$@)
	gcc $$(HOST_TEST_CFLAGS) $$(SUITE_$(1)_CFLAGS) $$(addprefix -I,$$(SUITE_$(1)_INC)) -DSUITE_NAME='"$(1)"' \
	    $$(SUITE_$(1)_SRCS) $$(HARNESS_SRC) $$(SUITE_$(1)_HOSTOBJS) $$(SUITE_$(1)_LIBS) -o $$@
$$(BUILD)/tests/arm/$(1)/.flags:
	$$(call STAMP_RECIPE,$$(call SUITE_ARM_FLAGS,$(1)))
$$(BUILD)/tests/arm/$(1)/$(1).elf: $$(SUITE_$(1)_SRCS) $$(HARNESS_SRC) tests/harness/check.h $$(TEST_SHIMS) $$(SHIMS) $$(SUITE_$(1)_ARMOBJS) $$(HOT_LD_ARM) $$(BUILD)/tests/arm/$(1)/.flags
	@mkdir -p $$(dir $$@)
	$$(ARM_CC) $$(ARM_CFLAGS) -std=gnu11 -Wall -Wextra -Wno-unused-parameter $$(TEST_INC) $$(TEST_ROM_DEFS) $$(SUITE_$(1)_CFLAGS) \
	    $$(addprefix -I,$$(SUITE_$(1)_INC)) -DSUITE_NAME='"$(1)"' $$(SUITE_$(1)_SRCS) $$(HARNESS_SRC) \
	    $$(SUITE_$(1)_ARMOBJS) $$(if $$(SUITE_$(1)_BIGHEAP),$$(SHIMS),$$(TEST_SHIMS)) $$(ARM_LDFLAGS) $$(SUITE_$(1)_LIBS) -o $$@
endef
$(foreach s,$(ALL_SUITES),$(eval $(call SUITE_RULES,$(s))))

test-build: $(HOST_BINS) $(ARM_BINS)
suite-list:
	@echo $(SEL_SET)
suite-skip-list:
	@$(foreach s,$(SKIP_SET),echo '$(s)|$(call SUITE_MISSING,$(s))';)
suite-info:
	@echo '$(SUITE_$(S)_TARGET)|$(SUITE_$(S)_PROBES)'

.PHONY: suite-run-plan print-build
suite-run-plan:
	@$(foreach s,$(SEL_SET),$(if $(SUITE_$(s)_TARGET),,$(error No targets for suite $(s)))echo '$(s)|$(SUITE_$(s)_TARGET)|$(SUITE_$(s)_PROBES)|$(SUITE_$(s)_RESOURCE)$(if $(strip $(SUITE_$(s)_SPLIT)),|split)';)
print-build:
	@echo $(BUILD)

test:
	@BUILD=$(BUILD) SAN=$(SAN) TARGETS="$(TARGETS)" tests/run_all.sh
test-games:
	@BUILD=$(BUILD) SAN=$(SAN) TARGETS="$(TARGETS)" tests/run_all.sh --games

.PHONY: docs-check
docs-check:
	@python3 tools/exp_index.py --check
	@python3 -I tools/test_cc0_audit.py
	@python3 -I tools/cc0_audit.py check
	@python3 -I tools/gen_fonts.py --check
	@python3 -I tools/code_hash.py --check

clean:
	$(RM) -r -- $(BUILD) _NDSpire.tns ndspire.tns nds4nspire.tns   # (fe/trim: the two older names, should one be left)

# ---- WI-2: the unmodified NooDS probe that noods_memmap compares against (build/ref = git archive of nds-nspire 1ee2cbf) ----
# REF_REPO: a git clone of the NooDS tree the core was taken from (upstream 4cb1439 plus its build patches, commit
# 1ee2cbf; docs/BASELINE.md). It is not published: without it noods_memmap is skipped. NDSPIRE_REF: the folder that
# holds it. (REF_REPO is set above, beside NDSPIRE_GAMES: test-build's prerequisites read it.)
REF_SRCS = $(shell find build/ref/src/core -name '*.cpp' 2>/dev/null | sort)
build/ref/.stamp:
	@mkdir -p build/ref
	git -C $(REF_REPO) archive 1ee2cbf src/core | tar -x -C build/ref
	@touch $@
build/ref/probe: build/ref/.stamp tests/suites/noods_memmap/ref_probe.cpp tests/suites/noods_memmap/probe_common.h src/noods/rtc_fixed.cpp
	@mkdir -p build/ref/obj
	$(MAKE) -s -f mk/refprobe.mk
test-build: $(if $(filter host,$(TEST_TARGETS)),$(if $(filter noods_memmap,$(SEL_SET)),build/ref/probe))
test-build: $(if $(filter host,$(TEST_TARGETS)),$(if $(filter noods_games noods_audio_games arm7_fast_input arm7_fast_games slice_games spu_pcm_games snd_games_new snd_shadow_games r3df_homebrew,$(SEL_SET)),$(BUILD)/pc/nds4nspire-headless))

# ---- WI-3: plugin test programs and bench kernels (tools/calc_speed, tools/bench) ------------------------
$(BUILD)/plugin_tests/progs.elf: tools/calc_speed/plugin_progs.S
	@mkdir -p $(dir $@)
	$(ARM_CC) -marm -march=armv5te -nostdlib -static -Wl,-Ttext=0x10000 $< -o $@
-include tools/bench/bench.mk
include mk/stamps.mk

# ---- WI-4: calculator probes (tools/calc_probe, tools/sram_probe); the .tns files run on a calculator ---
.PHONY: probe probe-host probe-tns
probe: probe-host probe-tns
probe-host:
	$(MAKE) -C tools/calc_probe host
	$(MAKE) -C tools/sram_probe host
probe-tns:
	$(MAKE) -C tools/calc_probe tns
	$(MAKE) -C tools/sram_probe tns

# ---- Frontend F1: the suites that run the PC frontend program (src/app) ----
test-build: $(if $(filter host,$(TEST_TARGETS)),$(if $(filter fe_e2e fe_games fe_sound,$(SEL_SET)),$(BUILD)/pc/nds4nspire $(BUILD)/pc/nds4nspire-headless))
test-build: $(if $(filter host,$(TEST_TARGETS)),$(if $(filter fe_usb fe_ui fe_mem fe_usb_games,$(SEL_SET)),$(BUILD)/pc/nds4nspire))

# ---- Frontend F2: the calculator link's checks read the elf ----
test-build: $(if $(filter host,$(TEST_TARGETS)),$(if $(filter tns_link,$(SEL_SET)),$(TNS_OUT)))

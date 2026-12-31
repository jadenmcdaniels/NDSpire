# make tns: _NDSpire.tns (since fe/trim, 2026-12-13; ndspire.tns before, nds4nspire.tns
# before that) for the calculator (Ndless SDK): the CX II check (src/fe/tns_main.c), the frontend
# (src/app, platform_nspire.c), the ROM pipeline and the NooDS core (C++). It runs only on a calculator.
# Flags as PocketSNES's Nspire port (Makefile.nspire); the core with the arm-qemu build's flags (mk/arm-qemu.mk ARM_CXXFLAGS).
# Objects per CPU variant (as build/pc/obj-block): the core is compiled with -DNDS_CPU_BLOCK or without
TNS_OBJ     := $(BUILD)/tns/obj$(OBJ_SUFFIX)
TNS_CC      ?= nspire-gcc
TNS_CXX     ?= nspire-g++
TNS_LD      ?= nspire-g++
# atomic_shim.c: __atomic_exchange_N for the core's std::atomic (ARMv5, no libatomic; one thread, as under qemu)
TNS_SRCS    := src/fe/tns_main.c src/app/platform_nspire.c src/app/platform_nspire_ui.c $(APP_COMMON) $(APP_DEV_TNS) src/platform/arm_qemu/atomic_shim.c \
               src/core/sram/core_stack_wrap.c   # perf/core-stack: with CS_WRAP_LD and fwrite/fread (below)
TNS_APP_CFLAGS = $(ARCH) $(ARM_OPT) $(INT32) \
                 -Wall -Wextra -Wno-unused-parameter $(FE_INCLUDES) $(APP_INCLUDES)
TNS_CFLAGS   = $(ARCH) $(ARM_OPT) $(INT32) \
               -Wall -Wextra -Wno-unused-parameter $(INCLUDES) $(APP_INCLUDES)
# clock1: the core's fixed date (src/noods/rtc_fixed.cpp) is the PC's and qemu's; the calculator keeps the real time()
TNS_CORE    := $(filter-out src/noods/rtc_fixed.cpp,$(filter %.cpp,$(CORE_SRCS)))   # the .c core files (CPU=block: src/core/cpu/*.c) go through the %.c rule
TNS_OBJS    := $(patsubst %.c,$(TNS_OBJ)/%.o,$(TNS_SRCS) $(filter %.c,$(CORE_SRCS))) \
               $(patsubst %.cpp,$(TNS_OBJ)/%.o,$(TNS_CORE)) \
               $(if $(filter stub,$(CORE)),,$(if $(GEOM_REF_SRC),$(TNS_OBJ)/ext/geom_ref.o))
TNS_OBJS    += $(patsubst %.S,$(TNS_OBJ)/%.o,$(filter %.S,$(CORE_SRCS)))   # the 2D renderer's ARM kernels (src/video/*.S)
TNS_OBJS    += $(patsubst %.S,$(TNS_OBJ)/%.o,$(APP_CLOCK_TNS))   # clock1: gpSP's clock switch (runs from on-chip SRAM)
TNS_LDFLAGS := -Wl,--gc-sections $(APP_DEV_LD) -Wl,--wrap=abort   # review-fe-hw 1: abort() restores the LCD and timer (platform_nspire.c)
TNS_LDFLAGS += $(CS_WRAP_LD) -Wl,--wrap=fwrite,--wrap=fread   # perf/core-stack: OS calls from the core's stack (core_stack_wrap.c)
# M7: hot ordering file (hot_sections.ld or pgo/hot_tns.ld). When PGO=1 lenient builds fall back on any stale
# module (e.g. an edited dma.cpp or another GCC version), move jit_c_fallback after nds_hot_end so the stretch
# stays strictly <= 0x10000 instead of overflowing 64 KB on-chip SRAM.
TNS_PICK_HOT = hot='$(HOT_LD_TNS)'; \
	if [ -n '$(PGO_OBJS)' ] && [ -n "$$(tools/pgo_cc.sh stale $(PGO_OBJS))" ]; then \
	    hot='$(BUILD)/tns/hot_stale.ld'; \
	    sed -e '/^  \*(\.text\.jit_c_fallback)$$/d' \
	        -e 's|^  KEEP(\*(\.text\.nds_hot_end))$$|&\n    *(.text.jit_c_fallback)|' \
	        '$(HOT_LD_TNS)' > "$$hot"; \
	    if [ -f '$(TNS_OBJ)/src/noods/core/gpu/gpu_3d.nopgo' ]; then \
	        sed -i 's|_ZN11Interpreter13sendInterruptEi)|_ZN11Interpreter13sendInterruptEi.part.0)|' "$$hot"; \
	    fi; \
	fi
# color-support marks the program as supporting the CX II screen (no compatibility-mode dialog). --name stays "ndspire",
# the program's own message boxes' title (tns_main.c, platform_nspire.c); only the file's name changed (fe/trim)
TNS_ZEHN    := --name "ndspire" --author "ndspire" --version 1 --color-support=true --clickpad-support=false \
               --240x320-support=true --compress --ndless-min 31 --ndless-rev-min 2001
# (240x320-support is said, not left to genzehn: it guesses it from the program's own drawing calls, and without it Ndless
# puts the CX II's screen in the CX's compatibility mode, also for a program started by this one. ZEHN_CX2: checked)
ZEHN_CX2     = genzehn --info --input $(1) | grep -q "supports the HW-W 240x320 LCD" || { echo "$(1): not marked for the CX II's screen" >&2; exit 1; }

TNS_OUT     := $(if $(filter 1,$(VIEWCACHE)),,$(BUILD)/tns/)_NDSpire.tns
# EXP-0116: the pages of the SRAM's level 3 this build may use (Makefile SRAM_L3)
TNS_L3_OBJS := $(TNS_OBJ)/src/core/sram/sram.o
$(TNS_L3_OBJS): private TNS_CFLAGS += -DSRAM_L3_PROVEN=0x$(SRAM_L3)u $(L3_DEF)
$(TNS_L3_OBJS): $(BUILD)/gen/sram_l3.txt
tns: $(TNS_OUT)
$(TNS_OBJ)/src/app/%.o $(TNS_OBJ)/src/rom/%.o $(TNS_OBJ)/third_party/%.o: TNS_CFLAGS = $(TNS_APP_CFLAGS)
$(TNS_OBJ)/src/app/dev/%.o $(TNS_OBJ)/third_party/%.o: XFLAGS = $(DEV_XFLAGS)
# nspire-usbms at -Os (gpSP Makefile:290-301, PocketSNES Makefile.nspire: its retry loops are not inlined into every
# command; each command waits on the drive, milliseconds)
$(TNS_OBJ)/$(MS_DIR)/%.o: XFLAGS = $(DEV_XFLAGS) -Os -Wno-unused-parameter -Wno-implicit-fallthrough
$(TNS_OBJ)/%.o: %.c $(BUILD)/tns/.sound $(TNS_OBJ)/.cflags
	@mkdir -p $(dir $@)
	$(PGO_CC) $(TNS_CC) -std=gnu11 $(TNS_CFLAGS) $(XFLAGS) -MMD -MP -c $< -o $@
$(TNS_OBJ)/%.o: %.S $(TNS_OBJ)/.asflags
	@mkdir -p $(dir $@)
	$(TNS_CC) $(ARCH) -I$(BUILD)/gen -Isrc/core/jit -MMD -MP -c $< -o $@
$(TNS_OBJ)/src/app/proflog.o: $(BUILD_ID_H)
$(TNS_OBJ)/src/app/proflog.o: XFLAGS = -I$(BUILD)/gen
$(TNS_OBJ)/src/core/jit/jit_stubs.o $(TNS_OBJ)/src/core/jit/jit_tpl_arm.o: $(BUILD)/gen/jit_offsets.h src/core/jit/jit_config.h src/core/jit/jit_tpl.h
$(TNS_OBJ)/%.o: %.cpp $(TNS_OBJ)/.cxxflags
	@mkdir -p $(dir $@)
	$(PGO_CC) $(TNS_CXX) $(ARM_CXXFLAGS) $(INCLUDES) -MMD -MP -c $< -o $@
ifneq ($(GEOM_REF_SRC),)
$(TNS_OBJ)/ext/geom_ref.o: $(GEOM_REF_SRC) $(GEOM_REF_DIR)/geom_ref.h $(TNS_OBJ)/.cxxflags
	@mkdir -p $(dir $@)
	$(TNS_CXX) $(ARM_CXXFLAGS) $(INCLUDES) -MMD -MP -c $< -o $@
endif
$(TNS_OBJ)/$(BUILD)/gen/%.o: $(BUILD)/gen/%.c $(TNS_OBJ)/.cflags
	@mkdir -p $(dir $@)
	$(TNS_CC) -std=gnu11 $(ARCH) -O2 -c $< -o $@
$(BUILD)/tns/nds4nspire.elf: $(TNS_OBJS) $(BUILD)/tns/cpu.txt $(HOT_LD_TNS) $(BUILD)/tns/nds4nspire.elf.link
	@$(TNS_PICK_HOT); printf '%s\n' "$$hot" > $(BUILD)/tns/hot_order.txt; \
	$(TNS_LD) $(TNS_OBJS) -o $@ $(TNS_LDFLAGS) -Wl,--section-ordering-file="$$hot" -Wl,-Map=$(BUILD)/tns/nds4nspire.map   # (the map: tools/cpu/core_stack_audit.py)
$(TNS_OUT): $(BUILD)/tns/nds4nspire.elf
	genzehn --input $< --output $(BUILD)/tns/nds4nspire.zehn $(TNS_ZEHN)
	@$(call ZEHN_CX2,$(BUILD)/tns/nds4nspire.zehn)
	make-prg $(BUILD)/tns/nds4nspire.zehn $@
-include $(TNS_OBJS:.o=.d)

# make tns-autotest: _NDSpire_autotest.tns, the headless runner (src/fe/headless_main.c) on the calculator, run by a
# job file (src/fe/tns_autotest.c; tools/calc_run.sh sends it and fetches the result). The core's objects as make tns
# has them; none of the frontend's (the runner has its own fe_vblank and rom_read). Unlike make tns it has the core's
# fixed date (rtc_fixed.cpp and its --wrap=time,localtime, as the PC and arm-qemu runners): a job's hashes are compared
# with theirs, and must not depend on the calculator's clock.
# Its ROM reader is the frontend's (AUTOTEST_ROM, mk/arm-pgo.mk).
AUTOTEST_OUT  := $(BUILD)/tns/_NDSpire_autotest.tns
AUTOTEST_OBJS := $(TNS_OBJ)/src/fe/tns_autotest.o $(TNS_OBJ)/src/fe/autotest_clock.o $(TNS_OBJ)/src/fe/clock_switch_timing.o $(TNS_OBJ)/src/fe/nn_proto.o $(TNS_OBJ)/autotest/headless_main.o $(patsubst %.c,$(TNS_OBJ)/%.o,$(AUTOTEST_ROM)) \
                 $(TNS_OBJ)/src/app/dev/nspire_os.o $(TNS_OBJ)/src/app/ptimer.o $(TNS_OBJ)/src/app/draw.o $(TNS_OBJ)/src/platform/arm_qemu/atomic_shim.o \
                 $(TNS_OBJ)/autotest/core_stack_wrap.o $(TNS_OBJ)/src/fe/heap_track.o \
                 $(patsubst %.c,$(TNS_OBJ)/%.o,$(filter %.c,$(CORE_SRCS))) $(patsubst %.cpp,$(TNS_OBJ)/%.o,$(TNS_CORE)) \
                 $(patsubst %.S,$(TNS_OBJ)/%.o,$(filter %.S,$(CORE_SRCS))) $(TNS_OBJ)/src/noods/rtc_fixed.o \
                 $(if $(filter stub,$(CORE)),,$(if $(GEOM_REF_SRC),$(TNS_OBJ)/ext/geom_ref.o))
# SRAM_PROBE=1: the hardware check of the SRAM's level 3 as a job (tools/sram_probe/sram3_probe.c, calc_sram3.sh). One
# object: the probe with a mover of its own that may use all 13 pages, every name in it local but the job's, and the
# places of the program that the mover looks for (weak) renamed so that it finds none: neither sees the server's own
# mover, JIT or raster.
SRAM_PROBE ?= 0
ifeq ($(SRAM_PROBE),1)
AUTOTEST_OBJS += $(TNS_OBJ)/autotest/sram3_job.o
$(TNS_OBJ)/src/fe/tns_autotest.o: private TNS_CFLAGS += -DAUTOTEST_SRAM_PROBE
endif
SRAM3_JOB_CC := nspire-gcc -marm -mcpu=arm926ej-s -fomit-frame-pointer -fno-strict-aliasing -Wall -Wextra -DNDS_SRAM_LEVEL3=1 -DSRAM_L3_PROVEN=0x1FFFu
SRAM3_WEAK   := blk_sram_regions2 noods_sram_regions3 nds_l3_data nds_l3_end nds_l3_pf r3df_pf_onchip jit_write_code
$(TNS_OBJ)/autotest/sram3_job.o: tools/sram_probe/sram3_probe.c tools/sram_probe/probe_common.h tools/sram_probe/l3_known.h \
                                 src/core/sram/sram.c src/core/sram/sram.h src/fe/autotest.h
	@mkdir -p $(dir $@)
	$(SRAM3_JOB_CC) -Os -DSRAM_PROBE_JOB -Isrc/app/dev -Isrc/app -c $< -o $(@:.o=_probe.o)
	$(SRAM3_JOB_CC) -O2 -c src/core/sram/sram.c -o $(@:.o=_mover.o)
	arm-none-eabi-ld -r $(@:.o=_probe.o) $(@:.o=_mover.o) -o $(@:.o=_all.o)
	arm-none-eabi-objcopy --keep-global-symbol=sram3_probe_job $(foreach s,$(SRAM3_WEAK),--redefine-sym $(s)=sram3_job_no_$(s)) \
	    --rename-section .text.nds_hot_begin=.text.sram3_job_begin --rename-section .text.nds_hot_end=.text.sram3_job_end $(@:.o=_all.o) $@
.PHONY: tns-autotest
tns-autotest: $(AUTOTEST_OUT)
$(TNS_OBJ)/autotest/headless_main.o: src/fe/headless_main.c $(BUILD)/tns/.sound $(TNS_OBJ)/.cflags
	@mkdir -p $(dir $@)
	$(TNS_CC) -std=gnu11 $(TNS_CFLAGS) -Dmain=headless_main -DNDS_AUTOTEST -MMD -MP -c $< -o $@
	@# its globals in two sections of their own (hl_data, hl_bss), which tns_autotest.c puts back between jobs.
	@# hl_bss is made PROGBITS (its zeros in the file): genzehn keeps room for one NOBITS section only, the last one
	@# (skipped_nobits = size, not +=), so a second NOBITS section after .bss leaves .bss's room out at load
	@# (no section renamed: objcopy would do nothing and say nothing; the link then fails on __start_hl_data, tns_autotest.c)
	arm-none-eabi-objcopy $$(arm-none-eabi-objdump -h $@ | awk '$$2 ~ /^\.data\./ {printf " --rename-section %s=hl_data", $$2} $$2 ~ /^\.bss\./ {printf " --rename-section %s=hl_bss,alloc,load,contents,data", $$2}') $@
# (its memory is noted block by block, and what is left at its end given back: src/fe/heap_track.c)
$(TNS_OBJ)/autotest/core_stack_wrap.o: src/core/sram/core_stack_wrap.c src/core/sram/core_stack.h $(TNS_OBJ)/.cflags
	@mkdir -p $(dir $@)
	$(TNS_CC) -std=gnu11 $(TNS_CFLAGS) -DCS_TRACK -c $< -o $@
$(TNS_OBJ)/src/fe/tns_autotest.o: XFLAGS = -Isrc/app/dev -Isrc/app -I$(BUILD)/gen/autotest
$(TNS_OBJ)/src/fe/autotest_rom.o: XFLAGS = $(APP_INCLUDES)
# the build's name: in the program (the "note build" line, cmd "build") and beside it, for tools/calc_run.sh
AUTOTEST_ID_H := $(BUILD)/gen/autotest/build_id.h
$(AUTOTEST_ID_H): FORCE
	@mkdir -p $(dir $@)
	@p="$@.tmp.$$$$"; sh tools/build_id.sh autotest $(if $(filter 1,$(PGO)),,-nopgo)$(if $(filter 0,$(SRAM_L3)),,-l3.$(SRAM_L3)) > "$$p" && \
	if cmp -s "$$p" "$@" 2>/dev/null; then rm -f "$$p"; else mv -f "$$p" "$@"; fi
$(TNS_OBJ)/src/fe/tns_autotest.o: $(AUTOTEST_ID_H)
$(TNS_OBJ)/src/fe/clock_switch_timing.o: src/app/dev/clock_switch_nspire.S
$(BUILD)/tns/autotest.elf: $(AUTOTEST_OBJS) $(BUILD)/tns/cpu.txt $(HOT_LD_TNS) $(BUILD)/tns/autotest.elf.link
	@$(TNS_PICK_HOT); \
	$(TNS_LD) $(AUTOTEST_OBJS) -o $@ $(TNS_LDFLAGS) -Wl,--section-ordering-file="$$hot" -Wl,--wrap=time,--wrap=localtime \
	    -Wl,--wrap=_malloc_r,--wrap=_calloc_r,--wrap=_realloc_r,--wrap=_free_r,--wrap=_exit
$(AUTOTEST_OUT): $(BUILD)/tns/autotest.elf
	genzehn --input $< --output $(BUILD)/tns/autotest.zehn $(subst "ndspire","ndspire-autotest",$(TNS_ZEHN))
	@$(call ZEHN_CX2,$(BUILD)/tns/autotest.zehn)
	make-prg $(BUILD)/tns/autotest.zehn $@
	sed -n 's/^#define AUTOTEST_BUILD "\(.*\)"/\1/p' $(AUTOTEST_ID_H) > $(BUILD)/tns/_NDSpire_autotest.build
-include $(TNS_OBJ)/autotest/headless_main.d
# _NDSpire_loop.tns, which starts it again after an update (src/fe/autotest_loop.c)
tns-autotest: $(BUILD)/tns/_NDSpire_loop.tns
$(BUILD)/tns/_NDSpire_loop.tns: src/fe/autotest_loop.c src/fe/autotest_loop.h
	nspire-gcc -Os -marm -Wall -Wextra $< -o $(BUILD)/tns/autotest_loop.elf
	genzehn --input $(BUILD)/tns/autotest_loop.elf --output $(BUILD)/tns/autotest_loop.zehn $(subst "ndspire","ndspire-loop",$(TNS_ZEHN))
	@$(call ZEHN_CX2,$(BUILD)/tns/autotest_loop.zehn)
	make-prg $(BUILD)/tns/autotest_loop.zehn $@
# (the server's own objects: tns_autotest.o and nn_proto.o share nn_proto.h's struct and must be rebuilt together)
-include $(TNS_OBJ)/src/fe/tns_autotest.d $(TNS_OBJ)/src/fe/nn_proto.d

# make calc-nn LIBNSPIRE=DIR: build/pc/calc_nn, the PC side of the autotest's data channel (tools/calc_nn.c;
# docs/CALC-AUTOTEST.md). DIR: libnspire's source (github.com/Vogtinator/libnspire), compiled in (its service and data
# layers are not in its installed header; its config.h, which its ./configure would write, is made here: only the byte
# order is asked of it). Needs libusb-1.0 (LIBUSB_CFLAGS, LIBUSB_LIBS if pkg-config has no libusb-1.0).
LIBUSB_CFLAGS ?= $(shell pkg-config --cflags libusb-1.0 2>/dev/null)
LIBUSB_LIBS   ?= $(shell pkg-config --libs libusb-1.0 2>/dev/null)
CALC_NN_C   = $(wildcard $(LIBNSPIRE)/src/*.c $(LIBNSPIRE)/src/services/*.c)
CALC_NN_CXX = $(wildcard $(LIBNSPIRE)/src/*.cpp)
CALC_NN_INC = -I$(abspath $(LIBNSPIRE))/src -I$(abspath $(LIBNSPIRE))/src/api -I$(abspath $(BUILD))/pc/calc_nn_obj $(LIBUSB_CFLAGS)
.PHONY: calc-nn
calc-nn:
	@[ -f "$(LIBNSPIRE)/src/service.h" ] || { echo "make calc-nn LIBNSPIRE=/path/to/libnspire (its source)"; exit 1; }
	@mkdir -p $(BUILD)/pc/calc_nn_obj
	@printf '%s\n' '#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__' '#define ENDIAN_BIG 1' '#else' '#define ENDIAN_LITTLE 1' '#endif' > $(BUILD)/pc/calc_nn_obj/config.h
	cd $(BUILD)/pc/calc_nn_obj && cc -O2 -w $(CALC_NN_INC) -c $(abspath $(CALC_NN_C))
	cd $(BUILD)/pc/calc_nn_obj && c++ -O2 -w $(CALC_NN_INC) -c $(abspath $(CALC_NN_CXX))
	cc -O2 -Wall -Wextra -Isrc/fe $(CALC_NN_INC) -c tools/calc_nn.c -o $(BUILD)/pc/calc_nn_obj/calc_nn_main.o
	c++ $(BUILD)/pc/calc_nn_obj/*.o -o $(BUILD)/pc/calc_nn $(LIBUSB_LIBS)

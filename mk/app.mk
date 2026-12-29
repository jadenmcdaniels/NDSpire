# The frontend program (src/app, "Frontend F1" in DEVNOTES.md): the same sources on the PC (platform_host.c ->
# build/pc/nds4nspire) and the calculator (platform_nspire.c + tns_main.c -> _NDSpire.tns, mk/tns.mk).
APP_UI_SRCS  := $(filter-out src/app/platform_host.c src/app/platform_nspire.c src/app/platform_nspire_ui.c src/app/devices_none.c,$(sort $(wildcard src/app/*.c)))
# ---- Frontend F2: the USB device layer (DEVNOTES "Frontend F2"). SOUND=1 (default): src/app/dev over the vendored
# nspire-usbaudio + nspire-usbshim (third_party, README.md there) on the calculator, over the fake adapter
# (dev_host.c) on the PC. SOUND=0: devices_none.c, nothing of third_party. The driver's queue as gpSP builds it
# (PocketSNES Makefile.nspire: UA_NX 4, UA_NF 14, UA_START_ONE, RING_FRAMES 16384: every file that includes pcm.h
# must see the same RING_FRAMES).
# The USB drive (branch fe/usbdrive, DEVNOTES "Frontend: the USB drive"): nspire-usbms (third_party, its SCSI layer and
# FatFs) through gpSP r19's nspire_drive.c (PocketSNES's copy) in the same SOUND=1 device build; on the calculator
# usbms_nspire.c through gpSP's wrapper nspire_drive_os.c, on the PC the library's own pretend drive
# (tests/fake_drive.c over a disk image, dev_host.c plugs it). The library at -Os as gpSP and PocketSNES build it.
SOUND        ?= 1
UA_DIR       := third_party/nspire-usbaudio/src
SHIM_DIR     := third_party/nspire-usbshim
MS_DIR       := third_party/nspire-usbms
MS_SRCS      := $(MS_DIR)/msc.c $(MS_DIR)/usbms.c $(MS_DIR)/fatfs/ff.c $(MS_DIR)/fatfs/ffunicode.c
ifeq ($(SOUND),1)
APP_DEFS     := -DAPP_SOUND -DUA_NX=4 -DUA_NF=14 -DUA_START_ONE -DRING_FRAMES=16384 -I$(MS_DIR)
APP_DEV_SRCS := $(addprefix src/app/dev/,devices.c usbsound.c dev_quiet.c dev_log.c dev_compat.c nspire_usbport.c nspire_drive.c \
                  dev_usbwatch.c nspire_usbcycle.c) \
                $(UA_DIR)/pcm.c $(MS_SRCS)
APP_DEV_PC   := src/app/dev/dev_host.c $(MS_DIR)/tests/fake_drive.c
APP_DEV_TNS  := $(addprefix src/app/dev/,nspire_os.c nspire_exit.c nspire_audio_os.c nspire_drive_os.c dev_exit_wraps.c dev_portused.c) \
                $(UA_DIR)/uac.c $(SHIM_DIR)/usbshim.c
APP_DEV_LD   := -Wl,--wrap=nspire_os_backstop_arm
# the PC: every bulk transfer of the pretend drive costs an OS tick of virtual time (dev_host.c, the calculator's
# usbms_nspire.c sleeps in the OS until each transfer's completion)
APP_PC_LD    := -Wl,--wrap=usbms_platform_transport -Wl,--wrap=usbms_platform_mem_take
else
APP_DEFS     := -DNSPIRE_NO_USBMS
APP_DEV_SRCS := src/app/devices_none.c src/app/dev/dev_quiet.c
APP_DEV_PC   :=
APP_DEV_TNS  :=
APP_DEV_LD   :=
APP_PC_LD    :=
endif
# gpSP's device files and the drivers: their header names (common.h, nspire.h ...) from src/app/dev/compat only;
# gpSP's -funsigned-char for them (PocketSNES Makefile.nspire DEV_CFLAGS)
DEV_XFLAGS   := -Isrc/app/dev/compat -I$(UA_DIR) -I$(SHIM_DIR) -I$(MS_DIR) -funsigned-char -Wno-sign-compare -Wno-unused-function
# clock1: gpSP r19's CPU clock switch (src/app/dev/nspire_clock.c, built through nspire_clock_glue.c: the hardware on
# the calculator, gpSP's NSPIRE_CLOCK_FAKE_HW on the PC), in every build (SOUND=0 too); its switch in assembler for the
# calculator (APP_CLOCK_TNS, mk/tns.mk)
APP_CLOCK_SRCS := src/app/dev/nspire_clock_glue.c
APP_CLOCK_TNS  := src/app/dev/clock_switch_nspire.S
ROM_SRCS     := src/rom/rom_cache.c src/rom/ndz.c src/rom/inflate.c src/rom/gamedb.c src/rom/banner.c
GEN_GAMEDB   := $(BUILD)/gen/gamedb_data.c
APP_COMMON   := $(APP_UI_SRCS) $(ROM_SRCS) $(GEN_GAMEDB) $(APP_DEV_SRCS) $(APP_CLOCK_SRCS)
APP_INCLUDES := -Isrc/app -Isrc/rom -Isrc/app/dev $(APP_DEFS)
$(GEN_GAMEDB): data/gamedb.bin tools/bin2c.py
	@mkdir -p $(dir $@)
	python3 tools/bin2c.py $< $@ gamedb_bin

APP_PC_OBJS := $(patsubst %.c,$(BUILD)/pc/app/%.o,$(APP_COMMON) $(APP_DEV_PC) src/app/platform_host.c)
$(BUILD)/pc/app/src/app/dev/%.o $(BUILD)/pc/app/third_party/%.o: XFLAGS = $(DEV_XFLAGS) -DNSPIRE_HOST
# nspire_drive.c as on the calculator (PocketSNES Makefile:72-74: NSPIRE_HOST is gpSP's own PC harness's image switch)
$(BUILD)/pc/app/src/app/dev/nspire_drive.o: XFLAGS = $(DEV_XFLAGS)
$(BUILD)/pc/app/$(MS_DIR)/%.o: XFLAGS = $(DEV_XFLAGS) -Wno-unused-parameter -Wno-implicit-fallthrough
$(BUILD)/pc/app/%.o: %.c $(BUILD)/pc/app/.sound $(BUILD)/pc/app/.cflags
	@mkdir -p $(dir $@)
	$(PC_CC) -std=gnu11 $(PC_CFLAGS) $(APP_INCLUDES) $(XFLAGS) -c $< -o $@
# switching SOUND rebuilds the objects (make doesn't see changed flags; PocketSNES's DEV_STAMP idea: the stamp is
# rewritten only when the switch changed)
.PHONY: FORCE
$(BUILD)/pc/app/.sound $(BUILD)/tns/.sound: FORCE
	@mkdir -p $(dir $@)
	@echo "SOUND=$(SOUND)" > $@.new
	@cmp -s $@.new $@ || mv -f $@.new $@
# fe/prof1: the build id in the logger's header (src/app/proflog.c, tools/build_id.sh): the commit, "+" with uncommitted
# changes under src/mk/Makefile; rewritten only when it changed (as the .sound stamp), so only proflog.o rebuilds
BUILD_ID_H := $(BUILD)/gen/build_id.h
$(BUILD_ID_H): FORCE
	@mkdir -p $(dir $@)
	@sh tools/build_id.sh > $@.new
	@cmp -s $@.new $@ || mv -f $@.new $@
$(BUILD)/pc/app/src/app/proflog.o: $(BUILD_ID_H)
$(BUILD)/pc/app/src/app/proflog.o: XFLAGS = -I$(BUILD)/gen
$(BUILD)/pc/app/$(BUILD)/gen/%.o: $(BUILD)/gen/%.c $(PC_OBJ)/.cflags
	@mkdir -p $(dir $@)
	$(PC_CC) -std=gnu11 $(PC_CFLAGS) -c $< -o $@
-include $(APP_PC_OBJS:.o=.d)

# tools/fe_bench: the picture kernels' instruction counts under the ARM926 plugin
# (the shim paths spelled out: TEST_SHIMS is defined in mk/arm-qemu.mk, included after this file)
$(BUILD)/bench/fe_bench.elf: tools/fe_bench/fe_bench.c src/app/layout.c src/app/rotate.c src/app/uikit.c $(addprefix $(BUILD)/arm-qemu/shim/,newlib_shim.o atomic_shim.o arena_shim_test.o)
	@mkdir -p $(dir $@)
	$(ARM_CC) $(ARM_CFLAGS) -std=gnu11 -Wall -Wno-unused-parameter -Isrc/app -Isrc/fe $^ $(ARM_LDFLAGS) -o $@
# tools/fe_bench/snd_bench: the sound path's instruction counts per frame (audio.c's kernels, the driver's pcm.c)
$(BUILD)/bench/snd_bench.elf: tools/fe_bench/snd_bench.c src/app/audio.c $(UA_DIR)/pcm.c $(addprefix $(BUILD)/arm-qemu/shim/,newlib_shim.o atomic_shim.o arena_shim_test.o)
	@mkdir -p $(dir $@)
	$(ARM_CC) $(ARM_CFLAGS) -std=gnu11 -Wall -Wno-unused-parameter -Isrc/app -Isrc/fe -I$(UA_DIR) -DRING_FRAMES=16384 $^ $(ARM_LDFLAGS) -o $@

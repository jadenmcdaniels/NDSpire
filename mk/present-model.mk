# Optional single-screen diagnostics. Only these small objects use the alternative
# runner. The CPU, GPU and memory objects are the ordinary ARM/QEMU build's.
PRESENT_DIR := $(BUILD)/present-model
PRESENT_SRCS := tools/speed/present_device.c src/fe/headless_main.c \
                src/app/layout.c src/app/rotate.c src/app/pacer.c src/app/draw.c src/app/uikit.c src/app/platform_common.c
PRESENT_OBJS := $(patsubst %.c,$(PRESENT_DIR)/%.o,$(PRESENT_SRCS))
.PHONY: present-model
$(PRESENT_DIR)/check-pacer: tools/speed/present_cadence.c src/app/pacer.c src/app/pacer.h src/app/platform.h
	@mkdir -p $(dir $@)
	$(PC_CC) -std=gnu11 -O2 -Wall -Wextra tools/speed/present_cadence.c src/app/pacer.c -o $@
present-model: $(PRESENT_DIR)/check-pacer $(PRESENT_DIR)/nds4nspire.elf $(BUILD)/pc/nds4nspire-headless plugin
$(PRESENT_DIR)/%.o: %.c $(PRESENT_DIR)/.cflags
	@mkdir -p $(dir $@)
	$(ARM_CC) -std=gnu11 $(ARM_CFLAGS) -Wall -Wextra -Wno-unused-parameter $(INCLUDES) $(APP_INCLUDES) -DNDS_PRESENT_MODEL -MMD -MP -c $< -o $@
$(PRESENT_DIR)/nds4nspire.elf: $(filter-out $(ARM_OBJ)/src/fe/headless_main.o,$(ARM_OBJS)) $(PRESENT_OBJS) $(CS_WRAP_OBJ) $(SHIMS) $(HOT_LD_ARM) $(PRESENT_DIR)/nds4nspire.elf.link
	$(ARM_LINK) $(PRESENT_OBJS) $(filter-out $(ARM_OBJ)/src/fe/headless_main.o,$(ARM_OBJS)) $(CS_WRAP_OBJ) $(SHIMS) $(ARM_LDFLAGS) -Wl,--wrap=fwrite,--wrap=fread $(CS_WRAP_LD) -o $@
-include $(PRESENT_OBJS:.o=.d)

# Optional calibration runners with the calculator's NDZ and ROM cache. The
# USB file layer is backed by a read-only host fixture in these runners only.
CALIB_DIR := $(BUILD)/calib-model
CALIB_SRCS := tools/calib/rom_fixture.c src/fe/headless_main.c src/app/romsrc.c \
              $(filter-out src/rom/banner.c,$(ROM_SRCS)) $(GEN_GAMEDB)
CALIB_PC_OBJS := $(patsubst %.c,$(CALIB_DIR)/pc/%.o,$(CALIB_SRCS))
CALIB_ARM_OBJS := $(patsubst %.c,$(CALIB_DIR)/arm/%.o,$(CALIB_SRCS))
CALIB_FILTER := $(patsubst %.c,%.o,src/fe/headless_main.c src/fe/rom_flat.c)
.PHONY: calib-model
calib-model: $(CALIB_DIR)/headless $(CALIB_DIR)/nds4nspire.elf $(PRESENT_DIR)/check-pacer plugin
$(CALIB_DIR)/pc/%.o: %.c $(CALIB_DIR)/pc/.cflags
	@mkdir -p $(dir $@)
	$(PC_CC) -std=gnu11 $(PC_CFLAGS) $(APP_INCLUDES) -DNDS_CALIB_FIXTURE -c $< -o $@
$(CALIB_DIR)/arm/%.o: %.c $(CALIB_DIR)/arm/.cflags
	@mkdir -p $(dir $@)
	$(ARM_CC) -std=gnu11 $(ARM_CFLAGS) -Wall -Wextra -Wno-unused-parameter $(INCLUDES) $(APP_INCLUDES) -DNDS_CALIB_FIXTURE -DNDS_PRESENT_MODEL -MMD -MP -c $< -o $@
$(CALIB_DIR)/headless: $(CALIB_PC_OBJS) $(filter-out $(addprefix $(PC_OBJ)/,$(CALIB_FILTER)),$(PC_OBJS)) $(BUILD)/pc/cpu.txt $(CALIB_DIR)/headless.link
	$(PC_LINK) $(PC_SAN) $(filter %.o,$^) $(PC_LDEXTRA) -o $@
$(CALIB_DIR)/nds4nspire.elf: $(CALIB_ARM_OBJS) $(filter-out $(PRESENT_DIR)/src/fe/headless_main.o,$(PRESENT_OBJS)) $(filter-out $(addprefix $(ARM_OBJ)/,$(CALIB_FILTER)),$(ARM_OBJS)) $(CS_WRAP_OBJ) $(SHIMS) $(HOT_LD_ARM) $(BUILD)/arm-qemu/cpu.txt $(CALIB_DIR)/nds4nspire.elf.link
	$(ARM_LINK) $(filter %.o,$^) $(ARM_LDFLAGS) -Wl,--wrap=fwrite,--wrap=fread $(CS_WRAP_LD) -o $@
-include $(CALIB_PC_OBJS:.o=.d) $(CALIB_ARM_OBJS:.o=.d)

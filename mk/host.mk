# make pc: x86-64 gcc build of the frontend + core: build/pc/nds4nspire-headless (and nds4nspire).
# SAN=1 adds ASan/UBSan. nds4nspire is the frontend on the PC back end (scripted, src/app/platform_host.c).
PC_CC  ?= gcc
PC_CXX ?= g++
PC_OPT ?= -O2 -g $(PC_DEBUG_MAP)
SAN_FLAGS := -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer
PC_SAN := $(if $(SAN),$(SAN_FLAGS))
# CPU=block: the PC build also has the lockstep store log (NDS_LOCKSTEP); STATS=1 adds the M3 report counters
PC_CPUDEFS  = $(if $(CPU_DEFS),-DNDS_LOCKSTEP $(if $(STATS),-DIP_STATS))
PC_APP_CFLAGS = $(PC_OPT) $(PC_SAN) -Wall -Wextra -Wno-unused-parameter $(FE_INCLUDES) -MMD -MP
PC_CFLAGS   = $(PC_OPT) $(PC_SAN) -Wall -Wextra -Wno-unused-parameter $(INCLUDES) $(PC_CPUDEFS) -MMD -MP
PC_CXXFLAGS = $(PC_OPT) $(PC_SAN) -std=c++11 -w $(INCLUDES) $(PC_CPUDEFS) -MMD -MP
PC_OBJS := $(patsubst %.c,$(PC_OBJ)/%.o,$(filter %.c,$(APP_SRCS))) \
           $(patsubst %.cpp,$(PC_OBJ)/%.o,$(filter %.cpp,$(APP_SRCS))) \
           $(if $(filter stub,$(CORE)),,$(if $(GEOM_REF_SRC),$(PC_OBJ)/ext/geom_ref.o))
PC_LINK := $(if $(filter %.cpp,$(APP_SRCS)),$(PC_CXX),$(PC_CC))

pc: $(BUILD)/pc/nds4nspire-headless $(BUILD)/pc/nds4nspire
$(PC_OBJ)/%.o: %.c $(PC_OBJ)/.cflags
	@mkdir -p $(dir $@)
	$(PC_CC) -std=gnu11 $(PC_CFLAGS) -c $< -o $@
$(PC_OBJ)/%.o: %.cpp $(PC_OBJ)/.cxxflags
	@mkdir -p $(dir $@)
	$(PC_CXX) $(PC_CXXFLAGS) -c $< -o $@
ifneq ($(GEOM_REF_SRC),)
$(PC_OBJ)/ext/geom_ref.o: $(GEOM_REF_SRC) $(GEOM_REF_DIR)/geom_ref.h $(PC_OBJ)/.cxxflags
	@mkdir -p $(dir $@)
	$(PC_CXX) $(PC_CXXFLAGS) -c $< -o $@
endif
$(BUILD)/pc/nds4nspire-headless: $(PC_OBJS) $(BUILD)/pc/cpu.txt $(BUILD)/pc/nds4nspire-headless.link
	$(PC_LINK) $(PC_SAN) $(PC_OBJS) $(PC_LDEXTRA) -o $@
# The frontend program (mk/app.mk): the app objects + the core's objects (not the headless runner's)
PC_CORE_OBJS = $(filter-out $(patsubst %.c,$(PC_OBJ)/%.o,$(FE_SRCS)),$(PC_OBJS))
$(BUILD)/pc/nds4nspire: $(APP_PC_OBJS) $(PC_CORE_OBJS) $(PC_OBJ)/src/core/sram/sram_iowrap.o $(BUILD)/pc/cpu.txt $(BUILD)/pc/nds4nspire.link
	$(PC_LINK) $(PC_SAN) $(APP_PC_OBJS) $(PC_CORE_OBJS) $(PC_OBJ)/src/core/sram/sram_iowrap.o $(PC_LDEXTRA) $(APP_PC_LD) -lz -o $@
-include $(PC_OBJS:.o=.d)

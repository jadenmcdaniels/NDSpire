# save_files (issues #91, #92): save files of every kind through the real core and a program that saves as games do
# (saver.c, built here: no ROM needed, so CI runs it), and the frontend's question before an unwritten save is lost.
SUITE_save_files_SRCS    := tests/suites/save_files/save_files.c
SUITE_save_files_TARGET  := host
SAVER_BIN                := $(BUILD)/tests/obj/save_files/saver.bin
SAVER_HOST               := $(BUILD)/tests/host/save_files/save_files
SAVE_FILES_SPI_PC        := $(BUILD)/tests/obj/save_files/host/spi_detect.o
SUITE_save_files_HOSTOBJS = $(NOODS_PC_OBJS) $(SAVE_FILES_SPI_PC)
SUITE_save_files_LIBS    := -lstdc++
SUITE_save_files_CFLAGS   = -Wl,--wrap=time,--wrap=localtime -DSAVER_BIN='"$(SAVER_BIN)"' -DFRONTEND='"$(BUILD)/pc/nds4nspire"'
SUITE_save_files_INC     := src/noods
$(SAVE_FILES_SPI_PC): tests/suites/fe_api5/spi_detect.cpp $(BUILD)/pc/cpu.txt
	@mkdir -p $(dir $@)
	$(PC_CXX) $(PC_CXXFLAGS) -c $< -o $@
-include $(SAVE_FILES_SPI_PC:.o=.d)
$(SAVER_BIN): tests/suites/save_files/saver.c
	@mkdir -p $(dir $@)
	$(ARM_CC) -marm -march=armv5te -Os -ffreestanding -fno-builtin -Wall -Wextra -nostdlib -static -Wl,-Ttext=0x02000100,--section-start=.start=0x02000000 -Wl,-e,_start $< -o $(@:.bin=.elf)
	arm-none-eabi-objcopy -O binary $(@:.bin=.elf) $@
$(SAVER_HOST): $(SAVER_BIN) $(BUILD)/pc/nds4nspire

# fe_api5 (branch fe/usbdrive, FE_API 5): the stream forms of the states and saves write the path forms' bytes and
# load the same machine; nds_core_request_stop from inside a ROM read ends nds_core_run without that frame.
SUITE_fe_api5_SRCS    := tests/suites/fe_api5/fe_api5.c
SUITE_fe_api5_TARGET  := host
FE_API5_SPI_PC        := $(BUILD)/tests/obj/fe_api5/host/spi_detect.o
SUITE_fe_api5_HOSTOBJS = $(NOODS_PC_OBJS) $(FE_API5_SPI_PC)
SUITE_fe_api5_LIBS    := -lstdc++
SUITE_fe_api5_CFLAGS  := -Wl,--wrap=time,--wrap=localtime
SUITE_fe_api5_INC     := src/noods
SUITE_fe_api5_ROMS := testroms
$(FE_API5_SPI_PC): tests/suites/fe_api5/spi_detect.cpp $(BUILD)/pc/cpu.txt
	@mkdir -p $(dir $@)
	$(PC_CXX) $(PC_CXXFLAGS) -c $< -o $@
-include $(FE_API5_SPI_PC:.o=.d)   # (it includes core.h: an object made before Core changed has another size of it)

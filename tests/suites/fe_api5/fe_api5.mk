# fe_api5 (branch fe/usbdrive, FE_API 5): the stream forms of the states and saves write the path forms' bytes and
# load the same machine; nds_core_request_stop from inside a ROM read ends nds_core_run without that frame.
SUITE_fe_api5_SRCS    := tests/suites/fe_api5/fe_api5.c
SUITE_fe_api5_TARGET  := host
SUITE_fe_api5_HOSTOBJS = $(NOODS_PC_OBJS)
SUITE_fe_api5_LIBS    := -lstdc++
SUITE_fe_api5_CFLAGS  := -Wl,--wrap=time,--wrap=localtime
SUITE_fe_api5_INC     := src/noods
SUITE_fe_api5_ROMS := testroms

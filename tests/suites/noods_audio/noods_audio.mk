SUITE_noods_audio_SRCS    := tests/suites/noods_audio/noods_audio.c src/fe/rom_flat.c
SUITE_noods_audio_TARGET  := host arm
SUITE_noods_audio_HOSTOBJS = $(NOODS_PC_OBJS)
SUITE_noods_audio_ARMOBJS  = $(NOODS_ARM_OBJS)
SUITE_noods_audio_LIBS    := -lstdc++
SUITE_noods_audio_CFLAGS  := -Wl,--wrap=time,--wrap=localtime
SUITE_noods_audio_BIGHEAP := 1
SUITE_noods_audio_INC := src/noods
SUITE_noods_audio_ROMS := testroms

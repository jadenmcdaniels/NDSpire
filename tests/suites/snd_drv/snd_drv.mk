# perf/snd-hle: unit tests for the audible ARM7 sound-driver HLE's driver (src/noods/core/hle/snd_drv.cpp SndDrv):
# its tables and formulas, every command, the sequencer's events, notes on the three channel kinds, the envelope,
# what it refuses (fail closed), quiet mode, a state round trip. A fake SndPort plays the machine.
SUITE_snd_drv_SRCS     := tests/suites/snd_drv/snd_drv.cpp src/fe/rom_flat.c
SUITE_snd_drv_TARGET   := host arm
SUITE_snd_drv_HOSTOBJS  = $(NOODS_PC_OBJS)
SUITE_snd_drv_ARMOBJS   = $(NOODS_ARM_OBJS)
SUITE_snd_drv_LIBS     := -lstdc++
SUITE_snd_drv_INC      := src
SUITE_snd_drv_CFLAGS    = -Wl,--wrap=time,--wrap=localtime $(INCLUDES)
SUITE_snd_drv_BIGHEAP  := 1
SUITE_snd_drv_ROMS := testroms

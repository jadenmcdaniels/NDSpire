SUITE_noods_video_SRCS    := tests/suites/noods_video/noods_video.c src/fe/rom_flat.c
SUITE_noods_video_TARGET  := host
SUITE_noods_video_HOSTOBJS = $(NOODS_PC_OBJS)
SUITE_noods_video_LIBS    := -lstdc++
SUITE_noods_video_CFLAGS  := -Wl,--wrap=time,--wrap=localtime
SUITE_noods_video_INC     := src/noods tests/suites/noods_video
SUITE_noods_video_ROMS := testroms

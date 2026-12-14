SUITE_noods_video_games_SRCS    := tests/suites/noods_video_games/noods_video_games.c src/fe/rom_flat.c
SUITE_noods_video_games_TARGET  := host
SUITE_noods_video_games_GAMES   := 1
SUITE_noods_video_games_HOSTOBJS = $(NOODS_PC_OBJS)
SUITE_noods_video_games_LIBS    := -lstdc++
SUITE_noods_video_games_CFLAGS  := -Wl,--wrap=time,--wrap=localtime
SUITE_noods_video_games_INC     := src/noods tests/suites/noods_video

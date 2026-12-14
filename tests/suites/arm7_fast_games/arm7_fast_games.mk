# dec09 arm7hle (make test-games, host): the silent SND HLE handing the sound back to the real ARM7 on the three
# games (unmute mid-run, a muted state loaded with sound, Sound Off mid-game and an audio-on state loaded muted).
SUITE_arm7_fast_games_SRCS     := tests/suites/arm7_fast_games/arm7_fast_games.c
SUITE_arm7_fast_games_TARGET   := host
SUITE_arm7_fast_games_GAMES    := 1
SUITE_arm7_fast_games_RESOURCE := arm7_fast_games

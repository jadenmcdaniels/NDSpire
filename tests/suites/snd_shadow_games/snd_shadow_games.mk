# perf/snd-hle (make test-games, host): the audible ARM7 sound-driver HLE on the three games, read in place: the
# shadow gate (the real driver and SndDrv on the same lists, write for write), the HLE playing (key on), its v12
# states, a v11 state under the key, the key off over a v12 state, and a forced hand-back to the real driver.
SUITE_snd_shadow_games_SRCS     := tests/suites/snd_shadow_games/snd_shadow_games.c
SUITE_snd_shadow_games_TARGET   := host
SUITE_snd_shadow_games_GAMES    := 1
SUITE_snd_shadow_games_RESOURCE := snd_shadow_games

# snd-games (make test-games, host): the audible ARM7 sound-driver HLE on four more games, read in place where they
# are (SND_GAMES_NEW=dir/, else build/games-new/; a game that is not there is skipped): the shadow gate over
# each key script, and the HLE playing on the two it engages on.
SUITE_snd_games_new_SRCS     := tests/suites/snd_games_new/snd_games_new.c
SUITE_snd_games_new_TARGET   := host
SUITE_snd_games_new_GAMES    := 1
SUITE_snd_games_new_RESOURCE := snd_shadow_games

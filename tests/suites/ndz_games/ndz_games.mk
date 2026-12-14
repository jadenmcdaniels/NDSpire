# the three bench games (your own dumps) (read in place, packed into build/ndz/): make test-games
SUITE_ndz_games_SRCS   := tests/suites/ndz_games/ndz_games.c src/rom/ndz.c src/rom/inflate.c src/rom/rom_cache.c src/prof/prof.c
SUITE_ndz_games_TARGET := host
SUITE_ndz_games_INC    := src/rom
SUITE_ndz_games_GAMES  := 1

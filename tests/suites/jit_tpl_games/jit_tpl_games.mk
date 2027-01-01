# Written for NDSpire (#115) from Makefile suite conventions.
# EXP-0117 game verification (make test-games): runs mkds, nsmb, platinum under arm-qemu JIT with hashed SDK templates
# on (JSDK_ALL) vs off (sdkleaf=0), checking bit-for-bit frame-hash parity and per-template hash matches in live RAM.
SUITE_jit_tpl_games_SRCS     := tests/suites/jit_tpl_games/jit_tpl_games.c src/fe/rom_flat.c
SUITE_jit_tpl_games_TARGET   := arm
SUITE_jit_tpl_games_ARMOBJS   = $(NOODS_ARM_OBJS)
SUITE_jit_tpl_games_LIBS     := -lstdc++
SUITE_jit_tpl_games_CFLAGS   := -Wl,--wrap=time,--wrap=localtime
SUITE_jit_tpl_games_BIGHEAP  := 1
SUITE_jit_tpl_games_INC      := src/core/cpu src/core/jit src/noods
SUITE_jit_tpl_games_GAMES    := 1

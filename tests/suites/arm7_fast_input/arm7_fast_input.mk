# fix/touch (make test-games, host): the player's input through the ARM7 fast path reaches the game on the frame it does
# through the game's own ARM7 (arm7fast=0): Rhythm Heaven's flick (sndhle 0/1/3, sound on and Sound Off), NSMB's and
# MKDS's menu touches, Platinum's X menu and Bag touch, in both keys.
SUITE_arm7_fast_input_SRCS     := tests/suites/arm7_fast_input/arm7_fast_input.c
SUITE_arm7_fast_input_TARGET   := host
SUITE_arm7_fast_input_GAMES    := 1
SUITE_arm7_fast_input_RESOURCE := arm7_fast_input

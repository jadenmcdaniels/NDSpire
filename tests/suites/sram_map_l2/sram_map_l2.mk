# EXP-0116: the suite sram_map on the mover without level 3, as the default build (SRAM_L3=0) has it
SUITE_sram_map_l2_SRCS   := tests/suites/sram_map/sram_map.c src/core/sram/sram.c
SUITE_sram_map_l2_TARGET := arm
SUITE_sram_map_l2_INC    := src/core/sram

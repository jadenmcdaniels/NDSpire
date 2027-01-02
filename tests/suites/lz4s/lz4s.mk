# Written from scratch for NDSpire to test lz4s packing, unpacking, and XXH32 on host and ARM926EJ-S.
SUITE_lz4s_SRCS   := tests/suites/lz4s/lz4s.c src/app/lz4s.c
SUITE_lz4s_TARGET := host arm
SUITE_lz4s_INC    := src/app

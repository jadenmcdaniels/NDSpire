SUITE_rom_miss_SRCS   := tests/suites/rom_miss/rom_miss_test.c tools/speed/rom_miss.c
SUITE_rom_miss_TARGET := host
SUITE_rom_miss_CFLAGS := -DROM_MISS_NO_WRAP

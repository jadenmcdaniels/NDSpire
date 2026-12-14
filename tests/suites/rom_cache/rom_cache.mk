SUITE_rom_cache_SRCS   := tests/suites/rom_cache/rom_cache.c src/rom/rom_cache.c src/prof/prof.c
SUITE_rom_cache_TARGET := host arm
SUITE_rom_cache_INC    := src/rom
SUITE_rom_cache_CFLAGS := -DCS_NO_SWITCH   # (integ/r7: prof.c without the core stack, src/core/sram/core_stack.h)

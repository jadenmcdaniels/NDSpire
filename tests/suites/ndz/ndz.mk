SUITE_ndz_SRCS   := tests/suites/ndz/ndz.c src/rom/ndz.c src/rom/inflate.c src/prof/prof.c
SUITE_ndz_TARGET := host arm
SUITE_ndz_INC    := src/rom tests/suites/ndz
SUITE_ndz_CFLAGS := -DCS_NO_SWITCH   # (integ/r7: prof.c without the core stack, src/core/sram/core_stack.h)
SUITE_ndz_ROMS := testroms

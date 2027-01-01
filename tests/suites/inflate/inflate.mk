# Written for NDSpire (#115): the DEFLATE decoder of the .ndz pages (src/rom/inflate.c) against RFC 1951; needs no ROM.
SUITE_inflate_SRCS   := tests/suites/inflate/inflate.c src/rom/ndz.c src/rom/inflate.c src/prof/prof.c
SUITE_inflate_TARGET := host arm
SUITE_inflate_INC    := src/rom
SUITE_inflate_CFLAGS := -DCS_NO_SWITCH   # (prof.c without the core stack, src/core/sram/core_stack.h)

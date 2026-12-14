# M3a: self-modifying code through every write path re-decodes (CPU STR/STRH/STRB/STM/SWP, Thumb stores, the other
# CPU, DMA, HLE BIOS CpuSet, an outside Memory::write as cheats do, state load), identical rewrites do not, and a store
# into NooDS's two-word pipeline runs the old words. Block core against the NooDS core. Host; links the CPU=block
# objects that block_interp builds (tests/suites/block_interp/block_interp.mk).
SUITE_code_invalidate_SRCS     := tests/suites/code_invalidate/code_invalidate.c src/fe/rom_flat.c
SUITE_code_invalidate_TARGET   := host
SUITE_code_invalidate_HOSTOBJS  = $(BI_BLOCK_OBJS)
SUITE_code_invalidate_LIBS     := -lstdc++
SUITE_code_invalidate_CFLAGS   := -Wl,--wrap=time,--wrap=localtime
SUITE_code_invalidate_INC      := tests/suites/block_interp src/core/cpu
SUITE_code_invalidate_RESOURCE := code_invalidate_states
SUITE_code_invalidate_ROMS := testroms

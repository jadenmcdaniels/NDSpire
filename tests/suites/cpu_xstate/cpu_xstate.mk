# M3a: save states cross between the interpreters (rockwrestler.nds): a state saved by NooDS's interpreter loads into
# the block interpreter and the reverse, and the following frames hash like an uninterrupted NooDS run; the two
# interpreters' state files at the same frame are byte-identical (the format is unchanged). Host, CPU=block objects.
SUITE_cpu_xstate_SRCS     := tests/suites/cpu_xstate/cpu_xstate.c src/fe/rom_flat.c
SUITE_cpu_xstate_TARGET   := host
SUITE_cpu_xstate_HOSTOBJS  = $(BI_BLOCK_OBJS)
SUITE_cpu_xstate_LIBS     := -lstdc++
SUITE_cpu_xstate_CFLAGS   := -Wl,--wrap=time,--wrap=localtime
SUITE_cpu_xstate_INC      := src/core/cpu
SUITE_cpu_xstate_ROMS := testroms

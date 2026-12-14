# dec05 arm7: the ARM7's table SWIs (0x1B GetPitchTable, 0x1C GetVolumeTable) in translated code (DEVNOTES "The ARM7's
# table SWIs in translated code") on a synthetic guest (guest.S, its words in guest_words.h by mkguest.sh; the ROM
# image is made in memory): the path off and on and the slice interpreter; frames, PCM, data and state files compared.
# Host: the CPU=block objects (the PC build's JIT runs translated records through the interpreter: the comparison
# only); ARM: the arm-qemu objects (the emitted code under qemu-arm -cpu arm926, its use counted).
SUITE_jit_swi7_SRCS     := tests/suites/jit_swi7/jit_swi7.c
SUITE_jit_swi7_TARGET   := host arm
SUITE_jit_swi7_HOSTOBJS  = $(BI_BLOCK_OBJS)
SUITE_jit_swi7_ARMOBJS   = $(NOODS_ARM_OBJS)
SUITE_jit_swi7_LIBS     := -lstdc++
SUITE_jit_swi7_CFLAGS   := -Wl,--wrap=time,--wrap=localtime
SUITE_jit_swi7_BIGHEAP  := 1
SUITE_jit_swi7_INC      := src/core/cpu src/core/jit src/noods

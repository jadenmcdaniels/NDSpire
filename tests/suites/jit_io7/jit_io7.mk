# dec05 arm7-io: the ARM7's sound registers' reads (stage 1 of notes/brief-arm7-io.md) served by the direct path and
# the thunks (DEVNOTES "The ARM7's sound registers without the C path") on a synthetic guest (guest.S, its words in
# guest_words.h by mkguest.sh; the ROM image is made in memory): the families off (jitio7=0) and on and the slice
# interpreter, in the SPU's three modes; frames, PCM, data and state files compared.
# Host: the CPU=block objects (the PC build's JIT runs translated records through the interpreter: the comparison
# only); ARM: the arm-qemu objects (the thunks under qemu-arm -cpu arm926, the C-path accesses gone counted).
SUITE_jit_io7_SRCS     := tests/suites/jit_io7/jit_io7.c
SUITE_jit_io7_TARGET   := host arm
SUITE_jit_io7_HOSTOBJS  = $(BI_BLOCK_OBJS)
SUITE_jit_io7_ARMOBJS   = $(NOODS_ARM_OBJS)
SUITE_jit_io7_LIBS     := -lstdc++
SUITE_jit_io7_CFLAGS   := -Wl,--wrap=time,--wrap=localtime
SUITE_jit_io7_BIGHEAP  := 1
SUITE_jit_io7_INC      := src/core/cpu src/core/jit src/noods

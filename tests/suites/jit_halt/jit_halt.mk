# dec06 cpucuts item 1: the ARM9's wait for interrupt and the ARM7's HLE halt SWI in translated code (DEVNOTES "Halts in
# translated code") on synthetic guests (guest.S, its words in guest_words.h by mkguest.sh; the ROM image is made in
# memory): the path off and on and the slice interpreter; frames, PCM, data and state files compared.
# Host: the CPU=block objects (the PC build's JIT runs translated records through the interpreter: the comparison
# only); ARM: the arm-qemu objects (the emitted code under qemu-arm -cpu arm926, its use counted).
SUITE_jit_halt_SRCS     := tests/suites/jit_halt/jit_halt.c
SUITE_jit_halt_TARGET   := host arm
SUITE_jit_halt_HOSTOBJS  = $(BI_BLOCK_OBJS)
SUITE_jit_halt_ARMOBJS   = $(NOODS_ARM_OBJS)
SUITE_jit_halt_LIBS     := -lstdc++
SUITE_jit_halt_CFLAGS   := -Wl,--wrap=time,--wrap=localtime
SUITE_jit_halt_BIGHEAP  := 1
SUITE_jit_halt_INC      := src/core/cpu src/core/jit src/noods

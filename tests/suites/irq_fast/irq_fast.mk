# dec05 irq: interrupts and hand-offs in translated code (DEVNOTES "Interrupts and hand-offs in translated code") on
# synthetic guests (guest.S, their words in guest_words.h by mkguest.sh; the ROM image is made in memory): each case
# with the lane's paths off and on and with the slice interpreter; frames, PCM, data and state files compared.
# Host: the CPU=block objects (the PC build's JIT: no stubs, the paths' C parts only); ARM: the arm-qemu objects
# (translated code under qemu-arm -cpu arm926: the paths themselves, counted).
SUITE_irq_fast_SRCS     := tests/suites/irq_fast/irq_fast.c
SUITE_irq_fast_TARGET   := host arm
SUITE_irq_fast_HOSTOBJS  = $(BI_BLOCK_OBJS)
SUITE_irq_fast_ARMOBJS   = $(NOODS_ARM_OBJS)
SUITE_irq_fast_LIBS     := -lstdc++
SUITE_irq_fast_CFLAGS   := -Wl,--wrap=time,--wrap=localtime
SUITE_irq_fast_BIGHEAP  := 1
SUITE_irq_fast_INC      := src/core/cpu src/core/jit src/noods

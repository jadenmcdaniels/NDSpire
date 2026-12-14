# dec05 memo: the replay of a repeating interrupt response (src/core/cpu/irq_memo.h) on a synthetic guest (guest.S,
# its words in guest_words.h by mkguest.sh; the ROM image is made in memory): each case with the path off and on,
# frames, PCM, data and state files compared; the hand-over (memocut) and, on the host, the self-check. Host: the
# CPU=block objects (the PC build's JIT); ARM: the arm-qemu objects (translated code under qemu-arm -cpu arm926).
SUITE_irq_memo_SRCS     := tests/suites/irq_memo/irq_memo.c
SUITE_irq_memo_TARGET   := host arm
SUITE_irq_memo_HOSTOBJS  = $(BI_BLOCK_OBJS)
SUITE_irq_memo_ARMOBJS   = $(NOODS_ARM_OBJS)
SUITE_irq_memo_LIBS     := -lstdc++
SUITE_irq_memo_CFLAGS   := -Wl,--wrap=time,--wrap=localtime
SUITE_irq_memo_BIGHEAP  := 1
SUITE_irq_memo_INC      := src/core/cpu src/noods

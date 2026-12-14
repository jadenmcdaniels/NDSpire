# M3b: the block interpreter's software TLB against NooDS's Memory::read/write: coherence of every entry after every
# remap path (VRAMCNT, WRAMCNT, CP15 TCM base/size/control, state load, reset), the bias of every fast entry, slow
# bits exactly at NooDS's fallbacks, every access size and alignment per region, self-modifying code through a fast
# page. Host; links the CPU=block objects that block_interp builds (tests/suites/block_interp/block_interp.mk).
SUITE_tlb_SRCS     := tests/suites/tlb/tlb.c src/fe/rom_flat.c
SUITE_tlb_TARGET   := host
SUITE_tlb_HOSTOBJS  = $(BI_BLOCK_OBJS)
SUITE_tlb_LIBS     := -lstdc++
SUITE_tlb_CFLAGS   := -Wl,--wrap=time,--wrap=localtime
SUITE_tlb_INC      := tests/suites/block_interp src/core/cpu
SUITE_tlb_ROMS := testroms

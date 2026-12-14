# The block interpreter's allocations: each one failing in turn makes nds_core_open (and nds_core_reset) return -3
# and leaves nothing allocated; blk_heap_bytes() equals what the allocator saw. Host, CPU=block objects (block_interp.mk).
SUITE_blk_alloc_SRCS     := tests/suites/blk_alloc/blk_alloc.c src/fe/rom_flat.c
SUITE_blk_alloc_TARGET   := host arm
SUITE_blk_alloc_HOSTOBJS  = $(BI_BLOCK_OBJS)
# (arm since M7: the SRAM mover maps only in a 32-bit build; review-sram1 S2-1's reset pass)
SUITE_blk_alloc_ARMOBJS   = $(NOODS_ARM_OBJS)
SUITE_blk_alloc_BIGHEAP  := 1
SUITE_blk_alloc_LIBS     := -lstdc++
SUITE_blk_alloc_CFLAGS   := -Wl,--wrap=time,--wrap=localtime
SUITE_blk_alloc_INC      := src/core/cpu src/noods src/core/sram
SUITE_blk_alloc_ROMS := testroms

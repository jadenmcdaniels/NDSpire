# EXP-0117 CPSR unit layer: tests hashed CPSR disable/restore whole-block templates (TF_ALL, TH_IOX + TK_IRQ_CHECK,
# decline path, near misses, SMC, page-cross/store-log/DTCM/ARM7 rejections, flush and hot zone) using clean-room
# synthetic CPSR leaves (zero NitroSDK instruction words).
SUITE_jit_cpsr_SRCS     := tests/suites/jit_cpsr/jit_cpsr.c tests/suites/jit_cpsr/syn_cpsr_arm.S src/fe/rom_flat.c
SUITE_jit_cpsr_TARGET   := arm
SUITE_jit_cpsr_ARMOBJS   = $(NOODS_ARM_OBJS)
SUITE_jit_cpsr_LIBS     := -lstdc++
SUITE_jit_cpsr_CFLAGS   := -Wl,--wrap=time,--wrap=localtime
SUITE_jit_cpsr_BIGHEAP  := 1
SUITE_jit_cpsr_INC      := tests/suites/block_interp src/core/cpu src/core/jit src/noods $(BUILD)/gen
SUITE_jit_cpsr_ROMS     := testroms

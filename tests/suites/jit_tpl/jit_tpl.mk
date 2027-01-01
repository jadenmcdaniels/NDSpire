# EXP-0117 unit layer: tests the hashed template matching engine (jit_tpl.c, jit_tpl_arm.S) with clean-room synthetic
# templates and structural checks on all 17 hashed entries of jit_tpl_index (zero NitroSDK instruction words).
# The 17 themselves, stopped at every cycle against NooDS's interpreter: tests/suites/jit_tpl_sdk; whole games with and
# without them: tests/suites/jit_tpl_games (both make test-games: the routines are your games').
SUITE_jit_tpl_SRCS     := tests/suites/jit_tpl/jit_tpl.c tests/suites/jit_tpl/syn_tpl_arm.S src/fe/rom_flat.c
SUITE_jit_tpl_TARGET   := arm
SUITE_jit_tpl_ARMOBJS   = $(NOODS_ARM_OBJS)
SUITE_jit_tpl_LIBS     := -lstdc++
SUITE_jit_tpl_CFLAGS   := -Wl,--wrap=time,--wrap=localtime
SUITE_jit_tpl_BIGHEAP  := 1
SUITE_jit_tpl_INC      := tests/suites/block_interp src/core/cpu src/noods src/core/jit $(BUILD)/gen
SUITE_jit_tpl_ROMS     := testroms

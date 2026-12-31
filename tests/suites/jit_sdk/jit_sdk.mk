# sdk-leaf unit layer: tests the JIT's hashed interrupt-mask template mechanism (TH_IOX / TK_W_IE / TK_W_IF / TK_W_IME
# timing, interrupt point, near-miss rejection, SMC on code and literals, direct I/O path off, DTCM I/O map epoch kills,
# JIT_SDK_N=32 full list, zone14 lent-zone promotion/invalidation) using clean-room synthetic leaves (zero NitroSDK words).
SUITE_jit_sdk_SRCS     := tests/suites/jit_sdk/jit_sdk.c tests/suites/jit_sdk/syn_sdk_arm.S src/fe/rom_flat.c
SUITE_jit_sdk_TARGET   := arm
SUITE_jit_sdk_ARMOBJS   = $(NOODS_ARM_OBJS)
SUITE_jit_sdk_LIBS     := -lstdc++
SUITE_jit_sdk_CFLAGS   := -Wl,--wrap=time,--wrap=localtime \
                          -Wl,--wrap=_ZN11Interpreter7writeIeEijj,--wrap=_ZN11Interpreter8writeIrfEijj,--wrap=_ZN11Interpreter8writeImeEh
SUITE_jit_sdk_BIGHEAP  := 1
SUITE_jit_sdk_INC      := tests/suites/block_interp src/core/cpu src/core/jit src/noods $(BUILD)/gen
SUITE_jit_sdk_ROMS     := testroms

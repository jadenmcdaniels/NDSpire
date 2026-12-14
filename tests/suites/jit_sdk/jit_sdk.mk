# sdk-leaf: the JIT's NitroSDK leaf intrinsics (the interrupt-mask leaves, layouts A and B) against NooDS's interpreter
# and against the JIT without them (sdkleaf=0): results, cycles, the interrupt point, a routine one word off the
# table, any word rewritten after the match, the direct I/O path off. ARM (translated code under qemu-arm -cpu
# arm926); the arm-qemu objects.
SUITE_jit_sdk_SRCS     := tests/suites/jit_sdk/jit_sdk.c src/fe/rom_flat.c
SUITE_jit_sdk_TARGET   := arm
SUITE_jit_sdk_ARMOBJS   = $(NOODS_ARM_OBJS)
SUITE_jit_sdk_LIBS     := -lstdc++
SUITE_jit_sdk_CFLAGS   := -Wl,--wrap=time,--wrap=localtime \
                          -Wl,--wrap=_ZN11Interpreter7writeIeEijj,--wrap=_ZN11Interpreter8writeIrfEijj,--wrap=_ZN11Interpreter8writeImeEh
# (the wraps: Core::globalCycles at every IE / IF / IME store function call, jit_sdk.c wlog_add)
SUITE_jit_sdk_BIGHEAP  := 1
SUITE_jit_sdk_INC      := tests/suites/block_interp src/core/cpu src/noods
SUITE_jit_sdk_ROMS := testroms

SUITE_platform_abi_SRCS   := tests/suites/platform_abi/platform_abi.c tests/suites/platform_abi/thumb2_probe.S
SUITE_platform_abi_TARGET := host arm
# Extra runs of the same binary: "arg:expected exit status" (arm only). thumb2 must die of SIGILL (132)
# under qemu-arm -cpu arm926; thumb1 (a legal Thumb BL pair) must exit 0: the control for the probe.
SUITE_platform_abi_PROBES := thumb2:132 thumb1:0

# Plugin self-test: known programs (tools/calc_speed/plugin_progs.S) under qemu-arm and the ARM926 plugin.
SUITE_plugin_self_SRCS   := tests/suites/plugin_self/plugin_self.c
SUITE_plugin_self_TARGET := host
SUITE_plugin_self_INC    := tools/calc_speed
SUITE_plugin_self_RESOURCE := plugin_test_program
SUITE_plugin_self_ROMS := plugin

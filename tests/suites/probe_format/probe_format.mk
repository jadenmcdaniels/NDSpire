SUITE_probe_format_SRCS   := tests/suites/probe_format/probe_format.c tools/calc_probe/probe_core.c tools/calc_probe/probe_host.c
SUITE_probe_format_TARGET := host
SUITE_probe_format_CFLAGS := -DPROBE_NO_MAIN
SUITE_probe_format_INC    := tools/calc_probe

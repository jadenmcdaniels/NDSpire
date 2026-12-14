# WI-6: the analyzer (src/core/cpu/analyze.c) on 30 curated blocks: block ends, cycle costs, liveness, BL fusion,
# the loop-head cut. Host and arm.
SUITE_analyze_records_SRCS   := tests/suites/analyze_records/analyze_records.c src/core/cpu/analyze.c src/core/cpu/thumb2arm.c
SUITE_analyze_records_TARGET := host arm
SUITE_analyze_records_INC    := src/core/cpu

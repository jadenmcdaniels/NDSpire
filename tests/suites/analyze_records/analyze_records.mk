# The analyzer (src/core/cpu/analyze.c, thumb2arm.c): every ARM instruction built from the manual's diagrams, every Thumb halfword,
# block ends, joined BL halves, the cut at a loop's head, liveness, idle loops, on hand-made and random blocks. Host and arm.
SUITE_analyze_records_SRCS   := tests/suites/analyze_records/analyze_records.c src/core/cpu/analyze.c src/core/cpu/thumb2arm.c \
                                src/core/cpu/analyze_arm.S src/core/cpu/thumb2arm_arm.S
SUITE_analyze_records_TARGET := host arm
SUITE_analyze_records_INC    := src/core/cpu

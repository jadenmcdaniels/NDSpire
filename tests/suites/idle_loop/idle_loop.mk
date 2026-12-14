# WI-6: idle-loop detection (an_is_idle_loop / an_analyze) on the melonDS IsIdleLoop cases (ARMJIT.cpp:353-382).
SUITE_idle_loop_SRCS   := tests/suites/idle_loop/idle_loop.c src/core/cpu/analyze.c src/core/cpu/thumb2arm.c
SUITE_idle_loop_TARGET := host arm
SUITE_idle_loop_INC    := src/core/cpu

SUITE_exact_div_SRCS     := tests/suites/exact_div/exact_div_test.cpp
SUITE_exact_div_TARGET   := host arm
SUITE_exact_div_HOSTOBJS  = $(PC_OBJ)/src/noods/core/gpu/exact_div.o
SUITE_exact_div_ARMOBJS   = $(ARM_OBJ)/src/noods/core/gpu/exact_div.o
SUITE_exact_div_INC      := src/noods/core/gpu

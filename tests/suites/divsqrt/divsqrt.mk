SUITE_divsqrt_SRCS     := tests/suites/divsqrt/divsqrt_test.cpp
SUITE_divsqrt_TARGET   := host arm
SUITE_divsqrt_HOSTOBJS  = $(NOODS_PC_OBJS)
SUITE_divsqrt_ARMOBJS   = $(NOODS_ARM_OBJS)
SUITE_divsqrt_INC      := src/noods/core/io
SUITE_divsqrt_LIBS     := -lstdc++
SUITE_divsqrt_CFLAGS   := -Wl,--wrap=time,--wrap=localtime
SUITE_divsqrt_BIGHEAP  := 1

# dev_exit: gpSP r19's nspire_exit.c (vendored, unchanged) on the PC with nds4nspire's port-used word
# (src/app/dev/dev_portused.c) and stand-ins for the calculator (review-fe2 N10)
SUITE_dev_exit_SRCS   := tests/suites/dev_exit/dev_exit.c src/app/dev/nspire_exit.c src/app/dev/dev_portused.c
SUITE_dev_exit_TARGET := host
SUITE_dev_exit_INC    := src/app/dev src/app/dev/compat
SUITE_dev_exit_CFLAGS := -DNSPIRE_HOST -funsigned-char -Wno-sign-compare -Wno-unused-function

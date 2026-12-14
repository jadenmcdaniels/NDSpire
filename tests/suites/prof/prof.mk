# fe/prof1: the time buckets (src/prof): nesting, prof_take, the task table's wrappers, the ROM cache's buckets, and a
# real core (rockwrestler.nds) the same with the buckets on and off. Links the program's NooDS objects (as ev_switch).
SUITE_prof_SRCS     := tests/suites/prof/prof_test.cpp src/fe/rom_flat.c src/rom/rom_cache.c
SUITE_prof_TARGET   := host
SUITE_prof_HOSTOBJS  = $(NOODS_PC_OBJS)
SUITE_prof_LIBS     := -lstdc++
SUITE_prof_CFLAGS    = -Wl,--wrap=time,--wrap=localtime $(INCLUDES)
SUITE_prof_ROMS := testroms

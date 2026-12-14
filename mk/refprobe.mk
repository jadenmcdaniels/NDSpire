# Builds build/ref/probe from the unmodified NooDS copy in build/ref/src/core (invoked by the root Makefile).
SRCS := $(sort $(shell find build/ref/src/core -name '*.cpp'))
OBJS := $(patsubst build/ref/src/%.cpp,build/ref/obj/%.o,$(SRCS))
CXXF := -O2 -std=c++11 -w -DNO_THREADS -DLOG_LEVEL=0 -Ibuild/ref/src -Itests/suites/noods_memmap
build/ref/probe: $(OBJS) build/ref/obj/ref_probe.o
	g++ $^ -Wl,--wrap=time,--wrap=localtime -o $@
build/ref/obj/%.o: build/ref/src/%.cpp
	@mkdir -p $(dir $@)
	g++ $(CXXF) -c $< -o $@
build/ref/obj/ref_probe.o: tests/suites/noods_memmap/ref_probe.cpp
	g++ $(CXXF) -c $< -o $@

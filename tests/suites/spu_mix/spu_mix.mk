# spu_mix: the fast SPU mixer against a plain model of the sound unit (spu_ref.cpp, written from SPEC.md and GBATEK), side by
# side through register writes (spu_mix.cpp header).
# spu.cpp is compiled into the suite with the stand-in Core (spu_core_stub.h) instead of the NooDS objects.
SUITE_spu_mix_SRCS   := tests/suites/spu_mix/spu_mix.cpp tests/suites/spu_mix/spu_ref.cpp src/noods/core/io/spu.cpp src/noods/core/io/spu_arm.S
SUITE_spu_mix_TARGET := host arm
SUITE_spu_mix_SPLIT := 1   # fast-gates: host and ARM write different files (or none): the runner runs them at the same time
SUITE_spu_mix_INC    := tests/suites/spu_mix src/noods/core/io
SUITE_spu_mix_CFLAGS := -DSPU_UNIT_CORE='"spu_core_stub.h"' -DNO_THREADS -include src/noods/nothreads.h -Wno-unused-result
SUITE_spu_mix_LIBS   := -lstdc++

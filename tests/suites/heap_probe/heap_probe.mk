# heap_probe (arm-qemu, the program's 448 MB arena with its high-water mark): the frontend's memory check before an
# open (src/app/heapneed.c) against what the open really takes, through the same path as app.c (romsrc_open with the
# 4 MB ROM cache, then nds_core_open with ROM streaming and sound, frames run): review-fe3 F1.
SUITE_heap_probe_SRCS    := tests/suites/heap_probe/heap_probe.c src/app/heapneed.c src/app/romsrc.c src/app/usbfile.c \
                            src/rom/rom_cache.c src/rom/ndz.c src/rom/inflate.c
SUITE_heap_probe_TARGET  := arm
SUITE_heap_probe_ARMOBJS  = $(NOODS_ARM_OBJS)
SUITE_heap_probe_LIBS    := -lstdc++
SUITE_heap_probe_CFLAGS  := -Wl,--wrap=time,--wrap=localtime -DNSPIRE_NO_USBMS
SUITE_heap_probe_BIGHEAP := 1
SUITE_heap_probe_INC     := src/noods src/app src/rom
SUITE_heap_probe_PROBES  := te:0 tj:0 tj1:0 tj2:0
SUITE_heap_probe_ROMS := testroms

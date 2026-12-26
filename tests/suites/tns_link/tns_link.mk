# tns_link: what the calculator link must contain, read from build/tns/nds4nspire.elf with arm-none-eabi-nm/objdump
# (the hardware review's findings that no PC run can show: review-fe-hw 1, 5).
SUITE_tns_link_SRCS   := tests/suites/tns_link/tns_link.c
SUITE_tns_link_TARGET := host
# (mk/pgo.mk: the profiled calculator link is ordered by pgo/hot_tns.ld)
SUITE_tns_link_CFLAGS := -DTNS_HOT_ORDER='"$(if $(L3_ORDER),$(HOT_LD_TNS),$(if $(PGO_DUMPDIR),pgo/hot_tns.ld,src/core/sram/hot_sections.ld))"'

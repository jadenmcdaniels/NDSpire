# sram_probe builds (opt-in tool). Run from the repo root: make -C tools/sram_probe host|tns
# Two probes: sram_probe (levels 1 and 2, EXP-0056) and sram3_probe (level 3's 13 pages, EXP-0116; after sram_probe).
# The calculator build compiles the mover itself (src/core/sram/sram.c) into the probe: part M runs the same code
# nds4nspire runs; its screen is drawn with the main program's src/app/uikit.c (fonts and text).
ROOT := ../..
OUT  := $(ROOT)/build/sram_probe
.PHONY: host tns clean
host: $(OUT)/sram_probe_host $(OUT)/sram3_probe_host
$(OUT)/sram_probe_host: sram_probe.c probe_common.h
	@mkdir -p $(OUT)
	gcc -std=gnu11 -O2 -Wall -Wextra -DSRAM_PROBE_HOST sram_probe.c -o $@
$(OUT)/sram3_probe_host: sram3_probe.c l3_known.h probe_common.h
	@mkdir -p $(OUT)
	gcc -std=gnu11 -O2 -Wall -Wextra -DSRAM_PROBE_HOST sram3_probe.c -o $@
tns: $(OUT)/sram_probe.tns $(OUT)/sram3_probe.tns
$(OUT)/sram_probe.tns: sram_probe.c probe_common.h $(ROOT)/src/core/sram/sram.c $(ROOT)/src/core/sram/sram.h $(ROOT)/src/app/uikit.c
	@mkdir -p $(OUT)
	nspire-gcc -Os -marm -mcpu=arm926ej-s -fomit-frame-pointer -fno-strict-aliasing -Wall -Wextra -I$(ROOT)/src/app -I$(ROOT)/src/fe -c sram_probe.c -o $(OUT)/sram_probe.o
	nspire-gcc -O2 -marm -mcpu=arm926ej-s -fomit-frame-pointer -fno-strict-aliasing -Wall -Wextra -c $(ROOT)/src/core/sram/sram.c -o $(OUT)/sram_mover.o
	nspire-gcc -Os -marm -mcpu=arm926ej-s -fomit-frame-pointer -I$(ROOT)/src/app -I$(ROOT)/src/fe -c $(ROOT)/src/app/uikit.c -o $(OUT)/sram_uikit.o
	nspire-ld $(OUT)/sram_probe.o $(OUT)/sram_mover.o $(OUT)/sram_uikit.o -o $(OUT)/sram_probe.elf
	genzehn --input $(OUT)/sram_probe.elf --output $(OUT)/sram_probe.zehn --name "ndspire sram probe" --author "ndspire" \
	    --version 2 --color-support=true --clickpad-support=false --compress --ndless-min 31 --ndless-rev-min 2001
	make-prg $(OUT)/sram_probe.zehn $@
# (the mover with all 13 pages allowed: the probe gives it the mask of those that passed)
$(OUT)/sram3_probe.tns: sram3_probe.c l3_known.h probe_common.h $(ROOT)/src/core/sram/sram.c $(ROOT)/src/core/sram/sram.h $(ROOT)/src/app/uikit.c
	@mkdir -p $(OUT)
	nspire-gcc -Os -marm -mcpu=arm926ej-s -fomit-frame-pointer -fno-strict-aliasing -Wall -Wextra -DNDS_SRAM_LEVEL3=1 -DSRAM_L3_PROVEN=0x1FFFu -I$(ROOT)/src/app -I$(ROOT)/src/fe -c sram3_probe.c -o $(OUT)/sram3_probe.o
	nspire-gcc -O2 -marm -mcpu=arm926ej-s -fomit-frame-pointer -fno-strict-aliasing -Wall -Wextra -DNDS_SRAM_LEVEL3=1 -DSRAM_L3_PROVEN=0x1FFFu -c $(ROOT)/src/core/sram/sram.c -o $(OUT)/sram3_mover.o
	nspire-gcc -Os -marm -mcpu=arm926ej-s -fomit-frame-pointer -I$(ROOT)/src/app -I$(ROOT)/src/fe -c $(ROOT)/src/app/uikit.c -o $(OUT)/sram3_uikit.o
	nspire-ld $(OUT)/sram3_probe.o $(OUT)/sram3_mover.o $(OUT)/sram3_uikit.o -o $(OUT)/sram3_probe.elf
	genzehn --input $(OUT)/sram3_probe.elf --output $(OUT)/sram3_probe.zehn --name "ndspire sram3 probe" --author "ndspire" \
	    --version 1 --color-support=true --clickpad-support=false --compress --ndless-min 31 --ndless-rev-min 2001
	make-prg $(OUT)/sram3_probe.zehn $@
clean:
	rm -rf $(OUT)

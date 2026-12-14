# sram_probe builds (opt-in tool). Run from the repo root: make -C tools/sram_probe host|tns
# The calculator build compiles the mover itself (src/core/sram/sram.c) into the probe: part M runs the same code
# nds4nspire runs; its screen is drawn with the main program's src/app/uikit.c (fonts and text).
ROOT := ../..
OUT  := $(ROOT)/build/sram_probe
.PHONY: host tns clean
host: $(OUT)/sram_probe_host
$(OUT)/sram_probe_host: sram_probe.c
	@mkdir -p $(OUT)
	gcc -std=gnu11 -O2 -Wall -Wextra -DSRAM_PROBE_HOST sram_probe.c -o $@
tns: $(OUT)/sram_probe.tns
$(OUT)/sram_probe.tns: sram_probe.c $(ROOT)/src/core/sram/sram.c $(ROOT)/src/core/sram/sram.h $(ROOT)/src/app/uikit.c
	@mkdir -p $(OUT)
	nspire-gcc -Os -marm -mcpu=arm926ej-s -fomit-frame-pointer -fno-strict-aliasing -Wall -Wextra -I$(ROOT)/src/app -I$(ROOT)/src/fe -c sram_probe.c -o $(OUT)/sram_probe.o
	nspire-gcc -O2 -marm -mcpu=arm926ej-s -fomit-frame-pointer -fno-strict-aliasing -Wall -Wextra -c $(ROOT)/src/core/sram/sram.c -o $(OUT)/sram_mover.o
	nspire-gcc -Os -marm -mcpu=arm926ej-s -fomit-frame-pointer -I$(ROOT)/src/app -I$(ROOT)/src/fe -c $(ROOT)/src/app/uikit.c -o $(OUT)/sram_uikit.o
	nspire-ld $(OUT)/sram_probe.o $(OUT)/sram_mover.o $(OUT)/sram_uikit.o -o $(OUT)/sram_probe.elf
	genzehn --input $(OUT)/sram_probe.elf --output $(OUT)/sram_probe.zehn --name "ndspire sram probe" --author "ndspire" \
	    --version 2 --color-support=true --clickpad-support=false --compress --ndless-min 31 --ndless-rev-min 2001
	make-prg $(OUT)/sram_probe.zehn $@
clean:
	rm -rf $(OUT)

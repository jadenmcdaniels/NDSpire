# calc_probe builds. Run from the repo root: make -C tools/calc_probe host|tns  (or make probe from the root).
#   host: build/calc_probe/probe_host, writes a well-formed results file from the fake platform.
#   tns : build/calc_probe/calc_probe.tns (Ndless SDK, . "$NSPIRE_TOOLS"). It runs on a calculator only.
ROOT := ../..
OUT  := $(ROOT)/build/calc_probe
CORE := probe_core.c
.PHONY: host tns clean
host: $(OUT)/probe_host
$(OUT)/probe_host: probe_host.c $(CORE) probe_core.h
	@mkdir -p $(OUT)
	gcc -std=gnu11 -O2 -Wall -Wextra -Wno-unused-parameter probe_host.c $(CORE) -o $@
tns: $(OUT)/calc_probe.tns
$(OUT)/calc_probe.tns: probe.c $(CORE) probe_core.h
	@mkdir -p $(OUT)
	nspire-gcc -Os -marm -mcpu=arm926ej-s -fomit-frame-pointer -fno-strict-aliasing -ffunction-sections -fdata-sections \
	    -Wall -Wextra -Wno-unused-parameter -c probe.c -o $(OUT)/probe.o
	nspire-gcc -Os -marm -mcpu=arm926ej-s -ffunction-sections -fdata-sections -Wall -Wextra -c $(CORE) -o $(OUT)/probe_core.o
	nspire-ld $(OUT)/probe.o $(OUT)/probe_core.o -o $(OUT)/calc_probe.elf -Wl,--gc-sections
	genzehn --input $(OUT)/calc_probe.elf --output $(OUT)/calc_probe.zehn --name "nds4nspire probe" --author "nds4nspire" \
	    --version 1 --color-support=true --clickpad-support=false --compress --ndless-min 31 --ndless-rev-min 2001
	make-prg $(OUT)/calc_probe.zehn $@
clean:
	rm -rf $(OUT)

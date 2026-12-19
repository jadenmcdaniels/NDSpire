---
id: EXP-0057
title: "Prior measurements from PocketSNES on the CX II"
status: measured
area: prior
date: 2026-10-20
result: "SRAM 1.8 vs 7.4 cycles/px reads; bands slower than whole frames (12.0 vs 9.0 ms); 432 MHz safe, 480 freezes; 288 MHz on USB; writing 0xA4000000-0xA4007FFF freezes"
source: "pocketsnes FINDINGS.md (lines 56-60, 63-80, 131-140, 165-169, 200-235, 256-259, 286-295, 325-345, 363-369, 414-416); pocketsnes DEVNOTES.md (279-336, 470-471, 629-638)"
---

Facts measured by the PocketSNES port (a SNES emulator for the same calculator) that `docs/DESIGN.md` relies on.
Each item carries the old citation (line numbers in the PocketSNES notes). Unless said, measured on a CX II with the
port's on-calculator speed test (`pocketsnes_speedtest*.tns`), SMW, every frame drawn.

| old citation | fact | how measured |
|---|---|---|
| pocketsnes FINDINGS.md:56-60 | DMA copy of a 320x240 frame: 12.60 / 4.72 / 3.15 / 3.21 / 3.25 / 3.58 ms with 1 / 4 / 8 / 16 / 32 / 64-word bursts; 1.93 ms from on-chip SRAM; the CPU's own copy into the LCD buffer 3.15 ms. While DMA runs the CPU slows: game 5.7 -> 7.0 ms, drawing 11.9 -> 12.4 ms, eating most of the 2.4 ms saved | timed DMA copies in the speed test |
| pocketsnes FINDINGS.md:63-78 / 67-78 | **288 MHz with USB connected, 396 MHz without** (-27%); a timed 80M-cycle loop measured 287 MHz plugged in; clock = 12 MHz x bits 24-29 of 0x90140030 (x33 = 396, x24 = 288); bus at half the CPU clock | timed CPU loop; register read |
| pocketsnes FINDINGS.md:79-80 | the 0x900C0000 timer runs at 32768 Hz (PocketSNES's setup) | checked against the real-time clock |
| pocketsnes FINDINGS.md:131-140 | **432 MHz works, 456 only sometimes, 480 glitches and freezes**; an overclock memory/CPU test passed 408-492 MHz and failed at 504, so it does not predict what games survive | user playing at each clock; overclock.cpp, two 8 s rounds |
| pocketsnes FINDINGS.md:165-169 | 320x240 copies at 287 MHz: SDRAM to SDRAM 2.9 ms, into 0xA8000000 4.3 ms, out of it 1.1 ms | timed copies |
| pocketsnes FINDINGS.md:200-201 (:200) | ARM926EJ-S, id 0x41069265, cache type 0x1D112152: **16 KB I-cache, 8 KB D-cache, no TCM** | CP15 reads |
| pocketsnes FINDINGS.md:203 | runs in SVC mode with IRQs off (cpsr 0x20000093) | cpsr read |
| pocketsnes FINDINGS.md:204-207 | on-chip SRAM mapped 1:1, write-through (descriptor 0xA4000C1A) | MMU table walk |
| pocketsnes FINDINGS.md:207-220 | **0xA4000000-0xA4003FFF**: exception vectors, OS interrupt entry and sleep code; wiping them gives a black screen and a freeze at the next syscall, reset needed. **0xA4004000-0xA4007FFF**: the MMU first-level table (TTB 0xA4004000). OS clock code at 0xA4001000. The rest: boot loader (boot2 5.0.0.42) leftovers | SRAM dumps, TTB read, the freezes below |
| pocketsnes FINDINGS.md:221-230 / 224-230 | cycles **per pixel** drawing 8x8 tiles at 395 MHz, SDRAM / SRAM: 16-bit stores 6.1 / 2.0; read-then-store 10.0 / 3.2; 32-bit stores 3.0 / 1.0; **32-bit reads 7.4 / 1.8**; memset 3.1 / 1.4. Figures are per pixel, not per frame | timed tile loops |
| pocketsnes FINDINGS.md:232-235 | a D-cache line fill from SDRAM costs about **120 cycles**; SRAM about 4x faster on read misses; write misses stall little (a whole screen of 16-bit stores 0.9 ms) | derived from the table above |
| pocketsnes FINDINGS.md:256-259 | only `.tns` files transfer over USB ("Invalid input" otherwise) | file transfers |
| pocketsnes FINDINGS.md:286-295 | **SRAM rendering froze the calculator twice**: first try wiped the exception vectors; second left the first 16 KB alone but started at 0xA4004000 and wiped the MMU table. Switched off, not tried again | game and speed test on the calculator |
| pocketsnes FINDINGS.md:325-345 | **band drawing tried and dropped**: 8-line bands that fit the D-cache, each turned straight into the portrait buffer: draw 12.0 ms vs **9.0 ms whole frames** (bands of 4 / 16: 13.5 / 12.5 ms; fps 51.4 / 47.4 / 50.1 vs 58.8 / 55.0) | speed test, SMW, 395 MHz |
| pocketsnes FINDINGS.md:330-336 | show time 2.7 ms for the whole-frame flip vs 0.3 ms for DMA output | same table |
| pocketsnes FINDINGS.md:363-366 | **files appended to over many runs came back garbled** (a block repeated, binary bytes at the start, end cut mid-line); now written as new files each run | results/diag files read back on the PC |
| pocketsnes FINDINGS.md:367-369 | at 432 MHz: 59.9 fps, game 5.5, draw 6.6, **show 1.7 ms**; no speed limit 71.6 fps | menu speed test |
| pocketsnes FINDINGS.md:414-416 | nspire-link checked with files of **478 to 40,000 bytes** both ways (after fixing the 512-byte-packet bug); larger untested | USB transfers |
| pocketsnes DEVNOTES.md:279-336 | the OS file list: `refresh_osscr()` rereads every file (slow with many files), so it runs only when files changed; `cfg_register_fileext` walks all of My Documents and five calls at every start froze a calculator with many files for most of a minute; `ndless.cfg.tns` written directly | user reports, issue tracker |
| pocketsnes DEVNOTES.md:470-471 | qemu stores PC+8 for `STMFD {PC}`, the ARM926 PC+12 | qemu vs calculator |
| pocketsnes DEVNOTES.md:629-638 | the SRAM code mover was built and estimated (62.6 -> 70.2 fps, fill from SRAM 30 cycles guessed from the 4x) but **has never run on the calculator** | model only |

Also from the speed model (`tests/calc_speed.sh:15-20` of the PocketSNES tree): CPI 2.58 game / 2.64 drawing, 0.63 ms
overhead, 2.0 ms per shown 256x224 frame (EXP-0050).

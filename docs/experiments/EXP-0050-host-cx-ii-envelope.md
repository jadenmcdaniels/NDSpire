---
id: EXP-0050
title: "The host: TI-Nspire CX II hardware envelope"
status: measured
area: host
date: 2026-11-08
source: FINDINGS Part 1
result: ARM926EJ-S at 396 MHz (288 on USB), 16 KB I / 8 KB D cache, ~120-cycle line fill, 1.71 ms per shown 256x192 frame, 256 KB on-chip SRAM whose first 32 KB must never be written
---

The facts about the calculator every budget in `docs/DESIGN.md` builds on. "Seen" = measured on a CX II (by this
project or by the PocketSNES / gpSP ports, EXP-0057 / EXP-0058); "derived" = computed from seen figures.

## CPU and caches
- Seen: ARM926EJ-S, id 0x41069265, cache type 0x1D112152: **16 KB instruction cache, 8 KB data cache, no TCM**.
  ARMv5TEJ (ARM + Thumb, CLZ, QADD, SMULxy, LDRD/STRD, BLX, PLD); no ARMv6 (REV, UXTB, MOVW, LDREX). No FPU, no NEON,
  one core.
- Seen: programs run in SVC mode with IRQs off (cpsr 0x20000093).
- Seen: alignment checking is on: an unaligned STM reset the calculator. LDRD/STRD need 8-byte addresses.
- Seen: the D-cache is read-allocate; a cache-line fill from SDRAM costs about **120 cycles**.
- Seen (gpSP): placement alone moved game time between 6.4 and 9.9 ms for the same code; shared memory stubs shrank
  translated code 488 -> 315 KB and game time 5.8 -> 5.2 ms; a 256 KB block hash missed the D-cache on nearly every
  lookup; a full RAM-cache flush costs about 30 ms of retranslation (details in EXP-0058).

## Speed of emulator code (the budget)
- Fitted (PocketSNES speed model against three calculator speed tests, SMW, 396 MHz): **CPI 2.58** running the game,
  2.64 drawing it, **0.63 ms** more per frame (speed test work, interrupts), **2.0 ms per shown 256x224 frame**
  (`calc_speed.sh:15-20` of the PocketSNES tree).
- Range: CPI 2.3-3.2 for emulator code: 120-170 effective MIPS at 396 MHz, **2.1-2.9M host instructions per 60 Hz
  frame** (a stock 132 MHz CX: about 0.7-1.0M).
- Derived: one DS frame = 560,190 / 33,513,982 s = 16.715 ms = 6.62M cycles at 396 MHz; 1M instructions = 6.515 ms at
  CPI 2.58. Time left for emulation at 60 fps with a shown frame: 16.715 - 0.63 - 1.71 = 14.38 ms = 2.21M instructions.

## Clock
- Seen: **396 MHz on battery, 288 MHz with USB connected (-27%)**; clock = 12 MHz x bits 24-29 of 0x90140030 (x33 =
  396, x24 = 288). Speed tests must run on battery and check the MHz.
- Seen (in games): **432 MHz works, 456 only sometimes, 480 glitches and freezes**; a memory test passed 492 MHz, so it
  does not predict what games survive.
- Seen: the 0x900C0000 timer runs at 32768 Hz in PocketSNES's use; the second timer (0x900D0000) is the OS tick; both
  must be restored on exit. (EXP-0056: this project's probe measured the first SP804 at 0x900C0000 counting at about
  12 MHz in its own configuration.)

## LCD output
- Seen: 320x240 RGB565 scanned in portrait; a frame turned into a portrait buffer shows upright ("flip"); three buffers
  are needed because the LCD switches at its next refresh.
- Seen: about 2.33 ms to turn a 320x240 frame into a tear-free flip buffer.
- Seen (SMW, 395 MHz): show 2.7 ms for the whole-frame flip vs 0.3 ms for DMA output; at 432 MHz with a later build,
  show 1.7 ms.
- Derived: **1.71 ms per shown 256x192 frame** = 2.0 ms x 49,152 / 57,344 px (`tools/budget.py`).
- Seen: 8-line bands turned straight into the portrait buffer were slower than whole frames (12.0 vs 9.0 ms drawing;
  bands of 4 / 16 lines 13.5 / 12.5 ms).
- Seen: DMA copy of a 320x240 frame 12.60 / 4.72 / 3.15 / 3.21 / 3.25 / 3.58 ms with 1 / 4 / 8 / 16 / 32 / 64-word
  bursts, 1.93 ms from on-chip SRAM; the CPU's own copy into the LCD buffer also takes 3.15 ms. DMA works only on AHB1
  and tears.
- Seen (287 MHz, 320x240 copies): SDRAM to SDRAM 2.9 ms, into 0xA8000000 4.3 ms, out of it 1.1 ms.
- Seen: refresh is 447 line-times (320 + 127 porch), about 60 Hz against the DS's 59.826 Hz.
- Seen: the newer "GP IPS" CX II panel uses different MADCTL values (Ndless `lcd_compat.c:326-335`).

## On-chip SRAM (256 KB at 0xA4000000)
- Seen: mapped 1:1, write-through cached (descriptor 0xA4000C1A, like the LCD buffer's).
- **Never write 0xA4000000-0xA4007FFF.** 0xA4000000-0xA4003FFF holds the exception vectors, the OS interrupt entry, its
  sleep code and clock code (0xA4001000); 0xA4004000-0xA4007FFF is the MMU first-level table. Writing either gives a
  black screen and a freeze at the next syscall; a reset is needed. PocketSNES's SRAM rendering froze the calculator
  twice this way.
- Seen: virtual address 0 maps the vectors (physically 0xA4000000), so a NULL write silently corrupts them.
- Seen (CPU cycles **per pixel** drawing 8x8 tiles, 395 MHz):

| | SDRAM | On-chip SRAM |
|---|---:|---:|
| 16-bit stores | 6.1 | 2.0 |
| read the line first, then 16-bit stores | 10.0 | 3.2 |
| 32-bit stores (2 pixels) | 3.0 | 1.0 |
| 32-bit reads (2 pixels) | 7.4 | 1.8 |
| memset (bursts) | 3.1 | 1.4 |

- Derived (target, not measured): a turn reading from SRAM = 1.8 + 3.0 + 2.1 (transpose) = 6.9 cycles per pixel =
  0.86 ms for 256x192.
- This project's mover and its hardware probes: EXP-0051 to EXP-0056.

## Memory, stack, storage
- Heap: "low tens of MB"; the largest single malloc unmeasured; malloc returns NULL silently. gpSP runs in about
  11-12 MB.
- Seen: the stack is 128 KB at virtual 0x1800xxxx, mapped in 64 KB pages, write-back, not 1:1. No DMA from stack
  buffers.
- Seen: flash has about 90 MB free; only `.tns` files transfer over USB; files appended to over many runs came back
  garbled; nspire-link tested with files of 478 to 40,000 bytes; the largest single file is unknown.
- Estimated, not measured: sequential flash read ~2.2 MB/s; zlib inflate ~17.5 MB/s; zlib-1 deflate ~3.8 MB/s.

## Touchpad
- libndls `touchpad_scan(touchpad_report_t*)` / `touchpad_getinfo()`; y grows upward; Firebird models the pad as
  0..0x918 x 0..0x69B. Two pad models exist (Synaptics, Captivate). Cost per scan: unmeasured.

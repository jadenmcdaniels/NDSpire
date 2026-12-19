---
id: EXP-0056
title: "On-chip SRAM level 2 probe on a CX II (and the probe that froze at its start)"
status: measured
area: sram
date: 2026-12-02
result: "level2 ok: 27 of 27 pages usable; the OS left them untouched for 10 s with file I/O; cold code fetch from SRAM 3.49x faster; a probe build using Ndless's wait/idle calls froze before its first line"
source: "FINDINGS Part 41; DEVNOTES \"M7 on-chip SRAM, level 2\" (the probe froze at its start, run6)"
---

## The freeze of the first level 2 probe (run6, 2026-11-30)
The level 2 probe built at 91afba1 froze on a CX II: its log held only the title line. It stopped before the first R
line, in code that had only run on the PC stand-in: Ndless's `wait_no_key_pressed()`, `isKeyPressed()` and
`msleep(20)`. In Ndless r2022 `idle()` masks every interrupt but 19 at the controller and waits with a WFI for the
OS timer, and on the CX II `msleep` does the same around the OS timer 0x900D0000, which it reprograms: a WFI waiting
for an interrupt line the controller does not pass never ends. The cause is not proven, but none of those calls had
ever run on that calculator (the main program reads the keypad words itself and never calls idle or msleep).

Rule adopted: **no first-ever OS or Ndless call before the first R line.** The probe now uses only the one-button
`show_msgbox` (proven by the main program), then 5 s of "HOLD ESC TO STOP" reading ESC from keypad word 0x900E001C bit
0x80, timed by a CPU loop; every step is logged before it runs; the only other wait is bounded (30 s). Also found: H's
"5 s" had been 5 x 32,768 ticks of a timer clocked far faster, so about 14 ms; the probe now times its timer against
the CPU clock.

## Level 2 probe (run7, built at 22b48f6) on a CX II, OS 6.4.0.74, nothing on USB
Passed every part:
- The start (one-button message, pointer parked, `lcd_init`, 5 s ESC countdown) ran.
- `R ttb a4004000 sram_entry a4000c1a`; `R cp15 control 0005107f domains 00000003 tlb_lockdown 00000000` (as in
  EXP-0053; domain 0 manager).
- `L level 2: 27 of 27 pages as in the dumps`: 0xA4008000-0xA4022FFF still hold the boot loader's bytes.
- `R timer own (control 00000020, 11999988 Hz by the CPU's clock at 396 MHz)`: the first SP804 at 0x900C0000 counts at
  **12 MHz** in this mode (the earlier "about 10 MHz" estimate was low).
- **H0** (nothing written, the OS run for 5 s): all 27 pages unchanged; 487 OS sleeps in 60,112,290 ticks (5.01 s: one
  `TCC_Sleep(1)` is 10.3 ms); a file written and deleted. **H** (a pattern in the 27 pages while the OS runs 5 s): 0
  words changed; 487 OS sleeps. So the OS neither wrote nor visibly depended on those pages in 10 s of its own running
  with file I/O.
- **W**: all 37 pages (level 1's 10, level 2's 27) written, read back, put back: 0 words wrong each.
- **X**: 256 cold calls of 1 KB: SRAM 8082 ticks, SDRAM 28245: **3.49x** faster (EXP-0053: 3.51). **M**: through a
  moved page 8091 ticks; the rewritten word ran.
- **M2** (the mover at level 2: a code page, then three heap pages in three megabytes, tables in the second table
  page): result 255 (522 ticks); heap pages read as written; both mappings put back unchanged.
- `restore: the 37 pages hold their bytes from before the run`; `level2 ok: 27 of 27 pages usable`.

Not shown: the TLB cost of the mappings in a game (the Test and Test 2 settings measure that), and any game run with
On or On 2.

Probe safeguards added for level 2: H0 reads and classifies every level 2 page before any write (boot bytes / blank /
power-on fill / structured) and excludes any page the OS changed or that is not exactly the boot loader's bytes; W, H
and M2 skip excluded pages and the last line says `level2 no`. The first screen asks to back up first. The OS keypad
interrupt is off around H0's and H's OS time.

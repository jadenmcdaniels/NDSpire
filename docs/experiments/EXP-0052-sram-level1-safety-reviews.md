---
id: EXP-0052
title: "On-chip SRAM level 1: freeze risks, the hardware review and the second review pass"
status: kept
area: sram
date: 2026-11-29
branch: m7/sram1
result: "every known freeze path guarded; 15 review findings and 6 second-pass items fixed, each with a test; tile default Off"
source: "DEVNOTES \"M7 on-chip SRAM, level 1 after the hardware review\"; DEVNOTES \"M7 on-chip SRAM, level 1: the second review pass and master cd9a998\""
---

The safety side of EXP-0051. The SRAM mover rewrites MMU tables on a live calculator, so every way it can freeze or
leave the calculator damaged was listed and guarded.

## Address ranges that must never be written
- **0xA4000000-0xA4007FFF**: the exception vectors, the OS interrupt entry, its sleep and clock code (0xA4001000) and
  the MMU first-level table at 0xA4004000-0xA4007FFF. Both PocketSNES freezes came from writing here (EXP-0050,
  EXP-0057). Every SRAM address the mover writes is a constant of the level's page list; `sram_guard` refuses anything
  else before the first write, and the debug build traps it.
- Only the first-level entries of at most 3 megabytes in 0x100-0x13F are replaced, each checked before (a 1:1 section
  of normal memory) and checked to point at our table before it is put back.

## Every way it can freeze or damage, and what stands against it
1. **Wrong first-level entry or coarse table**: a fault at the next fetch, possibly of the mover's own code. Against it:
   gpSP's construction unchanged (weeks on this calculator), checks before (TTB at 0xA4004000, the SRAM's section,
   each megabyte a 1:1 section, no one's table in our pages), a re-check with interrupts off, verification after (the
   walk, the sums, a flipped word read through the page's own address in every megabyte).
2. **A write into the OS's first 32 KB**: above.
3. **Stale cache lines across a switch** (VIVT caches): whole D-cache clean and invalidate before the tables change
   and after the copies; TLB and I-cache invalidated after.
4. **An interrupt during a switch**: IRQ and FIQ off from save to switch, during undo and put-back (also at each game
   open/close for the arena's 2 pages: an estimated 0.2-0.3 ms window).
5. **Someone else writing our SRAM pages while mapped**: a changed static page is seen at stop (checksum): the setting
   goes off, the marker stays. A changed arena page is not seen: a crash, no file damage expected.
6. **The program dies with a mapping on and the OS lives**: freed pages still translate to SRAM until the next start's
   `sram_boot` undoes it from the record; if the record covers the new program's own undo code it is left and the
   player is told to reset. The abort path (`sram_mode_abort` in `__wrap_abort` right after `devices_abort`) puts it
   back; a hang or a data abort reported by Ndless does not.
7. **gpSP's start after our run died** (or ours after gpSP's): records are told apart (gpSP "GPS2"/"GPS1", ours
   "NDS1"); the first mapping of a run clears the GPS1 word, and `sram_boot` undoes gpSP's record as gpSP would.
8. **A freed region still mapped**: `sram_stop` runs before every `blk_detach` of an open core.
9. **The OS's auto power-down or ON-key power-off while mapped**: not held (no proven way: Ndless has no call); unknown
   what the OS does with the SRAM and its table across off/on. Tested last.
10. **TLB pressure**: slower, not a freeze (the Test setting measures it).

Not a known outcome: a calculator that will not start (nothing writes flash, the boot loaders or a power register).

## Hardware review: findings and fixes
| finding | done |
|---|---|
| a foreign write does not stick | `sram_tainted`: every later map of the run refuses, the marker stays, the setting goes off |
| abort with the mapping on | `sram_mode_abort` in `__wrap_abort` and in the PC's SIGABRT handler |
| gpSP's GPS1 word | cleared by the first mapping of a run |
| undo trusted the SRAM record | each mapping keeps its record in RAM; undo writes only entries still pointing at our table |
| probe part M always failed | its page registered dynamic |
| gain is an upper bound | every number labelled "model, without TLB"; a Test setting (tables only, nothing moved) measures the TLB on hardware |
| descriptor re-check | entries compared again with interrupts off before the first write |
| a switch that did not take passes | a word flipped through 0xA40xxxxx before, read through the page's own address after |
| undo running from an old page | `overlaps_own`: such a record is left on, "reset the calculator" |
| rounding | dynamic regions rounded in, static out; `JIT_ARENA_ALIGN % 4096 == 0` asserted |
| interrupts off at every open/close | the hot stretch mapped once per program start (gpSP's place), only the arena's 2 pages follow the core; a reset keeps the arena and its mapping |

Second pass: a failed reset could free the kept arena under its mapping (now parked again and unmapped first); a stale
arena record came back after every run (NDS1 words zeroed in the saved table page); the switch was proven for one
megabyte only (now one flipped word per megabyte); a dead run's original entry was not checked (now only a 1:1 section
of that megabyte is written back); the start notice wording. Each has a test that fails without it.

## How the TLB question is settled on hardware
SPEED TEST with On-chip memory Off, then Test, then On (Restart game between). Test - Off = what the coarse tables
cost; On - Test = what the SRAM gives. The model has no TLB (Test runs as fast as Off there).

## Gates
make test 54 suites 1,968,055 checks 0 failed; test-games 9 suites 5,147 0 failed; sram=1 identity and lockstep as in
EXP-0051 (0 diverged); calcjitskip sram=0 118.3 / 48.5 / 115.1 ms, sram=1 98.7 / 40.3 / 86.2 (model, no TLB).
`.tns` 937,874 -> 957,742 B; `sram_probe.tns` 59,493 B.

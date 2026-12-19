---
id: EXP-0062
title: Direct guest memory accesses under a per-block guard
status: dropped
area: jit
date: 2026-12-05
branch: perf/dec05-mem
bar: -1.5 ms on a drawing Twinleaf frame
result: sized at 0.3-0.6 ms (1.22 ms if a direct access were free); bar unreachable, nothing built
source: DEVNOTES "Direct memory under per-block guards: stopped at the sizing"
---

## The idea

Common guest accesses (sp pushes, pops and locals, several accesses off one base, block-constant addresses)
emitted as host loads and stores in line, under one guard checked per block, with the memory stub as fallback.

## How it was sized

PC build with `make pc MEMSIM=1` (a sizing instrument, compiled out elsewhere; its static grouping pass is
`mg_build`). A per-block guard saves (members - groups) stub calls. On a drawing frame that is 11,714 + 810 of
the 48,923 + 3,904 fast accesses, because a block run is only 3.9 guest instructions and uses a base 0.82 times.

## Result

With the measured unit costs: 0.3-0.6 ms a drawing frame (0.4-0.75 ms with guard-free block-constant addresses),
and 1.22 ms even if a direct access cost nothing. The bar was 1.5 ms. Nothing was built; emitter and stubs
unchanged.

## Why no cheaper guard exists (each costed before stopping)

- The guard cannot use the host flags: they hold the guest's NZCVQ. A flag-free in-line check is about 7 words
  (TLB pointer, index, entry, tag/alignment, `add pc`), at 6.2 cycles per executed block word more than the
  1-word stub call it replaces. The stub is already the compact form (13 cycles on its fast path plus the call).
- Using flags where they are dead (most Thumb instructions set all four) must hold on every exit before the next
  flag-setting record; a slow-path exit followed by an interrupt would put garbage into SPSR and saved state.
- A validated window kept across blocks (e.g. the stack range) needs a check at every use or every base move;
  push/pop crosses page ends in recursion, so the check stays per access.
- Region summaries ("all of main RAM is fast") are never true: pages holding translated code are write-slow,
  entries are filled on first touch (and the first touch is observable state), and the DTCM overlays 16 KB.
- Stub variants per destination register (no `mov rd, r0` after the call): about 0.35 ms on 25,901 loads a
  frame, but 8 copies of every load stub in a stub page that is already full. Not tried.

## What would reach the bar

Only a guard-free design: guest RAM mapped by the calculator's MMU so an access is one host instruction and an
out-of-range access traps. See EXP-0063.

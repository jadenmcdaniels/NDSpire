---
id: EXP-0090
title: jit-dense2 - the kind word out of the indirect-branch sites (bit 16)
status: dropped
area: jit
date: 2026-12-14
branch: perf/jit-dense2
bar: one binary, walk key on -0.15 ms, no cell slower by more than 0.1 ms
result: walk key on +0.030 ms (slower), other cells -0.041..-0.167; bit 16 left off; items "key word out of the head" and "load result in place" not built
source: DEVNOTES "December 14. jit-dense2: jit-dense's two cuts on by default; the kind word out of the indirect-branch sites"; FINDINGS Part 77
---

## The plan

Build three of EXP-0089's ranked items as new `jitfmt` bits in order of value per effort, stopping at the first that
does not pay on its own: the kind word after `bl stub_ind_*` (est. 0.15 ms walk / 0.28 MKDS), the key word out of the
block head (0.32 / 0.59), a load's result straight into its guest register (0.26 / 0.73).

## Sized before building

- Key word out of the head: the key is read at a slice end at a checked entry (37,149 such hits over 409 frames on
  the walk, 923 distinct keys), by invalidation stubs and the forwarding check. Without it the block must be found by
  host address: a binary search costs ~2,000 cycles; a direct-mapped cache by host address misses 23.4 / 21.5 / 16.1
  / 12.9 / 9.3% of hits at 16 / 32 / 64 / 128 / 256 entries. Estimated hit-path cost 0.17-0.29 ms against 0.32 gross.
- Load result in place: a stub return per destination (5 load kinds x 7 pinned registers), and the slow path and
  per-site I/O thunks must deliver into rD too; the stubs' copy had 368 B left.

## What was built (bit 16)

No kind word after the indirect call; the lookaside-miss path takes the branch class from the probe (stored in a
state-block word) in every format, applying BX's rule, which is exact for every kind here. The indirect handler had
to be made `noinline, noclone`: with a constant argument GCC cloned it into a hot function, growing it 580 -> 728 B
and moving the hot stretch's end by 128 B.

## Result (one binary, `jitfmt=15` vs `31`)

Walk key on +0.030 ms, control key on +0.015; the other eight cells -0.041 to -0.167. Census of the walk: ARM9 code
3.880 -> 3.862 ms, arena I-misses 3,358 -> 3,268 a frame but zone I-misses 10,624 -> 11,021; the zone promoted 588
blocks instead of 569; code 11.5 -> 11.2 B a record. The removed words were mostly in the zone, where a miss costs
30.5 cycles, and the zone's contents shifted. The estimate (no relayout) said 0.15.

## Verdict

Bit 16 not kept (stays in the code, off). The stop rule ended it there, so the key-word and load-in-place items were not
built. Kept from the same branch: the class taken from the probe in every format (-0.091..+0.020 ms, harmless), and
EXP-0089's bits 4 and 8 turned on by default: every cell 0.200-0.765 ms faster than master.

## Pitfalls

- The miss entry must stay at empty-entry + 4 (other probes enter there); the empty stub stays one word.
- A 32-byte alignment in the stub file turns +20 B into +32 B of copy (320 B left of 8,192).
- Mutation tests caught every wrong class rule but one path no run can reach (indirect records are always check
  points in slice mode).

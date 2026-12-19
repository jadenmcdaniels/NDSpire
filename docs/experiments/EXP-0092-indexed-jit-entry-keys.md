---
id: EXP-0092
title: Indexed JIT entry keys - a one-word checked entry without the inline PC word
status: dropped
area: jit
date: 2026-12-14
branch: perf/w5-jit
bar: 0.15 ms saved on the short walk (mean of two Core offsets)
result: 0.06045 ms saved (0.049 / 0.071 at the two offsets); code 482,948 -> 459,208 ARM9 bytes; declined (aa5deb4)
source: DEVNOTES "December 14. Wave 5 indexed JIT entry keys (perf/w5-jit aa5deb4, declined)"; FINDINGS Part 96
---

## The idea

The key-word item ranked in EXP-0089 / EXP-0090 (est. 0.32 ms gross): a block's checked entry can omit the inline
guest-PC word if block starts identify unique slots in a side table. The emitter pads blocks to a 16-byte minimum and
reserves one word per 16 code bytes at the arena tail (code capacity -20%). A borrowed (zone) block uses its lender's
table. Hit and invalidation exits save flags before looking up the key; forwarding and hit linking read the same slot.
Tests cover expired entries on both sides of a zone loan with each layout.

## Measured

Platinum short walk at 396 MHz, mixer active, sound HLE 3; 192 timed frames, 368-frame instruction means.

| corepad | off ms | on ms | saved ms | off instructions | on instructions |
|---|---:|---:|---:|---:|---:|
| 000 | 33.10054 | 33.05106 | 0.04948 | 3,794,401 | 3,799,635 |
| 460 | 33.16506 | 33.09364 | 0.07142 | 3,795,288 | 3,799,635 |

Both offsets emitted 482,948 -> 459,208 ARM9 bytes and promoted 608 -> 649 blocks into the zone; the stub bucket rose
495,448 -> 500,159 instructions a frame. Pictures identical, 0 stale fetches.

## Why it was declined

Mean saving 0.06 ms against a 0.15 ms gate; the smaller code bought more zone blocks but the table look-ups at slice
ends and invalidations added stub work, and the arena loses 20% of its capacity. Kept out of integration, including
its extra stub code in the off path. Focused suites (jit_smc, jit_mem, jit_determinism) passed 118,931 checks.

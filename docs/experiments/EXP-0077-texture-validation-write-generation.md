---
id: EXP-0077
title: Texture validation by VRAM write generation instead of a per-frame hash
status: dropped
area: r3d
date: 2026-12-13
branch: perf/raster-scan
bar: exact (no missed texture write)
result: not done; no generation can be proven to see every texture write. The hash (70.6K model cycles a frame on the short walk) stays
source: DEVNOTES "December 13. Texture validation by write generation: not done"
---

## The idea

Replace the per-frame source hash of each cached texture entry (70.6K model cycles a frame on the short walk) with
a VRAM/palette write generation, and keep modulated LUTs across batches.

## Why it was not done

No write generation can be proven to see every write to texture memory:

- ARM9 stores through a write-fast TLB entry go straight to the bank's host memory, and the JIT's block stores do
  the same. Only 2D VRAM (0x06000000-0x067FFFFF) bumps a generation counter, and only when a writable TLB entry is
  filled, not per store; LCDC-mapped texture banks (0x06800000-) have no counter at all. A generation taken at
  entry fill says nothing about later stores through the same entry, so a texture could only be trusted while no
  writable entry to its bank exists, which needs a TLB flush per batch or per write-enable.
- DMA, VRAMCNT bank remaps and state load would each need their own bump. The existing debug watch re-hashes after
  each batch and could cross-check, but cannot prove that no path was missed.

Not measured. To reopen it, first find a cheap way to make every write path to texture banks observable (e.g.
texture banks never mapped write-fast), and price that against the 70.6K cycles.

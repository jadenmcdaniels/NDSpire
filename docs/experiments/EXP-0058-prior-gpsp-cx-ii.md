---
id: EXP-0058
title: "Prior measurements from gpSP on the CX II"
status: measured
area: prior
date: 2026-10-20
result: "shared memory stubs 488 -> 315 KB code, 5.8 -> 5.2 ms; placement alone 6.4 vs 9.9 ms; 256 KB hash missed the D-cache; ~30 ms retranslate after a flush"
source: "gpSP DEVNOTES.md (lines 207-217, 235, 479, 557-561, 600-612, 614-620, 616, 625-629, 674)"
---

Facts measured by the gpSP port (a GBA emulator with an ARM dynarec, on the same calculator) that `docs/DESIGN.md`
and EXP-0050 rely on. Each item carries the old citation (line numbers in gpSP's notes). Game times are from the
ARM926 cache model calibrated against the calculator, on a route and a replay of saved games.

| old citation | fact | how measured |
|---|---|---|
| gpSP DEVNOTES.md:207-217 | **alignment checking is on**: an unaligned `stmia` (a fill starting 2 bytes off a word) aborted and reset or froze the calculator | crash at scene changes on hardware, reproduced under qemu-arm |
| gpSP DEVNOTES.md:235 | the stack is Ndless's 128 KB at virtual 0x1800xxxx in 64 KB pages, write-back, not 1:1 | MMU walk |
| gpSP DEVNOTES.md:479 | a dynarec flush at state save cost the game **~30 ms of retranslation** afterwards (one 39 ms frame) | `perf flush=N` on the cache model |
| gpSP DEVNOTES.md:557-561 | memory accesses `bl` a shared region-lookup stub and block exits a shared cycle check: **translated code 488 -> 315 KB, game time 5.8 -> 5.2 ms** (route), 4.7 -> 4.3 (replay); the 16 KB I-cache is what game code waits on most | cache model |
| gpSP DEVNOTES.md:600-612 | lines drawn in batches (at the next display write or VBlank) keep the renderer resident in the I-cache instead of renderer and game evicting each other every line | cache model; frame-exact checks |
| gpSP DEVNOTES.md:614-620 / 616 | the code each interrupt runs is **about 8 KB**; scattered, a dozen of the I-cache's 128 sets held 5-6 of its lines (4 fit) and evicted each other: game time 10.1-10.9 ms whatever the replacement policy, 6.6 ms with a 32 KB cache. Fix: one hot section under 16 KB | cache model |
| gpSP DEVNOTES.md:625-629 | the 256 KB block hash table **missed the D-cache on nearly every lookup**; a 256-entry lookaside of the last blocks found fixed it | cache model |
| gpSP DEVNOTES.md:674 | **placement alone**: the same code measured **6.4 or 9.9 ms** of game time depending on where the linker put it | cache model, two link orders |

gpSP's SRAM mover (a second-level table per megabyte remapping 4 KB pages onto the on-chip SRAM) is the one this
project copied for EXP-0051; its tables had run on the calculator for weeks before.

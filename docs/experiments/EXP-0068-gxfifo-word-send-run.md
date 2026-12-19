---
id: EXP-0068
title: The GXFIFO word-send loop handed to the geometry engine as a run
status: dropped
area: jit
date: 2026-12-05
branch: perf/dec05-ind
bar: a faster model frame on Twinleaf
result: -2.5% host instructions but 0.45 ms a frame slower in fast timing (16.738 -> 16.613 FPS); cannot apply in default timing; reverted (code in 30dd302)
source: DEVNOTES "The GXFIFO word-send loop handed to the device as a run: measured, not kept"
---

## The idea

When a translated loop "load a word through a moving pointer, store it to one I/O register, compare, branch"
targets the GXFIFO (0x4000400-0x400043C under `gxfast=2`), the store's thunk calls a run function instead of the
per-word write. The loop is recognised from the interpreter's records (a walk from the store back to itself over
any block layout; the pointer must step by 4). The run function feeds this and the following iterations' words to
the geometry engine while no store has a time-dependent effect (fewer than 192 queued entries after it, no
FIFO-full halt, the GXFIFO interrupt condition off), then commits pointer, counter, flags, time and budget in
closed form for the LT / CC / GT / HI / NE loop conditions. `jitx` bit 30 switched it.

## Measured

Twinleaf frames 19060-19359 (299 delivered), `gxfast=2 spusilent=2 sram=2`, 396 MHz model:

| build | FPS | cycles, 299 frames | host instructions a frame |
|---|---:|---:|---:|
| base 44ab54b | 16.738 | 7,073.8M | 7,425,015 |
| first cut (site look-up in C, a loop per iteration) | 16.478 | 7,185.6M | 7,244K |
| closed form, path in the SRAM hot stretch (overflows it by 1,448 B) | 16.489 | 7,180.7M | 7,245K |
| the same, outside the stretch (30dd302) | 16.613 | 7,127.2M | 7,239,816 |

Per average frame vs base (model cycles): FIFO write -224,416, the loop's own code -73,360, I/O stub -47,420,
GXFIFO thunk -36,510; run write +166,976, run function +215,524 (23,894 instructions at 9.02 cycles each).
91% of the loop's words did run ahead (471,840 of ~523,000 in 310 frames; 12.9 words a run).

## Why it was dropped

- The per-word path is already cheap after a send's first word (1.76 cycles an instruction, thunk and stub in
  the SRAM zone). About 145 cycles a word are removable; the run write gives back 110 of them on runs of 13 words.
- Each send pays a path that is cold by the next send (146 calls a frame: ~1,480 cycles a call outside the SRAM
  stretch, 840 inside). The stretch is full (65,512 of 65,536 B); putting 1.4 KB there pushes a raster kernel and
  the vertex-pair loop out, which costs more than the path gains.
- In the default timing (`gxfast=0`) the idle geometry engine schedules its event 2 cycles after a word that
  completes a command, so the slice ends at the loop's next check point and no second word can ever run ahead
  (0 runs in 310 frames).

## If it is revived

It needs 1 KB of the SRAM stretch freed first, a run write whose fixed part is under about 300 cycles, and a unit
suite (30dd302 had none; only Twinleaf was compared on/off).

## Pitfalls met

- A traced loop must be re-traced after any block invalidation, not re-validated by block key: a slot re-decoded
  under the same key can hold other code.
- The first word of a send joins the run only when the word before the pointer is in the same 16 KB guest page.
- Host function pointers in a `uint32_t` field truncate on the 64-bit PC build.
- A build that moves frames across the `fsplit=` threshold makes per-class numbers incomparable; compare the
  all-frame totals.

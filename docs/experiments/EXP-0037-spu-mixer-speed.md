---
id: EXP-0037
title: SPU fast mixer, one event a sample (level 1)
status: partial
area: spu
date: 2026-11-28
branch: m6/spu
bar: bit-identical output, registers, state and capture stores; target <= 600 insns a sample on NSMB
result: NSMB spu 1,460,480 -> 822,623 insns/frame (frame -3.9%), MKDS -1.0%, Platinum -1.2%; ~1,500 insns a sample, target 600 not reached; 4 KB ADPCM table reverted
source: FINDINGS Part 15; DEVNOTES "SPU mixer speed"
---

## What was asked

NooDS's `Spu::runSample` (one scheduler event every 1,024 cycles, 547 a frame) cost 1.46M host insns a frame on NSMB
(8.7%), 1.62M on MKDS, 1.08M on Platinum. Replace it with a fast mixer with bit-identical output, registers, saved
state and capture stores; NooDS's mixer kept as the oracle.

## How it was measured

`ENGINE=core` benches, 299 timed frames, qemu-arm -cpu arm926 + the ARM926 plugin (fill=118, write=6, word=6,
writeback=60); ring off / on (`audio=1`). Per-case kernel bench: `tools/bench/spu_bench.sh`, 1,000 samples.

## Results

| scene | spu before (off / on) | spu after (off / on) | sched before -> after | frame before -> after (off) |
|---|---|---|---|---|
| nsmb | 1,460,480 / 1,476,401 | 822,623 / 836,355 | 421,977 -> 420,206 | 16,635,790 -> 15,983,380 (-3.9%) |
| mkds | 1,619,980 / 1,635,901 | 909,848 / 923,581 | 732,229 -> 728,573 | 77,395,894 -> 76,657,188 (-1.0%) |
| platinum | 1,084,411 / 1,100,332 | 542,697 / 556,429 | 743,746 -> 739,907 | 45,870,461 -> 45,307,426 (-1.2%) |

The ring costs ~14-16K a frame either way. NSMB's profile per frame: 6,816 channel visits (5,217 ADPCM, 1,094 PCM,
~500 PSG), 5,923 ADPCM decoder steps, both capture units on.

Per sample by case (instructions), NooDS -> fast:

| case | NooDS | fast |
|---|---|---|
| silence | 158 | 66 |
| 1 ch 22 kHz PCM8 / PCM16 / ADPCM | 302 / 305 / 339 | 194 / 194 / 209 |
| 1 ch ADPCM 32 kHz | 372 | 228 |
| PSG 262 kHz | 451 | 253 |
| noise 65 kHz | 460 | 230 |
| 12 x PCM16 | 1,858 | 845 |
| 12 x ADPCM | 2,262 (3,874 model cycles) | 1,025 (2,416) |
| 16 mixed | 2,576 | 1,255 |

## Steps tried (NSMB, spu bucket, host insns/frame)

| change | spu | kept |
|---|---|---|
| NooDS runSample | 1,460,480 | oracle |
| C fast path, arrays + derived records | 1,130,743 | superseded |
| + ADPCM step table (4 KB: difference and next index per index x nibble), 32-bit master | 1,036,735 | **table reverted**: SPU model time rose 14.12 -> 15.27 ms (D-cache misses on the table); NooDS's 178-byte table back |
| + hot records owning the state, inline single ADPCM step | 955,860 | yes |
| + ARM kernel (one ADPCM step inline) | 911,667 | yes |
| + ADPCM steps looped in the kernel, captures in locals | 822,623 | yes |

## Design kept

- **Level 1 only**: same structure, one event a sample. Batching (level 2) not done here: a mixer running late or
  early reads sample memory at another time, and streamed audio is rewritten while it plays; exactness would need a
  hook on every CPU/DMA store to a page a channel reads. (Done later another way: EXP-0039.)
- Hot records (`Spu::Hot`, 32 bytes a channel) own position/timer/ADPCM state while the fast mixer runs;
  `hotToCanon`/`canonToHot` move them at saves, oracle runs, channel starts.
- 32-bit volume arithmetic with proofs (checked against NooDS's 64-bit expressions on 31,963,905 values).
- Timers: zero/one/several overflows handled without NooDS's loop where safe.
- ARM kernel `src/noods/core/io/spu_arm.S`: PCM8/PCM16/ADPCM inline, SMULBB/SMULBT volume; anything else to C first.
- Captures in locals (`captureFast`), NooDS's one-shot "continue" quirk kept; a buffer within 1 KB of I/O uses the
  exact loop.

## Identity

PCM and frame hashes equal NooDS's mixer's (tests/suites/spu_mix/pcm_ref.txt) for the three games from boot through
their bench windows and 1,500 frames of all eight homebrew ROMs; the `SPU=check` build compared 21,113,265 samples
(output, registers, internal state, capture stores): 0 differences; arm-qemu == PC == PC oracle for 600 frames of four
homebrew; NSMB states saved at frame 3389 by both builds byte-identical and cross-continuable.

## Pitfalls

- NooDS's capture `continue` keeps writing past a one-shot end; copying it as `break` changes RAM.
- `do {} while (todo)` with only a capture on ran `__builtin_ctz(0)`: must be a `while`.
- An ADPCM header value can be -0x8000; NooDS clamps only on the side it moved to; a symmetric clamp is wrong.

## Not reached

Target <= 600 insns a sample on NSMB; reached ~1,500 (822,623 / 547). NSMB plays ~9.5 ADPCM channels at ~38 kHz:
10.8 decoder steps a sample (~45 insns each) + 12.5 channel visits (~32 each) + both capture units: the floor of a
per-sample design.

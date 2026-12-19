---
id: EXP-0039
title: Sound mixed in batches: channels decoded ahead in windows of 33 samples
status: partial
area: spu
date: 2026-11-29
branch: m6/spu2
bar: slice-mode frames, PCM and state files byte-identical to master e6e01cd
result: exact; host insns -1.0% / -2.0% / -0.9%, model ms -3.9% / -3.8% / -4.6% (MKDS / NSMB / Platinum); spu bucket model ms -22 / -16 / -40%; late mixing, windows of 64 and a one-store capture path dropped
source: FINDINGS Part 23; DEVNOTES "Sound mixed in batches"
---

## What was asked

Cut the cost of the SPU's one-event-a-sample mixing (EXP-0037), ideally removing the events. Slice-mode frame hashes,
PCM and state files must stay as on master.

## Measured first

`make pc SPU=stats` (counters in spu.cpp), each game in slice mode + JIT (`r3d=fast slices=1 jit=1 quiet=1 audio=1`,
tools/speed/games/*.keys) from boot through its bench window; per DS frame = difference over 300 frames / 547.06.

| per DS frame | MKDS | NSMB | Platinum |
|---|---|---|---|
| samples with a capture unit on | 547 (both) | 547 (both) | 0 |
| SPU register writes / distinct samples with one | 13.8 / 5.4 | 27.9 / 9.0 | 18.3 / 5.9 |
| of them changing nothing | 0.5 | 0.6 | 0.1 |
| SPU register reads / distinct samples | 104.7 / 46.6 | 118.5 / 47.8 | 92.4 / 35.1 |
| samples with a channel reading outside main RAM / ARM7 WRAM | 0 | 0 | 0 |
| samples inside a window (33) | 519.6 | 515.5 | 518.7 |
| windows started / rewinds / samples decoded again | 27.5 / 5.3 / 35.8 | 31.5 / 9.0 / 36.7 | 28.3 / 5.9 / 37.4 |
| channel-samples decoded ahead / mixed at their event | 7,239 / 384 | 6,426 / 395 | 5,185 / 284 |

Findings that changed the plan:
- **Removing the SPU event changes slice-mode timing**: every event is a slice deadline (`dl = min(next event, g +
  quantum)`), so fewer events move the CPUs' interleaving and the state files. "Same hashes and states" and "events
  gone" cannot both hold; the events were kept and their work shrunk. (Removal measured as a switch in EXP-0040.)
- **NSMB captures all the time, like MKDS**: both units on (the SDK's reverb), SNDCAP0CNT = SNDCAP1CNT = 0x80, 512-word
  loop buffers played back by channels 1 / 3 at the same address, SOUNDTMR 0xFE00 for all four; the channel's and
  unit's positions equal on every line. Platinum captures nothing in the window. captureFast 107,776 insns a frame
  (547 x 197).
- A mix-late-and-catch-up design would flush at ~40-55 samples a frame (Platinum simulated: 40.7 flushes, 13.4 samples
  each); decode-ahead-and-rewind-at-writes loses only ~5-9 windows a frame.

## Design kept

- **Windows decoded ahead**: at an event with no window open, the channels that may go ahead are decoded for the next
  n samples at once, one channel at a time (`spu_batch_arm`), into per-sample sums. Each event still does what the
  game can see: other channels, capture stores, the output sample, one-shot busy-bit ends at their own sample.
- **What may go ahead**: a channel whose every read stays in main RAM or ARM7 WRAM (always mapped, side-effect free)
  and whose range no capture store of the window can reach (compared modulo main RAM's 4 MB mirror).
- **Reverb channels go ahead too**, with a proof: channel and unit both PCM16 looping over [B, B+L), one step a sample;
  a read of the window sees a store of the window only if w0 - c0 = 2(s2 - s1) mod L with 1 <= s2 - s1 <= n - 1; with
  2(n - 1) < L and the difference outside that set, every read returns the window-start data (NSMB/MKDS: difference 0).
  Without it channels 1/3 were mixed per event (1,355 visits a frame on NSMB instead of 395; s3 -> s3b: NSMB spu 804K
  -> 744K, MKDS 790K -> 726K).
- **Rewinds**: a register write that changes something, and a state save, put the window back to the current sample
  and re-decode; same-value writes, SOUNDBIAS and master-volume-only writes never rewind.
- **Short windows after a rewind**: 4 samples, doubling to the max (NSMB: 24.9 windows a frame had decoded 1.54 samples
  per sample played; s2c -> s2d: spu_batch_arm 461K -> 379K on NSMB).
- Switch `spubatch=N` (default 33 = 16 scanlines, max 548), slice mode only.

## Steps (calcjitskip: `FUNCS=60 SCENES=build/bench/games_calcjitskip.txt ENGINE=core JOBS=3 tools/speed/bench.sh`, qemu-arm -cpu arm926 + ARM926 plugin fill=118,write=6,word=6,writeback=60; insns / model ms [/ I / D-read misses; spu insns / ms])

| step | MKDS | NSMB | Platinum |
|---|---|---|---|
| master e6e01cd | 11,372,420 / 160.3 / 253,762 / 126,236; spu 857,989 / 11.43 | 4,433,021 / 66.3 / 110,201 / 50,927; spu 820,396 / 7.72 | 10,185,615 / 194.9 / 374,197 / 135,010; spu 539,087 / 8.98 |
| windows, chanSample per sample (s1, not kept) | 11,977,317 / 163.1 | 5,094,595 / 69.2 | 10,572,673 / 194.0 |
| + C channel loop (s1c, not kept) | 11,879,550 / 161.4 | 4,959,661 / 67.2 | 10,422,271 / 190.9 |
| + ARM kernel, one step a sample (s2a) | 11,841,016 / 161.9 | 4,852,167 / 68.4 | 10,293,899 / 189.7 |
| + steps looped in the kernel (s2b) | 11,428,238 / 159.4 | 4,592,102 / 65.5 | 10,163,091 / 188.7 |
| + budget, range cache, others by the per-sample kernel (s2c) | 11,335,491 / 158.8 | 4,494,582 / 65.8 | 10,113,943 / 187.1 |
| + short windows after a rewind, no rewind for no-op writes (s2d) | 11,306,357 / 161.3 | 4,416,590 / 66.6 | 10,091,241 / 190.5 |
| + reverb channels ahead, exact store ranges (s3b = step 1, 27a8839) | 11,257,302 / 153.8 / 246,496 / 114,505; spu 726,270 / 8.83 | 4,366,497 / 63.9 / 108,086 / 46,206; spu 744,222 / 6.73 | 10,099,567 / 184.9 / 356,347 / 122,982; spu 438,741 / 5.72 |
| + PSG loop, kernel loads scheduled (s5 = step 2, e3f0adf) | 11,256,874 / 154.0 / 248,023 / 114,412; spu 725,842 / 8.87 | 4,342,605 / 63.8 / 108,186 / 46,471; spu 720,330 / 6.48 | 10,097,272 / 185.9 / 359,890 / 123,385; spu 436,446 / 5.39 |
| total | -1.0% / -3.9% | -2.0% / -3.8% | -0.9% / -4.6% |

Model ms move 1-2% between builds with layout. The spu bucket's own model ms fell 22 / 16 / 40%.

Kernel bench (`tools/bench/spu_bench.sh`, 1,000 samples, insns / model cycles a sample; per-sample fast mixer ->
win33): adpcmx12 1,024.6 / 2,444.6 -> 679.7 / 959.5; pcm16x12 845.2 / 2,628.9 -> 473.0 / 775.2; mixed16 1,254.8 /
2,099.5 -> 784.3 / 1,169.8; silence 66.2 / 115.8 -> 95.2 / 188.0 (runSample's schedule call and the window test).
`spu_batch_arm` alone: 41.6 insns a channel-sample on adpcmx12, 24.4 on pcm16x12. On NSMB its sample byte load costs
6.7 model cycles on average (a channel's line is refetched nearly every window), adpcmTable's 3.4.

## Identity

Windows at 2, 8, 33 and 547 samples vs one mix a sample, boot through the window, slice + JIT: 0 differing samples on
each game (tools/audio/pcm_diff.py; PCM hashes b10f0abf / 546e263c / 90092157 at every size, = master's). PC identity
with master (frames, PCM, two states); JIT vs slice interpreter identical (PC and arm-qemu); jit_lockstep 218M
comparisons 0 diverged; SPU=check 0 differing on 11 ROMs (windows open on 97-99% of samples). `make test` 46 suites
1,906,802 checks, `make test-games` 8 suites 5,121 checks, 0 failed.

## Tried and not kept

| try | result | why dropped |
|---|---|---|
| **late mixing** (event only counts; mix pending samples at the next access) | written, PC-identical, not benched | gains nothing on NSMB/MKDS (capture on all the time); Platinum flushes ~41 times a frame on busy polls |
| windows, chanSample per sample (s1) | NSMB 4,433,021 -> 5,094,595 insns (+15%) | slower; superseded by the kernel |
| + C channel loop (s1c) | NSMB 4,959,661 | still slower than master; superseded |
| windows of 64 (`spubatch=64`, s2d build) | +0.8% insns on NSMB vs 33, model ms equal | more decoded for nothing at rewinds; 33 kept |
| one-store fast path in captureFast (s4) | 107,776 -> 111,059 insns | GCC already handled the one-iteration loop; reverted |

Not tried: an 89 x 8 ADPCM difference table (the 4 KB table of EXP-0037 cost D-misses).

## Pitfalls

- The read range must include the current position (a SOUNDSAD write in format 3 does not restart the channel).
- Compare ranges modulo main RAM's 4 MB mirror.
- `+ 2` slack on ranges made unit 0's buffer "touch" unit 1's: ranges are exact now.
- spu_batch_arm's frame must keep the stack 8-byte aligned for its C calls.

## Left

- Removing the events needs slice-timing changes and, while capturing, a read hook on the capture buffers. Estimated
  gain ~0.23M insns a frame on Platinum, nothing on NSMB/MKDS while they capture.
- NSMB's per-event work left: captureFast 108K, the event path ~68K, startWindow 48K for 31 windows, the C wrapper per
  channel and window 44K.

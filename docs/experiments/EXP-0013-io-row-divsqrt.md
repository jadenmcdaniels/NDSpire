---
id: EXP-0013
title: "The io row: Platinum's thread switches and the DIV/SQRT unit"
status: partial
area: jit
date: 2026-11-30
branch: m4/cpu4-io
result: "Platinum 103.7 -> 96.6 model ms a frame (I-misses 169.5K -> 146.5K); others unchanged. OAM family thunk estimated ~1 ms on Platinum only, not built here (shipped since: jit_tk_w_oam16, in NDSpire 1.0)"
source: DEVNOTES "The io row"
---

## What was asked

The `io` row (tools/cpu/jit_rows.py) is 3.6 / 6.7 / 5.4 / 9.2 model ms a frame (nsmb / cutscene / mkds / platinum). Per
register: what is served where, and what the top of the rest would cost.

## How it was measured

JITPROF over the bench windows (`make arm-qemu JITPROF=1`, `tools/cpu/jit_prof_run.sh m1 m1 SCENE`; jit_rows.py -v),
bench in the calculator configuration (`r3d=fast render=3 shown=top geomskip=1 spusilent=1 slices=1 jit=1`; qemu-arm
-cpu arm926 + ARM926 plugin fill=118,write=6,word=6,writeback=60). m1 = master 339e327.

## Measured (a frame)

- **platinum**: 7,762 thunk-served + 646 C-path ARM9 accesses. Its H-blank path switches threads about twice a line on
  ~188 lines, and each switch saves and restores the math unit: DIVCNT 378 loads + 378 stores, SQRTCNT 384 + 384, LDM/STM
  runs over DIV_NUMER/DIV_DENOM (4 words at 0x4000290) and SQRT_PARAM (2 words at 0x40002B8) 376 each, IE/IF LDM 365, IME
  365 + 331 + 331, IF stores 465; GXFIFO stores 1,808, ROMCTRL loads 343, DMA3 registers 100 each. C path: 16-bit OAM
  stores 496, card data words 113.
- **mkds**: 5,168 thunk-served: GXFIFO 2,053, ARM7 code-page stores 1,270, IME 260 + 260, real divisions (operand
  stores 141 each, results 121 each), square root 81.
- **nsmb**: 1,675 thunk-served, 116 C-path (palette words 48 + 14).
- Platinum's 9.25 ms: DIV/SQRT register functions with DivSqrt::divide() ~2.8 ms, jit_ioblk 1.19 + stub_ioblk 0.40,
  the C path 2.0, stub_io / stub_io_x 0.6, Memory::updateVramMaps 0.38 (78,223 instructions), __udivmoddi4 1.00. Each
  register function is one or two cold lines a call.

## Step 1 (kept): a DIVCNT read does not divide

readDivCnt() ran divide() for the division-by-zero bit; each thread switch read DIVCNT right after restoring operands:
378 divisions a frame nobody read. The bit now comes from the 64-bit denominator alone and the division stays due.
State files unchanged (saveState computes first).

## Step 2 (kept): operand registers as storage

The eight DIV/SQRT write functions moved inline into div_sqrt.h (one line instead of a cold call); an LDM/STM run wholly
inside DIV_NUMER/DIV_DENOM or SQRT_PARAM is a plain move between guest registers and the unit's fields plus the due
flag (jit_ioblk direct mode). Runs that reach results or DIVCNT keep the functions. 32-bit hosts only.

## Results (host instructions / model ms a frame)

| scene | m1 | step 1 (io1) | step 2 (io2) |
|---|---|---|---|
| platinum | 8,563,976 / 103.7 | 8,438,070 / 100.8 | 8,378,450 / 96.6 |
| mkds | 9,209,062 / 101.6 | 9,206,954 / 101.7 | 9,196,760 / 101.4 |
| nsmb | 2,802,449 / 36.0 | 2,803,037 / 35.9 | 2,801,106 / 36.1 |
| nsmb-intro | 9,831,494 / 109.4 | 9,832,254 / 109.8 | 9,823,835 / 108.3 |

Platinum I-misses 169.5K -> 160.7K -> 146.5K: step 2 saves ~60K instructions and far more misses, because each cold
register function also evicted arena and stub lines (stream row 24.7 -> 23.1, io 7.9 -> 6.5). Division bucket 113,739 ->
2,182 instructions. Every `all=` frame hash equals m1's.

Tests: divsqrt counts divide() calls (old read: 36,001 divisions counted); jit_mem io_block 81,472 -> 81,982 checks;
mutations caught (store without due flag 76 checks fail; run one word late 117).

## Left (measured, not built)

- Platinum's 496 OAM stores through the C path: ~1.4 ms. A family thunk for 0x07000000 needs a parameterized base and a
  class proof for g2dFlushAll under a store; estimated ~1 ms on Platinum, nothing elsewhere: not built.
  **Shipped since** ([EXP-0117](EXP-0117-native-sdk-routines.md) checked it): `jit_tk_w_oam16` (`interp_glue.cpp`) has been in
  since NDSpire 1.0. In five scenes 0.00 OAM accesses a frame reach the C path, and the thunk costs 0.058 ms on Platinum.
- Memory::updateVramMaps 0.38 ms on Platinum (every VRAMCNT store rebuilds every map): not looked into.
  **Gone since** (EXP-0117): it is part of `Memory::writeVramCnt` now, 0.008-0.009 ms a frame in Platinum's three scenes.
- GXFIFO stores (1,808-2,053 a frame) are geometry input, not this row's.

## Pitfall

The SRAM hot-section list (src/core/sram/hot_sections.ld) named the eight DivSqrt::write* functions; inlined, they
vanished and tns_link failed. Removed from the list; DivSqrt::divide stays.

Gates: make test 56 suites 2,163,457 checks (one tns_link check fixed by the list edit); make test-games 9 suites 5,285
checks 0 failed; identity PC and arm-qemu 11 scenes; lockstep 12 scenes 267,434,440 comparisons 0 diverged (store log and
plain program); stale fetches 0.

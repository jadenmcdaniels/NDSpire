---
id: EXP-0003
title: "CPU M3c-1: one driver function for both CPUs"
status: partial
area: cpu
date: 2026-11-28
branch: m3/cpu2
bar: "Platinum <= 60 host instructions per guest instruction"
result: "Interp bucket 11.39M / 7.15M / 11.25M (MKDS/NSMB/Platinum), model ms neutral (+0.5% together); Platinum 59.6 host/guest"
source: DEVNOTES "CPU track: M3b and M3c" (M3c-1)
---

## What was asked

Merge both CPUs' handler bodies and the NooDS run loops (runCoreNds/runCoreSingle, previously C++ BlkGlue::run_nds/
run_single) into one function, `interp_drive` (interp.c), so switching CPU is a jump, not a call with prologue and
epilogue. interp_run.h is included twice with label prefixes `p9_`/`p7_`; the switch saves {cpsr, c, resume,
next_pc} and loads the other CPU's. EventQueue gained `headCycles`, a mirror of the first event.

## How it was measured

Interp bucket host instructions per frame / model ms (`FUNCS=40 ENGINE=core JOBS=3 tools/speed/bench.sh`, qemu-arm
-cpu arm926 + ARM926 plugin), tools/cpu/interp_table.py. Lockstep plus `LOCK=0 REF=... tools/cpu/lockstep_all.sh`
(lockstep's stepper never runs the NDS loop; the 11 runs under the real driver hash like their lockstep runs).

## Results

| version | MKDS | NSMB | Platinum | kept |
|---|---|---|---|---|
| M3b (separate run9/run7, C++ driver) | 11.61M / 194.4 | 7.42M / 100.1 | 11.35M / 213.3 | baseline |
| merged, phase/x/s9/s7 live in registers (m3c1a) | 12.63M / 200.8 | 7.99M / 104.6 | 12.32M / 215.4 | no |
| merged, those moved to the context (m3c1b) | 12.54M / 204.9 | 7.91M / 104.6 | 12.20M / 213.8 | no |
| m3c1b + `optimize("no-gcse")` on interp_drive (MKDS only) | 13.19M / 205.8 | - | - | no |
| merged, guest instruction counter only on PC/STATS builds (m3c1d) | 11.48M / 195.6 | 7.21M / 101.1 | 11.38M / 205.0 | yes |
| m3c1d + 32K hash buckets on ARM again, static CPU entry (m3c1) | 11.39M / 194.6 | 7.15M / 102.5 | 11.25M / 209.4 | **kept** |

- Why the first merges lost: GCC 14 kept the per-instruction counter `ni` on the stack in the merged function
  (`ldr r3,[sp,#12]; add; str` in every handler: +2 instructions per guest instruction). With `ni` removed from the
  ARM build the merged bodies are as tight as the separate ones and the switch saves the batch entry/exit.
- no-gcse made it worse (13.19M); dropped.
- 16K hash buckets (from M3b) cost Platinum 185K/frame in interp_find_slow; ARM back at 32K (+131 KB heap), PC keeps
  16K for fe_sound's heap bound.
- Gate: Platinum 59.6 host per guest (<= 60) passed. Model ms +0.1 / +2.4 / -1.8% vs M3b (+0.5% together: neutral),
  on a binary whose layout also moved with a frontend merge (model ms compare only within one build).
- Per-CPU split of the merged function is unreliable (GCC interleaves the bodies; an "ARM7 72-114 host per guest" in
  m3c1b is an artefact). The per-CPU figures of M3b stand (ARM9 36.1-46.1, ARM7 47.2-53.8).

---
id: EXP-0075
title: ARM926 TLB lockdown (CP15 c10); LCD RAM as code or data
status: dropped
area: host
date: 2026-12-11
branch: perf/dec09-tlb
bar: a real gain at no hardware risk
result: modelled -0.22 / -0.29 / -0.70 ms (Twinleaf / NSMB / MKDS, 0.57-0.94%); rejected by the safety review; LCD RAM unusable (32-bit stores keep the low halfword twice)
source: DEVNOTES "dec11-hwtimings: hw_timings.txt and the ARM926 TLB model; TLB lockdown rejected"; FINDINGS Parts 44-45
---

## The idea

Lock the hottest translations into the ARM926's TLB lockdown entries (CP15 c10) so the emulator's hot pages never
take a table walk.

## How it was measured

A TLB model added to the ARM926 speed plugin (`tlb=1`, default `tlb=0`) and opt-in measured hardware timings
(`tools/speed/hw_timings.txt`). Trial on commit e0cdb34.

## Result

Modelled gain -0.22 ms (Twinleaf), -0.29 ms (NSMB), -0.70 ms (MKDS): 0.57-0.94% of a frame.

## Why it was rejected

The safety review said no-go: these would be the first c10 writes any program in reach had ever made on the
target calculator, on by default at every start; locked entries can outlive a hard crash of the program and
affect the OS afterwards; and a gain under 1% is within the model's layout noise. The branch stays as reference.

Kept: the TLB model in the plugin and the hardware timing file.

## Also checked: LCD RAM as code or data

No-go: a 32-bit store to LCD RAM keeps only the low halfword and writes it twice, so it cannot hold code or
general data.

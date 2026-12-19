---
id: EXP-0063
title: Guest RAM through the calculator's MMU (design only)
status: dropped
area: jit
date: 2026-12-05
branch: perf/dec05-mem
bar: the -1.5 ms of EXP-0062, without a software guard
result: estimated -2.9 ms on a drawing Twinleaf frame, -1.8 ms idle; not built (needs page-table edits and an abort handler, forbidden by the project's hard rules)
source: DEVNOTES "Guest RAM through the MMU: the design that was asked for"
---

## The idea

The follow-up to EXP-0062: map guest RAM with the host MMU so translated code reaches it with one instruction,
and let out-of-range accesses fault.

## The design's decisions

- An exception handler is unavoidable for guard-free accesses. A guest-chosen address is either proven in range
  first (a guard, EXP-0062) or traps when it is not; out-of-range accesses have values or device effects host
  memory cannot give.
- The trap must come from permissions, not a missing mapping. Guest RAM is mapped once at its own addresses and
  the core uses those addresses too (the D-cache is virtually indexed, so one address per page), so the emulator
  itself must never fault there. Translated code therefore uses LDRT/STRT (user-permission accesses from
  privileged code), and each page's AP bits mirror the ARM9 software TLB's tag (fast / write-slow / slow). That
  keeps the oracle unchanged (a first touch still goes through the slow path) and lets stores go direct.
- Every other mapping must refuse user-permission accesses, or a wild guest pointer reaches the OS, devices and
  vectors. The OS runs domain 0 in manager mode with AP=3 everywhere, so this needs a private copy of the
  first-level table with AP=1, a client domain, and TTBR pointing at it.
- The handler enters through high vectors (SCTLR.V, a vector page at 0xFFFF0000 in the private table) and passes
  everything not ours to the low vectors.

## Estimate

-2.9 ms on a drawing Twinleaf frame, -1.8 ms on an idle one. Hardware TLB reach is not a constraint.

## Why it was not built

TTBR, the domain register, the V bit and an abort handler had never been exercised on the target calculator by
any program in reach; page-table edits and a data-abort handler are forbidden by the project's hard rules. The
first step, if this is ever reopened, is a read-only hardware probe of those registers, then each step behind its
own stop condition.

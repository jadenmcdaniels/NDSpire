---
id: EXP-0098
title: Comparing copies of DMA runs from frequently written pages (display-list arena recovery prototype)
status: dropped
area: geom
date: 2026-12-14
bar: no cost on the short walk
result: cost 0.0310 ms on the two-offset short-walk mean; dropped, the plain arena-recovery change kept (728a149)
source: DEVNOTES "Part 97. Reclaiming a full display-list arena"; FINDINGS Part 97
---

## Context

After a hit, the display-list cache's live recording pins its arena. If a later mesh fails to fit, every following
recording that starts with a hit can repeat the failure: the sustained walk showed misses with 48,774 of 49,152
parameter slots used. The kept fix remembers the failed admission (+4 bytes) and uses the existing reset at the next
closed run with both recordings free, before a hit can pin the arena again; the new admission rearms the source watch.

## The dropped prototype

The first version also compared copies of DMA runs whose source lies in frequently written pages, so that such runs
could still be admitted to the cache safely (instead of relying on the page watch).

## Measured

It cost 0.0310 ms on the two-offset short-walk mean, where the arena failure never occurs (the short walk never hits
it, so only cost is visible there; the sustained walk is where the recovery matters).

## Why dropped

The copy and compare are paid on every such run, while the benefit is limited to the rare arena-full case that the
plain reset already handles. Compare EXP-0067: caching DMA'd lists only works when the source pages are quiet; on
frequently written pages verifying the copy costs about what re-reading it does.

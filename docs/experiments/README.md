# Experiment log

Every speed or design experiment, kept or not, with what it measured. The point is that nobody repeats a
failed experiment without knowing it failed, and every number cited in `docs/` can be checked.

## One file per experiment

`docs/experiments/EXP-NNNN-short-slug.md`, IDs never reused. Cite an entry by its ID (`EXP-0042`) in docs and
code comments; the ID stays valid if the file is renamed.

Each file starts with this header:

```
---
id: EXP-0042
title: Software TLB in the block interpreter
status: kept        # kept | dropped | partial | measured (a measurement, nothing to keep or drop)
area: cpu           # cpu | jit | g2d | r3d | geom | spu | sched | sram | fe | host | prior
date: 2026-11-28
branch: m3/cpu2     # optional
bar: ...            # optional: acceptance criteria (beats noise band, no regressions, risk/complexity budget)
predicted: ...      # speed work: the expected gain per scene, and what it rests on (DESIGN 2.1 rows, counters)
result: ...         # one line: the measured outcome; with `predicted`, the ratio measured / predicted
---
```

then, in prose: what was asked, how it was measured (command, scenes, model settings), the numbers
(tables welcome), and why it was kept or dropped.

## Rules

- **No single-shot silver-bullet bars.** Once an emulator has been heavily optimized, wins stack in `0.3–1.5 ms` pieces.
  Use Stage 0 to size upside and locate bottlenecks—not to reject a real, exact, regression-free win solely because one
  change does not close the entire frame gap on its own. Judge keeping vs. dropping on **net gain beyond noise bands**,
  **zero regressions**, and **implementation complexity / hardware risk**.
- **Text only, small.** Each file under `docs/experiments/` is at most 256 KB (`make docs-check`). Bench tables
  and CSVs go here as text. Screenshots, captures, `.tns` logs and dumps go on a GitHub release (a `data-YYYY-MM`
  release) and are linked by URL with their sha256.
- **Paths are repository-relative.** No home directories, user names or machine-specific paths.
- **Only open sources.** Cite open-source emulators and our own measurements; do not quote or describe
  closed-source code.
- After adding or changing an entry run `python3 tools/exp_index.py` to rebuild [INDEX.md](INDEX.md);
  `make docs-check` fails when it is stale.

## Older citations

Comments and docs written before this log cite `FINDINGS Part N` and `DEVNOTES "Section"`, private notes
that are not in the repository. [INDEX.md](INDEX.md) maps each migrated section to its entry (the `source:`
header field). Code comments still cite the old sections; they move to EXP IDs as the code around them changes.

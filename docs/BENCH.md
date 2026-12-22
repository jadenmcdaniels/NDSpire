# Bench tables

One table per milestone, from `tools/speed/bench.sh LABEL` (host instructions per DS frame per scene and subsystem, model ms; see TESTING.md section 4). Model ms are comparable only within one build. The unmodified-NooDS baseline is below and in docs/BASELINE.md.

This file is a log: its sections changed their headline metric, scenes, settings and base commit over time, so two sections rarely compare. To find out how fast main is now, or to compare two commits, use the scoreboard below.

## What the bench runs: the shipped configuration

`ENGINE=core tools/speed/bench.sh LABEL` (the PR bench, the held-out check and the noise band use it too) times what the calculator runs, since 2026-12-21:

- the calculator's settings, `tools/speed/shipped.txt`: the JIT, the fast 3D renderer, the on-chip memory, one screen, sound with an adapter in, cartridge data read as the game asks for it (`rom=stream`), and every frame drawn;
- the memory timings measured on the calculator, `tools/calib/measured_timings.txt` (since 2026-12-22, `shipped-3`; the numbers before are 5 to 40% higher for the same speed: EXP-0100, EXP-0101);
- the profile-guided code `make tns` ships, linked for qemu: `make arm-pgo` (mk/arm-pgo.mk). `make arm-qemu` stays without the profile, for the unit suites.

Before that it ran the block interpreter and the exact 3D renderer without sound, unless a scene line said otherwise, so older tables below do not compare with new ones. The configuration has a name (`shipped-3`), which each table states (`engine: core/shipped-3`). The compare tools refuse two tables of different configurations. When a table's scenes differ in it, there is an `engine:` line for each configuration with its scenes, and each scene is compared only with its own. A scene line's own words win over the shipped ones, and a line with a `jit=` word gets none of them. Any other configuration has a name of its own: `core/bare` for the scene lines alone (`SHIPPED=0`, or a `jit=` word), then `+scene` (a scene line changes a setting), `+nopgo` (`PGO=0`), `+timings-HASH` (`TIMINGS=...`), `+armbin` (`CORE_ARMBIN=...`).

A module whose source no longer matches its counters is built without its profile, as in `make tns`. The table then names it (`no-profile: ...`), and the compare tools say when the two sides differ in that: part of such a change can be the lost profile.

The model leaves out the ROM page cache and the drive (the harness reads a plain file), and showing the picture and the OS (about 1.6 ms a frame), so 60 frames a second needs about 15.1 model ms.

## The scoreboard: main per commit, one frozen configuration (issue #12)

[`docs/bench/scoreboard.csv`](bench/scoreboard.csv) has one row per scene per benched commit. Every row uses the same configuration. That configuration has a name and a version, and is set in `tools/speed/scoreboard.txt`. **calc-4** is the shipped configuration above (`shipped-3`), 396 MHz, on platinum, plat-walk-long, plat-door, plat-bag, nsmb and mkds. The four Platinum scenes are the ones to bring to 60 with no frame skip. calc-1 (one frame in three drawn, no sound, other timings, no profile) calc-2 (the ROM in memory) and calc-3 (the timings before) were never benched.

```sh
. "$NSPIRE_TOOLS"                       # on a clean checkout of the main commit to bench, with the bench ROMs
tools/speed/scoreboard.sh               # bench, add the rows, print the change against the commit benched before
git add docs/bench/scoreboard.csv       # and commit the rows
python3 tools/speed/scoreboard.py show docs/bench/scoreboard.csv            # newest commit against the one before
python3 tools/speed/scoreboard.py show docs/bench/scoreboard.csv OLD NEW    # any two commits
```

Columns: `model_ms` and `model_ms_p95` are the ARM926 model's mean and 95th-percentile ms per frame. `host_insns` is host instructions per frame, and `imiss` and `dmiss` are I-cache and D-cache read misses per frame. `no_profile` names the modules built without their profile, and `show` says when two commits differ in it. `date` is the commit's time in UTC, which orders the commits. `setup` fingerprints the bench machine's qemu, toolchain and the ROMs' contents. Rows from different setups are never compared.

`scoreboard.sh` refuses a tree with changes, including untracked files under `src/`, because the rows are filed under HEAD. It also refuses any setting that would move the numbers, such as `TIMINGS`, `PGO`, `LAYOUT_SEED` or a Makefile build variant (`CPU`, `VIEWCACHE`, `R3D`, ...). `scoreboard.py` refuses a `scoreboard.txt` whose scene lines or key scripts no longer match the digest frozen with its name, and a `tools/calib/measured_timings.txt` that is not the one it was frozen with. To change the configuration, give it a new name (calc-5) and a new digest, then bench main again. Rows are compared only within one name.

Every `bench.sh` run also writes its rows as `build/bench/LABEL.csv`, in the same columns minus the commit columns. Sections below still explain the work. Link a commit's scoreboard rows rather than pasting a new table.

## The noise band: when a gain counts (issue #11)

Code placement alone moves model ms (EXP-0005: -2.5 to +2.0% for the same interpreter code), so an A/B "win" smaller
than that can be layout luck. `tools/speed/noise_band.sh [NAME...]` benches this tree's core (`ENGINE=core`), bench.sh's
scenes and the held-out ones (tools/speed/heldout.txt), linked in five orders: `LAYOUT_SEED=0` (the normal link) and 1-4 (mk/arm-qemu.mk: the same objects, shuffled with that seed;
what moves is what src/core/sram/hot_sections.ld leaves to the default script, and the cold SND objects stay last).
Per scene it writes to tools/speed/noise.txt the spread (max - min) of host/frame and of msModel over the five, in
percent of the median. `SEEDS="0 1 2 ..."` picks other layouts; measure again when the code or the ordering file
changes much. With NAMEs, the other scenes' bands are kept only if they are of the same configuration.

`tools/speed/speed_report.py --compare` (so tools/speed/heldout_check.sh), ci/bench_compare.py (the PR comment) and
tools/calib/cmp_runs.py read noise.txt and judge each scene's msModel change against its band: **faster** or
**slower** only beyond it, otherwise **noise**; a scene without a band is listed as not judged. Count a result as a win only when it is faster beyond the band; write
"within the noise band (±x%)" with the number rather than "within the layout noise". The merge check's 1% slowdown
limit (PCT) is unchanged.

The bands hold for the engine they were measured with, which noise.txt states (`# engine: core/shipped-3`: the engine and the configuration). A bench.sh table
states its own (`engine: core/shipped-3`, or `noods` for bench.sh's default, unmodified NooDS), and a run in
RUN/engine and RUN/config. The compare tools judge only when both sides are noise.txt's engine: otherwise every scene is "no band"
and the summary says why. `--engine NAME` (speed_report.py --compare, ci/bench_compare.py) names the engine of a table
from before tables stated it; heldout_check.sh and the PR bench pass the engine they benched with.

## Predicted and measured (issue #13)

Plans set targets from cost models (DESIGN.md 2.1's per-class costs, a what-if, a miss-weighted estimate). Nobody
compared those predictions with the results afterwards, so the models never improved: the ledger below shows that
the per-class model and the stage targets came in short, again and again. So for every speed change:

- **Before**: the section, or its EXP entry's `predicted:` header, states the expected gain per scene in the unit
  that will be measured (model ms, host instructions, host per guest). It also says what the number rests on: which
  DESIGN 2.1 rows, which counters, which run.
- **After**: one line in the same section, `Predicted / measured:`, gives each prediction beside its measurement and
  the ratio measured gain / predicted gain. A gain inside the noise band counts as 0.
- **A miss outside 0.8-1.25x** gets one more line naming the assumption that failed. If that assumption was a DESIGN
  2.1 cost, correct the row in the same change, with the value measured from the JIT's counters
  (`tools/cpu/jit_prof.py` for stubs and C paths, `tools/cpu/jit_dense.py` for host words by guest class,
  `tools/cpu/jit_table.py` for host per guest). The next projection then starts from measured numbers.

Ledger of the CPU predictions so far. A ratio is the measured gain over the predicted gain, or the predicted cost
over the measured cost for an absolute figure. Below 1 means the plan was too optimistic.

| change | predicted, and from what | measured | ratio | why it missed |
|---|---|---|---|---|
| M4 JIT, translated code + stubs (CPU-M3-REPORT) | 6.37 / 5.46 / 6.35 host per guest (MKDS / NSMB / Platinum), DESIGN 2.1 fast paths | 8.1 / 6.8 / 9.0 (stage-1 code, stubs counted; CPU-M4-PLAN 10) | 0.79 / 0.80 / 0.71 | no flag-dead checks, +1 TLB pointer load per access, the 1024-slot one-way lookaside still missing 13-16%; CPU-M4-PLAN 9-10 |
| M4 gate, all CPU buckets (DESIGN 2.1) | <= 8 host per guest | 23.7 / 15.3 / 38.1 (stage-1 code, memory stubs counted: accounting B of stage 2; 20.0 / 12.4 / 34.7 without them) | 0.34 / 0.52 / 0.21 | the model had no row for the dispatcher, slow I/O accesses (~115-200 each) or slice switches (60-70, not 12) |
| M4 stage 2: CPU model ms (accounting A) | 92.6 / 41.7 / 141.1 -> 45 / 22 / 70 (-47.6 / -19.7 / -71.1) | 93.5 / 41.9 / 137.7 -> 90.6 / 40.9 / 139.9 (-2.9 / -1.0 / +2.2) | 0.06 / 0.05 / -0.03 | I-misses set the cost, not instruction counts. The plan cut instructions, and I-misses moved -6% / -1% / +6% |
| M4 stage 3: CPU model ms | 95.5 / 43.3 / 145.3 -> 60 / 28 / 90 | 71.7 / 32.6 / 98.8 | 0.67 / 0.70 / 0.84 | |
| M4 stage 4: CPU model ms | 71.2 / 32.5 / 93.2 -> 52.4 / 24 / 68.6 | 62.6 / 29.6 / 73.6 | 0.46 / 0.34 / 0.80 | EXP-0009 |
| M4 stage 5: nsmb-intro CPU / I/O / irq / slices, Platinum CPU | 94.8 -> 68; 24.4 -> 12; 16.2 -> 3; 15.3 -> 9; -20% | 64.0; 7.3; 4.3; 11.7; -25% | 1.15; 1.38; 0.90; 0.57; 1.25 | slices: EXP-0010 |
| jit-dense, push / pop stubs (EXP-0089) | per-item ms from the words' share of their lines' misses | every cell faster | 0.85-1.09 (estimates 0.92-1.18x the measured gains) | |

Only EXP-0089's miss-weighted estimate landed inside 0.8-1.25x on every scene. The projection from instruction counts
alone (first row) came in 20-30% short. The stage targets were mostly short, often by half or more. On the ARM926,
I-misses decide the cost, and the per-class table did not count them. DESIGN 2.1's table now has an "as built"
column of measured costs. A projection should start from that column and then add the misses.

## M1 baseline: unmodified NooDS (tools/speed/bench.sh baseline)

Host ARM instructions per DS frame (columns as in the bench output). Games: committed run 2026-11-11, re-run (gatecheck) nsmb 50,137,721 and platinum 71,310,589, within 0.01% of 50,137,713 / 71,311,076. Homebrew rows are within 0.06% of nds-nspire table.txt.

```
scene           frms  host/frame  ms@CPI msModel   guest9  guest7   h/g  ARM9  ARM7 | interp    mem     2D  3Dgeo  3Dras    out    div   libc    DMA    SPU | other
mkds             300   117284097   764.1   675.4   192385   42883   499   17%    3% |  20.7%   1.5%  14.3%   7.5%  37.4%   2.4%   9.3%   3.8%   1.2%   1.3% |  0.5%
nsmb             300    50137713   326.7   279.5   133217   35484   297   24%    6% |  33.3%   0.8%  44.1%   2.8%   4.8%   5.7%   1.1%   3.7%   0.5%   2.8% |  0.5%
platinum         300    71311076   464.6   482.5   164996   24009   377   28%    3% |  29.3%   3.1%  12.4%   4.9%  30.1%   4.0%   8.1%   4.3%   0.7%   1.5% |  1.6%
host/frame: mean host ARM instructions per DS frame; ms@CPI: x 2.58 cycles / 396 MHz; msModel: the ARM926 cache model's cycles; guest9/7: guest instructions per frame; h/g: host per guest instruction (whole frame); ARM9/ARM7: share of host instructions inside that CPU's opcodes (split builds); then shares by function
rockwrestler     100    67303646   438.5   312.2   336647  122542   147   53%   22% |  74.6%  13.4%   5.5%   0.0%   0.0%   4.2%   0.0%   1.3%   0.0%   0.1% |  0.9%
jamclown         300    86717259   565.0   442.3    93330    1342   916    9%    0% |   9.4%   2.0%   9.2%   9.9%  45.0%   3.3%  15.5%   3.7%   1.5%   0.1% |  0.3%
delve            300    82588523   538.1   527.4   248398   50492   276   24%    5% |  30.5%   0.7%  13.9%   1.7%  29.3%   3.5%  15.2%   3.1%   0.1%   1.6% |  0.5%
spirits_ds       300    29745637   193.8   144.8    62412   15441   382   15%    4% |  21.3%   0.3%  61.1%   0.0%   0.0%   9.6%   0.0%   3.8%   0.2%   3.3% |  0.4%
speedtrap        300    24259874   158.1   122.6    47470   10418   419   15%    4% |  19.8%   0.4%  59.8%   0.0%   0.0%  11.7%   0.0%   4.6%   0.7%   2.4% |  0.6%
nmap             300    68348685   445.3   344.5    43204  144357   364    8%   16% |  23.0%   1.2%   6.7%   0.3%  47.6%   4.2%  13.5%   1.8%   0.0%   0.1% |  1.5%
minecraftds      300    46056301   300.1   304.9   264303    1242   173   44%    0% |  45.7%   1.4%  19.2%   6.6%  10.1%   6.2%   3.2%   6.2%   0.1%   0.2% |  1.0%
traffic_escape   300    53824572   350.7   333.8    73921    8123   656   12%    1% |  13.4%   2.8%  18.3%  11.3%  28.9%   5.3%  11.3%   5.8%   1.9%   0.5% |  0.5%
```

## Kernel counts (tools/bench/counts.txt, tools/bench/bench.sh)

```
# name instructions (per 256x192 frame; xform: 6,400 vertices), measured by tools/bench/bench.sh; tests/suites/kernels allows +-2%
bg4 728916
ext 317007
comp 391114
blend 666637
flat 347149
tex 838851
gour 888976
dfail 395918
xform 345651
fog 738829
edge 800299
```

WI-2 core after merge, with the Ndless toolchain on PATH (`. $NSPIRE_TOOLS`): `ENGINE=core tools/speed/bench.sh wi2` (JOBS=2).

## M1 merged core on master (5d1ba74 + bucket names), 2026-11-28: `ENGINE=core JOBS=3 tools/speed/bench.sh integ mkds nsmb platinum`

NooDS shrunk (WI-2) behind fe_api, both screens drawn, sound not kept, ROM in RAM. guest9/guest7 are 0 because the core engine has no split build. This is the baseline for the M2 work.

```
scene           frms  host/frame  ms@CPI msModel   guest9  guest7   h/g  ARM9  ARM7 |   jit9   jit7  stubs interp  sched     2d  3dras 3dpost   geom gxfifo    dma     io    spu    div   libc     fe | other
mkds             299   115590583   753.1   656.7        0       0 115590583     -     - |   0.0%   0.0%   0.0%  20.6%   0.6%  14.8%  38.0%   0.0%   7.2%   0.0%   1.4%   2.6%   1.4%   8.9%   3.6%   0.0% |  1.0%
nsmb             299    48608281   316.7   276.4        0       0 48608281     -     - |   0.0%   0.0%   0.0%  33.9%   1.1%  47.0%   5.0%   0.0%   2.6%   0.0%   0.6%   2.2%   2.9%   0.9%   3.4%   0.0% |  0.5%
platinum         299    69169396   450.6   458.6        0       0 69169396     -     - |   0.0%   0.0%   0.0%  30.2%   1.0%  13.0%  31.1%   0.0%   5.0%   0.0%   0.9%   4.6%   1.6%   8.0%   4.1%   0.0% |  0.6%
```

Busiest functions, NSMB (host instructions per frame): Gpu2D::drawExtended 8.47M, Interpreter::runCoreSingle<false,0> 5.12M, Gpu2D::drawText 4.43M, Gpu2D::drawScanline 4.38M, Gpu2D::drawBgPixel 3.87M, Interpreter::runCoreNds 2.89M, Gpu2D::drawObjects 1.56M, Spu::runSample 1.42M (full list: build/speed-arm/runs/integ/nsmb/report.txt after a run).

## M3a block interpreter (branch m3/cpu), 2026-11-28: `CPU=block ENGINE=core JOBS=3 tools/speed/bench.sh m3a-block2 mkds nsmb platinum`

The NooDS core with the M3a block interpreter (make CPU=block), same frames as NooDS (pictures match, goldens identical). guest9/guest7 from the STATS=1 PC build over the same windows (cpustats=, docs/CPU-M3-REPORT.md): MKDS 192,679 / 43,160, NSMB 133,298 / 35,607, Platinum 164,743 / 23,909 guest instructions per frame (NooDS baseline counts: 192,385 / 42,883, 133,217 / 35,484, 164,996 / 24,009).

```
scene           frms  host/frame  ms@CPI msModel   guest9  guest7   h/g  ARM9  ARM7 |   jit9   jit7  stubs interp  sched     2d  3dras 3dpost   geom gxfifo    dma     io    spu    div   libc     fe | other
mkds             299   103667556   675.4   722.2        0       0 103667556     -     - |   0.0%   0.0%   0.0%  12.1%   0.7%  16.5%  42.3%   0.0%   8.0%   0.0%   1.9%   1.8%   1.6%   9.9%   4.0%   0.0% |  1.2%
nsmb             299    39820831   259.4   305.8        0       0 39820831     -     - |   0.0%   0.0%   0.0%  20.6%   1.4%  57.4%   6.1%   0.0%   3.2%   0.0%   0.9%   1.1%   3.6%   1.1%   4.1%   0.0% |  0.6%
platinum         299    59762145   389.4   517.9        0       0 59762145     -     - |   0.0%   0.0%   0.0%  19.8%   1.2%  15.0%  36.0%   0.0%   5.7%   0.0%   1.3%   4.3%   1.8%   9.2%   4.8%   0.0% |  0.7%
```

| scene | total vs integ baseline | interp bucket (baseline) | host per guest, interp bucket | interp_run9 per ARM9 insn | interp_run7 per ARM7 insn | drivers (interp_run_nds + _single) |
|---|---|---|---|---|---|---|
| mkds | 103,667,556 vs 115,590,583 (-10.3%) | 12.54M (23.81M) | 53.2 (NooDS 101.2) | 44.9 | 56.2 | 1.00M |
| nsmb | 39,820,831 vs 48,608,281 (-18.1%) | 8.20M (16.48M) | 48.6 (NooDS 97.7) | 41.5 | 52.5 | 0.53M |
| platinum | 59,762,145 vs 69,169,396 (-13.6%) | 11.83M (20.89M) | 62.7 (NooDS 110.5) | 52.2 | 59.0 | 0.73M |

Gate "interpreter <= 60 host per guest": met on MKDS and NSMB, not on Platinum (62.7, the interp bucket includes the slow-path glue for 11.3K I/O accesses per frame, the HLE BIOS functions and the drivers).

## M2 free wins (branch m2/speed, 0bd7f38), 2026-11-28: `ENGINE=core JOBS=3 tools/speed/bench.sh LABEL mkds nsmb platinum`

Rows "top"/"bottom"/"render4": the games.txt lines with ` shown=top`, ` shown=bottom` or ` render=4` appended (SCENES=FILE). Effective display captures per frame: 0 in all three windows. Totals against the M1 baseline above: both 104.40 / 47.22 / 64.18M (-9.7 / -2.9 / -7.2%); M2 target 94 / 35 / 56.5M (MKDS / NSMB / Platinum).

```
scene           frms  host/frame  ms@CPI msModel   guest9  guest7   h/g  ARM9  ARM7 |   jit9   jit7  stubs interp  sched     2d  3dras 3dpost   geom gxfifo    dma     io    spu    div   libc     fe | other
mkds-both             299   104399500   680.2   610.5        0       0 104399500     -     - |   0.0%   0.0%   0.0%  23.2%   0.7%  16.4%  42.9%   0.0%   6.7%   0.0%   1.5%   2.9%   1.5%   1.2%   2.1%   0.0% |  1.0%
nsmb-both             299    47219573   307.6   268.2        0       0 47219573     -     - |   0.0%   0.0%   0.0%  35.5%   0.9%  48.4%   4.6%   0.0%   2.1%   0.0%   0.6%   2.2%   3.0%   0.2%   2.0%   0.0% |  0.4%
platinum-both         299    64181546   418.2   449.1        0       0 64181546     -     - |   0.0%   0.0%   0.0%  33.1%   1.2%  14.0%  36.3%   0.0%   4.9%   0.0%   0.9%   3.8%   1.7%   0.7%   2.3%   0.0% |  1.1%
mkds-top             299    93279517   607.7   553.7        0       0 93279517     -     - |   0.0%   0.0%   0.0%  25.9%   0.7%   6.9%  48.0%   0.0%   7.5%   0.0%   1.7%   3.3%   1.7%   1.3%   1.9%   0.0% |  1.1%
nsmb-top             299    38271922   249.3   220.6        0       0 38271922     -     - |   0.0%   0.0%   0.0%  43.8%   0.9%  37.6%   5.7%   0.0%   2.6%   0.0%   0.7%   2.8%   3.7%   0.3%   1.5%   0.0% |  0.5%
platinum-top         299    59913997   390.3   424.8        0       0 59913997     -     - |   0.0%   0.0%   0.0%  35.4%   1.1%   8.6%  38.9%   0.0%   5.2%   0.0%   1.0%   4.1%   1.8%   0.8%   1.9%   0.0% |  1.2%
mkds-bottom             299    51339460   334.5   319.0        0       0 51339460     -     - |   0.0%   0.0%   0.0%  47.1%   1.3%  20.8%   0.0%   0.0%  13.6%   0.0%   3.1%   5.9%   3.1%   0.6%   3.3%   0.0% |  1.1%
nsmb-bottom             299    30188068   196.7   169.3        0       0 30188068     -     - |   0.0%   0.0%   0.0%  55.5%   1.1%  28.2%   0.0%   0.0%   3.3%   0.0%   0.9%   3.5%   4.7%   0.2%   2.0%   0.0% |  0.5%
platinum-bottom         299    34917169   227.5   290.8        0       0 34917169     -     - |   0.0%   0.0%   0.0%  60.8%   1.9%  11.0%   0.0%   0.0%   9.0%   0.0%   1.7%   7.0%   3.1%   0.7%   3.2%   0.0% |  1.6%
mkds-render4             299    56083758   365.4   346.8        0       0 56083758     -     - |   0.0%   0.0%   0.0%  43.1%   1.1%   7.6%  19.7%   0.0%  12.5%   0.0%   2.8%   5.4%   2.8%   0.9%   2.7%   0.0% |  1.2%
nsmb-render4             299    27669702   180.3   158.0        0       0 27669702     -     - |   0.0%   0.0%   0.0%  60.6%   1.1%  20.5%   1.9%   0.0%   3.6%   0.0%   1.0%   3.8%   5.1%   0.3%   1.4%   0.0% |  0.5%
platinum-render4         299    44782153   291.8   334.1        0       0 44782153     -     - |   0.0%   0.0%   0.0%  47.4%   1.4%   5.0%  25.7%   0.0%   7.0%   0.0%   1.4%   5.5%   2.4%   0.8%   2.1%   0.0% |  1.4%
```

## Master c64af8a (block interpreter default + M2 free wins + sound + frontend), 2026-11-28: `ENGINE=core JOBS=3 tools/speed/bench.sh merged1 mkds nsmb platinum`

Both screens drawn, every frame drawn, sound not kept. Against the first baseline of the day (115.59 / 48.61 / 69.17M): -20.3% / -21.5% / -21.3%. The baseline for the 2D, 3D and CPU stage-2 work.

```
scene           frms  host/frame  ms@CPI msModel   guest9  guest7   h/g  ARM9  ARM7 |   jit9   jit7  stubs interp  sched     2d  3dras 3dpost   geom gxfifo    dma     io    spu    div   libc     fe | other
mkds             299    92092662   600.0   671.0        0       0 92092662     -     - |   0.0%   0.0%   0.0%  13.7%   0.8%  18.6%  48.6%   0.0%   7.6%   0.0%   2.1%   2.1%   1.8%   1.3%   2.4%   0.0% |  1.1%
nsmb             299    38161492   248.6   292.1        0       0 38161492     -     - |   0.0%   0.0%   0.0%  21.6%   1.1%  59.9%   5.7%   0.0%   2.6%   0.0%   0.9%   1.1%   3.8%   0.3%   2.5%   0.0% |  0.5%
platinum         299    54431002   354.6   502.0        0       0 54431002     -     - |   0.0%   0.0%   0.0%  21.8%   1.4%  16.5%  42.8%   0.0%   5.7%   0.0%   1.4%   3.3%   2.0%   0.8%   2.8%   0.0% |  1.3%
```


## M5 2D: g2d (branch m5/v2d, 19939ef), 2026-11-28: `ENGINE=core JOBS=3 tools/speed/bench.sh g2d_final3 mkds nsmb platinum`

The 2D renderer replaced (src/video, EXP-0035), both screens drawn, pictures identical to NooDS's (dual render: 0 differing pixels). Against the merged-core baseline above: 2D NSMB 22.85M → 2.00M, MKDS 17.11M → 2.87M, Platinum 8.99M → 1.03M per frame.

```
scene           frms  host/frame  ms@CPI msModel   guest9  guest7   h/g  ARM9  ARM7 |   jit9   jit7  stubs interp  sched     2d  3dras 3dpost   geom gxfifo    dma     io    spu    div   libc     fe | other
mkds             299   101092847   658.6   600.3        0       0 101092847     -     - |   0.0%   0.0%   0.0%  24.0%   0.7%   2.8%  43.3%   0.0%   8.2%   0.0%   1.6%   3.0%   1.6%  10.2%   3.4%   0.0% |  1.2%
nsmb             299    27373703   178.3   196.9        0       0 27373703     -     - |   0.0%   0.0%   0.0%  61.4%   1.9%   7.3%   8.8%   0.0%   4.6%   0.0%   1.0%   3.9%   5.2%   1.6%   3.4%   0.0% |  0.9%
platinum         299    60889836   396.7   417.4        0       0 60889836     -     - |   0.0%   0.0%   0.0%  35.0%   1.1%   1.7%  35.3%   0.0%   5.6%   0.0%   1.0%   5.3%   1.8%   9.1%   3.5%   0.0% |  0.6%
```

2D per frame: NSMB 1,999,375 (g2d_run4f_arm 480K, g2d_run8f_arm 480K, g2d_draw_line 234K, g2d_obj_paint 224K, g2d_bg_text 139K), MKDS 2,872,977 (g2d_bg_ext 1.27M, g2d_draw_line 615K, g2d_obj_paint 373K), Platinum 1,027,796 (g2d_run4f_arm 469K). g2d kernels: `tools/bench/g2d_bench.sh` (EXP-0036).

## Master 11acb27 (g2d merged on top of the block interpreter and the M2 wins), 2026-11-28: `ENGINE=core JOBS=3 tools/speed/bench.sh merged2 mkds nsmb platinum`

Both screens drawn, every frame drawn. Against the day's first baseline (115.59 / 48.61 / 69.17M): -33.0% / -65.8% / -33.7%. Dual render on this commit (tools/v2d_check.sh, all 15 scenes from boot): 0 differing pixels, 0 fallback lines.

```
scene           frms  host/frame  ms@CPI msModel   guest9  guest7   h/g  ARM9  ARM7 |   jit9   jit7  stubs interp  sched     2d  3dras 3dpost   geom gxfifo    dma     io    spu    div   libc     fe | other
mkds             299    77395894   504.2   621.4        0       0 77395894     -     - |   0.0%   0.0%   0.0%  16.3%   0.9%   3.7%  57.9%   0.0%   9.1%   0.0%   2.6%   2.6%   2.1%   1.6%   1.9%   0.0% |  1.3%
nsmb             299    16635790   108.4   215.8        0       0 16635790     -     - |   0.0%   0.0%   0.0%  49.5%   2.5%  12.0%  13.0%   0.0%   6.0%   0.0%   2.1%   2.7%   8.7%   0.6%   1.6%   0.1% |  1.1%
platinum         299    45870461   298.9   467.1        0       0 45870461     -     - |   0.0%   0.0%   0.0%  25.9%   1.6%   2.3%  50.8%   0.0%   6.8%   0.0%   1.7%   4.0%   2.4%   1.0%   1.9%   0.0% |  1.6%
```

## Master b1e5365: one screen and frameskip, and what the cache model says (2026-11-28)

`SCENES=build/scenes-top.txt` (games.txt lines + ` shown=top`) and `build/scenes-top4.txt` (+ ` shown=top render=4`), `ENGINE=core JOBS=3 tools/speed/bench.sh m2top|m2top4 mkds nsmb platinum`.

```
scene           frms  host/frame  ms@CPI msModel   guest9  guest7   h/g  ARM9  ARM7 |   jit9   jit7  stubs interp  sched     2d  3dras 3dpost   geom gxfifo    dma     io    spu    div   libc     fe | other
-- top screen only
mkds             299    75557893   492.3   601.5        0       0 75557893     -     - |   0.0%   0.0%   0.0%  16.7%   0.9%   1.5%  59.3%   0.0%   9.3%   0.0%   2.6%   2.7%   2.1%   1.6%   1.9%   0.0% |  1.3%
nsmb             299    15540873   101.3   200.9        0       0 15540873     -     - |   0.0%   0.0%   0.0%  53.0%   2.2%   6.4%  13.9%   0.0%   6.4%   0.0%   2.2%   2.9%   9.4%   0.7%   1.6%   0.0% |  1.2%
platinum         299    45414378   295.9   463.7        0       0 45414378     -     - |   0.0%   0.0%   0.0%  26.2%   1.5%   1.5%  51.3%   0.0%   6.9%   0.0%   1.7%   4.1%   2.4%   1.0%   1.8%   0.0% |  1.6%
-- top screen only, 1 frame in 4 drawn
mkds             299    39806051   259.3   396.7        0       0 39806051     -     - |   0.0%   0.0%   0.0%  31.7%   1.5%   0.8%  27.8%   0.0%  17.6%   0.0%   5.0%   5.0%   4.1%   1.3%   3.4%   0.0% |  1.7%
nsmb             299    13047074    85.0   161.4        0       0 13047074     -     - |   0.0%   0.0%   0.0%  63.1%   2.2%   2.1%   4.1%   0.0%   7.7%   0.0%   2.6%   3.5%  11.2%   0.6%   1.8%   0.0% |  1.2%
platinum         299    32870561   214.2   385.2        0       0 32870561     -     - |   0.0%   0.0%   0.0%  36.2%   1.9%   0.6%  35.0%   0.0%   9.5%   0.0%   2.4%   5.6%   3.3%   1.0%   2.5%   0.0% |  2.0%
```

**The cache model now disagrees with the instruction count by 2x.** NSMB, both screens (merged2): 16.64M instructions = 108 ms at CPI 2.58, but 85.5M model cycles = 215.8 ms (CPI 5.14): per frame 190,298 I-cache misses, 307,753 D-cache read misses, 619,727 store misses; the misses at 118 cycles each are about 58.8M of the 85.5M cycles. By subsystem (ms at CPI 2.58 / model ms): interp 53.8 / 114.8, 2d 13.1 / 29.6, 3draster 14.2 / 19.6, spu 9.5 / 14.0, sched 2.8 / 10.9, geom 6.6 / 10.0, io 3.0 / 7.5. Model cycles per instruction: interp_run9 4.92, interp_run7 7.42, g2d_draw_line 9.62, Gpu::scanline355 15.51 (per-line entry code that finds its data and code evicted by the CPU emulation between lines). So from here on the misses, not the instruction count, are the number to cut: the JIT (no decoded-record fetches, compact code), drawing in a batch at VBlank (DESIGN 2.3), and hot data kept small. Report both columns and the miss counts for every change.

## CPU M3b: software TLB (branch m3/cpu2 on master dd739af), 2026-11-28: `FUNCS=40 ENGINE=core JOBS=3 tools/speed/bench.sh m3b mkds nsmb platinum`

Exact mode (lockstep 0 divergences, goldens identical). Totals against master 11acb27/dd739af (77,395,894 / 16,635,790 / 45,870,461; model 621.4 / 215.8 / 467.1 ms): -1.6% / -5.0% / -1.5% instructions, -3.2% / -6.5% / -0.9% model ms. "base" is bd50072 (master c64af8a's CPU) benched in this branch's tree (build/base, git archive), same harness; m3b-tlb / m3b-dtcm are the A/B variants before the master merge and the record alignment (EXP-0002).

```
scene           frms  host/frame  ms@CPI msModel   guest9  guest7   h/g  ARM9  ARM7 |   jit9   jit7  stubs interp  sched     2d  3dras 3dpost   geom gxfifo    dma     io    spu    div   libc     fe | other
mkds             299    76164815   496.2   601.5        0       0 76164815     -     - |   0.0%   0.0%   0.0%  15.2%   1.0%   3.8%  58.6%   0.0%   9.2%   0.0%   2.7%   2.6%   2.1%   1.6%   1.9%   0.0% |  1.3%
nsmb             299    15797777   102.9   201.8        0       0 15797777     -     - |   0.0%   0.0%   0.0%  46.8%   2.7%  12.7%  13.7%   0.0%   6.3%   0.0%   2.3%   2.8%   9.2%   0.6%   1.7%   0.1% |  1.2%
platinum         299    45177848   294.3   462.8        0       0 45177848     -     - |   0.0%   0.0%   0.0%  25.1%   1.6%   2.3%  51.3%   0.0%   6.9%   0.0%   1.8%   4.0%   2.4%   1.0%   1.9%   0.0% |  1.6%
```

| scene | total | interp bucket | interp model ms (CPI-2.58 ms) | frame I / D-read misses | interp I / D-read misses | host/guest (bucket) | ARM9 loop per ARM9 insn (model CPI) | ARM7 loop per ARM7 insn (model CPI) | rest of bucket |
|---|---|---|---|---|---|---|---|---|---|
| mkds base | 92,092,662 | 12.61M | 213.3 (82.2) | 430K / 688K | 173K / 376K | 53.5 | 44.9 (6.72) | 56.2 (7.41) | 1.54M |
| nsmb base | 38,161,492 | 8.25M | 111.2 (53.7) | 169K / 332K | 81K / 188K | 48.8 | 41.5 (4.74) | 52.5 (7.21) | 0.84M |
| platinum base | 54,430,926 | 11.89M | 222.2 (77.5) | 459K / 537K | 244K / 342K | 63.0 | 52.1 (7.14) | 58.9 (8.10) | 1.89M |
| mkds m3b | 76,164,815 | 11.61M | 194.4 (75.7) | 451K / 622K | 167K / 330K | 49.2 | 38.9 (6.76) | 51.4 (7.51) | 1.91M |
| nsmb m3b | 15,797,777 | 7.42M | 100.1 (48.3) | 189K / 271K | 79K / 162K | 43.9 | 36.1 (4.70) | 47.2 (7.33) | 0.93M |
| platinum m3b | 45,177,848 | 11.35M | 213.3 (73.9) | 467K / 511K | 230K / 333K | 60.2 | 46.1 (7.29) | 53.8 (8.16) | 2.46M |
| mkds m3b-tlb | 91,101,738 | 11.57M | 207.2 (75.4) | 428K / 678K | 170K / 368K | 49.0 | 38.9 (7.29) | 51.4 (8.12) | 1.85M |
| nsmb m3b-tlb | 37,595,195 | 7.39M | 107.3 (48.2) | 165K / 328K | 77K / 187K | 43.8 | 36.1 (5.26) | 47.2 (7.66) | 0.90M |
| platinum m3b-tlb | 53,826,198 | 11.24M | 218.8 (73.2) | 440K / 554K | 222K / 358K | 59.6 | 46.3 (7.70) | 53.8 (8.61) | 2.32M |
| mkds m3b-dtcm | 91,519,546 | 11.99M | 210.5 (78.1) | 448K / 678K | 184K / 359K | 50.8 | 41.1 (7.13) | 51.4 (7.97) | 1.85M |
| nsmb m3b-dtcm | 37,812,480 | 7.61M | 107.8 (49.6) | 170K / 322K | 84K / 179K | 45.1 | 37.7 (5.08) | 47.2 (7.68) | 0.90M |
| platinum m3b-dtcm | 54,256,978 | 11.67M | 218.1 (76.0) | 455K / 542K | 231K / 340K | 61.9 | 48.9 (7.36) | 53.8 (8.48) | 2.34M |

(tools/cpu/interp_table.py: interp bucket = the interp_, an_, thumb_ and BlkGlue symbols; misses per frame from model.out.misses; "ARM9 loop per ARM9 insn" = interp_run9 / guest ARM9 instructions of docs/CPU-M3-REPORT.md, with its model cycles per instruction; "rest" = drivers, slow-path glue, decode.)

## CPU M3c-1: one driver for both CPUs (branch m3/cpu2 on master 8bd7681), 2026-11-28: `FUNCS=40 ENGINE=core JOBS=3 tools/speed/bench.sh m3c1 mkds nsmb platinum`

Exact mode (lockstep 0 divergences; the 11 runs hash alike under the driver; goldens identical). Totals against master 11acb27/dd739af: -1.8% / -6.6% / -1.6%. Per-CPU host/guest is not separable in the merged function (EXP-0003); the bucket's host per guest instruction covers both CPUs.

```
scene           frms  host/frame  ms@CPI msModel   guest9  guest7   h/g  ARM9  ARM7 |   jit9   jit7  stubs interp  sched     2d  3dras 3dpost   geom gxfifo    dma     io    spu    div   libc     fe | other
mkds             299    75973962   495.0   611.5        0       0 75973962     -     - |   0.0%   0.0%   0.0%  15.0%   1.0%   3.8%  58.7%   0.0%   9.2%   0.0%   2.7%   2.6%   2.1%   1.6%   1.9%   0.0% |  1.3%
nsmb             299    15541842   101.3   206.5        0       0 15541842     -     - |   0.0%   0.0%   0.0%  45.8%   2.8%  12.9%  13.9%   0.0%   6.4%   0.0%   2.3%   2.9%   9.3%   0.7%   1.7%   0.1% |  1.2%
platinum         299    45114228   293.9   461.1        0       0 45114228     -     - |   0.0%   0.0%   0.0%  24.9%   1.7%   2.3%  51.3%   0.0%   6.9%   0.0%   1.8%   4.0%   2.4%   1.0%   1.9%   0.0% |  1.6%
```

| mkds m3b | 76,164,815 | 11.61M | 194.4 (75.7) | 451K / 622K | 167K / 330K | 49.2 | 38.9 (6.76) | 51.4 (7.51) | 1.91M |
| nsmb m3b | 15,797,777 | 7.42M | 100.1 (48.3) | 189K / 271K | 79K / 162K | 43.9 | 36.1 (4.70) | 47.2 (7.33) | 0.93M |
| platinum m3b | 45,177,848 | 11.35M | 213.3 (73.9) | 467K / 511K | 230K / 333K | 60.2 | 46.1 (7.29) | 53.8 (8.16) | 2.46M |
| mkds m3c1 | 75,973,962 | 11.39M | 194.6 (74.2) | 461K / 646K | 162K / 339K | 48.3 | (merged) | (merged) | 11.39M |
| nsmb m3c1 | 15,541,842 | 7.15M | 102.5 (46.6) | 188K / 290K | 74K / 177K | 42.3 | (merged) | (merged) | 7.15M |
| platinum m3c1 | 45,114,228 | 11.25M | 209.4 (73.3) | 480K / 494K | 240K / 313K | 59.6 | (merged) | (merged) | 11.25M |

## CPU M3c-2: block slices (`slices=1`, quantum 128) and exact mode after the change, 2026-11-28

`FUNCS=40 ENGINE=core JOBS=3 tools/speed/bench.sh m3c2-exact mkds nsmb platinum`, then `SCENES=FILE` with the games.txt lines + ` slices=1` (`m3c2-slices`). host/guest of the slice rows divides by the exact-mode guest counts (CPU-M3-REPORT): slice mode runs about the same guest code, not measured per window. Exact mode got +0.8 / +0.7 / +1.2% instructions and +9.5 / +8.1 / +2.5% interp model ms against M3c-1 (I-misses +30K on MKDS: the 13 slice handler copies sit inside the function's hot code); see EXP-0004.

```
scene           frms  host/frame  ms@CPI msModel   guest9  guest7   h/g  ARM9  ARM7 |   jit9   jit7  stubs interp  sched     2d  3dras 3dpost   geom gxfifo    dma     io    spu    div   libc     fe | other
mkds             299    76072902   495.6   624.7        0       0 76072902     -     - |   0.0%   0.0%   0.0%  15.1%   1.0%   3.8%  58.6%   0.0%   9.2%   0.0%   2.7%   2.6%   2.1%   1.6%   1.9%   0.0% |  1.3%
nsmb             299    15596440   101.6   214.3        0       0 15596440     -     - |   0.0%   0.0%   0.0%  46.0%   2.8%  12.8%  13.9%   0.0%   6.4%   0.0%   2.3%   2.9%   9.3%   0.6%   1.7%   0.1% |  1.2%
platinum         299    45253877   294.8   465.8        0       0 45253877     -     - |   0.0%   0.0%   0.0%  25.1%   1.7%   2.3%  51.2%   0.0%   6.9%   0.0%   1.8%   4.0%   2.4%   1.0%   1.9%   0.0% |  1.6%
-- slices=1
mkds             299    71554915   466.2   587.6        0       0 71554915     -     - |   0.0%   0.0%   0.0%  13.2%   1.0%   4.0%  60.1%   0.0%   9.2%   0.0%   2.7%   2.6%   2.3%   1.6%   2.0%   0.0% |  1.3%
nsmb             299    14415244    93.9   206.5        0       0 14415244     -     - |   0.0%   0.0%   0.0%  41.7%   3.0%  13.9%  15.0%   0.0%   6.9%   0.0%   2.5%   3.1%  10.1%   0.7%   1.8%   0.1% |  1.3%
platinum         299    44244198   288.3   464.5        0       0 44244198     -     - |   0.0%   0.0%   0.0%  23.4%   1.8%   2.3%  52.4%   0.0%   7.1%   0.0%   1.8%   4.1%   2.4%   1.0%   1.9%   0.0% |  1.7%
```

| scene | total | interp bucket | interp model ms (CPI-2.58 ms) | frame I / D-read misses | interp I / D-read misses | host/guest (bucket) | ARM9 loop per ARM9 insn (model CPI) | ARM7 loop per ARM7 insn (model CPI) | rest of bucket |
|---|---|---|---|---|---|---|---|---|---|
| mkds m3c1 | 75,973,962 | 11.39M | 194.6 (74.2) | 461K / 646K | 162K / 339K | 48.3 | (merged) | (merged) | 11.39M |
| nsmb m3c1 | 15,541,842 | 7.15M | 102.5 (46.6) | 188K / 290K | 74K / 177K | 42.3 | (merged) | (merged) | 7.15M |
| platinum m3c1 | 45,114,228 | 11.25M | 209.4 (73.3) | 480K / 494K | 240K / 313K | 59.6 | (merged) | (merged) | 11.25M |
| mkds m3c2-exact | 76,072,902 | 11.48M | 213.0 (74.8) | 493K / 656K | 192K / 365K | 48.7 | (merged) | (merged) | 11.48M |
| nsmb m3c2-exact | 15,596,440 | 7.20M | 110.8 (46.9) | 202K / 300K | 87K / 190K | 42.6 | (merged) | (merged) | 7.20M |
| platinum m3c2-exact | 45,253,877 | 11.39M | 214.7 (74.2) | 506K / 484K | 259K / 311K | 60.4 | (merged) | (merged) | 11.39M |
| mkds m3c2-slices | 71,554,915 | 9.43M | 192.8 (61.4) | 452K / 627K | 166K / 347K | 40.0 | (merged) | (merged) | 9.43M |
| nsmb m3c2-slices | 14,415,244 | 6.03M | 103.3 (39.3) | 195K / 295K | 80K / 185K | 35.7 | (merged) | (merged) | 6.03M |
| platinum m3c2-slices | 44,244,198 | 10.38M | 212.6 (67.6) | 508K / 490K | 260K / 315K | 55.0 | (merged) | (merged) | 10.38M |

## SPU fast mixer (branch m6/spu on b1e5365), 2026-11-28: `ENGINE=core JOBS=3 tools/speed/bench.sh spu_after mkds nsmb platinum`

Ring off. Against the same base measured the same day (spu_before, = the Master 11acb27 table): NSMB 16,635,790 -> 15,983,380 (-3.9%), MKDS -1.0%, Platinum -1.2%; the spu bucket 1,460,480 -> 822,623 / 1,619,980 -> 909,848 / 1,084,411 -> 542,697. With `audio=1` (SCENES with audio=1 appended): 15,997,129 / 76,671,208 / 45,321,176 (before: 16,651,727 / 77,412,103 / 45,886,398). EXP-0002 has the per-sample kernel counts.

```
scene           frms  host/frame  ms@CPI msModel   guest9  guest7   h/g  ARM9  ARM7 |   jit9   jit7  stubs interp  sched     2d  3dras 3dpost   geom gxfifo    dma     io    spu    div   libc     fe | other
mkds             299    76657188   499.4   624.0        0       0 76657188     -     - |   0.0%   0.0%   0.0%  16.4%   0.9%   3.8%  58.5%   0.0%   9.1%   0.0%   2.6%   2.6%   1.2%   1.6%   1.9%   0.0% |  1.3%
nsmb             299    15983380   104.1   219.0        0       0 15983380     -     - |   0.0%   0.0%   0.0%  51.4%   2.6%  12.5%  13.5%   0.0%   6.3%   0.0%   2.1%   2.8%   5.1%   0.6%   1.7%   0.1% |  1.2%
platinum         299    45307426   295.2   465.6        0       0 45307426     -     - |   0.0%   0.0%   0.0%  26.2%   1.6%   2.3%  51.4%   0.0%   6.9%   0.0%   1.7%   4.1%   1.2%   1.0%   1.9%   0.0% |  1.6%

## M5 3D rasteriser r3d (branch m5/r3d), 2026-11-28: `ENGINE=core JOBS=3 tools/speed/bench.sh r3d-pad mkds nsmb platinum`

Baseline measured on the starting commit (master c64af8a, CPU=block) as `r3d-base`. Dual render (make pc R3D=check):
0 differing pixels over the three games from boot through these windows. 3dras: 44.79M -> 27.39M (MKDS), 2.17M ->
1.78M (NSMB), 23.32M -> 13.03M (Platinum); details and per-class costs in EXP-0035.

```
scene           frms  host/frame  ms@CPI msModel   guest9  guest7   h/g  ARM9  ARM7 |   jit9   jit7  stubs interp  sched     2d  3dras 3dpost   geom gxfifo    dma     io    spu    div   libc     fe | other
mkds (base)      299    92092662   600.0   670.9        0       0 92092662     -     - |   0.0%   0.0%   0.0%  13.7%   0.8%  18.6%  48.6%   0.0%   7.6%   0.0%   2.1%   2.1%   1.8%   1.3%   2.4%   0.0% |  1.1%
nsmb (base)      299    38161492   248.6   291.7        0       0 38161492     -     - |   0.0%   0.0%   0.0%  21.6%   1.1%  59.9%   5.7%   0.0%   2.6%   0.0%   0.9%   1.1%   3.8%   0.3%   2.5%   0.0% |  0.5%
platinum (base)  299    54431002   354.6   502.5        0       0 54431002     -     - |   0.0%   0.0%   0.0%  21.8%   1.4%  16.5%  42.8%   0.0%   5.7%   0.0%   1.4%   3.3%   2.0%   0.8%   2.8%   0.0% |  1.3%
mkds             299    73628644   479.7   658.3        0       0 73628644     -     - |   0.0%   0.0%   0.0%  17.1%   1.0%  23.2%  37.2%   0.0%   9.5%   0.0%   2.7%   2.6%   2.2%   0.4%   3.1%   0.0% |  1.0%
nsmb             299    37731183   245.8   297.1        0       0 37731183     -     - |   0.0%   0.0%   0.0%  21.8%   1.1%  60.6%   4.7%   0.0%   2.7%   0.0%   0.9%   1.1%   3.9%   0.2%   2.5%   0.0% |  0.5%
platinum         299    43818530   285.5   471.4        0       0 43818530     -     - |   0.0%   0.0%   0.0%  27.1%   1.7%  20.5%  29.7%   0.0%   7.1%   0.0%   1.8%   4.1%   2.5%   0.5%   3.5%   0.0% |  1.4%
```

## Master bc789cd (r3d and the fast SPU mixer merged), 2026-11-28: `ENGINE=core JOBS=3 tools/speed/bench.sh merged3 mkds nsmb platinum`

Both screens drawn, every frame drawn, exact mode everywhere. Dual render on this commit: R3D=check 0 differing pixels (mkds 192,244 lines, nsmb 649,091, platinum 767,008, jamclown 230,217, delve 229,824), V2D=check 0 differing pixels (mkds, nsmb, platinum from boot).

```
scene           frms  host/frame  ms@CPI msModel   guest9  guest7   h/g  ARM9  ARM7 |   jit9   jit7  stubs interp  sched     2d  3dras 3dpost   geom gxfifo    dma     io    spu    div   libc     fe | other
mkds             299    58081637   378.4   607.7        0       0 58081637     -     - |   0.0%   0.0%   0.0%  21.7%   1.2%   5.0%  47.1%   0.0%  12.1%   0.0%   3.4%   3.5%   1.6%   0.5%   2.7%   0.0% |  1.3%
nsmb             299    15537906   101.2   223.7        0       0 15537906     -     - |   0.0%   0.0%   0.0%  52.9%   2.7%  12.9%  11.4%   0.0%   6.4%   0.0%   2.2%   2.9%   5.3%   0.5%   1.7%   0.1% |  1.1%
platinum         299    34657628   225.8   434.2        0       0 34657628     -     - |   0.0%   0.0%   0.0%  34.3%   2.1%   3.0%  37.5%   0.0%   9.0%   0.0%   2.3%   5.4%   1.6%   0.7%   2.4%   0.1% |  1.8%
```

Cache model per frame (I-misses / D-read misses / model ms), against master 11acb27 before r3d and the mixer: MKDS 563,532 / 737,904 / 607.7 ms (was 621.4 ms at 77.4M instructions), NSMB 212,145 / 322,316 / 223.7 ms (was 190,298 / 307,753 / 215.8 ms at 16.6M), Platinum 473,178 / 531,417 / 434.2 ms (was 467.1 ms at 45.9M). So the exact r3d cut MKDS's instructions by 25% and its model time by 2%, and NSMB's model time rose 3.7% with 6.6% fewer instructions: more code and data competing for the 16 KB caches, drawn a line at a time between slices of CPU emulation. The instruction column is no longer evidence of speed on its own; the fast 3D mode (whole-frame batch) and the JIT are judged by model ms and misses.

## CPU stage 2 fix-up, defect 1: exact mode (branch m3/cpu3 on master 33bca11), 2026-11-28: `FUNCS=40 ENGINE=core JOBS=3 tools/speed/bench.sh c3fix3 mkds nsmb platinum`

Exact mode (lockstep 11 runs 0 divergences; LOCK=0 driver runs hash alike; goldens identical). drv_after's phase switch back to three cases (no jump table) and the dispatch / condition tables read from the CPU state instead of literal pools (EXP-0005). c3base = the merge before the fix; c3m3c1 = M3c-1's interpreter code (623b244) on the same merge.

```
scene           frms  host/frame  ms@CPI msModel   guest9  guest7   h/g  ARM9  ARM7 |   jit9   jit7  stubs interp  sched     2d  3dras 3dpost   geom gxfifo    dma     io    spu    div   libc     fe | other
mkds             299    56863529   370.5   591.3        0       0 56863529     -     - |   0.0%   0.0%   0.0%  20.0%   1.3%   5.1%  48.1%   0.0%  12.3%   0.0%   3.6%   3.5%   1.6%   0.5%   2.8%   0.0% |  1.3%
nsmb             299    14429133    94.0   208.0        0       0 14429133     -     - |   0.0%   0.0%   0.0%  49.1%   3.0%  13.8%  12.3%   0.0%   6.9%   0.0%   2.5%   3.1%   5.7%   0.5%   1.8%   0.1% |  1.2%
platinum         299    34059538   221.9   418.4        0       0 34059538     -     - |   0.0%   0.0%   0.0%  33.0%   2.2%   3.0%  38.2%   0.0%   9.2%   0.0%   2.4%   5.3%   1.6%   0.7%   2.5%   0.1% |  1.9%
```

| scene | total | interp bucket | interp model ms (CPI-2.58 ms) | frame I / D-read misses | interp I / D-read misses | host/guest (bucket) | literal-pool loads / D-misses in interp_drive |
|---|---|---|---|---|---|---|---|
| mkds c3base | 56,977,154 | 11.48M | 206.3 (74.8) | 583K / 700K | 172K / 362K | 48.7 | 401,637 / 37.3K |
| nsmb c3base | 14,511,886 | 7.20M | 105.1 (46.9) | 208K / 292K | 81K / 177K | 42.6 | 277,312 / 17.7K |
| platinum c3base | 34,185,763 | 11.39M | 209.2 (74.2) | 477K / 491K | 243K / 307K | 60.4 | 341,639 / 19.2K |
| mkds c3m3c1 | 56,906,078 | 11.41M | 198.4 (74.3) | 619K / 675K | 179K / 333K | 48.4 | 366,664 / 20.8K |
| nsmb c3m3c1 | 14,463,529 | 7.15M | 100.8 (46.6) | 210K / 280K | 81K / 164K | 42.3 | 258,275 / 10.6K |
| platinum c3m3c1 | 34,086,728 | 11.29M | 211.9 (73.5) | 488K / 500K | 249K / 312K | 59.8 | 312,090 / 19.7K |
| mkds c3fix3 | 56,863,529 | 11.37M | 193.6 (74.1) | 600K / 661K | 179K / 319K | 48.2 | 15,453 / 3.4K |
| nsmb c3fix3 | 14,429,133 | 7.12M | 102.1 (46.4) | 215K / 280K | 87K / 163K | 42.1 | 16,053 / 2.0K |
| platinum c3fix3 | 34,059,538 | 11.26M | 203.9 (73.4) | 480K / 479K | 243K / 293K | 59.7 | 8,609 / 2.7K |

Gate (M3c-1 on master 8bd7681: 194.6 / 102.5 / 209.4 ms, Platinum <= 60 host per guest): 193.6 / 102.1 / 203.9 ms, 59.7. The experiments between (c3heat, c3fix1, c3fix2) are in EXP-0005.

## CPU stage 2 fix-up, defect 2: slice mode with every check point, quantum 128 vs 512 (branch m3/cpu3), 2026-11-28

`SCENES=FILE FUNCS=40 ENGINE=core JOBS=3 tools/speed/bench.sh c3s512 mkds nsmb platinum` (games.txt lines + ` slices=1 quantum=512`; c3s128 the same with the quantum 128; c3base-s = the merge before the fix-up, quantum 128). MKDS's frames differ between the runs (the race's timing), so its totals compare less well than the bucket.

```
scene           frms  host/frame  ms@CPI msModel   guest9  guest7   h/g  ARM9  ARM7 |   jit9   jit7  stubs interp  sched     2d  3dras 3dpost   geom gxfifo    dma     io    spu    div   libc     fe | other
mkds             299    54100628   352.5   572.7        0       0 54100628     -     - |   0.0%   0.0%   0.0%  17.8%   1.4%   5.3%  49.3%   0.0%  12.7%   0.0%   3.7%   3.6%   1.6%   0.5%   2.8%   0.0% |  1.3%
nsmb             299    13293551    86.6   197.6        0       0 13293551     -     - |   0.0%   0.0%   0.0%  44.9%   3.2%  15.0%  13.3%   0.0%   7.5%   0.0%   2.7%   3.3%   6.1%   0.5%   2.0%   0.1% |  1.3%
platinum         299    33174368   216.1   418.7        0       0 33174368     -     - |   0.0%   0.0%   0.0%  31.2%   2.3%   3.1%  39.2%   0.0%   9.4%   0.0%   2.5%   5.5%   1.6%   0.7%   2.5%   0.1% |  1.9%
```

| scene | total | interp bucket | interp model ms (CPI-2.58 ms) | frame I / D-read misses | interp I / D-read misses | host/guest (bucket, exact-mode guest counts) |
|---|---|---|---|---|---|---|
| mkds c3base-s (Q128, M3c-2) | 52,845,194 | 9.42M | 187.2 (61.4) | 545K / 665K | 155K / 340K | 39.9 |
| nsmb c3base-s | 13,330,869 | 6.03M | 99.8 (39.3) | 204K / 293K | 76K / 178K | 35.7 |
| platinum c3base-s | 33,179,727 | 10.38M | 205.6 (67.6) | 487K / 484K | 247K / 304K | 55.0 |
| mkds c3s128 | 56,266,856 | 9.77M | 186.7 (63.6) | 609K / 657K | 181K / 311K | 41.4 |
| nsmb c3s128 | 13,323,077 | 6.02M | 95.3 (39.2) | 215K / 269K | 88K / 153K | 35.6 |
| platinum c3s128 | 33,197,951 | 10.41M | 207.1 (67.8) | 507K / 470K | 267K / 289K | 55.2 |
| mkds c3s512 | 54,100,628 | 9.62M | 184.2 (62.7) | 583K / 647K | 172K / 313K | 40.8 |
| nsmb c3s512 | 13,293,551 | 5.99M | 92.1 (39.0) | 211K / 263K | 84K / 147K | 35.5 |
| platinum c3s512 | 33,174,368 | 10.39M | 204.9 (67.7) | 503K / 467K | 263K / 286K | 55.1 |

## CPU stage 2 fix-up, final (branch m3/cpu3 = 441f2b6 + docs, master 67b38dd merged), 2026-11-28: `FUNCS=40 ENGINE=core JOBS=3 tools/speed/bench.sh c3final mkds nsmb platinum`, then `SCENES=` games.txt + ` slices=1` (default quantum 512) as c3final-s

```
scene           frms  host/frame  ms@CPI msModel   guest9  guest7   h/g  ARM9  ARM7 |   jit9   jit7  stubs interp  sched     2d  3dras 3dpost   geom gxfifo    dma     io    spu    div   libc     fe | other
-- exact mode
mkds             299    56863529   370.5   590.8        0       0 56863529     -     - |   0.0%   0.0%   0.0%  20.0%   1.3%   5.1%  48.1%   0.0%  12.3%   0.0%   3.6%   3.5%   1.6%   0.5%   2.8%   0.0% |  1.3%
nsmb             299    14429133    94.0   208.0        0       0 14429133     -     - |   0.0%   0.0%   0.0%  49.1%   3.0%  13.8%  12.3%   0.0%   6.9%   0.0%   2.5%   3.1%   5.7%   0.5%   1.8%   0.1% |  1.2%
platinum         299    34059538   221.9   418.8        0       0 34059538     -     - |   0.0%   0.0%   0.0%  33.0%   2.2%   3.0%  38.2%   0.0%   9.2%   0.0%   2.4%   5.3%   1.6%   0.7%   2.5%   0.1% |  1.9%
-- slices=1, quantum 512
mkds             299    54100628   352.5   570.9        0       0 54100628     -     - |   0.0%   0.0%   0.0%  17.8%   1.4%   5.3%  49.3%   0.0%  12.7%   0.0%   3.7%   3.6%   1.6%   0.5%   2.8%   0.0% |  1.3%
nsmb             299    13293551    86.6   197.5        0       0 13293551     -     - |   0.0%   0.0%   0.0%  44.9%   3.2%  15.0%  13.3%   0.0%   7.5%   0.0%   2.7%   3.3%   6.1%   0.5%   2.0%   0.1% |  1.3%
platinum         299    33174368   216.1   419.0        0       0 33174368     -     - |   0.0%   0.0%   0.0%  31.2%   2.3%   3.1%  39.2%   0.0%   9.4%   0.0%   2.5%   5.5%   1.6%   0.7%   2.5%   0.1% |  1.9%
```

| scene | total | interp bucket | interp model ms (CPI-2.58 ms) | frame I / D-read misses | interp I / D-read misses | host/guest (bucket) |
|---|---|---|---|---|---|---|
| mkds exact | 56,863,529 | 11.37M | 193.7 (74.1) | 600K / 659K | 179K / 320K | 48.2 |
| nsmb exact | 14,429,133 | 7.12M | 102.1 (46.4) | 215K / 280K | 87K / 163K | 42.1 |
| platinum exact | 34,059,538 | 11.26M | 204.5 (73.4) | 480K / 480K | 243K / 295K | 59.7 |
| mkds slices | 54,100,628 | 9.62M | 182.2 (62.7) | 583K / 642K | 172K / 307K | 40.8 |
| nsmb slices | 13,293,551 | 5.99M | 92.0 (39.0) | 211K / 263K | 84K / 147K | 35.5 |
| platinum slices | 33,174,368 | 10.39M | 205.5 (67.7) | 503K / 468K | 263K / 287K | 55.1 |

Against the merge's start (c3base exact 56,977,154 / 14,511,886 / 34,185,763, bucket 206.3 / 105.1 / 209.2 ms): -0.2 / -0.6 / -0.4% instructions, bucket model ms -6.1 / -2.9 / -2.2%. Slice-mode host/guest divides by exact mode's guest counts (CPU-M3-REPORT).

## M5 stage 2: fast 3D rasteriser r3df (branch m5/r3d2 on master 21b61bd), 2026-11-28

`SCENES=build/scenes-exact.txt|build/scenes-fast.txt ENGINE=core JOBS=3 tools/speed/bench.sh r3d2-exact|r3d2-fast2
mkds nsmb platinum` (the games.txt rows; fast: ` r3d=fast` appended). Both screens drawn, every frame drawn. The ARM
build's pictures match the PC build's in both modes. 3D raster bucket (instructions / cache-model ms per DS frame):
MKDS 27.38M / 220.9 ms -> 15.12M / 85.3 ms; NSMB 1.78M / 22.4 -> 1.12M / 12.7; Platinum 13.02M / 83.6 -> 6.20M / 35.4.
Misses per frame (whole frame) exact -> fast: MKDS I 584,497 -> 324,685, D read 656,032 -> 549,132, stores
1,119,214 -> 1,025,742; NSMB I 206,982 -> 177,869, D 268,836 -> 266,307; Platinum I 462,926 -> 399,650, D 467,976 ->
423,800. Targets (MKDS <= 4M, Platinum <= 2.5M) not reached: EXP-0021.

```
scene           frms  host/frame  ms@CPI msModel   guest9  guest7   h/g  ARM9  ARM7 |   jit9   jit7  stubs interp  sched     2d  3dras 3dpost   geom gxfifo    dma     io    spu    div   libc     fe | other
-- r3d=exact (default)
mkds             299    56844212   370.3   584.8        0       0 56844212     -     - |   0.0%   0.0%   0.0%  20.0%   1.3%   5.1%  48.1%   0.0%  12.3%   0.0%   3.6%   3.5%   1.6%   0.5%   2.8%   0.0% |  1.2%
nsmb             299    14428452    94.0   201.8        0       0 14428452     -     - |   0.0%   0.0%   0.0%  49.1%   3.0%  13.8%  12.3%   0.0%   6.9%   0.0%   2.5%   3.1%   5.7%   0.5%   1.8%   0.1% |  1.1%
platinum         299    34055915   221.9   409.6        0       0 34055915     -     - |   0.0%   0.0%   0.0%  33.0%   2.2%   3.0%  38.2%   0.0%   9.2%   0.0%   2.4%   5.3%   1.6%   0.7%   2.5%   0.1% |  1.8%
-- r3d=fast
mkds             299    44448719   289.6   436.2        0       0 44448719     -     - |   0.0%   0.0%   0.0%  25.5%   1.7%   6.5%  34.0%   0.0%  15.8%   0.0%   4.6%   4.4%   2.0%   0.7%   3.5%   0.0% |  1.3%
nsmb             299    13895725    90.5   190.9        0       0 13895725     -     - |   0.0%   0.0%   0.0%  51.0%   3.1%  14.4%   8.0%   0.0%   7.2%   0.0%   2.6%   3.2%   5.9%   0.5%   2.9%   0.1% |  1.0%
platinum         299    27293461   177.8   356.2        0       0 27293461     -     - |   0.0%   0.0%   0.0%  41.2%   2.8%   3.8%  22.7%   0.0%  11.4%   0.0%   3.0%   6.6%   2.0%   0.9%   3.3%   0.1% |  2.2%
```

## CPU M4: the JIT (branch m4/jit on master bc789cd), 2026-11-28

`FUNCS=40 SCENES=FILE ENGINE=core JOBS=3 tools/speed/bench.sh LABEL mkds nsmb platinum` (FILE = the games.txt lines + ` slices=1`
for the baseline, + ` slices=1 jit=1` for the JIT); `python3 tools/cpu/jit_table.py build/speed-arm/runs/LABEL`. The CPU
buckets: jit9 / jit7 = the translated code in the two arenas, stubs = jit_stubs.S, jitc = the JIT's C code (dispatcher,
compiler, slow paths), interp = the block interpreter and its glue (BlkGlue, HLE BIOS, CP15). Guest instructions per
frame of the slice-mode windows (PC build, the run's `insns9/insns7` at the window's two ends): MKDS 187,359 ARM9 +
41,881 ARM7, NSMB 133,273 + 35,483, Platinum 165,122 + 23,915. Host per guest = the five buckets / guest instructions.
Model ms compare within a row's build only.

| scene, run | total | jit9 | jit7 | stubs | jitc | interp | CPU sum | CPU model ms | CPU I / D misses | frame I / D misses | stale | host per guest |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| mkds, slice interpreter (m4-base-slices) | 52,845,194 | - | - | - | - | 9.42M | 9.42M | 183.8 | 154K / 330K | 545K / 653K | 0 | 41.1 |
| nsmb, slice interpreter | 13,330,868 | - | - | - | - | 6.03M | 6.03M | 99.7 | 75K / 177K | 203K / 292K | 0 | 35.7 |
| platinum, slice interpreter | 33,179,726 | - | - | - | - | 10.38M | 10.38M | 205.8 | 247K / 304K | 487K / 482K | 0 | 54.9 |
| mkds, JIT first run (m4-jit-a) | 50,132,873 | 0.59M | 0.11M | 0.38M | 3.03M | 1.36M | 5.47M | 102.8 | 182K / 83K | 621K / 421K | 0 | 23.9 |
| nsmb, JIT first run | 10,433,635 | 0.39M | 0.10M | 0.18M | 1.23M | 0.56M | 2.45M | 45.3 | 77K / 38K | 216K / 154K | 0 | 14.5 |
| platinum, JIT first run | 30,243,780 | 0.55M | 0.07M | 0.45M | 2.96M | 2.61M | 6.63M | 143.0 | 278K / 104K | 546K / 291K | 0 | 35.1 |

First run (ALU, branches, loads/stores, LDM/STM, indirect branches translated; system records through the interpreter;
256-entry lookasides): the translated code and its stubs are 1.08M / 0.67M / 1.07M instructions a frame = 4.7 / 4.0 /
5.7 host per guest; the rest is what surrounds it: MKDS per frame 6.5K + 1.5K dispatcher entries (2.4K + 0.9K slice
ends, 2.5K + 0.4K lookaside misses, 1.5K + 0.2K block exits through C), 5.4K + 3.1K slow accesses (all I/O: 115
instructions each in jit_c_mem + jit_sync_site + interp_g_write before the device's own handler, and a site-table
miss on 21% of them), 1.6K + 0.4K records through the interpreter. Top functions (MKDS): jit_step 0.93M,
jit_sync_site 0.88M, interp_g_write 0.53M, jit_c_mem 0.46M, jit_run_single 0.22M, interp_drive 0.21M.

Second run (m4-jit-b, same base, quantum 128): the system records as C cases of the JIT (jit_sys: MSR, SWP, MCR/MRC,
SWI, SPSR and user-bank forms, the HLE IRQ return), lookasides of 1024 slots, the site table carrying the pending
cycles with a 256-entry cache in front:

| scene, run | total | jit9 | jit7 | stubs | jitc | interp | CPU sum | CPU model ms | CPU I / D misses | frame I / D misses | stale | host per guest |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| mkds m4-jit-b | 48,811,064 | 0.59M | 0.11M | 0.35M | 2.40M | 1.11M | 4.56M | 89.2 | 169K / 63K | 590K / 389K | 0 | 19.9 |
| nsmb m4-jit-b | 9,924,136 | 0.39M | 0.10M | 0.17M | 1.02M | 0.43M | 2.11M | 40.2 | 74K / 30K | 208K / 143K | 0 | 12.5 |
| platinum m4-jit-b | 29,786,843 | 0.55M | 0.07M | 0.44M | 3.31M | 1.97M | 6.33M | 135.0 | 270K / 90K | 532K / 270K | 0 | 33.5 |

Per frame on MKDS (ARM9 + ARM7): records through the interpreter 1.6K + 0.4K -> 0 (C cases 1.55K + 0.4K), lookaside
misses 2.5K + 0.45K -> 1.2K + 0.2K (of them T changes 82 + 165; Platinum 1.3K misses, 713 of them T changes), site-table
misses 1.2K + 0.6K -> 0.3K + 0.3K, dispatcher entries 6.5K + 1.5K -> 5.4K + 1.3K. jit_sync_site 0.88M -> 0.43M,
jit_step 0.93M -> 0.74M, interp_drive 0.21M -> gone from the top 40.

**After the merge with the stage 2 fix-up (master 21b61bd: quantum 512, every check point an S record)**, baseline and
JIT in one build (`m4-base2`, `m4-jit-c`; guest instructions per frame of these windows: MKDS 191,097 + 42,704, NSMB
133,216 + 35,485, Platinum 165,048 + 23,914). The `m4-jit-e` rows are the M4 result (the final code: Core::globalCycles
written exactly where the interpreter writes it, EXP-0006; `m4-jit-c` is the run before that fix: its C paths were
0.14M / 0.04M / 0.26M a frame cheaper, GCC having inlined jit_mem_access into its three callers then):

| scene, run | total | jit9 | jit7 | stubs | jitc | interp | CPU sum | CPU model ms | CPU I / D misses | frame I / D misses | stale | host per guest |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| mkds, slice interpreter (m4-base2) | 54,125,736 | - | - | - | - | 9.65M | 9.65M | 180.6 | 168K / 305K | 599K / 631K | 0 | 41.3 |
| nsmb, slice interpreter | 13,306,514 | - | - | - | - | 6.00M | 6.00M | 90.2 | 79K / 144K | 208K / 259K | 0 | 35.6 |
| platinum, slice interpreter | 33,226,171 | - | - | - | - | 10.44M | 10.44M | 204.8 | 264K / 282K | 504K / 460K | 0 | 55.2 |
| mkds, JIT (m4-jit-c) | 49,867,072 | 0.60M | 0.12M | 0.34M | 2.35M | 1.13M | 4.54M | 90.7 | 172K / 65K | 609K / 393K | 0 | 19.4 |
| nsmb, JIT | 9,868,903 | 0.39M | 0.10M | 0.16M | 0.97M | 0.44M | 2.05M | 40.5 | 75K / 30K | 209K / 143K | 0 | 12.2 |
| platinum, JIT | 29,740,019 | 0.55M | 0.07M | 0.43M | 3.27M | 1.98M | 6.30M | 135.8 | 273K / 91K | 533K / 266K | 0 | 33.3 |
| **mkds, JIT, final (m4-jit-e)** | 50,004,050 | 0.60M | 0.12M | 0.34M | 2.49M | 1.13M | **4.68M** | **92.6** | 176K / 64K | 583K / 397K | 0 | **20.0** |
| **nsmb, JIT, final** | 9,901,859 | 0.39M | 0.10M | 0.16M | 1.00M | 0.44M | **2.09M** | **41.7** | 78K / 30K | 212K / 144K | 0 | **12.4** |
| **platinum, JIT, final** | 30,001,899 | 0.55M | 0.07M | 0.43M | 3.53M | 1.98M | **6.56M** | **141.1** | 283K / 94K | 539K / 273K | 0 | **34.7** |

What the cache model says, per bucket (I-misses / D-read misses a frame, model ms): MKDS jit9 62K / 3K, 22.1 ms; jit7 13K /
0K, 4.5; stubs 7K / 10K, 7.1; jitc 54K / 34K, 35.7; interp 37K / 19K, 21.2 (the io bucket beside them: 26K / 6K, 19.7).
NSMB 21K / 1K, 8.2; 10K / 0K, 3.6; 3K / 4K, 3.1; 24K / 15K, 15.6; 17K / 10K, 10.0. Platinum 67K / 3K, 23.4; 8K / 0K, 2.8;
13K / 10K, 9.1; 99K / 45K, 56.4; 85K / 34K, 44.2.
- The D side is solved (305K -> 65K misses on MKDS: no record stream any more; the translated code reads no table but
  the TLB and the lookaside). The I side is not: 168K -> 172K. One in ten translated instructions misses the I-cache
  (62K misses for 0.60M instructions on MKDS, m4-jit-c): a frame of MKDS runs through far more than 16 KB of the 571 KB of
  translated code, and the C code around it (jit_step, jit_c_mem, jit_sync_site, interp_g_write, Memory's fallbacks)
  is fetched cold on every I/O access and slice end (jitc + interp: 91K I-misses).
- Against the design's gate (<= 8 host per guest at M4): **not met**: 20.0 / 12.4 / 34.7 with everything the CPU
  buckets hold; 4.5 / 3.9 / 5.6 for the translated code and its stubs alone (jit9 + jit7 + stubs). The difference is
  the dispatcher and the C paths (EXP-0006, "Left").
- Predicted / measured: the CPU-M3-REPORT projection said 6.37 / 5.46 / 6.35 host per guest (translated code + stubs,
  DESIGN 2.1 fast paths), and stage 2 measured 8.1 / 6.8 / 9.0 with the memory stubs counted (0.79 / 0.80 / 0.71).
  The gate said <= 8 all in, and the measurement was 23.7 / 15.3 / 38.1 with the memory stubs counted (stage 2,
  accounting B; the 20.0 / 12.4 / 34.7 above leaves them in "other"). Per-class corrections: DESIGN 2.1,
  "as built" column.
- Compile cost: 13-20 blocks a frame were decoded in these windows by the interpreter (M3 report); in a window every
  block is compiled once after the state load (MKDS 3,413 + 674 blocks, 648 KB of code, 1 flush at the load);
  jit_compile and the emitter are not in the 40 busiest functions of any scene.

**Identity with the slice-mode interpreter** (merged tree; tools/cpu/jit_ident_all.sh / jit_ident_states.sh: every frame
hash with `hash=all`, the PCM hash, state files; "all" = MKDS 2,460, NSMB 3,700, Platinum 19,360 frames from boot and
the 8 homebrew ROMs, 37,720 frames in all, 22 state files):

| run | scenes | result |
|---|---|---|
| arm-qemu, JIT as it ships | all 11 | frames, PCM, states identical |
| arm-qemu, 64 KB arenas (`jitarena=64`; MKDS 3.6K, NSMB 13K-23K, Platinum 21K-23K ARM9 flushes) | 3 games + delve | identical |
| arm-qemu, lookaside off (`jitla=0`) | 3 games + delve | identical |
| arm-qemu, links off (`jitlink=0`) | 3 games + delve | identical |
| arm-qemu, states loaded at frames 500 / 1000 / 2000 (saved by the PC build's slice interpreter), 299 frames after each | 3 games | 9 of 9 identical (frames, PCM, a state at the end) |
| PC build (everything but the emitted code) | all 11 | identical |
| arm-qemu lockstep (`jitlock=1`, store log), 8 homebrew from boot + 3 bench windows | all 11 | 258.8M block comparisons, 0 diverged |

## M6 3D geometry (branch m6/geom on master d83f25e), 2026-11-28: `FUNCS=40 ENGINE=core JOBS=3 tools/speed/bench.sh geom_final mkds nsmb platinum`

Baseline geom_base = the starting commit ba5e353 (same command). Bit-identical output (GEOM=check 0 differences, goldens unchanged).

```
scene           frms  host/frame  ms@CPI msModel   guest9  guest7   h/g  ARM9  ARM7 |   jit9   jit7  stubs   jitc interp  sched     2d  3dras 3dpost   geom gxfifo    dma     io    spu    div   libc     fe | other
mkds             299    53224116   346.8   560.3        0       0 53224116     -     - |   0.0%   0.0%   0.0%   0.0%  21.3%   1.4%   5.4%  51.4%   0.0%   9.9%   0.0%   3.8%   3.7%   1.7%   0.3%   0.6%   0.0% |  0.4%
nsmb             299    13957994    90.9   199.1        0       0 13957994     -     - |   0.0%   0.0%   0.0%   0.0%  50.7%   3.1%  14.3%  12.7%   0.0%   5.4%   0.0%   2.6%   3.2%   5.9%   0.5%   0.7%   0.1% |  0.8%
platinum         299    32079027   209.0   404.6        0       0 32079027     -     - |   0.0%   0.0%   0.0%   0.0%  35.1%   2.4%   3.2%  40.5%   0.0%   7.5%   0.0%   2.5%   5.6%   1.7%   0.4%   0.5%   0.1% |  0.4%
```

| scene | frame total before -> after | model ms before -> after | geom bucket before -> after (model ms) | libc + division + other (geometry's memset/memcpy/Vertex::operator*/udiv sat here) | frame I / D-read misses before -> after |
|---|---|---|---|---|---|
| mkds | 56,845,748 -> 53,224,116 | 584.6 -> 560.3 | 7,014,232 (55.4) -> 5,288,852 (46.2) | 2,575,337 -> 680,812 | 575,927 / 662,797 -> 560,675 / 652,115 |
| nsmb | 14,429,988 -> 13,957,994 | 200.9 -> 199.1 | 1,005,760 (10.5) -> 759,073 (8.0) | 498,148 -> 274,829 | 202,360 / 269,953 -> 202,861 / 270,234 |
| platinum | 34,056,686 -> 32,079,027 | 408.5 -> 404.6 | 3,131,800 (31.4) -> 2,411,628 (27.5) | 1,700,221 -> 418,635 | 454,777 / 471,557 -> 480,292 / 462,240 |

Replay bench (tools/geombench, engine incl. helpers, per swap): MKDS 9.10M -> 5.40M (29.5 model ms replayed), NSMB
0.82M, Platinum 5.21M per swap (it swaps every other frame). MKDS per frame: 7,290 vertices submitted, 2,924 vertices
and 1,076 polygons out: 962 -> 725 geom-bucket instructions per submitted vertex. Targets (MKDS <= 2.0M, Platinum <=
1.0M) not reached: EXP-0025.

## M5 stage 3: fast 3D rasteriser r3df (branch m5/r3d3, master 7344141 merged), 2026-11-28
`SCENES=build/scenes-fast.txt|build/scenes-half.txt ENGINE=core JOBS=3 tools/speed/bench.sh s3-final|s3-final-half
mkds nsmb platinum` (games.txt + ` r3d=fast`, + ` r3dhalf=1`). Bit-identical to the oracle on the 12 scenes and to
ref_frames_fast.txt; the ARM build's pictures match the PC build's in both modes. 3D raster bucket (instructions /
cache-model ms per DS frame), stage 2 (s3-base, master ba5e353) -> each step -> final:
| | MKDS | Platinum | NSMB |
|---|---|---|---|
| stage 2 (s3-base) | 15.12M / 85.4 | 6.20M / 35.2 | 1.12M / 12.8 |
| step 1 band walker (s3-step1) | 13.70M / 78.4 | 5.40M / 30.9 | 1.24M / 12.5 |
| step 2 pass 1 + asm pass 2 + wide spans (s3-step2) | 11.23M / 73.6 | 4.84M / 30.0 | 1.25M / 13.0 |
| steps 3-6 edge marking (s3-step5) | 11.30M / 75.8 | 4.77M / 30.3 | 1.25M / 13.4 |
| final: + one-call translucent spans, asm shadow mask (s3-final, master merged) | **10.57M / 71.0** | **4.78M / 30.3** | **1.26M / 12.9** |
| half-line 3D (s3-final-half) | **6.40M / 47.5** | **2.66M / 18.6** | **0.81M / 9.2** |
| layout-scaled prototype (s3-scale, before step 2b) | 7.04M / 52.8 | 2.70M / 19.4 | 1.19M / 12.7 |
Whole frame (master 7344141): MKDS 36.38M / 423.0 ms (I 330,025, D 586,942, stores 955,935 misses per frame),
NSMB 13.60M / 198.7 ms, Platinum 23.97M / 358.6 ms; half-line: 32.22M / 398.4, 13.13M / 194.1, 21.86M / 345.7.
Targets (stage 3, full resolution): MKDS <= 8M and <= 45 ms, Platinum <= 3M and <= 18 ms: not reached; with half-line
MKDS <= 4.5M: not reached (EXP-0022).

```
-- s3-final (r3d=fast)
scene           frms  host/frame  ms@CPI msModel   guest9  guest7   h/g  ARM9  ARM7 |   jit9   jit7  stubs   jitc interp  sched     2d  3dras 3dpost   geom gxfifo    dma     io    spu    div   libc     fe | other
mkds             299    36381871   237.0   423.0        0       0 36381871     -     - |   0.0%   0.0%   0.0%   0.0%  31.2%   2.1%   7.9%  29.0%   0.0%  14.5%   0.0%   5.6%   5.4%   2.5%   0.5%   0.9%   0.1% |  0.4%
nsmb             299    13601564    88.6   198.7        0       0 13601564     -     - |   0.0%   0.0%   0.0%   0.0%  52.1%   3.2%  14.7%   9.2%   0.0%   5.6%   0.0%   2.6%   3.3%   6.0%   0.6%   2.0%   0.1% |  0.7%
platinum         299    23972536   156.2   358.6        0       0 23972536     -     - |   0.0%   0.0%   0.0%   0.0%  47.0%   3.2%   4.3%  19.9%   0.0%  10.0%   0.0%   3.4%   7.5%   2.3%   0.8%   1.0%   0.1% |  0.5%
host/frame: mean host ARM instructions per DS frame; ms@CPI: x 2.58 cycles / 396 MHz; msModel: the ARM926 cache model's cycles; guest9/7: guest instructions per frame; h/g: host per guest instruction (whole frame); ARM9/ARM7: share of host instructions inside that CPU's opcodes (split builds); then shares by function
-- s3-final-half (r3d=fast r3dhalf=1)
scene           frms  host/frame  ms@CPI msModel   guest9  guest7   h/g  ARM9  ARM7 |   jit9   jit7  stubs   jitc interp  sched     2d  3dras 3dpost   geom gxfifo    dma     io    spu    div   libc     fe | other
mkds             299    32217322   209.9   398.4        0       0 32217322     -     - |   0.0%   0.0%   0.0%   0.0%  35.2%   2.3%   8.9%  19.8%   0.0%  16.4%   0.0%   6.3%   6.1%   2.8%   0.6%   0.9%   0.1% |  0.5%
nsmb             299    13133529    85.6   194.1        0       0 13133529     -     - |   0.0%   0.0%   0.0%   0.0%  53.9%   3.3%  15.2%   6.1%   0.0%   5.8%   0.0%   2.7%   3.4%   6.2%   0.6%   1.9%   0.1% |  0.7%
platinum         299    21859449   142.4   345.7        0       0 21859449     -     - |   0.0%   0.0%   0.0%   0.0%  51.5%   3.5%   4.7%  12.1%   0.0%  11.0%   0.0%   3.7%   8.3%   2.5%   0.9%   1.1%   0.1% |  0.6%
host/frame: mean host ARM instructions per DS frame; ms@CPI: x 2.58 cycles / 396 MHz; msModel: the ARM926 cache model's cycles; guest9/7: guest instructions per frame; h/g: host per guest instruction (whole frame); ARM9/ARM7: share of host instructions inside that CPU's opcodes (split builds); then shares by function
```
## CPU M4 stage 2 (branch m4/jit2 on master d83f25e), 2026-11-28

`FUNCS=60 SCENES=build/jit/games_jit.txt ENGINE=core JOBS=3 tools/speed/bench.sh LABEL mkds nsmb platinum` (the games.txt lines
+ ` slices=1 jit=1`). Two accountings of the CPU buckets: **(A)** the stage-1 one (`tools/cpu/jit_table.py`, buckets.txt: the
memory stubs stub9_*/stub7_* are in "other"), **(B)** with them (`tools/cpu/jit_prof.py`: in stubs). Host per guest from the
guest counts of these windows (MKDS 191,097 + 42,704, NSMB 133,216 + 35,485, Platinum 165,048 + 23,914 a frame; the emulation
is unchanged, so the stage-1 STATS counts hold). Model ms compare within a row's build only; each row is its own build.

| run | scene | frame insns | frame model ms | CPU (A) insns / ms | CPU (B) insns / ms | host/guest (A) | host/guest (B) |
|---|---|---|---|---|---|---|---|
| j2-base (stage 1 as merged) | mkds | 50.01M | 482.9 | 4.70M / 93.5 | 5.54M / 105.7 | 20.1 | 23.7 |
| | nsmb | 9.89M | 149.0 | 2.07M / 41.9 | 2.58M / 47.5 | 12.3 | 15.3 |
| | platinum | 30.00M | 356.2 | 6.56M / 137.7 | 7.20M / 147.2 | 34.7 | 38.1 |
| j2-io (slow-access glue, direct I/O registers) | mkds | 49.63M | 480.9 | 4.64M / 93.6 | 5.47M / 106.0 | 19.8 | 23.4 |
| | nsmb | 9.79M | 148.1 | 2.09M / 42.5 | 2.59M / 48.4 | 12.4 | 15.4 |
| | platinum | 29.27M | 343.5 | 6.49M / 142.1 | 7.13M / 152.3 | 34.3 | 37.7 |
| j2-drv (+ slice loops in assembler, alone) | mkds | 49.48M | 478.4 | 4.49M / 93.4 | 5.32M / 106.1 | 19.2 | 22.8 |
| | nsmb | 9.75M | 148.2 | 2.05M / 42.5 | 2.56M / 48.4 | 12.2 | 15.2 |
| | platinum | 29.18M | 346.8 | 6.40M / 143.2 | 7.04M / 152.8 | 33.9 | 37.2 |
| **j2-drv2 (+ resume peek, msr cpsr_c C case, hot counters: kept, 8a80dd7)** | mkds | **49.29M** | **477.2** | 4.30M / 90.6 | **5.14M / 102.0** | 18.4 | **22.0** |
| | nsmb | **9.67M** | **144.0** | 1.97M / 40.9 | **2.48M / 46.4** | 11.7 | **14.7** |
| | platinum | **28.83M** | **339.0** | 6.05M / 139.9 | **6.69M / 149.3** | 32.0 | **35.4** |
| j2-cp (+ code-page stores direct: reverted) | mkds | 49.24M | 476.2 | 4.25M / 90.4 | 5.09M / 102.1 | 18.2 | 21.8 |
| | nsmb | 9.68M | 146.4 | 1.98M / 41.4 | 2.48M / 46.9 | 11.7 | 14.7 |
| | platinum | 28.81M | 341.3 | 6.03M / 140.8 | 6.67M / 150.3 | 31.9 | 35.3 |

The kept result (j2-drv2) by bucket, accounting (B): instructions, model ms, I / D misses a frame:

| scene | jit9 | jit7 | stubs | jitc | interp | CPU | io (Memory::) |
|---|---|---|---|---|---|---|---|
| mkds base | 0.60M, 21.7, 61K / 2.1K | 0.11M, 4.6, 13K / 0.4K | 1.18M, 19.1, 17K / 30K | 2.51M, 38.9, 63K / 33K | 1.13M, 21.4, 38K / 17K | 5.54M, 105.7, 192K / 82K | 1.94M, 19.0 |
| mkds j2-drv2 | 0.60M, 21.6, 60K / 2.2K | 0.11M, 4.5, 13K / 0.3K | 1.55M, 24.5, 25K / 34K | 2.06M, 33.7, 51K / 33K | 0.81M, 17.6, 31K / 16K | 5.14M, 102.0, 181K / 86K | 1.63M, 12.0 |
| nsmb base | 0.39M, 8.2, 21K / 0.8K | 0.10M, 3.6, 10K / 0.2K | 0.66M, 8.8, 7K / 13K | 0.99M, 17.0, 28K / 16K | 0.44M, 9.9, 18K / 9K | 2.58M, 47.5, 84K / 39K | 0.45M, 7.3 |
| nsmb j2-drv2 | 0.39M, 8.1, 21K / 0.7K | 0.10M, 3.6, 10K / 0.2K | 0.79M, 11.1, 12K / 14K | 0.88M, 15.1, 25K / 14K | 0.32M, 8.5, 16K / 8K | 2.48M, 46.4, 83K / 37K | 0.33M, 4.3 |
| platinum base | 0.55M, 23.7, 69K / 2.2K | 0.07M, 2.8, 8K / 0.2K | 1.07M, 17.9, 20K / 24K | 3.53M, 61.0, 110K / 46K | 1.98M, 41.8, 81K / 31K | 7.20M, 147.2, 288K / 103K | 1.81M, 29.0 |
| platinum j2-drv2 | 0.55M, 22.6, 65K / 2.2K | 0.06M, 2.8, 8K / 0.2K | 1.35M, 24.4, 36K / 26K | 3.36M, 60.9, 116K / 43K | 1.36M, 38.7, 81K / 29K | 6.69M, 149.3, 305K / 100K | 1.16M, 12.0 |

(stubs includes stub_run, the slice driver: 0.41M / 6.4 ms MKDS, 0.30M Platinum; it took jit_step / jit_run_* 1.05M -> 0.20M
+ jit_step_post 0.14M on MKDS.) Unchanged by stage 2: code density 14.8 / 15.3 (MKDS ARM9 / ARM7), 14.7 / 15.4 (NSMB), 16.8 /
15.2 (Platinum) host bytes per compiled record; lookaside hit rate 84.7% / 83.6% / 86.8% (JITPROF, both CPUs); the per-frame
working set (EXP-0007). Stale fetches 0 in every run.

Against the stage-2 targets: CPU model ms 45 / 22 / 70 (half of the brief's 92.6 / 41.7 / 141.1): **not reached** (A: 90.6 /
40.9 / 139.9; B: 102.0 / 46.4 / 149.3); host per guest <= 10 / 10 / 16: **not reached** (A: 18.4 / 11.7 / 32.0); I-misses down
by a third: not reached (-6% MKDS, -1% NSMB, +6% Platinum). The frame's model ms went down 1.2% / 3.4% / 4.8%, most of it in the
io bucket (Memory's layers, which the direct I/O calls skip).
Predicted / measured (CPU model ms, accounting A): -47.6 / -19.7 / -71.1 predicted, -2.9 / -1.0 / +2.2 measured from
j2-base (0.06 / 0.05 / -0.03). The plan cut instructions, but the I-misses that cost the time barely moved.

## gx1: device traffic and the scheduler (branch m6/gx1 on master 2a2cefa), 2026-11-29: `FUNCS=60 SCENES=build/bench/games_CONFIG.txt ENGINE=core JOBS=3 tools/speed/bench.sh LABEL mkds nsmb platinum`

Bit-identical to master (frames, PCM, state files; EXP-0038). Baseline: master
2a2cefa in the same configurations (notes/bench-calc-2a2cefa.md). Per DS frame: host instructions / model ms /
I-cache misses / D-cache read misses. calcjitskip = `r3d=fast slices=1 jit=1 render=100000` (JIT, nothing drawn),
calcjit = `r3d=fast slices=1 jit=1`, calc = `r3d=fast` (exact interpreter).

| config | scene | master 2a2cefa | gx1 phase 1 (1cf352c) | change |
|---|---|---|---|---|
| calcjitskip | mkds | 15,689,482 / 181.9 / 257,033 / 136,365 | 11,317,136 / 158.0 / 248,818 / 124,673 | -27.9% / -13.1% |
| calcjitskip | nsmb | 5,231,448 / 70.6 / 107,141 / 57,770 | 4,424,148 / 65.7 / 109,428 / 49,963 | -15.4% / -6.9% |
| calcjitskip | platinum | 12,585,600 / 213.9 / 396,534 / 146,287 | 10,123,947 / 189.5 / 361,250 / 131,622 | -19.6% / -11.4% |
| calcjit | mkds | 29,277,198 / 301.7 / 316,154 / 290,259 | 24,904,278 / 276.9 / 304,846 / 278,773 | -14.9% / -8.2% |
| calcjit | nsmb | 8,845,426 / 132.0 / 169,559 / 138,210 | 8,037,553 / 123.7 / 159,917 / 130,493 | -9.1% / -6.3% |
| calcjit | platinum | 18,719,983 / 277.1 / 441,144 / 220,377 | 16,257,972 / 254.4 / 409,009 / 208,043 | -13.2% / -8.2% |
| calc | mkds | 36,395,769 / 403.5 / 323,322 / 537,538 | 31,924,401 / 378.5 / 314,952 / 524,609 | -12.3% / -6.2% |
| calc | nsmb | 13,612,368 / 188.9 / 176,362 / 264,753 | 12,792,145 / 180.8 / 169,607 / 255,768 | -6.0% / -4.3% |
| calc | platinum | 23,973,095 / 349.5 / 416,557 / 425,419 | 21,504,624 / 323.5 / 383,198 / 405,742 | -10.3% / -7.4% |

Per step (calcjitskip; labels gx-base, gx-s1c, gx-s4, gx-s5b): EXP-0038.
Subsystems, MKDS calcjitskip, master -> phase 1: dma 1.97M -> 0.12M, io 0.95M+ -> 0.12M, sched 0.60M (step 4) ->
0.19M, division 0.19M -> 0.05M; geom 41.7% of the frame now (4.74M, mostly writeGxFifoRun 0.87M, runCommands and the
vertex path).

### gx1 phase 2: `gxfast=1` (default off, not exact), calcjitskip, one build: `tools/speed/bench.sh gx-p2-off` / `gx-p2-on` (scene list + ` gxfast=1`)

| scene | gxfast=0 | gxfast=1 | change |
|---|---|---|---|
| mkds | 11,372,420 / 160.3 / 253,762 / 126,236 | 10,946,723 / 145.2 / 224,666 / 112,218 | -3.7% / -9.4% |
| nsmb | 4,433,021 / 66.3 / 110,201 / 50,927 | 4,401,050 / 64.3 / 105,594 / 49,427 | -0.7% / -3.0% |
| platinum | 10,185,615 / 194.9 / 374,197 / 135,010 | 9,969,708 / 187.8 / 358,973 / 130,060 | -2.1% / -3.6% |

gxfast=0 in this build against phase 1 (1cf352c): +0.5% / +0.2% / +0.6% instructions, model ms +1.5% / +0.9% / +2.9%.
## CPU M4 stage 3 (branch m4/jit3 on master 2a2cefa), 2026-11-29

`FUNCS=60 SCENES=build/bench/games_calcjitskip.txt ENGINE=core JOBS=3 tools/speed/bench.sh LABEL mkds nsmb platinum`
(configuration calcjitskip: the games.txt lines + ` r3d=fast slices=1 jit=1 render=100000`, nothing drawn). CPU = the
buckets jit9 + jit7 + stubs (the memory stubs and stub_run included) + jitc + interp, model ms a frame (tools/cpu/jit_table.py),
their I / D misses; frame = the whole frame's model ms. Each row is its own build (model ms move with layout: rows that only
moved code by a few hundred bytes went up to 1-2 ms either way). The jitx rows switch steps 1-3 off and on in one build.
From step 6 on MKDS's window starts from another boot state (its slice timing changed; same scene).

| run (commit) | MKDS CPU | MKDS frame | NSMB CPU | NSMB frame | Platinum CPU | Platinum frame |
|---|---|---|---|---|---|---|
| j3-base (2a2cefa + review fixes) | 95.5 (164K / 81K) | 181.9 | 43.3 (73K / 36K) | 70.6 | 145.3 (286K / 105K) | 213.9 |
| j3-x0 (da20ba2, jitx=0: stage 2's paths) | 94.6 (165K / 76K) | 181.7 | 42.8 (74K / 33K) | 70.7 | 140.2 (276K / 97K) | 210.0 |
| j3-x1 step 1: per-site I/O thunks | 87.9 (159K / 69K) | 174.0 | 39.9 (70K / 30K) | 67.3 | 136.5 (273K / 98K) | 205.5 |
| j3-x3 + step 2: ARM7 code-page stores | 83.7 (155K / 65K) | 169.4 | 39.9 (70K / 30K) | 67.3 | 133.4 (269K / 94K) | 202.1 |
| j3-x7 + step 3: msr cpsr_c in the stubs | 82.4 (152K / 64K) | 168.0 | 39.3 (69K / 30K) | 66.6 | 130.6 (267K / 89K) | 199.0 |
| j3-s6 step 6: c7 MCRs keep the slice (9d01274) | 80.5 (151K / 64K) | 167.6 | 37.5 (67K / 29K) | 64.4 | 127.2 (260K / 85K) | 194.5 |
| j3-s4 step 4: LDM/STM runs to I/O (6af1002) | 79.9 (151K / 62K) | 166.0 | 37.4 (67K / 28K) | 63.9 | 127.0 (267K / 84K) | 193.7 |
| j3-s5 step 5: mode switches, SPSR forms (6b0c4c6) | 79.4 (149K / 62K) | 165.9 | 37.4 (66K / 29K) | 63.8 | 119.1 (249K / 79K) | 184.7 |
| j3-s8c step 8: lookaside (0dd58e4) | 76.7 (149K / 56K) | 163.9 | 35.2 (65K / 25K) | 61.9 | 113.7 (242K / 71K) | 179.2 |
| j3-s7 step 7: misses in assembler (ae0a9fd) | 75.0 (142K / 58K) | 161.7 | 34.3 (62K / 25K) | 60.7 | 115.1 (243K / 74K) | 181.8 |
| j3-s7b step 7: driver fields, no epoch read (abed945) | 74.9 (143K / 57K) | 162.0 | 34.3 (63K / 25K) | 60.7 | 113.9 (240K / 74K) | 181.1 |
| j3-s5b step 5: BIOS in the block cache (86ceec5) | 74.3 (142K / 57K) | 160.2 | 33.2 (60K / 24K) | 58.8 | 102.7 (213K / 66K) | 164.7 |
| j3-s5c step 5: LDM^/STM^ via the host (56d9943) | 72.6 (140K / 54K) | 157.9 | 33.1 (61K / 23K) | 58.4 | 102.3 (215K / 65K) | 164.5 |
| **j3-s5d step 5: HLE IRQ frame via the TLB (final)** | **71.7 (138K / 53K)** | **156.5** | **32.6 (60K / 22K)** | **58.0** | **98.8 (208K / 62K)** | **160.2** |
| (tried, not kept) j3-s9: hot C functions in one section | 75.4 (146K / 56K) | 160.8 | 35.4 (67K / 24K) | 61.9 | 114.7 (245K / 71K) | 180.5 |
| (step 8 intermediates) j3-s8: 2 ways, 1,024 a state | 77.4 (146K / 60K) | 163.5 | 36.7 (65K / 28K) | 63.3 | 118.4 (248K / 78K) | 184.1 |
| j3-s8b: 2 ways, 2,048 a state | 75.6 (143K / 58K) | 162.1 | 35.2 (64K / 26K) | 61.9 | 118.9 (248K / 80K) | 183.9 |

Against the brief's targets (CPU buckets with the stubs, model ms: MKDS 93 -> 60, NSMB 42 -> 28, Platinum 144 -> 90; I+D misses
in them down by a third), from j3-base: MKDS 95.5 -> 71.7 (-25%), NSMB 43.3 -> 32.6 (-25%), Platinum 145.3 -> 98.8 (-32%):
**not reached** (11.7 / 4.6 / 8.8 ms short); I+D misses 245K -> 191K (-22%), 109K -> 82K (-25%), 391K -> 270K (-31%). The whole
frame: 181.9 -> 156.5 (-14%), 70.6 -> 58.0 (-18%), 213.9 -> 160.2 (-25%). Stale fetches 0 in every run.
Predicted / measured (CPU model ms from j3-base): -35.5 / -15.3 / -55.3 predicted, -23.8 / -10.7 / -46.5 measured
(0.67 / 0.70 / 0.84).

calcjit (the same + rendering: `r3d=fast slices=1 jit=1`), final tree against master 2a2cefa's run
(notes/bench-calc-2a2cefa.md), host instructions / model ms a frame: MKDS 29.28M / 301.7 -> 27.75M / 278.0, NSMB 8.85M /
132.0 -> 8.18M / 119.1, Platinum 18.72M / 277.1 -> 16.12M / 225.3; CPU buckets with the stubs (bench j3-final-calcjit)
74.7 / 34.5 / 105.2 model ms (I / D misses 144K / 57K, 64K / 25K, 219K / 72K: rendering evicts more of the CPU's lines
than calcjitskip's 71.7 / 32.6 / 98.8).

## spu2: the SPU's channels decoded in windows (branch m6/spu2 on master e6e01cd), 2026-11-29: `FUNCS=60 SCENES=build/bench/games_CONFIG.txt ENGINE=core JOBS=3 tools/speed/bench.sh LABEL mkds nsmb platinum`

Slice mode only (calcjitskip, calcjit); frames, PCM and state files identical to master (EXP-0039). Master in the same configurations built from e6e01cd (labels spu2-base, m-calcjit, m-calc); this branch
spu2-s5 (step 2, e3f0adf), spu2-calcjit, spu2-calc. Per DS frame: host instructions / model ms / I-cache misses /
D-cache read misses. Scheduler events a frame: unchanged (547 NDS_SPU_SAMPLE; MKDS 3,568, NSMB 1,702, Platinum 3,446
in all, EXP-0038): the state files, which hold the event list, are byte-identical.

| config | scene | master e6e01cd | spu2 | change |
|---|---|---|---|---|
| calcjitskip | mkds | 11,372,420 / 160.3 / 253,762 / 126,236 | 11,256,874 / 154.0 / 248,023 / 114,412 | -1.0% / -3.9% |
| calcjitskip | nsmb | 4,433,021 / 66.3 / 110,201 / 50,927 | 4,342,605 / 63.8 / 108,186 / 46,471 | -2.0% / -3.8% |
| calcjitskip | platinum | 10,185,615 / 194.9 / 374,197 / 135,010 | 10,097,272 / 185.9 / 359,890 / 123,385 | -0.9% / -4.6% |
| calcjit | mkds | 24,934,984 / 281.5 / 313,633 / 284,129 | 24,819,057 / 273.1 / 311,408 / 263,289 | -0.5% / -3.0% |
| calcjit | nsmb | 8,021,849 / 126.5 / 167,772 / 132,509 | 7,931,036 / 119.4 / 160,000 / 119,928 | -1.1% / -5.6% |
| calcjit | platinum | 16,307,285 / 261.7 / 426,151 / 213,703 | 16,218,593 / 251.1 / 411,493 / 197,500 | -0.5% / -4.1% |
| calc (exact) | mkds | 31,957,352 / 385.8 / 330,937 / 532,453 | 31,966,790 / 386.1 / 335,945 / 529,225 | +0.03% / +0.1% |
| calc (exact) | nsmb | 12,779,426 / 184.0 / 176,657 / 260,135 | 12,785,031 / 186.0 / 180,747 / 262,635 | +0.04% / +1.1% |
| calc (exact) | platinum | 21,559,369 / 330.5 / 398,536 / 412,808 | 21,570,731 / 331.3 / 398,850 / 415,837 | +0.05% / +0.2% |

The spu bucket, calcjitskip, instructions / model ms: MKDS 857,989 / 11.43 -> 725,842 / 8.87; NSMB 820,396 / 7.72 ->
720,330 / 6.48; Platinum 539,087 / 8.98 -> 436,446 / 5.39. Exact mode runs the same mixer as master; its +3
instructions a sample are Spu::runSample's test of the window switch, the rest moved between runSample and
Core::schedule (+3.6K / +1.7K a frame in Core::schedule's own count); its model ms move with the layout (NSMB: the spu
bucket's own model ms 13.01 -> 14.65 at the same instructions, I-cache misses +4.1K). Per step: EXP-0039.

## Master bbe9a41 (gx1 + JIT stage 3 + spu2 merged), 2026-11-29: `FUNCS=60 SCENES=build/bench/games_CONFIG.txt ENGINE=core JOBS=3 tools/speed/bench.sh mm-CONFIG mkds nsmb platinum`
The three tracks were measured apart on master 2a2cefa; this is their sum on one tree. calcjitskip =
`r3d=fast slices=1 jit=1 render=100000` (nothing drawn), calcjit = both screens drawn. Before (2a2cefa, notes/bench-calc-2a2cefa.md):
nothing drawn MKDS 15.69M / 182.0 ms, NSMB 5.23M / 70.8, Platinum 12.59M / 214.1; drawn 29.28M / 301.7, 8.85M / 132.0, 18.72M / 277.1.
Now: nothing drawn **9.51M / 134.0 ms, 3.69M / 53.1, 7.49M / 136.9**; drawn **23.17M / 251.6, 7.28M / 108.2, 13.61M / 204.1**.
Gates on this tree: make test 46 suites 1,939,527 checks 0 failed; test-games 8 suites 5,121 checks 0 failed; jit_ident_all (PC, 11
scenes) 0 differences; jit_lockstep_all (arm-qemu, 11 scenes) 259M comparisons 0 diverged.
```
-- mm-calcjitskip
scene           frms  host/frame  ms@CPI msModel   guest9  guest7   h/g  ARM9  ARM7 |   jit9   jit7  stubs   jitc interp  sched     2d  3dras 3dpost   geom gxfifo    dma     io    spu    div   libc     fe | other
mkds             299     9513962    62.0   134.0        0       0 9513962     -     - |   6.8%   1.3%  15.7%   5.9%   4.1%   2.2%   0.3%   0.0%   0.0%  50.9%   0.0%   1.3%   1.2%   7.6%   0.5%   0.9%   0.1% |  1.2%
nsmb             299     3687072    24.0    53.1        0       0 3687072     -     - |  10.7%   2.7%  20.6%   9.3%   5.3%   3.5%   0.8%   0.0%   0.0%  18.6%   0.0%   2.1%   2.5%  19.3%   0.6%   1.8%   0.2% |  1.9%
platinum         299     7488720    48.8   136.9        0       0 7488720     -     - |   8.0%   1.0%  18.5%  17.9%   9.4%   2.8%   0.3%   0.0%   0.0%  29.1%   0.0%   0.4%   2.5%   5.8%   1.5%   1.1%   0.2% |  1.6%
-- mm-calcjit
scene           frms  host/frame  ms@CPI msModel   guest9  guest7   h/g  ARM9  ARM7 |   jit9   jit7  stubs   jitc interp  sched     2d  3dras 3dpost   geom gxfifo    dma     io    spu    div   libc     fe | other
mkds             299    23168031   150.9   251.6        0       0 23168031     -     - |   2.8%   0.5%   6.5%   2.4%   1.7%   1.6%  12.3%  44.7%   0.0%  21.0%   0.0%   0.5%   0.5%   3.1%   0.4%   1.2%   0.1% |  0.6%
nsmb             299     7275900    47.4   108.2        0       0 7275900     -     - |   5.5%   1.4%  10.5%   4.7%   2.7%   3.8%  27.3%  17.1%   0.0%   9.5%   0.0%   1.1%   1.3%   9.8%   0.5%   3.4%   0.3% |  1.2%
platinum         299    13610391    88.7   204.1        0       0 13610391     -     - |   4.4%   0.5%  10.2%   9.9%   5.2%   2.6%   7.6%  35.0%   0.0%  16.0%   0.0%   0.2%   1.4%   3.2%   1.3%   1.4%   0.2% |  1.0%
```
NSMB nothing drawn by subsystem (model ms): stubs 9.5, jit9 7.9, jitc 7.5, geom 7.2, spu 6.4, interp 4.5, jit7 3.2, io 2.0, sched 1.8,
dma 1.1; 90.6K I-misses (27 ms of the 53.1), 37.3K D-read misses a frame. MKDS nothing drawn: geom is 50.9% of the instructions.

## ev1: the event diet (branch m6/ev1 on master 0c56a76), 2026-11-29: `FUNCS=60 SCENES=build/bench/games_CONFIG.txt ENGINE=core JOBS=3 tools/speed/bench.sh LABEL mkds nsmb platinum`

Class E (exact: frames, PCM and state files identical to master in exact and slice+JIT mode). Per DS frame: host
instructions / model ms / I-cache misses / D-cache read misses. Baseline: master bbe9a41 (notes/bench-bbe9a41) and
ev-p0 (this branch's step 0 measurement build with the probe switch at 0: the same code as master plus two loads a
line). Model ms of the whole frame move by 1-4 ms between builds with the layout alone (the same code built twice
with a different neighbourhood: ev-e12 / ev-e12b below); the tasks' own cycles (the last column) do not.

| config | scene | master bbe9a41 | ev1 class E (e160317, ev-e12b) | ev1 final, switches off (ev-s-base) | tasks' own cycles a frame (ev-p0 -> ev-e12b) |
|---|---|---|---|---|---|
| calcjitskip | mkds | 9,513,962 / 134.0 / 219,964 / 98,228 | 9,465,855 / 133.7 / 223,447 / 94,959 | 9,520,325 / 132.4 / 220,444 / 92,772 | 3.30M -> 2.34M (-2.4 ms) |
| calcjitskip | nsmb | 3,687,072 / 53.1 / 90,577 / 37,339 | 3,638,262 / 52.8 / 91,410 / 36,466 | 3,651,463 / 52.1 / 90,726 / 34,559 | 1.85M -> 1.37M (-1.2 ms) |
| calcjitskip | platinum | 7,488,720 / 136.9 / 271,437 / 82,819 | 7,467,000 / 137.3 / 275,125 / 81,300 | 7,487,891 / 135.5 / 273,439 / 76,933 | 2.82M -> 2.33M (-1.25 ms) |
| calcjit | mkds | 23,168,031 / 251.6 / 276,003 / 248,343 | | 23,200,013 / 252.5 / 283,963 / 243,239 (ev-f-calcjit) | |
| calcjit | nsmb | 7,275,900 / 108.2 / 140,845 / 110,924 | | 7,265,513 / 107.2 / 139,456 / 108,819 | |
| calcjit | platinum | 13,610,391 / 204.1 / 325,435 / 161,771 | | 13,632,887 / 202.3 / 324,923 / 156,223 | |
| calc (exact) | mkds | 31,922,133 / 381.4 / 299,650 / 548,869 (m-calc: build/basetree) | | 31,910,617 / 374.2 / 300,899 / 525,603 (ev-f-calc) | |
| calc (exact) | nsmb | 12,750,613 / 185.4 / 165,210 / 276,115 | | 12,739,846 / 178.2 / 155,234 / 262,775 | |
| calc (exact) | platinum | 21,285,113 / 318.9 / 348,870 / 426,038 | | 21,296,035 / 315.2 / 353,345 / 410,582 | |

calcjit draws every frame: the HBlank quick path does not apply on drawn lines (and line 0 / 215 always take the full
path), so only the line ends and the SPU sample path gain there. Exact mode is not slower (-7.2 / -7.2 / -3.8 ms; the
same instructions within 0.1%; master measured in the same run with CORE_ARMBIN/CORE_PCBIN on build/basetree).

Class S, one build (ev-s-*; calcjitskip with the switch against ev-s-base; model ms; EXP-0040 has
events, pictures and sound):

| switches | MKDS | NSMB | Platinum |
|---|---|---|---|
| (off) | 132.4 | 52.1 | 135.5 |
| spuev=16 | 119.7 (race differs) | 49.1 | 131.8 |
| spuev=32 | 119.2 | 48.8 | 131.4 |
| dmanow=1 | 132.2 | 52.0 | 135.5 |
| gxfast=1 | 117.2 | 50.4 | 130.7 |
| quantum=1024 | 126.2 (race differs) | 51.9 | 135.5 |
| spuev=16 dmanow=1 | 119.4 | 49.1 | 131.8 |
| spuev=16 dmanow=1 gxfast=1 | 108.9 | 47.4 | 126.9 |
## CPU M4 stage 4 (branch m4/jit4 on master 0c56a76), 2026-11-29

`FUNCS=60 SCENES=build/bench/games_calcjitskip.txt ENGINE=core JOBS=3 tools/speed/bench.sh LABEL mkds nsmb platinum`
(calcjitskip: nothing drawn). CPU = jit9 + jit7 + stubs + jitc + interp (tools/cpu/jit_table.py), model ms a frame, their I /
D misses; frame = the whole frame's model ms. From step 1 on MKDS's window starts from another boot state (same race).
Rows tried and not kept in EXP-0009.

| run (commit) | MKDS CPU | MKDS frame | NSMB CPU | NSMB frame | Platinum CPU | Platinum frame |
|---|---|---|---|---|---|---|
| j4-base (master 0c56a76) | 71.2 (136K / 54K) | 134.0 | 32.5 (59K / 23K) | 53.1 | 93.2 (194K / 59K) | 136.8 |
| j4-s1r step 1: IME/IE/IF keep the slice (5d7f8b5) | 66.8 (131K / 48K) | 125.6 | 31.1 (57K / 21K) | 51.4 | 87.8 (185K / 53K) | 130.5 |
| j4-s1 + their stores through thunks (3d5fe68) | 65.7 (131K / 46K) | 124.4 | 30.9 (58K / 20K) | 51.2 | 82.7 (176K / 48K) | 125.3 |
| j4-s2 step 2: the event turn in stub_run (e6cb3a7) | 63.4 (125K / 45K) | 119.9 | 30.4 (56K / 21K) | 50.0 | 82.4 (177K / 47K) | 123.9 |
| j4-s3 step 3: the IRQ path (a2859ac) | 63.1 (126K / 44K) | 119.7 | 29.9 (57K / 19K) | 49.5 | 77.3 (167K / 43K) | 119.1 |
| j4-final step 4a: LDM/STM host runs (ef48f83, 795bba9) | 62.2 (123K / 44K) | 119.0 | 29.5 (55K / 20K) | 49.0 | 77.2 (165K / 44K) | 119.3 |
| **j4-s3c step 3b: STM^ with writeback (final)** | **62.6 (123K / 45K)** | **119.7** | **29.6 (55K / 20K)** | **49.1** | **73.6 (157K / 42K)** | **115.6** |

Host instructions a frame: 9.51M / 3.69M / 7.49M -> 8.74M / 3.52M / 6.66M. Against the brief's targets (CPU NSMB 32.6 -> 24,
the same proportion: MKDS 71.2 -> 52.4, Platinum 93.2 -> 68.6): **not reached**: MKDS 62.6 (-12.1%), NSMB 29.6 (-8.9%),
Platinum 73.6 (-21.0%); the whole frame 134.0 -> 119.7 (-10.7%), 53.1 -> 49.1 (-7.5%), 136.8 -> 115.6 (-15.5%). Stale
fetches 0 in every run. What stands in the way: EXP-0009.
Predicted / measured (CPU model ms): -18.8 / -8.5 / -24.6 predicted, -8.6 / -2.9 / -19.6 measured (0.46 / 0.34 / 0.80).

calcjit (`r3d=fast slices=1 jit=1`, both screens drawn), final tree (bench j4-final2-cj) against master bbe9a41's mm-calcjit,
host instructions / model ms a frame: MKDS 23.17M / 251.6 -> 22.68M / 238.7, NSMB 7.28M / 108.2 -> 7.11M / 104.3, Platinum
13.61M / 204.1 -> 12.79M / 180.6; CPU buckets 65.5 (129K / 48K) / 31.5 (59K / 22K) / 81.4 (171K / 53K).

## geom2: 3D geometry, second pass (branch m6/geom2 on master e39f9ca), 2026-11-29

`FUNCS=60 SCENES=tools/geom/geom2-ref.txt ENGINE=core JOBS=3 tools/speed/bench.sh LABEL` (EXP-0026): nsmb-intro (frames 1300-1599, no key script), mkds, nsmb, platinum (their games.txt windows), `r3d=fast shown=top
slices=1 jit=1` with `render=3` (-3: one frame in three drawn) or `render=100000` (-n: nothing drawn). Per DS frame:
whole frame host instructions / model ms / I-cache misses / D-cache read misses; the geom bucket's instructions / model ms
(tools/geom/gsum.py; Matrix::operator*, 0.67M on the intro, is in "other").

### Step 1: geometry that is never shown is not built (`geomskip=1`); g2-base = master, g2-s1 = one build, switch off and on

| run | master: frame | master: geom | step 1 off: frame | step 1 off: geom | step 1 on: frame | step 1 on: geom |
|---|---|---|---|---|---|---|
| intro-3 | 17,282,142 / 228.4 / 353K / 173K | 6,435,668 / 63.4 | 17,318,185 / 228.4 / 367K / 160K | 6,468,141 / 66.5 | 15,459,415 / 200.4 / 317K / 146K | 4,853,879 / 48.0 |
| intro-n | 12,958,754 / 188.4 / 324K / 127K | 6,435,668 / 62.9 | 12,994,668 / 188.5 / 339K / 114K | 6,468,141 / 66.1 | 10,198,707 / 146.1 / 263K / 92K | 4,042,457 / 38.2 |
| mkds-3 | 12,715,176 / 152.9 / 215K / 124K | 4,501,581 / 38.3 | 12,790,430 / 147.5 / 202K / 119K | 4,442,393 / 35.1 | 11,453,632 / 135.1 / 189K / 110K | 3,237,644 / 25.0 |
| mkds-n | 8,704,683 / 120.2 / 200K / 84K | 4,501,581 / 38.0 | 8,779,873 / 115.2 / 188K / 79K | 4,442,393 / 34.9 | 6,768,596 / 96.7 / 170K / 65K | 2,632,556 / 19.8 |
| nsmb-3 | 4,324,212 / 62.2 / 95K / 52K | 693,832 / 6.8 | 4,327,385 / 61.8 / 96K / 50K | 698,368 / 7.2 | 4,122,721 / 58.9 / 91K / 48K | 521,048 / 5.3 |
| nsmb-n | 3,482,943 / 49.3 / 85K / 33K | 693,832 / 6.8 | 3,485,988 / 48.7 / 85K / 32K | 698,368 / 7.2 | 3,175,436 / 44.3 / 77K / 29K | 431,778 / 4.3 |
| plat-3 | 10,191,758 / 147.5 / 249K / 104K | 2,194,337 / 22.8 | 10,244,086 / 138.6 / 230K / 93K | 2,057,252 / 18.4 | 9,904,848 / 134.6 / 224K / 91K | 1,798,478 / 15.9 |
| plat-n | 6,651,160 / 116.4 / 227K / 71K | 2,194,337 / 22.7 | 6,703,359 / 107.5 / 208K / 60K | 2,057,252 / 18.3 | 5,680,377 / 95.2 / 190K / 53K | 1,279,348 / 10.7 |

The switch off costs +0.2% / +0.6% / +0.1% / +0.5% instructions (the per-vertex flag test, and on MKDS / Platinum gcc no
longer inlines one of GeomDiv32::div's nine calls in the clipper: 37K -> 175K in "other"; forcing it inline lowered the
instructions and raised the replay bench's model ms, so left); model ms within the layout noise. With it: intro -12.3% /
-22.5% of the frame, MKDS -8.4% / -16.1%, NSMB -4.7% / -9.0%, Platinum -2.9% / -11.4% (30 Hz 3D: with one frame in three
drawn only one 3D frame in three is never shown).

### Step 2: the command path (exact); g2-s1 = step 1, g2-s2 = step 2, geomskip=1 unless the name has no `s`

| run | step 1: frame | step 1: geom | step 2: frame | step 2: geom |
|---|---|---|---|---|
| intro-3 (no skip) | 17,318,185 / 228.4 / 367K / 160K | 6,468,141 / 66.5 | 16,742,124 / 224.9 / 365K / 158K | 5,880,018 / 65.4 |
| intro-3s | 15,459,415 / 200.4 / 317K / 146K | 4,853,879 / 48.0 | 14,867,345 / 199.8 / 323K / 145K | 4,249,748 / 46.9 |
| intro-ns | 10,198,707 / 146.1 / 263K / 92K | 4,042,457 / 38.2 | 9,598,593 / 147.6 / 275K / 92K | 3,430,283 / 37.2 |
| mkds-3s | 11,453,632 / 135.1 / 189K / 110K | 3,237,644 / 25.0 | 11,075,919 / 133.9 / 191K / 109K | 2,858,741 / 23.8 |
| mkds-ns | 6,768,596 / 96.7 / 170K / 65K | 2,632,556 / 19.8 | 6,381,962 / 93.9 / 167K / 64K | 2,244,731 / 17.8 |
| nsmb-3s | 4,122,721 / 58.9 / 91K / 48K | 521,048 / 5.3 | 4,057,610 / 58.9 / 93K / 48K | 456,908 / 5.0 |
| nsmb-ns | 3,175,436 / 44.3 / 77K / 29K | 431,778 / 4.3 | 3,109,390 / 44.6 / 79K / 29K | 366,703 / 4.0 |
| plat-3s | 9,904,848 / 134.6 / 224K / 91K | 1,798,478 / 15.9 | 9,781,339 / 135.7 / 228K / 92K | 1,670,689 / 16.4 |
| plat-ns | 5,680,377 / 95.2 / 190K / 53K | 1,279,348 / 10.7 | 5,546,421 / 95.1 / 191K / 54K | 1,141,113 / 10.3 |

Geometry -12% to -15% instructions, its model ms -2% to -10% (plat-3s +0.5 ms); the whole frame within +-1% (I-misses
outside geometry moved with the layout).

### Step 3: matrix products (exact); g2-s3m (g2-s3: the same with the two-array FIFO ring, not kept)

Geometry with the matrix products (geom bucket + Matrix::operator*, which steps 1-2 counted as "other"; step 3's
geomMatMul is in the geom bucket), model ms; whole frame model ms: intro-3 (no skip) 73.8 -> 69.5, 224.9 -> 221.9;
intro-3s 53.0 -> 47.5, 199.8 -> 194.4; intro-ns 42.2 -> 36.0, 147.6 -> 139.8; mkds-3 36.4 -> 34.9, 148.1 -> 145.6; mkds-3s
24.5 -> 23.7, 133.9 -> 132.2; mkds-ns 18.3 -> 17.8, 93.9 -> 93.2; nsmb-3s 5.5 -> 5.0, 58.9 -> 58.3; nsmb-ns 4.4 -> 3.9,
44.6 -> 43.4; plat-3s 16.4 -> 16.0, 135.7 -> 133.8; plat-ns 10.8 -> 10.2, 95.1 -> 93.1. gxfast=1 on step 2 (same build):
intro-3s 199.8 -> 201.2, intro-ns 147.6 -> 150.7, mkds-3s 133.9 -> 130.8, mkds-ns 93.9 -> 92.8, nsmb-3s 58.9 -> 59.6,
nsmb-ns 44.6 -> 45.4, plat-3s 135.7 -> 135.5, plat-ns 95.1 -> 96.1.

### geom2 overall: master e39f9ca (no skip possible) -> each step with geomskip=1; whole frame model ms (I / D-read misses) / geometry with the matrix products, model ms (instructions)

| run | master e39f9ca | step 1 | step 2 | step 3 |
|---|---|---|---|---|
| intro-3 | 228.4 (353K / 173K) / geom 71.1 (7.11M) | 200.4 (317K / 146K) / geom 53.8 (5.29M) | 199.8 (323K / 145K) / geom 53.0 (4.69M) | 194.4 (311K / 143K) / geom 47.5 (4.41M) |
| intro-n | 188.4 (324K / 127K) / geom 70.5 (7.11M) | 146.1 (263K / 92K) / geom 42.4 (4.36M) | 147.6 (275K / 92K) / geom 42.2 (3.75M) | 139.8 (254K / 92K) / geom 36.0 (3.51M) |
| mkds-3 | 152.9 (215K / 124K) / geom 39.1 (4.56M) | 135.1 (189K / 110K) / geom 25.7 (3.28M) | 133.9 (191K / 109K) / geom 24.5 (2.90M) | 132.2 (185K / 110K) / geom 23.7 (2.87M) |
| mkds-n | 120.2 (200K / 84K) / geom 38.9 (4.56M) | 96.7 (170K / 65K) / geom 20.3 (2.66M) | 93.9 (167K / 64K) / geom 18.3 (2.28M) | 93.2 (164K / 65K) / geom 17.8 (2.26M) |
| nsmb-3 | 62.2 (95K / 52K) / geom 7.5 (0.76M) | 58.9 (91K / 48K) / geom 5.8 (0.55M) | 58.9 (93K / 48K) / geom 5.5 (0.49M) | 58.3 (90K / 48K) / geom 5.0 (0.48M) |
| nsmb-n | 49.3 (85K / 33K) / geom 7.5 (0.76M) | 44.3 (77K / 29K) / geom 4.6 (0.44M) | 44.6 (79K / 29K) / geom 4.4 (0.38M) | 43.4 (75K / 29K) / geom 3.9 (0.37M) |
| plat-3 | 147.5 (249K / 104K) / geom 22.8 (2.19M) | 134.6 (224K / 91K) / geom 15.9 (1.80M) | 135.7 (228K / 92K) / geom 16.4 (1.67M) | 133.8 (222K / 92K) / geom 16.0 (1.68M) |
| plat-n | 116.4 (227K / 71K) / geom 23.3 (2.22M) | 95.2 (190K / 53K) / geom 11.2 (1.30M) | 95.1 (191K / 54K) / geom 10.8 (1.16M) | 93.1 (184K / 54K) / geom 10.2 (1.15M) |

### geom2 merged with master cd9a998 (the logger, the USB drive; FE_API 6 wired into the frontend): g2-s3m = step 3 before the merge, g2-m1 = the merged tree (14447ee; the core the same at 5aa7921), geomskip=1 unless the name has no `s`

Whole frame host instructions / model ms / I-misses / D-read misses; geometry (geom bucket, geomMatMul in it) instructions /
model ms. The scenes started 20 s apart (build/snap/m1/build/bench/run_m1.sh: bench.sh's scenes race on build/pc/app/.sound).

| run | step 3: frame | step 3: geom | merged: frame | merged: geom |
|---|---|---|---|---|
| intro-3s | 14,609,068 / 194.4 / 311K / 143K | 4,411,037 / 47.5 | 14,695,399 / 203.5 / 333K / 149K | 4,482,579 / 52.3 |
| intro-ns | 9,375,785 / 139.8 / 254K / 92K | 3,508,506 / 36.0 | 9,448,385 / 148.5 / 276K / 97K | 3,576,077 / 40.7 |
| mkds-3s | 11,057,849 / 132.2 / 185K / 110K | 2,873,923 / 23.7 | 11,110,512 / 135.3 / 194K / 110K | 2,916,534 / 24.7 |
| mkds-ns | 6,369,128 / 93.2 / 164K / 65K | 2,256,678 / 17.8 | 6,409,199 / 95.4 / 170K / 66K | 2,296,232 / 19.0 |
| nsmb-3s | 4,051,154 / 58.3 / 90K / 48K | 476,323 / 5.0 | 4,066,966 / 59.0 / 92K / 48K | 484,477 / 5.6 |
| nsmb-ns | 3,107,739 / 43.4 / 75K / 29K | 374,633 / 3.9 | 3,113,232 / 44.5 / 79K / 29K | 382,229 / 4.5 |
| plat-3s | 9,763,306 / 133.8 / 222K / 92K | 1,675,682 / 16.0 | 9,810,381 / 136.5 / 230K / 92K | 1,709,742 / 16.5 |
| plat-ns | 5,533,895 / 93.1 / 184K / 54K | 1,149,236 / 10.2 | 5,571,045 / 97.5 / 197K / 55K | 1,183,119 / 11.1 |
| intro-3 | 16,413,286 / 221.9 / 363K / 155K | 6,206,552 / 69.5 | 16,507,448 / 230.8 / 386K / 161K | 6,285,989 / 74.3 |
| mkds-3 | 12,401,986 / 145.6 / 201K / 119K | 4,102,876 / 34.9 | 12,460,670 / 148.2 / 208K / 118K | 4,151,572 / 35.7 |

The same eight scenes against master cd9a998 itself (no geom2; build/snap/master, run the same way) and e39f9ca (the
branch point): host instructions / model ms per frame; geometry (geom bucket + Matrix::operator*) instructions / model
ms. master's logger hooks cost geometry 0.01-0.11M instructions a frame against e39f9ca (prof_count and a PROF_SCOPE
per GXFIFO write); the merged tree pays them too (writeGxFifo 155,777 -> 199,139 instructions a frame on intro-ns).

| scene | e39f9ca (before geom2) | master cd9a998 | merged, skip on | frame ms vs master | geom ms vs master |
|---|---|---|---|---|---|
| intro-3 | 17,282,142 / 228.4 ms; geom 7.11M / 71.1 ms | 17,396,334 / 238.4 ms; geom 7.22M / 77.9 ms | 14,695,399 / 203.5 ms; geom 4.48M / 52.3 ms | -14.6% | -32.9% |
| intro-n | 12,958,754 / 188.4 ms; geom 7.11M / 70.5 ms | 13,071,406 / 198.7 ms; geom 7.22M / 77.4 ms | 9,448,385 / 148.5 ms; geom 3.58M / 40.7 ms | -25.3% | -47.4% |
| mkds-3 | 12,715,176 / 152.9 ms; geom 4.56M / 39.1 ms | 12,797,023 / 151.2 ms; geom 4.62M / 38.6 ms | 11,110,512 / 135.3 ms; geom 2.92M / 24.7 ms | -10.5% | -36.1% |
| mkds-n | 8,704,683 / 120.2 ms; geom 4.56M / 38.9 ms | 8,785,133 / 118.9 ms; geom 4.62M / 38.4 ms | 6,409,199 / 95.4 ms; geom 2.30M / 19.0 ms | -19.8% | -50.6% |
| nsmb-3 | 4,324,212 / 62.2 ms; geom 0.76M / 7.5 ms | 4,338,034 / 62.9 ms; geom 0.77M / 8.2 ms | 4,066,966 / 59.0 ms; geom 0.48M / 5.6 ms | -6.2% | -31.9% |
| nsmb-n | 3,482,943 / 49.3 ms; geom 0.76M / 7.5 ms | 3,495,225 / 49.7 ms; geom 0.77M / 8.2 ms | 3,113,232 / 44.5 ms; geom 0.38M / 4.5 ms | -10.5% | -44.8% |
| plat-3 | 10,191,758 / 147.5 ms; geom 2.19M / 22.8 ms | 10,253,327 / 148.0 ms; geom 2.23M / 22.2 ms | 9,810,381 / 136.5 ms; geom 1.71M / 16.5 ms | -7.8% | -25.6% |
| plat-n | 6,651,160 / 116.4 ms; geom 2.22M / 23.3 ms | 6,711,189 / 116.9 ms; geom 2.25M / 22.7 ms | 5,571,045 / 97.5 ms; geom 1.18M / 11.1 ms | -16.6% | -51.3% |
## M7 on-chip SRAM, level 1 (branch m7/sram1 on master 3d3dca9), 2026-11-29

`FUNCS=60 SCENES=build/bench/games_CONFIG.txt ENGINE=core JOBS=3 tools/speed/bench.sh LABEL mkds nsmb platinum`; sram=1:
the scene lists with ` sram=1` (build/bench/games_calcjitskip_sram1.txt, games_calcjit_sram1.txt). Host instructions do not
change with the switch (same code, same path); misses a frame do not either (same addresses): only the fills' cost.
Model ms a frame (I-cache / D-cache read misses a frame):

| run | MKDS | NSMB | Platinum |
|---|---|---|---|
| calcjitskip master 3d3dca9 (s1-base) | 119.9 (199.6K / 83.4K) | 49.2 (84.7K / 33.2K) | 116.2 (226.7K / 70.3K) |
| calcjitskip, the hot stretch in .text, sram=0 (s4-off) | 118.3 (194.2K / 83.7K) | 48.2 (81.7K / 33.0K) | 113.6 (218.7K / 69.3K) |
| **calcjitskip, sram=1 (s4-on)** | **99.0** | **40.3** | **84.8** |
| calcjit, sram=0 (s4-doff) | 236.5 (250.7K / 231.6K) | 103.3 (131.6K / 106.3K) | 179.6 (271.9K / 144.8K) |
| **calcjit, sram=1 (s4-don)** | **214.9** | **93.4** | **147.5** |

Final tree 20c7db7. Host instructions a frame (calcjitskip): 8.71M / 3.48M / 6.65M (master 8.70M / 3.48M / 6.65M); calcjit
22.67M / 7.09M / 12.79M. Stale fetches 0; every run's pictures match the PC build's. The mixes measured on the
way (sramplan=): EXP-0051; the ranking that chose the pages: EXP-0051.

### After the hardware review (m7/sram1 fe6b522 on master e907a40), 2026-11-29
Same commands (JOBS=2); master e907a40 benched from its own build (`CORE_ARMBIN` / `CORE_PCBIN` of a snapshot of the
commit). Model ms a frame, **model without TLB** (review-sram1 finding 7: the coarse tables' TLB cost is not in the
model; the tile's TEST value measures it on the calculator); host instructions a frame; I / D-read misses a frame.

| run | MKDS | NSMB | Platinum |
|---|---|---|---|
| calcjitskip master e907a40 (s5-master) | 8,785,010 / 119.1 (194.0K / 85.1K) | 3,495,125 / 49.8 (85.8K / 33.9K) | 6,710,016 / 116.0 (225.3K / 70.2K) |
| calcjitskip sram=0 (s5-off) | 8,788,494 / 118.9 (195.9K / 82.9K) | 3,491,703 / 48.4 (82.7K / 32.5K) | 6,705,835 / 113.4 (219.3K / 67.9K) |
| **calcjitskip sram=1 (s5-on)** | **99.1** | **40.2** | **84.4** |
| calcjit sram=0 (s5-doff) | 22,752,838 / 237.9 | 7,112,085 / 104.4 | 12,855,730 / 180.5 |
| **calcjit sram=1 (s5-don)** | **216.0** | **94.2** | **148.0** |

sram=0 against master: instructions +0.04% / -0.10% / -0.06% (noise); the model's -0.2 / -1.4 / -2.6 ms are the hot
stretch's place in .text. sram=1 against master: -20.0 / -9.6 / -31.6 ms (calcjitskip), the same split as before the
review: the hot stretch's 7 pages mapped once per program start, the ARM9 arena's 2 pages at each open. Stale fetches 0.

### Second review pass and master cd9a998 merged (m7/sram1 0c1c9da), 2026-11-29
`SCENES=build/bench/games_calcjitskip[_sram1].txt ENGINE=core JOBS=3 tools/speed/bench.sh s6-off|s6-on mkds nsmb
platinum` (Platinum's s6-on rerun alone: a parallel make race on build_id.h.new). Host instructions a frame / model ms
a frame, **model without TLB**.

| run | MKDS | NSMB | Platinum |
|---|---|---|---|
| calcjitskip sram=0 (s6-off) | 8,788,617 / 118.3 | 3,491,803 / 48.5 | 6,707,008 / 115.1 |
| **calcjitskip sram=1 (s6-on)** | 8,788,617 / **98.7** | 3,491,803 / **40.3** | 6,707,008 / **86.2** |

Against s5-off/s5-on (before the pass, on master e907a40): instructions +0.001% / +0.003% / +0.02% (the merge's core
side is FE_API 5's stream forms, not run in a frame); sram=1 saves 19.6 / 8.2 / 28.9 ms a frame (before: 19.8 / 8.2 /
29.0). The pass's changes run only when a mapping is made or undone.

## spu3: the SPU without a sound device (branch m6/spu3 on master cd9a998), 2026-11-29: calc_speed runs 30 s apart (build/bench/spu3.txt, spu3-s1.txt, spu3-s2.txt: mkds, nsmb, platinum, nsmb-intro with `r3d=fast shown=top render=3 slices=1 jit=1` [+ ` spusilent=N`], FUNCS=60 ENGINE=core)

Per DS frame: host instructions / model ms / I-cache misses / D-cache read misses; the spu bucket's instructions / model ms.
Master measured from build/basetree (cd9a998); off / s1 / s2 are one build (be88a97). The switch is default off; off is
master's code (frames, PCM and states identical).

| scene | master cd9a998 | spu3 off | spusilent=1 | spusilent=2 (slice timing differs) |
|---|---|---|---|---|
| mkds | 12,797,023 / 151.7 / 207,540 / 126,169; spu 758,404 / 8.17 | 12,797,384 / 150.1 / 212,069 / 117,877; spu 759,677 / 8.04 | 12,240,575 / 141.8 / 196,810 / 111,424; spu 14,983 / 0.64 | 12,367,008 / 144.6 / 203,286 / 112,905; spu 3,658 / 0.13 |
| nsmb | 4,338,034 / 63.1 / 96,706 / 52,811; spu 696,609 / 6.26 | 4,338,793 / 62.2 / 97,253 / 50,002; spu 698,066 / 6.15 | 3,648,503 / 53.9 / 85,075 / 42,696; spu 19,853 / 0.46 | 3,556,438 / 52.8 / 83,560 / 41,963; spu 8,844 / 0.17 |
| platinum | 10,253,327 / 148.2 / 249,594 / 104,148; spu 439,416 / 4.75 | 10,261,053 / 146.9 / 249,370 / 100,939; spu 440,753 / 4.86 | 9,831,862 / 140.3 / 239,684 / 93,995; spu 15,907 / 0.79 | 9,734,628 / 138.4 / 236,717 / 92,224; spu 4,737 / 0.15 |
| nsmb-intro | 17,396,334 / 238.7 / 381,816 / 176,535; spu 912,627 / 9.67 | 17,400,977 / 232.0 / 374,631 / 163,666; spu 914,048 / 9.49 | 16,493,467 / 217.5 / 348,981 / 151,708; spu 17,703 / 0.86 | 16,378,294 / 218.0 / 352,996 / 151,112; spu 6,494 / 0.20 |

MKDS's race differs with the switch on (mode 1: the capture effect's timing; mode 2 also the events), so its GPU3D
work differs (mode 2: 2,111 geometry events a frame against 1,966 off). EXP-0041.

### spu3 after the merge of master 863c637 (4270d4e, FE_API 7; the same four scenes, one build: off / NDS_OPT_SPU_SILENT)

| scene | off | silent (spusilent=1 = the flag) |
|---|---|---|
| mkds | 12,465,199 / 145.7 / 197,211 / 120,891; spu 759,677 / 7.88 | 11,893,803 / 138.5 / 185,445 / 114,673; spu 14,983 / 0.68 |
| nsmb | 4,266,275 / 60.9 / 93,734 / 49,802; spu 698,066 / 5.90 | 3,576,625 / 53.2 / 81,484 / 44,268; spu 19,853 / 0.45 |
| platinum | 10,148,352 / 140.2 / 226,028 / 102,088; spu 440,753 / 4.86 | 9,719,161 / 133.2 / 216,003 / 94,050; spu 15,907 / 0.82 |
| nsmb-intro | 16,495,343 / 218.8 / 340,981 / 164,023; spu 914,048 / 8.94 | 15,585,079 / 205.8 / 315,638 / 156,218; spu 17,703 / 0.82 |

### geom3: a skipped frame's geometry (branch m6/geom3; tools/geom/geom3-ref.txt, geomskip=1, render=3 / 6 / 100000)

Per DS frame: model ms (host instructions; I-cache / D-cache read misses), and the geom bucket's model ms
(instructions). Base: the geom2 tree as merged (core of 14447ee; build/snap/g3base); every column its own build and
snapshot (build/snap/g3s1, g3s2f, g3fin); scenes started 20 s apart (tools/geom/bench_apart.sh). Model ms move with
layout: compare within a column.

| scene | geom2 as merged (14447ee core) | step 1 (ceb7c15) | step 2 (36d8af1) | step 2b (381392e) |
|---|---|---|---|---|
| intro-3s | 203.6 ms (14,695,399; 333K/149K) geom 52.2 ms (4.48M) | 186.0 ms (14,372,293; 287K/143K) geom 41.0 ms (4.18M) | 183.8 ms (13,930,768; 296K/130K) geom 41.1 ms (3.73M) | 180.5 ms (13,720,064; 290K/129K) geom 38.8 ms (3.52M) |
| intro-6s | 176.1 ms (12,072,547; 305K/123K) geom 46.5 ms (4.03M) | 155.3 ms (11,677,120; 251K/116K) geom 33.6 ms (3.65M) | 153.1 ms (11,111,213; 263K/100K) geom 33.3 ms (3.08M) | 149.1 ms (10,847,847; 255K/98K) geom 30.6 ms (2.81M) |
| intro-ns | 148.7 ms (9,448,385; 276K/97K) geom 40.8 ms (3.58M) | 124.5 ms (8,980,630; 214K/88K) geom 26.2 ms (3.12M) | 122.3 ms (8,290,415; 229K/70K) geom 25.6 ms (2.42M) | 117.6 ms (7,974,317; 219K/68K) geom 22.3 ms (2.11M) |
| mkds-3s | 135.4 ms (11,110,512; 194K/111K) geom 24.7 ms (2.92M) | 128.5 ms (10,788,489; 177K/109K) geom 20.3 ms (2.61M) | 126.7 ms (10,432,766; 180K/103K) geom 18.9 ms (2.25M) | 126.3 ms (10,340,357; 180K/103K) geom 18.4 ms (2.16M) |
| mkds-6s | 115.2 ms (8,733,008; 182K/88K) geom 21.8 ms (2.61M) | 107.7 ms (8,338,844; 164K/87K) geom 16.6 ms (2.22M) | 105.4 ms (7,887,893; 168K/79K) geom 14.7 ms (1.77M) | 104.7 ms (7,771,676; 167K/79K) geom 14.0 ms (1.65M) |
| mkds-ns | 95.5 ms (6,409,199; 170K/66K) geom 19.0 ms (2.30M) | 87.4 ms (5,943,157; 152K/64K) geom 12.8 ms (1.83M) | 84.6 ms (5,397,494; 155K/56K) geom 10.6 ms (1.29M) | 83.4 ms (5,257,549; 153K/56K) geom 9.7 ms (1.15M) |
| nsmb-3s | 59.0 ms (4,066,966; 92K/48K) geom 5.6 ms (0.48M) | 58.5 ms (4,056,134; 91K/49K) geom 5.0 ms (0.47M) | 57.6 ms (4,006,532; 90K/46K) geom 5.0 ms (0.43M) | 57.3 ms (3,983,799; 90K/46K) geom 4.7 ms (0.40M) |
| nsmb-6s | 51.8 ms (3,590,892; 86K/38K) geom 5.1 ms (0.43M) | 50.7 ms (3,583,352; 82K/39K) geom 4.3 ms (0.42M) | 50.2 ms (3,519,991; 84K/36K) geom 4.3 ms (0.36M) | 49.9 ms (3,491,530; 83K/36K) geom 4.0 ms (0.33M) |
| nsmb-ns | 44.5 ms (3,113,232; 79K/29K) geom 4.5 ms (0.38M) | 42.8 ms (3,108,987; 74K/29K) geom 3.6 ms (0.37M) | 42.9 ms (3,031,879; 77K/26K) geom 3.6 ms (0.29M) | 42.4 ms (2,997,680; 76K/26K) geom 3.2 ms (0.26M) |
| plat-3s | 136.6 ms (9,810,381; 230K/92K) geom 16.5 ms (1.71M) | 136.4 ms (9,747,930; 228K/95K) geom 15.2 ms (1.65M) | 134.3 ms (9,701,997; 227K/90K) geom 15.3 ms (1.61M) | 134.5 ms (9,650,237; 229K/89K) geom 14.9 ms (1.56M) |
| plat-6s | 117.3 ms (7,695,896; 214K/74K) geom 13.7 ms (1.45M) | 115.6 ms (7,581,712; 208K/76K) geom 11.6 ms (1.33M) | 112.7 ms (7,476,475; 206K/69K) geom 11.2 ms (1.23M) | 112.7 ms (7,372,937; 208K/69K) geom 10.7 ms (1.13M) |
| plat-ns | 97.6 ms (5,571,045; 197K/55K) geom 11.1 ms (1.18M) | 94.2 ms (5,404,974; 186K/57K) geom 8.1 ms (1.01M) | 90.5 ms (5,240,441; 183K/49K) geom 7.3 ms (0.85M) | 90.2 ms (5,085,158; 185K/48K) geom 6.6 ms (0.69M) |

## M7 on-chip SRAM, level 2 (branch m7/sram2 at 9f37925, merged with master 14395c3), 2026-11-30
The calculator's configuration, no sound device: `r3d=fast shown=top render=3 slices=1 jit=1 geomskip=1 spusilent=1`
(and `audio=1` for "with a sound device"); the four scenes from their states (MKDS, NSMB, Platinum: the bench windows;
nsmb-intro 1300-1600) and from boot; each build from a `git archive` of its commit (build/snap/s4, build/snap/m143),
`ENGINE=core` calc_speed.sh, scenes started 30 s apart, four at a time. Host instructions a frame / model ms a frame,
**model without TLB**.

| run | MKDS | NSMB | Platinum | nsmb-intro |
|---|---|---|---|---|
| master 14395c3, Off | 9,747,295 / 119.3 | 3,398,203 / 50.0 | 9,217,119 / 130.6 | 12,798,295 / 171.4 |
| m7/sram2, Off (sram=0) | 9,747,831 / 119.8 | 3,398,203 / 50.9 | 9,217,119 / 130.5 | 12,798,295 / 165.2 |
| On (sram=1) | 9,747,831 / 106.0 | 3,398,203 / 44.6 | 9,217,119 / 104.4 | 12,798,295 / 138.3 |
| **On 2 (sram=2)** | 9,747,831 / **95.6** | 3,398,203 / **39.4** | 9,217,119 / **87.4** | 12,798,295 / **121.4** |
| from boot, On / On 2 | 106.8 / 96.3 | 44.8 / 39.8 | 107.6 / 95.5 | - |
| with a sound device: master / Off / On / On 2 | 127.1 / 128.5 / 114.2 / 103.1 | 57.9 / 58.5 / 51.9 / 45.9 | 136.4 / 137.5 / 110.8 / 92.8 | 182.5 / 176.0 / 148.7 / 130.7 |

On 2 against On: -10.4 / -5.2 / -17.0 / -16.9 ms a frame (from boot -10.5 / -5.0 / -12.1); against Off -20% / -23% /
-33% / -27%. EXP-0054 has the ranking, the estimate and the stack's figure.

## CPU M4 stage 5 (branch m4/jit5 on master 3ee1b1f), 2026-11-29

`FUNCS=60 SCENES=build/bench/ref4.txt ENGINE=core JOBS=2 tools/speed/bench.sh LABEL` (the calculator's configuration:
nsmb-intro = NSMB's opening cutscene, frames 1300-1599 from state=1290, mkds, nsmb, platinum, each with `r3d=fast
shown=top render=3 slices=1 jit=1`). CPU = jit9 + jit7 + stubs + jitc + interp (tools/cpu/jit_table.py) with its I / D
misses; frame = the whole frame's model ms; host = host instructions a frame (whole frame).

| run (commit) | nsmb-intro CPU / frame | mkds CPU / frame | nsmb CPU / frame | platinum CPU / frame |
|---|---|---|---|---|
| j5-base (master 3ee1b1f) | 94.8 (189K / 66K) / 238.4 | 63.1 (122K / 47K) / 151.3 | 30.3 (56K / 21K) / 62.9 | 78.9 (165K / 50K) / 148.0 |
| j5-s1 step 1: the interrupt (474738a) | 77.4 (154K / 50K) / 217.4 | 58.6 (115K / 42K) / 146.6 | 28.0 (51K / 19K) / 60.3 | 66.8 (143K / 38K) / 135.0 |
| j5-s2 step 2: register traffic (cb3cf65) | 65.4 (131K / 41K) / 200.4 | 55.6 (109K / 39K) / 142.5 | 25.8 (48K / 17K) / 57.7 | 60.4 (128K / 33K) / 126.0 |
| **j5-s3 step 3: the slice turn (4b57d80, final)** | **64.0 (128K / 39K) / 197.9** | **55.2 (109K / 38K) / 142.4** | **25.6 (47K / 17K) / 57.3** | **59.0 (126K / 31K) / 124.3** |
| j5-s4 (tried, reverted: stub_irqent + jit_c_sys2) | 64.1 / 198.0 | 55.7 / 143.7 | 25.2 / 56.9 | 59.1 / 125.9 |

Host instructions a frame base -> final: 17.40M / 12.80M / 4.34M / 10.25M -> 16.38M / 12.54M / 4.17M / 9.78M. The
brief's rows (tools/cpu/jit_rows.py, model ms a frame, CPU buckets + io), base -> final:

| scene | stream | slices | irq | io | arm7 | rest | CPU + io |
|---|---|---|---|---|---|---|---|
| nsmb-intro | 37.1 -> 35.6 | 15.3 -> 11.7 | 16.2 -> 4.3 | 24.4 -> 7.3 | 5.7 -> 6.0 | 1.6 -> 1.3 | 100.3 -> 66.3 |
| mkds | 31.0 -> 30.9 | 11.5 -> 9.3 | 5.1 -> 2.9 | 10.1 -> 5.7 | 7.0 -> 7.2 | 1.0 -> 1.1 | 65.8 -> 57.1 |
| nsmb | 12.3 -> 12.0 | 4.6 -> 3.7 | 3.1 -> 1.6 | 6.8 -> 4.1 | 4.9 -> 5.1 | 0.6 -> 0.6 | 32.3 -> 27.2 |
| platinum | 30.5 -> 28.0 | 13.6 -> 10.0 | 15.4 -> 7.4 | 14.9 -> 8.0 | 4.5 -> 4.5 | 3.3 -> 3.4 | 82.3 -> 61.3 |

Against the brief's targets: CPU side of the cutscene 94.8 -> 64.0 (target 68: reached), Platinum's 78.9 -> 59.0 (-25%,
target -20%: reached), nsmb 30.3 -> 25.6 (not slower: reached), the cutscene's I/O 24.4 -> 7.3 (target 12: reached);
its interrupt path 16.2 -> 4.3 (target 3: **not reached**) and its slices 15.3 -> 11.7 (target 9: **not reached**). What
stands in the way: EXP-0010. Stale fetches 0 in every run.
Predicted / measured (model ms): nsmb-intro CPU -26.8 / -30.8 (1.15), its I/O -12.4 / -17.1 (1.38), interrupt path
-13.2 / -11.9 (0.90), slices -6.3 / -3.6 (0.57); Platinum CPU -20% / -25% (1.25).

## v2d2: the 2D renderer on the scenes shown on the calculator (branch m5/v2d2 on master 5d251a8), 2026-11-30

`FUNCS=60 SCENES=build/bench/v2d2-calc.txt ENGINE=core JOBS=1 tools/speed/bench.sh LABEL` (the calculator's
configuration: `r3d=fast shown=top render=3 slices=1 jit=1 geomskip=1 spusilent=1`; nsmb-intro 1300-1599 from 1290,
nsmb-intro2 800-1099 from 790, mkds, nsmb, platinum their games.txt windows and key scripts). 2D = the `2d` bucket
(g2d_* + Gpu2D::) host instructions a game frame / model ms; frame = the whole frame's host instructions / model ms.
Every step's table: EXP-0042.

| scene | 2D master 5d251a8 | 2D step 2 (s2os) | frame master | frame step 2 |
|---|---|---|---|---|
| nsmb-intro | 1,825,683 / 16.53 | 356,177 / 6.37 | 11,785,166 / 137.4 | 10,310,160 / 127.2 |
| nsmb-intro2 | 1,751,478 / 14.64 | 325,980 / 4.80 | 7,616,702 / 87.0 | 6,185,588 / 76.3 |
| mkds | 368,250 / 4.83 | 282,381 / 4.18 | 9,482,822 / 110.5 | 9,392,566 / 109.4 |
| nsmb | 331,212 / 4.92 | 340,497 / 4.59 | 3,231,609 / 46.0 | 3,236,463 / 45.4 |
| platinum | 220,570 / 4.81 | 177,033 / 4.22 | 8,742,500 / 113.4 | 8,694,532 / 111.5 |

Every frame drawn on both screens (`build/bench/v2d2-both.txt`: `r3d=fast slices=1 jit=1`), master -> step 2:

| scene | 2D master | 2D step 2 | frame master | frame step 2 |
|---|---|---|---|---|
| nsmb-intro | 6,902,624 / 66.44 | 2,524,306 / 33.02 | 25,674,123 / 287.1 | 21,265,903 / 251.5 |
| nsmb-intro2 | 6,676,797 / 60.90 | 2,428,241 / 27.66 | 17,129,374 / 192.7 | 12,850,787 / 156.4 |
| mkds | 2,859,125 / 30.65 | 2,615,015 / 27.57 | 22,209,429 / 225.5 | 21,939,015 / 221.5 |
| nsmb | 1,999,475 / 27.09 | 2,046,053 / 25.58 | 6,978,098 / 99.8 | 6,998,373 / 98.2 |
| platinum | 1,027,936 / 18.10 | 906,593 / 16.46 | 12,287,448 / 160.3 | 12,139,801 / 157.5 |
## CPU M4 stage 6 (branch m4/jit5 after master d63b7a5), 2026-11-30: the calculator's configuration

`tools/geom/bench_apart.sh LABEL build/bench/ref4c.txt` (nsmb-intro, mkds, nsmb, platinum with `r3d=fast shown=top
render=3 slices=1 jit=1 geomskip=1 spusilent=1`; j6-x0 / j6-x1: the same lines + ` jitx=32767` / ` jitx=262143`, one
build from build/snap/j6a). CPU = jit_table's buckets, model ms a frame (I / D misses); stream = jit_rows.py's row.

| run | nsmb-intro CPU / stream / frame | mkds | nsmb | platinum |
|---|---|---|---|---|
| j5-m (the merge, 439c43f) | 54.2 (103K / 33K) / 31.0 / 136.8 | 51.5 / 29.6 / 111.2 | 24.0 / 11.4 / 45.8 | 56.9 / 27.6 / 111.9 |
| j6-x0 (stage-6 build, its cuts off) | 54.4 (104K / 33K) / 31.4 / 135.9 | 51.7 / 29.6 / 110.2 | 23.9 / 11.4 / 45.9 | 55.7 / 27.4 / 111.2 |
| j6-x1 (stage-6 build, JX6_LIT / STMDB / LDMPC) | 54.6 (105K / 33K) / 31.2 / 136.7 | 51.3 / 29.2 / 109.6 | 23.6 / 11.2 / 45.3 | 55.5 / 27.1 / 111.1 |

Host instructions a frame j6-x0 -> j6-x1: 11.79M / 9.48M / 3.23M / 8.74M -> 11.77M / 9.47M / 3.22M / 8.73M. The
arena's code on the cutscene 299,120 -> 291,444 B (ARM9), 70,704 -> 69,492 B (ARM7). Stale fetches 0.

### Stage 6, the hot zone (one build, build/snap/j6z5; `tools/geom/bench_apart.sh j6-z5 build/snap/j6z5/z5.txt`)

The four scenes in the calculator's configuration with: r0 `jitheat=0` (no counts), r2 the default, r3b / r3 `sram=1`
(level 1) without / with counts, r4b / r4 `jitzone=5,2 jitzonefast=1` (level 2's arena pages on the plugin's SRAM model)
without / with counts. CPU (jit_table) / frame model ms, then the stream row:

| run | nsmb-intro | mkds | nsmb | platinum |
|---|---|---|---|---|
| r0 | 55.3 / 137.4, 30.9 | 52.0 / 110.7, 29.3 | 24.3 / 46.0, 11.3 | 57.0 / 111.6, 26.7 |
| r2 | 55.3 / 137.5, 30.9 | 52.0 / 110.7, 29.3 | 24.4 / 46.1, 11.3 | 57.3 / 112.0, 26.8 |
| r3b | 48.4 / 124.6, 29.4 | 46.6 / 101.7, 28.2 | 21.8 / 42.2, 10.8 | 46.3 / 96.1, 25.1 |
| r3 | 47.7 / 124.2, 28.9 | 47.4 / 102.7, 27.9 | 21.8 / 42.2, 10.8 | 45.8 / 95.6, 24.3 |
| r4b | 49.9 / 132.1, 29.4 | 47.6 / 106.3, 28.2 | 22.4 / 44.1, 10.8 | 50.5 / 105.3, 25.1 |
| r4 | 45.5 / 128.0, 24.9 | 45.5 / 104.4, 25.0 | 22.2 / 44.2, 10.4 | 44.7 / 99.7, 18.0 |

Host instructions a frame: within 0.2% between the runs of a scene, but NSMB r4 +1.7% (3.22M -> 3.28M: its count and the
relinks after it in the window). The size curve: EXP-0011.

## r3d4: the fast 3D mode when little is drawn (branch m5/r3d4 on master 7060cbb), 2026-11-30

`FUNCS=60 SCENES=build/bench/r3d4-calc.txt ENGINE=core JOBS=1 tools/speed/bench.sh LABEL` from a copy of the tree
(build/snap/LABEL). r3d4-calc.txt = calc-now.txt (nsmb-intro, nsmb, mkds) + platinum, all with `r3d=fast shown=top
render=3 slices=1 jit=1 geomskip=1 spusilent=1`; r3d4-all.txt the same with render=1 (every frame drawn). 3D = the
`3draster` bucket, 2D = the `2d` bucket (host instructions a game frame / model ms); frame = whole frame instructions /
model ms; misses = I / D-read / store a frame. Every step's table and the categories: EXP-0023, EXP-0023.

Calculator's configuration (one frame in three drawn), master (r3d4-base) -> step 2 (r3d4-s2) -> step 3 (r3d4-s3):

| scene | 3D | 2D | frame | misses |
|---|---|---|---|---|
| nsmb | 421,707 / 4.19 -> 287,093 / 2.44 -> 259,443 / 2.00 | 340,497 / 4.59 -> 311,536 / 4.01 -> 311,536 / 4.02 | 3,236,463 / 45.3 -> 3,024,577 / 41.9 -> 2,989,714 / 41.4 | 66.3K / 38.5K / 157.1K -> 67.2K / 29.7K / 91.2K |
| nsmb-intro | 2,380,167 / 18.01 -> 2,319,371 / 16.36 -> 2,149,853 / 13.92 | 356,177 / 6.37 -> 339,600 / 6.07 -> 339,600 / 6.04 | 10,310,160 / 127.2 -> 10,194,328 / 121.7 -> 9,990,728 / 118.8 | 187.9K / 96.8K / 268.9K -> 180.0K / 82.9K / 203.8K |
| mkds | 3,531,243 / 23.90 -> 3,552,897 / 23.79 -> 3,540,762 / 22.70 | 282,381 / 4.19 -> 284,017 / 4.34 -> 284,017 / 4.28 | 9,392,566 / 109.4 -> 9,416,638 / 109.7 -> 9,375,475 / 108.2 | 148.5K / 89.1K / 294.4K -> 148.0K / 86.1K / 288.8K |
| platinum | 3,185,597 / 20.16 -> 3,211,757 / 20.16 -> 3,199,583 / 19.71 | 177,033 / 4.24 -> 180,693 / 4.25 -> 180,693 / 4.43 | 8,694,532 / 111.6 -> 8,716,590 / 110.9 -> 8,655,252 / 111.8 | 180.1K / 74.2K / 241.6K -> 185.1K / 71.5K / 229.7K |

Every frame drawn (render=1), master (r3d4-base-all) -> step 3 (r3d4-s3-all):

| scene | 3D | 2D | frame | misses |
|---|---|---|---|---|
| nsmb | 1,258,784 / 12.53 -> 772,960 / 6.03 | 1,013,948 / 13.76 -> 927,328 / 12.03 | 5,201,870 / 72.7 -> 4,464,459 / 61.4 | 87.9K / 76.0K / 412.6K -> 90.3K / 51.1K / 219.6K |
| nsmb-intro | 7,130,923 / 53.93 -> 6,440,983 / 41.61 | 1,066,354 / 19.20 -> 1,017,011 / 18.21 | 18,823,953 / 221.1 -> 17,871,370 / 200.8 | 292.2K / 188.9K / 602.3K -> 272.6K / 158.6K / 426.8K |
| mkds | 10,679,195 / 72.14 -> 10,707,881 / 68.67 | 852,305 / 12.72 -> 857,246 / 13.01 | 19,547,732 / 194.3 -> 19,490,654 / 190.0 | 202.0K / 179.8K / 744.1K -> 196.6K / 172.3K / 733.9K |
| platinum | 4,779,824 / 30.56 -> 4,800,886 / 29.85 | 524,200 / 12.45 -> 534,952 / 13.21 | 11,252,877 / 144.6 -> 11,199,841 / 146.3 | 219.9K / 107.9K / 393.6K -> 227.7K / 106.9K / 379.7K |

Reading it: NSMB's 3D raster 4.19 -> 2.00 model ms a game frame (target 1.5: not reached; what is left is per polygon,
EXP-0023 step 3), its whole frame 45.3 -> 41.4 (-8.6%) and 72.7 -> 61.4 with every frame drawn; the cutscene's
127.2 -> 118.8. mkds and platinum draw every line: their 3D work is the same, their buckets within the layout noise.
Platinum's whole frame with every frame drawn is 1.7 ms slower in the model (+1.2%) with 53K fewer instructions: its
I-misses 219.9K -> 227.7K a frame (the 2D bucket +0.76 ms for +10.8K instructions: g2d_draw_line's uniform-line test,
compiled at -Os, ~55 more instructions a line, and the layout); in the calculator's configuration it is +0.2 ms (111.6
-> 111.8) with 39K fewer instructions.
## v2d3: 2D lines drawn late, in batches (branch m5/v2d3 on master 3293c47), 2026-11-30

`FUNCS=80 SCENES=build/bench/v2d2-calc.txt ENGINE=core JOBS=1 tools/speed/bench.sh LABEL` (the calculator's
configuration) and `SCENES=build/bench/v2d2-both.txt` (`r3d=fast slices=1 jit=1`, both screens every frame). 2D = the
`2d` bucket, host instructions / model ms a game frame; frame = whole frame host instructions / model ms; misses I / D
/ store a frame. Every step: EXP-0043.

| scene | 2D master 3293c47 | 2D v2d3 (s3) | frame master | frame v2d3 | misses master -> v2d3 |
|---|---|---|---|---|---|
| nsmb-intro | 356,177 / 6.44 | 353,949 / 3.68 | 10,299,022 / 126.8 | 10,302,144 / 117.3 | 186.5K / 96.6K / 268.6K -> 163.5K / 89.0K / 261.0K |
| nsmb-intro2 | 325,980 / 4.83 | 323,752 / 3.16 | 6,174,661 / 75.8 | 6,178,030 / 71.7 | 109.3K / 57.9K / 206.9K -> 100.6K / 53.7K / 203.4K |
| mkds | 282,381 / 4.18 | 277,566 / 2.30 | 9,384,992 / 109.5 | 9,403,150 / 106.4 | 148.3K / 89.4K / 294.8K -> 141.4K / 86.6K / 283.7K |
| nsmb | 340,497 / 4.68 | 338,268 / 3.34 | 3,227,858 / 45.7 | 3,232,176 / 42.6 | 67.5K / 38.4K / 156.4K -> 60.8K / 35.3K / 153.5K |
| platinum | 177,033 / 4.16 | 172,004 / 1.64 | 8,692,262 / 112.6 | 8,699,382 / 106.6 | 180.6K / 76.9K / 239.9K -> 168.8K / 70.2K / 230.7K |

Both screens every frame (`build/bench/v2d2-both.txt`), master 3293c47 -> v2d3 (s3): 2D / whole frame, host
instructions / model ms a game frame.

| scene | 2D master | 2D v2d3 | frame master | frame v2d3 |
|---|---|---|---|---|
| nsmb-intro | 2,524,306 / 33.39 | 2,504,964 / 16.28 | 21,253,135 / 250.5 | 21,234,466 / 221.5 |
| nsmb-intro2 | 2,428,241 / 28.47 | 2,408,899 / 14.75 | 12,839,980 / 157.1 | 12,820,813 / 133.7 |
| mkds | 2,615,015 / 27.60 | 2,590,817 / 14.59 | 21,929,207 / 222.7 | 21,916,943 / 200.2 |
| nsmb | 2,046,053 / 26.00 | 2,026,694 / 14.67 | 6,989,579 / 98.8 | 6,970,373 / 78.8 |
| platinum | 906,593 / 16.06 | 882,613 / 6.91 | 12,137,531 / 158.9 | 12,121,787 / 138.7 |

After merging master e7e4a7b (r3d4: uniform 3D lines), master e7e4a7b -> v2d3 tip (labels v2d3-m7e4, v2d3-fin and their
*-both). 2D host instructions / model ms; frame model ms; misses I / D / store a frame.

| scene | config | 2D master | 2D v2d3 | frame master -> v2d3 | misses master -> v2d3 |
|---|---|---|---|---|---|
| nsmb-intro | calc | 339,600 / 6.05 | 337,371 / 2.99 | 118.1 -> 114.0 | 177.1K / 83.6K / 201.3K -> 163.9K / 82.9K / 205.0K |
| nsmb-intro2 | calc | 301,761 / 4.25 | 299,533 / 2.23 | 71.0 -> 68.4 | 106.2K / 49.9K / 147.3K -> 99.4K / 48.1K / 148.1K |
| mkds | calc | 284,017 / 4.28 | 279,202 / 2.28 | 108.8 -> 106.9 | 149.0K / 86.7K / 291.7K -> 143.8K / 85.6K / 282.4K |
| nsmb | calc | 311,536 / 3.94 | 309,307 / 2.25 | 41.2 -> 38.8 | 66.6K / 29.7K / 91.4K -> 59.8K / 28.3K / 92.2K |
| platinum | calc | 180,693 / 4.27 | 175,664 / 1.66 | 110.1 -> 104.0 | 179.1K / 71.8K / 227.2K -> 164.6K / 66.6K / 231.3K |
| nsmb-intro | both | 2,476,026 / 32.59 | 2,456,684 / 14.47 | 232.2 -> 205.1 | 311.5K / 192.4K / 645.3K -> 251.2K / 164.6K / 630.1K |
| nsmb-intro2 | both | 2,356,925 / 26.64 | 2,337,583 / 12.20 | 144.2 -> 123.8 | 197.8K / 117.9K / 530.3K -> 154.9K / 94.9K / 516.4K |
| mkds | both | 2,625,604 / 29.52 | 2,601,406 / 13.97 | 218.5 -> 199.9 | 223.5K / 208.2K / 915.4K -> 194.4K / 178.1K / 870.1K |
| nsmb | both | 1,967,202 / 24.28 | 1,947,843 / 11.27 | 86.8 -> 66.9 | 119.1K / 80.0K / 418.2K -> 77.1K / 58.1K / 406.7K |
| platinum | both | 921,761 / 16.79 | 897,781 / 7.06 | 156.5 -> 136.4 | 228.7K / 124.3K / 538.1K -> 187.5K / 101.7K / 524.6K |

## M7 level 2 after its review, with the JIT's hot zone (m7/sram2 at 723901f, master 3293c47), 2026-11-30
The calculator's configuration without a sound device (`r3d=fast shown=top render=3 slices=1 jit=1 geomskip=1
spusilent=1`), the four scenes from their states and NSMB from boot, `ENGINE=core` calc_speed.sh from `git archive`
snapshots (build/snap/s7, build/snap/m329), scenes 30 s apart, **`TIMINGS=fill=118,write=6,word=6,writeback=60,fastfill=34`**
(the fill from SRAM the calculator probe measured: 3.51 times faster than SDRAM). Host instructions a frame / model ms a
frame, model without TLB.

| run | MKDS | NSMB | Platinum | nsmb-intro |
|---|---|---|---|---|
| master 3293c47, Off | 9,384,992 / 109.5 | 3,227,858 / 45.6 | 8,692,262 / 112.6 | 10,299,022 / 126.2 |
| master 3293c47, On | 102.3 | 42.0 | 97.5 | 113.8 |
| m7/sram2, Off | 9,384,993 / 109.0 | 3,227,858 / 46.6 | 8,692,262 / 111.6 | 10,299,022 / 123.6 |
| m7/sram2, On | 99.9 | 41.6 | 93.3 | 107.9 |
| **m7/sram2, On 2** | 9,406,117 / **88.4** | 3,281,112 / **37.7** | 8,693,290 / **80.9** | 10,300,016 / **93.0** |
| NSMB from boot, Off / On / On 2 | | 47.2 / 41.9 / 37.1 | | |

On 2 against Off -19% / -19% / -28% / -25%. EXP-0054 has the budget.

## M7 level 2 on master e7e4a7b, ranked again, with the second review's fixes (m7/sram2 at 5a18b20), 2026-11-30
As the section above: the calculator's configuration without a sound device, the four scenes from their states and
NSMB from boot, `ENGINE=core` calc_speed.sh from `git archive` snapshots (build/snap/s8, build/snap/m7e), scenes 30 s
apart, `TIMINGS=fill=118,write=6,word=6,writeback=60,fastfill=34`. Host instructions a frame / model ms a frame, model
without TLB.

| run | MKDS | NSMB | Platinum | nsmb-intro |
|---|---|---|---|---|
| master e7e4a7b, Off | 9,376,052 / 108.8 | 2,981,184 / 41.2 | 8,652,952 / 110.2 | 9,979,531 / 118.3 |
| master e7e4a7b, On | 9,392,394 / 101.2 | 2,981,947 / 37.7 | 8,653,764 / 95.0 | 9,981,164 / 106.4 |
| m7/sram2, Off | 9,376,141 / 109.1 | 2,981,257 / 41.7 | 8,653,634 / 110.1 | 9,979,602 / 122.8 |
| m7/sram2, On | 9,392,483 / 99.1 | 2,982,019 / 37.3 | 8,654,446 / 91.6 | 9,981,235 / 105.1 |
| **m7/sram2, On 2** | 9,393,422 / **88.0** | 3,034,819 / **33.3** | 8,654,660 / **78.3** | 9,980,596 / **88.1** |
| NSMB from boot, Off / On / On 2 | | 42.3 / 37.6 / 32.8 | | |

On 2 against Off -19% / -20% / -29% / -28%. EXP-0054 has the ranking and the budget.

## M7 level 2 on master fbe1bc7, ranked again (m7/sram2 at 0615207), 2026-11-30
As the sections above (snapshots build/snap/s9, build/snap/mfb; `TIMINGS=fill=118,write=6,word=6,writeback=60,fastfill=34`).
Host instructions a frame / model ms a frame, model without TLB.

| run | MKDS | NSMB | Platinum | nsmb-intro |
|---|---|---|---|---|
| master fbe1bc7, Off | 9,325,122 / 108.1 | 2,873,522 / 40.2 | 8,652,952 / 110.2 | 9,979,531 / 117.8 |
| master fbe1bc7, On | 9,341,680 / 100.7 | 2,873,694 / 36.6 | 8,653,764 / 94.7 | 9,981,164 / 105.9 |
| m7/sram2, Off | 9,325,631 / 109.0 | 2,872,853 / 39.7 | 8,653,249 / 109.1 | 9,978,277 / 120.8 |
| m7/sram2, On | 9,342,187 / 99.6 | 2,872,949 / 35.2 | 8,654,061 / 91.4 | 9,979,899 / 104.4 |
| **m7/sram2, On 2** | 9,340,877 / **87.9** | 2,874,763 / **31.2** | 8,654,410 / **78.7** | 9,979,268 / **88.2** |
| NSMB from boot, Off / On / On 2 | | 39.6 / 35.3 / 31.1 | | |

On 2 against Off -19% / -21% / -28% / -27%.

## cpu4: the JIT's tables and the arena's flushes (branch m4/cpu4 on master e7e4a7b), 2026-11-30

`FUNCS=60 SCENES=build/bench/c4-calc.txt ENGINE=core JOBS=1 tools/speed/bench.sh LABEL` (nsmb-intro, nsmb, mkds, platinum
with `r3d=fast shown=top render=3 slices=1 jit=1 geomskip=1 spusilent=1`). c4-base = master e7e4a7b; c4-s1 = the site /
exit tables at 11/8 word a record, ARM9 61,440 records, ARM7 20,480 (EXP-0012). Whole frame host
instructions / model ms, the jitc bucket, the worst frame's instructions, misses I / D-read a frame:

| scene | frame c4-base | frame c4-s1 | jitc | worst frame | misses |
|---|---|---|---|---|---|
| nsmb | 2,981,184 / 41.1 | 2,873,522 / 40.0 | 207,196 / 3.99 -> 148,767 / 3.45 | 13,210,653 -> 5,362,939 | 66.6K / 29.4K -> 65.1K / 28.6K |
| mkds | 9,376,052 / 108.4 | 9,325,122 / 107.8 | 260,905 / 7.27 -> 228,498 / 6.91 | 20,900,277 -> 20,897,931 | 149.0K / 85.8K -> 147.6K / 85.8K |
| nsmb-intro | 9,979,531 / 118.4 | 9,979,531 / 118.0 | 319,377 / 6.57 -> 314,055 / 6.52 | 15,055,898 -> 15,055,898 | 177.1K / 84.7K -> 175.4K / 85.0K |
| platinum | 8,652,952 / 109.8 | 8,652,952 / 109.8 | 507,520 / 11.66 -> 499,760 / 11.65 | 23,905,535 -> 23,905,535 | 179.1K / 71.0K -> 179.9K / 70.5K |

The windows hold 2 (nsmb), 1 (mkds), 0 and 0 arena flushes on c4-base and none on c4-s1. From boot (PC, the bench keys;
ARM9 records compiled / arena flushes): nsmb to 3,700 372,827 / 9 -> 165,227 / 2, mkds to 2,460 386,886 / 10 ->
266,131 / 4, platinum to 19,360 416,421 / 12 -> 300,885 / 5. The sweep over cache sizes: EXP-0012.

### cpu4: literal folding (branch m4/cpu4-lit on 2612b70), 2026-11-30

One build (snapshot build/snap/lit1), `FUNCS=60 SCENES=build/bench/litN.txt ENGINE=core JOBS=1 tools/speed/bench.sh
c4l2-N`: the four scenes in the calculator's configuration + ` litfold=0` / ` litfold=1`. Whole frame host instructions
/ model ms, misses I / D-read a frame, the stubs and jit9 buckets:

| scene | frame litfold=0 | frame litfold=1 | misses | stubs | jit9 |
|---|---|---|---|---|---|
| nsmb | 2,873,732 / 39.6 | 2,795,754 / 38.3 | 63.5K / 28.7K -> 62.4K / 26.6K | 777,910 / 8.41 -> 710,889 / 7.56 | 391,351 / 6.96 -> 379,949 / 6.69 |
| nsmb-intro | 9,979,621 / 117.2 | 9,831,794 / 114.3 | 173.5K / 84.0K -> 171.9K / 78.4K | 1,885,888 / 20.45 -> 1,766,469 / 18.87 | 898,879 / 20.19 -> 873,718 / 19.65 |
| mkds | 9,325,501 / 108.1 | 9,203,196 / 104.2 | 148.2K / 86.0K -> 143.3K / 79.7K | 1,533,767 / 18.59 -> 1,440,224 / 16.70 | 626,648 / 19.83 -> 608,008 / 18.90 |
| platinum | 8,653,154 / 108.8 | 8,560,956 / 106.4 | 175.4K / 71.4K -> 174.1K / 66.3K | 1,457,725 / 18.98 -> 1,380,786 / 17.32 | 613,273 / 18.91 -> 598,123 / 18.69 |

Against master e7e4a7b (c4-base) with both cpu4 changes: nsmb 41.1 -> 38.3 model ms (-6.8%), nsmb-intro 118.4 -> 114.3
(-3.5%), mkds 108.4 -> 104.2 (-3.9%), platinum 109.8 -> 106.4 (-3.1%).
## draw5: the picture as RGB565 (branch m5/draw5b on m5/v2d3 199221c), 2026-11-30: the calculator's configuration with the frontend's way to the LCD in the timed frames

`FUNCS=70 SCENES=build/bench/draw5b.txt ENGINE=core JOBS=2 tools/speed/bench.sh d5b`; 299 timed frames; host
instructions a frame / model ms.

| scene | out565=0 present=1 | out565=1 present=1 | out565=1 strips=1 |
|---|---|---|---|
| nsmb | 3,470,137 / 45.8 | 3,401,511 / 44.8 | 3,363,431 / 44.2 |
| mkds | 9,641,304 / 109.0 | 9,570,298 / 107.9 | 9,530,927 / 107.3 |
| platinum | 8,939,542 / 108.6 | 8,870,916 / 107.6 | 8,832,835 / 107.0 |
| nsmb-intro | 10,542,385 / 125.9 | 10,477,869 / 124.7 | 10,439,789 / 124.1 |

After merging master fbe1bc7 and m5/draw5b (v2d3 tip), the calculator's configuration with `present=1` (the sink:
`out565=1 strips=1`), labels v3d5 / v3d5b; whole frame / 2D / frontend model ms a game frame:

| scene | framebuffers | rgb565 handed over | strip sink |
|---|---|---|---|
| nsmb | 39.1 / 2.26 / 1.67 | 37.9 / 2.71 / 0.56 | 37.3 / 2.85 / 0.53 |
| nsmb-intro | 115.0 / 3.01 / 1.66 | 113.8 / 3.44 / 0.54 | 113.2 / 3.53 / 0.57 |
| nsmb-intro2 | 71.2 / 2.25 / 1.62 | 70.0 / 2.67 / 0.52 | 69.3 / 2.78 / 0.48 |
| mkds | 107.0 / 2.58 / 1.63 | 105.7 / 2.90 / 0.53 | 105.1 / 3.05 / 0.57 |
| platinum | 108.0 / 1.59 / 1.90 | 106.9 / 2.13 / 0.79 | 106.3 / 2.24 / 0.82 |

## Fused 8bpp text backdrop and uniform tiles (2026-12-02)

ARM926 cache model on code revisions `9562ad3` and `ec8a67a`, 299 timed intervals in each window from
`tools/speed/games.txt`. Both runs start from the same pre-window state and use the same scripted input,
`r3d=fast shown=top slices=1 jit=1 geomskip=1 spusilent=1 out565=1`. The columns give before → after results.
`present=1` includes the headless 1:1 RGB565 copy and turn. SRAM 2 uses a 34-cycle fast fill on marked pages.

| Game | Draw interval (frames) | Present | SRAM | ARM instructions/frame | Mean model ms/frame | 95th percentile model ms/frame |
|---|---:|---:|---:|---:|---:|---:|
| NSMB World 1-1 | 3 | 0 | 0 | 2,884,190 → 2,808,264 | 34.91 → 34.75 | 44.28 → 43.44 |
| NSMB opening | 3 | 0 | 0 | 9,909,408 → 9,826,387 | 109.40 → 108.62 | 134.99 → 133.33 |
| Mario Kart DS | 3 | 0 | 0 | 9,278,843 → 9,279,154 | 99.26 → 99.88 | 156.17 → 157.56 |
| Pokémon Platinum | 3 | 0 | 0 | 8,463,781 → 8,450,638 | 94.36 → 95.41 | 182.08 → 182.21 |
| NSMB World 1-1 | 1 | 0 | 0 | 4,522,197 → 4,295,123 | 47.77 → 46.40 | 51.49 → 50.22 |
| NSMB World 1-1 | 1 | 1 | 0 | 4,745,399 → 4,518,325 | 51.49 → 50.13 | 55.21 → 53.94 |
| NSMB World 1-1 | 1 | 1 | 2 | 4,745,411 → 4,518,337 | 43.43 → 42.09 | 46.14 → 44.85 |
| NSMB opening | 1 | 1 | 2 | 18,178,623 → 17,930,404 | 146.01 → 142.49 | 154.93 → 151.54 |

The 300 marked pictures in each full-draw NSMB window have 300 distinct top-screen RGB565 hashes.
The cache model shows small whole-frame increases on Mario Kart DS and Platinum at draw period three.

## M7 level 2 on master 339e327, ranked again (m7/sram2 at ea60434), 2026-11-30
As the M7 sections above, with `out565=1` on every scene line (FE_API 8, as the frontend opens); snapshots
build/snap/s10 and build/snap/m39. Host instructions a frame / model ms a frame, model without TLB.

| run | MKDS | NSMB | Platinum | nsmb-intro |
|---|---|---|---|---|
| master 339e327, Off | 9,292,477 / 101.0 | 2,886,707 / 35.6 | 8,648,234 / 103.6 | 9,916,738 / 108.4 |
| master 339e327, On | 9,309,705 / 94.5 | 2,886,788 / 32.4 | 8,649,055 / 89.2 | 9,918,345 / 97.7 |
| m7/sram2, Off | 9,291,305 / 100.6 | 2,887,063 / 35.5 | 8,649,270 / 99.7 | 9,916,449 / 111.9 |
| m7/sram2, On | 9,308,538 / 91.9 | 2,887,227 / 31.6 | 8,650,090 / 82.8 | 9,918,057 / 95.2 |
| **m7/sram2, On 2** | 9,309,342 / **81.9** | 2,887,075 / **28.3** | 8,650,268 / **71.6** | 9,918,059 / **83.1** |
| NSMB from boot, Off / On / On 2 | | 35.8 / 31.7 / 28.0 | | |

On 2 against Off -19% / -20% / -28% / -26%. EXP-0054 has the ranking and the budget.
### cpu4 io: Platinum's thread switches (branch m4/cpu4-io on master 339e327), 2026-11-30

`FUNCS=60 SCENES=build/bench/calc4.txt ENGINE=core JOBS=1 tools/speed/bench.sh LABEL` (the four scenes, calculator's
configuration). m1 = master 339e327; io1 = a DIVCNT read does not divide; io2 = + the divider's write functions inline
and LDM / STM runs over the operand registers moved as memory (EXP-0013). Whole frame host instructions /
model ms; platinum's I-misses, io row and division bucket:

| scene | m1 | io1 | io2 |
|---|---|---|---|
| platinum | 8,563,976 / 103.7 | 8,438,070 / 100.8 | 8,378,450 / 96.6 |
| mkds | 9,209,062 / 101.6 | 9,206,954 / 101.7 | 9,196,760 / 101.4 |
| nsmb | 2,802,449 / 36.0 | 2,803,037 / 35.9 | 2,801,106 / 36.1 |
| nsmb-intro | 9,831,494 / 109.4 | 9,832,254 / 109.8 | 9,823,835 / 108.3 |

platinum: I-misses a frame 169.5K -> 160.7K -> 146.5K; rows io 9.2 -> 7.9 -> 6.5, stream 24.9 -> 24.7 -> 23.1; the
division bucket 113,739 -> 2,182 -> 2,182 instructions. Frame hashes equal to m1's on every scene.

### World 1-1 game and presented-picture FPS on the ARM926

Load the Ndless toolchain environment, then run this command from the project root.

```sh
tools/speed/present_speed.sh '/path/to/New Super Mario Bros. (USA, Australia).nds'
```

The default uses the saved Auto frameskip policy, HUD on, 432 MHz, SRAM On 2, top screen at 1:1 and silent sound. Pass `1` as the second argument for full-draw capacity, or `6` or `7` for fixed comparisons. A third argument selects 396 or 432 MHz. The script opens the retail ROM in place and requires its A2DE game code. The independent all-draw PC replay must reproduce both known RGB565 pictures, 9e02ab79 at frame 3400 and 31ced953 at 3699.

The ARM runner restores the frame-3330 state, then warms the JIT, caches and freshly initialized frontend pacer before the frame-3400 mark. It calls the application's single-screen `present`, including its retained RGB565 copy, live HUD text and margins. Three aligned portrait buffers each receive a full initial rotation and then the unique dirty rectangles accumulated since that buffer was last shown. A QEMU host hook reads the fitted model’s cycle clock for the actual pacer's HUD updates, Auto decisions and render-ahead hints. A pacer deadline advances model time to the target tick. A native PC replay checks every choice, divisor and skipped delivery. The ARM observer compares all 49,152 pixels in each delivered LCD game rectangle against the core, then records its SHA-256 outside guest time. All delivered game pictures must also match the corresponding independent all-draw PC RGB565 hash.

`build/speed-arm/runs/device-world-r{auto,1,6,7}-{432,396}/lcd-report.txt` gives the two rates over the same 299 mark intervals. The picture at the first endpoint is already on screen. Each later delivery contributes to the distinct numerator only when its game picture has not appeared within the window. Skips, repeated pictures and HUD-only changes cannot add frames. The report also shows total deliveries, consecutive changes and the observed draw divisors. The supported World gate returns 0 only when both rates are at least 30, and returns 3 for a verified below-threshold result. A custom shorter window is an unqualified sample.

The World gate fixes SDRAM fill/write/word/writeback at 118/6/6/60 cycles and SRAM fill at the 34 cycles measured on a calculator. It verifies the effective cache settings, active SRAM fills and exact ARM/PC/state arguments before reporting a qualifying rate. The fitted SDRAM/cache latency is expressed in cycles, so 432 MHz assumes those cycle costs scale with the CPU. The headless input script supplies game keys; USB/input polling, physical LCD scanout and its buffer-busy MMIO poll, the CP15 write-buffer drain, and clock register access need physical measurement. The FPS calculation uses mark-to-mark differences. Function histograms also include the resumed warmup and teardown. Results measure steady play with the HUD and exclude menus and toasts. The normal calculator binary and historical `present=1` path use their usual build targets.

## Held-out scenes and from-boot runs (issue #14), master 80ffe68, 2026-12-19: `ENGINE=core JOBS=4 SCENES="tools/speed/heldout.txt tools/speed/boot.txt" tools/speed/bench.sh heldout-try`

Five games no speed change is chosen against (`tools/speed/heldout.txt`: 2D action drawn partly through the 3D engine, full 3D, FMV decoding, a 3D camera flight, a 3D title scene) and one run from power-on per bench game (`tools/speed/boot.txt`, frames 1 to the end timed: logos, title loads, overlay loads; no saved state). The boot runs are now part of the default `tools/speed/bench.sh`; the held-out scenes are not, so they never appear in a tuning table. Before merging a speed change, run `tools/speed/heldout_check.sh [BASE]` (default origin/main): it benches both lists on BASE and on the branch and fails if any scene's host/frame or msModel is more than `PCT` (default 1%) higher. Each side takes about 4.5 min at JOBS=4, plus building the base. All 8 runs: the ARM build's pictures match the PC build's.

```
scene           frms  host/frame  ms@CPI msModel   guest9  guest7   h/g  ARM9  ARM7 |   jit9   jit7  stubs   jitc interp  sched     2d  3dras 3dpost   geom gxfifo    dma     io    spu    div   libc     fe | other
cvdos            299    55468093   361.4   454.8        0       0 55468093     -     - |   0.0%   0.0%   0.0%   0.0%  19.1%   1.1%   2.7%  65.8%   0.0%   7.6%   0.0%   0.5%   1.4%   1.3%   0.0%   0.2%   0.0% |  0.3%
zeldaph          299    50134077   326.6   536.5        0       0 50134077     -     - |   0.0%   0.0%   0.0%   0.0%  28.8%   3.2%   4.8%  45.6%   0.0%   7.7%   0.0%   0.1%   7.3%   1.7%   0.2%   0.3%   0.0% |  0.3%
mph              299    23080536   150.4   264.6        0       0 23080536     -     - |   0.0%   0.0%   0.0%   0.0%  71.2%   1.3%  19.7%   0.0%   0.0%   0.0%   0.0%   0.2%   0.5%   0.6%   0.0%   0.2%   0.1% |  6.4%
sm64ds           299    27165602   177.0   233.3        0       0 27165602     -     - |   0.0%   0.0%   0.0%   0.0%  19.7%   1.1%  22.0%  47.5%   0.0%   4.5%   0.0%   0.1%   0.8%   3.5%   0.1%   0.4%   0.1% |  0.2%
acww             299    37362724   243.4   429.6        0       0 37362724     -     - |   0.0%   0.0%   0.0%   0.0%  36.6%   1.0%  19.2%  36.1%   0.0%   3.0%   0.0%   0.1%   2.1%   0.9%   0.1%   0.5%   0.1% |  0.3%
mkds-boot        698    12627877    82.3   103.6        0       0 12627877     -     - |   0.0%   0.0%   0.0%   0.0%  47.5%   2.3%  43.2%   0.0%   0.0%   0.0%   0.0%   0.2%   2.3%   3.8%   0.0%   0.2%   0.1% |  0.4%
nsmb-boot       1198    14873910    96.9   168.1        0       0 14873910     -     - |   0.0%   0.0%   0.0%   0.0%  47.1%   2.3%  18.4%  12.2%   0.0%  10.8%   0.0%   0.6%   2.5%   5.5%   0.1%   0.1%   0.0% |  0.3%
platinum-boot   1198    13136343    85.6    83.9        0       0 13136343     -     - |   0.0%   0.0%   0.0%   0.0%  24.8%   2.2%  64.5%   0.1%   0.0%   0.0%   0.0%   0.1%   2.1%   6.0%   0.0%   0.1%   0.0% |  0.1%
```

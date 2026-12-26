---
id: EXP-0116
title: "On-chip SRAM level 3: the last 13 pages for hot data (jobs[], tables, small variables) next to the hot code"
status: partial
area: sram
date: 2026-12-26
branch: sram-level3
bar: no scene slower beyond its noise band at two layouts, every picture, the PCM and the save states exact, empty nopgo.txt, both stretches <= 0x10000, no level 3 page written on a calculator before the hardware probe has passed it
predicted: "roadmap W2.1: platinum -0.8..-1.2 ms, NSMB and MKDS -1.0..-2.5 ms (scan_mem / jobs[] 0.6-0.7, core stack 0.25-0.35, g2d 0.11 on Platinum)"
result: "model, layouts 0 / 1, level 3 against main: platinum -0.83 / -0.82 ms (turn=1 -0.92 / -0.92), plat-walk-long -0.62 / -0.63 (turn=1 -0.64 / -0.66), nsmb -0.90 / -0.89, mkds -3.04 / -3.15, nsmb-map -2.99 / -3.13; none of 28 scenes slower past its band; pictures, PCM and states exact. On a CX II (OS 6.4.0.74) the probe passed all 13 pages, and Platinum at 396 MHz was 0.93 ms a frame faster at turn=1 and 0.90 at turn=0 before the follow-up layout squeeze, pictures and sound exact. Off by default (SRAM_L3=0)"
---

The CX II's SRAM has 64 pages of 4 KB. Levels 1 and 2 use 35 of them and two for page tables; the OS's first 32 KB, someone's
small tables, the clock switch's page and the top page are never touched. That leaves 13: 0xA4023000, 0xA4027000-2AFFF,
0xA4034000 and 0xA4036000-3CFFF (EXP-0055). This experiment prices them, uses them in the mover, and builds the probe that has
to say on a calculator whether they may be used. **On one CX II all 13 pages passed, and Platinum runs 0.9 ms a frame faster there. The default is still level 2.**

## Phase 1: what the pages can give

### No third table page, and the core stack is there already

A megabyte with a moved page needs one of the 7 coarse tables, and all 7 are in use. Where the candidates are:

| Item | Megabyte | Table |
|---|---|---|
| the hot stretch, and what the linker puts behind it | the program's first | has one |
| `ringB` with `scan_mem` / `jobs[]`, `pf`, the g2d strip, the tables, as main links them | the program's `.bss` / `.rodata` | none |
| the core stack's top page, the Core's hottest lines | the Core's | has one |

So a data page left where main links it costs a table, and in the model a walk for it: 0.13 ms a frame in every scene. Data
moved by the linker into the hot stretch's megabyte needs no table at all. All 13 pages therefore hold data; none becomes a
third table page.

**The core stack's top page has been on-chip since NDSpire 1.0** (`core_stack.h`, `interp_glue.cpp` `sram_regions2`):
EXP-0088's "reverted" is out of date. Taking it out of the SRAM costs, so its gain is real and already in every number since:
platinum +0.30 / +0.29 ms, plat-walk-long +0.18 / +0.17, nsmb +0.30 / +0.28, mkds +1.69 / +1.67 (turn=1: +0.27 / +0.27 and
+0.19 / +0.19). Its second page gives 0.00.

### Each item where main links it (stage 0)

`tools/speed/sram_stage0.py` marks more pages as SRAM in the model; the program does not change. Model ms a frame, layouts 0 /
1:

| Pages | platinum | plat-walk-long | nsmb | mkds | platinum turn=1 | walk turn=1 |
|---|---:|---:|---:|---:|---:|---:|
| (a) `jobs[]`, first 6 pages | -0.12 / -0.11 | -0.03 / -0.02 | +0.15 / +0.14 | +0.05 / +0.20 | -0.12 / -0.10 | -0.03 / -0.01 |
| (a) `scan_mem`, 13 pages | -0.21 / -0.20 | -0.09 / -0.08 | +0.14 / +0.14 | -0.47 / -0.39 | -0.20 / -0.18 | -0.09 / -0.07 |
| (b) core stack top page | in main | in main | in main | in main | in main | in main |
| (c) g2d hot state | +0.13 / +0.14 | +0.06 / +0.07 | -0.15 / -0.18 | +0.30 / +0.47 | +0.13 / +0.15 | +0.07 / +0.08 |
| (a) 9 pages + (c) 4 pages | -0.14 / -0.11 | -0.04 / -0.03 | -0.16 / -0.18 | -0.30 / -0.10 | -0.14 / -0.10 | -0.04 / -0.02 |

As pages, the roadmap's items are worth a fraction of its estimate, and some cost time: the walks for a new megabyte eat the
gain, and most of a 4 KB page is cold. The estimate counted cache misses; the misses are there, but spread over many objects.
What pays is choosing **lines**, and putting them where no new page is needed.

## Phase 2: what was built

**The block** (`src/core/sram/l3_block.ld`, put after the hot stretch by `l3_order.sed`). Every static object of the program
was ranked by the model time its misses cost per byte (`tools/speed/sram_objects.py`). The densest go behind the hot stretch,
from the first 4 KB page after it: `r3d_recip_table`, the command tables, `logTab`, the reciprocals, the g2d strip, the MKDS
span list, and the hot modules' small variables, which cost little by themselves but took one of the CPU's 8 small translation
entries for the program's data megabyte. The 2.1 KB one-time recording scratch (`g_run_irq_rec`) is split out of `g_run_irq`
(`src/core/cpu/irq_running.h`), and the 83 zero-call register thunks (`jit_tk_*`, 3.1 KB) sit after `nds_l3_end` off-chip,
giving `pf` (`jobs[]`) over four full pages on-chip (`0x20be0..0x24fff` in QEMU). Then the warmest code the 64 KB stretch had
no room for. Last comes `pf`, whose first pages are on-chip.

**`jobs[]` in `pf`'s memory** (`r3df_scan.h`). A frame drawn from the projected list does not use `pf`. With `pf`'s first
pages on-chip (`r3df_pf_onchip`, set by the mover) such a frame's jobs go there. A frame whose input is `pf` keeps them in
`ringB`, where `jobs[]` keeps its room, so the scratch budget and every fallback are as before.

**One translation entry for 64 KB.** SRAM pages 0xA4010000-1FFFF are 64 KB in a row on a 64 KB boundary. Level 3 gives them, in
order, to the 64 KB-aligned piece of the stretch and the block, so one entry maps it where 16 did. When a 64 KB-aligned load
places `nds_hot_begin` at `+0x1000` (where 28 pages `[0x1000..0x1CFFF]` would miss any whole 64 KB window), `stretch_split()`
includes the program's own page 0 (`_start`) so `[0x0000..0xFFFF]` still gets the 64 KB entry.

**The mover** (`src/core/sram/sram.c`). Level 3 is the switch's value 5: the same two mappings, tables and verification with 28 and
20 pages. The block's data pages are written while mapped, so they are dynamic: copied back at the stop and at exit. The
record is `NDS3`; `NDS1`, `NDS2`, `GPS1` and `GPS2` are still undone as before. A refusal goes down one level at a time.

**The gate.** `make tns SRAM_L3=MASK` names the pages a calculator build may use, and "On 2" then asks for level 3. It
defaults to 0: level 3 is then not in the program at all (`NDS_SRAM_LEVEL3` 0 folds it away), the write trap refuses all 13
pages, and the link has no block (with level 2 only, the block costs 0.1-0.6 ms, its pages being off-chip). What stays is the
undo of an `NDS3` record another build left. The model builds take the same switch.

### The default build is main's size

The first version left level 3's code in every build. That is 5 KB of cold code, and it made the default build 0.10 ms slower
than main on Platinum and the walk at layout 0, past their bands (also at turn=1, and in jamclown and minecraftds).
`LAYOUT_SEED` does not show this: it leaves the image's size alone, so all five layouts agreed. Main with one 4 KB page of
padding loses 0.04-0.05 ms in the same two scenes, so about half of it was the addresses behind the code, which the JIT writes
into its blocks. With level 3 folded away the default build has main's addresses, on the calculator main's exact `.text` size,
and the loss is gone.

### A bug the unit tests found

When the arena's mapping was refused at level 3 while the hot stretch was on at level 3, the arena fell back to level 2's page
list, which overlaps the stretch's 64 KB window: five SRAM pages were mapped twice. The hot stretch now goes down with it, and
the mover refuses any SRAM page the other mapping is using. `sram_map` has both cases; `sram_map_l2` runs the same suite on
the mover as the default build has it.

## Results

Model ms a frame, shipped settings, `PGO=1`, main at `133f737`, `LAYOUT_SEED` 0 / 1. Level 3: `SRAM_L3=1fff`, `sram=5`, all 13
pages. Bold: past the band.

| Scene | main | level 3 | layout 0 | layout 1 | default build: layout 0 / 1 | band |
|---|---:|---:|---:|---:|---:|---:|
| mkds | 94.875 / 95.101 | 91.832 / 91.952 | **-3.043** | **-3.149** | -0.117 / +0.011 | 0.363 |
| nsmb | 24.781 / 24.837 | 23.882 / 23.947 | **-0.899** | **-0.890** | -0.014 / +0.019 | 0.156 |
| platinum | 23.416 / 23.404 | 22.590 / 22.589 | **-0.826** | **-0.815** | -0.017 / -0.035 | 0.086 |
| plat-walk-long | 17.398 / 17.407 | 16.783 / 16.777 | **-0.615** | **-0.630** | -0.019 / -0.032 | 0.077 |
| nsmb-map | 92.359 / 92.568 | 89.369 / 89.438 | **-2.990** | **-3.130** | +0.110 / +0.020 | 0.301 |
| mkds-menu-L3 | 11.408 / 11.415 | 11.095 / 11.113 | **-0.313** | **-0.302** | -0.011 / +0.003 | 0.050 |
| plat-bag | 8.196 / 8.191 | 8.116 / 8.098 | **-0.080** | **-0.093** | +0.006 / +0.006 | 0.030 |
| plat-door | 14.599 / 14.613 | 14.001 / 13.993 | **-0.598** | **-0.620** | -0.023 / -0.032 | 0.074 |
| nsmb-intro | 97.965 / 98.096 | 95.639 / 96.505 | **-2.326** | **-1.591** | +0.217 / -0.018 | 0.512 |
| nsmb-intro2 | 50.621 / 50.775 | 49.285 / 49.586 | **-1.336** | **-1.189** | +0.033 / -0.020 | 0.190 |
| mkds-boot | 16.821 / 16.941 | 16.720 / 16.653 | -0.101 | -0.288 | -0.054 / -0.126 | 0.309 |
| nsmb-boot | 31.452 / 31.553 | 30.662 / 30.799 | **-0.790** | **-0.754** | -0.025 / -0.059 | 0.079 |
| platinum-boot | 13.149 / 13.194 | 13.187 / 13.022 | +0.038 | -0.172 | -0.161 / -0.033 | 0.428 |
| rockwrestler | 124.940 / 126.041 | 124.455 / 123.883 | -0.485 | -2.158 | +11.064 / +14.059 | 15.180 |
| jamclown | 106.769 / 106.431 | 105.894 / 105.504 | **-0.875** | **-0.927** | **+0.817** / +0.141 | 0.431 |
| delve | 89.634 / 88.853 | 86.755 / 86.968 | **-2.879** | **-1.885** | **-0.744** / +0.118 | 0.367 |
| spirits_ds | 12.066 / 12.055 | 11.914 / 11.859 | **-0.152** | **-0.196** | -0.012 / +0.002 | 0.050 |
| speedtrap | 36.518 / 36.095 | 35.987 / 35.895 | **-0.531** | -0.200 | **-0.501** / -0.025 | 0.325 |
| nmap | 16.921 / 16.509 | 15.917 / 16.022 | **-1.004** | -0.487 | -0.289 / -0.010 | 0.602 |
| minecraftds | 35.640 / 35.701 | 35.299 / 35.316 | **-0.341** | **-0.385** | **+0.215** / +0.044 | 0.109 |
| traffic_escape | 14.498 / 14.506 | 14.238 / 14.217 | **-0.260** | **-0.289** | -0.012 / +0.015 | 0.053 |
| cvdos | 37.454 / 37.465 | 36.461 / 36.673 | **-0.993** | **-0.792** | -0.192 / **+0.223** | 0.209 |
| zeldaph | 136.472 / 136.628 | 133.873 / 134.348 | **-2.599** | **-2.280** | -0.391 / +0.098 | 0.742 |
| mph | 48.154 / 47.772 | 47.580 / 47.899 | **-0.574** | +0.127 | **-0.455** / **+0.384** | 0.272 |
| sm64ds | 89.353 / 92.265 | 91.803 / 92.074 | +2.450 | -0.191 | -0.103 / -0.038 | 2.943 |
| acww | 67.752 / 67.734 | 65.434 / 65.659 | **-2.318** | **-2.075** | +0.106 / +0.260 | 0.359 |
| platinum turn=1 | 24.827 / 24.822 | 23.911 / 23.903 | **-0.916** | **-0.919** | -0.011 / -0.037 | 0.086 |
| plat-walk-long turn=1 | 18.888 / 18.898 | 18.252 / 18.242 | **-0.636** | **-0.656** | -0.018 / -0.032 | 0.077 |

**Level 3: no scene slower past its band at either layout, 56 of 56 pictures exact.** sm64ds is 2.41 ms slower at layout 0,
inside its 2.94 band: main itself differs by 2.9 ms between the two layouts there.

The default build: 56 of 56 exact. Four scenes are slower past their band at one layout only (jamclown, minecraftds, cvdos,
mph; mph is about as much faster at the other). Over five layouts their means are +0.11, +0.06, +0.03 and -0.14 ms, all inside
the bands, with both signs in each; rockwrestler, up at both layouts here, ranges from -25 to +20 ms.

Means over five layouts (0-4), change against main:

| Build | platinum | plat-walk-long | nsmb | mkds |
|---|---:|---:|---:|---:|
| level 3 | -0.773 | -0.555 | -0.864 | -2.769 |
| default | -0.017 | -0.011 | -0.021 | -0.073 |

**Identity:** in all 26 scenes the hash of every frame, the whole PCM and the save state's bytes are the same in five
programs: main at level 2, the default build at level 2, level 3 at layouts 0 and 1, and the level 3 build with the SRAM off.

**Guardrails:** `nopgo.txt` empty in every build; hot stretch 0xfbe8 (`PGO=1`) and 0xf98c (`PGO=0`), with the block 0xee0c and
0xed28; `nds_small_begin` at 0x9dc in its page on every link; the calculator's `.bss` +32 bytes (with the block 98,088 bytes
less: the data is in the program's text instead). Unit suites with the test ROMs
and games there: 75, 6,160,933 checks, 0 failed (`noods_memmap` skipped: it needs the NooDS reference tree).

### Against the prediction

The roadmap's 0.8-1.2 ms for Platinum counted 0.25-0.35 ms for the core stack's page, which main already has. The new pages give
0.77 / 0.72 ms at turn=0 and 0.86 / 0.83 at turn=1; with the stack's 0.30 the total is about 1.1 ms, inside the estimate. NSMB:
0.86 new, 1.15 with the stack (estimate 1.0-2.5). MKDS: 2.8 new, 4.4 with it (estimate 1.0-2.5). The total was right; the items
it was made of were not (stage 0 above).

## What did not help

- **Data left in `.bss`, its pages mapped there:** the walks above.
- **The Core's members packed by heat:** fewer translation misses but more data-cache conflicts (NSMB 155 to 413 misses a frame in
  one set): NSMB 0.2 ms and MKDS 0.3-0.5 ms worse. The D-cache's set depends only on the offset in a 4 KB page, so this carries
  over to the CX II.
- **The ARM9's data TCM moved next to the scheduler's page** (two TCM pages on-chip): MKDS 0.1 ms better,
  Platinum 0.1 ms worse, and Platinum 0.1 ms worse with level 2 too.

## The hardware probe

`tools/sram_probe/sram3_probe.c`, built by `make -C tools/sram_probe tns`. The pages have no checksum to compare: in two SRAM
dumps some 64-byte blocks are the boot loader's data, the same in both, and the rest is power-on noise with 1 to 4 bits a word
different. So it checks the known blocks one by one, and watches everything word by word:

1. The start is EXP-0056's: the OS's one-button message, the screen, 5 s of "hold ESC", no other OS or Ndless call before the
   first R line.
2. **K**, reads only: each known block against its CRC-32 (`l3_known.h`, no firmware byte in it).
3. **H0**, nothing written: the pages copied to RAM, then the OS's sleeps, six files written, read back and deleted, and the USB
   cable plugged in; after each, every word compared. A page with one word changed is excluded and never written.
4. **W**: each page left is written, read back and put back.
5. **H**: a pattern held through the same OS time. Pages 34, 36 and 37 are almost all zeros, and an OS write of zeros there would
   not show in H0.
6. **M3**: the mover itself at level 3 on heap pages, with the OS running.

The last line gives the mask for `SRAM_L3`. An excluded page only costs its share. The host stand-in covers every path
(`tools/sram_probe/host_checks3.sh`, 15 cases with the two dumps).

### As a job, with no hand on the calculator

`make tns-autotest SRAM_PROBE=1` links the probe into the autotest's server, with a mover of its own; `calc_sram3.sh` runs it.
R, K, H0, W, H and M3 are the same code. The server's start, screen and OS sleep stand in for the message, the countdown and the
probe's own; its watchdog restarts a probe that hangs. The cable is "pulled" by the server's soft detach, four times in all, and
the PC lists the folder and sends and deletes a 64 KB file each time it comes back.

## On the calculator

One CX II, OS 6.4.0.74, 2026-12-26, the cable in.

**Run 1** (`ee3cd78`, 288 MHz): 12 of 13 pages, mask 1eff. 0xA4038000 was excluded before any write: the block at +340, alike in both
dumps, was another. It is the boot loader's console text: "Wakeup Status: wakeupOnKey" in the dumps, "Wakeup Status: \*\*unknown\*\*"
here. Since then a block that is all text is logged and does not exclude its page, which goes on to H0, W and H.

**Run 2** (`ee3cd78+1e17c230`): **all 13 pages, mask 1fff.**

| Part | Result |
|---|---|
| H0, nothing written | 0 words changed: 5 s of OS sleeps, six files, twice 20 s on the USB bus |
| W | 13 pages, 0 words wrong, each put back |
| H | 0 words changed: 485 OS sleeps (the 7 pages with noise), then 5,325 with six files and twice 20 s of USB (all 13) |
| M3 | 48 pages mapped, every page called, read and written through the mapping, the OS's time with it on: 0 wrong; put back unchanged |
| restore | the pages hold their bytes from before the run |

**Platinum**, 299 frames from the bench's saved state, `clock=set396`, `cache=2M`, `d4c930c` with `SRAM_L3=1fff` and `sram=5` against the
default build with `sram=2`, the two builds in turn, twice, three runs each time. ms a frame, mean (least to most of 6 runs):

| | level 2 | level 3 | change | model (layouts 0 / 1) |
|---|---:|---:|---:|---:|
| turn=1, as the calculator plays | 26.85 (26.76-26.91) | 25.91 (25.87-25.99) | **-0.93** (-3.5 %) | -0.86 / -0.83 |
| turn=0 | 25.58 (25.47-25.64) | 24.68 (24.59-24.77) | **-0.90** (-3.5 %) | -0.77 / -0.72 |

The slowest 5 % of frames start 1.7 ms (turn=1) and 2.0 ms (turn=0) lower. All 24 runs have the same pictures and sound
(`top=647658ac all=d7640b25 audio=29c6994f`, as `main` in EXP-0113). No run left a page out.

**Not shown:** another calculator or OS version; the cable pulled by hand, where the OS changes the CPU's clock (the soft detach
does not; `calc_sram3.sh cable` asks for it); NSMB and MKDS on the calculator; the program itself with its menu, saves and the LCD
at level 3 (the runs above are the headless runner's, which puts no picture on the LCD); a long session.

## Reproduce

```
tools/speed/sram_stage0.py OUT jobs6,jobs13,g2d,stack-off RUN...       # stage 0, from finished bench runs
SRAM_L3=1fff ENGINE=core tools/speed/bench.sh LABEL                    # with sram=5 on the scene lines
make test SUITE=sram_map,sram_map_l2,tns_link
make -C tools/sram_probe host tns && tools/sram_probe/host_checks3.sh
make tns-autotest SRAM_PROBE=1 PGO=1 && tools/calc_run.sh --update && tools/sram_probe/calc_sram3.sh   # the server up
```

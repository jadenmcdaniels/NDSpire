# On-chip code per game, and the C library's memory routines

Base: `ccf98d0` (main `6aa0cfc` + PR #54). ARM926 model, 396 MHz, `measured_timings.txt`. Both were prototyped and checked: every picture, all sound and a save
state at the end equal to the base's (method: [`bugs.md`](bugs.md), T6). The code is not in the repository; short log: [`raw/checks.md`](raw/checks.md).

---

## M1. Choose the on-chip code for the game that runs (NOT ADDRESSED)

Issue: [#78] (2.4).

### Today
The SRAM mover maps 35 pages of 4 KB onto the fast on-chip memory. 16 of them are code: the "hot stretch", the first 64 KB after `nds_hot_begin`
(`sram.c` `stretch_split` / `stretch_regions`, `s2_pages`), mapped once at program start (`sram_start`) and the same for every game. Which functions lie
there is decided at link time (`src/core/sram/hot_sections.ld`, `pgo/hot_tns.ld`), ranked on Platinum, NSMB and Mario Kart (EXP-0115), before PR #54 added 70 KB
of new rasteriser code behind everything else. A line of code costs about 104 cycles from SDRAM and 27 from on-chip memory.

EXP-0109 tried a ranking for Platinum alone, saw Mario Kart lose 3.49 ms, and closed the subject. That verdict assumes one set for all games. The mover
can map any page.

### Numbers
**An upper bound, measured: a separate program for each game**, its 64 KB ranked for that game alone (first 40 to 60 frames of the window):

| Game | Today | Own set | Change |
|---|---:|---:|---:|
| Animal Crossing (acww) | 66.75 | 58.16 | **-8.59** |
| Zelda Phantom Hourglass | 120.48 | 115.94 | **-4.54** |
| Mario Kart DS | 84.33 | 83.39 | -0.94 |
| NSMB, World 1 map | 74.41 | 73.95 | -0.46 |

The estimate from the stall counts was right within a few percent each time except the map (0.91 predicted). The wrong set costs: Mario Kart's makes the NSMB map 1.28 ms
and Platinum 0.89 ms slower. So a better *shared* set is not the answer: by the counts, every swap that helps Animal Crossing or delve costs Mario Kart or the map
more than their noise bands.

**One program for all games**, hot code grouped by which games want it, 16 of those pages mapped at start by a list (first 30 to 60 frames, layout not tuned at all):

| Game | Change | | Game | Change |
|---|---:|---|---|---:|
| Animal Crossing | **-6.59** | | NSMB 1-1 | -0.13 |
| Zelda Phantom Hourglass | **-2.46** | | plat-door | -0.02 |
| Metroid Prime Hunters | **-1.05** | | SM64DS | +0.11 |
| Platinum | -0.50 (partly JIT warm-up) | | Mario Kart | +0.38 (band 0.36) |
| NSMB map | -0.49 | | Castlevania | -0.18 |

For Platinum in steady play expect about 0.2 ms, not 0.5: with the JIT warm, a perfect choice of whole pages is worth 0.16 ms there.

**Overlap.** Part of the Animal Crossing and Zelda gain is the 2D code being fetched again for every line. The 2D work in [`2d.md`](2d.md) removes the cause. Do that first, then
measure this again: the gain in those two games will be smaller.

### How to build it
1. **Order the code by who wants it.** Take one bench run per profile scene with `causes=1` (fetch stall per instruction). For every linker section and scene: value = stall x 0.74
   if it is in SDRAM now, stall x 2.85 if it is on chip now (what taking it off would cost). For each scene pick sections by value per byte until 64 KB are full. The union over 11 scenes was 443
   sections, 223 KB. Order it: sections most scenes want first, then groups with the same set of scenes, inside a group by value per byte. A short script did this for the audit and printed the page list a scene
   wants. Leave out sections that must keep their place (`.palext`, `.coldend`, `r3dx_*`, `jit_tpl*`, the C library, the markers).
2. **Link it.** Put that list between `nds_hot_begin` and `nds_hot_end`. Keep everything in the first megabyte: that one already has a page table for the stretch, so any page in it can be mapped without another
   table (a page in a new megabyte costs 0.13 ms of table walks, EXP-0116).
3. **Let the mover take a list.** `stretch_regions()` returns up to 16 runs of pages in place of one; `sram_start` and `sram_core_on` need the larger array (`rg[3]` today). `sram_pick`, the verification, the checksums and the
   put-back already work on lists of regions.
4. **Change the set at a game's start**, not at program start. `sram_core_on` already unmaps and maps again when the level setting changed ("off now, made again below"): treat "another page set is wanted" the same way. The static pages
   are code, never written, so nothing has to be copied back.
5. **Decide which set.** In rising order of effort:
   - a page-set number per game code in the game database (`data/gamedb.bin`), default = today's choice;
   - or by what the game does: after about 300 frames look at counters the program has or can have cheaply (3D frames on the packed path or the general one, 2D lines drawn singly or in strips, display capture
     lines, geometry words from the CPU, sound capture running), pick the set, and switch once at the next menu or frame boundary. Remember it with the game's settings.
   Do not derive sets from the held-out games: move them out of `heldout.txt` first, or test the rule on them only.
6. **Then tune the layout.** EXP-0115's lesson holds: offsets inside a page matter as much as membership. Mario Kart's +0.38 is of that kind; its own program (same set, no grouping) gained 0.94.

### Traps
- Many small pages in more 64 KB blocks use more of the CPU's 8 lookup entries. The model includes it; keep the groups compact.
- `tests/suites/tns_link` checks that the stretch is at most 0x10000 bytes and where things lie. Those checks have to be rewritten for groups.
- Level 3 (`SRAM_L3`) maps its stretch with one 64 KB entry and needs 16 pages in a row for that. A scattered set loses this. Decide which one wins per game, or keep the common group 64 KB-aligned.
- Measure with the JIT warm (at least 300 frames after the state). The first frames show translator code as "hot" and led me to a wrong 0.9 ms for Platinum.
- When comparing two programs, link both with the same objects and compare checksums: `make` does not relink when only a list changes (T3).

### Test
Pictures, sound, states per game with each set, and with the *wrong* set (it must only be slower). `sram_map`, `sram_map_l2`, `tns_link`. Then the probe and a long session on a calculator, since the page tables are touched at each game's start.

---

## M2. `memcpy`, `memset`, `memcmp` (NOT ADDRESSED)

Issue: [#81] (2.7).

### Today
The program links newlib's generic C versions. `memcpy` moves 16 bytes with two `LDRD`/`STRD` pairs and ten instructions, and goes byte by byte for the whole block when either pointer is not word aligned. `memset` stores single words. On this CPU the
words of one `STM` share a write buffer entry, so single stores also cost more bus time. A frame has (counted) 523 `memcpy` calls and 53 KB on Platinum (30 KB of it in `r3df_pal_frame`, 6.8 KB in `writeVramCnt`), and 285 `memset` calls and 74 KB on
Mario Kart (`r3df_w3_lines_arm`, `r3df_prep_rows`, `Spu::startWindow`).

### Measured
Same addresses for everything else (the new routines are padded to the old sizes), whole windows, layout 0:

| platinum | mkds | nsmb-map | delve | plat-door | nsmb | plat-bag |
|---:|---:|---:|---:|---:|---:|---:|
| **-0.115** | -0.154 | -0.071 | -0.111 | **-0.078** | -0.035 | -0.022 |

Layout 1, first 100 frames: platinum -0.103, mkds -0.238. Every scene is faster; platinum and plat-door are past their bands (0.086, 0.074).

### How to build it
One assembler file, each routine in a section named `.text.memcpy`, `.text.memset`, `.text.memcmp`: the order file already lists those names, so they land where the old ones were (on chip for the first two). Defining the symbols in the program keeps the
library's versions out of the link.
- **memcpy, 16 bytes or more, both word aligned:** save r0, r4-r9, lr; loop `LDMIA`/`STMIA` of 8 words; then 16, 8, 4 bytes by testing the bits of the count left; then up to 3 bytes.
- **memcpy, not aligned:** bytes until the destination is aligned. If the source is aligned now, use the loop above. Else read whole words and join neighbours with `LSR` / `ORR LSL`, four words a turn, and step the source back to its true byte for the tail. This never reads a word that holds no wanted byte.
- **memcpy under 16 bytes:** words if both are aligned, else bytes, no stack.
- **memset:** bytes to a word boundary, value spread over a word, two `STMIA` of 4 words a turn, then 16, 8, 4 and bytes.
- **memcmp:** four words at a time with `LDMIA` when both are aligned; at a difference step back and find it by bytes, so the sign of the result is that of the first differing byte.
- `PLD` does nothing on this core. Leave it out.

### Test
All 64 alignment pairs x lengths 0 to 299 and random longer ones, guard bytes on both sides, return values, `memcmp` signs: 26,880 cases, 0 wrong. Keep that as a unit test under qemu. On the calculator Ndless brings its own C library start-up: check with `nm` that the final `.tns` has our symbols.

[#78]: https://github.com/jadenmcdaniels/NDSpire/issues/78
[#81]: https://github.com/jadenmcdaniels/NDSpire/issues/81

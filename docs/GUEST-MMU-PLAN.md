# Guest memory through the calculator's MMU: preliminary plan

**Deferred after stage 1 (2026-12-23).** The modelled gain is `0.59 ms/frame` on `platinum` (`0.74 ms` with SRAM L2 tables),
`1.30 ms` on NSMB, and `1.87 ms` on Mario Kart DS ([EXP-0103](experiments/EXP-0103-guest-mmu-count.md)). Stages 2 to 5 are
deferred behind lower-risk exact cuts (JIT dead-flag stubs, per-block software guards, direct SRAM→screen emit, Level-3 SRAM,
and DMA display-list caching) because page-table/abort-handler edits carry calculator-freeze risk—not because the gain is
unusable. The plan is kept intact for a later pass or multi-game (NSMB/MKDS) push; see [ROADMAP.md](ROADMAP.md).

Step 4 of the plan "Platinum at 60 with no frameskip". It reopens
[EXP-0063](experiments/EXP-0063-guest-ram-through-mmu.md), which was dropped because the project's rules forbade page-table
edits and an abort handler. Those are now allowed for this step, with an independent review before anything runs on the
calculator.

## Goal

A common guest access costs one host load or store in the translated block, not a call to a stub. Pictures, sound, save
states and guest timing stay identical.

Today a translated load calls a stub (`src/core/jit/jit_stubs.S`, `READ9`). The stub looks up the 16 KB page in the
software TLB, tests its flags, then loads. Checking less often in software was sized at 0.3 to 0.6 ms a frame and dropped
([EXP-0062](experiments/EXP-0062-direct-memory-block-guards.md)).

## Design, from EXP-0063

- **Mapping:** guest RAM appears once, at its own guest addresses. The core uses those addresses too: the data cache goes
  by virtual address, so a second address for the same byte could return stale data.
- **Permissions stand for the software TLB's flags.** Translated code uses `LDRT` / `STRT`, which are checked as user
  accesses. The emulator's own accesses are privileged and never fault there.

  | Software TLB | User access | AP bits |
  |---|---|---|
  | fast | read and write | 3 |
  | write-slow (the page holds translated code) | read only | 2 |
  | slow, or not filled yet | none | 1 |

- **Private first-level table:** every other mapping refuses user accesses, so a wild guest pointer cannot reach the OS or
  devices. The OS's own table is not edited for this.
- **Abort handler through high vectors.** Whatever is not ours goes on to the OS's own vectors.
- **New here: a site that faults is patched back to the stub call.** Device registers then fault once a site, not at
  every access.

## Stages

Each has a stop condition. A stage does not start until the one before it has passed.

| Stage | Work | Stop if |
|---|---|---|
| 1. Count again (PC) | `make pc MEMSIM=1` on current `main`: the four Platinum scenes, NSMB, Mario Kart. Redo its unit costs with the measured timings. Add misses in the 8-entry lookup and the cost of faults | under 1.5 ms a frame on average on `platinum` |
| 2. Read-only probe (calculator) | Read SCTLR, TTBR, the domain register and the first-level entries of the guest's addresses | the guest's main RAM addresses are in use, or the setup is not what the design assumes |
| 3. Separate test program (calculator) | Reviewed first. In order: private table, client domain, high vectors, one mapped page, one deliberate fault, all put back | a freeze, or registers or OS behaviour not restored |
| 4. Emulator, switch off by default | ARM9 main RAM and DTCM: word and byte loads, then stores, then LDM / STM as single transfers | a result differs, or the model gain is under the bar |
| 5. Proof | Checks below, then on / off runs on the calculator and a 30-minute soak | the calculator does not confirm the gain |

Out of scope at first, and still on the stubs: the ARM7, halfword and signed-byte accesses (ARMv5 has no `T` form for
them), ITCM, VRAM and device registers.

## Expected gain

- EXP-0063 estimated 2.9 ms on a drawing Twinleaf frame and 1.8 ms on a light one.
- **Expect less.** That used the older memory costs. [EXP-0100](experiments/EXP-0100-speed-model-against-the-calculator.md)
  found a line fill costs 104 to 121 cycles, not 158 to 214.
- **"Hardware TLB reach is not a constraint" must be checked again.** `MEMSIM` models only a 64-entry TLB.
  [EXP-0101](experiments/EXP-0101-tlb-eight-entries.md) found 8 data entries in front of it, and 10 to 12 cycles a miss.
  Mapping guest RAM with 4 KB pages could add misses.
- The new prediction is written down after stage 1, before anything is built.

## Checks

- Unit tests, lockstep, and equal picture, sound and save-state hashes with the switch on and off.
- Model ms at two memory layouts. NSMB and Mario Kart no slower beyond their noise bands.
- To try: under qemu, map guest RAM at its own addresses with `mmap` / `mprotect` and take the fault as a signal, so the
  patching path is tested off the calculator. The page-table code would need a simulated MMU, as
  `tests/suites/sram_map` has for the SRAM mover.

## Risks

| Risk | Answer |
|---|---|
| A mistake freezes the calculator | Stages 2 and 3 come first, in small steps, with a crash marker as the SRAM mover has |
| The SRAM mover edits the OS's first-level table while a private copy is in use | Decide the order of the two, and update both tables or refuse the change |
| Interrupts arrive through the new vectors | The OS's handlers are reached unchanged; interrupt delay is measured in stage 3 |
| A crash leaves our table active | Every exit path, `abort()` included, puts the registers back |
| Core code that keeps the old host address of guest RAM (DMA, 3D, cartridge, save states) | List every such pointer before stage 4 |

## Open questions

1. Is 1.5 ms a frame the right bar? It is the one EXP-0062 used.
2. When may stages 2 and 3 run on the calculator? Each needs a go-ahead of its own.
3. Stage 4 changes the JIT emitter, so it should start after PR #37 is merged.

The outcome of stage 1 goes in the experiment log as a new entry, whether or not the work goes on.

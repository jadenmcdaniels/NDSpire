# Calculator autotest: memory without resets (planning)

A working document for issue #51: long autotest runs stop because the calculator's memory runs out, and today only a
reset of the calculator brings it back. Using the autotest as it is now is in [CALC-AUTOTEST.md](CALC-AUTOTEST.md).

**State: a plan. Nothing below is built or measured yet unless it says so.**

**Goal.** After one start of `_NDSpire_loop` on a freshly reset calculator, jobs and `--update`s run for as long as
wanted with no reset.

## What is known

- A game's open needs its `Core` in one piece of about 9.3 MB, beside the ROM cache, the JIT's arenas and the rest.
- Seen on 2026-12-25 right after a restart of the server: 20,608 KB free, the largest piece 7,808 KB, the server's own
  blocks 3 KB ([CALC-CHANNEL.md](CALC-CHANNEL.md#the-log)). So a restart, which is what `tools/calc_run.sh` does by
  itself for a memory failure (`MEM_AGAIN`), does not cure it.
- `malloc` in the server is the OS's own heap. Every job takes its blocks from it and gives them all back.
- The server's image is about 4.5 MB in one block (its sections in `autotest.elf`), which Ndless takes and frees again
  at every restart.

## What is suspected

1. **Broken up, not lost.** Between two jobs, and during a restart, the OS puts small blocks of its own in the room just
   given back. They stay, and the big piece is gone.
2. **An image left behind.** When the data channel's service does not stop at the exit, `at_exit` keeps the image
   (`nl_set_resident`) and all of the server's blocks (`heap_track_keep`), because the OS still has an address in it.
3. **Events that own memory.** `drain` takes the OS's events and drops them. What they are is not known; if some carry a
   block that the OS's main task would free, each PC session loses a little.

A heap already broken up cannot be put together again: its blocks cannot move, as their owners hold their addresses.
So the fix is to keep the big piece, not to repair it.

## Stage 1: measure

- [ ] Every result gets `note heap` lines before and after the job: largest piece, free, the server's own, and the most
      the job held. (`tools/calc_run.sh` leaves `note` lines out of the comparison with a golden.)
- [ ] The loop counts its restarts and whether an image was left behind; `mem` says both.
- [ ] From a fresh reset each, on their own: jobs only; restarts only; pings and file transfers only.

This decides the pool's size, the reserve for the OS, and which of the three suspects are real.

## Stage 2: a pool that is never given back

- [ ] `_NDSpire_loop` takes the pool once, at its start: one piece that holds the `Core`, and more pieces for the rest,
      with a reserve left to the OS. It keeps it over the server's restarts and frees it at its own end.
- [ ] It passes the pool's address to the server as a second argument. An old loop with a new server, or the other way
      round, still works: a server without a pool from the loop takes one of its own for as long as it runs.
- [ ] `src/fe/heap_track.c`, which sees every `malloc` already, serves them from the pool. Large blocks come from one end
      and small ones from the other, so a small one that stays cannot split the big piece. Each start of the server
      empties the pool. When it is full, the OS's heap is asked as before.
- [ ] The leaks stage 1 confirms are fixed. For an image that must stay: a longer try at stopping the service, and the
      server's blocks freed all the same.

## Stage 3: the PC's side

- [ ] `tools/calc_run.sh --fix-memory`: restarts the server, which empties the pool, reads `mem`, and says `memory OK`
      (exit 0) or `needs a reset` (exit 1). It cannot repair a heap the OS has broken up, and says so.
- [ ] `MEM_AGAIN` stays as the way back. When the pool has no piece for the `Core`, the script says at once that a reset
      is needed, and does not try the job again.
- [ ] [CALC-AUTOTEST.md](CALC-AUTOTEST.md) says all this; this page becomes the record of the runs.

## How it is tested

- A host suite for the pool: random allocations, frees and reallocs, alignment, merging, and whole again after a job.
- `tests/calc_run_test.sh`: `--fix-memory` with both answers, and the reset message.
- On a calculator: 50 jobs, Platinum and MKDS in turn, with 5 `--update`s and no reset. The largest piece stays the same,
  the hashes are the ones from before, and there is no memory `status` line.
- One timed job before and after: the frame times are within noise and `sram=2` is still granted.

## Open questions

1. How large is the largest piece on a freshly reset calculator, and does it hold the whole pool?
2. How much must the OS keep for USB, files and the data channel while the pool is held?
3. Does the OS itself lose memory for each PC session? Then the reserve sets how long a run can be.
4. The pool gives blocks fixed addresses. Does one land in a megabyte the OS maps with small pages, where on-chip memory
   is refused (`sram_level2_partial`)? The pool may have to leave such megabytes out.
5. Do fixed addresses move the frame times against the app's, which uses the OS's heap?

Not part of this: the game app's own memory.

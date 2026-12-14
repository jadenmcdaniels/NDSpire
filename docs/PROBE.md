# Calculator probes (what to run, what comes back)

These are run by hand on a calculator; nothing deploys them. Build, with the Ndless toolchain on PATH (`. $NSPIRE_TOOLS`): `make probe-tns` (host builds: `make probe-host`).
Outputs: `build/calc_probe/calc_probe.tns` and `build/sram_probe/sram_probe.tns`.

## 1. calc_probe (default, safe)

Does not touch SRAM or page tables. It writes only the files named below, and deletes its scratch file.

1. Run on battery (USB power gives a different clock). Calculator must be a CX II.
2. Optional but wanted: put any file of at least 32 MB on the calculator, named `nds4nspire_probe_read.bin.tns`, in the same folder as the probe (without it the two read lines are zero and `read_done 0`).
3. Copy `calc_probe.tns` to the same folder and run it. It takes under a minute (the write test writes up to 48 MB of free flash, then deletes it; keep 50 MB free). A message box says when it is done.
4. Copy `nds4nspire_probe.txt.tns` back to the PC. Delete the 32 MB file afterwards if the space is needed.

Result file: 26 lines of `key value` (decimal), written by `probe_format`:

| key | meaning | expected |
|---|---|---|
| profile | memory profile from the largest block: A >= 12 MB, B >= 8, C below | A |
| heap_largest_mb / heap_total_mb | largest single malloc (tries 64 MB down in 1 MB steps) / sum of 1 MB blocks (max 128) | >= 12 |
| touch_scan_total_us, touch_scan_us_x10 | 1,000 touchpad_scan calls; per call in tenths of a microsecond | |
| touch_w, touch_h | touchpad_getinfo size | |
| read_done, read_bytes, read_mbps_x100 | sequential read of the first 32 MB in 64 KB reads; MiB/s times 100 | ~220 |
| rand_reads, rand_avg_ms_x100, rand_max_ms_x100 | 100 random 32 KB reads at 512-aligned offsets; ms times 100 | |
| write_done, write_mbps_x100, write_max_mb | whole-file write speed over the first 8 MB; MB written before failure or the 48 MB cap | |
| sector_done, sector_ok | 512 B in-place rewrite, reopen, whole 64 KB file compared | 1, 1 |
| turn320_ms_x100, turn256_ms_x100 | strip turn (RGB565, 8-row strips, 20 runs averaged), ms times 100 | ~233 / ~170 |
| dma_done, dma_ok, dma_ms_x100 | FTDMAC020 copy of 150 KB between two normal-memory buffers (never the LCD), verified, ms times 100 | |
| mhz, cx2, lcd | measured clock, CX II flag, libndls lcd_type | |

The timer is the SP804 at 32768 Hz, so one tick is 30.5 us: values under a few ticks are coarse. The DMA step is skipped (`dma_done 0`) if the buffers are not physically contiguous or the channel is busy.

## 2. sram_probe (opt-in, only if you choose; M7 level 1)

Separate binary (`make -C tools/sram_probe tns` -> `build/sram_probe/sram_probe.tns`), CX II only. It uses exactly the
pages M7 level 1 uses (src/core/sram/sram.c, the same as gpSP r19's: 0xA4030000-33FFF, 0xA4024000-26FFF, 0xA403D000-3EFFF
and the table page 0xA402B000) and refuses every other SRAM address (sram.c's sram_guard): never 0xA4000000-0xA4007FFF
(vectors, OS clock code, MMU table), 0xA4035000 (the clock switch's page) or 0xA403F000. Steps, each logged and the log
closed before it runs: R reads the MMU's tables (nothing written if the SRAM or the table base are not as OS 6.4 has
them, or someone's table lies in the SRAM); W writes, reads back and restores each of the 10 pages with interrupts off;
X runs 1 KB of code from 0xA4030000 and the same from SDRAM, 256 cold calls each (ticks); M runs the mover itself on a
page of the probe's heap (the table, the switch, a call through the moved page, a word rewritten there with
jit_write_code's sequence, the undo, the put-back). The ticks come from the first SP804 timer by the frontend's rules
(read only when the OS runs it; started free running at the OS's clock select when it does not; 0x900C0080 never
written; notes/review-sram1.md finding 6). What each line means and when to stop: TESTING.md section 6.

A marker file `nds4nspire_sram_probe_running.tns` is written before the first SRAM write and removed after the last byte
is back. If it is there at start, the probe touches nothing and appends `status previous_run_did_not_end_nothing_touched`
to the log, whose line before names the step it froze in.

Probe results are recorded in FINDINGS.md (development notes, not public).

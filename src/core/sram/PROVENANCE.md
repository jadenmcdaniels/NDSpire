# src/core/sram provenance

`sram.c` is the gpSP Nspire port's on-chip SRAM mover, its `nspire_sram.c` (r19, 70e9ce2; the file last changed in
9f02b0b; md5 4fdb052181f90e55b3c404334321ce1d; the same author's own commits, relabeled under CC0 1.0 here), itself the PocketSNES port's
`sram_code_*` (its frontend/platform_nspire.cpp:1302-1576). Copied as it is: the page list, the table page and
its record, page_entry, lookup, tables_here, mapped_here, undo, put_back, at_exit, megabytes, the checks, the save, the
copies, the tables, the switch, the verification, nspire_sram_stop's copy back, checksum and put-back, gpSP's start
(its record undone), gpSP's clear of the GPS1 word. What differs is marked "nds4nspire:" in the source and listed in
DEVNOTES "M7 on-chip SRAM, level 1 after the hardware review" (what still differs from gpSP, and why); in short:
- two gpSP mappings instead of one: the hot stretch (mapped once per program start, records at +0xC00, table slots
  0-1, SRAM pages 2-8) and the ARM9 JIT arena's first two pages (at each core open and close, kept over a reset; +0xE00,
  slot 2, pages 0-1); one marker for both, the table page saved by the first and put back with the last;
- the pages come from the core as regions (static rounded out, dynamic rounded in);
- the record's magic is "NDS1" (gpSP's "GPS2"); sram_boot undoes ours and gpSP's (GPS2 and GPS1) as gpSP's start does,
  and leaves one whose page is its own undo code, memcpy or the stack;
- what each mapping put where is kept in RAM, and undo checks each first-level entry (a megabyte of normal memory whose
  entry still points at our table) before it writes it;
- the entries checked again with interrupts off, a word flipped through the SRAM's address to see the switch take,
  sram_guard on the SRAM addresses, the megabyte range check, a refusal of a moved page inside the SRAM, the taint
  (a page found changed: no mapping for the rest of the run), TEST (the tables only);
- the marker is the frontend's (sram_set_marker; src/app/srammode.c), and with none set the calculator build refuses;
- off the calculator a simulated MMU (a fake first-level table and a 256 KB buffer for the SRAM's physical addresses)
  runs the same code for tests/suites/sram_map, and the qemu builds tell the ARM926 plugin which lines fill from SRAM
  (sram_model_mark, the plugin's fastmark=).

`tools/calc_speed/arm926.c`'s remapped-line model (fast=, fastfile=, fastfill=) is gpSP r19's plugin fork
(its `tools/calc_speed/arm926.c:59-74, 238, 302, 361, 739-761`, last changed in c5d70f4), with the per-page lists of an
earlier SRAM model (`arm926_sram.c:69, 312-315, 379-382, 676-681`) and our fastmark= hook.

    /* perf/snd-hle2: the cold tail of the ARM links whose base is ld's default script (arm-qemu, the model, the
       unit suites). Makefile appends this file to hot_sections.ld (dropping that file's last line, its closing
       brace) into build/gen/hot_sections_arm.ld. Everything but the cold objects (Makefile SND_COLD_SRCS, the
       audible ARM7 SND HLE) is placed here by the default script's own rules in its own order, so it lies exactly
       where it would without them; then the cold objects, padded to a whole number of 4 KB pages, so .rodata and
       everything after it keeps its offset in a page (the caches' sets). Their read-only data comes last in .rodata
       (padded the same way), their data and bss last in .data and .bss. Cold objects have no unwind tables
       (Makefile): .ARM.exidx is the base's. */
    EXCLUDE_FILE(*r3dx_*.o *snd_drv.o *snd_hle.o *snd_shadow.o) *(.text.unlikely .text.*_unlikely .text.unlikely.*)
    EXCLUDE_FILE(*r3dx_*.o *snd_drv.o *snd_hle.o *snd_shadow.o) *(.text.exit .text.exit.*)
    EXCLUDE_FILE(*r3dx_*.o *snd_drv.o *snd_hle.o *snd_shadow.o) *(.text.startup .text.startup.*)
    EXCLUDE_FILE(*r3dx_*.o *snd_drv.o *snd_hle.o *snd_shadow.o) *(.text.hot .text.hot.*)
    /* EXP-0118: in the link's order the rasteriser's C files (r3df_*.o) lie before the CPU core, the GPU and memory. What
     * is behind them, and what is behind memory.o, begins at a page offset of its own (main's at 6aa0cfc), so that no
     * change of theirs moves it to other sets of the instruction cache: tools/speed/moved.py checks it. They are the last
     * of the files before the first pin in LAYOUT_SEED's orders too, where they would lie among them */
    EXCLUDE_FILE(*r3df_lcd.o *r3df_raster.o *r3df_span.o *r3df_tex.o *r3dx_*.o *snd_drv.o *snd_hle.o *snd_shadow.o *v35_codec.o *prof.o *jit_tpl.o *src/noods/*.o
                 *save_states.o *src/noods/core/settings.o *noods_core.o *rtc_fixed.o *interp_glue.o *src/video/geom/*.o *prof_core.o *jit_tpl_dev.o *_arm.o *jit_stubs.o *core_stack_wrap.o *_shim.o *.a:*) *(.text .stub .text.* .gnu.linkonce.t.*)
    *r3df_lcd.o(.text .text.*) *r3df_raster.o(.text .text.*) *r3df_span.o(.text .text.*) *r3df_tex.o(.text .text.*)
    . = ALIGN(0x1000) - 0x1000 + 0xfb4 >= . ? ALIGN(0x1000) - 0x1000 + 0xfb4 : ALIGN(0x1000) + 0xfb4;
    EXCLUDE_FILE(*r3dx_*.o *snd_drv.o *snd_hle.o *snd_shadow.o *src/noods/core/hle/*.o *src/noods/core/io/*.o *src/noods/core/memory/*.o
                 *save_states.o *src/noods/core/settings.o *noods_core.o *rtc_fixed.o *interp_glue.o *src/video/geom/*.o *prof_core.o *jit_tpl_dev.o *_arm.o *jit_stubs.o *core_stack_wrap.o *_shim.o *.a:*) *(.text .stub .text.* .gnu.linkonce.t.*)
    /* Issue #101: and what is behind the CPU core, the GPU and the 3D of NooDS (main's at 1b09bd6): rockwrestler's loop runs
     * through Ipc::writeIpcSync, and lost 17% when that moved by 304 bytes against the page */
    . = ALIGN(0x1000) - 0x1000 + 0x37c >= . ? ALIGN(0x1000) - 0x1000 + 0x37c : ALIGN(0x1000) + 0x37c;
    EXCLUDE_FILE(*r3dx_*.o *snd_drv.o *snd_hle.o *snd_shadow.o *src/noods/core/memory/dma.o *src/noods/core/memory/memory.o
                 *save_states.o *src/noods/core/settings.o *noods_core.o *rtc_fixed.o *interp_glue.o *src/video/geom/*.o *prof_core.o *jit_tpl_dev.o *_arm.o *jit_stubs.o *core_stack_wrap.o *_shim.o *.a:*) *(.text .stub .text.* .gnu.linkonce.t.*)
    /* ... and what is behind cartridge.o (issue #92 made it 1 KB longer) */
    . = ALIGN(0x1000) - 0x1000 + 0xd0 >= . ? ALIGN(0x1000) - 0x1000 + 0xd0 : ALIGN(0x1000) + 0xd0;
    EXCLUDE_FILE(*r3dx_*.o *snd_drv.o *snd_hle.o *snd_shadow.o
                 *save_states.o *src/noods/core/settings.o *noods_core.o *rtc_fixed.o *interp_glue.o *src/video/geom/*.o *prof_core.o *jit_tpl_dev.o *_arm.o *jit_stubs.o *core_stack_wrap.o *_shim.o *.a:*) *(.text .stub .text.* .gnu.linkonce.t.*)
    . = ALIGN(0x1000) - 0x1000 + 0xb8 >= . ? ALIGN(0x1000) - 0x1000 + 0xb8 : ALIGN(0x1000) + 0xb8;
    EXCLUDE_FILE(*r3dx_*.o *snd_drv.o *snd_hle.o *snd_shadow.o
                 *geom_core_arm.o *core_stack_arm.o *jit_stubs.o *jit_tpl_arm.o *core_stack_wrap.o *_shim.o *.a:*) *(.text .stub .text.* .gnu.linkonce.t.*)
    . = ALIGN(0x1000) - 0x1000 + 0xfe4 >= . ? ALIGN(0x1000) - 0x1000 + 0xfe4 : ALIGN(0x1000) + 0xfe4;
    EXCLUDE_FILE(*r3dx_*.o *snd_drv.o *snd_hle.o *snd_shadow.o) *(.text .stub .text.* .gnu.linkonce.t.*)
    *(.glue_7t) *(.glue_7) *(.vfp11_veneer) *(.v4_bx)
    /* perf/layout: the cold block, and so .rodata, .data and .bss after it, starts at a fixed offset in its 4 KB page
       whatever the code before it weighs (0x664: master 6e0b3bf's own offset in this link), so that a change of
       code layout does not move the data's cache sets with it (DEVNOTES "Code layout", perf/layout) */
    . = ALIGN(0x1000) - 0x1000 + 0x664 >= . ? ALIGN(0x1000) - 0x1000 + 0x664 : ALIGN(0x1000) + 0x664;
    nds_cold_begin = .;
    /* perf/snd-hle2 4: the audible driver's per-iteration path first and in call order, one run of cache lines (an
       iteration every 5.33 ms finds the I-cache cold); the rest of the cold objects after it */
    *snd_hle.o(.text._ZN6SndHle9eventTaskEPvi .text._ZN6SndHle5eventEv .text._ZN6SndHle3nowEv*)
    *snd_hle.o(.text._ZN6SndHle7advanceEj .text._ZN6SndHle7iterateEb .text._ZN6SndHle8scheduleEv*)
    *snd_drv.o(.text._ZN6SndDrv15updateExChannelEv .text._ZN6SndDrv3iowEjij .text._ZN6SndDrv15setChannelTimerEij)
    *snd_drv.o(.text._ZN6SndDrv16setChannelVolumeEiij .text._ZN6SndDrv13setChannelPanEii)
    *snd_hle.o(.text._ZN6SndHle7ioWriteEjij .text._ZN6SndHle6ioReadEji .text._ZN6SndHle4rd32Ej)
    *snd_hle.o(.text._ZN6Memory4readIjEET_bjb.constprop.0 .text._ZN6SndHle4wr32Ejj .text._ZN6SndHle4wr16Ejt)
    *snd_drv.o(.text._ZN6SndDrv7seqMainEb .text._ZN6SndDrv13playerSeqMainER12SndDrvPlayer)
    *snd_drv.o(.text._ZN6SndDrv10playerStepER12SndDrvPlayerb .text._ZN6SndDrv11playerTrackER12SndDrvPlayeri)
    *snd_drv.o(.text._ZN6SndDrv9trackStepER11SndDrvTrackR12SndDrvPlayerb .text._ZN6SndDrv10parseValue*)
    *snd_drv.o(.text._ZN6SndDrv18trackUpdateChannel* .text._ZNK6SndDrv4dbsqEj*)
    *snd_drv.o(.text._ZN6SndDrv13exChannelMainEb .text._ZN6SndDrv17calcChannelVolumeEi .text._ZN6SndDrv9calcTimerEii)
    *snd_drv.o(.text._ZN6SndDrv6sinIdxEi .text._ZN6SndDrv10sweepValueEiii .text._ZN6SndDrv12chanCallbackEii)
    *snd_hle.o(.text._ZN6SndHle10chanActiveEii .text._ZN6SndHle10activeMaskEi .text._ZN6SndHle9capActiveEi)
    *snd_drv.o(.text._ZN6SndDrv16updateSharedWorkEv .text._ZN6SndDrv10calcRandomEv)
    *snd_drv.o(.text._ZN6SndDrv17exChannelEnvelope* .text._ZN6SndDrv12exChannelLfo* .text._ZN6SndDrv14exChannelSweep*)
    *snd_drv.o(.text._ZN6SndDrv12exChannelEnd* .text._ZN6SndDrv17updateExStartStop*)
    *snd_drv.o(.text .text.*) *snd_hle.o(.text .text.*) *snd_shadow.o(.text .text.*)
    /* perf/small-poly: the small-polygon path (r3df_raster.c, section .r3dsmall: NSMB's frames only) after every other
       function, inside the fixed block, so that nothing of the base moves (DEVNOTES "A direct path for polygons of a
       few lines"); .r3dsmall.test and .r3dsmall.tro: its tests' code and message (dropped: nothing refers to them).
       The lockstep objects (-DNDS_LOCKSTEP: jit_fuzz, jit_mem) have no .r3dsmall: their cold sound code alone is
       57,460 B of this block's 61,440 (46,988 at sound/r4 4: the cold flags, sound/r4 1).
       (sound/r4 4) at the offset in its 4 KB page it had at master 40aca64 (0x9dc), whatever the sound code before it
       weighs: the sound code grew 8,808 B and moved it with it, and NSMB with the key on lost 0.187 ms at equal
       instructions in the model (r3df_small_poly 1.55 -> 1.62 cycles an instruction; DEVNOTES "sound/r4 4") */
    . = ALIGN(0x1000) - 0x1000 + 0x9dc >= . ? ALIGN(0x1000) - 0x1000 + 0x9dc : ALIGN(0x1000) + 0x9dc;
    nds_small_begin = .;
    *(.r3dsmall) *(.r3dsmall.test) *(.r3dsmall.tro)
    /* (integ/r2 review 12) the one size this block keeps: this code past it moves everything after the block */
    ASSERT(. <= nds_cold_begin + 0xF000, "cold code (snd_drv, snd_hle, snd_shadow) past its fixed 60 KB");
    nds_small_end = .;
    /* (perf/snd-hle2 4) a fixed 60 KB, not the code's size rounded up: everything after it (read-only data, data,
       bss: their TLB pages and SDRAM rows) then lies where it did at e2d6124, whose key-off timing was measured,
       whatever the cold code's size (61,440 bytes at -O3 then; a page more at f0ebec3 moved MKDS key off by
       +0.4 ms). integ/r2: the block's addresses come from the hot-stretch ranking now; the size stays fixed (the
       ASSERT above; the unit suites do not use this tail). The address pins of sndHleAllow and nds_snd_hle went
       (review 12: with the key off and no SndHle no cold code runs, hle_arm7.cpp tests Core::sndHle first). */
    . = MAX(., nds_cold_begin + 0xF000);
    /* .jitcold did not fit in the room left (sound code compiled without its profile is larger): whole pages more */
    . = nds_cold_begin + ((. - nds_cold_begin + 0xFFF) & ~0xFFF);
    nds_cold_end = .;
    /* EXP-0102: scan_join.h NDS_COLD_FN. The calculator's link and arm-pgo's (mk/arm-pgo.mk) have it in the block's
     * spare room, so that nothing else moves; without the profile the block is too full for it */
    *(.jitcold)
    *g2d_lcd.o(.palext) *r3df_lcd.o(.palext) *r3df_raster.o(.palext) *r3df_span.o(.palext) *r3df_tex.o(.palext)
    . = ALIGN(0x1000) - 0x1000 + 0x5b8 >= . ? ALIGN(0x1000) - 0x1000 + 0x5b8 : ALIGN(0x1000) + 0x5b8;   /* (EXP-0118: as above) */
    EXCLUDE_FILE(*r3dx_*.o *r3df_palette_arm.o) *(.palext)
    *r3df_palette_arm.o(.palext)
    . = ALIGN(0x1000) - 0x1000 + 0x1b4 >= . ? ALIGN(0x1000) - 0x1000 + 0x1b4 : ALIGN(0x1000) + 0x1b4;
    /* EXP-0117: the NitroSDK templates (src/core/jit/jit_tpl_arm.S). Three pages, though two would do: where the heap
     * begins decides which of its pages share a set of the TLB. Two pages on, some hot ones of cvdos do, and it loses
     * 0.4 ms, as main does with two pages of nothing. Only here: on the calculator the heap is where the OS puts it */
    nds_tpl_begin = .;
    *(.coldend)
    . = MAX(., nds_tpl_begin + 0x2800);
    /* EXP-0118: the rasteriser's new code, behind all that main had: .palextx, and r3dx_* (Makefile R3DX_SRCS), whose data
     * is last in .rodata, .data and .bss too. .palextx, the linear spans' kernels, the flat-on walker, the coloured spans'
     * kernels and the W-buffered walker's set-up begin at page offsets of their own, the same in the model's programs and
     * the calculator's (the hot stretch before them has its own in both): 0.3 ms on mkds lay between two places of the last
     * one. .palextz: what came after them (the Z-buffered walker and its kernels), last, so that it moves none of them */
    . = ALIGN(0x1000) - 0x1000 + 0x9b4 >= . ? ALIGN(0x1000) - 0x1000 + 0x9b4 : ALIGN(0x1000) + 0x9b4;
    *(.palextx)
    EXCLUDE_FILE(*r3dx_lin_arm.o *r3dx_small_arm.o *r3dx_spl_arm.o *r3dx_w3_set_arm.o) *r3dx_*.o(.palext .text .text.*)
    . = ALIGN(0x1000) - 0x1000 + 0x380 >= . ? ALIGN(0x1000) - 0x1000 + 0x380 : ALIGN(0x1000) + 0x380;
    *r3dx_lin_arm.o(.palext)
    . = ALIGN(0x1000) - 0x1000 + 0x0a0 >= . ? ALIGN(0x1000) - 0x1000 + 0x0a0 : ALIGN(0x1000) + 0x0a0;
    *r3dx_small_arm.o(.palext)
    . = ALIGN(0x1000) - 0x1000 + 0xbc0 >= . ? ALIGN(0x1000) - 0x1000 + 0xbc0 : ALIGN(0x1000) + 0xbc0;
    *r3dx_spl_arm.o(.palext)
    . = ALIGN(0x1000) - 0x1000 + 0x560 >= . ? ALIGN(0x1000) - 0x1000 + 0x560 : ALIGN(0x1000) + 0x560;
    *r3dx_w3_set_arm.o(.palext)
    *(.palextz)
    /* EXP-0118: the new code is 17 pages. .rodata, .data, .bss and the heap move on by 2 MB at a time, so that the TLB sees
     * them as before: its 32 sets are taken by the number of the 4 KB or 64 KB page, and a megabyte the SRAM mover maps
     * (hot .bss, the Core) is split in such pages, so what else lies in it costs entries too. Ten pages on, or 32, some
     * hot blocks of the heap come to lie in a split megabyte: mkds-boot then has 4 times the TLB misses and loses
     * 0.6 ms at equal instructions. Only here, as above. And at one place in its 2 MB (main's at 1b09bd6) whatever the code
     * before it weighs: it lay a number of pages behind nds_cold_end, and the two pages that issues #92 and #101 added
     * moved all data with them (plat-door and nsmb-boot +0.5%, nsmb-intro2 and minecraftds +0.4%, equal instructions) */
    . = ALIGN(0x200000) - 0x200000 + 0x1cd664 >= . ? ALIGN(0x200000) - 0x200000 + 0x1cd664 : ALIGN(0x200000) + 0x1cd664;
}
.rodata : {
    EXCLUDE_FILE(*r3dx_*.o *snd_drv.o *snd_hle.o *snd_shadow.o) *(.rodata .rodata.* .gnu.linkonce.r.*)
    nds_cold_ro_begin = .;
    *snd_drv.o(.rodata .rodata.*) *snd_hle.o(.rodata .rodata.*) *snd_shadow.o(.rodata .rodata.*)
    *r3dx_*.o(.rodata .rodata.*)
    /* (at main's own offset in a page, 1b09bd6, whatever the constants weigh: .data and its hot variables come next. 104
     * bytes more of cartridge.o's took them to other lines of the data cache: nsmb-boot +0.3%. Issue #115: and at main's
     * place in its 2 MB, as the code's end above: the DSi's constants were four pages, and .data, .bss and the heap would
     * have moved with them) */
    . = ALIGN(0x200000) - 0x200000 + 0x1e9de4 >= . ? ALIGN(0x200000) - 0x200000 + 0x1e9de4 : ALIGN(0x200000) + 0x1e9de4;
}
.data : {
    /* (the unwind tables lie between, and are smaller by the DSi's functions. 0x600 in a page: written without the
     * pins' "- 0x1000", which at a section's start is below it) */
    . = ALIGN(0x1000) >= . + 0xa00 ? ALIGN(0x1000) - 0xa00 : ALIGN(0x1000) + 0x600;
    EXCLUDE_FILE(*r3dx_*.o *snd_drv.o *snd_hle.o *snd_shadow.o *geom_arm.o) *(.data .data.* .gnu.linkonce.d.*)
    *geom_arm.o(.data .data.*)
    *snd_drv.o(.data .data.*) *snd_hle.o(.data .data.*) *snd_shadow.o(.data .data.*)
    *r3dx_*.o(.data .data.*)
}
.bss : {
    EXCLUDE_FILE(*r3dx_*.o *snd_drv.o *snd_hle.o *snd_shadow.o *arena_shim.o) *(.bss .bss.* .gnu.linkonce.b.*)
    EXCLUDE_FILE(*r3dx_*.o *snd_drv.o *snd_hle.o *snd_shadow.o) *(COMMON)
    /* Issue #115: the heap (arena_shim.c). The Core is 85,056 bytes (83 KB) smaller, and what is allocated behind it
     * (the block tables, the JIT's) lies that much lower: the ARM7's tables came into the megabyte that the SRAM mover
     * splits into pages, whose entries they then cost in the TLB (nsmb, nsmb-map and nsmb-intro2 +0.4 to +0.6% at fewer
     * instructions). 0x10000 keeps all 21 scenes within noise (0x15000 was tested and regressed platinum/plat-door).
     * Only here, as above */
    . = . + 0x10000;
    *arena_shim.o(.bss .bss.*)
    nds_cold_bss_begin = .;
    *snd_drv.o(.bss .bss.* COMMON)
    *snd_hle.o(.bss .bss.* COMMON) *snd_shadow.o(.bss .bss.* COMMON)
    *r3dx_*.o(.bss .bss.* COMMON)
    . = nds_cold_bss_begin + ((. - nds_cold_bss_begin + 0xFFF) & ~0xFFF);
}

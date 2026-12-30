    /* perf/snd-hle2: the cold tail of the calculator's link (Ndless's ldscript: .text is *(.text), the init and fini
       arrays, then *(.text.*); .data is *(.rodata*) then *(.data*)). As cold_tail_arm.ld: everything but the cold
       objects (Makefile SND_COLD_SRCS) by the script's own rules in its order, then the cold objects, padded to whole
       4 KB pages (text, and read-only plus initialised data); their bss last in .bss. Makefile appends this file to
       hot_sections.ld into build/gen/hot_sections_tns.ld. */
    EXCLUDE_FILE(*r3dx_*.o *snd_drv.o *snd_hle.o *snd_shadow.o) *(.text)
    KEEP(*(.text.crtn))
    KEEP(*(SORT_BY_INIT_PRIORITY(.init_array.*)))
    KEEP(*(.init_array))
    KEEP(*(.fini_array))
    KEEP(*(SORT_BY_INIT_PRIORITY(REVERSE(.fini_array.*))))
    /* EXP-0118: in the link's order the rasteriser's C files (r3df_*.o) lie before the CPU core, the GPU and memory. What
     * is behind them, and what is behind memory.o, begins at a page offset of its own (main's at 6aa0cfc), so that no
     * change of theirs moves it to other sets of the instruction cache: tools/speed/moved.py checks it. */
    EXCLUDE_FILE(*r3dx_*.o *snd_drv.o *snd_hle.o *snd_shadow.o *v35_codec.o *prof.o *jit_tpl.o *src/noods/*.o
                 *ndma.o *sd_mmc.o *save_states.o *src/noods/core/settings.o *noods_core.o *rtc_fixed.o *interp_glue.o *src/video/geom/*.o *prof_core.o *jit_tpl_dev.o *_arm.o *jit_stubs.o *clock_switch_nspire.o *.a:*) *(.text.*)
    . = ALIGN(0x1000) - 0x1000 + 0x97c >= . ? ALIGN(0x1000) - 0x1000 + 0x97c : ALIGN(0x1000) + 0x97c;
    EXCLUDE_FILE(*r3dx_*.o *snd_drv.o *snd_hle.o *snd_shadow.o *src/noods/core/hle/*.o *src/noods/core/io/*.o *src/noods/core/memory/*.o
                 *ndma.o *sd_mmc.o *save_states.o *src/noods/core/settings.o *noods_core.o *rtc_fixed.o *interp_glue.o *src/video/geom/*.o *prof_core.o *jit_tpl_dev.o *_arm.o *jit_stubs.o *clock_switch_nspire.o *.a:*) *(.text.*)
    /* Issue #101: and what is behind the CPU core, the GPU and the 3D of NooDS (main's at 1b09bd6): rockwrestler's loop runs
     * through Ipc::writeIpcSync, and lost 17% when that moved by 304 bytes against the page */
    . = ALIGN(0x1000) - 0x1000 + 0x36c >= . ? ALIGN(0x1000) - 0x1000 + 0x36c : ALIGN(0x1000) + 0x36c;
    EXCLUDE_FILE(*r3dx_*.o *snd_drv.o *snd_hle.o *snd_shadow.o *src/noods/core/memory/dma.o *src/noods/core/memory/memory.o
                 *ndma.o *sd_mmc.o *save_states.o *src/noods/core/settings.o *noods_core.o *rtc_fixed.o *interp_glue.o *src/video/geom/*.o *prof_core.o *jit_tpl_dev.o *_arm.o *jit_stubs.o *clock_switch_nspire.o *.a:*) *(.text.*)
    /* ... and what is behind cartridge.o (issue #92 made it 1 KB longer) */
    . = ALIGN(0x1000) - 0x1000 + 0x5b0 >= . ? ALIGN(0x1000) - 0x1000 + 0x5b0 : ALIGN(0x1000) + 0x5b0;
    EXCLUDE_FILE(*r3dx_*.o *snd_drv.o *snd_hle.o *snd_shadow.o
                 *ndma.o *sd_mmc.o *save_states.o *src/noods/core/settings.o *noods_core.o *rtc_fixed.o *interp_glue.o *src/video/geom/*.o *prof_core.o *jit_tpl_dev.o *_arm.o *jit_stubs.o *clock_switch_nspire.o *.a:*) *(.text.*)
    . = ALIGN(0x1000) - 0x1000 + 0x9f0 >= . ? ALIGN(0x1000) - 0x1000 + 0x9f0 : ALIGN(0x1000) + 0x9f0;
    EXCLUDE_FILE(*r3dx_*.o *snd_drv.o *snd_hle.o *snd_shadow.o
                 *geom_core_arm.o *core_stack_arm.o *jit_stubs.o *jit_tpl_arm.o *clock_switch_nspire.o *.a:*) *(.text.*)
    . = ALIGN(0x1000) - 0x1000 + 0xb44 >= . ? ALIGN(0x1000) - 0x1000 + 0xb44 : ALIGN(0x1000) + 0xb44;
    EXCLUDE_FILE(*r3dx_*.o *snd_drv.o *snd_hle.o *snd_shadow.o) *(.text.*)
    /* perf/layout: the cold block, and so .rodata, .data and .bss after it, starts at a fixed offset in its 4 KB page
       whatever the code before it weighs (0x26c: master 6e0b3bf's own offset in this link), so that a change of
       code layout does not move the data's cache sets with it (DEVNOTES "Code layout", perf/layout) */
    . = ALIGN(0x1000) - 0x1000 + 0x26c >= . ? ALIGN(0x1000) - 0x1000 + 0x26c : ALIGN(0x1000) + 0x26c;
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
       (sound/r4 4) at 0x9dc in its 4 KB page (as cold_tail_arm.ld: r3df_sp_vals sits at 0xd7c..0xfec, clear of
       r3df_side_make at 0x400..0x737 in the 4-way I-cache, instead of overlapping it at 0x3c0). */
    . = ALIGN(0x1000) - 0x1000 + 0x9dc >= . ? ALIGN(0x1000) - 0x1000 + 0x9dc : ALIGN(0x1000) + 0x9dc;
    nds_small_begin = .;
    *(.r3dsmall) *(.r3dsmall.test) *(.r3dsmall.tro)
    /* (integ/r2 review 12) the one size this block keeps: this code past it moves everything after the block */
    ASSERT(. <= nds_cold_begin + 0xF000, "cold code (snd_drv, snd_hle, snd_shadow) past its fixed 60 KB");
    nds_small_end = .;
    /* EXP-0102: code added in the fixed block's spare room (scan_join.h NDS_COLD_FN), so that nothing else moves */
    *(.jitcold)
    /* (perf/snd-hle2 4) a fixed 60 KB, as cold_tail_arm.ld: what follows does not move with the cold code's size */
    . = MAX(., nds_cold_begin + 0xF000);
    /* .jitcold did not fit in the room left (sound code compiled without its profile is larger): whole pages more */
    . = nds_cold_begin + ((. - nds_cold_begin + 0xFFF) & ~0xFFF);
    nds_cold_end = .;
    /* EXP-0115: .palext (24 KB since W1.2's C++ fallbacks) is past the block's spare room: whole pages after it, as in
       cold_tail_arm.ld, so that the block keeps its fixed 60 KB (tools/calib/pgo.py checks it) */
    *g2d_lcd.o(.palext) *r3df_lcd.o(.palext) *r3df_raster.o(.palext) *r3df_span.o(.palext) *r3df_tex.o(.palext)
    . = ALIGN(0x1000) - 0x1000 + 0x1c0 >= . ? ALIGN(0x1000) - 0x1000 + 0x1c0 : ALIGN(0x1000) + 0x1c0;   /* (EXP-0118: as above) */
    EXCLUDE_FILE(*r3dx_*.o *r3df_palette_arm.o) *(.palext)
    *r3df_palette_arm.o(.palext)
    . = ALIGN(0x1000) - 0x1000 + 0xdb4 >= . ? ALIGN(0x1000) - 0x1000 + 0xdb4 : ALIGN(0x1000) + 0xdb4;
    *(.coldend)   /* EXP-0117: the NitroSDK templates (src/core/jit/jit_tpl_arm.S) */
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
    . = nds_cold_end + ((. - nds_cold_end + 0xFFF) & ~0xFFF);
}
.data : {
    EXCLUDE_FILE(*r3dx_*.o *snd_drv.o *snd_hle.o *snd_shadow.o) *(.rodata*)
    EXCLUDE_FILE(*r3dx_*.o *snd_drv.o *snd_hle.o *snd_shadow.o *geom_arm.o) *(.data*)
    *geom_arm.o(.data*)
    nds_cold_ro_begin = .;
    *snd_drv.o(.rodata* .data*) *snd_hle.o(.rodata* .data*) *snd_shadow.o(.rodata* .data*)
    *r3dx_*.o(.rodata* .data*)
    . = nds_cold_ro_begin + ((. - nds_cold_ro_begin + 0xFFF) & ~0xFFF);
}
.bss : {
    EXCLUDE_FILE(*r3dx_*.o *snd_drv.o *snd_hle.o *snd_shadow.o) *(.bss*)
    nds_cold_bss_begin = .;
    *snd_drv.o(.bss*)
    *snd_hle.o(.bss*) *snd_shadow.o(.bss*)
    *r3dx_*.o(.bss*)
    . = nds_cold_bss_begin + ((. - nds_cold_bss_begin + 0xFFF) & ~0xFFF);
}

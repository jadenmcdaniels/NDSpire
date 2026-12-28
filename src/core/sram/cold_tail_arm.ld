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
    EXCLUDE_FILE(*r3dx_*.o) *(.palext)
    /* EXP-0117: the NitroSDK templates (src/core/jit/jit_tpl_arm.S). Three pages, though two would do: where the heap
     * begins decides which of its pages share a set of the TLB. Two pages on, some hot ones of cvdos do, and it loses
     * 0.4 ms, as main does with two pages of nothing. Only here: on the calculator the heap is where the OS puts it */
    nds_tpl_begin = .;
    *(.coldend)
    . = MAX(., nds_tpl_begin + 0x2800);
    /* EXP-0118: the rasteriser's new code, behind all that main had: .palextx, and r3dx_* (Makefile R3DX_SRCS), whose data
     * is last in .rodata, .data and .bss too */
    *(.palextx)
    *r3dx_*.o(.palext .text .text.*)
    /* EXP-0118: the new code is ten pages. .rodata, .data, .bss and the heap move on by 2 MB at a time, so that the TLB sees
     * them as before: its 32 sets are taken by the number of the 4 KB or 64 KB page, and a megabyte the SRAM mover maps
     * (hot .bss, the Core) is split in such pages, so what else lies in it costs entries too. Ten pages on, or 32, some
     * hot blocks of the heap come to lie in a split megabyte: mkds-boot then has 4 times the TLB misses and loses
     * 0.6 ms at equal instructions. Only here, as above */
    . = nds_cold_end + 0x9000 + ((MAX(., nds_cold_end + 0x9000) - nds_cold_end - 0x9000 + 0x1FFFFF) & ~0x1FFFFF);
}
.rodata : {
    EXCLUDE_FILE(*r3dx_*.o *snd_drv.o *snd_hle.o *snd_shadow.o) *(.rodata .rodata.* .gnu.linkonce.r.*)
    nds_cold_ro_begin = .;
    *snd_drv.o(.rodata .rodata.*) *snd_hle.o(.rodata .rodata.*) *snd_shadow.o(.rodata .rodata.*)
    *r3dx_*.o(.rodata .rodata.*)
    . = nds_cold_ro_begin + ((. - nds_cold_ro_begin + 0xFFF) & ~0xFFF);
}
.data : {
    EXCLUDE_FILE(*r3dx_*.o *snd_drv.o *snd_hle.o *snd_shadow.o *geom_arm.o) *(.data .data.* .gnu.linkonce.d.*)
    *geom_arm.o(.data .data.*)
    *snd_drv.o(.data .data.*) *snd_hle.o(.data .data.*) *snd_shadow.o(.data .data.*)
    *r3dx_*.o(.data .data.*)
}
.bss : {
    EXCLUDE_FILE(*r3dx_*.o *snd_drv.o *snd_hle.o *snd_shadow.o) *(.bss .bss.* .gnu.linkonce.b.*)
    EXCLUDE_FILE(*r3dx_*.o *snd_drv.o *snd_hle.o *snd_shadow.o) *(COMMON)
    nds_cold_bss_begin = .;
    *snd_drv.o(.bss .bss.* COMMON)
    *snd_hle.o(.bss .bss.* COMMON) *snd_shadow.o(.bss .bss.* COMMON)
    *r3dx_*.o(.bss .bss.* COMMON)
    . = nds_cold_bss_begin + ((. - nds_cold_bss_begin + 0xFFF) & ~0xFFF);
}

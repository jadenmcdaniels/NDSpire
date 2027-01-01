/* M7: the hot stretch the SRAM mover remaps (src/core/sram/sram.c, DEVNOTES "M7 on-chip SRAM").
   Wave 4 ranking, reordered within the same pages using Wave 7 fetch traces, re-ranked in EXP-0115 on two runs each of
   Platinum, NSMB and MKDS (tools/speed/sram_rank.sh), without a loss for any other bench scene. Passed to the link as
   --section-ordering-file (ld 2.43 or later): these statements come first in .text. */
.text : {
  *crt0.o(.text)
    /* Fit the idle-line range and its checks before the page-aligned hot stretch. */
    *(.text._ZN3Gpu14rangeIdleLinesEjjRjPKjj)
    *(.text._ZZN3Gpu14rangeIdleLinesEjjRjPKjjENKUljE_clEj)
    *(.text._ZNK13Gpu3DRenderer11canFastNoopEi)
  . = ALIGN(0x1000);
  KEEP(*(.text.nds_hot_begin))
  *(.text._ZN3Dma11writeDmaSadEijj)
  *(.text._ZN3Gpu11scanline355Ev)
  *(.text.jit_head.constprop.0)
  *(.text.v35_decode)
  *(.text._ZN11Interpreter8writeIrfEjj)
  *(.text.interp_scan_arm_lse_hot)
  . = MAX(., nds_hot_begin + 0x400);
  *(.text._ZZN4CoreC4ENSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEEES5_iiiiiiiiENUlPviE8_4_FUNES6_i)
  *(.text._ZZN4CoreC4ENSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEEES5_iiiiiiiiENUlPviE7_4_FUNES6_i)
  *(.text._ZN4Core8scheduleE9SchedTaskj)
  *(.text._ZN3Spu9runSampleEv)
  *(.text.jit_hle_irq_enter)
  *(.text.interp_g_irq_fast)
  *(.text.interp_scan_arm_cls0_hot)
  . = MAX(., nds_hot_begin + 0x11b0);
  *(.text._ZN3Dma10readDmaCntEi)
  *(.text._ZN5Gpu3D7gxDrainEv)
  *(.text._ZN3Gpu11scanline256Ev)
  . = MAX(., nds_hot_begin + 0x18fc);
  *(.text._ZN5Gpu3D5wsAddEv)
  *(.text.interp_g_irq_check)
  . = MAX(., nds_hot_begin + 0x1a5c);
  *(.text._ZN5Gpu3D12beginVtxsCmdEj)
  *(.text._ZN3Dma11writeDmaCntEijj)
  *(.text._ZN3Dma11writeDmaDadEijj)
  *(.text._ZZN4CoreC4ENSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEEES5_iiiiiiiiENUlPviE14_4_FUNES6_i)
  *(.text.memcpy)
  *(.text._ZN3Spu11deferSampleEv)
  *(.text._ZN11Interpreter7writeIeEjj)
  *(.text.interp_scan_arm_rd15)
  . = MAX(., nds_hot_begin + 0x2148);
  *(.text._ZN6Timers11writeTmCntLEitt)
  *(.text._Z17blk_dl_mark_pagesP4Corejj)
  *(.text.memset)
  *(.text.jit_drv_after_c)
  *(.text.interp_jit_peek)
  *(.text._ZN11Interpreter13sendInterruptEi)
  *(.text.t2a_ldr_lit)
  . = MAX(., nds_hot_begin + 0x24ac);
  *(.text._ZN11Interpreter16sendInterruptActEv)
  . = MAX(., nds_hot_begin + 0x256c);
  *(.text.jit_resume_peek)
  *(.text.jit_step_post)
  *(.text._ZN3Dma10gxFifoFastEiiiiRi)
  *(.text._ZN3Dma8gxFifoDlEijjRi)
  *(.text._ZN11Interpreter4haltEi)
  *(.text._ZN11Interpreter9unhaltActEi)
  *(.text._ZN3Spu12windowSelectEjRiS0_)
  *(.text._ZN5Gpu3D10readSettleEv)
  *(.text.jit_c_msr)
  *(.text._ZN7BlkGlue9memo_taskEPvi)
  *(.text._ZN5Gpu3D9addVertexEv)
  *(.text.jit_drv_slice_c)
  *(.text._ZN5Gpu3D8gxqCloseEv)
  . = MAX(., nds_hot_begin + 0x34f4);
  *(.text.interp_jit_find)
  *(.text._ZZN4CoreC4ENSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEEES5_iiiiiiiiENUlPviE_4_FUNES6_i)
  *(.text.thumb_to_arm)
  . = MAX(., nds_hot_begin + 0x3680);
  *(.text._ZN5Gpu3D15processVerticesEv)
  *(.text._ZN3Spu10deferEventEv)
  *(.text.jit_indirect)
  *(.text.geom_matmul43_in_arm)
  *(.text.geom_matmul_arm)
  *(.text._ZN5Gpu3D12gxqMaybeOpenEv)
  *(.text._ZN5Gpu2D11writeBgHOfsEitt)
  *(.text._Z16blk_on_interruptP4Corei)
  *(.text.t2a_shimm)
  . = MAX(., nds_hot_begin + 0x3ea8);
  *(.text.spu_batch_arm)
  *(.text._ZN5Gpu3D13writeGxFifo32Ej)
  *(.text.jit_c_mem)
  *(.text._ZN5Gpu3D7lazyRunEPKjS1_)
  *(.text.t2a_ldst_sp)
  . = MAX(., nds_hot_begin + 0x4e40);
  *(.text._ZN5Gpu3D9normalCmdEj)
  *(.text._ZN5Gpu3D10gxIrqLevelEv)
  *(.text.interp_scan_thumb_bc)
  . = MAX(., nds_hot_begin + 0x5160);
  *(.text._ZN5Gpu3D10addPolygonEv)
  *(.text._ZN5Gpu3D11mtxScaleCmdEPKj)
  *(.text.__udivmoddi4)
  *(.text._ZN3Dma16scheduleTransferEi)
  *(.text._ZN5Gpu3D15execCommandSlowEjjPKj)
  *(.text._ZN6Timers10readTmCntLEi)
  *(.text._ZN5Gpu3D9directRunEPKjS1_)
  *(.text._ZN5Gpu2D15skipScanlineOutEi)
  *(.text.geom_clip_check)
  *(.text.jit_step)
  *(.text._ZN5Gpu3D8tryDlRefEjPKjj)
  *(.text.interp_scan_thumb_br)
  . = MAX(., nds_hot_begin + 0x75e4);
  *(.text.jit_memo_ok)
  *(.text._ZN6SndHle4rd32Ej)
  *(.text._ZN5Gpu3D10directFastEPKjS1_jRb)
  *(.text._ZN5Gpu3D11writeGxStatEjj)
  *(.text.interp_scan_arm_hi)
  . = MAX(., nds_hot_begin + 0x849c);
  *(.text._ZN3Spu11startWindowEv)
  . = MAX(., nds_hot_begin + 0x8dd0);
  *(.text._ZN5Gpu3D7lazyEndEj)
  . = MAX(., nds_hot_begin + 0x90b0);
  *(.text._ZN5Gpu3D11writeGxFifoEjj)
  *(.text._Z14blk_vram_guardP4Core)
  *(.text.interp_g_write)
  *(.text._ZN3Dma8transferEi)
  *(.text.interp_scan_thumb_hi)
  . = MAX(., nds_hot_begin + 0xa3bc);
  *(.text._ZN7DivSqrt10squareRootEv)
  *(.text.t2a_ldst_imm)
  . = MAX(., nds_hot_begin + 0xa54c);
  *(.text._ZN5Gpu3D11runCommandsEv)
  *(.text.interp_scan_thumb_back)
  . = MAX(., nds_hot_begin + 0xb044);
  *(.text._Z14spu_defer_wakeP4Core)
  *(.text._ZN5Gpu3D12writeMtxModeEjj)
  *(.text._ZN7DivSqrt6divideEv)
  *(.text._ZN5Gpu3D12mtxLoad43CmdEPKj)
  *(.text._ZN5Gpu3D13gxDrainIfNeedEv)
  *(.text._ZN5Gpu3D15clipPolygonSlowEi)
  *(.text._ZN5Gpu3D17writeGxFifo32WordEj)
  *(.text.t2a_mov_cmp_imm)
  . = MAX(., nds_hot_begin + 0xbe18);
  *(.text._ZZN4CoreC4ENSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEEES5_iiiiiiiiENUlPviE3_4_FUNES6_i)
  *(.text._ZN5Gpu3D11mtxTransCmdEPKj)
  *(.text._ZN5Gpu3D8addEntryE5Entry.isra.0)
  *(.text._ZN5Gpu3D13mtxRestoreCmdEj)
  *(.text.interp_set_cpsr)
  *(.text._ZL8g2dGet3dPvi)
  *(.text.jit_c_fallback)
  *(.text._ZN5Gpu3D14geomNormalSlowEj)
  *(.text._ZN5Gpu3D11skipCommandEjjj)
  nds_kspan_room = .;
  *(.text.jit_g_write)
  *(.text.interp_scan_block)
  . = MAX(., nds_kspan_room + 0x2c8);
  *(.text._ZN5Gpu3D11clipPolygonEP6VertexS1_Ph)
  *(.text._ZN5Gpu3D10directSkipEv)
  . = MAX(., nds_hot_begin + 0xe068);
  *(.text._ZN5Gpu3D11skipRunLazyEPKjS1_Pj)
  *(.text._ZN5Gpu3D13writeTexCoordEjj)
  *(.text.interp_host)
  *(.text._Z11g2dFlushAllP4Corei)
  *(.text._ZN5Gpu3D11writeMtxPopEjj)
  *(.text.*jit_tk_*)
  *(.text._ZN3Spu8deferMixEj)
  *(.text._ZN6SndDrv3iowEjij)
  *(.text.g2d_pages_ensure)
  KEEP(*(.text.nds_hot_end))
    *(.text._ZZN5Gpu3D15clipPolygonSlowEiENKUlbiP6VertexS1_E_clEbiS1_S1_)
    /* Keep helpers with fewer misses per byte in the space before the page-aligned raster group.
       jit_c_fallback (2,420 B) stays here in PGO=0 so the unprofiled stretch fits within 64 KB (0x10000);
       pgo.py restores it inside the stretch when PGO shrinks Dma::transfer / lazyEnd / interp_glue. */
    *(.text._ZN7BlkGlue8memo_irqEP4Core)
    *(.text.geom_replay_hot)
    *(.text._ZN3Spu12windowSampleEv)
    *(.text._ZN3Spu9outputRunEPKij)
    *(.text._ZN3Spu12outputSampleEii)
    *(.text.interp_blk_lits_ok)
    *(.text._ZNK9GeomDiv323divEx)
    *(.text.jit_exit_at)
    *(.text.geom_matmul33_in_arm)
    nds_ras1 = .;
    *(.text.r3df_w3_cross_span .text.r3df_w3_cross_span.*)
    . = MAX(., nds_ras1 + 0x48);
    *(.text.jit_c_hle_la)
    *(.text._Z17blk_on_code_writeP4CorePhij)
    *(.text._ZN5Gpu3D10rgb5ToRgb6Et)
    *(.text._ZN5Gpu3D10skipMatrixEjjj)
    *(.text._ZN6Timers8overflowEi)
    *(.text._ZN6Timers11writeTmCntHEitt)
    *(.text.r3df_k_mod_8l .text.r3df_k_mod_8l.*)
  /* Warm groups (December 5): code that is not in the fast stretch but runs every line or polygon, kept together in a
     fixed order so that unrelated code no longer moves it around the 16 KB instruction cache (FINDINGS "Placement of
     warm code"). Normal memory; not part of the remapped pages. Indented by four spaces on purpose:
     tools/speed/sram_hot.py --keep and tests/suites/tns_link read only the two-space lines (the stretch). sram_rank.sh
     writes this file anew and drops these groups: put them back after a re-rank. Each group starts on a 4 KB boundary
     (one way of the instruction cache), so a change in the stretch or in one group does not move the others; add to a
     group at its end. */
    . = ALIGN(0x1000);
  /* Raster walker, frame setup and span kernels. Keep the W side helpers with the stepping loop. */
    *(.text.r3df_band_poly .text.r3df_band_poly.*)
    *(.text.r3df_factor_run .text.r3df_factor_run.*)
    *(.text.r3df_lin_run .text.r3df_lin_run.*)
    *(.text.r3df_side_values .text.r3df_side_values.*)
    *(.text.r3df_walk_line .text.r3df_walk_line.*)
    *(.text.r3df_draw_span .text.r3df_draw_span.*)
    *(.text.r3df_w2_lines_arm)
    *(.text.r3df_w2_side_vals .text.r3df_w2_side_vals.*)
    *(.text.r3df_w2_side_x .text.r3df_w2_side_x.*)
    *(.text.r3df_pal_blend .text.r3df_pal_blend.*)
    *(.text.r3df_w2_band_arm)
    *(.text.r3df_k_gour_8l .text.r3df_k_gour_8l.*)
    *(.text.r3df_k_white_8p .text.r3df_k_white_8p.*)
    *(.text.r3df_k_white_8w_f .text.r3df_k_white_8w_f.*)
    *(.text.r3df_k_gour_8w_f .text.r3df_k_gour_8w_f.*)
    *(.text.r3df_k_white_8l .text.r3df_k_white_8l.*)
    *(.text.r3df_k_white_16w .text.r3df_k_white_16w.*)
    *(.text.r3df_k_gour_8w .text.r3df_k_gour_8w.*)
    *(.text.r3df_k_white_8w .text.r3df_k_white_8w.*)
    *(.text.r3df_k_trans_8p .text.r3df_k_trans_8p.*)
    *(.text.r3df_palette_slow)
    /* EXP-0115: a fixed offset in the 4 KB page (one way of the instruction cache), whatever the code before it weighs */
    . = ALIGN(0x1000) - 0x1000 + 0xaf0 >= . ? ALIGN(0x1000) - 0x1000 + 0xaf0 : ALIGN(0x1000) + 0xaf0;
    *(.text.r3df_frame .text.r3df_frame.*)
    *(.text.r3df_w3_side_vals_w .text.r3df_w3_side_vals_w.*)
    . = MAX(., ALIGN(0x1000) - (0x1000 - 0x6c0));
    *(.text.r3df_w3_lines_arm)
    *(.text.r3df_w3_side_step_c .text.r3df_w3_side_step_c.*)
    *(.text.r3df_trans8_eqw_flatzt_arm)
    *(.text.r3df_spw_white8_arm)
    *(.text.r3df_spw_white16_arm)
    *(.text.r3df_k_gour_16w .text.r3df_k_gour_16w.*)
    *(.text.r3df_k_white_16w_f .text.r3df_k_white_16w_f.*)
    . = ALIGN(0x1000);
  /* 2d */
    *(.text.g2d_draw_line)
    *(.text.g2d_bg_text)
    *(.text._ZN5Gpu2D8flushDueEv)
    *(.text.g2d_bg_ext)
    *(.text.g2d_obj_paint)
    *(.text.g2d_run8f_arm)
    /* dec05 twod: the per-line code of a line that is the 3D line again and leaves turned (flushDue -> g2d_d3_again;
       stripLine -> stripFirst -> g2d_turn2_arm); stripLine left the stretch at its December 5 re-rank */
    *(.text.g2d_d3_again)
    *(.text._ZN3Gpu9stripLineEiiPKj)
    *(.text._ZN3Gpu10stripFirstEiiPKj)
    *(.text.g2d_turn2_arm)
    /* dec09-2dcache: batched 16-bit RGB565 strip renderer and its ARMv5 kernels (at end of 2D warm group) */
    *(.text.g2d_batch_565)
    *(.text.g2d_strip8basef_565_arm)
    *(.text.g2d_strip8f_565_arm)
    *(.text.g2d_strip4f_565_arm)
    *(.text.g2d_turn2_565_arm)
    *(.text.g2d_turn4_565_arm)
    *(.text.g2d_bg_3d_copy_565_arm)
    *(.text.g2d_bg_3d_win_565_arm)
    *(.text.g2d_bg_3d_over_565_arm)
    *(.text.g2d_obj4f_565_arm)
    *(.text.g2d_obj8f_565_arm)
    *(.text.g2d_obj4fw_565_arm)
    *(.text.g2d_obj4f_wmask_arm)
    *(.text.g2d_touch_lines_arm)
    *(.text.g2d_f_paint_text_strip)
    *(.text.g2d_f_paint_ext_id_strip)
    *(.text.g2d_f_obj_paint_565)
    *(.text.g2d_layered)
    . = ALIGN(0x1000);
  /* geom */
    *(.text._ZN5Gpu3D15writeGxFifoSlowEj)
    *(.text._ZN5Gpu3D8skimSlowEjjj)
    *(.text._ZNK5Gpu3D11lightOfSpecEiii)
    *(.text._ZN5Gpu3D7skimRunEj)
    *(.text._ZN5Gpu3D12mtxMult43CmdEPKj)
    *(.text._ZN5Gpu3D9skimLoopCEPK5EntryRjjS3_S3_b)
    *(.text._ZN5Gpu3D10boxTestCmdEPKj)
    *(.text._ZN5Gpu3D8skimPlayEPKNS_8SkimSlotE)
    *(.text._ZN5Gpu3D17readClipMtxResultEi)
    *(.text._ZN5Gpu3D8skimExitEv)
    . = ALIGN(0x1000) - 0x1000 + 0xe40 >= . ? ALIGN(0x1000) - 0x1000 + 0xe40 : ALIGN(0x1000) + 0xe40;
    *(.text._ZN5Gpu3D14skimTrailBeginEv)
    *(.text._ZN13Gpu3DRenderer7getLineEi)
    *(.text._ZN5Gpu3D12mtxMult33CmdEPKj)
    /* dec05 geom round 2: the lazy path's delivery and the build at the swap; writeGxStat left the stretch to make room */
    *(.text._ZN5Gpu3D15writeGxFifoLazyEj)
    *(.text._ZN5Gpu3D13materialiseInEv)
    /* Put skimStream in the gap before replay. Together they occupy more than one 4 KB page. */
    *(.text._ZN5Gpu3D10skimStreamEPKhRPKjjj)
    nds_shapes_room = .;
    *(.text.r3df_scan_shapes.constprop.0)
    . = MAX(., nds_shapes_room + 0xa84);
    *(.text._ZN5Gpu3D10finishListEv)
    . = ALIGN(0x1000);
    *(.text._ZN5Gpu3D6replayEii)
    /* The memo helper fits after replay and frees space in the display-list group. */
    *(.text.memo_access)
    . = ALIGN(0x1000);
  /* perf/layout: plain .text's hot code in call-chain order (tools/speed/text_order.py: the input sections that hold
     97% of the unnamed code's I-misses or run 1,000 instructions a frame, C3 clusters of up to 4 KB along their
     heaviest calls, densest first). The first group was reordered for cache conflicts between the W walker,
     span setup and indexed band loop. The rest of plain .text follows in the link's own
     order. text_order.py writes this group anew after a re-rank (TESTING "Code layout"). */
    nds_ras2 = .;
    *(.text.r3df_p2b_gour_arm)
    *(.text.r3df_mask_w0_arm)
    *(.text.r3df_tex_reset_happened .text.r3df_tex_reset_happened.*)
    *(.text.r3df_p2b_white_arm)
    *(.text.r3df_p1_w0_arm)
    *(.text.r3df_p2a_o16_arm)
    *(.text.r3df_p2a_o8f_arm)
    . = MAX(., nds_ras2 + 0x500);
    *(.text.g2d_row565_arm)
    nds_ras3 = .;
    *(.text.r3df_scan_slow .text.r3df_scan_slow.*)
    *(.text.r3df_fill_words_arm)
    *(.text.r3df_scan_band_arm)
    *(.text.r3df_p1_w8_arm)
    *(.text.r3df_p1_w4_arm)
    . = MAX(., nds_ras3 + 0x11a4);
    *(.text._ZN5Gpu3D11texCoordCmdEj)
    nds_ras4 = .;
    *(.text.r3df_scan_finish .text.r3df_scan_finish.*)
    *(.text.r3df_p2b_mod_arm)
    *(.text.r3df_scan_insert .text.r3df_scan_insert.*)
    . = MAX(., nds_ras4 + 0x4b0);
    *(.text.jit_block_at)
    *(.text.r3df_w3_band_arm)
    *(.text.r3df_w2_step_init .text.r3df_w2_step_init.*)
    *(.text.r3df_w3_side_make_w .text.r3df_w3_side_make_w.*)
    *(.text.r3df_copy_cov_arm)
    . = ALIGN(0x1000) - 0x1000 + 0x5ac >= . ? ALIGN(0x1000) - 0x1000 + 0x5ac : ALIGN(0x1000) + 0x5ac;
    *(.text._ZN5Gpu3D14lightVectorCmdEj)
    nds_ras5 = .;
    *(.text.r3df_scan_opaque .text.r3df_scan_opaque.*)
    *(.text.r3df_udiv .text.r3df_udiv.*)
    *(.text.r3df_p2a_t8f_arm)
    *(.text.r3df_p2a_o8_arm)
    *(.text.r3df_copy_band .text.r3df_copy_band.*)
    *(.text.r3df_scan_edge .text.r3df_scan_edge.*)
    *(.text.r3df_scan_level .text.r3df_scan_level.*)
    *(.text.r3df_frame_setup .text.r3df_frame_setup.*)
    *(.text.r3df_palette_band_arm)
    *(.text.r3df_classify .text.r3df_classify.*)
    *(.text.r3df_source_hash .text.r3df_source_hash.*)
    *(.text.r3df_prep_band .text.r3df_prep_band.*)
    . = MAX(., nds_ras5 + 0x2ecc);
    *(.text.memcmp)
    *(.text._ZN6Memory12onVideoWriteEbj)
    nds_ras6 = .;
    *(.text.r3df_p2b_trans_arm)
    *(.text.r3df_p2a_o16f_arm)
    *(.text.r3df_scan_sides .text.r3df_scan_sides.*)
    *(.text.r3df_tex_frame_begin .text.r3df_tex_frame_begin.*)
    *(.text.r3df_scan_quad .text.r3df_scan_quad.*)
    *(.text.r3df_scan_reduce_arm)
    . = MAX(., nds_ras6 + 0x1210);
    /* Keep r3df_side_make clear of r3df_sp_ilin/r3df_sp_vals/r3df_small_poly I-cache sets. */
    *(.text._ZN5Gpu3D11replayQuadsEPNS_7DlChunkEPKhPKj)
    . = ALIGN(0x1000) - 0x1000 + 0x400 >= . ? ALIGN(0x1000) - 0x1000 + 0x400 : ALIGN(0x1000) + 0x400;
    nds_ras7 = .;
    *(.text.r3df_side_make .text.r3df_side_make.*)
    . = MAX(., nds_ras7 + 0x350);
    *(.text._ZNK6SndDrv4dbsqEj.isra.0)
    *(.text._ZL17intersectionPlanePK6VertexS1_iii)
    *(.text._ZN3Spu9chanBatchEijPi)
    *(.text.r3df_hash_tex_range .text.r3df_hash_tex_range.*)
    /* Keep the display-list replay chain on a 1 KB boundary. */
    . = ALIGN(0x1000);
    *(.text._ZN5Gpu3D11replayDlRefEjiPKhS1_PKj)
    *(.text._ZN5Gpu3D13replayDlRangeEPKhjjPKjj)
    *(.text._ZN5Gpu3D14dlApplySummaryERKNS_6DlExitEj)
    *(.text._ZNK5Gpu3D17dlNextBreaksStripEPKhS1_PKj)
    nds_ras8 = .;
    *(.text.r3df_scan_frame .text.r3df_scan_frame.*)
    . = MAX(., nds_ras8 + 0x1124);
    *(.text.g2d_f_d3_is_full)
    *(.text.r3df_k_mask_pw_c .text.r3df_k_mask_pw_c.*)
    /* Start the next group on a cache way boundary even when replay changes size. */
    . = ALIGN(0x1000);
    nds_ras9 = .;
    *(.text.r3df_mask_w4_arm)
    . = MAX(., nds_ras9 + 0xe4);
    *(.text.interp_an_fetch)
    *(.text.geom_skim_stream)
    *(.text._ZN5Gpu3D9skimEnterEv.part.0)
    nds_ras10 = .;
    *(.text.r3df_finish_line .text.r3df_finish_line.*)
    *(.text.r3df_w2_mask .text.r3df_w2_mask.*)
    . = MAX(., nds_ras10 + 0x2f8);
    *(.text._ZN3Gpu14batchIdleLinesEjjRj)
    *(.text._ZN10EventQueue6removeE9SchedTask.isra.0)
    *(.text._ZN6Memory13writeFallbackIjEEvbjT_)
    *(.text._ZN6Memory14updateVramMapsEv)
    *(.text._Z16blk_on_vram_slotP4Coreijj)
    *(.text.interp_tlb_clear)
    *(.text._ZN11Interpreter11getOpcode16Ev)
    nds_ras11 = .;
    *(.text.r3df_out_drawn .text.r3df_out_drawn.*)
    *(.text.r3df_scan_general .text.r3df_scan_general.*)
    . = MAX(., nds_ras11 + 0x13ac);
    *(.text._localeconv_r)
    nds_ras12 = .;
    *(.text.r3df_tex_get .text.r3df_tex_get.*)
    *(.text.an_dec_arm_in)   /* #115: in the room here */
    *(.text.an_dec_thumb_in)
    . = MAX(., nds_ras12 + 0x1814);
    *(.text.codes)
    *(.text._ZN10EventQueue12insertSortedERK10SchedEvent)
    *(.text.__sfvwrite_r)
    *(.text.memchr)
    *(.text.memmove)
    *(.text._ZN7BlkGlue8memo_tryEP4CoreP10interp_cpuR7MemoRecjPKj)
    *(.text._ZNK3Spu9memoApartEPKjj)
    *(.text._ZN7BlkGlue10memo_buildEP10interp_cpuR7MemoRec)
    *(.text._ZN7BlkGlue8memo_mapEPK10interp_cpuR7MemoRec)
    *(.text.g2d_f_build_wmask.constprop.0)
    *(.text.g2d_f_fill8.constprop.0)
    *(.text.g2d_f_fill8)
    *(.text.g2d_f_obj_win_spr.constprop.0)
    *_aeabi_ldivmod.o(.text)
    nds_ras13 = .;
    *(.text.r3df_walk_init .text.r3df_walk_init.*)
    . = MAX(., nds_ras13 + 0x418);
    *(.text.geom_skim_loop)
    *(.text.jit_memo_slice)
    *(.text.interp_run9)
    *(.text.memo_stepped)
    *(.text.memo_step)
    *(.text._ZN7BlkGlue11memo_finishEP10interp_cpu)
    *(.text._ZN7BlkGlue11memo_windowEP4CorejjRK7MemoRec)
    *(.text._ZN5Gpu3D14runVertexPairsEPK5Entryj)
    *(.text.emit_fields_c)
    *(.text.src_reg)
    *(.text.g2d_copy_arm)
    *(.text._ZNK5Gpu3D14dlBuildFrustumERNS_9DlFrustumE)
    . = ALIGN(0x1000) - 0x1000 + 0xc1c >= . ? ALIGN(0x1000) - 0x1000 + 0xc1c : ALIGN(0x1000) + 0xc1c;
    *(.text.jit_g_read)
    *(.text._ZN12CartridgeNds13readRomDataInEb)
    nds_ras14 = .;
    *(.text.r3df_k_trans_8l_f .text.r3df_k_trans_8l_f.*)   /* (r3df_k_generic was here: no scene spends time in it any more) */
    *(.text.r3df_k_gour_16l_f .text.r3df_k_gour_16l_f.*)
    . = MAX(., nds_ras14 + 0xdd4);
    *(.text.r3d_udiv_var)
    *(.text.g2d_f_emit_strip)
    *(.text.g2d_f_emit_single)
    *(.text.interp_find_slow)
    *(.text.interp_decode_raw)
    nds_ras15 = .;
    *(.text.r3df_k_mod_16w .text.r3df_k_mod_16w.*)
    . = MAX(., nds_ras15 + 0x554);
    *(.text.jit_c_block)
    . = . + 0x194;
    *(.text._ZN13Gpu3DRenderer14writeToonTableEitt)
    *(.text.emit_const.constprop.0)
    *(.text._ZN4Dldi8patchRomEPhjj)
    *(.text._ZN3Spu13writeSoundCntEijj)
    *(.text._ZN3Spu12rewindWindowEv)
    *(.text._ZN3Spu13updateFastCntEi)
    *(.text._ZN3Spu12startChannelEi)
    *(.text._ZN3Spu9deferExitEj)
    nds_an1 = .;   /* #115: the analyzer's two places keep their size, so that what follows stays where it was */
    *(.text.interp_scan_arm_mul_hot)
    *(.text.interp_scan_arm_rare)
    *(.text.interp_scan_fallback)
    *(.text.interp_scan_join_cold)
    *(.text.an_scan_block)
    *(.text.an_scan_block_join)
    *(.text.an_decode_arm)
    . = MAX(., nds_an1 + 0xc00);
    *(.text.jit_ioblk)
    *(.text.rotate_block)
    nds_ras16 = .;
    *(.text.r3df_p2_white8_arm)
    . = MAX(., nds_ras16 + 0x10c);
    nds_an2 = .;
    . = nds_an2 + 0x3a0;
    *(.text.t2a_body)
    *(.text.thumb_class)
    *(.text.an_decode_thumb)
    . = MAX(., nds_an2 + 0xc18);
    . = . + 0x168;   /* EXP-0118: a function of the rasteriser was here: what follows keeps its place */
    *(.text.jit_heat_end)
    *(.text.jit_kill_copy)
    *(.text.emit_addi.constprop.0)
    *(.text.g2d_f_copy16n)
    *(.text.classify.isra.0)
    *(.text._ZN12CartridgeNds15writeRomCmdOutLEbjj)
    *(.text._ZN12CartridgeNds15writeRomCmdOutHEbjj)
    *(.text.jit_g_gxfifo_run)
    *(.text._ZN5Gpu3D14writeGxFifoRunEPKjj)
    *(.text._ZN5Gpu3D8skipTestEjjPKj)
    *(.text._ZN5Gpu3D14mtxIdentityCmdEv)
    *(.text.interp_decode_arm)
    *(.text.__popcountsi2)
    *(.text.put_reg.constprop.0)
    *(.text._ZN5Gpu3D16updateLightTermsEv)
    *(.text._ZN5Gpu3D11directCatchEv)
    *(.text._ZN5Gpu3D9mtxPopCmdEj)
    *(.text._ZN5Gpu3D11mtxStoreCmdEj)
    *(.text._ZN7BlkGlue9code_pageEP10interp_ctxj)
    *(.text.rotate_frame)
    *(.text._ZN5Gpu3D14writeMtxLoad43Ejj)
    *(.text._ZN6Memory12readFallbackIjEET_bj)
    *(.text._ZN5Gpu3D16writeMtxIdentityEjj)
    *(.text.g2d_f_win_segs)
    *(.text.g2d_f_seg_paint)
    *(.text._ZN5Gpu3D7skipRunEPKjj)
    *(.text.jit_zone_compile)
    *(.text.jit_compile)
    *(.text.jit_write_code)
    *(.text._ZN5Gpu3D11dlApplyExitEPKNS_7DlEntryEb)
    *(.text._ZN5Gpu3D10dlSkipCmdsEPKhS1_PKj)
    *(.text._ZN5Gpu3D10dlCountVtxEj)
    *(.text._ZN5Gpu3D10mtxPushCmdEv)
    *(.text.g2d_f_flat_base)
    *(.text.interp_code_write)
    *(.text._ZN5Gpu3D11dlCloseOpenEv)
    *(.text._ZN6Memory13writeFallbackItEEvbjT_)
    *(.text._ZN5Gpu3D7dlBuildEPNS_7DlEntryEjjPKjj)
    *(.text._ZN5Gpu3D14writeMtxLoad44Ejj)
    *(.text._vfprintf_r)
    *(.text.fe_vblank)
    *(.text.spu_arm_adpcm)
    *(.text._ZN3Spu9stepAdpcmEij)
    *(.text._ZN3Spu8adpcmEndEiPNS_3HotERPKh)
    *(.text._ZN3Spu13stepAdpcmMoreEijPKh)
    . = ALIGN(0x1000) - 0x1000 + 0xe1c >= . ? ALIGN(0x1000) - 0x1000 + 0xe1c : ALIGN(0x1000) + 0xe1c;
    *(.text.jit_io7)
    *(.text._ZN3Spi11writeSpiCntEtt)
    *(.text._ZN3Gpu13writeDispStatEbtt)
    *(.text._ZN3Rtc7readRtcEv)
    *(.text._ZN3Rtc8writeRtcEh)
    *_udivsi3.o(.text)
    *(.text.jit_emit_block)
    . = . + 0xa8;   /* EXP-0117: what it lost: the code after it keeps its place */
    *(.text.jit_site_fill)
    *(.text.jit_rec_cycles)
    *(.text._Z15interp_run_noneR4Core)
    *(.text.interp_link_page)
    *(.text.interp_g_code_page)
    *(.text._ZN5Gpu3D10directPassEPKjS1_jRbb)
    *(.text.emit_branch)
    *(.text.add_exit)
    *(.text.emit_exit_code)
    *(.text.jit_run_single)
    *(.text.interp_g_running)
    *(.text.interp_g_tasks)
    *(.text.jit_drv_asm)
    *(.text.interp_g_jit_iod)
    *(.text.jit_flags_update)
    *(.text.nds_core_frame_count)
    *(.text.jit_heat_tick)
    *(.text.jit_sys_mem.constprop.0)
    *(.text.jit_leave_slow)
    *_divsi3.o(.text)
    nds_ras17 = .;
    *(.text.r3df_p2a_t8_arm)
    . = MAX(., nds_ras17 + 0x0);
    *(.text._ZN6Memory7ioRead9IjEET_j)
    *(.text._ZN5Gpu3D12writeMtxPushEjj)
    *(.text._ZN3Spu8deferRunEj.part.0)
    *(.text._ZN3Spu10windowEndsEj)
    *(.text._ZN13Gpu3DRenderer14writeDisp3DCntEtt)
    *(.text.interp_g_rhost)
    *(.text._ZN11Interpreter9interruptEv)
    *(.text.emit_bx)
    *(.text.emit_indirect)
    *(.text._ZN5Gpu3D13writeMtxScaleEjj)
    nds_ras18 = .;
    *(.text.r3df_scan_profile .text.r3df_scan_profile.*)
    *(.text.r3df_finish_direct .text.r3df_finish_direct.*)
    . = MAX(., nds_ras18 + 0xb34);
    *(.text.g2d_f_ext565)
    *(.text._ZN5Gpu3D15runCommandsSkipEv)
    *(.text.cond_close.part.0)
    nds_ras19 = .;
    *(.text.r3df_k_mod_8w_f .text.r3df_k_mod_8w_f.*)
    . = MAX(., nds_ras19 + 0x594);
    *(.text.interp_spsr)
    *(.text._ZN12CartridgeNds14writeAuxSpiCntEbtt)
    *(.text.timing_frame_mark)
    nds_ras20 = .;
    *(.text.r3df_k_gour_8l_f .text.r3df_k_gour_8l_f.*)
    . = MAX(., nds_ras20 + 0x4fc);
    *(.text._write)
    . = ALIGN(0x1000) - 0x1000 + 0x338 >= . ? ALIGN(0x1000) - 0x1000 + 0x338 : ALIGN(0x1000) + 0x338;
    *(.text._ZN3Gpu15scanline256FullEv)
    *(.text._ZN3Gpu9turnLatchEv)
    *(.text._ZN5Gpu2D7lineDueEib)
    *(.text.jit_run_nds)
    *(.text.romsrc_drive_stats_get)
    *(.text._ZN5Gpu2D7g2dSyncEv)
    *(.text.emit_block)
    *(.text.nds_core_audio_read)
    *(.text._ZN3Spu7tapReadEPsj)
    *(.text.interp_g_read)
    *(.text._ZN3Spu14memoMixDecodedEj)
    *(.text.putchar)
    *(.text.nds_core_frame_gen)
    *(.text._ZN3Gpu15scanline355FullEv)
    *(.text._ZN5Gpu2D15reloadRegistersEv)
    *(.text._ZN4Core8endFrameEv)
    *(.text._ZN7HleArm79fastFrameEv)
    *(.text._ZN3Gpu7turnEndEii)
    *(.text._ZN5Gpu3D16writePolygonAttrEjj)
    *(.text.g2d_f_get_state)
    *(.text._ZN5Gpu3D13writePlttBaseEjj)
    *(.text._ZN5Gpu3D18writeTexImageParamEjj)
    *(.text._ZN3Ipc16writeIpcFifoSendEbjj)
    *(.text._ZNK7HleArm712isFastActiveEv)
    *(.text._ZN7HleArm710fastTryIpcEjb)
    *(.text.nds_core_set_render_ahead)
    *(.text.nds_core_touch)
    *(.text._ZN5Gpu2D8writeBgXEijj)
    *(.text._ZN5Gpu2D8writeBgYEijj)
    *(.text._ZN3Spi12writeSpiDataEh)
    *(.text._ZN5Gpu2D9writeBgPAEitt)
    *(.text._ZN5Gpu2D9writeBgPBEitt)
    *(.text._ZN5Gpu2D9writeBgPCEitt)
    *(.text._ZN5Gpu2D9writeBgPDEitt)
    *(.text._ZN3Gpu14stripBatchDoneEiii)
    *(.text._ZN3Spu13writeSoundTmrEitt)
    *(.text._ZN5Gpu2D8flushOwnEi)
    *(.text.__swbuf_r)
    *(.text._fflush_r)
    *(.text._ZN6Memory8ioWrite9ItEEvjT_)
    *(.text._Z17interp_run_singleR4Corei)
    *(.text.interp_run_single_c)
    *(.text.nds_core_run)
    *(.text._ZN3Gpu9takeFrameEPPKj)
    *(.text._ZL14apply_input_toP4Core)
    *(.text._ZN5Input10releaseKeyEi)
    *(.text._ZN5Input13releaseScreenEv)
    *(.text._ZN3Gpu12planGeometryEv)
    *(.text._ZN3Spi10clearTouchEv)
    *(.text._ZN5Input8pressKeyEi)
    *(.text._ZN5Gpu3D8geomPlanEj)
    *(.text._ZN5Gpu3D7setSkipEb)
    *(.text._ZN5Gpu3D8snapTakeERNS_4SnapE)
    *(.text._ZN5Gpu3D9ringToRecEv)
    *(.text._ZN3Spu14updateFastLoopEi)
    *(.text._ZN6Memory12readFallbackItEET_bj)
    *(.text._ZN3Ipc15readIpcFifoRecvEb)
    *(.text._ZdlPv)
    *newlib_shim.o(.text)
    *(.text.present_model_frame)
    *(.text.present_model_sample)
    *(.text.nds_core_turned)
    *(.text.turn_next)
    *(.text.nds_core_set_turn)
    *(.text.platform_turn_target)
    *(.text.layout_places)
    *(.text._ZN5Gpu3D16writeSwapBuffersEjj)
    *(.text.layout_hud_rect)
    . = . + 0x52c;   /* EXP-0117: jit_sdk_find was here (jit_tpl.c now): what follows keeps its place */
    *(.text._ZN7HleArm715fastArm7IrqTaskEPvi)
    *(.text.interp_hle_irq)
    *(.text.interp_g_hle_irq_vector)
    *(.text._ZN5Gpu3D13writeMtxTransEjj)
    *(.text._ZN5Gpu2D12writeDispCntEjj)
    *(.text._ZN5Gpu3D10writeVtx10Ejj)
    *(.text._ZN3Gpu8turnKeepEi)
    *(.text._ZZN4CoreC4ENSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEEES5_iiiiiiiiENUlPviE1_4_FUNES6_i)
    *(.text._ZN12CartridgeNds9wordReadyEb)
    *(.text._ZN3Rtc12readRegisterEh)
    *(.text._ZN12CartridgeNds12writeRomCtrlEbjj)
    *(.text._ZN9Cartridge14loadRomSectionEjj)
    *(.text.rom_read)
    *(.text._ZnajRKSt9nothrow_t)
    *(.text._Znaj)
    *(.text._Znwj)
    *(.text.rom_cache_read)
    nds_ras21 = .;
    *(.text.r3df_k_mod_8w .text.r3df_k_mod_8w.*)
    . = MAX(., nds_ras21 + 0x518);
    *(.text._ZN6Memory10updateVramEv)
    *(.text._ZN7HleArm78fastSyncEv)
    *(.text._ZN7HleArm714applyFastStateEbh)
    *(.text.spu_arm_pcm)
    *(.text._ZN3Spu7stepPcmEij)
    *(.text._ZN13Gpu3DRenderer16drawScanlineFullEi)
    nds_ras22 = .;
    *(.text.r3df_ready .text.r3df_ready.*)
    . = MAX(., nds_ras22 + 0x18);
    *(.text._ZN13Gpu3DRenderer8drawFastEi)
    *(.text._ZN5Gpu3D11writeSpeEmiEjj)
    *(.text._ZN5Gpu3D11writeDifAmbEjj)
    *(.text._ZN5Gpu3D11snapRestoreERKNS_4SnapE)
    *(.text.pacer_frame)
    *_aeabi_uldivmod.o(.text)
    *(.text.interp_alu_generic)
    . = ALIGN(0x1000) - 0x1000 + 0xc4c >= . ? ALIGN(0x1000) - 0x1000 + 0xc4c : ALIGN(0x1000) + 0xc4c;
    *(.text.interp_drive)
    *(.text._ZN6Memory7ioRead9ItEET_j)
    nds_ras23 = .;
    *(.text.r3df_k_mask_c .text.r3df_k_mask_c.*)
    . = MAX(., nds_ras23 + 0x114);
    *(.text.jit_memo_slice_c)
    *(.text._ZN5Gpu3D11swapBuffersEv)
    *(.text.platform_present_turned)
    *(.text.present_rest)
    *(.text.jit_thunk_try)
    *(.text.jit_emit_cwthunk)
    *(.text.jit_tlb_in_wram7)
    *(.text.jit_jump_mark)
    *(.text.jit_irq_entered)
    *(.text._ZN3Spu11captureUnitEii)
    *(.text._ZN5Gpu2D11writeBgVOfsEitt)
    *(.text._ZN5Gpu2D11writeBldCntEtt)
    *(.text.interp_g_cp15_write)
    *(.text._ZN5Gpu2D13writeBldAlphaEtt)
    *(.text._ZN7BlkGlue10memo_limitEP4Corej)
    *(.text.jit_hit_link)
    *(.text._ZN7BlkGlue10memo_beginEP4CoreP10interp_cpujP7MemoRec)
    *(.text.jit_memo_mode)
    *(.text._ZN11Interpreter11runCoreNoneER4Core)
    *(.text._ZN6Memory8ioWrite9IjEEvjT_)
    *(.text.interp_resume)
    *(.text._ZN5Gpu3D12writeEndVtxsEjj)
    *(.text._ZN5Gpu3D14writeBeginVtxsEjj)
    *(.text._ZN5Gpu3D10writeColorEjj)
    *(.text.present)
    *(.text._ZN11Interpreter13runCoreSingleILb0ELi0EEEvR4Core)
    *(.text._Z14interp_run_ndsR4Core)
    *(.text._ZN5Gpu3D9recToRingEv)
    *(.text.__wrap_localtime)
    /* Keep the shadow fallback here, then group indexed finish and setup on a cache way boundary. */
    nds_ras24 = .;
    *(.text.r3df_k_shadow_pw_c .text.r3df_k_shadow_pw_c.*)
    . = MAX(., nds_ras24 + 0x77c);
    . = ALIGN(0x1000);
    nds_ras25 = .;
    *(.text.r3df_pal_blend)
    *(.text.r3df_p1_z_arm)
    *(.text.r3df_pal_uniform_arm)
    *(.text.r3df_pal_pack_arm)
    *(.text.r3df_pal_pack_lcd_flat_arm)
    *(.text.r3df_pal_edge_arm)
    *(.text.r3df_pal_frame .text.r3df_pal_frame.*)
    *(.text.r3df_pal_quad .text.r3df_pal_quad.*)
    *(.text.r3df_pal_general .text.r3df_pal_general.*)
    *(.text.r3df_pal_edges .text.r3df_pal_edges.*)
    *(.text.r3df_pal_pack .text.r3df_pal_pack.*)
    *(.text.r3df_pal_intern .text.r3df_pal_intern.*)
    *(.text.r3df_pal_build .text.r3df_pal_build.*)
    /* EXP-0113's direct output (r3df_lcd.h): the band's loop, its edge marking and the row kernels, in call order. */
    *(.text.r3df_pal_lcd_band .text.r3df_pal_lcd_band.*)
    *(.text.r3df_pal_edge_lcd_arm)
    *(.text.r3df_lcd_rows_flat_arm)
    *(.text.r3df_lcd_rows_arm)
    *(.text.r3df_lcd_tokens_flat_arm)
    *(.text.r3df_lcd_tokens_arm)
    . = MAX(., nds_ras25 + 0x3afc);
    /* the rest of the text too */
    . = ALIGN(0x1000) - 0x1000 + 0xd7c >= . ? ALIGN(0x1000) - 0x1000 + 0xd7c : ALIGN(0x1000) + 0xd7c;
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
                 *save_states.o *src/noods/core/settings.o *noods_core.o *rtc_fixed.o *interp_glue.o *src/video/geom/*.o *prof_core.o *jit_tpl_dev.o *_arm.o *jit_stubs.o *clock_switch_nspire.o *.a:*) *(.text.*)
    . = ALIGN(0x1000) - 0x1000 + 0x97c >= . ? ALIGN(0x1000) - 0x1000 + 0x97c : ALIGN(0x1000) + 0x97c;
    EXCLUDE_FILE(*r3dx_*.o *snd_drv.o *snd_hle.o *snd_shadow.o *src/noods/core/hle/*.o *src/noods/core/io/*.o *src/noods/core/memory/*.o
                 *save_states.o *src/noods/core/settings.o *noods_core.o *rtc_fixed.o *interp_glue.o *src/video/geom/*.o *prof_core.o *jit_tpl_dev.o *_arm.o *jit_stubs.o *clock_switch_nspire.o *.a:*) *(.text.*)
    /* Issue #101: and what is behind the CPU core, the GPU and the 3D of NooDS (main's at 1b09bd6): rockwrestler's loop runs
     * through Ipc::writeIpcSync, and lost 17% when that moved by 304 bytes against the page */
    . = ALIGN(0x1000) - 0x1000 + 0x36c >= . ? ALIGN(0x1000) - 0x1000 + 0x36c : ALIGN(0x1000) + 0x36c;
    EXCLUDE_FILE(*r3dx_*.o *snd_drv.o *snd_hle.o *snd_shadow.o *src/noods/core/memory/dma.o *src/noods/core/memory/memory.o
                 *save_states.o *src/noods/core/settings.o *noods_core.o *rtc_fixed.o *interp_glue.o *src/video/geom/*.o *prof_core.o *jit_tpl_dev.o *_arm.o *jit_stubs.o *clock_switch_nspire.o *.a:*) *(.text.*)
    /* ... and what is behind cartridge.o (issue #92 made it 1 KB longer) */
    . = ALIGN(0x1000) - 0x1000 + 0x5b0 >= . ? ALIGN(0x1000) - 0x1000 + 0x5b0 : ALIGN(0x1000) + 0x5b0;
    EXCLUDE_FILE(*r3dx_*.o *snd_drv.o *snd_hle.o *snd_shadow.o
                 *save_states.o *src/noods/core/settings.o *noods_core.o *rtc_fixed.o *interp_glue.o *src/video/geom/*.o *prof_core.o *jit_tpl_dev.o *_arm.o *jit_stubs.o *clock_switch_nspire.o *.a:*) *(.text.*)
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

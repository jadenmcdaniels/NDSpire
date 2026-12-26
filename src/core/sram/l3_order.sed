# EXP-0116: the link order for the on-chip SRAM's level 3, from hot_sections.ld or pgo/hot_tns.ld: l3_block.ld after the
# hot stretch, and into it what it names of the stretch's end and of the helpers after the stretch
# (the register thunks: in the stretch those a test scene calls at least once a frame, the rest in the block)
s/^  \*(\.text\.\*jit_tk_\*)$/  *(.text.*jit_tk_w_ifP* .text.*jit_tk_w_ieP* .text.*jit_tk_w_dmaP* .text.*jit_tk_r_dmaP* .text.*jit_tk_w_oam16P* .text.*jit_tk_r_ipcfifocntP* .text.*jit_tk_r_tm0lP* .text.*jit_tk_w_divnlP* .text.*jit_tk_w_divnhP* .text.*jit_tk_w_divdlP* .text.*jit_tk_w_divdhP* .text.*jit_tk_w_divcntP* .text.*jit_tk_r_divcntP* .text.*jit_tk_r_divrlP* .text.*jit_tk_r_divrhP* .text.*jit_tk_r_divnlP* .text.*jit_tk_r_divnhP* .text.*jit_tk_r_divdlP* .text.*jit_tk_r_divdhP* .text.*jit_tk_r_divmlP* .text.*jit_tk_w_sqrt* .text.*jit_tk_r_sqrt* .text.*jit_tk_w_gx* .text.*jit_tk_r_gxstatP* .text.*jit_tk_r_clip* .text.*jit_tk_r_vcountP* .text.*jit_tk_r_dispstatP* .text.*jit_tk_r_keyinputP* .text.*jit_tk_r_romctrlP* .text.*jit_tk_r_romdataP*)/
/^  \*(\.text\._ZN3Spu8deferMixEj)$/d
/^    \*(\.text\._ZN7BlkGlue8memo_irqEP4Core)$/d
/^    \*(\.text\._ZZN5Gpu3D15clipPolygonSlowEiENKUlbiP6VertexS1_E_clEbiS1_S1_)$/d
/^    \*(\.text\.jit_c_fallback)$/d
/^  KEEP(\*(\.text\.nds_hot_end))$/r src/core/sram/l3_block.ld

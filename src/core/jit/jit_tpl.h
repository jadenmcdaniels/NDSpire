/* Whole NitroSDK routines as templates (EXP-0117): shared by jit_tpl_arm.S (the templates), jit_tpl.c (which matches a block
 * against them and copies one into it) and jit_tpl_dev.cpp (the device side). Plain #defines: the assembler reads it */
#ifndef NDS4_JIT_TPL_H
#define NDS4_JIT_TPL_H
/* a guest word that is not compared */
#define TG_ANY  0xF0000000    /* any word (a literal, or a branch whose target does not matter) */
#define TG_DIS  0xF0000001    /* bl to OS_DisableInterrupts, whose code the template holds: checked by its guard */
/* a host word that is not copied as it is. One word each, so that branches and literals in a template stay right */
#define TH_IOX  0xF1000000    /* bl stub_io_x */
#define TH_IND  0xF1FF0000    /* the return, r0 = the target (then one word, its class): the fused ARM probe */
#define TH_SELF 0xF1FE0000    /* b to the block's own checked entry */
#define TH_ADDR 0xF2000000    /* | TK_*: an address of the emulator */
#define TH_CALL 0xF3000000    /* | n << 16: the guest's bl in word n: the block's exit there (a check point) */
#define TH_PC   0xF4000000    /* | offset: the guest address offset bytes after the routine's first word */
#define TH_WORD 0xF5000000    /* | n << 16: the guest's word n */
#define TH_DEST 0xF6000000    /* | n << 16: the target of the guest's bl in word n */
#define TH_ZERO 0xF7000000    /* 0: a word the template's code keeps */
#define TK_MEMO_GEN  0        /* nds_memo_gen: moves whenever decoded ARM9 code is dropped */
#define TK_GUARD     1        /* jit_tpl_guard */
#define TK_GXPENDING 2        /* Gpu3D::gxPending, gxqOpen, gxStat (gxfast=0: a word that is 0) */
#define TK_GXQOPEN   3
#define TK_GXSTAT    4
#define TK_DMASAD    5        /* Dma::dmaSad of the ARM9, dmaDad 16 bytes on */
#define TK_DMA       6        /* the ARM9's Dma and Dma::writeDmaCnt */
#define TK_DMACNT    7
#define TK_OAM       8        /* Memory::oam, oamGen, g2dDue */
#define TK_OAMGEN    9
#define TK_G2DDUE    10
#define TK_GXSEND    11       /* jit_tpl_gxsend */
#define TK_IRQ_CHECK 12       /* interp_g_irq_check */
#define TK_W_IME     13       /* jit_tk_w_ime, jit_tk_w_ie, jit_tk_w_if: writeIme, writeIe, writeIrf (stub_io_x calls them) */
#define TK_W_IE      14
#define TK_W_IF      15
/* an entry's flags */
#define TF_DEV  1             /* it reaches I/O registers or OAM directly: listed for jit_epoch (a map over them) */
#define TF_ALL  2             /* the template is the whole block: no translation after it */
#endif

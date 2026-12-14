/* Handler list of the M3a block interpreter (X-macro), shared by the decoder (interp.c) and the run loop
 * (interp_run.h). ALU, word/byte and halfword transfer handlers are generated in families:
 *   OP_ALU  + (aluop*2 + s)*4 + kind   kind 0 imm, 1 Rm, 2 Rm shifted by #imm (sub = type), 3 Rm shifted by Rs
 *   OP_LDST + (type*3 + mode)*2 + reg  type 0 LDR 1 STR 2 LDRB 3 STRB; mode 0 offset 1 pre 2 post; reg 0 imm 1 Rm
 *   OP_HALF + (type*3 + mode)*2 + reg  type 0 LDRH 1 STRH 2 LDRSB 3 LDRSH */
#ifndef NDS4_INTERP_OPS_H
#define NDS4_INTERP_OPS_H
#define IP_SINGLE_OPS(X) \
    X(COND) X(SETPC) X(END) X(NOP) X(WEIRD) \
    X(ALU_PC) X(NEG_T) \
    X(MUL) X(MULL) X(DSP) X(QARITH) X(CLZ) X(SWP) X(SWPB) \
    X(LDRD) X(STRD) X(LD_PC) X(LDM) X(LDM_PC) X(STM) \
    X(B) X(BL) X(BX) X(BLX_REG) X(BLX_IMM) X(BL_PREFIX) X(BL_SUFFIX) X(BLX_SUFFIX) \
    X(SWI) X(MRS) X(MSR) X(MRC) X(MCR) X(RESERVED)

/* M3c-2: the slice check points get a second handler each (interp_branch.h with IP_CHK 1), OP_S_* */
#define IP_SLICE_OPS(X) \
    X(ALU_PC) X(LD_PC) X(LDM) X(LDM_PC) X(B) X(BL) X(BX) X(BLX_REG) X(BLX_IMM) X(RESERVED) X(BL_SUFFIX) X(BLX_SUFFIX) X(SWI)

enum {
#define IP_ENUM(n) OP_##n,
    IP_SINGLE_OPS(IP_ENUM)
#undef IP_ENUM
    OP_ALU,
    OP_LDST = OP_ALU + 128,
    OP_HALF = OP_LDST + 24,
    OP_SLICE = OP_HALF + 24,
#define IP_ENUM_S(n) OP_S_##n,
    OP_S_FIRST = OP_SLICE - 1,
    IP_SLICE_OPS(IP_ENUM_S)
#undef IP_ENUM_S
    OP_COUNT
};
#endif

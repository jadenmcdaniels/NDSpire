/* Written for NDSpire (#115) from the ARM Architecture Reference Manual, ARM DDI 0100I. */
#ifndef NDS4_ANALYZE_H
#define NDS4_ANALYZE_H

/*
 * Decodes instructions of the ARM9 (ARMv5TE) and the ARM7 (ARMv4T) into records, and cuts code into blocks.
 *
 * A record says what an instruction is and which registers and status flags it reads and writes when its condition passes.
 * A block is a run of instructions that is entered at the top only. It never leaves the 4 KB page it starts in.
 */

#include <stdint.h>

#define AN_MAX_INSNS 64         /* records in a block, at most */
#define AN_PAGE      0x1000u    /* a block stays inside one page of this size */

/* an_rec_t.kind */
enum {
    AK_ALU,         /* data processing */
    AK_MUL,         /* MUL MLA */
    AK_MULL,        /* UMULL UMLAL SMULL SMLAL */
    AK_DSPMUL,      /* SMULxy SMLAxy SMULWy SMLAWy SMLALxy */
    AK_QARITH,      /* QADD QSUB QDADD QDSUB */
    AK_CLZ,
    AK_LDR,         /* LDR LDRB LDRT LDRBT LDRH LDRSB LDRSH */
    AK_STR,         /* STR STRB STRT STRBT STRH */
    AK_LDRD,
    AK_STRD,
    AK_LDM,
    AK_STM,
    AK_SWP,         /* SWP SWPB */
    AK_B,
    AK_BL,
    AK_BLX_IMM,     /* BLX(1): to an address in the instruction */
    AK_BX,
    AK_BLX_REG,     /* BLX(2): to an address in a register */
    AK_BL_PREFIX,   /* first half of a Thumb BL or BLX */
    AK_BL_SUFFIX,   /* second half of it, when it is not joined with the first */
    AK_SWI,         /* from here on: all kinds with AF_SYSTEM */
    AK_MRS,
    AK_MSR,
    AK_MRC,         /* MRC and MCR of coprocessor 15 on the ARM9 */
    AK_MCR,
    AK_COP,         /* every other coprocessor instruction; its masks are empty */
    AK_BKPT,
    AK_UNDEF,       /* undefined, or without a meaning on this processor; its masks are empty */
    AK_COUNT
};

/* an_rec_t.flags */
enum {
    AF_COND         = 0x0001,   /* has a condition other than AL */
    AF_BRANCH       = 0x0002,   /* can change the PC: bit 15 of writes is set */
    AF_DIRECT       = 0x0004,   /* a branch to a known address, which is in target */
    AF_LINK         = 0x0008,   /* a call */
    AF_INDIRECT     = 0x0010,   /* a branch to an address from a register or from memory */
    AF_MEM_R        = 0x0020,   /* loads (SWP has both) */
    AF_MEM_W        = 0x0040,   /* stores */
    AF_SYSTEM       = 0x0080,   /* SWI, status registers, coprocessors, BKPT, undefined */
    AF_FUSED        = 0x0100,   /* the second half of a Thumb BL or BLX that an_scan_block joined with the first */
    AF_FUSED_HEAD   = 0x0200,   /* that first half */
    AF_SETS_PC_MODE = 0x0400,   /* writes the PC and copies the SPSR to the CPSR: a return from an exception */
    AF_THUMB        = 0x0800,   /* the record of a Thumb halfword */
    AF_USER_REGS    = 0x1000    /* LDM or STM that moves the registers of the user mode */
};

/* the status flags (A2.5.2, A2.5.3) in nzcv_read, nzcv_write and nzcv_live */
enum { AN_V = 1, AN_C = 2, AN_Z = 4, AN_N = 8, AN_Q = 16 };

typedef struct an_rec {
    uint32_t word;          /* the ARM word; for a Thumb halfword the one thumb_to_arm makes of it */
    uint32_t pc;            /* address of the instruction */
    uint32_t pc_value;      /* what it reads as r15: pc + 8; in Thumb state pc + 4, rounded down to a multiple of 4 where
                               thumb_to_arm says so */
    uint32_t target;        /* with AF_DIRECT: the address it branches to, bit 0 set for Thumb state there; otherwise 0 */
    uint16_t reads;         /* registers it reads, one bit each. Bit 15: the PC as an operand, not as the base of a branch */
    uint16_t writes;        /* registers it can write. Bit 15: the PC */
    uint16_t flags;         /* AF_* */
    uint8_t  nzcv_read;     /* AN_*: flags whose value before it matters to what it does or leaves behind; also those its
                               condition tests (A3.2.1) */
    uint8_t  nzcv_write;    /* AN_*: flags it can write */
    uint16_t hw;            /* the Thumb halfword; 0 in ARM state */
    uint8_t  kind;          /* AK_* */
    uint8_t  _pad0;
    uint16_t live;          /* an_analyze: registers that may still be read after it */
    uint8_t  nzcv_live;     /* an_analyze: flags that may still be read after it */
    uint8_t  _pad1;
} an_rec_t;

/*
 * Decode one instruction at pc. arm9 nonzero: ARMv5TE, zero: ARMv4T. They set every field but live and nzcv_live.
 *
 * - Every word gives a record. What the manual calls UNPREDICTABLE is taken as it is written: a multiply into r15, say, is a
 *   branch. An exception: BX, BLX(2) and SWP are undefined when a field that should be one or zero is not.
 * - SWI counts as reading and writing r0 to r3, where the functions of the DS's system have their arguments and results.
 * - Half a Thumb BL or BLX stands alone here: the prefix writes LR, the suffix is an indirect call through LR.
 */
void an_decode_arm(an_rec_t *r, uint32_t word, uint32_t pc, int arm9);
void an_decode_thumb(an_rec_t *r, uint32_t hw, uint32_t pc, int arm9);

/* why a block ends */
enum {
    AN_END_BRANCH = 1,      /* an unconditional branch; a conditional one does not end it */
    AN_END_SYSTEM,          /* an instruction with AF_SYSTEM */
    AN_END_CAP,             /* AN_MAX_INSNS records */
    AN_END_PAGE,            /* the end of the page */
    AN_END_LOOPHEAD,        /* the next instruction is the target of a branch back in the scanned code */
    AN_END_ZEROS            /* four zeros in a row: data, not code */
};

typedef struct an_block {
    uint32_t pc;            /* entry */
    uint32_t next_pc;       /* address behind the last record */
    uint16_t count;         /* records */
    uint8_t  thumb;         /* 0 or 1 */
    uint8_t  arm9;          /* 0 or 1 */
    uint8_t  end;           /* AN_END_* */
    uint8_t  idle;          /* an_analyze: the block starts with a loop that only waits */
    an_rec_t *rec;          /* the caller's buffer */
} an_block_t;

/* the guest's code: the value of size bytes (2 or 4) at addr */
typedef uint32_t (*an_fetch_fn)(void *ctx, uint32_t addr, int size);

/*
 * Decodes the block at pc (aligned for its state) into buf, which has room for AN_MAX_INSNS records, and fills *b except
 * idle. Returns its number of records, at least 1. Fetches each address once, in order, and only those it makes a record of.
 *
 * A Thumb BL or BLX stays two records, but the second one becomes AK_BL or AK_BLX_IMM with the target of the pair.
 * If the code has a loop that begins behind the entry, the block ends before the loop, which so becomes a block of its own.
 * The records from there on are still in buf behind the last one of the block.
 */
int an_scan_block(an_block_t *b, an_rec_t *buf, uint32_t pc, int thumb, int arm9, an_fetch_fn fetch, void *ctx);

/*
 * The same, but asks join before an unconditional branch ends the block. buf[n - 1] is the branch, and pc, thumb, arm9 and
 * rec of *b are valid. Nonzero: the scan goes on behind the branch. join may call fetch and an_decode_arm.
 */
typedef int (*an_join_fn)(const an_block_t *b, const an_rec_t *buf, int n, an_fetch_fn fetch, void *ctx);
int an_scan_block_join(an_block_t *b, an_rec_t *buf, uint32_t pc, int thumb, int arm9, an_fetch_fn fetch, void *ctx,
                       an_join_fn join);

/* an_scan_block, and then live and nzcv_live of the block's records and b->idle. Where the block can be left all is live. */
int an_analyze(an_block_t *b, an_rec_t *buf, uint32_t pc, int thumb, int arm9, an_fetch_fn fetch, void *ctx);

/*
 * 1 if the loop of these records (at least one; the last one branches back to the first) can only wait for a change from
 * outside: it stores nothing, and no turn leaves a value in a register for the next one, so that each does what the one
 * before did. Otherwise 0. The status flags are not looked at.
 */
int an_is_idle_loop(const an_rec_t *rec, int count);

#endif

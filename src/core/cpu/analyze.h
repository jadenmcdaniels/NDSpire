/* Block analyzer (WI-6): turns the guest code at an entry PC into a block of decoded records. It follows the rules of
 * SeedlessDS-Core cpu/jit-arm64/analyze.c (DraStic r2.6.0.4a reconstructed), rewritten with named fields:
 *  - one record per guest instruction; Thumb goes through thumb_to_arm (thumb2arm.h), so every record holds an ARM
 *    word and there is one ARM semantic path; a Thumb BL prefix+suffix pair is fused (analyze.c:828-833, 930-954):
 *    both records stay (the block interpreter executes them one at a time, as NooDS does) and the suffix carries
 *    the full target;
 *  - static record buffers supplied by the caller (SDS mallocs and reallocs, analyze.c:89, 918, 1064);
 *  - a 32-bit record layout (an_rec_t below; SDS's jit_instruction_record_t holds a 64-bit code pointer);
 *  - a cap of AN_MAX_INSNS = 64 guest instructions (SDS 0x7ff, analyze.c:920) and no crossing of a 4 KB page (the
 *    granularity of the M3a invalidation and of NooDS's fetch pointer);
 *  - block contents depend only on the entry PC, the CPU kind and the guest code (never on IRQ state, unlike melonDS
 *    ARMJIT.cpp:822): an_analyze takes nothing else;
 *  - kept as is: the loop-head cut (analyze.c:1004-1057), idle-loop detection (analyze.c:1071-1139, the rules of
 *    melonDS IsIdleLoop, ARMJIT.cpp:353-382), backward register and NZCV liveness (analyze.c:1258-1312).
 * Recursive target compilation (SDS cache.c:1071) is a JIT concern; AN_MAX_DEPTH is its bound (DESIGN 2.1).
 * The decoder is cross-checked against NooDS's tables (block_interp suite) and melonDS ARM_InstrInfo.cpp. */
#ifndef NDS4_ANALYZE_H
#define NDS4_ANALYZE_H
#include <stdint.h>

#define AN_MAX_INSNS 64
#define AN_MAX_DEPTH 4
#define AN_PAGE      0x1000u

/* instruction kinds (an_rec_t.kind) */
enum {
    AK_ALU = 0,     /* data processing (imm or register operand, shifts) */
    AK_MUL,         /* MUL MLA */
    AK_MULL,        /* UMULL UMLAL SMULL SMLAL */
    AK_DSPMUL,      /* SMULxy SMLAxy SMULWy SMLAWy SMLALxy (ARMv5TE) */
    AK_QARITH,      /* QADD QSUB QDADD QDSUB */
    AK_CLZ,
    AK_LDR,         /* LDR LDRB LDRH LDRSB LDRSH */
    AK_STR,         /* STR STRB STRH */
    AK_LDRD, AK_STRD,
    AK_LDM, AK_STM,
    AK_SWP,
    AK_B,           /* B, Thumb B/Bcond */
    AK_BL,          /* BL (ARM), fused Thumb BL suffix */
    AK_BLX_IMM,     /* BLX label (ARM cond 0xF), fused Thumb BLX suffix */
    AK_BX,
    AK_BLX_REG,
    AK_BL_PREFIX,   /* Thumb BL/BLX first half (LR = PC + offset) */
    AK_BL_SUFFIX,   /* Thumb BL/BLX second half without a prefix in the block */
    AK_SWI,
    AK_MRS, AK_MSR,
    AK_MRC, AK_MCR,
    AK_COP,         /* CDP LDC STC: no coprocessor but CP15 MCR/MRC on the DS */
    AK_BKPT,
    AK_UNDEF,
    AK_COUNT
};

/* an_rec_t.flags */
#define AF_COND      0x0001u   /* condition other than AL (Thumb: Bcond) */
#define AF_BRANCH    0x0002u   /* may write the PC */
#define AF_DIRECT    0x0004u   /* branch with a known target (an_rec_t.target) */
#define AF_LINK      0x0008u   /* writes LR as a call (BL, BLX) */
#define AF_INDIRECT  0x0010u   /* PC from a register or memory (BX, LDR/LDM pc, ALU pc) */
#define AF_MEM_R     0x0020u
#define AF_MEM_W     0x0040u
#define AF_SYSTEM    0x0080u   /* SWI, MSR, MRS, MCR, MRC, coprocessor, BKPT, undefined: ends the block */
#define AF_FUSED     0x0100u   /* Thumb BL suffix fused with the prefix before it */
#define AF_FUSED_HEAD 0x0200u  /* Thumb BL prefix whose suffix follows */
#define AF_SETS_PC_MODE 0x0400u /* restores CPSR from SPSR (S-bit ALU to PC, LDM ^ with PC) */
#define AF_THUMB     0x0800u   /* record of a Thumb halfword */
#define AF_USER_REGS 0x1000u   /* LDM/STM ^ without PC: user-bank registers */

/* flag masks (nzcv_read/nzcv_write/nzcv_live) */
#define AN_N 8u
#define AN_Z 4u
#define AN_C 2u
#define AN_V 1u
#define AN_Q 16u

typedef struct an_rec {
    uint32_t word;        /* ARM word; Thumb: thumb_to_arm(hw) (BL halves stay marker words, thumb2arm.h) */
    uint32_t pc;          /* address of the instruction */
    uint32_t pc_value;    /* r15 as the instruction reads it: ARM pc+8, Thumb pc+4 (Align(pc+4,4) if PC-relative) */
    uint32_t target;      /* AF_DIRECT: branch target, bit 0 = Thumb state at the target */
    uint16_t reads;       /* registers read (bit 15: reads the PC) */
    uint16_t writes;      /* registers written (bit 15: writes the PC) */
    uint16_t live;        /* registers live after this instruction (backward liveness; the last record: all) */
    uint16_t flags;       /* AF_* */
    uint16_t hw;          /* Thumb halfword (records with AF_THUMB) */
    uint8_t  kind;        /* AK_* */
    uint8_t  nzcv_read;   /* AN_* masks */
    uint8_t  nzcv_write;
    uint8_t  nzcv_live;   /* flags live after this instruction */
    uint8_t  cycles;      /* DraStic cost model, ARM9 cycles (see analyze.c an_cycles) */
    uint8_t  pad;
} an_rec_t;

/* block end kinds */
enum {
    AN_END_BRANCH = 1,  /* unconditional PC write */
    AN_END_SYSTEM,      /* SWI, MSR, MCR, coprocessor, BKPT or undefined */
    AN_END_CAP,         /* AN_MAX_INSNS reached */
    AN_END_PAGE,        /* next instruction is in another 4 KB page */
    AN_END_LOOPHEAD,    /* cut before a backward-branch target inside the block (analyze.c:1004-1057) */
    AN_END_ZEROS        /* four zero words in a row: data, not code (analyze.c w28) */
};

typedef struct an_block {
    uint32_t pc;          /* entry */
    uint32_t next_pc;     /* address after the last record (fall-through) */
    uint16_t count;       /* records */
    uint8_t  thumb;
    uint8_t  arm9;
    uint8_t  end;         /* AN_END_* */
    uint8_t  idle;        /* the block is an idle loop (branches to its own entry, melonDS IsIdleLoop rules) */
    uint16_t cycles;      /* sum of the records' DraStic cycles */
    an_rec_t *rec;
} an_block_t;

/* Guest code reader: returns the 16- or 32-bit value at addr (size 2 or 4) as the CPU would fetch it. */
typedef uint32_t (*an_fetch_fn)(void *ctx, uint32_t addr, int size);

/* Decodes one ARM word into kind, register masks, flag masks and flags (pc = its address, for branch targets).
 * arm9 = 0 decodes as ARMv4T (CLZ, BLX, QADD, SMULxy, LDRD/STRD, MRC/MCR of CP15 undefined; analyze.c:467, 538,
 * 548, 559). Fills r->word, kind, reads, writes, nzcv_read, nzcv_write, flags (and target for direct branches). */
void an_decode_arm(an_rec_t *r, uint32_t word, uint32_t pc, int arm9);
/* Decodes one Thumb halfword (re-encoded through thumb_to_arm); BL halves are not fused here. */
void an_decode_thumb(an_rec_t *r, uint32_t hw, uint32_t pc, int arm9);

/* Scans and decodes the block at pc into buf (AN_MAX_INSNS records). Returns the retained record count (>= 1).
 * Leaves block idle/cycles and per-record cycles/live/nzcv_live untouched. */
int an_scan_block(an_block_t *b, an_rec_t *buf, uint32_t pc, int thumb, int arm9, an_fetch_fn fetch, void *ctx);

/* The same, but a block goes on through the triple `Bcc +0; B +0; X` (one instruction X under the condition cc, as some
 * SDK builds expand `Xcc`: Platinum's MIi_Cpu* loops): an unconditional B is then not the last record. X is any
 * instruction without a condition that neither writes the PC nor is a system record. The records are the guest's own: an
 * interpreter runs them as they are, the JIT emits X under cc (jit_emit.c jit_join_at). ARM state only. */
int an_scan_join(an_block_t *b, an_rec_t *buf, uint32_t pc, int thumb, int arm9, an_fetch_fn fetch, void *ctx);
static inline int an_join_head(uint32_t w0, uint32_t w1) { return (w0 >> 28) < 14 && (w0 & 0x0FFFFFFFu) == 0x0A000000u && w1 == 0xEA000000u; }
static inline int an_join_body(const an_rec_t *r) { return !(r->flags & (AF_COND | AF_BRANCH | AF_SYSTEM)) && r->kind != AK_UNDEF; }

/* Also computes cycle costs, idle-loop classification and liveness. Returns the retained record count. */
int an_analyze(an_block_t *b, an_rec_t *buf, uint32_t pc, int thumb, int arm9, an_fetch_fn fetch, void *ctx);

/* The idle-loop rule on a record range (melonDS IsIdleLoop, ARMJIT.cpp:353-382): no memory writes, no MSR/MRS/
 * MCR/MRC in ARM code, no branch before the last record, and no register that is read before it is written in the
 * loop is written later in it (one iteration does not depend on the one before). */
int an_is_idle_loop(const an_rec_t *rec, int count, int thumb);

const char *an_kind_name(int kind);
#endif

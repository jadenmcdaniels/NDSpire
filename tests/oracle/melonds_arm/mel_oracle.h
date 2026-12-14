/* C interface to the melonDS interpreter oracle (tests/oracle/melonds_arm). One instruction per call, ARM9
 * (ARMv5TE) semantics, memory = the window set by mel_set_window (host addresses; accesses outside the window
 * are counted in `faults`, read as 0 and dropped). */
#ifndef MEL_ORACLE_H
#define MEL_ORACLE_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    uint32_t r[16];       /* r[15] is the PC value the instruction sees (Thumb: addr+4, ARM: addr+8) */
    uint32_t cpsr;
    uint32_t jumped;      /* the instruction branched */
    uint32_t jump_addr;   /* target, bit 0 set = Thumb state */
    uint32_t faults;      /* out-of-window accesses */
    uint32_t nundef;      /* 1 when the instruction was undefined (melonDS entered its undefined handler) */
    uint32_t nwrites;     /* memory writes made (log holds the first 64) */
    struct { uint32_t addr, val, size; } writes[64];
} mel_state_t;

void mel_set_window(uint32_t base, uint32_t size);
void mel_thumb(uint16_t h, mel_state_t *s);     /* executes one Thumb halfword */
void mel_arm(uint32_t w, mel_state_t *s);       /* executes one ARM word (condition checked) */
int  mel_thumb_kind(uint16_t h);                /* 0 normal, 1 undefined, 2 SWI */
int  mel_arm_kind(uint32_t w);                  /* 0 normal, 1 undefined, 2 SWI (cond AL/any) */
#ifdef __cplusplus
}
#endif
#endif

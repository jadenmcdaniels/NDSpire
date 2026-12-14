#include <string.h>
#include "ARM.h"
#include "ARMInterpreter.h"
#include "mel_oracle.h"
using namespace melonDS;

const u32 ARM::ConditionTable[16] = {   // melonDS ARM.cpp:90-108
    0xF0F0, 0x0F0F, 0xCCCC, 0x3333, 0xFF00, 0x00FF, 0xAAAA, 0x5555,
    0x0C0C, 0xF3F3, 0xAA55, 0x55AA, 0x0A05, 0xF5FA, 0xFFFF, 0x0000 };

static u32 g_base, g_size;
void mel_set_window(uint32_t base, uint32_t size) { g_base = base; g_size = size; }

static void load(ARMv5 &c, const mel_state_t *s)
{
    memset(&c, 0, sizeof c);
    memcpy(c.R, s->r, sizeof c.R);
    c.CPSR = s->cpsr;                 /* mode bits as given: user/system, ARM9 */
    c.Num = 0;
    c.WinBase = g_base; c.WinSize = g_size;
}
static void store(const ARMv5 &c, mel_state_t *s)
{
    memcpy(s->r, c.R, sizeof c.R);
    s->cpsr = c.CPSR; s->jumped = c.Jumped; s->jump_addr = c.JumpAddr; s->faults = c.Faults;
    s->nundef = c.NUndef; s->nwrites = c.NWrites;
    for (u32 i = 0; i < 64 && i < c.NWrites; i++) { s->writes[i].addr = c.Writes[i].addr; s->writes[i].val = c.Writes[i].val; s->writes[i].size = c.Writes[i].size; }
}

int mel_thumb_kind(uint16_t h)
{
    void (*f)(ARM*) = ARMInterpreter::THUMBInstrTable[h >> 6];
    if (f == ARMInterpreter::T_UNK) return 1;
    if (f == ARMInterpreter::T_SVC) return 2;
    return 0;
}
void mel_thumb(uint16_t h, mel_state_t *s)
{
    static ARMv5 c;
    load(c, s);
    c.CurInstr = h;
    c.CPSR |= 0x20;
    ARMInterpreter::THUMBInstrTable[h >> 6](&c);
    store(c, s);
}
int mel_arm_kind(uint32_t w)
{
    if (((w >> 24) & 0xF) == 0xF && (w >> 28) != 0xF) return 2;
    if ((w >> 28) == 0xF) return ((w >> 25) & 7) == 5 ? 0 : 1;
    void (*f)(ARM*) = ARMInterpreter::ARMInstrTable[((w >> 16) & 0xFF0) | ((w >> 4) & 0xF)];
    return f == ARMInterpreter::A_UNK ? 1 : 0;
}
void mel_arm(uint32_t w, mel_state_t *s)
{
    static ARMv5 c;
    load(c, s);
    c.CurInstr = w;
    c.CPSR &= ~0x20u;
    u32 cond = w >> 28;
    if (cond == 0xF) {
        if (((w >> 25) & 7) == 5) ARMInterpreter::A_BLX_IMM(&c); else c.NUndef++;
    } else if (c.CheckCondition(cond)) {
        ARMInterpreter::ARMInstrTable[((w >> 16) & 0xFF0) | ((w >> 4) & 0xF)](&c);
    }
    store(c, s);
}

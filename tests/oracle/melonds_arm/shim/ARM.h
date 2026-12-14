// Minimal stand-in for melonDS's ARM.h: the ARM class as the interpreter files use it, over a flat RAM
// window with a write log (src: melonDS ARM.h:35-300, ARM.cpp:90-108 ConditionTable, :294 JumpTo).
// Models the DS ARM9 (Num = 0, ARMv5TE): the CPU the calculator's ARM926 matches.
#ifndef SHIM_ARM_H
#define SHIM_ARM_H
#include "types.h"
#include "Platform.h"
namespace melonDS {
inline u32 ROR(u32 x, u32 n) { return (x >> (n & 0x1F)) | (x << ((32 - n) & 0x1F)); }

struct NDSStub { void NocashPrint(u32, u32) {} };

class ARM
{
public:
    // ---- oracle state (set by the test, read back after the call)
    u32 R[16];
    u32 CPSR;
    u32 Num;
    s32 Cycles, DataCycles;
    u32 CurInstr;
    u32 NextInstr[2];
    u32 ExceptionBase;
    u32 R_FIQ[8], R_SVC[3], R_ABT[3], R_IRQ[3], R_UND[3];
    NDSStub NDS;
    // ---- window and logs
    u32 WinBase, WinSize;                 // host addresses of the 64 KB RAM window
    u32 Jumped, JumpAddr;                 // JumpTo was called: target (bit 0 = Thumb)
    u32 Faults;                           // accesses outside the window (read as 0, writes dropped)
    u32 NWrites; struct { u32 addr, val, size; } Writes[64];
    u32 NUndef;                           // undefined-instruction handler entries

    static const u32 ConditionTable[16];
    bool CheckCondition(u32 code) const
    {
        if (code == 0xE) return true;
        return (ConditionTable[code] & (1 << (CPSR >> 28))) != 0;
    }
    void SetC(bool c) { if (c) CPSR |= 0x20000000; else CPSR &= ~0x20000000; }
    void SetNZ(bool n, bool z) { CPSR &= ~0xC0000000; if (n) CPSR |= 0x80000000; if (z) CPSR |= 0x40000000; }
    void SetNZCV(bool n, bool z, bool c, bool v)
    {
        CPSR &= ~0xF0000000;
        if (n) CPSR |= 0x80000000; if (z) CPSR |= 0x40000000;
        if (c) CPSR |= 0x20000000; if (v) CPSR |= 0x10000000;
    }
    void UpdateMode(u32, u32, bool = false) { NUndef += 0; }
    void JumpTo(u32 addr, bool = false) { Jumped = 1; JumpAddr = addr; }

    bool In(u32 a, u32 n) const { return a >= WinBase && a - WinBase <= WinSize - n; }
    void DataRead8(u32 a, u32* v)  { if (In(a, 1)) *v = *(volatile u8*)a; else { Faults++; *v = 0; } }
    void DataRead16(u32 a, u32* v) { a &= ~1u; if (In(a, 2)) *v = *(volatile u16*)a; else { Faults++; *v = 0; } }
    void DataRead32(u32 a, u32* v) { a &= ~3u; if (In(a, 4)) *v = *(volatile u32*)a; else { Faults++; *v = 0; } }
    void DataRead32S(u32 a, u32* v) { DataRead32(a, v); }
    void Log(u32 a, u32 v, u32 s) { if (NWrites < 64) { Writes[NWrites].addr = a; Writes[NWrites].val = v; Writes[NWrites].size = s; } NWrites++; }
    void DataWrite8(u32 a, u8 v)   { if (In(a, 1)) { *(volatile u8*)a = v; Log(a, v, 1); } else Faults++; }
    void DataWrite16(u32 a, u16 v) { a &= ~1u; if (In(a, 2)) { *(volatile u16*)a = v; Log(a, v, 2); } else Faults++; }
    void DataWrite32(u32 a, u32 v) { a &= ~3u; if (In(a, 4)) { *(volatile u32*)a = v; Log(a, v, 4); } else Faults++; }
    void DataWrite32S(u32 a, u32 v) { DataWrite32(a, v); }
    void AddCycles_C() {}
    void AddCycles_CI(s32) {}
    void AddCycles_CDI() {}
    void AddCycles_CD() {}
};

class ARMv5 : public ARM
{
public:
    u32 CP15Reads, CP15Writes;
    void CP15Write(u32, u32) { CP15Writes++; }
    u32 CP15Read(u32) { CP15Reads++; return 0; }
};
namespace ARMInterpreter { void A_UNK(ARM* cpu); void T_UNK(ARM* cpu); }
}
#endif

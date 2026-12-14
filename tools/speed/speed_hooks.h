/*
    Force-included (-include speed/speed_hooks.h) in the "split" builds only.
    Interpreter::runOpcode (src/core/arm/interpreter.cpp) expands
    SPEED_OPCODE_HOOK(arm7) when it is defined: it counts guest instructions
    per CPU and brackets every instruction of one CPU (the harness's
    bracket=7, the default, or bracket=9) with calls to
    speed_cpu_begin/speed_cpu_end, which the ARM926 plugin is given as
    rstart/rend, so its "render" counters measure that CPU's share: its
    fetch, decode and execute, and the memory and I/O accesses it makes.
    The plain build (game_test) doesn't include this and runs NooDS's loop
    as is.
*/

#pragma once

#ifdef __cplusplus
#include <cstdint>

extern "C" void speed_cpu_begin(void);
extern "C" void speed_cpu_end(void);
extern "C" uint32_t speed_ops[2];
extern "C" bool speed_bracket_arm7;

struct SpeedOpcodeScope {
    bool bracket;
    explicit SpeedOpcodeScope(bool arm7): bracket(arm7 == speed_bracket_arm7) {
        speed_ops[arm7]++;
        if (bracket) speed_cpu_begin();
    }
    ~SpeedOpcodeScope() {
        if (bracket) speed_cpu_end();
    }
};

#define SPEED_OPCODE_HOOK(arm7) SpeedOpcodeScope speedOpcodeScope(arm7)
#endif

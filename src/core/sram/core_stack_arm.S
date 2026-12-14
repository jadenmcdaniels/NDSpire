/* perf/core-stack (core_stack.h, DEVNOTES "core-stack"): the stack switches. ARM state, ARMv5TE, AAPCS.
 * Each changes sp with one mov in the mode the program runs in (SVC on the calculator, IRQs masked: RESEARCH 2.2;
 * user mode under qemu-arm) and touches no other banked register: an FIQ or an abort between two instructions here
 * enters its own mode with its own sp. Nothing here enables or masks an interrupt or changes a mode. */
    .syntax unified
    .arm

/* uint32_t cs_run_on(uint32_t (*fn)(void *), void *arg, uintptr_t top)
 * fn(arg) with sp = top & ~7 (the core's stack); cs_os_sp = the caller's sp for the time of the call, 0 after.
 * r4-r6 and lr are saved on the caller's (the OS's) stack; r5 holds the caller's sp across the call (callee-saved). */
    .section .text.cs_run_on, "ax", %progbits
    .global cs_run_on
    .type   cs_run_on, %function
    .balign 4
cs_run_on:
    push    {r4, r5, r6, lr}
    ldr     r4, 1f
    mov     r5, sp
    str     r5, [r4]                @ cs_os_sp = the OS's sp (everything above it is the caller's)
    bic     r2, r2, #7
    mov     sp, r2                  @ the core's stack
    mov     r3, r0
    mov     r0, r1
    blx     r3                      @ fn(arg)
    mov     sp, r5                  @ the OS's stack again
    mov     r1, #0
    str     r1, [r4]                @ cs_os_sp = 0: nothing runs on the core's stack
    pop     {r4, r5, r6, pc}
1:  .word   cs_os_sp
    .size   cs_run_on, . - cs_run_on

/* The gate. cs_gate: r0-r3 the arguments, r12 the function, lr the caller's return (entered by a branch, never a call).
 * When the caller's sp lies on the core's stack ([cs_lo, cs_lo + cs_len)) while cs_run_on runs (cs_os_sp not 0): the
 * function runs on the OS's stack, at cs_os_sp & ~7 (below the frames cs_run_on's caller left there), cs_os_calls
 * counts it, r0 and r1 (a 32- or 64-bit result) come back, and the caller's sp. Otherwise a tail call: the function
 * runs where it is, as if called directly. The callee is never handed an address on the core's stack by the gate
 * itself (nothing is passed in memory: four word arguments at most). */
    .section .text.cs_gate, "ax", %progbits
    .global cs_gate
    .type   cs_gate, %function
    .balign 4
cs_gate:
    push    {r4, r5, r6, lr}
    ldr     r4, 2f                  @ &cs_lo
    ldr     r5, [r4]
    add     r6, sp, #16             @ the caller's sp
    sub     r5, r6, r5              @ sp - cs_lo
    ldr     r4, 3f                  @ &cs_len
    ldr     r4, [r4]
    cmp     r5, r4
    bhs     1f                      @ not on the core's stack (unsigned: below cs_lo wraps high)
    ldr     r4, 4f                  @ &cs_os_sp
    ldr     r4, [r4]
    cmp     r4, #0
    beq     1f                      @ (no run: cs_run_on not underneath)
    bic     r4, r4, #7
    mov     r6, sp                  @ the core's sp (r6: callee-saved)
    mov     sp, r4                  @ the OS's stack
    blx     r12
    mov     sp, r6                  @ the core's stack again
    ldr     r4, 5f                  @ cs_os_calls++ (r0, r1 kept: the result)
    ldr     r5, [r4]
    add     r5, r5, #1
    str     r5, [r4]
    pop     {r4, r5, r6, pc}
1:  pop     {r4, r5, r6, lr}
    bx      r12                     @ where it is
2:  .word   cs_lo
3:  .word   cs_len
4:  .word   cs_os_sp
5:  .word   cs_os_calls
    .size   cs_gate, . - cs_gate

/* uint32_t cs_os_call(const void *fn, uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3)
 * uint64_t cs_os_call64(the same): fn(a0, a1, a2, a3) through the gate (the fifth argument from the caller's stack) */
    .section .text.cs_os_call, "ax", %progbits
    .global cs_os_call
    .global cs_os_call64
    .type   cs_os_call, %function
    .type   cs_os_call64, %function
    .balign 4
cs_os_call:
cs_os_call64:
    mov     r12, r0
    mov     r0, r1
    mov     r1, r2
    mov     r2, r3
    ldr     r3, [sp]
    b       cs_gate
    .size   cs_os_call, . - cs_os_call
    .size   cs_os_call64, . - cs_os_call64

/* void cs_leave_on(void (*fn)(void), uintptr_t sp)   noreturn
 * fn() with sp = sp & ~7 (the OS's stack) and cs_os_sp = 0: the core's frames are given up (abort's path). */
    .section .text.cs_leave_on, "ax", %progbits
    .global cs_leave_on
    .type   cs_leave_on, %function
    .balign 4
cs_leave_on:
    bic     r1, r1, #7
    mov     sp, r1                  @ the OS's stack, for good
    ldr     r2, 2f
    mov     r3, #0
    str     r3, [r2]
    blx     r0
1:  b       1b                      @ (fn does not return)
2:  .word   cs_os_sp
    .size   cs_leave_on, . - cs_leave_on

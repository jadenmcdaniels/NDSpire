/* Native single-instruction sandbox for the thumb2arm suite (runs under qemu-arm -cpu arm926 only).
 *
 * The code and its state live in one writable+executable section (.sbx), so every register is loaded and saved
 * with pc-relative ldr/str and no register is needed as a base: the instruction under test sees all of r0-r14
 * exactly as set in sbx_in[0..14], and the flags (cpsr_f) from sbx_in[15].
 *   sbx_run_thumb: executes the halfword in sbx_thumb_slot in Thumb state, then returns to ARM with `bx pc`.
 *   sbx_run_arm:   executes the word in sbx_arm_slot.
 * Afterwards sbx_out[0..14] hold r0-r14 and sbx_out[15] the cpsr. The caller (thumb2arm.c) patches the slots
 * and decides what may be executed: SWI, BKPT, undefined words, branches and PC readers never reach here.
 * Entry/exit are ARM state, C-callable (callee-saved r4-r11, lr and sp restored). */
	.syntax unified
	.arm
	.section .sbx,"awx",%progbits
	.align 4

	.macro LOADSTATE
	push	{r4-r11, lr}
	str	sp, [pc, #(sbx_saved_sp - . - 8)]
	ldr	r0, [pc, #(sbx_in + 60 - . - 8)]
	msr	cpsr_f, r0
	.irp n, 0,1,2,3,4,5,6,7,8,9,10,11,12
	ldr	r\n, [pc, #(sbx_in + 4*\n - . - 8)]
	.endr
	ldr	sp, [pc, #(sbx_in + 52 - . - 8)]
	ldr	lr, [pc, #(sbx_in + 56 - . - 8)]
	.endm

	.macro SAVESTATE
	.irp n, 0,1,2,3,4,5,6,7,8,9,10,11,12
	str	r\n, [pc, #(sbx_out + 4*\n - . - 8)]
	.endr
	str	sp, [pc, #(sbx_out + 52 - . - 8)]
	str	lr, [pc, #(sbx_out + 56 - . - 8)]
	mrs	r0, cpsr
	str	r0, [pc, #(sbx_out + 60 - . - 8)]
	ldr	sp, [pc, #(sbx_saved_sp - . - 8)]
	pop	{r4-r11, pc}
	.endm

	.global sbx_run_thumb
	.type sbx_run_thumb, %function
sbx_run_thumb:
	LOADSTATE
	ldr	pc, [pc, #(1f - . - 8)]
	.align 2
1:	.word	sbx_thumb_slot + 1
	.align 4
	.global sbx_thumb_slot
sbx_thumb_slot:
	.thumb
	.hword	0x46C0			/* patched: the Thumb halfword under test (46C0 = nop) */
	.hword	0x46C0
	bx	pc			/* at slot+4: PC reads slot+8, ARM state */
	.hword	0x46C0
	.arm
	SAVESTATE

	.global sbx_run_arm
	.type sbx_run_arm, %function
sbx_run_arm:
	LOADSTATE
	.global sbx_arm_slot
sbx_arm_slot:
	nop				/* patched: the ARM word under test */
	SAVESTATE

	.align 4
	.global sbx_in
sbx_in:	.space 64
	.global sbx_out
sbx_out:	.space 64
sbx_saved_sp:	.word 0

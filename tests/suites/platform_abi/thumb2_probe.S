/* Executes one instruction in Thumb state and returns (if it does not trap).
 *   probe_thumb2: 0xF240 0x0001, MOVW r0,#1 in Thumb-2. ARMv5TE has no MOVW: 0xF240 is a BL prefix and
 *                 0x0001 is no BL suffix, so qemu -cpu arm926 raises SIGILL; the default CPU would run it.
 *   probe_thumb1: 0xF000 0xF800, a legal BL +0 pair (returns here), the control. */
#if defined(__arm__)
	.syntax unified
	.arm
	.text
	.global probe_thumb2
	.type probe_thumb2, %function
probe_thumb2:
	adr	r1, 1f
	add	r1, r1, #1
	push	{lr}
	bx	r1
	.thumb
	.thumb_func
1:	.hword	0xF240, 0x0001
	.align	2
	bx	pc
	nop
	.arm
2:	pop	{lr}
	bx	lr

	.global probe_thumb1
	.type probe_thumb1, %function
probe_thumb1:
	adr	r1, 3f
	add	r1, r1, #1
	push	{lr}
	bx	r1
	.thumb
	.thumb_func
3:	.hword	0xF000, 0xF800
	/* BL +0 lands on the next instruction with lr set; go back to ARM state */
	.align	2
	bx	pc
	nop
	.arm
4:	pop	{lr}
	bx	lr
#endif

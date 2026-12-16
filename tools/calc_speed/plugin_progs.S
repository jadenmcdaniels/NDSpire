@ Known programs for the ARM926 plugin's tests (tests/suites/plugin_self, plugin_sram). Freestanding: run with
@ qemu-arm -cpu arm926 and the plugin; _start picks the program from argv[1][0]; every program
@ brackets what it measures with calls to `mark` (the plugin's mark= function) and exits with status 0.
@   0  1000 straight-line ADDs: the plugin must count exactly 1004 instructions between the two marks
@   1  strided loads, 128 lines of 32 B twice (fits the 8 KB D-cache): 128 data misses
@   2  strided loads, 512 lines of 32 B twice (twice the cache, round-robin): 1024 data misses
@   3  write 17 instructions into the .jit buffer and run them (17 stale fetches), `inval` and run again
@      (no new ones), rewrite word 0 and run again (8 more: line 0): stale = 25
@   5  100 MCR p15 that do not run (condition false): the plugin's mcr=N adds N cycles each: 100 * N
@   4  sequential 32-bit reads: mark; warm 4 KB; mark; hot 4 KB; mark; cold 64 KB; mark (plugin_sram)
@   6  M7 sram1: 32 KB of straight-line code run once, cold (1,024 instruction fetch misses): mark; run; mark
@   7  the same after fastmark(coldcode, 32 KB, 1) (the qemu builds' stand-in for the page-table switch)
@   8  fastmark(coldcode, 32 KB, 1), then fastmark(coldcode, 32 KB, 0), then as 6: as slow as 6
@   9  program 4 after fastmark(coldbuf, 4 KB + 64 KB, 1): the remapped data read loop
@   :  (dec06 dense, wi=) a translated block's shape written into the .jit buffer, inval, then entered at its checked
@      entry: key word, mov r3, r12, asr #31; add pc, pc, r3, lsl #2; bl (not run); ldr r0, [r11, #52]; add;
@      str r0, [r11, #52]; sub r12, r12, #4; bx lr. 7 of its 9 words run: 2 head, 2 guest r13, 1 budget sub
@   ;  one cold data read in each of two marked frames, then a third read after the last mark
	.syntax unified
	.arm
	.text
	.global _start, mark, inval, coldbuf, jitbuf, fastmark, coldcode
_start:
	ldr	r0, [sp]			@ argc
	cmp	r0, #2
	blt	exit
	ldr	r0, [sp, #8]			@ argv[1]
	ldrb	r0, [r0]
	subs	r0, r0, #'0'
	ldr	r1, =table
	ldr	pc, [r1, r0, lsl #2]
table:	.word	p0, p1, p2, p3, p4, p5, p6, p7, p8, p9, p10, p11
exit:
	mov	r0, #0
	mov	r7, #1
	swi	0
	.ltorg

mark:	bx	lr
inval:	bx	lr				@ void inval(void *start, unsigned len): plugin inval=
fastmark: bx	lr				@ void fastmark(va, len, on): plugin fastmark=

p0:	bl	mark
	bl	kern
	bl	mark
	b	exit
kern:
	.rept	1000
	add	r0, r0, #1
	.endr
	bx	lr

@ r4 = buffer, r5 = lines per pass
p1:	ldr	r4, =coldbuf
	mov	r5, #128
	b	strided
p2:	ldr	r4, =coldbuf
	mov	r5, #512
strided:
	mov	r6, #2
	bl	mark
1:	mov	r1, r4
	mov	r2, r5
2:	ldr	r0, [r1], #32
	subs	r2, r2, #1
	bne	2b
	subs	r6, r6, #1
	bne	1b
	bl	mark
	b	exit

p3:	ldr	r4, =jitbuf
	ldr	r8, =template
	bl	mark
	bl	writecode
	mov	lr, pc				@ blx would do too: arm926 has it; this keeps it plain
	bx	r4
	mov	r0, r4
	mov	r1, #68
	bl	inval
	mov	lr, pc
	bx	r4
	ldr	r0, [r8]
	str	r0, [r4]			@ rewrite word 0 (same value: the line is written again)
	mov	lr, pc
	bx	r4
	bl	mark
	b	exit
writecode:
	mov	r1, #17
	mov	r2, r4
	mov	r3, r8
1:	ldr	r0, [r3], #4
	str	r0, [r2], #4
	subs	r1, r1, #1
	bne	1b
	bx	lr
template:
	.rept	16
	add	r0, r0, #1
	.endr
	bx	lr

p4:	ldr	r4, =coldbuf			@ 4 KB hot area, then 64 KB cold area after it
	add	r5, r4, #4096
	bl	mark
	mov	r0, r4
	bl	read4k
	bl	mark
	mov	r0, r4
	bl	read4k
	bl	mark
	mov	r0, r5
	mov	r1, #16
1:	push	{r1, lr}
	bl	read4k_adv
	pop	{r1, lr}
	subs	r1, r1, #1
	bne	1b
	bl	mark
	b	exit
read4k:	mov	r1, #128
read4k_adv:
	mov	r1, #128
1:	ldr	r2, [r0], #4
	ldr	r3, [r0], #4
	ldr	r6, [r0], #4
	ldr	r7, [r0], #4
	ldr	r8, [r0], #4
	ldr	r9, [r0], #4
	ldr	r10, [r0], #4
	ldr	r11, [r0], #4
	subs	r1, r1, #1
	bne	1b
	bx	lr

p5:	cmp	r0, r0
	bl	mark
	.rept	100
	mcrne	p15, 0, r0, c7, c10, 4
	.endr
	bl	mark
	b	exit

p6:	bl	mark
	bl	coldcode
	bl	mark
	b	exit
p7:	ldr	r0, =coldcode
	mov	r1, #32768
	mov	r2, #1
	bl	fastmark
	b	p6
p8:	ldr	r0, =coldcode
	mov	r1, #32768
	mov	r2, #1
	bl	fastmark
	ldr	r0, =coldcode
	mov	r1, #32768
	mov	r2, #0
	bl	fastmark
	b	p6
p9:	ldr	r0, =coldbuf
	ldr	r1, =4096+65536
	mov	r2, #1
	bl	fastmark
	b	p4

p10:	ldr	r4, =jitbuf
	ldr	r0, =blktmpl
	mov	r1, #9
	mov	r2, r4
1:	ldr	r3, [r0], #4
	str	r3, [r2], #4
	subs	r1, r1, #1
	bne	1b
	mov	r0, r4
	mov	r1, #36
	bl	inval
	ldr	r11, =coldbuf
	mov	r12, #100
	bl	mark
	add	r0, r4, #4
	mov	lr, pc
	bx	r0				@ the checked entry
	bl	mark
	b	exit
blktmpl:
	.word	0x02000000			@ the key word (guest pc), never run
	mov	r3, r12, asr #31
	add	pc, pc, r3, lsl #2
	.word	0xEB000000			@ bl (the slice's end; not run: r12 >= 0)
	ldr	r0, [r11, #52]
	add	r0, r0, #1
	str	r0, [r11, #52]
	sub	r12, r12, #4
	bx	lr

p11:	ldr	r4, =coldbuf
	mov	r5, #4096
	bl	mark
	ldr	r0, [r4], r5
	bl	mark
	ldr	r0, [r4], r5
	bl	mark
	ldr	r0, [r4]
	b	exit

	.ltorg
	.balign	4096
coldcode:					@ 8,192 words = 1,024 lines, then bx lr (one more line)
	.rept	8191
	add	r0, r0, #1
	.endr
	bx	lr

	.ltorg
	.section .jit, "awx", %nobits
	.balign 32
jitbuf:	.space	128
	.bss
	.balign 32
coldbuf: .space	4096+65536

	.module _setjmp

	.globl ___setjmp
	.globl _longjmp
	.globl sdcc_vreg0

	.area CSEG    (CODE)

___setjmp:
	stab	*(sdcc_vreg0 + 1)
	staa	*sdcc_vreg0
	ldx	*sdcc_vreg0
	pula
	pulb
	sts	0,x
	stab	3,x
	staa	2,x
	pshb
	psha
	clrb
	clra
	rts

_longjmp:
	stab	*(sdcc_vreg0 + 1)
	staa	*sdcc_vreg0
	tsx
	ldab	3,x
	ldaa	2,x
	bne	00001$
	cmpb	#1
	adcb	#0
00001$:
	ldx	*sdcc_vreg0
	lds	0,x
	ldx	2,x
	jmp	0,x

	.module _setjmp

	.globl ___setjmp
	.globl _longjmp
	.globl _longjmp_PARM_2
	.globl sdcc_vreg0

	.area XSEG
_longjmp_PARM_2:
	.ds 2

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
	ldab	(_longjmp_PARM_2 + 1)
	ldaa	_longjmp_PARM_2
	bne	00001$
	cmpb	#1
	adcb	#0
00001$:
	ldx	*sdcc_vreg0
	lds	0,x
	ldx	2,x
	jmp	0,x

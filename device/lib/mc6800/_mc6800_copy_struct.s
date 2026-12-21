	.module _mc6800_copy_struct
	.globl ___mc6800_copy_struct
	.globl sdcc_vreg0
	.globl sdcc_vreg1
	.globl sdcc_vreg2

	.area CSEG (CODE)

; sdcc_vreg0 = source, X = destination, A:B = nonzero byte count.
; Clobbers A, B, X, flags and sdcc_vreg0 through sdcc_vreg2.
___mc6800_copy_struct:
	tstb
	beq count_ready
	inca
count_ready:
	staa *sdcc_vreg2
copy_loop:
	stx *sdcc_vreg1
	ldx *sdcc_vreg0
	ldaa 0,x
	inx
	stx *sdcc_vreg0
	ldx *sdcc_vreg1
	staa 0,x
	inx
	decb
	bne copy_loop
	dec sdcc_vreg2
	bne copy_loop
	rts

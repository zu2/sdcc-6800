	.module _mc6800_copy_struct
	.globl ___mc6800_copy_struct
	.globl REGTEMP2
	.globl REGTEMP3
	.globl REGTEMP4

	.area CSEG (CODE)

; REGTEMP2 = source, X = destination, A:B = nonzero byte count.
; Clobbers A, B, X, flags and REGTEMP2 through REGTEMP4.
___mc6800_copy_struct:
	tstb
	beq count_ready
	inca
count_ready:
	staa *REGTEMP4
copy_loop:
	stx *REGTEMP3
	ldx *REGTEMP2
	ldaa 0,x
	inx
	stx *REGTEMP2
	ldx *REGTEMP3
	staa 0,x
	inx
	decb
	bne copy_loop
	dec REGTEMP4
	bne copy_loop
	rts

;-------------------------------------------------------------------------
; _divmodint.s - MC6800 division and remainder for the mc6800 calling convention
;
; Adapted from chibicc-6800-v1 libc/__div16x16.s.
; Copyright (c) 2025-2026, ZUKERAN, shin
;
; MIT License
;
; Permission is hereby granted, free of charge, to any person obtaining a copy
; of this software and associated documentation files (the "Software"), to deal
; in the Software without restriction, including without limitation the rights
; to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
; copies of the Software, and to permit persons to whom the Software is
; furnished to do so, subject to the following conditions:
;
; The above copyright notice and this permission notice shall be included in all
; copies or substantial portions of the Software.
;
; THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
; IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
; FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
; AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
; LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
; OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
; SOFTWARE.
;-------------------------------------------------------------------------

	.module _divmodint
	.globl ___divuint
	.globl ___moduint
	.globl ___divsint
	.globl ___modsint
	.globl sdcc_vreg0
	.globl sdcc_vreg1
	.globl sdcc_vreg2
	.globl ___divuint_PARM_2
	.globl ___moduint_PARM_2
	.globl ___divsint_PARM_2
	.globl ___modsint_PARM_2
	.area XSEG
___divuint_PARM_2:
	.ds 2
___moduint_PARM_2:
	.ds 2
___divsint_PARM_2:
	.ds 2
___modsint_PARM_2:
	.ds 2
	.area CSEG (CODE)

; A:B: dividend; second operand in memory or on the stack.
___divuint:
	staa *sdcc_vreg0
	stab *(sdcc_vreg0+1)
	ldx ___divuint_PARM_2
	stx *sdcc_vreg1
	jsr divmod16_core
	ldaa *sdcc_vreg0
	ldab *(sdcc_vreg0+1)
	coma
	comb
	rts
___moduint:
	staa *sdcc_vreg0
	stab *(sdcc_vreg0+1)
	ldx ___moduint_PARM_2
	stx *sdcc_vreg1
	jmp divmod16_core
___divsint:
	staa *sdcc_vreg0
	stab *(sdcc_vreg0+1)
	ldx ___divsint_PARM_2
	stx *sdcc_vreg1
	clr sdcc_vreg2
	tsta
	bpl divsint_x_pos
	nega
	negb
	sbca #0
	staa *sdcc_vreg0
	stab *(sdcc_vreg0+1)
	com sdcc_vreg2
divsint_x_pos:
	ldaa *sdcc_vreg1
	bpl divsint_y_pos
	ldab *(sdcc_vreg1+1)
	nega
	negb
	sbca #0
	staa *sdcc_vreg1
	stab *(sdcc_vreg1+1)
	com sdcc_vreg2
divsint_y_pos:
	jsr divmod16_core
	ldaa *sdcc_vreg0
	ldab *(sdcc_vreg0+1)
	coma
	comb
	tst sdcc_vreg2
	bmi divmod16_neg_2
	rts
divmod16_neg_2:
	nega
	negb
	sbca #0
	rts
___modsint:
	staa *sdcc_vreg0
	stab *(sdcc_vreg0+1)
	ldx ___modsint_PARM_2
	stx *sdcc_vreg1
	clr sdcc_vreg2
	tsta
	bpl modsint_x_pos
	nega
	negb
	sbca #0
	staa *sdcc_vreg0
	stab *(sdcc_vreg0+1)
	com sdcc_vreg2
modsint_x_pos:
	ldaa *sdcc_vreg1
	bpl modsint_y_pos
	ldab *(sdcc_vreg1+1)
	nega
	negb
	sbca #0
	staa *sdcc_vreg1
	stab *(sdcc_vreg1+1)
modsint_y_pos:
	jsr divmod16_core
	tst sdcc_vreg2
	bmi divmod16_neg_3
	rts
divmod16_neg_3:
	nega
	negb
	sbca #0
	rts
; Returns one's-complement quotient in sdcc_vreg0 and remainder in A:B.
divmod16_core:
	ldx #8
	clra
	clrb
00001$:
	rol sdcc_vreg0
	rolb
	rola
	subb *(sdcc_vreg1+1)
	sbca *sdcc_vreg1
	bcc 00002$
	addb *(sdcc_vreg1+1)
	adca *sdcc_vreg1
00002$:
	dex
	bne 00001$
	rol sdcc_vreg0
	ldx #8
00003$:
	rol sdcc_vreg0+1
	rolb
	rola
	subb *(sdcc_vreg1+1)
	sbca *sdcc_vreg1
	bcc 00004$
	addb *(sdcc_vreg1+1)
	adca *sdcc_vreg1
00004$:
	dex
	bne 00003$
	rol sdcc_vreg0+1
	rts

;-------------------------------------------------------------------------
; _divmodlong.s - MC6800 32-bit division and remainder for the mc6800 calling convention
;
; Adapted from chibicc-6800-v1 libc/__div32x32.s.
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

	.module _divmodlong
	.globl ___divulong
	.globl ___modulong
	.globl ___divslong
	.globl ___modslong
	.globl sdcc_vreg0
	.globl sdcc_vreg1
	.globl sdcc_vreg2
	.globl sdcc_vreg3
	.globl sdcc_vreg4
	.globl sdcc_vreg5
	.globl ___SDCC_mc6800_ret0
	.globl ___SDCC_mc6800_ret1
	.globl ___SDCC_mc6800_ret2
	.globl ___SDCC_mc6800_ret3
	.globl ___divulong_PARM_1
	.globl ___divulong_PARM_2
	.globl ___modulong_PARM_1
	.globl ___modulong_PARM_2
	.globl ___divslong_PARM_1
	.globl ___divslong_PARM_2
	.globl ___modslong_PARM_1
	.globl ___modslong_PARM_2
	.area XSEG
___divulong_PARM_1:
	.ds 4
___divulong_PARM_2:
	.ds 4
___modulong_PARM_1:
	.ds 4
___modulong_PARM_2:
	.ds 4
___divslong_PARM_1:
	.ds 4
___divslong_PARM_2:
	.ds 4
___modslong_PARM_1:
	.ds 4
___modslong_PARM_2:
	.ds 4
	.area CSEG (CODE)

; Return the 32-bit quotient or remainder in ret0..ret3.
___divulong:
	ldx ___divulong_PARM_1
	stx *sdcc_vreg4
	ldx ___divulong_PARM_1+2
	stx *sdcc_vreg5
	ldx ___divulong_PARM_2
	stx *sdcc_vreg2
	ldx ___divulong_PARM_2+2
	stx *sdcc_vreg3
	jsr div32_core
	ldaa *(sdcc_vreg4+3)
	staa *___SDCC_mc6800_ret0
	ldaa *(sdcc_vreg4+2)
	staa *___SDCC_mc6800_ret1
	ldaa *(sdcc_vreg4+1)
	staa *___SDCC_mc6800_ret2
	ldaa *(sdcc_vreg4+0)
	staa *___SDCC_mc6800_ret3
	rts
___modulong:
	ldx ___modulong_PARM_1
	stx *sdcc_vreg4
	ldx ___modulong_PARM_1+2
	stx *sdcc_vreg5
	ldx ___modulong_PARM_2
	stx *sdcc_vreg2
	ldx ___modulong_PARM_2+2
	stx *sdcc_vreg3
	jsr div32_core
	stab *___SDCC_mc6800_ret0
	staa *___SDCC_mc6800_ret1
	ldaa *(sdcc_vreg0+1)
	staa *___SDCC_mc6800_ret2
	ldaa *sdcc_vreg0
	staa *___SDCC_mc6800_ret3
	rts
___divslong:
	ldx ___divslong_PARM_1
	stx *sdcc_vreg4
	ldx ___divslong_PARM_1+2
	stx *sdcc_vreg5
	ldx ___divslong_PARM_2
	stx *sdcc_vreg2
	ldx ___divslong_PARM_2+2
	stx *sdcc_vreg3
	clr sdcc_vreg1
	tst sdcc_vreg4
	bpl divslong_x_pos
	ldx #sdcc_vreg4
	jsr div32_negate
	com sdcc_vreg1
divslong_x_pos:
	tst sdcc_vreg2
	bpl divslong_y_pos
	ldx #sdcc_vreg2
	jsr div32_negate
	com sdcc_vreg1
divslong_y_pos:
	ldaa *sdcc_vreg1
	psha
	jsr div32_core
	pula
	tsta
	bpl divslong_result_positive
	ldx #sdcc_vreg4
	jsr div32_negate
divslong_result_positive:
	ldaa *(sdcc_vreg4+3)
	staa *___SDCC_mc6800_ret0
	ldaa *(sdcc_vreg4+2)
	staa *___SDCC_mc6800_ret1
	ldaa *(sdcc_vreg4+1)
	staa *___SDCC_mc6800_ret2
	ldaa *(sdcc_vreg4+0)
	staa *___SDCC_mc6800_ret3
	rts
___modslong:
	ldx ___modslong_PARM_1
	stx *sdcc_vreg4
	ldx ___modslong_PARM_1+2
	stx *sdcc_vreg5
	ldx ___modslong_PARM_2
	stx *sdcc_vreg2
	ldx ___modslong_PARM_2+2
	stx *sdcc_vreg3
	clr sdcc_vreg1
	tst sdcc_vreg4
	bpl modslong_x_pos
	ldx #sdcc_vreg4
	jsr div32_negate
	com sdcc_vreg1
modslong_x_pos:
	tst sdcc_vreg2
	bpl modslong_y_pos
	ldx #sdcc_vreg2
	jsr div32_negate
modslong_y_pos:
	ldaa *sdcc_vreg1
	psha
	jsr div32_core
	staa *sdcc_vreg5
	stab *(sdcc_vreg5+1)
	ldx *sdcc_vreg0
	stx *sdcc_vreg4
	pula
	tsta
	bpl modslong_result_positive
	ldx #sdcc_vreg4
	jsr div32_negate
modslong_result_positive:
	ldaa *(sdcc_vreg4+3)
	staa *___SDCC_mc6800_ret0
	ldaa *(sdcc_vreg4+2)
	staa *___SDCC_mc6800_ret1
	ldaa *(sdcc_vreg4+1)
	staa *___SDCC_mc6800_ret2
	ldaa *(sdcc_vreg4+0)
	staa *___SDCC_mc6800_ret3
	rts

; sdcc_vreg4:5 = quotient; sdcc_vreg0:A:B = remainder.
; sdcc_vreg2:3 = divisor; sdcc_vreg1 is scratch.
div32_core:
	ldx #sdcc_vreg4
	clra
	clrb
	stab *(sdcc_vreg0+1)
	staa *sdcc_vreg0
div32_byte:
	stab *(sdcc_vreg1+1)
	ldab #8
	stab *sdcc_vreg1
	ldab *(sdcc_vreg1+1)
div32_bit:
	asl 0,x
	rolb
	rola
	rol sdcc_vreg0+1
	rol sdcc_vreg0
	pshb
	psha
	subb *(sdcc_vreg3+1)
	sbca *sdcc_vreg3
	ldab *(sdcc_vreg0+1)
	sbcb *(sdcc_vreg2+1)
	ldaa *sdcc_vreg0
	sbca *sdcc_vreg2
	bcs div32_restore
	stab *(sdcc_vreg0+1)
	staa *sdcc_vreg0
	pula
	pulb
	subb *(sdcc_vreg3+1)
	sbca *sdcc_vreg3
	inc 0,x
	bra div32_next
div32_restore:
	pula
	pulb
div32_next:
	dec sdcc_vreg1
	bne div32_bit
	inx
	cpx #sdcc_vreg4+4
	bne div32_byte
	rts

; Negate the big-endian 32-bit value at X.
div32_negate:
	com 0,x
	com 1,x
	com 2,x
	com 3,x
	inc 3,x
	bne div32_neg_done
	inc 2,x
	bne div32_neg_done
	inc 1,x
	bne div32_neg_done
	inc 0,x
div32_neg_done:
	rts

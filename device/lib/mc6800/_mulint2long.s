;-------------------------------------------------------------------------
; _mulint2long.s - MC6800 widening multiplication for the mc6800 calling convention
;
; Adapted from chibicc-6800-v1 libc/__mul16x16u_32.s.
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

	.module _mulint2long
	.globl ___mulsint2slong
	.globl ___muluint2ulong
	.globl sdcc_vreg0
	.globl sdcc_vreg1
	.globl ___SDCC_mc6800_ret0
	.globl ___SDCC_mc6800_ret1
	.globl ___SDCC_mc6800_ret2
	.globl ___SDCC_mc6800_ret3

	.ifndef MUL_STACK_AUTO
	.globl ___mulsint2slong_PARM_2
	.globl ___muluint2ulong_PARM_2
	.area XSEG
___mulsint2slong_PARM_2:
___muluint2ulong_PARM_2:
	.ds 2
	.endif

	.area CSEG (CODE)

; A:B holds the first operand. The second is on the stack or in the parameter slot.
___mulsint2slong:
	bsr mul16
	; For each negative input subtract the other input from the high word.
	.ifdef MUL_STACK_AUTO
	tsx
	.endif
	tst *sdcc_vreg0
	bpl 00001$
	.ifdef MUL_STACK_AUTO
	subb 3,x
	sbca 2,x
	.else
	subb ___mulsint2slong_PARM_2+1
	sbca ___mulsint2slong_PARM_2
	.endif
00001$:
	.ifdef MUL_STACK_AUTO
	tst 2,x
	.else
	tst ___mulsint2slong_PARM_2
	.endif
	bpl mul16_return
	subb *(sdcc_vreg0+1)
	sbca *sdcc_vreg0
	bra mul16_return

___muluint2ulong:
	bsr mul16

mul16_return:
	staa *___SDCC_mc6800_ret3
	stab *___SDCC_mc6800_ret2
	ldaa *(sdcc_vreg1+1)
	staa *___SDCC_mc6800_ret0
	ldaa *sdcc_vreg1
	staa *___SDCC_mc6800_ret1
	rts

; A:B and sdcc_vreg1 form the high and low words of the unsigned product.
; Rotate one multiplier byte at a time, as in chibicc-6800-v1.
mul16:
	staa *sdcc_vreg0
	stab *(sdcc_vreg0+1)
	.ifdef MUL_STACK_AUTO
	; Skip the caller return address and the return address from BSR.
	tsx
	ldx 4,x
	.else
	ldx ___muluint2ulong_PARM_2
	.endif
	stx *sdcc_vreg1
	ldx #8
	clra
	clrb
00001$:
	ror sdcc_vreg1+1
	bcc 00002$
	addb *(sdcc_vreg0+1)
	adca *sdcc_vreg0
00002$:
	rora
	rorb
	dex
	bne 00001$
	ror sdcc_vreg1+1
	ldx #8
00003$:
	ror sdcc_vreg1
	bcc 00004$
	addb *(sdcc_vreg0+1)
	adca *sdcc_vreg0
00004$:
	rora
	rorb
	dex
	bne 00003$
	ror sdcc_vreg1
	rts

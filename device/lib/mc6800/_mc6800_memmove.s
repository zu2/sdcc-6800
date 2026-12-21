;-------------------------------------------------------------------------
; _memmove.s - MC6800 memmove for the mc6800 calling convention
;
; Adapted from chibicc-6800-v1 libc/__memmove.s.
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

	.module _mc6800_memmove
	.globl _memmove
	.globl sdcc_vreg0
	.globl sdcc_vreg1
	.globl sdcc_vreg2
	.globl sdcc_vreg3
	.globl _memmove_PARM_2
	.globl _memmove_PARM_3
	.area XSEG
_memmove_PARM_2:
	.ds 2
_memmove_PARM_3:
	.ds 2
	.area CSEG (CODE)
_memmove:
	staa *sdcc_vreg0
	stab *(sdcc_vreg0+1)
	staa *sdcc_vreg3
	stab *(sdcc_vreg3+1)
	ldx _memmove_PARM_2
	stx *sdcc_vreg1
	ldx _memmove_PARM_3
	beq memmove_zero
	stx *sdcc_vreg2
	ldaa *sdcc_vreg0
	ldab *(sdcc_vreg0+1)
	subb *(sdcc_vreg1+1)
	sbca *sdcc_vreg1
	bcs memmove_forward
	ldx *sdcc_vreg0
	cpx *sdcc_vreg1
	beq memmove_zero
	ldaa *sdcc_vreg2
	ldab *(sdcc_vreg2+1)
	addb *(sdcc_vreg1+1)
	adca *sdcc_vreg1
	staa *sdcc_vreg1
	stab *(sdcc_vreg1+1)
	ldaa *sdcc_vreg2
	ldab *(sdcc_vreg2+1)
	addb *(sdcc_vreg0+1)
	adca *sdcc_vreg0
	staa *sdcc_vreg0
	stab *(sdcc_vreg0+1)
	ldab *(sdcc_vreg2+1)
	beq memmove_backward_ready
	inc sdcc_vreg2
memmove_backward_ready:
memmove_backward_loop:
	ldx *sdcc_vreg1
	dex
	ldaa 0,x
	stx *sdcc_vreg1
	ldx *sdcc_vreg0
	dex
	staa 0,x
	stx *sdcc_vreg0
	decb
	bne memmove_backward_loop
	dec sdcc_vreg2
	bne memmove_backward_loop
	bra memmove_zero
memmove_forward:
	ldab *(sdcc_vreg2+1)
	beq memmove_forward_ready
	inc sdcc_vreg2
memmove_forward_ready:
memmove_forward_loop:
	ldx *sdcc_vreg1
	ldaa 0,x
	inx
	stx *sdcc_vreg1
	ldx *sdcc_vreg0
	staa 0,x
	inx
	stx *sdcc_vreg0
	decb
	bne memmove_forward_loop
	dec sdcc_vreg2
	bne memmove_forward_loop
memmove_zero:
	ldaa *sdcc_vreg3
	ldab *(sdcc_vreg3+1)
	rts

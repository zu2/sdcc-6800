;-------------------------------------------------------------------------
; _memset.s - MC6800 memset for the mc6800-stack-auto calling convention
;
; Adapted from chibicc-6800-v1 libc/__memset.s.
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

	.module _mc6800_memset
	.globl _memset
	.globl sdcc_vreg0
	.globl sdcc_vreg1
	.globl sdcc_vreg2
	.globl sdcc_vreg4
	.area CSEG (CODE)
_memset:
	staa *sdcc_vreg0
	stab *(sdcc_vreg0+1)
	tsx
	ldab 3,x
	stab *(sdcc_vreg1+1)
	ldaa 4,x
	ldab 5,x
	stab *(sdcc_vreg2+1)
	andb #0xfc
	bne memset_blocks
	tsta
	beq memset_tail_setup
memset_blocks:
	addb *(sdcc_vreg0+1)
	adca *sdcc_vreg0
	stab *(sdcc_vreg4+1)
	staa *sdcc_vreg4
	ldab *(sdcc_vreg1+1)
	ldx *sdcc_vreg0
memset_loop:
	stab 0,x
	inx
	stab 0,x
	inx
	stab 0,x
	inx
	stab 0,x
	inx
	cpx *sdcc_vreg4
	bne memset_loop
	bra memset_tail
memset_tail_setup:
	ldab *(sdcc_vreg1+1)
	ldx *sdcc_vreg0
memset_tail:
	ldaa *(sdcc_vreg2+1)
	anda #3
	beq memset_zero
	stab 0,x
	deca
	beq memset_zero
	stab 1,x
	deca
	beq memset_zero
	stab 2,x
memset_zero:
	ldaa *sdcc_vreg0
	ldab *(sdcc_vreg0+1)
	rts

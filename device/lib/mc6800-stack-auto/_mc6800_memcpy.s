;-------------------------------------------------------------------------
; _memcpy.s - MC6800 memcpy for the mc6800-stack-auto calling convention
;
; Adapted from chibicc-6800-v1 libc/__memcpy.s.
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

	.module _mc6800_memcpy
	.globl ___memcpy
	.globl sdcc_vreg0
	.globl sdcc_vreg1
	.globl sdcc_vreg2
	.globl sdcc_vreg3
	.area CSEG (CODE)
___memcpy:
	staa *sdcc_vreg0
	stab *(sdcc_vreg0+1)
	staa *sdcc_vreg3
	stab *(sdcc_vreg3+1)
	tsx
	ldx 2,x
	stx *sdcc_vreg1
	tsx
	ldx 4,x
	beq memcpy_zero
	stx *sdcc_vreg2
	ldab *(sdcc_vreg2+1)
	beq memcpy_count_ready
	inc sdcc_vreg2
memcpy_count_ready:
memcpy_loop:
	ldx *sdcc_vreg1
	ldaa 0,x
	inx
	stx *sdcc_vreg1
	ldx *sdcc_vreg0
	staa 0,x
	inx
	stx *sdcc_vreg0
	decb
	bne memcpy_loop
	dec sdcc_vreg2
	bne memcpy_loop
memcpy_zero:
	ldaa *sdcc_vreg3
	ldab *(sdcc_vreg3+1)
	rts

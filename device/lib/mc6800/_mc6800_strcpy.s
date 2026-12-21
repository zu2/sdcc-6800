;-------------------------------------------------------------------------
; _memcpy.s - MC6800 memcpy for the mc6800 calling convention
;
; Adapted from chibicc-6800-v1 libc/__strcpy.s.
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

	.module _mc6800_strcpy
	.globl _strcpy
	.globl sdcc_vreg0
	.globl sdcc_vreg1
	.globl sdcc_vreg3
	.globl _strcpy_PARM_2
	.area XSEG
_strcpy_PARM_2:
	.ds 2
	.area CSEG (CODE)
_strcpy:
	staa *sdcc_vreg0
	stab *(sdcc_vreg0+1)
	staa *sdcc_vreg3
	stab *(sdcc_vreg3+1)
	ldx _strcpy_PARM_2
strcpy_start:
	ldaa 0,x
	beq strcpy_last_a
	ldab 1,x
	beq strcpy_last_b
	inx
	inx
	stx *sdcc_vreg1
	ldx *sdcc_vreg0
	staa 0,x
	stab 1,x
	inx
	inx
	stx *sdcc_vreg0
	ldx *sdcc_vreg1
	bra strcpy_start
strcpy_last_b:
	ldx *sdcc_vreg0
	stab 1,x
	staa 0,x
	bra strcpy_return
strcpy_last_a:
	ldx *sdcc_vreg0
	staa 0,x
strcpy_return:
	ldaa *sdcc_vreg3
	ldab *(sdcc_vreg3+1)
	rts

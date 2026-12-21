;-------------------------------------------------------------------------
; _memcpy.s - MC6800 memcpy for the mc6800 calling convention
;
; Adapted from chibicc-6800-v1 libc/__strstr.s.
; Copyright (c) 2026, ZUKERAN, shin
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

	.module _mc6800_strstr
	.globl _strstr
	.globl sdcc_vreg0
	.globl sdcc_vreg1
	.globl sdcc_vreg2
	.globl sdcc_vreg3
	.globl _strstr_PARM_2
	.area XSEG
_strstr_PARM_2:
	.ds 2
	.area CSEG (CODE)
_strstr:
	staa *sdcc_vreg0
	stab *(sdcc_vreg0+1)
	ldx _strstr_PARM_2
	stx *sdcc_vreg1
	ldab 0,x
	beq strstr_found
strstr_outer:
	ldx *sdcc_vreg0
	ldab 0,x
	beq strstr_null
	stx *sdcc_vreg2
	ldx *sdcc_vreg1
strstr_inner:
	ldab 0,x
	beq strstr_found
	inx
	stx *sdcc_vreg3
	ldx *sdcc_vreg2
	cmpb 0,x
	bne strstr_advance
	inx
	stx *sdcc_vreg2
	ldx *sdcc_vreg3
	bra strstr_inner
strstr_advance:
	ldx *sdcc_vreg0
	inx
	stx *sdcc_vreg0
	bra strstr_outer
strstr_found:
	ldaa *sdcc_vreg0
	ldab *(sdcc_vreg0+1)
	rts
strstr_null:
	clra
	clrb
	rts

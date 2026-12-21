;-------------------------------------------------------------------------
; _memcpy.s - MC6800 memcpy for the mc6800 calling convention
;
; Adapted from chibicc-6800-v1 libc/__strncmp.s.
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

	.module _mc6800_strncmp
	.globl _strncmp
	.globl sdcc_vreg0
	.globl sdcc_vreg1
	.globl sdcc_vreg2
	.globl _strncmp_PARM_2
	.globl _strncmp_PARM_3
	.area XSEG
_strncmp_PARM_2:
	.ds 2
_strncmp_PARM_3:
	.ds 2
	.area CSEG (CODE)
_strncmp:
	staa *sdcc_vreg0
	stab *(sdcc_vreg0+1)
	ldx _strncmp_PARM_2
	stx *sdcc_vreg1
	ldx _strncmp_PARM_3
	beq strncmp_equal
	stx *sdcc_vreg2
	ldab *(sdcc_vreg2+1)
	beq strncmp_count_ready
	inc sdcc_vreg2
strncmp_count_ready:
strncmp_loop:
	ldx *sdcc_vreg0
	ldaa 0,x
	inx
	stx *sdcc_vreg0
	ldx *sdcc_vreg1
	cmpa 0,x
	bne strncmp_different
	tsta
	beq strncmp_equal
	inx
	stx *sdcc_vreg1
	decb
	bne strncmp_loop
	dec sdcc_vreg2
	bne strncmp_loop
strncmp_equal:
	clra
	clrb
	rts
strncmp_different:
	bcs strncmp_less
	clra
	ldab #1
	rts
strncmp_less:
	ldaa #0xff
	ldab #0xff
	rts

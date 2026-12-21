;-------------------------------------------------------------------------
; _memcpy.s - MC6800 memcpy for the mc6800 calling convention
;
; Adapted from chibicc-6800-v1 libc/__strncpy.s.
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

	.module _mc6800_strncpy
	.globl _strncpy
	.globl sdcc_vreg0
	.globl sdcc_vreg1
	.globl sdcc_vreg2
	.globl sdcc_vreg3
	.globl _strncpy_PARM_2
	.globl _strncpy_PARM_3
	.area XSEG
_strncpy_PARM_2:
	.ds 2
_strncpy_PARM_3:
	.ds 2
	.area CSEG (CODE)
_strncpy:
	staa *sdcc_vreg0
	stab *(sdcc_vreg0+1)
	staa *sdcc_vreg3
	stab *(sdcc_vreg3+1)
	ldx _strncpy_PARM_2
	stx *sdcc_vreg1
	ldx _strncpy_PARM_3
	beq strncpy_return
	stx *sdcc_vreg2
	ldab *(sdcc_vreg2+1)
	beq strncpy_count_ready
	inc sdcc_vreg2
strncpy_count_ready:
strncpy_loop:
	ldx *sdcc_vreg1
	ldaa 0,x
	inx
	stx *sdcc_vreg1
	ldx *sdcc_vreg0
	staa 0,x
	beq strncpy_fill
	inx
	stx *sdcc_vreg0
	decb
	bne strncpy_loop
	dec sdcc_vreg2
	bne strncpy_loop
	bra strncpy_return
strncpy_fill:
	inx
	decb
	bne strncpy_fill_byte
	dec sdcc_vreg2
	beq strncpy_return
strncpy_fill_byte:
	clr 0,x
	bra strncpy_fill
strncpy_return:
	ldaa *sdcc_vreg3
	ldab *(sdcc_vreg3+1)
	rts

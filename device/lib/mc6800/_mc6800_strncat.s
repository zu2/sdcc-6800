;-------------------------------------------------------------------------
; _memcpy.s - MC6800 memcpy for the mc6800 calling convention
;
; Adapted from chibicc-6800-v1 libc/__strncat.s.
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

	.module _mc6800_strncat
	.globl _strncat
	.globl sdcc_vreg0
	.globl sdcc_vreg1
	.globl sdcc_vreg2
	.globl sdcc_vreg3
	.globl _strncat_PARM_2
	.globl _strncat_PARM_3
	.area XSEG
_strncat_PARM_2:
	.ds 2
_strncat_PARM_3:
	.ds 2
	.area CSEG (CODE)
_strncat:
	staa *sdcc_vreg3
	stab *(sdcc_vreg3+1)
	ldx _strncat_PARM_2
	stx *sdcc_vreg1
	ldx _strncat_PARM_3
	beq strncat_return
	stx *sdcc_vreg2
	ldab *(sdcc_vreg2+1)
	beq strncat_count_ready
	inc sdcc_vreg2
strncat_count_ready:
	ldx *sdcc_vreg3
	ldaa 0,x
	beq strncat_end_seek
strncat_seek:
	inx
	ldaa 0,x
	bne strncat_seek
strncat_end_seek:
	stx *sdcc_vreg0
strncat_loop:
	ldx *sdcc_vreg1
	ldaa 0,x
	inx
	stx *sdcc_vreg1
	ldx *sdcc_vreg0
	staa 0,x
	beq strncat_return
	inx
	stx *sdcc_vreg0
	decb
	bne strncat_loop
	dec sdcc_vreg2
	bne strncat_loop
	ldx *sdcc_vreg0
	clr 0,x
strncat_return:
	ldaa *sdcc_vreg3
	ldab *(sdcc_vreg3+1)
	rts

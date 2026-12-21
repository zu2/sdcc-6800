;-------------------------------------------------------------------------
; _memcpy.s - MC6800 memcpy for the mc6800 calling convention
;
; Adapted from chibicc-6800-v1 libc/__strtok.s.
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

	.module _mc6800_strtok
	.globl _strtok
	.globl sdcc_vreg0
	.globl sdcc_vreg1
	.globl sdcc_vreg2
	.area XSEG
strtok_next:
	.ds 2
	.globl _strtok_PARM_2
_strtok_PARM_2:
	.ds 2
	.area CSEG (CODE)
_strtok:
	staa *sdcc_vreg0
	stab *(sdcc_vreg0+1)
	ldx _strtok_PARM_2
	stx *sdcc_vreg1
	ldx *sdcc_vreg0
	bne strtok_skip
	ldx strtok_next
	stx *sdcc_vreg0
strtok_skip:
	beq strtok_null
	ldaa 0,x
	beq strtok_finish
	ldx *sdcc_vreg1
strtok_skip_scan:
	ldab 0,x
	beq strtok_token
	cba
	beq strtok_skip_one
	inx
	bra strtok_skip_scan
strtok_skip_one:
	ldx *sdcc_vreg0
	inx
	stx *sdcc_vreg0
	bra strtok_skip
strtok_advance:
	ldaa 0,x
	beq strtok_finish_token
	ldx *sdcc_vreg1
strtok_find_scan:
	ldab 0,x
	beq strtok_next_char
	cba
	beq strtok_delimiter
	inx
	bra strtok_find_scan
strtok_token:
	ldx *sdcc_vreg0
	stx *sdcc_vreg2
strtok_next_char:
	ldx *sdcc_vreg0
	inx
	stx *sdcc_vreg0
	bra strtok_advance
strtok_delimiter:
	ldx *sdcc_vreg0
	clr 0,x
	inx
	stx strtok_next
	bra strtok_return
strtok_finish_token:
	ldx #0
	stx strtok_next
strtok_return:
	ldaa *sdcc_vreg2
	ldab *(sdcc_vreg2+1)
	rts
strtok_finish:
	ldx #0
	stx strtok_next
strtok_null:
	clra
	clrb
	rts

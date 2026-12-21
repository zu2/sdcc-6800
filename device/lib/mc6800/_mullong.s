;-------------------------------------------------------------------------
; _mullong.s - MC6800 32-bit multiplication for the mc6800 calling convention
;
; Adapted from chibicc-6800-v1 libc/__mul32x32.s.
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

	.module _mullong
	.globl ___mullong
	.globl sdcc_vreg0
	.globl sdcc_vreg1
	.globl sdcc_vreg2
	.globl sdcc_vreg3
	.globl sdcc_vreg4
	.globl ___SDCC_mc6800_ret0
	.globl ___SDCC_mc6800_ret1
	.globl ___SDCC_mc6800_ret2
	.globl ___SDCC_mc6800_ret3
	.globl ___mullong_PARM_1
	.globl ___mullong_PARM_2
	.area XSEG
___mullong_PARM_1:
	.ds 4
___mullong_PARM_2:
	.ds 4
	.area CSEG (CODE)

; Return the low 32 bits of the product.
___mullong:
	ldx ___mullong_PARM_1
	stx *sdcc_vreg2
	ldx ___mullong_PARM_1+2
	stx *sdcc_vreg3
	ldx ___mullong_PARM_2
	stx *sdcc_vreg1
	ldx ___mullong_PARM_2+2
	stx *sdcc_vreg4
        ldx #0
        stx *sdcc_vreg0
;
        clrb
        clra
;
	ldx #8
;
        lsr  *sdcc_vreg2+3
00001$:
        bcc  00002$
        addb *sdcc_vreg4+1
        adca *sdcc_vreg4
        psha
        ldaa *sdcc_vreg1+1
        adca *sdcc_vreg0+1
        staa *sdcc_vreg0+1
        ldaa *sdcc_vreg1
        adca *sdcc_vreg0
        staa *sdcc_vreg0
        pula
00002$: ror sdcc_vreg0
        ror *sdcc_vreg0+1
        rora
        rorb
        ror *sdcc_vreg2+3
	dex
	bne 00001$
;
	ldx #8
	lsr *sdcc_vreg2+2
00003$:
        bcc  00004$
        addb *sdcc_vreg4+1
        adca *sdcc_vreg4
        psha
        ldaa *sdcc_vreg1+1
        adca *sdcc_vreg0+1
        staa *sdcc_vreg0+1
        pula
00004$: ror sdcc_vreg0+1
        rora
        rorb
        ror *sdcc_vreg2+2
	dex
	bne 00003$
;
	ldx #8
	lsr *sdcc_vreg2+1
00005$:
        bcc  00006$
        addb *sdcc_vreg4+1
        adca *sdcc_vreg4
00006$: rora
        rorb
        ror *sdcc_vreg2+1
	dex
	bne 00005$
;
	ldx #8
	ldaa *sdcc_vreg2
	lsra
00007$:
        bcc  00008$
        addb *sdcc_vreg4+1
00008$: rorb
        rora
	dex
	bne 00007$
;
	staa *sdcc_vreg2
	ldaa *(sdcc_vreg2+3)
	staa *___SDCC_mc6800_ret0
	ldaa *(sdcc_vreg2+2)
	staa *___SDCC_mc6800_ret1
	ldaa *(sdcc_vreg2+1)
	staa *___SDCC_mc6800_ret2
	ldaa *(sdcc_vreg2+0)
	staa *___SDCC_mc6800_ret3
	rts

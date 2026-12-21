; PSEUDO registers used by SDCC codegen
; ___SDCC_mc6800_ret used for return values
; sdcc_vreg0..5: 16-bit temporaries for assembly routines
; IREG0..4: imaginary registers for register allocation
; IREG0: two 8-bit values
; IREG1: 16-bit non-pointer values
; IREG2, IREG3: pointers
; IREG4: 16-bit values and pointers (--stack-auto or __reentrant)
; TEMP0..5: code generator temporaries (NUM_TEMP_REGS)
; Keep ISR_SAVE_SIZE in gen.c in sync with regs_start..regs_end.

	.module __sdcc_regs

	.area	ZP (PAG)
___SDCC_mc6800_regs_start::
___SDCC_mc6800_ret::
	.ds 8
IREG0::
	.ds 2
IREG1::
	.ds 2
TEMP0::
sdcc_vreg0::
	.ds 2
TEMP1::
sdcc_vreg1::
	.ds 2
TEMP2::
sdcc_vreg2::
	.ds 2
TEMP3::
sdcc_vreg3::
	.ds 2
TEMP4::
sdcc_vreg4::
	.ds 2
TEMP5::
sdcc_vreg5::
	.ds 2
IREG2::
	.ds 2
IREG3::
	.ds 2
IREG4::
	.ds 2
___SDCC_mc6800_regs_end::

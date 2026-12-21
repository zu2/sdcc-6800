; PSEUDO registers used by SDCC codegen
; ___SDCC_mc6800_retX used for return values
; ___SDCC_mc6800_tmpX used for temporaries
; REGTEMP0: two 8-bit values
; REGTEMP1: 16-bit non-pointer values
; REGTEMP2..7: code generator temporaries (NUM_TEMP_REGS)
; REGTEMPX, REGTEMPY: pointers
; REGTEMPZ: 16-bit values and pointers (--stack-auto or __reentrant)
; Keep ISR_SAVE_SIZE in gen.c in sync with ret0..regs_end.

	.module __sdcc_regs

	.area	ZP (PAG)
___SDCC_mc6800_ret0::
	.ds 1
___SDCC_mc6800_ret1::
	.ds 1
___SDCC_mc6800_ret2::
	.ds 1
___SDCC_mc6800_ret3::
	.ds 1
___SDCC_mc6800_ret4::
	.ds 1
___SDCC_mc6800_ret5::
	.ds 1
___SDCC_mc6800_ret6::
	.ds 1
___SDCC_mc6800_ret7::
	.ds 1
REGTEMP0::
___SDCC_mc6800_tmp0::
	.ds 2
REGTEMP1::
___SDCC_mc6800_tmp1::
	.ds 2
REGTEMP2::
sdcc_vreg0::
___SDCC_mc6800_tmp2::
	.ds 2
REGTEMP3::
sdcc_vreg1::
___SDCC_mc6800_tmp3::
	.ds 2
REGTEMP4::
sdcc_vreg2::
___SDCC_mc6800_tmp4::
	.ds 2
REGTEMP5::
sdcc_vreg3::
___SDCC_mc6800_tmp5::
	.ds 2
REGTEMP6::
sdcc_vreg4::
___SDCC_mc6800_tmp6::
	.ds 2
REGTEMP7::
sdcc_vreg5::
___SDCC_mc6800_tmp7::
	.ds 2
REGTEMPX::
	.ds 2
REGTEMPY::
	.ds 2
REGTEMPZ::
	.ds 2
___SDCC_mc6800_regs_end::

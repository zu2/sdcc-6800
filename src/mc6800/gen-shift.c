/*-------------------------------------------------------------------------
  gen-shift.c - MC6800 shifts

  Copyright (C) 1998, Sandeep Dutta . sandeep.dutta@usa.net
  Copyright (C) 1999, Jean-Louis VERN.jlvern@writeme.com
  Bug Fixes - Wojciech Stryjewski  wstryj1@tiger.lsu.edu (1999 v2.1.9a)
  Hacked for the 68MC6800:
  Copyright (C) 2003, Erik Petrich
  Copyright (c) 2023, Philipp Klaus Krause philipp@colecovision.eu

  This program is free software; you can redistribute it and/or modify it
  under the terms of the GNU General Public License as published by the
  Free Software Foundation; either version 2, or (at your option) any
  later version.

  This program is distributed in the hope that it will be useful,
  but WITHOUT ANY WARRANTY; without even the implied warranty of
  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
  GNU General Public License for more details.

  You should have received a copy of the GNU General Public License
  along with this program; if not, write to the Free Software
  Foundation, 59 Temple Place - Suite 330, Boston, MA 02111-1307, USA.
-------------------------------------------------------------------------*/

/* Use the D macro for basic (unobtrusive) debugging messages */
#define D(x) do if (options.verboseAsm) { x; } while (0)

#include <string.h>

#include "common.h"
#include "mc6800.h"
#include "ralloc.h"
#include "gen.h"

/*-----------------------------------------------------------------*/
/* AccLsh - left shift accumulator by known count                  */
/*-----------------------------------------------------------------*/
void
mc6800_AccLsh (reg_info *reg, int shCount)
{
  int i;

  shCount &= 0x0007;            // shCount : 0..7

  /* For shift counts of 6 and 7, the unrolled loop is never optimal.      */
  switch (shCount)
    {
    case 6:
      mc6800_emitOpWithAcc ("ror", reg, MODE_INH, "");
      mc6800_emitOpWithAcc ("ror", reg, MODE_INH, "");
      mc6800_emitOpWithAcc ("ror", reg, MODE_INH, "");
      mc6800_emitOpWithAcc ("and", reg, MODE_IMM, "#0xc0");
      /* total: 8 cycles, 5 bytes */
      return;
    case 7:
      mc6800_emitOpWithAcc ("ror", reg, MODE_INH, "");
      mc6800_emitOpWithAcc ("lda", reg, MODE_IMM, "#0");
      mc6800_emitOpWithAcc ("ror", reg, MODE_INH, "");
      /* total: 6 cycles, 4 bytes */
      return;
    }

  /* asla and aslb are 2 cycles and 1 byte each, so an unrolled   */
  /* loop is used for the shift counts below 6.                   */
  for (i = 0; i < shCount; i++)
    mc6800_emitOpWithAcc ("asl", reg, MODE_INH, "");
}


/*-----------------------------------------------------------------*/
/* AccSRsh - signed right shift accumulator by known count         */
/*-----------------------------------------------------------------*/
static void
AccSRsh (reg_info *reg, int shCount)
{
  int i;

  shCount &= 0x0007;            // shCount : 0..7

  if (shCount == 7)
    {
      mc6800_emitOpWithAcc ("rol", reg, MODE_INH, "");
      mc6800_emitOpWithAcc ("lda", reg, MODE_IMM, "#0x00");
      mc6800_emitOpWithAcc ("sbc", reg, MODE_IMM, "#0x00");
      /* total: 6 cycles, 5 bytes */
      return;
    }

  for (i = 0; i < shCount; i++)
    mc6800_emitOpWithAcc ("asr", reg, MODE_INH, "");
}

/*-----------------------------------------------------------------*/
/* AccRsh - right shift accumulator by known count                 */
/*-----------------------------------------------------------------*/
void
mc6800_AccRsh (reg_info *reg, int shCount, bool sign)
{
  int i;

  if (sign)
    {
      AccSRsh (reg, shCount);
      return;
    }

  shCount &= 0x0007;            // shCount : 0..7

  /* For shift counts of 6 and 7, the unrolled loop is never optimal.      */
  switch (shCount)
    {
    case 6:
      mc6800_emitOpWithAcc ("rol", reg, MODE_INH, "");
      mc6800_emitOpWithAcc ("rol", reg, MODE_INH, "");
      mc6800_emitOpWithAcc ("rol", reg, MODE_INH, "");
      mc6800_emitOpWithAcc ("and", reg, MODE_IMM, "#0x03");
      /* total: 8 cycles, 5 bytes */
      return;
    case 7:
      mc6800_emitOpWithAcc ("rol", reg, MODE_INH, "");
      mc6800_emitOpWithAcc ("rol", reg, MODE_INH, "");
      mc6800_emitOpWithAcc ("and", reg, MODE_IMM, "#0x01");
      /* total: 6 cycles, 4 bytes */
      return;
    }

  /* lsra and lsrb are 2 cycles and 1 byte each, so an unrolled   */
  /* loop is used for the shift counts below 6.                   */ /* TODO */
  for (i = 0; i < shCount; i++)
    mc6800_emitOpWithAcc ("lsr", reg, MODE_INH, "");
}


static float
guessShiftCount (const iCode *ic, const operand *count)
{
  struct valinfo range = getOperandValinfo (ic, count, false);

  if (range.nothing || range.anything || range.min < 0 || range.max > 255
      || (range.min == 0 && range.max == 255))
    return 1.0f;

  return (range.min + range.max) * 0.5f;
}

static void
genLeftShiftLiteral (asmop *dst, asmop *src, unsigned long count, unsigned topbytemask, const iCode *ic)
{
  int size = dst->size;
  asmop *xsave = NULL;

  if ((src->type == AOP_SOF || dst->type == AOP_SOF) && !mc6800_reg_x->isFree)
    {
      xsave = mc6800_allocTempAop (2);
      mc6800_storeRegToAop (mc6800_reg_x, xsave, 0);
      mc6800_reg_x->isFree = true;
      if (IS_AOP_X (src))
        src = xsave;
    }

  if (count > 8u * size)
    count = 8u * size;

  if (size == 1)
    {
      reg_info *acc = mc6800_chooseResultAcc (ic);
      int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);

      mc6800_setupXForAop (src);
      mc6800_loadRegFromAop (acc, src, 0);
      for (unsigned long i = 0; i < count; i++)
        mc6800_emitOpWithAcc ("asl", acc, MODE_INH, "");
      if (topbytemask != 0xff)
        mc6800_emitOpWithAcc ("and", acc, MODE_IMM, "#0x%02x", topbytemask);
      mc6800_setupXForAop (dst);
      mc6800_storeRegToAop (acc, dst, 0);
      mc6800_pullAccs (pushedaccs);
    }
  else if (size == 2)
    {
      int pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_D);

      mc6800_setupXForAop (src);
      mc6800_loadRegFromAop (mc6800_reg_d, src, 0);
      for (unsigned long i = 0; i < count; i++)
        {
          mc6800_emitOp ("aslb", MODE_INH, "");
          mc6800_emitOp ("rola", MODE_INH, "");
        }
      if (topbytemask != 0xff)
        mc6800_emitOp ("anda", MODE_IMM, "#0x%02x", topbytemask);
      mc6800_setupXForAop (dst);
      mc6800_storeRegToAop (mc6800_reg_d, dst, 0);
      mc6800_pullAccs (pushedaccs);
    }
  else
    {
      struct xbases xbases;
      reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_D);
      int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);

      // Copy src to dst.
      mc6800_setupXBases (&xbases, src, NULL, dst);
      if (!mc6800_sameRegs (src, dst))
        for (int offset = 0; offset < size; offset++)
          {
            mc6800_switchXToAop (&xbases, src);
            mc6800_loadRegFromAop (acc, src, offset);
            mc6800_switchXToAop (&xbases, dst);
            mc6800_storeRegToAop (acc, dst, offset);
          }
      mc6800_switchXToAop (&xbases, dst);
      mc6800_freeXBases (&xbases);

      if (count)
        {
          symbol *loop = mc6800_newTempLabel ();

          mc6800_loadRegFromConst (acc, count);
          mc6800_emitLabel (loop);
          float loopStartCycles = mc6800_getCycles ();
          mc6800_rmwWithAop ("asl", dst, 0);
          for (int offset = 1; offset < size; offset++)
            mc6800_rmwWithAop ("rol", dst, offset);
          mc6800_emitOpWithAcc ("dec", acc, MODE_INH, "");
          mc6800_emitBranch ("bne", loop);
          mc6800_addCycles ((mc6800_getCycles () - loopStartCycles) * (count - 1));
        }
      if (topbytemask != 0xff)
        {
          mc6800_loadRegFromAop (acc, dst, size - 1);
          mc6800_emitOpWithAcc ("and", acc, MODE_IMM, "#0x%02x", topbytemask);
          mc6800_storeRegToAop (acc, dst, size - 1);
        }
      mc6800_pullAccs (pushedaccs);
    }

  if (xsave)
    {
      if (!mc6800_regDead (X_IDX, ic))
        restoreX (xsave);
      else
        mc6800_freeTempAop (xsave);
    }
}

static void
genLeftShiftVariable (asmop *dst, asmop *src, asmop *count, unsigned topbytemask, const iCode *ic)
{
  int size = dst->size;
  asmop *xsave = NULL;
  symbol *loop = mc6800_newTempLabel ();
  symbol *done = mc6800_newTempLabel ();

  if ((src->type == AOP_SOF || count->type == AOP_SOF || dst->type == AOP_SOF) && !mc6800_reg_x->isFree)
    {
      xsave = mc6800_allocTempAop (2);
      mc6800_storeRegToAop (mc6800_reg_x, xsave, 0);
      mc6800_reg_x->isFree = true;
      if (IS_AOP_X (src))
        src = xsave;
      if (IS_AOP_X (count))
        count = xsave;
    }

  int pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_D);

  if (size == 1)
    {
      reg_info *acc = mc6800_chooseResultAcc (ic);
      reg_info *countreg = acc == mc6800_reg_a ? mc6800_reg_b : mc6800_reg_a;
      asmop *valsave = NULL;

      // countreg may contain src.
      if (src->regmask & countreg->mask)
        {
          valsave = mc6800_allocTempAop (1);
          mc6800_storeRegToAop (src->aopu.aop_reg[0], valsave, 0);
          src = valsave;
        }
      mc6800_setupXForAop (count);
      mc6800_loadRegFromAop (countreg, count, 0);
      mc6800_setupXForAop (src);
      mc6800_loadRegFromAop (acc, src, 0);
      if (valsave)
        mc6800_freeTempAop (valsave);

      mc6800_emitOpWithAcc ("tst", countreg, MODE_INH, "");
      mc6800_emitBranch ("beq", done);
      mc6800_emitLabel (loop);
      float loopStartCycles = mc6800_getCycles ();
      mc6800_emitOpWithAcc ("asl", acc, MODE_INH, "");
      mc6800_emitOpWithAcc ("dec", countreg, MODE_INH, "");
      mc6800_emitBranch ("bne", loop);
      mc6800_addCycles ((mc6800_getCycles () - loopStartCycles)
                       * (guessShiftCount (ic, IC_RIGHT (ic)) - 1));
      mc6800_emitLabel (done);
      if (topbytemask != 0xff)
        mc6800_emitOpWithAcc ("and", acc, MODE_IMM, "#0x%02x", topbytemask);
      mc6800_setupXForAop (dst);
      mc6800_storeRegToAop (acc, dst, 0);
    }
  else if (size == 2)
    {
      asmop *tmp = mc6800_allocTempAop (1);

      // Preserve A until src is loaded.
      if (src->regmask & MC6800MASK_A)
        mc6800_pushReg (mc6800_reg_a);
      mc6800_setupXForAop (count);
      mc6800_loadRegFromAop (mc6800_reg_a, count, 0);
      mc6800_storeRegToAop (mc6800_reg_a, tmp, 0);
      if (src->regmask & MC6800MASK_A)
        mc6800_pullReg (mc6800_reg_a);

      mc6800_setupXForAop (src);
      mc6800_loadRegFromAop (mc6800_reg_d, src, 0);
      mc6800_rmwWithAop ("tst", tmp, 0);
      mc6800_emitBranch ("beq", done);
      mc6800_emitLabel (loop);
      float loopStartCycles = mc6800_getCycles ();
      mc6800_emitOp ("aslb", MODE_INH, "");
      mc6800_emitOp ("rola", MODE_INH, "");
      mc6800_rmwWithAop ("dec", tmp, 0);
      mc6800_emitBranch ("bne", loop);
      mc6800_addCycles ((mc6800_getCycles () - loopStartCycles)
                       * (guessShiftCount (ic, IC_RIGHT (ic)) - 1));
      mc6800_emitLabel (done);
      mc6800_freeTempAop (tmp);
      if (topbytemask != 0xff)
        mc6800_emitOp ("anda", MODE_IMM, "#0x%02x", topbytemask);
      mc6800_setupXForAop (dst);
      mc6800_storeRegToAop (mc6800_reg_d, dst, 0);
    }
  else
    {
      struct xbases xbases;
      reg_info *countreg = mc6800_chooseAcc (ic, MC6800MASK_D);
      reg_info *acc = countreg == mc6800_reg_a ? mc6800_reg_b : mc6800_reg_a;

      // Read count before writing dst.
      mc6800_setupXForAop (count);
      mc6800_loadRegFromAop (countreg, count, 0);

      mc6800_setupXBases (&xbases, src, NULL, dst);
      if (!mc6800_sameRegs (src, dst))
        for (int offset = 0; offset < size; offset++)
          {
            mc6800_switchXToAop (&xbases, src);
            mc6800_loadRegFromAop (acc, src, offset);
            mc6800_switchXToAop (&xbases, dst);
            mc6800_storeRegToAop (acc, dst, offset);
          }
      mc6800_switchXToAop (&xbases, dst);
      mc6800_freeXBases (&xbases);

      mc6800_emitOpWithAcc ("tst", countreg, MODE_INH, "");
      mc6800_emitBranch ("beq", done);
      mc6800_emitLabel (loop);
      float loopStartCycles = mc6800_getCycles ();
      mc6800_rmwWithAop ("asl", dst, 0);
      for (int offset = 1; offset < size; offset++)
        mc6800_rmwWithAop ("rol", dst, offset);
      mc6800_emitOpWithAcc ("dec", countreg, MODE_INH, "");
      mc6800_emitBranch ("bne", loop);
      mc6800_addCycles ((mc6800_getCycles () - loopStartCycles)
                       * (guessShiftCount (ic, IC_RIGHT (ic)) - 1));
      mc6800_emitLabel (done);
      if (topbytemask != 0xff)
        {
          mc6800_loadRegFromAop (acc, dst, size - 1);
          mc6800_emitOpWithAcc ("and", acc, MODE_IMM, "#0x%02x", topbytemask);
          mc6800_storeRegToAop (acc, dst, size - 1);
        }
    }

  mc6800_pullAccs (pushedaccs);
  if (xsave)
    {
      if (!mc6800_regDead (X_IDX, ic))
        restoreX (xsave);
      else
        mc6800_freeTempAop (xsave);
    }
}

/*-----------------------------------------------------------------*/
/* genLeftShift - generates code for left shifting                 */
/*-----------------------------------------------------------------*/
void
mc6800_genLeftShift (iCode *ic)
{
  operand *left = IC_LEFT (ic);
  operand *right = IC_RIGHT (ic);
  operand *result = IC_RESULT (ic);
  sym_link *resulttype = operandType (result);
  unsigned topbytemask = (IS_BITINT (resulttype) && SPEC_USIGN (resulttype) && (SPEC_BITINTWIDTH (resulttype) % 8)) ?
    (0xff >> (8 - SPEC_BITINTWIDTH (resulttype) % 8)) : 0xff;

  D (emitcode (";     genLeftShift", ""));

  mc6800_aopOp (right, ic, false);
  mc6800_aopOp (result, ic, false);
  mc6800_aopOp (left, ic, false);

  if (AOP_TYPE (right) == AOP_LIT)
    genLeftShiftLiteral (AOP (result), AOP (left), ulFromVal (AOP (right)->aopu.aop_lit), topbytemask, ic);
  else
    genLeftShiftVariable (AOP (result), AOP (left), AOP (right), topbytemask, ic);

  mc6800_freeAsmop (left, NULL);
  mc6800_freeAsmop (result, NULL);
  mc6800_freeAsmop (right, NULL);
}

static void
genRightShiftLiteral (asmop *dst, asmop *src, unsigned long count, bool sign, const iCode *ic)
{
  int size = dst->size;
  asmop *xsave = NULL;

  if ((src->type == AOP_SOF || dst->type == AOP_SOF) && !mc6800_reg_x->isFree)
    {
      xsave = mc6800_allocTempAop (2);
      mc6800_storeRegToAop (mc6800_reg_x, xsave, 0);
      mc6800_reg_x->isFree = true;
      if (IS_AOP_X (src))
        src = xsave;
    }

  if (count > 8u * size)
    count = 8u * size;

  if (size == 1)
    {
      reg_info *acc = mc6800_chooseResultAcc (ic);
      int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);

      mc6800_setupXForAop (src);
      mc6800_loadRegFromAop (acc, src, 0);
      for (unsigned long i = 0; i < count; i++)
        mc6800_emitOpWithAcc (sign ? "asr" : "lsr", acc, MODE_INH, "");
      mc6800_setupXForAop (dst);
      mc6800_storeRegToAop (acc, dst, 0);
      mc6800_pullAccs (pushedaccs);
    }
  else if (size == 2)
    {
      int pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_D);

      mc6800_setupXForAop (src);
      mc6800_loadRegFromAop (mc6800_reg_d, src, 0);
      for (unsigned long i = 0; i < count; i++)
        {
          mc6800_emitOp (sign ? "asra" : "lsra", MODE_INH, "");
          mc6800_emitOp ("rorb", MODE_INH, "");
        }
      mc6800_setupXForAop (dst);
      mc6800_storeRegToAop (mc6800_reg_d, dst, 0);
      mc6800_pullAccs (pushedaccs);
    }
  else
    {
      struct xbases xbases;
      reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_D);
      int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);

      // Copy src to dst.
      mc6800_setupXBases (&xbases, src, NULL, dst);
      if (!mc6800_sameRegs (src, dst))
        for (int offset = 0; offset < size; offset++)
          {
            mc6800_switchXToAop (&xbases, src);
            mc6800_loadRegFromAop (acc, src, offset);
            mc6800_switchXToAop (&xbases, dst);
            mc6800_storeRegToAop (acc, dst, offset);
          }
      mc6800_switchXToAop (&xbases, dst);
      mc6800_freeXBases (&xbases);

      if (count)
        {
          symbol *loop = mc6800_newTempLabel ();

          mc6800_loadRegFromConst (acc, count);
          mc6800_emitLabel (loop);
          float loopStartCycles = mc6800_getCycles ();
          mc6800_rmwWithAop (sign ? "asr" : "lsr", dst, size - 1);
          for (int offset = size - 2; offset >= 0; offset--)
            mc6800_rmwWithAop ("ror", dst, offset);
          mc6800_emitOpWithAcc ("dec", acc, MODE_INH, "");
          mc6800_emitBranch ("bne", loop);
          mc6800_addCycles ((mc6800_getCycles () - loopStartCycles) * (count - 1));
        }
      mc6800_pullAccs (pushedaccs);
    }

  if (xsave)
    {
      if (!mc6800_regDead (X_IDX, ic))
        restoreX (xsave);
      else
        mc6800_freeTempAop (xsave);
    }
}

static void
genRightShiftVariable (asmop *dst, asmop *src, asmop *count, bool sign, const iCode *ic)
{
  int size = dst->size;
  asmop *xsave = NULL;
  symbol *loop = mc6800_newTempLabel ();
  symbol *done = mc6800_newTempLabel ();

  if ((src->type == AOP_SOF || count->type == AOP_SOF || dst->type == AOP_SOF) && !mc6800_reg_x->isFree)
    {
      xsave = mc6800_allocTempAop (2);
      mc6800_storeRegToAop (mc6800_reg_x, xsave, 0);
      mc6800_reg_x->isFree = true;
      if (IS_AOP_X (src))
        src = xsave;
      if (IS_AOP_X (count))
        count = xsave;
    }

  int pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_D);

  if (size == 1)
    {
      reg_info *acc = mc6800_chooseResultAcc (ic);
      reg_info *countreg = acc == mc6800_reg_a ? mc6800_reg_b : mc6800_reg_a;
      asmop *valsave = NULL;

      // countreg may contain src.
      if (src->regmask & countreg->mask)
        {
          valsave = mc6800_allocTempAop (1);
          mc6800_storeRegToAop (src->aopu.aop_reg[0], valsave, 0);
          src = valsave;
        }
      mc6800_setupXForAop (count);
      mc6800_loadRegFromAop (countreg, count, 0);
      mc6800_setupXForAop (src);
      mc6800_loadRegFromAop (acc, src, 0);
      if (valsave)
        mc6800_freeTempAop (valsave);

      mc6800_emitOpWithAcc ("tst", countreg, MODE_INH, "");
      mc6800_emitBranch ("beq", done);
      mc6800_emitLabel (loop);
      float loopStartCycles = mc6800_getCycles ();
      mc6800_emitOpWithAcc (sign ? "asr" : "lsr", acc, MODE_INH, "");
      mc6800_emitOpWithAcc ("dec", countreg, MODE_INH, "");
      mc6800_emitBranch ("bne", loop);
      mc6800_addCycles ((mc6800_getCycles () - loopStartCycles)
                       * (guessShiftCount (ic, IC_RIGHT (ic)) - 1));
      mc6800_emitLabel (done);
      mc6800_setupXForAop (dst);
      mc6800_storeRegToAop (acc, dst, 0);
    }
  else if (size == 2)
    {
      asmop *tmp = mc6800_allocTempAop (1);

      // Preserve A until src is loaded.
      if (src->regmask & MC6800MASK_A)
        mc6800_pushReg (mc6800_reg_a);
      mc6800_setupXForAop (count);
      mc6800_loadRegFromAop (mc6800_reg_a, count, 0);
      mc6800_storeRegToAop (mc6800_reg_a, tmp, 0);
      if (src->regmask & MC6800MASK_A)
        mc6800_pullReg (mc6800_reg_a);

      mc6800_setupXForAop (src);
      mc6800_loadRegFromAop (mc6800_reg_d, src, 0);
      mc6800_rmwWithAop ("tst", tmp, 0);
      mc6800_emitBranch ("beq", done);
      mc6800_emitLabel (loop);
      float loopStartCycles = mc6800_getCycles ();
      mc6800_emitOp (sign ? "asra" : "lsra", MODE_INH, "");
      mc6800_emitOp ("rorb", MODE_INH, "");
      mc6800_rmwWithAop ("dec", tmp, 0);
      mc6800_emitBranch ("bne", loop);
      mc6800_addCycles ((mc6800_getCycles () - loopStartCycles)
                       * (guessShiftCount (ic, IC_RIGHT (ic)) - 1));
      mc6800_emitLabel (done);
      mc6800_freeTempAop (tmp);
      mc6800_setupXForAop (dst);
      mc6800_storeRegToAop (mc6800_reg_d, dst, 0);
    }
  else
    {
      struct xbases xbases;
      reg_info *countreg = mc6800_chooseAcc (ic, MC6800MASK_D);
      reg_info *acc = countreg == mc6800_reg_a ? mc6800_reg_b : mc6800_reg_a;

      // Read count before writing dst.
      mc6800_setupXForAop (count);
      mc6800_loadRegFromAop (countreg, count, 0);

      mc6800_setupXBases (&xbases, src, NULL, dst);
      if (!mc6800_sameRegs (src, dst))
        for (int offset = 0; offset < size; offset++)
          {
            mc6800_switchXToAop (&xbases, src);
            mc6800_loadRegFromAop (acc, src, offset);
            mc6800_switchXToAop (&xbases, dst);
            mc6800_storeRegToAop (acc, dst, offset);
          }
      mc6800_switchXToAop (&xbases, dst);
      mc6800_freeXBases (&xbases);

      mc6800_emitOpWithAcc ("tst", countreg, MODE_INH, "");
      mc6800_emitBranch ("beq", done);
      mc6800_emitLabel (loop);
      float loopStartCycles = mc6800_getCycles ();
      mc6800_rmwWithAop (sign ? "asr" : "lsr", dst, size - 1);
      for (int offset = size - 2; offset >= 0; offset--)
        mc6800_rmwWithAop ("ror", dst, offset);
      mc6800_emitOpWithAcc ("dec", countreg, MODE_INH, "");
      mc6800_emitBranch ("bne", loop);
      mc6800_addCycles ((mc6800_getCycles () - loopStartCycles)
                       * (guessShiftCount (ic, IC_RIGHT (ic)) - 1));
      mc6800_emitLabel (done);
    }

  mc6800_pullAccs (pushedaccs);
  if (xsave)
    {
      if (!mc6800_regDead (X_IDX, ic))
        restoreX (xsave);
      else
        mc6800_freeTempAop (xsave);
    }
}

/*-----------------------------------------------------------------*/
/* genRightShift - generates code for right shifting                 */
/*-----------------------------------------------------------------*/
void
mc6800_genRightShift (iCode *ic)
{
  operand *left = IC_LEFT (ic);
  operand *right = IC_RIGHT (ic);
  operand *result = IC_RESULT (ic);
  bool sign = !SPEC_USIGN (getSpec (operandType (left)));

  D (emitcode (";     genRightShift", ""));

  mc6800_aopOp (right, ic, false);
  mc6800_aopOp (result, ic, false);
  mc6800_aopOp (left, ic, false);

  if (AOP_TYPE (right) == AOP_LIT)
    genRightShiftLiteral (AOP (result), AOP (left), ulFromVal (AOP (right)->aopu.aop_lit), sign, ic);
  else
    genRightShiftVariable (AOP (result), AOP (left), AOP (right), sign, ic);

  mc6800_freeAsmop (left, NULL);
  mc6800_freeAsmop (result, NULL);
  mc6800_freeAsmop (right, NULL);
}

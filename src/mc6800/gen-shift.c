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

#include "common.h"
#include "mc6800.h"
#include "ralloc.h"
#include "gen.h"

void
mc6800_AccASL (reg_info *reg, int shCount)
{
  if (reg == mc6800_reg_d)
    {
      switch (shCount)
        {
        case 0:
          return;
        case 7:
          // B moves into A and its original bit 0 moves into B.
          mc6800_emitOp ("lsra", MODE_INH, "");
          mc6800_emitOp ("rorb", MODE_INH, "");
          mc6800_emitOp ("tba", MODE_INH, "");
          mc6800_emitOp ("ldab", MODE_IMM, "#0");
          mc6800_emitOp ("rorb", MODE_INH, "");
          return;
        default:
          break;
        }

      if (shCount >= 16)
        {
          mc6800_emitOp ("clra", MODE_INH, "");
          mc6800_emitOp ("clrb", MODE_INH, "");
          return;
        }
      if (shCount >= 8)
        {
          mc6800_emitOp ("tba", MODE_INH, "");
          mc6800_AccASL (mc6800_reg_a, shCount - 8);
          mc6800_emitOp ("clrb", MODE_INH, "");
          return;
        }
      for (int i = 0; i < shCount; i++)
        {
          mc6800_emitOp ("aslb", MODE_INH, "");
          mc6800_emitOp ("rola", MODE_INH, "");
        }
      return;
    }

  switch (shCount)
    {
    case 0:
      return;
    case 6:
      mc6800_emitOpWithAcc ("ror", reg, MODE_INH, "");
      mc6800_emitOpWithAcc ("ror", reg, MODE_INH, "");
      mc6800_emitOpWithAcc ("ror", reg, MODE_INH, "");
      mc6800_emitOpWithAcc ("and", reg, MODE_IMM, "#0xc0");
      return;
    case 7:
      mc6800_emitOpWithAcc ("ror", reg, MODE_INH, "");
      mc6800_emitOpWithAcc ("lda", reg, MODE_IMM, "#0");
      mc6800_emitOpWithAcc ("ror", reg, MODE_INH, "");
      return;
    default:
      if (shCount >= 8)
        {
          mc6800_emitOpWithAcc ("clr", reg, MODE_INH, "");
          return;
        }
      for (int i = 0; i < shCount; i++)
        mc6800_emitOpWithAcc ("asl", reg, MODE_INH, "");
    }
}

void
mc6800_AccLSR (reg_info *reg, int shCount)
{
  if (reg == mc6800_reg_d)
    {
      switch (shCount)
        {
        case 0:
          return;
        case 7:
          // TAB and LDA preserve C from ROLA.
          mc6800_emitOp ("aslb", MODE_INH, "");
          mc6800_emitOp ("rola", MODE_INH, "");
          mc6800_emitOp ("tab", MODE_INH, "");
          mc6800_emitOp ("ldaa", MODE_IMM, "#0");
          mc6800_emitOp ("rola", MODE_INH, "");
          return;
        default:
          break;
        }

      if (shCount >= 16)
        {
          mc6800_emitOp ("clra", MODE_INH, "");
          mc6800_emitOp ("clrb", MODE_INH, "");
          return;
        }
      if (shCount >= 8)
        {
          mc6800_emitOp ("tab", MODE_INH, "");
          mc6800_AccLSR (mc6800_reg_b, shCount - 8);
          mc6800_emitOp ("clra", MODE_INH, "");
          return;
        }
      for (int i = 0; i < shCount; i++)
        {
          mc6800_emitOp ("lsra", MODE_INH, "");
          mc6800_emitOp ("rorb", MODE_INH, "");
        }
      return;
    }

  switch (shCount)
    {
    case 0:
      return;
    case 6:
      mc6800_emitOpWithAcc ("rol", reg, MODE_INH, "");
      mc6800_emitOpWithAcc ("rol", reg, MODE_INH, "");
      mc6800_emitOpWithAcc ("rol", reg, MODE_INH, "");
      mc6800_emitOpWithAcc ("and", reg, MODE_IMM, "#0x03");
      return;
    case 7:
      mc6800_emitOpWithAcc ("rol", reg, MODE_INH, "");
      mc6800_emitOpWithAcc ("rol", reg, MODE_INH, "");
      mc6800_emitOpWithAcc ("and", reg, MODE_IMM, "#0x01");
      return;
    default:
      if (shCount >= 8)
        {
          mc6800_emitOpWithAcc ("clr", reg, MODE_INH, "");
          return;
        }
      for (int i = 0; i < shCount; i++)
        mc6800_emitOpWithAcc ("lsr", reg, MODE_INH, "");
    }
}

static void
mc6800_AccASR (reg_info *reg, int shCount)
{
  if (reg == mc6800_reg_d)
    {
      switch (shCount)
        {
        case 0:
          return;
        case 7:
          // TAB and LDA preserve C from ROLA.
          mc6800_emitOp ("aslb", MODE_INH, "");
          mc6800_emitOp ("rola", MODE_INH, "");
          mc6800_emitOp ("tab", MODE_INH, "");
          mc6800_emitOp ("ldaa", MODE_IMM, "#0");
          mc6800_emitOp ("sbca", MODE_IMM, "#0");
          return;
        default:
          break;
        }

      if (shCount >= 16)
        {
          mc6800_AccASR (mc6800_reg_a, 7);
          mc6800_emitOp ("tab", MODE_INH, "");
          return;
        }
      if (shCount >= 8)
        {
          mc6800_emitOp ("tab", MODE_INH, "");
          mc6800_AccASR (mc6800_reg_b, shCount - 8);
          mc6800_AccASR (mc6800_reg_a, 7);
          return;
        }
      for (int i = 0; i < shCount; i++)
        {
          mc6800_emitOp ("asra", MODE_INH, "");
          mc6800_emitOp ("rorb", MODE_INH, "");
        }
      return;
    }

  switch (shCount)
    {
    case 0:
      return;
    case 7:
      mc6800_emitOpWithAcc ("rol", reg, MODE_INH, "");
      mc6800_emitOpWithAcc ("lda", reg, MODE_IMM, "#0");
      mc6800_emitOpWithAcc ("sbc", reg, MODE_IMM, "#0");
      return;
    default:
      if (shCount >= 8)
        {
          mc6800_AccASR (reg, 7);
          return;
        }
      for (int i = 0; i < shCount; i++)
        mc6800_emitOpWithAcc ("asr", reg, MODE_INH, "");
    }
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
genLeftShiftLiteral1 (iCode *ic)
{
  asmop *left = AOP (IC_LEFT (ic));
  asmop *result = AOP (IC_RESULT (ic));
  sym_link *type = getSpec (operandType (IC_RESULT (ic)));
  unsigned topbytemask = (IS_BITINT (type) && SPEC_USIGN (type) && SPEC_BITINTWIDTH (type) % 8)
    ? 0xff >> (8 - SPEC_BITINTWIDTH (type) % 8) : 0xff;
  unsigned long long count = operandLitValueUll (IC_RIGHT (ic));
  int shCount = count < 8 ? count : 8;
  asmop *xsave = NULL;

  if (left->type == AOP_SOF || result->type == AOP_SOF)
    xsave = saveXIfSurv (ic);

  if (left->type == AOP_LIT)
    {
      unsigned val = byteOfVal (left->aopu.aop_lit, 0);
      val = (val << shCount) & 0xff;
      val &= topbytemask;
      mc6800_setupXForAop (result);
      reg_info *acc = mc6800_chooseResultAcc (ic);
      int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
      mc6800_storeConstToAop (val & 0xff, result, 0, acc);
      mc6800_pullAccs (pushedaccs);
      if (xsave)
        restoreX (xsave);
      return;
    }

  // A one-bit shift can operate directly on the destination in memory.
  if (shCount == 1 && result->type != AOP_REG && mc6800_sameRegs (left, result) && topbytemask == 0xff)
    {
      mc6800_setupXForAop (result);
      mc6800_rmwWithAop ("asl", result, 0);
      if (xsave)
        restoreX (xsave);
      return;
    }

  reg_info *acc = mc6800_chooseResultAcc (ic);
  if (left->type == AOP_REG && result->type != AOP_REG
      && !IS_AOP_X (left) && mc6800_regDead (left->aopu.aop_reg[0]->rIdx, ic))
    acc = left->aopu.aop_reg[0];
  int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);

  mc6800_setupXForAop (left);
  mc6800_loadRegFromAop (acc, left, 0);
  // The input in X has been consumed before setting up the destination.
  if (IS_AOP_X (left) && result->type == AOP_SOF)
    mc6800_reg_x->isFree = true;

  mc6800_AccASL (acc, shCount);
  if (topbytemask != 0xff)
    mc6800_emitOpWithAcc ("and", acc, MODE_IMM, "#0x%02x", topbytemask);
  mc6800_setupXForAop (result);
  mc6800_storeRegToAop (acc, result, 0);
  mc6800_pullAccs (pushedaccs);
  if (xsave)
    restoreX (xsave);
}

static void
genLeftShiftLiteral2 (iCode *ic)
{
  asmop *left = AOP (IC_LEFT (ic));
  asmop *result = AOP (IC_RESULT (ic));
  sym_link *type = getSpec (operandType (IC_RESULT (ic)));
  unsigned topbytemask = (IS_BITINT (type) && SPEC_USIGN (type) && SPEC_BITINTWIDTH (type) % 8)
    ? 0xff >> (8 - SPEC_BITINTWIDTH (type) % 8) : 0xff;
  unsigned long long count = operandLitValueUll (IC_RIGHT (ic));
  int shCount = count < 16 ? count : 16;
  asmop *xsave = NULL;

  if (left->type == AOP_SOF || result->type == AOP_SOF)
    xsave = saveXIfSurv (ic);

  if (left->type == AOP_LIT)
    {
      unsigned val = byteOfVal (left->aopu.aop_lit, 0);
      val |= byteOfVal (left->aopu.aop_lit, 1) << 8;
      val = (val << shCount) & 0xffff;
      val &= (topbytemask << 8) | 0xff;
      mc6800_setupXForAop (result);
      if (IS_AOP_X (result))
        mc6800_loadRegFromConst (mc6800_reg_x, val);
      else
        {
          reg_info *acc = mc6800_chooseResultAcc (ic);
          int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
          mc6800_storeConstToAop (val & 0xff, result, 0, acc);
          mc6800_storeConstToAop (val >> 8, result, 1, acc);
          mc6800_pullAccs (pushedaccs);
        }
      if (xsave)
        restoreX (xsave);
      return;
    }

  // A one-bit shift can operate directly on the destination in memory.
  if (shCount == 1 && result->type != AOP_REG && mc6800_sameRegs (left, result) && topbytemask == 0xff)
    {
      mc6800_setupXForAop (result);
      mc6800_rmwWithAop ("asl", result, 0);
      mc6800_rmwWithAop ("rol", result, 1);
      if (xsave)
        restoreX (xsave);
      return;
    }

  if (IS_AOP_D (left) && result->type != AOP_REG)
    {
      switch (shCount)
        {
        case 8:
        case 9:
        case 10:
        case 11:
        case 12:
        case 13:
        case 14:
        case 15:
          {
            int pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_B);
            mc6800_setupXForAop (result);
            mc6800_AccASL (mc6800_reg_b, shCount - 8);
            if (topbytemask != 0xff)
              mc6800_emitOp ("andb", MODE_IMM, "#0x%02x", topbytemask);
            mc6800_storeRegToAop (mc6800_reg_b, result, 1);
            mc6800_storeConstToAop (0, result, 0, mc6800_reg_b);
            mc6800_pullAccs (pushedaccs);
            if (xsave)
              restoreX (xsave);
            return;
          }
        default:
          break;
        }
    }

  int pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_D);

  mc6800_setupXForAop (left);
  mc6800_loadRegFromAop (mc6800_reg_d, left, 0);
  // The input in X has been consumed before setting up the destination.
  if (IS_AOP_X (left) && result->type == AOP_SOF)
    mc6800_reg_x->isFree = true;

  mc6800_AccASL (mc6800_reg_d, shCount);
  if (topbytemask != 0xff)
    mc6800_emitOpWithAcc ("and", mc6800_reg_a, MODE_IMM, "#0x%02x", topbytemask);
  mc6800_setupXForAop (result);
  mc6800_storeRegToAop (mc6800_reg_d, result, 0);
  mc6800_pullAccs (pushedaccs);
  if (xsave)
    restoreX (xsave);
}

static void
genLeftShiftLiteralMANY (iCode *ic)
{
  asmop *left = AOP (IC_LEFT (ic));
  asmop *result = AOP (IC_RESULT (ic));
  int size = result->size;
  sym_link *type = getSpec (operandType (IC_RESULT (ic)));
  unsigned topbytemask = (IS_BITINT (type) && SPEC_USIGN (type) && SPEC_BITINTWIDTH (type) % 8)
    ? 0xff >> (8 - SPEC_BITINTWIDTH (type) % 8) : 0xff;
  unsigned long long count = operandLitValueUll (IC_RIGHT (ic));
  int shCount = count < 8u * size ? count : 8u * size;
  int bytes = shCount / 8;
  int bits = shCount % 8;
  asmop *xsave = NULL;

  if (left->type == AOP_SOF || result->type == AOP_SOF)
    xsave = saveXIfSurv (ic);
  reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_D);
  int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);

  if (left->type == AOP_LIT)
    {
      mc6800_setupXForAop (result);
      for (int offset = 0; offset < size; offset++)
        {
          unsigned val = 0;
          if (offset >= bytes)
            {
              val = byteOfVal (left->aopu.aop_lit, offset - bytes) << bits;
              if (bits && offset > bytes)
                val |= byteOfVal (left->aopu.aop_lit, offset - bytes - 1) >> (8 - bits);
            }
          val &= 0xff;
          if (offset == size - 1)
            val &= topbytemask;
          mc6800_storeConstToAop (val, result, offset, acc);
        }
      mc6800_pullAccs (pushedaccs);
      if (xsave)
        restoreX (xsave);
      return;
    }

  if (bytes == size)
    {
      mc6800_setupXForAop (result);
      for (int offset = 0; offset < size; offset++)
        mc6800_storeConstToAop (0, result, offset, acc);
      mc6800_pullAccs (pushedaccs);
      if (xsave)
        restoreX (xsave);
      return;
    }

  // Move toward the high end so an in-place shift does not overwrite unread bytes.
  if (mc6800_sameRegs (left, result))
    {
      mc6800_setupXForAop (result);
      if (bytes)
        for (int offset = size - 1; offset >= bytes; offset--)
          {
            mc6800_loadRegFromAop (acc, result, offset - bytes);
            mc6800_storeRegToAop (acc, result, offset);
          }
    }
  else
    {
      struct xbases xbases;
      mc6800_setupXBases (&xbases, left, NULL, result);
      for (int offset = size - 1; offset >= bytes; offset--)
        {
          mc6800_switchXToAop (&xbases, left);
          mc6800_loadRegFromAop (acc, left, offset - bytes);
          mc6800_switchXToAop (&xbases, result);
          mc6800_storeRegToAop (acc, result, offset);
        }
      mc6800_freeXBases (&xbases);
    }

  for (int offset = 0; offset < bytes; offset++)
    mc6800_storeConstToAop (0, result, offset, acc);
  // Only the bytes that remain after the whole-byte shift need bit shifts.
  switch (bits)
    {
    case 0:
      break;
    case 1:
      mc6800_rmwWithAop ("asl", result, bytes);
      for (int offset = bytes + 1; offset < size; offset++)
        mc6800_rmwWithAop ("rol", result, offset);
      break;
    default:
      if (size - bytes == 1)
        {
          mc6800_loadRegFromAop (acc, result, bytes);
          mc6800_AccASL (acc, bits);
          mc6800_storeRegToAop (acc, result, bytes);
        }
      else
        {
          symbol *loop = mc6800_newTempLabel ();
          mc6800_loadRegFromConst (acc, bits);
          mc6800_emitLabel (loop);
          float loopStartCycles = mc6800_getCycles ();
          mc6800_rmwWithAop ("asl", result, bytes);
          for (int offset = bytes + 1; offset < size; offset++)
            mc6800_rmwWithAop ("rol", result, offset);
          mc6800_emitOpWithAcc ("dec", acc, MODE_INH, "");
          mc6800_emitBranch ("bne", loop);
          mc6800_addCycles ((mc6800_getCycles () - loopStartCycles) * (bits - 1));
        }
      break;
    }
  if (topbytemask != 0xff)
    {
      mc6800_loadRegFromAop (acc, result, size - 1);
      mc6800_emitOpWithAcc ("and", acc, MODE_IMM, "#0x%02x", topbytemask);
      mc6800_storeRegToAop (acc, result, size - 1);
    }
  mc6800_pullAccs (pushedaccs);
  if (xsave)
    restoreX (xsave);
}

static void
genLeftShiftVariable1 (iCode *ic)
{
  asmop *left = AOP (IC_LEFT (ic));
  asmop *result = AOP (IC_RESULT (ic));
  asmop *count = AOP (IC_RIGHT (ic));
  sym_link *type = getSpec (operandType (IC_RESULT (ic)));
  unsigned topbytemask = (IS_BITINT (type) && SPEC_USIGN (type) && SPEC_BITINTWIDTH (type) % 8)
    ? 0xff >> (8 - SPEC_BITINTWIDTH (type) % 8) : 0xff;
  asmop *xsave = NULL;

  if (left->type == AOP_SOF || result->type == AOP_SOF || count->type == AOP_SOF)
    xsave = saveXIfSurv (ic);
  int pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_D);

  reg_info *acc = mc6800_chooseResultAcc (ic);
  reg_info *countreg = acc == mc6800_reg_a ? mc6800_reg_b : mc6800_reg_a;

  // Exchange accumulators if each holds the other's input.
  if (left->type == AOP_REG && left->aopu.aop_reg[0] == countreg
      && count->type == AOP_REG && count->aopu.aop_reg[0] == acc)
    {
      mc6800_pushReg (acc);
      mc6800_loadRegFromAop (acc, left, 0);
      mc6800_pullReg (countreg);
    }
  else if ((left->type == AOP_REG && left->aopu.aop_reg[0] == countreg)
           || (IS_AOP_X (left) && count->type == AOP_SOF))
    {
      mc6800_setupXForAop (left);
      mc6800_loadRegFromAop (acc, left, 0);
      if (IS_AOP_X (left) && count->type == AOP_SOF)
        mc6800_reg_x->isFree = true;
      mc6800_setupXForAop (count);
      mc6800_loadRegFromAop (countreg, count, 0);
    }
  else
    {
      mc6800_setupXForAop (count);
      mc6800_loadRegFromAop (countreg, count, 0);
      if (IS_AOP_X (count) && left->type == AOP_SOF)
        mc6800_reg_x->isFree = true;
      mc6800_setupXForAop (left);
      mc6800_loadRegFromAop (acc, left, 0);
    }

  if ((IS_AOP_X (left) || IS_AOP_X (count)) && result->type == AOP_SOF)
    mc6800_reg_x->isFree = true;

  symbol *loop = mc6800_newTempLabel ();
  symbol *done = mc6800_newTempLabel ();

  mc6800_emitOpWithAcc ("tst", countreg, MODE_INH, "");
  mc6800_emitBranch ("beq", done);
  mc6800_emitLabel (loop);
  float loopStartCycles = mc6800_getCycles ();
  mc6800_emitOpWithAcc ("asl", acc, MODE_INH, "");
  mc6800_emitOpWithAcc ("dec", countreg, MODE_INH, "");
  mc6800_emitBranch ("bne", loop);
  mc6800_addCycles ((mc6800_getCycles () - loopStartCycles) * (guessShiftCount (ic, IC_RIGHT (ic)) - 1));
  mc6800_emitLabel (done);
  if (topbytemask != 0xff)
    mc6800_emitOpWithAcc ("and", acc, MODE_IMM, "#0x%02x", topbytemask);
  mc6800_setupXForAop (result);
  mc6800_storeRegToAop (acc, result, 0);
  mc6800_pullAccs (pushedaccs);
  if (xsave)
    restoreX (xsave);
}

static void
genLeftShiftVariable2 (iCode *ic)
{
  asmop *left = AOP (IC_LEFT (ic));
  asmop *result = AOP (IC_RESULT (ic));
  asmop *count = AOP (IC_RIGHT (ic));
  sym_link *type = getSpec (operandType (IC_RESULT (ic)));
  unsigned topbytemask = (IS_BITINT (type) && SPEC_USIGN (type) && SPEC_BITINTWIDTH (type) % 8)
    ? 0xff >> (8 - SPEC_BITINTWIDTH (type) % 8) : 0xff;
  asmop *xsave = NULL;

  if (left->type == AOP_SOF || result->type == AOP_SOF || count->type == AOP_SOF)
    xsave = saveXIfSurv (ic);
  int pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_D);

  // D holds the value; the count occupies the low byte of TEMP.
  asmop *tmp = mc6800_allocTempAop (IS_AOP_X (count) ? 2 : 1);

  if (IS_AOP_X (count))
    {
      mc6800_storeRegToAop (mc6800_reg_x, tmp, 0);
      if (left->type == AOP_SOF)
        mc6800_reg_x->isFree = true;
      mc6800_setupXForAop (left);
      mc6800_loadRegFromAop (mc6800_reg_d, left, 0);
    }
  else if (count->type == AOP_REG)
    {
      mc6800_storeRegToAop (count->aopu.aop_reg[0], tmp, 0);
      mc6800_setupXForAop (left);
      mc6800_loadRegFromAop (mc6800_reg_d, left, 0);
    }
  else if (IS_AOP_X (left) && count->type == AOP_SOF)
    {
      // Fetch the value in X before X becomes a stack base.
      mc6800_loadRegFromAop (mc6800_reg_d, left, 0);
      mc6800_reg_x->isFree = true;
      mc6800_pushReg (mc6800_reg_a);
      mc6800_setupXForAop (count);
      mc6800_loadRegFromAop (mc6800_reg_a, count, 0);
      mc6800_storeRegToAop (mc6800_reg_a, tmp, 0);
      mc6800_pullReg (mc6800_reg_a);
    }
  else if (left->regmask & MC6800MASK_A)
    {
      mc6800_pushReg (mc6800_reg_a);
      mc6800_setupXForAop (count);
      mc6800_loadRegFromAop (mc6800_reg_a, count, 0);
      mc6800_storeRegToAop (mc6800_reg_a, tmp, 0);
      mc6800_pullReg (mc6800_reg_a);
      mc6800_loadRegFromAop (mc6800_reg_d, left, 0);
    }
  else
    {
      mc6800_setupXForAop (count);
      mc6800_loadRegFromAop (mc6800_reg_a, count, 0);
      mc6800_storeRegToAop (mc6800_reg_a, tmp, 0);
      mc6800_setupXForAop (left);
      mc6800_loadRegFromAop (mc6800_reg_d, left, 0);
    }

  if ((IS_AOP_X (left) || IS_AOP_X (count)) && result->type == AOP_SOF)
    mc6800_reg_x->isFree = true;

  symbol *loop = mc6800_newTempLabel ();
  symbol *done = mc6800_newTempLabel ();

  mc6800_rmwWithAop ("tst", tmp, 0);
  mc6800_emitBranch ("beq", done);
  mc6800_emitLabel (loop);
  float loopStartCycles = mc6800_getCycles ();
  mc6800_emitOp ("aslb", MODE_INH, "");
  mc6800_emitOp ("rola", MODE_INH, "");
  mc6800_rmwWithAop ("dec", tmp, 0);
  mc6800_emitBranch ("bne", loop);
  mc6800_addCycles ((mc6800_getCycles () - loopStartCycles) * (guessShiftCount (ic, IC_RIGHT (ic)) - 1));
  mc6800_emitLabel (done);
  mc6800_freeTempAop (tmp);
  if (topbytemask != 0xff)
    mc6800_emitOpWithAcc ("and", mc6800_reg_a, MODE_IMM, "#0x%02x", topbytemask);
  mc6800_setupXForAop (result);
  mc6800_storeRegToAop (mc6800_reg_d, result, 0);
  mc6800_pullAccs (pushedaccs);
  if (xsave)
    restoreX (xsave);
}

static void
genLeftShiftVariableMANY (iCode *ic)
{
  asmop *left = AOP (IC_LEFT (ic));
  asmop *result = AOP (IC_RESULT (ic));
  asmop *count = AOP (IC_RIGHT (ic));
  int size = result->size;
  sym_link *type = getSpec (operandType (IC_RESULT (ic)));
  unsigned topbytemask = (IS_BITINT (type) && SPEC_USIGN (type) && SPEC_BITINTWIDTH (type) % 8)
    ? 0xff >> (8 - SPEC_BITINTWIDTH (type) % 8) : 0xff;
  asmop *xsave = NULL;

  if (left->type == AOP_SOF || result->type == AOP_SOF || count->type == AOP_SOF)
    xsave = saveXIfSurv (ic);
  int pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_D);

  reg_info *countreg = mc6800_chooseAcc (ic, MC6800MASK_D);
  if (count->type == AOP_REG && !IS_AOP_X (count))
    countreg = count->aopu.aop_reg[0];
  reg_info *acc = countreg == mc6800_reg_a ? mc6800_reg_b : mc6800_reg_a;

  // Read the count before copying, since count may alias the result.
  mc6800_setupXForAop (count);
  mc6800_loadRegFromAop (countreg, count, 0);
  if (IS_AOP_X (count) && (left->type == AOP_SOF || result->type == AOP_SOF))
    mc6800_reg_x->isFree = true;

  if (mc6800_sameRegs (left, result))
    mc6800_setupXForAop (result);
  else
    {
      struct xbases xbases;
      mc6800_setupXBases (&xbases, left, NULL, result);
      for (int offset = 0; offset < size; offset++)
        {
          mc6800_switchXToAop (&xbases, left);
          mc6800_loadRegFromAop (acc, left, offset);
          mc6800_switchXToAop (&xbases, result);
          mc6800_storeRegToAop (acc, result, offset);
        }
      mc6800_freeXBases (&xbases);
    }

  symbol *loop = mc6800_newTempLabel ();
  symbol *done = mc6800_newTempLabel ();

  mc6800_emitOpWithAcc ("tst", countreg, MODE_INH, "");
  mc6800_emitBranch ("beq", done);
  mc6800_emitLabel (loop);
  float loopStartCycles = mc6800_getCycles ();
  mc6800_rmwWithAop ("asl", result, 0);
  for (int offset = 1; offset < size; offset++)
    mc6800_rmwWithAop ("rol", result, offset);
  mc6800_emitOpWithAcc ("dec", countreg, MODE_INH, "");
  mc6800_emitBranch ("bne", loop);
  mc6800_addCycles ((mc6800_getCycles () - loopStartCycles) * (guessShiftCount (ic, IC_RIGHT (ic)) - 1));
  mc6800_emitLabel (done);
  if (topbytemask != 0xff)
    {
      mc6800_loadRegFromAop (acc, result, size - 1);
      mc6800_emitOpWithAcc ("and", acc, MODE_IMM, "#0x%02x", topbytemask);
      mc6800_storeRegToAop (acc, result, size - 1);
    }
  mc6800_pullAccs (pushedaccs);
  if (xsave)
    restoreX (xsave);
}

void
mc6800_genLeftShift (iCode *ic)
{
  D (emitcode (";     genLeftShift", ""));

  mc6800_aopOp (IC_RIGHT (ic), ic, false);
  mc6800_aopOp (IC_RESULT (ic), ic, false);
  mc6800_aopOp (IC_LEFT (ic), ic, false);

  if (AOP_TYPE (IC_RIGHT (ic)) == AOP_LIT)
    {
      // Zero shifts are assignments, independent of the operand width.
      if (!operandLitValueUll (IC_RIGHT (ic)))
        {
          if (!mc6800_sameRegs (AOP (IC_LEFT (ic)), AOP (IC_RESULT (ic))))
            {
              if (AOP_SIZE (IC_RESULT (ic)) <= 2)
                mc6800_genAssignValue (AOP (IC_RESULT (ic)), AOP (IC_LEFT (ic)), ic);
              else
                mc6800_genAssignMANY (AOP (IC_RESULT (ic)), AOP (IC_LEFT (ic)), ic);
            }
          mc6800_freeAsmop (IC_LEFT (ic), NULL);
          mc6800_freeAsmop (IC_RESULT (ic), NULL);
          mc6800_freeAsmop (IC_RIGHT (ic), NULL);
          return;
        }

      switch (AOP_SIZE (IC_RESULT (ic)))
        {
        case 1:
          genLeftShiftLiteral1 (ic);
          break;
        case 2:
          genLeftShiftLiteral2 (ic);
          break;
        default:
          genLeftShiftLiteralMANY (ic);
          break;
        }
    }
  else
    {
      switch (AOP_SIZE (IC_RESULT (ic)))
        {
        case 1:
          genLeftShiftVariable1 (ic);
          break;
        case 2:
          genLeftShiftVariable2 (ic);
          break;
        default:
          genLeftShiftVariableMANY (ic);
          break;
        }
    }

  mc6800_freeAsmop (IC_LEFT (ic), NULL);
  mc6800_freeAsmop (IC_RESULT (ic), NULL);
  mc6800_freeAsmop (IC_RIGHT (ic), NULL);
}

static void
genRightShiftLiteral1 (iCode *ic)
{
  asmop *left = AOP (IC_LEFT (ic));
  asmop *result = AOP (IC_RESULT (ic));
  bool sign = !SPEC_USIGN (getSpec (operandType (IC_LEFT (ic))));
  unsigned long long count = operandLitValueUll (IC_RIGHT (ic));
  int shCount = count < 8 ? count : 8;
  asmop *xsave = NULL;

  if (left->type == AOP_SOF || result->type == AOP_SOF)
    xsave = saveXIfSurv (ic);

  if (left->type == AOP_LIT)
    {
      unsigned val = byteOfVal (left->aopu.aop_lit, 0);
      if (sign && (val & 0x80))
        val = (val | (~0u << 8)) >> shCount;
      else
        val >>= shCount;
      val &= 0xff;
      mc6800_setupXForAop (result);
      reg_info *acc = mc6800_chooseResultAcc (ic);
      int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
      mc6800_storeConstToAop (val & 0xff, result, 0, acc);
      mc6800_pullAccs (pushedaccs);
      if (xsave)
        restoreX (xsave);
      return;
    }

  // A one-bit shift can operate directly on the destination in memory.
  if (shCount == 1 && result->type != AOP_REG && mc6800_sameRegs (left, result))
    {
      mc6800_setupXForAop (result);
      if (sign)
        mc6800_rmwWithAop ("asr", result, 0);
      else
        mc6800_rmwWithAop ("lsr", result, 0);
      if (xsave)
        restoreX (xsave);
      return;
    }

  reg_info *acc = mc6800_chooseResultAcc (ic);
  if (left->type == AOP_REG && result->type != AOP_REG
      && !IS_AOP_X (left) && mc6800_regDead (left->aopu.aop_reg[0]->rIdx, ic))
    acc = left->aopu.aop_reg[0];
  int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);

  mc6800_setupXForAop (left);
  mc6800_loadRegFromAop (acc, left, 0);
  // The input in X has been consumed before setting up the destination.
  if (IS_AOP_X (left) && result->type == AOP_SOF)
    mc6800_reg_x->isFree = true;

  if (sign)
    mc6800_AccASR (acc, shCount);
  else
    mc6800_AccLSR (acc, shCount);
  mc6800_setupXForAop (result);
  mc6800_storeRegToAop (acc, result, 0);
  mc6800_pullAccs (pushedaccs);
  if (xsave)
    restoreX (xsave);
}

static void
genRightShiftLiteral2 (iCode *ic)
{
  asmop *left = AOP (IC_LEFT (ic));
  asmop *result = AOP (IC_RESULT (ic));
  bool sign = !SPEC_USIGN (getSpec (operandType (IC_LEFT (ic))));
  unsigned long long count = operandLitValueUll (IC_RIGHT (ic));
  int shCount = count < 16 ? count : 16;
  asmop *xsave = NULL;

  if (left->type == AOP_SOF || result->type == AOP_SOF)
    xsave = saveXIfSurv (ic);

  if (left->type == AOP_LIT)
    {
      unsigned val = byteOfVal (left->aopu.aop_lit, 0);
      val |= byteOfVal (left->aopu.aop_lit, 1) << 8;
      if (sign && (val & 0x8000))
        val = (val | (~0u << 16)) >> shCount;
      else
        val >>= shCount;
      val &= 0xffff;
      mc6800_setupXForAop (result);
      if (IS_AOP_X (result))
        mc6800_loadRegFromConst (mc6800_reg_x, val);
      else
        {
          reg_info *acc = mc6800_chooseResultAcc (ic);
          int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
          mc6800_storeConstToAop (val & 0xff, result, 0, acc);
          mc6800_storeConstToAop (val >> 8, result, 1, acc);
          mc6800_pullAccs (pushedaccs);
        }
      if (xsave)
        restoreX (xsave);
      return;
    }

  // A one-bit shift can operate directly on the destination in memory.
  if (shCount == 1 && result->type != AOP_REG && mc6800_sameRegs (left, result))
    {
      mc6800_setupXForAop (result);
      if (sign)
        mc6800_rmwWithAop ("asr", result, 1);
      else
        mc6800_rmwWithAop ("lsr", result, 1);
      mc6800_rmwWithAop ("ror", result, 0);
      if (xsave)
        restoreX (xsave);
      return;
    }

  if (IS_AOP_D (left) && result->type != AOP_REG)
    {
      switch (shCount)
        {
        case 8:
        case 9:
        case 10:
        case 11:
        case 12:
        case 13:
        case 14:
        case 15:
          {
            int pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_A);
            mc6800_setupXForAop (result);
            if (sign)
              {
                mc6800_AccASR (mc6800_reg_a, shCount - 8);
                mc6800_storeRegToAop (mc6800_reg_a, result, 0);
                // Arithmetic shifts preserve the sign, so B is not needed.
                mc6800_AccASR (mc6800_reg_a, 7);
                mc6800_storeRegToAop (mc6800_reg_a, result, 1);
              }
            else
              {
                mc6800_AccLSR (mc6800_reg_a, shCount - 8);
                mc6800_storeRegToAop (mc6800_reg_a, result, 0);
                mc6800_storeConstToAop (0, result, 1, mc6800_reg_a);
              }
            mc6800_pullAccs (pushedaccs);
            if (xsave)
              restoreX (xsave);
            return;
          }
        default:
          break;
        }
    }

  int pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_D);

  mc6800_setupXForAop (left);
  mc6800_loadRegFromAop (mc6800_reg_d, left, 0);
  // The input in X has been consumed before setting up the destination.
  if (IS_AOP_X (left) && result->type == AOP_SOF)
    mc6800_reg_x->isFree = true;

  if (sign)
    mc6800_AccASR (mc6800_reg_d, shCount);
  else
    mc6800_AccLSR (mc6800_reg_d, shCount);
  mc6800_setupXForAop (result);
  mc6800_storeRegToAop (mc6800_reg_d, result, 0);
  mc6800_pullAccs (pushedaccs);
  if (xsave)
    restoreX (xsave);
}

static void
genRightShiftLiteralMANY (iCode *ic)
{
  asmop *left = AOP (IC_LEFT (ic));
  asmop *result = AOP (IC_RESULT (ic));
  int size = result->size;
  bool sign = !SPEC_USIGN (getSpec (operandType (IC_LEFT (ic))));
  unsigned long long count = operandLitValueUll (IC_RIGHT (ic));
  int shCount = count < 8u * size ? count : 8u * size;
  int bytes = shCount / 8;
  int bits = shCount % 8;
  asmop *xsave = NULL;

  if (left->type == AOP_SOF || result->type == AOP_SOF)
    xsave = saveXIfSurv (ic);
  reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_D);
  int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);

  if (left->type == AOP_LIT)
    {
      mc6800_setupXForAop (result);
      int fill = sign && (byteOfVal (left->aopu.aop_lit, size - 1) & 0x80) ? 0xff : 0;
      for (int offset = 0; offset < size; offset++)
        {
          int pos = offset + bytes;
          unsigned val = pos < size ? byteOfVal (left->aopu.aop_lit, pos) : fill;
          unsigned high = pos + 1 < size ? byteOfVal (left->aopu.aop_lit, pos + 1) : fill;
          val = (val | (high << 8)) >> bits;
          mc6800_storeConstToAop (val & 0xff, result, offset, acc);
        }
      mc6800_pullAccs (pushedaccs);
      if (xsave)
        restoreX (xsave);
      return;
    }

  if (bytes == size)
    {
      if (sign)
        {
          mc6800_setupXForAop (left);
          mc6800_loadRegFromAop (acc, left, size - 1);
          mc6800_AccASR (acc, 7);
          mc6800_setupXForAop (result);
          for (int offset = 0; offset < size; offset++)
            mc6800_storeRegToAop (acc, result, offset);
        }
      else
        {
          mc6800_setupXForAop (result);
          for (int offset = 0; offset < size; offset++)
            mc6800_storeConstToAop (0, result, offset, acc);
        }
      mc6800_pullAccs (pushedaccs);
      if (xsave)
        restoreX (xsave);
      return;
    }

  // Move toward the low end so an in-place shift does not overwrite unread bytes.
  if (mc6800_sameRegs (left, result))
    {
      mc6800_setupXForAop (result);
      if (bytes)
        for (int offset = 0; offset < size - bytes; offset++)
          {
            mc6800_loadRegFromAop (acc, result, offset + bytes);
            mc6800_storeRegToAop (acc, result, offset);
          }
    }
  else
    {
      struct xbases xbases;
      mc6800_setupXBases (&xbases, left, NULL, result);
      for (int offset = 0; offset < size - bytes; offset++)
        {
          mc6800_switchXToAop (&xbases, left);
          mc6800_loadRegFromAop (acc, left, offset + bytes);
          mc6800_switchXToAop (&xbases, result);
          mc6800_storeRegToAop (acc, result, offset);
        }
      mc6800_freeXBases (&xbases);
    }

  if (bytes)
    {
      if (sign)
        {
          // The highest remaining byte still contains the original sign.
          mc6800_loadRegFromAop (acc, result, size - bytes - 1);
          mc6800_AccASR (acc, 7);
          for (int offset = size - bytes; offset < size; offset++)
            mc6800_storeRegToAop (acc, result, offset);
        }
      else
        for (int offset = size - bytes; offset < size; offset++)
          mc6800_storeConstToAop (0, result, offset, acc);
    }
  // Only the bytes that remain after the whole-byte shift need bit shifts.
  switch (bits)
    {
    case 0:
      break;
    case 1:
      if (sign)
        mc6800_rmwWithAop ("asr", result, size - bytes - 1);
      else
        mc6800_rmwWithAop ("lsr", result, size - bytes - 1);
      for (int offset = size - bytes - 2; offset >= 0; offset--)
        mc6800_rmwWithAop ("ror", result, offset);
      break;
    default:
      if (size - bytes == 1)
        {
          mc6800_loadRegFromAop (acc, result, 0);
          if (sign)
            mc6800_AccASR (acc, bits);
          else
            mc6800_AccLSR (acc, bits);
          mc6800_storeRegToAop (acc, result, 0);
        }
      else
        {
          symbol *loop = mc6800_newTempLabel ();
          mc6800_loadRegFromConst (acc, bits);
          mc6800_emitLabel (loop);
          float loopStartCycles = mc6800_getCycles ();
          if (sign)
            mc6800_rmwWithAop ("asr", result, size - bytes - 1);
          else
            mc6800_rmwWithAop ("lsr", result, size - bytes - 1);
          for (int offset = size - bytes - 2; offset >= 0; offset--)
            mc6800_rmwWithAop ("ror", result, offset);
          mc6800_emitOpWithAcc ("dec", acc, MODE_INH, "");
          mc6800_emitBranch ("bne", loop);
          mc6800_addCycles ((mc6800_getCycles () - loopStartCycles) * (bits - 1));
        }
      break;
    }
  mc6800_pullAccs (pushedaccs);
  if (xsave)
    restoreX (xsave);
}

static void
genRightShiftVariable1 (iCode *ic)
{
  asmop *left = AOP (IC_LEFT (ic));
  asmop *result = AOP (IC_RESULT (ic));
  asmop *count = AOP (IC_RIGHT (ic));
  bool sign = !SPEC_USIGN (getSpec (operandType (IC_LEFT (ic))));
  asmop *xsave = NULL;

  if (left->type == AOP_SOF || result->type == AOP_SOF || count->type == AOP_SOF)
    xsave = saveXIfSurv (ic);
  int pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_D);

  reg_info *acc = mc6800_chooseResultAcc (ic);
  reg_info *countreg = acc == mc6800_reg_a ? mc6800_reg_b : mc6800_reg_a;

  // Exchange accumulators if each holds the other's input.
  if (left->type == AOP_REG && left->aopu.aop_reg[0] == countreg
      && count->type == AOP_REG && count->aopu.aop_reg[0] == acc)
    {
      mc6800_pushReg (acc);
      mc6800_loadRegFromAop (acc, left, 0);
      mc6800_pullReg (countreg);
    }
  else if ((left->type == AOP_REG && left->aopu.aop_reg[0] == countreg)
           || (IS_AOP_X (left) && count->type == AOP_SOF))
    {
      mc6800_setupXForAop (left);
      mc6800_loadRegFromAop (acc, left, 0);
      if (IS_AOP_X (left) && count->type == AOP_SOF)
        mc6800_reg_x->isFree = true;
      mc6800_setupXForAop (count);
      mc6800_loadRegFromAop (countreg, count, 0);
    }
  else
    {
      mc6800_setupXForAop (count);
      mc6800_loadRegFromAop (countreg, count, 0);
      if (IS_AOP_X (count) && left->type == AOP_SOF)
        mc6800_reg_x->isFree = true;
      mc6800_setupXForAop (left);
      mc6800_loadRegFromAop (acc, left, 0);
    }

  if ((IS_AOP_X (left) || IS_AOP_X (count)) && result->type == AOP_SOF)
    mc6800_reg_x->isFree = true;

  symbol *loop = mc6800_newTempLabel ();
  symbol *done = mc6800_newTempLabel ();

  mc6800_emitOpWithAcc ("tst", countreg, MODE_INH, "");
  mc6800_emitBranch ("beq", done);
  mc6800_emitLabel (loop);
  float loopStartCycles = mc6800_getCycles ();
  if (sign)
    mc6800_emitOpWithAcc ("asr", acc, MODE_INH, "");
  else
    mc6800_emitOpWithAcc ("lsr", acc, MODE_INH, "");
  mc6800_emitOpWithAcc ("dec", countreg, MODE_INH, "");
  mc6800_emitBranch ("bne", loop);
  mc6800_addCycles ((mc6800_getCycles () - loopStartCycles) * (guessShiftCount (ic, IC_RIGHT (ic)) - 1));
  mc6800_emitLabel (done);
  mc6800_setupXForAop (result);
  mc6800_storeRegToAop (acc, result, 0);
  mc6800_pullAccs (pushedaccs);
  if (xsave)
    restoreX (xsave);
}

static void
genRightShiftVariable2 (iCode *ic)
{
  asmop *left = AOP (IC_LEFT (ic));
  asmop *result = AOP (IC_RESULT (ic));
  asmop *count = AOP (IC_RIGHT (ic));
  bool sign = !SPEC_USIGN (getSpec (operandType (IC_LEFT (ic))));
  asmop *xsave = NULL;

  if (left->type == AOP_SOF || result->type == AOP_SOF || count->type == AOP_SOF)
    xsave = saveXIfSurv (ic);
  int pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_D);

  // D holds the value; the count occupies the low byte of TEMP.
  asmop *tmp = mc6800_allocTempAop (IS_AOP_X (count) ? 2 : 1);

  if (IS_AOP_X (count))
    {
      mc6800_storeRegToAop (mc6800_reg_x, tmp, 0);
      if (left->type == AOP_SOF)
        mc6800_reg_x->isFree = true;
      mc6800_setupXForAop (left);
      mc6800_loadRegFromAop (mc6800_reg_d, left, 0);
    }
  else if (count->type == AOP_REG)
    {
      mc6800_storeRegToAop (count->aopu.aop_reg[0], tmp, 0);
      mc6800_setupXForAop (left);
      mc6800_loadRegFromAop (mc6800_reg_d, left, 0);
    }
  else if (IS_AOP_X (left) && count->type == AOP_SOF)
    {
      // Fetch the value in X before X becomes a stack base.
      mc6800_loadRegFromAop (mc6800_reg_d, left, 0);
      mc6800_reg_x->isFree = true;
      mc6800_pushReg (mc6800_reg_a);
      mc6800_setupXForAop (count);
      mc6800_loadRegFromAop (mc6800_reg_a, count, 0);
      mc6800_storeRegToAop (mc6800_reg_a, tmp, 0);
      mc6800_pullReg (mc6800_reg_a);
    }
  else if (left->regmask & MC6800MASK_A)
    {
      mc6800_pushReg (mc6800_reg_a);
      mc6800_setupXForAop (count);
      mc6800_loadRegFromAop (mc6800_reg_a, count, 0);
      mc6800_storeRegToAop (mc6800_reg_a, tmp, 0);
      mc6800_pullReg (mc6800_reg_a);
      mc6800_loadRegFromAop (mc6800_reg_d, left, 0);
    }
  else
    {
      mc6800_setupXForAop (count);
      mc6800_loadRegFromAop (mc6800_reg_a, count, 0);
      mc6800_storeRegToAop (mc6800_reg_a, tmp, 0);
      mc6800_setupXForAop (left);
      mc6800_loadRegFromAop (mc6800_reg_d, left, 0);
    }

  if ((IS_AOP_X (left) || IS_AOP_X (count)) && result->type == AOP_SOF)
    mc6800_reg_x->isFree = true;

  symbol *loop = mc6800_newTempLabel ();
  symbol *done = mc6800_newTempLabel ();

  mc6800_rmwWithAop ("tst", tmp, 0);
  mc6800_emitBranch ("beq", done);
  mc6800_emitLabel (loop);
  float loopStartCycles = mc6800_getCycles ();
  if (sign)
    mc6800_emitOp ("asra", MODE_INH, "");
  else
    mc6800_emitOp ("lsra", MODE_INH, "");
  mc6800_emitOp ("rorb", MODE_INH, "");
  mc6800_rmwWithAop ("dec", tmp, 0);
  mc6800_emitBranch ("bne", loop);
  mc6800_addCycles ((mc6800_getCycles () - loopStartCycles) * (guessShiftCount (ic, IC_RIGHT (ic)) - 1));
  mc6800_emitLabel (done);
  mc6800_freeTempAop (tmp);
  mc6800_setupXForAop (result);
  mc6800_storeRegToAop (mc6800_reg_d, result, 0);
  mc6800_pullAccs (pushedaccs);
  if (xsave)
    restoreX (xsave);
}

static void
genRightShiftVariableMANY (iCode *ic)
{
  asmop *left = AOP (IC_LEFT (ic));
  asmop *result = AOP (IC_RESULT (ic));
  asmop *count = AOP (IC_RIGHT (ic));
  int size = result->size;
  bool sign = !SPEC_USIGN (getSpec (operandType (IC_LEFT (ic))));
  asmop *xsave = NULL;

  if (left->type == AOP_SOF || result->type == AOP_SOF || count->type == AOP_SOF)
    xsave = saveXIfSurv (ic);
  int pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_D);

  reg_info *countreg = mc6800_chooseAcc (ic, MC6800MASK_D);
  if (count->type == AOP_REG && !IS_AOP_X (count))
    countreg = count->aopu.aop_reg[0];
  reg_info *acc = countreg == mc6800_reg_a ? mc6800_reg_b : mc6800_reg_a;

  // Read the count before copying, since count may alias the result.
  mc6800_setupXForAop (count);
  mc6800_loadRegFromAop (countreg, count, 0);
  if (IS_AOP_X (count) && (left->type == AOP_SOF || result->type == AOP_SOF))
    mc6800_reg_x->isFree = true;

  if (mc6800_sameRegs (left, result))
    mc6800_setupXForAop (result);
  else
    {
      struct xbases xbases;
      mc6800_setupXBases (&xbases, left, NULL, result);
      for (int offset = 0; offset < size; offset++)
        {
          mc6800_switchXToAop (&xbases, left);
          mc6800_loadRegFromAop (acc, left, offset);
          mc6800_switchXToAop (&xbases, result);
          mc6800_storeRegToAop (acc, result, offset);
        }
      mc6800_freeXBases (&xbases);
    }

  symbol *loop = mc6800_newTempLabel ();
  symbol *done = mc6800_newTempLabel ();

  mc6800_emitOpWithAcc ("tst", countreg, MODE_INH, "");
  mc6800_emitBranch ("beq", done);
  mc6800_emitLabel (loop);
  float loopStartCycles = mc6800_getCycles ();
  if (sign)
    mc6800_rmwWithAop ("asr", result, size - 1);
  else
    mc6800_rmwWithAop ("lsr", result, size - 1);
  for (int offset = size - 2; offset >= 0; offset--)
    mc6800_rmwWithAop ("ror", result, offset);
  mc6800_emitOpWithAcc ("dec", countreg, MODE_INH, "");
  mc6800_emitBranch ("bne", loop);
  mc6800_addCycles ((mc6800_getCycles () - loopStartCycles) * (guessShiftCount (ic, IC_RIGHT (ic)) - 1));
  mc6800_emitLabel (done);
  mc6800_pullAccs (pushedaccs);
  if (xsave)
    restoreX (xsave);
}

void
mc6800_genRightShift (iCode *ic)
{
  D (emitcode (";     genRightShift", ""));

  mc6800_aopOp (IC_RIGHT (ic), ic, false);
  mc6800_aopOp (IC_RESULT (ic), ic, false);
  mc6800_aopOp (IC_LEFT (ic), ic, false);

  if (AOP_TYPE (IC_RIGHT (ic)) == AOP_LIT)
    {
      // Zero shifts are assignments, independent of the operand width.
      if (!operandLitValueUll (IC_RIGHT (ic)))
        {
          if (!mc6800_sameRegs (AOP (IC_LEFT (ic)), AOP (IC_RESULT (ic))))
            {
              if (AOP_SIZE (IC_RESULT (ic)) <= 2)
                mc6800_genAssignValue (AOP (IC_RESULT (ic)), AOP (IC_LEFT (ic)), ic);
              else
                mc6800_genAssignMANY (AOP (IC_RESULT (ic)), AOP (IC_LEFT (ic)), ic);
            }
          mc6800_freeAsmop (IC_LEFT (ic), NULL);
          mc6800_freeAsmop (IC_RESULT (ic), NULL);
          mc6800_freeAsmop (IC_RIGHT (ic), NULL);
          return;
        }

      switch (AOP_SIZE (IC_RESULT (ic)))
        {
        case 1:
          genRightShiftLiteral1 (ic);
          break;
        case 2:
          genRightShiftLiteral2 (ic);
          break;
        default:
          genRightShiftLiteralMANY (ic);
          break;
        }
    }
  else
    {
      switch (AOP_SIZE (IC_RESULT (ic)))
        {
        case 1:
          genRightShiftVariable1 (ic);
          break;
        case 2:
          genRightShiftVariable2 (ic);
          break;
        default:
          genRightShiftVariableMANY (ic);
          break;
        }
    }

  mc6800_freeAsmop (IC_LEFT (ic), NULL);
  mc6800_freeAsmop (IC_RESULT (ic), NULL);
  mc6800_freeAsmop (IC_RIGHT (ic), NULL);
}

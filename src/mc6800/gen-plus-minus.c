/*-------------------------------------------------------------------------
  gen-plus-minus.c - MC6800 plus/minus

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

/*--------------------------------------------------------------------------*/
/* addConstToX - Add a constant to the index register.                     */
/*--------------------------------------------------------------------------*/
static void
addConstToX (int n)
{
  wassertl (abs (n) <= ((optimize.codeSize && !optimize.codeSpeed) ? 15 : 6), "Constant too large for inx and dex");

  if (n == 0)
    return;

  while (n > 0)
    {
      mc6800_emitOp ("inx", MODE_INH, "");
      n--;
    }
  while (n < 0)
    {
      mc6800_emitOp ("dex", MODE_INH, "");
      n++;
    }
  mc6800_reg_x->aop = NULL;
}

/*-----------------------------------------------------------------*/
/* genUminusFloat - unary minus for floating points                */
/*-----------------------------------------------------------------*/
static void
genUminusFloat (asmop *left, asmop *result, const iCode *ic)
{
  asmop *xsave = NULL;
  struct xbases xbases;
  reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_D);
  int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);

  if (left->type == AOP_SOF || result->type == AOP_SOF)
    xsave = saveXIfSurv (ic);

  mc6800_setupXBases (&xbases, left, NULL, result);

  for (int offset = 0; offset < result->size; offset++)
    {
      bool sign = offset == result->size - 1;

      if (!sign && mc6800_sameRegs (left, result))
        continue;
      mc6800_switchXToAop (&xbases, left);
      mc6800_loadRegFromAop (acc, left, offset);
      if (sign)
        mc6800_emitOpWithAcc ("eor", acc, MODE_IMM, "#0x80");
      mc6800_switchXToAop (&xbases, result);
      mc6800_storeRegToAop (acc, result, offset);
    }

  mc6800_freeXBases (&xbases);
  if (xsave)
    restoreX (xsave);
  mc6800_pullAccs (pushedaccs);
}

static void
genUminus1 (asmop *left, asmop *result, const iCode *ic, unsigned topbytemask)
{
  asmop *xsave = NULL;

  if (left->type == AOP_SOF || result->type == AOP_SOF)
    xsave = saveXIfSurv (ic);

  if (topbytemask == 0xff
      && (result->type == AOP_DIR || result->type == AOP_EXT || result->type == AOP_SOF)
      && mc6800_sameRegs (left, result))
    {
      mc6800_setupXForAop (result);
      mc6800_rmwWithAop ("neg", result, 0);
    }
  else
    {
      reg_info *acc;

      if (result->type == AOP_REG)
        acc = result->aopu.aop_reg[0];
      else if (left->type == AOP_REG && mc6800_regDead (left->aopu.aop_reg[0]->rIdx, ic))
        acc = left->aopu.aop_reg[0];
      else
        acc = mc6800_chooseAcc (ic, MC6800MASK_D & ~left->regmask);

      int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
      mc6800_setupXForAop (left);
      mc6800_loadRegFromAop (acc, left, 0);
      mc6800_emitOpWithAcc ("neg", acc, MODE_INH, "");
      if (topbytemask != 0xff)
        mc6800_emitOpWithAcc ("and", acc, MODE_IMM, "#0x%02x", topbytemask);
      mc6800_setupXForAop (result);
      mc6800_storeRegToAop (acc, result, 0);
      mc6800_pullAccs (pushedaccs);
    }

  if (xsave)
    restoreX (xsave);
}

static void
genUminus2 (asmop *left, asmop *result, const iCode *ic, unsigned topbytemask)
{
  asmop *xtmp = NULL;
  bool xresult = IS_AOP_X (result);
  bool indexed = left->type == AOP_SOF || result->type == AOP_SOF;
  bool restore = indexed && !xresult && !mc6800_regDead (X_IDX, ic);

  if (IS_AOP_X (left) || restore)
    {
      xtmp = mc6800_allocTempAop (2);
      mc6800_storeRegToAop (mc6800_reg_x, xtmp, 0);
      if (IS_AOP_X (left))
        left = xtmp;
      if (xresult)
        result = xtmp;
      if (indexed || mc6800_regDead (X_IDX, ic))
        mc6800_reg_x->isFree = true;
    }

  if (topbytemask == 0xff && !xresult
      && (result->type == AOP_EXT || result->type == AOP_SOF
          || (result->type == AOP_DIR && !mc6800_regDead (D_IDX, ic)))
      && mc6800_sameRegs (left, result))
    {
      symbol *done = mc6800_newTempLabel ();

      mc6800_setupXForAop (result);
      mc6800_rmwWithAop ("com", result, 1);
      mc6800_rmwWithAop ("neg", result, 0);
      mc6800_emitBranch ("bne", done);
      float cycles = mc6800_getCycles ();
      mc6800_rmwWithAop ("inc", result, 1);
      mc6800_addCycles (cycles - mc6800_getCycles ());
      mc6800_emitLabel (done);
    }
  else if (IS_AOP_D (left) || result->type == AOP_REG || xresult || mc6800_regDead (D_IDX, ic))
    {
      int pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_D);

      if (IS_AOP_D (left))
        {
          mc6800_emitOp ("nega", MODE_INH, "");
          mc6800_emitOp ("negb", MODE_INH, "");
          mc6800_emitOp ("sbca", MODE_IMM, "#0x00");
        }
      else
        {
          mc6800_setupXForAop (left);
          mc6800_loadRegFromConst (mc6800_reg_a, 0);
          mc6800_loadRegFromConst (mc6800_reg_b, 0);
          mc6800_accopWithAop ("sub", mc6800_reg_b, left, 0);
          mc6800_accopWithAop ("sbc", mc6800_reg_a, left, 1);
        }
      if (topbytemask != 0xff)
        mc6800_emitOp ("anda", MODE_IMM, "#0x%02x", topbytemask);
      mc6800_setupXForAop (result);
      mc6800_storeRegToAop (mc6800_reg_d, result, 0);
      mc6800_pullAccs (pushedaccs);
    }
  else
    {
      struct xbases xbases;
      reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_D);
      int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);

      mc6800_setupXBases (&xbases, left, NULL, result);
      mc6800_switchXToAop (&xbases, left);
      mc6800_loadRegFromConst (acc, 0);
      mc6800_accopWithAop ("sub", acc, left, 0);
      mc6800_switchXToAop (&xbases, result);
      mc6800_storeRegToAop (acc, result, 0);

      // LDA #0 preserves C.
      mc6800_emitOpWithAcc ("lda", acc, MODE_IMM, "#0x00");
      mc6800_switchXToAop (&xbases, left);
      mc6800_accopWithAop ("sbc", acc, left, 1);
      if (topbytemask != 0xff)
        mc6800_emitOpWithAcc ("and", acc, MODE_IMM, "#0x%02x", topbytemask);
      mc6800_switchXToAop (&xbases, result);
      mc6800_storeRegToAop (acc, result, 1);
      mc6800_freeXBases (&xbases);
      mc6800_pullAccs (pushedaccs);
    }

  if (xtmp)
    {
      if (restore || xresult)
        mc6800_loadRegFromAop (mc6800_reg_x, xtmp, 0);
      mc6800_freeTempAop (xtmp);
    }
}

static void
genUminusMANY (asmop *left, asmop *result, const iCode *ic, unsigned topbytemask)
{
  asmop *xsave = NULL;
  struct xbases xbases;
  reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_D);
  int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);

  if (left->type == AOP_SOF || result->type == AOP_SOF)
    xsave = saveXIfSurv (ic);

  mc6800_setupXBases (&xbases, left, NULL, result);
  for (int offset = 0; offset < result->size; offset++)
    {
      // LDA #0 preserves C.
      if (offset)
        mc6800_emitOpWithAcc ("lda", acc, MODE_IMM, "#0x00");
      else
        mc6800_loadRegFromConst (acc, 0);
      mc6800_switchXToAop (&xbases, left);
      mc6800_accopWithAop (offset ? "sbc" : "sub", acc, left, offset);
      if (topbytemask != 0xff && offset == result->size - 1)
        mc6800_emitOpWithAcc ("and", acc, MODE_IMM, "#0x%02x", topbytemask);
      mc6800_switchXToAop (&xbases, result);
      mc6800_storeRegToAop (acc, result, offset);
    }
  mc6800_freeXBases (&xbases);
  if (xsave)
    restoreX (xsave);
  mc6800_pullAccs (pushedaccs);
}

/*-----------------------------------------------------------------*/
/* genUminus - unary minus code generation                         */
/*-----------------------------------------------------------------*/
void
mc6800_genUminus (iCode *ic)
{
  sym_link *resulttype = operandType (IC_RESULT (ic));
  unsigned topbytemask = (IS_BITINT (resulttype) && SPEC_USIGN (resulttype) && (SPEC_BITINTWIDTH (resulttype) % 8)) ?
    (0xff >> (8 - SPEC_BITINTWIDTH (resulttype) % 8)) : 0xff;

  D (emitcode (";     genUminus", ""));
  mc6800_aopOp (IC_LEFT (ic), ic, false);
  mc6800_aopOp (IC_RESULT (ic), ic, true);
  asmop *left = AOP (IC_LEFT (ic));
  asmop *result = AOP (IC_RESULT (ic));

  wassert (left->size == result->size);

  if (IS_FLOAT (operandType (IC_LEFT (ic))))
    genUminusFloat (left, result, ic);
  else if (result->size == 1)
    genUminus1 (left, result, ic, topbytemask);
  else if (result->size == 2)
    genUminus2 (left, result, ic, topbytemask);
  else
    genUminusMANY (left, result, ic, topbytemask);

  mc6800_freeAsmop (IC_RESULT (ic), NULL);
  mc6800_freeAsmop (IC_LEFT (ic), NULL);
}

iCode *
mc6800DecIfx (const iCode *ic)
{
  if (ic->op != '-')
    return NULL;
  operand *result = IC_RESULT (ic);
  operand *left = IC_LEFT (ic);
  operand *right = IC_RIGHT (ic);
  iCode *ifx = ic->next;
  if (ifx && ifx->op == IFX && IS_ITEMP (result) && IS_ITEMP (left)
      && left->key == result->key && IC_COND (ifx)->key == result->key
      && !OP_SYMBOL (result)->remat && IS_INTEGRAL (operandType (result))
      && !IS_BITINT (operandType (result)) && operandSize (result) <= 2
      && IS_OP_LITERAL (right) && isEqualVal (OP_VALUE (right), 1))
    return ifx;
  return NULL;
}

static bool
genPlusIncr1 (iCode * ic)
{
  operand *left;

  if (IS_OP_LITERAL (IC_RIGHT (ic)) && isEqualVal (OP_VALUE (IC_RIGHT (ic)), 1))
    left = IC_LEFT (ic);
  else if (IS_OP_LITERAL (IC_LEFT (ic)) && isEqualVal (OP_VALUE (IC_LEFT (ic)), 1))
    left = IC_RIGHT (ic);
  else
    return false;

  mc6800_aopOp (left, ic, false);
  mc6800_aopOp (IC_RESULT (ic), ic, true);
  if (!mc6800_sameRegs (AOP (left), AOP (IC_RESULT (ic))))
    return false;

  asmop *xsave = NULL;
  if (AOP_TYPE (IC_RESULT (ic)) == AOP_SOF)
    xsave = saveXIfSurv (ic);
  mc6800_setupXForAop (AOP (IC_RESULT (ic)));
  mc6800_rmwWithAop ("inc", AOP (IC_RESULT (ic)), 0);
  if (xsave)
    restoreX (xsave);
  mc6800_freeAsmop (IC_RESULT (ic), NULL);
  mc6800_freeAsmop (left, NULL);
  return true;
}

static bool
genPlusIncr2 (iCode * ic)
{
  int pushedaccs = 0;
  operand *left = IC_LEFT (ic);
  operand *right = IC_RIGHT (ic);
  asmop *result;
  asmop *xsave = NULL;
  int icount;
  float cycles;
  symbol *tlbl;

  if (IS_OP_LITERAL (left))
    {
      right = left;
      left = IC_RIGHT (ic);
    }
  icount = (int) operandLitValueUll (right);

  mc6800_aopOp (left, ic, false);
  mc6800_aopOp (right, ic, false);
  mc6800_aopOp (IC_RESULT (ic), ic, true);
  result = AOP (IC_RESULT (ic));

  if (IS_AOP_X (AOP (left)) && IS_AOP_X (result))
    {
      icount = (short) icount;
      if (abs (icount) > ((optimize.codeSize && !optimize.codeSpeed) ? 15 : 6))
        return false;
      addConstToX (icount);
      goto release;
    }

  if (icount < 1 || icount > 255)
    return false;

  if (!mc6800_sameRegs (AOP (left), result))
    {
      if (result->type == AOP_SOF || (result->type == AOP_REG && !IS_AOP_X (result))
          || !mc6800_regDead (X_IDX, ic) || (AOP_TYPE (left) == AOP_REG && !IS_AOP_X (AOP (left))))
        return false;
      if (IS_AOP_X (result))
        {
          if (icount > 4)
            return false;
        }
      else if (IS_AOP_X (AOP (left)))
        {
          if (icount > 5)
            return false;
        }
      else if (icount > 2)
        return false;
      mc6800_setupXForAop (AOP (left));
      mc6800_loadRegFromAop (mc6800_reg_x, AOP (left), 0);
      addConstToX (icount);
      mc6800_storeRegToAop (mc6800_reg_x, result, 0);
      goto release;
    }

  if (result->type == AOP_REG)
    return false;

  if (result->type == AOP_SOF)
    xsave = saveXIfSurv (ic);

  tlbl = mc6800_newTempLabel ();
  mc6800_setupXForAop (result);
  if (icount == 1)
    {
      mc6800_rmwWithAop ("inc", result, 0);
      mc6800_emitBranch ("bne", tlbl);
    }
  else
    {
      pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_A);
      mc6800_loadRegFromAop (mc6800_reg_a, result, 0);
      mc6800_accopWithAop ("add", mc6800_reg_a, AOP (right), 0);
      mc6800_storeRegToAop (mc6800_reg_a, result, 0);
      mc6800_emitBranch ("bcc", tlbl);
    }
  cycles = mc6800_getCycles ();
  mc6800_rmwWithAop ("inc", result, 1);
  mc6800_addCycles (cycles - mc6800_getCycles ());
  mc6800_emitLabel (tlbl);
  mc6800_pullAccs (pushedaccs);

release:
  if (xsave)
    restoreX (xsave);
  mc6800_freeAsmop (IC_RESULT (ic), NULL);
  mc6800_freeAsmop (right, NULL);
  mc6800_freeAsmop (left, NULL);
  return true;
}

static bool
genPlusIncrMANY (iCode * ic)
{
  int pushedaccs = 0;
  operand *left = IC_LEFT (ic);
  operand *right = IC_RIGHT (ic);
  asmop *result;
  asmop *xsave = NULL;
  int size;
  int icount;
  int offset;
  float cycles;
  symbol *tlbl;

  if (IS_OP_LITERAL (left))
    {
      right = left;
      left = IC_RIGHT (ic);
    }
  icount = (int) operandLitValueUll (right);
  if (icount < 1 || icount > 255)
    return false;

  mc6800_aopOp (left, ic, false);
  mc6800_aopOp (right, ic, false);
  mc6800_aopOp (IC_RESULT (ic), ic, true);
  result = AOP (IC_RESULT (ic));
  if (!mc6800_sameRegs (AOP (left), result))
    return false;

  size = AOP_SIZE (IC_RESULT (ic));
  tlbl = mc6800_newTempLabel ();
  if (result->type == AOP_SOF)
    xsave = saveXIfSurv (ic);
  mc6800_setupXForAop (result);
  if (icount == 1)
    {
      mc6800_rmwWithAop ("inc", result, 0);
      mc6800_emitBranch ("bne", tlbl);
    }
  else
    {
      pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_A);
      mc6800_loadRegFromAop (mc6800_reg_a, result, 0);
      mc6800_accopWithAop ("add", mc6800_reg_a, AOP (right), 0);
      mc6800_storeRegToAop (mc6800_reg_a, result, 0);
      mc6800_emitBranch ("bcc", tlbl);
    }
  cycles = mc6800_getCycles ();
  for (offset = 1; offset < size; offset++)
    {
      mc6800_rmwWithAop ("inc", result, offset);
      if (offset + 1 < size)
        mc6800_emitBranch ("bne", tlbl);
    }
  mc6800_addCycles (cycles - mc6800_getCycles ());
  mc6800_emitLabel (tlbl);
  mc6800_pullAccs (pushedaccs);

  if (xsave)
    restoreX (xsave);

  mc6800_freeAsmop (IC_RESULT (ic), NULL);
  mc6800_freeAsmop (right, NULL);
  mc6800_freeAsmop (left, NULL);
  return true;
}

/*-----------------------------------------------------------------*/
/* genPlusIncr :- does addition with increment if possible         */
/*-----------------------------------------------------------------*/
static bool
genPlusIncr (iCode * ic)
{
  sym_link *resulttype = operandType (IC_RESULT (ic));

  D (emitcode (";     genPlusIncr", ""));

  if (!IS_OP_LITERAL (IC_LEFT (ic)) && !IS_OP_LITERAL (IC_RIGHT (ic)))
    return false;
  if (mc6800_stackBasedOffset (IC_LEFT (ic)) || mc6800_stackBasedOffset (IC_RIGHT (ic)))
    return false;
  if (IS_BITINT (resulttype) && SPEC_USIGN (resulttype) && (SPEC_BITINTWIDTH (resulttype) % 8))
    return false;

  switch (getSize (resulttype))
    {
    case 1:
      return genPlusIncr1 (ic);
    case 2:
      return genPlusIncr2 (ic);
    default:
      return genPlusIncrMANY (ic);
    }
}

static void
genPlus1 (iCode *ic)
{
  asmop *leftOp;
  asmop *rightOp;
  asmop *result;
  reg_info *reg;
  int pushedaccs;
  sym_link *resulttype = operandType (IC_RESULT (ic));
  unsigned topbytemask = (IS_BITINT (resulttype) && SPEC_USIGN (resulttype) && (SPEC_BITINTWIDTH (resulttype) % 8)) ?
    (0xff >> (8 - SPEC_BITINTWIDTH (resulttype) % 8)) : 0xff;
  struct xbases xbases;

  mc6800_aopOp (IC_LEFT (ic), ic, false);
  mc6800_aopOp (IC_RIGHT (ic), ic, false);
  mc6800_aopOp (IC_RESULT (ic), ic, true);

  leftOp = AOP (IC_LEFT (ic));
  rightOp = AOP (IC_RIGHT (ic));
  result = AOP (IC_RESULT (ic));
  if (leftOp->type == AOP_LIT || rightOp->type == AOP_REG && !IS_AOP_WITH_A (leftOp))
    {
      leftOp = AOP (IC_RIGHT (ic));
      rightOp = AOP (IC_LEFT (ic));
    }

  if (IS_AOP_A (result) || IS_AOP_B (result))
    reg = result->aopu.aop_reg[0];
  else if ((IS_AOP_A (leftOp) || IS_AOP_B (leftOp)) && mc6800_regDead (leftOp->aopu.aop_reg[0]->rIdx, ic))
    reg = leftOp->aopu.aop_reg[0];
  else
    {
      int candidates = MC6800MASK_D;

      if (IS_AOP_A (leftOp) || IS_AOP_B (leftOp))
        candidates &= ~leftOp->aopu.aop_reg[0]->mask;
      if (IS_AOP_A (rightOp) || IS_AOP_B (rightOp))
        candidates &= ~rightOp->aopu.aop_reg[0]->mask;
      reg = candidates ? mc6800_chooseAcc (ic, candidates) : mc6800_reg_b;
    }
  pushedaccs = mc6800_pushLiveAccs (ic, reg->mask);
  if (rightOp->type == AOP_REG && rightOp->aopu.aop_reg[0] == reg)
    {
      asmop *regOp = rightOp;

      rightOp = leftOp;
      leftOp = regOp;
    }
  asmop *xsave = NULL;
  if (leftOp->type == AOP_SOF || rightOp->type == AOP_SOF || result->type == AOP_SOF)
    xsave = saveXIfSurv (ic);
  mc6800_setupXBases (&xbases, leftOp, rightOp, result);

  mc6800_switchXToAop (&xbases, leftOp);
  mc6800_loadRegFromAop (reg, leftOp, 0);
  mc6800_switchXToAop (&xbases, rightOp);
  if (!mc6800_aopIsLitVal (rightOp, 0, 1, 0x00))
    {
      if (mc6800_aopIsLitVal (rightOp, 0, 1, 0x01))
        mc6800_emitOpWithAcc ("inc", reg, MODE_INH, "");
      else
        mc6800_accopWithAop ("add", reg, rightOp, 0);
      if (topbytemask != 0xff)
        {
          mc6800_emitOpWithAcc ("and", reg, MODE_IMM, "#0x%02x", topbytemask);
        }
    }
  mc6800_switchXToAop (&xbases, result);
  mc6800_storeRegToAop (reg, result, 0);
  mc6800_freeXBases (&xbases);
  if (xsave)
    restoreX (xsave);
  mc6800_pullAccs (pushedaccs);

  mc6800_freeAsmop (IC_RESULT (ic), NULL);
  mc6800_freeAsmop (IC_RIGHT (ic), NULL);
  mc6800_freeAsmop (IC_LEFT (ic), NULL);
}

static void
genPlus2 (iCode *ic)
{
  asmop *leftOp;
  asmop *rightOp;
  asmop *result;
  int pushedaccs;
  sym_link *resulttype = operandType (IC_RESULT (ic));
  unsigned topbytemask = (IS_BITINT (resulttype) && SPEC_USIGN (resulttype) && (SPEC_BITINTWIDTH (resulttype) % 8)) ?
    (0xff >> (8 - SPEC_BITINTWIDTH (resulttype) % 8)) : 0xff;
  struct xbases xbases;

  mc6800_aopOp (IC_LEFT (ic), ic, false);
  mc6800_aopOp (IC_RIGHT (ic), ic, false);
  mc6800_aopOp (IC_RESULT (ic), ic, true);

  leftOp = AOP (IC_LEFT (ic));
  rightOp = AOP (IC_RIGHT (ic));
  result = AOP (IC_RESULT (ic));
  if (leftOp->type == AOP_LIT || rightOp->type == AOP_REG && !IS_AOP_WITH_A (leftOp))
    {
      leftOp = AOP (IC_RIGHT (ic));
      rightOp = AOP (IC_LEFT (ic));
    }

  pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_D);
  asmop *xsave = NULL;
  if ((leftOp->type == AOP_SOF || rightOp->type == AOP_SOF || result->type == AOP_SOF) && !mc6800_reg_x->isFree)
    {
      xsave = mc6800_allocTempAop (2);
      mc6800_storeRegToAop (mc6800_reg_x, xsave, 0);
      mc6800_reg_x->isFree = true;
      if (IS_AOP_X (leftOp))
        leftOp = xsave;
      if (IS_AOP_X (rightOp))
        rightOp = xsave;
    }

  mc6800_setupXBases (&xbases, leftOp, rightOp, result);

  if (leftOp->type == AOP_STL || rightOp->type == AOP_STL)
    {
      asmop *stl = (leftOp->type == AOP_STL) ? leftOp : rightOp;
      asmop *other = (leftOp->type == AOP_STL) ? rightOp : leftOp;
      asmop *tmpaop;
      int delta;

      wassertl (other->type != AOP_STL, "both operands on the stack");
      mc6800_switchXToAop (&xbases, other);
      if (other->size > 1)
        {
          mc6800_loadRegFromAop (mc6800_reg_d, other, 0);
        }
      else
        {
          mc6800_loadRegFromAop (mc6800_reg_b, other, 0);
          mc6800_emitOp ("clra", MODE_INH, "");
        }
      tmpaop = mc6800_allocTempAop (2);
      delta = 1 + mc6800_stackOffset () + stl->aopu.aop_stk;
      mc6800_emitOpw_o ("sts", tmpaop, 0);
      mc6800_accopwWithAop ("add", "adc", tmpaop);
      mc6800_emitOp ("addb", MODE_IMM, "#%d", delta & 0xff);
      mc6800_emitOp ("adca", MODE_IMM, "#%d", (delta >> 8) & 0xff);
      if (IS_AOP_X (result))
        {
          mc6800_storeRegToAop (mc6800_reg_d, tmpaop, 0);
          mc6800_emitOpw_o ("ldx", tmpaop, 0);
          mc6800_reg_x->aop = NULL;
          mc6800_freeTempAop (tmpaop);
        }
      else
        {
          mc6800_freeTempAop (tmpaop);
          mc6800_switchXToAop (&xbases, result);
          mc6800_storeRegToAop (mc6800_reg_d, result, 0);
        }
      mc6800_freeXBases (&xbases);
      mc6800_pullAccs (pushedaccs);
      goto release;
    }

  mc6800_switchXToAop (&xbases, leftOp);
  mc6800_loadRegFromAop (mc6800_reg_d, leftOp, 0);
  mc6800_switchXToAop (&xbases, rightOp);
  if (mc6800_aopIsLitVal (rightOp, 0, 1, 0x00))
    mc6800_accopWithAop ("add", mc6800_reg_a, rightOp, 1);
  else
    {
      mc6800_accopwWithAop ("add", "adc", rightOp);
    }
  if (topbytemask != 0xff)
    mc6800_emitOp ("anda", MODE_IMM, "#0x%02x", topbytemask);
  mc6800_switchXToAop (&xbases, result);
  mc6800_storeRegToAop (mc6800_reg_d, result, 0);
  mc6800_freeXBases (&xbases);

  mc6800_pullAccs (pushedaccs);

release:
  if (xsave)
    {
      if (!mc6800_regDead (X_IDX, ic))
        restoreX (xsave);
      else
        mc6800_freeTempAop (xsave);
    }
  mc6800_freeAsmop (IC_RESULT (ic), NULL);
  mc6800_freeAsmop (IC_RIGHT (ic), NULL);
  mc6800_freeAsmop (IC_LEFT (ic), NULL);
}

static void
genPlusMANY (iCode *ic)
{
  asmop *leftOp;
  asmop *rightOp;
  asmop *result;
  int size;
  int offset;
  reg_info *reg;
  int pushedaccs;
  bool mayskip = true;
  sym_link *resulttype = operandType (IC_RESULT (ic));
  unsigned topbytemask = (IS_BITINT (resulttype) && SPEC_USIGN (resulttype) && (SPEC_BITINTWIDTH (resulttype) % 8)) ?
    (0xff >> (8 - SPEC_BITINTWIDTH (resulttype) % 8)) : 0xff;
  struct xbases xbases;

  mc6800_aopOp (IC_LEFT (ic), ic, false);
  mc6800_aopOp (IC_RIGHT (ic), ic, false);
  mc6800_aopOp (IC_RESULT (ic), ic, true);

  leftOp = AOP (IC_LEFT (ic));
  rightOp = AOP (IC_RIGHT (ic));
  if (leftOp->type == AOP_LIT)
    {
      leftOp = AOP (IC_RIGHT (ic));
      rightOp = AOP (IC_LEFT (ic));
    }
  result = AOP (IC_RESULT (ic));
  size = AOP_SIZE (IC_RESULT (ic));

  reg = mc6800_chooseAcc (ic, MC6800MASK_D);

  pushedaccs = mc6800_pushLiveAccs (ic, reg->mask);
  asmop *xsave = NULL;
  if (leftOp->type == AOP_SOF || rightOp->type == AOP_SOF || result->type == AOP_SOF)
    xsave = saveXIfSurv (ic);
  mc6800_setupXBases (&xbases, leftOp, rightOp, result);

  offset = 0;
  if (mc6800_sameRegs (leftOp, result))
    while (offset < size && mc6800_aopIsLitVal (rightOp, offset, 1, 0x00))
      offset++;
  for (; offset < size; offset++)
    {
      if (!mayskip && mc6800_aopIsLitVal (leftOp, offset, 1, 0x00))
        {
          mc6800_emitOpWithAcc ("lda", reg, MODE_IMM, "#0x00");
        }
      else
        {
          mc6800_switchXToAop (&xbases, leftOp);
          mc6800_loadRegFromAop (reg, leftOp, offset);
        }
      if (!mayskip || !mc6800_aopIsLitVal (rightOp, offset, 1, 0x00))
        {
          mc6800_switchXToAop (&xbases, rightOp);
          mc6800_accopWithAop (mayskip ? "add" : "adc", reg, rightOp, offset);
          if (offset == size - 1 && topbytemask != 0xff)
            mc6800_emitOpWithAcc ("and", reg, MODE_IMM, "#0x%02x", topbytemask);
          mayskip = false;
        }
      mc6800_switchXToAop (&xbases, result);
      mc6800_storeRegToAop (reg, result, offset);
    }
  mc6800_pullAccs (pushedaccs);

  mc6800_freeXBases (&xbases);
  if (xsave)
    restoreX (xsave);
  mc6800_freeAsmop (IC_RESULT (ic), NULL);
  mc6800_freeAsmop (IC_RIGHT (ic), NULL);
  mc6800_freeAsmop (IC_LEFT (ic), NULL);
}


/*-----------------------------------------------------------------*/
/* genPlus - generates code for addition                           */
/*-----------------------------------------------------------------*/
void
mc6800_genPlus (iCode *ic)
{
  D (emitcode (";     genPlus", ""));

  if (genPlusIncr (ic))
    return;

  switch (getSize (operandType (IC_RESULT (ic))))
    {
    case 1:
      genPlus1 (ic);
      break;
    case 2:
      genPlus2 (ic);
      break;
    default:
      genPlusMANY (ic);
      break;
    }
}

static bool
genMinusDec1 (iCode *ic, iCode *ifx)
{
  if (!isEqualVal (OP_VALUE (IC_RIGHT (ic)), 1))
    return false;

  mc6800_aopOp (IC_LEFT (ic), ic, false);
  mc6800_aopOp (IC_RESULT (ic), ic, true);
  if (!mc6800_sameRegs (AOP (IC_LEFT (ic)), AOP (IC_RESULT (ic))))
    return false;

  asmop *xsave = NULL;
  if (AOP_TYPE (IC_RESULT (ic)) == AOP_SOF)
    xsave = saveXIfSurv (ic);
  mc6800_setupXForAop (AOP (IC_RESULT (ic)));
  mc6800_rmwWithAop ("dec", AOP (IC_RESULT (ic)), 0);
  if (ifx && xsave)
    {
      symbol *next = mc6800_newTempLabel ();
      mc6800_emitBranch (IC_TRUE (ifx) ? "beq" : "bne", next);
      mc6800_loadRegFromAop (mc6800_reg_x, xsave, 0);
      mc6800_emitBranch ("jmp", IC_TRUE (ifx) ? IC_TRUE (ifx) : IC_FALSE (ifx));
      mc6800_emitLabel (next);
      restoreX (xsave);
      ifx->generated = 1;
    }
  else if (ifx)
    mc6800_genIfxJump (ifx, "a");
  else if (xsave)
    restoreX (xsave);
  mc6800_freeAsmop (IC_LEFT (ic), NULL);
  mc6800_freeAsmop (IC_RESULT (ic), NULL);
  return true;
}

static bool
genMinusDec2 (iCode *ic, iCode *ifx)
{
  int pushedaccs;
  asmop *result;
  asmop *xsave = NULL;
  int icount;
  float cycles;
  symbol *tlbl;

  icount = (int) operandLitValueUll (IC_RIGHT (ic));

  mc6800_aopOp (IC_LEFT (ic), ic, false);
  mc6800_aopOp (IC_RIGHT (ic), ic, false);
  mc6800_aopOp (IC_RESULT (ic), ic, true);
  result = AOP (IC_RESULT (ic));

  if (IS_AOP_X (AOP (IC_LEFT (ic))) && IS_AOP_X (result))
    {
      icount = (short) icount;
      if (abs (icount) > ((optimize.codeSize && !optimize.codeSpeed) ? 15 : 6))
        return false;
      addConstToX (-icount);
      if (ifx)
        mc6800_genIfxJump (ifx, "a");
      ifx = NULL;
      goto release;
    }

  if (icount < 1 || icount > 255)
    return false;

  if (!mc6800_sameRegs (AOP (IC_LEFT (ic)), result))
    {
      if (result->type == AOP_SOF || (result->type == AOP_REG && !IS_AOP_X (result))
          || !mc6800_regDead (X_IDX, ic) || (AOP_TYPE (IC_LEFT (ic)) == AOP_REG && !IS_AOP_X (AOP (IC_LEFT (ic)))))
        return false;
      if (IS_AOP_X (result))
        {
          if (icount > 4)
            return false;
        }
      else if (IS_AOP_X (AOP (IC_LEFT (ic))))
        {
          if (icount > 5)
            return false;
        }
      else if (icount > 2)
        return false;
      mc6800_setupXForAop (AOP (IC_LEFT (ic)));
      mc6800_loadRegFromAop (mc6800_reg_x, AOP (IC_LEFT (ic)), 0);
      addConstToX (-icount);
      mc6800_storeRegToAop (mc6800_reg_x, result, 0);
      goto release;
    }

  if (result->type == AOP_REG)
    return false;

  if (result->type == AOP_SOF)
    xsave = saveXIfSurv (ic);

  if (icount == 1)
    {
      tlbl = mc6800_newTempLabel ();
      mc6800_setupXForAop (result);
      mc6800_rmwWithAop ("tst", result, 0);
      mc6800_emitBranch ("bne", tlbl);
      cycles = mc6800_getCycles ();
      mc6800_rmwWithAop ("dec", result, 1);
      mc6800_addCycles (cycles - mc6800_getCycles ());
      mc6800_emitLabel (tlbl);
      mc6800_rmwWithAop ("dec", result, 0);
      goto release;
    }

  tlbl = mc6800_newTempLabel ();
  mc6800_setupXForAop (result);
  pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_A);
  mc6800_loadRegFromAop (mc6800_reg_a, result, 0);
  mc6800_accopWithAop ("sub", mc6800_reg_a, AOP (IC_RIGHT (ic)), 0);
  mc6800_storeRegToAop (mc6800_reg_a, result, 0);
  mc6800_emitBranch ("bcc", tlbl);
  cycles = mc6800_getCycles ();
  mc6800_rmwWithAop ("dec", result, 1);
  mc6800_addCycles (cycles - mc6800_getCycles ());
  mc6800_emitLabel (tlbl);
  mc6800_pullAccs (pushedaccs);

release:
  if (xsave)
    restoreX (xsave);
  mc6800_freeAsmop (IC_LEFT (ic), NULL);
  mc6800_freeAsmop (IC_RIGHT (ic), NULL);
  mc6800_freeAsmop (IC_RESULT (ic), NULL);
  if (ifx)
    genmc6800iCode (ifx, true);
  return true;
}

static bool
genMinusDecMANY (iCode * ic)
{
  int pushedaccs = 0;
  asmop *result;
  asmop *xsave = NULL;
  int size;
  int icount;
  int offset;
  float cycles;
  symbol *tlbl[8];

  icount = (int) operandLitValueUll (IC_RIGHT (ic));
  if (icount < 1 || icount > 255)
    return false;

  mc6800_aopOp (IC_LEFT (ic), ic, false);
  mc6800_aopOp (IC_RIGHT (ic), ic, false);
  mc6800_aopOp (IC_RESULT (ic), ic, true);
  result = AOP (IC_RESULT (ic));
  if (!mc6800_sameRegs (AOP (IC_LEFT (ic)), result))
    return false;

  size = AOP_SIZE (IC_RESULT (ic));
  for (offset = 0; offset < size - 1; offset++)
    tlbl[offset] = mc6800_newTempLabel ();
  if (result->type == AOP_SOF)
    xsave = saveXIfSurv (ic);
  mc6800_setupXForAop (result);
  if (icount == 1)
    {
      mc6800_rmwWithAop ("tst", result, 0);
      mc6800_emitBranch ("bne", tlbl[0]);
    }
  else
    {
      pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_A);
      mc6800_loadRegFromAop (mc6800_reg_a, result, 0);
      mc6800_accopWithAop ("sub", mc6800_reg_a, AOP (IC_RIGHT (ic)), 0);
      mc6800_storeRegToAop (mc6800_reg_a, result, 0);
      mc6800_emitBranch ("bcc", tlbl[0]);
    }
  cycles = mc6800_getCycles ();
  for (offset = 1; offset < size - 1; offset++)
    {
      mc6800_rmwWithAop ("tst", result, offset);
      mc6800_emitBranch ("bne", tlbl[offset]);
    }
  mc6800_rmwWithAop ("dec", result, size - 1);
  for (offset = size - 2; offset > 0; offset--)
    {
      mc6800_emitLabel (tlbl[offset]);
      mc6800_rmwWithAop ("dec", result, offset);
    }
  mc6800_addCycles (cycles - mc6800_getCycles ());
  mc6800_emitLabel (tlbl[0]);
  if (icount == 1)
    mc6800_rmwWithAop ("dec", result, 0);
  mc6800_pullAccs (pushedaccs);

  if (xsave)
    restoreX (xsave);

  mc6800_freeAsmop (IC_LEFT (ic), NULL);
  mc6800_freeAsmop (IC_RIGHT (ic), NULL);
  mc6800_freeAsmop (IC_RESULT (ic), NULL);
  return true;
}

/*-----------------------------------------------------------------*/
/* genMinusDec :- does subtraction with decrement if possible      */
/*-----------------------------------------------------------------*/
static bool
genMinusDec (iCode *ic, iCode *ifx)
{
  sym_link *resulttype = operandType (IC_RESULT (ic));

  D (emitcode (";     genMinusDec", ""));

  if (!IS_OP_LITERAL (IC_RIGHT (ic)))
    return false;
  if (mc6800_stackBasedOffset (IC_LEFT (ic)))
    return false;
  if (IS_BITINT (resulttype) && SPEC_USIGN (resulttype) && (SPEC_BITINTWIDTH (resulttype) % 8))
    return false;

  switch (getSize (resulttype))
    {
    case 1:
      return genMinusDec1 (ic, ifx);
    case 2:
      return genMinusDec2 (ic, ifx);
    default:
      return genMinusDecMANY (ic);
    }
}

/*-----------------------------------------------------------------*/
/* genMinus1 - generates code for 8-bit subtraction                */
/*-----------------------------------------------------------------*/
static void
genMinus1 (iCode *ic)
{
  asmop *leftOp;
  asmop *rightOp;
  asmop *result;
  reg_info *reg;
  int pushedaccs;
  asmop *xsave = NULL;
  sym_link *resulttype = operandType (IC_RESULT (ic));
  unsigned topbytemask = (IS_BITINT (resulttype) && SPEC_USIGN (resulttype) && (SPEC_BITINTWIDTH (resulttype) % 8)) ?
    (0xff >> (8 - SPEC_BITINTWIDTH (resulttype) % 8)) : 0xff;
  bool maskedtopbyte = (topbytemask != 0xff);
  struct xbases xbases;

  mc6800_aopOp (IC_LEFT (ic), ic, false);
  mc6800_aopOp (IC_RIGHT (ic), ic, false);
  mc6800_aopOp (IC_RESULT (ic), ic, true);
  leftOp = AOP (IC_LEFT (ic));
  rightOp = AOP (IC_RIGHT (ic));
  result = AOP (IC_RESULT (ic));
  if (leftOp->type == AOP_SOF || rightOp->type == AOP_SOF || result->type == AOP_SOF)
    xsave = saveXIfSurv (ic);

  if (IS_AOP_A (rightOp) || IS_AOP_B (rightOp))
    {
      pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_A | (IS_AOP_A (rightOp) && !IS_AOP_B (leftOp) ? MC6800MASK_B : 0));
      if (IS_AOP_A (rightOp) && IS_AOP_B (leftOp))
        {
          mc6800_emitOp ("nega", MODE_INH, "");
          mc6800_emitOp ("aba", MODE_INH, "");
          if (maskedtopbyte)
            {
              mc6800_emitOp ("anda", MODE_IMM, "#0x%02x", topbytemask);
            }
          mc6800_setupXForAop (result);
          mc6800_storeRegToAop (mc6800_reg_a, result, 0);
          mc6800_pullAccs (pushedaccs);
          goto release;
        }
      if (IS_AOP_A (rightOp))
        mc6800_emitOp ("tab", MODE_INH, "");
      mc6800_setupXBases (&xbases, leftOp, NULL, result);
      mc6800_switchXToAop (&xbases, leftOp);
      mc6800_loadRegFromAop (mc6800_reg_a, leftOp, 0);
      mc6800_emitOp ("sba", MODE_INH, "");
      if (maskedtopbyte)
        {
          mc6800_emitOp ("anda", MODE_IMM, "#0x%02x", topbytemask);
        }
      mc6800_switchXToAop (&xbases, result);
      mc6800_storeRegToAop (mc6800_reg_a, result, 0);
      mc6800_freeXBases (&xbases);
      mc6800_pullAccs (pushedaccs);
      goto release;
    }

  if (IS_AOP_A (result) || IS_AOP_B (result))
    reg = result->aopu.aop_reg[0];
  else if ((IS_AOP_A (leftOp) || IS_AOP_B (leftOp)) && mc6800_regDead (leftOp->aopu.aop_reg[0]->rIdx, ic))
    reg = leftOp->aopu.aop_reg[0];
  else
    {
      int candidates = MC6800MASK_D;

      if (IS_AOP_A (leftOp) || IS_AOP_B (leftOp))
        candidates &= ~leftOp->aopu.aop_reg[0]->mask;
      reg = mc6800_chooseAcc (ic, candidates);
    }
  pushedaccs = mc6800_pushLiveAccs (ic, reg->mask);
  mc6800_setupXBases (&xbases, leftOp, rightOp, result);

  mc6800_switchXToAop (&xbases, leftOp);
  mc6800_loadRegFromAop (reg, leftOp, 0);
  if (!mc6800_aopIsLitVal (rightOp, 0, 1, 0x00))
    {
      if (mc6800_aopIsLitVal (rightOp, 0, 1, 0x01))
        mc6800_emitOpWithAcc ("dec", reg, MODE_INH, "");
      else
        {
          mc6800_switchXToAop (&xbases, rightOp);
          mc6800_accopWithAop ("sub", reg, rightOp, 0);
        }
      if (maskedtopbyte)
        {
          mc6800_emitOpWithAcc ("and", reg, MODE_IMM, "#0x%02x", topbytemask);
        }
    }
  mc6800_switchXToAop (&xbases, result);
  mc6800_storeRegToAop (reg, result, 0);
  mc6800_freeXBases (&xbases);
  mc6800_pullAccs (pushedaccs);

release:
  if (xsave)
    restoreX (xsave);
  mc6800_freeAsmop (IC_LEFT (ic), NULL);
  mc6800_freeAsmop (IC_RIGHT (ic), NULL);
  mc6800_freeAsmop (IC_RESULT (ic), NULL);
}

static void
genMinus2 (iCode *ic)
{
  asmop *leftOp;
  asmop *rightOp;
  int pushedaccs;
  sym_link *resulttype = operandType (IC_RESULT (ic));
  unsigned topbytemask = (IS_BITINT (resulttype) && SPEC_USIGN (resulttype) && (SPEC_BITINTWIDTH (resulttype) % 8)) ?
    (0xff >> (8 - SPEC_BITINTWIDTH (resulttype) % 8)) : 0xff;
  struct xbases xbases;

  mc6800_aopOp (IC_LEFT (ic), ic, false);
  mc6800_aopOp (IC_RIGHT (ic), ic, false);
  mc6800_aopOp (IC_RESULT (ic), ic, true);
  leftOp = AOP (IC_LEFT (ic));
  rightOp = AOP (IC_RIGHT (ic));

  pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_D);

  asmop *xsave = NULL;
  if ((leftOp->type == AOP_SOF || rightOp->type == AOP_SOF || AOP (IC_RESULT (ic))->type == AOP_SOF) && !mc6800_reg_x->isFree)
    {
      xsave = mc6800_allocTempAop (2);
      mc6800_storeRegToAop (mc6800_reg_x, xsave, 0);
      mc6800_reg_x->isFree = true;
      if (IS_AOP_X (leftOp))
        leftOp = xsave;
      if (IS_AOP_X (rightOp))
        rightOp = xsave;
    }

  mc6800_setupXBases (&xbases, leftOp, rightOp, AOP (IC_RESULT (ic)));

  if (rightOp->type == AOP_STL && leftOp->type == AOP_STL)
    {
      mc6800_loadRegFromConst (mc6800_reg_d, leftOp->aopu.aop_stk - rightOp->aopu.aop_stk);
    }
  else if (rightOp->type == AOP_STL)
    {
      asmop *tmpaop;
      int delta;

      mc6800_switchXToAop (&xbases, leftOp);
      mc6800_loadRegFromAop (mc6800_reg_d, leftOp, 0);
      tmpaop = mc6800_allocTempAop (2);
      delta = 1 + mc6800_stackOffset () + rightOp->aopu.aop_stk;
      mc6800_emitOpw_o ("sts", tmpaop, 0);
      mc6800_accopwWithAop ("sub", "sbc", tmpaop);
      mc6800_emitOp ("subb", MODE_IMM, "#%d", delta & 0xff);
      mc6800_emitOp ("sbca", MODE_IMM, "#%d", (delta >> 8) & 0xff);
      mc6800_freeTempAop (tmpaop);
    }
  else if (leftOp->type == AOP_STL && IS_AOP_D (rightOp))
    {
      asmop *tmpaop;
      int delta;

      tmpaop = mc6800_allocTempAop (2);
      delta = 1 + mc6800_stackOffset () + leftOp->aopu.aop_stk;
      mc6800_emitOpw_o ("sts", tmpaop, 0);
      mc6800_emitOp ("coma", MODE_INH, "");
      mc6800_emitOp ("comb", MODE_INH, "");
      mc6800_accopwWithAop ("adc", "adc", tmpaop);
      mc6800_emitOp ("addb", MODE_IMM, "#%d", delta & 0xff);
      mc6800_emitOp ("adca", MODE_IMM, "#%d", (delta >> 8) & 0xff);
      mc6800_freeTempAop (tmpaop);
    }
  else if (leftOp->type == AOP_STL)
    {
      mc6800_loadRegFromAop (mc6800_reg_d, leftOp, 0);
      mc6800_switchXToAop (&xbases, rightOp);
      mc6800_accopwWithAop ("sub", "sbc", rightOp);
    }
  else if (IS_AOP_D (rightOp))
    {
      mc6800_switchXToAop (&xbases, leftOp);
      mc6800_emitOp ("coma", MODE_INH, "");
      mc6800_emitOp ("comb", MODE_INH, "");
      mc6800_accopwWithAop ("adc", "adc", leftOp);
    }
  else
    {
      mc6800_switchXToAop (&xbases, leftOp);
      mc6800_loadRegFromAop (mc6800_reg_d, leftOp, 0);
      mc6800_switchXToAop (&xbases, rightOp);
      if (mc6800_aopIsLitVal (rightOp, 0, 1, 0x00))
        mc6800_accopWithAop ("sub", mc6800_reg_a, rightOp, 1);
      else
        {
          mc6800_accopwWithAop ("sub", "sbc", rightOp);
        }
    }
  if (topbytemask != 0xff)
    mc6800_emitOp ("anda", MODE_IMM, "#0x%02x", topbytemask);
  mc6800_switchXToAop (&xbases, AOP (IC_RESULT (ic)));
  mc6800_storeRegToAop (mc6800_reg_d, AOP (IC_RESULT (ic)), 0);
  mc6800_freeXBases (&xbases);
  if (xsave)
    {
      if (!mc6800_regDead (X_IDX, ic))
        restoreX (xsave);
      else
        mc6800_freeTempAop (xsave);
    }

  mc6800_pullAccs (pushedaccs);

  mc6800_freeAsmop (IC_LEFT (ic), NULL);
  mc6800_freeAsmop (IC_RIGHT (ic), NULL);
  mc6800_freeAsmop (IC_RESULT (ic), NULL);
}

static void
genMinusMANY (iCode *ic)
{
  asmop *result;
  int size;
  int offset;
  reg_info *reg;
  int pushedaccs;
  bool mayskip = true;
  sym_link *resulttype = operandType (IC_RESULT (ic));
  unsigned topbytemask = (IS_BITINT (resulttype) && SPEC_USIGN (resulttype) && (SPEC_BITINTWIDTH (resulttype) % 8)) ?
    (0xff >> (8 - SPEC_BITINTWIDTH (resulttype) % 8)) : 0xff;
  struct xbases xbases;

  mc6800_aopOp (IC_LEFT (ic), ic, false);
  mc6800_aopOp (IC_RIGHT (ic), ic, false);
  mc6800_aopOp (IC_RESULT (ic), ic, true);
  result = AOP (IC_RESULT (ic));
  size = AOP_SIZE (IC_RESULT (ic));

  reg = mc6800_chooseAcc (ic, MC6800MASK_D);

  pushedaccs = mc6800_pushLiveAccs (ic, reg->mask);
  asmop *xsave = NULL;
  if (AOP_TYPE (IC_LEFT (ic)) == AOP_SOF || AOP_TYPE (IC_RIGHT (ic)) == AOP_SOF || result->type == AOP_SOF)
    xsave = saveXIfSurv (ic);
  mc6800_setupXBases (&xbases, AOP (IC_LEFT (ic)), AOP (IC_RIGHT (ic)), result);

  offset = 0;
  if (mc6800_sameRegs (AOP (IC_LEFT (ic)), result))
    while (offset < size && mc6800_aopIsLitVal (AOP (IC_RIGHT (ic)), offset, 1, 0x00))
      offset++;
  for (; offset < size; offset++)
    {
      if (!mayskip && mc6800_aopIsLitVal (AOP (IC_LEFT (ic)), offset, 1, 0x00))
        {
          mc6800_emitOpWithAcc ("lda", reg, MODE_IMM, "#0x00");
        }
      else
        {
          mc6800_switchXToAop (&xbases, AOP (IC_LEFT (ic)));
          mc6800_loadRegFromAop (reg, AOP (IC_LEFT (ic)), offset);
        }
      if (!mayskip || !mc6800_aopIsLitVal (AOP (IC_RIGHT (ic)), offset, 1, 0x00))
        {
          mc6800_switchXToAop (&xbases, AOP (IC_RIGHT (ic)));
          mc6800_accopWithAop (mayskip ? "sub" : "sbc", reg, AOP (IC_RIGHT (ic)), offset);
          if (offset == size - 1 && topbytemask != 0xff)
            mc6800_emitOpWithAcc ("and", reg, MODE_IMM, "#0x%02x", topbytemask);
          mayskip = false;
        }
      mc6800_switchXToAop (&xbases, result);
      mc6800_storeRegToAop (reg, result, offset);
    }
  mc6800_pullAccs (pushedaccs);

  mc6800_freeXBases (&xbases);
  if (xsave)
    restoreX (xsave);
  mc6800_freeAsmop (IC_LEFT (ic), NULL);
  mc6800_freeAsmop (IC_RIGHT (ic), NULL);
  mc6800_freeAsmop (IC_RESULT (ic), NULL);
}

/*-----------------------------------------------------------------*/
void
mc6800_genMinus (iCode *ic, iCode *ifx)
{
  D (emitcode (";     genMinus", ""));

  if (genMinusDec (ic, ifx))
    return;

  switch (getSize (operandType (IC_RESULT (ic))))
    {
    case 1:
      genMinus1 (ic);
      break;
    case 2:
      genMinus2 (ic);
      break;
    default:
      genMinusMANY (ic);
      break;
    }
  if (ifx)
    genmc6800iCode (ifx, true);
}

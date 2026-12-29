/*-------------------------------------------------------------------------
  gen-and-or-xor.c - MC6800 bitwise AND, OR and XOR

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
/* AND condition generation                                        */
/*-----------------------------------------------------------------*/
static void
genAndIfx (asmop *left, asmop *right, iCode *ic, iCode *ifx)
{
  assert (ifx);
  int size = max (left->size, right->size);
  bool sign = false;

  if (right->type == AOP_LIT)
    {
      if (size == 2 && IS_AOP_X (left))
        {
          if (mc6800_aopIsLitVal (right, 0, 2, 0xffff) || mc6800_aopIsLitVal (right, 0, 2, 0x8000))
            {
              mc6800_emitOp ("cpx", MODE_IMM, "#0");
              mc6800_genIfxJump (ifx, mc6800_aopIsLitVal (right, 0, 2, 0x8000) ? "n" : "a");
              return;
            }
        }

      while (size > 0 && byteOfVal (right->aopu.aop_lit, size - 1) == 0)
        --size;
      if (!size)
        {
          if (IC_FALSE (ifx))
            mc6800_emitBranch ("jmp", IC_FALSE (ifx));
          ifx->generated = 1;
          return;
        }

      sign = size <= left->size;
      for (int offset = 0; offset < size; offset++)
        {
          unsigned char mask = byteOfVal (right->aopu.aop_lit, offset);
          if (mask != 0 && mask != 0x80)
            sign = false;
        }
    }

  asmop *xtmp = NULL;
  bool indexed = left->type == AOP_SOF || right->type == AOP_SOF;
  bool restore = indexed && !mc6800_regDead (X_IDX, ic);

  if (IS_AOP_X (left) || IS_AOP_X (right) || restore)
    {
      xtmp = mc6800_allocTempAop (2);
      mc6800_storeRegToAop (mc6800_reg_x, xtmp, 0);
      if (IS_AOP_X (left))
        left = xtmp;
      if (IS_AOP_X (right))
        right = xtmp;
      if (indexed || mc6800_regDead (X_IDX, ic))
        mc6800_reg_x->isFree = true;
    }

  struct xbases xbases;
  symbol *tested = NULL;
  reg_info *acc = NULL;
  int pushed = 0;
  bool tst = left->type == AOP_REG || left->type == AOP_DIR || left->type == AOP_EXT || left->type == AOP_SOF;
  sign &= tst;

  // BIT and TST do not destroy register operands.
  for (int offset = 0; offset < size; offset++)
    {
      if (left->type == AOP_REG && offset < left->size)
        continue;
      if (right->type == AOP_LIT)
        {
          unsigned char mask = byteOfVal (right->aopu.aop_lit, offset);
          if (!mask || (tst && offset < left->size &&
                        (mask == 0xff || (mask == 0x80 && (sign || offset + 1 < size)))))
            continue;
        }
      acc = mc6800_chooseAcc (ic, MC6800MASK_D);
      pushed = mc6800_pushLiveAccs (ic, acc->mask);
      break;
    }
  if (!acc && left->type != AOP_REG && (mc6800_regDead (A_IDX, ic) || mc6800_regDead (B_IDX, ic)))
    acc = mc6800_chooseAcc (ic, MC6800MASK_D);

  mc6800_setupXBases (&xbases, left, right, NULL);

  for (int offset = 0; offset < size; offset++)
    {
      int mask = right->type == AOP_LIT ? byteOfVal (right->aopu.aop_lit, offset) : -1;
      if (!mask)
        continue;

      bool testSign = mask == 0x80 && tst && offset < left->size && (sign || offset + 1 < size);
      mc6800_switchXToAop (&xbases, left);
      if (testSign || (mask == 0xff && tst && offset < left->size && (!acc || left->type == AOP_REG)))
        mc6800_rmwWithAop ("tst", left, offset);
      else
        {
          reg_info *reg = acc;
          if (left->type == AOP_REG && offset < left->size)
            reg = left->aopu.aop_reg[offset];
          else
            mc6800_loadRegFromAop (reg, left, offset);
          if (mask == 0xff)
            {
              while (offset + 1 < size && byteOfVal (right->aopu.aop_lit, offset + 1) == 0xff)
                mc6800_accopWithAop ("ora", reg, left, ++offset);
            }
          else
            {
              mc6800_switchXToAop (&xbases, right);
              mc6800_accopWithAop ("bit", reg, right, offset);
            }
        }

      if (offset + 1 < size)
        {
          if (!tested)
            tested = mc6800_newTempLabel ();
          mc6800_emitBranch (testSign ? "bmi" : "bne", tested);
        }
    }

  mc6800_freeXBases (&xbases);
  if (tested)
    {
      mc6800_emitLabel (tested);
      mc6800_reg_x->aop = NULL;
    }
  mc6800_pullAccs (pushed);

  // LDX changes the condition flags.
  if (restore)
    {
      symbol *next = mc6800_newTempLabel ();
      mc6800_emitBranch (sign ? (IC_TRUE (ifx) ? "bpl" : "bmi") : (IC_TRUE (ifx) ? "beq" : "bne"), next);
      mc6800_loadRegFromAop (mc6800_reg_x, xtmp, 0);
      mc6800_emitBranch ("jmp", IC_TRUE (ifx) ? IC_TRUE (ifx) : IC_FALSE (ifx));
      mc6800_emitLabel (next);
      mc6800_loadRegFromAop (mc6800_reg_x, xtmp, 0);
      ifx->generated = 1;
    }
  else
    mc6800_genIfxJump (ifx, sign ? "n" : "a");

  if (xtmp)
    mc6800_freeTempAop (xtmp);
}

static void
genAndValue (asmop *left, asmop *right, asmop *result, iCode *ic)
{
  reg_info *acc;
  struct xbases xbases;
  int size = result->size;
  asmop *xtmp = NULL;
  bool indexed = left->type == AOP_SOF || right->type == AOP_SOF || result->type == AOP_SOF;
  bool xresult = IS_AOP_X (result);
  bool xsource = IS_AOP_X (left) || IS_AOP_X (right);
  bool restore = indexed && !xresult && !mc6800_regDead (X_IDX, ic);

  // X operand and result share a TEMP.
  if (xsource || xresult || restore)
    {
      xtmp = mc6800_allocTempAop (2);
      if (xsource || restore)
        mc6800_storeRegToAop (mc6800_reg_x, xtmp, 0);
      if (IS_AOP_X (left))
        left = xtmp;
      if (IS_AOP_X (right))
        right = xtmp;
      if (xresult)
        result = xtmp;
      if (indexed || mc6800_regDead (X_IDX, ic))
        mc6800_reg_x->isFree = true;
    }

  {
    int candidates = MC6800MASK_D & ~(left->regmask | right->regmask);

    if (candidates)
      acc = mc6800_chooseAcc (ic, candidates);
    else
      acc = IS_AOP_WITH_B (right) ? mc6800_reg_a : mc6800_reg_b;
  }
  int pushed = mc6800_pushLiveAccs (ic, acc->mask);
  mc6800_setupXBases (&xbases, left, right, result);

  for (int offset = 0; offset < size; ++offset)
    {
      if (mc6800_aopIsLitVal (left, offset, 1, 0x00) || mc6800_aopIsLitVal (right, offset, 1, 0x00))
        {
          mc6800_switchXToAop (&xbases, result);
          mc6800_storeConstToAop (0, result, offset, acc);
          continue;
        }

      if (mc6800_aopIsLitVal (right, offset, 1, 0xff)
          && mc6800_sameRegs (left, result))
        continue;

      reg_info *reg = acc;

      if (result->type == AOP_REG
          && !(right->regmask & result->regmask))
        reg = result->aopu.aop_reg[offset];
      else if (left->type == AOP_REG && offset < left->size
               && mc6800_regDead (left->aopu.aop_reg[offset]->rIdx, ic))
        reg = left->aopu.aop_reg[offset];

      mc6800_switchXToAop (&xbases, left);
      mc6800_loadRegFromAop (reg, left, offset);

      if (!mc6800_aopIsLitVal (right, offset, 1, 0xff))
        {
          mc6800_switchXToAop (&xbases, right);
          mc6800_accopWithAop ("and", reg, right, offset);
        }

      mc6800_switchXToAop (&xbases, result);
      mc6800_storeRegToAop (reg, result, offset);
    }

  mc6800_freeXBases (&xbases);
  if (xresult || restore)
    mc6800_loadRegFromAop (mc6800_reg_x, xtmp, 0);
  if (xtmp)
    mc6800_freeTempAop (xtmp);
  mc6800_pullAccs (pushed);
}

void
mc6800_genAnd (iCode * ic, iCode * ifx)
{
  operand *left, *right;

  D (emitcode (";     genAnd", ""));

  mc6800_aopOp ((left = IC_LEFT (ic)), ic, false);
  mc6800_aopOp ((right = IC_RIGHT (ic)), ic, false);

  /* if left is a literal & right is not then exchange them */
  if (AOP_TYPE (left) == AOP_LIT && AOP_TYPE (right) != AOP_LIT)
    {
      operand *tmp = right;
      right = left;
      left = tmp;
    }

  /* if right is in registers & left is not in A then exchange them */
  if (AOP_TYPE (right) == AOP_REG && ! IS_AOP_WITH_A (AOP (left)))
    {
      operand *tmp = right;
      right = left;
      left = tmp;
    }

  if (ifx)
    genAndIfx (AOP (left), AOP (right), ic, ifx);
  else
    {
      operand *result = IC_RESULT (ic);
      mc6800_aopOp (result, ic, true);
      genAndValue (AOP (left), AOP (right), AOP (result), ic);
      mc6800_freeAsmop (result, NULL);
    }

  mc6800_freeAsmop (left, NULL);
  mc6800_freeAsmop (right, NULL);
}

static void
genOrIfx (asmop *left, asmop *right, iCode *ic, iCode *ifx)
{
  assert (ifx);
  if (right->type == AOP_LIT && ullFromVal (right->aopu.aop_lit))
    {
      if (IC_TRUE (ifx))
        mc6800_emitBranch ("jmp", IC_TRUE (ifx));
      ifx->generated = 1;
      return;
    }
  if (IS_AOP_X (left) && right->type == AOP_LIT)
    {
      mc6800_emitOp ("cpx", MODE_IMM, "#0");
      mc6800_genIfxJump (ifx, "a");
      return;
    }

  asmop *xtmp = NULL;
  bool indexed = left->type == AOP_SOF || right->type == AOP_SOF;
  bool restore = indexed && !mc6800_regDead (X_IDX, ic);

  if (IS_AOP_X (left) || IS_AOP_X (right) || restore)
    {
      xtmp = mc6800_allocTempAop (2);
      mc6800_storeRegToAop (mc6800_reg_x, xtmp, 0);
      if (IS_AOP_X (left))
        left = xtmp;
      if (IS_AOP_X (right))
        right = xtmp;
      if (indexed || mc6800_regDead (X_IDX, ic))
        mc6800_reg_x->isFree = true;
    }

  struct xbases xbases;
  symbol *tested = NULL;
  int pushed = 0;
  reg_info *acc = NULL;

  if (left->type == AOP_REG)
    {
      int size = max (left->size, right->size);
      if (right->type != AOP_LIT)
        pushed = mc6800_pushLiveAccs (ic, left->regmask & MC6800MASK_D);
      mc6800_setupXBases (&xbases, left, right, NULL);
      for (int offset = 0; offset < size; offset++)
        {
          if (offset >= left->size && right->type == AOP_LIT)
            continue;
          if (offset >= left->size)
            {
              // The missing left byte is zero.
              reg_info *reg = mc6800_chooseAcc (ic, left->regmask & MC6800MASK_D);
              mc6800_switchXToAop (&xbases, right);
              mc6800_loadRegFromAop (reg, right, offset);
            }
          else
            {
              reg_info *reg = left->aopu.aop_reg[offset];
              if (right->type == AOP_LIT)
                mc6800_emitOpWithAcc ("tst", reg, MODE_INH, "");
              else
                {
                  mc6800_switchXToAop (&xbases, right);
                  mc6800_accopWithAop ("ora", reg, right, offset);
                }
            }
          if (offset + 1 < size)
            {
              if (!tested)
                tested = mc6800_newTempLabel ();
              mc6800_emitBranch ("bne", tested);
            }
        }
    }
  else
    {
      // OR reduction needs each stack base only once.
      acc = mc6800_chooseAcc (ic, MC6800MASK_D);
      pushed = mc6800_pushLiveAccs (ic, acc->mask);
      mc6800_setupXBases (&xbases, left, right, NULL);
      mc6800_switchXToAop (&xbases, left);
      mc6800_loadRegFromAop (acc, left, 0);
      for (int offset = 1; offset < left->size; offset++)
        mc6800_accopWithAop ("ora", acc, left, offset);
      if (right->type != AOP_LIT)
        {
          mc6800_switchXToAop (&xbases, right);
          for (int offset = 0; offset < right->size; offset++)
            mc6800_accopWithAop ("ora", acc, right, offset);
        }
    }

  mc6800_freeXBases (&xbases);
  if (tested)
    {
      mc6800_emitLabel (tested);
      mc6800_reg_x->aop = NULL;
    }
  if (restore && acc)
    {
      mc6800_loadRegFromAop (mc6800_reg_x, xtmp, 0);
      mc6800_emitOpWithAcc ("tst", acc, MODE_INH, "");
      restore = false;
    }
  mc6800_pullAccs (pushed);

  // LDX changes the condition flags.
  if (restore)
    {
      symbol *next = mc6800_newTempLabel ();
      mc6800_emitBranch (IC_TRUE (ifx) ? "beq" : "bne", next);
      mc6800_loadRegFromAop (mc6800_reg_x, xtmp, 0);
      mc6800_emitBranch ("jmp", IC_TRUE (ifx) ? IC_TRUE (ifx) : IC_FALSE (ifx));
      mc6800_emitLabel (next);
      mc6800_loadRegFromAop (mc6800_reg_x, xtmp, 0);
      ifx->generated = 1;
    }
  else
    mc6800_genIfxJump (ifx, "a");

  if (xtmp)
    mc6800_freeTempAop (xtmp);
}

static void
genOrValue (asmop *left, asmop *right, asmop *result, iCode *ic)
{
  reg_info *acc;
  struct xbases xbases;
  int size = result->size;
  asmop *xtmp = NULL;
  bool indexed = left->type == AOP_SOF || right->type == AOP_SOF || result->type == AOP_SOF;
  bool xresult = IS_AOP_X (result);
  bool xsource = IS_AOP_X (left) || IS_AOP_X (right);
  bool restore = indexed && !xresult && !mc6800_regDead (X_IDX, ic);

  // X operand and result share a TEMP.
  if (xsource || xresult || restore)
    {
      xtmp = mc6800_allocTempAop (2);
      if (xsource || restore)
        mc6800_storeRegToAop (mc6800_reg_x, xtmp, 0);
      if (IS_AOP_X (left))
        left = xtmp;
      if (IS_AOP_X (right))
        right = xtmp;
      if (xresult)
        result = xtmp;
      if (indexed || mc6800_regDead (X_IDX, ic))
        mc6800_reg_x->isFree = true;
    }

  {
    int candidates = MC6800MASK_D & ~(left->regmask | right->regmask);

    if (candidates)
      acc = mc6800_chooseAcc (ic, candidates);
    else
      acc = IS_AOP_WITH_B (right) ? mc6800_reg_a : mc6800_reg_b;
  }
  int pushed = mc6800_pushLiveAccs (ic, acc->mask);
  mc6800_setupXBases (&xbases, left, right, result);

  for (int offset = 0; offset < size; ++offset)
    {
      if (mc6800_aopIsLitVal (right, offset, 1, 0xff))
        {
          mc6800_switchXToAop (&xbases, result);
          mc6800_storeConstToAop (0xff, result, offset, acc);
          continue;
        }

      if (mc6800_aopIsLitVal (right, offset, 1, 0x00)
          && mc6800_sameRegs (left, result))
        continue;

      reg_info *reg = acc;

      if (result->type == AOP_REG
          && !(right->regmask & result->regmask))
        reg = result->aopu.aop_reg[offset];
      else if (left->type == AOP_REG && offset < left->size
               && mc6800_regDead (left->aopu.aop_reg[offset]->rIdx, ic))
        reg = left->aopu.aop_reg[offset];

      mc6800_switchXToAop (&xbases, left);
      mc6800_loadRegFromAop (reg, left, offset);

      if (!mc6800_aopIsLitVal (right, offset, 1, 0x00))
        {
          mc6800_switchXToAop (&xbases, right);
          mc6800_accopWithAop ("ora", reg, right, offset);
        }

      mc6800_switchXToAop (&xbases, result);
      mc6800_storeRegToAop (reg, result, offset);
    }

  mc6800_freeXBases (&xbases);
  if (xresult || restore)
    mc6800_loadRegFromAop (mc6800_reg_x, xtmp, 0);
  if (xtmp)
    mc6800_freeTempAop (xtmp);
  mc6800_pullAccs (pushed);
}

void
mc6800_genOr (iCode * ic, iCode * ifx)
{
  operand *left, *right;

  D (emitcode (";     genOr", ""));

  mc6800_aopOp ((left = IC_LEFT (ic)), ic, false);
  mc6800_aopOp ((right = IC_RIGHT (ic)), ic, false);

  /* if left is a literal & right is not then exchange them */
  if (AOP_TYPE (left) == AOP_LIT && AOP_TYPE (right) != AOP_LIT)
    {
      operand *tmp = right;
      right = left;
      left = tmp;
    }

  /* if right is in registers & left is not in A then exchange them */
  if (AOP_TYPE (right) == AOP_REG && ! IS_AOP_WITH_A (AOP (left)))
    {
      operand *tmp = right;
      right = left;
      left = tmp;
    }

  if (ifx)
    genOrIfx (AOP (left), AOP (right), ic, ifx);
  else
    {
      operand *result = IC_RESULT (ic);
      mc6800_aopOp (result, ic, true);
      genOrValue (AOP (left), AOP (right), AOP (result), ic);
      mc6800_freeAsmop (result, NULL);
    }

  mc6800_freeAsmop (left, NULL);
  mc6800_freeAsmop (right, NULL);
}

static void
genXorIfx (asmop *left, asmop *right, iCode *ic, iCode *ifx)
{
  assert (ifx);
  int size = max (left->size, right->size);
  asmop *xtmp = NULL;
  bool restore = false;
  int pushed = 0;

  if (IS_AOP_X (right))
    {
      asmop *tmp = left;
      left = right;
      right = tmp;
    }

  if (IS_AOP_X (left) && size == 2 && right->size == 2 &&
      (right->type == AOP_REG || right->type == AOP_SOF || right->type == AOP_LIT ||
       right->type == AOP_IMMD || right->type == AOP_DIR || right->type == AOP_EXT))
    {
      if (right->type == AOP_REG)
        {
          xtmp = mc6800_allocTempAop (2);
          mc6800_storeRegToAop (IS_AOP_X (right) ? mc6800_reg_x : mc6800_reg_d, xtmp, 0);
          right = xtmp;
        }
      else if (right->type == AOP_SOF)
        {
          xtmp = mc6800_allocTempAop (2);
          mc6800_storeRegToAop (mc6800_reg_x, xtmp, 0);
          restore = !mc6800_regDead (X_IDX, ic);
          mc6800_reg_x->isFree = true;
          mc6800_setupXForAop (right);
          mc6800_loadRegFromAop (mc6800_reg_x, right, 0);
          right = xtmp;
        }
      mc6800_emitOpw_o ("cpx", right, 0);
      if (!restore && mc6800_regDead (X_IDX, ic))
        mc6800_reg_x->isFree = true;
    }
  else
    {
      bool indexed = left->type == AOP_SOF || right->type == AOP_SOF;
      restore = indexed && !mc6800_regDead (X_IDX, ic);
      if (IS_AOP_X (left) || IS_AOP_X (right) || restore)
        {
          xtmp = mc6800_allocTempAop (2);
          mc6800_storeRegToAop (mc6800_reg_x, xtmp, 0);
          if (IS_AOP_X (left))
            left = xtmp;
          if (IS_AOP_X (right))
            right = xtmp;
          if (indexed || mc6800_regDead (X_IDX, ic))
            mc6800_reg_x->isFree = true;
        }

      // Prefer an accumulator operand for CMP.
      if (right->type == AOP_REG && left->type != AOP_REG)
        {
          asmop *tmp = left;
          left = right;
          right = tmp;
        }
      struct xbases xbases;
      symbol *tested = NULL;
      reg_info *acc = NULL;
      if (left->type != AOP_REG || size > left->size)
        {
          int candidates = MC6800MASK_D & ~right->regmask;
          acc = mc6800_chooseAcc (ic, candidates ? candidates : MC6800MASK_D);
          pushed = mc6800_pushLiveAccs (ic, acc->mask);
        }
      mc6800_setupXBases (&xbases, left, right, NULL);

      for (int offset = 0; offset < size; offset++)
        {
          reg_info *reg = acc;
          bool input = left->type == AOP_REG && offset < left->size;
          if (input)
            reg = left->aopu.aop_reg[offset];
          else
            {
              mc6800_switchXToAop (&xbases, left);
              mc6800_loadRegFromAop (reg, left, offset);
            }

          if (mc6800_aopIsLitVal (right, offset, 1, 0))
            {
              if (input)
                mc6800_emitOpWithAcc ("tst", reg, MODE_INH, "");
            }
          else if (!input && mc6800_aopIsLitVal (right, offset, 1, 0xff))
            mc6800_emitOpWithAcc ("com", reg, MODE_INH, "");
          else
            {
              mc6800_switchXToAop (&xbases, right);
              mc6800_accopWithAop ("cmp", reg, right, offset);
            }

          if (offset + 1 < size)
            {
              if (!tested)
                tested = mc6800_newTempLabel ();
              mc6800_emitBranch ("bne", tested);
            }
        }

      mc6800_freeXBases (&xbases);
      if (tested)
        {
          mc6800_emitLabel (tested);
          mc6800_reg_x->aop = NULL;
        }
    }
  mc6800_pullAccs (pushed);

  // LDX changes the condition flags.
  if (restore)
    {
      symbol *next = mc6800_newTempLabel ();
      mc6800_emitBranch (IC_TRUE (ifx) ? "beq" : "bne", next);
      mc6800_loadRegFromAop (mc6800_reg_x, xtmp, 0);
      mc6800_emitBranch ("jmp", IC_TRUE (ifx) ? IC_TRUE (ifx) : IC_FALSE (ifx));
      mc6800_emitLabel (next);
      mc6800_loadRegFromAop (mc6800_reg_x, xtmp, 0);
      ifx->generated = 1;
    }
  else
    mc6800_genIfxJump (ifx, "a");

  if (xtmp)
    mc6800_freeTempAop (xtmp);
}

static void
genXorValue (asmop *left, asmop *right, asmop *result, iCode *ic)
{
  reg_info *acc = NULL;
  struct xbases xbases;
  int size = result->size;
  asmop *xtmp = NULL;
  bool indexed = left->type == AOP_SOF || right->type == AOP_SOF || result->type == AOP_SOF;
  bool xresult = IS_AOP_X (result);
  bool xsource = IS_AOP_X (left) || IS_AOP_X (right);
  bool restore = indexed && !xresult && !mc6800_regDead (X_IDX, ic);

  // X operand and result share a TEMP.
  if (xsource || xresult || restore)
    {
      xtmp = mc6800_allocTempAop (2);
      if (xsource || restore)
        mc6800_storeRegToAop (mc6800_reg_x, xtmp, 0);
      if (IS_AOP_X (left))
        left = xtmp;
      if (IS_AOP_X (right))
        right = xtmp;
      if (xresult)
        result = xtmp;
      if (indexed || mc6800_regDead (X_IDX, ic))
        mc6800_reg_x->isFree = true;
    }

  bool inPlace = right->type == AOP_LIT
                 && (result->type == AOP_DIR || result->type == AOP_EXT || result->type == AOP_SOF)
                 && mc6800_sameRegs (left, result);
  bool needAcc = !inPlace;
  for (int offset = 0; offset < size && !needAcc; ++offset)
    needAcc = !mc6800_aopIsLitVal (right, offset, 1, 0x00)
              && !mc6800_aopIsLitVal (right, offset, 1, 0xff);

  int pushed = 0;
  if (needAcc)
    {
      int candidates = MC6800MASK_D & ~(left->regmask | right->regmask);

      if (candidates)
        acc = mc6800_chooseAcc (ic, candidates);
      else
        acc = IS_AOP_WITH_B (right) ? mc6800_reg_a : mc6800_reg_b;
      pushed = mc6800_pushLiveAccs (ic, acc->mask);
    }
  mc6800_setupXBases (&xbases, left, right, result);

  for (int offset = 0; offset < size; ++offset)
    {
      if (mc6800_aopIsLitVal (right, offset, 1, 0x00)
          && mc6800_sameRegs (left, result))
        continue;

      if (inPlace && mc6800_aopIsLitVal (right, offset, 1, 0xff))
        {
          mc6800_switchXToAop (&xbases, result);
          mc6800_rmwWithAop ("com", result, offset);
          continue;
        }

      reg_info *reg = acc;

      if (result->type == AOP_REG
          && !(right->regmask & result->regmask))
        reg = result->aopu.aop_reg[offset];
      else if (left->type == AOP_REG && offset < left->size
               && mc6800_regDead (left->aopu.aop_reg[offset]->rIdx, ic))
        reg = left->aopu.aop_reg[offset];

      mc6800_switchXToAop (&xbases, left);
      mc6800_loadRegFromAop (reg, left, offset);

      if (mc6800_aopIsLitVal (right, offset, 1, 0xff))
        mc6800_emitOpWithAcc ("com", reg, MODE_INH, "");
      else if (!mc6800_aopIsLitVal (right, offset, 1, 0x00))
        {
          mc6800_switchXToAop (&xbases, right);
          mc6800_accopWithAop ("eor", reg, right, offset);
        }

      mc6800_switchXToAop (&xbases, result);
      mc6800_storeRegToAop (reg, result, offset);
    }

  mc6800_freeXBases (&xbases);
  if (xresult || restore)
    mc6800_loadRegFromAop (mc6800_reg_x, xtmp, 0);
  if (xtmp)
    mc6800_freeTempAop (xtmp);
  mc6800_pullAccs (pushed);
}

void
mc6800_genXor (iCode * ic, iCode * ifx)
{
  operand *left, *right;

  D (emitcode (";     genXor", ""));

  mc6800_aopOp ((left = IC_LEFT (ic)), ic, false);
  mc6800_aopOp ((right = IC_RIGHT (ic)), ic, false);

  /* if left is a literal & right is not then exchange them */
  if (AOP_TYPE (left) == AOP_LIT && AOP_TYPE (right) != AOP_LIT)
    {
      operand *tmp = right;
      right = left;
      left = tmp;
    }

  /* if right is in registers & left is not in A then exchange them */
  if (AOP_TYPE (right) == AOP_REG && ! IS_AOP_WITH_A (AOP (left)))
    {
      operand *tmp = right;
      right = left;
      left = tmp;
    }

  if (ifx)
    genXorIfx (AOP (left), AOP (right), ic, ifx);
  else
    {
      operand *result = IC_RESULT (ic);
      mc6800_aopOp (result, ic, true);
      genXorValue (AOP (left), AOP (right), AOP (result), ic);
      mc6800_freeAsmop (result, NULL);
    }

  mc6800_freeAsmop (left, NULL);
  mc6800_freeAsmop (right, NULL);
}

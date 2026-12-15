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
/* Use the DD macro for detailed debugging messages */
#define DD(x)
//#define DD(x) x

#include <string.h>

#include "common.h"
#include "mc6800.h"
#include "ralloc.h"
#include "gen.h"

/*-----------------------------------------------------------------*/
/* AND condition generation                                        */
/*-----------------------------------------------------------------*/
static bool
genAndMemLitIfx (asmop *left, asmop *right, iCode *ic, iCode *ifx)
{
  if (left->type != AOP_DIR && left->type != AOP_EXT)
    return false;
  if (right->type != AOP_LIT || right->size > left->size)
    return false;
  if (!mc6800_regDead (A_IDX, ic) && !mc6800_regDead (B_IDX, ic))
    return false;

  reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_D);
  value *mask = right->aopu.aop_lit;
  int size = left->size;
  while (size > 0 && byteOfVal (mask, size - 1) == 0)
    --size;

  bool dryRun = mc6800_regallocDryRun ();
  symbol *ifTrue = NULL;
  ifx->generated = 1;

  for (int offset = 0; offset < size; ++offset)
    {
      unsigned char byte = byteOfVal (mask, offset);

      if (byte == 0)
        continue;

      if (!ifTrue && !dryRun)
        ifTrue = newiTempLabel (NULL);

      if (byte == 0x80)
        mc6800_rmwWithAop ("tst", left, offset);
      else
        {
          mc6800_loadRegFromAop (acc, left, offset);
          if (byte == 0xff)
            {
              while (offset + 1 < size && byteOfVal (mask, offset + 1) == 0xff)
                mc6800_accopWithAop ("ora", acc, left, ++offset);
              mc6800_dirtyReg (acc, false);
            }
          else
            mc6800_emitOpWithAcc ("bit", acc, MODE_IMM, "#0x%02x", (unsigned) byte);
        }

      if (offset + 1 == size && IC_TRUE (ifx))
        {
          symbol *next = dryRun ? NULL : newiTempLabel (NULL);

          mc6800_emitBranch (byte == 0x80 ? "bpl" : "beq", next);
          if (!dryRun)
            mc6800_emitLabel (ifTrue);
          mc6800_emitBranch ("jmp", IC_TRUE (ifx));
          if (!dryRun)
            mc6800_emitLabel (next);
          mc6800_dirtyReg (acc, false);
          return true;
        }

      mc6800_emitBranch (byte == 0x80 ? "bmi" : "bne", ifTrue);
    }

  if (IC_FALSE (ifx))
    mc6800_emitBranch ("jmp", IC_FALSE (ifx));
  if (ifTrue)
    mc6800_emitLabel (ifTrue);
  if (size != 0)
    mc6800_dirtyReg (acc, false);
  return true;
}

static void
genAndIfx (asmop *left, asmop *right, iCode *ic, iCode *ifx)
{
  assert (ifx);

  if (genAndMemLitIfx (left, right, ic, ifx))
    return;

  int size = max (left->size, right->size);

  if (right->type == AOP_LIT)
    {
      if (size == 2 && IS_AOP_X (left))
        {
          if (mc6800_aopIsLitVal (right, 0, 2, 0xffff))
            {
              mc6800_emitOp ("cpx", MODE_IMM, "#0");
              mc6800_genIfxJump (ifx, "a");
              return;
            }
          if (mc6800_aopIsLitVal (right, 0, 2, 0x8000))
            {
              mc6800_emitOp ("cpx", MODE_IMM, "#0");
              mc6800_genIfxJump (ifx, "n");
              return;
            }
        }

      while (size > 0 && byteOfVal (right->aopu.aop_lit, size - 1) == 0)
        --size;

      if (size == 0)
        {
          if (IC_FALSE (ifx))
            mc6800_emitBranch ("jmp", IC_FALSE (ifx));
          ifx->generated = 1;
          return;
        }

      if (size <= left->size && !IS_AOP_X (left)
          && byteOfVal (right->aopu.aop_lit, size - 1) == 0x80
          && mc6800_aopIsLitVal (right, 0, size - 1, 0))
        {
          mc6800_setupXForAop (left);
          mc6800_rmwWithAop ("tst", left, size - 1);
          mc6800_genIfxJump (ifx, "n");
          return;
        }
    }

  if (size == 1 && IS_AOP_A (left))
    {
      mc6800_setupXForAop (right);
      mc6800_accopWithAop ("bit", mc6800_reg_a, right, 0);
      mc6800_genIfxJump (ifx, "a");
      return;
    }

  if (size == 1 && IS_AOP_A (right))
    {
      mc6800_setupXForAop (left);
      mc6800_accopWithAop ("bit", mc6800_reg_a, left, 0);
      mc6800_genIfxJump (ifx, "a");
      return;
    }

  struct xbases xbases;
  symbol *tested = NULL;
  int pushed = mc6800_pushLiveAccs (ic, MC6800MASK_A);

  if (IS_AOP_WITH_A (left))
    mc6800_useReg (mc6800_reg_a);
  mc6800_setupXBases (&xbases, left, right, NULL);

  for (int offset = 0; offset < size; ++offset)
    {
      if (right->type == AOP_LIT && mc6800_aopIsLitVal (right, offset, 1, 0))
        continue;

      if (right->type == AOP_LIT && mc6800_aopIsLitVal (right, offset, 1, 0xff)
          && offset < left->size && !IS_AOP_X (left))
        {
          mc6800_switchXToAop (&xbases, left);
          mc6800_rmwWithAop ("tst", left, offset);
        }
      else if (IS_AOP_D (left) && offset == 0)
        {
          mc6800_switchXToAop (&xbases, right);
          mc6800_accopWithAop ("bit", mc6800_reg_b, right, offset);
        }
      else
        {
          mc6800_switchXToAop (&xbases, left);
          mc6800_loadRegFromAop (mc6800_reg_a, left, offset);
          mc6800_switchXToAop (&xbases, right);
          mc6800_accopWithAop ("bit", mc6800_reg_a, right, offset);
          mc6800_freeReg (mc6800_reg_a);
        }

      if (offset + 1 < size)
        {
          if (!tested && !mc6800_regallocDryRun ())
            tested = newiTempLabel (NULL);
          mc6800_emitBranch ("bne", tested);
        }
    }

  mc6800_freeXBases (&xbases);
  if (tested)
    {
      mc6800_emitLabel (tested);
      mc6800_dirtyReg (mc6800_reg_x, false);
    }

  mc6800_pullAccs (pushed);
  mc6800_genIfxJump (ifx, "a");
}

static void
genAndToAop (asmop *left, asmop *right, asmop *result, iCode *ic)
{
  reg_info *acc;
  struct xbases xbases;
  int size = result->size;

  {
    int candidates = MC6800MASK_D & ~(left->regmask | right->regmask);

    if (candidates)
      acc = mc6800_chooseAcc (ic, candidates);
    else
      {
        acc = IS_AOP_WITH_B (right) ? mc6800_reg_a : mc6800_reg_b;
        if (left->regmask & acc->mask)
          mc6800_useReg (acc);
      }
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

      if (result->type == AOP_REG && !IS_AOP_X (result)
          && !(right->regmask & result->regmask))
        reg = result->aopu.aop_reg[offset];
      else if (left->type == AOP_REG && !IS_AOP_X (left)
               && mc6800_regDead (left->aopu.aop_reg[offset]->rIdx, ic))
        reg = left->aopu.aop_reg[offset];

      mc6800_switchXToAop (&xbases, left);
      mc6800_loadRegFromAop (reg, left, offset);

      if (!mc6800_aopIsLitVal (right, offset, 1, 0xff))
        {
          mc6800_switchXToAop (&xbases, right);
          mc6800_accopWithAop ("and", reg, right, offset);
          mc6800_dirtyReg (reg, false);
        }

      mc6800_switchXToAop (&xbases, result);
      mc6800_storeRegToAop (reg, result, offset);
      if (!(result->regmask & reg->mask))
        mc6800_freeReg (reg);
    }

  mc6800_freeXBases (&xbases);
  mc6800_pullAccs (pushed);
}

void
mc6800_genAnd (iCode * ic, iCode * ifx)
{
  operand *left, *right, *result;

  D (emitcode (";     genAnd", ""));

  mc6800_aopOp ((left = IC_LEFT (ic)), ic, false);
  mc6800_aopOp ((right = IC_RIGHT (ic)), ic, false);
  mc6800_aopOp ((result = IC_RESULT (ic)), ic, true);

  if (IS_AOP_X (AOP (result)) && (AOP_TYPE (left) == AOP_SOF || AOP_TYPE (right) == AOP_SOF))
    {
      mc6800_unimplemented (__FILE__, __LINE__);
      goto release;
    }

#ifdef DEBUG_TYPE
  DD (emitcode ("", "; Type res[%d] = l[%d]&r[%d]", AOP_TYPE (result), AOP_TYPE (left), AOP_TYPE (right)));
  DD (emitcode ("", "; Size res[%d] = l[%d]&r[%d]", AOP_SIZE (result), AOP_SIZE (left), AOP_SIZE (right)));
#endif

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

  if (AOP_TYPE (result) == AOP_CRY)
    genAndIfx (AOP (left), AOP (right), ic, ifx);
  else
    genAndToAop (AOP (left), AOP (right), AOP (result), ic);

release:
  mc6800_freeAsmop (left, NULL, ic, true);
  mc6800_freeAsmop (right, NULL, ic, true);
  mc6800_freeAsmop (result, NULL, ic, true);
}

static bool
genOrLitIfx (asmop *left, asmop *right, iCode *ic, iCode *ifx)
{
  if (right->type != AOP_LIT || !ullFromVal (right->aopu.aop_lit))
    return false;
  if (left->op && isOperandVolatile (left->op, false))
    return false;

  if (IC_TRUE (ifx))
    mc6800_emitBranch ("jmp", IC_TRUE (ifx));
  ifx->generated = 1;
  return true;
}

static void
genOrIfx (asmop *left, asmop *right, iCode *ic, iCode *ifx)
{
  if (ifx && genOrLitIfx (left, right, ic, ifx))
    return;

  int size = max (left->size, right->size);
  struct xbases xbases;
  symbol *tested = NULL;
  int pushed = mc6800_pushLiveAccs (ic, IS_AOP_D (left) ? MC6800MASK_D : MC6800MASK_A);

  if (IS_AOP_WITH_A (left))
    mc6800_useReg (mc6800_reg_a);
  if (IS_AOP_D (left))
    mc6800_useReg (mc6800_reg_b);
  mc6800_setupXBases (&xbases, left, right, NULL);

  for (int offset = 0; offset < size; ++offset)
    {
      if (right->type == AOP_LIT && mc6800_aopIsLitVal (right, offset, 1, 0) && !IS_AOP_X (left))
        {
          mc6800_switchXToAop (&xbases, left);
          mc6800_rmwWithAop ("tst", left, offset);
        }
      else if (IS_AOP_D (left) && offset == 0)
        {
          mc6800_switchXToAop (&xbases, right);
          mc6800_accopWithAop ("ora", mc6800_reg_b, right, offset);
          mc6800_dirtyReg (mc6800_reg_b, false);
        }
      else
        {
          mc6800_switchXToAop (&xbases, left);
          mc6800_loadRegFromAop (mc6800_reg_a, left, offset);
          mc6800_switchXToAop (&xbases, right);
          mc6800_accopWithAop ("ora", mc6800_reg_a, right, offset);
          mc6800_freeReg (mc6800_reg_a);
        }

      if (offset + 1 < size)
        {
          if (!tested && !mc6800_regallocDryRun ())
            tested = newiTempLabel (NULL);
          mc6800_emitBranch ("bne", tested);
        }
    }

  mc6800_freeXBases (&xbases);
  if (tested)
    {
      mc6800_emitLabel (tested);
      mc6800_dirtyReg (mc6800_reg_x, false);
    }

  mc6800_pullAccs (pushed);
  if (ifx)
    mc6800_genIfxJump (ifx, "a");
}

static void
genOrToAop (asmop *left, asmop *right, asmop *result, iCode *ic)
{
  reg_info *acc;
  struct xbases xbases;
  int size = result->size;

  {
    int candidates = MC6800MASK_D & ~(left->regmask | right->regmask);

    if (candidates)
      acc = mc6800_chooseAcc (ic, candidates);
    else
      {
        acc = IS_AOP_WITH_B (right) ? mc6800_reg_a : mc6800_reg_b;
        if (left->regmask & acc->mask)
          mc6800_useReg (acc);
      }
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

      if (result->type == AOP_REG && !IS_AOP_X (result)
          && !(right->regmask & result->regmask))
        reg = result->aopu.aop_reg[offset];
      else if (left->type == AOP_REG && !IS_AOP_X (left)
               && mc6800_regDead (left->aopu.aop_reg[offset]->rIdx, ic))
        reg = left->aopu.aop_reg[offset];

      mc6800_switchXToAop (&xbases, left);
      mc6800_loadRegFromAop (reg, left, offset);

      if (!mc6800_aopIsLitVal (right, offset, 1, 0x00))
        {
          mc6800_switchXToAop (&xbases, right);
          mc6800_accopWithAop ("ora", reg, right, offset);
          mc6800_dirtyReg (reg, false);
        }

      mc6800_switchXToAop (&xbases, result);
      mc6800_storeRegToAop (reg, result, offset);
      if (!(result->regmask & reg->mask))
        mc6800_freeReg (reg);
    }

  mc6800_freeXBases (&xbases);
  mc6800_pullAccs (pushed);
}

void
mc6800_genOr (iCode * ic, iCode * ifx)
{
  operand *left, *right, *result;

  D (emitcode (";     genOr", ""));

  mc6800_aopOp ((left = IC_LEFT (ic)), ic, false);
  mc6800_aopOp ((right = IC_RIGHT (ic)), ic, false);
  mc6800_aopOp ((result = IC_RESULT (ic)), ic, true);

  if (IS_AOP_X (AOP (result)) && (AOP_TYPE (left) == AOP_SOF || AOP_TYPE (right) == AOP_SOF))
    {
      mc6800_unimplemented (__FILE__, __LINE__);
      goto release;
    }

#ifdef DEBUG_TYPE
  DD (emitcode ("", "; Type res[%d] = l[%d]|r[%d]", AOP_TYPE (result), AOP_TYPE (left), AOP_TYPE (right)));
  DD (emitcode ("", "; Size res[%d] = l[%d]|r[%d]", AOP_SIZE (result), AOP_SIZE (left), AOP_SIZE (right)));
#endif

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

  if (AOP_TYPE (result) == AOP_CRY)
    genOrIfx (AOP (left), AOP (right), ic, ifx);
  else
    genOrToAop (AOP (left), AOP (right), AOP (result), ic);

release:
  mc6800_freeAsmop (left, NULL, ic, true);
  mc6800_freeAsmop (right, NULL, ic, true);
  mc6800_freeAsmop (result, NULL, ic, true);
}

static bool
genXorMemLitIfx (asmop *left, asmop *right, iCode *ic, iCode *ifx)
{
  if (left->type != AOP_DIR && left->type != AOP_EXT)
    return false;
  if (right->type != AOP_LIT || right->size > left->size)
    return false;
  if (!mc6800_regDead (A_IDX, ic) && !mc6800_regDead (B_IDX, ic))
    return false;

  reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_D);
  value *mask = right->aopu.aop_lit;
  int size = left->size;

  bool dryRun = mc6800_regallocDryRun ();
  symbol *ifTrue = dryRun ? NULL : newiTempLabel (NULL);
  ifx->generated = 1;

  for (int offset = 0; offset < size; ++offset)
    {
      unsigned char byte = byteOfVal (mask, offset);

      mc6800_loadRegFromAop (acc, left, offset);
      if (byte == 0xff)
        mc6800_emitOpWithAcc ("com", acc, MODE_INH, "");
      else if (byte != 0)
        mc6800_emitOpWithAcc ("eor", acc, MODE_IMM, "#0x%02x", (unsigned) byte);

      if (offset + 1 == size && IC_TRUE (ifx))
        {
          symbol *next = dryRun ? NULL : newiTempLabel (NULL);

          mc6800_emitBranch ("beq", next);
          if (!dryRun)
            mc6800_emitLabel (ifTrue);
          mc6800_emitBranch ("jmp", IC_TRUE (ifx));
          if (!dryRun)
            mc6800_emitLabel (next);
          mc6800_dirtyReg (acc, false);
          return true;
        }

      mc6800_emitBranch ("bne", ifTrue);
    }

  if (IC_FALSE (ifx))
    mc6800_emitBranch ("jmp", IC_FALSE (ifx));
  if (ifTrue)
    mc6800_emitLabel (ifTrue);
  mc6800_dirtyReg (acc, false);
  return true;
}

static void
genXorIfx (asmop *left, asmop *right, iCode *ic, iCode *ifx)
{
  if (ifx && genXorMemLitIfx (left, right, ic, ifx))
    return;

  int size = max (left->size, right->size);
  struct xbases xbases;
  symbol *tested = NULL;
  int pushed = mc6800_pushLiveAccs (ic, IS_AOP_D (left) ? MC6800MASK_D : MC6800MASK_A);

  if (IS_AOP_WITH_A (left))
    mc6800_useReg (mc6800_reg_a);
  if (IS_AOP_D (left))
    mc6800_useReg (mc6800_reg_b);
  mc6800_setupXBases (&xbases, left, right, NULL);

  if (!mc6800_regallocDryRun ())
    tested = newiTempLabel (NULL);
  for (int offset = 0; offset < size; ++offset)
    {
      if (IS_AOP_D (left) && offset == 0)
        {
          if (right->type == AOP_LIT && mc6800_aopIsLitVal (right, offset, 1, 0))
            {
              mc6800_emitOp ("tstb", MODE_INH, "");
            }
          else
            {
              mc6800_switchXToAop (&xbases, right);
              mc6800_accopWithAop ("eor", mc6800_reg_b, right, offset);
              mc6800_dirtyReg (mc6800_reg_b, false);
            }
        }
      else
        {
          mc6800_switchXToAop (&xbases, left);
          mc6800_loadRegFromAop (mc6800_reg_a, left, offset);
          if (right->type == AOP_LIT && mc6800_aopIsLitVal (right, offset, 1, 0))
            {
              mc6800_emitOp ("tsta", MODE_INH, "");
            }
          else
            {
              mc6800_switchXToAop (&xbases, right);
              mc6800_accopWithAop ("eor", mc6800_reg_a, right, offset);
            }

          mc6800_freeReg (mc6800_reg_a);
        }

      if (offset + 1 < size)
        mc6800_emitBranch ("bne", tested);
    }

  mc6800_freeXBases (&xbases);
  if (tested)
    mc6800_emitLabel (tested);
  if (size > 1)
    mc6800_dirtyReg (mc6800_reg_x, false);
  mc6800_pullAccs (pushed);
  if (ifx)
    mc6800_genIfxJump (ifx, "a");
}

static void
genXorToAop (asmop *left, asmop *right, asmop *result, iCode *ic)
{
  reg_info *acc;
  struct xbases xbases;
  int size = result->size;

  {
    int candidates = MC6800MASK_D & ~(left->regmask | right->regmask);

    if (candidates)
      acc = mc6800_chooseAcc (ic, candidates);
    else
      {
        acc = IS_AOP_WITH_B (right) ? mc6800_reg_a : mc6800_reg_b;
        if (left->regmask & acc->mask)
          mc6800_useReg (acc);
      }
  }
  int pushed = mc6800_pushLiveAccs (ic, acc->mask);
  mc6800_setupXBases (&xbases, left, right, result);

  for (int offset = 0; offset < size; ++offset)
    {
      if (mc6800_aopIsLitVal (right, offset, 1, 0x00)
          && mc6800_sameRegs (left, result))
        continue;

      reg_info *reg = acc;

      if (result->type == AOP_REG && !IS_AOP_X (result)
          && !(right->regmask & result->regmask))
        reg = result->aopu.aop_reg[offset];
      else if (left->type == AOP_REG && !IS_AOP_X (left)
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
          mc6800_dirtyReg (reg, false);
        }

      mc6800_switchXToAop (&xbases, result);
      mc6800_storeRegToAop (reg, result, offset);
      if (!(result->regmask & reg->mask))
        mc6800_freeReg (reg);
    }

  mc6800_freeXBases (&xbases);
  mc6800_pullAccs (pushed);
}

void
mc6800_genXor (iCode * ic, iCode * ifx)
{
  operand *left, *right, *result;

  D (emitcode (";     genXor", ""));

  mc6800_aopOp ((left = IC_LEFT (ic)), ic, false);
  mc6800_aopOp ((right = IC_RIGHT (ic)), ic, false);
  mc6800_aopOp ((result = IC_RESULT (ic)), ic, true);

  if (IS_AOP_X (AOP (result)) && (AOP_TYPE (left) == AOP_SOF || AOP_TYPE (right) == AOP_SOF))
    {
      mc6800_unimplemented (__FILE__, __LINE__);
      goto release;
    }

#ifdef DEBUG_TYPE
  DD (emitcode ("", "; Type res[%d] = l[%d]^r[%d]", AOP_TYPE (result), AOP_TYPE (left), AOP_TYPE (right)));
  DD (emitcode ("", "; Size res[%d] = l[%d]^r[%d]", AOP_SIZE (result), AOP_SIZE (left), AOP_SIZE (right)));
#endif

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

  if (AOP_TYPE (result) == AOP_CRY)
    genXorIfx (AOP (left), AOP (right), ic, ifx);
  else
    genXorToAop (AOP (left), AOP (right), AOP (result), ic);

release:
  mc6800_freeAsmop (left, NULL, ic, true);
  mc6800_freeAsmop (right, NULL, ic, true);
  mc6800_freeAsmop (result, NULL, ic, true);
}

/*-------------------------------------------------------------------------
  gen-cmp.c - MC6800 comparisons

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
/* exchangedCmp : returns the opcode need if the two operands are  */
/*                exchanged in a comparison                        */
/*-----------------------------------------------------------------*/
static int
exchangedCmp (int opcode)
{
  switch (opcode)
    {
    case '<':
      return '>';
    case '>':
      return '<';
    case LE_OP:
      return GE_OP;
    case GE_OP:
      return LE_OP;
    case NE_OP:
      return NE_OP;
    case EQ_OP:
      return EQ_OP;
    default:
      werror (E_INTERNAL_ERROR, __FILE__, __LINE__, "opcode not a comparison");
    }
  return EQ_OP;                 /* shouldn't happen, but need to return something */
}

/*------------------------------------------------------------------*/
/* negatedCmp : returns the equivalent opcode for when a comparison */
/*              if not true                                         */
/*------------------------------------------------------------------*/
static int
negatedCmp (int opcode)
{
  switch (opcode)
    {
    case '<':
      return GE_OP;
    case '>':
      return LE_OP;
    case LE_OP:
      return '>';
    case GE_OP:
      return '<';
    case NE_OP:
      return EQ_OP;
    case EQ_OP:
      return NE_OP;
    default:
      werror (E_INTERNAL_ERROR, __FILE__, __LINE__, "opcode not a comparison");
    }
  return EQ_OP;                 /* shouldn't happen, but need to return something */
}

/*------------------------------------------------------------------*/
/* branchInstCmp : returns the conditional branch instruction that  */
/*                 will branch if the comparison is true            */
/*------------------------------------------------------------------*/
static char *
branchInstCmp (int opcode, int sign)
{
  switch (opcode)
    {
    case '<':
      if (sign)
        return "blt";
      else
        return "bcs";           /* same as blo */
    case '>':
      if (sign)
        return "bgt";
      else
        return "bhi";
    case LE_OP:
      if (sign)
        return "ble";
      else
        return "bls";
    case GE_OP:
      if (sign)
        return "bge";
      else
        return "bcc";           /* same as bhs */
    case NE_OP:
      return "bne";
    case EQ_OP:
      return "beq";
    default:
      werror (E_INTERNAL_ERROR, __FILE__, __LINE__, "opcode not a comparison");
    }
  return "brn";
}


// Jump if the comparison is true.
static void
genCmpJump (int opcode, int sign, symbol *target)
{
  bool dryRun = mc6800_regallocDryRun ();
  symbol *next = dryRun ? NULL : newiTempLabel (NULL);

  mc6800_emitBranch (branchInstCmp (negatedCmp (opcode), sign), next);
  mc6800_emitBranch ("jmp", target);
  if (!dryRun)
    mc6800_emitLabel (next);
}

// Load the comparison result into A or B.
static void
genCmpValue (int opcode, int sign, reg_info *acc)
{
  if (!sign && opcode == '<')
    {
      // CLR would clear C.
      mc6800_emitOpWithAcc ("lda", acc, MODE_IMM, "#0x00");
      mc6800_emitOpWithAcc ("rol", acc, MODE_INH, "");
    }
  else if (!sign && opcode == GE_OP)
    {
      mc6800_emitOpWithAcc ("lda", acc, MODE_IMM, "#0x01");
      mc6800_emitOpWithAcc ("sbc", acc, MODE_IMM, "#0x00");
    }
  else
    {
      bool dryRun = mc6800_regallocDryRun ();
      symbol *if_true = dryRun ? NULL : newiTempLabel (NULL);
      symbol *end = dryRun ? NULL : newiTempLabel (NULL);

      mc6800_emitBranch (branchInstCmp (opcode, sign), if_true);
      mc6800_loadRegFromConst (acc, 0);
      mc6800_emitBranch ("bra", end);
      if (!dryRun)
        mc6800_emitLabel (if_true);
      mc6800_loadRegFromConst (acc, 1);
      if (!dryRun)
        mc6800_emitLabel (end);
    }
}

// Compare addresses on the stack.
static void
genCmpSTL (iCode *ic, asmop *left, asmop *right, int opcode, symbol *target)
{
  asmop *result = AOP (IC_RESULT (ic));
  reg_info *acc = mc6800_reg_b;
  int pushedaccs;

  // Two stack addresses have the same base.
  if (left->type == AOP_STL && right->type == AOP_STL)
    {
      int l = left->aopu.aop_stk;
      int r = right->aopu.aop_stk;
      bool cond;

      switch (opcode)
        {
        case '<':
          cond = l < r;
          break;
        case '>':
          cond = l > r;
          break;
        case LE_OP:
          cond = l <= r;
          break;
        default:
          wassert (opcode == GE_OP);
          cond = l >= r;
        }
      if (target)
        {
          if (cond)
            mc6800_emitBranch ("jmp", target);
        }
      else
        {
          if (!IS_AOP_B (result))
            acc = mc6800_chooseAcc (ic, MC6800MASK_D);
          pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
          mc6800_loadRegFromConst (acc, cond);
          mc6800_setupXForAop (result);
          mc6800_storeRegToAop (acc, result, 0);
          mc6800_pullAccs (pushedaccs);
        }
      return;
    }

  if (left->type == AOP_STL)
    {
      asmop *temp = left;
      left = right;
      right = temp;
      opcode = exchangedCmp (opcode);
    }

  // Compute the offset after pushing A and B.
  pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_D);
  unsigned int limit = 1 + mc6800_stackOffset () + right->aopu.aop_stk;
  if (opcode == '>')
    {
      limit++;
      opcode = GE_OP;
    }
  else if (opcode == LE_OP)
    {
      limit++;
      opcode = '<';
    }

  // Compare p - SP with the offset.
  if (!IS_AOP_D (left))
    {
      mc6800_setupXForAop (left);
      mc6800_loadRegFromAop (mc6800_reg_d, left, 0);
    }
  asmop *tmp = mc6800_allocTempAop (2);
  mc6800_emitOpw_o ("sts", tmp, 0);
  mc6800_accopwWithAop ("sub", "sbc", tmp);
  mc6800_freeTempAop (tmp);

  if (limit)
    {
      bool dryRun = mc6800_regallocDryRun ();
      symbol *done = dryRun ? NULL : newiTempLabel (NULL);

      // A borrow already implies p < SP + limit.
      mc6800_emitBranch ("bcs", done);
      if (!(limit & 0xff))
        mc6800_emitOp ("cmpa", MODE_IMM, "#0x%02x", limit >> 8);
      else
        {
          mc6800_emitOp ("subb", MODE_IMM, "#0x%02x", limit & 0xff);
          mc6800_emitOp ("sbca", MODE_IMM, "#0x%02x", limit >> 8);
        }
      if (!dryRun)
        mc6800_emitLabel (done);
    }

  if (target)
    {
      mc6800_pullAccs (pushedaccs);
      genCmpJump (opcode, false, target);
    }
  else
    {
      genCmpValue (opcode, false, acc);
      mc6800_setupXForAop (result);
      mc6800_storeRegToAop (acc, result, 0);
      mc6800_pullAccs (pushedaccs);
    }
}

// Compare A or B without changing either register.
static void
genCmpAcc (iCode *ic, asmop *left, asmop *right, int opcode, int sign, symbol *target)
{
  asmop *result = AOP (IC_RESULT (ic));
  int pushedaccs = 0;

  // Put the accumulator on the left. Prefer A for CBA.
  if ((IS_AOP_A (right) || IS_AOP_B (right)) && !IS_AOP_A (left))
    {
      asmop *temp = left;
      left = right;
      right = temp;
      opcode = exchangedCmp (opcode);
    }
  reg_info *reg = left->aopu.aop_reg[0];
  reg_info *acc = reg;
  if (!target)
    {
      if (IS_AOP_B (result))
        acc = mc6800_reg_b;
      else if (IS_AOP_A (result))
        acc = mc6800_reg_a;
      else
        acc = mc6800_chooseAcc (ic, MC6800MASK_D);
      pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
    }

  mc6800_setupXForAop (right);
  // Compare with the next value to get the result in C.
  if (!target && !sign && (opcode == '>' || opcode == LE_OP) &&
      right->type == AOP_LIT && !mc6800_aopIsLitVal (right, 0, 1, 0xff))
    {
      unsigned int limit = byteOfVal (right->aopu.aop_lit, 0) + 1;
      mc6800_emitOpWithAcc ("cmp", reg, MODE_IMM, "#0x%02x", limit);
      if (opcode == '>')
        opcode = GE_OP;
      else
        opcode = '<';
    }
  else
    mc6800_accopWithAop ("cmp", reg, right, 0);

  if (target)
    genCmpJump (opcode, sign, target);
  else
    {
      genCmpValue (opcode, sign, acc);
      mc6800_setupXForAop (result);
      mc6800_storeRegToAop (acc, result, 0);
      mc6800_pullAccs (pushedaccs);
    }
}

// Compare D (A high, B low).
static void
genCmpD (iCode *ic, asmop *left, asmop *right, int opcode, int sign, symbol *target)
{
  asmop *result = AOP (IC_RESULT (ic));
  bool dryRun = mc6800_regallocDryRun ();
  reg_info *acc = mc6800_reg_b;
  int pushedaccs = 0;

  // Put D on the left.
  if (!IS_AOP_D (left))
    {
      right = left;
      opcode = exchangedCmp (opcode);
    }
  if (!target)
    {
      if (IS_AOP_A (result))
        acc = mc6800_reg_a;
      pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
    }

  mc6800_setupXForAop (right);

  // Compare the high byte only.
  if (right->type == AOP_LIT && (opcode == '<' || opcode == GE_OP) &&
      mc6800_aopIsLitVal (right, 0, 1, 0))
    {
      if (sign && mc6800_aopIsLitVal (right, 1, 1, 0))
        mc6800_emitOp ("tsta", MODE_INH, "");
      else
        mc6800_accopWithAop ("cmp", mc6800_reg_a, right, 1);
    }
  else if (right->type == AOP_LIT && (opcode == '>' || opcode == LE_OP) &&
           mc6800_aopIsLitVal (right, 0, 1, 0xff))
    {
      unsigned int high = byteOfVal (right->aopu.aop_lit, 1);
      if (!target && !sign && high != 0xff)
        {
          mc6800_emitOp ("cmpa", MODE_IMM, "#0x%02x", high + 1);
          if (opcode == '>')
            opcode = GE_OP;
          else
            opcode = '<';
        }
      else
        mc6800_accopWithAop ("cmp", mc6800_reg_a, right, 1);
    }

  // Preserve D. For unsigned comparisons either CMP supplies C and Z.
  else if (!mc6800_regDead (D_IDX, ic) && !sign)
    {
      symbol *done = dryRun ? NULL : newiTempLabel (NULL);

      mc6800_accopWithAop ("cmp", mc6800_reg_a, right, 1);
      mc6800_emitBranch ("bne", done);
      mc6800_accopWithAop ("cmp", mc6800_reg_b, right, 0);
      if (!dryRun)
        mc6800_emitLabel (done);
    }

  // Preserve D. Compare the high bytes as signed and the low bytes as unsigned.
  else if (!mc6800_regDead (D_IDX, ic))
    {
      symbol *if_true = dryRun ? NULL : newiTempLabel (NULL);
      symbol *if_false = dryRun ? NULL : newiTempLabel (NULL);

      mc6800_accopWithAop ("cmp", mc6800_reg_a, right, 1);
      if (opcode == '<' || opcode == LE_OP)
        mc6800_emitBranch ("blt", if_true);
      else
        mc6800_emitBranch ("bgt", if_true);
      mc6800_emitBranch ("bne", if_false);
      mc6800_accopWithAop ("cmp", mc6800_reg_b, right, 0);
      mc6800_emitBranch (branchInstCmp (negatedCmp (opcode), false), if_false);
      if (!dryRun)
        mc6800_emitLabel (if_true);
      if (target)
        {
          mc6800_emitBranch ("jmp", target);
          if (!dryRun)
            mc6800_emitLabel (if_false);
        }
      else
        {
          symbol *end = dryRun ? NULL : newiTempLabel (NULL);
          mc6800_loadRegFromConst (acc, 1);
          mc6800_emitBranch ("bra", end);
          if (!dryRun)
            mc6800_emitLabel (if_false);
          mc6800_loadRegFromConst (acc, 0);
          if (!dryRun)
            mc6800_emitLabel (end);
        }
      goto release;
    }

  // D is dead. Subtract an extra one for > and <= to avoid testing Z.
  else if (opcode == '<' || opcode == GE_OP)
    mc6800_accopwWithAop ("sub", "sbc", right);
  else
    {
      mc6800_emitOp ("sec", MODE_INH, "");
      mc6800_accopwWithAop ("sbc", "sbc", right);
      if (opcode == '>')
        opcode = GE_OP;
      else
        opcode = '<';
    }

  if (target)
    genCmpJump (opcode, sign, target);
  else
    genCmpValue (opcode, sign, acc);

release:
  if (!target)
    {
      mc6800_setupXForAop (result);
      mc6800_storeRegToAop (acc, result, 0);
      mc6800_pullAccs (pushedaccs);
    }
}

// CPX sets N and V from the high bytes, Z from both bytes and leaves C alone.
static bool
genCmpX (iCode *ic, asmop *left, asmop *right, int opcode, int sign, symbol *target)
{
  asmop *result = AOP (IC_RESULT (ic));

  if (IS_AOP_X (right))
    {
      right = left;
      opcode = exchangedCmp (opcode);
    }

  if (right->type != AOP_LIT)
    return false;

  if (sign && (opcode == '<' || opcode == GE_OP) && mc6800_aopIsLitVal (right, 0, 1, 0))
    mc6800_emitOpw_o ("cpx", right, 0);
  else if (!sign && (opcode == '<' || opcode == GE_OP) && mc6800_aopIsLitVal (right, 0, 2, 1))
    {
      mc6800_emitOp ("cpx", MODE_IMM, "#0");
      if (opcode == '<')
        opcode = EQ_OP;
      else
        opcode = NE_OP;
    }
  else
    return false;

  if (mc6800_regDead (X_IDX, ic))
    mc6800_reg_x->isFree = true;
  if (target)
    genCmpJump (opcode, sign, target);
  else
    {
      reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_D);
      if (IS_AOP_B (result))
        acc = mc6800_reg_b;
      int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
      genCmpValue (opcode, sign, acc);
      mc6800_setupXForAop (result);
      mc6800_storeRegToAop (acc, result, 0);
      mc6800_pullAccs (pushedaccs);
    }
  return true;
}

// Relational operators.
void
mc6800_genCmp (iCode *ic, iCode *ifx)
{
  int opcode = ic->op;
  int sign = 0;
  symbol *target = NULL;
  asmop *tmp = NULL;
  struct xbases xbases;

  D (emitcode (";     genCmp", "(%s)", getTableEntry (opcode)->printName));

  mc6800_aopOp (IC_LEFT (ic), ic, false);
  mc6800_aopOp (IC_RIGHT (ic), ic, false);
  mc6800_aopOp (IC_RESULT (ic), ic, true);
  asmop *left = AOP (IC_LEFT (ic));
  asmop *right = AOP (IC_RIGHT (ic));
  asmop *result = AOP (IC_RESULT (ic));

  wassert (left->size == right->size);
  wassert (!(left->regmask & right->regmask));
  wassert (left->type != AOP_XPTR && right->type != AOP_XPTR);
  if (IS_AOP_D (left) || IS_AOP_D (right))
    wassert (mc6800_regDead (A_IDX, ic) == mc6800_regDead (B_IDX, ic));

  if (IS_SPEC (operandType (IC_LEFT (ic))) && IS_SPEC (operandType (IC_RIGHT (ic))))
    sign = !(SPEC_USIGN (getSpec (operandType (IC_LEFT (ic)))) | SPEC_USIGN (getSpec (operandType (IC_RIGHT (ic)))));

  // Jump to target when the comparison is true.
  if (ifx)
    {
      if (IC_TRUE (ifx))
        target = IC_TRUE (ifx);
      else
        {
          opcode = negatedCmp (opcode);
          target = IC_FALSE (ifx);
        }
    }

  // Try special cases.
  if (IS_AOP_X (left) || IS_AOP_X (right))
    {
      if (genCmpX (ic, left, right, opcode, sign, target))
        goto releaseAsmop;

      // Save X once for both bytes.
      tmp = mc6800_allocTempAop (2);
      mc6800_storeRegToAop (mc6800_reg_x, tmp, 0);
      if (IS_AOP_X (left))
        left = tmp;
      else
        right = tmp;
      if (mc6800_regDead (X_IDX, ic))
        mc6800_reg_x->isFree = true;
    }

  if (left->type == AOP_STL || right->type == AOP_STL)
    {
      genCmpSTL (ic, left, right, opcode, target);
      goto releaseAsmop;
    }

  if (left->regmask || right->regmask)
    {
      if (left->size == 1)
        genCmpAcc (ic, left, right, opcode, sign, target);
      else
        genCmpD (ic, left, right, opcode, sign, target);
      goto releaseAsmop;
    }

  // Common case.

  // Exchange operands to avoid testing Z after the last SBC.
  if (opcode == '>' || opcode == LE_OP)
    {
      asmop *temp = left;
      left = right;
      right = temp;
      opcode = exchangedCmp (opcode);
    }

  // Skip low bytes that cannot produce a borrow.
  int size = left->size;
  int offset = 0;
  while (offset < size - 1 &&
         (mc6800_aopIsLitVal (right, offset, 1, 0) || mc6800_aopIsLitVal (left, offset, 1, 0xff)))
    offset++;

  reg_info *reg = mc6800_chooseAcc (ic, MC6800MASK_D);
  reg_info *acc = reg;
  if (!target && IS_AOP_B (result))
    acc = mc6800_reg_b;
  int pushedaccs = mc6800_pushLiveAccs (ic, reg->mask | acc->mask);
  mc6800_setupXBases (&xbases, left, right, result);

  // Compare the first byte.
  mc6800_switchXToAop (&xbases, left);
  mc6800_loadRegFromAop (reg, left, offset);
  mc6800_switchXToAop (&xbases, right);
  mc6800_accopWithAop ("cmp", reg, right, offset);

  // Use LDA even for zero to preserve the borrow.
  for (offset++; offset < size; offset++)
    {
      mc6800_switchXToAop (&xbases, left);
      mc6800_accopWithAop ("lda", reg, left, offset);
      mc6800_switchXToAop (&xbases, right);
      mc6800_accopWithAop ("sbc", reg, right, offset);
    }

  if (target)
    {
      mc6800_pullAccs (pushedaccs);
      genCmpJump (opcode, sign, target);
    }
  else
    {
      genCmpValue (opcode, sign, acc);
      mc6800_switchXToAop (&xbases, result);
      mc6800_storeRegToAop (acc, result, 0);
      mc6800_pullAccs (pushedaccs);
    }
  mc6800_freeXBases (&xbases);

releaseAsmop:
  if (tmp)
    mc6800_freeTempAop (tmp);
  mc6800_freeAsmop (IC_RIGHT (ic), NULL);
  mc6800_freeAsmop (IC_LEFT (ic), NULL);
  mc6800_freeAsmop (IC_RESULT (ic), NULL);
  if (ifx)
    ifx->generated = 1;
}

/*-----------------------------------------------------------------*/
/* genCmpEQorNE - equal or not equal comparison                    */
/*-----------------------------------------------------------------*/
void
mc6800_genCmpEQorNE (iCode * ic, iCode * ifx)
{
  bool dryRun = mc6800_regallocDryRun ();
  operand *left, *right, *result;
  int opcode;
  int size, offset = 0;
  symbol *jlbl = NULL;
  symbol *tlbl_NE = NULL;
  symbol *tlbl_EQ = NULL;
  int pushed_a = 0;
  bool loaded;
  reg_info *acc = mc6800_reg_a;
  struct xbases xbases = {0};

  opcode = ic->op;

  D (emitcode (";     genCmpEQorNE", "(%s)", getTableEntry (opcode)->printName));
  result = IC_RESULT (ic);
  left = IC_LEFT (ic);
  right = IC_RIGHT (ic);

  /* assign the amsops */
  mc6800_aopOp (left, ic, false);
  mc6800_aopOp (right, ic, false);
  mc6800_aopOp (result, ic, true);
  if (IS_AOP_B (AOP (result)))
    acc = mc6800_reg_b;

  /* need register operand on left, prefer literal operand on right */
  if ((AOP_TYPE (right) == AOP_REG) || AOP_TYPE (left) == AOP_LIT)
    {
      operand *temp = left;
      left = right;
      right = temp;
      // opcode = exchangedCmp (opcode);  // EQ_OP and NE_OP are symmetric.
    }

  if (IS_AOP_X (AOP (left)) && IS_AOP_D (AOP (right)))
    {
      operand *temp = left;
      left = right;
      right = temp;
    }
  if (AOP_TYPE (right) == AOP_STL && AOP_TYPE (left) != AOP_STL)
    {
      operand *temp = left;
      left = right;
      right = temp;
    }

  if (ifx)
    {
      if (IC_TRUE (ifx))
        {
          jlbl = IC_TRUE (ifx);
          opcode = negatedCmp (opcode);
        }
      else
        {
          /* false label is present */
          jlbl = IC_FALSE (ifx);
        }
    }
  if (AOP_TYPE (left) == AOP_STL && AOP_TYPE (right) == AOP_STL)
    {
      bool cond = ((AOP (left)->aopu.aop_stk == AOP (right)->aopu.aop_stk) == (ic->op == EQ_OP));

      if (ifx)
        {
          if (IC_TRUE (ifx) ? cond : !cond)
            mc6800_emitBranch ("jmp", jlbl);
          ifx->generated = 1;
        }
      else if (!cond && !IS_AOP_X (AOP (result)))
        {
          for (offset = 0; offset < AOP_SIZE (result); offset++)
            {
              mc6800_setupXForAop (AOP (result));
              mc6800_rmwWithAop ("clr", AOP (result), offset);
            }
        }
      else
        {
          reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_D);
          int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);

          for (offset = 0; offset < AOP_SIZE (result); offset++)
            {
              mc6800_setupXForAop (AOP (result));
              mc6800_storeConstToAop (offset == 0 && cond, AOP (result), offset, acc);
            }
          mc6800_pullAccs (pushedaccs);
        }
      mc6800_freeAsmop (right, NULL);
      mc6800_freeAsmop (left, NULL);
      mc6800_freeAsmop (result, NULL);
      return;
    }
  if (AOP_TYPE (left) == AOP_STL && AOP_SIZE (right) != 2)
    {
      mc6800_unimplemented (__FILE__, __LINE__);
      mc6800_freeAsmop (right, NULL);
      mc6800_freeAsmop (left, NULL);
      mc6800_freeAsmop (result, NULL);
      return;
    }

  size = max (AOP_SIZE (left), AOP_SIZE (right));

  if (AOP_SIZE (left) == 2 &&
    (AOP_TYPE (left) == AOP_DIR || AOP_TYPE (left) == AOP_EXT || IS_AOP_X (AOP (left))) &&
    (mc6800_regDead (X_IDX, ic) || IS_AOP_X (AOP (left))) &&
    ((AOP_TYPE (right) == AOP_LIT && AOP_SIZE (right) <= 2) ||
    (AOP_TYPE (right) == AOP_IMMD && AOP_SIZE (right) <= 2) ||
    (AOP_TYPE (right) == AOP_DIR && AOP_SIZE (right) == 2) ||
    (AOP_TYPE (right) == AOP_EXT && AOP_SIZE (right) == 2)))
    {
      mc6800_setupXForAop (AOP (left));
      mc6800_loadRegFromAop (mc6800_reg_x, AOP (left), 0);
      mc6800_emitOpw_o ("cpx", AOP (right), 0);
      if (mc6800_regDead (X_IDX, ic))
        mc6800_reg_x->isFree = true;
    }
  else if (AOP_TYPE (left) == AOP_STL)
    {
      int k = mc6800_stackOffset () + AOP (left)->aopu.aop_stk;
      int liveaccs = !mc6800_regDead (A_IDX, ic) + !mc6800_regDead (B_IDX, ic);

      if (IS_AOP_D (AOP (right))
          && (!mc6800_regDead (X_IDX, ic) || k < 0
              || mc6800_codeCost (7 + k, 17 + 4 * k, ic) >= mc6800_codeCost (12 + 2 * liveaccs, 19 + 8 * liveaccs, ic)))
        {
          int pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_D);
          symbol *tlbl = (dryRun ? 0 : newiTempLabel (NULL));
          int delta = 1 + mc6800_stackOffset () + AOP (left)->aopu.aop_stk;
          asmop *tmpaop = mc6800_allocTempAop (2);

          mc6800_emitOpw_o ("sts", tmpaop, 0);
          mc6800_accopwWithAop ("sub", "sbc", tmpaop);
          mc6800_emitOp ("cmpb", MODE_IMM, "#%d", delta & 0xff);
          mc6800_emitBranch ("bne", tlbl);
          mc6800_emitOp ("cmpa", MODE_IMM, "#%d", (delta >> 8) & 0xff);
          if (!dryRun)
            mc6800_emitLabel (tlbl);
          mc6800_freeTempAop (tmpaop);
          mc6800_pullAccs (pushedaccs);
        }
      else if (mc6800_regDead (X_IDX, ic))
        {
          asmop *cmpaop = AOP (right);

          if (AOP_TYPE (right) != AOP_DIR && AOP_TYPE (right) != AOP_EXT
              && AOP_TYPE (right) != AOP_IMMD && AOP_TYPE (right) != AOP_LIT)
            {
              cmpaop = mc6800_allocTempAop (2);
              if (IS_AOP_D (AOP (right)))
                mc6800_storeRegToAop (mc6800_reg_d, cmpaop, 0);
              else
                {
                  if (!IS_AOP_X (AOP (right)))
                    {
                      mc6800_setupXForAop (AOP (right));
                      mc6800_loadRegFromAop (mc6800_reg_x, AOP (right), 0);
                    }
                  mc6800_storeRegToAop (mc6800_reg_x, cmpaop, 0);
                }
            }
          mc6800_loadXFromStl (ic, AOP (left));
          mc6800_emitOpw_o ("cpx", cmpaop, 0);
          if (cmpaop != AOP (right))
            mc6800_freeTempAop (cmpaop);
          mc6800_reg_x->isFree = true;
        }
      else
        {
          int pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_D);

          mc6800_loadRegFromAop (mc6800_reg_d, AOP (left), 0);
          if (IS_AOP_X (AOP (right)))
            {
              asmop *tmpaop = mc6800_allocTempAop (2);

              mc6800_storeRegToAop (mc6800_reg_d, tmpaop, 0);
              mc6800_emitOpw_o ("cpx", tmpaop, 0);
              mc6800_freeTempAop (tmpaop);
            }
          else
            {
              symbol *tlbl = (dryRun ? 0 : newiTempLabel (NULL));

              mc6800_setupXForAop (AOP (right));
              mc6800_accopWithAop ("cmp", mc6800_reg_b, AOP (right), 0);
              mc6800_emitBranch ("bne", tlbl);
              mc6800_setupXForAop (AOP (right));
              mc6800_accopWithAop ("cmp", mc6800_reg_a, AOP (right), 1);
              if (!dryRun)
                mc6800_emitLabel (tlbl);
            }
          mc6800_pullAccs (pushedaccs);
        }
    }
  else if (IS_AOP_D (AOP (left)) && IS_AOP_X (AOP (right)))
    {
      asmop *tmpaop = mc6800_allocTempAop (2);
      mc6800_storeRegToAop (mc6800_reg_d, tmpaop, 0);
      mc6800_emitOpw_o ("cpx", tmpaop, 0);
      mc6800_freeTempAop (tmpaop);
    }
  else
    {
      symbol *tlbl_pull = NULL;

      if (!ifx
          || AOP_TYPE (left) != AOP_REG
          || (AOP (left)->regmask & ~MC6800MASK_D))
        pushed_a = mc6800_pushLiveAccs (ic, MC6800MASK_A);
      if (ifx && pushed_a && !dryRun)
        tlbl_pull = newiTempLabel (NULL);
      mc6800_setupXBases (&xbases, AOP (left), AOP (right), ifx ? NULL : AOP (result));
      offset = 0;
      while (size--)
        {
          if (AOP_TYPE (left) == AOP_REG && AOP (left)->aopu.aop_reg[offset]->rIdx == B_IDX)
            {
              if (mc6800_aopIsLitVal (right->aop, offset, 1, 0x00))
                {
                  mc6800_emitOp ("tstb", MODE_INH, "");
                }
              else if (AOP_TYPE (right) == AOP_REG)
                {
                  mc6800_emitOp ("cba", MODE_INH, "");
                }
              else
                {
                  mc6800_switchXToAop (&xbases, AOP (right));
                  mc6800_accopWithAop ("cmp", mc6800_reg_b, AOP (right), offset);
                }
            }
          else
            {
              loaded = false;
              if (!(AOP_TYPE (left) == AOP_REG && AOP (left)->aopu.aop_reg[offset]->rIdx == A_IDX))
                {
                  loaded = true;
                  mc6800_switchXToAop (&xbases, AOP (left));
                  mc6800_loadRegFromAop (mc6800_reg_a, AOP (left), offset);
                }
              if (mc6800_aopIsLitVal (right->aop, offset, 1, 0x00))
                {
                  if (!loaded)
                    mc6800_emitOp ("tsta", MODE_INH, "");
                }
              else if (AOP_TYPE (right) == AOP_REG)
                {
                  mc6800_emitOp ("cba", MODE_INH, "");
                }
              else
                {
                  mc6800_switchXToAop (&xbases, AOP (right));
                  mc6800_accopWithAop ("cmp", mc6800_reg_a, AOP (right), offset);
                }
            }
          if (size)
            {
              if (!tlbl_pull && !tlbl_NE && !dryRun)
                tlbl_NE = newiTempLabel (NULL);
              mc6800_emitBranch ("bne", tlbl_pull ? tlbl_pull : tlbl_NE);
            }
          offset++;
          }
      if (ifx && pushed_a)
        {
          if (!dryRun)
            mc6800_emitLabel (tlbl_pull);
          mc6800_pullAccs (pushed_a);
        }
    }
  mc6800_freeAsmop (right, NULL);
  mc6800_freeAsmop (left, NULL);

  if (ifx)
    {
      mc6800_freeAsmop (result, NULL);

      if (opcode == EQ_OP)
        {
          if (!tlbl_EQ && !dryRun)
            tlbl_EQ = newiTempLabel (NULL);
          mc6800_emitBranch ("beq", tlbl_EQ);
          if (tlbl_NE)
            mc6800_emitLabel (tlbl_NE);
          mc6800_emitBranch ("jmp", jlbl);
          if (!dryRun)
            mc6800_emitLabel (tlbl_EQ);
        }
      else
        {
          if (!tlbl_NE && !dryRun)
            tlbl_NE = newiTempLabel (NULL);
          mc6800_emitBranch ("bne", tlbl_NE);
          mc6800_emitBranch ("jmp", jlbl);
          if (!dryRun)
            mc6800_emitLabel (tlbl_NE);
        }

      /* mark the icode as generated */
      ifx->generated = 1;
    }
  else
    {
      symbol *tlbl = (dryRun ? 0 : newiTempLabel (NULL));

      if (acc == mc6800_reg_a && !pushed_a)
        pushed_a = mc6800_pushLiveAccs (ic, MC6800MASK_A);
      if (opcode == EQ_OP)
        {
          if (!tlbl_EQ && !dryRun)
            tlbl_EQ = newiTempLabel (NULL);
          mc6800_emitBranch ("beq", tlbl_EQ);
          if (tlbl_NE)
            mc6800_emitLabel (tlbl_NE);
          mc6800_loadRegFromConst (acc, 0);
          mc6800_emitBranch ("bra", tlbl);
          if (!dryRun)
            mc6800_emitLabel (tlbl_EQ);
          mc6800_loadRegFromConst (acc, 1);
        }
      else
        {
          if (!tlbl_NE && !dryRun)
            tlbl_NE = newiTempLabel (NULL);
          mc6800_emitBranch ("bne", tlbl_NE);
          mc6800_loadRegFromConst (acc, 0);
          mc6800_emitBranch ("bra", tlbl);
          if (!dryRun)
            mc6800_emitLabel (tlbl_NE);
          mc6800_loadRegFromConst (acc, 1);
        }

      if (!dryRun)
        mc6800_emitLabel (tlbl);
      mc6800_reg_x->aop = NULL;
      mc6800_switchXToAop (&xbases, AOP (result));
      mc6800_storeRegToAop (acc, AOP (result), 0);
      mc6800_pullAccs (pushed_a);
      mc6800_freeAsmop (result, NULL);
    }
  mc6800_freeXBases (&xbases);
}

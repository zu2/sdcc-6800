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


static void
genCmp1 (iCode * ic, iCode * ifx, int opcode, int sign)
{
  bool dryRun = mc6800_regallocDryRun ();
  operand *left = IC_LEFT (ic);
  operand *right = IC_RIGHT (ic);
  reg_info *reg;
  reg_info *acc;
  int pushedaccs;
  struct xbases xbases;

  mc6800_aopOp (left, ic, false);
  mc6800_aopOp (right, ic, false);
  mc6800_aopOp (IC_RESULT (ic), ic, true);

  if ((AOP_TYPE (left) == AOP_LIT && AOP_TYPE (right) != AOP_LIT)
      || (AOP_TYPE (right) == AOP_REG && !IS_AOP_A (AOP (left))))
    {
      operand *temp = left;
      left = right;
      right = temp;
      opcode = exchangedCmp (opcode);
    }

  if (IS_AOP_A (AOP (left)) || IS_AOP_B (AOP (left)))
    reg = AOP (left)->aopu.aop_reg[0];
  else
    reg = mc6800_chooseAcc (ic, MC6800MASK_D & ~AOP (right)->regmask);
  acc = reg;
  if (IS_AOP_B (AOP (IC_RESULT (ic))))
    acc = mc6800_reg_b;
  pushedaccs = mc6800_pushLiveAccs (ic, (reg->mask & ~AOP (left)->regmask) | (ifx ? 0 : acc->mask));
  mc6800_setupXBases (&xbases, AOP (left), AOP (right), NULL);
  if (!IS_AOP_A (AOP (left)) && !IS_AOP_B (AOP (left)))
    {
      mc6800_switchXToAop (&xbases, AOP (left));
      mc6800_loadRegFromAop (reg, AOP (left), 0);
    }
  mc6800_switchXToAop (&xbases, AOP (right));
  if (!ifx && !sign && (opcode == '>' || opcode == LE_OP)
      && AOP_TYPE (right) == AOP_LIT && !mc6800_aopIsLitVal (AOP (right), 0, 1, 0xff))
    {
      unsigned int limit = byteOfVal (AOP (right)->aopu.aop_lit, 0) + 1;

      mc6800_emitOpWithAcc ("cmp", reg, MODE_IMM, "#0x%02x", limit);
      opcode = opcode == '>' ? GE_OP : '<';
    }
  else
    mc6800_accopWithAop ("cmp", reg, AOP (right), 0);
  mc6800_freeXBases (&xbases);
  mc6800_freeAsmop (right, NULL);
  mc6800_freeAsmop (left, NULL);

  if (ifx)
    {
      symbol *tlbl = (dryRun ? 0 : newiTempLabel (NULL));

      mc6800_pullAccs (pushedaccs);
      mc6800_freeAsmop (IC_RESULT (ic), NULL);
      mc6800_emitBranch (branchInstCmp (opcode, sign), tlbl);
      mc6800_emitBranch ("jmp", IC_TRUE (ifx) ? IC_TRUE (ifx) : IC_FALSE (ifx));
      if (!dryRun)
        mc6800_emitLabel (tlbl);

      ifx->generated = 1;
    }
  else
    {
      reg = acc;
      if (!sign && opcode == '<')
        {
          mc6800_emitOpWithAcc ("lda", reg, MODE_IMM, "#0x00");
          mc6800_emitOpWithAcc ("rol", reg, MODE_INH, "");
        }
      else if (!sign && opcode == GE_OP)
        {
          mc6800_emitOpWithAcc ("lda", reg, MODE_IMM, "#0x01");
          mc6800_emitOpWithAcc ("sbc", reg, MODE_IMM, "#0x00");
        }
      else
        {
          symbol *tlbl1 = (dryRun ? 0 : newiTempLabel (NULL));
          symbol *tlbl2 = (dryRun ? 0 : newiTempLabel (NULL));

          mc6800_emitBranch (branchInstCmp (opcode, sign), tlbl1);
          mc6800_loadRegFromConst (reg, 0);
          mc6800_emitBranch ("bra", tlbl2);
          if (!dryRun)
            mc6800_emitLabel (tlbl1);
          mc6800_loadRegFromConst (reg, 1);
          if (!dryRun)
            mc6800_emitLabel (tlbl2);
        }
      mc6800_setupXForAop (AOP (IC_RESULT (ic)));
      mc6800_storeRegToAop (reg, AOP (IC_RESULT (ic)), 0);
      mc6800_pullAccs (pushedaccs);
      mc6800_freeAsmop (IC_RESULT (ic), NULL);
    }
}

/* For < and >=, a zero low byte cannot produce a borrow. */
static void
genCmp2Literal (unsigned int limit, int sign)
{
  if ((limit & 0xffu) == 0)
    {
      if (sign && limit == 0)
        mc6800_emitOp ("tsta", MODE_INH, "");
      else
        mc6800_emitOp ("cmpa", MODE_IMM, "#0x%02x", limit >> 8);
      return;
    }
  mc6800_emitOp ("subb", MODE_IMM, "#0x%02x", limit & 0xffu);
  mc6800_emitOp ("sbca", MODE_IMM, "#0x%02x", limit >> 8);
}

static void
cmp2StackAddr (operand *left, unsigned int limit)
{
  bool dryRun = mc6800_regallocDryRun ();
  if (!IS_AOP_D (AOP (left)))
    {
      mc6800_setupXForAop (AOP (left));
      mc6800_loadRegFromAop (mc6800_reg_d, AOP (left), 0);
    }

  asmop *tmpaop = mc6800_allocTempAop (2);
  mc6800_emitOpw_o ("sts", tmpaop, 0);
  mc6800_accopwWithAop ("sub", "sbc", tmpaop);
  mc6800_freeTempAop (tmpaop);

  /* A borrow from p - SP also means p < SP + limit. */
  if (limit)
    {
      symbol *done = dryRun ? NULL : newiTempLabel (NULL);

      mc6800_emitBranch ("bcs", done);
      genCmp2Literal (limit, false);
      if (!dryRun)
        mc6800_emitLabel (done);
    }

}

static bool
cmpStlOffsets (operand *left, operand *right, int opcode)
{
  int l = AOP (left)->aopu.aop_stk;
  int r = AOP (right)->aopu.aop_stk;

  switch (opcode)
    {
    case '<':
      return l < r;
    case '>':
      return l > r;
    case LE_OP:
      return l <= r;
    default:
      wassert (opcode == GE_OP);
      return l >= r;
    }
}

static void
genCmp2Sub (asmop *left, asmop *right, bool dLive, bool useLimit, unsigned int limit, int sign)
{
  struct xbases xbases;

  mc6800_setupXBases (&xbases, left, right, NULL);
  if (dLive || !IS_AOP_D (left))
    {
      if (dLive || !IS_AOP_X (left))
        mc6800_switchXToAop (&xbases, left);
      mc6800_loadRegFromAop (mc6800_reg_d, left, 0);
    }
  if (right->type == AOP_LIT && useLimit)
    genCmp2Literal (limit, sign);
  else
    {
      mc6800_switchXToAop (&xbases, right);
      mc6800_accopwWithAop ("sub", "sbc", right);
    }
  mc6800_freeXBases (&xbases);
}

static void
genCmp2JumpIfTrue (iCode *ic, int opcode, int sign, symbol *if_true)
{
  bool dryRun = mc6800_regallocDryRun ();
  operand *left = IC_LEFT (ic);
  operand *right = IC_RIGHT (ic);
  int pushedaccs = 0;
  symbol *if_next;
  bool cond;

  opcode = negatedCmp (opcode);

  bool stackAddr = AOP_TYPE (left) == AOP_STL || AOP_TYPE (right) == AOP_STL;
  if (!stackAddr && (AOP_TYPE (right) == AOP_REG || AOP_TYPE (left) == AOP_LIT))
    {
      operand *temp = left;
      left = right;
      right = temp;
      opcode = exchangedCmp (opcode);
    }

  unsigned int limit = 0;
  if (!stackAddr && AOP_TYPE (right) == AOP_LIT)
    {
      limit = ullFromVal (AOP (right)->aopu.aop_lit) & 0xffffu;
      if ((opcode == '>' || opcode == LE_OP) && limit != (sign ? 0x7fffu : 0xffffu))
        {
          limit = (limit + 1) & 0xffffu;
          opcode = opcode == '>' ? GE_OP : '<';
        }

      if (IS_INTEGRAL (operandType (left)) && IS_INTEGRAL (operandType (right))
          && !isOperandVolatile (left, false) && !isOperandVolatile (right, false)
          && ((!sign && limit == 0) || opcode == '>' || opcode == LE_OP))
        {
          cond = opcode == GE_OP || opcode == LE_OP;
          goto constant_result;
        }
    }

  if (AOP_TYPE (left) == AOP_STL && AOP_TYPE (right) == AOP_STL)
    {
      cond = cmpStlOffsets (left, right, opcode);
      goto constant_result;
    }

  if (AOP_TYPE (left) == AOP_STL)
    {
      operand *temp = left;
      left = right;
      right = temp;
      opcode = exchangedCmp (opcode);
    }
  if (AOP_TYPE (right) == AOP_STL)
    {
      pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_D);
      unsigned int limit = 1 + mc6800_stackOffset () + AOP (right)->aopu.aop_stk;

      if (opcode == '>' || opcode == LE_OP)
        {
          ++limit;
          opcode = opcode == '>' ? GE_OP : '<';
        }
      cmp2StackAddr (left, limit);
      sign = false;
      goto branch_on_flags;
    }

  if ((opcode == '<' || opcode == GE_OP)
      && !isOperandVolatile (left, false) && !isOperandVolatile (right, false))
    {
      asmop *lhs = AOP (left);
      asmop *rhs = AOP (right);

      if (rhs->type == AOP_LIT && (limit & 0xffu) == 0)
        {
          if (IS_AOP_D (lhs) || (mc6800_regDead (A_IDX, ic) && (lhs->type == AOP_DIR || lhs->type == AOP_EXT)))
            {
              if (!IS_AOP_D (lhs))
                {
                  mc6800_loadRegFromAop (mc6800_reg_a, lhs, 1);
                }
              genCmp2Literal (limit, sign);
              goto branch_on_flags;
            }
        }
      else if (IS_AOP_D (lhs)
               && !mc6800_regDead (A_IDX, ic) && !mc6800_regDead (B_IDX, ic)
               && (rhs->type == AOP_LIT || rhs->type == AOP_DIR || rhs->type == AOP_EXT))
        {
          if_next = dryRun ? NULL : newiTempLabel (NULL);
          symbol *falseLabel = dryRun ? NULL : newiTempLabel (NULL);
          symbol *lessLabel = opcode == '<' ? if_next : falseLabel;
          symbol *greaterLabel = opcode == '<' ? falseLabel : if_next;

          if (rhs->type == AOP_LIT)
            mc6800_emitOp ("cmpa", MODE_IMM, "#0x%02x", limit >> 8);
          else
            mc6800_accopWithAop ("cmp", mc6800_reg_a, rhs, 1);

          mc6800_emitBranch (branchInstCmp ('<', sign), lessLabel);
          mc6800_emitBranch ("bne", greaterLabel);

          if (rhs->type == AOP_LIT)
            mc6800_emitOp ("cmpb", MODE_IMM, "#0x%02x", limit & 0xffu);
          else
            mc6800_accopWithAop ("cmp", mc6800_reg_b, rhs, 0);
          mc6800_emitBranch (branchInstCmp (opcode, false), if_next);
          if (!dryRun)
            mc6800_emitLabel (falseLabel);
          goto emit_result;
        }
    }

  bool dLive = !mc6800_regDead (D_IDX, ic);
  if (opcode == '>' || opcode == LE_OP)
    {
      bool exchange = dLive;
      if (!dLive && !isOperandVolatile (left, false) && !isOperandVolatile (right, false))
        {
          asmop *l = AOP (left), *r = AOP (right);

          exchange = (l->type == AOP_DIR || l->type == AOP_EXT)
                     && (r->type == AOP_DIR || r->type == AOP_EXT);
          if (l->type == AOP_SOF && r->type == AOP_SOF)
            {
              int base = mc6800_stackOffset ();
              exchange = (dryRun && !mc6800_far_frame)
                         || ((unsigned) (base + l->aopu.aop_stk) < 255
                             && (unsigned) (base + r->aopu.aop_stk) < 255);
            }
        }
      if (exchange)
        {
          operand *temp = left;
          left = right;
          right = temp;
          opcode = exchangedCmp (opcode);
        }
    }

  // Put the operand in D on the left.
  if (!dLive && IS_AOP_D (AOP (right)))
    {
      operand *temp = left;

      left = right;
      right = temp;
      opcode = exchangedCmp (opcode);
    }
  if (!dLive && sign && AOP_TYPE (right) == AOP_LIT && limit == 0
      && (opcode == '<' || opcode == GE_OP))
    {
      if (!IS_AOP_D (AOP (left)))
        {
          mc6800_setupXForAop (AOP (left));
          mc6800_loadRegFromAop (mc6800_reg_a, AOP (left), 1);
        }
      mc6800_emitOp ("tsta", MODE_INH, "");
      goto branch_on_flags;
    }

  if (dLive)
    {
      pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_D);
      if (IS_AOP_D (AOP (right)))
        {
          asmop *tmpaop = mc6800_allocTempAop (2);

          mc6800_storeRegToAop (mc6800_reg_d, tmpaop, 0);
          mc6800_setupXForAop (AOP (left));
          mc6800_loadRegFromAop (mc6800_reg_d, AOP (left), 0);
          mc6800_accopwWithAop ("sub", "sbc", tmpaop);
          mc6800_freeTempAop (tmpaop);
          goto branch_on_flags;
        }
    }

  genCmp2Sub (AOP (left), AOP (right), dLive, opcode == '<' || opcode == GE_OP, limit, sign);

branch_on_flags:
  if_next = dryRun ? NULL : newiTempLabel (NULL);
  mc6800_pullAccs (pushedaccs);

  if (opcode == '>' || opcode == LE_OP)
    {
      symbol *falseLabel = dryRun ? NULL : newiTempLabel (NULL);
      bool greater = opcode == '>';

      mc6800_emitBranch (branchInstCmp ('<', sign), greater ? falseLabel : if_next);
      mc6800_emitBranch (branchInstCmp ('>', sign), greater ? if_next : falseLabel);
      mc6800_emitOp ("tstb", MODE_INH, "");
      mc6800_emitBranch (greater ? "bne" : "beq", if_next);
      if (!dryRun)
        mc6800_emitLabel (falseLabel);
    }
  else
    mc6800_emitBranch (branchInstCmp (opcode, sign), if_next);

emit_result:
  mc6800_emitBranch ("jmp", if_true);
  if (!dryRun)
    mc6800_emitLabel (if_next);
  return;

constant_result:
  if (!cond)
    mc6800_emitBranch ("jmp", if_true);
}

static void
genCmp2Value (iCode *ic, int opcode, int sign)
{
  bool dryRun = mc6800_regallocDryRun ();
  operand *left = IC_LEFT (ic);
  operand *right = IC_RIGHT (ic);
  operand *result = IC_RESULT (ic);
  reg_info *acc = mc6800_reg_b;
  int pushedaccs = 0;
  symbol *if_true;
  bool cond;

  bool stackAddr = AOP_TYPE (left) == AOP_STL || AOP_TYPE (right) == AOP_STL;
  if (!stackAddr && (AOP_TYPE (right) == AOP_REG || AOP_TYPE (left) == AOP_LIT))
    {
      operand *temp = left;
      left = right;
      right = temp;
      opcode = exchangedCmp (opcode);
    }

  unsigned int limit = 0;
  if (!stackAddr && AOP_TYPE (right) == AOP_LIT)
    {
      limit = ullFromVal (AOP (right)->aopu.aop_lit) & 0xffffu;
      if ((opcode == '>' || opcode == LE_OP) && limit != (sign ? 0x7fffu : 0xffffu))
        {
          limit = (limit + 1) & 0xffffu;
          opcode = opcode == '>' ? GE_OP : '<';
        }

      if (IS_INTEGRAL (operandType (left)) && IS_INTEGRAL (operandType (right))
          && !isOperandVolatile (left, false) && !isOperandVolatile (right, false)
          && ((!sign && limit == 0) || opcode == '>' || opcode == LE_OP))
        {
          cond = opcode == GE_OP || opcode == LE_OP;
          goto constant_result;
        }
    }

  if (AOP_TYPE (left) == AOP_STL && AOP_TYPE (right) == AOP_STL)
    {
      cond = cmpStlOffsets (left, right, opcode);
      goto constant_result;
    }

  if (AOP_TYPE (left) == AOP_STL)
    {
      operand *temp = left;
      left = right;
      right = temp;
      opcode = exchangedCmp (opcode);
    }
  if (AOP_TYPE (right) == AOP_STL)
    {
      pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_D);
      unsigned int limit = 1 + mc6800_stackOffset () + AOP (right)->aopu.aop_stk;

      if (opcode == '>' || opcode == LE_OP)
        {
          ++limit;
          opcode = opcode == '>' ? GE_OP : '<';
        }
      cmp2StackAddr (left, limit);
      goto carry_value;
    }

  if ((opcode == '<' || opcode == GE_OP)
      && !isOperandVolatile (left, false) && !isOperandVolatile (right, false))
    {
      asmop *lhs = AOP (left);
      asmop *rhs = AOP (right);

      if (rhs->type == AOP_LIT && (limit & 0xffu) == 0)
        {
          if (IS_AOP_D (lhs) || (mc6800_regDead (A_IDX, ic) && (lhs->type == AOP_DIR || lhs->type == AOP_EXT)))
            {
              if (!IS_AOP_D (lhs))
                {
                  mc6800_loadRegFromAop (mc6800_reg_a, lhs, 1);
                }
              pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_B);
              genCmp2Literal (limit, sign);
              goto branch_on_flags;
            }
        }
      else if (optimize.codeSpeed && IS_AOP_D (lhs)
               && !mc6800_regDead (A_IDX, ic) && !mc6800_regDead (B_IDX, ic)
               && (rhs->type == AOP_LIT || rhs->type == AOP_DIR || rhs->type == AOP_EXT))
        {
          pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_B);
          if_true = dryRun ? NULL : newiTempLabel (NULL);
          symbol *falseLabel = dryRun ? NULL : newiTempLabel (NULL);
          symbol *lessLabel = opcode == '<' ? if_true : falseLabel;
          symbol *greaterLabel = opcode == '<' ? falseLabel : if_true;

          if (rhs->type == AOP_LIT)
            mc6800_emitOp ("cmpa", MODE_IMM, "#0x%02x", limit >> 8);
          else
            mc6800_accopWithAop ("cmp", mc6800_reg_a, rhs, 1);

          mc6800_emitBranch (branchInstCmp ('<', sign), lessLabel);
          mc6800_emitBranch ("bne", greaterLabel);

          if (rhs->type == AOP_LIT)
            mc6800_emitOp ("cmpb", MODE_IMM, "#0x%02x", limit & 0xffu);
          else
            mc6800_accopWithAop ("cmp", mc6800_reg_b, rhs, 0);
          mc6800_emitBranch (branchInstCmp (opcode, false), if_true);
          if (!dryRun)
            mc6800_emitLabel (falseLabel);
          goto value_from_branches;
        }
    }

  bool dLive = !mc6800_regDead (D_IDX, ic);
  if (opcode == '>' || opcode == LE_OP)
    {
      bool exchange = dLive;
      if (!dLive && !isOperandVolatile (left, false) && !isOperandVolatile (right, false))
        {
          asmop *l = AOP (left), *r = AOP (right);

          exchange = (l->type == AOP_DIR || l->type == AOP_EXT)
                     && (r->type == AOP_DIR || r->type == AOP_EXT);
          if (l->type == AOP_SOF && r->type == AOP_SOF)
            {
              int base = mc6800_stackOffset ();
              exchange = (dryRun && !mc6800_far_frame)
                         || ((unsigned) (base + l->aopu.aop_stk) < 255
                             && (unsigned) (base + r->aopu.aop_stk) < 255);
            }
        }
      if (exchange)
        {
          operand *temp = left;
          left = right;
          right = temp;
          opcode = exchangedCmp (opcode);
        }
    }

  // Put the operand in D on the left.
  if (!dLive && IS_AOP_D (AOP (right)))
    {
      operand *temp = left;

      left = right;
      right = temp;
      opcode = exchangedCmp (opcode);
    }
  if (!dLive && sign && AOP_TYPE (right) == AOP_LIT && limit == 0
      && (opcode == '<' || opcode == GE_OP))
    {
      if (!IS_AOP_D (AOP (left)))
        {
          mc6800_setupXForAop (AOP (left));
          mc6800_loadRegFromAop (mc6800_reg_a, AOP (left), 1);
        }
      mc6800_emitOp ("tsta", MODE_INH, "");
      goto branch_on_flags;
    }

  if (dLive)
    {
      pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_D);
      if (IS_AOP_D (AOP (right)))
        {
          asmop *tmpaop = mc6800_allocTempAop (2);

          mc6800_storeRegToAop (mc6800_reg_d, tmpaop, 0);
          mc6800_setupXForAop (AOP (left));
          mc6800_loadRegFromAop (mc6800_reg_d, AOP (left), 0);
          mc6800_accopwWithAop ("sub", "sbc", tmpaop);
          mc6800_freeTempAop (tmpaop);
          goto branch_on_flags;
        }
    }

  genCmp2Sub (AOP (left), AOP (right), dLive, opcode == '<' || opcode == GE_OP, limit, sign);

branch_on_flags:
  if (!sign && (opcode == '<' || opcode == GE_OP))
    goto carry_value;

  if_true = dryRun ? NULL : newiTempLabel (NULL);
  if (opcode == '>' || opcode == LE_OP)
    {
      symbol *falseLabel = dryRun ? NULL : newiTempLabel (NULL);
      bool greater = opcode == '>';

      mc6800_emitBranch (branchInstCmp ('<', sign), greater ? falseLabel : if_true);
      mc6800_emitBranch (branchInstCmp ('>', sign), greater ? if_true : falseLabel);
      mc6800_emitOp ("tstb", MODE_INH, "");
      mc6800_emitBranch (greater ? "bne" : "beq", if_true);
      if (!dryRun)
        mc6800_emitLabel (falseLabel);
    }
  else
    mc6800_emitBranch (branchInstCmp (opcode, sign), if_true);

value_from_branches:
  {
    symbol *end = dryRun ? NULL : newiTempLabel (NULL);

    mc6800_loadRegFromConst (acc, 0);
    mc6800_emitBranch ("bra", end);
    if (!dryRun)
      mc6800_emitLabel (if_true);
    mc6800_loadRegFromConst (acc, 1);
    if (!dryRun)
      mc6800_emitLabel (end);
    goto store_value;
  }

carry_value:
  if (opcode == '<')
    {
      mc6800_emitOp ("ldab", MODE_IMM, "#0x00");
      mc6800_emitOp ("rolb", MODE_INH, "");
    }
  else
    {
      mc6800_emitOp ("ldab", MODE_IMM, "#0x01");
      mc6800_emitOp ("sbcb", MODE_IMM, "#0x00");
    }
  goto store_value;

constant_result:
  acc = mc6800_chooseAcc (ic, MC6800MASK_D);
  if (IS_AOP_B (AOP (result)))
    acc = mc6800_reg_b;
  pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
  mc6800_loadRegFromConst (acc, cond);

store_value:
  mc6800_setupXForAop (AOP (result));
  mc6800_storeRegToAop (acc, AOP (result), 0);
  mc6800_pullAccs (pushedaccs);
}

static void
genCmp2 (iCode *ic, iCode *ifx, int opcode, int sign)
{
  operand *left = IC_LEFT (ic);
  operand *right = IC_RIGHT (ic);
  operand *result = IC_RESULT (ic);
  mc6800_aopOp (left, ic, false);
  mc6800_aopOp (right, ic, false);
  mc6800_aopOp (result, ic, true);

  if (ifx)
    {
      if (IC_TRUE (ifx))
        genCmp2JumpIfTrue (ic, opcode, sign, IC_TRUE (ifx));
      else
        genCmp2JumpIfTrue (ic, negatedCmp (opcode), sign, IC_FALSE (ifx));
      ifx->generated = 1;
    }
  else
    genCmp2Value (ic, opcode, sign);

  mc6800_freeAsmop (IC_RIGHT (ic), NULL);
  mc6800_freeAsmop (IC_LEFT (ic), NULL);
  mc6800_freeAsmop (result, NULL);
}

static void
genCmpMANY (iCode * ic, iCode * ifx, int opcode, int sign)
{
  bool dryRun = mc6800_regallocDryRun ();
  operand *left = IC_LEFT (ic);
  operand *right = IC_RIGHT (ic);
  int size;
  reg_info *reg;
  reg_info *acc;
  int pushedaccs;
  int offset = 0;
  char *sub;
  unsigned long long lit = 0ull;
  struct xbases xbases;

  mc6800_aopOp (left, ic, false);
  mc6800_aopOp (right, ic, false);
  mc6800_aopOp (IC_RESULT (ic), ic, true);

  size = max (AOP_SIZE (left), AOP_SIZE (right));

  /* These conditions depend on the Z flag bit, but Z is */
  /* only valid for the last byte of the comparison, not */
  /* the whole value. So exchange the operands to get a  */
  /* comparison that doesn't depend on Z.               */
  if ((opcode == '>') || (opcode == LE_OP))
    {
      operand *temp = left;

      left = right;
      right = temp;
      opcode = exchangedCmp (opcode);
    }
  if (AOP_TYPE (right) == AOP_LIT)
    {
      while (size > 1 && mc6800_aopIsLitVal (AOP (right), offset, 1, 0))
        {
          offset++;
          size--;
        }
    }
  reg = mc6800_chooseAcc (ic, MC6800MASK_D);
  acc = reg;
  if (IS_AOP_B (AOP (IC_RESULT (ic))))
    acc = mc6800_reg_b;
  pushedaccs = mc6800_pushLiveAccs (ic, reg->mask | (ifx ? 0 : acc->mask));
  mc6800_setupXBases (&xbases, AOP (left), AOP (right), AOP (IC_RESULT (ic)));
  sub = "sub";
  while (size--)
    {
      D (emitcode (";     genCmp ", "sub=%s,size=%d", sub,size));
      if (AOP_TYPE (left) == AOP_LIT)
        {
          lit = ullFromVal (AOP (left)->aopu.aop_lit);
          mc6800_emitOpWithAcc ("lda", reg, MODE_IMM, "#0x%02x",
                         (unsigned int) ((lit >> (8 * offset)) & 0xff));
        }
      else
        {
          mc6800_switchXToAop (&xbases, AOP (left));
          mc6800_loadRegFromAop (reg, AOP (left), offset);
        }
      mc6800_switchXToAop (&xbases, AOP (right));
      mc6800_accopWithAop (sub, reg, AOP (right), offset);
      offset++;
      sub = "sbc";
    }
  mc6800_freeAsmop (right, NULL);
  mc6800_freeAsmop (left, NULL);

  if (ifx)
    {
      symbol *tlbl = (dryRun ? 0 : newiTempLabel (NULL));

      mc6800_pullAccs (pushedaccs);
      mc6800_freeAsmop (IC_RESULT (ic), NULL);
      mc6800_emitBranch (branchInstCmp (opcode, sign), tlbl);
      mc6800_emitBranch ("jmp", IC_TRUE (ifx) ? IC_TRUE (ifx) : IC_FALSE (ifx));
      if (!dryRun)
        mc6800_emitLabel (tlbl);

      ifx->generated = 1;
    }
  else
    {
      symbol *tlbl1 = (dryRun ? 0 : newiTempLabel (NULL));
      symbol *tlbl2 = (dryRun ? 0 : newiTempLabel (NULL));

      reg = acc;
      mc6800_emitBranch (branchInstCmp (opcode, sign), tlbl1);
      mc6800_loadRegFromConst (reg, 0);
      mc6800_emitBranch ("bra", tlbl2);
      if (!dryRun)
        mc6800_emitLabel (tlbl1);
      mc6800_loadRegFromConst (reg, 1);
      if (!dryRun)
        mc6800_emitLabel (tlbl2);
      mc6800_switchXToAop (&xbases, AOP (IC_RESULT (ic)));
      mc6800_storeRegToAop (reg, AOP (IC_RESULT (ic)), 0);
      mc6800_pullAccs (pushedaccs);
      mc6800_freeAsmop (IC_RESULT (ic), NULL);
    }

  mc6800_freeXBases (&xbases);
}

/*------------------------------------------------------------------*/
/* genCmp :- greater or less than (and maybe with equal) comparison */
/*------------------------------------------------------------------*/
void
mc6800_genCmp (iCode * ic, iCode * ifx)
{
  int sign, opcode;
  int size;

  opcode = ic->op;

  D (emitcode (";     genCmp", "(%s)", getTableEntry (opcode)->printName));

  sign = 0;
  if (IS_SPEC (operandType (IC_LEFT (ic))) && IS_SPEC (operandType (IC_RIGHT (ic))))
    {
      sign = !(SPEC_USIGN (getSpec (operandType (IC_LEFT (ic)))) | SPEC_USIGN (getSpec (operandType (IC_RIGHT (ic)))));
    }

  size = max (getSize (operandType (IC_LEFT (ic))), getSize (operandType (IC_RIGHT (ic))));

  if (size != 2 && ifx && IC_TRUE (ifx))
    opcode = negatedCmp (opcode);

  if (size == 1)
    genCmp1 (ic, ifx, opcode, sign);
  else if (size == 2)
    genCmp2 (ic, ifx, opcode, sign);
  else
    genCmpMANY (ic, ifx, opcode, sign);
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

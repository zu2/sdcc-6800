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

// CPX sets N and V from the high bytes, Z from both bytes and leaves C alone.
static bool
genCmpX (iCode *ic, asmop *right, int opcode, int sign, symbol *target)
{
  if (right->type != AOP_LIT || (opcode != '<' && opcode != GE_OP))
    return false;

  if (sign)
    {
      if (!mc6800_aopIsLitVal (right, 0, 1, 0))
        return false;
      mc6800_emitOpw_o ("cpx", right, 0);
    }
  else
    {
      // X < 1 or X >= 1.
      if (!mc6800_aopIsLitVal (right, 0, 2, 1))
        return false;
      mc6800_emitOp ("cpx", MODE_IMM, "#0");
    }

  if (mc6800_regDead (X_IDX, ic))
    mc6800_reg_x->isFree = true;

  if (target)
    {
      symbol *next = mc6800_newTempLabel ();

      if (sign)
        {
          if (opcode == '<')
            mc6800_emitBranch ("bge", next);
          else
            mc6800_emitBranch ("blt", next);
        }
      else
        {
          if (opcode == '<')
            mc6800_emitBranch ("bne", next);
          else
            mc6800_emitBranch ("beq", next);
        }
      mc6800_emitBranch ("jmp", target);
      mc6800_emitLabel (next);
      return true;
    }

  asmop *result = AOP (IC_RESULT (ic));
  reg_info *acc = mc6800_chooseResultAcc (ic);
  int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
  symbol *if_true = mc6800_newTempLabel ();
  symbol *end = mc6800_newTempLabel ();

  if (sign)
    {
      if (opcode == '<')
        mc6800_emitBranch ("blt", if_true);
      else
        mc6800_emitBranch ("bge", if_true);
    }
  else
    {
      if (opcode == '<')
        mc6800_emitBranch ("beq", if_true);
      else
        mc6800_emitBranch ("bne", if_true);
    }
  mc6800_loadRegFromConst (acc, 0);
  mc6800_emitBranch ("bra", end);
  mc6800_emitLabel (if_true);
  mc6800_loadRegFromConst (acc, 1);
  mc6800_emitLabel (end);

  asmop *xsave = NULL;
  if (result->type == AOP_SOF)
    xsave = saveXIfSurv (ic);
  mc6800_setupXForAop (result);
  mc6800_storeRegToAop (acc, result, 0);
  if (xsave)
    restoreX (xsave);
  mc6800_pullAccs (pushedaccs);
  return true;
}

// Compare A or B without changing either register.
static void
genCmpAccJump (reg_info *reg, asmop *right, int offset, int opcode, int sign, symbol *target)
{
  symbol *next = mc6800_newTempLabel ();

  asmop *xsave = NULL;
  if (right->type == AOP_SOF && !mc6800_reg_x->isFree)
    {
      xsave = mc6800_allocTempAop (2);
      mc6800_storeRegToAop (mc6800_reg_x, xsave, 0);
      mc6800_reg_x->isFree = true;
    }

  mc6800_setupXForAop (right);
  if (offset == 1 && sign && (opcode == '<' || opcode == GE_OP) &&
      mc6800_aopIsLitVal (right, offset, 1, 0))
    mc6800_emitOp ("tsta", MODE_INH, "");
  else
    mc6800_accopWithAop ("cmp", reg, right, offset);

  // Branch if false.
  if (sign)
    {
      switch (opcode)
        {
        case '<':
          mc6800_emitBranch ("bge", next);
          break;
        case '>':
          mc6800_emitBranch ("ble", next);
          break;
        case LE_OP:
          mc6800_emitBranch ("bgt", next);
          break;
        case GE_OP:
          mc6800_emitBranch ("blt", next);
          break;
        default:
          wassert (0);
        }
    }
  else
    {
      if (xsave && (opcode == '<' || opcode == GE_OP))
        {
          restoreX (xsave);
          xsave = NULL;
        }
      switch (opcode)
        {
        case '<':
          mc6800_emitBranch ("bcc", next);
          break;
        case '>':
          mc6800_emitBranch ("bls", next);
          break;
        case LE_OP:
          mc6800_emitBranch ("bhi", next);
          break;
        case GE_OP:
          mc6800_emitBranch ("bcs", next);
          break;
        default:
          wassert (0);
        }
    }
  if (xsave)
    mc6800_loadRegFromAop (mc6800_reg_x, xsave, 0);
  mc6800_emitBranch ("jmp", target);
  mc6800_emitLabel (next);
  if (xsave)
    restoreX (xsave);
}

static void
genCmpAccValue (iCode *ic, reg_info *reg, asmop *right, int offset, int opcode, int sign)
{
  asmop *result = AOP (IC_RESULT (ic));
  asmop *xsave = NULL;
  if (right->type == AOP_SOF || result->type == AOP_SOF)
    xsave = saveXIfSurv (ic);
  reg_info *acc = mc6800_chooseResultAcc (ic);
  int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);

  mc6800_setupXForAop (right);

  if (!sign && opcode == '<')
    {
      mc6800_accopWithAop ("cmp", reg, right, offset);
      // CLR would clear C.
      mc6800_emitOpWithAcc ("lda", acc, MODE_IMM, "#0x00");
      mc6800_emitOpWithAcc ("rol", acc, MODE_INH, "");
    }
  else if (!sign && opcode == GE_OP)
    {
      mc6800_accopWithAop ("cmp", reg, right, offset);
      mc6800_emitOpWithAcc ("lda", acc, MODE_IMM, "#0x01");
      mc6800_emitOpWithAcc ("sbc", acc, MODE_IMM, "#0x00");
    }

  // x > n -> x >= n+1
  else if (!sign && opcode == '>' && right->type == AOP_LIT &&
           !mc6800_aopIsLitVal (right, offset, 1, 0xff))
    {
      unsigned int limit = byteOfVal (right->aopu.aop_lit, offset) + 1;
      mc6800_emitOpWithAcc ("cmp", reg, MODE_IMM, "#0x%02x", limit);
      mc6800_emitOpWithAcc ("lda", acc, MODE_IMM, "#0x01");
      mc6800_emitOpWithAcc ("sbc", acc, MODE_IMM, "#0x00");
    }

  // x <= n -> x < n+1
  else if (!sign && opcode == LE_OP && right->type == AOP_LIT &&
           !mc6800_aopIsLitVal (right, offset, 1, 0xff))
    {
      unsigned int limit = byteOfVal (right->aopu.aop_lit, offset) + 1;
      mc6800_emitOpWithAcc ("cmp", reg, MODE_IMM, "#0x%02x", limit);
      mc6800_emitOpWithAcc ("lda", acc, MODE_IMM, "#0x00");
      mc6800_emitOpWithAcc ("rol", acc, MODE_INH, "");
    }
  else
    {
      symbol *if_true = mc6800_newTempLabel ();
      symbol *end = mc6800_newTempLabel ();

      if (offset == 1 && sign && (opcode == '<' || opcode == GE_OP) &&
          mc6800_aopIsLitVal (right, offset, 1, 0))
        mc6800_emitOp ("tsta", MODE_INH, "");
      else
        mc6800_accopWithAop ("cmp", reg, right, offset);

      if (sign)
        {
          switch (opcode)
            {
            case '<':
              mc6800_emitBranch ("blt", if_true);
              break;
            case '>':
              mc6800_emitBranch ("bgt", if_true);
              break;
            case LE_OP:
              mc6800_emitBranch ("ble", if_true);
              break;
            case GE_OP:
              mc6800_emitBranch ("bge", if_true);
              break;
            default:
              wassert (0);
            }
        }
      else
        {
          switch (opcode)
            {
            case '>':
              mc6800_emitBranch ("bhi", if_true);
              break;
            case LE_OP:
              mc6800_emitBranch ("bls", if_true);
              break;
            default:
              wassert (0);
            }
        }
      mc6800_loadRegFromConst (acc, 0);
      mc6800_emitBranch ("bra", end);
      mc6800_emitLabel (if_true);
      mc6800_loadRegFromConst (acc, 1);
      mc6800_emitLabel (end);
    }

  mc6800_setupXForAop (result);
  mc6800_storeRegToAop (acc, result, 0);
  mc6800_pullAccs (pushedaccs);
  if (xsave)
    restoreX (xsave);
}

static void
genCmpAcc (iCode *ic, reg_info *reg, asmop *right, int offset, int opcode, int sign, symbol *target)
{
  if (target)
    genCmpAccJump (reg, right, offset, opcode, sign, target);
  else
    genCmpAccValue (ic, reg, right, offset, opcode, sign);
}

// Compare D (A high, B low).
static void
genCmpDJump (iCode *ic, asmop *right, int opcode, int sign, symbol *target)
{
  symbol *next = mc6800_newTempLabel ();
  symbol *done = mc6800_newTempLabel ();

  asmop *xsave = NULL;
  asmop *xtmp = NULL;
  if (right->type == AOP_SOF)
    xsave = saveXIfSurv (ic);
  else if (IS_AOP_X (right))
    {
      xtmp = mc6800_allocTempAop (2);
      mc6800_storeRegToAop (mc6800_reg_x, xtmp, 0);
      if (mc6800_regDead (X_IDX, ic))
        mc6800_reg_x->isFree = true;
      right = xtmp;
    }

  mc6800_setupXForAop (right);

  // Preserve D. Unsigned comparison.
  if (!sign && !mc6800_regDead (D_IDX, ic))
    {
      mc6800_accopWithAop ("cmp", mc6800_reg_a, right, 1);
      mc6800_emitBranch ("bne", done);
      mc6800_accopWithAop ("cmp", mc6800_reg_b, right, 0);
      mc6800_emitLabel (done);

      if (xsave && (opcode == '<' || opcode == GE_OP))
        {
          restoreX (xsave);
          xsave = NULL;
        }
      switch (opcode)
        {
        case '<':
          mc6800_emitBranch ("bcc", next);
          break;
        case '>':
          mc6800_emitBranch ("bls", next);
          break;
        case LE_OP:
          mc6800_emitBranch ("bhi", next);
          break;
        case GE_OP:
          mc6800_emitBranch ("bcs", next);
          break;
        default:
          wassert (0);
        }
    }

  // x < y, x >= y
  else if (opcode == '<' || opcode == GE_OP)
    {
      int pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_A);

      mc6800_accopwWithAop ("cmp", "sbc", right);
      mc6800_pullAccs (pushedaccs);

      if (sign)
        {
          if (opcode == '<')
            mc6800_emitBranch ("bge", next);
          else
            mc6800_emitBranch ("blt", next);
        }
      else
        {
          if (xsave)
            {
              restoreX (xsave);
              xsave = NULL;
            }
          if (opcode == '<')
            mc6800_emitBranch ("bcc", next);
          else
            mc6800_emitBranch ("bcs", next);
        }
    }

  // x > n, x <= n
  else if ((opcode == '>' || opcode == LE_OP) && right->type == AOP_LIT)
    {
      int pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_A);

      // genCmpD handles a low byte of 0xff.
      unsigned int limit = byteOfVal (right->aopu.aop_lit, 0) + 1;
      mc6800_emitOpWithAcc ("cmp", mc6800_reg_b, MODE_IMM, "#0x%02x", limit);
      mc6800_accopWithAop ("sbc", mc6800_reg_a, right, 1);
      mc6800_pullAccs (pushedaccs);

      if (sign)
        {
          if (opcode == '>')
            mc6800_emitBranch ("blt", next);
          else
            mc6800_emitBranch ("bge", next);
        }
      else
        {
          if (opcode == '>')
            mc6800_emitBranch ("bcs", next);
          else
            mc6800_emitBranch ("bcc", next);
        }
    }

  // x > y, x <= y. D is dead.
  else if ((opcode == '>' || opcode == LE_OP) && right->type != AOP_LIT &&
           mc6800_regDead (D_IDX, ic))
    {
      mc6800_emitOp ("sec", MODE_INH, "");
      mc6800_accopwWithAop ("sbc", "sbc", right);

      if (sign)
        {
          if (opcode == '>')
            mc6800_emitBranch ("blt", next);
          else
            mc6800_emitBranch ("bge", next);
        }
      else
        {
          if (xsave)
            {
              restoreX (xsave);
              xsave = NULL;
            }
          if (opcode == '>')
            mc6800_emitBranch ("bcs", next);
          else
            mc6800_emitBranch ("bcc", next);
        }
    }

  // x > y, x <= y. Preserve D. Signed comparison.
  else if ((opcode == '>' || opcode == LE_OP) && right->type != AOP_LIT &&
           !mc6800_regDead (D_IDX, ic) && sign)
    {
      int pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_B);

      mc6800_emitOp ("sec", MODE_INH, "");
      mc6800_accopWithAop ("sbc", mc6800_reg_b, right, 0);
      // TAB preserves the borrow.
      mc6800_emitOp ("tab", MODE_INH, "");
      mc6800_accopWithAop ("sbc", mc6800_reg_b, right, 1);
      mc6800_pullAccs (pushedaccs);

      if (opcode == '>')
        mc6800_emitBranch ("blt", next);
      else
        mc6800_emitBranch ("bge", next);
    }
  else
    wassert (0);

  if (xsave)
    mc6800_loadRegFromAop (mc6800_reg_x, xsave, 0);
  mc6800_emitBranch ("jmp", target);
  mc6800_emitLabel (next);
  if (xsave)
    restoreX (xsave);
  if (xtmp)
    mc6800_freeTempAop (xtmp);
}

static void
genCmpDValue (iCode *ic, asmop *right, int opcode, int sign)
{
  symbol *if_true = mc6800_newTempLabel ();
  symbol *end = mc6800_newTempLabel ();
  asmop *result = AOP (IC_RESULT (ic));

  asmop *xsave = NULL;
  if (right->type == AOP_SOF || result->type == AOP_SOF)
    xsave = saveXIfSurv (ic);
  asmop *xtmp = NULL;
  if (IS_AOP_X (right))
    {
      if (!xsave)
        {
          xtmp = mc6800_allocTempAop (2);
          mc6800_storeRegToAop (mc6800_reg_x, xtmp, 0);
          if (mc6800_regDead (X_IDX, ic))
            mc6800_reg_x->isFree = true;
        }
      right = xsave ? xsave : xtmp;
    }

  // x < y, x >= y
  if (opcode == '<' || opcode == GE_OP)
    {
      reg_info *acc;

      if (mc6800_regDead (D_IDX, ic))
        acc = mc6800_chooseResultAcc (ic);
      else
        acc = mc6800_reg_a;

      int pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_A);

      mc6800_setupXForAop (right);
      mc6800_accopwWithAop ("cmp", "sbc", right);

      if (sign)
        {
          if (opcode == '<')
            mc6800_emitBranch ("blt", if_true);
          else
            mc6800_emitBranch ("bge", if_true);

          mc6800_loadRegFromConst (acc, 0);
          mc6800_emitBranch ("bra", end);
          mc6800_emitLabel (if_true);
          mc6800_loadRegFromConst (acc, 1);
          mc6800_emitLabel (end);
        }
      else if (opcode == '<')
        {
          mc6800_emitOpWithAcc ("lda", acc, MODE_IMM, "#0x00");
          mc6800_emitOpWithAcc ("rol", acc, MODE_INH, "");
        }
      else
        {
          mc6800_emitOpWithAcc ("lda", acc, MODE_IMM, "#0x01");
          mc6800_emitOpWithAcc ("sbc", acc, MODE_IMM, "#0x00");
        }

      mc6800_setupXForAop (result);
      mc6800_storeRegToAop (acc, result, 0);
      mc6800_pullAccs (pushedaccs);
    }

  // x > n, x <= n
  else if ((opcode == '>' || opcode == LE_OP) && right->type == AOP_LIT)
    {
      reg_info *acc;

      if (mc6800_regDead (D_IDX, ic))
        acc = mc6800_chooseResultAcc (ic);
      else
        acc = mc6800_reg_a;

      int pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_A);

      // genCmpD handles a low byte of 0xff.
      unsigned int limit = byteOfVal (right->aopu.aop_lit, 0) + 1;
      mc6800_emitOpWithAcc ("cmp", mc6800_reg_b, MODE_IMM, "#0x%02x", limit);
      mc6800_accopWithAop ("sbc", mc6800_reg_a, right, 1);

      if (sign)
        {
          if (opcode == LE_OP)
            mc6800_emitBranch ("blt", if_true);
          else
            mc6800_emitBranch ("bge", if_true);

          mc6800_loadRegFromConst (acc, 0);
          mc6800_emitBranch ("bra", end);
          mc6800_emitLabel (if_true);
          mc6800_loadRegFromConst (acc, 1);
          mc6800_emitLabel (end);
        }
      else if (opcode == LE_OP)
        {
          mc6800_emitOpWithAcc ("lda", acc, MODE_IMM, "#0x00");
          mc6800_emitOpWithAcc ("rol", acc, MODE_INH, "");
        }
      else
        {
          mc6800_emitOpWithAcc ("lda", acc, MODE_IMM, "#0x01");
          mc6800_emitOpWithAcc ("sbc", acc, MODE_IMM, "#0x00");
        }

      mc6800_setupXForAop (result);
      mc6800_storeRegToAop (acc, result, 0);
      mc6800_pullAccs (pushedaccs);
    }

  // x > y, x <= y. D is dead.
  else if ((opcode == '>' || opcode == LE_OP) && right->type != AOP_LIT &&
           mc6800_regDead (D_IDX, ic))
    {
      reg_info *acc = mc6800_chooseResultAcc (ic);

      mc6800_setupXForAop (right);
      mc6800_emitOp ("sec", MODE_INH, "");
      mc6800_accopwWithAop ("sbc", "sbc", right);

      if (sign)
        {
          if (opcode == LE_OP)
            mc6800_emitBranch ("blt", if_true);
          else
            mc6800_emitBranch ("bge", if_true);

          mc6800_loadRegFromConst (acc, 0);
          mc6800_emitBranch ("bra", end);
          mc6800_emitLabel (if_true);
          mc6800_loadRegFromConst (acc, 1);
          mc6800_emitLabel (end);
        }
      else if (opcode == LE_OP)
        {
          mc6800_emitOpWithAcc ("lda", acc, MODE_IMM, "#0x00");
          mc6800_emitOpWithAcc ("rol", acc, MODE_INH, "");
        }
      else
        {
          mc6800_emitOpWithAcc ("lda", acc, MODE_IMM, "#0x01");
          mc6800_emitOpWithAcc ("sbc", acc, MODE_IMM, "#0x00");
        }

      mc6800_setupXForAop (result);
      mc6800_storeRegToAop (acc, result, 0);
    }

  // x > y, x <= y. Preserve D.
  else if ((opcode == '>' || opcode == LE_OP) && right->type != AOP_LIT &&
           !mc6800_regDead (D_IDX, ic))
    {
      int pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_B);

      mc6800_setupXForAop (right);
      mc6800_emitOp ("sec", MODE_INH, "");
      mc6800_accopWithAop ("sbc", mc6800_reg_b, right, 0);
      // TAB preserves the borrow.
      mc6800_emitOp ("tab", MODE_INH, "");
      mc6800_accopWithAop ("sbc", mc6800_reg_b, right, 1);

      if (sign)
        {
          if (opcode == LE_OP)
            mc6800_emitBranch ("blt", if_true);
          else
            mc6800_emitBranch ("bge", if_true);

          mc6800_loadRegFromConst (mc6800_reg_b, 0);
          mc6800_emitBranch ("bra", end);
          mc6800_emitLabel (if_true);
          mc6800_loadRegFromConst (mc6800_reg_b, 1);
          mc6800_emitLabel (end);
        }
      else if (opcode == LE_OP)
        {
          mc6800_emitOpWithAcc ("lda", mc6800_reg_b, MODE_IMM, "#0x00");
          mc6800_emitOpWithAcc ("rol", mc6800_reg_b, MODE_INH, "");
        }
      else
        {
          mc6800_emitOpWithAcc ("lda", mc6800_reg_b, MODE_IMM, "#0x01");
          mc6800_emitOpWithAcc ("sbc", mc6800_reg_b, MODE_IMM, "#0x00");
        }

      mc6800_setupXForAop (result);
      mc6800_storeRegToAop (mc6800_reg_b, result, 0);
      mc6800_pullAccs (pushedaccs);
    }
  else
    wassert (0);
  if (xsave)
    restoreX (xsave);
  if (xtmp)
    mc6800_freeTempAop (xtmp);
}

static void
genCmpD (iCode *ic, asmop *right, int opcode, int sign, symbol *target)
{
  // Compare the high byte only.
  if (right->type == AOP_LIT && (opcode == '<' || opcode == GE_OP) &&
      mc6800_aopIsLitVal (right, 0, 1, 0))
    genCmpAcc (ic, mc6800_reg_a, right, 1, opcode, sign, target);
  else if (right->type == AOP_LIT && (opcode == '>' || opcode == LE_OP) &&
           mc6800_aopIsLitVal (right, 0, 1, 0xff))
    genCmpAcc (ic, mc6800_reg_a, right, 1, opcode, sign, target);

  // Compare both bytes.
  else if (target)
    genCmpDJump (ic, right, opcode, sign, target);
  else
    genCmpDValue (ic, right, opcode, sign);
}

static void
genCmpCommon (iCode *ic, asmop *left, asmop *right, int opcode, int sign, symbol *target)
{
  asmop *result = target ? NULL : AOP (IC_RESULT (ic));
  struct xbases xbases;

  wassert (opcode == '<' || opcode == GE_OP);

  asmop *xsave = NULL;
  if (left->type == AOP_SOF || right->type == AOP_SOF || (result && result->type == AOP_SOF))
    xsave = saveXIfSurv (ic);
  asmop *xtmp = NULL;
  if (IS_AOP_X (left) || IS_AOP_X (right))
    {
      if (!xsave)
        {
          xtmp = mc6800_allocTempAop (2);
          mc6800_storeRegToAop (mc6800_reg_x, xtmp, 0);
          if (mc6800_regDead (X_IDX, ic))
            mc6800_reg_x->isFree = true;
        }
      if (IS_AOP_X (left))
        left = xsave ? xsave : xtmp;
      else
        right = xsave ? xsave : xtmp;
    }

  // Skip low bytes that cannot produce a borrow.
  int size = left->size;
  int offset = 0;
  while (offset < size - 1 &&
         (mc6800_aopIsLitVal (right, offset, 1, 0) || mc6800_aopIsLitVal (left, offset, 1, 0xff)))
    offset++;

  reg_info *acc;
  if (target)
    acc = mc6800_chooseAcc (ic, MC6800MASK_D);
  else
    acc = mc6800_chooseResultAcc (ic);
  int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
  mc6800_setupXBases (&xbases, left, right, result);

  // Compare the first byte.
  mc6800_switchXToAop (&xbases, left);
  mc6800_loadRegFromAop (acc, left, offset);
  mc6800_switchXToAop (&xbases, right);
  mc6800_accopWithAop ("cmp", acc, right, offset);

  // Use LDA even for zero to preserve the borrow.
  for (offset++; offset < size; offset++)
    {
      mc6800_switchXToAop (&xbases, left);
      mc6800_accopWithAop ("lda", acc, left, offset);
      mc6800_switchXToAop (&xbases, right);
      mc6800_accopWithAop ("sbc", acc, right, offset);
    }

  if (target)
    {
      symbol *next = mc6800_newTempLabel ();

      mc6800_pullAccs (pushedaccs);
      mc6800_freeXBases (&xbases);
      if (sign)
        {
          if (opcode == '<')
            mc6800_emitBranch ("bge", next);
          else
            mc6800_emitBranch ("blt", next);
        }
      else
        {
          if (xsave)
            {
              restoreX (xsave);
              xsave = NULL;
            }
          if (opcode == '<')
            mc6800_emitBranch ("bcc", next);
          else
            mc6800_emitBranch ("bcs", next);
        }
      if (xsave)
        mc6800_loadRegFromAop (mc6800_reg_x, xsave, 0);
      mc6800_emitBranch ("jmp", target);
      mc6800_emitLabel (next);
      if (xsave)
        restoreX (xsave);
    }
  else
    {
      if (sign)
        {
          symbol *if_true = mc6800_newTempLabel ();
          symbol *end = mc6800_newTempLabel ();

          if (opcode == '<')
            mc6800_emitBranch ("blt", if_true);
          else
            mc6800_emitBranch ("bge", if_true);
          mc6800_loadRegFromConst (acc, 0);
          mc6800_emitBranch ("bra", end);
          mc6800_emitLabel (if_true);
          mc6800_loadRegFromConst (acc, 1);
          mc6800_emitLabel (end);
        }
      else if (opcode == '<')
        {
          mc6800_emitOpWithAcc ("lda", acc, MODE_IMM, "#0x00");
          mc6800_emitOpWithAcc ("rol", acc, MODE_INH, "");
        }
      else
        {
          mc6800_emitOpWithAcc ("lda", acc, MODE_IMM, "#0x01");
          mc6800_emitOpWithAcc ("sbc", acc, MODE_IMM, "#0x00");
        }
      mc6800_switchXToAop (&xbases, result);
      mc6800_storeRegToAop (acc, result, 0);
      mc6800_pullAccs (pushedaccs);
      mc6800_freeXBases (&xbases);
      if (xsave)
        restoreX (xsave);
    }
  if (xtmp)
    mc6800_freeTempAop (xtmp);
}

static bool
genCmpShortcut (iCode *ic, iCode *ifx)
{
  asmop *left = AOP (IC_LEFT (ic));
  asmop *right = AOP (IC_RIGHT (ic));

  // Two stack addresses have the same base.
  if (left->type == AOP_STL && right->type == AOP_STL)
    {
      int l = left->aopu.aop_stk;
      int r = right->aopu.aop_stk;
      bool cond;

      switch (ic->op)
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
          wassert (ic->op == GE_OP);
          cond = l >= r;
        }
      if (!ifx)
        {
          asmop *result = AOP (IC_RESULT (ic));
          reg_info *acc = mc6800_chooseResultAcc (ic);
          int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
          mc6800_loadRegFromConst (acc, cond);
          asmop *xsave = NULL;
          if (result->type == AOP_SOF)
            xsave = saveXIfSurv (ic);
          mc6800_setupXForAop (result);
          mc6800_storeRegToAop (acc, result, 0);
          if (xsave)
            restoreX (xsave);
          mc6800_pullAccs (pushedaccs);
        }
      else if (cond && IC_TRUE (ifx))
        mc6800_emitBranch ("jmp", IC_TRUE (ifx));
      else if (!cond && IC_FALSE (ifx))
        mc6800_emitBranch ("jmp", IC_FALSE (ifx));
      return true;
    }

  // Compare the low bytes as unsigned if both high bytes are zero.
  if (IS_AOP_D (left) && right->type == AOP_LIT &&
      mc6800_aopIsLitVal (left, 1, 1, 0) &&
      mc6800_aopIsLitVal (right, 1, 1, 0))
    {
      if (!ifx)
        genCmpAccValue (ic, mc6800_reg_b, right, 0, ic->op, false);
      else if (IC_TRUE (ifx))
        genCmpAccJump (mc6800_reg_b, right, 0, ic->op, false, IC_TRUE (ifx));
      else
        genCmpAccJump (mc6800_reg_b, right, 0, negatedCmp (ic->op), false, IC_FALSE (ifx));

      return true;
    }

  return false;
}

// Relational operators.
void
mc6800_genCmp (iCode *ic, iCode *ifx)
{
  int opcode;
  int sign = 0;
  symbol *target = NULL;
  asmop *ltmp = NULL;
  asmop *rtmp = NULL;

  D (emitcode (";     genCmp", "(%s)", getTableEntry (ic->op)->printName));

  mc6800_aopOp (IC_LEFT (ic), ic, false);
  mc6800_aopOp (IC_RIGHT (ic), ic, false);
  if (!ifx)
    mc6800_aopOp (IC_RESULT (ic), ic, true);
  asmop *left = AOP (IC_LEFT (ic));
  asmop *right = AOP (IC_RIGHT (ic));

  wassert (left->size == right->size);
  wassert (!(left->regmask & right->regmask));
  wassert (left->type != AOP_XPTR && right->type != AOP_XPTR);
  if (IS_AOP_D (left) || IS_AOP_D (right))
    wassert (mc6800_regDead (A_IDX, ic) == mc6800_regDead (B_IDX, ic));

  if (genCmpShortcut (ic, ifx))
    goto releaseAsmop;

  // Materialize stack addresses.
  if (left->type == AOP_STL)
    {
      ltmp = mc6800_stlToTemp (ic, left);
      left = ltmp;
    }
  if (right->type == AOP_STL)
    {
      rtmp = mc6800_stlToTemp (ic, right);
      right = rtmp;
    }

  if (IS_SPEC (operandType (IC_LEFT (ic))) && IS_SPEC (operandType (IC_RIGHT (ic))))
    sign = !(SPEC_USIGN (getSpec (operandType (IC_LEFT (ic)))) | SPEC_USIGN (getSpec (operandType (IC_RIGHT (ic)))));

  // Jump to target when the comparison is true.
  if (!ifx)
    opcode = ic->op;
  else if (IC_TRUE (ifx))
    {
      opcode = ic->op;
      target = IC_TRUE (ifx);
    }
  else
    {
      opcode = negatedCmp (ic->op);
      target = IC_FALSE (ifx);
    }

  // Try special cases.
  if (IS_AOP_X (left) || IS_AOP_X (right))
    {
      if (IS_AOP_X (left))
        {
          if (genCmpX (ic, right, opcode, sign, target))
            goto releaseAsmop;
        }
      else if (genCmpX (ic, left, exchangedCmp (opcode), sign, target))
        goto releaseAsmop;
    }

  // A or B. Prefer A for CBA.
  if (IS_AOP_A (left))
    genCmpAcc (ic, mc6800_reg_a, right, 0, opcode, sign, target);
  else if (IS_AOP_A (right))
    genCmpAcc (ic, mc6800_reg_a, left, 0, exchangedCmp (opcode), sign, target);
  else if (IS_AOP_B (left))
    genCmpAcc (ic, mc6800_reg_b, right, 0, opcode, sign, target);
  else if (IS_AOP_B (right))
    genCmpAcc (ic, mc6800_reg_b, left, 0, exchangedCmp (opcode), sign, target);

  // D
  else if (IS_AOP_D (left))
    genCmpD (ic, right, opcode, sign, target);
  else if (IS_AOP_D (right))
    genCmpD (ic, left, exchangedCmp (opcode), sign, target);

  // Common case. Exchange operands to avoid testing Z after the last SBC.
  else if (opcode == '>' || opcode == LE_OP)
    genCmpCommon (ic, right, left, exchangedCmp (opcode), sign, target);
  else
    genCmpCommon (ic, left, right, opcode, sign, target);

releaseAsmop:
  if (rtmp)
    mc6800_freeTempAop (rtmp);
  if (ltmp)
    mc6800_freeTempAop (ltmp);
  mc6800_freeAsmop (IC_RIGHT (ic), NULL);
  mc6800_freeAsmop (IC_LEFT (ic), NULL);
  if (ifx)
    ifx->generated = 1;
  else
    mc6800_freeAsmop (IC_RESULT (ic), NULL);
}

static bool
genCmpEQorNE_Shortcut (iCode *ic, iCode *ifx, asmop *left, asmop *right)
{
  // Two stack addresses have the same base.
  if (left->type != AOP_STL || right->type != AOP_STL)
    return false;

  bool cond = (left->aopu.aop_stk == right->aopu.aop_stk) == (ic->op == EQ_OP);
  if (!ifx)
    {
      asmop *result = AOP (IC_RESULT (ic));
      reg_info *acc = mc6800_chooseResultAcc (ic);
      int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);

      mc6800_loadRegFromConst (acc, cond);
      asmop *xsave = NULL;
      if (result->type == AOP_SOF)
        xsave = saveXIfSurv (ic);
      mc6800_setupXForAop (result);
      mc6800_storeRegToAop (acc, result, 0);
      if (xsave)
        restoreX (xsave);
      mc6800_pullAccs (pushedaccs);
    }
  else if (cond && IC_TRUE (ifx))
    mc6800_emitBranch ("jmp", IC_TRUE (ifx));
  else if (!cond && IC_FALSE (ifx))
    mc6800_emitBranch ("jmp", IC_FALSE (ifx));
  return true;
}

static void
genCmpEQorNE_JumpX (iCode *ic, iCode *ifx, asmop *left, asmop *right)
{
  wassert (IS_AOP_X (left));

  if (IS_AOP_D (right))
    {
      asmop *tmp = mc6800_allocTempAop (2);
      mc6800_storeRegToAop (mc6800_reg_d, tmp, 0);
      mc6800_emitOpw_o ("cpx", tmp, 0);
      mc6800_freeTempAop (tmp);
    }
  else if (right->type == AOP_SOF)
    {
      // X is also the stack base.
      asmop *saved = mc6800_allocTempAop (2);
      mc6800_storeRegToAop (mc6800_reg_x, saved, 0);
      mc6800_reg_x->isFree = true;
      mc6800_setupXForAop (right);
      mc6800_loadRegFromAop (mc6800_reg_x, right, 0);
      if (mc6800_regDead (X_IDX, ic))
        mc6800_emitOpw_o ("cpx", saved, 0);
      else
        {
          // Restore X before CPX. LDX changes Z.
          asmop *tmp = mc6800_allocTempAop (2);
          mc6800_storeRegToAop (mc6800_reg_x, tmp, 0);
          mc6800_loadRegFromAop (mc6800_reg_x, saved, 0);
          mc6800_emitOpw_o ("cpx", tmp, 0);
          mc6800_freeTempAop (tmp);
        }
      mc6800_freeTempAop (saved);
    }
  else
    mc6800_emitOpw_o ("cpx", right, 0);

  if (mc6800_regDead (X_IDX, ic))
    mc6800_reg_x->isFree = true;

  symbol *next = mc6800_newTempLabel ();
  if ((ic->op == EQ_OP && IC_TRUE (ifx)) || (ic->op == NE_OP && IC_FALSE (ifx)))
    mc6800_emitBranch ("bne", next);
  else
    mc6800_emitBranch ("beq", next);
  if (IC_TRUE (ifx))
    mc6800_emitBranch ("jmp", IC_TRUE (ifx));
  else
    mc6800_emitBranch ("jmp", IC_FALSE (ifx));
  mc6800_emitLabel (next);
}

static void
genCmpEQorNE_Jump1 (iCode *ic, iCode *ifx, asmop *left, asmop *right)
{
  asmop *xsave = NULL;
  if (left->type == AOP_SOF || right->type == AOP_SOF)
    xsave = saveXIfSurv (ic);

  if (right->type == AOP_REG)
    mc6800_emitOp ("cba", MODE_INH, "");
  else if (left->type == AOP_REG)
    {
      reg_info *acc = left->aopu.aop_reg[0];
      mc6800_setupXForAop (right);
      if (mc6800_aopIsLitVal (right, 0, 1, 0))
        mc6800_emitOpWithAcc ("tst", acc, MODE_INH, "");
      else
        mc6800_accopWithAop ("cmp", acc, right, 0);
    }
  else
    {
      struct xbases xbases;
      reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_D);
      int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
      mc6800_setupXBases (&xbases, left, right, NULL);

      mc6800_switchXToAop (&xbases, left);
      mc6800_loadRegFromAop (acc, left, 0);
      if (!mc6800_aopIsLitVal (right, 0, 1, 0))
        {
          mc6800_switchXToAop (&xbases, right);
          mc6800_accopWithAop ("cmp", acc, right, 0);
        }

      // PUL preserves Z.
      mc6800_pullAccs (pushedaccs);
      mc6800_freeXBases (&xbases);
    }

  symbol *next = mc6800_newTempLabel ();
  if ((ic->op == EQ_OP && IC_TRUE (ifx)) || (ic->op == NE_OP && IC_FALSE (ifx)))
    mc6800_emitBranch ("bne", next);
  else
    mc6800_emitBranch ("beq", next);
  if (xsave)
    mc6800_loadRegFromAop (mc6800_reg_x, xsave, 0);
  if (IC_TRUE (ifx))
    mc6800_emitBranch ("jmp", IC_TRUE (ifx));
  else
    mc6800_emitBranch ("jmp", IC_FALSE (ifx));
  mc6800_emitLabel (next);
  if (xsave)
    restoreX (xsave);
}

static void
genCmpEQorNE_JumpD (iCode *ic, iCode *ifx, asmop *left, asmop *right)
{
  asmop *xsave = NULL;
  if (right->type == AOP_SOF)
    xsave = saveXIfSurv (ic);

  wassert (IS_AOP_D (left));

  symbol *done = mc6800_newTempLabel ();

  mc6800_setupXForAop (right);
  if (mc6800_aopIsLitVal (right, 0, 1, 0))
    mc6800_emitOp ("tstb", MODE_INH, "");
  else
    mc6800_accopWithAop ("cmp", mc6800_reg_b, right, 0);
  mc6800_emitBranch ("bne", done);
  if (mc6800_aopIsLitVal (right, 1, 1, 0))
    mc6800_emitOp ("tsta", MODE_INH, "");
  else
    mc6800_accopWithAop ("cmp", mc6800_reg_a, right, 1);
  mc6800_emitLabel (done);

  symbol *next = mc6800_newTempLabel ();
  if ((ic->op == EQ_OP && IC_TRUE (ifx)) || (ic->op == NE_OP && IC_FALSE (ifx)))
    mc6800_emitBranch ("bne", next);
  else
    mc6800_emitBranch ("beq", next);
  if (xsave)
    mc6800_loadRegFromAop (mc6800_reg_x, xsave, 0);
  if (IC_TRUE (ifx))
    mc6800_emitBranch ("jmp", IC_TRUE (ifx));
  else
    mc6800_emitBranch ("jmp", IC_FALSE (ifx));
  mc6800_emitLabel (next);
  if (xsave)
    restoreX (xsave);
}

// Example: 32-bit comparison
//   ldx  left+2
//   cpx  right+2    ; omit for zero
//   bne  unequal
//   ldx  left
//   cpx  right      ; omit for zero
static void
genCmpEQorNE_JumpWords (iCode *ic, iCode *ifx, asmop *left, asmop *right)
{
  struct xbases xbases;
  symbol *equal = mc6800_newTempLabel ();
  symbol *unequal = mc6800_newTempLabel ();
  symbol *target = IC_TRUE (ifx);
  if (!target)
    target = IC_FALSE (ifx);

  mc6800_setupXBases (&xbases, left, right, NULL);

  for (int offset = 0; offset < left->size; offset += 2)
    {
      // ldx left
      mc6800_switchXToAop (&xbases, left);
      mc6800_loadRegFromAop (mc6800_reg_x, left, offset);

      // cpx right
      if (!mc6800_aopIsLitVal (right, offset, 2, 0))
        mc6800_emitOpw_o ("cpx", right, offset);
      mc6800_reg_x->isFree = true;

      // bne unequal
      if (offset + 2 < left->size)
        mc6800_emitBranch ("bne", unequal);
    }

  // Jump if equal.
  if ((ic->op == EQ_OP && IC_TRUE (ifx)) || (ic->op == NE_OP && IC_FALSE (ifx)))
    {
      mc6800_emitBranch ("bne", unequal);
      mc6800_emitBranch ("jmp", target);
      mc6800_emitLabel (unequal);
    }
  else
    {
      mc6800_emitBranch ("beq", equal);
      mc6800_emitLabel (unequal);
      mc6800_emitBranch ("jmp", target);
      mc6800_emitLabel (equal);
    }
  mc6800_freeXBases (&xbases);
}

// Example: 16-bit comparison
//   lda  left+1
//   cmp  right+1    ; may omit for zero
//   bne  done
//   lda  left
//   cmp  right      ; may omit for zero
// done:
//   Z = (left == right)
static void
genCmpEQorNE_JumpBytes (iCode *ic, iCode *ifx, asmop *left, asmop *right)
{
  asmop *xsave = NULL;
  if (left->type == AOP_SOF || right->type == AOP_SOF)
    xsave = saveXIfSurv (ic);

  symbol *done = mc6800_newTempLabel ();

  struct xbases xbases;
  reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_D);
  int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
  mc6800_setupXBases (&xbases, left, right, NULL);

  for (int offset = 0; offset < left->size; offset++)
    {
      // lda left
      mc6800_switchXToAop (&xbases, left);
      mc6800_loadRegFromAop (acc, left, offset);

      // cmp right
      // For multi-byte stack operands, X must address right at every exit.
      if ((left->type == AOP_SOF && right->type == AOP_SOF)
          || !mc6800_aopIsLitVal (right, offset, 1, 0))
        {
          mc6800_switchXToAop (&xbases, right);
          mc6800_accopWithAop ("cmp", acc, right, offset);
        }

      // bne done
      if (offset + 1 < left->size)
        mc6800_emitBranch ("bne", done);
    }
  mc6800_emitLabel (done);

  // PUL preserves Z.
  mc6800_pullAccs (pushedaccs);
  mc6800_freeXBases (&xbases);
  symbol *next = mc6800_newTempLabel ();
  if ((ic->op == EQ_OP && IC_TRUE (ifx)) || (ic->op == NE_OP && IC_FALSE (ifx)))
    mc6800_emitBranch ("bne", next);
  else
    mc6800_emitBranch ("beq", next);
  if (xsave)
    mc6800_loadRegFromAop (mc6800_reg_x, xsave, 0);
  if (IC_TRUE (ifx))
    mc6800_emitBranch ("jmp", IC_TRUE (ifx));
  else
    mc6800_emitBranch ("jmp", IC_FALSE (ifx));
  mc6800_emitLabel (next);
  if (xsave)
    restoreX (xsave);
}

static void
genCmpEQorNE_Jump (iCode *ic, iCode *ifx, asmop *left, asmop *right)
{
  if (left->size == 1)
    genCmpEQorNE_Jump1 (ic, ifx, left, right);
  else if (IS_AOP_D (left))
    genCmpEQorNE_JumpD (ic, ifx, left, right);
  else if (IS_AOP_X (left))
    genCmpEQorNE_JumpX (ic, ifx, left, right);
  else if (left->size % 2 == 0 && right->type != AOP_SOF && mc6800_regDead (X_IDX, ic))
    genCmpEQorNE_JumpWords (ic, ifx, left, right);
  else
    genCmpEQorNE_JumpBytes (ic, ifx, left, right);
}

static void
genCmpEQorNE_ValueX (iCode *ic, asmop *left, asmop *right)
{
  wassert (IS_AOP_X (left));
  symbol *done = mc6800_newTempLabel ();

  asmop *result = AOP (IC_RESULT (ic));
  reg_info *acc = mc6800_chooseResultAcc (ic);
  int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
  asmop *saved = NULL;

  if (IS_AOP_D (right))
    {
      // Save D before CLR.
      asmop *tmp = mc6800_allocTempAop (2);
      mc6800_storeRegToAop (mc6800_reg_d, tmp, 0);
      mc6800_emitOpWithAcc ("clr", acc, MODE_INH, "");
      mc6800_emitOpw_o ("cpx", tmp, 0);
      mc6800_freeTempAop (tmp);
    }
  else if (right->type == AOP_SOF)
    {
      saved = mc6800_allocTempAop (2);
      mc6800_storeRegToAop (mc6800_reg_x, saved, 0);
      mc6800_reg_x->isFree = true;
      mc6800_setupXForAop (right);
      mc6800_loadRegFromAop (mc6800_reg_x, right, 0);
      mc6800_emitOpWithAcc ("clr", acc, MODE_INH, "");
      mc6800_emitOpw_o ("cpx", saved, 0);
    }
  else
    {
      mc6800_emitOpWithAcc ("clr", acc, MODE_INH, "");
      mc6800_emitOpw_o ("cpx", right, 0);
    }

  if (ic->op == EQ_OP)
    mc6800_emitBranch ("bne", done);
  else
    mc6800_emitBranch ("beq", done);
  mc6800_emitOpWithAcc ("inc", acc, MODE_INH, "");
  mc6800_emitLabel (done);

  // Restore X after the store.
  if (mc6800_regDead (X_IDX, ic))
    mc6800_reg_x->isFree = true;
  else if (result->type == AOP_SOF)
    {
      if (!saved)
        {
          saved = mc6800_allocTempAop (2);
          mc6800_storeRegToAop (mc6800_reg_x, saved, 0);
        }
      mc6800_reg_x->isFree = true;
    }
  mc6800_setupXForAop (result);
  mc6800_storeRegToAop (acc, result, 0);
  if (saved)
    {
      if (!mc6800_regDead (X_IDX, ic))
        mc6800_loadRegFromAop (mc6800_reg_x, saved, 0);
      mc6800_freeTempAop (saved);
    }
  mc6800_pullAccs (pushedaccs);
}

static void
genCmpEQorNE_Value1 (iCode *ic, asmop *left, asmop *right)
{
  asmop *result = AOP (IC_RESULT (ic));
  asmop *xsave = NULL;
  if (left->type == AOP_SOF || right->type == AOP_SOF || result->type == AOP_SOF)
    xsave = saveXIfSurv (ic);
  reg_info *acc = mc6800_chooseResultAcc (ic);
  symbol *done = mc6800_newTempLabel ();

  // SBA destroys A.
  if (right->type == AOP_REG)
    {
      int pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_A | acc->mask);

      mc6800_emitOp ("sba", MODE_INH, "");
      if (acc == mc6800_reg_b)
        {
          mc6800_emitOp ("clrb", MODE_INH, "");
          if (ic->op == EQ_OP)
            mc6800_emitOp ("cmpa", MODE_IMM, "#0x01");
          else
            mc6800_emitOp ("nega", MODE_INH, "");
          mc6800_emitOp ("rolb", MODE_INH, "");
        }
      else if (ic->op == EQ_OP)
        {
          mc6800_emitOp ("nega", MODE_INH, "");
          mc6800_emitOp ("ldaa", MODE_IMM, "#0x01");
          mc6800_emitOp ("sbca", MODE_IMM, "#0x00");
        }
      else
        {
          mc6800_emitBranch ("beq", done);
          mc6800_emitOp ("ldaa", MODE_IMM, "#0x01");
          mc6800_emitLabel (done);
        }
      mc6800_setupXForAop (result);
      mc6800_storeRegToAop (acc, result, 0);
      mc6800_pullAccs (pushedaccs);
      if (xsave)
        restoreX (xsave);
      return;
    }

  reg_info *input = NULL;
  if (left->type == AOP_REG)
    input = left->aopu.aop_reg[0];
  reg_info *other = mc6800_reg_a;
  if (acc == mc6800_reg_a)
    other = mc6800_reg_b;

  struct xbases xbases;
  int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
  mc6800_setupXBases (&xbases, left, right, result);

  // Try shortcuts.

  // Compare _Bool with zero.
  //   ldab left
  //   eorb #1       ; EQ only
  if (left->op && IS_BOOL (operandType (left->op))
      && mc6800_aopIsLitVal (right, 0, 1, 0))
    {
      mc6800_switchXToAop (&xbases, left);
      mc6800_loadRegFromAop (acc, left, 0);
      if (ic->op == EQ_OP)
        mc6800_emitOpWithAcc ("eor", acc, MODE_IMM, "#0x01");
      goto storeResult;
    }

  // Compare with zero.
  //   clrb
  //   cmpb left     ; C = (left != 0)
  //   sbcb #0xff    ; EQ
  // or
  //   rolb          ; NE
  if (!input && mc6800_aopIsLitVal (right, 0, 1, 0))
    {
      mc6800_switchXToAop (&xbases, left);
      mc6800_emitOpWithAcc ("clr", acc, MODE_INH, "");
      mc6800_accopWithAop ("cmp", acc, left, 0);
      if (ic->op == EQ_OP)
        mc6800_emitOpWithAcc ("sbc", acc, MODE_IMM, "#0xff");
      else
        mc6800_emitOpWithAcc ("rol", acc, MODE_INH, "");
      goto storeResult;
    }

  // B = (left == 1)
  //   ldab left
  //   cmpb #1
  //   beq  done    ; B already holds 1
  //   clrb
  // done:
  if (ic->op == EQ_OP && mc6800_aopIsLitVal (right, 0, 1, 1))
    {
      mc6800_switchXToAop (&xbases, left);
      mc6800_loadRegFromAop (acc, left, 0);
      mc6800_emitOpWithAcc ("cmp", acc, MODE_IMM, "#0x01");
      mc6800_emitBranch ("beq", done);
      mc6800_emitOpWithAcc ("clr", acc, MODE_INH, "");
      mc6800_emitLabel (done);
      goto storeResult;
    }

  // B = (B != 0)
  //   negb
  //   ldab #0
  //   rolb
  if (ic->op == NE_OP && input == acc && mc6800_aopIsLitVal (right, 0, 1, 0))
    {
      mc6800_emitOpWithAcc ("neg", acc, MODE_INH, "");
      mc6800_emitOpWithAcc ("lda", acc, MODE_IMM, "#0x00");
      mc6800_emitOpWithAcc ("rol", acc, MODE_INH, "");
      goto storeResult;
    }

  // B = (A == 0)
  //   clrb
  //   cmpa #1      ; C = (A == 0)
  //   rolb
  if (ic->op == EQ_OP && input == other && mc6800_aopIsLitVal (right, 0, 1, 0))
    {
      mc6800_emitOpWithAcc ("clr", acc, MODE_INH, "");
      mc6800_emitOpWithAcc ("cmp", input, MODE_IMM, "#0x01");
      mc6800_emitOpWithAcc ("rol", acc, MODE_INH, "");
      goto storeResult;
    }

  // B = (A != 0), A survives
  //   tab
  //   beq  done    ; B already holds 0
  //   ldab #1
  // done:
  if (ic->op == NE_OP && input == other && !mc6800_regDead (other->rIdx, ic)
      && mc6800_aopIsLitVal (right, 0, 1, 0))
    {
      mc6800_loadRegFromAop (acc, left, 0);
      mc6800_emitBranch ("beq", done);
      mc6800_emitOpWithAcc ("lda", acc, MODE_IMM, "#0x01");
      mc6800_emitLabel (done);
      goto storeResult;
    }

  // Common case.
  if (input == other && !mc6800_regDead (other->rIdx, ic))
    {
      // Preserve input.
      mc6800_switchXToAop (&xbases, right);
      mc6800_emitOpWithAcc ("clr", acc, MODE_INH, "");
      if (mc6800_aopIsLitVal (right, 0, 1, 0))
        mc6800_emitOpWithAcc ("tst", input, MODE_INH, "");
      else
        mc6800_accopWithAop ("cmp", input, right, 0);
      if (ic->op == EQ_OP)
        mc6800_emitBranch ("bne", done);
      else
        mc6800_emitBranch ("beq", done);
      mc6800_emitOpWithAcc ("inc", acc, MODE_INH, "");
      mc6800_emitLabel (done);
    }
  else if (input != acc && mc6800_regDead (other->rIdx, ic))
    {
      // Two accumulators. Subtract in other, rotate C into acc.
      mc6800_switchXToAop (&xbases, left);
      mc6800_loadRegFromAop (other, left, 0);
      mc6800_switchXToAop (&xbases, right);
      mc6800_emitOpWithAcc ("clr", acc, MODE_INH, "");
      if (!mc6800_aopIsLitVal (right, 0, 1, 0))
        mc6800_accopWithAop ("sub", other, right, 0);
      if (ic->op == EQ_OP)
        mc6800_emitOpWithAcc ("cmp", other, MODE_IMM, "#0x01");
      else
        mc6800_emitOpWithAcc ("neg", other, MODE_INH, "");
      mc6800_emitOpWithAcc ("rol", acc, MODE_INH, "");
    }
  else
    {
      // One accumulator.
      mc6800_switchXToAop (&xbases, left);
      mc6800_loadRegFromAop (acc, left, 0);
      if (!mc6800_aopIsLitVal (right, 0, 1, 0))
        {
          mc6800_switchXToAop (&xbases, right);
          mc6800_accopWithAop ("sub", acc, right, 0);
        }
      else if (input == acc && ic->op == NE_OP)
        mc6800_emitOpWithAcc ("tst", acc, MODE_INH, "");

      if (ic->op == EQ_OP)
        {
          mc6800_emitOpWithAcc ("neg", acc, MODE_INH, "");
          mc6800_emitOpWithAcc ("lda", acc, MODE_IMM, "#0x01");
          mc6800_emitOpWithAcc ("sbc", acc, MODE_IMM, "#0x00");
        }
      else
        {
          mc6800_emitBranch ("beq", done);
          mc6800_emitOpWithAcc ("lda", acc, MODE_IMM, "#0x01");
          mc6800_emitLabel (done);
        }
    }

storeResult:
  mc6800_switchXToAop (&xbases, result);
  mc6800_storeRegToAop (acc, result, 0);
  mc6800_pullAccs (pushedaccs);
  mc6800_freeXBases (&xbases);
  if (xsave)
    restoreX (xsave);
}

static void
genCmpEQorNE_ValueD (iCode *ic, asmop *left, asmop *right)
{
  asmop *result = AOP (IC_RESULT (ic));
  asmop *xsave = NULL;
  if (right->type == AOP_SOF || result->type == AOP_SOF)
    xsave = saveXIfSurv (ic);
  reg_info *acc = mc6800_chooseResultAcc (ic);

  // Shortcut: compare D with zero.
  //   aba
  //   adca #0xff    ; C = (D != 0)
  //   ldab #0
  //   sbcb #0xff    ; EQ
  // or
  //   rolb          ; NE
  if (mc6800_aopIsLitVal (right, 0, 2, 0))
    {
      int pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_A | acc->mask);
      mc6800_emitOp ("aba", MODE_INH, "");
      mc6800_emitOp ("adca", MODE_IMM, "#0xff");
      mc6800_emitOpWithAcc ("lda", acc, MODE_IMM, "#0x00");
      if (ic->op == EQ_OP)
        mc6800_emitOpWithAcc ("sbc", acc, MODE_IMM, "#0xff");
      else
        mc6800_emitOpWithAcc ("rol", acc, MODE_INH, "");
      mc6800_setupXForAop (result);
      mc6800_storeRegToAop (acc, result, 0);
      mc6800_pullAccs (pushedaccs);
      if (xsave)
        restoreX (xsave);
      return;
    }

  symbol *unequal = mc6800_newTempLabel ();
  symbol *done = mc6800_newTempLabel ();
  int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
  mc6800_setupXForAop (right);

  // Compare the byte in the result accumulator first.
  int first = 0;
  if (acc == mc6800_reg_a)
    first = 1;
  int second = 1 - first;
  reg_info *other = left->aopu.aop_reg[second];

  if (mc6800_aopIsLitVal (right, first, 1, 0))
    mc6800_emitOpWithAcc ("tst", acc, MODE_INH, "");
  else
    mc6800_accopWithAop ("sub", acc, right, first);
  mc6800_emitBranch ("bne", unequal);

  // First byte matches. acc is zero.
  if (ic->op == EQ_OP)
    mc6800_emitOpWithAcc ("inc", acc, MODE_INH, "");

  // acc now holds the result for equal operands.
  if (mc6800_aopIsLitVal (right, second, 1, 0))
    mc6800_emitOpWithAcc ("tst", other, MODE_INH, "");
  else if (ic->op == EQ_OP && mc6800_aopIsLitVal (right, second, 1, 1))
    mc6800_emitOp ("cba", MODE_INH, "");
  else
    mc6800_accopWithAop ("cmp", other, right, second);
  mc6800_emitBranch ("beq", done);

  mc6800_emitLabel (unequal);
  if (ic->op == EQ_OP)
    mc6800_emitOpWithAcc ("clr", acc, MODE_INH, "");
  else
    mc6800_emitOpWithAcc ("lda", acc, MODE_IMM, "#0x01");
  mc6800_emitLabel (done);

  mc6800_setupXForAop (result);
  mc6800_storeRegToAop (acc, result, 0);
  mc6800_pullAccs (pushedaccs);
  if (xsave)
    restoreX (xsave);
}

// Example: 32-bit comparison
//   ldx  left+2
//   cpx  right+2    ; omit for zero
//   bne  unequal
//   ldx  left
//   cpx  right      ; omit for zero
static void
genCmpEQorNE_ValueWords (iCode *ic, asmop *left, asmop *right)
{
  struct xbases xbases;
  symbol *equal = mc6800_newTempLabel ();
  symbol *unequal = mc6800_newTempLabel ();
  asmop *result = AOP (IC_RESULT (ic));
  reg_info *acc = mc6800_chooseResultAcc (ic);
  int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
  mc6800_setupXBases (&xbases, left, right, result);
  mc6800_emitOpWithAcc ("clr", acc, MODE_INH, "");

  for (int offset = 0; offset < left->size; offset += 2)
    {
      // ldx left
      mc6800_switchXToAop (&xbases, left);
      mc6800_loadRegFromAop (mc6800_reg_x, left, offset);

      // cpx right
      if (!mc6800_aopIsLitVal (right, offset, 2, 0))
        mc6800_emitOpw_o ("cpx", right, offset);
      mc6800_reg_x->isFree = true;

      // bne unequal
      if (offset + 2 < left->size)
        mc6800_emitBranch ("bne", unequal);
    }

  if (ic->op == EQ_OP)
    {
      mc6800_emitBranch ("bne", unequal);
      mc6800_emitOpWithAcc ("inc", acc, MODE_INH, "");
      mc6800_emitLabel (unequal);
    }
  else
    {
      mc6800_emitBranch ("beq", equal);
      mc6800_emitLabel (unequal);
      mc6800_emitOpWithAcc ("inc", acc, MODE_INH, "");
      mc6800_emitLabel (equal);
    }

  mc6800_switchXToAop (&xbases, result);
  mc6800_storeRegToAop (acc, result, 0);
  mc6800_pullAccs (pushedaccs);
  mc6800_freeXBases (&xbases);
}

static void
genCmpEQorNE_ValueBytes (iCode *ic, asmop *left, asmop *right)
{
  struct xbases xbases;
  symbol *earlyExit = mc6800_newTempLabel ();
  symbol *done = mc6800_newTempLabel ();
  asmop *result = AOP (IC_RESULT (ic));
  asmop *xsave = NULL;
  if (left->type == AOP_SOF || right->type == AOP_SOF || result->type == AOP_SOF)
    xsave = saveXIfSurv (ic);
  reg_info *acc = mc6800_chooseResultAcc (ic);
  int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
  mc6800_setupXBases (&xbases, left, right, result);

  // Shortcut: left == 1.
  if (ic->op == EQ_OP && right->type == AOP_LIT && mc6800_aopIsLitVal (right, 0, right->size, 1))
    {
      mc6800_switchXToAop (&xbases, left);
      // All upper bytes must be zero.
      mc6800_loadRegFromAop (acc, left, 1);
      for (int offset = 2; offset < left->size; offset++)
        mc6800_accopWithAop ("ora", acc, left, offset);
      mc6800_emitBranch ("bne", earlyExit);

      // The low byte already holds 1 on a match.
      mc6800_loadRegFromAop (acc, left, 0);
      mc6800_emitOpWithAcc ("cmp", acc, MODE_IMM, "#0x01");
      mc6800_emitBranch ("beq", done);
      mc6800_emitLabel (earlyExit);
      mc6800_emitOpWithAcc ("clr", acc, MODE_INH, "");
      mc6800_emitLabel (done);
      goto storeResult;
    }

  // Shortcut: compare with zero.
  if (right->type == AOP_LIT && mc6800_aopIsLitVal (right, 0, right->size, 0))
    {
      mc6800_switchXToAop (&xbases, left);
      mc6800_loadRegFromAop (acc, left, 0);
      for (int offset = 1; offset < left->size; offset++)
        mc6800_accopWithAop ("ora", acc, left, offset);
    }
  else
    {
      // Common case.
      // Example: 16-bit comparison
      //   lda  left+1
      //   sub  right+1    ; may omit for zero
      //   bne  earlyExit
      //   lda  left
      //   sub  right      ; may omit for zero
      for (int offset = 0; offset < left->size; offset++)
        {
          // lda left
          mc6800_switchXToAop (&xbases, left);
          mc6800_loadRegFromAop (acc, left, offset);

          // sub right
          // For multi-byte stack operands, X must address right at every exit.
          if ((left->type == AOP_SOF && right->type == AOP_SOF)
              || !mc6800_aopIsLitVal (right, offset, 1, 0))
            {
              mc6800_switchXToAop (&xbases, right);
              mc6800_accopWithAop ("sub", acc, right, offset);
            }

          // bne earlyExit
          if (offset + 1 < left->size)
            mc6800_emitBranch ("bne", earlyExit);
        }
    }

  if (ic->op == EQ_OP)
    {
      // earlyExit: Acc holds zero iff all bytes match.
      mc6800_emitLabel (earlyExit);
      mc6800_emitOpWithAcc ("neg", acc, MODE_INH, "");
      mc6800_emitOpWithAcc ("lda", acc, MODE_IMM, "#0x01");
      mc6800_emitOpWithAcc ("sbc", acc, MODE_IMM, "#0x00");
    }
  else
    {
      // beq done         ; Acc already holds zero
      // earlyExit:
      //   lda #1
      // done:
      mc6800_emitBranch ("beq", done);
      mc6800_emitLabel (earlyExit);
      mc6800_emitOpWithAcc ("lda", acc, MODE_IMM, "#0x01");
      mc6800_emitLabel (done);
    }

storeResult:
  mc6800_switchXToAop (&xbases, result);
  mc6800_storeRegToAop (acc, result, 0);
  mc6800_pullAccs (pushedaccs);
  mc6800_freeXBases (&xbases);
  if (xsave)
    restoreX (xsave);
}

static void
genCmpEQorNE_Value (iCode *ic, asmop *left, asmop *right)
{
  if (left->size == 1)
    genCmpEQorNE_Value1 (ic, left, right);
  else if (IS_AOP_D (left))
    genCmpEQorNE_ValueD (ic, left, right);
  else if (IS_AOP_X (left))
    genCmpEQorNE_ValueX (ic, left, right);
  else if (left->size % 2 == 0 && right->type != AOP_SOF && mc6800_regDead (X_IDX, ic))
    genCmpEQorNE_ValueWords (ic, left, right);
  else
    genCmpEQorNE_ValueBytes (ic, left, right);
}

void
mc6800_genCmpEQorNE (iCode *ic, iCode *ifx)
{
  asmop *ltmp = NULL;
  asmop *rtmp = NULL;

  D (emitcode (";     genCmpEQorNE", "(%s)", getTableEntry (ic->op)->printName));

  mc6800_aopOp (IC_LEFT (ic), ic, false);
  mc6800_aopOp (IC_RIGHT (ic), ic, false);
  if (!ifx)
    mc6800_aopOp (IC_RESULT (ic), ic, true);
  asmop *left = AOP (IC_LEFT (ic));
  asmop *right = AOP (IC_RIGHT (ic));

  wassert (left->size == right->size);
  wassert (!(left->regmask & right->regmask));
  wassert (left->type != AOP_XPTR && right->type != AOP_XPTR);

  // Prefer X on the left for CPX.
  if (IS_AOP_X (right) || mc6800_rhsPriority (left) > mc6800_rhsPriority (right))
    {
      asmop *tmp = left;
      left = right;
      right = tmp;
    }

  if (genCmpEQorNE_Shortcut (ic, ifx, left, right))
    goto releaseAsmop;

  // Materialize stack addresses.
  if (left->type == AOP_STL)
    {
      ltmp = mc6800_stlToTemp (ic, left);
      left = ltmp;
    }
  if (right->type == AOP_STL)
    {
      rtmp = mc6800_stlToTemp (ic, right);
      right = rtmp;
    }

  // A stack address is now a direct operand.
  if (ltmp && mc6800_rhsPriority (left) > mc6800_rhsPriority (right))
    {
      asmop *tmp = left;
      left = right;
      right = tmp;
    }

  wassert (!IS_AOP_X (right));
  wassert (right->type != AOP_REG || left->type == AOP_REG);
  wassert (right->type != AOP_SOF || left->type == AOP_REG || left->type == AOP_SOF);

  if (ifx)
    genCmpEQorNE_Jump (ic, ifx, left, right);
  else
    genCmpEQorNE_Value (ic, left, right);

releaseAsmop:
  if (rtmp)
    mc6800_freeTempAop (rtmp);
  if (ltmp)
    mc6800_freeTempAop (ltmp);
  mc6800_freeAsmop (IC_RIGHT (ic), NULL);
  mc6800_freeAsmop (IC_LEFT (ic), NULL);
  if (ifx)
    ifx->generated = 1;
  else
    mc6800_freeAsmop (IC_RESULT (ic), NULL);
}

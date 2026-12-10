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
/* isLiteralBit - test if lit == 2^n                               */
/*-----------------------------------------------------------------*/
static int
isLiteralBit (unsigned long long lit)
{
  return powof2 (lit);
}

/*-----------------------------------------------------------------*/
/* mc6800_genAnd  - code for and                                          */
/*-----------------------------------------------------------------*/
void
mc6800_genAnd (iCode * ic, iCode * ifx)
{
  operand *left, *right, *result;
  int size, offset = 0;
  unsigned long long lit = 0ll;
  int bitpos = -1;
  int pushedaccs;
  reg_info *acc;
  struct xbases xbases;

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

  size = (AOP_SIZE (left) >= AOP_SIZE (right)) ? AOP_SIZE (left) : AOP_SIZE (right);

  if (AOP_TYPE (right) == AOP_LIT)
    {
      lit = ullFromVal (AOP (right)->aopu.aop_lit);
      if (size == 1)
        lit &= 0xff;
      else if (size == 2)
        lit &= 0xffff;
      else if (size == 4)
        lit &= 0xffffffff;
      else if (size == 8)
        lit &= 0xffffffffffffffff;
      bitpos = isLiteralBit (lit);
    }

  if (AOP_TYPE (result) == AOP_CRY && AOP_TYPE (right) == AOP_LIT)
    {
      if (bitpos >= 0 && (bitpos & 7) == 7 && (bitpos >> 3) < AOP_SIZE (left) && !IS_AOP_X (AOP (left)))
        {
          mc6800_setupXForAop (AOP (left));
          mc6800_rmwWithAop ("tst", AOP (left), bitpos >> 3);
          mc6800_genIfxJump (ifx, "n");
          goto release;
        }
    }

  if (AOP_TYPE (result) == AOP_CRY && size == 1 && (IS_AOP_A (AOP (left)) || IS_AOP_A (AOP (right))))
    {
      if (IS_AOP_A (AOP (left)))
        {
          mc6800_setupXForAop (AOP (right));
          mc6800_accopWithAop ("bit", mc6800_reg_a, AOP (right), 0);
        }
      else
        {
          mc6800_setupXForAop (AOP (left));
          mc6800_accopWithAop ("bit", mc6800_reg_a, AOP (left), 0);
        }
      mc6800_genIfxJump (ifx, "a");
      goto release;
    }

  if (AOP_TYPE (result) == AOP_CRY)
    {
      symbol *tlbl = NULL;

      pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_A);
      if (IS_AOP_WITH_A (AOP (left)))
        mc6800_useReg (mc6800_reg_a);
      mc6800_setupXBases (&xbases, AOP (left), AOP (right), NULL);

      offset = 0;
      while (size--)
        {
          if (AOP_TYPE (right) == AOP_LIT && mc6800_aopIsLitVal (AOP (right), offset, 1, 0))
            {
              /* do nothing */
            }
          else if (AOP_TYPE (right) == AOP_LIT && mc6800_aopIsLitVal (AOP (right), offset, 1, 0xff) && !IS_AOP_X (AOP (left)))
            {
              mc6800_switchXToAop (&xbases, AOP (left));
              mc6800_rmwWithAop ("tst", AOP (left), offset);
              if (size)
                {
                  if (!tlbl && !mc6800_regallocDryRun ())
                    tlbl = newiTempLabel (NULL);
                  mc6800_emitBranch ("bne", tlbl);
                }
            }
          else if (IS_AOP_D (AOP (left)) && offset == 0)
            {
              mc6800_switchXToAop (&xbases, AOP (right));
              mc6800_accopWithAop ("bit", mc6800_reg_b, AOP (right), offset);
              if (size)
                {
                  if (!tlbl && !mc6800_regallocDryRun ())
                    tlbl = newiTempLabel (NULL);
                  mc6800_emitBranch ("bne", tlbl);
                }
            }
          else
            {
              mc6800_switchXToAop (&xbases, AOP (left));
              mc6800_loadRegFromAop (mc6800_reg_a, AOP (left), offset);
              mc6800_switchXToAop (&xbases, AOP (right));
              mc6800_accopWithAop ("bit", mc6800_reg_a, AOP (right), offset);
              mc6800_freeReg (mc6800_reg_a);
              if (size)
                {
                  if (!tlbl && !mc6800_regallocDryRun ())
                    tlbl = newiTempLabel (NULL);
                  mc6800_emitBranch ("bne", tlbl);
                }
            }
          offset++;
        }
      mc6800_freeXBases (&xbases);
      if (tlbl)
        {
          mc6800_emitLabel (tlbl);
          mc6800_dirtyReg (mc6800_reg_x, false);
        }

      mc6800_pullAccs (pushedaccs);

      if (ifx)
        mc6800_genIfxJump (ifx, "a");
      goto release;
    }

  size = AOP_SIZE (result);

  {
    int candidates = MC6800MASK_D & ~(AOP (left)->regmask | AOP (right)->regmask);

    if (candidates)
      acc = mc6800_chooseAcc (ic, candidates);
    else
      {
        acc = IS_AOP_WITH_B (AOP (right)) ? mc6800_reg_a : mc6800_reg_b;
        if (AOP (left)->regmask & acc->mask)
          mc6800_useReg (acc);
      }
  }
  pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
  mc6800_setupXBases (&xbases, AOP (left), AOP (right), AOP (result));

  offset = 0;
  while (size--)
    {
      if (mc6800_aopIsLitVal (left->aop, offset, 1, 0x00) || mc6800_aopIsLitVal (right->aop, offset, 1, 0x00))
        {
          mc6800_switchXToAop (&xbases, AOP (result));
          mc6800_storeConstToAop (0, AOP (result), offset, acc);
        }
      else if (!mc6800_aopIsLitVal (right->aop, offset, 1, 0xff) || !mc6800_sameRegs (AOP (left), AOP (result)))
        {
          reg_info *reg = acc;

          if (AOP_TYPE (result) == AOP_REG && !IS_AOP_X (AOP (result))
              && !(AOP (right)->regmask & AOP (result)->regmask))
            reg = AOP (result)->aopu.aop_reg[offset];
          else if (AOP_TYPE (left) == AOP_REG && !IS_AOP_X (AOP (left))
                   && mc6800_regDead (AOP (left)->aopu.aop_reg[offset]->rIdx, ic))
            reg = AOP (left)->aopu.aop_reg[offset];
          mc6800_switchXToAop (&xbases, AOP (left));
          mc6800_loadRegFromAop (reg, AOP (left), offset);
          if (!mc6800_aopIsLitVal (right->aop, offset, 1, 0xff))
            {
              mc6800_switchXToAop (&xbases, AOP (right));
              mc6800_accopWithAop ("and", reg, AOP (right), offset);
              mc6800_dirtyReg (reg, false);
            }
          mc6800_switchXToAop (&xbases, AOP (result));
          mc6800_storeRegToAop (reg, AOP (result), offset);
          if (!(AOP (result)->regmask & reg->mask))
            mc6800_freeReg (reg);
        }
      offset++;
    }

  mc6800_freeXBases (&xbases);
  mc6800_pullAccs (pushedaccs);

release:
  mc6800_freeAsmop (left, NULL, ic, true);
  mc6800_freeAsmop (right, NULL, ic, true);
  mc6800_freeAsmop (result, NULL, ic, true);
}

/*-----------------------------------------------------------------*/
/* mc6800_genOr  - code for or                                            */
/*-----------------------------------------------------------------*/
void
mc6800_genOr (iCode * ic, iCode * ifx)
{
  operand *left, *right, *result;
  int size, offset = 0;
  int pushedaccs;
  reg_info *acc;
  struct xbases xbases;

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
  if (AOP_TYPE (right) == AOP_REG && !IS_AOP_WITH_A (AOP (left)))
    {
      operand *tmp = right;
      right = left;
      left = tmp;
    }

  size = (AOP_SIZE (left) >= AOP_SIZE (right)) ? AOP_SIZE (left) : AOP_SIZE (right);

  if (AOP_TYPE (result) == AOP_CRY)
    {
      symbol *tlbl = NULL;

      pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_A | (IS_AOP_D (AOP (left)) ? MC6800MASK_B : 0));
      if (IS_AOP_WITH_A (AOP (left)))
        mc6800_useReg (mc6800_reg_a);
      if (IS_AOP_D (AOP (left)))
        mc6800_useReg (mc6800_reg_b);
      mc6800_setupXBases (&xbases, AOP (left), AOP (right), NULL);

      offset = 0;
      while (size--)
        {
          if (AOP_TYPE (right) == AOP_LIT && mc6800_aopIsLitVal (AOP (right), offset, 1, 0) && !IS_AOP_X (AOP (left)))
            {
              mc6800_switchXToAop (&xbases, AOP (left));
              mc6800_rmwWithAop ("tst", AOP (left), offset);
              if (size)
                {
                  if (!tlbl && !mc6800_regallocDryRun ())
                    tlbl = newiTempLabel (NULL);
                  mc6800_emitBranch ("bne", tlbl);
                }
            }
          else if (IS_AOP_D (AOP (left)) && offset == 0)
            {
              mc6800_switchXToAop (&xbases, AOP (right));
              mc6800_accopWithAop ("ora", mc6800_reg_b, AOP (right), offset);
              mc6800_dirtyReg (mc6800_reg_b, false);
              if (size)
                {
                  if (!tlbl && !mc6800_regallocDryRun ())
                    tlbl = newiTempLabel (NULL);
                  mc6800_emitBranch ("bne", tlbl);
                }
            }
          else
            {
              mc6800_switchXToAop (&xbases, AOP (left));
              mc6800_loadRegFromAop (mc6800_reg_a, AOP (left), offset);
              mc6800_switchXToAop (&xbases, AOP (right));
              mc6800_accopWithAop ("ora", mc6800_reg_a, AOP (right), offset);
              mc6800_freeReg (mc6800_reg_a);
              if (size)
                {
                  if (!tlbl && !mc6800_regallocDryRun ())
                    tlbl = newiTempLabel (NULL);
                  mc6800_emitBranch ("bne", tlbl);
                }
            }
          offset++;
        }
      mc6800_freeXBases (&xbases);
      if (tlbl)
        {
          mc6800_emitLabel (tlbl);
          mc6800_dirtyReg (mc6800_reg_x, false);
        }

      mc6800_pullAccs (pushedaccs);

      if (ifx)
        mc6800_genIfxJump (ifx, "a");

      goto release;
    }

  size = AOP_SIZE (result);

  {
    int candidates = MC6800MASK_D & ~(AOP (left)->regmask | AOP (right)->regmask);

    if (candidates)
      acc = mc6800_chooseAcc (ic, candidates);
    else
      {
        acc = IS_AOP_WITH_B (AOP (right)) ? mc6800_reg_a : mc6800_reg_b;
        if (AOP (left)->regmask & acc->mask)
          mc6800_useReg (acc);
      }
  }
  pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
  mc6800_setupXBases (&xbases, AOP (left), AOP (right), AOP (result));

  offset = 0;
  while (size--)
    {
      if (mc6800_aopIsLitVal (right->aop, offset, 1, 0xff))
        {
          mc6800_switchXToAop (&xbases, AOP (result));
          mc6800_storeConstToAop (0xff, AOP (result), offset, acc);
        }
      else if (!mc6800_aopIsLitVal (right->aop, offset, 1, 0x00) || !mc6800_sameRegs (AOP (left), AOP (result)))
        {
          reg_info *reg = acc;

          if (AOP_TYPE (result) == AOP_REG && !IS_AOP_X (AOP (result))
              && !(AOP (right)->regmask & AOP (result)->regmask))
            reg = AOP (result)->aopu.aop_reg[offset];
          else if (AOP_TYPE (left) == AOP_REG && !IS_AOP_X (AOP (left))
                   && mc6800_regDead (AOP (left)->aopu.aop_reg[offset]->rIdx, ic))
            reg = AOP (left)->aopu.aop_reg[offset];
          mc6800_switchXToAop (&xbases, AOP (left));
          mc6800_loadRegFromAop (reg, AOP (left), offset);
          if (!mc6800_aopIsLitVal (right->aop, offset, 1, 0x00))
            {
              mc6800_switchXToAop (&xbases, AOP (right));
              mc6800_accopWithAop ("ora", reg, AOP (right), offset);
              mc6800_dirtyReg (reg, false);
            }
          mc6800_switchXToAop (&xbases, AOP (result));
          mc6800_storeRegToAop (reg, AOP (result), offset);
          if (!(AOP (result)->regmask & reg->mask))
            mc6800_freeReg (reg);
        }
      offset++;
    }

  mc6800_freeXBases (&xbases);
  mc6800_pullAccs (pushedaccs);

release:
  mc6800_freeAsmop (left, NULL, ic, true);
  mc6800_freeAsmop (right, NULL, ic, true);
  mc6800_freeAsmop (result, NULL, ic, true);
}

/*-----------------------------------------------------------------*/
/* mc6800_genXor - code for Exclusive or                                  */
/*-----------------------------------------------------------------*/
void
mc6800_genXor (iCode * ic, iCode * ifx)
{
  operand *left, *right, *result;
  int size, offset = 0;
  int pushedaccs;
  reg_info *acc;
  struct xbases xbases;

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
  if (AOP_TYPE (right) == AOP_REG && !IS_AOP_WITH_A (AOP (left)))
    {
      operand *tmp = right;
      right = left;
      left = tmp;
    }

  if (AOP_TYPE (result) == AOP_CRY)
    {
      symbol *tlbl;

      pushedaccs = mc6800_pushLiveAccs (ic, IS_AOP_D (AOP (left)) ? MC6800MASK_D : MC6800MASK_A);
      if (IS_AOP_WITH_A (AOP (left)))
        mc6800_useReg (mc6800_reg_a);
      if (IS_AOP_D (AOP (left)))
        mc6800_useReg (mc6800_reg_b);
      mc6800_setupXBases (&xbases, AOP (left), AOP (right), NULL);

      tlbl = (mc6800_regallocDryRun () ? 0 : newiTempLabel (NULL));
      size = (AOP_SIZE (left) >= AOP_SIZE (right)) ? AOP_SIZE (left) : AOP_SIZE (right);
      offset = 0;
      while (size--)
        {
          if (IS_AOP_D (AOP (left)) && offset == 0)
            {
              if (AOP_TYPE (right) == AOP_LIT && mc6800_aopIsLitVal (AOP (right), offset, 1, 0))
                {
                  mc6800_emitOp ("tstb", MODE_INH, "");
                }
              else
                {
                  mc6800_switchXToAop (&xbases, AOP (right));
                  mc6800_accopWithAop ("eor", mc6800_reg_b, AOP (right), offset);
                  mc6800_dirtyReg (mc6800_reg_b, false);
                }
            }
          else
            {
              mc6800_switchXToAop (&xbases, AOP (left));
              mc6800_loadRegFromAop (mc6800_reg_a, AOP (left), offset);
              if (AOP_TYPE (right) == AOP_LIT && mc6800_aopIsLitVal (AOP (right), offset, 1, 0))
                {
                  mc6800_emitOp ("tsta", MODE_INH, "");
                }
              else
                {
                  mc6800_switchXToAop (&xbases, AOP (right));
                  mc6800_accopWithAop ("eor", mc6800_reg_a, AOP (right), offset);
                }

              mc6800_freeReg (mc6800_reg_a);
            }
          if (size)
            mc6800_emitBranch ("bne", tlbl);
          else
            {
              /*
               * I think this is all broken here, (see simulation mismatch in bug1875933.c)
               *   multiple calls to emitLabel() ?!
               * and we can't mc6800_genIfxJump, if there is none
               */
              mc6800_freeXBases (&xbases);
              if (!mc6800_regallocDryRun ())
                mc6800_emitLabel (tlbl);
              if (offset)
                mc6800_dirtyReg (mc6800_reg_x, false);
              mc6800_pullAccs (pushedaccs);
              if (ifx)
                mc6800_genIfxJump (ifx, "a");
            }
          offset++;
        }
      goto release;
    }

  size = AOP_SIZE (result);

  {
    int candidates = MC6800MASK_D & ~(AOP (left)->regmask | AOP (right)->regmask);

    if (candidates)
      acc = mc6800_chooseAcc (ic, candidates);
    else
      {
        acc = IS_AOP_WITH_B (AOP (right)) ? mc6800_reg_a : mc6800_reg_b;
        if (AOP (left)->regmask & acc->mask)
          mc6800_useReg (acc);
      }
  }
  pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
  mc6800_setupXBases (&xbases, AOP (left), AOP (right), AOP (result));

  offset = 0;
  while (size--)
    {
      if (!mc6800_aopIsLitVal (right->aop, offset, 1, 0x00) || !mc6800_sameRegs (AOP (left), AOP (result)))
        {
          reg_info *reg = acc;

          if (AOP_TYPE (result) == AOP_REG && !IS_AOP_X (AOP (result))
              && !(AOP (right)->regmask & AOP (result)->regmask))
            reg = AOP (result)->aopu.aop_reg[offset];
          else if (AOP_TYPE (left) == AOP_REG && !IS_AOP_X (AOP (left))
                   && mc6800_regDead (AOP (left)->aopu.aop_reg[offset]->rIdx, ic))
            reg = AOP (left)->aopu.aop_reg[offset];
          mc6800_switchXToAop (&xbases, AOP (left));
          mc6800_loadRegFromAop (reg, AOP (left), offset);
          if (mc6800_aopIsLitVal (right->aop, offset, 1, 0xff))
            mc6800_emitOpWithAcc ("com", reg, MODE_INH, "");
          else if (!mc6800_aopIsLitVal (right->aop, offset, 1, 0x00))
            {
              mc6800_switchXToAop (&xbases, AOP (right));
              mc6800_accopWithAop ("eor", reg, AOP (right), offset);
              mc6800_dirtyReg (reg, false);
            }
          mc6800_switchXToAop (&xbases, AOP (result));
          mc6800_storeRegToAop (reg, AOP (result), offset);
          if (!(AOP (result)->regmask & reg->mask))
            mc6800_freeReg (reg);
        }
      offset++;
    }

  mc6800_freeXBases (&xbases);
  mc6800_pullAccs (pushedaccs);

release:

  mc6800_freeAsmop (left, NULL, ic, true);
  mc6800_freeAsmop (right, NULL, ic, true);
  mc6800_freeAsmop (result, NULL, ic, true);
}

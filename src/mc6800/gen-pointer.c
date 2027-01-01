/*-------------------------------------------------------------------------
  gen-pointer.c - MC6800 pointer get/set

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

/* Normal loads, including volatile 1-byte loads and IFX. */
static void
genPointerGetIfx1 (asmop *src, iCode *ic, iCode *ifx)
{
  asmop *xsave = NULL;
  if (IS_AOP_INDEXED (src) && !IS_AOP_XPTR_IN_X (src))
    {
      xsave = saveXIfSurv (ic);
    }

  reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_A | MC6800MASK_B);
  int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
  mc6800_setupXForAop (src);
  mc6800_loadRegFromAop (acc, src, 0);

  if (xsave)
    {
      restoreX (xsave);
      mc6800_emitOpWithAcc ("tst", acc, MODE_INH, "");
    }
  mc6800_pullAccs (pushedaccs);
  if (!ifx->generated)
    {
      mc6800_genIfxJump (ifx, "a");
    }
}


static void
genPointerGetIfx2 (asmop *src, iCode *ic, iCode *ifx)
{
  // LDX also tests both bytes.
  if (mc6800_regDead (X_IDX, ic))
    {
      mc6800_setupXForAop (src);
      mc6800_loadRegFromAop (mc6800_reg_x, src, 0);
      mc6800_reg_x->isFree = true;
      if (!ifx->generated)
        {
          mc6800_genIfxJump (ifx, "a");
        }
      return;
    }

  asmop *xsave = NULL;
  if (IS_AOP_INDEXED (src) && !IS_AOP_XPTR_IN_X (src))
    {
      xsave = saveXIfSurv (ic);
    }

  reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_A | MC6800MASK_B);
  int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
  mc6800_setupXForAop (src);
  mc6800_loadRegFromAop (acc, src, 1);
  mc6800_accopWithAop ("ora", acc, src, 0);

  if (xsave)
    {
      restoreX (xsave);
      mc6800_emitOpWithAcc ("tst", acc, MODE_INH, "");
    }
  mc6800_pullAccs (pushedaccs);
  if (!ifx->generated)
    {
      mc6800_genIfxJump (ifx, "a");
    }
}


static void
genPointerGetIfxMANY (asmop *src, sym_link *type, iCode *ic, iCode *ifx)
{
  asmop *xsave = NULL;
  if (IS_AOP_INDEXED (src) && !IS_AOP_XPTR_IN_X (src))
    {
      xsave = saveXIfSurv (ic);
    }

  reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_A | MC6800MASK_B);
  int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
  mc6800_setupXForAop (src);
  mc6800_loadRegFromAop (acc, src, src->size - 1);
  // -0.0 == +0.0.
  if (IS_FLOAT (type))
    {
      mc6800_emitOpWithAcc ("and", acc, MODE_IMM, "#0x7f");
    }
  for (int offset = src->size - 2; offset >= 0; offset--)
    {
      mc6800_accopWithAop ("ora", acc, src, offset);
    }

  if (xsave)
    {
      restoreX (xsave);
      mc6800_emitOpWithAcc ("tst", acc, MODE_INH, "");
    }
  mc6800_pullAccs (pushedaccs);
  if (!ifx->generated)
    {
      mc6800_genIfxJump (ifx, "a");
    }
}


static void
genPointerGetValue1 (asmop *src, asmop *result, iCode *ic)
{
  asmop *xsave = NULL;
  if ((IS_AOP_INDEXED (src) && !IS_AOP_XPTR_IN_X (src)) || result->type == AOP_SOF)
    {
      xsave = saveXIfSurv (ic);
    }

  reg_info *acc;
  if (IS_AOP_A (result) || IS_AOP_B (result))
    {
      acc = result->aopu.aop_reg[0];
    }
  else
    {
      acc = mc6800_chooseAcc (ic, MC6800MASK_A | MC6800MASK_B);
    }
  int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
  mc6800_setupXForAop (src);
  mc6800_loadRegFromAop (acc, src, 0);

  // src address no longer needed.
  if (result->type == AOP_SOF)
    {
      mc6800_reg_x->isFree = true;
      mc6800_setupXForAop (result);
    }
  mc6800_storeRegToAop (acc, result, 0);

  if (xsave)
    {
      restoreX (xsave);
    }
  mc6800_pullAccs (pushedaccs);
}


static void
genPointerGetValue2 (asmop *src, asmop *result, iCode *ic)
{
  if (IS_AOP_X (result))
    {
      mc6800_reg_x->isFree = true;
      mc6800_setupXForAop (src);
      mc6800_loadRegFromAop (mc6800_reg_x, src, 0);
      return;
    }
  if ((result->type == AOP_DIR || result->type == AOP_EXT) && mc6800_regDead (X_IDX, ic))
    {
      mc6800_setupXForAop (src);
      mc6800_loadRegFromAop (mc6800_reg_x, src, 0);
      mc6800_storeRegToAop (mc6800_reg_x, result, 0);
      mc6800_reg_x->isFree = true;
      return;
    }

  if (IS_AOP_D (result))
    {
      asmop *xsave = NULL;
      if (IS_AOP_INDEXED (src) && !IS_AOP_XPTR_IN_X (src))
        {
          xsave = saveXIfSurv (ic);
        }
      mc6800_setupXForAop (src);
      mc6800_loadRegFromAop (mc6800_reg_a, src, 1);
      mc6800_loadRegFromAop (mc6800_reg_b, src, 0);
      if (xsave)
        {
          restoreX (xsave);
        }
      return;
    }

  // Two indexed operands: read into D before changing X.
  if (IS_AOP_INDEXED (src) && result->type == AOP_SOF)
    {
      asmop *xsave = saveXIfSurv (ic);
      int pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_D);
      mc6800_setupXForAop (src);
      mc6800_loadRegFromAop (mc6800_reg_a, src, 1);
      mc6800_loadRegFromAop (mc6800_reg_b, src, 0);

      mc6800_reg_x->isFree = true;
      mc6800_setupXForAop (result);
      mc6800_storeRegToAop (mc6800_reg_a, result, 1);
      mc6800_storeRegToAop (mc6800_reg_b, result, 0);
      if (xsave)
        {
          restoreX (xsave);
        }
      mc6800_pullAccs (pushedaccs);
      return;
    }

  // At most one indexed operand.
  asmop *xsave = NULL;
  if ((IS_AOP_INDEXED (src) && !IS_AOP_XPTR_IN_X (src)) || result->type == AOP_SOF)
    {
      xsave = saveXIfSurv (ic);
    }

  if (mc6800_regDead (D_IDX, ic))
    {
      mc6800_setupXForAop (src);
      mc6800_setupXForAop (result);
      mc6800_loadRegFromAop (mc6800_reg_a, src, 1);
      mc6800_loadRegFromAop (mc6800_reg_b, src, 0);
      mc6800_storeRegToAop (mc6800_reg_a, result, 1);
      mc6800_storeRegToAop (mc6800_reg_b, result, 0);
    }
  else
    {
      reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_A | MC6800MASK_B);
      int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
      mc6800_setupXForAop (src);
      mc6800_setupXForAop (result);
      mc6800_loadRegFromAop (acc, src, 1);
      mc6800_storeRegToAop (acc, result, 1);
      mc6800_loadRegFromAop (acc, src, 0);
      mc6800_storeRegToAop (acc, result, 0);
      mc6800_pullAccs (pushedaccs);
    }

  if (xsave)
    {
      restoreX (xsave);
    }
}


static void
genPointerGetVolatileValue2 (asmop *src, asmop *result, iCode *ic)
{
  if (IS_AOP_X (result))
    {
      mc6800_reg_x->isFree = true;
      mc6800_setupXForAop (src);
      mc6800_loadRegFromAop (mc6800_reg_x, src, 0);
      return;
    }
  if ((result->type == AOP_DIR || result->type == AOP_EXT) && mc6800_regDead (X_IDX, ic))
    {
      mc6800_setupXForAop (src);
      mc6800_loadRegFromAop (mc6800_reg_x, src, 0);
      mc6800_storeRegToAop (mc6800_reg_x, result, 0);
      mc6800_reg_x->isFree = true;
      return;
    }

  asmop *xsave = NULL;
  if ((IS_AOP_INDEXED (src) && !IS_AOP_XPTR_IN_X (src)) || result->type == AOP_SOF)
    {
      xsave = saveXIfSurv (ic);
    }

  int pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_D);
  mc6800_setupXForAop (src);

  // Read both bytes in address order before writing result.
  mc6800_loadRegFromAop (mc6800_reg_a, src, 1);
  mc6800_loadRegFromAop (mc6800_reg_b, src, 0);

  if (result->type == AOP_SOF)
    {
      mc6800_reg_x->isFree = true;
      mc6800_setupXForAop (result);
    }
  mc6800_storeRegToAop (mc6800_reg_a, result, 1);
  mc6800_storeRegToAop (mc6800_reg_b, result, 0);

  if (xsave)
    {
      restoreX (xsave);
    }
  mc6800_pullAccs (pushedaccs);
}


static void
genPointerGetValueMANY (asmop *src, asmop *result, iCode *ic)
{
  int size = src->size;
  if (IS_AOP_INDEXED (src) && result->type == AOP_SOF)
    {
      // Keep pointer in xbases.xptrtmp, not xsave.
      asmop *xsave = NULL;
      if (!IS_AOP_XPTR_IN_X (src))
        {
          xsave = saveXIfSurv (ic);
        }
      int pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_D);
      struct xbases xbases;
      mc6800_setupXBases (&xbases, src, NULL, result);

      // Transfer two bytes per X switch.
      for (int offset = size - 1; offset > 0; offset -= 2)
        {
          mc6800_switchXToAop (&xbases, src);
          mc6800_loadRegFromAop (mc6800_reg_a, src, offset);
          mc6800_loadRegFromAop (mc6800_reg_b, src, offset - 1);
          mc6800_switchXToAop (&xbases, result);
          mc6800_storeRegToAop (mc6800_reg_a, result, offset);
          mc6800_storeRegToAop (mc6800_reg_b, result, offset - 1);
        }
      if (size & 1)
        {
          mc6800_switchXToAop (&xbases, src);
          mc6800_loadRegFromAop (mc6800_reg_b, src, 0);
          mc6800_switchXToAop (&xbases, result);
          mc6800_storeRegToAop (mc6800_reg_b, result, 0);
        }

      // Restore a surviving pointer before freeing TEMP.
      if (IS_AOP_XPTR_IN_X (src) && xbases.xptrtmp && !mc6800_regDead (X_IDX, ic))
        {
          mc6800_emitOp ("ldx", MODE_DIR, "*%s", xbases.xptrtmp);
          mc6800_reg_x->aop = NULL;
          mc6800_reg_x->isFree = false;
        }
      mc6800_freeXBases (&xbases);
      if (xsave)
        {
          restoreX (xsave);
        }
      mc6800_pullAccs (pushedaccs);
      return;
    }

  // At most one indexed operand.
  asmop *xsave = NULL;
  if ((IS_AOP_INDEXED (src) && !IS_AOP_XPTR_IN_X (src)) || result->type == AOP_SOF)
    {
      xsave = saveXIfSurv (ic);
    }

  if (mc6800_regDead (D_IDX, ic))
    {
      mc6800_setupXForAop (src);
      mc6800_setupXForAop (result);
      for (int offset = size - 1; offset > 0; offset -= 2)
        {
          mc6800_loadRegFromAop (mc6800_reg_a, src, offset);
          mc6800_loadRegFromAop (mc6800_reg_b, src, offset - 1);
          mc6800_storeRegToAop (mc6800_reg_a, result, offset);
          mc6800_storeRegToAop (mc6800_reg_b, result, offset - 1);
        }
      if (size & 1)
        {
          mc6800_loadRegFromAop (mc6800_reg_b, src, 0);
          mc6800_storeRegToAop (mc6800_reg_b, result, 0);
        }
    }
  else
    {
      reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_A | MC6800MASK_B);
      int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
      mc6800_setupXForAop (src);
      mc6800_setupXForAop (result);
      for (int offset = size - 1; offset >= 0; offset--)
        {
          mc6800_loadRegFromAop (acc, src, offset);
          mc6800_storeRegToAop (acc, result, offset);
        }
      mc6800_pullAccs (pushedaccs);
    }

  if (xsave)
    {
      restoreX (xsave);
    }
}


/* Bitfields: little-endian, read once in address order. */
static void
genUnpackBitsIfx (asmop *src, sym_link *type, iCode *ic, iCode *ifx)
{
  unsigned blen = SPEC_BLEN (type);
  if (blen == 16 && mc6800_regDead (X_IDX, ic))
    {
      mc6800_setupXForAop (src);
      mc6800_loadRegFromAop (mc6800_reg_x, src, 0);
      mc6800_reg_x->isFree = true;
      if (!ifx->generated)
        {
          mc6800_genIfxJump (ifx, "a");
        }
      return;
    }

  asmop *xsave = NULL;
  if (IS_AOP_INDEXED (src) && !IS_AOP_XPTR_IN_X (src))
    {
      xsave = saveXIfSurv (ic);
    }
  reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_A | MC6800MASK_B);
  int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
  mc6800_setupXForAop (src);

  mc6800_loadRegFromAop (acc, src, src->size - 1);
  if (src->size == 1)
    {
      if (blen < 8)
        {
          mc6800_emitOpWithAcc ("and", acc, MODE_IMM, "#0x%02x", (0xff >> (8 - blen)) << SPEC_BSTR (type));
        }
    }
  else
    {
      for (int offset = src->size - 2; offset > 0; offset--)
        {
          mc6800_accopWithAop ("ora", acc, src, offset);
        }
      if (blen % 8)
        {
          // C = preceding bytes != 0.
          // (last & mask) + C <= 128.
          mc6800_emitOpWithAcc ("neg", acc, MODE_INH, "");
          mc6800_loadRegFromAop (acc, src, 0);
          mc6800_emitOpWithAcc ("and", acc, MODE_IMM, "#0x%02x", 0xff >> (8 - blen % 8));
          mc6800_emitOpWithAcc ("adc", acc, MODE_IMM, "#0");
        }
      else
        {
          mc6800_accopWithAop ("ora", acc, src, 0);
        }
    }

  if (xsave)
    {
      restoreX (xsave);
      mc6800_emitOpWithAcc ("tst", acc, MODE_INH, "");
    }
  mc6800_pullAccs (pushedaccs);
  if (!ifx->generated)
    {
      mc6800_genIfxJump (ifx, "a");
    }
}


static void
genUnpackBits1 (asmop *src, asmop *result, sym_link *type, iCode *ic)
{
  unsigned blen = SPEC_BLEN (type);
  asmop *xsave = NULL;
  if ((IS_AOP_INDEXED (src) && !IS_AOP_XPTR_IN_X (src)) || result->type == AOP_SOF)
    {
      xsave = saveXIfSurv (ic);
    }
  reg_info *acc;
  if (IS_AOP_A (result) || IS_AOP_B (result))
    {
      acc = result->aopu.aop_reg[0];
    }
  else
    {
      acc = mc6800_chooseAcc (ic, MC6800MASK_A | MC6800MASK_B);
    }
  int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
  mc6800_setupXForAop (src);
  mc6800_loadRegFromAop (acc, src, 0);

  if (blen < 8)
    {
      mc6800_AccLSR (acc, SPEC_BSTR (type));
      mc6800_emitOpWithAcc ("and", acc, MODE_IMM, "#0x%02x", 0xff >> (8 - blen));
      if (!SPEC_USIGN (type) && !IS_BOOLEAN (type))
        {
          symbol *tlbl = mc6800_newTempLabel ();
          mc6800_emitOpWithAcc ("bit", acc, MODE_IMM, "#0x%02x", 1 << (blen - 1));
          mc6800_emitBranch ("beq", tlbl);
          mc6800_emitOpWithAcc ("ora", acc, MODE_IMM, "#0x%02x", (unsigned char) (0xff << blen));
          mc6800_emitLabel (tlbl);
        }
    }

  if (result->type == AOP_SOF)
    {
      mc6800_reg_x->isFree = true;
      mc6800_setupXForAop (result);
    }
  mc6800_storeRegToAop (acc, result, 0);
  if (xsave)
    {
      restoreX (xsave);
    }
  mc6800_pullAccs (pushedaccs);
}


static void
genUnpackBits2 (asmop *src, asmop *result, sym_link *type, iCode *ic)
{
  asmop *xsave = NULL;
  if (IS_AOP_X (result))
    {
      mc6800_reg_x->isFree = true;
    }
  else if ((IS_AOP_INDEXED (src) && !IS_AOP_XPTR_IN_X (src)) || result->type == AOP_SOF)
    {
      xsave = saveXIfSurv (ic);
    }
  int pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_D);
  mc6800_setupXForAop (src);

  // Little-endian field -> D.
  mc6800_loadRegFromAop (mc6800_reg_b, src, 1);
  mc6800_loadRegFromAop (mc6800_reg_a, src, 0);
  unsigned rlen = SPEC_BLEN (type) % 8;
  if (rlen)
    {
      mc6800_emitOp ("anda", MODE_IMM, "#0x%02x", 0xff >> (8 - rlen));
      if (!SPEC_USIGN (type) && !IS_BOOLEAN (type))
        {
          symbol *tlbl = mc6800_newTempLabel ();
          mc6800_emitOp ("bita", MODE_IMM, "#0x%02x", 1 << (rlen - 1));
          mc6800_emitBranch ("beq", tlbl);
          mc6800_emitOp ("oraa", MODE_IMM, "#0x%02x", (unsigned char) (0xff << rlen));
          mc6800_emitLabel (tlbl);
        }
    }

  if (IS_AOP_X (result))
    {
      mc6800_storeRegToAop (mc6800_reg_d, result, 0);
      mc6800_pullAccs (pushedaccs);
      return;
    }
  if (result->type == AOP_SOF)
    {
      mc6800_reg_x->isFree = true;
      mc6800_setupXForAop (result);
    }
  mc6800_storeRegToAop (mc6800_reg_a, result, 1);
  mc6800_storeRegToAop (mc6800_reg_b, result, 0);
  if (xsave)
    {
      restoreX (xsave);
    }
  mc6800_pullAccs (pushedaccs);
}


static void
genUnpackBitsMANY (asmop *src, asmop *result, sym_link *type, iCode *ic)
{
  int size = src->size;
  asmop *xsave = NULL;
  if ((IS_AOP_INDEXED (src) && !IS_AOP_XPTR_IN_X (src)) || result->type == AOP_SOF)
    {
      xsave = saveXIfSurv (ic);
    }
  reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_A | MC6800MASK_B);
  int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
  mc6800_setupXForAop (src);

  // Stack lower bytes in address order.
  for (int offset = size - 1; offset > 0; offset--)
    {
      mc6800_loadRegFromAop (acc, src, offset);
      mc6800_pushReg (acc);
    }
  mc6800_loadRegFromAop (acc, src, 0);
  unsigned rlen = SPEC_BLEN (type) % 8;
  if (rlen)
    {
      mc6800_emitOpWithAcc ("and", acc, MODE_IMM, "#0x%02x", 0xff >> (8 - rlen));
      if (!SPEC_USIGN (type) && !IS_BOOLEAN (type))
        {
          symbol *tlbl = mc6800_newTempLabel ();
          mc6800_emitOpWithAcc ("bit", acc, MODE_IMM, "#0x%02x", 1 << (rlen - 1));
          mc6800_emitBranch ("beq", tlbl);
          mc6800_emitOpWithAcc ("ora", acc, MODE_IMM, "#0x%02x", (unsigned char) (0xff << rlen));
          mc6800_emitLabel (tlbl);
        }
    }

  // Read complete; switch X once, including stacked bytes.
  if (result->type == AOP_SOF)
    {
      mc6800_reg_x->isFree = true;
      mc6800_setupXForAop (result);
    }
  mc6800_storeRegToAop (acc, result, size - 1);
  for (int offset = size - 2; offset >= 0; offset--)
    {
      mc6800_pullReg (acc);
      mc6800_storeRegToAop (acc, result, offset);
    }

  if (xsave)
    {
      restoreX (xsave);
    }
  mc6800_pullAccs (pushedaccs);
}


static void
genPointerGetIfx (iCode *ic, iCode *ifx)
{
  operand *left = IC_LEFT (ic);
  operand *right = IC_RIGHT (ic);
  sym_link *type = operandType (IC_RESULT (ic));
  int size = getSize (type);

  mc6800_aopOp (left, ic, false);
  asmop *src = mc6800_aopDerefAop (AOP (left), mc6800_decodePointerOffset (right));
  src->size = size;
  mc6800_freeAsmop (left, NULL);

  if (IS_BITVAR (type))
    {
      genUnpackBitsIfx (src, type, ic, ifx);
      mc6800_freeAsmop (NULL, src);
      return;
    }

  switch (size)
    {
    case 1:
      genPointerGetIfx1 (src, ic, ifx);
      break;
    case 2:
      genPointerGetIfx2 (src, ic, ifx);
      break;
    default:
      genPointerGetIfxMANY (src, type, ic, ifx);
      break;
    }

  mc6800_freeAsmop (NULL, src);
}


static void
genPointerGetValue (iCode *ic)
{
  operand *left = IC_LEFT (ic);
  operand *right = IC_RIGHT (ic);
  operand *result = IC_RESULT (ic);
  sym_link *type = operandType (result);
  int size = getSize (type);

  mc6800_aopOp (left, ic, false);
  mc6800_aopOp (result, ic, true);
  asmop *src = mc6800_aopDerefAop (AOP (left), mc6800_decodePointerOffset (right));
  src->size = size;
  mc6800_freeAsmop (left, NULL);

  if (IS_BITVAR (type))
    {
      switch (size)
        {
        case 1:
          genUnpackBits1 (src, AOP (result), type, ic);
          break;
        case 2:
          genUnpackBits2 (src, AOP (result), type, ic);
          break;
        default:
          genUnpackBitsMANY (src, AOP (result), type, ic);
          break;
        }

      mc6800_freeAsmop (NULL, src);
      mc6800_freeAsmop (result, NULL);
      return;
    }

  switch (size)
    {
    case 1:
      genPointerGetValue1 (src, AOP (result), ic);
      break;
    case 2:
      if (IS_VOLATILE (operandType (left)->next))
        {
          genPointerGetVolatileValue2 (src, AOP (result), ic);
        }
      else
        {
          genPointerGetValue2 (src, AOP (result), ic);
        }
      break;
    default:
      genPointerGetValueMANY (src, AOP (result), ic);
      break;
    }

  mc6800_freeAsmop (NULL, src);
  mc6800_freeAsmop (result, NULL);
}


/*-----------------------------------------------------------------*/
/* genPointerGet - generate code for pointer get                   */
/*-----------------------------------------------------------------*/
void
mc6800_genPointerGet (iCode *ic, iCode *ifx)
{
  D (emitcode (";     genPointerGet", ""));

  if (ifx)
    {
      genPointerGetIfx (ic, ifx);
    }
  else
    {
      genPointerGetValue (ic);
    }
}

static void
genPointerSetBits1 (asmop *dst, asmop *right, unsigned blen, unsigned bstr, iCode *ic)
{
  if (right->type == AOP_LIT)
    {
      asmop *xsave = NULL;
      if (IS_AOP_INDEXED (dst) && !IS_AOP_XPTR_IN_X (dst))
        {
          xsave = saveXIfSurv (ic);
        }
      reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_A | MC6800MASK_B);
      int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
      mc6800_setupXForAop (dst);
      if (blen == 8)
        {
          mc6800_storeConstToAop (byteOfVal (right->aopu.aop_lit, 0), dst, 0, acc);
        }
      else
        {
          unsigned char mask = (0xff >> (8 - blen)) << bstr;
          int litval = (byteOfVal (right->aopu.aop_lit, 0) << bstr) & mask;
          mc6800_loadRegFromAop (acc, dst, 0);
          // Skip AND if all field bits are 1.
          if (litval != mask)
            {
              mc6800_emitOpWithAcc ("and", acc, MODE_IMM, "#0x%02x", (~mask) & 0xff);
            }
          if (litval)
            {
              mc6800_emitOpWithAcc ("ora", acc, MODE_IMM, "#0x%02x", litval);
            }
          mc6800_storeRegToAop (acc, dst, 0);
        }
      mc6800_pullAccs (pushedaccs);
      if (xsave)
        {
          restoreX (xsave);
        }
      return;
    }

  if (IS_AOP_A (right) || IS_AOP_B (right))
    {
      asmop *xsave = NULL;
      if (IS_AOP_INDEXED (dst) && !IS_AOP_XPTR_IN_X (dst))
        {
          xsave = saveXIfSurv (ic);
        }
      reg_info *acc = right->aopu.aop_reg[0];
      if (blen == 8)
        {
          mc6800_setupXForAop (dst);
          mc6800_storeRegToAop (acc, dst, 0);
          if (xsave)
            {
              restoreX (xsave);
            }
          return;
        }

      int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
      mc6800_setupXForAop (dst);
      mc6800_AccASL (acc, bstr);
      unsigned char mask = (0xff >> (8 - blen)) << bstr;
      mc6800_accopWithAop ("eor", acc, dst, 0);
      mc6800_emitOpWithAcc ("and", acc, MODE_IMM, "#0x%02x", mask);
      mc6800_accopWithAop ("eor", acc, dst, 0);
      mc6800_storeRegToAop (acc, dst, 0);
      mc6800_pullAccs (pushedaccs);
      if (xsave)
        {
          restoreX (xsave);
        }
      return;
    }

  if (IS_AOP_X (right) && IS_AOP_INDEXED (dst) && !IS_AOP_XPTR_IN_X (dst))
    {
      // X input and indexed dst.
      asmop *xtmp = mc6800_allocTempAop (2);
      mc6800_storeRegToAop (mc6800_reg_x, xtmp, 0);
      mc6800_reg_x->isFree = true;
      reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_A | MC6800MASK_B);
      int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
      mc6800_setupXForAop (dst);
      mc6800_loadRegFromAop (acc, xtmp, 0);
      if (blen != 8)
        {
          mc6800_AccASL (acc, bstr);
          unsigned char mask = (0xff >> (8 - blen)) << bstr;
          mc6800_accopWithAop ("eor", acc, dst, 0);
          mc6800_emitOpWithAcc ("and", acc, MODE_IMM, "#0x%02x", mask);
          mc6800_accopWithAop ("eor", acc, dst, 0);
        }
      mc6800_storeRegToAop (acc, dst, 0);
      mc6800_pullAccs (pushedaccs);
      if (!mc6800_regDead (X_IDX, ic))
        {
          mc6800_loadRegFromAop (mc6800_reg_x, xtmp, 0);
        }
      mc6800_freeTempAop (xtmp);
      return;
    }

  asmop *xsave = NULL;
  if (!IS_AOP_XPTR_IN_X (dst) && (IS_AOP_INDEXED (dst) || right->type == AOP_SOF))
    {
      xsave = saveXIfSurv (ic);
    }
  reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_A | MC6800MASK_B);
  int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
  if (right->type == AOP_SOF && IS_AOP_XPTR_IN_X (dst))
    {
      struct xbases xbases;
      mc6800_setupXBases (&xbases, right, NULL, dst);
      mc6800_switchXToAop (&xbases, right);
      mc6800_loadRegFromAop (acc, right, 0);
      mc6800_switchXToAop (&xbases, dst);
      mc6800_freeXBases (&xbases);
      if (!mc6800_regDead (X_IDX, ic))
        {
          mc6800_reg_x->isFree = false;
        }
    }
  else if (right->type == AOP_SOF && dst->type == AOP_XPTR && IS_AOP_D (dst->aopu.aop_xptr.ptr))
    {
      // Save D directly, without D -> X -> TEMP.
      asmop *ptr = dst->aopu.aop_xptr.ptr;
      asmop *ptrsave = mc6800_allocTempAop (2);
      mc6800_storeRegToAop (mc6800_reg_d, ptrsave, 0);
      mc6800_setupXForAop (right);
      mc6800_loadRegFromAop (acc, right, 0);
      dst->aopu.aop_xptr.ptr = ptrsave;
      mc6800_setupXForAop (dst);
      dst->aopu.aop_xptr.ptr = ptr;
      mc6800_freeTempAop (ptrsave);
    }
  else if (dst->type == AOP_XPTR && IS_AOP_D (dst->aopu.aop_xptr.ptr))
    {
      mc6800_setupXForAop (dst);
      mc6800_loadRegFromAop (acc, right, 0);
    }
  else
    {
      mc6800_setupXForAop (right);
      mc6800_loadRegFromAop (acc, right, 0);
      mc6800_setupXForAop (dst);
    }

  if (blen != 8)
    {
      mc6800_AccASL (acc, bstr);
      unsigned char mask = (0xff >> (8 - blen)) << bstr;
      mc6800_accopWithAop ("eor", acc, dst, 0);
      mc6800_emitOpWithAcc ("and", acc, MODE_IMM, "#0x%02x", mask);
      mc6800_accopWithAop ("eor", acc, dst, 0);
    }
  mc6800_storeRegToAop (acc, dst, 0);
  mc6800_pullAccs (pushedaccs);
  if (xsave)
    {
      restoreX (xsave);
    }
}

static void
genPointerSetBits2 (asmop *dst, asmop *right, unsigned blen, iCode *ic)
{
  if (right->type == AOP_LIT)
    {
      asmop *xsave = NULL;
      if (IS_AOP_INDEXED (dst) && !IS_AOP_XPTR_IN_X (dst))
        {
          xsave = saveXIfSurv (ic);
        }
      reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_A | MC6800MASK_B);
      int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
      mc6800_setupXForAop (dst);
      // Bit-field bytes in little-endian order.
      mc6800_storeConstToAop (byteOfVal (right->aopu.aop_lit, 0), dst, 1, acc);
      if (blen == 16)
        {
          mc6800_storeConstToAop (byteOfVal (right->aopu.aop_lit, 1), dst, 0, acc);
        }
      else
        {
          unsigned char mask = 0xff >> (16 - blen);
          int litval = byteOfVal (right->aopu.aop_lit, 1) & mask;
          mc6800_loadRegFromAop (acc, dst, 0);
          // Skip AND if all field bits are 1.
          if (litval != mask)
            {
              mc6800_emitOpWithAcc ("and", acc, MODE_IMM, "#0x%02x", (~mask) & 0xff);
            }
          if (litval)
            {
              mc6800_emitOpWithAcc ("ora", acc, MODE_IMM, "#0x%02x", litval);
            }
          mc6800_storeRegToAop (acc, dst, 0);
        }
      mc6800_pullAccs (pushedaccs);
      if (xsave)
        {
          restoreX (xsave);
        }
      return;
    }

  if (IS_AOP_D (right))
    {
      asmop *xsave = NULL;
      if (IS_AOP_INDEXED (dst) && !IS_AOP_XPTR_IN_X (dst))
        {
          xsave = saveXIfSurv (ic);
        }
      if (blen == 16)
        {
          mc6800_setupXForAop (dst);
          mc6800_storeRegToAop (mc6800_reg_b, dst, 1);
          mc6800_storeRegToAop (mc6800_reg_a, dst, 0);
          if (xsave)
            {
              restoreX (xsave);
            }
          return;
        }

      int pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_A);
      mc6800_setupXForAop (dst);
      mc6800_storeRegToAop (mc6800_reg_b, dst, 1);
      reg_info *acc = mc6800_reg_a;
      unsigned char mask = 0xff >> (16 - blen);
      mc6800_accopWithAop ("eor", acc, dst, 0);
      mc6800_emitOpWithAcc ("and", acc, MODE_IMM, "#0x%02x", mask);
      mc6800_accopWithAop ("eor", acc, dst, 0);
      mc6800_storeRegToAop (acc, dst, 0);
      mc6800_pullAccs (pushedaccs);
      if (xsave)
        {
          restoreX (xsave);
        }
      return;
    }

  if (IS_AOP_X (right) && IS_AOP_INDEXED (dst) && !IS_AOP_XPTR_IN_X (dst))
    {
      // X input and indexed dst.
      asmop *xtmp = mc6800_allocTempAop (2);
      mc6800_storeRegToAop (mc6800_reg_x, xtmp, 0);
      mc6800_reg_x->isFree = true;
      int pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_D);
      mc6800_setupXForAop (dst);
      mc6800_loadRegFromAop (mc6800_reg_d, xtmp, 0);
      mc6800_storeRegToAop (mc6800_reg_b, dst, 1);
      reg_info *acc = mc6800_reg_a;
      if (blen != 16)
        {
          unsigned char mask = 0xff >> (16 - blen);
          mc6800_accopWithAop ("eor", acc, dst, 0);
          mc6800_emitOpWithAcc ("and", acc, MODE_IMM, "#0x%02x", mask);
          mc6800_accopWithAop ("eor", acc, dst, 0);
        }
      mc6800_storeRegToAop (acc, dst, 0);
      mc6800_pullAccs (pushedaccs);
      if (!mc6800_regDead (X_IDX, ic))
        {
          mc6800_loadRegFromAop (mc6800_reg_x, xtmp, 0);
        }
      mc6800_freeTempAop (xtmp);
      return;
    }

  asmop *xsave = NULL;
  if (!IS_AOP_XPTR_IN_X (dst) && (IS_AOP_INDEXED (dst) || right->type == AOP_SOF))
    {
      xsave = saveXIfSurv (ic);
    }
  int pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_D);
  if (right->type == AOP_SOF && IS_AOP_XPTR_IN_X (dst))
    {
      struct xbases xbases;
      mc6800_setupXBases (&xbases, right, NULL, dst);
      mc6800_switchXToAop (&xbases, right);
      mc6800_loadRegFromAop (mc6800_reg_d, right, 0);
      mc6800_switchXToAop (&xbases, dst);
      mc6800_freeXBases (&xbases);
      if (!mc6800_regDead (X_IDX, ic))
        {
          mc6800_reg_x->isFree = false;
        }
    }
  else if (right->type == AOP_SOF && dst->type == AOP_XPTR && IS_AOP_D (dst->aopu.aop_xptr.ptr))
    {
      // Save D directly, without D -> X -> TEMP.
      asmop *ptr = dst->aopu.aop_xptr.ptr;
      asmop *ptrsave = mc6800_allocTempAop (2);
      mc6800_storeRegToAop (mc6800_reg_d, ptrsave, 0);
      mc6800_setupXForAop (right);
      mc6800_loadRegFromAop (mc6800_reg_d, right, 0);
      dst->aopu.aop_xptr.ptr = ptrsave;
      mc6800_setupXForAop (dst);
      dst->aopu.aop_xptr.ptr = ptr;
      mc6800_freeTempAop (ptrsave);
    }
  else if (dst->type == AOP_XPTR && IS_AOP_D (dst->aopu.aop_xptr.ptr))
    {
      mc6800_setupXForAop (dst);
      mc6800_loadRegFromAop (mc6800_reg_d, right, 0);
    }
  else
    {
      mc6800_setupXForAop (right);
      mc6800_loadRegFromAop (mc6800_reg_d, right, 0);
      mc6800_setupXForAop (dst);
    }

  mc6800_storeRegToAop (mc6800_reg_b, dst, 1);
  reg_info *acc = mc6800_reg_a;
  if (blen != 16)
    {
      unsigned char mask = 0xff >> (16 - blen);
      mc6800_accopWithAop ("eor", acc, dst, 0);
      mc6800_emitOpWithAcc ("and", acc, MODE_IMM, "#0x%02x", mask);
      mc6800_accopWithAop ("eor", acc, dst, 0);
    }
  mc6800_storeRegToAop (acc, dst, 0);
  mc6800_pullAccs (pushedaccs);
  if (xsave)
    {
      restoreX (xsave);
    }
}

static void
genPointerSetBitsMANY (asmop *dst, asmop *right, unsigned blen, iCode *ic)
{
  // Bit-field bytes in little-endian order.
  int bytes = blen / 8;
  int rlen = blen % 8;
  if (right->type == AOP_LIT)
    {
      asmop *xsave = NULL;
      if (IS_AOP_INDEXED (dst) && !IS_AOP_XPTR_IN_X (dst))
        {
          xsave = saveXIfSurv (ic);
        }
      reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_A | MC6800MASK_B);
      int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
      mc6800_setupXForAop (dst);
      for (int offset = 0; offset < bytes; offset++)
        {
          mc6800_storeConstToAop (byteOfVal (right->aopu.aop_lit, offset), dst, dst->size - offset - 1, acc);
        }
      if (rlen)
        {
          unsigned char mask = 0xff >> (8 - rlen);
          int litval = byteOfVal (right->aopu.aop_lit, bytes) & mask;
          mc6800_loadRegFromAop (acc, dst, dst->size - bytes - 1);
          // Skip AND if all field bits are 1.
          if (litval != mask)
            {
              mc6800_emitOpWithAcc ("and", acc, MODE_IMM, "#0x%02x", (~mask) & 0xff);
            }
          if (litval)
            {
              mc6800_emitOpWithAcc ("ora", acc, MODE_IMM, "#0x%02x", litval);
            }
          mc6800_storeRegToAop (acc, dst, dst->size - bytes - 1);
        }
      mc6800_pullAccs (pushedaccs);
      if (xsave)
        {
          restoreX (xsave);
        }
      return;
    }

  asmop *xsave = NULL;
  if ((IS_AOP_INDEXED (dst) || right->type == AOP_SOF) && !IS_AOP_XPTR_IN_X (dst))
    {
      xsave = saveXIfSurv (ic);
    }

  reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_A | MC6800MASK_B);
  int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
  struct xbases xbases;
  mc6800_setupXBases (&xbases, dst, right, NULL);

  for (int offset = 0; offset < bytes; offset++)
    {
      mc6800_switchXToAop (&xbases, right);
      mc6800_loadRegFromAop (acc, right, offset);
      mc6800_switchXToAop (&xbases, dst);
      mc6800_storeRegToAop (acc, dst, dst->size - offset - 1);
    }
  if (rlen)
    {
      unsigned char mask = 0xff >> (8 - rlen);
      mc6800_switchXToAop (&xbases, right);
      mc6800_loadRegFromAop (acc, right, bytes);
      mc6800_switchXToAop (&xbases, dst);
      mc6800_accopWithAop ("eor", acc, dst, dst->size - bytes - 1);
      mc6800_emitOpWithAcc ("and", acc, MODE_IMM, "#0x%02x", mask);
      mc6800_accopWithAop ("eor", acc, dst, dst->size - bytes - 1);
      mc6800_storeRegToAop (acc, dst, dst->size - bytes - 1);
    }

  mc6800_freeXBases (&xbases);
  if (IS_AOP_XPTR_IN_X (dst) && !mc6800_regDead (X_IDX, ic))
    {
      mc6800_reg_x->isFree = false;
    }
  mc6800_pullAccs (pushedaccs);
  if (xsave)
    {
      restoreX (xsave);
    }
}

static void
genPointerSetBits (iCode *ic)
{
  operand *left = IC_LEFT (ic);
  operand *right = IC_RIGHT (ic);
  operand *result = IC_RESULT (ic);
  sym_link *type = operandType (result)->next;
  unsigned blen = SPEC_BLEN (type);
  unsigned bstr = SPEC_BSTR (type);

  D (emitcode (";     genPointerSetBits", ""));

  mc6800_aopOp (result, ic, false);
  mc6800_aopOp (right, ic, false);

  asmop *dst = mc6800_aopDerefAop (AOP (result), mc6800_decodePointerOffset (left));
  dst->size = getSize (type);
  mc6800_freeAsmop (result, NULL);

  if (blen <= 8)
    {
      genPointerSetBits1 (dst, AOP (right), blen, bstr, ic);
    }
  else if (blen <= 16)
    {
      genPointerSetBits2 (dst, AOP (right), blen, ic);
    }
  else
    {
      genPointerSetBitsMANY (dst, AOP (right), blen, ic);
    }

  mc6800_freeAsmop (right, NULL);
  mc6800_freeAsmop (NULL, dst);
}

static void
genPointerSetVolatileBits1 (asmop *dst, asmop *right, unsigned blen, unsigned bstr, iCode *ic)
{
  if (right->type == AOP_LIT)
    {
      asmop *xsave = NULL;
      if (IS_AOP_INDEXED (dst) && !IS_AOP_XPTR_IN_X (dst))
        {
          xsave = saveXIfSurv (ic);
        }
      reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_A | MC6800MASK_B);
      int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
      mc6800_setupXForAop (dst);
      if (blen == 8)
        {
          mc6800_loadRegFromConst (acc, byteOfVal (right->aopu.aop_lit, 0));
          mc6800_storeRegToAop (acc, dst, 0);
        }
      else
        {
          unsigned char mask = (0xff >> (8 - blen)) << bstr;
          int litval = (byteOfVal (right->aopu.aop_lit, 0) << bstr) & mask;
          mc6800_loadRegFromAop (acc, dst, 0);
          // Skip AND if all field bits are 1.
          if (litval != mask)
            {
              mc6800_emitOpWithAcc ("and", acc, MODE_IMM, "#0x%02x", (~mask) & 0xff);
            }
          if (litval)
            {
              mc6800_emitOpWithAcc ("ora", acc, MODE_IMM, "#0x%02x", litval);
            }
          mc6800_storeRegToAop (acc, dst, 0);
        }
      mc6800_pullAccs (pushedaccs);
      if (xsave)
        {
          restoreX (xsave);
        }
      return;
    }

  if (IS_AOP_A (right) || IS_AOP_B (right))
    {
      asmop *xsave = NULL;
      if (IS_AOP_INDEXED (dst) && !IS_AOP_XPTR_IN_X (dst))
        {
          xsave = saveXIfSurv (ic);
        }
      reg_info *acc = right->aopu.aop_reg[0];
      if (blen == 8)
        {
          mc6800_setupXForAop (dst);
          mc6800_storeRegToAop (acc, dst, 0);
          if (xsave)
            {
              restoreX (xsave);
            }
          return;
        }

      int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
      mc6800_setupXForAop (dst);
      mc6800_AccASL (acc, bstr);
      unsigned char mask = (0xff >> (8 - blen)) << bstr;
      // One read of volatile dst.
      asmop *tmp = mc6800_allocTempAop (1);
      mc6800_emitOpWithAcc ("and", acc, MODE_IMM, "#0x%02x", mask);
      mc6800_storeRegToAop (acc, tmp, 0);
      mc6800_loadRegFromAop (acc, dst, 0);
      mc6800_emitOpWithAcc ("and", acc, MODE_IMM, "#0x%02x", (~mask) & 0xff);
      mc6800_accopWithAop ("ora", acc, tmp, 0);
      mc6800_freeTempAop (tmp);
      mc6800_storeRegToAop (acc, dst, 0);
      mc6800_pullAccs (pushedaccs);
      if (xsave)
        {
          restoreX (xsave);
        }
      return;
    }

  if (IS_AOP_X (right) && IS_AOP_INDEXED (dst) && !IS_AOP_XPTR_IN_X (dst))
    {
      // X input and indexed dst.
      asmop *xtmp = mc6800_allocTempAop (2);
      mc6800_storeRegToAop (mc6800_reg_x, xtmp, 0);
      mc6800_reg_x->isFree = true;
      reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_A | MC6800MASK_B);
      int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
      mc6800_setupXForAop (dst);
      mc6800_loadRegFromAop (acc, xtmp, 0);
      if (blen != 8)
        {
          mc6800_AccASL (acc, bstr);
          unsigned char mask = (0xff >> (8 - blen)) << bstr;
          // One read of volatile dst.
          asmop *tmp = mc6800_allocTempAop (1);
          mc6800_emitOpWithAcc ("and", acc, MODE_IMM, "#0x%02x", mask);
          mc6800_storeRegToAop (acc, tmp, 0);
          mc6800_loadRegFromAop (acc, dst, 0);
          mc6800_emitOpWithAcc ("and", acc, MODE_IMM, "#0x%02x", (~mask) & 0xff);
          mc6800_accopWithAop ("ora", acc, tmp, 0);
          mc6800_freeTempAop (tmp);
        }
      mc6800_storeRegToAop (acc, dst, 0);
      mc6800_pullAccs (pushedaccs);
      if (!mc6800_regDead (X_IDX, ic))
        {
          mc6800_loadRegFromAop (mc6800_reg_x, xtmp, 0);
        }
      mc6800_freeTempAop (xtmp);
      return;
    }

  asmop *xsave = NULL;
  if (!IS_AOP_XPTR_IN_X (dst) && (IS_AOP_INDEXED (dst) || right->type == AOP_SOF))
    {
      xsave = saveXIfSurv (ic);
    }
  reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_A | MC6800MASK_B);
  int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
  if (right->type == AOP_SOF && IS_AOP_XPTR_IN_X (dst))
    {
      struct xbases xbases;
      mc6800_setupXBases (&xbases, right, NULL, dst);
      mc6800_switchXToAop (&xbases, right);
      mc6800_loadRegFromAop (acc, right, 0);
      mc6800_switchXToAop (&xbases, dst);
      mc6800_freeXBases (&xbases);
      if (!mc6800_regDead (X_IDX, ic))
        {
          mc6800_reg_x->isFree = false;
        }
    }
  else if (right->type == AOP_SOF && dst->type == AOP_XPTR && IS_AOP_D (dst->aopu.aop_xptr.ptr))
    {
      // Save D directly, without D -> X -> TEMP.
      asmop *ptr = dst->aopu.aop_xptr.ptr;
      asmop *ptrsave = mc6800_allocTempAop (2);
      mc6800_storeRegToAop (mc6800_reg_d, ptrsave, 0);
      mc6800_setupXForAop (right);
      mc6800_loadRegFromAop (acc, right, 0);
      dst->aopu.aop_xptr.ptr = ptrsave;
      mc6800_setupXForAop (dst);
      dst->aopu.aop_xptr.ptr = ptr;
      mc6800_freeTempAop (ptrsave);
    }
  else if (dst->type == AOP_XPTR && IS_AOP_D (dst->aopu.aop_xptr.ptr))
    {
      mc6800_setupXForAop (dst);
      mc6800_loadRegFromAop (acc, right, 0);
    }
  else
    {
      mc6800_setupXForAop (right);
      mc6800_loadRegFromAop (acc, right, 0);
      mc6800_setupXForAop (dst);
    }

  if (blen != 8)
    {
      mc6800_AccASL (acc, bstr);
      unsigned char mask = (0xff >> (8 - blen)) << bstr;
      // One read of volatile dst.
      asmop *tmp = mc6800_allocTempAop (1);
      mc6800_emitOpWithAcc ("and", acc, MODE_IMM, "#0x%02x", mask);
      mc6800_storeRegToAop (acc, tmp, 0);
      mc6800_loadRegFromAop (acc, dst, 0);
      mc6800_emitOpWithAcc ("and", acc, MODE_IMM, "#0x%02x", (~mask) & 0xff);
      mc6800_accopWithAop ("ora", acc, tmp, 0);
      mc6800_freeTempAop (tmp);
    }
  mc6800_storeRegToAop (acc, dst, 0);
  mc6800_pullAccs (pushedaccs);
  if (xsave)
    {
      restoreX (xsave);
    }
}

static void
genPointerSetVolatileBits2 (asmop *dst, asmop *right, unsigned blen, iCode *ic)
{
  if (right->type == AOP_LIT)
    {
      asmop *xsave = NULL;
      if (IS_AOP_INDEXED (dst) && !IS_AOP_XPTR_IN_X (dst))
        {
          xsave = saveXIfSurv (ic);
        }
      reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_A | MC6800MASK_B);
      int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
      mc6800_setupXForAop (dst);
      // Bit-field bytes in little-endian order.
      mc6800_loadRegFromConst (acc, byteOfVal (right->aopu.aop_lit, 0));
      mc6800_storeRegToAop (acc, dst, 1);
      if (blen == 16)
        {
          mc6800_loadRegFromConst (acc, byteOfVal (right->aopu.aop_lit, 1));
          mc6800_storeRegToAop (acc, dst, 0);
        }
      else
        {
          unsigned char mask = 0xff >> (16 - blen);
          int litval = byteOfVal (right->aopu.aop_lit, 1) & mask;
          mc6800_loadRegFromAop (acc, dst, 0);
          // Skip AND if all field bits are 1.
          if (litval != mask)
            {
              mc6800_emitOpWithAcc ("and", acc, MODE_IMM, "#0x%02x", (~mask) & 0xff);
            }
          if (litval)
            {
              mc6800_emitOpWithAcc ("ora", acc, MODE_IMM, "#0x%02x", litval);
            }
          mc6800_storeRegToAop (acc, dst, 0);
        }
      mc6800_pullAccs (pushedaccs);
      if (xsave)
        {
          restoreX (xsave);
        }
      return;
    }

  if (IS_AOP_D (right))
    {
      asmop *xsave = NULL;
      if (IS_AOP_INDEXED (dst) && !IS_AOP_XPTR_IN_X (dst))
        {
          xsave = saveXIfSurv (ic);
        }
      if (blen == 16)
        {
          mc6800_setupXForAop (dst);
          mc6800_storeRegToAop (mc6800_reg_b, dst, 1);
          mc6800_storeRegToAop (mc6800_reg_a, dst, 0);
          if (xsave)
            {
              restoreX (xsave);
            }
          return;
        }

      int pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_A);
      mc6800_setupXForAop (dst);
      mc6800_storeRegToAop (mc6800_reg_b, dst, 1);
      reg_info *acc = mc6800_reg_a;
      unsigned char mask = 0xff >> (16 - blen);
      // One read of volatile dst.
      asmop *tmp = mc6800_allocTempAop (1);
      mc6800_emitOpWithAcc ("and", acc, MODE_IMM, "#0x%02x", mask);
      mc6800_storeRegToAop (acc, tmp, 0);
      mc6800_loadRegFromAop (acc, dst, 0);
      mc6800_emitOpWithAcc ("and", acc, MODE_IMM, "#0x%02x", (~mask) & 0xff);
      mc6800_accopWithAop ("ora", acc, tmp, 0);
      mc6800_freeTempAop (tmp);
      mc6800_storeRegToAop (acc, dst, 0);
      mc6800_pullAccs (pushedaccs);
      if (xsave)
        {
          restoreX (xsave);
        }
      return;
    }

  if (IS_AOP_X (right) && IS_AOP_INDEXED (dst) && !IS_AOP_XPTR_IN_X (dst))
    {
      // X input and indexed dst.
      asmop *xtmp = mc6800_allocTempAop (2);
      mc6800_storeRegToAop (mc6800_reg_x, xtmp, 0);
      mc6800_reg_x->isFree = true;
      int pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_D);
      mc6800_setupXForAop (dst);
      mc6800_loadRegFromAop (mc6800_reg_d, xtmp, 0);
      mc6800_storeRegToAop (mc6800_reg_b, dst, 1);
      reg_info *acc = mc6800_reg_a;
      if (blen != 16)
        {
          unsigned char mask = 0xff >> (16 - blen);
          // One read of volatile dst.
          asmop *tmp = mc6800_allocTempAop (1);
          mc6800_emitOpWithAcc ("and", acc, MODE_IMM, "#0x%02x", mask);
          mc6800_storeRegToAop (acc, tmp, 0);
          mc6800_loadRegFromAop (acc, dst, 0);
          mc6800_emitOpWithAcc ("and", acc, MODE_IMM, "#0x%02x", (~mask) & 0xff);
          mc6800_accopWithAop ("ora", acc, tmp, 0);
          mc6800_freeTempAop (tmp);
        }
      mc6800_storeRegToAop (acc, dst, 0);
      mc6800_pullAccs (pushedaccs);
      if (!mc6800_regDead (X_IDX, ic))
        {
          mc6800_loadRegFromAop (mc6800_reg_x, xtmp, 0);
        }
      mc6800_freeTempAop (xtmp);
      return;
    }

  asmop *xsave = NULL;
  if (!IS_AOP_XPTR_IN_X (dst) && (IS_AOP_INDEXED (dst) || right->type == AOP_SOF))
    {
      xsave = saveXIfSurv (ic);
    }
  int pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_D);
  if (right->type == AOP_SOF && IS_AOP_XPTR_IN_X (dst))
    {
      struct xbases xbases;
      mc6800_setupXBases (&xbases, right, NULL, dst);
      mc6800_switchXToAop (&xbases, right);
      mc6800_loadRegFromAop (mc6800_reg_d, right, 0);
      mc6800_switchXToAop (&xbases, dst);
      mc6800_freeXBases (&xbases);
      if (!mc6800_regDead (X_IDX, ic))
        {
          mc6800_reg_x->isFree = false;
        }
    }
  else if (right->type == AOP_SOF && dst->type == AOP_XPTR && IS_AOP_D (dst->aopu.aop_xptr.ptr))
    {
      // Save D directly, without D -> X -> TEMP.
      asmop *ptr = dst->aopu.aop_xptr.ptr;
      asmop *ptrsave = mc6800_allocTempAop (2);
      mc6800_storeRegToAop (mc6800_reg_d, ptrsave, 0);
      mc6800_setupXForAop (right);
      mc6800_loadRegFromAop (mc6800_reg_d, right, 0);
      dst->aopu.aop_xptr.ptr = ptrsave;
      mc6800_setupXForAop (dst);
      dst->aopu.aop_xptr.ptr = ptr;
      mc6800_freeTempAop (ptrsave);
    }
  else if (dst->type == AOP_XPTR && IS_AOP_D (dst->aopu.aop_xptr.ptr))
    {
      mc6800_setupXForAop (dst);
      mc6800_loadRegFromAop (mc6800_reg_d, right, 0);
    }
  else
    {
      mc6800_setupXForAop (right);
      mc6800_loadRegFromAop (mc6800_reg_d, right, 0);
      mc6800_setupXForAop (dst);
    }

  mc6800_storeRegToAop (mc6800_reg_b, dst, 1);
  reg_info *acc = mc6800_reg_a;
  if (blen != 16)
    {
      unsigned char mask = 0xff >> (16 - blen);
      // One read of volatile dst.
      asmop *tmp = mc6800_allocTempAop (1);
      mc6800_emitOpWithAcc ("and", acc, MODE_IMM, "#0x%02x", mask);
      mc6800_storeRegToAop (acc, tmp, 0);
      mc6800_loadRegFromAop (acc, dst, 0);
      mc6800_emitOpWithAcc ("and", acc, MODE_IMM, "#0x%02x", (~mask) & 0xff);
      mc6800_accopWithAop ("ora", acc, tmp, 0);
      mc6800_freeTempAop (tmp);
    }
  mc6800_storeRegToAop (acc, dst, 0);
  mc6800_pullAccs (pushedaccs);
  if (xsave)
    {
      restoreX (xsave);
    }
}

static void
genPointerSetVolatileBitsMANY (asmop *dst, asmop *right, unsigned blen, iCode *ic)
{
  // Bit-field bytes in little-endian order.
  int bytes = blen / 8;
  int rlen = blen % 8;
  if (right->type == AOP_LIT)
    {
      asmop *xsave = NULL;
      if (IS_AOP_INDEXED (dst) && !IS_AOP_XPTR_IN_X (dst))
        {
          xsave = saveXIfSurv (ic);
        }
      reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_A | MC6800MASK_B);
      int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
      mc6800_setupXForAop (dst);
      for (int offset = 0; offset < bytes; offset++)
        {
          int c = byteOfVal (right->aopu.aop_lit, offset);
          if (!offset || c != byteOfVal (right->aopu.aop_lit, offset - 1))
            {
              mc6800_loadRegFromConst (acc, c);
            }
          mc6800_storeRegToAop (acc, dst, dst->size - offset - 1);
        }
      if (rlen)
        {
          unsigned char mask = 0xff >> (8 - rlen);
          int litval = byteOfVal (right->aopu.aop_lit, bytes) & mask;
          mc6800_loadRegFromAop (acc, dst, dst->size - bytes - 1);
          // Skip AND if all field bits are 1.
          if (litval != mask)
            {
              mc6800_emitOpWithAcc ("and", acc, MODE_IMM, "#0x%02x", (~mask) & 0xff);
            }
          if (litval)
            {
              mc6800_emitOpWithAcc ("ora", acc, MODE_IMM, "#0x%02x", litval);
            }
          mc6800_storeRegToAop (acc, dst, dst->size - bytes - 1);
        }
      mc6800_pullAccs (pushedaccs);
      if (xsave)
        {
          restoreX (xsave);
        }
      return;
    }

  asmop *xsave = NULL;
  if ((IS_AOP_INDEXED (dst) || right->type == AOP_SOF) && !IS_AOP_XPTR_IN_X (dst))
    {
      xsave = saveXIfSurv (ic);
    }

  reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_A | MC6800MASK_B);
  int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
  struct xbases xbases;
  mc6800_setupXBases (&xbases, dst, right, NULL);

  for (int offset = 0; offset < bytes; offset++)
    {
      mc6800_switchXToAop (&xbases, right);
      mc6800_loadRegFromAop (acc, right, offset);
      mc6800_switchXToAop (&xbases, dst);
      mc6800_storeRegToAop (acc, dst, dst->size - offset - 1);
    }
  if (rlen)
    {
      unsigned char mask = 0xff >> (8 - rlen);
      mc6800_switchXToAop (&xbases, right);
      mc6800_loadRegFromAop (acc, right, bytes);
      mc6800_switchXToAop (&xbases, dst);
      // One read of volatile dst.
      asmop *tmp = mc6800_allocTempAop (1);
      mc6800_emitOpWithAcc ("and", acc, MODE_IMM, "#0x%02x", mask);
      mc6800_storeRegToAop (acc, tmp, 0);
      mc6800_loadRegFromAop (acc, dst, dst->size - bytes - 1);
      mc6800_emitOpWithAcc ("and", acc, MODE_IMM, "#0x%02x", (~mask) & 0xff);
      mc6800_accopWithAop ("ora", acc, tmp, 0);
      mc6800_freeTempAop (tmp);
      mc6800_storeRegToAop (acc, dst, dst->size - bytes - 1);
    }

  mc6800_freeXBases (&xbases);
  if (IS_AOP_XPTR_IN_X (dst) && !mc6800_regDead (X_IDX, ic))
    {
      mc6800_reg_x->isFree = false;
    }
  mc6800_pullAccs (pushedaccs);
  if (xsave)
    {
      restoreX (xsave);
    }
}

static void
genPointerSetVolatileBits (iCode *ic)
{
  operand *left = IC_LEFT (ic);
  operand *right = IC_RIGHT (ic);
  operand *result = IC_RESULT (ic);
  sym_link *type = operandType (result)->next;
  unsigned blen = SPEC_BLEN (type);
  unsigned bstr = SPEC_BSTR (type);

  D (emitcode (";     genPointerSetVolatileBits", ""));

  mc6800_aopOp (result, ic, false);
  mc6800_aopOp (right, ic, false);

  asmop *dst = mc6800_aopDerefAop (AOP (result), mc6800_decodePointerOffset (left));
  dst->size = getSize (type);
  mc6800_freeAsmop (result, NULL);

  if (blen <= 8)
    {
      genPointerSetVolatileBits1 (dst, AOP (right), blen, bstr, ic);
    }
  else if (blen <= 16)
    {
      genPointerSetVolatileBits2 (dst, AOP (right), blen, ic);
    }
  else
    {
      genPointerSetVolatileBitsMANY (dst, AOP (right), blen, ic);
    }

  mc6800_freeAsmop (right, NULL);
  mc6800_freeAsmop (NULL, dst);
}

static void
genPointerSetValue1 (asmop *dst, asmop *right, const iCode *ic)
{
  if (right->type == AOP_REG)
    {
      asmop *xsave = NULL;
      if (IS_AOP_INDEXED (dst) && !IS_AOP_XPTR_IN_X (dst))
        {
          xsave = saveXIfSurv (ic);
        }
      mc6800_setupXForAop (dst);
      mc6800_storeRegToAop (right->aopu.aop_reg[0], dst, 0);
      if (xsave)
        {
          restoreX (xsave);
        }
      return;
    }

  if (right->type == AOP_LIT)
    {
      asmop *xsave = NULL;
      if (IS_AOP_INDEXED (dst) && !IS_AOP_XPTR_IN_X (dst))
        {
          xsave = saveXIfSurv (ic);
        }
      if (mc6800_aopIsLitVal (right, 0, 1, 0))
        {
          mc6800_setupXForAop (dst);
          mc6800_rmwWithAop ("clr", dst, 0);
          if (xsave)
            {
              restoreX (xsave);
            }
          return;
        }
      reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_A | MC6800MASK_B);
      int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
      mc6800_setupXForAop (dst);
      mc6800_storeConstToAop (byteOfVal (right->aopu.aop_lit, 0), dst, 0, acc);
      mc6800_pullAccs (pushedaccs);
      if (xsave)
        {
          restoreX (xsave);
        }
      return;
    }

  asmop *xsave = NULL;
  if (!IS_AOP_XPTR_IN_X (dst) && (IS_AOP_INDEXED (dst) || right->type == AOP_SOF))
    {
      xsave = saveXIfSurv (ic);
    }

  reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_A | MC6800MASK_B);
  int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
  struct xbases xbases;
  mc6800_setupXBases (&xbases, right, NULL, dst);
  mc6800_switchXToAop (&xbases, right);
  mc6800_loadRegFromAop (acc, right, 0);
  mc6800_switchXToAop (&xbases, dst);
  mc6800_storeRegToAop (acc, dst, 0);
  mc6800_freeXBases (&xbases);
  mc6800_pullAccs (pushedaccs);

  if (IS_AOP_XPTR_IN_X (dst) && !mc6800_regDead (X_IDX, ic))
    {
      mc6800_reg_x->isFree = false;
    }
  if (xsave)
    {
      restoreX (xsave);
    }
}

static void
genPointerSetValue2 (asmop *dst, asmop *right, const iCode *ic)
{
  if (right->type == AOP_LIT)
    {
      if ((dst->type == AOP_DIR || dst->type == AOP_EXT) && mc6800_regDead (X_IDX, ic))
        {
          mc6800_loadRegFromAop (mc6800_reg_x, right, 0);
          mc6800_storeRegToAop (mc6800_reg_x, dst, 0);
          mc6800_reg_x->isFree = true;
          return;
        }

      asmop *xsave = NULL;
      if (IS_AOP_INDEXED (dst) && !IS_AOP_XPTR_IN_X (dst))
        {
          xsave = saveXIfSurv (ic);
        }
      if (mc6800_aopIsLitVal (right, 0, 2, 0))
        {
          mc6800_setupXForAop (dst);
          mc6800_rmwWithAop ("clr", dst, 1);
          mc6800_rmwWithAop ("clr", dst, 0);
          if (xsave)
            {
              restoreX (xsave);
            }
          return;
        }
      reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_A | MC6800MASK_B);
      int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
      mc6800_setupXForAop (dst);
      int high = byteOfVal (right->aopu.aop_lit, 1);
      int low = byteOfVal (right->aopu.aop_lit, 0);
      if (!high)
        {
          mc6800_rmwWithAop ("clr", dst, 1);
        }
      else
        {
          mc6800_storeConstToAop (high, dst, 1, acc);
        }
      if (!low)
        {
          mc6800_rmwWithAop ("clr", dst, 0);
        }
      else if (low == high)
        {
          mc6800_storeRegToAop (acc, dst, 0);
        }
      else
        {
          mc6800_storeConstToAop (low, dst, 0, acc);
        }
      mc6800_pullAccs (pushedaccs);
      if (xsave)
        {
          restoreX (xsave);
        }
      return;
    }

  if (IS_AOP_X (right))
    {
      if (!IS_AOP_INDEXED (dst) || IS_AOP_XPTR_IN_X (dst))
        {
          mc6800_setupXForAop (dst);
          mc6800_storeRegToAop (mc6800_reg_x, dst, 0);
          return;
        }

      // X holds input, but dst needs X.
      asmop *xtmp = mc6800_allocTempAop (2);
      mc6800_storeRegToAop (mc6800_reg_x, xtmp, 0);
      mc6800_reg_x->isFree = true;
      if (mc6800_regDead (D_IDX, ic))
        {
          mc6800_setupXForAop (dst);
          mc6800_loadRegFromAop (mc6800_reg_a, xtmp, 1);
          mc6800_loadRegFromAop (mc6800_reg_b, xtmp, 0);
          mc6800_storeRegToAop (mc6800_reg_a, dst, 1);
          mc6800_storeRegToAop (mc6800_reg_b, dst, 0);
        }
      else
        {
          reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_A | MC6800MASK_B);
          int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
          mc6800_setupXForAop (dst);
          mc6800_loadRegFromAop (acc, xtmp, 1);
          mc6800_storeRegToAop (acc, dst, 1);
          mc6800_loadRegFromAop (acc, xtmp, 0);
          mc6800_storeRegToAop (acc, dst, 0);
          mc6800_pullAccs (pushedaccs);
        }
      if (!mc6800_regDead (X_IDX, ic))
        {
          mc6800_loadRegFromAop (mc6800_reg_x, xtmp, 0);
        }
      mc6800_freeTempAop (xtmp);
      return;
    }

  if (right->type == AOP_REG)
    {
      asmop *xsave = NULL;
      if (IS_AOP_INDEXED (dst) && !IS_AOP_XPTR_IN_X (dst))
        {
          xsave = saveXIfSurv (ic);
        }
      mc6800_setupXForAop (dst);
      mc6800_storeRegToAop (right->aopu.aop_reg[1], dst, 1);
      mc6800_storeRegToAop (right->aopu.aop_reg[0], dst, 0);
      if (xsave)
        {
          restoreX (xsave);
        }
      return;
    }

  if (right->type == AOP_STL)
    {
      asmop *xsave = NULL;
      if (IS_AOP_INDEXED (dst) && !IS_AOP_XPTR_IN_X (dst))
        {
          xsave = saveXIfSurv (ic);
        }
      reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_A | MC6800MASK_B);
      int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
      mc6800_setupXForAop (dst);
      mc6800_makeAopFromStl (dst, right, acc);
      mc6800_pullAccs (pushedaccs);
      if (xsave)
        {
          restoreX (xsave);
        }
      return;
    }

  if ((dst->type == AOP_DIR || dst->type == AOP_EXT)
      && mc6800_regDead (X_IDX, ic))
    {
      mc6800_setupXForAop (right);
      mc6800_loadRegFromAop (mc6800_reg_x, right, 0);
      mc6800_storeRegToAop (mc6800_reg_x, dst, 0);
      mc6800_reg_x->isFree = true;
      return;
    }

  if (IS_AOP_INDEXED (dst) && IS_AOP_INDEXED (right))
    {
      asmop *xsave = NULL;
      if (!IS_AOP_XPTR_IN_X (dst))
        {
          xsave = saveXIfSurv (ic);
        }
      int pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_D);
      struct xbases xbases;
      mc6800_setupXBases (&xbases, right, NULL, dst);
      mc6800_switchXToAop (&xbases, right);
      mc6800_loadRegFromAop (mc6800_reg_a, right, 1);
      mc6800_loadRegFromAop (mc6800_reg_b, right, 0);
      mc6800_switchXToAop (&xbases, dst);
      mc6800_storeRegToAop (mc6800_reg_a, dst, 1);
      mc6800_storeRegToAop (mc6800_reg_b, dst, 0);
      mc6800_freeXBases (&xbases);
      mc6800_pullAccs (pushedaccs);
      if (IS_AOP_XPTR_IN_X (dst) && !mc6800_regDead (X_IDX, ic))
        {
          mc6800_reg_x->isFree = false;
        }
      if (xsave)
        {
          restoreX (xsave);
        }
      return;
    }

  if (mc6800_regDead (D_IDX, ic))
    {
      asmop *xsave = NULL;
      if (!IS_AOP_XPTR_IN_X (dst) && (IS_AOP_INDEXED (dst) || right->type == AOP_SOF))
        {
          xsave = saveXIfSurv (ic);
        }
      struct xbases xbases;
      mc6800_setupXBases (&xbases, right, NULL, dst);
      mc6800_switchXToAop (&xbases, right);
      mc6800_loadRegFromAop (mc6800_reg_a, right, 1);
      mc6800_loadRegFromAop (mc6800_reg_b, right, 0);
      mc6800_switchXToAop (&xbases, dst);
      mc6800_storeRegToAop (mc6800_reg_a, dst, 1);
      mc6800_storeRegToAop (mc6800_reg_b, dst, 0);
      mc6800_freeXBases (&xbases);
      if (IS_AOP_XPTR_IN_X (dst) && !mc6800_regDead (X_IDX, ic))
        {
          mc6800_reg_x->isFree = false;
        }
      if (xsave)
        {
          restoreX (xsave);
        }
      return;
    }

  asmop *xsave = NULL;
  if (!IS_AOP_XPTR_IN_X (dst) && (IS_AOP_INDEXED (dst) || right->type == AOP_SOF))
    {
      xsave = saveXIfSurv (ic);
    }

  reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_A | MC6800MASK_B);
  int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
  struct xbases xbases;
  mc6800_setupXBases (&xbases, right, NULL, dst);
  mc6800_switchXToAop (&xbases, right);
  mc6800_loadRegFromAop (acc, right, 1);
  mc6800_switchXToAop (&xbases, dst);
  mc6800_storeRegToAop (acc, dst, 1);
  mc6800_switchXToAop (&xbases, right);
  mc6800_loadRegFromAop (acc, right, 0);
  mc6800_switchXToAop (&xbases, dst);
  mc6800_storeRegToAop (acc, dst, 0);
  mc6800_freeXBases (&xbases);
  mc6800_pullAccs (pushedaccs);

  if (IS_AOP_XPTR_IN_X (dst) && !mc6800_regDead (X_IDX, ic))
    {
      mc6800_reg_x->isFree = false;
    }
  if (xsave)
    {
      restoreX (xsave);
    }
}

static void
genPointerSetValueMANY (asmop *dst, asmop *right, const iCode *ic)
{
  if (right->type == AOP_LIT)
    {
      asmop *xsave = NULL;
      if (IS_AOP_INDEXED (dst) && !IS_AOP_XPTR_IN_X (dst))
        {
          xsave = saveXIfSurv (ic);
        }
      if (dst->size <= sizeof (unsigned long long) && mc6800_aopIsLitVal (right, 0, dst->size, 0))
        {
          mc6800_setupXForAop (dst);
          for (int offset = dst->size - 1; offset >= 0; offset--)
            {
              mc6800_rmwWithAop ("clr", dst, offset);
            }
          if (xsave)
            {
              restoreX (xsave);
            }
          return;
        }

      reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_A | MC6800MASK_B);
      int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
      mc6800_setupXForAop (dst);
      for (int offset = dst->size - 1; offset >= 0; offset--)
        {
          int c = byteOfVal (right->aopu.aop_lit, offset);
          if (!c)
            {
              mc6800_rmwWithAop ("clr", dst, offset);
            }
          else
            {
              mc6800_storeConstToAop (c, dst, offset, acc);
            }
        }
      mc6800_pullAccs (pushedaccs);
      if (xsave)
        {
          restoreX (xsave);
        }
      return;
    }

  if (mc6800_regDead (D_IDX, ic))
    {
      asmop *xsave = NULL;
      if (!IS_AOP_XPTR_IN_X (dst) && (IS_AOP_INDEXED (dst) || right->type == AOP_SOF))
        {
          xsave = saveXIfSurv (ic);
        }
      struct xbases xbases;
      mc6800_setupXBases (&xbases, right, NULL, dst);
      for (int offset = dst->size - 1; offset > 0; offset -= 2)
        {
          mc6800_switchXToAop (&xbases, right);
          mc6800_loadRegFromAop (mc6800_reg_a, right, offset);
          mc6800_loadRegFromAop (mc6800_reg_b, right, offset - 1);
          mc6800_switchXToAop (&xbases, dst);
          mc6800_storeRegToAop (mc6800_reg_a, dst, offset);
          mc6800_storeRegToAop (mc6800_reg_b, dst, offset - 1);
        }
      if (dst->size % 2)
        {
          mc6800_switchXToAop (&xbases, right);
          mc6800_loadRegFromAop (mc6800_reg_b, right, 0);
          mc6800_switchXToAop (&xbases, dst);
          mc6800_storeRegToAop (mc6800_reg_b, dst, 0);
        }
      mc6800_freeXBases (&xbases);
      if (IS_AOP_XPTR_IN_X (dst) && !mc6800_regDead (X_IDX, ic))
        {
          mc6800_reg_x->isFree = false;
        }
      if (xsave)
        {
          restoreX (xsave);
        }
      return;
    }

  asmop *xsave = NULL;
  if (!IS_AOP_XPTR_IN_X (dst) && (IS_AOP_INDEXED (dst) || right->type == AOP_SOF))
    {
      xsave = saveXIfSurv (ic);
    }

  reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_A | MC6800MASK_B);
  int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
  struct xbases xbases;
  mc6800_setupXBases (&xbases, right, NULL, dst);
  for (int offset = dst->size - 1; offset >= 0; offset--)
    {
      mc6800_switchXToAop (&xbases, right);
      mc6800_loadRegFromAop (acc, right, offset);
      mc6800_switchXToAop (&xbases, dst);
      mc6800_storeRegToAop (acc, dst, offset);
    }
  mc6800_freeXBases (&xbases);
  mc6800_pullAccs (pushedaccs);

  if (IS_AOP_XPTR_IN_X (dst) && !mc6800_regDead (X_IDX, ic))
    {
      mc6800_reg_x->isFree = false;
    }
  if (xsave)
    {
      restoreX (xsave);
    }
}

static void
genPointerSetValue (iCode *ic)
{
  operand *left = IC_LEFT (ic);
  operand *right = IC_RIGHT (ic);
  operand *result = IC_RESULT (ic);

  D (emitcode (";     genPointerSetValue", ""));

  mc6800_aopOp (result, ic, false);
  mc6800_aopOp (right, ic, false);

  asmop *dst = mc6800_aopDerefAop (AOP (result), mc6800_decodePointerOffset (left));
  dst->size = AOP_SIZE (right);
  mc6800_freeAsmop (result, NULL);

  switch (dst->size)
    {
    case 1:
      genPointerSetValue1 (dst, AOP (right), ic);
      break;
    case 2:
      genPointerSetValue2 (dst, AOP (right), ic);
      break;
    default:
      genPointerSetValueMANY (dst, AOP (right), ic);
      break;
    }

  mc6800_freeAsmop (right, NULL);
  mc6800_freeAsmop (NULL, dst);
}

static void
genPointerSetVolatileValue1 (asmop *dst, asmop *right, const iCode *ic)
{
  if (right->type == AOP_REG)
    {
      asmop *xsave = NULL;
      if (IS_AOP_INDEXED (dst) && !IS_AOP_XPTR_IN_X (dst))
        {
          xsave = saveXIfSurv (ic);
        }
      mc6800_setupXForAop (dst);
      mc6800_storeRegToAop (right->aopu.aop_reg[0], dst, 0);
      if (xsave)
        {
          restoreX (xsave);
        }
      return;
    }

  if (right->type == AOP_LIT)
    {
      asmop *xsave = NULL;
      if (IS_AOP_INDEXED (dst) && !IS_AOP_XPTR_IN_X (dst))
        {
          xsave = saveXIfSurv (ic);
        }
      reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_A | MC6800MASK_B);
      int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
      mc6800_setupXForAop (dst);
      mc6800_loadRegFromConst (acc, byteOfVal (right->aopu.aop_lit, 0));
      mc6800_storeRegToAop (acc, dst, 0);
      mc6800_pullAccs (pushedaccs);
      if (xsave)
        {
          restoreX (xsave);
        }
      return;
    }

  asmop *xsave = NULL;
  if (!IS_AOP_XPTR_IN_X (dst) && (IS_AOP_INDEXED (dst) || right->type == AOP_SOF))
    {
      xsave = saveXIfSurv (ic);
    }

  reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_A | MC6800MASK_B);
  int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
  struct xbases xbases;
  mc6800_setupXBases (&xbases, right, NULL, dst);
  mc6800_switchXToAop (&xbases, right);
  mc6800_loadRegFromAop (acc, right, 0);
  mc6800_switchXToAop (&xbases, dst);
  mc6800_storeRegToAop (acc, dst, 0);
  mc6800_freeXBases (&xbases);
  mc6800_pullAccs (pushedaccs);

  if (IS_AOP_XPTR_IN_X (dst) && !mc6800_regDead (X_IDX, ic))
    {
      mc6800_reg_x->isFree = false;
    }
  if (xsave)
    {
      restoreX (xsave);
    }
}

static void
genPointerSetVolatileValue2 (asmop *dst, asmop *right, const iCode *ic)
{
  if (right->type == AOP_LIT)
    {
      if ((dst->type == AOP_DIR || dst->type == AOP_EXT) && mc6800_regDead (X_IDX, ic))
        {
          mc6800_loadRegFromAop (mc6800_reg_x, right, 0);
          mc6800_storeRegToAop (mc6800_reg_x, dst, 0);
          mc6800_reg_x->isFree = true;
          return;
        }

      asmop *xsave = NULL;
      if (IS_AOP_INDEXED (dst) && !IS_AOP_XPTR_IN_X (dst))
        {
          xsave = saveXIfSurv (ic);
        }
      reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_A | MC6800MASK_B);
      int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
      mc6800_setupXForAop (dst);
      int high = byteOfVal (right->aopu.aop_lit, 1);
      int low = byteOfVal (right->aopu.aop_lit, 0);
      mc6800_loadRegFromConst (acc, high);
      mc6800_storeRegToAop (acc, dst, 1);
      if (low != high)
        {
          mc6800_loadRegFromConst (acc, low);
        }
      mc6800_storeRegToAop (acc, dst, 0);
      mc6800_pullAccs (pushedaccs);
      if (xsave)
        {
          restoreX (xsave);
        }
      return;
    }

  if (IS_AOP_X (right))
    {
      if (!IS_AOP_INDEXED (dst) || IS_AOP_XPTR_IN_X (dst))
        {
          mc6800_setupXForAop (dst);
          mc6800_storeRegToAop (mc6800_reg_x, dst, 0);
          return;
        }

      // X holds input, but dst needs X.
      asmop *xtmp = mc6800_allocTempAop (2);
      mc6800_storeRegToAop (mc6800_reg_x, xtmp, 0);
      mc6800_reg_x->isFree = true;
      int pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_D);
      mc6800_setupXForAop (dst);
      mc6800_loadRegFromAop (mc6800_reg_a, xtmp, 1);
      mc6800_loadRegFromAop (mc6800_reg_b, xtmp, 0);
      mc6800_storeRegToAop (mc6800_reg_a, dst, 1);
      mc6800_storeRegToAop (mc6800_reg_b, dst, 0);
      mc6800_pullAccs (pushedaccs);
      if (!mc6800_regDead (X_IDX, ic))
        {
          mc6800_loadRegFromAop (mc6800_reg_x, xtmp, 0);
        }
      mc6800_freeTempAop (xtmp);
      return;
    }

  if (right->type == AOP_REG)
    {
      asmop *xsave = NULL;
      if (IS_AOP_INDEXED (dst) && !IS_AOP_XPTR_IN_X (dst))
        {
          xsave = saveXIfSurv (ic);
        }
      mc6800_setupXForAop (dst);
      mc6800_storeRegToAop (right->aopu.aop_reg[1], dst, 1);
      mc6800_storeRegToAop (right->aopu.aop_reg[0], dst, 0);
      if (xsave)
        {
          restoreX (xsave);
        }
      return;
    }

  if (right->type == AOP_STL)
    {
      asmop *xsave = NULL;
      if (IS_AOP_INDEXED (dst) && !IS_AOP_XPTR_IN_X (dst))
        {
          xsave = saveXIfSurv (ic);
        }
      int pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_D);
      struct xbases xbases;
      mc6800_setupXBases (&xbases, right, NULL, dst);
      mc6800_switchXToAop (&xbases, right);
      mc6800_loadRegFromAop (mc6800_reg_d, right, 0);
      mc6800_switchXToAop (&xbases, dst);
      mc6800_storeRegToAop (mc6800_reg_a, dst, 1);
      mc6800_storeRegToAop (mc6800_reg_b, dst, 0);
      mc6800_freeXBases (&xbases);
      mc6800_pullAccs (pushedaccs);
      if (IS_AOP_XPTR_IN_X (dst) && !mc6800_regDead (X_IDX, ic))
        {
          mc6800_reg_x->isFree = false;
        }
      if (xsave)
        {
          restoreX (xsave);
        }
      return;
    }

  if ((dst->type == AOP_DIR || dst->type == AOP_EXT)
      && mc6800_regDead (X_IDX, ic))
    {
      mc6800_setupXForAop (right);
      mc6800_loadRegFromAop (mc6800_reg_x, right, 0);
      mc6800_storeRegToAop (mc6800_reg_x, dst, 0);
      mc6800_reg_x->isFree = true;
      return;
    }

  asmop *xsave = NULL;
  if (!IS_AOP_XPTR_IN_X (dst) && (IS_AOP_INDEXED (dst) || right->type == AOP_SOF))
    {
      xsave = saveXIfSurv (ic);
    }

  // Read all bytes before writing, high byte first.
  int pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_D);
  struct xbases xbases;
  mc6800_setupXBases (&xbases, right, NULL, dst);
  mc6800_switchXToAop (&xbases, right);
  mc6800_loadRegFromAop (mc6800_reg_a, right, 1);
  mc6800_loadRegFromAop (mc6800_reg_b, right, 0);
  mc6800_switchXToAop (&xbases, dst);
  mc6800_storeRegToAop (mc6800_reg_a, dst, 1);
  mc6800_storeRegToAop (mc6800_reg_b, dst, 0);
  mc6800_freeXBases (&xbases);
  mc6800_pullAccs (pushedaccs);

  if (IS_AOP_XPTR_IN_X (dst) && !mc6800_regDead (X_IDX, ic))
    {
      mc6800_reg_x->isFree = false;
    }
  if (xsave)
    {
      restoreX (xsave);
    }
}

static void
genPointerSetVolatileValueMANY (asmop *dst, asmop *right, const iCode *ic)
{
  if (right->type == AOP_LIT)
    {
      asmop *xsave = NULL;
      if (IS_AOP_INDEXED (dst) && !IS_AOP_XPTR_IN_X (dst))
        {
          xsave = saveXIfSurv (ic);
        }
      reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_A | MC6800MASK_B);
      int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
      mc6800_setupXForAop (dst);
      for (int offset = dst->size - 1; offset >= 0; offset--)
        {
          int c = byteOfVal (right->aopu.aop_lit, offset);
          if (offset == dst->size - 1 || c != byteOfVal (right->aopu.aop_lit, offset + 1))
            {
              mc6800_loadRegFromConst (acc, c);
            }
          mc6800_storeRegToAop (acc, dst, offset);
        }
      mc6800_pullAccs (pushedaccs);
      if (xsave)
        {
          restoreX (xsave);
        }
      return;
    }

  if (mc6800_regDead (D_IDX, ic))
    {
      asmop *xsave = NULL;
      if (!IS_AOP_XPTR_IN_X (dst) && (IS_AOP_INDEXED (dst) || right->type == AOP_SOF))
        {
          xsave = saveXIfSurv (ic);
        }
      struct xbases xbases;
      mc6800_setupXBases (&xbases, right, NULL, dst);
      for (int offset = dst->size - 1; offset > 0; offset -= 2)
        {
          mc6800_switchXToAop (&xbases, right);
          mc6800_loadRegFromAop (mc6800_reg_a, right, offset);
          mc6800_loadRegFromAop (mc6800_reg_b, right, offset - 1);
          mc6800_switchXToAop (&xbases, dst);
          mc6800_storeRegToAop (mc6800_reg_a, dst, offset);
          mc6800_storeRegToAop (mc6800_reg_b, dst, offset - 1);
        }
      if (dst->size % 2)
        {
          mc6800_switchXToAop (&xbases, right);
          mc6800_loadRegFromAop (mc6800_reg_b, right, 0);
          mc6800_switchXToAop (&xbases, dst);
          mc6800_storeRegToAop (mc6800_reg_b, dst, 0);
        }
      mc6800_freeXBases (&xbases);
      if (IS_AOP_XPTR_IN_X (dst) && !mc6800_regDead (X_IDX, ic))
        {
          mc6800_reg_x->isFree = false;
        }
      if (xsave)
        {
          restoreX (xsave);
        }
      return;
    }

  asmop *xsave = NULL;
  if (!IS_AOP_XPTR_IN_X (dst) && (IS_AOP_INDEXED (dst) || right->type == AOP_SOF))
    {
      xsave = saveXIfSurv (ic);
    }

  reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_A | MC6800MASK_B);
  int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
  struct xbases xbases;
  mc6800_setupXBases (&xbases, right, NULL, dst);
  for (int offset = dst->size - 1; offset >= 0; offset--)
    {
      mc6800_switchXToAop (&xbases, right);
      mc6800_loadRegFromAop (acc, right, offset);
      mc6800_switchXToAop (&xbases, dst);
      mc6800_storeRegToAop (acc, dst, offset);
    }
  mc6800_freeXBases (&xbases);
  mc6800_pullAccs (pushedaccs);

  if (IS_AOP_XPTR_IN_X (dst) && !mc6800_regDead (X_IDX, ic))
    {
      mc6800_reg_x->isFree = false;
    }
  if (xsave)
    {
      restoreX (xsave);
    }
}

static void
genPointerSetVolatileValue (iCode *ic)
{
  operand *left = IC_LEFT (ic);
  operand *right = IC_RIGHT (ic);
  operand *result = IC_RESULT (ic);

  D (emitcode (";     genPointerSetVolatileValue", ""));

  mc6800_aopOp (result, ic, false);
  mc6800_aopOp (right, ic, false);

  asmop *dst = mc6800_aopDerefAop (AOP (result), mc6800_decodePointerOffset (left));
  dst->size = AOP_SIZE (right);
  mc6800_freeAsmop (result, NULL);

  switch (dst->size)
    {
    case 1:
      genPointerSetVolatileValue1 (dst, AOP (right), ic);
      break;
    case 2:
      genPointerSetVolatileValue2 (dst, AOP (right), ic);
      break;
    default:
      genPointerSetVolatileValueMANY (dst, AOP (right), ic);
      break;
    }

  mc6800_freeAsmop (right, NULL);
  mc6800_freeAsmop (NULL, dst);
}

/*-----------------------------------------------------------------*/
/* genPointerSet - stores the value into a pointer location        */
/*-----------------------------------------------------------------*/
void
mc6800_genPointerSet (iCode *ic)
{
  sym_link *type = operandType (IC_RESULT (ic))->next;

  D (emitcode (";     genPointerSet", ""));

  wassert (type);

  if (IS_VOLATILE (type) && IS_BITVAR (type))
    {
      genPointerSetVolatileBits (ic);
    }
  else if (IS_VOLATILE (type) && !IS_BITVAR (type))
    {
      genPointerSetVolatileValue (ic);
    }
  else if (!IS_VOLATILE (type) && IS_BITVAR (type))
    {
      genPointerSetBits (ic);
    }
  else // !IS_VOLATILE (type) && !IS_BITVAR (type)
    {
      genPointerSetValue (ic);
    }
}

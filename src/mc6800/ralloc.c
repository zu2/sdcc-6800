/*------------------------------------------------------------------------

  SDCCralloc.c - source file for register allocation. 68MC6800 specific

                Written By -  Sandeep Dutta . sandeep.dutta@usa.net (1998)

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

   In other words, you are welcome to use, share and improve this program.
   You are forbidden to forbid anyone else to use, share and improve
   what you give them.   Help stamp out software-hoarding!
-------------------------------------------------------------------------*/

#include "common.h"
#include "ralloc.h"
#include "gen.h"
#include "dbuf_string.h"

/* Shared with gen.c */
bool mc6800_far_frame;
static int mc6800_call_stack_size;

/* 6800 registers */
reg_info regsmc6800[] =
{

  {A_IDX,   "a",  MC6800MASK_A,  1, {A_IDX}, NULL, 0},
  {B_IDX,   "b",  MC6800MASK_B,  1, {B_IDX}, NULL, 0},
  {XL_IDX,  "xl", MC6800MASK_XL, 1, {XL_IDX}, NULL, 0},
  {XH_IDX,  "xh", MC6800MASK_XH, 1, {XH_IDX}, NULL, 0},
  {IREG0L_IDX, "IREG0+1", 0, 1, {IREG0L_IDX}, NULL, 0},
  {IREG0H_IDX, "IREG0", 0, 1, {IREG0H_IDX}, NULL, 0},
  {IREG1L_IDX, "IREG1+1", 0, 1, {IREG1L_IDX}, NULL, 0},
  {IREG1H_IDX, "IREG1", 0, 1, {IREG1H_IDX}, NULL, 0},
  {IREG2L_IDX, "IREG2+1", 0, 1, {IREG2L_IDX}, NULL, 0},
  {IREG2H_IDX, "IREG2", 0, 1, {IREG2H_IDX}, NULL, 0},
  {IREG3L_IDX, "IREG3+1", 0, 1, {IREG3L_IDX}, NULL, 0},
  {IREG3H_IDX, "IREG3", 0, 1, {IREG3H_IDX}, NULL, 0},
  {IREG4L_IDX, "IREG4+1", 0, 1, {IREG4L_IDX}, NULL, 0},
  {IREG4H_IDX, "IREG4", 0, 1, {IREG4H_IDX}, NULL, 0},
  {X_IDX,   "x",  MC6800MASK_X,  2, {XL_IDX, XH_IDX}, NULL, 0},
  {D_IDX,   "d",  MC6800MASK_D,  2, {B_IDX, A_IDX}, NULL, 0},
  {IREG1_IDX, "ireg1", 0, 2, {IREG1L_IDX, IREG1H_IDX}, NULL, 0},
  {IREG2_IDX, "ireg2", 0, 2, {IREG2L_IDX, IREG2H_IDX}, NULL, 0},
  {IREG3_IDX, "ireg3", 0, 2, {IREG3L_IDX, IREG3H_IDX}, NULL, 0},
  {IREG4_IDX, "ireg4", 0, 2, {IREG4L_IDX, IREG4H_IDX}, NULL, 0},

  {CND_IDX, "C",  0, 1, {CND_IDX}, NULL, 0},
  {SP_IDX,  "sp", 0, 1, {SP_IDX}, NULL, 0},
};
static const int mc6800_nRegs = IREG4_IDX + 1;

reg_info *mc6800_reg_a;
reg_info *mc6800_reg_b;
reg_info *mc6800_reg_x;
reg_info *mc6800_reg_d;
reg_info *mc6800_reg_sp;

/*-----------------------------------------------------------------*/
/* mc6800_regWithIdx - returns pointer to register with index number */
/*-----------------------------------------------------------------*/
reg_info *
mc6800_regWithIdx (int idx)
{
  int i;

  for (i = 0; i < mc6800_nRegs; i++)
    if (regsmc6800[i].rIdx == idx)
      return &regsmc6800[i];

  werror (E_INTERNAL_ERROR, __FILE__, __LINE__,
          "regWithIdx not found");
  exit (1);
}

/*-----------------------------------------------------------------*/
/* createStackSpil - create a location on the stack to spil        */
/*-----------------------------------------------------------------*/
static symbol *
createStackSpil (symbol * sym)
{
  static int slocNum;
  symbol *sloc = NULL;
  struct dbuf_s dbuf;

  dbuf_init (&dbuf, 128);
  dbuf_printf (&dbuf, "sloc%d", slocNum++);
  sloc = newiTemp (dbuf_c_str (&dbuf));
  dbuf_destroy (&dbuf);

  /* set the type to the spilling symbol */
  sloc->type = copyLinkChain (sym->type);
  sloc->etype = getSpec (sloc->type);
  SPEC_SCLS (sloc->etype) = options.xdata_spill ? S_XDATA : S_DATA;
  SPEC_EXTR (sloc->etype) = 0;
  SPEC_STAT (sloc->etype) = 0;
  SPEC_VOLATILE(sloc->etype) = 0;
  SPEC_ABSA(sloc->etype) = 0;

  allocLocal (sloc);

  sloc->isref = 1;              /* to prevent compiler warning */

  /* if it is on the stack then update the stack */
  if (IN_STACK (sloc->etype))
    currFunc->stack += getSize (sloc->type);

  sym->usl.spillLoc = sloc;
  sym->stackSpil = 1;

  /* add it to the set of itempStack set
     of the spill location */
  addSetHead (&sloc->usl.itmpStack, sym);
  return sym;
}

/*-----------------------------------------------------------------*/
/* spillThis - spils a specific operand                            */
/*-----------------------------------------------------------------*/
void
mc6800SpillThis (symbol * sym)
{
  wassert (!sym->regs[0]);

  /* if this is rematerializable or has a spillLocation
     we are okay, else we need to create a spillLocation
     for it */
  if (!(sym->remat || sym->usl.spillLoc))
    createStackSpil (sym);

  /* mark it as spilt */
  sym->isspilt = sym->spillA = 1;

  if (sym->usl.spillLoc && !sym->remat)
    sym->usl.spillLoc->allocreq++;
  return;
}

/*------------------------------------------------------------------*/
/* verifyRegsAssigned - make sure an iTemp is properly initialized; */
/* it should either have registers or have beed spilled. Otherwise, */
/* there was an uninitialized variable, so just spill this to get   */
/* the operand in a valid state.                                    */
/*------------------------------------------------------------------*/
static void
verifyRegsAssigned (operand *op, iCode * ic)
{
  symbol * sym;

  if (!op) return;
  if (!IS_ITEMP (op)) return;

  sym = OP_SYMBOL (op);
  if (sym->regType == REG_CND) return;
  if (sym->isspilt) return;
  if (!sym->nRegs) return;
  if (sym->regs[0]) return;

  mc6800SpillThis (sym);
}

/*-----------------------------------------------------------------*/
/* regTypeNum - computes the type & number of registers required   */
/*-----------------------------------------------------------------*/
static void
regTypeNum (void)
{
  symbol *sym;
  int k;

  /* for each live range do */
  for (sym = hTabFirstItem (liveRanges, &k); sym;
       sym = hTabNextItem (liveRanges, &k))
    {
      /* if used zero times then no registers needed */
      if ((sym->liveTo - sym->liveFrom) == 0)
        continue;

      /* if the live range is a temporary */
      if (sym->isitmp)
        {
          /* if the type is marked as a conditional */
          if (sym->regType == REG_CND)
            continue;

          /* if not then we require registers */
          sym->nRegs = ((IS_AGGREGATE (sym->type) || sym->isptr) ?
                        getSize (sym->type = aggrToPtr (sym->type, false)) :
                        getSize (sym->type));
          if (sym->nRegs > 8)
            {
              fprintf (stderr, "allocated more than 8 registers for type ");
              printTypeChain (sym->type, stderr);
              fprintf (stderr, "\n");
            }

          sym->regType = REG_GPR;
        }
      else
        /* for the first run we don't provide */
        /* registers for true symbols we will */
        /* see how things go                  */
        sym->nRegs = 0;
    }
}

/*-----------------------------------------------------------------*/
/* packRegsForAssign - register reduction for assignment           */
/*-----------------------------------------------------------------*/
static int
packRegsForAssign (iCode * ic, eBBlock * ebp)
{
  iCode *dic, *sic;

  if (!IS_ITEMP (IC_RIGHT (ic)) ||
      OP_SYMBOL (IC_RIGHT (ic))->isind ||
      OP_LIVETO (IC_RIGHT (ic)) > ic->seq)
    {
      return 0;
    }

  /* find the definition of iTempNN scanning backwards if we find
     a use of the true symbol before we find the definition then
     we cannot */
  for (dic = ic->prev; dic; dic = dic->prev)
    {
      if (dic->op == CRITICAL || dic->op == INLINEASM)
        {
          dic = NULL;
          break;
        }

      if (SKIP_IC2 (dic))
        continue;

      if (IS_TRUE_SYMOP (IC_RESULT (dic)) &&
          IS_OP_VOLATILE (IC_RESULT (dic)))
        {
          dic = NULL;
          break;
        }

      if (IS_SYMOP (IC_RESULT (dic)) &&
          IC_RESULT (dic)->key == IC_RIGHT (ic)->key)
        {
          if (POINTER_SET (dic))
            dic = NULL;
          break;
        }

      if (IS_SYMOP (IC_RIGHT (dic)) &&
          (IC_RIGHT (dic)->key == IC_RESULT (ic)->key ||
           IC_RIGHT (dic)->key == IC_RIGHT (ic)->key))
        {
          dic = NULL;
          break;
        }

      if (IS_SYMOP (IC_LEFT (dic)) &&
          (IC_LEFT (dic)->key == IC_RESULT (ic)->key ||
           IC_LEFT (dic)->key == IC_RIGHT (ic)->key))
        {
          dic = NULL;
          break;
        }

      if (POINTER_SET (dic) &&
          IC_RESULT (dic)->key == IC_RESULT (ic)->key)
        {
          dic = NULL;
          break;
        }

      if (dic->op == CALL || dic->op == PCALL)
        {
          dic = NULL;
          break;
        }
    }

  if (!dic)
    return 0;                   /* did not find */

  if (IS_VOLATILE (operandType (IC_RESULT (ic))))
    return 0;

  /* check that right is not a bit */
  if (IS_BITFIELD (operandType (IC_RESULT (dic))) && !IS_BITFIELD (operandType (IC_RESULT (ic))))
    return 0;

  /* found the definition */

  /* delete from liverange table also
     delete from all the points inbetween and the new
     one */
  for (sic = dic; sic != ic; sic = sic->next)
    {
      bitVectUnSetBit (sic->rlive, IC_RESULT (ic)->key);
      if (IS_ITEMP (IC_RESULT (dic)))
        bitVectSetBit (sic->rlive, IC_RESULT (dic)->key);
    }

  /* replace the result with the result of */
  /* this assignment and remove this assignment */
  bitVectUnSetBit (OP_SYMBOL (IC_RESULT (dic))->defs, dic->key);
  ReplaceOpWithCheaperOp (&IC_RESULT (dic), IC_RESULT (ic));

  if (IS_ITEMP (IC_RESULT (dic)) && OP_SYMBOL (IC_RESULT (dic))->liveFrom > dic->seq)
    {
      OP_SYMBOL (IC_RESULT (dic))->liveFrom = dic->seq;
    }
  // TODO: and the otherway around?

  remiCodeFromeBBlock (ebp, ic);
  bitVectUnSetBit (OP_DEFS (IC_RESULT (ic)), ic->key);
  bitVectUnSetBit (OP_USES (IC_RIGHT (ic)), ic->key);
  hTabDeleteItem (&iCodehTab, ic->key, ic, DELETE_ITEM, NULL);
  OP_DEFS (IC_RESULT (dic)) = bitVectSetBit (OP_DEFS (IC_RESULT (dic)), dic->key);
  return 1;
}

/*-----------------------------------------------------------------*/
/* packRegsForOneuse - use the variable instead of its single-use  */
/*                     copy in an iTemp                            */
/*-----------------------------------------------------------------*/
static int
packRegsForOneuse (iCode *ic, operand **opp, eBBlock *ebp)
{
  iCode *dic;
  operand *op = *opp;

  if (!IS_ITEMP (op))
    return 0;

  if (OP_SYMBOL (op)->remat)
    return 0;

  if (bitVectnBitsOn (OP_USES (op)) != 1 || bitVectnBitsOn (OP_DEFS (op)) != 1)
    return 0;

  if (IS_SYMOP (IC_LEFT (ic)) && IS_SYMOP (IC_RIGHT (ic)) && IC_LEFT (ic)->key == IC_RIGHT (ic)->key)
    return 0;

  if (!(dic = hTabItemWithKey (iCodehTab, bitVectFirstBit (OP_DEFS (op)))))
    return 0;

  if (dic->seq < ebp->fSeq || dic->seq > ebp->lSeq)
    return 0;

  if (dic->op != '=' || POINTER_SET (dic) || !IS_TRUE_SYMOP (IC_RIGHT (dic)) || isOperandVolatile (IC_RIGHT (dic), true))
    return 0;

  if (compareType (operandType (op), operandType (IC_RIGHT (dic)), false) != 1)
    return 0;

  for (iCode *nic = dic->next; nic && nic != ic; nic = nic->next)
    {
      if (nic->op == CALL || nic->op == PCALL || POINTER_SET (nic) ||
          nic->op == INLINEASM || nic->op == CRITICAL || nic->op == ENDCRITICAL)
        return 0;

      if (nic->op == ADDRESS_OF && OP_SYMBOL (IC_RESULT (nic))->remat)
        continue;

      if (isOperandGlobal (IC_RESULT (nic)))
        return 0;

      if (IS_SYMOP (IC_RESULT (nic)) && IC_RESULT (nic)->key == IC_RIGHT (dic)->key)
        return 0;
    }

  *opp = operandFromOperand (IC_RIGHT (dic));
  (*opp)->isaddr = true;

  bitVectUnSetBit (OP_SYMBOL (op)->defs, dic->key);
  bitVectUnSetBit (OP_SYMBOL (op)->uses, ic->key);
  bitVectUnSetBit (OP_USES (IC_RIGHT (dic)), dic->key);
  OP_USES (IC_RIGHT (dic)) = bitVectSetBit (OP_USES (IC_RIGHT (dic)), ic->key);

  for (iCode *nic = dic; nic != ic; nic = nic->next)
    bitVectUnSetBit (nic->rlive, op->key);

  remiCodeFromeBBlock (ebp, dic);
  hTabDeleteItem (&iCodehTab, dic->key, dic, DELETE_ITEM, NULL);

  return 1;
}

/*------------------------------------------------------------------*/
/* moveSendToCall - move SEND to immediately precede its CALL/PCALL */
/*------------------------------------------------------------------*/
static iCode *
moveSendToCall (iCode *sic, eBBlock *ebp)
{
  iCode * prev = sic->prev;
  iCode * sic2 = NULL;
  iCode * cic;

  /* Go find the CALL/PCALL */
  cic = sic;
  while (cic && cic->op != CALL && cic->op != PCALL)
    cic = cic->next;
  if (!cic)
    return sic;

  /* Is there a second SEND? If so, we'll need to move it too. */
  if (sic->next->op == SEND)
    sic2 = sic->next;

  /* relocate the SEND(s) */
  remiCodeFromeBBlock (ebp, sic);
  addiCodeToeBBlock (ebp, sic, cic);
  if (sic2)
    {
      remiCodeFromeBBlock (ebp, sic2);
      addiCodeToeBBlock (ebp, sic2, cic);
    }

  /* Return the iCode to continue processing at. */
  if (prev)
    return prev->next;
  else
    return ebp->sch;
}


static bool
iCodeDominates (iCode *def, iCode *ic, eBBlock **ebbs)
{
  if (def->eBBlockNum != ic->eBBlockNum)
    return bitVectBitValue (ebbs[ic->eBBlockNum]->domVect, def->eBBlockNum);

  // packRegisters() may have changed instruction order without updating seq.
  for (iCode *prev = ic->prev; prev; prev = prev->prev)
    if (prev == def)
      return true;

  return false;
}

/*---------------------------------------------------------------------*/
/* removePointerCopy - use the base pointer directly after packing     */
/*---------------------------------------------------------------------*/
static bool
removePointerCopy (iCode *dic, eBBlock *ebp, eBBlock **ebbs)
{
  operand *pointer = IC_RESULT (dic);
  operand *base = IC_RIGHT (dic);

  if (!IS_ITEMP (pointer) || !IS_PTR (operandType (pointer)) ||
      !IS_ITEMP (base) || !IS_PTR (operandType (base)) ||
      OP_SYMBOL (pointer)->remat || IS_OP_VOLATILE (pointer) || IS_OP_VOLATILE (base) ||
      bitVectnBitsOn (OP_DEFS (pointer)) != 1 || pointer->key == base->key ||
      dic->seq < ebp->fSeq || dic->seq > ebp->lSeq)
    return false;

  int nuses = bitVectnBitsOn (OP_USES (pointer));
  if (!nuses)
    goto remove;

  if (bitVectnBitsOn (OP_DEFS (base)) == 1)
    {
      // The definition of base must dominate the copy.
      iCode *def = hTabItemWithKey (iCodehTab, bitVectFirstBit (OP_DEFS (base)));
      if (!def || !iCodeDominates (def, dic, ebbs))
        return false;

      // The copy must dominate all uses.
      for (int key = 0; key < OP_USES (pointer)->size; key++)
        if (bitVectBitValue (OP_USES (pointer), key))
          {
            iCode *ic = hTabItemWithKey (iCodehTab, key);
            if (!ic || !iCodeDominates (dic, ic, ebbs))
              return false;
          }
    }
  else
    {
      // All uses must precede the next definition of base in this block.
      for (iCode *ic = dic->next; ic; ic = ic->next)
        {
          if (bitVectBitValue (OP_USES (pointer), ic->key))
            nuses--;
          if (!nuses)
            break;
          if (IS_SYMOP (IC_RESULT (ic)) && !POINTER_SET (ic) && IC_RESULT (ic)->key == base->key)
            return false;
        }
      if (nuses)
        return false;
    }

  for (int key = 0; key < OP_USES (pointer)->size; key++)
    if (bitVectBitValue (OP_USES (pointer), key))
      {
        iCode *ic = hTabItemWithKey (iCodehTab, key);

        // Pass the pointer value.
        if (ic->op == SEND && !ic->builtinSEND && IC_LEFT (ic)->key == pointer->key)
          continue;
        if (ic->op == IPUSH && ic->parmPush && IC_LEFT (ic)->key == pointer->key)
          continue;

        // Pointer arithmetic.
        if (ic->op == '+' || ic->op == '-')
          {
            if (ic->op == '+' && IC_LEFT (ic)->key == IC_RIGHT (ic)->key)
              return false;
            continue;
          }

        // Dereference the pointer.
        if (POINTER_GET (ic))
          {
            if (IC_LEFT (ic)->key != pointer->key)
              return false;
          }
        else if (POINTER_SET (ic))
          {
            if (IC_RESULT (ic)->key != pointer->key || isOperandEqual (IC_RIGHT (ic), pointer))
              return false;
          }
        else
          return false;

        if (IS_BITVAR (operandType (pointer)->next) || IS_BITVAR (operandType (base)->next) ||
            IS_VOLATILE (operandType (base)->next) != IS_VOLATILE (operandType (pointer)->next) ||
            DCL_TYPE (operandType (base)) != DCL_TYPE (operandType (pointer)))
          return false;
      }

  for (int key = 0; key < OP_USES (pointer)->size; key++)
    if (bitVectBitValue (OP_USES (pointer), key))
      {
        iCode *ic = hTabItemWithKey (iCodehTab, key);
        // p - p after substitution.
        if (ic->op == '-' &&
            (IC_LEFT (ic)->key == base->key || IC_RIGHT (ic)->key == base->key ||
             IC_LEFT (ic)->key == IC_RIGHT (ic)->key))
          {
            ic->op = '=';
            IC_RIGHT (ic) = operandFromValue (valRecastLitVal (operandType (IC_RESULT (ic)), valueFromLit (0.0)), false);
            IC_LEFT (ic) = NULL;
            IC_RESULT (ic) = operandFromOperand (IC_RESULT (ic));
            IC_RESULT (ic)->isaddr = 0;
            bitVectUnSetBit (OP_USES (base), key);
            bitVectUnSetBit (OP_USES (pointer), key);
            continue;
          }

        operand **ptr;
        operand *newop = operandFromOperand (base);

        if (POINTER_SET (ic))
          ptr = &IC_RESULT (ic);
        else if ((ic->op == '+' || ic->op == '-') && IC_RIGHT (ic)->key == pointer->key)
          ptr = &IC_RIGHT (ic);
        else
          ptr = &IC_LEFT (ic);

        newop->isaddr = (*ptr)->isaddr;
        *ptr = newop;
        OP_USES (base) = bitVectSetBit (OP_USES (base), key);
        bitVectUnSetBit (OP_USES (pointer), key);
      }

remove:
  bitVectUnSetBit (OP_USES (base), dic->key);
  bitVectUnSetBit (OP_DEFS (pointer), dic->key);
  remiCodeFromeBBlock (ebp, dic);
  hTabDeleteItem (&iCodehTab, dic->key, dic, DELETE_ITEM, NULL);
  return true;
}

/* Fold pointer addition into indexed loads and stores. */
static void
packPointerOp (iCode *ic)
{
  operand *pointer;

  if (POINTER_GET (ic))
    pointer = IC_LEFT (ic);
  else if (POINTER_SET (ic))
    pointer = IC_RESULT (ic);
  else
    return;

  if (!IS_ITEMP (pointer) || OP_SYMBOL (pointer)->remat ||
      bitVectnBitsOn (OP_DEFS (pointer)) != 1)
    return;

  /* pointer = base + literal */
  iCode *dic = hTabItemWithKey (iCodehTab, bitVectFirstBit (OP_DEFS (pointer)));
  if (!dic || dic->op != '+' || !IS_OP_LITERAL (IC_RIGHT (dic)))
    return;

  double displacement = operandLitValue (IC_RIGHT (dic));
  if (displacement < 0)
    return;

  /* narrowRead() may have added an offset to a load.
     Check the last byte of every access before changing any of them. */
  for (int key = 0; key < OP_USES (pointer)->size; key++)
    {
      if (!bitVectBitValue (OP_USES (pointer), key))
        continue;

      iCode *uic = hTabItemWithKey (iCodehTab, key);
      operand *offset;
      int size;

      if (POINTER_GET (uic))
        {
          offset = IC_RIGHT (uic);
          size = getSize (operandType (IC_RESULT (uic)));
        }
      else if (POINTER_SET (uic))
        {
          if (!isOperandEqual (IC_RESULT (uic), pointer) || isOperandEqual (IC_RIGHT (uic), pointer))
            return;
          offset = IC_LEFT (uic);
          size = getSize (operandType (IC_RIGHT (uic)));
        }
      else
        return;

      double first = displacement + mc6800_decodePointerOffset (offset);
      if (first < 0 || first + size - 1 > 255)
        return;
    }

  /* Each use can have a different offset. */
  for (int key = 0; key < OP_USES (pointer)->size; key++)
    {
      if (!bitVectBitValue (OP_USES (pointer), key))
        continue;

      iCode *uic = hTabItemWithKey (iCodehTab, key);

      if (POINTER_GET (uic))
        {
          int offset = mc6800_decodePointerOffset (IC_RIGHT (uic));
          IC_RIGHT (uic) = operandFromLit (displacement + offset);
        }
      else
        {
          int offset = mc6800_decodePointerOffset (IC_LEFT (uic));
          IC_LEFT (uic) = operandFromLit (displacement + offset);
        }
    }

  /* pointer = base */
  IC_RIGHT (dic) = IC_LEFT (dic);
  IC_LEFT (dic) = NULL;
  SET_ISADDR (IC_RESULT (dic), 0);
  dic->op = '=';
}

static void
splitLoad (iCode *ic, operand **opp, eBBlock *ebp)
{
  operand *src = *opp;
  iCode *load = newiCode ('=', NULL, src);
  operand *value = newiTempOperand (operandType (src), false);
  sym_link *type = operandType (value);

  if (IS_SPEC (type))
    SPEC_VOLATILE (type) = 0;
  else if (IS_PTR (type))
    DCL_PTR_VOLATILE (type) = 0;

  IC_RESULT (load) = value;
  *opp = operandFromOperand (value);
  OP_DEFS (value) = bitVectSetBit (OP_DEFS (value), load->key);
  OP_USES (value) = bitVectSetBit (OP_USES (value), ic->key);
  if (!(IS_SYMOP (IC_LEFT (ic)) && IC_LEFT (ic)->key == src->key) &&
      !(IS_SYMOP (IC_RIGHT (ic)) && IC_RIGHT (ic)->key == src->key) &&
      !(POINTER_SET (ic) && IC_RESULT (ic)->key == src->key))
    bitVectUnSetBit (OP_USES (src), ic->key);
  OP_USES (src) = bitVectSetBit (OP_USES (src), load->key);
  hTabAddItem (&iCodehTab, load->key, load);
  addiCodeToeBBlock (ebp, load, ic);
}

/* Expose the stack load to the register allocator before the indirect store. */
static void
splitPointerStore (iCode *ic, eBBlock *ebp)
{
  operand *rhs = IC_RIGHT (ic);
  if (!IS_TRUE_SYMOP (rhs) || !OP_SYMBOL (rhs)->onStack
      || !IS_INTEGRAL (operandType (rhs)) || operandSize (rhs) != 2
      || isOperandVolatile (rhs, false))
    return;

  splitLoad (ic, &IC_RIGHT (ic), ebp);
}

static void
splitVolatileReads (iCode *ic, eBBlock *ebp)
{
  if (IC_RESULT (ic) && IS_SYMOP (IC_RESULT (ic)) && isOperandVolatile (IC_RESULT (ic), false) &&
      ic->op != '=' && ic->op != RECEIVE && ic->op != DUMMY_READ_VOLATILE)
    fatal (1, E_INTERNAL_ERROR, __FILE__, __LINE__, "volatile result outside assignment");

  if (ic->op == ADDRESS_OF || ic->op == GET_VALUE_AT_ADDRESS ||
      ic->op == DUMMY_READ_VOLATILE || ic->op == PCALL ||
      (ic->op == '=' && !POINTER_SET (ic)) ||
      (ic->op == SEND && operandSize (IC_LEFT (ic)) == 1))
    return;

  operand **ops[] = { &IC_LEFT (ic), &IC_RIGHT (ic) };
  for (int i = 0; i < 2; i++)
    {
      operand *op = *ops[i];
      // Volatile limit: 2 bytes (see genAssign).
      if (IS_TRUE_SYMOP (op) && isOperandVolatile (op, false) && operandSize (op) <= 2)
        splitLoad (ic, ops[i], ebp);
    }
}

// Fold one NOT into the preceding comparison.
static bool
packCmpNot (iCode *ic, eBBlock *ebp)
{
  iCode *notic = ic->next;

  if (!notic || notic->op != '!')
    return false;

  sym_link *left = operandType (IC_LEFT (ic));
  sym_link *right = operandType (IC_RIGHT (ic));

  if (!(IS_INTEGRAL (left) && IS_INTEGRAL (right)) &&
      !(IS_PTR (left) && IS_PTR (right)))
    return false;

  operand *tmp = IC_RESULT (ic);
  operand *result = IC_RESULT (notic);

  if (!IS_ITEMP (tmp) || !IS_ITEMP (IC_LEFT (notic)) || tmp->key != IC_LEFT (notic)->key ||
      !IS_ITEMP (result) || operandSize (tmp) != 1 || operandSize (result) != 1 ||
      IS_OP_VOLATILE (tmp) || IS_OP_VOLATILE (result) || IS_BITFIELD (operandType (result)))
    return false;

  if (bitVectnBitsOn (OP_DEFS (tmp)) != 1 || !bitVectBitValue (OP_DEFS (tmp), ic->key) ||
      bitVectnBitsOn (OP_USES (tmp)) != 1 || !bitVectBitValue (OP_USES (tmp), notic->key))
    return false;

  switch (ic->op)
    {
    case '<':
      ic->op = GE_OP;
      break;
    case '>':
      ic->op = LE_OP;
      break;
    case LE_OP:
      ic->op = '>';
      break;
    case GE_OP:
      ic->op = '<';
      break;
    case EQ_OP:
      ic->op = NE_OP;
      break;
    case NE_OP:
      ic->op = EQ_OP;
      break;
    default:
      return false;
    }

  bitVectUnSetBit (OP_DEFS (tmp), ic->key);
  bitVectUnSetBit (OP_USES (tmp), notic->key);

  IC_RESULT (ic) = result;
  bitVectUnSetBit (OP_DEFS (result), notic->key);
  OP_DEFS (result) = bitVectSetBit (OP_DEFS (result), ic->key);
  if (OP_SYMBOL (result)->liveFrom > ic->seq)
    OP_SYMBOL (result)->liveFrom = ic->seq;

  remiCodeFromeBBlock (ebp, notic);
  hTabDeleteItem (&iCodehTab, notic->key, notic, DELETE_ITEM, NULL);
  return true;
}

// (char)(x < y) -> x < y
static void
packCmpCast (iCode *ic, eBBlock *ebp)
{
  iCode *cast = ic->next;

  if (!cast || cast->op != CAST)
    return;

  operand *tmp = IC_RESULT (ic);
  operand *result = IC_RESULT (cast);

  if (!IS_ITEMP (tmp) || !IS_ITEMP (IC_RIGHT (cast)) || tmp->key != IC_RIGHT (cast)->key ||
      !IS_ITEMP (result) || operandSize (tmp) != 1 || !IS_CHAR (operandType (result)) ||
      IS_OP_VOLATILE (tmp) || IS_OP_VOLATILE (result))
    return;

  if (bitVectnBitsOn (OP_DEFS (tmp)) != 1 || !bitVectBitValue (OP_DEFS (tmp), ic->key) ||
      bitVectnBitsOn (OP_USES (tmp)) != 1 || !bitVectBitValue (OP_USES (tmp), cast->key))
    return;

  bitVectUnSetBit (OP_DEFS (tmp), ic->key);
  bitVectUnSetBit (OP_USES (tmp), cast->key);

  IC_RESULT (ic) = result;
  bitVectUnSetBit (OP_DEFS (result), cast->key);
  OP_DEFS (result) = bitVectSetBit (OP_DEFS (result), ic->key);
  if (OP_SYMBOL (result)->liveFrom > ic->seq)
    OP_SYMBOL (result)->liveFrom = ic->seq;

  remiCodeFromeBBlock (ebp, cast);
  hTabDeleteItem (&iCodehTab, cast->key, cast, DELETE_ITEM, NULL);
}

/*-----------------------------------------------------------------*/
/* packRegisters - does some transformations to reduce register    */
/*                   pressure                                      */
/*-----------------------------------------------------------------*/
static void
packRegisters (eBBlock ** ebpp, int count)
{
  iCode *ic;
  int change = 0;
  int blockno;

  for (blockno=0; blockno<count; blockno++)
    {
      eBBlock *ebp = ebpp[blockno];

      for (ic = ebp->sch; ic; ic = ic->next)
        {
          // !x -> x == 0
          if (ic->op == '!')
            {
              sym_link *type = operandType (IC_LEFT (ic));

              if (IS_INTEGRAL (type) || IS_PTR (type))
                {
                  ic->op = EQ_OP;
                  IC_RIGHT (ic) = operandFromValue (valCastLiteral (type, 0, 0), false);
                }
            }

          if (IS_CONDITIONAL (ic))
            {
              while (packCmpNot (ic, ebp))
                ;
              packCmpCast (ic, ebp);
            }
        }

      do
        {
          change = 0;

          /* look for assignments of the form */
          /* iTempNN = TrueSym (someoperation) SomeOperand */
          /*       ....                       */
          /* TrueSym := iTempNN:1             */
          for (ic = ebp->sch; ic; ic = ic->next)
            {
              /* find assignment of the form TrueSym := iTempNN:1 */
              if (ic->op == '=' && !POINTER_SET (ic))
                change += packRegsForAssign (ic, ebp);
            }
        }
      while (change);

      for (ic = ebp->sch; ic; ic = ic->next)
        {
          /* move SEND to immediately precede its CALL/PCALL */
          if (ic->op == SEND && ic->next &&
              ic->next->op != CALL && ic->next->op != PCALL)
            {
              ic = moveSendToCall (ic, ebp);
            }

          /* if this is an itemp & result of an address of a true sym
             then mark this as rematerialisable   */
          if (ic->op == ADDRESS_OF &&
              IS_ITEMP (IC_RESULT (ic)) &&
              IS_TRUE_SYMOP (IC_LEFT (ic)) &&
              bitVectnBitsOn (OP_DEFS (IC_RESULT (ic))) == 1 &&
              !IS_PARM (IC_RESULT (ic)))
            {
              OP_SYMBOL (IC_RESULT (ic))->remat = 1;
              OP_SYMBOL (IC_RESULT (ic))->rematiCode = ic;
              OP_SYMBOL (IC_RESULT (ic))->usl.spillLoc = NULL;
            }

          /* if straight assignment then carry remat flag if
             this is the only definition */
          if (ic->op == '=' &&
              !POINTER_SET (ic) &&
              IS_SYMOP (IC_RIGHT (ic)) &&
              OP_SYMBOL (IC_RIGHT (ic))->remat &&
              !isOperandVolatile (IC_RESULT (ic), false) &&
              bitVectnBitsOn (OP_SYMBOL (IC_RESULT (ic))->defs) <= 1 &&
              !OP_SYMBOL (IC_RESULT (ic))->_isparm &&
              !OP_SYMBOL (IC_RESULT (ic))->addrtaken &&
              !isOperandGlobal (IC_RESULT (ic)))
            {
              OP_SYMBOL (IC_RESULT (ic))->remat = OP_SYMBOL (IC_RIGHT (ic))->remat;
              OP_SYMBOL (IC_RESULT (ic))->rematiCode = OP_SYMBOL (IC_RIGHT (ic))->rematiCode;
            }

          /* if cast to a generic pointer & the pointer being
             cast is remat, then we can remat this cast as well */
          if (ic->op == CAST &&
              IS_SYMOP(IC_RIGHT(ic)) &&
              OP_SYMBOL(IC_RIGHT(ic))->remat &&
              bitVectnBitsOn (OP_DEFS (IC_RESULT (ic))) == 1 &&
              !OP_SYMBOL (IC_RESULT (ic))->_isparm &&
              !OP_SYMBOL (IC_RESULT (ic))->addrtaken &&
              !isOperandGlobal (IC_RESULT (ic)))
            {
              sym_link *to_type = operandType(IC_LEFT(ic));
              sym_link *from_type = operandType(IC_RIGHT(ic));
              if (IS_PTR(to_type) && IS_PTR(from_type))
                {
                  OP_SYMBOL (IC_RESULT (ic))->remat = 1;
                  OP_SYMBOL (IC_RESULT (ic))->rematiCode = ic;
                  OP_SYMBOL (IC_RESULT (ic))->usl.spillLoc = NULL;
                }
            }

          /* if this is a +/- operation with a rematerizable
             then mark this as rematerializable as well */
          if ((ic->op == '+' || ic->op == '-') &&
              (IS_SYMOP (IC_LEFT (ic)) &&
               IS_ITEMP (IC_RESULT (ic)) &&
               IS_OP_LITERAL (IC_RIGHT (ic))) &&
               OP_SYMBOL (IC_LEFT (ic))->remat &&
              (!IS_SYMOP (IC_RIGHT (ic)) || !IS_CAST_ICODE(OP_SYMBOL (IC_RIGHT (ic))->rematiCode)) &&
               bitVectnBitsOn (OP_DEFS (IC_RESULT (ic))) == 1)
            {
              OP_SYMBOL (IC_RESULT (ic))->remat = 1;
              OP_SYMBOL (IC_RESULT (ic))->rematiCode = ic;
              OP_SYMBOL (IC_RESULT (ic))->usl.spillLoc = NULL;
            }
          if (ic->op == GET_VALUE_AT_ADDRESS ||
            ic->op == '+' || ic->op == '-' || ic->op == UNARYMINUS ||
            ic->op == '|' || ic->op == BITWISEAND || ic->op == '^' ||
            ic->op == EQ_OP || ic->op == NE_OP ||
            ic->op == IFX && operandSize (IC_COND (ic)) == 1 ||
            ic->op == IPUSH && operandSize (IC_LEFT (ic)) <= 2 ||
            ic->op == LEFT_OP || ic->op == RIGHT_OP)
            packRegsForOneuse (ic, &(IC_LEFT (ic)), ebp);
          if (ic->op == '+' || ic->op == '-' ||
            ic->op == '|' || ic->op == BITWISEAND || ic->op == '^' ||
            ic->op == EQ_OP || ic->op == NE_OP ||
            ic->op == LEFT_OP || ic->op == RIGHT_OP)
            packRegsForOneuse (ic, &(IC_RIGHT (ic)), ebp);

          if (POINTER_SET (ic) || POINTER_GET (ic))
            packPointerOp (ic);
          if (POINTER_SET (ic))
            splitPointerStore (ic, ebp);
          splitVolatileReads (ic, ebp);
        }
    }
}

void
mc6800RegFix (eBBlock ** ebbs, int count)
{
  int i;

  /* Check for and fix any problems with uninitialized operands */
  for (i = 0; i < count; i++)
    {
      iCode *ic;

      if (ebbs[i]->noPath && (ebbs[i]->entryLabel != entryLabel && ebbs[i]->entryLabel != returnLabel))
        continue;

      for (ic = ebbs[i]->sch; ic; ic = ic->next)
        {
          if (SKIP_IC2 (ic))
            continue;

          verifyRegsAssigned (IC_RESULT (ic), ic);
          verifyRegsAssigned (IC_LEFT (ic), ic);
          verifyRegsAssigned (IC_RIGHT (ic), ic);
        }
    }
}

/** Serially allocate registers to the variables.
    This was the main register allocation function.  It is called after
    packing.
    In the new register allocator it only serves to mark variables for the new register allocator.
 */
static void
serialRegMark (eBBlock ** ebbs, int count)
{
  int i;
  short int max_alloc_bytes = SHRT_MAX; // Byte limit. Set this to a low value to pass only few variables to the register allocator. This can be useful for debugging.

  mc6800_call_stack_size = 0;

  /* for all blocks */
  for (i = 0; i < count; i++)
    {
      iCode *ic;

      if (ebbs[i]->noPath &&
          (ebbs[i]->entryLabel != entryLabel &&
           ebbs[i]->entryLabel != returnLabel))
        continue;

      /* for all instructions do */
      for (ic = ebbs[i]->sch; ic; ic = ic->next)
        {
          if ((ic->op == CALL || ic->op == PCALL) && ic->parmBytes + 2 > mc6800_call_stack_size)
            mc6800_call_stack_size = ic->parmBytes + 2;

          /* if result is present && is a true symbol */
          if (IS_TRUE_SYMOP (IC_RESULT (ic)))
            {
              OP_SYMBOL (IC_RESULT (ic))->allocreq++;
            }

          /* some don't need registers */
          if (SKIP_IC2 (ic) ||
              ic->op == IPUSH ||
              (IC_RESULT (ic) && POINTER_SET (ic)))
            {
              continue;
            }

          /* now we need to allocate registers only for the result */
          if (IC_RESULT (ic))
            {
              symbol *sym = OP_SYMBOL (IC_RESULT (ic));

              if (sym->isspilt && sym->usl.spillLoc)
                {
                  sym->usl.spillLoc->allocreq--;
                  sym->isspilt = false;
                }

              /* if it does not need or is spilt
                 or will not live beyond this instructions */
              if (!sym->nRegs ||
                  sym->isspilt ||
                  sym->liveTo <= ic->seq)
                {
                  continue;
                }

              if (sym->usl.spillLoc && !sym->usl.spillLoc->_isparm && !sym->stackSpil)
                sym->usl.spillLoc = NULL;

              if (max_alloc_bytes >= sym->nRegs)
                {
                  sym->for_newralloc = 1;
                  max_alloc_bytes -= sym->nRegs;
                }
              else if (!sym->for_newralloc)
                {
                  mc6800SpillThis (sym);
                  printf ("Spilt %s due to byte limit.\n", sym->name);
                }
            }
        }
    }
}

/*-----------------------------------------------------------------*/
/* New register allocator                                          */
/*-----------------------------------------------------------------*/
void
mc6800_assignRegisters (ebbIndex * ebbi)
{
  eBBlock ** ebbs = ebbi->bbOrder;
  int count = ebbi->count;
  iCode *ic;

  mc6800_far_frame = false;
  mc6800_placeFixedStackVars ();
  mc6800_reg_a = mc6800_regWithIdx(A_IDX);
  mc6800_reg_b = mc6800_regWithIdx(B_IDX);
  mc6800_reg_x = mc6800_regWithIdx(X_IDX);
  mc6800_reg_d = mc6800_regWithIdx(D_IDX);
  mc6800_reg_sp = &regsmc6800[SP_IDX];

  /* change assignments this will remove some
     live ranges reducing some register pressure */

  packRegisters (ebbs, count);

  bool changed;
  do
    {
      changed = false;
      for (int i = count - 1; i >= 0; i--)
        for (ic = ebbs[i]->ech; ic; ic = ic->prev)
          if (ic->op == CAST || (ic->op == '=' && !POINTER_SET (ic)))
            changed |= removePointerCopy (ic, ebbs[i], ebbs);
    }
  while (changed);

  /* liveranges probably changed by register packing
     so we compute them again */
  recomputeLiveRanges (ebbs, count, false);

  if (options.dump_i_code)
    dumpEbbsToFileExt (DUMP_PACK, ebbi);

  /* first determine for each live range the number of
     registers & the type of registers required for each */
  regTypeNum ();

  /* and serially allocate registers */
  serialRegMark (ebbs, count);

  /* The new register allocator invokes its magic */
  ic = mc6800_ralloc2_cc (ebbi, mc6800_call_stack_size);

  if (mc6800_far_frame)
    {
      serialRegMark (ebbs, count);
      ic = mc6800_ralloc2_cc (ebbi, mc6800_call_stack_size);
    }

  if (options.dump_i_code)
    {
      dumpEbbsToFileExt (DUMP_RASSGN, ebbi);
      dumpLiveRanges (DUMP_LRANGE, liveRanges);
    }

  genmc6800Code (ic);
}


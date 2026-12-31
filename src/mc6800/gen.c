/*-------------------------------------------------------------------------
  gen.c - source file for code generation for the 68MC6800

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

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#include "common.h"
#include "mc6800.h"
#include "ralloc.h"
#include "gen.h"
#include "dbuf_string.h"

extern int allocInfo;

static const char *zero = "#0x00";

static struct
{
  int stackOfs;
  int stackPushes;
  int param_offset;
  int tempOfs;
  symbol *xPointer;
  /* X == SP + 1 within the current straight-line sequence. */
  bool xIsStackTop;
}
_G;

static bool regalloc_dry_run;

// Dry runs need branch costs only. All temporary labels share this symbol.
static symbol dryRunLabel;

symbol *
mc6800_newTempLabel (void)
{
  if (regalloc_dry_run)
    return &dryRunLabel;

  return newiTempLabel (NULL);
}

/* An incoming edge can carry a different X, even at a label internal to
   one iCode. Route all label emission in this file through this wrapper. */
void
mc6800_emitLabel (const symbol *label)
{
  _G.xPointer = NULL;
  _G.xIsStackTop = false;
  if (!regalloc_dry_run)
    {
      wassert (label && label != &dryRunLabel);
      emitLabel (label);
    }
}

static asmop *mc6800_aop_pass[2];

static const char *tempname[NUM_TEMP_REGS] =
  {
    "TEMP0", "TEMP1",
    "TEMP2", "TEMP3",
    "TEMP4", "TEMP5"
  };

static const char *
allocTemp (void)
{
  wassertl (_G.tempOfs < NUM_TEMP_REGS, "out of temporaries");
  return tempname[_G.tempOfs++];
}

static void
freeTemp (const char *tmp)
{
  wassertl (_G.tempOfs > 0, "temporary underflow");
  _G.tempOfs--;
  wassertl (tempname[_G.tempOfs] == tmp, "temporaries freed out of order");
}
static asmop tsxaop;

extern struct dbuf_s *codeOutBuf;
static bool operandsEqu (operand * op1, operand * op2);
static asmop *newAsmop (short type);
static void fixTopByte (reg_info *reg, sym_link *resulttype);

asmop *
mc6800_allocTempAop (int size)
{
  asmop *aop = newAsmop (AOP_DIR);
  int i;

  aop->aopu.aop_dir = (char *) allocTemp ();
  for (i = 2; i < size; i += 2)
    allocTemp ();
  aop->size = size;
  return aop;
}

void
mc6800_freeTempAop (asmop *aop)
{
  int count = (aop->size + 1) / 2;

  wassertl (_G.tempOfs >= count, "temporary underflow");
  _G.tempOfs -= count;
  wassertl (tempname[_G.tempOfs] == aop->aopu.aop_dir, "temporaries freed out of order");
}

static const char *aopGet (asmop * aop, int loffset);
static bool stackBasedOffset (operand * opOffset);
#define ISR_SAVE_SIZE 30  /* ___SDCC_mc6800_regs_start to ___SDCC_mc6800_regs_end */
#define IS_AOP_INDEXED(x) ((x)->type == AOP_SOF || (x)->type == AOP_XPTR)
#define IS_AOP_XPTR_IN_X(x) ((x)->type == AOP_XPTR && (x)->aopu.aop_xptr.ptr->type == AOP_REG && IS_AOP_X ((x)->aopu.aop_xptr.ptr))

#define LSB     0

static unsigned int regalloc_dry_run_cost_bytes;
static float regalloc_dry_run_cost_cycles;

float
mc6800_getCycles (void)
{
  return regalloc_dry_run_cost_cycles;
}

void
mc6800_addCycles (float cycles)
{
  regalloc_dry_run_cost_cycles += cycles;
}

int
mc6800_stackOffset (void)
{
  return _G.stackOfs + _G.stackPushes;
}

float
mc6800_codeCost (unsigned int bytes, float cycles, const iCode *ic)
{
  int byte_cost_weight = 1;

  if (optimize.codeSize)
    byte_cost_weight *= 4;
  if (!optimize.codeSpeed)
    byte_cost_weight *= 2;

  return (float)bytes * byte_cost_weight + 4 * cycles * ic->count;
}

#define UNIMPLEMENTED mc6800_unimplemented (__FILE__, __LINE__)

void
mc6800_unimplemented (const char *file, int line)
{
  if (!regalloc_dry_run)
    fatal (1, E_INTERNAL_ERROR, file, line, "Unimplemented");
  regalloc_dry_run_cost_bytes += 1000;
  mc6800_addCycles (1000);
}

static void
accountOpcode (const mc6800opcodedata *opcode, int mode)
{
  if (opcode->type != OP_NORMAL || (opcode->change & M_X))
    _G.xPointer = NULL;
  if (opcode->type != OP_NORMAL || (opcode->change & (M_X | M_S)))
    _G.xIsStackTop = false;

  regalloc_dry_run_cost_bytes += opcode->mode[mode].bytes;
  mc6800_addCycles (opcode->mode[mode].cycles);
}

static void
va_emitOp (const char *inst, int mode, const char *fmt, va_list ap)
{
  const mc6800opcodedata *opcode = mc6800_getOpcodeData (inst);

  if (!opcode
      || !((mode == MODE_IDX && strstr (fmt, ",x"))
           || (mode == MODE_IMM && fmt[0] == '#')
           || (mode == MODE_DIR && fmt[0] == '*')
           || (mode == MODE_INH && !fmt[0])
           || (mode == MODE_EXT && fmt[0] && fmt[0] != '#' && fmt[0] != '*' && !strstr (fmt, ",x")))
      || !opcode->mode[mode].bytes)
    fatal (1, E_INTERNAL_ERROR, __FILE__, __LINE__, "unknown opcode or invalid addressing mode");

  accountOpcode (opcode, mode);

  va_emitcode (inst, fmt, ap);
}

void
mc6800_emitOp (const char *inst, int mode, const char *fmt, ...)
{
  va_list ap;

  va_start (ap, fmt);
  va_emitOp (inst, mode, fmt, ap);
  va_end (ap);
}

static void
emitTsx (void)
{
  if (_G.xIsStackTop)
    return;

  mc6800_emitOp ("tsx", MODE_INH, "");
  _G.xIsStackTop = true;
}

void
mc6800_emitOpWithAcc (const char *inst, reg_info *acc, int mode, const char *fmt, ...)
{
  char buf[sizeof (((mc6800opcodedata *) 0)->name)];
  va_list ap;

  wassertl (acc == mc6800_reg_a || acc == mc6800_reg_b, "emitOpWithAcc: register must be A or B");
  wassertl (strlen (inst) + 1 < sizeof (buf), "emitOpWithAcc: instruction name too long");
  SNPRINTF (buf, sizeof (buf), "%s%c", inst, acc == mc6800_reg_a ? 'a' : 'b');
  va_start (ap, fmt);
  va_emitOp (buf, mode, fmt, ap);
  va_end (ap);
}

static void
emitOp_o (const char *inst, asmop *aop, int loffset)
{
  int mode;
  const mc6800opcodedata *opcode = mc6800_getOpcodeData (inst);

  if (!opcode)
    fatal (1, E_INTERNAL_ERROR, __FILE__, __LINE__, "unknown opcode or invalid operand");

  if (loffset > aop->size - 1 && aop->type != AOP_LIT)
    mode = MODE_IMM;
  else if (aop->type == AOP_LIT || aop->type == AOP_IMMD)
    mode = MODE_IMM;
  else if (aop->type == AOP_DIR && opcode->mode[MODE_DIR].bytes)
    mode = MODE_DIR;
  else if (aop->type == AOP_DIR || aop->type == AOP_EXT)
    mode = MODE_EXT;
  else if (IS_AOP_INDEXED (aop))
    mode = MODE_IDX;
  else
    fatal (1, E_INTERNAL_ERROR, __FILE__, __LINE__, "unsupported operand");

  if (!opcode->mode[mode].bytes
      || !strcmp (inst, "ldx")
      || !strcmp (inst, "stx")
      || !strcmp (inst, "cpx")
      || !strcmp (inst, "lds")
      || !strcmp (inst, "sts"))
    fatal (1, E_INTERNAL_ERROR, __FILE__, __LINE__, "unknown opcode or invalid operand");

  accountOpcode (opcode, mode);

  if (regalloc_dry_run)
    return;
  emitcode (inst, "%s%s", mode == MODE_DIR ? "*" : "", aopGet (aop, loffset));
}

void
mc6800_emitOpw_o (const char *inst, asmop *aop, int loffset)
{
  int mode;
  const mc6800opcodedata *opcode = mc6800_getOpcodeData (inst);

  if (loffset > aop->size - 1 && aop->type != AOP_LIT)
    mode = MODE_IMM;
  else if (loffset + 1 > aop->size - 1 && aop->type != AOP_LIT)
    fatal (1, E_INTERNAL_ERROR, __FILE__, __LINE__, "operand out of range");
  else if (aop->type == AOP_LIT || aop->type == AOP_IMMD)
    mode = MODE_IMM;
  else if (aop->type == AOP_DIR)
    mode = MODE_DIR;
  else if (aop->type == AOP_EXT)
    mode = MODE_EXT;
  else if (IS_AOP_INDEXED (aop))
    mode = MODE_IDX;
  else
    fatal (1, E_INTERNAL_ERROR, __FILE__, __LINE__, "unsupported operand");

  if (!opcode
      || !opcode->mode[mode].bytes
      || (strcmp (inst, "ldx")
          && strcmp (inst, "stx")
          && strcmp (inst, "cpx")
          && strcmp (inst, "lds")
          && strcmp (inst, "sts")))
    fatal (1, E_INTERNAL_ERROR, __FILE__, __LINE__, "unknown opcode or invalid operand");

  accountOpcode (opcode, mode);

  if (regalloc_dry_run)
    return;
  if (aop->type == AOP_LIT)
    emitcode (inst, "%s", aopLiteralLong (aop->aopu.aop_lit, loffset, 2));
  else if (mode == MODE_IMM)
    emitcode (inst, "%s", aopGet (aop, loffset));
  else
    emitcode (inst, "%s%s", mode == MODE_DIR ? "*" : "", aopGet (aop, loffset + 1));
}

void
mc6800_emitBranch (char *branchop, symbol * tlbl)
{
  const mc6800opcodedata *opcode = mc6800_getOpcodeData (branchop);
  int mode = strcmp (branchop, "jmp") ? MODE_REL : MODE_EXT;

  _G.xPointer = NULL;
  _G.xIsStackTop = false;
  if (!regalloc_dry_run)
    {
      wassert (tlbl && tlbl != &dryRunLabel);
      emitcode (branchop, "%05d$", labelKey2num (tlbl->key));
    }
  regalloc_dry_run_cost_bytes += opcode ? opcode->mode[mode].bytes : 3;
  mc6800_addCycles (opcode ? opcode->mode[mode].cycles : 0);
}

/*-----------------------------------------------------------------*/
/* mc6800_emitDebuggerSymbol - associate the current code location   */
/*   with a debugger symbol                                        */
/*-----------------------------------------------------------------*/
void
mc6800_emitDebuggerSymbol (const char *debugSym)
{
  genLine.lineElement.isDebug = 1;
  emitcode ("", "%s ==.", debugSym);
  genLine.lineElement.isDebug = 0;
}

/*--------------------------------------------------------------------------*/
/* updateCFA - update the debugger information to reflect the current       */
/*             canonical frame address relative to the stack pointer        */
/*--------------------------------------------------------------------------*/
static void
updateCFA (void)
{
  /* there is no frame unless there is a function */
  if (!currFunc)
    return;

  if (options.debug && !regalloc_dry_run)
    debugFile->writeFrameAddress (NULL, mc6800_reg_sp, 1 + _G.stackOfs + _G.stackPushes);
}

/*-----------------------------------------------------------------*/
/* mc6800_aopIsLitVal - asmop from offset is val                          */
/*-----------------------------------------------------------------*/
bool
mc6800_aopIsLitVal (const asmop *aop, int offset, int size, unsigned long long int val)
{
  wassert_bt (size <= sizeof (unsigned long long int)); // Make sure we are not testing outside of argument val.

  for(; size; size--, offset++)
    {
      unsigned char b = val & 0xff;
      val >>= 8;

      // Leading zeroes
      if (aop->size <= offset && !b && aop->type != AOP_LIT)
        continue;

      // Information from generalized constant propagation analysis
      if (!aop->valinfo.anything &&
        ((aop->valinfo.knownbitsmask >> (offset * 8)) & 0xff) == 0xff &&
        ((aop->valinfo.knownbits >> (offset * 8)) & 0xff) == b)
        continue;

      if (aop->type != AOP_LIT)
        return (false);

      if (byteOfVal (aop->aopu.aop_lit, offset) != b)
        return (false);
    }

  return (true);
}

// Higher priority on the right.
int
mc6800_rhsPriority (const asmop *aop)
{
  switch (aop->type)
    {
    case AOP_LIT:
      return 5;
    case AOP_IMMD:
      return 4;
    case AOP_DIR:
    case AOP_EXT:
      return 3;
    case AOP_SOF:
      return 2;
    case AOP_STL:
      return 1;
    case AOP_REG:
    default:
      return 0;
    }
}

void
mc6800_pushReg (reg_info *reg)
{
  mc6800_emitOpWithAcc ("psh", reg, MODE_INH, "");
  _G.stackPushes++;
  updateCFA ();
}

void
mc6800_pullReg (reg_info *reg)
{
  mc6800_emitOpWithAcc ("pul", reg, MODE_INH, "");
  _G.stackPushes--;
  updateCFA ();
}

bool
mc6800_regDead (int idx, const iCode *ic)
{
  if (idx == D_IDX)
    return mc6800_regDead (A_IDX, ic) && mc6800_regDead (B_IDX, ic);
  if (idx == X_IDX)
    return mc6800_regDead (XL_IDX, ic) && mc6800_regDead (XH_IDX, ic);
  return !bitVectBitValue (ic->rSurv, idx);
}

reg_info *
mc6800_chooseAcc (const iCode *ic, unsigned candidates)
{
  wassert (candidates && !(candidates & ~MC6800MASK_D));

  if ((candidates & MC6800MASK_A) && (!(candidates & MC6800MASK_B) || mc6800_regDead (A_IDX, ic)))
    return mc6800_reg_a;
  return mc6800_reg_b;
}

reg_info *
mc6800_chooseResultAcc (const iCode *ic)
{
  const asmop *result = AOP (IC_RESULT (ic));

  if (IS_AOP_A (result))
    return mc6800_reg_a;
  if (IS_AOP_B (result))
    return mc6800_reg_b;

  if (mc6800_regDead (B_IDX, ic))
    return mc6800_reg_b;
  return mc6800_reg_a;
}

int
mc6800_pushLiveAccs (const iCode *ic, int mask)
{
  int pushedaccs = 0;

  wassert (!(mask & ~MC6800MASK_D));

  if ((mask & MC6800MASK_B) && !mc6800_regDead (B_IDX, ic))
    {
      mc6800_pushReg (mc6800_reg_b);
      pushedaccs |= MC6800MASK_B;
    }
  if ((mask & MC6800MASK_A) && !mc6800_regDead (A_IDX, ic))
    {
      mc6800_pushReg (mc6800_reg_a);
      pushedaccs |= MC6800MASK_A;
    }
  return pushedaccs;
}

void
mc6800_pullAccs (int pushedaccs)
{
  if (pushedaccs & MC6800MASK_A)
    mc6800_pullReg (mc6800_reg_a);
  if (pushedaccs & MC6800MASK_B)
    mc6800_pullReg (mc6800_reg_b);
}

/*--------------------------------------------------------------------------*/
/* adjustStack - Adjust the stack pointer by n bytes.                       */
/*--------------------------------------------------------------------------*/
static void
adjustStack (int n)
{
  if (n>0)
    {
      for (int i=0; i<n; i++ ){
        mc6800_emitOp ("ins", MODE_INH, "");
      }
      _G.stackPushes -= n;
      updateCFA ();
    }
  else if (n<0)
    {
      for (int i=0; i>n; i-- ){
        mc6800_emitOp ("des", MODE_INH, "");
      }
      _G.stackPushes -= n;
      updateCFA ();
    }
}

/* Adjust a function frame without changing registers that contain values. */
static void
adjustStackFrame (int n, bool aFree, bool bFree)
{
  int pages = n / 256;
  int remainder = n % 256;
  int pageBytes;
  int addBytes = (aFree || bFree) ? 16 : 20;
  const char *spTemp;
  const char *savedAcc = NULL;
  reg_info *acc;

  if (remainder > 128)
    {
      pages++;
      remainder -= 256;
    }
  else if (remainder < -128)
    {
      pages--;
      remainder += 256;
    }
  pageBytes = pages ? 4 + 3 * abs (pages) + abs (remainder) : abs (n);

  if (abs (n) <= pageBytes && abs (n) <= addBytes)
    {
      adjustStack (n);
      return;
    }

  spTemp = allocTemp ();
  if (pageBytes <= addBytes && pageBytes < abs (n))
    {
      mc6800_emitOp ("sts", MODE_DIR, "*%s", spTemp);
      for (int i = 0; i < abs (pages); i++)
        mc6800_emitOp (pages > 0 ? "inc" : "dec", MODE_EXT, "%s", spTemp);
      mc6800_emitOp ("lds", MODE_DIR, "*%s", spTemp);
      freeTemp (spTemp);
      _G.stackPushes -= pages * 256;
      updateCFA ();
      adjustStack (remainder);
      return;
    }

  acc = aFree ? mc6800_reg_a : bFree ? mc6800_reg_b : mc6800_reg_a;
  if (!aFree && !bFree)
    {
      savedAcc = allocTemp ();
      mc6800_emitOpWithAcc ("sta", acc, MODE_DIR, "*%s", savedAcc);
    }
  mc6800_emitOp ("sts", MODE_DIR, "*%s", spTemp);
  mc6800_emitOpWithAcc ("lda", acc, MODE_DIR, "*%s+1", spTemp);
  mc6800_emitOpWithAcc ("add", acc, MODE_IMM, "#%u", (unsigned int) n & 0xff);
  mc6800_emitOpWithAcc ("sta", acc, MODE_DIR, "*%s+1", spTemp);
  mc6800_emitOpWithAcc ("lda", acc, MODE_DIR, "*%s", spTemp);
  mc6800_emitOpWithAcc ("adc", acc, MODE_IMM, "#%u", ((unsigned int) n >> 8) & 0xff);
  mc6800_emitOpWithAcc ("sta", acc, MODE_DIR, "*%s", spTemp);
  mc6800_emitOp ("lds", MODE_DIR, "*%s", spTemp);
  if (savedAcc)
    {
      mc6800_emitOpWithAcc ("lda", acc, MODE_DIR, "*%s", savedAcc);
      freeTemp (savedAcc);
    }
  freeTemp (spTemp);
  _G.stackPushes -= n;
  updateCFA ();
}

static void
loadDFromX (void)
{
  const char *tmp = allocTemp ();

  mc6800_emitOp ("stx", MODE_DIR, "*%s", tmp);
  mc6800_emitOp ("ldab", MODE_DIR, "*%s+1", tmp);
  mc6800_emitOp ("ldaa", MODE_DIR, "*%s", tmp);
  freeTemp (tmp);
}

static void
loadDFromStl (asmop *aop)
{
  int stackOffset = _G.stackOfs + aop->aopu.aop_stk;

  if (mc6800_reg_x->aop == &tsxaop && mc6800_reg_x->xStackBase == stackOffset)
    {
      loadDFromX ();
      return;
    }

  int delta = 1 + stackOffset + _G.stackPushes;
  asmop *tmpaop = mc6800_allocTempAop (2);

  mc6800_emitOpw_o ("sts", tmpaop, 0);
  mc6800_accopWithAop ("lda", mc6800_reg_b, tmpaop, 0);
  mc6800_emitOpWithAcc ("add", mc6800_reg_b, MODE_IMM, "#%d", delta & 0xff);
  mc6800_accopWithAop ("lda", mc6800_reg_a, tmpaop, 1);
  mc6800_emitOpWithAcc ("adc", mc6800_reg_a, MODE_IMM, "#%d", (delta >> 8) & 0xff);
  mc6800_freeTempAop (tmpaop);
}

/*--------------------------------------------------------------------------*/
/* mc6800_loadRegFromAop - Load register reg from logical offset loffset of aop.   */
/*                  For multi-byte registers, loffset is of the lsb reg.    */
/*--------------------------------------------------------------------------*/
void
mc6800_loadRegFromAop (reg_info * reg, asmop * aop, int loffset)
{
  int regidx = reg->rIdx;

  if (aop->type == AOP_STL && regidx == D_IDX)
    {
      loadDFromStl (aop);
      return;
    }
  wassertl (aop->type != AOP_STL, "AOP_STL into a register other than D");

  switch (regidx)
    {
    case A_IDX:
      if (aop->type == AOP_REG && IS_AOP_X (aop) && loffset < aop->size)
        {
          const char *tmp = allocTemp ();

          mc6800_emitOp ("stx", MODE_DIR, "*%s", tmp);
          mc6800_emitOp ("ldaa", MODE_DIR, loffset ? "*%s" : "*%s+1", tmp);
          freeTemp (tmp);
          break;
        }
      if (aop->type == AOP_REG)
        {
          if (loffset >= aop->size)
            mc6800_loadRegFromConst (reg, 0);
          else if (aop->aopu.aop_reg[loffset] != reg)
            mc6800_emitOp ("tba", MODE_INH, "");
        }
      else if (aop->type == AOP_LIT)
        mc6800_loadRegFromConst (reg, byteOfVal (aop->aopu.aop_lit, loffset));
      else
        {
          emitOp_o ("ldaa", aop, loffset);
        }
      break;
    case B_IDX:
      if (aop->type == AOP_REG && IS_AOP_X (aop) && loffset < aop->size)
        {
          const char *tmp = allocTemp ();

          mc6800_emitOp ("stx", MODE_DIR, "*%s", tmp);
          mc6800_emitOp ("ldab", MODE_DIR, loffset ? "*%s" : "*%s+1", tmp);
          freeTemp (tmp);
          break;
        }
      if (aop->type == AOP_REG)
        {
          if (loffset >= aop->size)
            mc6800_loadRegFromConst (reg, 0);
          else if (aop->aopu.aop_reg[loffset] != reg)
            mc6800_emitOp ("tab", MODE_INH, "");
        }
      else if (aop->type == AOP_LIT)
        mc6800_loadRegFromConst (reg, byteOfVal (aop->aopu.aop_lit, loffset));
      else
        {
          emitOp_o ("ldab", aop, loffset);
        }
      break;
    case X_IDX:
      if (IS_AOP_X (aop))
        break;
      if (aop->type == AOP_LIT)
        {
          mc6800_loadRegFromConst (reg, byteOfVal (aop->aopu.aop_lit, loffset + 1) << 8
                                 | byteOfVal (aop->aopu.aop_lit, loffset));
          break;
        }
      if (IS_AOP_D (aop))
        {
          asmop *tmpaop = mc6800_allocTempAop (2);

          mc6800_storeRegToAop (mc6800_reg_d, tmpaop, 0);
          mc6800_loadRegFromAop (reg, tmpaop, 0);
          mc6800_freeTempAop (tmpaop);
          break;
        }
      wassertl (aop->type != AOP_REG, "cannot load x from a register");
      mc6800_emitOpw_o ("ldx", aop, loffset);
      mc6800_reg_x->aop = NULL;
      break;
    case D_IDX:
      if (IS_AOP_D (aop))
        break;
      if (IS_AOP_X (aop))
        {
          loadDFromX ();
          return;
        }
      mc6800_loadRegFromAop (mc6800_reg_b, aop, loffset);
      mc6800_loadRegFromAop (mc6800_reg_a, aop, loffset + 1);
      break;
    }
  if (regidx == X_IDX)
    mc6800_reg_x->isFree = false;
}


/*--------------------------------------------------------------------------*/
/* mc6800_storeRegToAop - Store register reg to logical offset loffset of aop.     */
/*                 For multi-byte registers, loffset is of the lsb reg.     */
/*--------------------------------------------------------------------------*/
void
mc6800_storeRegToAop (reg_info *reg, asmop * aop, int loffset)
{
  int regidx = reg->rIdx;

  D (emitcode (";     storeRegToAop", ""));

  if (aop->type == AOP_DUMMY)
    return;

  switch (regidx)
    {
    case A_IDX:
      if ((aop->type == AOP_REG) && IS_AOP_X (aop) && (loffset < aop->size))
        {
          const char *tmp = allocTemp ();

          mc6800_emitOp ("stx", MODE_DIR, "*%s", tmp);
          mc6800_emitOp ("staa", MODE_DIR, loffset ? "*%s" : "*%s+1", tmp);
          mc6800_emitOp ("ldx", MODE_DIR, "*%s", tmp);
          freeTemp (tmp);
          mc6800_reg_x->aop = NULL;
          break;
        }
      if ((aop->type == AOP_REG) && (loffset < aop->size))
        {
          if (aop->aopu.aop_reg[loffset] != reg)
            mc6800_emitOp ("tab", MODE_INH, "");
        }
      else
        {
          emitOp_o ("staa", aop, loffset);
        }
      break;
    case B_IDX:
      if ((aop->type == AOP_REG) && IS_AOP_X (aop) && (loffset < aop->size))
        {
          const char *tmp = allocTemp ();

          mc6800_emitOp ("stx", MODE_DIR, "*%s", tmp);
          mc6800_emitOp ("stab", MODE_DIR, loffset ? "*%s" : "*%s+1", tmp);
          mc6800_emitOp ("ldx", MODE_DIR, "*%s", tmp);
          freeTemp (tmp);
          mc6800_reg_x->aop = NULL;
          break;
        }
      if ((aop->type == AOP_REG) && (loffset < aop->size))
        {
          if (aop->aopu.aop_reg[loffset] != reg)
            mc6800_emitOp ("tba", MODE_INH, "");
        }
      else
        {
          emitOp_o ("stab", aop, loffset);
        }
      break;
    case X_IDX:
      D (emitcode (";     storeRegToAop", "case X_IDX %s %s %d",__func__,__FILE__,__LINE__));
      D (emitcode (";     storeRegToAop", "aop->type==AOP_REG? %d",aop->type == AOP_REG));
      D (emitcode (";     storeRegToAop", "loffset %d, app->size %d",loffset,aop->size));
      if ((aop->type == AOP_REG) && IS_AOP_X (aop))
        break;
      if ((aop->type == AOP_REG) && IS_AOP_D (aop) && loffset == 0)
        {
          loadDFromX ();
          break;
        }
      if ((aop->type == AOP_REG) && (loffset < aop->size)
          && (aop->aopu.aop_reg[loffset] == mc6800_reg_a || aop->aopu.aop_reg[loffset] == mc6800_reg_b))
        {
          const char *tmp = allocTemp ();

          mc6800_emitOp ("stx", MODE_DIR, "*%s", tmp);
          mc6800_emitOpWithAcc ("lda", aop->aopu.aop_reg[loffset], MODE_DIR, "*%s+1", tmp);
          freeTemp (tmp);
          break;
        }
      wassertl (aop->type != AOP_SOF && (aop->type != AOP_XPTR || IS_AOP_XPTR_IN_X (aop)), "X store conflicts with indexed address");
      mc6800_emitOpw_o ("stx", aop, loffset);
      break;
    case D_IDX:
      if ((aop->type == AOP_REG) && IS_AOP_D (aop))
        break;
      if (aop->type == AOP_REG && IS_AOP_X (aop) && loffset == 0) {
        asmop *tmpaop = mc6800_allocTempAop (2);

        mc6800_storeRegToAop (reg, tmpaop, 0);
        mc6800_loadRegFromAop (mc6800_reg_x, tmpaop, 0);
        mc6800_freeTempAop (tmpaop);
        break;
      }
      mc6800_storeRegToAop (mc6800_reg_b, aop, loffset);
      mc6800_storeRegToAop (mc6800_reg_a, aop, loffset + 1);
      break;
    default:
      wassert (0);
    }
}

/*--------------------------------------------------------------------------*/
/* saveXIfSurv - Save register X in a temporary if marked surviving. Returns */
/*               the temporary, or NULL if X was not saved.                 */
/*--------------------------------------------------------------------------*/
asmop *
saveXIfSurv (const iCode *ic)
{
  asmop *xsave = NULL;

  if (!mc6800_regDead (X_IDX, ic))
    {
      xsave = mc6800_allocTempAop (2);
      mc6800_storeRegToAop (mc6800_reg_x, xsave, 0);
      mc6800_reg_x->isFree = true;
    }
  return xsave;
}

/*--------------------------------------------------------------------------*/
/* restoreX - Load register X from the temporary xsave and free it.         */
/*--------------------------------------------------------------------------*/
void
restoreX (asmop *xsave)
{
  mc6800_loadRegFromAop (mc6800_reg_x, xsave, 0);
  mc6800_freeTempAop (xsave);
}

/*--------------------------------------------------------------------------*/
/* loadRegFromConst - Load register reg from constant c.                    */
/*--------------------------------------------------------------------------*/
void
mc6800_loadRegFromConst (reg_info * reg, int c)
{
  D (emitcode (";     loadRegFromConst", ""));

  switch (reg->rIdx)
    {
    case A_IDX:
      c &= 0xff;
      if (!c)
        {
          mc6800_emitOp ("clra", MODE_INH, "");
        }
      else
        {
          mc6800_emitOp ("ldaa", MODE_IMM, "#0x%02x", c);
        }
      break;
    case B_IDX:
      c &= 0xff;
      if (!c)
        {
          mc6800_emitOp ("clrb", MODE_INH, "");
        }
      else
        {
          mc6800_emitOp ("ldab", MODE_IMM, "#0x%02x", c);
        }
      break;
    case X_IDX:
      c &= 0xffff;
      mc6800_emitOp ("ldx", MODE_IMM, "#0x%04x", c);
      mc6800_reg_x->aop = NULL;
      mc6800_reg_x->isFree = false;
      break;
    case D_IDX:
      c &= 0xffff;
      mc6800_loadRegFromConst (mc6800_reg_a, c >> 8);
      mc6800_loadRegFromConst (mc6800_reg_b, c);
      break;
    default:
      werror (E_INTERNAL_ERROR, __FILE__, __LINE__, "Bad rIdx in loadRegFromConst");
      return;
    }
}

/*--------------------------------------------------------------------------*/
/* loadRegFromImm - Load register reg from immediate value c.               */
/*--------------------------------------------------------------------------*/
static void
loadRegFromImm (reg_info * reg, char * c)
{
  if (*c == '#')
    c++;
  switch (reg->rIdx)
    {
    case A_IDX:
      mc6800_emitOp ("ldaa", MODE_IMM, "#%s", c);
      break;
    case B_IDX:
      mc6800_emitOp ("ldab", MODE_IMM, "#%s", c);
      break;
    case X_IDX:
      mc6800_emitOp ("ldx", MODE_IMM, "#%s", c);
      mc6800_reg_x->aop = NULL;
      mc6800_reg_x->isFree = false;
      break;
    case D_IDX:
      mc6800_emitOp ("ldab", MODE_IMM, "#%s", c);
      mc6800_emitOp ("ldaa", MODE_IMM, "#%s >> 8", c);
      break;
    default:
      werror (E_INTERNAL_ERROR, __FILE__, __LINE__, "Bad rIdx in loadRegFromConst");
      return;
    }
}

/*--------------------------------------------------------------------------*/
/* mc6800_storeConstToAop- Store constant c to logical offset loffset of asmop aop.*/
/*--------------------------------------------------------------------------*/
void
mc6800_storeConstToAop (int c, asmop * aop, int loffset, reg_info *acc)
{
  switch (aop->type)
    {
    case AOP_REG:
      if (loffset > (aop->size - 1))
        break;
      if (IS_AOP_X (aop))
        {
          mc6800_loadRegFromConst (acc, c);
          mc6800_storeRegToAop (acc, aop, loffset);
          break;
        }
      mc6800_loadRegFromConst (aop->aopu.aop_reg[loffset], c);
      break;
    case AOP_DUMMY:
      break;
    case AOP_EXT:
    case AOP_DIR:
    case AOP_SOF:
      if (!c)
        {
          emitOp_o ("clr", aop, loffset);
          break;
        }
      /* fall through */
    default:
      mc6800_loadRegFromConst (acc, c);
      mc6800_storeRegToAop (acc, aop, loffset);
    }
}

/*--------------------------------------------------------------------------*/
/* mc6800_accopWithAop - Emit accumulator modifying instruction accop with the     */
/*                byte at logical offset loffset of asmop aop.              */
/*                Supports: adc, add, and, bit, cmp, eor, ora, sbc, sub     */
/*--------------------------------------------------------------------------*/
void
mc6800_accopWithAop (const char *op, reg_info *acc, asmop *aop, int loffset)
{
  char accop[sizeof (((mc6800opcodedata *) 0)->name)];

  wassertl (acc == mc6800_reg_a || acc == mc6800_reg_b, "accopWithAop: register must be A or B");
  SNPRINTF (accop, sizeof (accop), "%s%c", op, acc == mc6800_reg_a ? 'a' : 'b');

  if (aop->type == AOP_DUMMY)
    return;

  if (aop->type == AOP_REG)
    {
      if (loffset < aop->size)
        {
          reg_info *reg = aop->aopu.aop_reg[loffset];

          if ((reg->rIdx == XL_IDX || reg->rIdx == XH_IDX) && _G.tempOfs + 1 <= NUM_TEMP_REGS)
            {
              const char *tmp = allocTemp ();
              mc6800_emitOp ("stx", MODE_DIR, "*%s", tmp);
              mc6800_emitOp (accop, MODE_DIR, (reg->rIdx == XL_IDX) ? "*%s+1" : "*%s", tmp);
              freeTemp (tmp);
            }
          else if (reg->rIdx == B_IDX && aop->size == 1
                   && (!strcmp (accop, "adda") || !strcmp (accop, "suba") || !strcmp (accop, "cmpa")))
            {
              mc6800_emitOp (!strcmp (accop, "adda") ? "aba" : !strcmp (accop, "suba") ? "sba" : "cba", MODE_INH, "");
            }
          else if ((reg->rIdx == A_IDX || reg->rIdx == B_IDX) && _G.tempOfs < NUM_TEMP_REGS)
            {
              const char *tmp = allocTemp ();
              mc6800_emitOpWithAcc ("sta", reg, MODE_DIR, "*%s", tmp);
              mc6800_emitOp (accop, MODE_DIR, "*%s", tmp);
              freeTemp (tmp);
            }
          else
            wassertl (0, "no temporary for register operand");
        }
      else
        {
          mc6800_emitOp (accop, MODE_IMM, "#0");
        }
    }
  else
    {
      emitOp_o (accop, aop, loffset);
    }
}


void
mc6800_accopwWithAop (const char *opb, const char *opa, asmop *aop)
{
  char accopb[sizeof (((mc6800opcodedata *) 0)->name)];
  char accopa[sizeof (((mc6800opcodedata *) 0)->name)];

  SNPRINTF (accopb, sizeof (accopb), "%sb", opb);
  SNPRINTF (accopa, sizeof (accopa), "%sa", opa);

  if (IS_AOP_X (aop))
    {
      const char *tmp = allocTemp ();
      mc6800_emitOp ("stx", MODE_DIR, "*%s", tmp);
      mc6800_emitOp (accopb, MODE_DIR, "*%s+1", tmp);
      mc6800_emitOp (accopa, MODE_DIR, "*%s", tmp);
      freeTemp (tmp);
      return;
    }
  wassertl (aop->type != AOP_REG, "accopwWithAop: register operand must be X");
  emitOp_o (accopb, aop, 0);
  emitOp_o (accopa, aop, 1);
}

/*--------------------------------------------------------------------------*/
/* mc6800_rmwWithAop - Emit read/modify/write instruction rmwop with the byte at   */
/*                logical offset loffset of asmop aop.                      */
/*                Supports: asl, asr, com, dec, inc, lsr, neg, rol, ror,    */
/*                tst                                                       */
/*--------------------------------------------------------------------------*/
void
mc6800_rmwWithAop (char *rmwop, asmop * aop, int loffset)
{
  switch (aop->type)
    {
    case AOP_REG:
      mc6800_emitOpWithAcc (rmwop, aop->aopu.aop_reg[loffset], MODE_INH, "");
      break;
    case AOP_DUMMY:
      break;
    default:
      emitOp_o (rmwop, aop, loffset);
    }

}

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
/* newAsmop - creates a new asmOp                                  */
/*-----------------------------------------------------------------*/
static asmop *
newAsmop (short type)
{
  asmop *aop;

  aop = Safe_calloc (1, sizeof (asmop));
  aop->type = type;
  aop->op = NULL;
  aop->valinfo.anything = true;
  return aop;
}



static void
makeAopFromStl (asmop *dest, asmop *stl, reg_info *acc)
{
  asmop *tmpaop = mc6800_allocTempAop (2);
  int delta = 1 + _G.stackOfs + stl->aopu.aop_stk + _G.stackPushes;

  mc6800_emitOpw_o ("sts", tmpaop, 0);
  mc6800_accopWithAop ("lda", acc, tmpaop, 0);
  mc6800_emitOpWithAcc ("add", acc, MODE_IMM, "#%d", delta & 0xff);
  mc6800_storeRegToAop (acc, dest, 0);
  mc6800_accopWithAop ("lda", acc, tmpaop, 1);
  mc6800_emitOpWithAcc ("adc", acc, MODE_IMM, "#%d", (delta >> 8) & 0xff);
  mc6800_storeRegToAop (acc, dest, 1);
  mc6800_freeTempAop (tmpaop);
}

static bool
shouldLoadXFromStlViaTmp (const iCode *ic, asmop *aop)
{
  int k;
  int liveacc;
  unsigned int tsxCount;
  float inxCost;
  float tmpCost;

  wassert (aop->type == AOP_STL);
  k = _G.stackOfs + aop->aopu.aop_stk + _G.stackPushes;
  if (k < 0 || k > 255)
    return true;
  liveacc = !mc6800_regDead (mc6800_chooseAcc (ic, MC6800MASK_D)->rIdx, ic);
  tsxCount = !_G.xIsStackTop;
  inxCost = mc6800_codeCost (tsxCount + k, 4 * (tsxCount + k), ic);
  tmpCost = mc6800_codeCost (16 + 2 * liveacc, 27 + 8 * liveacc, ic);
  return inxCost > tmpCost;
}

static void
loadXFromStlWithInx (asmop *aop)
{
  int stackOffset;
  int k;

  wassert (aop->type == AOP_STL);
  stackOffset = _G.stackOfs + aop->aopu.aop_stk;
  k = stackOffset + _G.stackPushes;
  wassertl (k >= 0 && k <= 255, "loadXFromStlWithInx out of range");

  emitTsx ();
  while (k--)
    mc6800_emitOp ("inx", MODE_INH, "");
  mc6800_reg_x->isFree = false;
  mc6800_reg_x->aop = &tsxaop;
  mc6800_reg_x->xStackBase = stackOffset;
}

void
mc6800_loadXFromStl (const iCode *ic, asmop *aop)
{
  if (shouldLoadXFromStlViaTmp (ic, aop))
    {
      reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_D);
      int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
      asmop *tmpaop = mc6800_allocTempAop (2);

      int delta = 1 + _G.stackOfs + aop->aopu.aop_stk + _G.stackPushes;

      mc6800_emitOpw_o ("sts", tmpaop, 0);
      mc6800_accopWithAop ("lda", acc, tmpaop, 0);
      mc6800_emitOpWithAcc ("add", acc, MODE_IMM, "#%d", delta & 0xff);
      mc6800_storeRegToAop (acc, tmpaop, 0);
      mc6800_accopWithAop ("lda", acc, tmpaop, 1);
      mc6800_emitOpWithAcc ("adc", acc, MODE_IMM, "#%d", (delta >> 8) & 0xff);
      mc6800_storeRegToAop (acc, tmpaop, 1);
      mc6800_loadRegFromAop (mc6800_reg_x, tmpaop, 0);
      mc6800_freeTempAop (tmpaop);
      mc6800_pullAccs (pushedaccs);
    }
  else
    loadXFromStlWithInx (aop);
}

static int
setupTmpForAop (asmop *aop, const char *tmp)
{
  int sp = -_G.stackPushes;
  int first = _G.stackOfs + aop->aopu.aop_stk;
  int last = first + aop->size - 1;
  int pages = (first - (sp - 1)) / 256;
  int base = sp - 1 + 256 * pages;
  int i;

  mc6800_emitOp ("sts", MODE_DIR, "*%s", tmp);
  for (i = 0; i < pages; i++)
    mc6800_emitOp ("inc", MODE_EXT, "%s", tmp);
  if (last - base <= 255)
    return base;
  if (!mc6800_reg_x->isFree)
    {
      UNIMPLEMENTED;
      return base;
    }
  mc6800_emitOp ("ldx", MODE_DIR, "*%s", tmp);
  for (; base < last - 255; base++)
    mc6800_emitOp ("inx", MODE_INH, "");
  mc6800_emitOp ("stx", MODE_DIR, "*%s", tmp);
  mc6800_reg_x->aop = &tsxaop;
  mc6800_reg_x->xStackBase = base;
  return base;
}

void
mc6800_setupXForAop (asmop * aop)
{
  const char *tmp;
  int sp, first, last, base;

  if (aop->type == AOP_XPTR)
    {
      asmop *ptr = aop->aopu.aop_xptr.ptr;

      if (mc6800_reg_x->aop == aop)
        return;

      operand *op = aop->op;
      symbol *tracked = NULL;

      if (!regalloc_dry_run && IS_ITEMP (op))
        {
          symbol *sym = OP_SYMBOL (op);
          if (OP_DEFS (op) && bitVectnBitsOn (OP_DEFS (op)) == 1 && !sym->addrtaken
              && !(sym->prereqv && sym->prereqv->addrtaken) && !(SPIL_LOC (op) && SPIL_LOC (op)->addrtaken))
            tracked = sym;
        }

      if (tracked && tracked == _G.xPointer && mc6800_reg_x->isFree && !IS_AOP_XPTR_IN_X (aop))
        {
          mc6800_reg_x->aop = aop;
          return;
        }

      wassertl (!IS_AOP_XPTR_IN_X (aop), "the pointer value in X is lost");
      if (!mc6800_reg_x->isFree)
        {
          UNIMPLEMENTED;
          return;
        }
      mc6800_setupXForAop (ptr);
      mc6800_loadRegFromAop (mc6800_reg_x, ptr, 0);
      mc6800_reg_x->isFree = true;
      mc6800_reg_x->aop = aop;
      _G.xPointer = tracked;
      return;
    }

  if (aop->type != AOP_SOF)
    return;

  sp = -_G.stackPushes;

  if (regalloc_dry_run && !mc6800_far_frame)
    {
      if (mc6800_reg_x->aop == &tsxaop)
        return;
      if (!mc6800_reg_x->isFree)
        {
          UNIMPLEMENTED;
          return;
        }
      emitTsx ();
      mc6800_reg_x->aop = &tsxaop;
      mc6800_reg_x->xStackBase = sp;
      return;
    }

  first = _G.stackOfs + aop->aopu.aop_stk;
  last = first + aop->size - 1;
  if (mc6800_reg_x->aop == &tsxaop
      && first - mc6800_reg_x->xStackBase >= 0
      && last - mc6800_reg_x->xStackBase <= 255)
    return;
  if (!mc6800_reg_x->isFree)
    {
      UNIMPLEMENTED;
      return;
    }

  if (last - sp <= 255)
    {
      emitTsx ();
      mc6800_reg_x->aop = &tsxaop;
      mc6800_reg_x->xStackBase = sp;
      return;
    }

  tmp = allocTemp ();
  base = setupTmpForAop (aop, tmp);
  if (mc6800_reg_x->aop != &tsxaop || mc6800_reg_x->xStackBase != base)
    {
      mc6800_emitOp ("ldx", MODE_DIR, "*%s", tmp);
      mc6800_reg_x->aop = &tsxaop;
      mc6800_reg_x->xStackBase = base;
    }
  freeTemp (tmp);
}

void
mc6800_setupXBases (struct xbases *xbases, asmop *left, asmop *right, asmop *result)
{
  asmop *operands[3] = { left, right, result };
  asmop *ptr;
  int sp = -_G.stackPushes;
  int i, j;

  xbases->count = 0;
  xbases->xptr = NULL;
  xbases->xptrtmp = NULL;
  for (i = 0; i < 3; i++)
    {
      asmop *aop = operands[i];

      if (!aop || aop->type != AOP_XPTR)
        continue;
      wassertl (!xbases->xptr, "setupXBases takes at most one AOP_XPTR");
      xbases->xptr = aop;
      ptr = aop->aopu.aop_xptr.ptr;
      for (j = 0; j < 3; j++)
        if (operands[j] && operands[j]->type == AOP_SOF
            && (ptr->type == AOP_REG
                || (ptr->type == AOP_SOF
                    && ptr->aopu.aop_stk < operands[j]->aopu.aop_stk + operands[j]->size
                    && operands[j]->aopu.aop_stk < ptr->aopu.aop_stk + ptr->size)))
          break;
      if (j == 3)
        {
          if (ptr->type == AOP_REG)
            mc6800_setupXForAop (aop);
          continue;
        }
      mc6800_setupXForAop (aop);
      xbases->xptrtmp = allocTemp ();
      mc6800_emitOp ("stx", MODE_DIR, "*%s", xbases->xptrtmp);
      mc6800_reg_x->isFree = true;
    }
  for (i = 0; i < 3; i++)
    {
      asmop *aop = operands[i];
      int first, last;

      if (!aop || aop->type != AOP_SOF)
        continue;
      if (regalloc_dry_run && !mc6800_far_frame)
        continue;
      first = _G.stackOfs + aop->aopu.aop_stk;
      last = first + aop->size - 1;
      if (last - sp <= 255)
        continue;
      for (j = 0; j < xbases->count; j++)
        if (first - xbases->base[j] >= 0 && last - xbases->base[j] <= 255)
          break;
      if (j < xbases->count)
        continue;
      xbases->temp[xbases->count] = allocTemp ();
      if (mc6800_reg_x->aop == &tsxaop
          && first - mc6800_reg_x->xStackBase >= 0
          && last - mc6800_reg_x->xStackBase <= 255)
        {
          mc6800_emitOp ("stx", MODE_DIR, "*%s", xbases->temp[xbases->count]);
          xbases->base[xbases->count] = mc6800_reg_x->xStackBase;
        }
      else
        xbases->base[xbases->count] = setupTmpForAop (aop, xbases->temp[xbases->count]);
      xbases->count++;
    }
}

void
mc6800_freeXBases (struct xbases *xbases)
{
  int i;

  for (i = xbases->count - 1; i >= 0; i--)
    freeTemp (xbases->temp[i]);
  if (xbases->xptrtmp)
    freeTemp (xbases->xptrtmp);
}

void
mc6800_switchXToAop (struct xbases *xbases, asmop *aop)
{
  int first, last;
  int i;

  if (aop->type == AOP_XPTR && aop == xbases->xptr && xbases->xptrtmp && mc6800_reg_x->aop != aop)
    {
      if (!mc6800_reg_x->isFree)
        {
          UNIMPLEMENTED;
          return;
        }
      mc6800_emitOp ("ldx", MODE_DIR, "*%s", xbases->xptrtmp);
      mc6800_reg_x->aop = aop;
      return;
    }
  if (aop->type == AOP_XPTR)
    {
      mc6800_setupXForAop (aop);
      return;
    }
  if (aop->type != AOP_SOF)
    return;
  first = _G.stackOfs + aop->aopu.aop_stk;
  last = first + aop->size - 1;
  if (mc6800_reg_x->aop == &tsxaop
      && first - mc6800_reg_x->xStackBase >= 0
      && last - mc6800_reg_x->xStackBase <= 255)
    return;
  for (i = 0; i < xbases->count; i++)
    if (first - xbases->base[i] >= 0
        && last - xbases->base[i] <= 255)
      {
        if (!mc6800_reg_x->isFree)
          {
            UNIMPLEMENTED;
            return;
          }
        mc6800_emitOp ("ldx", MODE_DIR, "*%s", xbases->temp[i]);
        mc6800_reg_x->aop = &tsxaop;
        mc6800_reg_x->xStackBase = xbases->base[i];
        return;
      }
  mc6800_setupXForAop (aop);
}

/*-----------------------------------------------------------------*/
/* aopForSym - for a true symbol                                   */
/*-----------------------------------------------------------------*/
static asmop *
aopForSym (iCode * ic, symbol * sym, bool result)
{
  asmop *aop;
  memmap *space;

  wassertl (ic != NULL, "Got a null iCode");
  wassertl (sym != NULL, "Got a null symbol");

  space = SPEC_OCLS (sym->etype);

  /* if already has one */
  if (sym->aop)
    {
      return sym->aop;
    }

  /* special case for a function */
  if (IS_FUNC (sym->type))
    {
      sym->aop = aop = newAsmop (AOP_IMMD);
      aop->aopu.aop_immd = Safe_strdup (sym->rname);
      aop->size = FARPTRSIZE;
      return aop;
    }

  /* if it is on the stack */
  if (sym->onStack)
    {
      sym->aop = aop = newAsmop (AOP_SOF);
//      aop->aopu.aop_dir = sym->rname;
      aop->size = getSize (sym->type);
      aop->aopu.aop_stk = sym->stack + (sym->stack > 0 ? _G.param_offset : 0);

      return aop;
    }

  /* if it is in direct space */
  if (IN_DIRSPACE (space))
    {
      sym->aop = aop = newAsmop (AOP_DIR);
      aop->aopu.aop_dir = sym->rname;
      aop->size = getSize (sym->type);
      return aop;
    }

  /* default to far space */
  sym->aop = aop = newAsmop (AOP_EXT);
  aop->aopu.aop_dir = sym->rname;
  aop->size = getSize (sym->type);
  return aop;
}

/*-----------------------------------------------------------------*/
/* aopForRemat - rematerializes an object                          */
/*-----------------------------------------------------------------*/
static asmop *
aopForRemat (symbol * sym)
{
  iCode *ic = sym->rematiCode;
  asmop *aop = NULL;
  int val = 0;

  if (!ic)
    {
      fprintf (stderr, "Symbol %s to be rematerialized, but has no rematiCode.\n", sym->name);
      wassert (0);
    }

  for (;;)
    {
      if (ic->op == '+')
        val += (int) operandLitValue (IC_RIGHT (ic));
      else if (ic->op == '-')
        val -= (int) operandLitValue (IC_RIGHT (ic));
      else if (IS_CAST_ICODE (ic))
        {
          ic = OP_SYMBOL (IC_RIGHT (ic))->rematiCode;
          continue;
        }
      else
        break;

      ic = OP_SYMBOL (IC_LEFT (ic))->rematiCode;
    }

  if (ic->op == ADDRESS_OF && OP_SYMBOL (IC_LEFT (ic))->onStack)
    {
      aop = newAsmop (AOP_STL);
      aop->aopu.aop_stk = OP_SYMBOL (IC_LEFT (ic))->stack + (OP_SYMBOL (IC_LEFT (ic))->stack > 0 ? _G.param_offset : 0) + val;
    }
  else if (ic->op == ADDRESS_OF)
    {
      if (val)
        {
          SNPRINTF (buffer, sizeof (buffer),
                    "(%s %c 0x%04x)", OP_SYMBOL (IC_LEFT (ic))->rname, val >= 0 ? '+' : '-', abs (val) & 0xffff);
        }
      else
        {
          strncpyz (buffer, OP_SYMBOL (IC_LEFT (ic))->rname, sizeof (buffer));
        }

      aop = newAsmop (AOP_IMMD);
      aop->aopu.aop_immd = Safe_strdup (buffer);
    }
  else if (ic->op == '=')
    {
      val += (int) operandLitValue (IC_RIGHT (ic));
      val &= 0xffff;
      SNPRINTF (buffer, sizeof (buffer), "0x%04x", val);
      aop = newAsmop (AOP_LIT);
      aop->aopu.aop_lit = constVal (buffer);
    }
  else
    {
      werror (E_INTERNAL_ERROR, __FILE__, __LINE__, "unexpected rematerialization");
    }

  return aop;
}

/*-----------------------------------------------------------------*/
/* operandsEqu - equivalent                                        */
/*-----------------------------------------------------------------*/
static bool
operandsEqu (operand *op1, operand *op2)
{
  symbol *sym1, *sym2;

  /* if they not symbols */
  if (!IS_SYMOP (op1) || !IS_SYMOP (op2))
    return false;

  sym1 = OP_SYMBOL (op1);
  sym2 = OP_SYMBOL (op2);

  /* if both are itemps & one is spilt
     and the other is not then false */
  if (IS_ITEMP (op1) && IS_ITEMP (op2) && sym1->isspilt != sym2->isspilt)
    return false;

  /* if they are the same */
  if (sym1 == sym2)
    return true;

  /* if they have the same rname */
  if (sym1->rname[0] && sym2->rname[0] && strcmp (sym1->rname, sym2->rname) == 0)
    return true;

  /* if left is a tmp & right is not */
  if (IS_ITEMP (op1) && !IS_ITEMP (op2) && sym1->isspilt && (sym1->usl.spillLoc == sym2))
    return true;

  if (IS_ITEMP (op2) && !IS_ITEMP (op1) && sym2->isspilt && sym1->level > 0 && (sym2->usl.spillLoc == sym1))
    return true;

  return false;
}

/*-----------------------------------------------------------------*/
/* mc6800_sameRegs - two asmops have the same registers                   */
/*-----------------------------------------------------------------*/
bool
mc6800_sameRegs (asmop *aop1, asmop *aop2)
{
  int i;

  if (aop1 == aop2)
    return true;

//  if (aop1->size != aop2->size)
//    return false;

  if (aop1->type == aop2->type && aop1->size == aop2->size)
    {
      switch (aop1->type)
        {
        case AOP_REG:
          for (i = 0; i < aop1->size; i++)
            if (aop1->aopu.aop_reg[i] != aop2->aopu.aop_reg[i])
              return false;
          return true;
        case AOP_SOF:
          return (aop1->aopu.aop_stk == aop2->aopu.aop_stk
                  && (!regalloc_dry_run || OP_SYMBOL (aop1->op) == OP_SYMBOL (aop2->op)));
        case AOP_DIR:
        case AOP_EXT:
          return (aop1->aopu.aop_dir && aop2->aopu.aop_dir && !strcmp (aop1->aopu.aop_dir, aop2->aopu.aop_dir));
        default:
          break;
        }
    }

  return false;
}

/*-----------------------------------------------------------------*/
/* mc6800_aopOp - allocates an asmop for an operand  :                    */
/*-----------------------------------------------------------------*/
void
mc6800_aopOp (operand *op, iCode * ic, bool result)
{
  asmop *aop = NULL;
  symbol *sym;
  int i;

  if (!op)
    return;

  // The preceding operation generates the IFX. REG_CND has no storage.
  wassert (!IS_ITEMP (op) || OP_SYMBOL (op)->regType != REG_CND);

  /* if this a literal */
  if (IS_OP_LITERAL (op))
    {
      op->aop = aop = newAsmop (AOP_LIT);
      aop->aopu.aop_lit = OP_VALUE (op);
      aop->size = getSize (operandType (op));
      aop->op = op;
      if (!result)
        aop->valinfo = getOperandValinfo (ic, op, false);
      return;
    }

  /* if already has a asmop then continue */
  if (op->aop)
    {
      op->aop->op = op;
      return;
    }

  /* if the underlying symbol has a aop */
  if (IS_SYMOP (op) && OP_SYMBOL (op)->aop)
    {
      op->aop = aop = Safe_calloc (1, sizeof (*aop));
      memcpy (aop, OP_SYMBOL (op)->aop, sizeof (*aop));
      //op->aop = aop = OP_SYMBOL (op)->aop;
      aop->size = getSize (operandType (op));

      aop->op = op;
      return;
    }

  /* if this is a true symbol */
  if (IS_TRUE_SYMOP (op))
    {
      op->aop = aop = aopForSym (ic, OP_SYMBOL (op), result);
      aop->op = op;
      if (!result)
        aop->valinfo = getOperandValinfo (ic, op, false);
      return;
    }


  if (!IS_SYMOP (op))
    piCode (ic, NULL);
  sym = OP_SYMBOL (op);

  /* if it is spilt then two situations
     a) is rematerialize
     b) has a spill location */
  if (sym->isspilt || sym->nRegs == 0)
    {
      /* rematerialize it NOW */
      if (sym->remat)
        {
          sym->aop = op->aop = aop = aopForRemat (sym);
          aop->size = getSize (sym->type);
          aop->op = op;
          if (!result)
            aop->valinfo = getOperandValinfo (ic, op, false);
          return;
        }

       if (regalloc_dry_run)     // Todo: Handle dummy iTemp correctly
        {
          if (options.stackAuto || (currFunc && IFFUNC_ISREENT (currFunc->type)))
            {
              sym->aop = op->aop = aop = newAsmop (AOP_SOF);
              if (!mc6800_far_frame)
                aop->aopu.aop_stk = 8; /* bogus stack offset, high enough to prevent optimization */
              else if (sym->usl.spillLoc)
                aop->aopu.aop_stk = sym->usl.spillLoc->stack;
              else
                aop->aopu.aop_stk = 8 - _G.stackOfs;
            }
          else if (sym->usl.spillLoc)
            sym->aop = op->aop = aop = aopForSym (ic, sym->usl.spillLoc, result);
          else
            {
              sym->aop = op->aop = aop = newAsmop (options.xdata_spill ? AOP_EXT : AOP_DIR);
              aop->aopu.aop_dir = sym->name;
            }
          aop->size = getSize (sym->type);
          aop->op = op;
          if (!result)
            aop->valinfo = getOperandValinfo (ic, op, false);
          return;
        }

      /* else spill location  */
      if (sym->isspilt && sym->usl.spillLoc || regalloc_dry_run)
        {
          asmop *oldAsmOp = NULL;

          if (sym->usl.spillLoc->aop && sym->usl.spillLoc->aop->size != getSize (sym->type))
            {
              /* force a new aop if sizes differ */
              oldAsmOp = sym->usl.spillLoc->aop;
              sym->usl.spillLoc->aop = NULL;
            }
          sym->aop = op->aop = aop = aopForSym (ic, sym->usl.spillLoc, result);
          if (sym->usl.spillLoc->aop->size != getSize (sym->type))
            {
              /* Don't reuse the new aop, go with the last one */
              sym->usl.spillLoc->aop = oldAsmOp;
            }
          aop->size = getSize (sym->type);
          aop->op = op;
          if (!result)
            aop->valinfo = getOperandValinfo (ic, op, false);
          return;
        }

      /* else must be a dummy iTemp */
      sym->aop = op->aop = aop = newAsmop (AOP_DUMMY);
      aop->size = getSize (sym->type);
      aop->op = op;
      if (!result)
        aop->valinfo = getOperandValinfo (ic, op, false);
      return;
    }

  /* must be in a register */
  wassert (sym->nRegs);
  if (sym->regs[0]->rIdx >= IREG0L_IDX && sym->regs[0]->rIdx <= IREG4H_IDX)
    {
      sym->aop = op->aop = aop = newAsmop (AOP_DIR);
      aop->aopu.aop_dir = sym->regs[sym->nRegs - 1]->name;
      aop->size = sym->nRegs;
      aop->op = op;
      if (!result)
        aop->valinfo = getOperandValinfo (ic, op, false);
      return;
    }
  sym->aop = op->aop = aop = newAsmop (AOP_REG);
  aop->size = sym->nRegs;
  for (i = 0; i < sym->nRegs; i++)
    {
       wassert (sym->regs[i] >= regsmc6800 && sym->regs[i] < regsmc6800 + 4);
       wassertl (sym->regs[i], "Symbol in register, but no register assigned.");
       aop->aopu.aop_reg[i] = sym->regs[i];
       aop->regmask |= sym->regs[i]->mask;
    }
  aop->op = op;
  if (!result)
    aop->valinfo = getOperandValinfo (ic, op, false);
}

/*-----------------------------------------------------------------*/
/* mc6800_freeAsmop - free up the asmop given to an operand               */
/*-----------------------------------------------------------------*/
void
mc6800_freeAsmop (operand *op, asmop *aaop)
{
  asmop *aop;

  if (!op)
    aop = aaop;
  else
    aop = op->aop;

  if (!aop)
    return;

  if (aop->type == AOP_XPTR && mc6800_reg_x->aop == aop)
    mc6800_reg_x->aop = NULL;

  if (op)
    {
      op->aop = NULL;
      if (IS_SYMOP (op))
        {
          OP_SYMBOL (op)->aop = NULL;
          /* if the symbol has a spill */
          if (SPIL_LOC (op))
            SPIL_LOC (op)->aop = NULL;
        }
    }
}


/*-----------------------------------------------------------------*/
/* aopDerefAop - treating the aop parameter as a pointer, return   */
/*               an asmop for the object it references             */
/*-----------------------------------------------------------------*/
static asmop *
aopDerefAop (asmop * aop, int offset)
{
  int adr;
  asmop *newaop = NULL;
  sym_link *type;
  int p_type;
  struct dbuf_s dbuf;

  D (emitcode (";     aopDerefAop", ""));
  if (aop->op)
    {

      type = operandType (aop->op);
      /* if op is of type of pointer then it is simple */
      if (IS_PTR (type) && !IS_FUNC (type->next))
        p_type = DCL_TYPE (type);
      else
        {
          /* we have to go by the storage class */
          p_type = PTR_TYPE (SPEC_OCLS (getSpec (type)));
        }
    }
  else
    p_type = UPOINTER;

  switch (aop->type)
    {
    case AOP_IMMD:
      if (p_type == POINTER)
        newaop = newAsmop (AOP_DIR);
      else
        newaop = newAsmop (AOP_EXT);
      if (!offset)
        newaop->aopu.aop_dir = aop->aopu.aop_immd;
      else
        {
          dbuf_init (&dbuf, 64);
          dbuf_printf (&dbuf, "(%s+%d)", aop->aopu.aop_immd, offset);
          newaop->aopu.aop_dir = dbuf_detach_c_str (&dbuf);
        }
      break;
    case AOP_STL:
      newaop = newAsmop (AOP_SOF);
      newaop->aopu.aop_stk = aop->aopu.aop_stk + offset;
      newaop->op = aop->op;
      break;
    case AOP_LIT:
      adr = (int) ulFromVal (aop->aopu.aop_lit);
      if (p_type == POINTER)
        adr &= 0xff;
      adr = (adr + offset) & 0xffff;
      dbuf_init (&dbuf, 64);

      if (adr < 0x100)
        {
          newaop = newAsmop (AOP_DIR);
          dbuf_printf (&dbuf, "0x%02x", adr);
        }
      else
        {
          newaop = newAsmop (AOP_EXT);
          dbuf_printf (&dbuf, "0x%04x", adr);
        }
      newaop->aopu.aop_dir = dbuf_detach_c_str (&dbuf);
      break;
    case AOP_REG:
    case AOP_DIR:
    case AOP_EXT:
    case AOP_SOF:
      newaop = newAsmop (AOP_XPTR);
      newaop->aopu.aop_xptr.ptr = aop;
      newaop->aopu.aop_xptr.ofs = offset;
      newaop->op = aop->op;
      if (IS_AOP_XPTR_IN_X (newaop))
        mc6800_reg_x->aop = newaop;
      break;
    default:
      werror (E_INTERNAL_ERROR, __FILE__, __LINE__, "unsupported asmop");
      return NULL;
    }

  return newaop;
}


/* loffset is the logical offset (0 is the least significant byte)  */
static const char *
aopGet (asmop * aop, int loffset)
{
  char *s = buffer;
  int offset = aop->size - 1 - loffset;
  int xofs;

  /* offset is greater than
     size then zero */
  if (loffset > (aop->size - 1) && aop->type != AOP_LIT)
    return zero;

  /* depending on type */
  switch (aop->type)
    {
    case AOP_DUMMY:
      return zero;

    case AOP_IMMD:
      if (loffset)
        {
          if (loffset > 1)
            sprintf (s, "#(%s >> %d)", aop->aopu.aop_immd, loffset * 8);
          else
            sprintf (s, "#>%s", aop->aopu.aop_immd);
        }
      else
        sprintf (s, "#%s", aop->aopu.aop_immd);
      return Safe_strdup (s);

    case AOP_DIR:
    case AOP_EXT:
      if (offset)
        sprintf (s, "(%s + %d)", aop->aopu.aop_dir, offset);
      else
        sprintf (s, "%s", aop->aopu.aop_dir);
      return Safe_strdup (s);

    case AOP_REG:
      return aop->aopu.aop_reg[loffset]->name;

    case AOP_LIT:
      return aopLiteral (aop->aopu.aop_lit, loffset);

    case AOP_SOF:
      if (mc6800_reg_x->aop != &tsxaop)
        werror (E_INTERNAL_ERROR, __FILE__, __LINE__, "AOP_SOF without tsx");
      xofs = _G.stackOfs - mc6800_reg_x->xStackBase + aop->aopu.aop_stk + offset;
      if (xofs < 0 || xofs > 255)
        werror (E_INTERNAL_ERROR, __FILE__, __LINE__, "stack offset out of range");
      sprintf (s, "%d,x", xofs);
      return Safe_strdup (s);
    case AOP_XPTR:
      if (mc6800_reg_x->aop != aop)
        werror (E_INTERNAL_ERROR, __FILE__, __LINE__, "AOP_XPTR without ldx");
      xofs = aop->aopu.aop_xptr.ofs + offset;
      if (xofs < 0 || xofs > 255)
        werror (E_INTERNAL_ERROR, __FILE__, __LINE__, "pointer offset out of range");
      sprintf (s, "%d,x", xofs);
      return Safe_strdup (s);
    default:
      break;
    }

  werror (E_INTERNAL_ERROR, __FILE__, __LINE__, "aopGet got unsupported aop->type");
  exit (1);
}


/*-----------------------------------------------------------------*/
/* getDataSize - get the operand data size                         */
/*-----------------------------------------------------------------*/
/* genNot - generate code for ! operation                          */
/*-----------------------------------------------------------------*/
static void
genNot (iCode *ic)
{
  sym_link *type = operandType (IC_LEFT (ic));
  asmop *xsave = NULL;

  D (emitcode (";     genNot", ""));

  // packRegisters() converts !x to x == 0 for integers and pointers.
  // Only floats and function symbols remain.
  mc6800_aopOp (IC_LEFT (ic), ic, false);
  mc6800_aopOp (IC_RESULT (ic), ic, true);
  asmop *left = AOP (IC_LEFT (ic));
  asmop *result = AOP (IC_RESULT (ic));

  reg_info *acc = mc6800_chooseResultAcc (ic);
  int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
  if (left->type == AOP_SOF || result->type == AOP_SOF)
    xsave = saveXIfSurv (ic);

  mc6800_setupXForAop (left);

  if (IS_FLOAT (type))
    {
      // Ignore the sign bit so +0.0 and -0.0 compare equal.
      mc6800_loadRegFromAop (acc, left, 3);
      mc6800_emitOpWithAcc ("and", acc, MODE_IMM, "#0x7F");
      mc6800_accopWithAop ("ora", acc, left, 2);
      mc6800_accopWithAop ("ora", acc, left, 1);
      mc6800_accopWithAop ("ora", acc, left, 0);

      // NEG sets C if x != 0. Result = 1 - C.
      mc6800_emitOpWithAcc ("neg", acc, MODE_INH, "");
      mc6800_emitOpWithAcc ("lda", acc, MODE_IMM, "#0x01");
      mc6800_emitOpWithAcc ("sbc", acc, MODE_IMM, "#0x00");
    }
  else if (IS_FUNC (type))
    {
      // Test both bytes of the function address.
      mc6800_loadRegFromAop (acc, left, 1);
      mc6800_accopWithAop ("ora", acc, left, 0);

      // NEG sets C if x != 0. Result = 1 - C.
      mc6800_emitOpWithAcc ("neg", acc, MODE_INH, "");
      mc6800_emitOpWithAcc ("lda", acc, MODE_IMM, "#0x01");
      mc6800_emitOpWithAcc ("sbc", acc, MODE_IMM, "#0x00");
    }
  else
    wassert (0);

  mc6800_setupXForAop (result);
  mc6800_storeRegToAop (acc, result, 0);
  if (xsave)
    restoreX (xsave);
  mc6800_pullAccs (pushedaccs);

  mc6800_freeAsmop (IC_RESULT (ic), NULL);
  mc6800_freeAsmop (IC_LEFT (ic), NULL);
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
static void
genUminus (iCode *ic)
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

static void
saveRegsForCall (iCode *ic)
{
  iCode *call;

  for (call = ic; call; call = call->next)
    if (call->op == CALL || call->op == PCALL)
      break;

  if (!call)
    {
      fprintf (stderr, "found parameter push with no function call\n");
      return;
    }

  if (call->regsSaved)
    return;

  if (!mc6800_regDead (B_IDX, call))
    mc6800_pushReg (mc6800_reg_b);
  if (!mc6800_regDead (A_IDX, call))
    mc6800_pushReg (mc6800_reg_a);

  if (!regalloc_dry_run)
    call->regsSaved = 1;
}

static void
restoreRegsAfterCall (const iCode *call)
{
  if (!mc6800_regDead (A_IDX, call))
    mc6800_pullReg (mc6800_reg_a);
  if (!mc6800_regDead (B_IDX, call))
    mc6800_pullReg (mc6800_reg_b);
}

/*-----------------------------------------------------------------*/
/* assignResultValue - store the return value of a call to oper   */
/*-----------------------------------------------------------------*/
static void
assignResultValue (operand * oper, reg_info *acc)
{
  int size = AOP_SIZE (oper);
  int offset;

  if (size <= 2)
    {
      mc6800_setupXForAop (AOP (oper));
      mc6800_storeRegToAop (size == 1 ? mc6800_reg_b : mc6800_reg_d, AOP (oper), 0);
      return;
    }

  asmop ret = { .type = AOP_DIR, .size = size, .aopu.aop_dir = "___SDCC_mc6800_ret", .valinfo.anything = true };

  mc6800_setupXForAop (AOP (oper));
  for (offset = 0; offset < size; offset++)
    {
      mc6800_loadRegFromAop (acc, &ret, offset);
      mc6800_storeRegToAop (acc, AOP (oper), offset);
    }
}

/*-----------------------------------------------------------------*/
/* genIpush - generate code for pushing this gets a little complex */
/*-----------------------------------------------------------------*/
static void
genIpush (iCode * ic)
{
  int size, offset = 0;
  reg_info *acc;
  asmop *accsave = NULL;

  D (emitcode (";", "genIpush"));

  if (!ic->parmPush)
    {
      wassertl (0, "Encountered an unsupported spill push.");
      return;
    }

  if (!regalloc_dry_run) /* Cost for saving registers is counted at CALL or PCALL */
    saveRegsForCall (ic);

  mc6800_aopOp (IC_LEFT (ic), ic, false);
  size = AOP_SIZE (IC_LEFT (ic));

  if (AOP_TYPE (IC_LEFT (ic)) == AOP_REG && !IS_AOP_X (AOP (IC_LEFT (ic))))
    {
      while (size--)
        mc6800_pushReg (AOP (IC_LEFT (ic))->aopu.aop_reg[offset++]);
      mc6800_freeAsmop (IC_LEFT (ic), NULL);
      return;
    }

  asmop *xsave = AOP_TYPE (IC_LEFT (ic)) == AOP_SOF ? saveXIfSurv (ic) : NULL;
  mc6800_setupXForAop (AOP (IC_LEFT (ic)));

  acc = mc6800_chooseAcc (ic, MC6800MASK_D);
  if (!mc6800_regDead (acc->rIdx, ic))
    {
      accsave = mc6800_allocTempAop (1);
      mc6800_storeRegToAop (acc, accsave, 0);
    }

  if (IS_AOP_X (AOP (IC_LEFT (ic))))
    {
      asmop *tmpaop = mc6800_allocTempAop (2);
      mc6800_storeRegToAop (mc6800_reg_x, tmpaop, 0);
      mc6800_loadRegFromAop (acc, tmpaop, 0);
      mc6800_pushReg (acc);
      mc6800_loadRegFromAop (acc, tmpaop, 1);
      mc6800_pushReg (acc);
      mc6800_freeTempAop (tmpaop);
    }
  else if (AOP_TYPE (IC_LEFT (ic)) == AOP_STL)
    {
      const char *tmp = allocTemp ();
      int delta = 1 + _G.stackOfs + AOP (IC_LEFT (ic))->aopu.aop_stk + _G.stackPushes;

      mc6800_emitOp ("sts", MODE_DIR, "*%s", tmp);
      mc6800_emitOpWithAcc ("lda", acc, MODE_DIR, "*%s+1", tmp);
      mc6800_emitOpWithAcc ("add", acc, MODE_IMM, "#%d", delta & 0xff);
      mc6800_pushReg (acc);
      mc6800_emitOpWithAcc ("lda", acc, MODE_DIR, "*%s", tmp);
      mc6800_emitOpWithAcc ("adc", acc, MODE_IMM, "#%d", (delta >> 8) & 0xff);
      mc6800_pushReg (acc);
      freeTemp (tmp);
    }
  else
    {
      while (size--)
        {
          mc6800_loadRegFromAop (acc, AOP (IC_LEFT (ic)), offset++);
          mc6800_pushReg (acc);
        }
    }

  if (accsave)
    {
      mc6800_loadRegFromAop (acc, accsave, 0);
      mc6800_freeTempAop (accsave);
    }
  if (xsave)
    restoreX (xsave);
  mc6800_freeAsmop (IC_LEFT (ic), NULL);
}

/*-----------------------------------------------------------------*/
/* genPointerPush - generate code for pushing                      */
/*-----------------------------------------------------------------*/
static void
genPointerPush (iCode *ic)
{
  operand *left = IC_LEFT (ic);

  D (emitcode (";     genPointerPush", ""));

  if (!regalloc_dry_run)
    saveRegsForCall (ic);

  mc6800_aopOp (left, ic, false);

  wassertl (IC_RIGHT (ic), "IPUSH_VALUE_AT_ADDRESS without right operand");
  wassertl (IS_OP_LITERAL (IC_RIGHT (ic)), "IPUSH_VALUE_AT_ADDRESS with non-literal right operand");
  wassertl (isEqualVal (OP_VALUE (IC_RIGHT (ic)), 0), "IPUSH_VALUE_AT_ADDRESS with non-zero right operand");

  reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_D);
  asmop *accsave = NULL;
  if (!mc6800_regDead (acc->rIdx, ic))
    {
      accsave = mc6800_allocTempAop (1);
      mc6800_storeRegToAop (acc, accsave, 0);
    }
  asmop *xsave = saveXIfSurv (ic);

  int size = getSize (operandType (IC_LEFT (ic))->next);
  asmop *derefaop = aopDerefAop (left->aop, 0);

  derefaop->size = size;
  for (int offset = 0; offset < size; offset++)
    {
      mc6800_setupXForAop (derefaop);
      mc6800_loadRegFromAop (acc, derefaop, offset);
      mc6800_pushReg (acc);
    }
  mc6800_freeAsmop (NULL, derefaop);
  if (xsave)
    restoreX (xsave);
  else
    mc6800_reg_x->isFree = true;
  if (accsave)
    {
      mc6800_loadRegFromAop (acc, accsave, 0);
      mc6800_freeTempAop (accsave);
    }
  mc6800_freeAsmop (IC_LEFT (ic), NULL);
}

static void
genSendPair (iCode *icb, iCode *ica)
{
  asmop *srcB, *srcA;

  wassert (icb->argreg == 1 && ica->argreg == 2);
  mc6800_aopOp (IC_LEFT (icb), icb, false);
  mc6800_aopOp (IC_LEFT (ica), ica, false);
  srcB = AOP (IC_LEFT (icb));
  srcA = AOP (IC_LEFT (ica));
  wassert (srcB->size == 1 && srcA->size == 1);

  asmop *xsave = NULL;
  if (srcB->type == AOP_SOF || srcA->type == AOP_SOF)
    xsave = saveXIfSurv (icb->next == ica ? icb : ica);

  if (IS_AOP_A (srcB) && IS_AOP_B (srcA))
    {
      mc6800_pushReg (mc6800_reg_a);
      mc6800_emitOp ("tba", MODE_INH, "");
      mc6800_pullReg (mc6800_reg_b);
    }
  else if (IS_AOP_B (srcA))
    {
      mc6800_emitOp ("tba", MODE_INH, "");
      mc6800_setupXForAop (srcB);
      mc6800_loadRegFromAop (mc6800_reg_b, srcB, 0);
    }
  else
    {
      mc6800_setupXForAop (srcB);
      mc6800_loadRegFromAop (mc6800_reg_b, srcB, 0);
      mc6800_setupXForAop (srcA);
      mc6800_loadRegFromAop (mc6800_reg_a, srcA, 0);
    }

  if (xsave)
    restoreX (xsave);
  mc6800_freeAsmop (IC_LEFT (icb), NULL);
  mc6800_freeAsmop (IC_LEFT (ica), NULL);
}

/*-----------------------------------------------------------------*/
/* genSend - gen code for SEND                                     */
/*-----------------------------------------------------------------*/
static void
genSend (iCode *ic)
{
  D (emitcode (";", "genSend"));

  if (!regalloc_dry_run)
    saveRegsForCall (ic);

  iCode *call = ic->next;
  if (call && call->op == SEND)
    call = call->next;
  wassert (call && (call->op == CALL || call->op == PCALL));

  /* callee in D: D -> TEMP, SEND, TEMP -> X. */
  asmop *calleeSave = NULL;
  if (call->op == PCALL)
    {
      mc6800_aopOp (IC_LEFT (call), call, false);
      if (IS_AOP_D (AOP (IC_LEFT (call))))
        {
          calleeSave = mc6800_allocTempAop (2);
          mc6800_storeRegToAop (mc6800_reg_d, calleeSave, 0);
        }
      mc6800_freeAsmop (IC_LEFT (call), NULL);
    }

  if (ic->next->op == SEND)
    {
      if (ic->argreg == 1)
        genSendPair (ic, ic->next);
      else
        genSendPair (ic->next, ic);

      if (!regalloc_dry_run)
        ic->next->generated = true;
    }
  else
    {
      mc6800_aopOp (IC_LEFT (ic), ic, false);
      asmop *src = AOP (IC_LEFT (ic));
      wassert (src->size <= 2);
      reg_info *reg = src->size == 2 ? mc6800_reg_d : mc6800_aop_pass[ic->argreg - 1]->aopu.aop_reg[0];

      asmop *xsave = src->type == AOP_SOF ? saveXIfSurv (ic) : NULL;
      mc6800_setupXForAop (src);
      mc6800_loadRegFromAop (reg, src, 0);
      if (xsave)
        restoreX (xsave);
      mc6800_freeAsmop (IC_LEFT (ic), NULL);
    }

  if (calleeSave)
    {
      mc6800_loadRegFromAop (mc6800_reg_x, calleeSave, 0);
      mc6800_freeTempAop (calleeSave);
    }
}

static unsigned
rUmaskForOp (const operand *op)
{
  const symbol *sym;
  unsigned mask = 0;

  if (!IS_ITEMP (op))
    return 0;

  sym = OP_SYMBOL_CONST (op);
  if (sym->isspilt)
    return 0;

  for (int i = 0; i < sym->nRegs; i++)
    if (sym->regs[i])
      mask |= sym->regs[i]->mask;

  return mask;
}

// Materialize a stack address without clobbering the inputs.
asmop *
mc6800_stlToTemp (const iCode *ic, asmop *stl)
{
  wassert (stl->type == AOP_STL && stl->size == 2);

  unsigned keep = rUmaskForOp (IC_LEFT (ic)) | rUmaskForOp (IC_RIGHT (ic));
  if (POINTER_SET (ic))
    keep |= rUmaskForOp (IC_RESULT (ic));

  bool a_free = mc6800_regDead (A_IDX, ic) && !(keep & MC6800MASK_A);
  bool b_free = mc6800_regDead (B_IDX, ic) && !(keep & MC6800MASK_B);
  reg_info *acc = mc6800_reg_a;
  asmop *tmp = mc6800_allocTempAop (2);

  if (!a_free && b_free)
    acc = mc6800_reg_b;
  if (!a_free && !b_free)
    mc6800_pushReg (acc);
  makeAopFromStl (tmp, stl, acc);
  if (!a_free && !b_free)
    mc6800_pullReg (acc);
  return tmp;
}

/*-----------------------------------------------------------------*/
/* pushbigreturn - emit code to push hidden pointer for struct return */
/*-----------------------------------------------------------------*/
static void
pushbigreturn (iCode *ic)
{
  operand *result = IC_RESULT (ic);
  sym_link *ftype = ic->op == PCALL ? operandType (IC_LEFT (ic))->next : operandType (IC_LEFT (ic));
  unsigned keep = 0;
  value *arg;
  reg_info *acc;
  const char *save = NULL;

  wassert (result);

  D (emitcode (";", "pushbigreturn"));

  symbol *sym = OP_SYMBOL (result);
  wassert (sym);

  for (arg = FUNC_ARGS (ftype); arg; arg = arg->next)
    if (IS_REGPARM (arg->etype))
      keep |= getSize (arg->type) == 2 ? MC6800MASK_D : mc6800_aop_pass[SPEC_ARGREG (arg->etype) - 1]->aopu.aop_reg[0]->mask;
  if (ic->op == PCALL)
    keep |= rUmaskForOp (IC_LEFT (ic));

  acc = mc6800_chooseAcc (ic, (MC6800MASK_D & ~keep) ? (MC6800MASK_D & ~keep) : MC6800MASK_B);
  if (acc->mask & keep)
    {
      save = allocTemp ();
      mc6800_emitOpWithAcc ("sta", acc, MODE_DIR, "*%s", save);
    }

  if (sym->onStack)
    {
      const char *tmp = allocTemp ();
      int delta = 1 + _G.stackOfs + sym->stack + (sym->stack > 0 ? _G.param_offset : 0) + _G.stackPushes;

      mc6800_emitOp ("sts", MODE_DIR, "*%s", tmp);
      mc6800_emitOpWithAcc ("lda", acc, MODE_DIR, "*%s+1", tmp);
      mc6800_emitOpWithAcc ("add", acc, MODE_IMM, "#%d", delta & 0xff);
      mc6800_pushReg (acc);
      mc6800_emitOpWithAcc ("lda", acc, MODE_DIR, "*%s", tmp);
      mc6800_emitOpWithAcc ("adc", acc, MODE_IMM, "#%d", (delta >> 8) & 0xff);
      mc6800_pushReg (acc);
      freeTemp (tmp);
    }
  else
    {
      mc6800_emitOpWithAcc ("lda", acc, MODE_IMM, "#%s", sym->rname);
      mc6800_pushReg (acc);
      mc6800_emitOpWithAcc ("lda", acc, MODE_IMM, "#>%s", sym->rname);
      mc6800_pushReg (acc);
    }

  if (save)
    {
      mc6800_emitOpWithAcc ("lda", acc, MODE_DIR, "*%s", save);
      freeTemp (save);
    }
}

/*-----------------------------------------------------------------*/
/* genCall - generates a call statement                            */
/*-----------------------------------------------------------------*/
static void
genCall (iCode * ic)
{
  operand *callee = IC_LEFT (ic);
  const bool pcall = ic->op == PCALL;
  sym_link *dtype = operandType (callee);
  if (pcall)
    dtype = dtype->next;

  D (emitcode (";", pcall ? "genPcall" : "genCall"));

  saveRegsForCall (ic);

  const bool bigreturn = IS_STRUCT (dtype->next);

  if (bigreturn)
    pushbigreturn (ic);

  if (IS_LITERAL (getSpec (dtype)))
    mc6800_emitOp ("jsr", MODE_EXT, "0x%04X", (unsigned int) operandLitValueUll (callee));
  else if (pcall)
    {
      mc6800_aopOp (callee, ic, false);
      if (IS_AOP_D (AOP (callee)) && ic->prev && ic->prev->op == SEND)
        {
          /* genSend(): X = callee. */
          mc6800_emitOp ("jsr", MODE_IDX, "0,x");
        }
      else
        {
          asmop *derefaop = aopDerefAop (AOP (callee), 0);
          derefaop->size = 1;
          mc6800_setupXForAop (derefaop);
          emitOp_o ("jsr", derefaop, 0);
          mc6800_freeAsmop (NULL, derefaop);
        }
      mc6800_freeAsmop (callee, NULL);
    }
  else
    {
      symbol *sym = OP_SYMBOL (callee);
      mc6800_emitOp ("jsr", MODE_EXT, "%s", sym->rname[0] ? sym->rname : sym->name);
    }

  mc6800_reg_x->aop = NULL;
  mc6800_reg_x->isFree = true;

  if (!bigreturn &&
      ((IS_ITEMP (IC_RESULT (ic)) &&
       (OP_SYMBOL (IC_RESULT (ic))->nRegs || OP_SYMBOL (IC_RESULT (ic))->spildir)) || IS_TRUE_SYMOP (IC_RESULT (ic))))
    {
      mc6800_aopOp (IC_RESULT (ic), ic, false);

      if (operandSize (IC_RESULT (ic)) <= 2)
        assignResultValue (IC_RESULT (ic), NULL);
      else
        {
          reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_D);
          int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);

          assignResultValue (IC_RESULT (ic), acc);
          mc6800_pullAccs (pushedaccs);
        }

      mc6800_freeAsmop (IC_RESULT (ic), NULL);
    }

  wassert (ic->parmBytes + bigreturn * 2 >= 0);
  adjustStack (ic->parmBytes + bigreturn * 2);

  restoreRegsAfterCall (ic);
}

/*-----------------------------------------------------------------*/
/* resultRemat - result  is rematerializable                       */
/*-----------------------------------------------------------------*/
static int
resultRemat (iCode * ic)
{
  if (SKIP_IC (ic))
    return 0;

  if (IC_RESULT (ic) && IS_ITEMP (IC_RESULT (ic)))
    {
      if (OP_SYMBOL (IC_RESULT (ic))->remat && !POINTER_SET (ic)
          && (OP_SYMBOL (IC_RESULT (ic))->isspilt || !OP_SYMBOL (IC_RESULT (ic))->nRegs))
        return 1;
    }

  return 0;
}

/*-----------------------------------------------------------------*/
/* genFunction - generated code for function entry                 */
/*-----------------------------------------------------------------*/
static void
genFunction (iCode * ic)
{
  symbol *sym = OP_SYMBOL (IC_LEFT (ic));
  sym_link *ftype = operandType (IC_LEFT (ic));
  iCode *ric = (ic->next && ic->next->op == RECEIVE) ? ic->next : NULL;
  int stackAdjust = sym->stack;
  bool aFree = true;
  bool bFree = true;

  for (iCode *receive = ric; receive && receive->op == RECEIVE; receive = receive->next)
    if (receive->argreg && IC_RESULT (receive))
      {
        int size = getSize (operandType (IC_RESULT (receive)));
        if (receive->argreg == 1)
          bFree = false;
        if (receive->argreg == 2 || (receive->argreg == 1 && size >= 2))
          aFree = false;
      }

  D (emitcode (";     genFunction", ""));
  _G.stackPushes = 0;
  /* create the function header */
  emitcode (";", "-----------------------------------------");
  emitcode (";", " function %s", sym->name);
  emitcode (";", "-----------------------------------------");
  emitcode (";", mc6800_assignment_optimal ? "Register assignment is optimal." : "Register assignment might be sub-optimal.");
  emitcode (";", "Stack space usage: %d bytes.", sym->stack);

  _G.xPointer = NULL;
  emitcode ("", "%s:", sym->rname);
  genLine.lineCurr->isLabel = 1;

  _G.param_offset = IS_STRUCT (ftype->next) ? 2 : 0;
  _G.stackOfs = 0;
  if (options.debug && !regalloc_dry_run)
    debugFile->writeFrameAddress (NULL, mc6800_reg_sp, 0);

  if (IFFUNC_ISNAKED (ftype))
    {
      emitcode (";", "naked function: no prologue.");
      return;
    }

  if (IFFUNC_ISISR (sym->type))
    {
      symbol *tlbl = mc6800_newTempLabel ();

      mc6800_emitOp ("ldx", MODE_IMM, "#___SDCC_mc6800_regs_start");
      mc6800_emitLabel (tlbl);
      mc6800_emitOp ("ldaa", MODE_IDX, "0,x");
      mc6800_emitOp ("psha", MODE_INH, "");
      mc6800_emitOp ("inx", MODE_INH, "");
      mc6800_emitOp ("cpx", MODE_IMM, "#___SDCC_mc6800_regs_end");
      mc6800_emitBranch ("bne", tlbl);
      mc6800_reg_x->aop = NULL;
      _G.stackPushes += ISR_SAVE_SIZE;
      updateCFA ();
    }

  /* PUSH in stack slot order. */
  while (ric && ric->op == RECEIVE)
    {
      if (ric->generated)
        {
          ric = ric->next;
          continue;
        }
      symbol *rsym = OP_SYMBOL (IC_RESULT (ric));
      int rsymSize = getSize (rsym->type);

      if (rsym->isitmp && (rsym->isspilt || !rsym->nRegs) && rsym->usl.spillLoc)
        rsym = rsym->usl.spillLoc;

      /* If the RECEIVE operand immediately spills to the first entry on the  */
      /* stack, we can push it directly rather than use an sp relative store. */
      if (rsym->onStack && rsym->stack == -_G.stackPushes - rsymSize)
        {
          int ofs;

          genLine.lineElement.ic = ric;
          D (emitcode (";     genReceive", ""));
          for (ofs = 0; ofs < rsymSize; ofs++)
            {
              reg_info *reg = mc6800_aop_pass[ofs + (ric->argreg - 1)]->aopu.aop_reg[0];
              mc6800_pushReg (reg);
              if (reg->rIdx == A_IDX)
                aFree = true;
              else if (reg->rIdx == B_IDX)
                bFree = true;
              stackAdjust--;
            }
          genLine.lineElement.ic = ic;
          ric->generated = 1;
          ric = ic->next;
        }
      else
        ric = ric->next;
    }

  /* A copy of a received parameter to the top of the stack frame can be pushed, too. */
  if (!regalloc_dry_run && ic->next && ic->next->op == RECEIVE)
    for (iCode *aic = ic->next->next; aic && (aic->op == '=' && !POINTER_SET (aic) || aic->op == CAST); aic = aic->next)
      {
        symbol *dsym = OP_SYMBOL (IC_RESULT (aic));
        sym_link *resulttype = operandType (IC_RESULT (aic));
        int size = getSize (resulttype);

        if (aic->op == CAST &&
            (IS_BOOL (resulttype) || (IS_BITINT (resulttype) && SPEC_BITINTWIDTH (resulttype) % 8)))
          break;

        if (IS_ITEMP (IC_RESULT (aic)) && (dsym->isspilt || !dsym->nRegs) && dsym->usl.spillLoc)
          dsym = dsym->usl.spillLoc;
        if (IS_SYMOP (IC_RIGHT (aic)) && dsym == OP_SYMBOL (IC_RIGHT (aic)))
          continue;
        if (!isOperandEqual (IC_RESULT (ic->next), IC_RIGHT (aic)) || !dsym->onStack || dsym->stack != -_G.stackPushes - size
            || size != getSize (operandType (IC_RIGHT (aic))))
          break;
        for (int ofs = 0; ofs < size; ofs++, stackAdjust--)
          mc6800_pushReg (mc6800_aop_pass[ofs + ic->next->argreg - 1]->aopu.aop_reg[0]);
        aic->generated = 1;
      }

  /* adjust the stack for the function */
  if (stackAdjust)
    {
      if (IFFUNC_ISISR (sym->type))
        adjustStack (-stackAdjust);
      else
        adjustStackFrame (-stackAdjust, aFree, bFree);
    }
  _G.stackOfs = sym->stack;
  _G.stackPushes = 0;

  /* if critical function then turn interrupts off */
  if (IFFUNC_ISCRITICAL (ftype))
    {
      if (!aFree)
        {
          asmop *ccslot = newAsmop (AOP_SOF);

          mc6800_pushReg (mc6800_reg_a);
          mc6800_pushReg (mc6800_reg_a);
          mc6800_emitOp ("tpa", MODE_INH, "");
          ccslot->size = 1;
          ccslot->aopu.aop_stk = -_G.stackOfs - 1;
          mc6800_setupXForAop (ccslot);
          mc6800_storeRegToAop (mc6800_reg_a, ccslot, 0);
          mc6800_freeAsmop (NULL, ccslot);
          mc6800_emitOp ("sei", MODE_INH, "");
          mc6800_reg_x->aop = NULL;
          mc6800_pullReg (mc6800_reg_a);
        }
      else
        {
          mc6800_emitOp ("tpa", MODE_INH, "");
          mc6800_pushReg (mc6800_reg_a);
          mc6800_emitOp ("sei", MODE_INH, "");
        }
    }
}

/*-----------------------------------------------------------------*/
/* genEndFunction - generates epilogue for functions               */
/*-----------------------------------------------------------------*/
static void
genEndFunction (iCode * ic)
{
  symbol *sym = OP_SYMBOL (IC_LEFT (ic));

  D (emitcode (";     genEndFunction", ""));
  if (IFFUNC_ISNAKED (sym->type))
    {
      emitcode (";", "naked function: no epilogue.");
      if (options.debug && currFunc && !regalloc_dry_run)
        debugFile->writeEndFunction (currFunc, ic, 0);
      return;
    }

  int returnSize = IS_VOID (sym->type->next) || IS_STRUCT (sym->type->next) ? 0 : getSize (sym->type->next);

  if (IFFUNC_ISCRITICAL (sym->type))
    {
      if (returnSize == 2)
        {
          asmop *ccslot = newAsmop (AOP_SOF);

          mc6800_pushReg (mc6800_reg_a);
          ccslot->size = 1;
          ccslot->aopu.aop_stk = -_G.stackOfs - 1;
          mc6800_setupXForAop (ccslot);
          mc6800_loadRegFromAop (mc6800_reg_a, ccslot, 0);
          mc6800_freeAsmop (NULL, ccslot);
          mc6800_emitOp ("tap", MODE_INH, "");
          mc6800_reg_x->aop = NULL;
          mc6800_pullReg (mc6800_reg_a);
          adjustStack (1);
        }
      else
        {
          mc6800_pullReg (mc6800_reg_a);
          mc6800_emitOp ("tap", MODE_INH, "");
        }
    }

  if (sym->stack)
    {
      _G.stackPushes += sym->stack;
      if (IFFUNC_ISISR (sym->type))
        adjustStack (sym->stack);
      else
        adjustStackFrame (sym->stack, returnSize != 2, returnSize != 1 && returnSize != 2);
    }

  if (IFFUNC_ISISR (sym->type))
    {
      symbol *tlbl = mc6800_newTempLabel ();

      mc6800_emitOp ("ldx", MODE_IMM, "#___SDCC_mc6800_regs_end");
      mc6800_emitLabel (tlbl);
      mc6800_emitOp ("dex", MODE_INH, "");
      mc6800_emitOp ("pula", MODE_INH, "");
      mc6800_emitOp ("staa", MODE_IDX, "0,x");
      mc6800_emitOp ("cpx", MODE_IMM, "#___SDCC_mc6800_regs_start");
      mc6800_emitBranch ("bne", tlbl);
      _G.stackPushes -= ISR_SAVE_SIZE;
    }

  if (options.debug && currFunc && !regalloc_dry_run)
    debugFile->writeEndFunction (currFunc, ic, 1);

  if (IFFUNC_ISISR (sym->type))
    mc6800_emitOp ("rti", MODE_INH, "");
  else
    mc6800_emitOp ("rts", MODE_INH, "");
}

/* Pass the source in TEMP0, destination in X and byte count in D. */
static void
genStructReturn (iCode *ic, unsigned int size)
{
  operand *left = IC_LEFT (ic);
  asmop *source = AOP (left);
  wassertl (_G.tempOfs == 0, "structure copy needs free TEMP slots");
  asmop *srcptr = mc6800_allocTempAop (2);

  if (source->type == AOP_SOF)
    {
      asmop *address = newAsmop (AOP_STL);
      address->size = 2;
      address->aopu.aop_stk = source->aopu.aop_stk;
      mc6800_loadXFromStl (ic, address);
      mc6800_freeAsmop (NULL, address);
    }
  else
    {
      wassertl (source->type == AOP_DIR || source->type == AOP_EXT, "structure return source has no address");
      loadRegFromImm (mc6800_reg_x, source->aopu.aop_dir);
    }

  mc6800_storeRegToAop (mc6800_reg_x, srcptr, 0);
  mc6800_reg_x->isFree = true;

  asmop *retaddr = newAsmop (AOP_SOF);
  retaddr->size = 2;
  retaddr->aopu.aop_stk = 2;
  mc6800_setupXForAop (retaddr);
  mc6800_loadRegFromAop (mc6800_reg_x, retaddr, 0);
  mc6800_freeAsmop (NULL, retaddr);
  mc6800_loadRegFromConst (mc6800_reg_d, size);

  wassertl (_G.tempOfs == 1, "structure copy overlaps live TEMP slots");
  mc6800_emitOp ("jsr", MODE_EXT, "___mc6800_copy_struct");
  mc6800_freeTempAop (srcptr);
  mc6800_reg_x->aop = NULL;
  mc6800_reg_x->isFree = true;
}

/*-----------------------------------------------------------------*/
/* genRet - generate code for return statement                     */
/*-----------------------------------------------------------------*/
static void
genRet (iCode * ic)
{
  int size, offset = 0;
//  int pushed = 0;
  reg_info *acc;
  int pushedaccs;

  D (emitcode (";     genRet", ""));

  /* if we have no return value then
     just jump to the return */
  if (!IC_LEFT (ic))
    goto jumpret;

  /* we have something to return then
     move the return value into place */
  mc6800_aopOp (IC_LEFT (ic), ic, false);
  size = AOP_SIZE (IC_LEFT (ic));

  if (IS_STRUCT (currFunc->type->next))
    {
      unsigned int structSize = getSize (currFunc->type->next);
      if (structSize && IS_STRUCT (operandType (IC_LEFT (ic))))
        genStructReturn (ic, structSize);
      else if (structSize && !regalloc_dry_run)
        werror (E_NOT_ALLOWED, "returning a structure through a pointer on MC6800");
      mc6800_freeAsmop (IC_LEFT (ic), NULL);
      goto jumpret;
    }

  if (size <= 2)
    {
      mc6800_setupXForAop (AOP (IC_LEFT (ic)));
      mc6800_loadRegFromAop (size == 1 ? mc6800_reg_b : mc6800_reg_d, AOP (IC_LEFT (ic)), 0);
    }
  else
    {
      asmop ret = { .type = AOP_DIR, .size = size, .aopu.aop_dir = "___SDCC_mc6800_ret", .valinfo.anything = true };

      acc = mc6800_chooseAcc (ic, MC6800MASK_D);
      pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
      mc6800_setupXForAop (AOP (IC_LEFT (ic)));
      for (offset = 0; offset < size; offset++)
        {
          mc6800_loadRegFromAop (acc, AOP (IC_LEFT (ic)), offset);
          mc6800_storeRegToAop (acc, &ret, offset);
        }
      mc6800_pullAccs (pushedaccs);
    }

  mc6800_freeAsmop (IC_LEFT (ic), NULL);

jumpret:
  /* generate a jump to the return label
     if the next is not the return statement */
  if (!(ic->next && ic->next->op == LABEL && IC_LABEL (ic->next) == returnLabel))
    {
      mc6800_emitBranch ("jmp", returnLabel);
    }
}

/*-----------------------------------------------------------------*/
/* genLabel - generates a label                                    */
/*-----------------------------------------------------------------*/
static void
genLabel (iCode * ic)
{
  mc6800_reg_x->aop = NULL;

  /* special case never generate */
  if (IC_LABEL (ic) == entryLabel)
    return;

  if (options.debug && !regalloc_dry_run)
    debugFile->writeLabel (IC_LABEL (ic), ic);

  mc6800_emitLabel (IC_LABEL (ic));

}

/*-----------------------------------------------------------------*/
/* genGoto - generates a jmp                                      */
/*-----------------------------------------------------------------*/
static void
genGoto (iCode * ic)
{
  mc6800_emitBranch ("jmp", IC_LABEL (ic));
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

static void genmc6800iCode (iCode *ic, bool emitGenerated);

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
  if (stackBasedOffset (IC_LEFT (ic)) || stackBasedOffset (IC_RIGHT (ic)))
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
      delta = 1 + _G.stackOfs + stl->aopu.aop_stk + _G.stackPushes;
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
static void
genPlus (iCode *ic)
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
  if (stackBasedOffset (IC_LEFT (ic)))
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
      delta = 1 + _G.stackOfs + rightOp->aopu.aop_stk + _G.stackPushes;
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
      delta = 1 + _G.stackOfs + leftOp->aopu.aop_stk + _G.stackPushes;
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
static void
genMinus (iCode *ic, iCode *ifx)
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



/*-----------------------------------------------------------------*/
/* genMult - generates code for multiplication                     */
/*-----------------------------------------------------------------*/
static void
genMult (iCode * ic)
{
  wassertl (0, "Multiplication is handled through support function calls");
}

/*-----------------------------------------------------------------*/
/* genDiv - generates code for division                            */
/*-----------------------------------------------------------------*/
static void
genDiv (iCode * ic)
{
  wassertl (0, "Division is handled through support function calls");
}

/*-----------------------------------------------------------------*/
/* genMod - generates code for modulus                             */
/*-----------------------------------------------------------------*/
static void
genMod (iCode * ic)
{
  wassertl (0, "Division is handled through support function calls");
}

/*-----------------------------------------------------------------*/
/* mc6800_genIfxJump :- will create a jump depending on the ifx           */
/*-----------------------------------------------------------------*/
void
mc6800_genIfxJump (iCode * ic, char *jval)
{
  symbol *xPointer = _G.xPointer;
  symbol *jlbl;
  symbol *tlbl = mc6800_newTempLabel ();
  char *inst;

  D (emitcode (";     genIfxJump", ""));

  /* if true label then we jump if condition
     supplied is true */
  if (IC_TRUE (ic))
    {
      jlbl = IC_TRUE (ic);
      if (!strcmp (jval, "a"))
        inst = "beq";
      else if (!strcmp (jval, "c"))
        inst = "bcc";
      else if (!strcmp (jval, "n"))
        inst = "bpl";
      else
        inst = "bge";
    }
  else
    {
      /* false label is present */
      jlbl = IC_FALSE (ic);
      if (!strcmp (jval, "a"))
        inst = "bne";
      else if (!strcmp (jval, "c"))
        inst = "bcs";
      else if (!strcmp (jval, "n"))
        inst = "bmi";
      else
        inst = "blt";
    }
  mc6800_emitBranch (inst, tlbl);
  mc6800_emitBranch ("jmp", jlbl);
  mc6800_emitLabel (tlbl);
  /* tlbl, with X unchanged. */
  _G.xPointer = xPointer;

  /* mark the icode as generated */
  ic->generated = 1;
}

/*-----------------------------------------------------------------*/
/* genRot2 - rotate 16-bit values                                  */
/*-----------------------------------------------------------------*/
static void
genRot2 (iCode *ic)
{
  mc6800_aopOp (IC_LEFT (ic), ic, false);
  mc6800_aopOp (IC_RESULT (ic), ic, true);
  asmop *left = AOP (IC_LEFT (ic));
  asmop *result = AOP (IC_RESULT (ic));
  unsigned int shCount = operandLitValueUll (IC_RIGHT (ic)) % 16;
  asmop *xsave = NULL;

  wassert (shCount == 1 || shCount == 8 || shCount == 15);

  if (left->type == AOP_SOF || result->type == AOP_SOF)
    xsave = saveXIfSurv (ic);
  if (IS_AOP_X (left) && xsave)
    left = xsave;

  if (left->type == AOP_LIT)
    {
      unsigned int val = operandLitValueUll (IC_LEFT (ic)) & 0xffffu;
      val = ((val << shCount) | (val >> (16 - shCount))) & 0xffffu;
      if (IS_AOP_X (result))
        mc6800_loadRegFromConst (mc6800_reg_x, val);
      else
        {
          reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_D);
          int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
          mc6800_setupXForAop (result);
          mc6800_storeConstToAop (val & 0xff, result, 0, acc);
          mc6800_storeConstToAop (val >> 8, result, 1, acc);
          mc6800_pullAccs (pushedaccs);
        }

      if (xsave)
        restoreX (xsave);
      mc6800_freeAsmop (IC_LEFT (ic), NULL);
      mc6800_freeAsmop (IC_RESULT (ic), NULL);
      return;
    }

  switch (shCount)
    {
    case 1:
      if ((result->type == AOP_DIR || result->type == AOP_EXT || result->type == AOP_SOF)
          && mc6800_sameRegs (left, result)
          && !IS_VOLATILE (operandType (IC_LEFT (ic)))
          && !IS_VOLATILE (operandType (IC_RESULT (ic))))
        {
          reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_D);
          int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
          mc6800_setupXForAop (result);
          mc6800_loadRegFromAop (acc, result, 1);
          mc6800_emitOpWithAcc ("asl", acc, MODE_INH, "");
          mc6800_rmwWithAop ("rol", result, 0);
          mc6800_rmwWithAop ("rol", result, 1);
          mc6800_pullAccs (pushedaccs);
        }
      else
        {
          int pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_D);
          mc6800_setupXForAop (left);
          mc6800_loadRegFromAop (mc6800_reg_d, left, 0);
          mc6800_emitOp ("aslb", MODE_INH, "");
          mc6800_emitOp ("rola", MODE_INH, "");
          mc6800_emitOp ("adcb", MODE_IMM, "#0x00");
          if (IS_AOP_X (left) && result->type == AOP_SOF)
            mc6800_reg_x->isFree = true;
          mc6800_setupXForAop (result);
          mc6800_storeRegToAop (mc6800_reg_d, result, 0);
          mc6800_pullAccs (pushedaccs);
        }
      break;

    case 8:
      if (IS_AOP_D (left) && result->type != AOP_REG)
        {
          mc6800_setupXForAop (result);
          mc6800_storeRegToAop (mc6800_reg_a, result, 0);
          mc6800_storeRegToAop (mc6800_reg_b, result, 1);
        }
      else
        {
          int pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_D);
          mc6800_setupXForAop (left);
          if (IS_AOP_D (left))
            {
              mc6800_emitOp ("psha", MODE_INH, "");
              mc6800_emitOp ("tba", MODE_INH, "");
              mc6800_emitOp ("pulb", MODE_INH, "");
            }
          else if (IS_AOP_X (left))
            {
              asmop *xtmp = mc6800_allocTempAop (2);
              mc6800_storeRegToAop (mc6800_reg_x, xtmp, 0);
              mc6800_loadRegFromAop (mc6800_reg_a, xtmp, 0);
              mc6800_loadRegFromAop (mc6800_reg_b, xtmp, 1);
              mc6800_freeTempAop (xtmp);
            }
          else
            {
              mc6800_loadRegFromAop (mc6800_reg_a, left, 0);
              mc6800_loadRegFromAop (mc6800_reg_b, left, 1);
            }
          if (IS_AOP_X (left) && result->type == AOP_SOF)
            mc6800_reg_x->isFree = true;
          mc6800_setupXForAop (result);
          mc6800_storeRegToAop (mc6800_reg_d, result, 0);
          mc6800_pullAccs (pushedaccs);
        }
      break;

    case 15:
      if ((result->type == AOP_DIR || result->type == AOP_EXT || result->type == AOP_SOF)
          && mc6800_sameRegs (left, result)
          && !IS_VOLATILE (operandType (IC_LEFT (ic)))
          && !IS_VOLATILE (operandType (IC_RESULT (ic))))
        {
          reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_D);
          int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
          mc6800_setupXForAop (result);
          mc6800_loadRegFromAop (acc, result, 0);
          mc6800_emitOpWithAcc ("lsr", acc, MODE_INH, "");
          mc6800_rmwWithAop ("ror", result, 1);
          mc6800_rmwWithAop ("ror", result, 0);
          mc6800_pullAccs (pushedaccs);
        }
      else
        {
          int pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_D);
          mc6800_setupXForAop (left);
          mc6800_loadRegFromAop (mc6800_reg_d, left, 0);
          symbol *tlbl = mc6800_newTempLabel ();
          mc6800_emitOp ("lsra", MODE_INH, "");
          mc6800_emitOp ("rorb", MODE_INH, "");
          mc6800_emitBranch ("bcc", tlbl);
          mc6800_emitOp ("oraa", MODE_IMM, "#0x80");
          mc6800_emitLabel (tlbl);
          if (IS_AOP_X (left) && result->type == AOP_SOF)
            mc6800_reg_x->isFree = true;
          mc6800_setupXForAop (result);
          mc6800_storeRegToAop (mc6800_reg_d, result, 0);
          mc6800_pullAccs (pushedaccs);
        }
      break;

    default:
      wassert (0);
    }

  if (xsave)
    restoreX (xsave);
  mc6800_freeAsmop (IC_LEFT (ic), NULL);
  mc6800_freeAsmop (IC_RESULT (ic), NULL);
}

/*-----------------------------------------------------------------*/
/* genRotMANY - rotate multi-byte values                            */
/*-----------------------------------------------------------------*/
static void
genRotMANY (iCode *ic)
{
  mc6800_aopOp (IC_LEFT (ic), ic, false);
  mc6800_aopOp (IC_RESULT (ic), ic, true);
  asmop *left = AOP (IC_LEFT (ic));
  asmop *result = AOP (IC_RESULT (ic));
  int size = result->size;
  unsigned int shCount = operandLitValueUll (IC_RIGHT (ic)) % (size * 8);
  asmop *xsave = NULL;
  reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_D);
  int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);

  wassert (shCount == 1 || shCount == size * 8 - 1);

  if (left->type == AOP_SOF || result->type == AOP_SOF)
    xsave = saveXIfSurv (ic);

  if (left->type == AOP_LIT)
    {
      mc6800_setupXForAop (result);
      if (shCount == 1)
        {
          for (int offset = 0; offset < size; offset++)
            {
              int val = byteOfVal (left->aopu.aop_lit, offset) << 1
                        | byteOfVal (left->aopu.aop_lit, (offset + size - 1) % size) >> 7;
              mc6800_storeConstToAop (val & 0xff, result, offset, acc);
            }
        }
      else
        {
          for (int offset = 0; offset < size; offset++)
            {
              int val = byteOfVal (left->aopu.aop_lit, offset) >> 1
                        | byteOfVal (left->aopu.aop_lit, (offset + 1) % size) << 7;
              mc6800_storeConstToAop (val & 0xff, result, offset, acc);
            }
        }

      if (xsave)
        restoreX (xsave);
      mc6800_pullAccs (pushedaccs);
      mc6800_freeAsmop (IC_LEFT (ic), NULL);
      mc6800_freeAsmop (IC_RESULT (ic), NULL);
      return;
    }

  if (shCount == 1)
    {
      if (mc6800_sameRegs (left, result)
               && !IS_VOLATILE (operandType (IC_LEFT (ic)))
               && !IS_VOLATILE (operandType (IC_RESULT (ic))))
        {
          mc6800_setupXForAop (result);
          mc6800_loadRegFromAop (acc, result, size - 1);
          mc6800_emitOpWithAcc ("asl", acc, MODE_INH, "");
          for (int offset = 0; offset < size; offset++)
            mc6800_rmwWithAop ("rol", result, offset);
        }
      else
        {
          struct xbases xbases;
          mc6800_setupXBases (&xbases, left, NULL, result);
          mc6800_switchXToAop (&xbases, left);
          mc6800_loadRegFromAop (acc, left, size - 1);
          mc6800_emitOpWithAcc ("asl", acc, MODE_INH, "");
          for (int offset = 0; offset < size; offset++)
            {
              mc6800_switchXToAop (&xbases, left);
              mc6800_loadRegFromAop (acc, left, offset);
              mc6800_emitOpWithAcc ("rol", acc, MODE_INH, "");
              mc6800_switchXToAop (&xbases, result);
              mc6800_storeRegToAop (acc, result, offset);
            }
          mc6800_freeXBases (&xbases);
        }
    }
  else
    {
      if (mc6800_sameRegs (left, result)
               && !IS_VOLATILE (operandType (IC_LEFT (ic)))
               && !IS_VOLATILE (operandType (IC_RESULT (ic))))
        {
          mc6800_setupXForAop (result);
          mc6800_loadRegFromAop (acc, result, 0);
          mc6800_emitOpWithAcc ("lsr", acc, MODE_INH, "");
          for (int offset = size - 1; offset >= 0; offset--)
            mc6800_rmwWithAop ("ror", result, offset);
        }
      else
        {
          struct xbases xbases;
          mc6800_setupXBases (&xbases, left, NULL, result);
          mc6800_switchXToAop (&xbases, left);
          mc6800_loadRegFromAop (acc, left, 0);
          mc6800_emitOpWithAcc ("lsr", acc, MODE_INH, "");
          for (int offset = size - 1; offset >= 0; offset--)
            {
              mc6800_switchXToAop (&xbases, left);
              mc6800_loadRegFromAop (acc, left, offset);
              mc6800_emitOpWithAcc ("ror", acc, MODE_INH, "");
              mc6800_switchXToAop (&xbases, result);
              mc6800_storeRegToAop (acc, result, offset);
            }
          mc6800_freeXBases (&xbases);
        }
    }

  if (xsave)
    restoreX (xsave);
  mc6800_pullAccs (pushedaccs);
  mc6800_freeAsmop (IC_LEFT (ic), NULL);
  mc6800_freeAsmop (IC_RESULT (ic), NULL);
}

/*-----------------------------------------------------------------*/
/* genGetAbit - generates code get a single bit                    */
/*-----------------------------------------------------------------*/
static void
genGetAbit (iCode *ic, iCode *ifx)
{
  D (emitcode (";     genGetAbit", ""));

  mc6800_aopOp (IC_LEFT (ic), ic, false);
  asmop *left = AOP (IC_LEFT (ic));
  int bit = (int) operandLitValueUll (IC_RIGHT (ic));
  int offset = bit / 8;
  bit %= 8;
  unsigned int bitmask = 1u << bit;

  if (left->type == AOP_LIT)
    {
      int val = (byteOfVal (left->aopu.aop_lit, offset) & bitmask) != 0;
      if (ifx)
        {
          symbol *target = val ? IC_TRUE (ifx) : IC_FALSE (ifx);
          if (target)
            mc6800_emitBranch ("jmp", target);
          ifx->generated = 1;
        }
      else
        {
          mc6800_aopOp (IC_RESULT (ic), ic, true);
          asmop *result = AOP (IC_RESULT (ic));
          asmop *xsave = result->type == AOP_SOF ? saveXIfSurv (ic) : NULL;
          reg_info *reg = mc6800_chooseResultAcc (ic);
          int pushedaccs = mc6800_pushLiveAccs (ic, reg->mask);
          mc6800_setupXForAop (result);
          mc6800_loadRegFromConst (reg, val);
          mc6800_storeRegToAop (reg, result, 0);
          if (xsave)
            restoreX (xsave);
          mc6800_pullAccs (pushedaccs);
          mc6800_freeAsmop (IC_RESULT (ic), NULL);
        }
      mc6800_freeAsmop (IC_LEFT (ic), NULL);
      return;
    }

  wassert (offset >= 0 && offset < left->size);

  if (ifx)
    {
      if (IS_AOP_X (left))
        {
          if (offset == 1 && bit == 7)
            {
              mc6800_emitOp ("cpx", MODE_IMM, "#0");
              mc6800_genIfxJump (ifx, "n");
              mc6800_freeAsmop (IC_LEFT (ic), NULL);
              return;
            }

          reg_info *reg = mc6800_chooseAcc (ic, MC6800MASK_D);
          if (mc6800_regDead (reg->rIdx, ic))
            {
              mc6800_loadRegFromAop (reg, left, offset);
              switch (bit)
                {
                case 0:
                  mc6800_emitOpWithAcc ("lsr", reg, MODE_INH, "");
                  mc6800_genIfxJump (ifx, "c");
                  break;

                case 7:
                  mc6800_genIfxJump (ifx, "n");
                  break;

                default:
                  mc6800_emitOpWithAcc ("bit", reg, MODE_IMM, "#0x%02x", bitmask);
                  mc6800_genIfxJump (ifx, "a");
                  break;
                }
            }
          else
            {
              switch (bit)
                {
                case 0:
                  {
                    const char *tmp = allocTemp ();
                    mc6800_emitOp ("stx", MODE_DIR, "*%s", tmp);
                    mc6800_emitOp ("lsr", MODE_EXT, offset ? "%s" : "%s+1", tmp);
                    freeTemp (tmp);
                    mc6800_genIfxJump (ifx, "c");
                  }
                  break;

                case 7:
                  {
                    const char *tmp = allocTemp ();
                    mc6800_emitOp ("stx", MODE_DIR, "*%s", tmp);
                    mc6800_emitOp ("tst", MODE_EXT, "%s+1", tmp);
                    freeTemp (tmp);
                    mc6800_genIfxJump (ifx, "n");
                  }
                  break;

                default:
                  {
                    int pushedaccs = mc6800_pushLiveAccs (ic, reg->mask);
                    mc6800_loadRegFromAop (reg, left, offset);
                    mc6800_emitOpWithAcc ("bit", reg, MODE_IMM, "#0x%02x", bitmask);
                    mc6800_pullAccs (pushedaccs);
                    mc6800_genIfxJump (ifx, "a");
                  }
                  break;
                }
            }
        }
      else if (left->type == AOP_REG)
        {
          reg_info *reg = left->aopu.aop_reg[offset];
          if (mc6800_regDead (reg->rIdx, ic))
            {
              switch (bit)
                {
                case 0:
                  mc6800_emitOpWithAcc ("lsr", reg, MODE_INH, "");
                  mc6800_genIfxJump (ifx, "c");
                  break;

                case 7:
                  mc6800_emitOpWithAcc ("tst", reg, MODE_INH, "");
                  mc6800_genIfxJump (ifx, "n");
                  break;

                default:
                  mc6800_emitOpWithAcc ("bit", reg, MODE_IMM, "#0x%02x", bitmask);
                  mc6800_genIfxJump (ifx, "a");
                  break;
                }
            }
          else
            {
              switch (bit)
                {
                case 7:
                  mc6800_emitOpWithAcc ("tst", reg, MODE_INH, "");
                  mc6800_genIfxJump (ifx, "n");
                  break;

                default:
                  mc6800_emitOpWithAcc ("bit", reg, MODE_IMM, "#0x%02x", bitmask);
                  mc6800_genIfxJump (ifx, "a");
                  break;
                }
            }
        }
      else
        {
          asmop *xsave = left->type == AOP_SOF ? saveXIfSurv (ic) : NULL;
          reg_info *reg = mc6800_chooseAcc (ic, MC6800MASK_D);
          int pushedaccs = mc6800_pushLiveAccs (ic, reg->mask);
          mc6800_setupXForAop (left);
          mc6800_loadRegFromAop (reg, left, offset);
          if (xsave)
            restoreX (xsave);

          switch (bit)
            {
            case 0:
              mc6800_emitOpWithAcc ("lsr", reg, MODE_INH, "");
              mc6800_pullAccs (pushedaccs);
              mc6800_genIfxJump (ifx, "c");
              break;

            case 7:
              if (xsave)
                mc6800_emitOpWithAcc ("tst", reg, MODE_INH, "");
              mc6800_pullAccs (pushedaccs);
              mc6800_genIfxJump (ifx, "n");
              break;

            default:
              mc6800_emitOpWithAcc ("bit", reg, MODE_IMM, "#0x%02x", bitmask);
              mc6800_pullAccs (pushedaccs);
              mc6800_genIfxJump (ifx, "a");
              break;
            }
        }
    }
  else
    {
      mc6800_aopOp (IC_RESULT (ic), ic, true);
      asmop *result = AOP (IC_RESULT (ic));
      asmop *xsave = NULL;
      if (left->type == AOP_SOF || result->type == AOP_SOF)
        xsave = saveXIfSurv (ic);
      if (IS_AOP_X (left) && xsave)
        left = xsave;

      reg_info *reg = mc6800_chooseResultAcc (ic);
      if (result->type != AOP_REG && left->type == AOP_REG && !IS_AOP_X (left)
          && mc6800_regDead (left->aopu.aop_reg[offset]->rIdx, ic))
        reg = left->aopu.aop_reg[offset];
      int pushedaccs = mc6800_pushLiveAccs (ic, reg->mask);

      mc6800_setupXForAop (left);
      mc6800_loadRegFromAop (reg, left, offset);

      switch (bit)
        {
        case 0:
        case 1:
        case 2:
        case 3:
          for (int i = 0; i < bit; i++)
            mc6800_emitOpWithAcc ("lsr", reg, MODE_INH, "");
          mc6800_emitOpWithAcc ("and", reg, MODE_IMM, "#0x01");
          break;

        case 4:
        case 5:
          {
            symbol *done = mc6800_newTempLabel ();
            mc6800_emitOpWithAcc ("and", reg, MODE_IMM, "#0x%02x", bitmask);
            mc6800_emitBranch ("beq", done);
            mc6800_emitOpWithAcc ("lda", reg, MODE_IMM, "#0x01");
            mc6800_emitLabel (done);
          }
          break;

        case 6:
        case 7:
          for (int i = 0; i < 9 - bit; i++)
            mc6800_emitOpWithAcc ("rol", reg, MODE_INH, "");
          mc6800_emitOpWithAcc ("and", reg, MODE_IMM, "#0x01");
          break;
        }

      if (IS_AOP_X (left) && result->type == AOP_SOF)
        mc6800_reg_x->isFree = true;
      mc6800_setupXForAop (result);
      mc6800_storeRegToAop (reg, result, 0);
      if (xsave)
        restoreX (xsave);
      mc6800_pullAccs (pushedaccs);
      mc6800_freeAsmop (IC_RESULT (ic), NULL);
    }

  mc6800_freeAsmop (IC_LEFT (ic), NULL);
}

/*-----------------------------------------------------------------*/
/* genGetByte - generates code get a single byte                   */
/*-----------------------------------------------------------------*/
static void
genGetByte (iCode *ic, iCode *ifx)
{
  D (emitcode (";", "genGetByte"));

  mc6800_aopOp (IC_LEFT (ic), ic, false);
  asmop *left = AOP (IC_LEFT (ic));
  int offset = (int) operandLitValueUll (IC_RIGHT (ic)) / 8;

  if (ifx)
    {
      if (left->type == AOP_LIT)
        {
          symbol *target = byteOfVal (left->aopu.aop_lit, offset) ? IC_TRUE (ifx) : IC_FALSE (ifx);
          if (target)
            mc6800_emitBranch ("jmp", target);
          ifx->generated = 1;
        }
      else if (IS_AOP_D (left))
        {
          mc6800_emitOpWithAcc ("tst", left->aopu.aop_reg[offset], MODE_INH, "");
          mc6800_genIfxJump (ifx, "a");
        }
      else
        {
          asmop *xsave = left->type == AOP_SOF ? saveXIfSurv (ic) : NULL;
          reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_D);
          int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
          mc6800_setupXForAop (left);
          mc6800_loadRegFromAop (acc, left, offset);
          if (xsave)
            {
              restoreX (xsave);
              mc6800_emitOpWithAcc ("tst", acc, MODE_INH, "");
            }
          mc6800_pullAccs (pushedaccs);
          mc6800_genIfxJump (ifx, "a");
        }
    }
  else
    {
      mc6800_aopOp (IC_RESULT (ic), ic, true);
      asmop *result = AOP (IC_RESULT (ic));
      asmop *xsave = NULL;
      if (left->type == AOP_SOF || result->type == AOP_SOF)
        xsave = saveXIfSurv (ic);
      if (IS_AOP_X (left) && xsave)
        left = xsave;

      if (IS_AOP_A (result) || IS_AOP_B (result))
        {
          mc6800_setupXForAop (left);
          mc6800_loadRegFromAop (result->aopu.aop_reg[0], left, offset);
        }
      else if (IS_AOP_D (left))
        {
          mc6800_setupXForAop (result);
          mc6800_storeRegToAop (left->aopu.aop_reg[offset], result, 0);
        }
      else
        {
          reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_D);
          int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
          mc6800_setupXForAop (left);
          mc6800_loadRegFromAop (acc, left, offset);
          if (IS_AOP_X (left) && result->type == AOP_SOF)
            mc6800_reg_x->isFree = true;
          mc6800_setupXForAop (result);
          mc6800_storeRegToAop (acc, result, 0);
          mc6800_pullAccs (pushedaccs);
        }

      if (xsave)
        restoreX (xsave);
      mc6800_freeAsmop (IC_RESULT (ic), NULL);
    }

  mc6800_freeAsmop (IC_LEFT (ic), NULL);
}

/*-----------------------------------------------------------------*/
/* genGetWord - generates code get two bytes                       */
/*-----------------------------------------------------------------*/
static void
genGetWord (iCode *ic, iCode *ifx)
{
  D (emitcode (";", "genGetWord"));

  mc6800_aopOp (IC_LEFT (ic), ic, false);
  asmop *left = AOP (IC_LEFT (ic));
  int offset = (int) operandLitValueUll (IC_RIGHT (ic)) / 8;

  if (ifx)
    {
      if (left->type == AOP_LIT)
        {
          symbol *target = (byteOfVal (left->aopu.aop_lit, offset) || byteOfVal (left->aopu.aop_lit, offset + 1))
                           ? IC_TRUE (ifx) : IC_FALSE (ifx);
          if (target)
            mc6800_emitBranch ("jmp", target);
          ifx->generated = 1;
          mc6800_freeAsmop (IC_LEFT (ic), NULL);
          return;
        }
      if (mc6800_regDead (X_IDX, ic))
        {
          mc6800_setupXForAop (left);
          mc6800_loadRegFromAop (mc6800_reg_x, left, offset);
          mc6800_reg_x->isFree = true;
        }
      else
        {
          asmop *xsave = left->type == AOP_SOF ? saveXIfSurv (ic) : NULL;
          reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_D);
          int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
          mc6800_setupXForAop (left);
          mc6800_loadRegFromAop (acc, left, offset + 1);
          mc6800_accopWithAop ("ora", acc, left, offset);
          if (xsave)
            {
              restoreX (xsave);
              mc6800_emitOpWithAcc ("tst", acc, MODE_INH, "");
            }
          mc6800_pullAccs (pushedaccs);
        }
      mc6800_genIfxJump (ifx, "a");
    }
  else
    {
      mc6800_aopOp (IC_RESULT (ic), ic, true);
      asmop *result = AOP (IC_RESULT (ic));
      asmop *xsave = NULL;
      if (!IS_AOP_X (result) && (left->type == AOP_SOF || result->type == AOP_SOF))
        xsave = saveXIfSurv (ic);

      if (IS_AOP_X (result) || IS_AOP_D (result))
        {
          mc6800_setupXForAop (left);
          mc6800_loadRegFromAop (IS_AOP_X (result) ? mc6800_reg_x : mc6800_reg_d, left, offset);
        }
      else if ((result->type == AOP_DIR || result->type == AOP_EXT) && mc6800_regDead (X_IDX, ic))
        {
          mc6800_setupXForAop (left);
          mc6800_loadRegFromAop (mc6800_reg_x, left, offset);
          mc6800_storeRegToAop (mc6800_reg_x, result, 0);
          mc6800_reg_x->isFree = true;
        }
      else
        {
          reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_D);
          int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
          struct xbases xbases;
          mc6800_setupXBases (&xbases, left, NULL, result);
          for (int i = 1; i >= 0; i--)
            {
              mc6800_switchXToAop (&xbases, left);
              mc6800_loadRegFromAop (acc, left, offset + i);
              mc6800_switchXToAop (&xbases, result);
              mc6800_storeRegToAop (acc, result, i);
            }
          mc6800_freeXBases (&xbases);
          mc6800_pullAccs (pushedaccs);
        }

      if (xsave)
        restoreX (xsave);
      mc6800_freeAsmop (IC_RESULT (ic), NULL);
    }

  mc6800_freeAsmop (IC_LEFT (ic), NULL);
}

/*-----------------------------------------------------------------*/
/* genRot1 - generates code for rotation of 8-bit values           */
/*-----------------------------------------------------------------*/
static void
genRot1 (iCode *ic)
{
  mc6800_aopOp (IC_LEFT (ic), ic, false);
  mc6800_aopOp (IC_RESULT (ic), ic, true);
  asmop *left = AOP (IC_LEFT (ic));
  asmop *result = AOP (IC_RESULT (ic));
  unsigned int shCount = operandLitValueUll (IC_RIGHT (ic)) % 8;
  asmop *xsave = NULL;
  reg_info *acc;

  if (result->type == AOP_REG)
    acc = result->aopu.aop_reg[0];
  else if (left->type == AOP_REG && mc6800_regDead (left->aopu.aop_reg[0]->rIdx, ic))
    acc = left->aopu.aop_reg[0];
  else
    acc = mc6800_chooseAcc (ic, MC6800MASK_D & ~left->regmask);
  int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);

  if (left->type == AOP_SOF || result->type == AOP_SOF)
    xsave = saveXIfSurv (ic);

  if (left->type == AOP_LIT)
    {
      unsigned int val = byteOfVal (left->aopu.aop_lit, 0);
      mc6800_setupXForAop (result);
      mc6800_storeConstToAop (((val << shCount) | (val >> (8 - shCount))) & 0xff, result, 0, acc);

      if (xsave)
        restoreX (xsave);
      mc6800_pullAccs (pushedaccs);
      mc6800_freeAsmop (IC_LEFT (ic), NULL);
      mc6800_freeAsmop (IC_RESULT (ic), NULL);
      return;
    }

  if (shCount <= ((optimize.codeSize && !optimize.codeSpeed) ? 4 : 5))
    {
      if (shCount == 1
          && (result->type == AOP_DIR || result->type == AOP_EXT || result->type == AOP_SOF)
          && mc6800_sameRegs (left, result)
          && !IS_VOLATILE (operandType (IC_LEFT (ic)))
          && !IS_VOLATILE (operandType (IC_RESULT (ic))))
        {
          mc6800_setupXForAop (result);
          mc6800_loadRegFromAop (acc, result, 0);
          mc6800_emitOpWithAcc ("asl", acc, MODE_INH, "");
          mc6800_rmwWithAop ("rol", result, 0);
        }
      else
        {
          mc6800_setupXForAop (left);
          mc6800_loadRegFromAop (acc, left, 0);
          while (shCount--)
            {
              mc6800_emitOpWithAcc ("asl", acc, MODE_INH, "");
              mc6800_emitOpWithAcc ("adc", acc, MODE_IMM, "#0x00");
            }
          mc6800_setupXForAop (result);
          mc6800_storeRegToAop (acc, result, 0);
        }
    }
  else
    {
      if (shCount == 7
          && (result->type == AOP_DIR || result->type == AOP_EXT || result->type == AOP_SOF)
          && mc6800_sameRegs (left, result)
          && !IS_VOLATILE (operandType (IC_LEFT (ic)))
          && !IS_VOLATILE (operandType (IC_RESULT (ic))))
        {
          mc6800_setupXForAop (result);
          mc6800_loadRegFromAop (acc, result, 0);
          mc6800_emitOpWithAcc ("lsr", acc, MODE_INH, "");
          mc6800_rmwWithAop ("ror", result, 0);
        }
      else
        {
          mc6800_setupXForAop (left);
          mc6800_loadRegFromAop (acc, left, 0);
          if (optimize.codeSize && !optimize.codeSpeed)
            {
              for (shCount = 8 - shCount; shCount; shCount--)
                {
                  mc6800_emitOpWithAcc ("psh", acc, MODE_INH, "");
                  mc6800_emitOpWithAcc ("lsr", acc, MODE_INH, "");
                  mc6800_emitOpWithAcc ("pul", acc, MODE_INH, "");
                  mc6800_emitOpWithAcc ("ror", acc, MODE_INH, "");
                }
            }
          else
            {
              for (shCount = 8 - shCount; shCount; shCount--)
                {
                  symbol *tlbl = mc6800_newTempLabel ();
                  mc6800_emitOpWithAcc ("lsr", acc, MODE_INH, "");
                  mc6800_emitBranch ("bcc", tlbl);
                  mc6800_emitOpWithAcc ("ora", acc, MODE_IMM, "#0x80");
                  mc6800_emitLabel (tlbl);
                }
            }
          mc6800_setupXForAop (result);
          mc6800_storeRegToAop (acc, result, 0);
        }
    }

  if (xsave)
    restoreX (xsave);
  mc6800_pullAccs (pushedaccs);
  mc6800_freeAsmop (IC_LEFT (ic), NULL);
  mc6800_freeAsmop (IC_RESULT (ic), NULL);
}

/*-----------------------------------------------------------------*/
/* genRot - generates code for rotation                            */
/*-----------------------------------------------------------------*/
static void
genRot (iCode *ic)
{
  unsigned int lbits = bitsForType (operandType (IC_LEFT (ic)));
  wassert (IS_OP_LITERAL (IC_RIGHT (ic)));
  wassert (!(lbits % 8));
  if (lbits == 8)
    genRot1 (ic);
  else if (lbits == 16)
    genRot2 (ic);
  else
    genRotMANY (ic);
}

static bool
stackBasedOffset (operand * opOffset)
{
  if (!opOffset || !IS_ITEMP (opOffset) || !OP_SYMBOL (opOffset)->remat)
    return false;
  return aopForRemat (OP_SYMBOL (opOffset))->type == AOP_STL;
}

/*-----------------------------------------------------------------*/
/* Return the byte offset of a pointer load or store.            */
/*-----------------------------------------------------------------*/
int
mc6800_decodePointerOffset (const operand *opOffset)
{
  if (!opOffset)
    return 0;

  wassertl (IS_OP_LITERAL (opOffset), "Pointer get/set with non-literal offset");
  return (int) operandLitValue (opOffset);
}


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
  asmop *src = aopDerefAop (AOP (left), mc6800_decodePointerOffset (right));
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
  asmop *src = aopDerefAop (AOP (left), mc6800_decodePointerOffset (right));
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
static void
genPointerGet (iCode *ic, iCode *ifx)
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

  asmop *dst = aopDerefAop (AOP (result), mc6800_decodePointerOffset (left));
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
      const char *tmp = allocTemp ();
      mc6800_emitOpWithAcc ("and", acc, MODE_IMM, "#0x%02x", mask);
      mc6800_emitOpWithAcc ("sta", acc, MODE_DIR, "*%s", tmp);
      mc6800_loadRegFromAop (acc, dst, 0);
      mc6800_emitOpWithAcc ("and", acc, MODE_IMM, "#0x%02x", (~mask) & 0xff);
      mc6800_emitOpWithAcc ("ora", acc, MODE_DIR, "*%s", tmp);
      freeTemp (tmp);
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
          const char *tmp = allocTemp ();
          mc6800_emitOpWithAcc ("and", acc, MODE_IMM, "#0x%02x", mask);
          mc6800_emitOpWithAcc ("sta", acc, MODE_DIR, "*%s", tmp);
          mc6800_loadRegFromAop (acc, dst, 0);
          mc6800_emitOpWithAcc ("and", acc, MODE_IMM, "#0x%02x", (~mask) & 0xff);
          mc6800_emitOpWithAcc ("ora", acc, MODE_DIR, "*%s", tmp);
          freeTemp (tmp);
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
      const char *tmp = allocTemp ();
      mc6800_emitOpWithAcc ("and", acc, MODE_IMM, "#0x%02x", mask);
      mc6800_emitOpWithAcc ("sta", acc, MODE_DIR, "*%s", tmp);
      mc6800_loadRegFromAop (acc, dst, 0);
      mc6800_emitOpWithAcc ("and", acc, MODE_IMM, "#0x%02x", (~mask) & 0xff);
      mc6800_emitOpWithAcc ("ora", acc, MODE_DIR, "*%s", tmp);
      freeTemp (tmp);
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
      const char *tmp = allocTemp ();
      mc6800_emitOpWithAcc ("and", acc, MODE_IMM, "#0x%02x", mask);
      mc6800_emitOpWithAcc ("sta", acc, MODE_DIR, "*%s", tmp);
      mc6800_loadRegFromAop (acc, dst, 0);
      mc6800_emitOpWithAcc ("and", acc, MODE_IMM, "#0x%02x", (~mask) & 0xff);
      mc6800_emitOpWithAcc ("ora", acc, MODE_DIR, "*%s", tmp);
      freeTemp (tmp);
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
          const char *tmp = allocTemp ();
          mc6800_emitOpWithAcc ("and", acc, MODE_IMM, "#0x%02x", mask);
          mc6800_emitOpWithAcc ("sta", acc, MODE_DIR, "*%s", tmp);
          mc6800_loadRegFromAop (acc, dst, 0);
          mc6800_emitOpWithAcc ("and", acc, MODE_IMM, "#0x%02x", (~mask) & 0xff);
          mc6800_emitOpWithAcc ("ora", acc, MODE_DIR, "*%s", tmp);
          freeTemp (tmp);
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
      const char *tmp = allocTemp ();
      mc6800_emitOpWithAcc ("and", acc, MODE_IMM, "#0x%02x", mask);
      mc6800_emitOpWithAcc ("sta", acc, MODE_DIR, "*%s", tmp);
      mc6800_loadRegFromAop (acc, dst, 0);
      mc6800_emitOpWithAcc ("and", acc, MODE_IMM, "#0x%02x", (~mask) & 0xff);
      mc6800_emitOpWithAcc ("ora", acc, MODE_DIR, "*%s", tmp);
      freeTemp (tmp);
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
      const char *tmp = allocTemp ();
      mc6800_emitOpWithAcc ("and", acc, MODE_IMM, "#0x%02x", mask);
      mc6800_emitOpWithAcc ("sta", acc, MODE_DIR, "*%s", tmp);
      mc6800_loadRegFromAop (acc, dst, dst->size - bytes - 1);
      mc6800_emitOpWithAcc ("and", acc, MODE_IMM, "#0x%02x", (~mask) & 0xff);
      mc6800_emitOpWithAcc ("ora", acc, MODE_DIR, "*%s", tmp);
      freeTemp (tmp);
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

  asmop *dst = aopDerefAop (AOP (result), mc6800_decodePointerOffset (left));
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
          emitOp_o ("clr", dst, 0);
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
          emitOp_o ("clr", dst, 1);
          emitOp_o ("clr", dst, 0);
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
          emitOp_o ("clr", dst, 1);
        }
      else
        {
          mc6800_storeConstToAop (high, dst, 1, acc);
        }
      if (!low)
        {
          emitOp_o ("clr", dst, 0);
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
      makeAopFromStl (dst, right, acc);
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
              emitOp_o ("clr", dst, offset);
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
              emitOp_o ("clr", dst, offset);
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

  asmop *dst = aopDerefAop (AOP (result), mc6800_decodePointerOffset (left));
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

  asmop *dst = aopDerefAop (AOP (result), mc6800_decodePointerOffset (left));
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
static void
genPointerSet (iCode *ic)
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

// Jump if condition is true or false.
static void
genIfx (iCode *ic)
{
  operand *cond = IC_COND (ic);
  symbol *if_thru = mc6800_newTempLabel ();
  symbol *if_true;
  symbol *xPointer;
  asmop *xsave = NULL;

  D (emitcode (";     genIfx", ""));

  if (IC_TRUE (ic))
    if_true = mc6800_newTempLabel ();
  else
    if_true = if_thru;

  mc6800_aopOp (cond, ic, false);
  asmop *aop = AOP (cond);
  if (aop->type == AOP_SOF)
    xsave = saveXIfSurv (ic);

  // Constant or stack address.
  if (aop->type == AOP_LIT || aop->type == AOP_STL)
    {
      if (aop->type == AOP_STL || ullFromVal (aop->aopu.aop_lit))
        {
          if (IC_TRUE (ic))
            mc6800_emitBranch ("jmp", IC_TRUE (ic));
        }
      else if (IC_FALSE (ic))
        mc6800_emitBranch ("jmp", IC_FALSE (ic));
      goto release;
    }

  // A or B
  if (IS_AOP_A (aop) || IS_AOP_B (aop))
    mc6800_emitOpWithAcc ("tst", aop->aopu.aop_reg[0], MODE_INH, "");
  else if (IS_AOP_D (aop))
    {
      if (mc6800_regDead (A_IDX, ic))
        {
          // A + B == 256 leaves A = 0 and C = 1.
          mc6800_emitOp ("aba", MODE_INH, "");
          mc6800_emitOp ("adca", MODE_IMM, "#0");
        }
      else
        {
          mc6800_emitOp ("tstb", MODE_INH, "");
          mc6800_emitBranch ("bne", if_true);
          mc6800_emitOp ("tsta", MODE_INH, "");
        }
    }
  else if (IS_AOP_X (aop))
    mc6800_emitOp ("cpx", MODE_IMM, "#0");
  else if (aop->type == AOP_REG)
    werror (E_INTERNAL_ERROR, __FILE__, __LINE__, "Bad rIdx in genIfx");
  // One byte, both accumulators live.
  else if (aop->size == 1 && !mc6800_regDead (A_IDX, ic) && !mc6800_regDead (B_IDX, ic))
    {
      mc6800_setupXForAop (aop);
      mc6800_rmwWithAop ("tst", aop, 0);
    }
  // Words, low word first. Each LDX destroys the stack base.
  else if (mc6800_regDead (X_IDX, ic) && !IS_FLOAT (operandType (cond)) &&
           (aop->size == 2 || (aop->size % 2 == 0 &&
            !(aop->type == AOP_SOF && mc6800_far_frame))))
    {
      for (int offset = 0; offset < aop->size; offset += 2)
        {
          mc6800_setupXForAop (aop);
          mc6800_loadRegFromAop (mc6800_reg_x, aop, offset);
          mc6800_reg_x->isFree = true;
          if (offset + 2 < aop->size)
            mc6800_emitBranch ("bne", if_true);
        }
    }
  // Bytes. Ignore the sign of floating-point zero.
  else
    {
      int offset = aop->size - 1;
      reg_info *reg = mc6800_chooseAcc (ic, MC6800MASK_D);

      mc6800_setupXForAop (aop);
      int pushedaccs = mc6800_pushLiveAccs (ic, reg->mask);
      mc6800_loadRegFromAop (reg, aop, offset--);
      if (IS_FLOAT (operandType (cond)))
        mc6800_emitOpWithAcc ("and", reg, MODE_IMM, "#0x7F");
      while (offset >= 0)
        mc6800_accopWithAop ("ora", reg, aop, offset--);
      if (xsave)
        {
          restoreX (xsave);
          mc6800_emitOpWithAcc ("tst", reg, MODE_INH, "");
          xsave = NULL;
        }
      mc6800_pullAccs (pushedaccs);
    }

  // Z is set if the condition is zero.
  xPointer = _G.xPointer;
  if (IC_TRUE (ic))
    {
      mc6800_emitBranch ("beq", if_thru);
      mc6800_emitLabel (if_true);
      if (xsave)
        mc6800_loadRegFromAop (mc6800_reg_x, xsave, 0);
      mc6800_emitBranch ("jmp", IC_TRUE (ic));
    }
  else
    {
      mc6800_emitBranch ("bne", if_thru);
      if (xsave)
        mc6800_loadRegFromAop (mc6800_reg_x, xsave, 0);
      mc6800_emitBranch ("jmp", IC_FALSE (ic));
    }
  mc6800_emitLabel (if_thru);
  if (xsave)
    restoreX (xsave);
  _G.xPointer = xPointer;

release:
  mc6800_freeAsmop (cond, NULL);
  ic->generated = 1;
}

/*-----------------------------------------------------------------*/
/* genAddrOf - generates code for address of                       */
/*-----------------------------------------------------------------*/
static void
genAddrOf (iCode *ic)
{
  symbol *sym = OP_SYMBOL (IC_LEFT (ic));

  D (emitcode (";     genAddrOf", ""));

  mc6800_aopOp (IC_RESULT (ic), ic, false);
  asmop *aopr = AOP (IC_RESULT (ic));

  wassert (aopr->size == 2);
  if (aopr->type == AOP_DUMMY)
    {
      mc6800_freeAsmop (IC_RESULT (ic), NULL);
      return;
    }

  if (!sym->onStack)
    {
      asmop *immd = newAsmop (AOP_IMMD);
      immd->aopu.aop_immd = sym->rname;
      immd->size = 2;

      if (IS_AOP_X (aopr))
        mc6800_loadRegFromAop (mc6800_reg_x, immd, 0);
      else if (IS_AOP_D (aopr))
        mc6800_loadRegFromAop (mc6800_reg_d, immd, 0);
      else if ((aopr->type == AOP_DIR || aopr->type == AOP_EXT) && mc6800_reg_x->isFree)
        {
          mc6800_loadRegFromAop (mc6800_reg_x, immd, 0);
          mc6800_storeRegToAop (mc6800_reg_x, aopr, 0);
          mc6800_reg_x->isFree = true;
        }
      else
        {
          asmop *xsave = aopr->type == AOP_SOF ? saveXIfSurv (ic) : NULL;
          reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_D);
          int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);

          mc6800_setupXForAop (aopr);
          mc6800_loadRegFromAop (acc, immd, 0);
          mc6800_storeRegToAop (acc, aopr, 0);
          mc6800_loadRegFromAop (acc, immd, 1);
          mc6800_storeRegToAop (acc, aopr, 1);

          mc6800_pullAccs (pushedaccs);
          if (xsave)
            restoreX (xsave);
        }
      mc6800_freeAsmop (IC_RESULT (ic), NULL);
      return;
    }

  asmop *stl = newAsmop (AOP_STL);
  stl->aopu.aop_stk = sym->stack + (sym->stack > 0 ? _G.param_offset : 0);
  stl->size = 2;
  int k = mc6800_stackOffset () + stl->aopu.aop_stk;

  if (IS_AOP_X (aopr))
    mc6800_loadXFromStl (ic, stl);
  else if (IS_AOP_D (aopr))
    mc6800_loadRegFromAop (mc6800_reg_d, stl, 0);
  else if ((aopr->type == AOP_DIR || aopr->type == AOP_EXT) && mc6800_reg_x->isFree
           && k >= 0 && k + !_G.xIsStackTop <= 4)
    {
      // TSX + INX <= 16 cycles.
      loadXFromStlWithInx (stl);
      mc6800_storeRegToAop (mc6800_reg_x, aopr, 0);
      mc6800_reg_x->isFree = true;
    }
  else
    {
      asmop *xsave = aopr->type == AOP_SOF ? saveXIfSurv (ic) : NULL;
      reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_D);
      int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);

      mc6800_setupXForAop (aopr);
      makeAopFromStl (aopr, stl, acc);

      mc6800_pullAccs (pushedaccs);
      if (xsave)
        restoreX (xsave);
    }

  mc6800_freeAsmop (IC_RESULT (ic), NULL);
}

static void
loadXFromByte (asmop *right, bool signExtend, sym_link *fixType, const iCode *ic)
{
  const char *tmp = allocTemp ();
  reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_D);
  int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);

  mc6800_setupXForAop (right);
  mc6800_loadRegFromAop (acc, right, 0);
  mc6800_emitOpWithAcc ("sta", acc, MODE_DIR, "*%s+1", tmp);
  if (signExtend)
    {
      mc6800_emitOpWithAcc ("rol", acc, MODE_INH, "");
      mc6800_emitOpWithAcc ("lda", acc, MODE_IMM, "#0x00");
      mc6800_emitOpWithAcc ("sbc", acc, MODE_IMM, "#0x00");
      if (fixType)
        fixTopByte (acc, fixType);
      mc6800_emitOpWithAcc ("sta", acc, MODE_DIR, "*%s", tmp);
    }
  else
    mc6800_emitOp ("clr", MODE_EXT, "%s", tmp);
  mc6800_pullAccs (pushedaccs);
  mc6800_emitOp ("ldx", MODE_DIR, "*%s", tmp);
  freeTemp (tmp);
  mc6800_reg_x->aop = NULL;
}

void
mc6800_genAssignValue (asmop *dst, asmop *right, const iCode *ic)
{
  int size = dst->size;
  asmop *xsave = NULL;
  reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_D);
  int pushedaccs = 0;

  if (IS_AOP_X (right) && dst->type == AOP_SOF)
    {
      xsave = mc6800_allocTempAop (2);
      mc6800_storeRegToAop (mc6800_reg_x, xsave, 0);
      mc6800_reg_x->isFree = true;
      right = xsave;
    }
  else if (!IS_AOP_X (dst) && (right->type == AOP_SOF || dst->type == AOP_SOF))
    xsave = saveXIfSurv (ic);

  if (dst->type == AOP_REG)
    {
      if (IS_AOP_X (dst) && right->type == AOP_STL)
        mc6800_loadXFromStl (ic, right);
      else
        {
          mc6800_setupXForAop (right);
          mc6800_loadRegFromAop (IS_AOP_X (dst) ? mc6800_reg_x :
                                size == 2 ? mc6800_reg_d : dst->aopu.aop_reg[0], right, 0);
        }
    }
  else if (right->type == AOP_REG)
    {
      mc6800_setupXForAop (dst);
      mc6800_storeRegToAop (IS_AOP_X (right) ? mc6800_reg_x :
                           size == 2 ? mc6800_reg_d : right->aopu.aop_reg[0], dst, 0);
    }
  else if (right->type == AOP_STL)
    {
      pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
      mc6800_setupXForAop (dst);
      makeAopFromStl (dst, right, acc);
    }
  else if (size == 2 && (dst->type == AOP_DIR || dst->type == AOP_EXT)
           && mc6800_reg_x->isFree)
    {
      mc6800_setupXForAop (right);
      mc6800_loadRegFromAop (mc6800_reg_x, right, 0);
      mc6800_storeRegToAop (mc6800_reg_x, dst, 0);
      mc6800_reg_x->isFree = true;
    }
  else if (right->type == AOP_LIT)
    {
      if (!mc6800_aopIsLitVal (right, 0, size, 0))
        pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
      mc6800_setupXForAop (dst);
      for (int offset = size - 1; offset >= 0; offset--)
        {
          int c = byteOfVal (right->aopu.aop_lit, offset);
          if (!c)
            mc6800_storeConstToAop (0, dst, offset, acc);
          else if (size == 2 && !offset && c == byteOfVal (right->aopu.aop_lit, 1))
            mc6800_storeRegToAop (acc, dst, offset);
          else
            mc6800_storeConstToAop (c, dst, offset, acc);
        }
    }
  else if (size == 2 && mc6800_far_frame && right->type == AOP_SOF && dst->type == AOP_SOF)
    {
      // Avoid repeated X base changes.
      pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_D);
      mc6800_setupXForAop (right);
      mc6800_loadRegFromAop (mc6800_reg_d, right, 0);
      mc6800_setupXForAop (dst);
      mc6800_storeRegToAop (mc6800_reg_d, dst, 0);
    }
  else
    {
      struct xbases xbases;

      pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
      mc6800_setupXBases (&xbases, right, NULL, dst);
      for (int offset = 0; offset < size; offset++)
        {
          mc6800_switchXToAop (&xbases, right);
          mc6800_loadRegFromAop (acc, right, offset);
          mc6800_switchXToAop (&xbases, dst);
          mc6800_storeRegToAop (acc, dst, offset);
        }
      mc6800_freeXBases (&xbases);
    }

  mc6800_pullAccs (pushedaccs);
  if (xsave)
    {
      if (!mc6800_regDead (X_IDX, ic))
        restoreX (xsave);
      else
        mc6800_freeTempAop (xsave);
    }
}

static void
genAssignVolatile (asmop *dst, asmop *right, const iCode *ic)
{
  int size = dst->size;
  asmop *xsave = NULL;
  reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_D);
  int pushedaccs = 0;

  if (IS_AOP_X (right) && dst->type == AOP_SOF)
    {
      xsave = mc6800_allocTempAop (2);
      mc6800_storeRegToAop (mc6800_reg_x, xsave, 0);
      mc6800_reg_x->isFree = true;
      right = xsave;
    }
  else if (!IS_AOP_X (dst) && (right->type == AOP_SOF || dst->type == AOP_SOF))
    xsave = saveXIfSurv (ic);

  if (dst->type == AOP_REG)
    {
      if (IS_AOP_X (dst) && right->type == AOP_STL)
        mc6800_loadXFromStl (ic, right);
      else
        {
          mc6800_setupXForAop (right);
          if (IS_AOP_X (dst))
            mc6800_loadRegFromAop (mc6800_reg_x, right, 0);
          else if (size == 2 && (IS_AOP_X (right) || right->type == AOP_STL))
            mc6800_loadRegFromAop (mc6800_reg_d, right, 0);
          else
            for (int offset = size - 1; offset >= 0; offset--)
              mc6800_loadRegFromAop (dst->aopu.aop_reg[offset], right, offset);
        }
    }
  else if (right->type == AOP_REG)
    {
      mc6800_setupXForAop (dst);
      if (IS_AOP_X (right))
        mc6800_storeRegToAop (mc6800_reg_x, dst, 0);
      else
        for (int offset = size - 1; offset >= 0; offset--)
          mc6800_storeRegToAop (right->aopu.aop_reg[offset], dst, offset);
    }
  else if (size == 2 && (dst->type == AOP_DIR || dst->type == AOP_EXT)
           && right->type != AOP_STL && mc6800_reg_x->isFree)
    {
      mc6800_setupXForAop (right);
      mc6800_loadRegFromAop (mc6800_reg_x, right, 0);
      mc6800_storeRegToAop (mc6800_reg_x, dst, 0);
      mc6800_reg_x->isFree = true;
    }
  else if (right->type == AOP_LIT)
    {
      pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
      mc6800_setupXForAop (dst);
      for (int offset = size - 1; offset >= 0; offset--)
        {
          int c = byteOfVal (right->aopu.aop_lit, offset);
          if (offset == size - 1 || c != byteOfVal (right->aopu.aop_lit, offset + 1))
            mc6800_loadRegFromConst (acc, c);
          mc6800_storeRegToAop (acc, dst, offset);
        }
    }
  else
    {
      // Read all bytes before writing, high byte first.
      pushedaccs = mc6800_pushLiveAccs (ic, size == 2 ? MC6800MASK_D : acc->mask);
      mc6800_setupXForAop (right);
      if (size == 2)
        {
          if (right->type == AOP_STL)
            mc6800_loadRegFromAop (mc6800_reg_d, right, 0);
          else
            {
              mc6800_loadRegFromAop (mc6800_reg_a, right, 1);
              mc6800_loadRegFromAop (mc6800_reg_b, right, 0);
            }
        }
      else
        mc6800_loadRegFromAop (acc, right, 0);
      mc6800_setupXForAop (dst);
      if (size == 2)
        {
          mc6800_storeRegToAop (mc6800_reg_a, dst, 1);
          mc6800_storeRegToAop (mc6800_reg_b, dst, 0);
        }
      else
        mc6800_storeRegToAop (acc, dst, 0);
    }

  mc6800_pullAccs (pushedaccs);
  if (xsave)
    {
      if (!mc6800_regDead (X_IDX, ic))
        restoreX (xsave);
      else
        mc6800_freeTempAop (xsave);
    }
}

void
mc6800_genAssignMANY (asmop *dst, asmop *right, const iCode *ic)
{
  asmop *xsave = NULL;
  reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_D);
  int pushedaccs = 0;
  struct xbases xbases;
  int offset;

  if (right->type == AOP_SOF || dst->type == AOP_SOF)
    xsave = saveXIfSurv (ic);

  if (right->type == AOP_LIT)
    {
      pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
      mc6800_setupXForAop (dst);
      for (offset = 0; offset < dst->size; offset++)
        mc6800_storeConstToAop (byteOfVal (right->aopu.aop_lit, offset), dst, offset, acc);
    }
  else if ((right->type == AOP_DIR || right->type == AOP_EXT)
           && (dst->type == AOP_DIR || dst->type == AOP_EXT)
           && mc6800_regDead (X_IDX, ic))
    {
      for (offset = 0; offset + 1 < dst->size; offset += 2)
        {
          mc6800_loadRegFromAop (mc6800_reg_x, right, offset);
          mc6800_storeRegToAop (mc6800_reg_x, dst, offset);
        }
      mc6800_reg_x->isFree = true;
      if (offset < dst->size)
        {
          pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
          mc6800_loadRegFromAop (acc, right, offset);
          mc6800_storeRegToAop (acc, dst, offset);
        }
    }
  else if (mc6800_regDead (D_IDX, ic))
    {
      mc6800_setupXBases (&xbases, right, NULL, dst);
      for (offset = 0; offset + 1 < dst->size; offset += 2)
        {
          mc6800_switchXToAop (&xbases, right);
          mc6800_loadRegFromAop (mc6800_reg_d, right, offset);
          mc6800_switchXToAop (&xbases, dst);
          mc6800_storeRegToAop (mc6800_reg_d, dst, offset);
        }
      if (offset < dst->size)
        {
          mc6800_switchXToAop (&xbases, right);
          mc6800_loadRegFromAop (acc, right, offset);
          mc6800_switchXToAop (&xbases, dst);
          mc6800_storeRegToAop (acc, dst, offset);
        }
      mc6800_freeXBases (&xbases);
    }
  else
    {
      pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
      mc6800_setupXBases (&xbases, right, NULL, dst);
      for (offset = 0; offset < dst->size; offset++)
        {
          mc6800_switchXToAop (&xbases, right);
          mc6800_loadRegFromAop (acc, right, offset);
          mc6800_switchXToAop (&xbases, dst);
          mc6800_storeRegToAop (acc, dst, offset);
        }
      mc6800_freeXBases (&xbases);
    }

  mc6800_pullAccs (pushedaccs);
  if (xsave)
    restoreX (xsave);
}

/*-----------------------------------------------------------------*/
/* genAssign - generate code for assignment                        */
/*-----------------------------------------------------------------*/
static void
genAssign (iCode * ic)
{
  operand *result, *right;

  D (emitcode (";     genAssign", ""));

  result = IC_RESULT (ic);
  right = IC_RIGHT (ic);

  mc6800_aopOp (right, ic, false);
  mc6800_aopOp (result, ic, true);

  wassert (AOP_TYPE (right) == AOP_LIT || AOP_SIZE (right) >= AOP_SIZE (result));

  if (IS_SYMOP (result) && AOP (result)->op)
  {
    const char *varname = OP_SYMBOL (result)->name;
    asmop *aop = AOP (result);
    int i;
    for (i = 0; i < aop->size; i++)
      {
        if (aop->type == AOP_REG)
          D (emitcode ("", "; %s[%d] -> reg %s", varname, i, aop->aopu.aop_reg[i]->name));
        else if (aop->type == AOP_DIR || aop->type == AOP_EXT)
          D (emitcode ("", "; %s[%d] -> mem %s+%d", varname, i, aop->aopu.aop_dir, i));
        else if (aop->type == AOP_SOF)
          D (emitcode ("", "; %s[%d] -> stack %d", varname, i, aop->aopu.aop_stk + i));
      }
  }

  /* I/O ports > 2 bytes: rare
     Large copies need more TEMP slots
     Current volatile limit: 2 bytes */
  bool volatiled = AOP_SIZE (result) <= 2 &&
    ((IS_TRUE_SYMOP (right) && IS_VOLATILE (operandType (right)) && AOP_SIZE (right) <= 2)
     || (IS_TRUE_SYMOP (result) && IS_VOLATILE (operandType (result))));

  wassert (AOP_SIZE (result) != 1 || !IS_AOP_X (AOP (right)));

  if (!volatiled && (operandsEqu (result, right) || mc6800_sameRegs (AOP (right), AOP (result))))
    goto release;

  if (AOP_SIZE (result) > 2)
    mc6800_genAssignMANY (AOP (result), AOP (right), ic);
  else if (volatiled)
    genAssignVolatile (AOP (result), AOP (right), ic);
  else
    mc6800_genAssignValue (AOP (result), AOP (right), ic);

release:
  mc6800_freeAsmop (right, NULL);
  mc6800_freeAsmop (result, NULL);
}

/*-----------------------------------------------------------------*/
/* genJumpTab - generates code for jump table                       */
/*-----------------------------------------------------------------*/
static void
genJumpTab (iCode * ic)
{
  D (emitcode (";     genJumpTab", ""));

  mc6800_aopOp (IC_JTCOND (ic), ic, false);

  asmop *cond = AOP (IC_JTCOND (ic));
  int n = elementsInSet (IC_JTLABELS (ic));
  bool xlive = !mc6800_regDead (X_IDX, ic);
  bool indexInAcc = IS_AOP_A (cond) || IS_AOP_B (cond) || IS_AOP_D (cond);
  reg_info *reg = indexInAcc ? cond->aopu.aop_reg[0] : mc6800_chooseAcc (ic, MC6800MASK_D);
  bool acclive = !mc6800_regDead (reg->rIdx, ic);

  // Sequential comparisons.
  if (n <= (xlive ? 6 : 5) && (indexInAcc || !acclive))
    {
      asmop *xsave = cond->type == AOP_SOF ? saveXIfSurv (ic) : NULL;

      mc6800_setupXForAop (cond);
      mc6800_loadRegFromAop (reg, cond, 0);
      if (xsave)
        restoreX (xsave);
      mc6800_freeAsmop (IC_JTCOND (ic), NULL);

      int index = 0;
      for (symbol *jtab = setFirstItem (IC_JTLABELS (ic)); jtab; jtab = setNextItem (IC_JTLABELS (ic)), index++)
        {
          if (index == n - 1)
            {
              mc6800_emitBranch ("jmp", jtab);
              break;
            }
          if (!index)
            mc6800_emitOpWithAcc ("tst", reg, MODE_INH, "");
          else if (acclive)
            mc6800_emitOpWithAcc ("cmp", reg, MODE_IMM, "#%d", index);
          else
            mc6800_emitOpWithAcc ("dec", reg, MODE_INH, "");

          symbol *tlbl = mc6800_newTempLabel ();
          mc6800_emitBranch ("bne", tlbl);
          mc6800_emitBranch ("jmp", jtab);
          mc6800_emitLabel (tlbl);
        }
      /* Skipped comparisons and jumps, assuming equally likely entries. */
      mc6800_addCycles (-6.0f * (n - 1) * (n - 1) / n);
      return;
    }

  symbol *jtablbl = mc6800_newTempLabel ();

  // Jump table, X dead.
  if (!xlive)
    {
      mc6800_setupXForAop (cond);
      int pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_D);
      mc6800_loadRegFromAop (mc6800_reg_b, cond, 0);
      mc6800_freeAsmop (IC_JTCOND (ic), NULL);

      mc6800_emitOp ("clra", MODE_INH, "");
      mc6800_emitOp ("aslb", MODE_INH, "");
      mc6800_emitOp ("rola", MODE_INH, "");
      mc6800_emitOp ("addb", MODE_IMM, "#<%05d$", labelKey2num (jtablbl->key));
      mc6800_emitOp ("adca", MODE_IMM, "#>%05d$", labelKey2num (jtablbl->key));
      asmop *tmpaop = mc6800_allocTempAop (2);
      mc6800_storeRegToAop (mc6800_reg_d, tmpaop, 0);
      mc6800_loadRegFromAop (mc6800_reg_x, tmpaop, 0);
      mc6800_freeTempAop (tmpaop);

      mc6800_emitOp ("ldx", MODE_IDX, "0,x");
      mc6800_pullAccs (pushedaccs);
      mc6800_emitOp ("jmp", MODE_IDX, "0,x");
    }
  else
    {
      // Jump table, X live.
      asmop *xsave = saveXIfSurv (ic);
      asmop *accsave = NULL;
      bool alivea = !mc6800_regDead (A_IDX, ic);
      bool aliveb = !mc6800_regDead (B_IDX, ic);
      if (alivea || aliveb)
        {
          accsave = mc6800_allocTempAop (2);
          if (alivea)
            mc6800_storeRegToAop (mc6800_reg_a, accsave, 1);
          if (aliveb)
            mc6800_storeRegToAop (mc6800_reg_b, accsave, 0);
        }

      mc6800_setupXForAop (cond);
      mc6800_loadRegFromAop (mc6800_reg_b, cond, 0);
      mc6800_freeAsmop (IC_JTCOND (ic), NULL);

      mc6800_emitOp ("clra", MODE_INH, "");
      mc6800_emitOp ("aslb", MODE_INH, "");
      mc6800_emitOp ("rola", MODE_INH, "");
      mc6800_emitOp ("addb", MODE_IMM, "#<%05d$", labelKey2num (jtablbl->key));
      mc6800_emitOp ("adca", MODE_IMM, "#>%05d$", labelKey2num (jtablbl->key));
      asmop *tmpaop = mc6800_allocTempAop (2);
      mc6800_storeRegToAop (mc6800_reg_d, tmpaop, 0);
      mc6800_loadRegFromAop (mc6800_reg_x, tmpaop, 0);
      mc6800_freeTempAop (tmpaop);

      // Push jump address for RTS.
      mc6800_emitOp ("ldaa", MODE_IDX, "0,x");
      mc6800_emitOp ("ldab", MODE_IDX, "1,x");
      mc6800_pushReg (mc6800_reg_b);
      mc6800_pushReg (mc6800_reg_a);

      if (accsave)
        {
          if (alivea)
            mc6800_loadRegFromAop (mc6800_reg_a, accsave, 1);
          if (aliveb)
            mc6800_loadRegFromAop (mc6800_reg_b, accsave, 0);
          mc6800_freeTempAop (accsave);
        }
      restoreX (xsave);
      mc6800_emitOp ("rts", MODE_INH, "");
      _G.stackPushes -= 2;
      updateCFA ();
    }

  mc6800_emitLabel (jtablbl);
  for (symbol *jtab = setFirstItem (IC_JTLABELS (ic)); jtab; jtab = setNextItem (IC_JTLABELS (ic)))
    {
      if (!regalloc_dry_run)
        emitcode (".dw", "%05d$", labelKey2num (jtab->key));
      regalloc_dry_run_cost_bytes += 2;
    }
}

static void
fixTopByte (reg_info *reg, sym_link *resulttype)
{
  int topbits = SPEC_BITINTWIDTH (resulttype) % 8;
  unsigned topbytemask = 0xff >> (8 - topbits);

  mc6800_emitOpWithAcc ("and", reg, MODE_IMM, "#0x%02x", topbytemask);
  if (!SPEC_USIGN (resulttype))
    {
      symbol *tlbl = mc6800_newTempLabel ();
      mc6800_emitOpWithAcc ("bit", reg, MODE_IMM, "#0x%02x", 1u << (topbits - 1));
      mc6800_emitBranch ("beq", tlbl);
      mc6800_emitOpWithAcc ("ora", reg, MODE_IMM, "#0x%02x", ~topbytemask & 0xff);
      mc6800_emitLabel (tlbl);
    }
}

static void
genCastBool (asmop *result, asmop *right, sym_link *righttype, const iCode *ic)
{
  reg_info *acc;
  asmop *xsave = NULL;
  int offset = right->size - 1;

  if (result->type == AOP_REG)
    acc = result->aopu.aop_reg[0];
  else if (IS_AOP_D (right))
    acc = mc6800_reg_a;
  else
    acc = mc6800_chooseAcc (ic, MC6800MASK_D & ~(right->type == AOP_REG ? right->aopu.aop_reg[0]->mask : 0));

  int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask | (IS_AOP_D (right) ? MC6800MASK_A : 0));

  if (right->type == AOP_SOF)
    xsave = saveXIfSurv (ic);
  mc6800_setupXForAop (right);

  if (IS_BOOL (righttype))
    mc6800_loadRegFromAop (acc, right, 0);
  else if (right->type == AOP_LIT)
    mc6800_loadRegFromConst (acc, !!ullFromVal (right->aopu.aop_lit));
  else if (right->type == AOP_STL)
    mc6800_loadRegFromConst (acc, 1);
  else if (IS_AOP_X (right))
    {
      symbol *tlbl = mc6800_newTempLabel ();

      mc6800_emitOpWithAcc ("clr", acc, MODE_INH, "");
      mc6800_emitOp ("cpx", MODE_IMM, "#0");
      mc6800_emitBranch ("beq", tlbl);
      mc6800_emitOpWithAcc ("inc", acc, MODE_INH, "");
      mc6800_emitLabel (tlbl);
    }
  else if (right->size == 1)
    {
      if (right->type != AOP_REG || (acc == mc6800_reg_a && IS_AOP_B (right)))
        {
          mc6800_loadRegFromConst (acc, 0);
          mc6800_accopWithAop ("cmp", acc, right, 0);
          mc6800_emitOpWithAcc ("rol", acc, MODE_INH, "");
        }
      else if (acc == right->aopu.aop_reg[0] || optimize.codeSize)
        {
          mc6800_loadRegFromAop (acc, right, 0);
          mc6800_emitOpWithAcc ("neg", acc, MODE_INH, "");
          mc6800_emitOpWithAcc ("lda", acc, MODE_IMM, "#0x00");
          mc6800_emitOpWithAcc ("rol", acc, MODE_INH, "");
        }
      else
        {
          mc6800_emitOpWithAcc ("cmp", right->aopu.aop_reg[0], MODE_IMM, "#0x01");
          mc6800_emitOpWithAcc ("lda", acc, MODE_IMM, "#0x00");
          mc6800_emitOpWithAcc ("sbc", acc, MODE_IMM, "#0xff");
        }
    }
  else
    {
      if (IS_AOP_D (right))
        {
          mc6800_emitOp ("aba", MODE_INH, "");
          mc6800_emitOp ("adca", MODE_IMM, "#0xff");
        }
      else
        {
          wassert (right->type != AOP_REG);
          mc6800_loadRegFromAop (acc, right, offset--);
          if (IS_FLOAT (righttype))
            mc6800_emitOpWithAcc ("and", acc, MODE_IMM, "#0x7f");
          while (offset >= 0)
            mc6800_accopWithAop ("ora", acc, right, offset--);
          mc6800_emitOpWithAcc ("neg", acc, MODE_INH, "");
        }
      mc6800_emitOpWithAcc ("lda", acc, MODE_IMM, "#0x00");
      mc6800_emitOpWithAcc ("rol", acc, MODE_INH, "");
    }

  if (result->type == AOP_SOF && !xsave)
    {
      xsave = saveXIfSurv (ic);
      if (IS_AOP_X (right))
        mc6800_reg_x->isFree = true;
    }
  mc6800_setupXForAop (result);
  mc6800_storeRegToAop (acc, result, 0);
  if (xsave)
    restoreX (xsave);
  mc6800_pullAccs (pushedaccs);
}

static void
genCastNarrow (asmop *result, asmop *right, sym_link *fixType, const iCode *ic)
{
  int size = result->size;
  asmop *xsave = NULL;
  reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_D);
  int pushedaccs = 0;

  if (IS_AOP_X (right) && result->type == AOP_SOF)
    {
      xsave = mc6800_allocTempAop (2);
      mc6800_storeRegToAop (mc6800_reg_x, xsave, 0);
      mc6800_reg_x->isFree = true;
      right = xsave;
    }
  else if (!IS_AOP_X (result) && (right->type == AOP_SOF || result->type == AOP_SOF))
    xsave = saveXIfSurv (ic);

  if (size == 1)
    {
      if (result->type == AOP_REG)
        acc = result->aopu.aop_reg[0];
      else if (right->type == AOP_REG && !IS_AOP_X (right))
        acc = right->aopu.aop_reg[0];

      if (fixType || right->type != AOP_REG || IS_AOP_X (right) || result->type == AOP_REG)
        pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);

      if (right->type == AOP_STL)
        {
          const char *tmp = allocTemp ();
          int delta = 1 + _G.stackOfs + right->aopu.aop_stk + _G.stackPushes;

          mc6800_emitOp ("sts", MODE_DIR, "*%s", tmp);
          mc6800_emitOpWithAcc ("lda", acc, MODE_DIR, "*%s+1", tmp);
          mc6800_emitOpWithAcc ("add", acc, MODE_IMM, "#%d", delta & 0xff);
          freeTemp (tmp);
        }
      else
        {
          mc6800_setupXForAop (right);
          mc6800_loadRegFromAop (acc, right, 0);
        }

      if (fixType)
        fixTopByte (acc, fixType);
      mc6800_setupXForAop (result);
      mc6800_storeRegToAop (acc, result, 0);
    }
  else if (IS_AOP_X (result))
    {
      if (right->type == AOP_STL)
        mc6800_loadXFromStl (ic, right);
      else
        {
          mc6800_setupXForAop (right);
          mc6800_loadRegFromAop (mc6800_reg_x, right, 0);
        }
      if (fixType)
        {
          pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
          mc6800_loadRegFromAop (acc, result, 1);
          fixTopByte (acc, fixType);
          mc6800_storeRegToAop (acc, result, 1);
        }
    }
  else if (IS_AOP_D (result))
    {
      mc6800_setupXForAop (right);
      mc6800_loadRegFromAop (mc6800_reg_d, right, 0);
      if (fixType)
        fixTopByte (mc6800_reg_a, fixType);
    }
  else if (IS_AOP_D (right))
    {
      if (fixType)
        {
          pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_A);
          fixTopByte (mc6800_reg_a, fixType);
        }
      mc6800_setupXForAop (result);
      mc6800_storeRegToAop (mc6800_reg_d, result, 0);
    }
  else if (IS_AOP_X (right) && !fixType)
    mc6800_storeRegToAop (mc6800_reg_x, result, 0);
  else if (right->type == AOP_STL)
    {
      pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
      mc6800_setupXForAop (result);
      const char *tmp = allocTemp ();
      int delta = 1 + _G.stackOfs + right->aopu.aop_stk + _G.stackPushes;

      mc6800_emitOp ("sts", MODE_DIR, "*%s", tmp);
      mc6800_emitOpWithAcc ("lda", acc, MODE_DIR, "*%s+1", tmp);
      mc6800_emitOpWithAcc ("add", acc, MODE_IMM, "#%d", delta & 0xff);
      mc6800_storeRegToAop (acc, result, 0);
      mc6800_emitOpWithAcc ("lda", acc, MODE_DIR, "*%s", tmp);
      mc6800_emitOpWithAcc ("adc", acc, MODE_IMM, "#%d", (delta >> 8) & 0xff);
      if (fixType)
        fixTopByte (acc, fixType);
      mc6800_storeRegToAop (acc, result, 1);
      freeTemp (tmp);
    }
  else if (size == 2 && !fixType && (result->type == AOP_DIR || result->type == AOP_EXT) && mc6800_regDead (X_IDX, ic))
    {
      mc6800_setupXForAop (right);
      mc6800_loadRegFromAop (mc6800_reg_x, right, 0);
      mc6800_storeRegToAop (mc6800_reg_x, result, 0);
      mc6800_reg_x->isFree = true;
    }
  else if (size == 2 && right->type == AOP_SOF && result->type == AOP_SOF
           && (mc6800_regDead (D_IDX, ic) || mc6800_far_frame
               || _G.stackOfs + _G.stackPushes + right->aopu.aop_stk + right->size - 1 > 255
               || _G.stackOfs + _G.stackPushes + result->aopu.aop_stk + result->size - 1 > 255))
    {
      // Avoid repeated X base changes.
      pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_D);
      mc6800_setupXForAop (right);
      mc6800_loadRegFromAop (mc6800_reg_d, right, 0);
      if (fixType)
        fixTopByte (mc6800_reg_a, fixType);
      mc6800_setupXForAop (result);
      mc6800_storeRegToAop (mc6800_reg_d, result, 0);
    }
  else
    {
      struct xbases xbases;
      asmop *xtmp = NULL;

      pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
      if (IS_AOP_X (right))
        {
          xtmp = mc6800_allocTempAop (2);
          mc6800_storeRegToAop (mc6800_reg_x, xtmp, 0);
          right = xtmp;
        }
      mc6800_setupXBases (&xbases, right, NULL, result);
      for (int offset = 0; offset < size; offset++)
        {
          mc6800_switchXToAop (&xbases, right);
          mc6800_loadRegFromAop (acc, right, offset);
          if (offset == size - 1 && fixType)
            fixTopByte (acc, fixType);
          mc6800_switchXToAop (&xbases, result);
          mc6800_storeRegToAop (acc, result, offset);
        }
      mc6800_freeXBases (&xbases);
      if (xtmp)
        mc6800_freeTempAop (xtmp);
    }

  mc6800_pullAccs (pushedaccs);
  if (xsave)
    {
      if (!mc6800_regDead (X_IDX, ic))
        restoreX (xsave);
      else
        mc6800_freeTempAop (xsave);
    }
}

static void
genCastWiden (asmop *result, asmop *right, bool signExtend, sym_link *fixType, const iCode *ic)
{
  int size = right->size;
  int top = result->size - 1;
  asmop *xsave = NULL;
  reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_D);
  int pushedaccs = 0;

  if (IS_AOP_X (result))
    {
      wassert (size == 1);
      loadXFromByte (right, signExtend, fixType, ic);
      return;
    }

  if (IS_AOP_X (right) && result->type == AOP_SOF)
    {
      xsave = mc6800_allocTempAop (2);
      mc6800_storeRegToAop (mc6800_reg_x, xsave, 0);
      mc6800_reg_x->isFree = true;
      right = xsave;
    }
  else if (right->type == AOP_SOF || result->type == AOP_SOF)
    xsave = saveXIfSurv (ic);

  if (IS_AOP_D (result))
    {
      wassert (size == 1);
      mc6800_setupXForAop (right);
      mc6800_loadRegFromAop (mc6800_reg_b, right, 0);
      if (signExtend)
        {
          mc6800_emitOp ("tba", MODE_INH, "");
          mc6800_emitOp ("rola", MODE_INH, "");
          mc6800_emitOp ("ldaa", MODE_IMM, "#0x00");
          mc6800_emitOp ("sbca", MODE_IMM, "#0x00");
          if (fixType)
            fixTopByte (mc6800_reg_a, fixType);
        }
      else
        mc6800_loadRegFromConst (mc6800_reg_a, 0);
      goto release;
    }

  if (right->type == AOP_STL)
    {
      pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
      mc6800_setupXForAop (result);
      makeAopFromStl (result, right, acc);
    }
  else if (IS_AOP_X (right))
    {
      if (signExtend)
        {
          symbol *tlbl = mc6800_newTempLabel ();

          pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
          mc6800_emitOpWithAcc ("clr", acc, MODE_INH, "");
          /* STX sets N from bit 15 of X. */
          mc6800_storeRegToAop (mc6800_reg_x, result, 0);
          mc6800_emitBranch ("bpl", tlbl);
          mc6800_emitOpWithAcc ("dec", acc, MODE_INH, "");
          mc6800_emitLabel (tlbl);
          goto extend;
        }
      mc6800_storeRegToAop (mc6800_reg_x, result, 0);
    }
  else if (right->type == AOP_REG)
    {
      acc = right->aopu.aop_reg[size - 1];
      if (signExtend)
        pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
      mc6800_setupXForAop (result);
      mc6800_storeRegToAop (size == 1 ? acc : mc6800_reg_d, result, 0);
    }
  else if (!signExtend && size == 2 && (result->type == AOP_DIR || result->type == AOP_EXT) && mc6800_regDead (X_IDX, ic))
    {
      mc6800_setupXForAop (right);
      mc6800_loadRegFromAop (mc6800_reg_x, right, 0);
      mc6800_storeRegToAop (mc6800_reg_x, result, 0);
      mc6800_reg_x->isFree = true;
    }
  else if (size == 1)
    {
      pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
      mc6800_setupXForAop (right);
      mc6800_loadRegFromAop (acc, right, 0);
      mc6800_setupXForAop (result);
      mc6800_storeRegToAop (acc, result, 0);
    }
  else if (size == 2 && right->type == AOP_SOF && result->type == AOP_SOF
           && (mc6800_regDead (D_IDX, ic) || mc6800_far_frame
               || _G.stackOfs + _G.stackPushes + right->aopu.aop_stk + right->size - 1 > 255
               || _G.stackOfs + _G.stackPushes + result->aopu.aop_stk + result->size - 1 > 255))
    {
      // Avoid repeated X base changes.
      pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_D);
      mc6800_setupXForAop (right);
      mc6800_loadRegFromAop (mc6800_reg_d, right, 0);
      mc6800_setupXForAop (result);
      mc6800_storeRegToAop (mc6800_reg_d, result, 0);
      acc = mc6800_reg_a;
    }
  else
    {
      struct xbases xbases;

      pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
      mc6800_setupXBases (&xbases, right, NULL, result);
      for (int offset = 0; offset < size; offset++)
        {
          mc6800_switchXToAop (&xbases, right);
          mc6800_loadRegFromAop (acc, right, offset);
          mc6800_switchXToAop (&xbases, result);
          mc6800_storeRegToAop (acc, result, offset);
        }
      mc6800_freeXBases (&xbases);
    }

  if (signExtend)
    {
      mc6800_emitOpWithAcc ("rol", acc, MODE_INH, "");
      mc6800_emitOpWithAcc ("lda", acc, MODE_IMM, "#0x00");
      mc6800_emitOpWithAcc ("sbc", acc, MODE_IMM, "#0x00");
    }

extend:
  for (int offset = size; offset <= top; offset++)
    {
      if (signExtend)
        {
          if (offset == top && fixType)
            fixTopByte (acc, fixType);
          mc6800_storeRegToAop (acc, result, offset);
        }
      else
        mc6800_rmwWithAop ("clr", result, offset);
    }

release:
  mc6800_pullAccs (pushedaccs);
  if (xsave)
    {
      if (!mc6800_regDead (X_IDX, ic))
        restoreX (xsave);
      else
        mc6800_freeTempAop (xsave);
    }
}

/*-----------------------------------------------------------------*/
/* genCast - gen code for casting                                  */
/*-----------------------------------------------------------------*/
static void
genCast (iCode *ic)
{
  operand *result = IC_RESULT (ic);
  operand *right = IC_RIGHT (ic);
  sym_link *resulttype = operandType (result);
  sym_link *righttype = operandType (right);
  bool resultsigned = IS_SPEC (resulttype) && !SPEC_USIGN (resulttype);
  bool rightvaluesfit;

  D (emitcode (";     genCast", ""));

  if (IS_BOOL (righttype))
    rightvaluesfit = true;
  else if (IS_SPEC (righttype) && !SPEC_USIGN (righttype))
    rightvaluesfit = resultsigned && bitsForType (righttype) <= bitsForType (resulttype);
  else if (resultsigned)
    rightvaluesfit = bitsForType (righttype) < bitsForType (resulttype);
  else
    rightvaluesfit = bitsForType (righttype) <= bitsForType (resulttype);

  bool fixtopbyte = IS_BITINT (resulttype) && (SPEC_BITINTWIDTH (resulttype) % 8) && !rightvaluesfit;
  sym_link *fixType = fixtopbyte ? resulttype : NULL;

  if (operandsEqu (result, right) && getSize (resulttype) == getSize (righttype) && !fixtopbyte)
    return;

  mc6800_aopOp (right, ic, false);
  mc6800_aopOp (result, ic, false);

  if (IS_BOOL (resulttype))
    genCastBool (AOP (result), AOP (right), righttype, ic);
  else if (AOP_SIZE (result) <= AOP_SIZE (right))
    genCastNarrow (AOP (result), AOP (right), fixType, ic);
  else
    genCastWiden (AOP (result), AOP (right),
                  !IS_BOOL (righttype) && IS_SPEC (righttype) && !SPEC_USIGN (righttype), fixType, ic);

  mc6800_freeAsmop (right, NULL);
  mc6800_freeAsmop (result, NULL);
}

/*-----------------------------------------------------------------*/
/* genReceivePair - receive B and A                                */
/*-----------------------------------------------------------------*/
static void
genReceivePair (iCode *icb, iCode *ica)
{
  wassert (icb->argreg == 1 && ica->argreg == 2);
  mc6800_aopOp (IC_RESULT (icb), icb, false);
  mc6800_aopOp (IC_RESULT (ica), ica, false);
  asmop *dstB = AOP (IC_RESULT (icb));
  asmop *dstA = AOP (IC_RESULT (ica));
  wassert (dstB->size == 1 && dstA->size == 1);

  if (IS_AOP_A (dstB) && IS_AOP_B (dstA))
    {
      mc6800_pushReg (mc6800_reg_a);
      mc6800_emitOp ("tba", MODE_INH, "");
      mc6800_pullReg (mc6800_reg_b);
    }
  else if (IS_AOP_A (dstB))
    {
      mc6800_setupXForAop (dstA);
      mc6800_storeRegToAop (mc6800_reg_a, dstA, 0);
      genLine.lineElement.ic = icb;
      mc6800_storeRegToAop (mc6800_reg_b, dstB, 0);
    }
  else
    {
      genLine.lineElement.ic = icb;
      mc6800_setupXForAop (dstB);
      mc6800_storeRegToAop (mc6800_reg_b, dstB, 0);
      genLine.lineElement.ic = ica;
      mc6800_setupXForAop (dstA);
      mc6800_storeRegToAop (mc6800_reg_a, dstA, 0);
    }

  genLine.lineElement.ic = ica;
  mc6800_freeAsmop (IC_RESULT (icb), NULL);
  mc6800_freeAsmop (IC_RESULT (ica), NULL);
}

/*-----------------------------------------------------------------*/
/* genReceive - generate code for a receive iCode                  */
/*-----------------------------------------------------------------*/
static void
genReceive (iCode *ic)
{
  D (emitcode (";", "genReceive"));

  if (ic->next && ic->next->op == RECEIVE && !ic->next->generated)
    return;
  if (ic->prev && ic->prev->op == RECEIVE && !ic->prev->generated)
    {
      genReceivePair (ic->prev, ic);
      return;
    }

  mc6800_aopOp (IC_RESULT (ic), ic, false);
  asmop *dst = AOP (IC_RESULT (ic));
  mc6800_setupXForAop (dst);

  if (ic->argreg)
    {
      wassert (dst->size <= 2);
      reg_info *reg = dst->size == 2 ? mc6800_reg_d : mc6800_aop_pass[ic->argreg - 1]->aopu.aop_reg[0];
      mc6800_storeRegToAop (reg, dst, 0);
    }

  mc6800_freeAsmop (IC_RESULT (ic), NULL);
}

/*-----------------------------------------------------------------*/
/* genDummyRead - generate code for dummy read of volatiles        */
/*-----------------------------------------------------------------*/
static void
genDummyRead (iCode * ic)
{
  operand *ops[] = { IC_RIGHT (ic), IC_LEFT (ic) };
  asmop *xsave = NULL;

  D (emitcode (";     genDummyRead", ""));

  // Register operands have already been read.
  mc6800_reg_x->isFree = mc6800_regDead (X_IDX, ic);

  for (int i = 0; i < 2; i++)
    {
      operand *op = ops[i];

      if (!op || !IS_SYMOP (op))
        continue;

      mc6800_aopOp (op, ic, false);
      asmop *aop = AOP (op);
      int offset = aop->size - 1;

      if (aop->type == AOP_SOF)
        {
          if (!xsave)
            xsave = saveXIfSurv (ic);
          mc6800_setupXForAop (aop);

          // Keep X as the stack base.
          for (; offset >= 0; offset--)
            emitOp_o ("bita", aop, offset);
        }
      else if (aop->type == AOP_DIR || aop->type == AOP_EXT)
        {
          if (mc6800_reg_x->isFree)
            {
              for (; offset > 0; offset -= 2)
                {
                  mc6800_loadRegFromAop (mc6800_reg_x, aop, offset - 1);
                  mc6800_reg_x->isFree = true;
                }
            }

          for (; offset >= 0; offset--)
            emitOp_o ("bita", aop, offset);
        }

      mc6800_freeAsmop (op, NULL);
    }
  if (xsave)
    restoreX (xsave);
}

/*-----------------------------------------------------------------*/
/* genCritical - generate code for start of a critical sequence    */
/*-----------------------------------------------------------------*/
static void
genCritical (iCode * ic)
{
  asmop *accsave = NULL;

  D (emitcode (";     genCritical", ""));

  if (!mc6800_regDead (A_IDX, ic))
    {
      accsave = mc6800_allocTempAop (1);
      mc6800_storeRegToAop (mc6800_reg_a, accsave, 0);
    }

  mc6800_emitOp ("tpa", MODE_INH, "");
  mc6800_emitOp ("sei", MODE_INH, "");

  mc6800_pushReg (mc6800_reg_a);

  if (accsave)
    {
      mc6800_loadRegFromAop (mc6800_reg_a, accsave, 0);
      mc6800_freeTempAop (accsave);
    }
}

/*-----------------------------------------------------------------*/
/* genEndCritical - generate code for end of a critical sequence   */
/*-----------------------------------------------------------------*/
static void
genEndCritical (iCode * ic)
{
  asmop *accsave = NULL;

  D (emitcode (";     genEndCritical", ""));

  if (!mc6800_regDead (A_IDX, ic))
    {
      accsave = mc6800_allocTempAop (1);
      mc6800_storeRegToAop (mc6800_reg_a, accsave, 0);
    }

  mc6800_pullReg (mc6800_reg_a);
  mc6800_emitOp ("tap", MODE_INH, "");

  if (accsave)
    {
      mc6800_loadRegFromAop (mc6800_reg_a, accsave, 0);
      mc6800_freeTempAop (accsave);
    }
}

/*---------------------------------------------------------------------------------------*/
/* genmc6800iCode - generate code for MC6800 based controllers for a single iCode instruction */
/*---------------------------------------------------------------------------------------*/
static void
genmc6800iCode (iCode *ic, bool emitGenerated)
{
  /* if the result is marked as
     spilt and rematerializable or code for
     this has already been generated then
     do nothing */
  if (resultRemat (ic) || (ic->generated && !emitGenerated))
    return;

  initGenLineElement ();
  genLine.lineElement.ic = ic;

  if (regalloc_dry_run)
    {
      mc6800_reg_x->aop = NULL;
      _G.xIsStackTop = false;
    }

  unsigned keep = rUmaskForOp (IC_LEFT (ic)) | rUmaskForOp (IC_RIGHT (ic));
  if (POINTER_SET (ic))
    keep |= rUmaskForOp (IC_RESULT (ic));

  if (keep & MC6800MASK_X)
    mc6800_reg_x->aop = NULL;
  mc6800_reg_x->isFree = mc6800_regDead (X_IDX, ic) && !(keep & MC6800MASK_X);

  int savedtemp = _G.tempOfs;
  /* depending on the operation */
  switch (ic->op)
    {
    case '!':
      genNot (ic);
      break;

    case UNARYMINUS:
          genUminus (ic);
          break;

    case IPUSH:
          genIpush (ic);
          break;

    case IPUSH_VALUE_AT_ADDRESS:
          genPointerPush (ic);
          break;

    case CALL:
    case PCALL:
      genCall (ic);
      break;

    case FUNCTION:
      genFunction (ic);
      break;

    case ENDFUNCTION:
      genEndFunction (ic);
      break;

    case RETURN:
      genRet (ic);
      break;

    case LABEL:
      genLabel (ic);
      break;

    case GOTO:
      genGoto (ic);
      break;

    case '+':
      genPlus (ic);
      break;

    case '-':
      genMinus (ic, mc6800DecIfx (ic));
      break;

    case '*':
      genMult (ic);
      break;

    case '/':
      genDiv (ic);
      break;

    case '%':
      genMod (ic);
      break;

    case '>':
    case '<':
    case LE_OP:
    case GE_OP:
      mc6800_genCmp (ic, ifxForOp (IC_RESULT (ic), ic));
      break;

    case NE_OP:
    case EQ_OP:
      mc6800_genCmpEQorNE (ic, ifxForOp (IC_RESULT (ic), ic));
      break;

    case AND_OP:
    case OR_OP:
      wassertl (0, "Unimplemented iCode");
      break;

    case '^':
      mc6800_genXor (ic, ifxForOp (IC_RESULT (ic), ic));
      break;

    case '|':
      mc6800_genOr (ic, ifxForOp (IC_RESULT (ic), ic));
      break;

    case BITWISEAND:
      mc6800_genAnd (ic, ifxForOp (IC_RESULT (ic), ic));
      break;

    case INLINEASM:
      _G.xPointer = NULL;
      _G.xIsStackTop = false;
      genInline (ic);
      break;

    case GETABIT:
      genGetAbit (ic, ifxForOp (IC_RESULT (ic), ic));
      break;

    case GETBYTE:
      genGetByte (ic, ifxForOp (IC_RESULT (ic), ic));
      break;

    case GETWORD:
      genGetWord (ic, ifxForOp (IC_RESULT (ic), ic));
      break;

    case ROT:
      genRot (ic);
      break;

    case LEFT_OP:
      mc6800_genLeftShift (ic);
      break;

    case RIGHT_OP:
      mc6800_genRightShift (ic);
      break;

    case GET_VALUE_AT_ADDRESS:
      genPointerGet (ic, ifxForOp (IC_RESULT (ic), ic));
      break;

    case '=':
      if (POINTER_SET (ic))
        genPointerSet (ic);
      else
        genAssign (ic);
      break;

    case IFX:
      genIfx (ic);
      break;

    case ADDRESS_OF:
      genAddrOf (ic);
      break;

    case JUMPTABLE:
      genJumpTab (ic);
      break;

    case CAST:
      genCast (ic);
      break;

    case RECEIVE:
      genReceive (ic);
      break;

    case SEND:
      genSend (ic);
      break;

    case DUMMY_READ_VOLATILE:
      genDummyRead (ic);
      break;

    case CRITICAL:
      genCritical (ic);
      break;

    case ENDCRITICAL:
      genEndCritical (ic);
      break;

    default:
      wassertl (0, "Unknown iCode");
      fprintf (stderr, "ic->op: %d\n", ic->op);
    }

  wassertl (_G.tempOfs == savedtemp, "temporaries not returned");
}

static void
init_aop_pass(void)
{
  if (mc6800_aop_pass[0])
    return;

  mc6800_aop_pass[0] = newAsmop (AOP_REG);
  mc6800_aop_pass[0]->size = 1;
  mc6800_aop_pass[0]->aopu.aop_reg[0] = mc6800_reg_b;
  mc6800_aop_pass[1] = newAsmop (AOP_REG);
  mc6800_aop_pass[1]->size = 1;
  mc6800_aop_pass[1]->aopu.aop_reg[0] = mc6800_reg_a;
}

float
drymc6800iCode (iCode *ic)
{
  regalloc_dry_run = true;
  regalloc_dry_run_cost_bytes = 0;
  regalloc_dry_run_cost_cycles = 0;
  _G.param_offset = (currFunc && IS_STRUCT (currFunc->type->next)) ? 2 : 0;
  _G.stackOfs = mc6800_stack_base;
  _G.stackPushes = 0;

  init_aop_pass();

  iCode *ifx = mc6800DecIfx (ic);
  if (!ifx && IC_RESULT (ic))
    ifx = ifxForOp (IC_RESULT (ic), ic);
  bool ifxgenerated = ifx && ifx->generated;
  if (ifx)
    ifx->generated = false;

  genmc6800iCode (ic, false);

  if (ifx)
    ifx->generated = ifxgenerated;

  destroy_line_list ();
  /*freeTrace (&_G.trace.aops);*/

  return mc6800_codeCost (regalloc_dry_run_cost_bytes, mc6800_getCycles (), ic);
}

/*-----------------------------------------------------------------*/
/* genmc6800Code - generate code for MC6800 based controllers          */
/*-----------------------------------------------------------------*/
void
genmc6800Code (iCode *lic)
{
  iCode *ic;
  int cln = 0;
  int clevel = 0;
  int cblock = 0;

  regalloc_dry_run = false;
  _G.xPointer = NULL;
  _G.xIsStackTop = false;

  mc6800_reg_x->aop = NULL;

  /* print the allocation information */
  if (allocInfo && currFunc)
    printAllocInfo (currFunc, codeOutBuf);
  /* if debug information required */
  if (options.debug && currFunc && !regalloc_dry_run)
    {
      debugFile->writeFunction (currFunc, lic);
    }

  if (options.debug && !regalloc_dry_run)
    debugFile->writeFrameAddress (NULL, NULL, 0); /* have no idea where frame is now */

  init_aop_pass();

  for (ic = lic; ic; ic = ic->next)
    ic->generated = false;

  for (ic = lic; ic; ic = ic->next)
    {
      initGenLineElement ();

      genLine.lineElement.ic = ic;

      if (ic->level != clevel || ic->block != cblock)
        {
          if (options.debug)
            {
              debugFile->writeScope (ic);
            }
          clevel = ic->level;
          cblock = ic->block;
        }

      if (ic->lineno && cln != ic->lineno)
        {
          if (options.debug)
            {
              debugFile->writeCLine (ic);
            }
          if (!options.noCcodeInAsm)
            {
              emitcode ("", ";%s:%d: %s", ic->filename, ic->lineno, printCLine (ic->filename, ic->lineno));
            }
          cln = ic->lineno;
        }
      if (options.iCodeInAsm)
        {
          char regsSurv[4];
          const char *iLine;

          regsSurv[0] = (bitVectBitValue (ic->rSurv, A_IDX)) ? 'a' : '-';
          regsSurv[1] = (bitVectBitValue (ic->rSurv, B_IDX)) ? 'b' : '-';
          regsSurv[2] = (bitVectBitValue (ic->rSurv, XL_IDX)) ? 'x' : '-';
          regsSurv[3] = 0;
          iLine = printILine (ic);
          emitcode ("", "; [%s] ic:%d: %s", regsSurv, ic->key, iLine);
          dbuf_free (iLine);
        }

      regalloc_dry_run_cost_bytes = 0;
      regalloc_dry_run_cost_cycles = 0;
      genmc6800iCode (ic, false);
      //if (options.verboseAsm)
      //  emitcode (";", "iCode %d (key %d) total cost: %d\n", ic->seq, ic->key, (int) regalloc_dry_run_cost_bytes);
    }

  if (options.debug)
    debugFile->writeFrameAddress (NULL, NULL, 0); /* have no idea where frame is now */


  /* now we are ready to call the
     peep hole optimizer */
  if (!options.nopeep)
    peepHole (&genLine.lineHead);

  /* now do the actual printing */
  printLine (genLine.lineHead, codeOutBuf);

  /* destroy the line list */
  destroy_line_list ();
}


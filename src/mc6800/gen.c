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
/* Use the DD macro for detailed debugging messages */
#define DD(x)
//#define DD(x) x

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
static int pushReg (reg_info * reg, bool freereg);
static void pullReg (reg_info * reg);
static void adjustStack (int n);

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

/* An incoming edge can carry a different X, even at a label internal to
   one iCode. Route all label emission in this file through this wrapper. */
void
mc6800_emitLabel (const symbol *label)
{
  _G.xPointer = NULL;
  _G.xIsStackTop = false;
  emitLabel (label);
}

static asmop *mc6800_aop_pass[2];
static asmop *mc6800_aop_ret[8];

static const char *tempname[NUM_TEMP_REGS] =
  {
    "REGTEMP2", "REGTEMP3",
    "REGTEMP4", "REGTEMP5",
    "REGTEMP6", "REGTEMP7"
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

extern bool mc6800_far_frame;
extern struct dbuf_s *codeOutBuf;
static bool operandsEqu (operand * op1, operand * op2);
static void loadRegFromConst (reg_info * reg, int c);
static asmop *newAsmop (short type);

static asmop *
allocTempAop (int size)
{
  asmop *aop = newAsmop (AOP_DIR);
  int i;

  aop->aopu.aop_dir = (char *) allocTemp ();
  for (i = 2; i < size; i += 2)
    allocTemp ();
  aop->size = size;
  return aop;
}

static void
freeTempAop (asmop *aop)
{
  int count = (aop->size + 1) / 2;

  wassertl (_G.tempOfs >= count, "temporary underflow");
  _G.tempOfs -= count;
  wassertl (tempname[_G.tempOfs] == aop->aopu.aop_dir, "temporaries freed out of order");
}

static const char *aopGet (asmop * aop, int loffset);
static bool stackBasedOffset (operand * opOffset);
static void updateiTempRegisterUse (operand * op);
static void genAssign1 (operand *result, operand *right, const iCode *ic);
static void genAssign2 (operand *result, operand *right, iCode *ic);
static void genAssignMANY (operand *result, operand *right, const iCode *ic);
#define IS_AOP_INDEXED(x) ((x)->type == AOP_SOF || (x)->type == AOP_XPTR)
#define IS_AOP_XPTR_IN_X(x) ((x)->type == AOP_XPTR && (x)->aopu.aop_xptr.ptr->type == AOP_REG && IS_AOP_X ((x)->aopu.aop_xptr.ptr))

#define LSB     0

static bool regalloc_dry_run;
static unsigned int regalloc_dry_run_cost;
static float regalloc_dry_run_cost_cycles;

static float
codeCost (unsigned int bytes, float cycles, const iCode *ic)
{
  int byte_cost_weight = 1;

  if (optimize.codeSize)
    byte_cost_weight *= 4;
  if (!optimize.codeSpeed)
    byte_cost_weight *= 2;

  return (float)bytes * byte_cost_weight + 4 * cycles * ic->count;
}

#define UNIMPLEMENTED mc6800_unimplemented (__FILE__, __LINE__)

bool
mc6800_regallocDryRun (void)
{
  return regalloc_dry_run;
}

void
mc6800_unimplemented (const char *file, int line)
{
  if (!regalloc_dry_run)
    fatal (1, E_INTERNAL_ERROR, file, line, "Unimplemented");
  regalloc_dry_run_cost += 1000;
  regalloc_dry_run_cost_cycles += 1000;
}

static void
accountOpcode (const mc6800opcodedata *opcode, int mode)
{
  if (opcode->type != OP_NORMAL || (opcode->change & M_X))
    _G.xPointer = NULL;
  if (opcode->type != OP_NORMAL || (opcode->change & (M_X | M_S)))
    _G.xIsStackTop = false;

  regalloc_dry_run_cost += opcode->mode[mode].bytes;
  regalloc_dry_run_cost_cycles += opcode->mode[mode].cycles;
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

static void
emitOpw_o (const char *inst, asmop *aop, int loffset)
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
    emitcode (branchop, "%05d$", labelKey2num (tlbl->key));
  regalloc_dry_run_cost += opcode ? opcode->mode[mode].bytes : 3;
  regalloc_dry_run_cost_cycles += opcode ? opcode->mode[mode].cycles : 0;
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

/*--------------------------------------------------------------------------*/
/* pushReg - Push register reg onto the stack. If freereg is true, reg is   */
/*           marked free and available for reuse.                           */
/*--------------------------------------------------------------------------*/
static int
pushReg (reg_info * reg, bool freereg)
{
  switch (reg->rIdx)
    {
    case A_IDX:
      mc6800_emitOp ("psha", MODE_INH, "");
      _G.stackPushes++;
      updateCFA ();
      break;
    case B_IDX:
      mc6800_emitOp ("pshb", MODE_INH, "");
      _G.stackPushes++;
      updateCFA ();
      break;
    case X_IDX:
      wassertl (0, "X is saved by saveXIfSurv");
      break;
    case D_IDX:
      mc6800_emitOp ("pshb", MODE_INH, "");
      updateCFA ();
      _G.stackPushes++;
      mc6800_emitOp ("psha", MODE_INH, "");
      updateCFA ();
      _G.stackPushes++;
      break;
    default:
      break;
    }
  if (freereg)
    mc6800_freeReg (reg);
  return -_G.stackOfs - _G.stackPushes;
}

/*--------------------------------------------------------------------------*/
/* pullReg - Pull register reg off the stack.                               */
/*--------------------------------------------------------------------------*/
static void
pullReg (reg_info * reg)
{
  switch (reg->rIdx)
    {
    case A_IDX:
      mc6800_emitOp ("pula", MODE_INH, "");
      _G.stackPushes--;
      updateCFA ();
      break;
    case B_IDX:
      mc6800_emitOp ("pulb", MODE_INH, "");
      _G.stackPushes--;
      updateCFA ();
      break;
    case X_IDX:
      wassertl (0, "X is restored by restoreX");
      break;
    case D_IDX:
      mc6800_emitOp ("pula", MODE_INH, "");
      _G.stackPushes--;
      updateCFA ();
      mc6800_emitOp ("pulb", MODE_INH, "");
      _G.stackPushes--;
      updateCFA ();
      break;
    default:
      break;
    }
  mc6800_useReg (reg);
  mc6800_dirtyReg (reg, false);
}

/*--------------------------------------------------------------------------*/
/* pullNull - Discard n bytes off the top of the stack                      */
/*--------------------------------------------------------------------------*/
static void
pullNull (int n)
{
  wassert (n >= 0);
  adjustStack (n);
}

/*--------------------------------------------------------------------------*/
/* pushRegIfUsed - Push register reg if marked in use. Returns true if the  */
/*                 push was performed, false otherwise.                     */
/*--------------------------------------------------------------------------*/
static bool
pushRegIfUsed (reg_info *reg)
{
  if (!reg->isFree)
    {
      pushReg (reg, true);
      return true;
    }
  else
    return false;
}

/*--------------------------------------------------------------------------*/
/* pushRegIfSurv - Push register reg if marked surviving. Returns true if   */
/*                 the push was performed, false otherwise.                 */
/*--------------------------------------------------------------------------*/
static bool
pushRegIfSurv (reg_info *reg)
{
  if (!reg->isDead)
    {
      pushReg (reg, true);
      return true;
    }
  else
    return false;
}

/*--------------------------------------------------------------------------*/
/* pullOrFreeReg - If needpull is true, register reg is pulled from the     */
/*                 stack. Otherwise register reg is marked as free.         */
/*--------------------------------------------------------------------------*/
static void
pullOrFreeReg (reg_info * reg, bool needpull)
{
  if (needpull)
    pullReg (reg);
  else
    mc6800_freeReg (reg);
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

int
mc6800_pushLiveAccs (const iCode *ic, int mask)
{
  int pushedaccs = 0;

  wassert (!(mask & ~MC6800MASK_D));

  if ((mask & MC6800MASK_B) && !mc6800_regDead (B_IDX, ic))
    {
      pushReg (mc6800_reg_b, false);
      pushedaccs |= MC6800MASK_B;
    }
  if ((mask & MC6800MASK_A) && !mc6800_regDead (A_IDX, ic))
    {
      pushReg (mc6800_reg_a, false);
      pushedaccs |= MC6800MASK_A;
    }
  return pushedaccs;
}

void
mc6800_pullAccs (int pushedaccs)
{
  if (pushedaccs & MC6800MASK_A)
    pullReg (mc6800_reg_a);
  if (pushedaccs & MC6800MASK_B)
    pullReg (mc6800_reg_b);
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
  if (!savedAcc)
    mc6800_dirtyReg (acc, false);
  _G.stackPushes -= n;
  updateCFA ();
}

#if DD(1) -1 == 0
/*--------------------------------------------------------------------------*/
/* aopName - Return a string with debugging information about an asmop.     */
/*--------------------------------------------------------------------------*/
static char *
aopName (asmop * aop)
{
  static char buffer[256];
  char *buf = buffer;

  if (!aop)
    return "(asmop*)NULL";

  switch (aop->type)
    {
    case AOP_IMMD:
      sprintf (buf, "IMMD(%s)", aop->aopu.aop_immd);
      return buf;
    case AOP_LIT:
      sprintf (buf, "LIT(%s)", aopLiteral (aop->aopu.aop_lit, 0));
      return buf;
    case AOP_DIR:
      sprintf (buf, "DIR(%s)", aop->aopu.aop_dir);
      return buf;
    case AOP_EXT:
      sprintf (buf, "EXT(%s)", aop->aopu.aop_dir);
      return buf;
    case AOP_SOF:
      sprintf (buf, "SOF(%s)", OP_SYMBOL (aop->op)->name);
      return buf;
    case AOP_REG:
      sprintf (buf, "REG(%s,%s,%s,%s)",
               aop->aopu.aop_reg[3] ? aop->aopu.aop_reg[3]->name : "-",
               aop->aopu.aop_reg[2] ? aop->aopu.aop_reg[2]->name : "-",
               aop->aopu.aop_reg[1] ? aop->aopu.aop_reg[1]->name : "-",
               aop->aopu.aop_reg[0] ? aop->aopu.aop_reg[0]->name : "-");
      return buf;
    default:
      sprintf (buf, "?%d", aop->type);
      return buf;
    }

  return "?";
}
#endif

static void
loadDFromX (void)
{
  const char *tmp = allocTemp ();

  mc6800_emitOp ("stx", MODE_DIR, "*%s", tmp);
  mc6800_emitOp ("ldab", MODE_DIR, "*%s+1", tmp);
  mc6800_emitOp ("ldaa", MODE_DIR, "*%s", tmp);
  freeTemp (tmp);
  mc6800_useReg (mc6800_reg_d);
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
  asmop *tmpaop = allocTempAop (2);

  emitOpw_o ("sts", tmpaop, 0);
  mc6800_accopWithAop ("lda", mc6800_reg_b, tmpaop, 0);
  mc6800_emitOpWithAcc ("add", mc6800_reg_b, MODE_IMM, "#%d", delta & 0xff);
  mc6800_accopWithAop ("lda", mc6800_reg_a, tmpaop, 1);
  mc6800_emitOpWithAcc ("adc", mc6800_reg_a, MODE_IMM, "#%d", (delta >> 8) & 0xff);
  freeTempAop (tmpaop);
  mc6800_useReg (mc6800_reg_d);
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


  DD (emitcode ("", ";     loadRegFromAop (%s, %s, %d)", reg->name, aopName (aop), loffset));

  switch (regidx)
    {
    case A_IDX:
      if (aop->type == AOP_REG && IS_AOP_X (aop) && loffset < aop->size)
        {
          const char *tmp = allocTemp ();

          mc6800_emitOp ("stx", MODE_DIR, "*%s", tmp);
          mc6800_emitOp ("ldaa", MODE_DIR, loffset ? "*%s" : "*%s+1", tmp);
          freeTemp (tmp);
          mc6800_dirtyReg (reg, false);
          break;
        }
      if (aop->type == AOP_REG)
        {
          if (loffset >= aop->size)
            loadRegFromConst (reg, 0);
          else if (aop->aopu.aop_reg[loffset] != reg)
            mc6800_emitOp ("tba", MODE_INH, "");
        }
      else if (aop->type == AOP_LIT)
        loadRegFromConst (reg, byteOfVal (aop->aopu.aop_lit, loffset));
      else
        {
          emitOp_o ("ldaa", aop, loffset);
          mc6800_dirtyReg (reg, false);
        }
      break;
    case B_IDX:
      if (aop->type == AOP_REG && IS_AOP_X (aop) && loffset < aop->size)
        {
          const char *tmp = allocTemp ();

          mc6800_emitOp ("stx", MODE_DIR, "*%s", tmp);
          mc6800_emitOp ("ldab", MODE_DIR, loffset ? "*%s" : "*%s+1", tmp);
          freeTemp (tmp);
          mc6800_dirtyReg (reg, false);
          break;
        }
      if (aop->type == AOP_REG)
        {
          if (loffset >= aop->size)
            loadRegFromConst (reg, 0);
          else if (aop->aopu.aop_reg[loffset] != reg)
            mc6800_emitOp ("tab", MODE_INH, "");
        }
      else if (aop->type == AOP_LIT)
        loadRegFromConst (reg, byteOfVal (aop->aopu.aop_lit, loffset));
      else
        {
          emitOp_o ("ldab", aop, loffset);
          mc6800_dirtyReg (reg, false);
        }
      break;
    case X_IDX:
      if (IS_AOP_X (aop))
        break;
      if (aop->type == AOP_LIT)
        {
          loadRegFromConst (reg, byteOfVal (aop->aopu.aop_lit, loffset + 1) << 8
                                 | byteOfVal (aop->aopu.aop_lit, loffset));
          break;
        }
      if (IS_AOP_D (aop))
        {
          asmop *tmpaop = allocTempAop (2);

          mc6800_storeRegToAop (mc6800_reg_d, tmpaop, 0);
          mc6800_loadRegFromAop (reg, tmpaop, 0);
          freeTempAop (tmpaop);
          break;
        }
      wassertl (aop->type != AOP_REG, "cannot load x from a register");
      emitOpw_o ("ldx", aop, loffset);
      mc6800_dirtyReg (reg, false);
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
  mc6800_useReg (reg);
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
  DD (emitcode ("", ";     storeRegToAop (%s, %s, %d)",
                reg->name, aopName (aop), loffset));

  if (aop->type == AOP_DUMMY)
    return;

  if (aop->type == AOP_CRY)     /* This can only happen if IFX was optimized */
    return;                     /* away, so just toss the result */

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
          mc6800_dirtyReg (mc6800_reg_x, false);
          break;
        }
      if ((aop->type == AOP_REG) && (loffset < aop->size))
        {
          if (aop->aopu.aop_reg[loffset] != reg)
            mc6800_emitOp ("tab", MODE_INH, "");
          mc6800_useReg (aop->aopu.aop_reg[loffset]);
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
          mc6800_dirtyReg (mc6800_reg_x, false);
          break;
        }
      if ((aop->type == AOP_REG) && (loffset < aop->size))
        {
          if (aop->aopu.aop_reg[loffset] != reg)
            mc6800_emitOp ("tba", MODE_INH, "");
          mc6800_useReg (aop->aopu.aop_reg[loffset]);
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
          mc6800_dirtyReg (aop->aopu.aop_reg[loffset], false);
          break;
        }
      wassertl (aop->type != AOP_SOF && (aop->type != AOP_XPTR || IS_AOP_XPTR_IN_X (aop)), "X to AOP_SOF needs storeXToSof");
      emitOpw_o ("stx", aop, loffset);
      break;
    case D_IDX:
      if ((aop->type == AOP_REG) && IS_AOP_D (aop))
        break;
      if (aop->type == AOP_REG && IS_AOP_X (aop) && loffset == 0) {
        asmop *tmpaop = allocTempAop (2);

        mc6800_storeRegToAop (reg, tmpaop, 0);
        mc6800_loadRegFromAop (mc6800_reg_x, tmpaop, 0);
        freeTempAop (tmpaop);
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
static asmop *
saveXIfSurv (void)
{
  asmop *xsave = NULL;

  if (!mc6800_reg_x->isDead)
    {
      xsave = allocTempAop (2);
      mc6800_storeRegToAop (mc6800_reg_x, xsave, 0);
      mc6800_freeReg (mc6800_reg_x);
    }
  return xsave;
}

/*--------------------------------------------------------------------------*/
/* restoreX - Load register X from the temporary xsave and free it.         */
/*--------------------------------------------------------------------------*/
static void
restoreX (asmop *xsave)
{
  mc6800_loadRegFromAop (mc6800_reg_x, xsave, 0);
  freeTempAop (xsave);
}

/*--------------------------------------------------------------------------*/
/* loadRegFromConst - Load register reg from constant c.                    */
/*--------------------------------------------------------------------------*/
static void
loadRegFromConst (reg_info * reg, int c)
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
      break;
    case D_IDX:
      c &= 0xffff;
      loadRegFromConst (mc6800_reg_a, c >> 8);
      loadRegFromConst (mc6800_reg_b, c);
      break;
    default:
      werror (E_INTERNAL_ERROR, __FILE__, __LINE__, "Bad rIdx in loadRegFromConst");
      return;
    }

  mc6800_dirtyReg (reg, false);
  mc6800_useReg (reg);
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
      break;
    case D_IDX:
      mc6800_emitOp ("ldab", MODE_IMM, "#%s", c);
      mc6800_emitOp ("ldaa", MODE_IMM, "#%s >> 8", c);
      break;
    default:
      werror (E_INTERNAL_ERROR, __FILE__, __LINE__, "Bad rIdx in loadRegFromConst");
      return;
    }
  mc6800_dirtyReg (reg, false);
  mc6800_useReg (reg);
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
          loadRegFromConst (acc, c);
          mc6800_storeRegToAop (acc, aop, loffset);
          break;
        }
      loadRegFromConst (aop->aopu.aop_reg[loffset], c);
      break;
    case AOP_DUMMY:
      break;
    case AOP_EXT:
    case AOP_DIR:
    case AOP_SOF:
      /* clr operates with read-modify-write cycles, so don't use if the */
      /* destination is volatile to avoid the read side-effect. */
      if (!c && !(aop->op && isOperandVolatile (aop->op, false)))
        {
          emitOp_o ("clr", aop, loffset);
          break;
        }
      /* fall through */
    default:
      loadRegFromConst (acc, c);
      mc6800_storeRegToAop (acc, aop, loffset);
    }
}

/*--------------------------------------------------------------------------*/
/* storeImmToAop- Store immediate value c to logical offset loffset of asmop aop.*/
/*--------------------------------------------------------------------------*/
static void
storeImmToAop (char *c, asmop * aop, int loffset, reg_info *acc)
{

  switch (aop->type)
    {
    case AOP_REG:
      loadRegFromImm (aop->aopu.aop_reg[loffset], c);
      break;
    case AOP_DUMMY:
      break;
    default:
      loadRegFromImm (acc, c);
      mc6800_storeRegToAop (acc, aop, loffset);
    }
}

static void
storeXToSof (asmop *aop, int loffset, reg_info *acc)
{
  const char *tmp = allocTemp ();
  bool xfree = mc6800_reg_x->isFree;

  wassert (IS_AOP_INDEXED (aop));
  mc6800_emitOp ("stx", MODE_DIR, "*%s", tmp);
  mc6800_freeReg (mc6800_reg_x);
  mc6800_setupXForAop (aop);
  mc6800_emitOpWithAcc ("lda", acc, MODE_DIR, "*%s+1", tmp);
  mc6800_storeRegToAop (acc, aop, loffset);
  if (loffset + 1 < aop->size)
    {
      mc6800_emitOpWithAcc ("lda", acc, MODE_DIR, "*%s", tmp);
      mc6800_storeRegToAop (acc, aop, loffset + 1);
    }
  mc6800_emitOp ("ldx", MODE_DIR, "*%s", tmp);
  mc6800_dirtyReg (mc6800_reg_x, false);
  mc6800_reg_x->isFree = xfree;
  freeTemp (tmp);
}

/*--------------------------------------------------------------------------*/
/* storeRegSignToUpperAop - If isSigned is true, the sign bit of register   */
/*                          reg is extended to fill logical offsets loffset */
/*                          and above of asmop aop. Otherwise, logical      */
/*                          offsets loffset and above of asmop aop are      */
/*                          zeroed. reg must be an 8-bit register.          */
/*--------------------------------------------------------------------------*/
static void
storeRegSignToUpperAop (reg_info * reg, asmop * aop, int loffset, bool isSigned)
{
//  int regidx = reg->rIdx;
  int size = aop->size;

  if (size <= loffset)
    return;

  if (!isSigned)
    {
      /* Unsigned case */
      while (loffset < size)
        mc6800_storeConstToAop (0, aop, loffset++, mc6800_reg_a);
    }
  else
    {
      /* Signed case */
      if (reg != mc6800_reg_a)
        mc6800_emitOp ("tba", MODE_INH, "");
      mc6800_useReg (mc6800_reg_a);
      mc6800_emitOp ("rola", MODE_INH, "");
      mc6800_emitOp ("ldaa", MODE_IMM, "#0");
      mc6800_emitOp ("sbca", MODE_IMM, "#0");
      mc6800_useReg (mc6800_reg_a);
      while (loffset < size)
        mc6800_storeRegToAop (mc6800_reg_a, aop, loffset++);
      mc6800_freeReg (mc6800_reg_a);
    }
}

/*--------------------------------------------------------------------------*/
/* storeRegToFullAop - Store register reg to asmop aop with appropriate     */
/*                     padding and/or truncation as needed. If isSigned is  */
/*                     true, sign extension will take place in the padding. */
/*--------------------------------------------------------------------------*/
static void
storeRegToFullAop (reg_info *reg, asmop *aop, bool isSigned)
{
  switch (reg->rIdx)
    {
    case A_IDX:
    case B_IDX:
      mc6800_storeRegToAop (reg, aop, 0);
      storeRegSignToUpperAop (reg, aop, 1, isSigned);
      break;
    case D_IDX:
      wassert (aop->size == 2);
      mc6800_storeRegToAop (reg, aop, 0);
      break;
    default:
      wassert (0);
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


static void
accopwWithAop (const char *opb, const char *opa, asmop *aop)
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
  mc6800_dirtyReg (mc6800_reg_x, false);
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
  asmop *tmpaop = allocTempAop (2);
  int delta = 1 + _G.stackOfs + stl->aopu.aop_stk + _G.stackPushes;

  emitOpw_o ("sts", tmpaop, 0);
  mc6800_accopWithAop ("lda", acc, tmpaop, 0);
  mc6800_emitOpWithAcc ("add", acc, MODE_IMM, "#%d", delta & 0xff);
  mc6800_storeRegToAop (acc, dest, 0);
  mc6800_accopWithAop ("lda", acc, tmpaop, 1);
  mc6800_emitOpWithAcc ("adc", acc, MODE_IMM, "#%d", (delta >> 8) & 0xff);
  mc6800_storeRegToAop (acc, dest, 1);
  freeTempAop (tmpaop);
  mc6800_dirtyReg (acc, false);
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
  inxCost = codeCost (tsxCount + k, 4 * (tsxCount + k), ic);
  tmpCost = codeCost (16 + 2 * liveacc, 27 + 8 * liveacc, ic);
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
  mc6800_useReg (mc6800_reg_x);
  mc6800_dirtyReg (mc6800_reg_x, false);
  mc6800_reg_x->aop = &tsxaop;
  mc6800_reg_x->xStackBase = stackOffset;
}

static void
loadXFromStl (const iCode *ic, asmop *aop)
{
  if (shouldLoadXFromStlViaTmp (ic, aop))
    {
      reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_D);
      int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
      asmop *tmpaop = allocTempAop (2);

      makeAopFromStl (tmpaop, aop, acc);
      mc6800_loadRegFromAop (mc6800_reg_x, tmpaop, 0);
      freeTempAop (tmpaop);
      mc6800_freeReg (acc);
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
  mc6800_dirtyReg (mc6800_reg_x, false);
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

      if (!regalloc_dry_run && IS_ITEMP (op)
          && !isOperandVolatile (op, false) && !IS_VOLATILE (operandType (op)->next))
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
      mc6800_freeReg (mc6800_reg_x);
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
      mc6800_dirtyReg (mc6800_reg_x, false);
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
      mc6800_dirtyReg (mc6800_reg_x, false);
      mc6800_reg_x->aop = &tsxaop;
      mc6800_reg_x->xStackBase = sp;
      return;
    }

  tmp = allocTemp ();
  base = setupTmpForAop (aop, tmp);
  if (mc6800_reg_x->aop != &tsxaop || mc6800_reg_x->xStackBase != base)
    {
      mc6800_emitOp ("ldx", MODE_DIR, "*%s", tmp);
      mc6800_dirtyReg (mc6800_reg_x, false);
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
      mc6800_freeReg (mc6800_reg_x);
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
      xbases->regtemp[xbases->count] = allocTemp ();
      if (mc6800_reg_x->aop == &tsxaop
          && first - mc6800_reg_x->xStackBase >= 0
          && last - mc6800_reg_x->xStackBase <= 255)
        {
          mc6800_emitOp ("stx", MODE_DIR, "*%s", xbases->regtemp[xbases->count]);
          xbases->base[xbases->count] = mc6800_reg_x->xStackBase;
        }
      else
        xbases->base[xbases->count] = setupTmpForAop (aop, xbases->regtemp[xbases->count]);
      xbases->count++;
    }
}

void
mc6800_freeXBases (struct xbases *xbases)
{
  int i;

  for (i = xbases->count - 1; i >= 0; i--)
    freeTemp (xbases->regtemp[i]);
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
      mc6800_dirtyReg (mc6800_reg_x, false);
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
        mc6800_emitOp ("ldx", MODE_DIR, "*%s", xbases->regtemp[i]);
        mc6800_dirtyReg (mc6800_reg_x, false);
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

  /* this is a temporary : this has
     only five choices :
     a) register
     b) spillocation
     c) rematerialize
     d) conditional
     e) can be a return use only */

  if (!IS_SYMOP (op))
    piCode (ic, NULL);
  sym = OP_SYMBOL (op);

  /* if the type is a conditional */
  if (sym->regType == REG_CND)
    {
      sym->aop = op->aop = aop = newAsmop (AOP_CRY);
      aop->size = 0;
      aop->op = op;
      if (!result)
        aop->valinfo = getOperandValinfo (ic, op, false);
      return;
    }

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

       wassertl (!sym->ruonly, "sym->ruonly not supported");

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
                aop->aopu.aop_stk = -getSize (sym->type);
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
  if (sym->regs[0]->rIdx == TEMP0L_IDX || sym->regs[0]->rIdx == TEMP1L_IDX
      || sym->regs[0]->rIdx == TEMPXL_IDX)
    {
      sym->aop = op->aop = aop = newAsmop (AOP_DIR);
      aop->aopu.aop_dir = sym->regs[1]->name;
      aop->size = 2;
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
mc6800_freeAsmop (operand * op, asmop * aaop, iCode * ic, bool pop)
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

  if (aop->freed)
    goto dealloc;

  aop->freed = 1;

dealloc:
  /* all other cases just dealloc */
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
  DD (emitcode ("", ";     aopDerefAop(%s)", aopName (aop)));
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
genNot (iCode * ic)
{
  int pushedaccs;
  reg_info *reg;
  asmop *aop;
  int offset;
  struct xbases xbases;

  D (emitcode (";     genNot", ""));

  /* assign asmOps to operand & result */
  mc6800_aopOp (IC_LEFT (ic), ic, false);
  mc6800_aopOp (IC_RESULT (ic), ic, true);
  aop = AOP (IC_LEFT (ic));
  if (IS_AOP_A (AOP (IC_RESULT (ic))) || IS_AOP_B (AOP (IC_RESULT (ic))))
    reg = AOP (IC_RESULT (ic))->aopu.aop_reg[0];
  else if (IS_AOP_D (aop))
    reg = mc6800_reg_a;
  else
    reg = mc6800_chooseAcc (ic, MC6800MASK_D & ~(aop->type == AOP_REG ? aop->aopu.aop_reg[0]->mask : 0));
  pushedaccs = mc6800_pushLiveAccs (ic, reg->mask | (IS_AOP_D (aop) ? MC6800MASK_A : 0));
  mc6800_setupXBases (&xbases, aop, NULL, AOP (IC_RESULT (ic)));
  mc6800_switchXToAop (&xbases, aop);

  offset = aop->size - 1;
  if (IS_BOOL (operandType (IC_LEFT (ic))))
    {
      mc6800_loadRegFromAop (reg, aop, 0);
      mc6800_emitOpWithAcc ("eor", reg, MODE_IMM, "#0x01");
    }
  else if (aop->type == AOP_LIT)
    loadRegFromConst (reg, !ullFromVal (aop->aopu.aop_lit));
  else if (aop->type == AOP_STL)
    loadRegFromConst (reg, 0);
  else if (aop->type == AOP_REG && aop->size == 1)
    {
      mc6800_emitOpWithAcc ("cmp", aop->aopu.aop_reg[0], MODE_IMM, "#0x01");
      mc6800_emitOpWithAcc ("lda", reg, MODE_IMM, "#0x00");
      mc6800_emitOpWithAcc ("rol", reg, MODE_INH, "");
    }
  else if (aop->type != AOP_REG && aop->size == 1)
    {
      loadRegFromConst (reg, 0);
      mc6800_accopWithAop ("cmp", reg, aop, 0);
      mc6800_emitOpWithAcc ("sbc", reg, MODE_IMM, "#0xff");
    }
  else
    {
      if (IS_AOP_D (aop))
        {
          mc6800_emitOp ("aba", MODE_INH, "");
          mc6800_emitOp ("adca", MODE_IMM, "#0xff");
        }
      else if (IS_AOP_X (aop))
        {
          const char *tmp = allocTemp ();

          mc6800_emitOp ("stx", MODE_DIR, "*%s", tmp);
          mc6800_emitOpWithAcc ("lda", reg, MODE_DIR, "*%s", tmp);
          mc6800_emitOpWithAcc ("add", reg, MODE_DIR, "*%s+1", tmp);
          mc6800_emitOpWithAcc ("adc", reg, MODE_IMM, "#0xff");
          freeTemp (tmp);
        }
      else if (aop->type == AOP_REG)
        werror (E_INTERNAL_ERROR, __FILE__, __LINE__, "Bad rIdx in genNot");
      else
        {
          mc6800_loadRegFromAop (reg, aop, offset--);
          if (IS_FLOAT (operandType (IC_LEFT (ic))))
            mc6800_emitOpWithAcc ("and", reg, MODE_IMM, "#0x7F");
          mc6800_accopWithAop ("add", reg, aop, offset--);
          while (offset >= 0)
            mc6800_accopWithAop ("adc", reg, aop, offset--);
          mc6800_emitOpWithAcc ("adc", reg, MODE_IMM, "#0xff");
        }
      mc6800_emitOpWithAcc ("lda", reg, MODE_IMM, "#0x00");
      mc6800_emitOpWithAcc ("sbc", reg, MODE_IMM, "#0xff");
    }
  mc6800_dirtyReg (reg, false);
  if (IS_AOP_X (aop) && mc6800_regDead (X_IDX, ic))
    mc6800_freeReg (mc6800_reg_x);
  mc6800_switchXToAop (&xbases, AOP (IC_RESULT (ic)));
  storeRegToFullAop (reg, AOP (IC_RESULT (ic)), false);
  mc6800_freeXBases (&xbases);
  mc6800_pullAccs (pushedaccs);

  mc6800_freeAsmop (IC_RESULT (ic), NULL, ic, true);
  mc6800_freeAsmop (IC_LEFT (ic), NULL, ic, true);
}


/*-----------------------------------------------------------------*/
/* genUminusFloat - unary minus for floating points                */
/*-----------------------------------------------------------------*/
static void
genUminusFloat (operand * op, operand * result, const iCode *ic)
{
  int pushedaccs;
  int size = AOP_SIZE (op);
  int offset;
  reg_info *acc;
  struct xbases xbases;

  D (emitcode (";     genUminusFloat", ""));

  acc = mc6800_chooseAcc (ic, MC6800MASK_D);
  pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
  mc6800_setupXBases (&xbases, AOP (op), NULL, AOP (result));

  /* for this we just copy and then flip the bit */
  for (offset = 0; offset < size - 1; offset++)
    {
      mc6800_switchXToAop (&xbases, AOP (op));
      mc6800_loadRegFromAop (acc, AOP (op), offset);
      mc6800_switchXToAop (&xbases, AOP (result));
      mc6800_storeRegToAop (acc, AOP (result), offset);
    }
  mc6800_switchXToAop (&xbases, AOP (op));
  mc6800_loadRegFromAop (acc, AOP (op), offset);
  mc6800_emitOpWithAcc ("eor", acc, MODE_IMM, "#0x80");
  mc6800_switchXToAop (&xbases, AOP (result));
  mc6800_storeRegToAop (acc, AOP (result), offset);

  mc6800_freeXBases (&xbases);
  mc6800_pullAccs (pushedaccs);
}

/*-----------------------------------------------------------------*/
/* genUminus - unary minus code generation                         */
/*-----------------------------------------------------------------*/
static void
genUminus (iCode * ic)
{
  int pushedaccs;
  int offset, size;
  reg_info *acc;
  struct xbases xbases;

  sym_link *resulttype = operandType (IC_RESULT (ic));
  unsigned topbytemask = (IS_BITINT (resulttype) && SPEC_USIGN (resulttype) && (SPEC_BITINTWIDTH (resulttype) % 8)) ?
    (0xff >> (8 - SPEC_BITINTWIDTH (resulttype) % 8)) : 0xff;
  bool maskedtopbyte = (topbytemask != 0xff);

  D (emitcode (";     genUminus", ""));
  /* assign asmops */
  mc6800_aopOp (IC_LEFT (ic), ic, false);
  mc6800_aopOp (IC_RESULT (ic), ic, true);

  if (IS_AOP_X (AOP (IC_LEFT (ic))))
    {
      UNIMPLEMENTED;
      goto release;
    }

  /* if float then do float stuff */
  if (IS_FLOAT (operandType (IC_LEFT (ic))))
    {
      genUminusFloat (IC_LEFT (ic), IC_RESULT (ic), ic);
      goto release;
    }

  /* otherwise subtract from zero */
  size = AOP_SIZE (IC_LEFT (ic));

  if (size == 1)
    {
      if (AOP_TYPE (IC_RESULT (ic)) == AOP_REG)
        acc = AOP (IC_RESULT (ic))->aopu.aop_reg[0];
      else if (AOP_TYPE (IC_LEFT (ic)) == AOP_REG && mc6800_regDead (AOP (IC_LEFT (ic))->aopu.aop_reg[0]->rIdx, ic))
        acc = AOP (IC_LEFT (ic))->aopu.aop_reg[0];
      else
        {
          int candidates = MC6800MASK_D;

          if (AOP_TYPE (IC_LEFT (ic)) == AOP_REG)
            candidates &= ~AOP (IC_LEFT (ic))->aopu.aop_reg[0]->mask;
          acc = mc6800_chooseAcc (ic, candidates);
        }
      pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
      mc6800_setupXBases (&xbases, AOP (IC_LEFT (ic)), NULL, AOP (IC_RESULT (ic)));
      mc6800_switchXToAop (&xbases, AOP (IC_LEFT (ic)));
      mc6800_loadRegFromAop (acc, AOP (IC_LEFT (ic)), 0);
      mc6800_emitOpWithAcc ("neg", acc, MODE_INH, "");
      if (maskedtopbyte)
        mc6800_emitOpWithAcc ("and", acc, MODE_IMM, "#0x%02x", topbytemask);
      mc6800_switchXToAop (&xbases, AOP (IC_RESULT (ic)));
      mc6800_storeRegToAop (acc, AOP (IC_RESULT (ic)), 0);
      mc6800_freeXBases (&xbases);
      mc6800_pullAccs (pushedaccs);
      goto release;
    }

  if (size == 2)
    {
      pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_D);
      mc6800_setupXBases (&xbases, AOP (IC_LEFT (ic)), NULL, AOP (IC_RESULT (ic)));
      if (IS_AOP_D (AOP (IC_LEFT (ic))))
        {
          mc6800_emitOpWithAcc ("neg", mc6800_reg_a, MODE_INH, "");
          mc6800_emitOpWithAcc ("neg", mc6800_reg_b, MODE_INH, "");
          mc6800_emitOp ("sbca", MODE_IMM, "#0x00");
        }
      else
        {
          mc6800_switchXToAop (&xbases, AOP (IC_LEFT (ic)));
          loadRegFromConst (mc6800_reg_a, 0);
          loadRegFromConst (mc6800_reg_b, 0);
          emitOp_o ("subb", AOP (IC_LEFT (ic)), 0);
          emitOp_o ("sbca", AOP (IC_LEFT (ic)), 1);
          mc6800_dirtyReg (mc6800_reg_b, false);
        }
      if (maskedtopbyte)
        mc6800_emitOp ("anda", MODE_IMM, "#0x%02x", topbytemask);
      mc6800_dirtyReg (mc6800_reg_a, false);
      mc6800_switchXToAop (&xbases, AOP (IC_RESULT (ic)));
      mc6800_storeRegToAop (mc6800_reg_d, AOP (IC_RESULT (ic)), 0);
      mc6800_freeXBases (&xbases);
      mc6800_pullAccs (pushedaccs);
      goto release;
    }

  acc = mc6800_chooseAcc (ic, MC6800MASK_D);
  pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
  mc6800_setupXBases (&xbases, AOP (IC_LEFT (ic)), NULL, AOP (IC_RESULT (ic)));
  for (offset = 0; offset < size; offset++)
    {
      /* clra clears the carry, so the borrow would be lost */
      if (offset)
        {
          mc6800_emitOpWithAcc ("lda", acc, MODE_IMM, "#0x00");
          mc6800_dirtyReg (acc, false);
        }
      else
        loadRegFromConst (acc, 0);
      mc6800_switchXToAop (&xbases, AOP (IC_LEFT (ic)));
      mc6800_accopWithAop (offset ? "sbc" : "sub", acc, AOP (IC_LEFT (ic)), offset);
      if (maskedtopbyte && offset == size - 1)
        mc6800_emitOpWithAcc ("and", acc, MODE_IMM, "#0x%02x", topbytemask);
      mc6800_switchXToAop (&xbases, AOP (IC_RESULT (ic)));
      mc6800_storeRegToAop (acc, AOP (IC_RESULT (ic)), offset);
    }
  mc6800_freeXBases (&xbases);
  mc6800_pullAccs (pushedaccs);

release:
  /* release the aops */
  mc6800_freeAsmop (IC_RESULT (ic), NULL, ic, true);
  mc6800_freeAsmop (IC_LEFT (ic), NULL, ic, false);
}

/*-----------------------------------------------------------------*/
/* saveRegisters - will look for a call and save the registers     */
/*-----------------------------------------------------------------*/
static bool
saveRegisters (iCode *lic)
{
  int i;
  iCode *ic;

  /* look for call */
  for (ic = lic; ic; ic = ic->next)
    if (ic->op == CALL || ic->op == PCALL)
      break;

  if (!ic)
    {
      fprintf (stderr, "found parameter push with no function call\n");
      return false;
    }

  /* if the registers have been saved already or don't need to be then
     do nothing */
  if (ic->regsSaved)
    return true;
  if (IS_SYMOP (IC_LEFT (ic)) &&
      (IFFUNC_CALLEESAVES (OP_SYMBOL (IC_LEFT (ic))->type) || IFFUNC_ISNAKED (OP_SYM_TYPE (IC_LEFT (ic)))))
    return false;

  if (!regalloc_dry_run)
    ic->regsSaved = 1;
  for (i = A_IDX; i <= B_IDX; i++)
    {
      if (bitVectBitValue (ic->rSurv, i))
        pushReg (mc6800_regWithIdx (i), false);
    }
  return true;
}

/*-----------------------------------------------------------------*/
/* unsaveRegisters - pop the pushed registers                      */
/*-----------------------------------------------------------------*/
static void
unsaveRegisters (iCode *ic)
{
  int i;

  for (i = B_IDX; i >= A_IDX; i--)
    {
      if (bitVectBitValue (ic->rSurv, i))
        pullReg (mc6800_regWithIdx (i));
    }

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
      mc6800_freeReg (size == 1 ? mc6800_reg_b : mc6800_reg_d);
      return;
    }

  mc6800_setupXForAop (AOP (oper));
  for (offset = 0; offset < size; offset++)
    {
      mc6800_loadRegFromAop (acc, mc6800_aop_ret[offset], 0);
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

  /* this is a parameter push: in this case we call
     the routine to find the call and save those
     registers that need to be saved */
  if (!regalloc_dry_run) /* Cost for saving registers is counted at CALL or PCALL */
    saveRegisters (ic);

  /* then do the push */
  mc6800_aopOp (IC_LEFT (ic), ic, false);
  mc6800_setupXForAop (AOP (IC_LEFT (ic)));

  size = AOP_SIZE (IC_LEFT (ic));

  if (AOP_TYPE (IC_LEFT (ic)) == AOP_REG && !IS_AOP_X (AOP (IC_LEFT (ic))))
    {
      while (size--)
        pushReg (AOP (IC_LEFT (ic))->aopu.aop_reg[offset++], true);
      mc6800_freeAsmop (IC_LEFT (ic), NULL, ic, true);
      return;
    }

  acc = mc6800_chooseAcc (ic, MC6800MASK_D);
  if (!mc6800_regDead (acc->rIdx, ic))
    {
      accsave = allocTempAop (1);
      mc6800_storeRegToAop (acc, accsave, 0);
    }

  if (IS_AOP_X (AOP (IC_LEFT (ic))))
    {
      asmop *tmpaop = allocTempAop (2);
      mc6800_storeRegToAop (mc6800_reg_x, tmpaop, 0);
      mc6800_loadRegFromAop (acc, tmpaop, 0);
      pushReg (acc, true);
      mc6800_loadRegFromAop (acc, tmpaop, 1);
      pushReg (acc, true);
      freeTempAop (tmpaop);
    }
  else if (AOP_TYPE (IC_LEFT (ic)) == AOP_STL)
    {
      const char *tmp = allocTemp ();
      int delta = 1 + _G.stackOfs + AOP (IC_LEFT (ic))->aopu.aop_stk + _G.stackPushes;

      mc6800_emitOp ("sts", MODE_DIR, "*%s", tmp);
      mc6800_emitOpWithAcc ("lda", acc, MODE_DIR, "*%s+1", tmp);
      mc6800_emitOpWithAcc ("add", acc, MODE_IMM, "#%d", delta & 0xff);
      mc6800_dirtyReg (acc, false);
      mc6800_useReg (acc);
      pushReg (acc, true);
      mc6800_emitOpWithAcc ("lda", acc, MODE_DIR, "*%s", tmp);
      mc6800_emitOpWithAcc ("adc", acc, MODE_IMM, "#%d", (delta >> 8) & 0xff);
      mc6800_dirtyReg (acc, false);
      mc6800_useReg (acc);
      pushReg (acc, true);
      freeTemp (tmp);
    }
  else
    {
      while (size--)
        {
          mc6800_loadRegFromAop (acc, AOP (IC_LEFT (ic)), offset++);
          pushReg (acc, true);
        }
    }

  if (accsave)
    {
      mc6800_loadRegFromAop (acc, accsave, 0);
      freeTempAop (accsave);
    }
  mc6800_freeAsmop (IC_LEFT (ic), NULL, ic, true);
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
    saveRegisters (ic);

  mc6800_aopOp (left, ic, false);

  wassertl (IC_RIGHT (ic), "IPUSH_VALUE_AT_ADDRESS without right operand");
  wassertl (IS_OP_LITERAL (IC_RIGHT (ic)), "IPUSH_VALUE_AT_ADDRESS with non-literal right operand");
  wassertl (isEqualVal (OP_VALUE (IC_RIGHT (ic)), 0), "IPUSH_VALUE_AT_ADDRESS with non-zero right operand");

  reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_D);
  asmop *accsave = NULL;
  if (!mc6800_regDead (acc->rIdx, ic))
    {
      accsave = allocTempAop (1);
      mc6800_storeRegToAop (acc, accsave, 0);
    }
  asmop *xsave = saveXIfSurv ();

  int size = getSize (operandType (IC_LEFT (ic))->next);
  asmop *derefaop = aopDerefAop (left->aop, 0);

  derefaop->size = size;
  for (int offset = 0; offset < size; offset++)
    {
      mc6800_setupXForAop (derefaop);
      mc6800_loadRegFromAop (acc, derefaop, offset);
      pushReg (acc, true);
    }
  mc6800_freeAsmop (NULL, derefaop, ic, true);
  if (xsave)
    restoreX (xsave);
  else
    mc6800_freeReg (mc6800_reg_x);
  if (accsave)
    {
      mc6800_loadRegFromAop (acc, accsave, 0);
      freeTempAop (accsave);
    }
  mc6800_freeAsmop (IC_LEFT (ic), NULL, ic, true);
}

/*-----------------------------------------------------------------*/
/* genSend - gen code for SEND                                     */
/*-----------------------------------------------------------------*/
static void
genSend (iCode *ic)
{
  reg_info *reg;
  iCode *walk;

  D (emitcode (";", "genSend"));

  if (!regalloc_dry_run)
    saveRegisters (ic);

  mc6800_aopOp (IC_LEFT (ic), ic, false);
  wassert (AOP_SIZE (IC_LEFT (ic)) <= 2);
  reg = AOP_SIZE (IC_LEFT (ic)) == 2 ? mc6800_reg_d : mc6800_aop_pass[ic->argreg - 1]->aopu.aop_reg[0];

  if (!mc6800_regDead (reg->rIdx, ic))
    for (walk = ic->next; walk && walk->op != CALL; walk = walk->next)
      {
        if (IC_LEFT (walk) && !IS_OP_LITERAL (IC_LEFT (walk)))
          {
            UNIMPLEMENTED;
            goto release;
          }
        if (walk->op == PCALL)
          break;
      }

  mc6800_setupXForAop (AOP (IC_LEFT (ic)));
  mc6800_loadRegFromAop (reg, AOP (IC_LEFT (ic)), 0);

release:
  mc6800_freeAsmop (IC_LEFT (ic), NULL, ic, true);
}

/*-----------------------------------------------------------------*/
/* pushbigreturn - emit code to push hidden pointer for struct return */
/*-----------------------------------------------------------------*/
static void
pushbigreturn (iCode *ic, bool regssaved)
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
  if (ic->op == PCALL && IS_ITEMP (IC_LEFT (ic)) && !OP_SYMBOL (IC_LEFT (ic))->isspilt)
    for (int i = 0; i < OP_SYMBOL (IC_LEFT (ic))->nRegs; i++)
      if (OP_SYMBOL (IC_LEFT (ic))->regs[i])
        keep |= OP_SYMBOL (IC_LEFT (ic))->regs[i]->mask;

  acc = mc6800_chooseAcc (ic, (MC6800MASK_D & ~keep) ? (MC6800MASK_D & ~keep) : MC6800MASK_B);
  if ((acc->mask & keep) || !regssaved && !mc6800_regDead (acc->rIdx, ic))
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
      pushReg (acc, false);
      mc6800_emitOpWithAcc ("lda", acc, MODE_DIR, "*%s", tmp);
      mc6800_emitOpWithAcc ("adc", acc, MODE_IMM, "#%d", (delta >> 8) & 0xff);
      pushReg (acc, false);
      freeTemp (tmp);
    }
  else
    {
      mc6800_emitOpWithAcc ("lda", acc, MODE_IMM, "#%s", sym->rname);
      pushReg (acc, false);
      mc6800_emitOpWithAcc ("lda", acc, MODE_IMM, "#>%s", sym->rname);
      pushReg (acc, false);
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

  const bool regssaved = ic->regsSaved || saveRegisters (ic);
  const bool bigreturn = IS_STRUCT (dtype->next);

  if (bigreturn)
    pushbigreturn (ic, regssaved);

  if (IS_LITERAL (getSpec (dtype)))
    mc6800_emitOp ("jsr", MODE_EXT, "0x%04X", (unsigned int) operandLitValueUll (callee));
  else if (pcall)
    {
      mc6800_aopOp (callee, ic, false);
      asmop *derefaop = aopDerefAop (AOP (callee), 0);
      derefaop->size = 1;
      mc6800_freeAsmop (callee, NULL, ic, true);
      mc6800_setupXForAop (derefaop);
      emitOp_o ("jsr", derefaop, 0);
      mc6800_freeAsmop (NULL, derefaop, ic, true);
    }
  else
    {
      symbol *sym = OP_SYMBOL (callee);
      mc6800_emitOp ("jsr", MODE_EXT, "%s", sym->rname[0] ? sym->rname : sym->name);
    }

  mc6800_dirtyReg (mc6800_reg_a, true);
  mc6800_dirtyReg (mc6800_reg_b, true);
  mc6800_dirtyReg (mc6800_reg_x, true);

  if (!bigreturn &&
      ((IS_ITEMP (IC_RESULT (ic)) &&
       (OP_SYMBOL (IC_RESULT (ic))->nRegs || OP_SYMBOL (IC_RESULT (ic))->spildir)) || IS_TRUE_SYMOP (IC_RESULT (ic))))
    {
      if (operandSize (IC_RESULT (ic)) <= 2)
        {
          mc6800_useReg (mc6800_reg_b);
          if (operandSize (IC_RESULT (ic)) > 1)
            mc6800_useReg (mc6800_reg_a);
        }
      mc6800_aopOp (IC_RESULT (ic), ic, false);

      if (operandSize (IC_RESULT (ic)) <= 2)
        assignResultValue (IC_RESULT (ic), NULL);
      else
        {
          reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_D);
          int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);

          assignResultValue (IC_RESULT (ic), acc);
          mc6800_freeReg (acc);
          mc6800_pullAccs (pushedaccs);
        }

      mc6800_freeAsmop (IC_RESULT (ic), NULL, ic, true);
    }

  if (ic->parmBytes + bigreturn * 2)
    pullNull (ic->parmBytes + bigreturn * 2);

  if ((ic->regsSaved || regalloc_dry_run) && !IFFUNC_CALLEESAVES (dtype))
    unsaveRegisters (ic);
}

/*-----------------------------------------------------------------*/
/* resultRemat - result  is rematerializable                       */
/*-----------------------------------------------------------------*/
static int
resultRemat (iCode * ic)
{
  if (SKIP_IC (ic) || ic->op == IFX)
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
  sym_link *ftype;
  iCode *ric = (ic->next && ic->next->op == RECEIVE) ? ic->next : NULL;
  int stackAdjust = sym->stack;
  int accIsFree = sym->recvSize == 0;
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
  ftype = operandType (IC_LEFT (ic));

  _G.param_offset = IS_STRUCT (ftype->next) ? 2 : 0;
  _G.stackOfs = 0;
  _G.stackPushes = 0;
  if (options.debug && !regalloc_dry_run)
    debugFile->writeFrameAddress (NULL, mc6800_reg_sp, 0);

  if (IFFUNC_ISNAKED (ftype))
    {
      emitcode (";", "naked function: no prologue.");
      return;
    }

  if (IFFUNC_ISISR (sym->type))
    {
      symbol *tlbl = newiTempLabel (NULL);

      mc6800_emitOp ("ldx", MODE_IMM, "#___SDCC_mc6800_ret0");
      mc6800_emitLabel (tlbl);
      mc6800_emitOp ("ldaa", MODE_IDX, "0,x");
      mc6800_emitOp ("psha", MODE_INH, "");
      mc6800_emitOp ("inx", MODE_INH, "");
      mc6800_emitOp ("cpx", MODE_IMM, "#___SDCC_mc6800_regs_end");
      mc6800_emitBranch ("bne", tlbl);
      mc6800_dirtyReg (mc6800_reg_a, false);
      mc6800_dirtyReg (mc6800_reg_x, false);
      _G.stackPushes += 26;
      updateCFA ();
    }

  /* For some cases it is worthwhile to perform a RECEIVE iCode */
  /* before setting up the stack frame completely. */
  while (ric && ric->next && ric->next->op == RECEIVE)
    ric = ric->next;
  while (ric && IC_RESULT (ric))
    {
      symbol *rsym = OP_SYMBOL (IC_RESULT (ric));
      int rsymSize = rsym ? getSize (rsym->type) : 0;

      if (rsym->isitmp)
        {
          if (rsym && rsym->regType == REG_CND)
            rsym = NULL;
          if (rsym && (/*rsym->accuse ||*/ rsym->ruonly))
            rsym = NULL;
          if (rsym && (rsym->isspilt || rsym->nRegs == 0) && rsym->usl.spillLoc)
            rsym = rsym->usl.spillLoc;
        }

      /* If the RECEIVE operand immediately spills to the first entry on the  */
      /* stack, we can push it directly rather than use an sp relative store. */
      if (rsym && rsym->onStack && rsym->stack == -_G.stackPushes - rsymSize &&
          !isOperandVolatile (IC_RESULT (ric), false))
        {
          int ofs;

          genLine.lineElement.ic = ric;
          D (emitcode (";     genReceive", ""));
          for (ofs = 0; ofs < rsymSize; ofs++)
            {
              reg_info *reg = mc6800_aop_pass[ofs + (ric->argreg - 1)]->aopu.aop_reg[0];
              pushReg (reg, true);
              if (reg->rIdx == A_IDX)
                {
                  accIsFree = 1;
                  aFree = true;
                }
              else if (reg->rIdx == B_IDX)
                bFree = true;
              stackAdjust--;
            }
          genLine.lineElement.ic = ic;
          ric->generated = 1;
        }
      ric = (ric->prev && ric->prev->op == RECEIVE) ? ric->prev : NULL;
    }

  /* A copy of a received parameter to the top of the stack frame can be pushed, too. */
  if (!regalloc_dry_run && ic->next && ic->next->op == RECEIVE)
    for (iCode *aic = ic->next->next; aic && (aic->op == '=' && !POINTER_SET (aic) || aic->op == CAST); aic = aic->next)
      {
        symbol *dsym = OP_SYMBOL (IC_RESULT (aic));
        int size = getSize (operandType (IC_RESULT (aic)));

        if (IS_ITEMP (IC_RESULT (aic)) && (dsym->isspilt || !dsym->nRegs) && dsym->usl.spillLoc)
          dsym = dsym->usl.spillLoc;
        if (IS_SYMOP (IC_RIGHT (aic)) && dsym == OP_SYMBOL (IC_RIGHT (aic)))
          continue;
        if (!isOperandEqual (IC_RESULT (ic->next), IC_RIGHT (aic)) || isOperandVolatile (IC_RESULT (aic), false) || !dsym->onStack || dsym->stack != -_G.stackPushes - size
            || size != getSize (operandType (IC_RIGHT (aic))))
          break;
        for (int ofs = 0; ofs < size; ofs++, stackAdjust--)
          pushReg (mc6800_aop_pass[ofs + ic->next->argreg - 1]->aopu.aop_reg[0], false);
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
      if (!accIsFree)
        {
          /* Function was passed parameters, so make sure A is preserved */
          asmop *ccslot = newAsmop (AOP_SOF);

          pushReg (mc6800_reg_a, false);
          pushReg (mc6800_reg_a, false);
          mc6800_emitOp ("tpa", MODE_INH, "");
          ccslot->size = 1;
          ccslot->aopu.aop_stk = -_G.stackOfs - 1;
          mc6800_setupXForAop (ccslot);
          mc6800_storeRegToAop (mc6800_reg_a, ccslot, 0);
          mc6800_freeAsmop (NULL, ccslot, ic, true);
          mc6800_emitOp ("sei", MODE_INH, "");
          mc6800_dirtyReg (mc6800_reg_x, false);
          pullReg (mc6800_reg_a);
        }
      else
        {
          /* No passed parameters, so A can be freely modified */
          mc6800_emitOp ("tpa", MODE_INH, "");
          pushReg (mc6800_reg_a, true);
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

  D (emitcode (";     genReceive", ""));
  if (IFFUNC_ISNAKED (sym->type))
    {
      emitcode (";", "naked function: no epilogue.");
      if (options.debug && currFunc && !regalloc_dry_run)
        debugFile->writeEndFunction (currFunc, ic, 0);
      return;
    }

  if (IFFUNC_ISCRITICAL (sym->type))
    {
      if (!IS_VOID (sym->type->next))
        {
          /* Function has return value, so make sure A is preserved */
          asmop *ccslot = newAsmop (AOP_SOF);

          pushReg (mc6800_reg_a, false);
          ccslot->size = 1;
          ccslot->aopu.aop_stk = -_G.stackOfs - 1;
          mc6800_setupXForAop (ccslot);
          mc6800_loadRegFromAop (mc6800_reg_a, ccslot, 0);
          mc6800_freeAsmop (NULL, ccslot, ic, true);
          mc6800_emitOp ("tap", MODE_INH, "");
          mc6800_dirtyReg (mc6800_reg_x, false);
          pullReg (mc6800_reg_a);
          pullNull (1);
        }
      else
        {
          /* Function returns void, so A can be freely modified */
          pullReg (mc6800_reg_a);
          mc6800_emitOp ("tap", MODE_INH, "");
        }
    }

  if (IFFUNC_ISREENT (sym->type) || options.stackAuto)
    {
    }

  if (sym->stack)
    {
      _G.stackPushes += sym->stack;
      if (IFFUNC_ISISR (sym->type))
        adjustStack (sym->stack);
      else
        {
          int returnSize = IS_VOID (sym->type->next) || IS_STRUCT (sym->type->next) ? 0 : getSize (sym->type->next);
          adjustStackFrame (sym->stack, returnSize != 2, returnSize != 1 && returnSize != 2);
        }
    }


  if ((IFFUNC_ISREENT (sym->type) || options.stackAuto))
    {
    }

  if (IFFUNC_ISISR (sym->type))
    {
      symbol *tlbl = newiTempLabel (NULL);

      mc6800_emitOp ("ldx", MODE_IMM, "#___SDCC_mc6800_regs_end");
      mc6800_emitLabel (tlbl);
      mc6800_emitOp ("dex", MODE_INH, "");
      mc6800_emitOp ("pula", MODE_INH, "");
      mc6800_emitOp ("staa", MODE_IDX, "0,x");
      mc6800_emitOp ("cpx", MODE_IMM, "#___SDCC_mc6800_ret0");
      mc6800_emitBranch ("bne", tlbl);
      _G.stackPushes -= 26;

      /* if debug then send end of function */
      if (options.debug && currFunc && !regalloc_dry_run)
        {
          debugFile->writeEndFunction (currFunc, ic, 1);
        }

      mc6800_emitOp ("rti", MODE_INH, "");
    }
  else
    {
      /* if debug then send end of function */
      if (options.debug && currFunc && !regalloc_dry_run)
        {
          debugFile->writeEndFunction (currFunc, ic, 1);
        }

      mc6800_emitOp ("rts", MODE_INH, "");
    }
}

/* Pass the source in REGTEMP2, destination in X and byte count in D. */
static void
genStructReturn (iCode *ic, unsigned int size)
{
  operand *left = IC_LEFT (ic);
  asmop *source = AOP (left);
  wassertl (_G.tempOfs == 0, "structure copy needs free REGTEMP slots");
  asmop *srcptr = allocTempAop (2);

  if (source->type == AOP_SOF)
    {
      asmop *address = newAsmop (AOP_STL);
      address->size = 2;
      address->aopu.aop_stk = source->aopu.aop_stk;
      loadXFromStl (ic, address);
      mc6800_freeAsmop (NULL, address, ic, true);
    }
  else
    {
      wassertl (source->type == AOP_DIR || source->type == AOP_EXT, "structure return source has no address");
      loadRegFromImm (mc6800_reg_x, source->aopu.aop_dir);
    }

  mc6800_storeRegToAop (mc6800_reg_x, srcptr, 0);
  mc6800_freeReg (mc6800_reg_x);

  asmop *retaddr = newAsmop (AOP_SOF);
  retaddr->size = 2;
  retaddr->aopu.aop_stk = 2;
  mc6800_setupXForAop (retaddr);
  mc6800_loadRegFromAop (mc6800_reg_x, retaddr, 0);
  mc6800_freeAsmop (NULL, retaddr, ic, true);
  loadRegFromConst (mc6800_reg_d, size);

  wassertl (_G.tempOfs == 1, "structure copy overlaps live REGTEMP slots");
  mc6800_emitOp ("jsr", MODE_EXT, "___mc6800_copy_struct");
  freeTempAop (srcptr);
  mc6800_dirtyReg (mc6800_reg_a, true);
  mc6800_dirtyReg (mc6800_reg_b, true);
  mc6800_dirtyReg (mc6800_reg_x, true);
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
      mc6800_freeAsmop (IC_LEFT (ic), NULL, ic, true);
      goto jumpret;
    }

  if (size <= 2)
    {
      mc6800_setupXForAop (AOP (IC_LEFT (ic)));
      mc6800_loadRegFromAop (size == 1 ? mc6800_reg_b : mc6800_reg_d, AOP (IC_LEFT (ic)), 0);
    }
  else
    {
      acc = mc6800_chooseAcc (ic, MC6800MASK_D);
      pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
      mc6800_setupXForAop (AOP (IC_LEFT (ic)));
      for (offset = 0; offset < size; offset++)
        {
          mc6800_loadRegFromAop (acc, AOP (IC_LEFT (ic)), offset);
          mc6800_storeRegToAop (acc, mc6800_aop_ret[offset], 0);
        }
      mc6800_pullAccs (pushedaccs);
    }

  mc6800_freeAsmop (IC_LEFT (ic), NULL, ic, true);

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
  mc6800_dirtyReg (mc6800_reg_x, false);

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

  mc6800_setupXForAop (AOP (IC_RESULT (ic)));
  mc6800_rmwWithAop ("inc", AOP (IC_RESULT (ic)), 0);
  mc6800_freeAsmop (IC_RESULT (ic), NULL, ic, true);
  mc6800_freeAsmop (left, NULL, ic, true);
  return true;
}

static bool
genPlusIncr2 (iCode * ic)
{
  int pushedaccs = 0;
  operand *left = IC_LEFT (ic);
  operand *right = IC_RIGHT (ic);
  asmop *result;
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

  tlbl = regalloc_dry_run ? 0 : newiTempLabel (NULL);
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
  cycles = regalloc_dry_run_cost_cycles;
  mc6800_rmwWithAop ("inc", result, 1);
  regalloc_dry_run_cost_cycles = cycles;
  if (!regalloc_dry_run)
    mc6800_emitLabel (tlbl);
  mc6800_pullAccs (pushedaccs);

release:
  mc6800_freeAsmop (IC_RESULT (ic), NULL, ic, true);
  mc6800_freeAsmop (right, NULL, ic, true);
  mc6800_freeAsmop (left, NULL, ic, true);
  return true;
}

static bool
genPlusIncrMANY (iCode * ic)
{
  int pushedaccs = 0;
  operand *left = IC_LEFT (ic);
  operand *right = IC_RIGHT (ic);
  asmop *result;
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
  tlbl = regalloc_dry_run ? 0 : newiTempLabel (NULL);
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
  cycles = regalloc_dry_run_cost_cycles;
  for (offset = 1; offset < size; offset++)
    {
      mc6800_rmwWithAop ("inc", result, offset);
      if (offset + 1 < size)
        mc6800_emitBranch ("bne", tlbl);
    }
  regalloc_dry_run_cost_cycles = cycles;
  if (!regalloc_dry_run)
    mc6800_emitLabel (tlbl);
  mc6800_pullAccs (pushedaccs);

  mc6800_freeAsmop (IC_RESULT (ic), NULL, ic, true);
  mc6800_freeAsmop (right, NULL, ic, true);
  mc6800_freeAsmop (left, NULL, ic, true);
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
  mc6800_pullAccs (pushedaccs);

  mc6800_freeAsmop (IC_RESULT (ic), NULL, ic, true);
  mc6800_freeAsmop (IC_RIGHT (ic), NULL, ic, true);
  mc6800_freeAsmop (IC_LEFT (ic), NULL, ic, true);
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
          mc6800_useReg (mc6800_reg_a);
        }
      tmpaop = allocTempAop (2);
      delta = 1 + _G.stackOfs + stl->aopu.aop_stk + _G.stackPushes;
      emitOpw_o ("sts", tmpaop, 0);
      accopwWithAop ("add", "adc", tmpaop);
      mc6800_emitOp ("addb", MODE_IMM, "#%d", delta & 0xff);
      mc6800_emitOp ("adca", MODE_IMM, "#%d", (delta >> 8) & 0xff);
      mc6800_dirtyReg (mc6800_reg_a, false);
      mc6800_dirtyReg (mc6800_reg_b, false);
      if (IS_AOP_X (result))
        {
          mc6800_storeRegToAop (mc6800_reg_d, tmpaop, 0);
          emitOpw_o ("ldx", tmpaop, 0);
          mc6800_dirtyReg (mc6800_reg_x, false);
          freeTempAop (tmpaop);
        }
      else
        {
          freeTempAop (tmpaop);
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
      accopwWithAop ("add", "adc", rightOp);
    }
  if (topbytemask != 0xff)
    mc6800_emitOp ("anda", MODE_IMM, "#0x%02x", topbytemask);
  mc6800_switchXToAop (&xbases, result);
  mc6800_storeRegToAop (mc6800_reg_d, result, 0);
  mc6800_freeXBases (&xbases);

  mc6800_pullAccs (pushedaccs);

release:
  mc6800_freeAsmop (IC_RESULT (ic), NULL, ic, true);
  mc6800_freeAsmop (IC_RIGHT (ic), NULL, ic, true);
  mc6800_freeAsmop (IC_LEFT (ic), NULL, ic, true);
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
          mc6800_dirtyReg (reg, false);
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
  mc6800_freeAsmop (IC_RESULT (ic), NULL, ic, true);
  mc6800_freeAsmop (IC_RIGHT (ic), NULL, ic, true);
  mc6800_freeAsmop (IC_LEFT (ic), NULL, ic, true);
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

  mc6800_setupXForAop (AOP (IC_RESULT (ic)));
  mc6800_rmwWithAop ("dec", AOP (IC_RESULT (ic)), 0);
  if (ifx)
    mc6800_genIfxJump (ifx, "a");
  mc6800_freeAsmop (IC_LEFT (ic), NULL, ic, true);
  mc6800_freeAsmop (IC_RESULT (ic), NULL, ic, true);
  return true;
}

static bool
genMinusDec2 (iCode *ic, iCode *ifx)
{
  int pushedaccs;
  asmop *result;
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

  if (icount == 1)
    {
      tlbl = regalloc_dry_run ? 0 : newiTempLabel (NULL);
      mc6800_setupXForAop (result);
      mc6800_rmwWithAop ("tst", result, 0);
      mc6800_emitBranch ("bne", tlbl);
      cycles = regalloc_dry_run_cost_cycles;
      mc6800_rmwWithAop ("dec", result, 1);
      regalloc_dry_run_cost_cycles = cycles;
      if (!regalloc_dry_run)
        mc6800_emitLabel (tlbl);
      mc6800_rmwWithAop ("dec", result, 0);
      goto release;
    }

  tlbl = regalloc_dry_run ? 0 : newiTempLabel (NULL);
  mc6800_setupXForAop (result);
  pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_A);
  mc6800_loadRegFromAop (mc6800_reg_a, result, 0);
  mc6800_accopWithAop ("sub", mc6800_reg_a, AOP (IC_RIGHT (ic)), 0);
  mc6800_storeRegToAop (mc6800_reg_a, result, 0);
  mc6800_emitBranch ("bcc", tlbl);
  cycles = regalloc_dry_run_cost_cycles;
  mc6800_rmwWithAop ("dec", result, 1);
  regalloc_dry_run_cost_cycles = cycles;
  if (!regalloc_dry_run)
    mc6800_emitLabel (tlbl);
  mc6800_pullAccs (pushedaccs);

release:
  mc6800_freeAsmop (IC_LEFT (ic), NULL, ic, true);
  mc6800_freeAsmop (IC_RIGHT (ic), NULL, ic, true);
  mc6800_freeAsmop (IC_RESULT (ic), NULL, ic, true);
  if (ifx)
    genmc6800iCode (ifx, true);
  return true;
}

static bool
genMinusDecMANY (iCode * ic)
{
  int pushedaccs = 0;
  asmop *result;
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
    tlbl[offset] = regalloc_dry_run ? 0 : newiTempLabel (NULL);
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
  cycles = regalloc_dry_run_cost_cycles;
  for (offset = 1; offset < size - 1; offset++)
    {
      mc6800_rmwWithAop ("tst", result, offset);
      mc6800_emitBranch ("bne", tlbl[offset]);
    }
  mc6800_rmwWithAop ("dec", result, size - 1);
  for (offset = size - 2; offset > 0; offset--)
    {
      if (!regalloc_dry_run)
        mc6800_emitLabel (tlbl[offset]);
      mc6800_rmwWithAop ("dec", result, offset);
    }
  regalloc_dry_run_cost_cycles = cycles;
  if (!regalloc_dry_run)
    mc6800_emitLabel (tlbl[0]);
  if (icount == 1)
    mc6800_rmwWithAop ("dec", result, 0);
  mc6800_pullAccs (pushedaccs);

  mc6800_freeAsmop (IC_LEFT (ic), NULL, ic, true);
  mc6800_freeAsmop (IC_RIGHT (ic), NULL, ic, true);
  mc6800_freeAsmop (IC_RESULT (ic), NULL, ic, true);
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

  if (IS_AOP_A (rightOp) || IS_AOP_B (rightOp))
    {
      pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_A | (IS_AOP_A (rightOp) && !IS_AOP_B (leftOp) ? MC6800MASK_B : 0));
      if (IS_AOP_A (rightOp) && IS_AOP_B (leftOp))
        {
          mc6800_emitOp ("nega", MODE_INH, "");
          mc6800_emitOp ("aba", MODE_INH, "");
          mc6800_dirtyReg (mc6800_reg_a, false);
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
        {
          mc6800_emitOp ("tab", MODE_INH, "");
          mc6800_useReg (mc6800_reg_b);
        }
      mc6800_setupXBases (&xbases, leftOp, NULL, result);
      mc6800_switchXToAop (&xbases, leftOp);
      mc6800_loadRegFromAop (mc6800_reg_a, leftOp, 0);
      mc6800_emitOp ("sba", MODE_INH, "");
      mc6800_dirtyReg (mc6800_reg_a, false);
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
  mc6800_freeAsmop (IC_LEFT (ic), NULL, ic, true);
  mc6800_freeAsmop (IC_RIGHT (ic), NULL, ic, true);
  mc6800_freeAsmop (IC_RESULT (ic), NULL, ic, true);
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

  if (IS_AOP_WITH_A (rightOp))
    mc6800_useReg (mc6800_reg_a);
  if (IS_AOP_WITH_B (rightOp))
    mc6800_useReg (mc6800_reg_b);
  mc6800_setupXBases (&xbases, leftOp, rightOp, AOP (IC_RESULT (ic)));

  if (rightOp->type == AOP_STL && leftOp->type == AOP_STL)
    {
      loadRegFromConst (mc6800_reg_d, leftOp->aopu.aop_stk - rightOp->aopu.aop_stk);
    }
  else if (rightOp->type == AOP_STL)
    {
      asmop *tmpaop;
      int delta;

      mc6800_switchXToAop (&xbases, leftOp);
      mc6800_loadRegFromAop (mc6800_reg_d, leftOp, 0);
      tmpaop = allocTempAop (2);
      delta = 1 + _G.stackOfs + rightOp->aopu.aop_stk + _G.stackPushes;
      emitOpw_o ("sts", tmpaop, 0);
      accopwWithAop ("sub", "sbc", tmpaop);
      mc6800_emitOp ("subb", MODE_IMM, "#%d", delta & 0xff);
      mc6800_emitOp ("sbca", MODE_IMM, "#%d", (delta >> 8) & 0xff);
      freeTempAop (tmpaop);
    }
  else if (leftOp->type == AOP_STL && IS_AOP_D (rightOp))
    {
      asmop *tmpaop;
      int delta;

      tmpaop = allocTempAop (2);
      delta = 1 + _G.stackOfs + leftOp->aopu.aop_stk + _G.stackPushes;
      emitOpw_o ("sts", tmpaop, 0);
      mc6800_emitOp ("coma", MODE_INH, "");
      mc6800_emitOp ("comb", MODE_INH, "");
      accopwWithAop ("adc", "adc", tmpaop);
      mc6800_emitOp ("addb", MODE_IMM, "#%d", delta & 0xff);
      mc6800_emitOp ("adca", MODE_IMM, "#%d", (delta >> 8) & 0xff);
      freeTempAop (tmpaop);
    }
  else if (leftOp->type == AOP_STL)
    {
      mc6800_loadRegFromAop (mc6800_reg_d, leftOp, 0);
      mc6800_switchXToAop (&xbases, rightOp);
      accopwWithAop ("sub", "sbc", rightOp);
    }
  else if (IS_AOP_D (rightOp))
    {
      mc6800_switchXToAop (&xbases, leftOp);
      mc6800_emitOp ("coma", MODE_INH, "");
      mc6800_emitOp ("comb", MODE_INH, "");
      accopwWithAop ("adc", "adc", leftOp);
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
          accopwWithAop ("sub", "sbc", rightOp);
        }
    }
  if (topbytemask != 0xff)
    mc6800_emitOp ("anda", MODE_IMM, "#0x%02x", topbytemask);
  mc6800_switchXToAop (&xbases, AOP (IC_RESULT (ic)));
  mc6800_storeRegToAop (mc6800_reg_d, AOP (IC_RESULT (ic)), 0);
  mc6800_freeXBases (&xbases);

  mc6800_pullAccs (pushedaccs);

  mc6800_freeAsmop (IC_LEFT (ic), NULL, ic, true);
  mc6800_freeAsmop (IC_RIGHT (ic), NULL, ic, true);
  mc6800_freeAsmop (IC_RESULT (ic), NULL, ic, true);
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
          mc6800_dirtyReg (reg, false);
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
  mc6800_freeAsmop (IC_LEFT (ic), NULL, ic, true);
  mc6800_freeAsmop (IC_RIGHT (ic), NULL, ic, true);
  mc6800_freeAsmop (IC_RESULT (ic), NULL, ic, true);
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
  symbol *tlbl = (regalloc_dry_run ? 0 : newiTempLabel (NULL));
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
  if (!regalloc_dry_run)
    {
      mc6800_emitLabel (tlbl);
      /* tlbl, with X unchanged. */
      _G.xPointer = xPointer;
    }

  /* mark the icode as generated */
  ic->generated = 1;
}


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
  mc6800_freeReg (reg);
  mc6800_freeAsmop (right, NULL, ic, false);
  mc6800_freeAsmop (left, NULL, ic, false);

  if (ifx)
    {
      symbol *tlbl = (regalloc_dry_run ? 0 : newiTempLabel (NULL));

      mc6800_pullAccs (pushedaccs);
      mc6800_freeAsmop (IC_RESULT (ic), NULL, ic, true);
      mc6800_emitBranch (branchInstCmp (opcode, sign), tlbl);
      mc6800_emitBranch ("jmp", IC_TRUE (ifx) ? IC_TRUE (ifx) : IC_FALSE (ifx));
      if (!regalloc_dry_run)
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
          symbol *tlbl1 = (regalloc_dry_run ? 0 : newiTempLabel (NULL));
          symbol *tlbl2 = (regalloc_dry_run ? 0 : newiTempLabel (NULL));

          mc6800_emitBranch (branchInstCmp (opcode, sign), tlbl1);
          loadRegFromConst (reg, 0);
          mc6800_emitBranch ("bra", tlbl2);
          if (!regalloc_dry_run)
            mc6800_emitLabel (tlbl1);
          mc6800_dirtyReg (reg, false);
          loadRegFromConst (reg, 1);
          if (!regalloc_dry_run)
            mc6800_emitLabel (tlbl2);
        }
      mc6800_dirtyReg (reg, false);
      mc6800_setupXForAop (AOP (IC_RESULT (ic)));
      storeRegToFullAop (reg, AOP (IC_RESULT (ic)), false);
      mc6800_pullAccs (pushedaccs);
      mc6800_freeAsmop (IC_RESULT (ic), NULL, ic, true);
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
  if (!IS_AOP_D (AOP (left)))
    {
      mc6800_setupXForAop (AOP (left));
      mc6800_loadRegFromAop (mc6800_reg_d, AOP (left), 0);
    }

  asmop *tmpaop = allocTempAop (2);
  emitOpw_o ("sts", tmpaop, 0);
  accopwWithAop ("sub", "sbc", tmpaop);
  freeTempAop (tmpaop);

  /* A borrow from p - SP also means p < SP + limit. */
  if (limit)
    {
      symbol *done = regalloc_dry_run ? NULL : newiTempLabel (NULL);

      mc6800_emitBranch ("bcs", done);
      genCmp2Literal (limit, false);
      if (!regalloc_dry_run)
        mc6800_emitLabel (done);
    }

  mc6800_freeReg (mc6800_reg_d);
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
      accopwWithAop ("sub", "sbc", right);
    }
  mc6800_freeXBases (&xbases);
  if (!dLive)
    mc6800_freeReg (mc6800_reg_d);
}

static void
genCmp2JumpIfTrue (iCode *ic, int opcode, int sign, symbol *if_true)
{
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
      unsigned int limit = 1 + _G.stackOfs + AOP (right)->aopu.aop_stk + _G.stackPushes;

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
                  mc6800_freeReg (mc6800_reg_a);
                }
              genCmp2Literal (limit, sign);
              goto branch_on_flags;
            }
        }
      else if (IS_AOP_D (lhs)
               && !mc6800_regDead (A_IDX, ic) && !mc6800_regDead (B_IDX, ic)
               && (rhs->type == AOP_LIT || rhs->type == AOP_DIR || rhs->type == AOP_EXT))
        {
          if_next = regalloc_dry_run ? NULL : newiTempLabel (NULL);
          symbol *falseLabel = regalloc_dry_run ? NULL : newiTempLabel (NULL);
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
          if (!regalloc_dry_run)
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
              int base = _G.stackOfs + _G.stackPushes;
              exchange = (regalloc_dry_run && !mc6800_far_frame)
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
      mc6800_freeReg (mc6800_reg_d);
      goto branch_on_flags;
    }

  if (dLive)
    {
      pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_D);
      if (IS_AOP_D (AOP (right)))
        {
          asmop *tmpaop = allocTempAop (2);

          mc6800_storeRegToAop (mc6800_reg_d, tmpaop, 0);
          mc6800_setupXForAop (AOP (left));
          mc6800_loadRegFromAop (mc6800_reg_d, AOP (left), 0);
          accopwWithAop ("sub", "sbc", tmpaop);
          freeTempAop (tmpaop);
          goto branch_on_flags;
        }
    }

  genCmp2Sub (AOP (left), AOP (right), dLive, opcode == '<' || opcode == GE_OP, limit, sign);

branch_on_flags:
  if_next = regalloc_dry_run ? NULL : newiTempLabel (NULL);
  mc6800_pullAccs (pushedaccs);

  if (opcode == '>' || opcode == LE_OP)
    {
      symbol *falseLabel = regalloc_dry_run ? NULL : newiTempLabel (NULL);
      bool greater = opcode == '>';

      mc6800_emitBranch (branchInstCmp ('<', sign), greater ? falseLabel : if_next);
      mc6800_emitBranch (branchInstCmp ('>', sign), greater ? if_next : falseLabel);
      mc6800_emitOp ("tstb", MODE_INH, "");
      mc6800_emitBranch (greater ? "bne" : "beq", if_next);
      if (!regalloc_dry_run)
        mc6800_emitLabel (falseLabel);
    }
  else
    mc6800_emitBranch (branchInstCmp (opcode, sign), if_next);

emit_result:
  mc6800_emitBranch ("jmp", if_true);
  if (!regalloc_dry_run)
    mc6800_emitLabel (if_next);
  return;

constant_result:
  if (!cond)
    mc6800_emitBranch ("jmp", if_true);
}

static void
genCmp2Value (iCode *ic, int opcode, int sign)
{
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
      unsigned int limit = 1 + _G.stackOfs + AOP (right)->aopu.aop_stk + _G.stackPushes;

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
                  mc6800_freeReg (mc6800_reg_a);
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
          if_true = regalloc_dry_run ? NULL : newiTempLabel (NULL);
          symbol *falseLabel = regalloc_dry_run ? NULL : newiTempLabel (NULL);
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
          if (!regalloc_dry_run)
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
              int base = _G.stackOfs + _G.stackPushes;
              exchange = (regalloc_dry_run && !mc6800_far_frame)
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
      mc6800_freeReg (mc6800_reg_d);
      goto branch_on_flags;
    }

  if (dLive)
    {
      pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_D);
      if (IS_AOP_D (AOP (right)))
        {
          asmop *tmpaop = allocTempAop (2);

          mc6800_storeRegToAop (mc6800_reg_d, tmpaop, 0);
          mc6800_setupXForAop (AOP (left));
          mc6800_loadRegFromAop (mc6800_reg_d, AOP (left), 0);
          accopwWithAop ("sub", "sbc", tmpaop);
          freeTempAop (tmpaop);
          goto branch_on_flags;
        }
    }

  genCmp2Sub (AOP (left), AOP (right), dLive, opcode == '<' || opcode == GE_OP, limit, sign);

branch_on_flags:
  if (!sign && (opcode == '<' || opcode == GE_OP))
    goto carry_value;

  if_true = regalloc_dry_run ? NULL : newiTempLabel (NULL);
  if (opcode == '>' || opcode == LE_OP)
    {
      symbol *falseLabel = regalloc_dry_run ? NULL : newiTempLabel (NULL);
      bool greater = opcode == '>';

      mc6800_emitBranch (branchInstCmp ('<', sign), greater ? falseLabel : if_true);
      mc6800_emitBranch (branchInstCmp ('>', sign), greater ? if_true : falseLabel);
      mc6800_emitOp ("tstb", MODE_INH, "");
      mc6800_emitBranch (greater ? "bne" : "beq", if_true);
      if (!regalloc_dry_run)
        mc6800_emitLabel (falseLabel);
    }
  else
    mc6800_emitBranch (branchInstCmp (opcode, sign), if_true);

value_from_branches:
  {
    symbol *end = regalloc_dry_run ? NULL : newiTempLabel (NULL);

    loadRegFromConst (acc, 0);
    mc6800_emitBranch ("bra", end);
    if (!regalloc_dry_run)
      mc6800_emitLabel (if_true);
    mc6800_dirtyReg (acc, false);
    loadRegFromConst (acc, 1);
    if (!regalloc_dry_run)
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
  loadRegFromConst (acc, cond);

store_value:
  mc6800_dirtyReg (acc, false);
  mc6800_setupXForAop (AOP (result));
  storeRegToFullAop (acc, AOP (result), false);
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

  mc6800_freeAsmop (IC_RIGHT (ic), NULL, ic, false);
  mc6800_freeAsmop (IC_LEFT (ic), NULL, ic, false);
  mc6800_freeAsmop (result, NULL, ic, true);
}

static void
genCmpMANY (iCode * ic, iCode * ifx, int opcode, int sign)
{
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
      mc6800_freeReg (reg);
      offset++;
      sub = "sbc";
    }
  mc6800_freeAsmop (right, NULL, ic, false);
  mc6800_freeAsmop (left, NULL, ic, false);

  if (ifx)
    {
      symbol *tlbl = (regalloc_dry_run ? 0 : newiTempLabel (NULL));

      mc6800_pullAccs (pushedaccs);
      mc6800_freeAsmop (IC_RESULT (ic), NULL, ic, true);
      mc6800_emitBranch (branchInstCmp (opcode, sign), tlbl);
      mc6800_emitBranch ("jmp", IC_TRUE (ifx) ? IC_TRUE (ifx) : IC_FALSE (ifx));
      if (!regalloc_dry_run)
        mc6800_emitLabel (tlbl);

      ifx->generated = 1;
    }
  else
    {
      symbol *tlbl1 = (regalloc_dry_run ? 0 : newiTempLabel (NULL));
      symbol *tlbl2 = (regalloc_dry_run ? 0 : newiTempLabel (NULL));

      reg = acc;
      mc6800_emitBranch (branchInstCmp (opcode, sign), tlbl1);
      loadRegFromConst (reg, 0);
      mc6800_emitBranch ("bra", tlbl2);
      if (!regalloc_dry_run)
        mc6800_emitLabel (tlbl1);
      mc6800_dirtyReg (reg, false);
      loadRegFromConst (reg, 1);
      if (!regalloc_dry_run)
        mc6800_emitLabel (tlbl2);
      mc6800_dirtyReg (reg, false);
      mc6800_switchXToAop (&xbases, AOP (IC_RESULT (ic)));
      storeRegToFullAop (reg, AOP (IC_RESULT (ic)), false);
      mc6800_pullAccs (pushedaccs);
      mc6800_freeAsmop (IC_RESULT (ic), NULL, ic, true);
    }

  mc6800_freeXBases (&xbases);
}

/*------------------------------------------------------------------*/
/* genCmp :- greater or less than (and maybe with equal) comparison */
/*------------------------------------------------------------------*/
static void
genCmp (iCode * ic, iCode * ifx)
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
static void
genCmpEQorNE (iCode * ic, iCode * ifx)
{
  operand *left, *right, *result;
  int opcode;
  int size, offset = 0;
  symbol *jlbl = NULL;
  symbol *tlbl_NE = NULL;
  symbol *tlbl_EQ = NULL;
  bool needpulla = false;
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
      mc6800_freeAsmop (right, NULL, ic, false);
      mc6800_freeAsmop (left, NULL, ic, false);
      mc6800_freeAsmop (result, NULL, ic, true);
      return;
    }
  if (AOP_TYPE (left) == AOP_STL && AOP_SIZE (right) != 2)
    {
      UNIMPLEMENTED;
      mc6800_freeAsmop (right, NULL, ic, false);
      mc6800_freeAsmop (left, NULL, ic, false);
      mc6800_freeAsmop (result, NULL, ic, true);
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
      emitOpw_o ("cpx", AOP (right), 0);
      if (mc6800_regDead (X_IDX, ic))
        mc6800_freeReg (mc6800_reg_x);
    }
  else if (AOP_TYPE (left) == AOP_STL)
    {
      int k = _G.stackOfs + AOP (left)->aopu.aop_stk + _G.stackPushes;
      int liveaccs = !mc6800_regDead (A_IDX, ic) + !mc6800_regDead (B_IDX, ic);

      if (IS_AOP_D (AOP (right))
          && (!mc6800_regDead (X_IDX, ic) || k < 0
              || codeCost (7 + k, 17 + 4 * k, ic) >= codeCost (12 + 2 * liveaccs, 19 + 8 * liveaccs, ic)))
        {
          int pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_D);
          symbol *tlbl = (regalloc_dry_run ? 0 : newiTempLabel (NULL));
          int delta = 1 + _G.stackOfs + AOP (left)->aopu.aop_stk + _G.stackPushes;
          asmop *tmpaop = allocTempAop (2);

          emitOpw_o ("sts", tmpaop, 0);
          accopwWithAop ("sub", "sbc", tmpaop);
          mc6800_emitOp ("cmpb", MODE_IMM, "#%d", delta & 0xff);
          mc6800_emitBranch ("bne", tlbl);
          mc6800_emitOp ("cmpa", MODE_IMM, "#%d", (delta >> 8) & 0xff);
          if (!regalloc_dry_run)
            mc6800_emitLabel (tlbl);
          freeTempAop (tmpaop);
          mc6800_pullAccs (pushedaccs);
        }
      else if (mc6800_regDead (X_IDX, ic))
        {
          asmop *cmpaop = AOP (right);

          if (AOP_TYPE (right) != AOP_DIR && AOP_TYPE (right) != AOP_EXT
              && AOP_TYPE (right) != AOP_IMMD && AOP_TYPE (right) != AOP_LIT)
            {
              cmpaop = allocTempAop (2);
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
          loadXFromStl (ic, AOP (left));
          emitOpw_o ("cpx", cmpaop, 0);
          if (cmpaop != AOP (right))
            freeTempAop (cmpaop);
          mc6800_freeReg (mc6800_reg_x);
        }
      else
        {
          int pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_D);

          mc6800_loadRegFromAop (mc6800_reg_d, AOP (left), 0);
          if (IS_AOP_X (AOP (right)))
            {
              asmop *tmpaop = allocTempAop (2);

              mc6800_storeRegToAop (mc6800_reg_d, tmpaop, 0);
              emitOpw_o ("cpx", tmpaop, 0);
              freeTempAop (tmpaop);
            }
          else
            {
              symbol *tlbl = (regalloc_dry_run ? 0 : newiTempLabel (NULL));

              mc6800_setupXForAop (AOP (right));
              mc6800_accopWithAop ("cmp", mc6800_reg_b, AOP (right), 0);
              mc6800_emitBranch ("bne", tlbl);
              mc6800_setupXForAop (AOP (right));
              mc6800_accopWithAop ("cmp", mc6800_reg_a, AOP (right), 1);
              if (!regalloc_dry_run)
                mc6800_emitLabel (tlbl);
            }
          mc6800_pullAccs (pushedaccs);
        }
    }
  else if (IS_AOP_D (AOP (left)) && IS_AOP_X (AOP (right)))
    {
      asmop *tmpaop = allocTempAop (2);
      mc6800_storeRegToAop (mc6800_reg_d, tmpaop, 0);
      emitOpw_o ("cpx", tmpaop, 0);
      freeTempAop (tmpaop);
    }
  else
    {
      symbol *tlbl_pull = NULL;

      if (!ifx
          || AOP_TYPE (left) != AOP_REG
          || (AOP (left)->regmask & ~MC6800MASK_D))
        needpulla = mc6800_pushLiveAccs (ic, MC6800MASK_A);
      if (ifx && needpulla && !regalloc_dry_run)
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
              if (!tlbl_pull && !tlbl_NE && !regalloc_dry_run)
                tlbl_NE = newiTempLabel (NULL);
              mc6800_emitBranch ("bne", tlbl_pull ? tlbl_pull : tlbl_NE);
            }
          offset++;
          }
      if (ifx && needpulla)
        {
          if (!regalloc_dry_run)
            mc6800_emitLabel (tlbl_pull);
          pullReg (mc6800_reg_a);
        }
    }
  mc6800_freeAsmop (right, NULL, ic, false);
  mc6800_freeAsmop (left, NULL, ic, false);

  if (ifx)
    {
      mc6800_freeAsmop (result, NULL, ic, true);

      if (opcode == EQ_OP)
        {
          if (!tlbl_EQ && !regalloc_dry_run)
            tlbl_EQ = newiTempLabel (NULL);
          mc6800_emitBranch ("beq", tlbl_EQ);
          if (tlbl_NE)
            mc6800_emitLabel (tlbl_NE);
          mc6800_emitBranch ("jmp", jlbl);
          if (!regalloc_dry_run)
            mc6800_emitLabel (tlbl_EQ);
        }
      else
        {
          if (!tlbl_NE && !regalloc_dry_run)
            tlbl_NE = newiTempLabel (NULL);
          mc6800_emitBranch ("bne", tlbl_NE);
          mc6800_emitBranch ("jmp", jlbl);
          if (!regalloc_dry_run)
            mc6800_emitLabel (tlbl_NE);
        }

      /* mark the icode as generated */
      ifx->generated = 1;
    }
  else
    {
      symbol *tlbl = (regalloc_dry_run ? 0 : newiTempLabel (NULL));

      if (acc == mc6800_reg_a && !needpulla)
        needpulla = pushRegIfSurv (mc6800_reg_a);
      if (opcode == EQ_OP)
        {
          if (!tlbl_EQ && !regalloc_dry_run)
            tlbl_EQ = newiTempLabel (NULL);
          mc6800_emitBranch ("beq", tlbl_EQ);
          if (tlbl_NE)
            mc6800_emitLabel (tlbl_NE);
          mc6800_dirtyReg (acc, false);
          loadRegFromConst (acc, 0);
          mc6800_emitBranch ("bra", tlbl);
          if (!regalloc_dry_run)
            mc6800_emitLabel (tlbl_EQ);
          mc6800_dirtyReg (acc, false);
          loadRegFromConst (acc, 1);
        }
      else
        {
          if (!tlbl_NE && !regalloc_dry_run)
            tlbl_NE = newiTempLabel (NULL);
          mc6800_emitBranch ("bne", tlbl_NE);
          loadRegFromConst (acc, 0);
          mc6800_emitBranch ("bra", tlbl);
          if (!regalloc_dry_run)
            mc6800_emitLabel (tlbl_NE);
          mc6800_dirtyReg (acc, false);
          loadRegFromConst (acc, 1);
        }

      if (!regalloc_dry_run)
        mc6800_emitLabel (tlbl);
      mc6800_dirtyReg (acc, false);
      mc6800_reg_x->aop = NULL;
      mc6800_switchXToAop (&xbases, AOP (result));
      storeRegToFullAop (acc, AOP (result), false);
      pullOrFreeReg (mc6800_reg_a, needpulla);
      mc6800_freeAsmop (result, NULL, ic, true);
    }
  mc6800_freeXBases (&xbases);
}

/*-----------------------------------------------------------------*/
/* genRRC - rotate right with carry                                */
/*-----------------------------------------------------------------*/
static void
genRRC (iCode * ic)
{
  operand *left, *result;
  int size, offset;
  int pushedaccs;
  struct xbases xbases;

  D (emitcode (";     genRRC", ""));

  left = IC_LEFT (ic);
  result = IC_RESULT (ic);
  mc6800_aopOp (left, ic, false);
  mc6800_aopOp (result, ic, false);

  size = AOP_SIZE (result);

  if (AOP_TYPE (left) == AOP_LIT)
    {
      reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_D);

      pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
      mc6800_setupXForAop (AOP (result));
      for (offset = 0; offset < size; offset++)
        mc6800_storeConstToAop ((byteOfVal (AOP (left)->aopu.aop_lit, offset) >> 1 |
                          byteOfVal (AOP (left)->aopu.aop_lit, (offset + 1) % size) << 7) & 0xff,
                         AOP (result), offset, acc);
      mc6800_pullAccs (pushedaccs);
    }
  else if (size == 2)
    {
      symbol *tlbl = regalloc_dry_run ? 0 : newiTempLabel (NULL);

      pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_D);
      mc6800_setupXBases (&xbases, AOP (left), NULL, AOP (result));
      mc6800_switchXToAop (&xbases, AOP (left));
      mc6800_loadRegFromAop (mc6800_reg_d, AOP (left), 0);
      mc6800_emitOp ("lsra", MODE_INH, "");
      mc6800_emitOp ("rorb", MODE_INH, "");
      mc6800_emitBranch ("bcc", tlbl);
      mc6800_emitOp ("oraa", MODE_IMM, "#0x80");
      if (!regalloc_dry_run)
        mc6800_emitLabel (tlbl);
      mc6800_dirtyReg (mc6800_reg_d, false);
      mc6800_switchXToAop (&xbases, AOP (result));
      mc6800_storeRegToAop (mc6800_reg_d, AOP (result), 0);
      mc6800_freeXBases (&xbases);
      mc6800_pullAccs (pushedaccs);
    }
  else
    {
      pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_A);
      mc6800_setupXBases (&xbases, AOP (left), NULL, AOP (result));
      mc6800_switchXToAop (&xbases, AOP (left));
      mc6800_loadRegFromAop (mc6800_reg_a, AOP (left), 0);
      mc6800_emitOp ("lsra", MODE_INH, "");
      mc6800_dirtyReg (mc6800_reg_a, false);
      for (offset = size - 1; offset >= 0; offset--)
        {
          mc6800_switchXToAop (&xbases, AOP (left));
          mc6800_loadRegFromAop (mc6800_reg_a, AOP (left), offset);
          mc6800_emitOp ("rora", MODE_INH, "");
          mc6800_dirtyReg (mc6800_reg_a, false);
          mc6800_switchXToAop (&xbases, AOP (result));
          mc6800_storeRegToAop (mc6800_reg_a, AOP (result), offset);
        }
      mc6800_freeXBases (&xbases);
      mc6800_pullAccs (pushedaccs);
    }

  mc6800_freeAsmop (left, NULL, ic, true);
  mc6800_freeAsmop (result, NULL, ic, true);
}

/*-----------------------------------------------------------------*/
/* genRLC - generate code for rotate left with carry               */
/*-----------------------------------------------------------------*/
static void
genRLC (iCode * ic)
{
  operand *left, *result;
  int size, offset;
  int pushedaccs;
  struct xbases xbases;

  D (emitcode (";     genRLC", ""));

  left = IC_LEFT (ic);
  result = IC_RESULT (ic);
  mc6800_aopOp (left, ic, false);
  mc6800_aopOp (result, ic, false);

  size = AOP_SIZE (result);

  if (AOP_TYPE (left) == AOP_LIT)
    {
      reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_D);

      pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
      mc6800_setupXForAop (AOP (result));
      for (offset = 0; offset < size; offset++)
        mc6800_storeConstToAop ((byteOfVal (AOP (left)->aopu.aop_lit, offset) << 1 |
                          byteOfVal (AOP (left)->aopu.aop_lit, (offset + size - 1) % size) >> 7) & 0xff,
                         AOP (result), offset, acc);
      mc6800_pullAccs (pushedaccs);
    }
  else if (size == 2)
    {
      pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_D);
      mc6800_setupXBases (&xbases, AOP (left), NULL, AOP (result));
      mc6800_switchXToAop (&xbases, AOP (left));
      mc6800_loadRegFromAop (mc6800_reg_d, AOP (left), 0);
      mc6800_emitOp ("aslb", MODE_INH, "");
      mc6800_emitOp ("rola", MODE_INH, "");
      mc6800_emitOp ("adcb", MODE_IMM, "#0x00");
      mc6800_dirtyReg (mc6800_reg_d, false);
      mc6800_switchXToAop (&xbases, AOP (result));
      mc6800_storeRegToAop (mc6800_reg_d, AOP (result), 0);
      mc6800_freeXBases (&xbases);
      mc6800_pullAccs (pushedaccs);
    }
  else
    {
      pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_A);
      mc6800_setupXBases (&xbases, AOP (left), NULL, AOP (result));
      mc6800_switchXToAop (&xbases, AOP (left));
      mc6800_loadRegFromAop (mc6800_reg_a, AOP (left), size - 1);
      mc6800_emitOp ("asla", MODE_INH, "");
      mc6800_dirtyReg (mc6800_reg_a, false);
      for (offset = 0; offset < size; offset++)
        {
          mc6800_switchXToAop (&xbases, AOP (left));
          mc6800_loadRegFromAop (mc6800_reg_a, AOP (left), offset);
          mc6800_emitOp ("rola", MODE_INH, "");
          mc6800_dirtyReg (mc6800_reg_a, false);
          mc6800_switchXToAop (&xbases, AOP (result));
          mc6800_storeRegToAop (mc6800_reg_a, AOP (result), offset);
        }
      mc6800_freeXBases (&xbases);
      mc6800_pullAccs (pushedaccs);
    }

  mc6800_freeAsmop (left, NULL, ic, true);
  mc6800_freeAsmop (result, NULL, ic, true);
}

/*-----------------------------------------------------------------*/
/* genGetAbit - generates code get a single bit                    */
/*-----------------------------------------------------------------*/
static void
genGetAbit (iCode * ic)
{
  operand *left, *right, *result;
  int shCount;
  int pushedaccs;
  reg_info *reg;
  struct xbases xbases;

  D (emitcode (";     genGetAbit", ""));

  left = IC_LEFT (ic);
  right = IC_RIGHT (ic);
  result = IC_RESULT (ic);
  mc6800_aopOp (left, ic, false);
  mc6800_aopOp (right, ic, false);
  mc6800_aopOp (result, ic, false);

  shCount = (int) ulFromVal (AOP (IC_RIGHT (ic))->aopu.aop_lit);

  if (AOP_TYPE (result) == AOP_REG)
    reg = AOP (result)->aopu.aop_reg[0];
  else
    reg = mc6800_chooseAcc (ic, MC6800MASK_D);
  pushedaccs = mc6800_pushLiveAccs (ic, reg->mask);
  mc6800_setupXBases (&xbases, AOP (left), NULL, AOP (result));

  /* get the needed byte into Acc */
  mc6800_switchXToAop (&xbases, AOP (left));
  mc6800_loadRegFromAop (reg, AOP (left), shCount / 8);
  shCount %= 8;
  if (AOP_TYPE (result) == AOP_CRY)
    mc6800_emitOpWithAcc ("bit", reg, MODE_IMM, "#0x%02x", 1 << shCount);
  else
    {
      while (shCount--)
        mc6800_emitOpWithAcc ("lsr", reg, MODE_INH, "");
      mc6800_emitOpWithAcc ("and", reg, MODE_IMM, "#0x01");
      mc6800_dirtyReg (reg, false);
      mc6800_switchXToAop (&xbases, AOP (result));
      storeRegToFullAop (reg, AOP (result), false);
    }
  mc6800_freeXBases (&xbases);
  mc6800_pullAccs (pushedaccs);

  mc6800_freeAsmop (result, NULL, ic, true);
  mc6800_freeAsmop (right, NULL, ic, true);
  mc6800_freeAsmop (left, NULL, ic, true);
}

/*-----------------------------------------------------------------*/
/* genGetByte - generates code get a single byte                   */
/*-----------------------------------------------------------------*/
static void
genGetByte (iCode * ic)
{
  operand *left, *right, *result;
  int offset;
  reg_info *acc;
  int pushedaccs;
  struct xbases xbases;

  D (emitcode (";", "genGetByte"));

  left = IC_LEFT (ic);
  right = IC_RIGHT (ic);
  result = IC_RESULT (ic);
  mc6800_aopOp (left, ic, false);
  mc6800_aopOp (right, ic, false);
  mc6800_aopOp (result, ic, false);

  offset = (int) ulFromVal (AOP (right)->aopu.aop_lit) / 8;

  if (IS_AOP_A (AOP (result)) || IS_AOP_B (AOP (result)))
    {
      mc6800_setupXForAop (AOP (left));
      mc6800_loadRegFromAop (AOP (result)->aopu.aop_reg[0], AOP (left), offset);
    }
  else if (IS_AOP_D (AOP (left)))
    {
      mc6800_setupXForAop (AOP (result));
      mc6800_storeRegToAop (AOP (left)->aopu.aop_reg[offset], AOP (result), 0);
    }
  else
    {
      acc = mc6800_chooseAcc (ic, MC6800MASK_D);
      pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
      mc6800_setupXBases (&xbases, AOP (left), NULL, AOP (result));
      mc6800_switchXToAop (&xbases, AOP (left));
      mc6800_loadRegFromAop (acc, AOP (left), offset);
      mc6800_switchXToAop (&xbases, AOP (result));
      mc6800_storeRegToAop (acc, AOP (result), 0);
      mc6800_freeXBases (&xbases);
      mc6800_pullAccs (pushedaccs);
    }

  mc6800_freeAsmop (result, NULL, ic, true);
  mc6800_freeAsmop (right, NULL, ic, true);
  mc6800_freeAsmop (left, NULL, ic, true);
}

/*-----------------------------------------------------------------*/
/* genGetWord - generates code get two bytes                       */
/*-----------------------------------------------------------------*/
static void
genGetWord (iCode * ic)
{
  operand *left, *right, *result;
  int offset;
  int i;
  reg_info *acc;
  int pushedaccs;
  struct xbases xbases;

  D (emitcode (";", "genGetWord"));

  left = IC_LEFT (ic);
  right = IC_RIGHT (ic);
  result = IC_RESULT (ic);
  mc6800_aopOp (left, ic, false);
  mc6800_aopOp (right, ic, false);
  mc6800_aopOp (result, ic, false);

  offset = (int) ulFromVal (AOP (right)->aopu.aop_lit) / 8;

  if (IS_AOP_X (AOP (result)) || IS_AOP_D (AOP (result)))
    {
      mc6800_setupXForAop (AOP (left));
      mc6800_loadRegFromAop (IS_AOP_X (AOP (result)) ? mc6800_reg_x : mc6800_reg_d, AOP (left), offset);
    }
  else if ((AOP_TYPE (result) == AOP_DIR || AOP_TYPE (result) == AOP_EXT) && mc6800_regDead (X_IDX, ic))
    {
      mc6800_setupXForAop (AOP (left));
      mc6800_loadRegFromAop (mc6800_reg_x, AOP (left), offset);
      mc6800_storeRegToAop (mc6800_reg_x, AOP (result), 0);
      mc6800_freeReg (mc6800_reg_x);
    }
  else
    {
      acc = mc6800_chooseAcc (ic, MC6800MASK_D);
      pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
      mc6800_setupXBases (&xbases, AOP (left), NULL, AOP (result));
      for (i = 1; i >= 0; i--)
        {
          mc6800_switchXToAop (&xbases, AOP (left));
          mc6800_loadRegFromAop (acc, AOP (left), offset + i);
          mc6800_switchXToAop (&xbases, AOP (result));
          mc6800_storeRegToAop (acc, AOP (result), i);
        }
      mc6800_freeXBases (&xbases);
      mc6800_pullAccs (pushedaccs);
    }

  mc6800_freeAsmop (result, NULL, ic, true);
  mc6800_freeAsmop (right, NULL, ic, true);
  mc6800_freeAsmop (left, NULL, ic, true);
}

/*-----------------------------------------------------------------*/
/* genSwap - generates code to swap nibbles or bytes               */
/*-----------------------------------------------------------------*/
static void
genSwap (iCode * ic)
{
  operand *left, *result;
  int pushedaccs;
  struct xbases xbases;

  D (emitcode (";     genSwap", ""));

  left = IC_LEFT (ic);
  result = IC_RESULT (ic);
  mc6800_aopOp (left, ic, false);
  mc6800_aopOp (result, ic, false);

  pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_D);
  mc6800_setupXBases (&xbases, AOP (left), NULL, AOP (result));
  mc6800_switchXToAop (&xbases, AOP (left));
  if (IS_AOP_D (AOP (left)))
    {
      mc6800_emitOp ("psha", MODE_INH, "");
      mc6800_emitOp ("tba", MODE_INH, "");
      mc6800_emitOp ("pulb", MODE_INH, "");
    }
  else
    {
      mc6800_loadRegFromAop (mc6800_reg_a, AOP (left), 0);
      mc6800_loadRegFromAop (mc6800_reg_b, AOP (left), 1);
    }
  mc6800_dirtyReg (mc6800_reg_d, false);
  mc6800_switchXToAop (&xbases, AOP (result));
  mc6800_storeRegToAop (mc6800_reg_d, AOP (result), 0);
  mc6800_freeXBases (&xbases);
  mc6800_pullAccs (pushedaccs);

  mc6800_freeAsmop (left, NULL, ic, true);
  mc6800_freeAsmop (result, NULL, ic, true);
}

/*-----------------------------------------------------------------*/
/* AccRol - rotate left accumulator by known count                 */
/*-----------------------------------------------------------------*/
static void
AccRol (reg_info *reg, int shCount)
{
  D (emitcode (";     AccRol", ""));
  shCount &= 0x0007;
  if (shCount <= ((optimize.codeSize && !optimize.codeSpeed) ? 4 : 5))
    {
      while (shCount--)
        {
          mc6800_emitOpWithAcc ("asl", reg, MODE_INH, "");
          mc6800_emitOpWithAcc ("adc", reg, MODE_IMM, "#0x00");
        }
    }
  else
    {
      for (shCount = 8 - shCount; shCount; shCount--)
        {
          if (optimize.codeSize && !optimize.codeSpeed)
            {
              mc6800_emitOpWithAcc ("psh", reg, MODE_INH, "");
              mc6800_emitOpWithAcc ("lsr", reg, MODE_INH, "");
              mc6800_emitOpWithAcc ("pul", reg, MODE_INH, "");
              mc6800_emitOpWithAcc ("ror", reg, MODE_INH, "");
            }
          else
            {
              symbol *tlbl = regalloc_dry_run ? 0 : newiTempLabel (NULL);

              mc6800_emitOpWithAcc ("lsr", reg, MODE_INH, "");
              mc6800_emitBranch ("bcc", tlbl);
              mc6800_emitOpWithAcc ("ora", reg, MODE_IMM, "#0x80");
              if (!regalloc_dry_run)
                mc6800_emitLabel (tlbl);
            }
        }
    }
  mc6800_dirtyReg (reg, false);
}

/*-----------------------------------------------------------------*/
/* AccLsh - left shift accumulator by known count                  */
/*-----------------------------------------------------------------*/
static void
AccLsh (reg_info *reg, int shCount)
{
  int i;

  shCount &= 0x0007;            // shCount : 0..7

  /* For shift counts of 6 and 7, the unrolled loop is never optimal.      */
  switch (shCount)
    {
    case 6:
      mc6800_emitOpWithAcc ("ror", reg, MODE_INH, "");
      mc6800_emitOpWithAcc ("ror", reg, MODE_INH, "");
      mc6800_emitOpWithAcc ("ror", reg, MODE_INH, "");
      mc6800_emitOpWithAcc ("and", reg, MODE_IMM, "#0xc0");
      /* total: 8 cycles, 5 bytes */
      mc6800_dirtyReg (reg, false);
      return;
    case 7:
      mc6800_emitOpWithAcc ("ror", reg, MODE_INH, "");
      mc6800_emitOpWithAcc ("lda", reg, MODE_IMM, "#0");
      mc6800_emitOpWithAcc ("ror", reg, MODE_INH, "");
      /* total: 6 cycles, 4 bytes */
      mc6800_dirtyReg (reg, false);
      return;
    }

  /* asla and aslb are 2 cycles and 1 byte each, so an unrolled   */
  /* loop is used for the shift counts below 6.                   */
  for (i = 0; i < shCount; i++)
    mc6800_emitOpWithAcc ("asl", reg, MODE_INH, "");
  mc6800_dirtyReg (reg, false);
}


/*-----------------------------------------------------------------*/
/* AccSRsh - signed right shift accumulator by known count         */
/*-----------------------------------------------------------------*/
static void
AccSRsh (reg_info *reg, int shCount)
{
  int i;

  shCount &= 0x0007;            // shCount : 0..7

  if (shCount == 7)
    {
      mc6800_emitOpWithAcc ("rol", reg, MODE_INH, "");
      mc6800_emitOpWithAcc ("lda", reg, MODE_IMM, "#0x00");
      mc6800_emitOpWithAcc ("sbc", reg, MODE_IMM, "#0x00");
      /* total: 6 cycles, 5 bytes */
      mc6800_dirtyReg (reg, false);
      return;
    }

  for (i = 0; i < shCount; i++)
    mc6800_emitOpWithAcc ("asr", reg, MODE_INH, "");
  mc6800_dirtyReg (reg, false);
}

/*-----------------------------------------------------------------*/
/* AccRsh - right shift accumulator by known count                 */
/*-----------------------------------------------------------------*/
static void
AccRsh (reg_info *reg, int shCount, bool sign)
{
  int i;

  if (sign)
    {
      AccSRsh (reg, shCount);
      return;
    }

  shCount &= 0x0007;            // shCount : 0..7

  /* For shift counts of 6 and 7, the unrolled loop is never optimal.      */
  switch (shCount)
    {
    case 6:
      mc6800_emitOpWithAcc ("rol", reg, MODE_INH, "");
      mc6800_emitOpWithAcc ("rol", reg, MODE_INH, "");
      mc6800_emitOpWithAcc ("rol", reg, MODE_INH, "");
      mc6800_emitOpWithAcc ("and", reg, MODE_IMM, "#0x03");
      /* total: 8 cycles, 5 bytes */
      mc6800_dirtyReg (reg, false);
      return;
    case 7:
      mc6800_emitOpWithAcc ("rol", reg, MODE_INH, "");
      mc6800_emitOpWithAcc ("rol", reg, MODE_INH, "");
      mc6800_emitOpWithAcc ("and", reg, MODE_IMM, "#0x01");
      /* total: 6 cycles, 4 bytes */
      mc6800_dirtyReg (reg, false);
      return;
    }

  /* lsra and lsrb are 2 cycles and 1 byte each, so an unrolled   */
  /* loop is used for the shift counts below 6.                   */ /* TODO */
  for (i = 0; i < shCount; i++)
    mc6800_emitOpWithAcc ("lsr", reg, MODE_INH, "");
  mc6800_dirtyReg (reg, false);
}


/*-----------------------------------------------------------------*/
/* genLeftShift2 - left shift two bytes by known amount != 0    */
/*-----------------------------------------------------------------*/
static void
genLeftShift2 (operand *result, operand *left, int shCount)
{
  int i;
  bool needpulla, needpullb;

  sym_link *resulttype = operandType (result);
  unsigned topbytemask = (IS_BITINT (resulttype) && SPEC_USIGN (resulttype) && (SPEC_BITINTWIDTH (resulttype) % 8)) ?
    (0xff >> (8 - SPEC_BITINTWIDTH (resulttype) % 8)) : 0xff;
  bool maskedtopbyte = (topbytemask != 0xff);

  D (emitcode (";     genLeftShift2", ""));


  /* if shCount >= 8 */
  if (shCount >= 8)
    {
      shCount -= 8;

      needpulla = pushRegIfSurv (mc6800_reg_a);
      if (AOP_SIZE (result) > 1)
        {
          mc6800_loadRegFromAop (mc6800_reg_a, AOP (left), 0);
          AccLsh (mc6800_reg_a, shCount);
          if (maskedtopbyte)
            {
              mc6800_emitOp ("anda", MODE_IMM, "#0x%02x", topbytemask);
            }
          mc6800_storeRegToAop (mc6800_reg_a, AOP (result), 1);
        }
      mc6800_storeConstToAop (0, AOP (result), LSB, mc6800_reg_a);
      pullOrFreeReg (mc6800_reg_a, needpulla);
    }

  /*  1 <= shCount <= 7 */
  else
    {
      needpulla = pushRegIfSurv (mc6800_reg_a);
      needpullb = pushRegIfSurv (mc6800_reg_b);
      mc6800_loadRegFromAop (mc6800_reg_d, AOP (left), 0);
      for (i = 0; i < shCount; i++)
        {
          mc6800_emitOpWithAcc ("asl", mc6800_reg_b, MODE_INH, "");
          mc6800_emitOpWithAcc ("rol", mc6800_reg_a, MODE_INH, "");
        }
      if (maskedtopbyte)
        {
          mc6800_emitOp ("anda", MODE_IMM, "#0x%02x", topbytemask);
        }
      storeRegToFullAop (mc6800_reg_d, AOP (result), 0);
      pullOrFreeReg (mc6800_reg_b, needpullb);
      pullOrFreeReg (mc6800_reg_a, needpulla);
    }
}

/*-----------------------------------------------------------------*/
/* genRot1 - generates code for rotation of 8-bit values           */
/*-----------------------------------------------------------------*/
static void
genRot1 (iCode *ic)
{
  operand *left = IC_LEFT (ic);
  operand *right = IC_RIGHT (ic);
  operand *result = IC_RESULT (ic);

  mc6800_aopOp (left, ic, false);
  mc6800_aopOp (result, ic, false);

  wassert (bitsForType (operandType (left)) == 8);
  wassert (IS_OP_LITERAL (right));


  if (AOP_TYPE (left) == AOP_LIT)
    {
      reg_info *acc = mc6800_chooseAcc (ic, MC6800MASK_D);
      int pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);

      mc6800_setupXForAop (result->aop);
      mc6800_storeConstToAop ((byteOfVal (left->aop->aopu.aop_lit, 0) << (operandLitValueUll (right) % 8) |
                        byteOfVal (left->aop->aopu.aop_lit, 0) >> (8 - operandLitValueUll (right) % 8)) & 0xff,
                       result->aop, 0, acc);
      mc6800_pullAccs (pushedaccs);
    }
  else
    {
      struct xbases xbases;
      int pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_A);
      mc6800_setupXBases (&xbases, left->aop, NULL, result->aop);
      mc6800_switchXToAop (&xbases, left->aop);
      mc6800_loadRegFromAop (mc6800_reg_a, left->aop, 0);
      AccRol (mc6800_reg_a, operandLitValueUll (right) % 8);
      mc6800_switchXToAop (&xbases, result->aop);
      mc6800_storeRegToAop (mc6800_reg_a, result->aop, 0);
      mc6800_freeXBases (&xbases);
      mc6800_pullAccs (pushedaccs);
    }

  mc6800_freeAsmop (result, NULL, ic, true);
  mc6800_freeAsmop (left, NULL, ic, true);
}

/*-----------------------------------------------------------------*/
/* genRot - generates code for rotation                            */
/*-----------------------------------------------------------------*/
static void
genRot (iCode *ic)
{
  operand *right = IC_RIGHT (ic);
  unsigned int lbits = bitsForType (operandType (IC_LEFT (ic)));
  if (lbits == 8)
    genRot1 (ic);
  else if (IS_OP_LITERAL (right) && operandLitValueUll (right) % lbits == 1)
    genRLC (ic);
  else if (IS_OP_LITERAL (right) && operandLitValueUll (right) % lbits ==  lbits - 1)
    genRRC (ic);
  else if (IS_OP_LITERAL (right) && operandLitValueUll (right) %lbits == lbits / 2)
    genSwap (ic);
  else
    wassertl (0, "Unsupported rotation.");
}

static float
guessShiftCount (const iCode *ic, const operand *count)
{
  struct valinfo range = getOperandValinfo (ic, count, false);

  if (range.nothing || range.anything || range.min < 0 || range.max > 255
      || (range.min == 0 && range.max == 255))
    return 1.0f;

  return (range.min + range.max) * 0.5f;
}

/*-----------------------------------------------------------------*/
/* genLeftShift - generates code for left shifting                 */
/*-----------------------------------------------------------------*/
static void
genLeftShift (iCode *ic)
{
  operand *left, *right, *result;
  int size, offset;
  symbol *tlbl, *tlbl1;
  char *shift;
  int pushedaccs;
  reg_info *countreg = NULL;
  reg_info *copyacc = NULL;
  const char *tmp = NULL;
  bool valueind = false;
  bool countinx = false;
  bool skipzero;
  asmop *valueaop;
  struct xbases xbases;
  sym_link *resulttype = operandType (IC_RESULT (ic));
  unsigned topbytemask = (IS_BITINT (resulttype) && SPEC_USIGN (resulttype) && (SPEC_BITINTWIDTH (resulttype) % 8)) ?
    (0xff >> (8 - SPEC_BITINTWIDTH (resulttype) % 8)) : 0xff;

  D (emitcode (";     genLeftShift", ""));

  right = IC_RIGHT (ic);
  left = IC_LEFT (ic);
  result = IC_RESULT (ic);

  mc6800_aopOp (right, ic, false);
  mc6800_aopOp (result, ic, false);
  mc6800_aopOp (left, ic, false);

  unsigned long count = AOP_TYPE (right) == AOP_LIT ? ulFromVal (AOP (right)->aopu.aop_lit) : 16;
  if (count >= 1 && count <= 3 && topbytemask == 0xff &&
      AOP_SIZE (result) == 1 &&
      (AOP_TYPE (result) == AOP_DIR || AOP_TYPE (result) == AOP_EXT) &&
      mc6800_sameRegs (AOP (left), AOP (result)))
    {
      reg_info *acc = NULL;

      if (count >= (AOP_TYPE (result) == AOP_DIR ? 2 : 3))
        {
          if (mc6800_reg_b->isFree)
            acc = mc6800_reg_b;
          else if (mc6800_reg_a->isFree)
            acc = mc6800_reg_a;
        }

      if (acc)
        {
          mc6800_loadRegFromAop (acc, AOP (left), 0);
          AccLsh (acc, count);
          mc6800_storeRegToAop (acc, AOP (result), 0);
          mc6800_freeReg (acc);
        }
      else
        {
          for (unsigned long i = 0; i < count; i++)
            mc6800_rmwWithAop ("asl", AOP (result), 0);
        }
      goto release;
    }

  if (count < 8 && (IS_AOP_A (AOP (result)) || IS_AOP_B (AOP (result))) &&
      (IS_AOP_A (AOP (left)) || IS_AOP_B (AOP (left)) ||
       (AOP_SIZE (left) == 1 && (AOP_TYPE (left) == AOP_DIR || AOP_TYPE (left) == AOP_EXT))))
    {
      reg_info *acc = AOP (result)->aopu.aop_reg[0];

      assert (acc->isDead);
      mc6800_loadRegFromAop (acc, AOP (left), 0);
      AccLsh (acc, count);
      if (topbytemask != 0xff)
        mc6800_emitOpWithAcc ("and", acc, MODE_IMM, "#0x%02x", topbytemask);
      mc6800_storeRegToAop (acc, AOP (result), 0);
      mc6800_freeReg (acc);
      goto release;
    }
  if (count >= 1 && count <= 4 && IS_AOP_D (AOP (left)) &&
      AOP_SIZE (result) == 2 && topbytemask == 0xff &&
      (AOP_TYPE (result) == AOP_DIR || AOP_TYPE (result) == AOP_EXT ||
       AOP_TYPE (result) == AOP_SOF))
    {
      mc6800_setupXForAop (AOP (result));
      genLeftShift2 (result, left, count);
      goto release;
    }
  if (IS_AOP_D (AOP (left)) && IS_AOP_D (AOP (result)) && topbytemask == 0xff &&
      (count <= 4 || (count >= 8 && count < 16)))
    {
      if (count >= 8)
        genLeftShift2 (result, left, count);
      else
        while (count--)
          {
            mc6800_emitOp ("aslb", MODE_INH, "");
            mc6800_emitOp ("rola", MODE_INH, "");
          }
      mc6800_dirtyReg (mc6800_reg_d, false);
      goto release;
    }

  if (IS_AOP_X (AOP (result)))
    {
      UNIMPLEMENTED;
      goto release;
    }

  size = AOP_SIZE (result);

  if (IS_AOP_X (AOP (right))
      || (AOP_TYPE (right) == AOP_REG && (AOP (right)->aopu.aop_reg[0]->mask & AOP (result)->regmask)))
    tmp = allocTemp ();
  else if (AOP_TYPE (right) == AOP_REG)
    countreg = AOP (right)->aopu.aop_reg[0];
  else if (IS_AOP_A (AOP (result)) || IS_AOP_B (AOP (result)))
    countreg = IS_AOP_A (AOP (result)) ? mc6800_reg_b : mc6800_reg_a;
  else if (AOP_TYPE (result) != AOP_REG && !IS_AOP_D (AOP (left)))
    countreg = mc6800_chooseAcc (ic, MC6800MASK_D & ~AOP (left)->regmask);
  else
    {
      valueind = true;
      if ((AOP_TYPE (right) == AOP_LIT || AOP_SIZE (right) == 2) && mc6800_regDead (X_IDX, ic))
        countinx = true;
      else
        {
          countreg = mc6800_reg_a;
          tmp = allocTemp ();
        }
    }
  valueaop = valueind && AOP_TYPE (result) != AOP_REG ? AOP (left) : AOP (result);
  skipzero = AOP_TYPE (right) == AOP_LIT && !mc6800_aopIsLitVal (AOP (right), 0, 1, 0);

  if (AOP_TYPE (result) != AOP_REG && !valueind)
    {
      if ((AOP_TYPE (left) != AOP_REG || (IS_AOP_X (AOP (left)) && AOP_TYPE (result) == AOP_SOF))
          && !mc6800_sameRegs (AOP (left), AOP (result)))
        copyacc = countreg ? (countreg == mc6800_reg_a ? mc6800_reg_b : mc6800_reg_a) : mc6800_chooseAcc (ic, MC6800MASK_D);
      else if (topbytemask != 0xff)
        copyacc = countreg ? countreg : mc6800_chooseAcc (ic, MC6800MASK_D);
    }

  pushedaccs = mc6800_pushLiveAccs (ic, (countreg ? countreg->mask : 0) | (copyacc ? copyacc->mask : 0) | (valueind ? MC6800MASK_D : 0));

  if (tmp && !valueind)
    {
      if (IS_AOP_X (AOP (right)))
        mc6800_emitOp ("stx", MODE_DIR, "*%s", tmp);
      else
        mc6800_emitOpWithAcc ("sta", AOP (right)->aopu.aop_reg[0], MODE_DIR, "*%s", tmp);
    }

  mc6800_setupXBases (&xbases, AOP (left), AOP (right), AOP (result));

  if (countreg && !valueind && AOP_TYPE (right) != AOP_REG && AOP_TYPE (result) != AOP_REG)
    {
      mc6800_switchXToAop (&xbases, AOP (right));
      mc6800_loadRegFromAop (countreg, AOP (right), 0);
    }

  if (!mc6800_sameRegs (AOP (left), AOP (result)) && !(valueind && AOP_TYPE (result) != AOP_REG))
    {
      if (IS_AOP_X (AOP (left)) && AOP_TYPE (result) == AOP_SOF)
        storeXToSof (AOP (result), 0, copyacc);
      else if (AOP_TYPE (left) == AOP_REG)
        {
          mc6800_switchXToAop (&xbases, AOP (result));
          mc6800_storeRegToAop (AOP_SIZE (left) == 1 ? AOP (left)->aopu.aop_reg[0] : IS_AOP_X (AOP (left)) ? mc6800_reg_x : mc6800_reg_d,
                         AOP (result), 0);
        }
      else if (AOP_TYPE (result) == AOP_REG)
        {
          mc6800_switchXToAop (&xbases, AOP (left));
          mc6800_loadRegFromAop (size == 1 ? AOP (result)->aopu.aop_reg[0] : mc6800_reg_d, AOP (left), 0);
        }
      else
        {
          for (offset = 0; offset < size; offset++)
            {
              mc6800_switchXToAop (&xbases, AOP (left));
              mc6800_loadRegFromAop (copyacc, AOP (left), offset);
              mc6800_switchXToAop (&xbases, AOP (result));
              mc6800_storeRegToAop (copyacc, AOP (result), offset);
            }
        }
    }

  if (!valueind)
    mc6800_switchXToAop (&xbases, AOP (result));
  if (countinx)
    {
      mc6800_switchXToAop (&xbases, AOP (right));
      mc6800_loadRegFromAop (mc6800_reg_x, AOP (right), 0);
    }
  else if (valueind)
    {
      mc6800_emitOp ("staa", MODE_DIR, "*%s", tmp);
      mc6800_switchXToAop (&xbases, AOP (right));
      mc6800_loadRegFromAop (mc6800_reg_a, AOP (right), 0);
    }
  else if (tmp)
    mc6800_emitOp ("tst", MODE_EXT, IS_AOP_X (AOP (right)) ? "%s+1" : "%s", tmp);
  else if (AOP_TYPE (right) != AOP_REG && AOP_TYPE (result) == AOP_REG)
    {
      mc6800_switchXToAop (&xbases, AOP (right));
      mc6800_loadRegFromAop (countreg, AOP (right), 0);
    }
  else
    mc6800_emitOpWithAcc ("tst", countreg, MODE_INH, "");

  tlbl = (regalloc_dry_run ? 0 : newiTempLabel (NULL));
  tlbl1 = (regalloc_dry_run ? 0 : newiTempLabel (NULL));

  if (!skipzero)
    mc6800_emitBranch ("beq", tlbl1);
  if (!regalloc_dry_run)
    mc6800_emitLabel (tlbl);
  float loopStartCycles = regalloc_dry_run_cost_cycles;
  if (valueind && tmp)
    {
      mc6800_emitOp ("aslb", MODE_INH, "");
      mc6800_emitOp ("rol", MODE_EXT, "%s", tmp);
      mc6800_dirtyReg (mc6800_reg_b, false);
    }
  else
    {
      shift = "asl";
      for (offset = 0; offset < size; offset++)
        {
          mc6800_rmwWithAop (shift, valueaop, offset);
          shift = "rol";
        }
    }
  if (countinx)
    mc6800_emitOp ("dex", MODE_INH, "");
  else if (countreg)
    mc6800_emitOpWithAcc ("dec", countreg, MODE_INH, "");
  else
    mc6800_emitOp ("dec", MODE_EXT, IS_AOP_X (AOP (right)) ? "%s+1" : "%s", tmp);
  mc6800_emitBranch ("bne", tlbl);
  if (regalloc_dry_run)
    regalloc_dry_run_cost_cycles = loopStartCycles
      + (regalloc_dry_run_cost_cycles - loopStartCycles) * guessShiftCount (ic, right);
  if (!skipzero && !regalloc_dry_run)
    mc6800_emitLabel (tlbl1);

  if (countinx)
    mc6800_dirtyReg (mc6800_reg_x, true);
  else if (valueind)
    {
      mc6800_emitOp ("ldaa", MODE_DIR, "*%s", tmp);
      mc6800_dirtyReg (mc6800_reg_a, false);
    }

  if (topbytemask != 0xff)
    {
      if (valueind || AOP_TYPE (result) == AOP_REG)
        mc6800_emitOpWithAcc ("and", valueaop->aopu.aop_reg[size - 1], MODE_IMM, "#0x%02x", topbytemask);
      else
        {
          mc6800_switchXToAop (&xbases, AOP (result));
          mc6800_loadRegFromAop (copyacc, AOP (result), size - 1);
          mc6800_emitOpWithAcc ("and", copyacc, MODE_IMM, "#0x%02x", topbytemask);
          mc6800_storeRegToAop (copyacc, AOP (result), size - 1);
        }
    }

  if (valueind && AOP_TYPE (result) != AOP_REG)
    {
      mc6800_switchXToAop (&xbases, AOP (result));
      mc6800_storeRegToAop (mc6800_reg_d, AOP (result), 0);
    }

  mc6800_freeXBases (&xbases);
  if (tmp)
    freeTemp (tmp);
  if (copyacc && !(AOP (result)->regmask & copyacc->mask))
    mc6800_freeReg (copyacc);
  if (countreg && !(AOP (result)->regmask & countreg->mask))
    mc6800_freeReg (countreg);
  mc6800_pullAccs (pushedaccs);

release:
  mc6800_freeAsmop (left, NULL, ic, true);
  mc6800_freeAsmop (result, NULL, ic, true);
  mc6800_freeAsmop (right, NULL, ic, true);
}

/*-----------------------------------------------------------------*/
/* genRightShift2 - right shift two bytes by known amount != 0  */
/*-----------------------------------------------------------------*/
static void
genRightShift2 (operand * result, operand * left, int shCount, int sign)
{
  int i;
  bool needpulla, needpullb;

  D (emitcode (";     genRightShift2", ""));

  if (shCount >= 8)
    {
      needpulla = pushRegIfSurv (mc6800_reg_a);
      mc6800_loadRegFromAop (mc6800_reg_a, AOP (left), 1);
      if (sign && shCount >= 11 && IS_AOP_D (AOP (result)))
        {
          if (shCount >= 14)
            {
              mc6800_emitOp ("clrb", MODE_INH, "");
              mc6800_emitOp ("asla", MODE_INH, "");
              mc6800_emitOp ("sbcb", MODE_IMM, "#0");
              if (shCount == 14)
                mc6800_emitOp ("asla", MODE_INH, "");
              mc6800_emitOp ("tba", MODE_INH, "");
              if (shCount == 14)
                mc6800_emitOp ("rolb", MODE_INH, "");
            }
          else
            {
              AccSRsh (mc6800_reg_a, shCount - 8);
              mc6800_emitOp ("tab", MODE_INH, "");
              AccSRsh (mc6800_reg_a, 15 - shCount);
            }
          mc6800_dirtyReg (mc6800_reg_d, false);
        }
      else
        {
          AccRsh (mc6800_reg_a, shCount - 8, sign);
          storeRegToFullAop (mc6800_reg_a, AOP (result), sign);
        }
      pullOrFreeReg (mc6800_reg_a, needpulla);
    }
  else
    {
      needpulla = pushRegIfSurv (mc6800_reg_a);
      needpullb = pushRegIfSurv (mc6800_reg_b);
      mc6800_loadRegFromAop (mc6800_reg_d, AOP (left), 0);
      for (i = 0; i < shCount; i++)
        {
          mc6800_emitOpWithAcc (sign ? "asr" : "lsr", mc6800_reg_a, MODE_INH, "");
          mc6800_emitOpWithAcc ("ror", mc6800_reg_b, MODE_INH, "");
        }
      mc6800_storeRegToAop (mc6800_reg_d, AOP (result), 0);
      pullOrFreeReg (mc6800_reg_b, needpullb);
      pullOrFreeReg (mc6800_reg_a, needpulla);
    }
}

/*-----------------------------------------------------------------*/
/* genRightShift - generate code for right shifting                */
/*-----------------------------------------------------------------*/
static void
genRightShift (iCode *ic)
{
  operand *left, *right, *result;
  int size, offset;
  symbol *tlbl, *tlbl1;
  char *shift;
  bool sign;
  int pushedaccs;
  reg_info *countreg = NULL;
  reg_info *copyacc = NULL;
  const char *tmp = NULL;
  bool valueind = false;
  bool countinx = false;
  bool skipzero;
  asmop *valueaop;
  struct xbases xbases;

  D (emitcode (";     genRightShift", ""));

  right = IC_RIGHT (ic);
  left = IC_LEFT (ic);
  result = IC_RESULT (ic);

  sign = !SPEC_USIGN (getSpec (operandType (left)));

  mc6800_aopOp (right, ic, false);
  mc6800_aopOp (result, ic, false);
  mc6800_aopOp (left, ic, false);

  unsigned long count = AOP_TYPE (right) == AOP_LIT ? ulFromVal (AOP (right)->aopu.aop_lit) : 16;
  if (count >= 1 && count <= 3 &&
      AOP_SIZE (result) == 1 &&
      (AOP_TYPE (result) == AOP_DIR || AOP_TYPE (result) == AOP_EXT) &&
      mc6800_sameRegs (AOP (left), AOP (result)))
    {
      reg_info *acc = NULL;

      if (count >= (AOP_TYPE (result) == AOP_DIR ? 2 : 3))
        {
          if (mc6800_reg_b->isFree)
            acc = mc6800_reg_b;
          else if (mc6800_reg_a->isFree)
            acc = mc6800_reg_a;
        }

      if (acc)
        {
          mc6800_loadRegFromAop (acc, AOP (left), 0);
          AccRsh (acc, count, sign);
          storeRegToFullAop (acc, AOP (result), sign);
          mc6800_freeReg (acc);
        }
      else
        {
          for (unsigned long i = 0; i < count; i++)
            mc6800_rmwWithAop (sign ? "asr" : "lsr", AOP (result), 0);
        }
      goto release;
    }

  if (count < 8 && (IS_AOP_A (AOP (result)) || IS_AOP_B (AOP (result))) &&
      (IS_AOP_A (AOP (left)) || IS_AOP_B (AOP (left)) ||
       (AOP_SIZE (left) == 1 && (AOP_TYPE (left) == AOP_DIR || AOP_TYPE (left) == AOP_EXT))))
    {
      reg_info *acc = AOP (result)->aopu.aop_reg[0];

      assert (acc->isDead);
      mc6800_loadRegFromAop (acc, AOP (left), 0);
      AccRsh (acc, count, sign);
      storeRegToFullAop (acc, AOP (result), sign);
      mc6800_freeReg (acc);
      goto release;
    }
  if (count >= 1 && count <= 4 && IS_AOP_D (AOP (left)) &&
      AOP_SIZE (result) == 2 &&
      (AOP_TYPE (result) == AOP_DIR || AOP_TYPE (result) == AOP_EXT ||
       AOP_TYPE (result) == AOP_SOF))
    {
      mc6800_setupXForAop (AOP (result));
      genRightShift2 (result, left, count, sign);
      goto release;
    }
  if (IS_AOP_D (AOP (left)) && IS_AOP_D (AOP (result)) &&
      (count <= 4 || (count >= 8 && count < 16)))
    {
      genRightShift2 (result, left, count, sign);
      goto release;
    }

  if (IS_AOP_X (AOP (result)))
    {
      UNIMPLEMENTED;
      goto release;
    }

  size = AOP_SIZE (result);

  if (IS_AOP_X (AOP (right))
      || (AOP_TYPE (right) == AOP_REG && (AOP (right)->aopu.aop_reg[0]->mask & AOP (result)->regmask)))
    tmp = allocTemp ();
  else if (AOP_TYPE (right) == AOP_REG)
    countreg = AOP (right)->aopu.aop_reg[0];
  else if (IS_AOP_A (AOP (result)) || IS_AOP_B (AOP (result)))
    countreg = IS_AOP_A (AOP (result)) ? mc6800_reg_b : mc6800_reg_a;
  else if (AOP_TYPE (result) != AOP_REG && !IS_AOP_D (AOP (left)))
    countreg = mc6800_chooseAcc (ic, MC6800MASK_D & ~AOP (left)->regmask);
  else
    {
      valueind = true;
      if ((AOP_TYPE (right) == AOP_LIT || AOP_SIZE (right) == 2) && mc6800_regDead (X_IDX, ic))
        countinx = true;
      else
        {
          countreg = mc6800_reg_a;
          tmp = allocTemp ();
        }
    }
  valueaop = valueind && AOP_TYPE (result) != AOP_REG ? AOP (left) : AOP (result);
  skipzero = AOP_TYPE (right) == AOP_LIT && !mc6800_aopIsLitVal (AOP (right), 0, 1, 0);

  if (AOP_TYPE (result) != AOP_REG && !valueind
      && (AOP_TYPE (left) != AOP_REG || (IS_AOP_X (AOP (left)) && AOP_TYPE (result) == AOP_SOF))
      && !mc6800_sameRegs (AOP (left), AOP (result)))
    copyacc = countreg ? (countreg == mc6800_reg_a ? mc6800_reg_b : mc6800_reg_a) : mc6800_chooseAcc (ic, MC6800MASK_D);

  pushedaccs = mc6800_pushLiveAccs (ic, (countreg ? countreg->mask : 0) | (copyacc ? copyacc->mask : 0) | (valueind ? MC6800MASK_D : 0));

  if (tmp && !valueind)
    {
      if (IS_AOP_X (AOP (right)))
        mc6800_emitOp ("stx", MODE_DIR, "*%s", tmp);
      else
        mc6800_emitOpWithAcc ("sta", AOP (right)->aopu.aop_reg[0], MODE_DIR, "*%s", tmp);
    }

  mc6800_setupXBases (&xbases, AOP (left), AOP (right), AOP (result));

  if (countreg && !valueind && AOP_TYPE (right) != AOP_REG && AOP_TYPE (result) != AOP_REG)
    {
      mc6800_switchXToAop (&xbases, AOP (right));
      mc6800_loadRegFromAop (countreg, AOP (right), 0);
    }

  if (!mc6800_sameRegs (AOP (left), AOP (result)) && !(valueind && AOP_TYPE (result) != AOP_REG))
    {
      if (IS_AOP_X (AOP (left)) && AOP_TYPE (result) == AOP_SOF)
        storeXToSof (AOP (result), 0, copyacc);
      else if (AOP_TYPE (left) == AOP_REG)
        {
          mc6800_switchXToAop (&xbases, AOP (result));
          mc6800_storeRegToAop (AOP_SIZE (left) == 1 ? AOP (left)->aopu.aop_reg[0] : IS_AOP_X (AOP (left)) ? mc6800_reg_x : mc6800_reg_d,
                         AOP (result), 0);
        }
      else if (AOP_TYPE (result) == AOP_REG)
        {
          mc6800_switchXToAop (&xbases, AOP (left));
          mc6800_loadRegFromAop (size == 1 ? AOP (result)->aopu.aop_reg[0] : mc6800_reg_d, AOP (left), 0);
        }
      else
        {
          for (offset = 0; offset < size; offset++)
            {
              mc6800_switchXToAop (&xbases, AOP (left));
              mc6800_loadRegFromAop (copyacc, AOP (left), offset);
              mc6800_switchXToAop (&xbases, AOP (result));
              mc6800_storeRegToAop (copyacc, AOP (result), offset);
            }
        }
    }

  if (!valueind)
    mc6800_switchXToAop (&xbases, AOP (result));
  if (countinx)
    {
      mc6800_switchXToAop (&xbases, AOP (right));
      mc6800_loadRegFromAop (mc6800_reg_x, AOP (right), 0);
    }
  else if (valueind)
    {
      mc6800_emitOp ("staa", MODE_DIR, "*%s", tmp);
      mc6800_switchXToAop (&xbases, AOP (right));
      mc6800_loadRegFromAop (mc6800_reg_a, AOP (right), 0);
    }
  else if (tmp)
    mc6800_emitOp ("tst", MODE_EXT, IS_AOP_X (AOP (right)) ? "%s+1" : "%s", tmp);
  else if (AOP_TYPE (right) != AOP_REG && AOP_TYPE (result) == AOP_REG)
    {
      mc6800_switchXToAop (&xbases, AOP (right));
      mc6800_loadRegFromAop (countreg, AOP (right), 0);
    }
  else
    mc6800_emitOpWithAcc ("tst", countreg, MODE_INH, "");

  tlbl = (regalloc_dry_run ? 0 : newiTempLabel (NULL));
  tlbl1 = (regalloc_dry_run ? 0 : newiTempLabel (NULL));

  if (!skipzero)
    mc6800_emitBranch ("beq", tlbl1);
  if (!regalloc_dry_run)
    mc6800_emitLabel (tlbl);
  float loopStartCycles = regalloc_dry_run_cost_cycles;
  if (valueind && tmp)
    {
      mc6800_emitOp (sign ? "asr" : "lsr", MODE_EXT, "%s", tmp);
      mc6800_emitOp ("rorb", MODE_INH, "");
      mc6800_dirtyReg (mc6800_reg_b, false);
    }
  else
    {
      shift = sign ? "asr" : "lsr";
      for (offset = size - 1; offset >= 0; offset--)
        {
          mc6800_rmwWithAop (shift, valueaop, offset);
          shift = "ror";
        }
    }
  if (countinx)
    mc6800_emitOp ("dex", MODE_INH, "");
  else if (countreg)
    mc6800_emitOpWithAcc ("dec", countreg, MODE_INH, "");
  else
    mc6800_emitOp ("dec", MODE_EXT, IS_AOP_X (AOP (right)) ? "%s+1" : "%s", tmp);
  mc6800_emitBranch ("bne", tlbl);
  if (regalloc_dry_run)
    regalloc_dry_run_cost_cycles = loopStartCycles
      + (regalloc_dry_run_cost_cycles - loopStartCycles) * guessShiftCount (ic, right);
  if (!skipzero && !regalloc_dry_run)
    mc6800_emitLabel (tlbl1);

  if (countinx)
    mc6800_dirtyReg (mc6800_reg_x, true);
  else if (valueind)
    {
      mc6800_emitOp ("ldaa", MODE_DIR, "*%s", tmp);
      mc6800_dirtyReg (mc6800_reg_a, false);
    }

  if (valueind && AOP_TYPE (result) != AOP_REG)
    {
      mc6800_switchXToAop (&xbases, AOP (result));
      mc6800_storeRegToAop (mc6800_reg_d, AOP (result), 0);
    }

  mc6800_freeXBases (&xbases);
  if (tmp)
    freeTemp (tmp);
  if (copyacc && !(AOP (result)->regmask & copyacc->mask))
    mc6800_freeReg (copyacc);
  if (countreg && !(AOP (result)->regmask & countreg->mask))
    mc6800_freeReg (countreg);
  mc6800_pullAccs (pushedaccs);

release:
  mc6800_freeAsmop (left, NULL, ic, true);
  mc6800_freeAsmop (result, NULL, ic, true);
  mc6800_freeAsmop (right, NULL, ic, true);
}

static bool
stackBasedOffset (operand * opOffset)
{
  if (!opOffset || !IS_ITEMP (opOffset) || !OP_SYMBOL (opOffset)->remat)
    return false;
  return aopForRemat (OP_SYMBOL (opOffset))->type == AOP_STL;
}

/*-----------------------------------------------------------------*/
/* decodePointerOffset - the literal offset of a pointer get/set,  */
/*                       0 if there is none                        */
/*-----------------------------------------------------------------*/
static int
decodePointerOffset (operand * opOffset)
{
  if (!opOffset)
    return 0;

  wassertl (IS_OP_LITERAL (opOffset), "Pointer get/set with non-literal offset");
  return (int) operandLitValue (opOffset);
}


/*-----------------------------------------------------------------*/
/* genUnpackBitsImmed - generates code for unpacking bits          */
/*-----------------------------------------------------------------*/
static void
genUnpackBitsImmed (operand * left, operand *right, operand * result, iCode * ic, iCode * ifx)
{
  int size;
  int offset = 0;               /* result byte offset */
  int litOffset = 0;
  int rlen = 0;                 /* remaining bitfield length */
  sym_link *etype;              /* bitfield type information */
  unsigned blen;                /* bitfield length */
  unsigned bstr;                /* bitfield starting bit within byte */
  asmop *derefaop;
  reg_info *reg;
  int pushedaccs;
  asmop *xsave = NULL;
  asmop *resultaop;
  asmop *resulttmp = NULL;      /* result in X, assembled in a temporary */
  struct xbases xbases;

  D (emitcode (";     genUnpackBitsImmed", ""));

  litOffset = decodePointerOffset (right);

  mc6800_aopOp (result, ic, true);
  size = getSize (operandType (result));

  derefaop = aopDerefAop (AOP (left), litOffset);
  derefaop->size = size;
  mc6800_freeAsmop (left, NULL, ic, true);

  if (IS_AOP_XPTR_IN_X (derefaop) && !ifx && AOP_TYPE (result) == AOP_SOF && !mc6800_regDead (X_IDX, ic))
    {
      UNIMPLEMENTED;
      mc6800_freeAsmop (NULL, derefaop, ic, true);
      mc6800_freeAsmop (result, NULL, ic, true);
      return;
    }

  if ((derefaop->type == AOP_SOF || (derefaop->type == AOP_XPTR && !IS_AOP_XPTR_IN_X (derefaop)))
      && !IS_AOP_X (AOP (result)))
    xsave = saveXIfSurv ();
  etype = getSpec (operandType (result));
  blen = SPEC_BLEN (etype);
  bstr = SPEC_BSTR (etype);

  if (IS_AOP_A (AOP (result)) || IS_AOP_B (AOP (result)))
    reg = AOP (result)->aopu.aop_reg[0];
  else if (IS_AOP_D (AOP (result)) && blen > 8)
    reg = mc6800_reg_a;
  else
    reg = mc6800_chooseAcc (ic, MC6800MASK_D);
  pushedaccs = mc6800_pushLiveAccs (ic, reg->mask);

  resultaop = AOP (result);
  if (blen >= 8 && !ifx && IS_AOP_X (resultaop) && derefaop->type == AOP_XPTR)
    {
      resulttmp = allocTempAop (size);
      resultaop = resulttmp;
    }
  mc6800_setupXBases (&xbases, derefaop, NULL, resultaop);

  /* If the bitfield length is less than a byte */
  if (blen < 8)
    {
      mc6800_switchXToAop (&xbases, derefaop);
      mc6800_loadRegFromAop (reg, derefaop, 0);
      if (!ifx)
        {
          AccRsh (reg, bstr, false);
          mc6800_emitOpWithAcc ("and", reg, MODE_IMM, "#0x%02x", ((unsigned char) - 1) >> (8 - blen));
          mc6800_dirtyReg (reg, false);
          if (!SPEC_USIGN (etype) && !IS_BOOLEAN (etype))
            {
              /* signed bitfield */
              symbol *tlbl = (regalloc_dry_run ? 0 : newiTempLabel (NULL));

              mc6800_emitOpWithAcc ("bit", reg, MODE_IMM, "#0x%02x", 1 << (blen - 1));
              mc6800_emitBranch ("beq", tlbl);
              mc6800_emitOpWithAcc ("ora", reg, MODE_IMM, "#0x%02x", (unsigned char) (0xff << blen));
              if (!regalloc_dry_run)
                mc6800_emitLabel (tlbl);
            }
          mc6800_switchXToAop (&xbases, AOP (result));
          mc6800_storeRegToAop (reg, AOP (result), offset);
        }
      else
        {
          mc6800_emitOpWithAcc ("and", reg, MODE_IMM, "#0x%02x", (((unsigned char) - 1) >> (8 - blen)) << bstr);
          mc6800_dirtyReg (reg, false);
        }
      goto finish;
    }

  if (ifx)
    {
      offset = (int) ((blen + 7) / 8) - 1;
      mc6800_switchXToAop (&xbases, derefaop);
      mc6800_loadRegFromAop (reg, derefaop, size - offset - 1);
      if (blen % 8)
        mc6800_emitOpWithAcc ("and", reg, MODE_IMM, "#0x%02x", ((unsigned char) - 1) >> (8 - blen % 8));
      while (offset--)
        {
          mc6800_switchXToAop (&xbases, derefaop);
          mc6800_accopWithAop ("ora", reg, derefaop, size - offset - 1);
        }
      mc6800_dirtyReg (reg, false);
      goto finish;
    }

  /* Bit field did not fit in a byte. Copy all
     but the partial byte at the end.  */
  for (rlen = blen; rlen >= 8; rlen -= 8)
    {
      mc6800_switchXToAop (&xbases, derefaop);
      mc6800_loadRegFromAop (reg, derefaop, size - offset - 1);
      mc6800_switchXToAop (&xbases, resultaop);
      mc6800_storeRegToAop (reg, resultaop, offset);
      offset++;
    }

  /* Handle the partial byte at the end */
  if (rlen)
    {
      mc6800_switchXToAop (&xbases, derefaop);
      mc6800_loadRegFromAop (reg, derefaop, size - offset - 1);
      mc6800_emitOpWithAcc ("and", reg, MODE_IMM, "#0x%02x", ((unsigned char) - 1) >> (8 - rlen));
      if (!SPEC_USIGN (etype) && !IS_BOOLEAN (etype))
        {
          /* signed bitfield */
          symbol *tlbl = (regalloc_dry_run ? 0 : newiTempLabel (NULL));

          mc6800_emitOpWithAcc ("bit", reg, MODE_IMM, "#0x%02x", 1 << (rlen - 1));
          mc6800_emitBranch ("beq", tlbl);
          mc6800_emitOpWithAcc ("ora", reg, MODE_IMM, "#0x%02x", (unsigned char) (0xff << rlen));
          if (!regalloc_dry_run)
            mc6800_emitLabel (tlbl);
        }
      mc6800_switchXToAop (&xbases, resultaop);
      mc6800_storeRegToAop (reg, resultaop, offset);
    }

finish:
  mc6800_freeXBases (&xbases);
  mc6800_freeAsmop (NULL, derefaop, ic, true);
  if (resulttmp)
    {
      mc6800_loadRegFromAop (mc6800_reg_x, resulttmp, 0);
      freeTempAop (resulttmp);
    }
  mc6800_freeAsmop (result, NULL, ic, true);

  mc6800_pullAccs (pushedaccs);

  if (xsave)
    restoreX (xsave);

  if (ifx && !ifx->generated)
    mc6800_genIfxJump (ifx, "a");
}


static void
genDataPointerGet1 (asmop *result, asmop *derefaop, const iCode *ic)
{
  reg_info *acc;
  int pushedaccs;
  struct xbases xbases;

  if (result->type == AOP_REG)
    {
      mc6800_setupXForAop (derefaop);
      mc6800_loadRegFromAop (result->aopu.aop_reg[0], derefaop, 0);
      return;
    }

  acc = mc6800_chooseAcc (ic, MC6800MASK_D);
  pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
  mc6800_setupXBases (&xbases, derefaop, NULL, result);
  mc6800_switchXToAop (&xbases, derefaop);
  mc6800_loadRegFromAop (acc, derefaop, 0);
  mc6800_switchXToAop (&xbases, result);
  mc6800_storeRegToAop (acc, result, 0);
  mc6800_freeXBases (&xbases);
  mc6800_pullAccs (pushedaccs);
}

static void
genDataPointerGet2 (asmop *result, asmop *derefaop, const iCode *ic)
{
  reg_info *acc;
  int pushedaccs;
  struct xbases xbases;

  if (IS_AOP_X (result))
    {
      mc6800_freeReg (mc6800_reg_x);
      mc6800_setupXForAop (derefaop);
      mc6800_loadRegFromAop (mc6800_reg_x, derefaop, 0);
      return;
    }

  if (IS_AOP_D (result))
    {
      mc6800_setupXForAop (derefaop);
      mc6800_loadRegFromAop (mc6800_reg_a, derefaop, 1);
      mc6800_loadRegFromAop (mc6800_reg_b, derefaop, 0);
      return;
    }

  if ((result->type == AOP_DIR || result->type == AOP_EXT) && mc6800_regDead (X_IDX, ic))
    {
      mc6800_setupXForAop (derefaop);
      mc6800_loadRegFromAop (mc6800_reg_x, derefaop, 0);
      mc6800_storeRegToAop (mc6800_reg_x, result, 0);
      mc6800_freeReg (mc6800_reg_x);
      return;
    }

  if (mc6800_regDead (A_IDX, ic) && mc6800_regDead (B_IDX, ic))
    {
      mc6800_setupXBases (&xbases, derefaop, NULL, result);
      mc6800_switchXToAop (&xbases, derefaop);
      mc6800_loadRegFromAop (mc6800_reg_a, derefaop, 1);
      mc6800_loadRegFromAop (mc6800_reg_b, derefaop, 0);
      mc6800_switchXToAop (&xbases, result);
      mc6800_storeRegToAop (mc6800_reg_a, result, 1);
      mc6800_storeRegToAop (mc6800_reg_b, result, 0);
      mc6800_freeXBases (&xbases);
      return;
    }

  acc = mc6800_chooseAcc (ic, MC6800MASK_D);
  pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
  mc6800_setupXBases (&xbases, derefaop, NULL, result);
  mc6800_switchXToAop (&xbases, derefaop);
  mc6800_loadRegFromAop (acc, derefaop, 1);
  mc6800_switchXToAop (&xbases, result);
  mc6800_storeRegToAop (acc, result, 1);
  mc6800_switchXToAop (&xbases, derefaop);
  mc6800_loadRegFromAop (acc, derefaop, 0);
  mc6800_switchXToAop (&xbases, result);
  mc6800_storeRegToAop (acc, result, 0);
  mc6800_freeXBases (&xbases);
  mc6800_pullAccs (pushedaccs);
}

static void
genDataPointerGetMANY (asmop *result, asmop *derefaop, const iCode *ic)
{
  reg_info *acc;
  int pushedaccs;
  struct xbases xbases;
  int offset;

  if (mc6800_regDead (A_IDX, ic) && mc6800_regDead (B_IDX, ic))
    {
      mc6800_setupXBases (&xbases, derefaop, NULL, result);
      for (offset = derefaop->size; offset > 0; offset -= 2)
        {
          mc6800_switchXToAop (&xbases, derefaop);
          if (offset > 1)
            mc6800_loadRegFromAop (mc6800_reg_a, derefaop, offset - 1);
          mc6800_loadRegFromAop (mc6800_reg_b, derefaop, offset > 1 ? offset - 2 : 0);
          mc6800_switchXToAop (&xbases, result);
          if (offset > 1)
            mc6800_storeRegToAop (mc6800_reg_a, result, offset - 1);
          mc6800_storeRegToAop (mc6800_reg_b, result, offset > 1 ? offset - 2 : 0);
        }
      mc6800_freeXBases (&xbases);
      return;
    }

  acc = mc6800_chooseAcc (ic, MC6800MASK_D);
  pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
  mc6800_setupXBases (&xbases, derefaop, NULL, result);
  for (offset = derefaop->size - 1; offset >= 0; offset--)
    {
      mc6800_switchXToAop (&xbases, derefaop);
      mc6800_loadRegFromAop (acc, derefaop, offset);
      mc6800_switchXToAop (&xbases, result);
      mc6800_storeRegToAop (acc, result, offset);
    }
  mc6800_freeXBases (&xbases);
  mc6800_pullAccs (pushedaccs);
}

/*-----------------------------------------------------------------*/
/* genDataPointerGet - generates code when ptr offset is known     */
/*-----------------------------------------------------------------*/
static void
genDataPointerGet (operand * left, operand * right, operand * result, iCode * ic, iCode * ifx)
{
  int size, offset;
  int litOffset = 0;
  asmop *derefaop;
  asmop *xsave = NULL;

  D (emitcode (";     genDataPointerGet", ""));

  litOffset = decodePointerOffset (right);

  mc6800_aopOp (result, ic, true);
  size = getSize (operandType (result));
  if (size > 1 && AOP_TYPE (result) == AOP_REG)
    ifx = NULL;

  derefaop = aopDerefAop (AOP (left), litOffset);
  mc6800_freeAsmop (left, NULL, ic, true);
  derefaop->size = size;

  if (IS_AOP_XPTR_IN_X (derefaop) && !ifx && AOP_TYPE (result) == AOP_SOF && !mc6800_regDead (X_IDX, ic))
    {
      UNIMPLEMENTED;
      mc6800_freeAsmop (NULL, derefaop, ic, true);
      mc6800_freeAsmop (result, NULL, ic, true);
      return;
    }

  if ((derefaop->type == AOP_SOF || (derefaop->type == AOP_XPTR && !IS_AOP_XPTR_IN_X (derefaop)))
      && !IS_AOP_X (AOP (result)))
    xsave = saveXIfSurv ();

  if (ifx)
    {
      reg_info *acc = NULL;
      int pushedaccs;

      if (size == 2 && mc6800_regDead (X_IDX, ic))
        {
          mc6800_setupXForAop (derefaop);
          mc6800_loadRegFromAop (mc6800_reg_x, derefaop, 0);
          mc6800_freeReg (mc6800_reg_x);
        }
      else
        {
          acc = mc6800_chooseAcc (ic, MC6800MASK_D);
          pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
          mc6800_setupXForAop (derefaop);
          mc6800_loadRegFromAop (acc, derefaop, size - 1);
          for (offset = size - 2; offset >= 0; offset--)
            mc6800_accopWithAop ("ora", acc, derefaop, offset);
        }
      if (xsave)
        {
          restoreX (xsave);
          mc6800_emitOpWithAcc ("tst", acc, MODE_INH, "");
        }
      if (acc)
        mc6800_pullAccs (pushedaccs);
      mc6800_freeAsmop (NULL, derefaop, ic, true);
      mc6800_freeAsmop (result, NULL, ic, true);
      if (!ifx->generated)
        mc6800_genIfxJump (ifx, "a");
      return;
    }

  if (size == 1)
    genDataPointerGet1 (AOP (result), derefaop, ic);
  else if (size == 2)
    genDataPointerGet2 (AOP (result), derefaop, ic);
  else
    genDataPointerGetMANY (AOP (result), derefaop, ic);

  if (xsave)
    restoreX (xsave);

  mc6800_freeAsmop (NULL, derefaop, ic, true);
  mc6800_freeAsmop (result, NULL, ic, true);
}


/*-----------------------------------------------------------------*/
/* genPointerGet - generate code for pointer get                   */
/*-----------------------------------------------------------------*/
static void
genPointerGet (iCode * ic, iCode * ifx)
{
  operand *left = IC_LEFT (ic);
  operand *right = IC_RIGHT (ic);
  operand *result = IC_RESULT (ic);
  sym_link *retype = getSpec (operandType (result));

  D (emitcode (";     genPointerGet", ""));

  if (getSize (operandType (result)) > 1 && IS_BITVAR (retype))
    ifx = NULL;

  mc6800_aopOp (left, ic, false);

  if (!IS_BITVAR (retype))
    genDataPointerGet (left, right, result, ic, ifx);
  else
    genUnpackBitsImmed (left, right, result, ic, ifx);
}

/*-----------------------------------------------------------------*/
/* genPackBitsImmed - generates code for packed bit storage        */
/*-----------------------------------------------------------------*/
static void
genPackBitsImmed (operand * result, operand * left, sym_link * etype, operand * right, iCode * ic)
{
  asmop *derefaop;
  asmop *rightaop;
  asmop *rightx = NULL;         /* right in X, copied to a temporary */
  asmop *value;                 /* right, copied so that the stores cannot change it */
  int size;
  int offset = 0;               /* source byte offset */
  int rlen = 0;                 /* remaining bitfield length */
  unsigned blen;                /* bitfield length */
  unsigned bstr;                /* bitfield starting bit within byte */
  unsigned long long int litval;/* source literal value (if AOP_LIT) */
  unsigned char mask;           /* bitmask within current byte */
  bool needreg;
  int pushedaccs = 0;
  asmop *xsave = NULL;
  int litOffset = 0;
  reg_info *reg;
  struct xbases xbases;

  D (emitcode (";     genPackBitsImmed", ""));
  blen = SPEC_BLEN (etype);
  bstr = SPEC_BSTR (etype);

  mc6800_aopOp (right, ic, false);
  size = AOP_SIZE (right);
  litOffset = decodePointerOffset (left);

  derefaop = aopDerefAop (AOP (result), litOffset);
  derefaop->size = size;
  mc6800_freeAsmop (result, NULL, ic, true);

  rightaop = AOP (right);
  if (IS_AOP_XPTR_IN_X (derefaop) && rightaop->type == AOP_SOF && !mc6800_regDead (X_IDX, ic))
    {
      UNIMPLEMENTED;
      mc6800_freeAsmop (right, NULL, ic, true);
      mc6800_freeAsmop (NULL, derefaop, ic, true);
      return;
    }
  if (IS_AOP_X (rightaop) && (derefaop->type == AOP_SOF || derefaop->type == AOP_XPTR))
    {
      rightx = allocTempAop (2);
      mc6800_storeRegToAop (mc6800_reg_x, rightx, 0);
      mc6800_freeReg (mc6800_reg_x);
      rightaop = rightx;
    }
  else if ((derefaop->type == AOP_SOF || (derefaop->type == AOP_XPTR && !IS_AOP_XPTR_IN_X (derefaop)))
           && !IS_AOP_X (rightaop))
    xsave = saveXIfSurv ();

  if ((IS_AOP_A (rightaop) || IS_AOP_B (rightaop)) && mc6800_regDead (rightaop->aopu.aop_reg[0]->rIdx, ic))
    reg = rightaop->aopu.aop_reg[0];
  else
    reg = mc6800_chooseAcc (ic, MC6800MASK_D);
  needreg = blen < 8 || blen % 8 || rightaop->type != AOP_REG || IS_AOP_X (rightaop);
  if (needreg)
    pushedaccs = mc6800_pushLiveAccs (ic, reg->mask);

  mc6800_setupXBases (&xbases, derefaop, rightaop, NULL);

  value = rightaop;
  if (blen > 8 && rightaop->type != AOP_LIT && rightaop->type != AOP_REG && !rightx)
    {
      value = allocTempAop ((blen + 7) / 8);
      for (offset = 0; offset < value->size; offset++)
        {
          mc6800_switchXToAop (&xbases, rightaop);
          mc6800_loadRegFromAop (reg, rightaop, offset);
          mc6800_storeRegToAop (reg, value, offset);
        }
      offset = 0;
    }

  if (blen < 8)
    {
      mask = ((unsigned char) (0xFF << (blen + bstr)) | (unsigned char) (0xFF >> (8 - bstr)));

      if (rightaop->type == AOP_LIT)
        {
          litval = ullFromVal (rightaop->aopu.aop_lit);
          litval <<= bstr;
          litval &= (~mask) & 0xff;

          mc6800_switchXToAop (&xbases, derefaop);
          mc6800_loadRegFromAop (reg, derefaop, 0);
          if ((mask | litval) != 0xff)
            mc6800_emitOpWithAcc ("and", reg, MODE_IMM, "#0x%02x", mask);
          if (litval)
            mc6800_emitOpWithAcc ("ora", reg, MODE_IMM, "#0x%02llx", litval);
          mc6800_dirtyReg (reg, false);
          mc6800_storeRegToAop (reg, derefaop, 0);
          goto release;
        }

      mc6800_switchXToAop (&xbases, rightaop);
      mc6800_loadRegFromAop (reg, rightaop, 0);
      AccLsh (reg, bstr);
      mc6800_switchXToAop (&xbases, derefaop);
      if (isOperandVolatile (result, false) || IS_VOLATILE (etype))
        {
          const char *tmp = allocTemp ();

          mc6800_emitOpWithAcc ("and", reg, MODE_IMM, "#0x%02x", (~mask) & 0xff);
          mc6800_emitOpWithAcc ("sta", reg, MODE_DIR, "*%s", tmp);
          mc6800_loadRegFromAop (reg, derefaop, 0);
          mc6800_emitOpWithAcc ("and", reg, MODE_IMM, "#0x%02x", mask);
          mc6800_emitOpWithAcc ("ora", reg, MODE_DIR, "*%s", tmp);
          freeTemp (tmp);
        }
      else
        {
          mc6800_accopWithAop ("eor", reg, derefaop, 0);
          mc6800_emitOpWithAcc ("and", reg, MODE_IMM, "#0x%02x", (~mask) & 0xff);
          mc6800_accopWithAop ("eor", reg, derefaop, 0);
        }
      mc6800_dirtyReg (reg, false);
      mc6800_storeRegToAop (reg, derefaop, 0);
      goto release;
    }

  if (rightaop->type == AOP_LIT)
    {
      mc6800_switchXToAop (&xbases, derefaop);
      for (rlen = blen; rlen >= 8; rlen -= 8)
        {
          mc6800_storeConstToAop (byteOfVal (rightaop->aopu.aop_lit, offset), derefaop, size - offset - 1, reg);
          offset++;
        }
    }
  else if (rightaop->type == AOP_REG && !IS_AOP_X (rightaop))
    {
      mc6800_switchXToAop (&xbases, derefaop);
      for (rlen = blen; rlen >= 8; rlen -= 8)
        {
          mc6800_storeRegToAop (rightaop->aopu.aop_reg[offset], derefaop, size - offset - 1);
          offset++;
        }
    }
  else
    {
      for (rlen = blen; rlen >= 8; rlen -= 8)
        {
          mc6800_switchXToAop (&xbases, value);
          mc6800_loadRegFromAop (reg, value, offset);
          mc6800_switchXToAop (&xbases, derefaop);
          mc6800_storeRegToAop (reg, derefaop, size - offset - 1);
          offset++;
        }
    }

  if (rlen)
    {
      mask = (((unsigned char) - 1 << rlen) & 0xff);

      if (rightaop->type == AOP_LIT)
        {
          litval = byteOfVal (rightaop->aopu.aop_lit, offset);
          litval &= (~mask) & 0xff;
          mc6800_switchXToAop (&xbases, derefaop);
          mc6800_loadRegFromAop (reg, derefaop, size - offset - 1);
          if ((mask | litval) != 0xff)
            mc6800_emitOpWithAcc ("and", reg, MODE_IMM, "#0x%02x", mask);
          if (litval)
            mc6800_emitOpWithAcc ("ora", reg, MODE_IMM, "#0x%02llx", litval);
          mc6800_dirtyReg (reg, false);
          mc6800_storeRegToAop (reg, derefaop, size - offset - 1);
          goto release;
        }

      mc6800_switchXToAop (&xbases, value);
      mc6800_loadRegFromAop (reg, value, offset);
      mc6800_switchXToAop (&xbases, derefaop);
      if (isOperandVolatile (result, false) || IS_VOLATILE (etype))
        {
          const char *tmp = allocTemp ();

          mc6800_emitOpWithAcc ("and", reg, MODE_IMM, "#0x%02x", (~mask) & 0xff);
          mc6800_emitOpWithAcc ("sta", reg, MODE_DIR, "*%s", tmp);
          mc6800_loadRegFromAop (reg, derefaop, size - offset - 1);
          mc6800_emitOpWithAcc ("and", reg, MODE_IMM, "#0x%02x", mask);
          mc6800_emitOpWithAcc ("ora", reg, MODE_DIR, "*%s", tmp);
          freeTemp (tmp);
        }
      else
        {
          mc6800_accopWithAop ("eor", reg, derefaop, size - offset - 1);
          mc6800_emitOpWithAcc ("and", reg, MODE_IMM, "#0x%02x", (~mask) & 0xff);
          mc6800_accopWithAop ("eor", reg, derefaop, size - offset - 1);
        }
      mc6800_dirtyReg (reg, false);
      mc6800_storeRegToAop (reg, derefaop, size - offset - 1);
    }

release:
  if (value != rightaop)
    freeTempAop (value);
  mc6800_freeXBases (&xbases);
  if (rightx)
    {
      if (!mc6800_regDead (X_IDX, ic))
        mc6800_loadRegFromAop (mc6800_reg_x, rightx, 0);
      freeTempAop (rightx);
    }
  if (needreg)
    mc6800_pullAccs (pushedaccs);
  if (xsave)
    restoreX (xsave);
  mc6800_freeAsmop (right, NULL, ic, true);
  mc6800_freeAsmop (NULL, derefaop, ic, true);
}

static void
genDataPointerSet1 (asmop *derefaop, asmop *right, const iCode *ic)
{
  reg_info *acc;
  int pushedaccs;
  struct xbases xbases;

  if (right->type == AOP_REG)
    {
      mc6800_setupXForAop (derefaop);
      mc6800_storeRegToAop (right->aopu.aop_reg[0], derefaop, 0);
      return;
    }

  if (right->type == AOP_LIT && mc6800_aopIsLitVal (right, 0, 1, 0))
    {
      mc6800_setupXForAop (derefaop);
      emitOp_o ("clr", derefaop, 0);
      return;
    }

  if (right->type == AOP_LIT)
    {
      acc = mc6800_chooseAcc (ic, MC6800MASK_D);
      pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
      mc6800_setupXForAop (derefaop);
      mc6800_storeConstToAop (byteOfVal (right->aopu.aop_lit, 0), derefaop, 0, acc);
      mc6800_pullAccs (pushedaccs);
      return;
    }

  acc = mc6800_chooseAcc (ic, MC6800MASK_D);
  pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
  mc6800_setupXBases (&xbases, right, NULL, derefaop);
  mc6800_switchXToAop (&xbases, right);
  mc6800_loadRegFromAop (acc, right, 0);
  mc6800_switchXToAop (&xbases, derefaop);
  mc6800_storeRegToAop (acc, derefaop, 0);
  mc6800_freeXBases (&xbases);
  mc6800_pullAccs (pushedaccs);
}

static void
genDataPointerSet2 (asmop *derefaop, asmop *right, const iCode *ic)
{
  reg_info *acc;
  int pushedaccs;
  struct xbases xbases;
  int offset;

  if (IS_AOP_X (right) && derefaop->type == AOP_SOF)
    {
      acc = mc6800_chooseAcc (ic, MC6800MASK_D);
      pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
      storeXToSof (derefaop, 0, acc);
      mc6800_freeReg (acc);
      mc6800_pullAccs (pushedaccs);
      return;
    }

  if (IS_AOP_X (right) && derefaop->type == AOP_XPTR)
    {
      asmop *rightx = allocTempAop (2);

      mc6800_storeRegToAop (mc6800_reg_x, rightx, 0);
      mc6800_freeReg (mc6800_reg_x);
      genDataPointerSet2 (derefaop, rightx, ic);
      if (!mc6800_regDead (X_IDX, ic))
        mc6800_loadRegFromAop (mc6800_reg_x, rightx, 0);
      freeTempAop (rightx);
      return;
    }

  if (IS_AOP_X (right))
    {
      mc6800_storeRegToAop (mc6800_reg_x, derefaop, 0);
      return;
    }

  if (IS_AOP_D (right))
    {
      mc6800_setupXForAop (derefaop);
      mc6800_storeRegToAop (mc6800_reg_a, derefaop, 1);
      mc6800_storeRegToAop (mc6800_reg_b, derefaop, 0);
      return;
    }

  if (right->type == AOP_STL)
    {
      acc = mc6800_chooseAcc (ic, MC6800MASK_D);
      pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);

      mc6800_setupXForAop (derefaop);
      makeAopFromStl (derefaop, right, acc);
      mc6800_pullAccs (pushedaccs);
      return;
    }

  if ((derefaop->type == AOP_DIR || derefaop->type == AOP_EXT) && mc6800_regDead (X_IDX, ic))
    {
      mc6800_setupXForAop (right);
      mc6800_loadRegFromAop (mc6800_reg_x, right, 0);
      mc6800_storeRegToAop (mc6800_reg_x, derefaop, 0);
      mc6800_freeReg (mc6800_reg_x);
      return;
    }

  if (right->type == AOP_LIT && mc6800_aopIsLitVal (right, 0, 2, 0))
    {
      mc6800_setupXForAop (derefaop);
      for (offset = 1; offset >= 0; offset--)
        emitOp_o ("clr", derefaop, offset);
      return;
    }

  if (right->type == AOP_LIT)
    {
      acc = mc6800_chooseAcc (ic, MC6800MASK_D);
      pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
      mc6800_setupXForAop (derefaop);

      int lo = byteOfVal (right->aopu.aop_lit, 0);
      int hi = byteOfVal (right->aopu.aop_lit, 1);
      if (lo == hi)
        {
          loadRegFromConst (acc, lo);
          mc6800_storeRegToAop (acc, derefaop, 1);
          mc6800_storeRegToAop (acc, derefaop, 0);
          mc6800_pullAccs (pushedaccs);
          return;
        }
      for (offset = 1; offset >= 0; offset--)
        {
          int c = byteOfVal (right->aopu.aop_lit, offset);

          if (!c)
            emitOp_o ("clr", derefaop, offset);
          else
            mc6800_storeConstToAop (c, derefaop, offset, acc);
        }
      mc6800_pullAccs (pushedaccs);
      return;
    }

  if (mc6800_regDead (A_IDX, ic) && mc6800_regDead (B_IDX, ic))
    {
      mc6800_setupXBases (&xbases, right, NULL, derefaop);
      mc6800_switchXToAop (&xbases, right);
      mc6800_loadRegFromAop (mc6800_reg_a, right, 1);
      mc6800_loadRegFromAop (mc6800_reg_b, right, 0);
      mc6800_switchXToAop (&xbases, derefaop);
      mc6800_storeRegToAop (mc6800_reg_a, derefaop, 1);
      mc6800_storeRegToAop (mc6800_reg_b, derefaop, 0);
      mc6800_freeXBases (&xbases);
      return;
    }

  acc = mc6800_chooseAcc (ic, MC6800MASK_D);
  pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
  mc6800_setupXBases (&xbases, right, NULL, derefaop);
  mc6800_switchXToAop (&xbases, right);
  mc6800_loadRegFromAop (acc, right, 1);
  mc6800_switchXToAop (&xbases, derefaop);
  mc6800_storeRegToAop (acc, derefaop, 1);
  mc6800_switchXToAop (&xbases, right);
  mc6800_loadRegFromAop (acc, right, 0);
  mc6800_switchXToAop (&xbases, derefaop);
  mc6800_storeRegToAop (acc, derefaop, 0);
  mc6800_freeXBases (&xbases);
  mc6800_pullAccs (pushedaccs);
}

static void
genDataPointerSetMANY (asmop *derefaop, asmop *right, const iCode *ic)
{
  reg_info *acc;
  int pushedaccs;
  struct xbases xbases;
  int offset;

  if (right->type == AOP_LIT && derefaop->size <= sizeof (unsigned long long)
      && mc6800_aopIsLitVal (right, 0, derefaop->size, 0))
    {
      mc6800_setupXForAop (derefaop);
      for (offset = derefaop->size - 1; offset >= 0; offset--)
        emitOp_o ("clr", derefaop, offset);
      return;
    }

  if (right->type == AOP_LIT)
    {
      acc = mc6800_chooseAcc (ic, MC6800MASK_D);
      pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
      mc6800_setupXForAop (derefaop);
      for (offset = derefaop->size - 1; offset >= 0; offset--)
        {
          int c = byteOfVal (right->aopu.aop_lit, offset);

          if (!c)
            emitOp_o ("clr", derefaop, offset);
          else
            mc6800_storeConstToAop (c, derefaop, offset, acc);
        }
      mc6800_pullAccs (pushedaccs);
      return;
    }

  if (mc6800_regDead (A_IDX, ic) && mc6800_regDead (B_IDX, ic))
    {
      mc6800_setupXBases (&xbases, right, NULL, derefaop);
      for (offset = derefaop->size; offset > 0; offset -= 2)
        {
          mc6800_switchXToAop (&xbases, right);
          if (offset > 1)
            mc6800_loadRegFromAop (mc6800_reg_a, right, offset - 1);
          mc6800_loadRegFromAop (mc6800_reg_b, right, offset > 1 ? offset - 2 : 0);
          mc6800_switchXToAop (&xbases, derefaop);
          if (offset > 1)
            mc6800_storeRegToAop (mc6800_reg_a, derefaop, offset - 1);
          mc6800_storeRegToAop (mc6800_reg_b, derefaop, offset > 1 ? offset - 2 : 0);
        }
      mc6800_freeXBases (&xbases);
      return;
    }

  acc = mc6800_chooseAcc (ic, MC6800MASK_D);
  pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
  mc6800_setupXBases (&xbases, right, NULL, derefaop);
  for (offset = derefaop->size - 1; offset >= 0; offset--)
    {
      mc6800_switchXToAop (&xbases, right);
      mc6800_loadRegFromAop (acc, right, offset);
      mc6800_switchXToAop (&xbases, derefaop);
      mc6800_storeRegToAop (acc, derefaop, offset);
    }
  mc6800_freeXBases (&xbases);
  mc6800_pullAccs (pushedaccs);
}

/*-----------------------------------------------------------------*/
/* genDataPointerStore - store right to derefaop, by size          */
/*-----------------------------------------------------------------*/
static void
genDataPointerStore (asmop *derefaop, asmop *right, const iCode *ic)
{
  if (derefaop->size == 1)
    genDataPointerSet1 (derefaop, right, ic);
  else if (derefaop->size == 2)
    genDataPointerSet2 (derefaop, right, ic);
  else
    genDataPointerSetMANY (derefaop, right, ic);
}

/*-----------------------------------------------------------------*/
/* genDataPointerSet - remat pointer to data space                 */
/*-----------------------------------------------------------------*/
static void
genDataPointerSet (operand * left, operand * right, operand * result, iCode * ic)
{
  int size;
  asmop *derefaop;
  int litOffset = 0;
  asmop *xsave = NULL;

  D (emitcode (";     genDataPointerSet", ""));

  mc6800_aopOp (right, ic, false);
  size = AOP_SIZE (right);
  litOffset = decodePointerOffset (left);

  derefaop = aopDerefAop (AOP (result), litOffset);
  derefaop->size = size;
  mc6800_freeAsmop (result, NULL, ic, true);

  if (IS_AOP_XPTR_IN_X (derefaop) && AOP_TYPE (right) == AOP_SOF && !mc6800_regDead (X_IDX, ic))
    {
      UNIMPLEMENTED;
      mc6800_freeAsmop (right, NULL, ic, true);
      mc6800_freeAsmop (NULL, derefaop, ic, true);
      return;
    }

  if ((derefaop->type == AOP_SOF || (derefaop->type == AOP_XPTR && !IS_AOP_XPTR_IN_X (derefaop)))
      && !IS_AOP_X (AOP (right)))
    xsave = saveXIfSurv ();

  genDataPointerStore (derefaop, AOP (right), ic);

  if (xsave)
    restoreX (xsave);

  mc6800_freeAsmop (right, NULL, ic, true);
  mc6800_freeAsmop (NULL, derefaop, ic, true);
}


/*-----------------------------------------------------------------*/
/* genPointerSet - stores the value into a pointer location        */
/*-----------------------------------------------------------------*/
static void
genPointerSet (iCode * ic)
{
  operand *left = IC_LEFT (ic);
  operand *right = IC_RIGHT (ic);
  operand *result = IC_RESULT (ic);

  D (emitcode (";     genPointerSet", ""));

  wassert (operandType (result)->next);
  mc6800_aopOp (result, ic, false);

  if (!IS_BITVAR (operandType (result)->next))
    genDataPointerSet (left, right, result, ic);
  else
    genPackBitsImmed (result, left, operandType (result)->next, right, ic);
}

/*-----------------------------------------------------------------*/
/* genIfx - generate code for Ifx statement                        */
/*-----------------------------------------------------------------*/
static void
genIfx (iCode * ic)
{
  operand *cond = IC_COND (ic);

  D (emitcode (";     genIfx", ""));

  mc6800_aopOp (cond, ic, false);
  mc6800_setupXForAop (AOP (cond));

  /* If the condition is a literal, we can just do an unconditional */
  /* branch or no branch */
  if (AOP_TYPE (cond) == AOP_LIT || AOP_TYPE (cond) == AOP_STL)
    {
      unsigned long long lit = AOP_TYPE (cond) == AOP_STL ? 1 : ullFromVal (AOP (cond)->aopu.aop_lit);
      mc6800_freeAsmop (cond, NULL, ic, true);

      if (lit)
        {
          if (IC_TRUE (ic))
            mc6800_emitBranch ("jmp", IC_TRUE (ic));
        }
      else
        {
          if (IC_FALSE (ic))
            mc6800_emitBranch ("jmp", IC_FALSE (ic));
        }
      ic->generated = 1;
      return;
    }

  /* evaluate the operand */
  if (AOP_TYPE (cond) != AOP_CRY)
    {
      asmop *aop = AOP (cond);
      int offset = aop->size - 1;
      reg_info *reg = aop->type == AOP_REG ? aop->aopu.aop_reg[0] : NULL;

      if (aop->size == 1 && (reg == mc6800_reg_a || reg == mc6800_reg_b))
        mc6800_emitOpWithAcc ("tst", reg, MODE_INH, "");
      else if (IS_AOP_X (aop))
        mc6800_emitOp ("cpx", MODE_IMM, "#0");
      else if (IS_AOP_D (aop))
        {
          symbol *tlbl = (regalloc_dry_run ? 0 : newiTempLabel (NULL));

          mc6800_emitOp ("tstb", MODE_INH, "");
          mc6800_emitBranch ("bne", tlbl);
          mc6800_emitOp ("tsta", MODE_INH, "");
          if (!regalloc_dry_run)
            mc6800_emitLabel (tlbl);
        }
      else if (aop->type == AOP_REG)
        werror (E_INTERNAL_ERROR, __FILE__, __LINE__, "Bad rIdx in genIfx");
      else if (aop->size == 2 && !IS_FLOAT (operandType (cond)) && mc6800_regDead (X_IDX, ic) &&
        (aop->type == AOP_DIR || aop->type == AOP_EXT || aop->type == AOP_IMMD))
        {
          emitOpw_o ("ldx", aop, 0);
          mc6800_dirtyReg (mc6800_reg_x, false);
        }
      else if (aop->size == 1 && !mc6800_regDead (A_IDX, ic) && !mc6800_regDead (B_IDX, ic))
        mc6800_rmwWithAop ("tst", aop, 0);
      else
        {
          int pushedaccs;

          reg = mc6800_chooseAcc (ic, MC6800MASK_D);
          pushedaccs = mc6800_pushLiveAccs (ic, reg->mask);
          mc6800_loadRegFromAop (reg, aop, offset--);
          if (IS_FLOAT (operandType (cond)))
            mc6800_emitOpWithAcc ("and", reg, MODE_IMM, "#0x7F");
          while (offset >= 0)
            mc6800_accopWithAop ("ora", reg, aop, offset--);
          if (aop->size > 1)
            mc6800_dirtyReg (reg, false);
          mc6800_pullAccs (pushedaccs);
        }
    }
  /* the result is now in the z flag bit */
  mc6800_freeAsmop (cond, NULL, ic, true);

  mc6800_genIfxJump (ic, "a");

  ic->generated = 1;
}

/*-----------------------------------------------------------------*/
/* genAddrOf - generates code for address of                       */
/*-----------------------------------------------------------------*/
static void
genAddrOf (iCode * ic)
{
  symbol *sym = OP_SYMBOL (IC_LEFT (ic));
  asmop *aopr;
  int size, offset;
  reg_info *acc;
  int pushedaccs;
  struct dbuf_s dbuf;

  D (emitcode (";     genAddrOf", ""));

  mc6800_aopOp (IC_RESULT (ic), ic, false);
  aopr = AOP (IC_RESULT (ic));

  /* if the operand is on the stack then we
     need to get the stack offset of this
     variable */
  if (sym->onStack)
    {
      asmop *stl = newAsmop (AOP_STL);

      stl->aopu.aop_stk = sym->stack + (sym->stack > 0 ? _G.param_offset : 0);
      stl->size = 2;
      if (IS_AOP_X (aopr))
        loadXFromStl (ic, stl);
      else if (IS_AOP_D (aopr))
        mc6800_loadRegFromAop (mc6800_reg_d, stl, 0);
      else
        {
          acc = mc6800_chooseAcc (ic, MC6800MASK_D);
          pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
          mc6800_setupXForAop (aopr);
          makeAopFromStl (aopr, stl, acc);
          mc6800_pullAccs (pushedaccs);
        }
      goto release;
    }

  if (IS_AOP_X (aopr))
    {
      loadRegFromImm (mc6800_reg_x, sym->rname);
      goto release;
    }

  /* object not on stack then we need the name */
  size = AOP_SIZE (IC_RESULT (ic));
  wassertl (size <= 2, "genAddrOf: result wider than a pointer");
  offset = 0;
  acc = AOP_TYPE (IC_RESULT (ic)) == AOP_REG ? NULL : mc6800_chooseAcc (ic, MC6800MASK_D);
  pushedaccs = mc6800_pushLiveAccs (ic, acc ? acc->mask : 0);

  while (size--)
    {
      dbuf_init (&dbuf, 64);
      switch (offset)
        {
        case 0:
          dbuf_printf (&dbuf, "#%s", sym->rname);
          break;
        case 1:
          dbuf_printf (&dbuf, "#>%s", sym->rname);
          break;
        }
      storeImmToAop (dbuf_detach_c_str (&dbuf), AOP (IC_RESULT (ic)), offset++, acc);
    }
  if (acc)
    mc6800_freeReg (acc);
  mc6800_pullAccs (pushedaccs);

release:
  mc6800_freeAsmop (IC_RESULT (ic), NULL, ic, true);
}

static void
genAssign1 (operand *result, operand *right, const iCode *ic)
{
  int pushedaccs;
  reg_info *acc;
  struct xbases xbases;

  if (AOP_TYPE (result) == AOP_REG)
    {
      mc6800_setupXForAop (AOP (right));
      mc6800_loadRegFromAop (AOP (result)->aopu.aop_reg[0], AOP (right), 0);
      return;
    }
  if (AOP_TYPE (right) == AOP_REG)
    {
      mc6800_setupXForAop (AOP (result));
      mc6800_storeRegToAop (AOP (right)->aopu.aop_reg[0], AOP (result), 0);
      return;
    }

  if ((AOP_TYPE (result) == AOP_EXT || AOP_TYPE (result) == AOP_SOF)
      && mc6800_aopIsLitVal (AOP (right), 0, 1, 0)
      && !isOperandVolatile (result, false))
    {
      mc6800_setupXForAop (AOP (result));
      mc6800_storeConstToAop (0, AOP (result), 0, mc6800_reg_a);
      return;
    }

  acc = mc6800_chooseAcc (ic, MC6800MASK_D);
  pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
  mc6800_setupXBases (&xbases, AOP (right), NULL, AOP (result));
  mc6800_switchXToAop (&xbases, AOP (right));
  mc6800_loadRegFromAop (acc, AOP (right), 0);
  mc6800_switchXToAop (&xbases, AOP (result));
  mc6800_storeRegToAop (acc, AOP (result), 0);
  mc6800_freeXBases (&xbases);
  mc6800_pullAccs (pushedaccs);
}

static void
genAssign2 (operand *result, operand *right, iCode *ic)
{
  int pushedaccs;
  reg_info *acc;
  struct xbases xbases;
  int offset;

  if (IS_AOP_X (AOP (right)) && AOP_TYPE (result) == AOP_SOF)
    {
      UNIMPLEMENTED;
      return;
    }
  if (IS_AOP_X (AOP (result)) && AOP_SIZE (right) == 1)
    {
      const char *tmp = allocTemp ();

      acc = mc6800_chooseAcc (ic, MC6800MASK_D);
      pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
      mc6800_setupXForAop (AOP (right));
      mc6800_loadRegFromAop (acc, AOP (right), 0);
      mc6800_emitOpWithAcc ("sta", acc, MODE_DIR, "*%s+1", tmp);
      mc6800_pullAccs (pushedaccs);
      mc6800_emitOp ("clr", MODE_EXT, "%s", tmp);
      mc6800_emitOp ("ldx", MODE_DIR, "*%s", tmp);
      freeTemp (tmp);
      mc6800_dirtyReg (mc6800_reg_x, false);
      return;
    }
  if (IS_AOP_X (AOP (result)) && AOP_TYPE (right) == AOP_STL)
    {
      loadXFromStl (ic, AOP (right));
      return;
    }
  if (AOP_TYPE (result) == AOP_REG)
    {
      mc6800_setupXForAop (AOP (right));
      mc6800_loadRegFromAop (IS_AOP_X (AOP (result)) ? mc6800_reg_x : mc6800_reg_d, AOP (right), 0);
      return;
    }
  if (AOP_TYPE (right) == AOP_REG && AOP_SIZE (right) == 2)
    {
      mc6800_setupXForAop (AOP (result));
      mc6800_storeRegToAop (IS_AOP_X (AOP (right)) ? mc6800_reg_x : mc6800_reg_d, AOP (result), 0);
      return;
    }
  if (AOP_TYPE (right) == AOP_STL)
    {
      acc = mc6800_chooseAcc (ic, MC6800MASK_D);
      pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
      mc6800_setupXForAop (AOP (result));
      makeAopFromStl (AOP (result), AOP (right), acc);
      mc6800_pullAccs (pushedaccs);
      return;
    }
  if (AOP_SIZE (right) == 2 && AOP_TYPE (result) != AOP_SOF && mc6800_regDead (X_IDX, ic))
    {
      mc6800_setupXForAop (AOP (right));
      mc6800_loadRegFromAop (mc6800_reg_x, AOP (right), 0);
      mc6800_storeRegToAop (mc6800_reg_x, AOP (result), 0);
      mc6800_freeReg (mc6800_reg_x);
      return;
    }

  acc = mc6800_chooseAcc (ic, MC6800MASK_D);
  pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
  mc6800_setupXBases (&xbases, AOP (right), NULL, AOP (result));
  if (AOP_TYPE (right) == AOP_LIT)
    {
      int lo = byteOfVal (AOP (right)->aopu.aop_lit, 0);
      int hi = byteOfVal (AOP (right)->aopu.aop_lit, 1);

      if (lo && lo == hi)
        {
          loadRegFromConst (acc, lo);
          mc6800_switchXToAop (&xbases, AOP (result));
          mc6800_storeRegToAop (acc, AOP (result), 0);
          mc6800_storeRegToAop (acc, AOP (result), 1);
          goto release;
        }
    }
  for (offset = 0; offset < 2; offset++)
    {
      mc6800_switchXToAop (&xbases, AOP (right));
      mc6800_loadRegFromAop (acc, AOP (right), offset);
      mc6800_switchXToAop (&xbases, AOP (result));
      mc6800_storeRegToAop (acc, AOP (result), offset);
    }
release:
  mc6800_freeXBases (&xbases);
  mc6800_pullAccs (pushedaccs);
}

static void
genAssignMANY (operand *result, operand *right, const iCode *ic)
{
  int pushedaccs;
  reg_info *acc;
  struct xbases xbases;
  int offset;

  acc = mc6800_chooseAcc (ic, MC6800MASK_D);
  pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
  mc6800_setupXBases (&xbases, AOP (right), NULL, AOP (result));
  for (offset = 0; offset < AOP_SIZE (result); offset++)
    {
      mc6800_switchXToAop (&xbases, AOP (right));
      mc6800_loadRegFromAop (acc, AOP (right), offset);
      mc6800_switchXToAop (&xbases, AOP (result));
      mc6800_storeRegToAop (acc, AOP (result), offset);
    }
  mc6800_freeXBases (&xbases);
  mc6800_pullAccs (pushedaccs);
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

  if (operandsEqu (result, right) || mc6800_sameRegs (AOP (right), AOP (result)))
    goto release;

  if (AOP_SIZE (result) == 1)
    genAssign1 (result, right, ic);
  else if (AOP_SIZE (result) == 2)
    genAssign2 (result, right, ic);
  else
    genAssignMANY (result, right, ic);

release:
  mc6800_freeAsmop (right, NULL, ic, true);
  mc6800_freeAsmop (result, NULL, ic, true);
}

/*-----------------------------------------------------------------*/
/* genJumpTab - generates code for jump table                       */
/*-----------------------------------------------------------------*/
static void
genJumpTab (iCode * ic)
{
  symbol *jtab;
  symbol *jtablbl = (regalloc_dry_run ? 0 : newiTempLabel (NULL));
  asmop *tmpaop;
  int pushedaccs;
  reg_info *reg;

  D (emitcode (";     genJumpTab", ""));

  mc6800_aopOp (IC_JTCOND (ic), ic, false);

  mc6800_setupXForAop (AOP (IC_JTCOND (ic)));

  reg = (IS_AOP_A (AOP (IC_JTCOND (ic))) || IS_AOP_B (AOP (IC_JTCOND (ic)))) ?
    AOP (IC_JTCOND (ic))->aopu.aop_reg[0] : mc6800_chooseAcc (ic, MC6800MASK_D);
  if (elementsInSet (IC_JTLABELS (ic)) <= 4 && mc6800_regDead (reg->rIdx, ic))
    {
      int count = elementsInSet (IC_JTLABELS (ic));

      mc6800_loadRegFromAop (reg, AOP (IC_JTCOND (ic)), 0);
      mc6800_freeAsmop (IC_JTCOND (ic), NULL, ic, true);
      mc6800_emitOpWithAcc ("tst", reg, MODE_INH, "");
      for (jtab = setFirstItem (IC_JTLABELS (ic)); jtab; jtab = setNextItem (IC_JTLABELS (ic)))
        {
          symbol *tlbl;

          if (--count == 0)
            {
              mc6800_emitBranch ("jmp", jtab);
              break;
            }
          if (count + 1 < elementsInSet (IC_JTLABELS (ic)))
            mc6800_emitOpWithAcc ("dec", reg, MODE_INH, "");
          tlbl = (regalloc_dry_run ? 0 : newiTempLabel (NULL));
          mc6800_emitBranch ("bne", tlbl);
          mc6800_emitBranch ("jmp", jtab);
          if (!regalloc_dry_run)
            mc6800_emitLabel (tlbl);
        }
      return;
    }

  if (!mc6800_regDead (X_IDX, ic))
    UNIMPLEMENTED;

  pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_D);
  mc6800_loadRegFromAop (mc6800_reg_b, AOP (IC_JTCOND (ic)), 0);
  mc6800_freeAsmop (IC_JTCOND (ic), NULL, ic, true);
  mc6800_emitOp ("clra", MODE_INH, "");
  mc6800_emitOp ("aslb", MODE_INH, "");
  mc6800_emitOp ("rola", MODE_INH, "");
  mc6800_emitOp ("addb", MODE_IMM, "#<%05d$", regalloc_dry_run ? 0 : labelKey2num (jtablbl->key));
  mc6800_emitOp ("adca", MODE_IMM, "#>%05d$", regalloc_dry_run ? 0 : labelKey2num (jtablbl->key));
  tmpaop = allocTempAop (2);
  mc6800_storeRegToAop (mc6800_reg_d, tmpaop, 0);
  mc6800_loadRegFromAop (mc6800_reg_x, tmpaop, 0);
  freeTempAop (tmpaop);
  mc6800_emitOp ("ldx", MODE_IDX, "0,x");
  mc6800_pullAccs (pushedaccs);
  mc6800_emitOp ("jmp", MODE_IDX, "0,x");

  if (!regalloc_dry_run)
    mc6800_emitLabel (jtablbl);
  for (jtab = setFirstItem (IC_JTLABELS (ic)); jtab; jtab = setNextItem (IC_JTLABELS (ic)))
    {
      if (!regalloc_dry_run)
        emitcode (".dw", "%05d$", labelKey2num (jtab->key));
      regalloc_dry_run_cost += 2;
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
      symbol *tlbl = regalloc_dry_run ? 0 : newiTempLabel (0);
      mc6800_emitOpWithAcc ("bit", reg, MODE_IMM, "#0x%02x", 1u << (topbits - 1));
      mc6800_emitBranch ("beq", tlbl);
      mc6800_emitOpWithAcc ("ora", reg, MODE_IMM, "#0x%02x", ~topbytemask & 0xff);
      mc6800_emitLabel (tlbl);
    }
}

static void
genCast1 (operand *result, operand *right, bool fixtopbyte, const iCode *ic)
{
  sym_link *resulttype = operandType (result);
  reg_info *acc;
  int pushedaccs;
  struct xbases xbases;

  if (AOP_TYPE (right) == AOP_STL)
    {
      unsigned resultMask = AOP_TYPE (result) == AOP_REG ? AOP (result)->aopu.aop_reg[0]->mask : 0;

      pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_D & ~resultMask);
      loadDFromStl (AOP (right));
      if (fixtopbyte)
        fixTopByte (mc6800_reg_b, resulttype);
      mc6800_setupXForAop (AOP (result));
      mc6800_storeRegToAop (mc6800_reg_b, AOP (result), 0);
      mc6800_pullAccs (pushedaccs);
      return;
    }

  if (AOP_TYPE (result) == AOP_REG)
    {
      mc6800_setupXForAop (AOP (right));
      mc6800_loadRegFromAop (AOP (result)->aopu.aop_reg[0], AOP (right), 0);
      if (fixtopbyte)
        fixTopByte (AOP (result)->aopu.aop_reg[0], resulttype);
      return;
    }

  if (AOP_TYPE (right) == AOP_REG)
    {
      acc = AOP (right)->aopu.aop_reg[0];
      if (fixtopbyte)
        {
          pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
          fixTopByte (acc, resulttype);
        }
      mc6800_setupXForAop (AOP (result));
      mc6800_storeRegToAop (acc, AOP (result), 0);
      if (fixtopbyte)
        mc6800_pullAccs (pushedaccs);
      return;
    }

  acc = mc6800_chooseAcc (ic, MC6800MASK_D);
  pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
  mc6800_setupXBases (&xbases, AOP (right), NULL, AOP (result));
  mc6800_switchXToAop (&xbases, AOP (right));
  mc6800_loadRegFromAop (acc, AOP (right), 0);
  if (fixtopbyte)
    fixTopByte (acc, resulttype);
  mc6800_switchXToAop (&xbases, AOP (result));
  mc6800_storeRegToAop (acc, AOP (result), 0);
  mc6800_freeXBases (&xbases);
  mc6800_pullAccs (pushedaccs);
}

static void
genCast2 (operand *result, operand *right, bool fixtopbyte, iCode *ic)
{
  sym_link *resulttype = operandType (result);
  sym_link *righttype = operandType (right);
  bool signExtend = AOP_SIZE (right) == 1 && !IS_BOOL (righttype) && IS_SPEC (righttype) && !SPEC_USIGN (righttype);
  reg_info *acc;
  int pushedaccs = 0;
  struct xbases xbases;

  if (IS_AOP_X (AOP (result)))
    {
      if (AOP_TYPE (right) == AOP_STL)
        loadXFromStl (ic, AOP (right));
      else
        {
          mc6800_setupXForAop (AOP (right));
          mc6800_loadRegFromAop (mc6800_reg_x, AOP (right), 0);
        }
      if (fixtopbyte)
        {
          acc = mc6800_chooseAcc (ic, MC6800MASK_D);
          pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
          mc6800_loadRegFromAop (acc, AOP (result), 1);
          fixTopByte (acc, resulttype);
          mc6800_storeRegToAop (acc, AOP (result), 1);
        }
      mc6800_pullAccs (pushedaccs);
      return;
    }

  if (IS_AOP_D (AOP (result)))
    {
      mc6800_setupXForAop (AOP (right));
      if (AOP_SIZE (right) == 1)
        {
          mc6800_loadRegFromAop (mc6800_reg_b, AOP (right), 0);
          if (signExtend)
            {
              mc6800_emitOp ("tba", MODE_INH, "");
              mc6800_emitOp ("rola", MODE_INH, "");
              mc6800_emitOp ("ldaa", MODE_IMM, "#0x00");
              mc6800_emitOp ("sbca", MODE_IMM, "#0x00");
              mc6800_dirtyReg (mc6800_reg_a, false);
              mc6800_useReg (mc6800_reg_a);
            }
          else
            loadRegFromConst (mc6800_reg_a, 0);
        }
      else
        mc6800_loadRegFromAop (mc6800_reg_d, AOP (right), 0);
      if (fixtopbyte)
        fixTopByte (mc6800_reg_a, resulttype);
      return;
    }

  if (IS_AOP_X (AOP (right)) && !fixtopbyte && AOP_TYPE (result) == AOP_SOF)
    {
      acc = mc6800_chooseAcc (ic, MC6800MASK_D);
      pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
      storeXToSof (AOP (result), 0, acc);
      mc6800_freeReg (acc);
      mc6800_pullAccs (pushedaccs);
      return;
    }

  if (IS_AOP_X (AOP (right)) && !fixtopbyte)
    {
      mc6800_storeRegToAop (mc6800_reg_x, AOP (result), 0);
      return;
    }

  if (IS_AOP_D (AOP (right)))
    {
      if (fixtopbyte)
        {
          pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_A);
          fixTopByte (mc6800_reg_a, resulttype);
        }
      mc6800_setupXForAop (AOP (result));
      mc6800_storeRegToAop (mc6800_reg_d, AOP (result), 0);
      mc6800_pullAccs (pushedaccs);
      return;
    }

  if (IS_AOP_A (AOP (right)) || IS_AOP_B (AOP (right)))
    {
      acc = AOP (right)->aopu.aop_reg[0];
      if (signExtend)
        pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
      mc6800_setupXForAop (AOP (result));
      mc6800_storeRegToAop (acc, AOP (result), 0);
      if (signExtend)
        {
          mc6800_emitOpWithAcc ("rol", acc, MODE_INH, "");
          mc6800_emitOpWithAcc ("lda", acc, MODE_IMM, "#0x00");
          mc6800_emitOpWithAcc ("sbc", acc, MODE_IMM, "#0x00");
          mc6800_dirtyReg (acc, false);
          if (fixtopbyte)
            fixTopByte (acc, resulttype);
          mc6800_storeRegToAop (acc, AOP (result), 1);
          mc6800_pullAccs (pushedaccs);
        }
      else
        mc6800_rmwWithAop ("clr", AOP (result), 1);
      return;
    }

  if (AOP_SIZE (right) == 1)
    {
      acc = mc6800_chooseAcc (ic, MC6800MASK_D);
      pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
      mc6800_setupXBases (&xbases, AOP (right), NULL, AOP (result));
      mc6800_switchXToAop (&xbases, AOP (right));
      mc6800_loadRegFromAop (acc, AOP (right), 0);
      mc6800_switchXToAop (&xbases, AOP (result));
      mc6800_storeRegToAop (acc, AOP (result), 0);
      if (signExtend)
        {
          mc6800_emitOpWithAcc ("rol", acc, MODE_INH, "");
          mc6800_emitOpWithAcc ("lda", acc, MODE_IMM, "#0x00");
          mc6800_emitOpWithAcc ("sbc", acc, MODE_IMM, "#0x00");
          mc6800_dirtyReg (acc, false);
          if (fixtopbyte)
            fixTopByte (acc, resulttype);
          mc6800_storeRegToAop (acc, AOP (result), 1);
        }
      else
        mc6800_rmwWithAop ("clr", AOP (result), 1);
      mc6800_freeXBases (&xbases);
      mc6800_pullAccs (pushedaccs);
      return;
    }

  if (AOP_TYPE (right) == AOP_STL)
    {
      acc = mc6800_chooseAcc (ic, MC6800MASK_D);
      pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
      mc6800_setupXForAop (AOP (result));
      makeAopFromStl (AOP (result), AOP (right), acc);
      if (fixtopbyte)
        {
          mc6800_loadRegFromAop (acc, AOP (result), 1);
          fixTopByte (acc, resulttype);
          mc6800_storeRegToAop (acc, AOP (result), 1);
        }
      mc6800_pullAccs (pushedaccs);
      return;
    }

  if (!fixtopbyte && (AOP_TYPE (result) == AOP_DIR || AOP_TYPE (result) == AOP_EXT) && mc6800_regDead (X_IDX, ic))
    {
      mc6800_setupXForAop (AOP (right));
      mc6800_loadRegFromAop (mc6800_reg_x, AOP (right), 0);
      mc6800_storeRegToAop (mc6800_reg_x, AOP (result), 0);
      mc6800_freeReg (mc6800_reg_x);
      return;
    }

  acc = mc6800_chooseAcc (ic, MC6800MASK_D);
  pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
  mc6800_setupXBases (&xbases, AOP (right), NULL, AOP (result));
  mc6800_switchXToAop (&xbases, AOP (right));
  mc6800_loadRegFromAop (acc, AOP (right), 1);
  if (fixtopbyte)
    fixTopByte (acc, resulttype);
  mc6800_switchXToAop (&xbases, AOP (result));
  mc6800_storeRegToAop (acc, AOP (result), 1);
  mc6800_switchXToAop (&xbases, AOP (right));
  mc6800_loadRegFromAop (acc, AOP (right), 0);
  mc6800_switchXToAop (&xbases, AOP (result));
  mc6800_storeRegToAop (acc, AOP (result), 0);
  mc6800_freeXBases (&xbases);
  mc6800_pullAccs (pushedaccs);
}

static void
genCastMANY (operand *result, operand *right, bool fixtopbyte, const iCode *ic)
{
  sym_link *resulttype = operandType (result);
  sym_link *righttype = operandType (right);
  int top = AOP_SIZE (result) - 1;
  bool signExtend = AOP_SIZE (right) < AOP_SIZE (result) && !IS_BOOL (righttype) && IS_SPEC (righttype) && !SPEC_USIGN (righttype);
  int offset;
  reg_info *acc;
  int pushedaccs;
  struct xbases xbases;

  if (AOP_SIZE (right) >= AOP_SIZE (result))
    {
      acc = mc6800_chooseAcc (ic, MC6800MASK_D);
      pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
      mc6800_setupXBases (&xbases, AOP (right), NULL, AOP (result));
      mc6800_switchXToAop (&xbases, AOP (right));
      mc6800_loadRegFromAop (acc, AOP (right), top);
      if (fixtopbyte)
        fixTopByte (acc, resulttype);
      mc6800_switchXToAop (&xbases, AOP (result));
      mc6800_storeRegToAop (acc, AOP (result), top);
      for (offset = top - 1; offset >= 0; offset--)
        {
          mc6800_switchXToAop (&xbases, AOP (right));
          mc6800_loadRegFromAop (acc, AOP (right), offset);
          mc6800_switchXToAop (&xbases, AOP (result));
          mc6800_storeRegToAop (acc, AOP (result), offset);
        }
      mc6800_freeXBases (&xbases);
      mc6800_pullAccs (pushedaccs);
      return;
    }

  if (AOP_TYPE (right) == AOP_STL)
    {
      acc = mc6800_chooseAcc (ic, MC6800MASK_D);
      pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
      mc6800_setupXForAop (AOP (result));
      makeAopFromStl (AOP (result), AOP (right), acc);
      for (offset = 2; offset <= top; offset++)
        mc6800_rmwWithAop ("clr", AOP (result), offset);
      mc6800_pullAccs (pushedaccs);
      return;
    }

  if (AOP_TYPE (right) == AOP_REG)
    {
      acc = AOP (right)->aopu.aop_reg[AOP_SIZE (right) - 1];
      if (signExtend)
        pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
      mc6800_setupXForAop (AOP (result));
      mc6800_storeRegToAop (AOP_SIZE (right) == 1 ? acc : mc6800_reg_d, AOP (result), 0);
      if (signExtend)
        {
          mc6800_emitOpWithAcc ("rol", acc, MODE_INH, "");
          mc6800_emitOpWithAcc ("lda", acc, MODE_IMM, "#0x00");
          mc6800_emitOpWithAcc ("sbc", acc, MODE_IMM, "#0x00");
          mc6800_dirtyReg (acc, false);
          for (offset = AOP_SIZE (right); offset <= top; offset++)
            {
              if (offset == top && fixtopbyte)
                fixTopByte (acc, resulttype);
              mc6800_storeRegToAop (acc, AOP (result), offset);
            }
          mc6800_pullAccs (pushedaccs);
        }
      else
        for (offset = AOP_SIZE (right); offset <= top; offset++)
          mc6800_rmwWithAop ("clr", AOP (result), offset);
      return;
    }

  if (!signExtend && AOP_SIZE (right) == 2 && (AOP_TYPE (result) == AOP_DIR || AOP_TYPE (result) == AOP_EXT) && mc6800_regDead (X_IDX, ic))
    {
      mc6800_setupXForAop (AOP (right));
      mc6800_loadRegFromAop (mc6800_reg_x, AOP (right), 0);
      mc6800_storeRegToAop (mc6800_reg_x, AOP (result), 0);
      mc6800_freeReg (mc6800_reg_x);
      for (offset = 2; offset <= top; offset++)
        mc6800_rmwWithAop ("clr", AOP (result), offset);
      return;
    }

  acc = mc6800_chooseAcc (ic, MC6800MASK_D);
  pushedaccs = mc6800_pushLiveAccs (ic, acc->mask);
  mc6800_setupXBases (&xbases, AOP (right), NULL, AOP (result));
  for (offset = 0; offset < AOP_SIZE (right); offset++)
    {
      mc6800_switchXToAop (&xbases, AOP (right));
      mc6800_loadRegFromAop (acc, AOP (right), offset);
      mc6800_switchXToAop (&xbases, AOP (result));
      mc6800_storeRegToAop (acc, AOP (result), offset);
    }
  if (signExtend)
    {
      mc6800_emitOpWithAcc ("rol", acc, MODE_INH, "");
      mc6800_emitOpWithAcc ("lda", acc, MODE_IMM, "#0x00");
      mc6800_emitOpWithAcc ("sbc", acc, MODE_IMM, "#0x00");
      mc6800_dirtyReg (acc, false);
      for (offset = AOP_SIZE (right); offset <= top; offset++)
        {
          if (offset == top && fixtopbyte)
            fixTopByte (acc, resulttype);
          mc6800_storeRegToAop (acc, AOP (result), offset);
        }
    }
  else
    for (offset = AOP_SIZE (right); offset <= top; offset++)
      mc6800_rmwWithAop ("clr", AOP (result), offset);
  mc6800_freeXBases (&xbases);
  mc6800_pullAccs (pushedaccs);
}

/*-----------------------------------------------------------------*/
/* genCast - gen code for casting                                  */
/*-----------------------------------------------------------------*/
static void
genCast (iCode * ic)
{
  operand *result = IC_RESULT (ic);
  operand *right = IC_RIGHT (ic);
  sym_link *resulttype = operandType (result);
  sym_link *righttype = operandType (right);
  bool resultsigned = IS_SPEC (resulttype) && !SPEC_USIGN (resulttype);
  bool rightvaluesfit;
  struct xbases xbases;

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

  if (operandsEqu (result, right) && getSize (resulttype) == getSize (righttype) && !fixtopbyte)
    return;

  mc6800_aopOp (right, ic, false);
  mc6800_aopOp (result, ic, false);

  if (IS_AOP_X (AOP (right)) && AOP_SIZE (result) != 2)
    {
      UNIMPLEMENTED;
      goto release;
    }
  if (IS_AOP_X (AOP (result)) && AOP_SIZE (right) == 1)
    {
      UNIMPLEMENTED;
      goto release;
    }

  if (IS_BOOL (resulttype))
    {
      reg_info *reg;
      asmop *aop = AOP (right);
      int offset = aop->size - 1;

      int pushedaccs;

      if (AOP_TYPE (result) == AOP_REG)
        reg = AOP (result)->aopu.aop_reg[0];
      else if (IS_AOP_D (aop))
        reg = mc6800_reg_a;
      else
        reg = mc6800_chooseAcc (ic, MC6800MASK_D & ~(aop->type == AOP_REG ? aop->aopu.aop_reg[0]->mask : 0));
      pushedaccs = mc6800_pushLiveAccs (ic, reg->mask | (IS_AOP_D (aop) ? MC6800MASK_A : 0));
      mc6800_setupXBases (&xbases, aop, NULL, AOP (result));
      mc6800_switchXToAop (&xbases, aop);

      if (IS_BOOL (operandType (right)))
        mc6800_loadRegFromAop (reg, aop, 0);
      else if (aop->type == AOP_LIT)
        loadRegFromConst (reg, !!ullFromVal (aop->aopu.aop_lit));
      else if (aop->type == AOP_STL)
        loadRegFromConst (reg, 1);
      else if (aop->type == AOP_REG && aop->size == 1)
        {
          mc6800_emitOpWithAcc ("cmp", aop->aopu.aop_reg[0], MODE_IMM, "#0x01");
          mc6800_emitOpWithAcc ("lda", reg, MODE_IMM, "#0x00");
          mc6800_emitOpWithAcc ("sbc", reg, MODE_IMM, "#0xff");
        }
      else if (aop->type != AOP_REG && aop->size == 1)
        {
          loadRegFromConst (reg, 0);
          mc6800_accopWithAop ("cmp", reg, aop, 0);
          mc6800_emitOpWithAcc ("rol", reg, MODE_INH, "");
        }
      else
        {
          if (IS_AOP_D (aop))
            {
              mc6800_emitOp ("aba", MODE_INH, "");
              mc6800_emitOp ("adca", MODE_IMM, "#0xff");
            }
          else if (aop->type == AOP_REG)
            werror (E_INTERNAL_ERROR, __FILE__, __LINE__, "Bad rIdx in genCast");
          else
            {
              mc6800_loadRegFromAop (reg, aop, offset--);
              if (IS_FLOAT (operandType (right)))
                mc6800_emitOpWithAcc ("and", reg, MODE_IMM, "#0x7F");
              mc6800_accopWithAop ("add", reg, aop, offset--);
              while (offset >= 0)
                mc6800_accopWithAop ("adc", reg, aop, offset--);
              mc6800_emitOpWithAcc ("adc", reg, MODE_IMM, "#0xff");
            }
          mc6800_emitOpWithAcc ("lda", reg, MODE_IMM, "#0x00");
          mc6800_emitOpWithAcc ("rol", reg, MODE_INH, "");
        }
      mc6800_dirtyReg (reg, false);
      mc6800_switchXToAop (&xbases, AOP (result));
      mc6800_storeRegToAop (reg, AOP (result), 0);
      mc6800_freeXBases (&xbases);
      mc6800_pullAccs (pushedaccs);
      goto release;
    }

  if (AOP_SIZE (result) == 1)
    genCast1 (result, right, fixtopbyte, ic);
  else if (AOP_SIZE (result) == 2)
    genCast2 (result, right, fixtopbyte, ic);
  else
    genCastMANY (result, right, fixtopbyte, ic);

release:
  mc6800_freeAsmop (right, NULL, ic, true);
  mc6800_freeAsmop (result, NULL, ic, true);

}

/*-----------------------------------------------------------------*/
/* genReceive - generate code for a receive iCode                  */
/*-----------------------------------------------------------------*/
static void
genReceive (iCode * ic)
{
  int size;
  reg_info *reg;
  iCode *nic;
  unsigned keep = 0;

  D (emitcode (";", "genReceive"));

  mc6800_aopOp (IC_RESULT (ic), ic, false);

  for (nic = ic->next; nic && nic->op == RECEIVE && nic->argreg; nic = nic->next)
    keep |= getSize (operandType (IC_RESULT (nic))) == 2 ? MC6800MASK_D : mc6800_aop_pass[nic->argreg - 1]->aopu.aop_reg[0]->mask;
  if (AOP_TYPE (IC_RESULT (ic)) == AOP_REG && (AOP (IC_RESULT (ic))->regmask & keep))
    {
      UNIMPLEMENTED;
      goto release;
    }

  mc6800_setupXForAop (AOP (IC_RESULT (ic)));
  size = AOP_SIZE (IC_RESULT (ic));

  if (ic->argreg)
    {
      wassert (size <= 2);
      reg = size == 2 ? mc6800_reg_d : mc6800_aop_pass[ic->argreg - 1]->aopu.aop_reg[0];
      mc6800_storeRegToAop (reg, AOP (IC_RESULT (ic)), 0);
      mc6800_freeReg (reg);
    }

release:
  mc6800_freeAsmop (IC_RESULT (ic), NULL, ic, true);
}

/*-----------------------------------------------------------------*/
/* genDummyRead - generate code for dummy read of volatiles        */
/*-----------------------------------------------------------------*/
static void
genDummyRead (iCode * ic)
{
  operand *op;
  int size, offset;
  int pushedaccs;

  D (emitcode (";     genDummyRead", ""));

  op = IC_RIGHT (ic);

  pushedaccs = mc6800_pushLiveAccs (ic, MC6800MASK_A);
  if (op && IS_SYMOP (op))
    {

      mc6800_aopOp (op, ic, false);
      mc6800_setupXForAop (AOP (op));

      size = AOP_SIZE (op);
      offset = size - 1;

      while (size--)
        {
          mc6800_loadRegFromAop (mc6800_reg_a, AOP (op), offset);
          mc6800_freeReg (mc6800_reg_a);
          offset--;
        }

      mc6800_freeAsmop (op, NULL, ic, true);
    }
  op = IC_LEFT (ic);
  if (op && IS_SYMOP (op))
    {

      mc6800_aopOp (op, ic, false);
      mc6800_setupXForAop (AOP (op));

      size = AOP_SIZE (op);
      offset = size - 1;

      while (size--)
        {
          mc6800_loadRegFromAop (mc6800_reg_a, AOP (op), offset);
          mc6800_freeReg (mc6800_reg_a);
          offset--;
        }

      mc6800_freeAsmop (op, NULL, ic, true);
    }
  mc6800_pullAccs (pushedaccs);
}

/*-----------------------------------------------------------------*/
/* genCritical - generate code for start of a critical sequence    */
/*-----------------------------------------------------------------*/
static void
genCritical (iCode * ic)
{
  asmop *accsave = NULL;

  D (emitcode (";     genCritical", ""));

  if (IC_RESULT (ic))
    mc6800_aopOp (IC_RESULT (ic), ic, true);

  if (!mc6800_regDead (A_IDX, ic))
    {
      accsave = allocTempAop (1);
      mc6800_storeRegToAop (mc6800_reg_a, accsave, 0);
    }

  mc6800_emitOp ("tpa", MODE_INH, "");
  mc6800_dirtyReg (mc6800_reg_a, false);
  mc6800_emitOp ("sei", MODE_INH, "");

  if (IC_RESULT (ic))
    mc6800_storeRegToAop (mc6800_reg_a, AOP (IC_RESULT (ic)), 0);
  else
    pushReg (mc6800_reg_a, false);

  mc6800_freeReg (mc6800_reg_a);
  if (accsave)
    {
      mc6800_loadRegFromAop (mc6800_reg_a, accsave, 0);
      freeTempAop (accsave);
    }
  if (IC_RESULT (ic))
    mc6800_freeAsmop (IC_RESULT (ic), NULL, ic, true);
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
      accsave = allocTempAop (1);
      mc6800_storeRegToAop (mc6800_reg_a, accsave, 0);
    }

  if (IC_RIGHT (ic))
    {
      mc6800_aopOp (IC_RIGHT (ic), ic, false);
      mc6800_loadRegFromAop (mc6800_reg_a, AOP (IC_RIGHT (ic)), 0);
      mc6800_emitOp ("tap", MODE_INH, "");
      mc6800_freeReg (mc6800_reg_a);
      mc6800_freeAsmop (IC_RIGHT (ic), NULL, ic, true);
    }
  else
    {
      pullReg (mc6800_reg_a);
      mc6800_emitOp ("tap", MODE_INH, "");
    }

  if (accsave)
    {
      mc6800_loadRegFromAop (mc6800_reg_a, accsave, 0);
      freeTempAop (accsave);
    }
}

static void
updateiTempRegisterUse (operand * op)
{
  symbol *sym;

  if (IS_ITEMP (op))
    {
      sym = OP_SYMBOL (op);
      /* If only used by IFX, there might not be any register assigned */
      if (!sym->isspilt && sym->regs[0])
        {
          int i;
          for(i = 0; i < sym->nRegs; i++)
            mc6800_useReg (sym->regs[i]);
        }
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

  {
    int i;
    reg_info *reg;

    initGenLineElement ();
    genLine.lineElement.ic = ic;

    for (i = A_IDX; i <= D_IDX; i++)
      {
        reg = mc6800_regWithIdx (i);
        reg->isFree = true;
      }
    if (regalloc_dry_run)
      {
        mc6800_dirtyReg (mc6800_reg_x, false);
        _G.xIsStackTop = false;
      }

    if (ic->op == IFX)
      updateiTempRegisterUse (IC_COND (ic));
    else if (ic->op == JUMPTABLE)
      updateiTempRegisterUse (IC_JTCOND (ic));
    else if (ic->op == RECEIVE)
      {
        mc6800_useReg (mc6800_reg_a);
        mc6800_useReg (mc6800_reg_b);
      }
    else
      {
        if (POINTER_SET (ic))
          updateiTempRegisterUse (IC_RESULT (ic));
        updateiTempRegisterUse (IC_LEFT (ic));
        updateiTempRegisterUse (IC_RIGHT (ic));
      }

    for (i = A_IDX; i <= XH_IDX; i++)
      {
        if (bitVectBitValue (ic->rSurv, i))
          {
            mc6800_regWithIdx (i)->isDead = false;
            mc6800_regWithIdx (i)->isFree = false;
          }
        else
          mc6800_regWithIdx (i)->isDead = true;
      }

    mc6800_reg_d->isFree = mc6800_reg_a->isFree && mc6800_reg_b->isFree;
    mc6800_reg_d->isDead = mc6800_reg_a->isDead && mc6800_reg_b->isDead;
    mc6800_reg_x->isFree = mc6800_reg_xl->isFree && mc6800_reg_xh->isFree;
    mc6800_reg_x->isDead = mc6800_reg_xl->isDead && mc6800_reg_xh->isDead;
  }

  int savedtemp = _G.tempOfs;
  operand *vop[2] = { IC_LEFT (ic), IC_RIGHT (ic) };
  asmop *tmpaop[2] = { NULL, NULL };
  if (IC_RESULT (ic) && IS_SYMOP (IC_RESULT (ic)) && isOperandVolatile (IC_RESULT (ic), false) &&
      ic->op != '=' && ic->op != RECEIVE && ic->op != DUMMY_READ_VOLATILE)
    fatal (1, E_INTERNAL_ERROR, __FILE__, __LINE__, "volatile result outside assignment");
  sym_link *storetype = NULL;
  if (POINTER_SET (ic))
    storetype = operandType (IC_RESULT (ic))->next;
  else if (ic->op == '=' && IS_TRUE_SYMOP (IC_RESULT (ic)))
    storetype = operandType (IC_RESULT (ic));

  bool volatilestore = false;
  if (!POINTER_SET (ic) || !IS_BITVAR (storetype))
    volatilestore = IS_VOLATILE (storetype) && getSize (storetype) <= 2;

  if (ic->op == ADDRESS_OF || ic->op == GET_VALUE_AT_ADDRESS || ic->op == DUMMY_READ_VOLATILE ||
      (ic->op == SEND && getSize (operandType (IC_LEFT (ic))) == 1))
    vop[0] = vop[1] = NULL;
  for (int i = 0; i < 2; i++)
    {
      asmop *aop;

      sym_link *optype = IS_TRUE_SYMOP (vop[i]) ? operandType (vop[i]) : NULL;
      bool volatileread = IS_VOLATILE (optype) && getSize (optype) <= 2;
      if (!vop[i] || !(volatileread || (i == 1 && volatilestore)))
        {
          vop[i] = NULL;
          continue;
        }
      mc6800_aopOp (vop[i], ic, false);
      mc6800_setupXForAop (AOP (vop[i]));
      aop = allocTempAop (AOP_SIZE (vop[i]));
      aop->op = vop[i];
      tmpaop[i] = aop;
      if (IS_AOP_X (AOP (vop[i])))
        mc6800_storeRegToAop (mc6800_reg_x, aop, 0);
      else if (AOP_TYPE (vop[i]) == AOP_REG)
        {
          for (int offset = aop->size - 1; offset >= 0; offset--)
            mc6800_storeRegToAop (AOP (vop[i])->aopu.aop_reg[offset], aop, offset);
        }
      else if (AOP_TYPE (vop[i]) != AOP_STL && aop->size % 2 == 0 && mc6800_reg_x->isFree)
        {
          for (int offset = aop->size - 2; offset >= 0; offset -= 2)
            {
              mc6800_setupXForAop (AOP (vop[i]));
              mc6800_loadRegFromAop (mc6800_reg_x, AOP (vop[i]), offset);
              mc6800_storeRegToAop (mc6800_reg_x, aop, offset);
              mc6800_freeReg (mc6800_reg_x);
            }
        }
      else
        {
          reg_info *acc = (mc6800_reg_a->isFree || !mc6800_reg_b->isFree) ? mc6800_reg_a : mc6800_reg_b;
          bool needpullacc = pushRegIfUsed (acc);
          if (AOP_TYPE (vop[i]) == AOP_STL)
            makeAopFromStl (aop, AOP (vop[i]), acc);
          else
            for (int offset = aop->size - 1; offset >= 0; offset--)
              {
                mc6800_loadRegFromAop (acc, AOP (vop[i]), offset);
                mc6800_storeRegToAop (acc, aop, offset);
              }
          pullOrFreeReg (acc, needpullacc);
        }
      mc6800_freeAsmop (vop[i], NULL, ic, true);
      vop[i]->aop = aop;
    }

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
      genCmp (ic, ifxForOp (IC_RESULT (ic), ic));
      break;

    case NE_OP:
    case EQ_OP:
      genCmpEQorNE (ic, ifxForOp (IC_RESULT (ic), ic));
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
      genGetAbit (ic);
      break;

    case GETBYTE:
      genGetByte (ic);
      break;

    case GETWORD:
      genGetWord (ic);
      break;

    case ROT:
      genRot (ic);
      break;

    case LEFT_OP:
      genLeftShift (ic);
      break;

    case RIGHT_OP:
      genRightShift (ic);
      break;

    case GET_VALUE_AT_ADDRESS:
      genPointerGet (ic, ifxForOp (IC_RESULT (ic), ic));
      break;

    case '=':
      if (volatilestore)
        {
          asmop *destaop;
          asmop *xsave = NULL;

          mc6800_aopOp (IC_RESULT (ic), ic, !POINTER_SET (ic));
          if (POINTER_SET (ic))
            {
              destaop = aopDerefAop (AOP (IC_RESULT (ic)), decodePointerOffset (IC_LEFT (ic)));
              destaop->size = tmpaop[1]->size;
              mc6800_freeAsmop (IC_RESULT (ic), NULL, ic, true);
              if (destaop->type == AOP_SOF || (destaop->type == AOP_XPTR && !IS_AOP_XPTR_IN_X (destaop)))
                xsave = saveXIfSurv ();
            }
          else
            destaop = AOP (IC_RESULT (ic));
          if ((destaop->type == AOP_DIR || destaop->type == AOP_EXT) && destaop->size % 2 == 0 && mc6800_regDead (X_IDX, ic))
            {
              for (int offset = destaop->size - 2; offset >= 0; offset -= 2)
                {
                  mc6800_loadRegFromAop (mc6800_reg_x, tmpaop[1], offset);
                  mc6800_storeRegToAop (mc6800_reg_x, destaop, offset);
                  mc6800_freeReg (mc6800_reg_x);
                }
            }
          else
            {
              reg_info *acc = (mc6800_reg_a->isFree || !mc6800_reg_b->isFree) ? mc6800_reg_a : mc6800_reg_b;
              bool needpullacc = pushRegIfUsed (acc);

              mc6800_setupXForAop (destaop);
              for (int offset = destaop->size - 1; offset >= 0; offset--)
                {
                  mc6800_loadRegFromAop (acc, tmpaop[1], offset);
                  mc6800_storeRegToAop (acc, destaop, offset);
                }
              pullOrFreeReg (acc, needpullacc);
            }
          if (xsave)
            restoreX (xsave);
          if (POINTER_SET (ic))
            mc6800_freeAsmop (NULL, destaop, ic, true);
          else
            mc6800_freeAsmop (IC_RESULT (ic), NULL, ic, true);
        }
      else if (POINTER_SET (ic))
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
      if (ic->argreg && isOperandVolatile (IC_RESULT (ic), false))
        {
          mc6800_aopOp (IC_RESULT (ic), ic, true);
          mc6800_setupXForAop (AOP (IC_RESULT (ic)));
          for (int offset = AOP_SIZE (IC_RESULT (ic)) - 1; offset >= 0; offset--)
            mc6800_storeRegToAop (mc6800_aop_pass[offset + ic->argreg - 1]->aopu.aop_reg[0], AOP (IC_RESULT (ic)), offset);
          mc6800_freeAsmop (IC_RESULT (ic), NULL, ic, true);
        }
      else
        genReceive (ic);
      break;

  _G.param_offset = (currFunc && IS_STRUCT (currFunc->type->next)) ? 2 : 0;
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

  for (int i = 1; i >= 0; i--)
    if (vop[i])
      {
        freeTempAop (tmpaop[i]);
        vop[i]->aop = NULL;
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

  static const char *retname[8] =
    {
      "___SDCC_mc6800_ret0",
      "___SDCC_mc6800_ret1",
      "___SDCC_mc6800_ret2",
      "___SDCC_mc6800_ret3",
      "___SDCC_mc6800_ret4",
      "___SDCC_mc6800_ret5",
      "___SDCC_mc6800_ret6",
      "___SDCC_mc6800_ret7"
    };
  for (int i = 0; i < 8; i++)
    {
      mc6800_aop_ret[i] = newAsmop (AOP_DIR);
      mc6800_aop_ret[i]->size = 1;
      mc6800_aop_ret[i]->aopu.aop_dir = (char *) retname[i];
    }
}

float
drymc6800iCode (iCode *ic)
{
  regalloc_dry_run = true;
  regalloc_dry_run_cost = 0;
  regalloc_dry_run_cost_cycles = 0;
  _G.stackOfs = mc6800_stack_base;
  _G.stackPushes = 0;

  init_aop_pass();

  iCode *ifx = mc6800DecIfx (ic);
  if (!ifx && ic->op != IFX && ic->op != JUMPTABLE && IC_RESULT (ic))
    ifx = ifxForOp (IC_RESULT (ic), ic);
  bool ifxgenerated = ifx && ifx->generated;
  if (ifx)
    ifx->generated = false;

  genmc6800iCode (ic, false);

  if (ifx)
    ifx->generated = ifxgenerated;

  destroy_line_list ();
  /*freeTrace (&_G.trace.aops);*/

  return codeCost (regalloc_dry_run_cost, regalloc_dry_run_cost_cycles, ic);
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

  mc6800_dirtyReg (mc6800_reg_a, false);
  mc6800_dirtyReg (mc6800_reg_b, false);
  mc6800_dirtyReg (mc6800_reg_x, false);
  mc6800_dirtyReg (mc6800_reg_d, false);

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

      regalloc_dry_run_cost = 0;
      genmc6800iCode (ic, false);
      //if (options.verboseAsm)
      //  emitcode (";", "iCode %d (key %d) total cost: %d\n", ic->seq, ic->key, (int) regalloc_dry_run_cost);

      if (!mc6800_reg_a->isFree)
        DD (emitcode ("", "; forgot to free a"));
      if (!mc6800_reg_b->isFree)
        DD (emitcode ("", "; forgot to free b"));
      if (!mc6800_reg_x->isFree)
        DD (emitcode ("", "; forgot to free x"));
      if (!mc6800_reg_d->isFree)
        DD (emitcode ("", "; forgot to free d"));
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


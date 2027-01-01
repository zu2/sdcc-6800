/*-------------------------------------------------------------------------
  gen.h - header file for code generation for hc(s)08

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
-------------------------------------------------------------------------*/

#ifndef SDCCGENMC6800_H
#define SDCCGENMC6800_H

typedef enum
  {
  AOP_INVALID,
  AOP_LIT = 1,   /* operand is a literal value */
  AOP_REG,       /* is in registers */
  AOP_DIR,       /* operand using direct addressing mode */
  AOP_IMMD,      /* immediate value for eg. remateriazable */
  AOP_EXT,       /* operand using extended addressing mode */
  AOP_SOF,       /* operand at an offset on the stack */
  AOP_STL,       /* operand is an address on the stack */
  AOP_XPTR,      /* operand at an offset from a pointer value */
  AOP_DUMMY      /* Read undefined, discard writes */
  }
AOP_TYPE;

/* type asmop : a homogenised type for
   all the different spaces an operand can be
   in */
typedef struct asmop
  {
    AOP_TYPE type;
    short size;			/* total size */
    short regmask;              /* register mask if AOP_REG */
    operand *op;		/* originating operand */
    union
      {
	value *aop_lit;		/* if literal */
	reg_info *aop_reg[4];	/* array of registers */
	char *aop_dir;		/* if direct  */
        char *aop_immd;         /* if immediate */
	int aop_stk;
        struct
          {
            struct asmop *ptr;	/* asmop holding the pointer value */
            int ofs;		/* offset from the pointer value */
          }
        aop_xptr;
      }
    aopu;
    struct valinfo valinfo;
  }
asmop;

void genmc6800Code (iCode *);
void genmc6800iCode (iCode *ic, bool emitGenerated);
void mc6800_emitDebuggerSymbol (const char *);


extern bool mc6800_assignment_optimal;

#define NUM_TEMP_REGS 6

#define IS_AOP_A(x) ((x)->regmask == MC6800MASK_A)
#define IS_AOP_B(x) ((x)->regmask == MC6800MASK_B)
#define IS_AOP_X(x) ((x)->regmask == MC6800MASK_X)
#define IS_AOP_D(x) ((x)->regmask == MC6800MASK_D)
#define IS_AOP_WITH_A(x) (((x)->regmask & MC6800MASK_A) != 0)
#define IS_AOP_WITH_B(x) (((x)->regmask & MC6800MASK_B) != 0)
#define IS_AOP_INDEXED(x) ((x)->type == AOP_SOF || (x)->type == AOP_XPTR)
#define IS_AOP_XPTR_IN_X(x) ((x)->type == AOP_XPTR && (x)->aopu.aop_xptr.ptr->type == AOP_REG && IS_AOP_X ((x)->aopu.aop_xptr.ptr))

#define AOP(op) op->aop
#define AOP_TYPE(op) AOP(op)->type
#define AOP_SIZE(op) AOP(op)->size

struct xbases
{
  int count;
  int base[3];
  const char *temp[3];
  asmop *xptr;
  const char *xptrtmp;
};

extern bool mc6800_far_frame;
int mc6800_stackOffset (void);
bool mc6800_stackBasedOffset (operand *opOffset);
int mc6800_decodePointerOffset (const operand *opOffset);
asmop *mc6800_aopDerefAop (asmop *aop, int offset);
void mc6800_makeAopFromStl (asmop *dest, asmop *stl, reg_info *acc);
asmop *mc6800_allocTempAop (int size);
void mc6800_freeTempAop (asmop *aop);
float mc6800_getCycles (void);
void mc6800_addCycles (float cycles);
float mc6800_codeCost (unsigned int bytes, float cycles, const iCode *ic);
void mc6800_emitOpw_o (const char *inst, asmop *aop, int loffset);
void mc6800_loadRegFromConst (reg_info * reg, int c);
void mc6800_accopwWithAop (const char *opb, const char *opa, asmop *aop);
asmop *mc6800_stlToTemp (const iCode *ic, asmop *stl);
void mc6800_loadXFromStl (const iCode *ic, asmop *aop);
void mc6800_genCmp (iCode * ic, iCode * ifx);
void mc6800_genCmpEQorNE (iCode * ic, iCode * ifx);

void mc6800_unimplemented (const char *file, int line);
void mc6800_accopWithAop (const char *op, reg_info *acc, asmop *aop, int loffset);
bool mc6800_aopIsLitVal (const asmop *aop, int offset, int size, unsigned long long int val);
int mc6800_rhsPriority (const asmop *aop);
void mc6800_aopOp (operand *op, iCode * ic, bool result);
reg_info *mc6800_chooseAcc (const iCode *ic, unsigned candidates);
reg_info *mc6800_chooseResultAcc (const iCode *ic);
void mc6800_emitBranch (char *branchop, symbol * tlbl);
void mc6800_emitOp (const char *inst, int mode, const char *fmt, ...);
void mc6800_emitOpWithAcc (const char *inst, reg_info *acc, int mode, const char *fmt, ...);
void mc6800_freeAsmop (operand *op, asmop *aaop);
void mc6800_freeXBases (struct xbases *xbases);
asmop *saveXIfSurv (const iCode *ic);
void restoreX (asmop *xsave);
void mc6800_genIfxJump (iCode * ic, char *jval);
void mc6800_loadRegFromAop (reg_info * reg, asmop * aop, int loffset);
symbol *mc6800_newTempLabel (void);
void mc6800_emitLabel (const symbol *label);
void mc6800_pullAccs (int pushedaccs);
void mc6800_pullReg (reg_info *reg);
void mc6800_pushReg (reg_info *reg);
int mc6800_pushLiveAccs (const iCode *ic, int mask);
bool mc6800_regDead (int idx, const iCode *ic);
void mc6800_rmwWithAop (char *rmwop, asmop * aop, int loffset);
bool mc6800_sameRegs (asmop *aop1, asmop *aop2);
void mc6800_setupXBases (struct xbases *xbases, asmop *left, asmop *right, asmop *result);
void mc6800_setupXForAop (asmop * aop);
void mc6800_storeConstToAop (int c, asmop * aop, int loffset, reg_info *acc);
void mc6800_storeRegToAop (reg_info *reg, asmop * aop, int loffset);
void mc6800_switchXToAop (struct xbases *xbases, asmop *aop);
void mc6800_genAssignValue (asmop *dst, asmop *right, const iCode *ic);
void mc6800_genAssignMANY (asmop *dst, asmop *right, const iCode *ic);
void mc6800_genAnd (iCode * ic, iCode * ifx);
void mc6800_genOr (iCode * ic, iCode * ifx);
void mc6800_genXor (iCode * ic, iCode * ifx);
void mc6800_AccASL (reg_info *reg, int shCount);
void mc6800_AccLSR (reg_info *reg, int shCount);
void mc6800_genLeftShift (iCode *ic);
void mc6800_genRightShift (iCode *ic);
void mc6800_genPointerGet (iCode *ic, iCode *ifx);
void mc6800_genPointerSet (iCode *ic);

iCode *mc6800DecIfx (const iCode *ic);
void mc6800_genPlus (iCode *ic);
void mc6800_genMinus (iCode *ic, iCode *ifx);
void mc6800_genUminus (iCode *ic);

#endif


/*
 * Copyright 2014 Red Hat Inc.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a
 * copy of this software and associated documentation files (the "Software"),
 * to deal in the Software without restriction, including without limitation
 * the rights to use, copy, modify, merge, publish, distribute, sublicense,
 * and/or sell copies of the Software, and to permit persons to whom the
 * Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
 * THE COPYRIGHT HOLDER(S) OR AUTHOR(S) BE LIABLE FOR ANY CLAIM, DAMAGES OR
 * OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE,
 * ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR
 * OTHER DEALINGS IN THE SOFTWARE.
 *
 * Authors: Ben Skeggs <bskeggs@redhat.com>
 */

#include "codegen/nv50_ir_target_gm107.h"

#include <algorithm>
#include <map>
#include <set>
#include <vector>
#include <cstdlib>
#include <cstring>

//#define GM107_DEBUG_SCHED_DATA

namespace nv50_ir {

class CodeEmitterGM107 : public CodeEmitter
{
public:
   CodeEmitterGM107(const TargetGM107 *);

   virtual bool emitInstruction(Instruction *);
   virtual uint32_t getMinEncodingSize(const Instruction *) const;

   virtual void prepareEmission(Program *);
   virtual void prepareEmission(Function *);

   inline void setProgramType(Program::Type pType) { progType = pType; }

private:
   const TargetGM107 *targGM107;

   Program::Type progType;

   const Instruction *insn;
   const bool writeIssueDelays;
   uint32_t *data;

private:
   inline void emitField(uint32_t *, int, int, uint32_t);
   inline void emitField(int b, int s, uint32_t v) { emitField(code, b, s, v); }

   inline void emitInsn(uint32_t, bool);
   inline void emitInsn(uint32_t o) { emitInsn(o, true); }
   inline void emitPred();
   inline void emitGPR(int, const Value *);
   inline void emitGPR(int pos) {
      emitGPR(pos, (const Value *)NULL);
   }
   inline void emitGPR(int pos, const ValueRef &ref) {
      emitGPR(pos, ref.get() ? ref.rep() : (const Value *)NULL);
   }
   inline void emitGPR(int pos, const ValueRef *ref) {
      emitGPR(pos, ref ? ref->rep() : (const Value *)NULL);
   }
   inline void emitGPR(int pos, const ValueDef &def) {
      emitGPR(pos, def.get() ? def.rep() : (const Value *)NULL);
   }
   inline void emitSYS(int, const Value *);
   inline void emitSYS(int pos, const ValueRef &ref) {
      emitSYS(pos, ref.get() ? ref.rep() : (const Value *)NULL);
   }
   inline void emitPRED(int, const Value *);
   inline void emitPRED(int pos) {
      emitPRED(pos, (const Value *)NULL);
   }
   inline void emitPRED(int pos, const ValueRef &ref) {
      emitPRED(pos, ref.get() ? ref.rep() : (const Value *)NULL);
   }
   inline void emitPRED(int pos, const ValueDef &def) {
      emitPRED(pos, def.get() ? def.rep() : (const Value *)NULL);
   }
   inline void emitADDR(int, int, int, int, const ValueRef &);
   inline void emitCBUF(int, int, int, int, int, const ValueRef &);
   inline bool longIMMD(const ValueRef &);
   inline void emitIMMD(int, int, const ValueRef &);

   void emitCond3(int, CondCode);
   void emitCond4(int, CondCode);
   void emitCond5(int pos, CondCode cc) { emitCond4(pos, cc); }
   inline void emitO(int);
   inline void emitP(int);
   inline void emitSAT(int);
   inline void emitCC(int);
   inline void emitX(int);
   inline void emitABS(int, const ValueRef &);
   inline void emitNEG(int, const ValueRef &);
   inline void emitNEG2(int, const ValueRef &, const ValueRef &);
   inline void emitFMZ(int, int);
   inline void emitRND(int, RoundMode, int);
   inline void emitRND(int pos) {
      emitRND(pos, insn->rnd, -1);
   }
   inline void emitPDIV(int);
   inline void emitINV(int, const ValueRef &);

   void emitEXIT();
   void emitBRA();
   void emitCAL();
   void emitPCNT();
   void emitCONT();
   void emitPBK();
   void emitBRK();
   void emitPRET();
   void emitRET();
   void emitSSY();
   void emitSYNC();
   void emitSAM();
   void emitRAM();

   void emitMOV();
   void emitS2R();
   void emitCS2R();
   void emitF2F();
   void emitF2I();
   void emitI2F();
   void emitI2I();
   void emitSEL();
   void emitSHFL();

   void emitDADD();
   void emitDMUL();
   void emitDFMA();
   void emitDMNMX();
   void emitDSET();
   void emitDSETP();

   void emitFADD();
   void emitFMUL();
   void emitFFMA();
   void emitMUFU();
   void emitFMNMX();
   void emitRRO();
   void emitFCMP();
   void emitFSET();
   void emitFSETP();
   void emitFSWZADD();

   void emitLOP();
   void emitNOT();
   void emitIADD();
   void emitIMUL();
   void emitIMAD();
   void emitISCADD();
   void emitXMAD();
   void emitIMNMX();
   void emitICMP();
   void emitISET();
   void emitISETP();
   void emitSHL();
   void emitSHR();
   void emitSHF();
   void emitPOPC();
   void emitBFI();
   void emitBFE();
   void emitFLO();

   void emitLDSTs(int, DataType);
   void emitLDSTc(int);
   void emitLDC();
   void emitLDL();
   void emitLDS();
   void emitLDG(); // fincs-edit
   void emitLD();
   void emitSTL();
   void emitSTS();
   void emitSTG(); // fincs-edit
   void emitST();
   void emitALD();
   void emitAST();
   void emitISBERD();
   void emitAL2P();
   void emitIPA();
   void emitATOM();
   void emitATOMS();
   void emitRED();
   void emitCCTL();

   void emitPIXLD();

   void emitTEXs(int);
   void emitTEX();
   void emitTEXS();
   void emitTLD();
   void emitTLD4();
   void emitTXD();
   void emitTXQ();
   void emitTMML();
   void emitDEPBAR();

   void emitNOP();
   void emitKIL();
   void emitOUT();

   void emitBAR();
   void emitMEMBAR();

   void emitVOTE();

   void emitSUTarget();
   void emitSUHandle(const int s);
   void emitSUSTx();
   void emitSULDx();
   void emitSUREDx();
};

/*******************************************************************************
 * general instruction layout/fields
 ******************************************************************************/

void
CodeEmitterGM107::emitField(uint32_t *data, int b, int s, uint32_t v)
{
   if (b >= 0) {
      uint32_t m = ((1ULL << s) - 1);
      uint64_t d = (uint64_t)(v & m) << b;
      assert(!(v & ~m) || (v & ~m) == ~m);
      data[1] |= d >> 32;
      data[0] |= d;
   }
}

void
CodeEmitterGM107::emitPred()
{
   if (insn->predSrc >= 0) {
      emitField(16, 3, insn->getSrc(insn->predSrc)->rep()->reg.data.id);
      emitField(19, 1, insn->cc == CC_NOT_P);
   } else {
      emitField(16, 3, 7);
   }
}

void
CodeEmitterGM107::emitInsn(uint32_t hi, bool pred)
{
   code[0] = 0x00000000;
   code[1] = hi;
   if (pred)
      emitPred();
}

void
CodeEmitterGM107::emitGPR(int pos, const Value *val)
{
   emitField(pos, 8, val && !val->inFile(FILE_FLAGS) ?
             val->reg.data.id : 255);
}

void
CodeEmitterGM107::emitSYS(int pos, const Value *val)
{
   int id = val ? val->reg.data.id : -1;

   switch (id) {
   case SV_LANEID         : id = 0x00; break;
   case SV_VERTEX_COUNT   : id = 0x10; break;
   case SV_INVOCATION_ID  : id = 0x11; break;
   case SV_THREAD_KILL    : id = 0x13; break;
   case SV_INVOCATION_INFO: id = 0x1d; break;
   case SV_COMBINED_TID   : id = 0x20; break;
   case SV_TID            : id = 0x21 + val->reg.data.sv.index; break;
   case SV_CTAID          : id = 0x25 + val->reg.data.sv.index; break;
   case SV_LANEMASK_EQ    : id = 0x38; break;
   case SV_LANEMASK_LT    : id = 0x39; break;
   case SV_LANEMASK_LE    : id = 0x3a; break;
   case SV_LANEMASK_GT    : id = 0x3b; break;
   case SV_LANEMASK_GE    : id = 0x3c; break;
   case SV_CLOCK          : id = 0x50 + val->reg.data.sv.index; break;
   default:
      assert(!"invalid system value");
      id = 0;
      break;
   }

   emitField(pos, 8, id);
}

void
CodeEmitterGM107::emitPRED(int pos, const Value *val)
{
   emitField(pos, 3, val ? val->reg.data.id : 7);
}

void
CodeEmitterGM107::emitADDR(int gpr, int off, int len, int shr,
                           const ValueRef &ref)
{
   const Value *v = ref.get();
   assert(!(v->reg.data.offset & ((1 << shr) - 1)));
   if (gpr >= 0)
      emitGPR(gpr, ref.getIndirect(0));
   emitField(off, len, v->reg.data.offset >> shr);
}

void
CodeEmitterGM107::emitCBUF(int buf, int gpr, int off, int len, int shr,
                           const ValueRef &ref)
{
   const Value *v = ref.get();
   const Symbol *s = v->asSym();

   assert(!(s->reg.data.offset & ((1 << shr) - 1)));

   emitField(buf,  5, (v->reg.fileIndex + 1) % 18); // fincs-edit: Shuffle cbufs around
   if (gpr >= 0)
      emitGPR(gpr, ref.getIndirect(0));
   emitField(off, 16, s->reg.data.offset >> shr);
}

bool
CodeEmitterGM107::longIMMD(const ValueRef &ref)
{
   if (ref.getFile() == FILE_IMMEDIATE) {
      const ImmediateValue *imm = ref.get()->asImm();
      if (isFloatType(insn->sType))
         return imm->reg.data.u32 & 0xfff;
      else
         return imm->reg.data.s32 > 0x7ffff || imm->reg.data.s32 < -0x80000;
   }
   return false;
}

void
CodeEmitterGM107::emitIMMD(int pos, int len, const ValueRef &ref)
{
   const ImmediateValue *imm = ref.get()->asImm();
   uint32_t val = imm->reg.data.u32;

   if (len == 19) {
      if (insn->sType == TYPE_F32 || insn->sType == TYPE_F16) {
         assert(!(val & 0x00000fff));
         val >>= 12;
      } else if (insn->sType == TYPE_F64) {
         assert(!(imm->reg.data.u64 & 0x00000fffffffffffULL));
         val = imm->reg.data.u64 >> 44;
      } else {
         assert(!(val & 0xfff80000) || (val & 0xfff80000) == 0xfff80000);
      }
      emitField( 56,   1, (val & 0x80000) >> 19);
      emitField(pos, len, (val & 0x7ffff));
   } else {
      emitField(pos, len, val);
   }
}

/*******************************************************************************
 * modifiers
 ******************************************************************************/

void
CodeEmitterGM107::emitCond3(int pos, CondCode code)
{
   int data = 0;

   switch (code) {
   case CC_FL : data = 0x00; break;
   case CC_LTU:
   case CC_LT : data = 0x01; break;
   case CC_EQU:
   case CC_EQ : data = 0x02; break;
   case CC_LEU:
   case CC_LE : data = 0x03; break;
   case CC_GTU:
   case CC_GT : data = 0x04; break;
   case CC_NEU:
   case CC_NE : data = 0x05; break;
   case CC_GEU:
   case CC_GE : data = 0x06; break;
   case CC_TR : data = 0x07; break;
   default:
      assert(!"invalid cond3");
      break;
   }

   emitField(pos, 3, data);
}

void
CodeEmitterGM107::emitCond4(int pos, CondCode code)
{
   int data = 0;

   switch (code) {
   case CC_FL: data = 0x00; break;
   case CC_LT: data = 0x01; break;
   case CC_EQ: data = 0x02; break;
   case CC_LE: data = 0x03; break;
   case CC_GT: data = 0x04; break;
   case CC_NE: data = 0x05; break;
   case CC_GE: data = 0x06; break;
//   case CC_NUM: data = 0x07; break;
//   case CC_NAN: data = 0x08; break;
   case CC_LTU: data = 0x09; break;
   case CC_EQU: data = 0x0a; break;
   case CC_LEU: data = 0x0b; break;
   case CC_GTU: data = 0x0c; break;
   case CC_NEU: data = 0x0d; break;
   case CC_GEU: data = 0x0e; break;
   case CC_TR:  data = 0x0f; break;
   default:
      assert(!"invalid cond4");
      break;
   }

   emitField(pos, 4, data);
}

void
CodeEmitterGM107::emitO(int pos)
{
   emitField(pos, 1, insn->getSrc(0)->reg.file == FILE_SHADER_OUTPUT);
}

void
CodeEmitterGM107::emitP(int pos)
{
   emitField(pos, 1, insn->perPatch);
}

void
CodeEmitterGM107::emitSAT(int pos)
{
   emitField(pos, 1, insn->saturate);
}

void
CodeEmitterGM107::emitCC(int pos)
{
   emitField(pos, 1, insn->flagsDef >= 0);
}

void
CodeEmitterGM107::emitX(int pos)
{
   emitField(pos, 1, insn->flagsSrc >= 0);
}

void
CodeEmitterGM107::emitABS(int pos, const ValueRef &ref)
{
   emitField(pos, 1, ref.mod.abs());
}

void
CodeEmitterGM107::emitNEG(int pos, const ValueRef &ref)
{
   emitField(pos, 1, ref.mod.neg());
}

void
CodeEmitterGM107::emitNEG2(int pos, const ValueRef &a, const ValueRef &b)
{
   emitField(pos, 1, a.mod.neg() ^ b.mod.neg());
}

void
CodeEmitterGM107::emitFMZ(int pos, int len)
{
   emitField(pos, len, insn->dnz << 1 | insn->ftz);
}

void
CodeEmitterGM107::emitRND(int rmp, RoundMode rnd, int rip)
{
   int rm = 0, ri = 0;
   switch (rnd) {
   case ROUND_NI: ri = 1;
   case ROUND_N : rm = 0; break;
   case ROUND_MI: ri = 1;
   case ROUND_M : rm = 1; break;
   case ROUND_PI: ri = 1;
   case ROUND_P : rm = 2; break;
   case ROUND_ZI: ri = 1;
   case ROUND_Z : rm = 3; break;
   default:
      assert(!"invalid round mode");
      break;
   }
   emitField(rip, 1, ri);
   emitField(rmp, 2, rm);
}

void
CodeEmitterGM107::emitPDIV(int pos)
{
   assert(insn->postFactor >= -3 && insn->postFactor <= 3);
   if (insn->postFactor > 0)
      emitField(pos, 3, 7 - insn->postFactor);
   else
      emitField(pos, 3, 0 - insn->postFactor);
}

void
CodeEmitterGM107::emitINV(int pos, const ValueRef &ref)
{
   emitField(pos, 1, !!(ref.mod & Modifier(NV50_IR_MOD_NOT)));
}

/*******************************************************************************
 * control flow
 ******************************************************************************/

void
CodeEmitterGM107::emitEXIT()
{
   emitInsn (0xe3000000);
   emitCond5(0x00, CC_TR);
}

void
CodeEmitterGM107::emitBRA()
{
   const FlowInstruction *insn = this->insn->asFlow();
   int gpr = -1;

   if (insn->indirect) {
      if (insn->absolute)
         emitInsn(0xe2000000); // JMX
      else
         emitInsn(0xe2500000); // BRX
      gpr = 0x08;
   } else {
      if (insn->absolute)
         emitInsn(0xe2100000); // JMP
      else
         emitInsn(0xe2400000); // BRA
      emitField(0x07, 1, insn->allWarp);
   }

   emitField(0x06, 1, insn->limit);
   emitCond5(0x00, CC_TR);

   if (!insn->srcExists(0) || insn->src(0).getFile() != FILE_MEMORY_CONST) {
      int32_t pos = insn->target.bb->binPos;
      if (writeIssueDelays && !(pos & 0x1f))
         pos += 8;
      if (!insn->absolute)
         emitField(0x14, 24, pos - (codeSize + 8));
      else
         emitField(0x14, 32, pos);
   } else {
      emitCBUF (0x24, gpr, 20, 16, 0, insn->src(0));
      emitField(0x05, 1, 1);
   }
}

void
CodeEmitterGM107::emitCAL()
{
   const FlowInstruction *insn = this->insn->asFlow();

   if (insn->absolute) {
      emitInsn(0xe2200000, 0); // JCAL
   } else {
      emitInsn(0xe2600000, 0); // CAL
   }

   if (!insn->srcExists(0) || insn->src(0).getFile() != FILE_MEMORY_CONST) {
      if (!insn->absolute)
         emitField(0x14, 24, insn->target.bb->binPos - (codeSize + 8));
      else {
         if (insn->builtin) {
            int pcAbs = targGM107->getBuiltinOffset(insn->target.builtin);
            addReloc(RelocEntry::TYPE_BUILTIN, 0, pcAbs, 0xfff00000,  20);
            addReloc(RelocEntry::TYPE_BUILTIN, 1, pcAbs, 0x000fffff, -12);
         } else {
            emitField(0x14, 32, insn->target.bb->binPos);
         }
      }
   } else {
      emitCBUF (0x24, -1, 20, 16, 0, insn->src(0));
      emitField(0x05, 1, 1);
   }
}

void
CodeEmitterGM107::emitPCNT()
{
   const FlowInstruction *insn = this->insn->asFlow();

   emitInsn(0xe2b00000, 0);

   if (!insn->srcExists(0) || insn->src(0).getFile() != FILE_MEMORY_CONST) {
      emitField(0x14, 24, insn->target.bb->binPos - (codeSize + 8));
   } else {
      emitCBUF (0x24, -1, 20, 16, 0, insn->src(0));
      emitField(0x05, 1, 1);
   }
}

void
CodeEmitterGM107::emitCONT()
{
   emitInsn (0xe3500000);
   emitCond5(0x00, CC_TR);
}

void
CodeEmitterGM107::emitPBK()
{
   const FlowInstruction *insn = this->insn->asFlow();

   emitInsn(0xe2a00000, 0);

   if (!insn->srcExists(0) || insn->src(0).getFile() != FILE_MEMORY_CONST) {
      emitField(0x14, 24, insn->target.bb->binPos - (codeSize + 8));
   } else {
      emitCBUF (0x24, -1, 20, 16, 0, insn->src(0));
      emitField(0x05, 1, 1);
   }
}

void
CodeEmitterGM107::emitBRK()
{
   emitInsn (0xe3400000);
   emitCond5(0x00, CC_TR);
}

void
CodeEmitterGM107::emitPRET()
{
   const FlowInstruction *insn = this->insn->asFlow();

   emitInsn(0xe2700000, 0);

   if (!insn->srcExists(0) || insn->src(0).getFile() != FILE_MEMORY_CONST) {
      emitField(0x14, 24, insn->target.bb->binPos - (codeSize + 8));
   } else {
      emitCBUF (0x24, -1, 20, 16, 0, insn->src(0));
      emitField(0x05, 1, 1);
   }
}

void
CodeEmitterGM107::emitRET()
{
   emitInsn (0xe3200000);
   emitCond5(0x00, CC_TR);
}

void
CodeEmitterGM107::emitSSY()
{
   const FlowInstruction *insn = this->insn->asFlow();

   emitInsn(0xe2900000, 0);

   if (!insn->srcExists(0) || insn->src(0).getFile() != FILE_MEMORY_CONST) {
      emitField(0x14, 24, insn->target.bb->binPos - (codeSize + 8));
   } else {
      emitCBUF (0x24, -1, 20, 16, 0, insn->src(0));
      emitField(0x05, 1, 1);
   }
}

void
CodeEmitterGM107::emitSYNC()
{
   emitInsn (0xf0f80000);
   emitCond5(0x00, CC_TR);
}

void
CodeEmitterGM107::emitSAM()
{
   emitInsn(0xe3700000, 0);
}

void
CodeEmitterGM107::emitRAM()
{
   emitInsn(0xe3800000, 0);
}

/*******************************************************************************
 * predicate/cc
 ******************************************************************************/

/*******************************************************************************
 * movement / conversion
 ******************************************************************************/

void
CodeEmitterGM107::emitMOV()
{
   if (insn->src(0).getFile() != FILE_IMMEDIATE) {
      switch (insn->src(0).getFile()) {
      case FILE_GPR:
         if (insn->def(0).getFile() == FILE_PREDICATE) {
            emitInsn(0x5b6a0000);
            emitGPR (0x08);
         } else {
            emitInsn(0x5c980000);
         }
         emitGPR (0x14, insn->src(0));
         break;
      case FILE_MEMORY_CONST:
         emitInsn(0x4c980000);
         emitCBUF(0x22, -1, 0x14, 16, 2, insn->src(0));
         break;
      case FILE_IMMEDIATE:
         emitInsn(0x38980000);
         emitIMMD(0x14, 19, insn->src(0));
         break;
      case FILE_PREDICATE:
         emitInsn(0x50880000);
         emitPRED(0x0c, insn->src(0));
         emitPRED(0x1d);
         emitPRED(0x27);
         break;
      default:
         assert(!"bad src file");
         break;
      }
      if (insn->def(0).getFile() != FILE_PREDICATE &&
          insn->src(0).getFile() != FILE_PREDICATE)
         emitField(0x27, 4, insn->lanes);
   } else {
      emitInsn (0x01000000);
      emitIMMD (0x14, 32, insn->src(0));
      emitField(0x0c, 4, insn->lanes);
   }

   if (insn->def(0).getFile() == FILE_PREDICATE) {
      emitPRED(0x27);
      emitPRED(0x03, insn->def(0));
      emitPRED(0x00);
   } else {
      emitGPR(0x00, insn->def(0));
   }
}

void
CodeEmitterGM107::emitS2R()
{
   emitInsn(0xf0c80000);
   emitSYS (0x14, insn->src(0));
   emitGPR (0x00, insn->def(0));
}

void
CodeEmitterGM107::emitCS2R()
{
   emitInsn(0x50c80000);
   emitSYS (0x14, insn->src(0));
   emitGPR (0x00, insn->def(0));
}

void
CodeEmitterGM107::emitF2F()
{
   RoundMode rnd = insn->rnd;

   switch (insn->op) {
   case OP_FLOOR: rnd = ROUND_MI; break;
   case OP_CEIL : rnd = ROUND_PI; break;
   case OP_TRUNC: rnd = ROUND_ZI; break;
   default:
      break;
   }

   switch (insn->src(0).getFile()) {
   case FILE_GPR:
      emitInsn(0x5ca80000);
      emitGPR (0x14, insn->src(0));
      break;
   case FILE_MEMORY_CONST:
      emitInsn(0x4ca80000);
      emitCBUF(0x22, -1, 0x14, 16, 2, insn->src(0));
      break;
   case FILE_IMMEDIATE:
      emitInsn(0x38a80000);
      emitIMMD(0x14, 19, insn->src(0));
      break;
   default:
      assert(!"bad src0 file");
      break;
   }

   emitField(0x32, 1, (insn->op == OP_SAT) || insn->saturate);
   emitField(0x31, 1, (insn->op == OP_ABS) || insn->src(0).mod.abs());
   emitCC   (0x2f);
   emitField(0x2d, 1, (insn->op == OP_NEG) || insn->src(0).mod.neg());
   emitFMZ  (0x2c, 1);
   emitField(0x29, 1, insn->subOp);
   emitRND  (0x27, rnd, 0x2a);
   emitField(0x0a, 2, util_logbase2(typeSizeof(insn->sType)));
   emitField(0x08, 2, util_logbase2(typeSizeof(insn->dType)));
   emitGPR  (0x00, insn->def(0));
}

void
CodeEmitterGM107::emitF2I()
{
   RoundMode rnd = insn->rnd;

   switch (insn->op) {
   case OP_FLOOR: rnd = ROUND_M; break;
   case OP_CEIL : rnd = ROUND_P; break;
   case OP_TRUNC: rnd = ROUND_Z; break;
   default:
      break;
   }

   switch (insn->src(0).getFile()) {
   case FILE_GPR:
      emitInsn(0x5cb00000);
      emitGPR (0x14, insn->src(0));
      break;
   case FILE_MEMORY_CONST:
      emitInsn(0x4cb00000);
      emitCBUF(0x22, -1, 0x14, 16, 2, insn->src(0));
      break;
   case FILE_IMMEDIATE:
      emitInsn(0x38b00000);
      emitIMMD(0x14, 19, insn->src(0));
      break;
   default:
      assert(!"bad src0 file");
      break;
   }

   emitField(0x31, 1, (insn->op == OP_ABS) || insn->src(0).mod.abs());
   emitCC   (0x2f);
   emitField(0x2d, 1, (insn->op == OP_NEG) || insn->src(0).mod.neg());
   emitFMZ  (0x2c, 1);
   emitRND  (0x27, rnd, 0x2a);
   emitField(0x0c, 1, isSignedType(insn->dType));
   emitField(0x0a, 2, util_logbase2(typeSizeof(insn->sType)));
   emitField(0x08, 2, util_logbase2(typeSizeof(insn->dType)));
   emitGPR  (0x00, insn->def(0));
}

void
CodeEmitterGM107::emitI2F()
{
   RoundMode rnd = insn->rnd;

   switch (insn->op) {
   case OP_FLOOR: rnd = ROUND_M; break;
   case OP_CEIL : rnd = ROUND_P; break;
   case OP_TRUNC: rnd = ROUND_Z; break;
   default:
      break;
   }

   switch (insn->src(0).getFile()) {
   case FILE_GPR:
      emitInsn(0x5cb80000);
      emitGPR (0x14, insn->src(0));
      break;
   case FILE_MEMORY_CONST:
      emitInsn(0x4cb80000);
      emitCBUF(0x22, -1, 0x14, 16, 2, insn->src(0));
      break;
   case FILE_IMMEDIATE:
      emitInsn(0x38b80000);
      emitIMMD(0x14, 19, insn->src(0));
      break;
   default:
      assert(!"bad src0 file");
      break;
   }

   emitField(0x31, 1, (insn->op == OP_ABS) || insn->src(0).mod.abs());
   emitCC   (0x2f);
   emitField(0x2d, 1, (insn->op == OP_NEG) || insn->src(0).mod.neg());
   emitField(0x29, 2, insn->subOp);
   emitRND  (0x27, rnd, -1);
   emitField(0x0d, 1, isSignedType(insn->sType));
   emitField(0x0a, 2, util_logbase2(typeSizeof(insn->sType)));
   emitField(0x08, 2, util_logbase2(typeSizeof(insn->dType)));
   emitGPR  (0x00, insn->def(0));
}

void
CodeEmitterGM107::emitI2I()
{
   switch (insn->src(0).getFile()) {
   case FILE_GPR:
      emitInsn(0x5ce00000);
      emitGPR (0x14, insn->src(0));
      break;
   case FILE_MEMORY_CONST:
      emitInsn(0x4ce00000);
      emitCBUF(0x22, -1, 0x14, 16, 2, insn->src(0));
      break;
   case FILE_IMMEDIATE:
      emitInsn(0x38e00000);
      emitIMMD(0x14, 19, insn->src(0));
      break;
   default:
      assert(!"bad src0 file");
      break;
   }

   emitSAT  (0x32);
   emitField(0x31, 1, (insn->op == OP_ABS) || insn->src(0).mod.abs());
   emitCC   (0x2f);
   emitField(0x2d, 1, (insn->op == OP_NEG) || insn->src(0).mod.neg());
   emitField(0x29, 2, insn->subOp);
   emitField(0x0d, 1, isSignedType(insn->sType));
   emitField(0x0c, 1, isSignedType(insn->dType));
   emitField(0x0a, 2, util_logbase2(typeSizeof(insn->sType)));
   emitField(0x08, 2, util_logbase2(typeSizeof(insn->dType)));
   emitGPR  (0x00, insn->def(0));
}

static void
selpFlip(const FixupEntry *entry, uint32_t *code, const FixupData& data)
{
   int loc = entry->loc;
   if (data.force_persample_interp)
      code[loc + 1] |= 1 << 10;
   else
      code[loc + 1] &= ~(1 << 10);
}

void
CodeEmitterGM107::emitSEL()
{
   switch (insn->src(1).getFile()) {
   case FILE_GPR:
      emitInsn(0x5ca00000);
      emitGPR (0x14, insn->src(1));
      break;
   case FILE_MEMORY_CONST:
      emitInsn(0x4ca00000);
      emitCBUF(0x22, -1, 0x14, 16, 2, insn->src(1));
      break;
   case FILE_IMMEDIATE:
      emitInsn(0x38a00000);
      emitIMMD(0x14, 19, insn->src(1));
      break;
   default:
      assert(!"bad src1 file");
      break;
   }

   emitINV (0x2a, insn->src(2));
   emitPRED(0x27, insn->src(2));
   emitGPR (0x08, insn->src(0));
   emitGPR (0x00, insn->def(0));

   if (insn->subOp == 1) {
      addInterp(0, 0, selpFlip);
   }
}

void
CodeEmitterGM107::emitSHFL()
{
   int type = 0;

   emitInsn (0xef100000);

   switch (insn->src(1).getFile()) {
   case FILE_GPR:
      emitGPR(0x14, insn->src(1));
      break;
   case FILE_IMMEDIATE:
      emitIMMD(0x14, 5, insn->src(1));
      type |= 1;
      break;
   default:
      assert(!"invalid src1 file");
      break;
   }

   switch (insn->src(2).getFile()) {
   case FILE_GPR:
      emitGPR(0x27, insn->src(2));
      break;
   case FILE_IMMEDIATE:
      emitIMMD(0x22, 13, insn->src(2));
      type |= 2;
      break;
   default:
      assert(!"invalid src2 file");
      break;
   }

   if (!insn->defExists(1))
      emitPRED(0x30);
   else {
      assert(insn->def(1).getFile() == FILE_PREDICATE);
      emitPRED(0x30, insn->def(1));
   }

   emitField(0x1e, 2, insn->subOp);
   emitField(0x1c, 2, type);
   emitGPR  (0x08, insn->src(0));
   emitGPR  (0x00, insn->def(0));
}

/*******************************************************************************
 * double
 ******************************************************************************/

void
CodeEmitterGM107::emitDADD()
{
   switch (insn->src(1).getFile()) {
   case FILE_GPR:
      emitInsn(0x5c700000);
      emitGPR (0x14, insn->src(1));
      break;
   case FILE_MEMORY_CONST:
      emitInsn(0x4c700000);
      emitCBUF(0x22, -1, 0x14, 16, 2, insn->src(1));
      break;
   case FILE_IMMEDIATE:
      emitInsn(0x38700000);
      emitIMMD(0x14, 19, insn->src(1));
      break;
   default:
      assert(!"bad src1 file");
      break;
   }
   emitABS(0x31, insn->src(1));
   emitNEG(0x30, insn->src(0));
   emitCC (0x2f);
   emitABS(0x2e, insn->src(0));
   emitNEG(0x2d, insn->src(1));

   if (insn->op == OP_SUB)
      code[1] ^= 0x00002000;

   emitGPR(0x08, insn->src(0));
   emitGPR(0x00, insn->def(0));
}

void
CodeEmitterGM107::emitDMUL()
{
   switch (insn->src(1).getFile()) {
   case FILE_GPR:
      emitInsn(0x5c800000);
      emitGPR (0x14, insn->src(1));
      break;
   case FILE_MEMORY_CONST:
      emitInsn(0x4c800000);
      emitCBUF(0x22, -1, 0x14, 16, 2, insn->src(1));
      break;
   case FILE_IMMEDIATE:
      emitInsn(0x38800000);
      emitIMMD(0x14, 19, insn->src(1));
      break;
   default:
      assert(!"bad src1 file");
      break;
   }

   emitNEG2(0x30, insn->src(0), insn->src(1));
   emitCC  (0x2f);
   emitRND (0x27);
   emitGPR (0x08, insn->src(0));
   emitGPR (0x00, insn->def(0));
}

void
CodeEmitterGM107::emitDFMA()
{
   switch(insn->src(2).getFile()) {
   case FILE_GPR:
      switch (insn->src(1).getFile()) {
      case FILE_GPR:
         emitInsn(0x5b700000);
         emitGPR (0x14, insn->src(1));
         break;
      case FILE_MEMORY_CONST:
         emitInsn(0x4b700000);
         emitCBUF(0x22, -1, 0x14, 16, 2, insn->src(1));
         break;
      case FILE_IMMEDIATE:
         emitInsn(0x36700000);
         emitIMMD(0x14, 19, insn->src(1));
         break;
      default:
         assert(!"bad src1 file");
         break;
      }
      emitGPR (0x27, insn->src(2));
      break;
   case FILE_MEMORY_CONST:
      emitInsn(0x53700000);
      emitGPR (0x27, insn->src(1));
      emitCBUF(0x22, -1, 0x14, 16, 2, insn->src(2));
      break;
   default:
      assert(!"bad src2 file");
      break;
   }

   emitRND (0x32);
   emitNEG (0x31, insn->src(2));
   emitNEG2(0x30, insn->src(0), insn->src(1));
   emitCC  (0x2f);
   emitGPR (0x08, insn->src(0));
   emitGPR (0x00, insn->def(0));
}

void
CodeEmitterGM107::emitDMNMX()
{
   switch (insn->src(1).getFile()) {
   case FILE_GPR:
      emitInsn(0x5c500000);
      emitGPR (0x14, insn->src(1));
      break;
   case FILE_MEMORY_CONST:
      emitInsn(0x4c500000);
      emitCBUF(0x22, -1, 0x14, 16, 2, insn->src(1));
      break;
   case FILE_IMMEDIATE:
      emitInsn(0x38500000);
      emitIMMD(0x14, 19, insn->src(1));
      break;
   default:
      assert(!"bad src1 file");
      break;
   }

   emitABS  (0x31, insn->src(1));
   emitNEG  (0x30, insn->src(0));
   emitCC   (0x2f);
   emitABS  (0x2e, insn->src(0));
   emitNEG  (0x2d, insn->src(1));
   emitField(0x2a, 1, insn->op == OP_MAX);
   emitPRED (0x27);
   emitGPR  (0x08, insn->src(0));
   emitGPR  (0x00, insn->def(0));
}

void
CodeEmitterGM107::emitDSET()
{
   const CmpInstruction *insn = this->insn->asCmp();

   switch (insn->src(1).getFile()) {
   case FILE_GPR:
      emitInsn(0x59000000);
      emitGPR (0x14, insn->src(1));
      break;
   case FILE_MEMORY_CONST:
      emitInsn(0x49000000);
      emitCBUF(0x22, -1, 0x14, 16, 2, insn->src(1));
      break;
   case FILE_IMMEDIATE:
      emitInsn(0x32000000);
      emitIMMD(0x14, 19, insn->src(1));
      break;
   default:
      assert(!"bad src1 file");
      break;
   }

   if (insn->op != OP_SET) {
      switch (insn->op) {
      case OP_SET_AND: emitField(0x2d, 2, 0); break;
      case OP_SET_OR : emitField(0x2d, 2, 1); break;
      case OP_SET_XOR: emitField(0x2d, 2, 2); break;
      default:
         assert(!"invalid set op");
         break;
      }
      emitPRED(0x27, insn->src(2));
   } else {
      emitPRED(0x27);
   }

   emitABS  (0x36, insn->src(0));
   emitNEG  (0x35, insn->src(1));
   emitField(0x34, 1, insn->dType == TYPE_F32);
   emitCond4(0x30, insn->setCond);
   emitCC   (0x2f);
   emitABS  (0x2c, insn->src(1));
   emitNEG  (0x2b, insn->src(0));
   emitGPR  (0x08, insn->src(0));
   emitGPR  (0x00, insn->def(0));
}

void
CodeEmitterGM107::emitDSETP()
{
   const CmpInstruction *insn = this->insn->asCmp();

   switch (insn->src(1).getFile()) {
   case FILE_GPR:
      emitInsn(0x5b800000);
      emitGPR (0x14, insn->src(1));
      break;
   case FILE_MEMORY_CONST:
      emitInsn(0x4b800000);
      emitCBUF(0x22, -1, 0x14, 16, 2, insn->src(1));
      break;
   case FILE_IMMEDIATE:
      emitInsn(0x36800000);
      emitIMMD(0x14, 19, insn->src(1));
      break;
   default:
      assert(!"bad src1 file");
      break;
   }

   if (insn->op != OP_SET) {
      switch (insn->op) {
      case OP_SET_AND: emitField(0x2d, 2, 0); break;
      case OP_SET_OR : emitField(0x2d, 2, 1); break;
      case OP_SET_XOR: emitField(0x2d, 2, 2); break;
      default:
         assert(!"invalid set op");
         break;
      }
      emitPRED(0x27, insn->src(2));
   } else {
      emitPRED(0x27);
   }

   emitCond4(0x30, insn->setCond);
   emitABS  (0x2c, insn->src(1));
   emitNEG  (0x2b, insn->src(0));
   emitGPR  (0x08, insn->src(0));
   emitABS  (0x07, insn->src(0));
   emitNEG  (0x06, insn->src(1));
   emitPRED (0x03, insn->def(0));
   if (insn->defExists(1))
      emitPRED(0x00, insn->def(1));
   else
      emitPRED(0x00);
}

/*******************************************************************************
 * float
 ******************************************************************************/

void
CodeEmitterGM107::emitFADD()
{
   if (!longIMMD(insn->src(1))) {
      switch (insn->src(1).getFile()) {
      case FILE_GPR:
         emitInsn(0x5c580000);
         emitGPR (0x14, insn->src(1));
         break;
      case FILE_MEMORY_CONST:
         emitInsn(0x4c580000);
         emitCBUF(0x22, -1, 0x14, 16, 2, insn->src(1));
         break;
      case FILE_IMMEDIATE:
         emitInsn(0x38580000);
         emitIMMD(0x14, 19, insn->src(1));
         break;
      default:
         assert(!"bad src1 file");
         break;
      }
      emitSAT(0x32);
      emitABS(0x31, insn->src(1));
      emitNEG(0x30, insn->src(0));
      emitCC (0x2f);
      emitABS(0x2e, insn->src(0));
      emitNEG(0x2d, insn->src(1));
      emitFMZ(0x2c, 1);

      if (insn->op == OP_SUB)
         code[1] ^= 0x00002000;
   } else {
      emitInsn(0x08000000);
      emitABS(0x39, insn->src(1));
      emitNEG(0x38, insn->src(0));
      emitFMZ(0x37, 1);
      emitABS(0x36, insn->src(0));
      emitNEG(0x35, insn->src(1));
      emitCC  (0x34);
      emitIMMD(0x14, 32, insn->src(1));

      if (insn->op == OP_SUB)
         code[1] ^= 0x00080000;
   }

   emitGPR(0x08, insn->src(0));
   emitGPR(0x00, insn->def(0));
}

void
CodeEmitterGM107::emitFMUL()
{
   if (!longIMMD(insn->src(1))) {
      switch (insn->src(1).getFile()) {
      case FILE_GPR:
         emitInsn(0x5c680000);
         emitGPR (0x14, insn->src(1));
         break;
      case FILE_MEMORY_CONST:
         emitInsn(0x4c680000);
         emitCBUF(0x22, -1, 0x14, 16, 2, insn->src(1));
         break;
      case FILE_IMMEDIATE:
         emitInsn(0x38680000);
         emitIMMD(0x14, 19, insn->src(1));
         break;
      default:
         assert(!"bad src1 file");
         break;
      }
      emitSAT (0x32);
      emitNEG2(0x30, insn->src(0), insn->src(1));
      emitCC  (0x2f);
      emitFMZ (0x2c, 2);
      emitPDIV(0x29);
      emitRND (0x27);
   } else {
      emitInsn(0x1e000000);
      emitSAT (0x37);
      emitFMZ (0x35, 2);
      emitCC  (0x34);
      emitIMMD(0x14, 32, insn->src(1));
      if (insn->src(0).mod.neg() ^ insn->src(1).mod.neg())
         code[1] ^= 0x00080000; /* flip immd sign bit */
   }

   emitGPR(0x08, insn->src(0));
   emitGPR(0x00, insn->def(0));
}

void
CodeEmitterGM107::emitFFMA()
{
   bool isLongIMMD = false;
   switch(insn->src(2).getFile()) {
   case FILE_GPR:
      switch (insn->src(1).getFile()) {
      case FILE_GPR:
         emitInsn(0x59800000);
         emitGPR (0x14, insn->src(1));
         break;
      case FILE_MEMORY_CONST:
         emitInsn(0x49800000);
         emitCBUF(0x22, -1, 0x14, 16, 2, insn->src(1));
         break;
      case FILE_IMMEDIATE:
         if (longIMMD(insn->getSrc(1))) {
            assert(insn->getDef(0)->reg.data.id == insn->getSrc(2)->reg.data.id);
            isLongIMMD = true;
            emitInsn(0x0c000000);
            emitIMMD(0x14, 32, insn->src(1));
         } else {
            emitInsn(0x32800000);
            emitIMMD(0x14, 19, insn->src(1));
         }
         break;
      default:
         assert(!"bad src1 file");
         break;
      }
      if (!isLongIMMD)
         emitGPR (0x27, insn->src(2));
      break;
   case FILE_MEMORY_CONST:
      emitInsn(0x51800000);
      emitGPR (0x27, insn->src(1));
      emitCBUF(0x22, -1, 0x14, 16, 2, insn->src(2));
      break;
   default:
      assert(!"bad src2 file");
      break;
   }

   if (isLongIMMD) {
      emitNEG (0x39, insn->src(2));
      emitNEG2(0x38, insn->src(0), insn->src(1));
      emitSAT (0x37);
      emitCC  (0x34);
   } else {
      emitRND (0x33);
      emitSAT (0x32);
      emitNEG (0x31, insn->src(2));
      emitNEG2(0x30, insn->src(0), insn->src(1));
      emitCC  (0x2f);
   }

   emitFMZ(0x35, 2);
   emitGPR(0x08, insn->src(0));
   emitGPR(0x00, insn->def(0));
}

void
CodeEmitterGM107::emitMUFU()
{
   int mufu = 0;

   switch (insn->op) {
   case OP_COS: mufu = 0; break;
   case OP_SIN: mufu = 1; break;
   case OP_EX2: mufu = 2; break;
   case OP_LG2: mufu = 3; break;
   case OP_RCP: mufu = 4 + 2 * insn->subOp; break;
   case OP_RSQ: mufu = 5 + 2 * insn->subOp; break;
   case OP_SQRT: mufu = 8; break;
   default:
      assert(!"invalid mufu");
      break;
   }

   emitInsn (0x50800000);
   emitSAT  (0x32);
   emitNEG  (0x30, insn->src(0));
   emitABS  (0x2e, insn->src(0));
   emitField(0x14, 4, mufu);
   emitGPR  (0x08, insn->src(0));
   emitGPR  (0x00, insn->def(0));
}

void
CodeEmitterGM107::emitFMNMX()
{
   switch (insn->src(1).getFile()) {
   case FILE_GPR:
      emitInsn(0x5c600000);
      emitGPR (0x14, insn->src(1));
      break;
   case FILE_MEMORY_CONST:
      emitInsn(0x4c600000);
      emitCBUF(0x22, -1, 0x14, 16, 2, insn->src(1));
      break;
   case FILE_IMMEDIATE:
      emitInsn(0x38600000);
      emitIMMD(0x14, 19, insn->src(1));
      break;
   default:
      assert(!"bad src1 file");
      break;
   }

   emitField(0x2a, 1, insn->op == OP_MAX);
   emitPRED (0x27);

   emitABS(0x31, insn->src(1));
   emitNEG(0x30, insn->src(0));
   emitCC (0x2f);
   emitABS(0x2e, insn->src(0));
   emitNEG(0x2d, insn->src(1));
   emitFMZ(0x2c, 1);
   emitGPR(0x08, insn->src(0));
   emitGPR(0x00, insn->def(0));
}

void
CodeEmitterGM107::emitRRO()
{
   switch (insn->src(0).getFile()) {
   case FILE_GPR:
      emitInsn(0x5c900000);
      emitGPR (0x14, insn->src(0));
      break;
   case FILE_MEMORY_CONST:
      emitInsn(0x4c900000);
      emitCBUF(0x22, -1, 0x14, 16, 2, insn->src(0));
      break;
   case FILE_IMMEDIATE:
      emitInsn(0x38900000);
      emitIMMD(0x14, 19, insn->src(0));
      break;
   default:
      assert(!"bad src file");
      break;
   }

   emitABS  (0x31, insn->src(0));
   emitNEG  (0x2d, insn->src(0));
   emitField(0x27, 1, insn->op == OP_PREEX2);
   emitGPR  (0x00, insn->def(0));
}

void
CodeEmitterGM107::emitFCMP()
{
   const CmpInstruction *insn = this->insn->asCmp();
   CondCode cc = insn->setCond;

   if (insn->src(2).mod.neg())
      cc = reverseCondCode(cc);

   switch(insn->src(2).getFile()) {
   case FILE_GPR:
      switch (insn->src(1).getFile()) {
      case FILE_GPR:
         emitInsn(0x5ba00000);
         emitGPR (0x14, insn->src(1));
         break;
      case FILE_MEMORY_CONST:
         emitInsn(0x4ba00000);
         emitCBUF(0x22, -1, 0x14, 16, 2, insn->src(1));
         break;
      case FILE_IMMEDIATE:
         emitInsn(0x36a00000);
         emitIMMD(0x14, 19, insn->src(1));
         break;
      default:
         assert(!"bad src1 file");
         break;
      }
      emitGPR (0x27, insn->src(2));
      break;
   case FILE_MEMORY_CONST:
      emitInsn(0x53a00000);
      emitGPR (0x27, insn->src(1));
      emitCBUF(0x22, -1, 0x14, 16, 2, insn->src(2));
      break;
   default:
      assert(!"bad src2 file");
      break;
   }

   emitCond4(0x30, cc);
   emitFMZ  (0x2f, 1);
   emitGPR  (0x08, insn->src(0));
   emitGPR  (0x00, insn->def(0));
}

void
CodeEmitterGM107::emitFSET()
{
   const CmpInstruction *insn = this->insn->asCmp();

   switch (insn->src(1).getFile()) {
   case FILE_GPR:
      emitInsn(0x58000000);
      emitGPR (0x14, insn->src(1));
      break;
   case FILE_MEMORY_CONST:
      emitInsn(0x48000000);
      emitCBUF(0x22, -1, 0x14, 16, 2, insn->src(1));
      break;
   case FILE_IMMEDIATE:
      emitInsn(0x30000000);
      emitIMMD(0x14, 19, insn->src(1));
      break;
   default:
      assert(!"bad src1 file");
      break;
   }

   if (insn->op != OP_SET) {
      switch (insn->op) {
      case OP_SET_AND: emitField(0x2d, 2, 0); break;
      case OP_SET_OR : emitField(0x2d, 2, 1); break;
      case OP_SET_XOR: emitField(0x2d, 2, 2); break;
      default:
         assert(!"invalid set op");
         break;
      }
      emitPRED(0x27, insn->src(2));
   } else {
      emitPRED(0x27);
   }

   emitFMZ  (0x37, 1);
   emitABS  (0x36, insn->src(0));
   emitNEG  (0x35, insn->src(1));
   emitField(0x34, 1, insn->dType == TYPE_F32);
   emitCond4(0x30, insn->setCond);
   emitCC   (0x2f);
   emitABS  (0x2c, insn->src(1));
   emitNEG  (0x2b, insn->src(0));
   emitGPR  (0x08, insn->src(0));
   emitGPR  (0x00, insn->def(0));
}

void
CodeEmitterGM107::emitFSETP()
{
   const CmpInstruction *insn = this->insn->asCmp();

   switch (insn->src(1).getFile()) {
   case FILE_GPR:
      emitInsn(0x5bb00000);
      emitGPR (0x14, insn->src(1));
      break;
   case FILE_MEMORY_CONST:
      emitInsn(0x4bb00000);
      emitCBUF(0x22, -1, 0x14, 16, 2, insn->src(1));
      break;
   case FILE_IMMEDIATE:
      emitInsn(0x36b00000);
      emitIMMD(0x14, 19, insn->src(1));
      break;
   default:
      assert(!"bad src1 file");
      break;
   }

   if (insn->op != OP_SET) {
      switch (insn->op) {
      case OP_SET_AND: emitField(0x2d, 2, 0); break;
      case OP_SET_OR : emitField(0x2d, 2, 1); break;
      case OP_SET_XOR: emitField(0x2d, 2, 2); break;
      default:
         assert(!"invalid set op");
         break;
      }
      emitPRED(0x27, insn->src(2));
   } else {
      emitPRED(0x27);
   }

   emitCond4(0x30, insn->setCond);
   emitFMZ  (0x2f, 1);
   emitABS  (0x2c, insn->src(1));
   emitNEG  (0x2b, insn->src(0));
   emitGPR  (0x08, insn->src(0));
   emitABS  (0x07, insn->src(0));
   emitNEG  (0x06, insn->src(1));
   emitPRED (0x03, insn->def(0));
   if (insn->defExists(1))
      emitPRED(0x00, insn->def(1));
   else
      emitPRED(0x00);
}

void
CodeEmitterGM107::emitFSWZADD()
{
   emitInsn (0x50f80000);
   emitCC   (0x2f);
   emitFMZ  (0x2c, 1);
   emitRND  (0x27);
   emitField(0x26, 1, insn->lanes); /* abused for .ndv */
   emitField(0x1c, 8, insn->subOp);
   if (insn->predSrc != 1)
      emitGPR  (0x14, insn->src(1));
   else
      emitGPR  (0x14);
   emitGPR  (0x08, insn->src(0));
   emitGPR  (0x00, insn->def(0));
}

/*******************************************************************************
 * integer
 ******************************************************************************/

void
CodeEmitterGM107::emitLOP()
{
   int lop = 0;

   switch (insn->op) {
   case OP_AND: lop = 0; break;
   case OP_OR : lop = 1; break;
   case OP_XOR: lop = 2; break;
   default:
      assert(!"invalid lop");
      break;
   }

   if (!longIMMD(insn->src(1))) {
      switch (insn->src(1).getFile()) {
      case FILE_GPR:
         emitInsn(0x5c400000);
         emitGPR (0x14, insn->src(1));
         break;
      case FILE_MEMORY_CONST:
         emitInsn(0x4c400000);
         emitCBUF(0x22, -1, 0x14, 16, 2, insn->src(1));
         break;
      case FILE_IMMEDIATE:
         emitInsn(0x38400000);
         emitIMMD(0x14, 19, insn->src(1));
         break;
      default:
         assert(!"bad src1 file");
         break;
      }
      emitPRED (0x30);
      emitCC   (0x2f);
      emitX    (0x2b);
      emitField(0x29, 2, lop);
      emitINV  (0x28, insn->src(1));
      emitINV  (0x27, insn->src(0));
   } else {
      emitInsn (0x04000000);
      emitX    (0x39);
      emitINV  (0x38, insn->src(1));
      emitINV  (0x37, insn->src(0));
      emitField(0x35, 2, lop);
      emitCC   (0x34);
      emitIMMD (0x14, 32, insn->src(1));
   }

   emitGPR  (0x08, insn->src(0));
   emitGPR  (0x00, insn->def(0));
}

/* special-case of emitLOP(): lop pass_b dst 0 ~src */
void
CodeEmitterGM107::emitNOT()
{
   if (!longIMMD(insn->src(0))) {
      switch (insn->src(0).getFile()) {
      case FILE_GPR:
         emitInsn(0x5c400700);
         emitGPR (0x14, insn->src(0));
         break;
      case FILE_MEMORY_CONST:
         emitInsn(0x4c400700);
         emitCBUF(0x22, -1, 0x14, 16, 2, insn->src(0));
         break;
      case FILE_IMMEDIATE:
         emitInsn(0x38400700);
         emitIMMD(0x14, 19, insn->src(0));
         break;
      default:
         assert(!"bad src1 file");
         break;
      }
      emitPRED (0x30);
   } else {
      emitInsn (0x05600000);
      emitIMMD (0x14, 32, insn->src(1));
   }

   emitGPR(0x08);
   emitGPR(0x00, insn->def(0));
}

void
CodeEmitterGM107::emitIADD()
{
   if (!longIMMD(insn->src(1))) {
      switch (insn->src(1).getFile()) {
      case FILE_GPR:
         emitInsn(0x5c100000);
         emitGPR (0x14, insn->src(1));
         break;
      case FILE_MEMORY_CONST:
         emitInsn(0x4c100000);
         emitCBUF(0x22, -1, 0x14, 16, 2, insn->src(1));
         break;
      case FILE_IMMEDIATE:
         emitInsn(0x38100000);
         emitIMMD(0x14, 19, insn->src(1));
         break;
      default:
         assert(!"bad src1 file");
         break;
      }
      emitSAT(0x32);
      emitNEG(0x31, insn->src(0));
      emitNEG(0x30, insn->src(1));
      emitCC (0x2f);
      emitX  (0x2b);
   } else {
      emitInsn(0x1c000000);
      emitNEG (0x38, insn->src(0));
      emitSAT (0x36);
      emitX   (0x35);
      emitCC  (0x34);
      emitIMMD(0x14, 32, insn->src(1));
   }

   if (insn->op == OP_SUB)
      code[1] ^= 0x00010000;

   emitGPR(0x08, insn->src(0));
   emitGPR(0x00, insn->def(0));
}

void
CodeEmitterGM107::emitIMUL()
{
   if (!longIMMD(insn->src(1))) {
      switch (insn->src(1).getFile()) {
      case FILE_GPR:
         emitInsn(0x5c380000);
         emitGPR (0x14, insn->src(1));
         break;
      case FILE_MEMORY_CONST:
         emitInsn(0x4c380000);
         emitCBUF(0x22, -1, 0x14, 16, 2, insn->src(1));
         break;
      case FILE_IMMEDIATE:
         emitInsn(0x38380000);
         emitIMMD(0x14, 19, insn->src(1));
         break;
      default:
         assert(!"bad src1 file");
         break;
      }
      emitCC   (0x2f);
      emitField(0x29, 1, isSignedType(insn->sType));
      emitField(0x28, 1, isSignedType(insn->dType));
      emitField(0x27, 1, insn->subOp == NV50_IR_SUBOP_MUL_HIGH);
   } else {
      emitInsn (0x1f000000);
      emitField(0x37, 1, isSignedType(insn->sType));
      emitField(0x36, 1, isSignedType(insn->dType));
      emitField(0x35, 1, insn->subOp == NV50_IR_SUBOP_MUL_HIGH);
      emitCC   (0x34);
      emitIMMD (0x14, 32, insn->src(1));
   }

   emitGPR(0x08, insn->src(0));
   emitGPR(0x00, insn->def(0));
}

void
CodeEmitterGM107::emitIMAD()
{
   /*XXX: imad32i exists, but not using it as third src overlaps dst */
   switch(insn->src(2).getFile()) {
   case FILE_GPR:
      switch (insn->src(1).getFile()) {
      case FILE_GPR:
         emitInsn(0x5a000000);
         emitGPR (0x14, insn->src(1));
         break;
      case FILE_MEMORY_CONST:
         emitInsn(0x4a000000);
         emitCBUF(0x22, -1, 0x14, 16, 2, insn->src(1));
         break;
      case FILE_IMMEDIATE:
         emitInsn(0x34000000);
         emitIMMD(0x14, 19, insn->src(1));
         break;
      default:
         assert(!"bad src1 file");
         break;
      }
      emitGPR (0x27, insn->src(2));
      break;
   case FILE_MEMORY_CONST:
      emitInsn(0x52000000);
      emitGPR (0x27, insn->src(1));
      emitCBUF(0x22, -1, 0x14, 16, 2, insn->src(2));
      break;
   default:
      assert(!"bad src2 file");
      break;
   }

   emitField(0x36, 1, insn->subOp == NV50_IR_SUBOP_MUL_HIGH);
   emitField(0x35, 1, isSignedType(insn->sType));
   emitNEG2 (0x34, insn->src(0), insn->src(1));
   emitNEG  (0x33, insn->src(2));
   emitSAT  (0x32);
   emitX    (0x31);
   emitField(0x30, 1, isSignedType(insn->dType));
   emitCC   (0x2f);
   emitGPR  (0x08, insn->src(0));
   emitGPR  (0x00, insn->def(0));
}

void
CodeEmitterGM107::emitISCADD()
{
   assert(insn->src(1).get()->asImm());

   switch (insn->src(2).getFile()) {
   case FILE_GPR:
      emitInsn(0x5c180000);
      emitGPR (0x14, insn->src(2));
      break;
   case FILE_MEMORY_CONST:
      emitInsn(0x4c180000);
      emitCBUF(0x22, -1, 0x14, 16, 2, insn->src(2));
      break;
   case FILE_IMMEDIATE:
      emitInsn(0x38180000);
      emitIMMD(0x14, 19, insn->src(2));
      break;
   default:
      assert(!"bad src1 file");
      break;
   }
   emitNEG (0x31, insn->src(0));
   emitNEG (0x30, insn->src(2));
   emitCC  (0x2f);
   emitIMMD(0x27, 5, insn->src(1));
   emitGPR (0x08, insn->src(0));
   emitGPR (0x00, insn->def(0));
}

void
CodeEmitterGM107::emitXMAD()
{
   assert(insn->src(0).getFile() == FILE_GPR);

   bool constbuf = false;
   bool psl_mrg = true;
   bool immediate = false;
   if (insn->src(2).getFile() == FILE_MEMORY_CONST) {
      assert(insn->src(1).getFile() == FILE_GPR);
      constbuf = true;
      psl_mrg = false;
      emitInsn(0x51000000);
      emitGPR(0x27, insn->src(1));
      emitCBUF(0x22, -1, 0x14, 16, 2, insn->src(2));
   } else if (insn->src(1).getFile() == FILE_MEMORY_CONST) {
      assert(insn->src(2).getFile() == FILE_GPR);
      constbuf = true;
      emitInsn(0x4e000000);
      emitCBUF(0x22, -1, 0x14, 16, 2, insn->src(1));
      emitGPR(0x27, insn->src(2));
   } else if (insn->src(1).getFile() == FILE_IMMEDIATE) {
      assert(insn->src(2).getFile() == FILE_GPR);
      assert(!(insn->subOp & NV50_IR_SUBOP_XMAD_H1(1)));
      immediate = true;
      emitInsn(0x36000000);
      emitIMMD(0x14, 16, insn->src(1));
      emitGPR(0x27, insn->src(2));
   } else {
      assert(insn->src(1).getFile() == FILE_GPR);
      assert(insn->src(2).getFile() == FILE_GPR);
      emitInsn(0x5b000000);
      emitGPR(0x14, insn->src(1));
      emitGPR(0x27, insn->src(2));
   }

   if (psl_mrg)
      emitField(constbuf ? 0x37 : 0x24, 2, insn->subOp & 0x3);

   unsigned cmode = (insn->subOp & NV50_IR_SUBOP_XMAD_CMODE_MASK);
   cmode >>= NV50_IR_SUBOP_XMAD_CMODE_SHIFT;
   emitField(0x32, constbuf ? 2 : 3, cmode);

   emitX(constbuf ? 0x36 : 0x26);
   emitCC(0x2f);

   emitGPR(0x0, insn->def(0));
   emitGPR(0x8, insn->src(0));

   // source flags
   if (isSignedType(insn->sType)) {
      uint16_t h1s = insn->subOp & NV50_IR_SUBOP_XMAD_H1_MASK;
      emitField(0x30, 2, h1s >> NV50_IR_SUBOP_XMAD_H1_SHIFT);
   }
   emitField(0x35, 1, insn->subOp & NV50_IR_SUBOP_XMAD_H1(0) ? 1 : 0);
   if (!immediate) {
      bool h1 = insn->subOp & NV50_IR_SUBOP_XMAD_H1(1);
      emitField(constbuf ? 0x34 : 0x23, 1, h1);
   }
}

void
CodeEmitterGM107::emitIMNMX()
{
   switch (insn->src(1).getFile()) {
   case FILE_GPR:
      emitInsn(0x5c200000);
      emitGPR (0x14, insn->src(1));
      break;
   case FILE_MEMORY_CONST:
      emitInsn(0x4c200000);
      emitCBUF(0x22, -1, 0x14, 16, 2, insn->src(1));
      break;
   case FILE_IMMEDIATE:
      emitInsn(0x38200000);
      emitIMMD(0x14, 19, insn->src(1));
      break;
   default:
      assert(!"bad src1 file");
      break;
   }

   emitField(0x30, 1, isSignedType(insn->dType));
   emitCC   (0x2f);
   emitField(0x2b, 2, insn->subOp);
   emitField(0x2a, 1, insn->op == OP_MAX);
   emitPRED (0x27);
   emitGPR  (0x08, insn->src(0));
   emitGPR  (0x00, insn->def(0));
}

void
CodeEmitterGM107::emitICMP()
{
   const CmpInstruction *insn = this->insn->asCmp();
   CondCode cc = insn->setCond;

   if (insn->src(2).mod.neg())
      cc = reverseCondCode(cc);

   switch(insn->src(2).getFile()) {
   case FILE_GPR:
      switch (insn->src(1).getFile()) {
      case FILE_GPR:
         emitInsn(0x5b400000);
         emitGPR (0x14, insn->src(1));
         break;
      case FILE_MEMORY_CONST:
         emitInsn(0x4b400000);
         emitCBUF(0x22, -1, 0x14, 16, 2, insn->src(1));
         break;
      case FILE_IMMEDIATE:
         emitInsn(0x36400000);
         emitIMMD(0x14, 19, insn->src(1));
         break;
      default:
         assert(!"bad src1 file");
         break;
      }
      emitGPR (0x27, insn->src(2));
      break;
   case FILE_MEMORY_CONST:
      emitInsn(0x53400000);
      emitGPR (0x27, insn->src(1));
      emitCBUF(0x22, -1, 0x14, 16, 2, insn->src(2));
      break;
   default:
      assert(!"bad src2 file");
      break;
   }

   emitCond3(0x31, cc);
   emitField(0x30, 1, isSignedType(insn->sType));
   emitGPR  (0x08, insn->src(0));
   emitGPR  (0x00, insn->def(0));
}

void
CodeEmitterGM107::emitISET()
{
   const CmpInstruction *insn = this->insn->asCmp();

   switch (insn->src(1).getFile()) {
   case FILE_GPR:
      emitInsn(0x5b500000);
      emitGPR (0x14, insn->src(1));
      break;
   case FILE_MEMORY_CONST:
      emitInsn(0x4b500000);
      emitCBUF(0x22, -1, 0x14, 16, 2, insn->src(1));
      break;
   case FILE_IMMEDIATE:
      emitInsn(0x36500000);
      emitIMMD(0x14, 19, insn->src(1));
      break;
   default:
      assert(!"bad src1 file");
      break;
   }

   if (insn->op != OP_SET) {
      switch (insn->op) {
      case OP_SET_AND: emitField(0x2d, 2, 0); break;
      case OP_SET_OR : emitField(0x2d, 2, 1); break;
      case OP_SET_XOR: emitField(0x2d, 2, 2); break;
      default:
         assert(!"invalid set op");
         break;
      }
      emitPRED(0x27, insn->src(2));
   } else {
      emitPRED(0x27);
   }

   emitCond3(0x31, insn->setCond);
   emitField(0x30, 1, isSignedType(insn->sType));
   emitCC   (0x2f);
   emitField(0x2c, 1, insn->dType == TYPE_F32);
   emitX    (0x2b);
   emitGPR  (0x08, insn->src(0));
   emitGPR  (0x00, insn->def(0));
}

void
CodeEmitterGM107::emitISETP()
{
   const CmpInstruction *insn = this->insn->asCmp();

   switch (insn->src(1).getFile()) {
   case FILE_GPR:
      emitInsn(0x5b600000);
      emitGPR (0x14, insn->src(1));
      break;
   case FILE_MEMORY_CONST:
      emitInsn(0x4b600000);
      emitCBUF(0x22, -1, 0x14, 16, 2, insn->src(1));
      break;
   case FILE_IMMEDIATE:
      emitInsn(0x36600000);
      emitIMMD(0x14, 19, insn->src(1));
      break;
   default:
      assert(!"bad src1 file");
      break;
   }

   if (insn->op != OP_SET) {
      switch (insn->op) {
      case OP_SET_AND: emitField(0x2d, 2, 0); break;
      case OP_SET_OR : emitField(0x2d, 2, 1); break;
      case OP_SET_XOR: emitField(0x2d, 2, 2); break;
      default:
         assert(!"invalid set op");
         break;
      }
      emitPRED(0x27, insn->src(2));
   } else {
      emitPRED(0x27);
   }

   emitCond3(0x31, insn->setCond);
   emitField(0x30, 1, isSignedType(insn->sType));
   emitX    (0x2b);
   emitGPR  (0x08, insn->src(0));
   emitPRED (0x03, insn->def(0));
   if (insn->defExists(1))
      emitPRED(0x00, insn->def(1));
   else
      emitPRED(0x00);
}

void
CodeEmitterGM107::emitSHL()
{
   switch (insn->src(1).getFile()) {
   case FILE_GPR:
      emitInsn(0x5c480000);
      emitGPR (0x14, insn->src(1));
      break;
   case FILE_MEMORY_CONST:
      emitInsn(0x4c480000);
      emitCBUF(0x22, -1, 0x14, 16, 2, insn->src(1));
      break;
   case FILE_IMMEDIATE:
      emitInsn(0x38480000);
      emitIMMD(0x14, 19, insn->src(1));
      break;
   default:
      assert(!"bad src1 file");
      break;
   }

   emitCC   (0x2f);
   emitX    (0x2b);
   emitField(0x27, 1, insn->subOp == NV50_IR_SUBOP_SHIFT_WRAP);
   emitGPR  (0x08, insn->src(0));
   emitGPR  (0x00, insn->def(0));
}

void
CodeEmitterGM107::emitSHR()
{
   switch (insn->src(1).getFile()) {
   case FILE_GPR:
      emitInsn(0x5c280000);
      emitGPR (0x14, insn->src(1));
      break;
   case FILE_MEMORY_CONST:
      emitInsn(0x4c280000);
      emitCBUF(0x22, -1, 0x14, 16, 2, insn->src(1));
      break;
   case FILE_IMMEDIATE:
      emitInsn(0x38280000);
      emitIMMD(0x14, 19, insn->src(1));
      break;
   default:
      assert(!"bad src1 file");
      break;
   }

   emitField(0x30, 1, isSignedType(insn->dType));
   emitCC   (0x2f);
   emitX    (0x2c);
   emitField(0x27, 1, insn->subOp == NV50_IR_SUBOP_SHIFT_WRAP);
   emitGPR  (0x08, insn->src(0));
   emitGPR  (0x00, insn->def(0));
}

void
CodeEmitterGM107::emitSHF()
{
   unsigned type;

   switch (insn->src(1).getFile()) {
   case FILE_GPR:
      emitInsn(insn->op == OP_SHL ? 0x5bf80000 : 0x5cf80000);
      emitGPR(0x14, insn->src(1));
      break;
   case FILE_IMMEDIATE:
      emitInsn(insn->op == OP_SHL ? 0x36f80000 : 0x38f80000);
      emitIMMD(0x14, 19, insn->src(1));
      break;
   default:
      assert(!"bad src1 file");
      break;
   }

   switch (insn->sType) {
   case TYPE_U64:
      type = 2;
      break;
   case TYPE_S64:
      type = 3;
      break;
   default:
      type = 0;
      break;
   }

   emitField(0x32, 1, !!(insn->subOp & NV50_IR_SUBOP_SHIFT_WRAP));
   emitX    (0x31);
   emitField(0x30, 1, !!(insn->subOp & NV50_IR_SUBOP_SHIFT_HIGH));
   emitCC   (0x2f);
   emitGPR  (0x27, insn->src(2));
   emitField(0x25, 2, type);
   emitGPR  (0x08, insn->src(0));
   emitGPR  (0x00, insn->def(0));
}

void
CodeEmitterGM107::emitPOPC()
{
   switch (insn->src(0).getFile()) {
   case FILE_GPR:
      emitInsn(0x5c080000);
      emitGPR (0x14, insn->src(0));
      break;
   case FILE_MEMORY_CONST:
      emitInsn(0x4c080000);
      emitCBUF(0x22, -1, 0x14, 16, 2, insn->src(0));
      break;
   case FILE_IMMEDIATE:
      emitInsn(0x38080000);
      emitIMMD(0x14, 19, insn->src(0));
      break;
   default:
      assert(!"bad src1 file");
      break;
   }

   emitINV(0x28, insn->src(0));
   emitGPR(0x00, insn->def(0));
}

void
CodeEmitterGM107::emitBFI()
{
   switch(insn->src(2).getFile()) {
   case FILE_GPR:
      switch (insn->src(1).getFile()) {
      case FILE_GPR:
         emitInsn(0x5bf00000);
         emitGPR (0x14, insn->src(1));
         break;
      case FILE_MEMORY_CONST:
         emitInsn(0x4bf00000);
         emitCBUF(0x22, -1, 0x14, 16, 2, insn->src(1));
         break;
      case FILE_IMMEDIATE:
         emitInsn(0x36f00000);
         emitIMMD(0x14, 19, insn->src(1));
         break;
      default:
         assert(!"bad src1 file");
         break;
      }
      emitGPR (0x27, insn->src(2));
      break;
   case FILE_MEMORY_CONST:
      emitInsn(0x53f00000);
      emitGPR (0x27, insn->src(1));
      emitCBUF(0x22, -1, 0x14, 16, 2, insn->src(2));
      break;
   default:
      assert(!"bad src2 file");
      break;
   }

   emitCC   (0x2f);
   emitGPR  (0x08, insn->src(0));
   emitGPR  (0x00, insn->def(0));
}

void
CodeEmitterGM107::emitBFE()
{
   switch (insn->src(1).getFile()) {
   case FILE_GPR:
      emitInsn(0x5c000000);
      emitGPR (0x14, insn->src(1));
      break;
   case FILE_MEMORY_CONST:
      emitInsn(0x4c000000);
      emitCBUF(0x22, -1, 0x14, 16, 2, insn->src(1));
      break;
   case FILE_IMMEDIATE:
      emitInsn(0x38000000);
      emitIMMD(0x14, 19, insn->src(1));
      break;
   default:
      assert(!"bad src1 file");
      break;
   }

   emitField(0x30, 1, isSignedType(insn->dType));
   emitCC   (0x2f);
   emitField(0x28, 1, insn->subOp == NV50_IR_SUBOP_EXTBF_REV);
   emitGPR  (0x08, insn->src(0));
   emitGPR  (0x00, insn->def(0));
}

void
CodeEmitterGM107::emitFLO()
{
   switch (insn->src(0).getFile()) {
   case FILE_GPR:
      emitInsn(0x5c300000);
      emitGPR (0x14, insn->src(0));
      break;
   case FILE_MEMORY_CONST:
      emitInsn(0x4c300000);
      emitCBUF(0x22, -1, 0x14, 16, 2, insn->src(0));
      break;
   case FILE_IMMEDIATE:
      emitInsn(0x38300000);
      emitIMMD(0x14, 19, insn->src(0));
      break;
   default:
      assert(!"bad src1 file");
      break;
   }

   emitField(0x30, 1, isSignedType(insn->dType));
   emitCC   (0x2f);
   emitField(0x29, 1, insn->subOp == NV50_IR_SUBOP_BFIND_SAMT);
   emitINV  (0x28, insn->src(0));
   emitGPR  (0x00, insn->def(0));
}

/*******************************************************************************
 * memory
 ******************************************************************************/

void
CodeEmitterGM107::emitLDSTs(int pos, DataType type)
{
   int data = 0;

   switch (typeSizeof(type)) {
   case  1: data = isSignedType(type) ? 1 : 0; break;
   case  2: data = isSignedType(type) ? 3 : 2; break;
   case  4: data = 4; break;
   case  8: data = 5; break;
   case 16: data = 6; break;
   default:
      assert(!"bad type");
      break;
   }

   emitField(pos, 3, data);
}

void
CodeEmitterGM107::emitLDSTc(int pos)
{
   int mode = 0;

   switch (insn->cache) {
   case CACHE_CA: mode = 0; break;
   case CACHE_CG: mode = 1; break;
   case CACHE_CS: mode = 2; break;
   case CACHE_CV: mode = 3; break;
   default:
      assert(!"invalid caching mode");
      break;
   }

   emitField(pos, 2, mode);
}

void
CodeEmitterGM107::emitLDC()
{
   emitInsn (0xef900000);
   emitLDSTs(0x30, insn->dType);
   emitField(0x2c, 2, insn->subOp);
   emitCBUF (0x24, 0x08, 0x14, 16, 0, insn->src(0));
   emitGPR  (0x00, insn->def(0));
}

void
CodeEmitterGM107::emitLDL()
{
   emitInsn (0xef400000);
   emitLDSTs(0x30, insn->dType);
   emitLDSTc(0x2c);
   emitADDR (0x08, 0x14, 24, 0, insn->src(0));
   emitGPR  (0x00, insn->def(0));
}

void
CodeEmitterGM107::emitLDS()
{
   emitInsn (0xef480000);
   emitLDSTs(0x30, insn->dType);
   emitADDR (0x08, 0x14, 24, 0, insn->src(0));
   emitGPR  (0x00, insn->def(0));
}

// fincs-edit: Added this
void
CodeEmitterGM107::emitLDG()
{
   emitInsn (0xeed00000);
   emitLDSTs(0x30, insn->dType);
   emitLDSTc(0x2e);
   emitField(0x2d, 1, insn->src(0).getIndirect(0)->getSize() == 8);
   emitADDR (0x08, 0x14, 24, 0, insn->src(0));
   emitGPR  (0x00, insn->def(0));
}

void
CodeEmitterGM107::emitLD()
{
   emitInsn (0x80000000);
   emitPRED (0x3a);
   emitLDSTc(0x38);
   emitLDSTs(0x35, insn->dType);
   emitField(0x34, 1, insn->src(0).getIndirect(0)->getSize() == 8);
   emitADDR (0x08, 0x14, 32, 0, insn->src(0));
   emitGPR  (0x00, insn->def(0));
}

void
CodeEmitterGM107::emitSTL()
{
   emitInsn (0xef500000);
   emitLDSTs(0x30, insn->dType);
   emitLDSTc(0x2c);
   emitADDR (0x08, 0x14, 24, 0, insn->src(0));
   emitGPR  (0x00, insn->src(1));
}

void
CodeEmitterGM107::emitSTS()
{
   emitInsn (0xef580000);
   emitLDSTs(0x30, insn->dType);
   emitADDR (0x08, 0x14, 24, 0, insn->src(0));
   emitGPR  (0x00, insn->src(1));
}

// fincs-edit: Added this
void
CodeEmitterGM107::emitSTG()
{
   emitInsn (0xeed80000);
   emitLDSTs(0x30, insn->dType);
   emitLDSTc(0x2e);
   emitField(0x2d, 1, insn->src(0).getIndirect(0)->getSize() == 8);
   emitADDR (0x08, 0x14, 24, 0, insn->src(0));
   emitGPR  (0x00, insn->src(1));
}

void
CodeEmitterGM107::emitST()
{
   emitInsn (0xa0000000);
   emitPRED (0x3a);
   emitLDSTc(0x38);
   emitLDSTs(0x35, insn->dType);
   emitField(0x34, 1, insn->src(0).getIndirect(0)->getSize() == 8);
   emitADDR (0x08, 0x14, 32, 0, insn->src(0));
   emitGPR  (0x00, insn->src(1));
}

void
CodeEmitterGM107::emitALD()
{
   emitInsn (0xefd80000);
   emitField(0x2f, 2, (insn->getDef(0)->reg.size / 4) - 1);
   emitGPR  (0x27, insn->src(0).getIndirect(1));
   emitO    (0x20);
   emitP    (0x1f);
   emitADDR (0x08, 20, 10, 0, insn->src(0));
   emitGPR  (0x00, insn->def(0));
}

void
CodeEmitterGM107::emitAST()
{
   emitInsn (0xeff00000);
   emitField(0x2f, 2, (typeSizeof(insn->dType) / 4) - 1);
   emitGPR  (0x27, insn->src(0).getIndirect(1));
   emitP    (0x1f);
   emitADDR (0x08, 20, 10, 0, insn->src(0));
   emitGPR  (0x00, insn->src(1));
}

void
CodeEmitterGM107::emitISBERD()
{
   emitInsn(0xefd00000);
   emitGPR (0x08, insn->src(0));
   emitGPR (0x00, insn->def(0));
}

void
CodeEmitterGM107::emitAL2P()
{
   emitInsn (0xefa00000);
   emitField(0x2f, 2, (insn->getDef(0)->reg.size / 4) - 1);
   emitPRED (0x2c);
   emitO    (0x20);
   emitField(0x14, 11, insn->src(0).get()->reg.data.offset);
   emitGPR  (0x08, insn->src(0).getIndirect(0));
   emitGPR  (0x00, insn->def(0));
}

static void
interpApply(const FixupEntry *entry, uint32_t *code, const FixupData& data)
{
   int ipa = entry->ipa;
   int reg = entry->reg;
   int loc = entry->loc;

   if (data.flatshade &&
       (ipa & NV50_IR_INTERP_MODE_MASK) == NV50_IR_INTERP_SC) {
      ipa = NV50_IR_INTERP_FLAT;
      reg = 0xff;
   } else if (data.force_persample_interp &&
              (ipa & NV50_IR_INTERP_SAMPLE_MASK) == NV50_IR_INTERP_DEFAULT &&
              (ipa & NV50_IR_INTERP_MODE_MASK) != NV50_IR_INTERP_FLAT) {
      ipa |= NV50_IR_INTERP_CENTROID;
   }
   code[loc + 1] &= ~(0xf << 0x14);
   code[loc + 1] |= (ipa & 0x3) << 0x16;
   code[loc + 1] |= (ipa & 0xc) << (0x14 - 2);
   code[loc + 0] &= ~(0xff << 0x14);
   code[loc + 0] |= reg << 0x14;
}

void
CodeEmitterGM107::emitIPA()
{
   int ipam = 0, ipas = 0;

   switch (insn->getInterpMode()) {
   case NV50_IR_INTERP_LINEAR     : ipam = 0; break;
   case NV50_IR_INTERP_PERSPECTIVE: ipam = 1; break;
   case NV50_IR_INTERP_FLAT       : ipam = 2; break;
   case NV50_IR_INTERP_SC         : ipam = 3; break;
   default:
      assert(!"invalid ipa mode");
      break;
   }

   switch (insn->getSampleMode()) {
   case NV50_IR_INTERP_DEFAULT : ipas = 0; break;
   case NV50_IR_INTERP_CENTROID: ipas = 1; break;
   case NV50_IR_INTERP_OFFSET  : ipas = 2; break;
   default:
      assert(!"invalid ipa sample mode");
      break;
   }

   emitInsn (0xe0000000);
   emitField(0x36, 2, ipam);
   emitField(0x34, 2, ipas);
   emitSAT  (0x33);
   emitField(0x2f, 3, 7);
   emitADDR (0x08, 0x1c, 10, 0, insn->src(0));
   if ((code[0] & 0x0000ff00) != 0x0000ff00)
      code[1] |= 0x00000040; /* .idx */
   emitGPR(0x00, insn->def(0));

   if (insn->op == OP_PINTERP) {
      emitGPR(0x14, insn->src(1));
      if (insn->getSampleMode() == NV50_IR_INTERP_OFFSET)
         emitGPR(0x27, insn->src(2));
      addInterp(insn->ipa, insn->getSrc(1)->reg.data.id, interpApply);
   } else {
      if (insn->getSampleMode() == NV50_IR_INTERP_OFFSET)
         emitGPR(0x27, insn->src(1));
      emitGPR(0x14);
      addInterp(insn->ipa, 0xff, interpApply);
   }

   if (insn->getSampleMode() != NV50_IR_INTERP_OFFSET)
      emitGPR(0x27);
}

void
CodeEmitterGM107::emitATOM()
{
   unsigned dType, subOp;

   if (insn->subOp == NV50_IR_SUBOP_ATOM_CAS) {
      switch (insn->dType) {
      case TYPE_U32: dType = 0; break;
      case TYPE_U64: dType = 1; break;
      default: assert(!"unexpected dType"); dType = 0; break;
      }
      subOp = 15;

      emitInsn (0xee000000);
   } else {
      switch (insn->dType) {
      case TYPE_U32: dType = 0; break;
      case TYPE_S32: dType = 1; break;
      case TYPE_U64: dType = 2; break;
      case TYPE_F32: dType = 3; break;
      case TYPE_B128: dType = 4; break;
      case TYPE_S64: dType = 5; break;
      default: assert(!"unexpected dType"); dType = 0; break;
      }
      if (insn->subOp == NV50_IR_SUBOP_ATOM_EXCH)
         subOp = 8;
      else
         subOp = insn->subOp;

      emitInsn (0xed000000);
   }

   emitField(0x34, 4, subOp);
   emitField(0x31, 3, dType);
   emitField(0x30, 1, insn->src(0).getIndirect(0)->getSize() == 8);
   emitGPR  (0x14, insn->src(1));
   emitADDR (0x08, 0x1c, 20, 0, insn->src(0));
   emitGPR  (0x00, insn->def(0));
}

void
CodeEmitterGM107::emitATOMS()
{
   unsigned dType, subOp;

   if (insn->subOp == NV50_IR_SUBOP_ATOM_CAS) {
      switch (insn->dType) {
      case TYPE_U32: dType = 0; break;
      case TYPE_U64: dType = 1; break;
      default: assert(!"unexpected dType"); dType = 0; break;
      }
      subOp = 4;

      emitInsn (0xee000000);
      emitField(0x34, 1, dType);
   } else {
      switch (insn->dType) {
      case TYPE_U32: dType = 0; break;
      case TYPE_S32: dType = 1; break;
      case TYPE_U64: dType = 2; break;
      case TYPE_S64: dType = 3; break;
      default: assert(!"unexpected dType"); dType = 0; break;
      }

      if (insn->subOp == NV50_IR_SUBOP_ATOM_EXCH)
         subOp = 8;
      else
         subOp = insn->subOp;

      emitInsn (0xec000000);
      emitField(0x1c, 3, dType);
   }

   emitField(0x34, 4, subOp);
   emitGPR  (0x14, insn->src(1));
   emitADDR (0x08, 0x1e, 22, 2, insn->src(0));
   emitGPR  (0x00, insn->def(0));
}

void
CodeEmitterGM107::emitRED()
{
   unsigned dType;

   switch (insn->dType) {
   case TYPE_U32: dType = 0; break;
   case TYPE_S32: dType = 1; break;
   case TYPE_U64: dType = 2; break;
   case TYPE_F32: dType = 3; break;
   case TYPE_B128: dType = 4; break;
   case TYPE_S64: dType = 5; break;
   default: assert(!"unexpected dType"); dType = 0; break;
   }

   emitInsn (0xebf80000);
   emitField(0x30, 1, insn->src(0).getIndirect(0)->getSize() == 8);
   emitField(0x17, 3, insn->subOp);
   emitField(0x14, 3, dType);
   emitADDR (0x08, 0x1c, 20, 0, insn->src(0));
   emitGPR  (0x00, insn->src(1));
}

void
CodeEmitterGM107::emitCCTL()
{
   unsigned width;
   if (insn->src(0).getFile() == FILE_MEMORY_GLOBAL) {
      emitInsn(0xef600000);
      width = 30;
   } else {
      emitInsn(0xef800000);
      width = 22;
   }
   emitField(0x34, 1, insn->src(0).getIndirect(0)->getSize() == 8);
   emitADDR (0x08, 0x16, width, 2, insn->src(0));
   emitField(0x00, 4, insn->subOp);
}

/*******************************************************************************
 * surface
 ******************************************************************************/

void
CodeEmitterGM107::emitPIXLD()
{
   emitInsn (0xefe80000);
   emitPRED (0x2d);
   emitField(0x1f, 3, insn->subOp);
   emitGPR  (0x08, insn->src(0));
   emitGPR  (0x00, insn->def(0));
}

/*******************************************************************************
 * texture
 ******************************************************************************/

void
CodeEmitterGM107::emitTEXs(int pos)
{
   int src1 = insn->predSrc == 1 ? 2 : 1;
   if (insn->srcExists(src1))
      emitGPR(pos, insn->src(src1));
   else
      emitGPR(pos);
}

static uint8_t
getTEXSMask(uint8_t mask)
{
   switch (mask) {
   case 0x1: return 0x0;
   case 0x2: return 0x1;
   case 0x3: return 0x4;
   case 0x4: return 0x2;
   case 0x7: return 0x0;
   case 0x8: return 0x3;
   case 0x9: return 0x5;
   case 0xa: return 0x6;
   case 0xb: return 0x1;
   case 0xc: return 0x7;
   case 0xd: return 0x2;
   case 0xe: return 0x3;
   case 0xf: return 0x4;
   default:
      assert(!"invalid mask");
      return 0;
   }
}

static uint8_t
getTEXSTarget(const TexInstruction *tex)
{
   assert(tex->op == OP_TEX || tex->op == OP_TXL);

   switch (tex->tex.target.getEnum()) {
   case TEX_TARGET_1D:
      assert(tex->tex.levelZero);
      return 0x0;
   case TEX_TARGET_2D:
   case TEX_TARGET_RECT:
      if (tex->tex.levelZero)
         return 0x2;
      if (tex->op == OP_TXL)
         return 0x3;
      return 0x1;
   case TEX_TARGET_2D_SHADOW:
   case TEX_TARGET_RECT_SHADOW:
      if (tex->tex.levelZero)
         return 0x6;
      if (tex->op == OP_TXL)
         return 0x5;
      return 0x4;
   case TEX_TARGET_2D_ARRAY:
      if (tex->tex.levelZero)
         return 0x8;
      return 0x7;
   case TEX_TARGET_2D_ARRAY_SHADOW:
      assert(tex->tex.levelZero);
      return 0x9;
   case TEX_TARGET_3D:
      if (tex->tex.levelZero)
         return 0xb;
      assert(tex->op != OP_TXL);
      return 0xa;
   case TEX_TARGET_CUBE:
      assert(!tex->tex.levelZero);
      if (tex->op == OP_TXL)
         return 0xd;
      return 0xc;
   default:
      assert(false);
      return 0x0;
   }
}

static uint8_t
getTLDSTarget(const TexInstruction *tex)
{
   switch (tex->tex.target.getEnum()) {
   case TEX_TARGET_1D:
      if (tex->tex.levelZero)
         return 0x0;
      return 0x1;
   case TEX_TARGET_2D:
   case TEX_TARGET_RECT:
      if (tex->tex.levelZero)
         return tex->tex.useOffsets ? 0x4 : 0x2;
      return tex->tex.useOffsets ? 0xc : 0x5;
   case TEX_TARGET_2D_MS:
      assert(tex->tex.levelZero);
      return 0x6;
   case TEX_TARGET_3D:
      assert(tex->tex.levelZero);
      return 0x7;
   case TEX_TARGET_2D_ARRAY:
      assert(tex->tex.levelZero);
      return 0x8;

   default:
      assert(false);
      return 0x0;
   }
}

void
CodeEmitterGM107::emitTEX()
{
   const TexInstruction *insn = this->insn->asTex();
   int lodm = 0;

   if (!insn->tex.levelZero) {
      switch (insn->op) {
      case OP_TEX: lodm = 0; break;
      case OP_TXB: lodm = 2; break;
      case OP_TXL: lodm = 3; break;
      default:
         assert(!"invalid tex op");
         break;
      }
   } else {
      lodm = 1;
   }

   if (insn->tex.rIndirectSrc >= 0) {
      emitInsn (0xdeb80000);
      emitField(0x25, 2, lodm);
      emitField(0x24, 1, insn->tex.useOffsets == 1);
   } else {
      emitInsn (0xc0380000);
      emitField(0x37, 2, lodm);
      emitField(0x36, 1, insn->tex.useOffsets == 1);
      emitField(0x24, 13, insn->tex.r);
   }

   emitField(0x32, 1, insn->tex.target.isShadow());
   emitField(0x31, 1, insn->tex.liveOnly);
   emitField(0x23, 1, insn->tex.derivAll);
   emitField(0x1f, 4, insn->tex.mask);
   emitField(0x1d, 2, insn->tex.target.isCube() ? 3 :
                      insn->tex.target.getDim() - 1);
   emitField(0x1c, 1, insn->tex.target.isArray());
   emitTEXs (0x14);
   emitGPR  (0x08, insn->src(0));
   emitGPR  (0x00, insn->def(0));
}

void
CodeEmitterGM107::emitTEXS()
{
   const TexInstruction *insn = this->insn->asTex();
   assert(!insn->tex.derivAll);

   switch (insn->op) {
   case OP_TEX:
   case OP_TXL:
      emitInsn (0xd8000000);
      emitField(0x35, 4, getTEXSTarget(insn));
      emitField(0x32, 3, getTEXSMask(insn->tex.mask));
      break;
   case OP_TXF:
      emitInsn (0xda000000);
      emitField(0x35, 4, getTLDSTarget(insn));
      emitField(0x32, 3, getTEXSMask(insn->tex.mask));
      break;
   case OP_TXG:
      assert(insn->tex.useOffsets != 4);
      emitInsn (0xdf000000);
      emitField(0x34, 2, insn->tex.gatherComp);
      emitField(0x33, 1, insn->tex.useOffsets == 1);
      emitField(0x32, 1, insn->tex.target.isShadow());
      break;
   default:
      unreachable("unknown op in emitTEXS()");
      break;
   }

   emitField(0x31, 1, insn->tex.liveOnly);
   emitField(0x24, 13, insn->tex.r);
   if (insn->defExists(1))
      emitGPR(0x1c, insn->def(1));
   else
      emitGPR(0x1c);
   if (insn->srcExists(1))
      emitGPR(0x14, insn->getSrc(1));
   else
      emitGPR(0x14);
   emitGPR  (0x08, insn->src(0));
   emitGPR  (0x00, insn->def(0));
}

void
CodeEmitterGM107::emitTLD()
{
   const TexInstruction *insn = this->insn->asTex();

   if (insn->tex.rIndirectSrc >= 0) {
      emitInsn (0xdd380000);
   } else {
      emitInsn (0xdc380000);
      emitField(0x24, 13, insn->tex.r);
   }

   emitField(0x37, 1, insn->tex.levelZero == 0);
   emitField(0x32, 1, insn->tex.target.isMS());
   emitField(0x31, 1, insn->tex.liveOnly);
   emitField(0x23, 1, insn->tex.useOffsets == 1);
   emitField(0x1f, 4, insn->tex.mask);
   emitField(0x1d, 2, insn->tex.target.isCube() ? 3 :
                      insn->tex.target.getDim() - 1);
   emitField(0x1c, 1, insn->tex.target.isArray());
   emitTEXs (0x14);
   emitGPR  (0x08, insn->src(0));
   emitGPR  (0x00, insn->def(0));
}

void
CodeEmitterGM107::emitTLD4()
{
   const TexInstruction *insn = this->insn->asTex();

   if (insn->tex.rIndirectSrc >= 0) {
      emitInsn (0xdef80000);
      emitField(0x26, 2, insn->tex.gatherComp);
      emitField(0x25, 2, insn->tex.useOffsets == 4);
      emitField(0x24, 2, insn->tex.useOffsets == 1);
   } else {
      emitInsn (0xc8380000);
      emitField(0x38, 2, insn->tex.gatherComp);
      emitField(0x37, 2, insn->tex.useOffsets == 4);
      emitField(0x36, 2, insn->tex.useOffsets == 1);
      emitField(0x24, 13, insn->tex.r);
   }

   emitField(0x32, 1, insn->tex.target.isShadow());
   emitField(0x31, 1, insn->tex.liveOnly);
   emitField(0x23, 1, insn->tex.derivAll);
   emitField(0x1f, 4, insn->tex.mask);
   emitField(0x1d, 2, insn->tex.target.isCube() ? 3 :
                      insn->tex.target.getDim() - 1);
   emitField(0x1c, 1, insn->tex.target.isArray());
   emitTEXs (0x14);
   emitGPR  (0x08, insn->src(0));
   emitGPR  (0x00, insn->def(0));
}

void
CodeEmitterGM107::emitTXD()
{
   const TexInstruction *insn = this->insn->asTex();

   if (insn->tex.rIndirectSrc >= 0) {
      emitInsn (0xde780000);
   } else {
      emitInsn (0xde380000);
      emitField(0x24, 13, insn->tex.r);
   }

   emitField(0x31, 1, insn->tex.liveOnly);
   emitField(0x23, 1, insn->tex.useOffsets == 1);
   emitField(0x1f, 4, insn->tex.mask);
   emitField(0x1d, 2, insn->tex.target.isCube() ? 3 :
                      insn->tex.target.getDim() - 1);
   emitField(0x1c, 1, insn->tex.target.isArray());
   emitTEXs (0x14);
   emitGPR  (0x08, insn->src(0));
   emitGPR  (0x00, insn->def(0));
}

void
CodeEmitterGM107::emitTMML()
{
   const TexInstruction *insn = this->insn->asTex();

   if (insn->tex.rIndirectSrc >= 0) {
      emitInsn (0xdf600000);
   } else {
      emitInsn (0xdf580000);
      emitField(0x24, 13, insn->tex.r);
   }

   emitField(0x31, 1, insn->tex.liveOnly);
   emitField(0x23, 1, insn->tex.derivAll);
   emitField(0x1f, 4, insn->tex.mask);
   emitField(0x1d, 2, insn->tex.target.isCube() ? 3 :
                      insn->tex.target.getDim() - 1);
   emitField(0x1c, 1, insn->tex.target.isArray());
   emitTEXs (0x14);
   emitGPR  (0x08, insn->src(0));
   emitGPR  (0x00, insn->def(0));
}

void
CodeEmitterGM107::emitTXQ()
{
   const TexInstruction *insn = this->insn->asTex();
   int type = 0;

   switch (insn->tex.query) {
   case TXQ_DIMS           : type = 0x01; break;
   case TXQ_TYPE           : type = 0x02; break;
   case TXQ_SAMPLE_POSITION: type = 0x05; break;
   case TXQ_FILTER         : type = 0x10; break;
   case TXQ_LOD            : type = 0x12; break;
   case TXQ_WRAP           : type = 0x14; break;
   case TXQ_BORDER_COLOUR  : type = 0x16; break;
   default:
      assert(!"invalid txq query");
      break;
   }

   if (insn->tex.rIndirectSrc >= 0) {
      emitInsn (0xdf500000);
   } else {
      emitInsn (0xdf480000);
      emitField(0x24, 13, insn->tex.r);
   }

   emitField(0x31, 1, insn->tex.liveOnly);
   emitField(0x1f, 4, insn->tex.mask);
   emitField(0x16, 6, type);
   emitGPR  (0x08, insn->src(0));
   emitGPR  (0x00, insn->def(0));
}

void
CodeEmitterGM107::emitDEPBAR()
{
   emitInsn (0xf0f00000);
   emitField(0x1d, 1, 1); /* le */
   emitField(0x1a, 3, 5);
   emitField(0x14, 6, insn->subOp);
   emitField(0x00, 6, insn->subOp);
}

/*******************************************************************************
 * misc
 ******************************************************************************/

void
CodeEmitterGM107::emitNOP()
{
   emitInsn(0x50b00000);
}

void
CodeEmitterGM107::emitKIL()
{
   emitInsn (0xe3300000);
   emitCond5(0x00, CC_TR);
}

void
CodeEmitterGM107::emitOUT()
{
   const int cut  = insn->op == OP_RESTART || insn->subOp;
   const int emit = insn->op == OP_EMIT;

   switch (insn->src(1).getFile()) {
   case FILE_GPR:
      emitInsn(0xfbe00000);
      emitGPR (0x14, insn->src(1));
      break;
   case FILE_IMMEDIATE:
      emitInsn(0xf6e00000);
      emitIMMD(0x14, 19, insn->src(1));
      break;
   case FILE_MEMORY_CONST:
      emitInsn(0xebe00000);
      emitCBUF(0x22, -1, 0x14, 16, 2, insn->src(1));
      break;
   default:
      assert(!"bad src1 file");
      break;
   }

   emitField(0x27, 2, (cut << 1) | emit);
   emitGPR  (0x08, insn->src(0));
   emitGPR  (0x00, insn->def(0));
}

void
CodeEmitterGM107::emitBAR()
{
   uint8_t subop;

   emitInsn (0xf0a80000);

   switch (insn->subOp) {
   case NV50_IR_SUBOP_BAR_RED_POPC: subop = 0x02; break;
   case NV50_IR_SUBOP_BAR_RED_AND:  subop = 0x0a; break;
   case NV50_IR_SUBOP_BAR_RED_OR:   subop = 0x12; break;
   case NV50_IR_SUBOP_BAR_ARRIVE:   subop = 0x81; break;
   default:
      subop = 0x80;
      assert(insn->subOp == NV50_IR_SUBOP_BAR_SYNC);
      break;
   }

   emitField(0x20, 8, subop);

   // barrier id
   if (insn->src(0).getFile() == FILE_GPR) {
      emitGPR(0x08, insn->src(0));
   } else {
      ImmediateValue *imm = insn->getSrc(0)->asImm();
      assert(imm);
      emitField(0x08, 8, imm->reg.data.u32);
      emitField(0x2b, 1, 1);
   }

   // thread count
   if (insn->src(1).getFile() == FILE_GPR) {
      emitGPR(0x14, insn->src(1));
   } else {
      ImmediateValue *imm = insn->getSrc(0)->asImm();
      assert(imm);
      emitField(0x14, 12, imm->reg.data.u32);
      emitField(0x2c, 1, 1);
   }

   if (insn->srcExists(2) && (insn->predSrc != 2)) {
      emitPRED (0x27, insn->src(2));
      emitField(0x2a, 1, insn->src(2).mod == Modifier(NV50_IR_MOD_NOT));
   } else {
      emitField(0x27, 3, 7);
   }
}

void
CodeEmitterGM107::emitMEMBAR()
{
   emitInsn (0xef980000);
   emitField(0x08, 2, insn->subOp >> 2);
}

void
CodeEmitterGM107::emitVOTE()
{
   const ImmediateValue *imm;
   uint32_t u32;

   int r = -1, p = -1;
   for (int i = 0; insn->defExists(i); i++) {
      if (insn->def(i).getFile() == FILE_GPR)
         r = i;
      else if (insn->def(i).getFile() == FILE_PREDICATE)
         p = i;
   }

   emitInsn (0x50d80000);
   emitField(0x30, 2, insn->subOp);
   if (r >= 0)
      emitGPR  (0x00, insn->def(r));
   else
      emitGPR  (0x00);
   if (p >= 0)
      emitPRED (0x2d, insn->def(p));
   else
      emitPRED (0x2d);

   switch (insn->src(0).getFile()) {
   case FILE_PREDICATE:
      emitField(0x2a, 1, insn->src(0).mod == Modifier(NV50_IR_MOD_NOT));
      emitPRED (0x27, insn->src(0));
      break;
   case FILE_IMMEDIATE:
      imm = insn->getSrc(0)->asImm();
      assert(imm);
      u32 = imm->reg.data.u32;
      assert(u32 == 0 || u32 == 1);
      emitPRED(0x27);
      emitField(0x2a, 1, u32 == 0);
      break;
   default:
      assert(!"Unhandled src");
      break;
   }
}

void
CodeEmitterGM107::emitSUTarget()
{
   const TexInstruction *insn = this->insn->asTex();
   int target = 0;

   assert(insn->op >= OP_SULDB && insn->op <= OP_SUREDP);

   if (insn->tex.target == TEX_TARGET_BUFFER) {
      target = 2;
   } else if (insn->tex.target == TEX_TARGET_1D_ARRAY) {
      target = 4;
   } else if (insn->tex.target == TEX_TARGET_2D ||
              insn->tex.target == TEX_TARGET_RECT) {
      target = 6;
   } else if (insn->tex.target == TEX_TARGET_2D_ARRAY ||
              insn->tex.target == TEX_TARGET_CUBE ||
              insn->tex.target == TEX_TARGET_CUBE_ARRAY) {
      target = 8;
   } else if (insn->tex.target == TEX_TARGET_3D) {
      target = 10;
   } else {
      assert(insn->tex.target == TEX_TARGET_1D);
   }
   emitField(0x20, 4, target);
}

void
CodeEmitterGM107::emitSUHandle(const int s)
{
   const TexInstruction *insn = this->insn->asTex();

   assert(insn->op >= OP_SULDB && insn->op <= OP_SUREDP);

   if (insn->src(s).getFile() == FILE_GPR) {
      emitGPR(0x27, insn->src(s));
   } else {
      ImmediateValue *imm = insn->getSrc(s)->asImm();
      assert(imm);
      emitField(0x33, 1, 1);
      emitField(0x24, 13, imm->reg.data.u32);
   }
}

void
CodeEmitterGM107::emitSUSTx()
{
   const TexInstruction *insn = this->insn->asTex();

   emitInsn(0xeb200000);
   if (insn->op == OP_SUSTB)
      emitField(0x34, 1, 1);
   emitSUTarget();

   emitLDSTc(0x18);
   emitField(0x14, 4, 0xf); // rgba
   emitGPR  (0x08, insn->src(0));
   emitGPR  (0x00, insn->src(1));

   emitSUHandle(2);
}

void
CodeEmitterGM107::emitSULDx()
{
   const TexInstruction *insn = this->insn->asTex();
   int type = 0;

   emitInsn(0xeb000000);
   if (insn->op == OP_SULDB)
      emitField(0x34, 1, 1);
   emitSUTarget();

   // Ounce2NX change: SULD.P takes a channel mask where SULD.B takes a size
   // (NAK sm50.rs OpSuLd): R, RG or RGBA, by the size of the one register
   // the results were merged into (nv50_ir_ra.cpp condenseDefs). The
   // hardware fills the channels the format lacks with 0, 0, 1.
   if (insn->op == OP_SULDP) {
      const int size = insn->getDef(0)->reg.size;
      emitLDSTc(0x18);
      emitField(0x14, 4, size > 8 ? 0xf : size > 4 ? 0x3 : 0x1);
      emitGPR  (0x00, insn->def(0));
      emitGPR  (0x08, insn->src(0));
      emitSUHandle(1);
      return;
   }

   switch (insn->dType) {
   case TYPE_S8:   type = 1; break;
   case TYPE_U16:  type = 2; break;
   case TYPE_S16:  type = 3; break;
   case TYPE_U32:  type = 4; break;
   case TYPE_U64:  type = 5; break;
   case TYPE_B128: type = 6; break;
   default:
      assert(insn->dType == TYPE_U8);
      break;
   }
   emitLDSTc(0x18);
   emitField(0x14, 3, type);
   emitGPR  (0x00, insn->def(0));
   emitGPR  (0x08, insn->src(0));

   emitSUHandle(1);
}

void
CodeEmitterGM107::emitSUREDx()
{
   const TexInstruction *insn = this->insn->asTex();
   const bool cas = insn->subOp == NV50_IR_SUBOP_ATOM_CAS;
   const bool typed = insn->op == OP_SUREDB;
   const bool bound = insn->src(2).getFile() != FILE_GPR;
   uint8_t type = 0, subOp;

   // destination type
   switch (insn->dType) {
   case TYPE_S32: type = 1; break;
   case TYPE_U64: type = 2; break;
   case TYPE_F32: type = 3; break;
   case TYPE_S64: type = 5; break;
   default:
      assert(insn->dType == TYPE_U32);
      break;
   }

   // atomic operation
   if (cas) {
      subOp = 0;
   } else if (insn->subOp == NV50_IR_SUBOP_ATOM_EXCH) {
      subOp = 8;
   } else {
      subOp = insn->subOp;
   }

   // Ounce2NX change: the typed form (SUATOM.D, OP_SUREDB) with a bound
   // handle has an encoding of its own: 0xea0 (0xea8 for CAS), the type in
   // 51..53 and the handle in 36..48 (nvdisasm SM53). Mesa only had the
   // form for a handle in a register (0xea7 / 0xead, the type in 36..38, the
   // register in 39..46), which nouveau always uses. With a bound handle,
   // as deko3d gives every image, it set bit 51 there and put the type into
   // the handle, a word nvdisasm rejects: no typed image atomic took effect
   // on the console (Unreal's light grid lists stayed empty). The formatted
   // form (SUATOM.P, 0xea6 / 0xeac) takes either handle, bit 51 set for a
   // bound one, and has no type field.
   if (typed && bound) {
      const ImmediateValue *imm = insn->getSrc(2)->asImm();
      assert(imm);
      emitInsn(cas ? 0xea800000 : 0xea000000);
      emitSUTarget();
      emitField(0x33, 3, type);
      emitField(0x1d, 4, subOp);
      emitGPR  (0x14, insn->src(1));
      emitGPR  (0x08, insn->src(0));
      emitGPR  (0x00, insn->def(0));
      emitField(0x24, 13, imm->reg.data.u32);
      return;
   }

   emitInsn(cas ? 0xeac00000 : 0xea600000);
   if (typed)
      emitField(0x34, 1, 1);
   emitSUTarget();
   if (typed)
      emitField(0x24, 3, type);
   emitField(0x1d, 4, subOp);
   emitGPR  (0x14, insn->src(1));
   emitGPR  (0x08, insn->src(0));
   emitGPR  (0x00, insn->def(0));

   emitSUHandle(2);
}

/*******************************************************************************
 * assembler front-end
 ******************************************************************************/

bool
CodeEmitterGM107::emitInstruction(Instruction *i)
{
   const unsigned int size = (writeIssueDelays && !(codeSize & 0x1f)) ? 16 : 8;
   bool ret = true;

   insn = i;

   if (insn->encSize != 8) {
      ERROR("skipping undecodable instruction: "); insn->print();
      return false;
   } else
   if (codeSize + size > codeSizeLimit) {
      ERROR("code emitter output buffer too small\n");
      return false;
   }

   if (writeIssueDelays) {
      int n = ((codeSize & 0x1f) / 8) - 1;
      if (n < 0) {
         data = code;
         data[0] = 0x00000000;
         data[1] = 0x00000000;
         code += 2;
         codeSize += 8;
         n++;
      }

      emitField(data, n * 21, 21, insn->sched);
   }

   switch (insn->op) {
   case OP_EXIT:
      emitEXIT();
      break;
   case OP_BRA:
      emitBRA();
      break;
   case OP_CALL:
      emitCAL();
      break;
   case OP_PRECONT:
      emitPCNT();
      break;
   case OP_CONT:
      emitCONT();
      break;
   case OP_PREBREAK:
      emitPBK();
      break;
   case OP_BREAK:
      emitBRK();
      break;
   case OP_PRERET:
      emitPRET();
      break;
   case OP_RET:
      emitRET();
      break;
   case OP_JOINAT:
      emitSSY();
      break;
   case OP_JOIN:
      emitSYNC();
      break;
   case OP_QUADON:
      emitSAM();
      break;
   case OP_QUADPOP:
      emitRAM();
      break;
   case OP_MOV:
      emitMOV();
      break;
   case OP_RDSV:
      if (targGM107->isCS2RSV(insn->getSrc(0)->reg.data.sv.sv))
         emitCS2R();
      else
         emitS2R();
      break;
   case OP_ABS:
   case OP_NEG:
   case OP_SAT:
   case OP_FLOOR:
   case OP_CEIL:
   case OP_TRUNC:
   case OP_CVT:
      if (insn->op == OP_CVT && (insn->def(0).getFile() == FILE_PREDICATE ||
                                 insn->src(0).getFile() == FILE_PREDICATE)) {
         emitMOV();
      } else if (isFloatType(insn->dType)) {
         if (isFloatType(insn->sType))
            emitF2F();
         else
            emitI2F();
      } else {
         if (isFloatType(insn->sType))
            emitF2I();
         else
            emitI2I();
      }
      break;
   case OP_SHFL:
      emitSHFL();
      break;
   case OP_ADD:
   case OP_SUB:
      if (isFloatType(insn->dType)) {
         if (insn->dType == TYPE_F64)
            emitDADD();
         else
            emitFADD();
      } else {
         emitIADD();
      }
      break;
   case OP_MUL:
      if (isFloatType(insn->dType)) {
         if (insn->dType == TYPE_F64)
            emitDMUL();
         else
            emitFMUL();
      } else {
         emitIMUL();
      }
      break;
   case OP_MAD:
   case OP_FMA:
      if (isFloatType(insn->dType)) {
         if (insn->dType == TYPE_F64)
            emitDFMA();
         else
            emitFFMA();
      } else {
         emitIMAD();
      }
      break;
   case OP_SHLADD:
      emitISCADD();
      break;
   case OP_XMAD:
      emitXMAD();
      break;
   case OP_MIN:
   case OP_MAX:
      if (isFloatType(insn->dType)) {
         if (insn->dType == TYPE_F64)
            emitDMNMX();
         else
            emitFMNMX();
      } else {
         emitIMNMX();
      }
      break;
   case OP_SHL:
      if (typeSizeof(insn->sType) == 8)
         emitSHF();
      else
         emitSHL();
      break;
   case OP_SHR:
      if (typeSizeof(insn->sType) == 8)
         emitSHF();
      else
         emitSHR();
      break;
   case OP_POPCNT:
      emitPOPC();
      break;
   case OP_INSBF:
      emitBFI();
      break;
   case OP_EXTBF:
      emitBFE();
      break;
   case OP_BFIND:
      emitFLO();
      break;
   case OP_SLCT:
      if (isFloatType(insn->dType))
         emitFCMP();
      else
         emitICMP();
      break;
   case OP_SET:
   case OP_SET_AND:
   case OP_SET_OR:
   case OP_SET_XOR:
      if (insn->def(0).getFile() != FILE_PREDICATE) {
         if (isFloatType(insn->sType))
            if (insn->sType == TYPE_F64)
               emitDSET();
            else
               emitFSET();
         else
            emitISET();
      } else {
         if (isFloatType(insn->sType))
            if (insn->sType == TYPE_F64)
               emitDSETP();
            else
               emitFSETP();
         else
            emitISETP();
      }
      break;
   case OP_SELP:
      emitSEL();
      break;
   case OP_PRESIN:
   case OP_PREEX2:
      emitRRO();
      break;
   case OP_COS:
   case OP_SIN:
   case OP_EX2:
   case OP_LG2:
   case OP_RCP:
   case OP_RSQ:
   case OP_SQRT:
      emitMUFU();
      break;
   case OP_AND:
   case OP_OR:
   case OP_XOR:
      emitLOP();
      break;
   case OP_NOT:
      emitNOT();
      break;
   case OP_LOAD:
      switch (insn->src(0).getFile()) {
      case FILE_MEMORY_CONST : emitLDC(); break;
      case FILE_MEMORY_LOCAL : emitLDL(); break;
      case FILE_MEMORY_SHARED: emitLDS(); break;
      case FILE_MEMORY_GLOBAL: emitLDG(); break; // fincs-edit
      default:
         assert(!"invalid load");
         emitNOP();
         break;
      }
      break;
   case OP_STORE:
      switch (insn->src(0).getFile()) {
      case FILE_MEMORY_LOCAL : emitSTL(); break;
      case FILE_MEMORY_SHARED: emitSTS(); break;
      case FILE_MEMORY_GLOBAL: emitSTG(); break; // fincs-edit
      default:
         assert(!"invalid store");
         emitNOP();
         break;
      }
      break;
   case OP_ATOM:
      if (insn->src(0).getFile() == FILE_MEMORY_SHARED)
         emitATOMS();
      else
         if (!insn->defExists(0) && insn->subOp < NV50_IR_SUBOP_ATOM_CAS)
            emitRED();
         else
            emitATOM();
      break;
   case OP_CCTL:
      emitCCTL();
      break;
   case OP_VFETCH:
      emitALD();
      break;
   case OP_EXPORT:
      emitAST();
      break;
   case OP_PFETCH:
      emitISBERD();
      break;
   case OP_AFETCH:
      emitAL2P();
      break;
   case OP_LINTERP:
   case OP_PINTERP:
      emitIPA();
      break;
   case OP_PIXLD:
      emitPIXLD();
      break;
   case OP_TEX:
   case OP_TXL:
      if (insn->asTex()->tex.scalar)
         emitTEXS();
      else
         emitTEX();
      break;
   case OP_TXB:
      emitTEX();
      break;
   case OP_TXF:
      if (insn->asTex()->tex.scalar)
         emitTEXS();
      else
         emitTLD();
      break;
   case OP_TXG:
      if (insn->asTex()->tex.scalar)
         emitTEXS();
      else
         emitTLD4();
      break;
   case OP_TXD:
      emitTXD();
      break;
   case OP_TXQ:
      emitTXQ();
      break;
   case OP_TXLQ:
      emitTMML();
      break;
   case OP_TEXBAR:
      emitDEPBAR();
      break;
   case OP_QUADOP:
      emitFSWZADD();
      break;
   case OP_NOP:
      emitNOP();
      break;
   case OP_DISCARD:
      emitKIL();
      break;
   case OP_EMIT:
   case OP_RESTART:
      emitOUT();
      break;
   case OP_BAR:
      emitBAR();
      break;
   case OP_MEMBAR:
      emitMEMBAR();
      break;
   case OP_VOTE:
      emitVOTE();
      break;
   case OP_SUSTB:
   case OP_SUSTP:
      emitSUSTx();
      break;
   case OP_SULDB:
   case OP_SULDP:
      emitSULDx();
      break;
   case OP_SUREDB:
   case OP_SUREDP:
      emitSUREDx();
      break;
   default:
      assert(!"invalid opcode");
      emitNOP();
      ret = false;
      break;
   }

   if (insn->join) {
      /*XXX*/
   }

   code += 2;
   codeSize += 8;
   return ret;
}

uint32_t
CodeEmitterGM107::getMinEncodingSize(const Instruction *i) const
{
   return 8;
}

/*******************************************************************************
 * sched data calculator
 ******************************************************************************/

// P3R change (fill): UAM_FILL=0 leaves the order and the pauses of the instructions as they were.
static bool
filling()
{
   const char *env = getenv("UAM_FILL");
   return !env || atoi(env) != 0;
}

// Whoever has no fixed latency himself reads his registers late: two clocks behind a writer of six are enough. Read out of what NVIDIA's own compiler (ptxas, sm_53) does
// for TEX, TEXS, TLD4, TXD, MUFU, F2F, F2I, I2F, FLO, POPC, LDG, STG, SULD and SUST in some 80,000 instructions; TLDS three, LDS, STS and SHFL four; for the ones it has no word
// for (IPA, ALD, AST, LDC by a register, I2I) nothing is known: six, as everybody else. The answer: how many clocks behind such a writer.
static int
readsLate(const TargetGM107 *targ, const Instruction *insn)
{
   if (insn->dType == TYPE_F64 || insn->sType == TYPE_F64)
      return 6;
   switch (insn->op) {
   case OP_RCP:
   case OP_RSQ:
   case OP_LG2:
   case OP_SIN:
   case OP_COS:
   case OP_EX2:
   case OP_SQRT:
   case OP_BFIND:
   case OP_POPCNT:
      return 2;
   case OP_CVT:
   case OP_FLOOR:
   case OP_CEIL:
   case OP_TRUNC:
      return targ->isBarrierRequired(insn) && (isFloatType(insn->dType) || isFloatType(insn->sType)) ? 2 : 6;
   case OP_LOAD:
   case OP_STORE:
      return insn->src(0).getFile() == FILE_MEMORY_GLOBAL ? 2 : 6;
   case OP_TXF:
      return 3;
   case OP_TEX:
   case OP_TXB:
   case OP_TXL:
   case OP_TXQ:
   case OP_TXD:
   case OP_TXG:
   case OP_TXLQ:
   case OP_SULDB:
   case OP_SULDP:
   case OP_SUSTB:
   case OP_SUSTP:
      return 2;
   default:
      return 6;
   }
}

// It puts an address on the stack for a jump to come and is none itself (SSY, PBK, PCNT, PRET).
static bool
pushes(const Instruction *insn)
{
   return insn->op == OP_JOINAT || insn->op == OP_PREBREAK || insn->op == OP_PRECONT || insn->op == OP_PRERET;
}

class SchedDataCalculatorGM107 : public Pass
{
public:
   SchedDataCalculatorGM107(const TargetGM107 *targ) : lastDualIssued(false), targ(targ), whole(false), fill(filling()) {}

private:
   struct RegScores
   {
      struct ScoreData {
         int r[256];
         int p[8];
         int c;
      } rd, wr;
      int base;

      void rebase(const int base)
      {
         const int delta = this->base - base;
         if (!delta)
            return;
         this->base = 0;

         for (int i = 0; i < 256; ++i) {
            rd.r[i] += delta;
            wr.r[i] += delta;
         }
         for (int i = 0; i < 8; ++i) {
            rd.p[i] += delta;
            wr.p[i] += delta;
         }
         rd.c += delta;
         wr.c += delta;
      }
      void wipe()
      {
         memset(&rd, 0, sizeof(rd));
         memset(&wr, 0, sizeof(wr));
      }
      int getLatest(const ScoreData& d) const
      {
         int max = 0;
         for (int i = 0; i < 256; ++i)
            if (d.r[i] > max)
               max = d.r[i];
         for (int i = 0; i < 8; ++i)
            if (d.p[i] > max)
               max = d.p[i];
         if (d.c > max)
            max = d.c;
         return max;
      }
      inline int getLatestRd() const
      {
         return getLatest(rd);
      }
      inline int getLatestWr() const
      {
         return getLatest(wr);
      }
      inline int getLatest() const
      {
         return MAX2(getLatestRd(), getLatestWr());
      }
      void setMax(const RegScores *that)
      {
         for (int i = 0; i < 256; ++i) {
            rd.r[i] = MAX2(rd.r[i], that->rd.r[i]);
            wr.r[i] = MAX2(wr.r[i], that->wr.r[i]);
         }
         for (int i = 0; i < 8; ++i) {
            rd.p[i] = MAX2(rd.p[i], that->rd.p[i]);
            wr.p[i] = MAX2(wr.p[i], that->wr.p[i]);
         }
         rd.c = MAX2(rd.c, that->rd.c);
         wr.c = MAX2(wr.c, that->wr.c);
      }
      void print(int cycle)
      {
         for (int i = 0; i < 256; ++i) {
            if (rd.r[i] > cycle)
               INFO("rd $r%i @ %i\n", i, rd.r[i]);
            if (wr.r[i] > cycle)
               INFO("wr $r%i @ %i\n", i, wr.r[i]);
         }
         for (int i = 0; i < 8; ++i) {
            if (rd.p[i] > cycle)
               INFO("rd $p%i @ %i\n", i, rd.p[i]);
            if (wr.p[i] > cycle)
               INFO("wr $p%i @ %i\n", i, wr.p[i]);
         }
         if (rd.c > cycle)
            INFO("rd $c @ %i\n", rd.c);
         if (wr.c > cycle)
            INFO("wr $c @ %i\n", wr.c);
      }
   };

   RegScores *score; // for current BB
   std::vector<RegScores> scoreBoards;
   bool lastDualIssued;

   const TargetGM107 *targ;
   bool visit(Function *);
   bool visit(BasicBlock *);

   void commitInsn(const Instruction *, int);
   int calcDelay(const Instruction *, int) const;
   void setDelay(Instruction *, int, const Instruction *);
   void recordWr(const Value *, int, int);
   void checkRd(const Value *, int, int&, int) const;

   inline void emitYield(Instruction *);
   inline void emitStall(Instruction *, uint8_t);
   inline void emitReuse(Instruction *, uint8_t);
   inline void emitWrDepBar(Instruction *, uint8_t);
   inline void emitRdDepBar(Instruction *, uint8_t);
   inline void emitWtDepBar(Instruction *, uint8_t);

   inline int getStall(const Instruction *) const;
   inline int getWrDepBar(const Instruction *) const;
   inline int getRdDepBar(const Instruction *) const;
   inline int getWtDepBar(const Instruction *) const;

   void setReuseFlag(Instruction *);

   inline void printSchedInfo(int, const Instruction *) const;

   struct LiveBarUse {
      LiveBarUse(Instruction *insn, Instruction *usei)
         : insn(insn), usei(usei) { }
      Instruction *insn;
      Instruction *usei;
   };

   struct LiveBarDef {
      LiveBarDef(Instruction *insn, Instruction *defi)
         : insn(insn), defi(defi) { }
      Instruction *insn;
      Instruction *defi;
   };

   bool insertBarriers(BasicBlock *);

   bool doesInsnWriteTo(const Instruction *insn, const Value *val) const;
   Instruction *findFirstUse(const Instruction *) const;
   Instruction *findFirstDef(const Instruction *) const;

   bool needRdDepBar(const Instruction *) const;
   bool needWrDepBar(const Instruction *) const;

   // P3R change (waits): the barriers of a whole function, see waitsOf().
   bool whole;
   bool waitsOf(Function *);

   // P3R change (fill): the pauses as NVIDIA's own compiler sets them for this card, see readsLate().
   bool fill;
};

// P3R change (waits). The registers a barrier guards: 0 to 254 GPR, 256 to 262 predicates, 264 the flags.
struct BarRegs
{
   uint64_t w[5];
   BarRegs() { clear(); }
   void clear() { memset(w, 0, sizeof(w)); }
   void set(int i) { w[i >> 6] |= 1ull << (i & 63); }
   bool any() const { return (w[0] | w[1] | w[2] | w[3] | w[4]) != 0; }
   bool hits(const BarRegs &o) const
   {
      return ((w[0] & o.w[0]) | (w[1] & o.w[1]) | (w[2] & o.w[2]) | (w[3] & o.w[3]) | (w[4] & o.w[4])) != 0;
   }
   bool add(const BarRegs &o)
   {
      bool more = false;
      for (int i = 0; i < 5; ++i) {
         more = more || (o.w[i] & ~w[i]) != 0;
         w[i] |= o.w[i];
      }
      return more;
   }
   void take(const BarRegs &o)
   {
      for (int i = 0; i < 5; ++i)
         w[i] &= ~o.w[i];
   }
   bool same(const BarRegs &o) const { return !memcmp(w, o.w, sizeof(w)); }
   bool has(int i) const { return (w[i >> 6] >> (i & 63) & 1) != 0; }
   void add(const Value *v)
   {
      const Value *q = v->rep();
      const int id = q->reg.data.id;
      if (q->reg.file == FILE_GPR) {
         const int n = MAX2(1, (q->reg.size + 3) / 4);
         for (int i = id; id >= 0 && i < id + n; ++i)
            if (i < 255)
               set(i);
      } else
      if (q->reg.file == FILE_PREDICATE) {
         if (id >= 0 && id < 7)
            set(256 + id);
      } else
      if (q->reg.file == FILE_FLAGS) {
         set(264);
      }
   }
};

// What an instruction runs under: -1 always, 2 * predicate + 1 where it does not hold (+ 0: where it does), -2 something else.
static int
guardOf(const Instruction *insn)
{
   const Value *q = insn->predSrc >= 0 ? insn->getPredicate() : NULL;
   if (!q)
      return -1;
   q = q->rep();
   if (q->reg.file != FILE_PREDICATE || q->reg.data.id < 0 || q->reg.data.id > 6 || (insn->cc != CC_P && insn->cc != CC_NOT_P))
      return -2;
   return q->reg.data.id * 2 + (insn->cc == CC_NOT_P ? 1 : 0);
}
// No lane of the card runs both.
static bool
apart(int a, int b) { return a >= 0 && b >= 0 && (a ^ b) == 1; }

// A block that the next one in the code follows without a jump (the branches of an `if` whose instructions were given a predicate).
static bool
fallsThrough(const BasicBlock *bb, const BasicBlock *next)
{
   const Instruction *exit = bb->getExit();
   if (!exit || !exit->asFlow() || exit->op == OP_JOINAT || exit->op == OP_PREBREAK || exit->op == OP_PRECONT || exit->op == OP_PRERET || exit->op == OP_CALL || exit->op == OP_DISCARD)
      return !exit || !exit->join;
   if (exit->op == OP_BRA && exit->asFlow()->target.bb == next)
      return true;
   return exit->predSrc >= 0;
}

struct BarInsn
{
   Instruction *insn;
   int guard;
   BarRegs defs, uses, held;   // held: read at no fixed time and not written by the instruction itself
   bool wr, rd, all;           // it needs a barrier for its results, for its sources; everything has to be done before it
   int idWr, idRd, lat;
   unsigned wait;
};

struct BarState
{
   BarRegs wr[6], rd[6];
   int guard[6];               // what all that a barrier guards was asked under; -2: this and that; 99: nothing yet
   int ready[6];               // about when it is done, clocks from the block's start (only for the choice of a barrier)
   BarState() { for (int b = 0; b < 6; ++b) { ready[b] = 0; guard[b] = 99; } }
   bool busy(int b) const { return wr[b].any() || rd[b].any(); }
   void free(int b) { wr[b].clear(); rd[b].clear(); ready[b] = 0; guard[b] = 99; }
   void under(int b, int g) { guard[b] = guard[b] == 99 || guard[b] == g ? g : -2; }
   void join(const BarState &o)
   {
      for (int b = 0; b < 6; ++b) {
         if (o.busy(b))
            under(b, o.guard[b]);
         wr[b].add(o.wr[b]);
         rd[b].add(o.rd[b]);
      }
   }
   // A predicate is written anew: what was asked under it can no longer be told apart by it.
   void written(const BarRegs &defs)
   {
      for (int b = 0; b < 6; ++b)
         if (guard[b] >= 0 && guard[b] < 14 && defs.has(256 + guard[b] / 2))
            guard[b] = -2;
   }
   unsigned needed(const BarInsn &i) const
   {
      unsigned n = 0;
      for (int b = 0; b < 6; ++b)
         if ((i.all && busy(b)) || (!apart(i.guard, guard[b]) && (wr[b].hits(i.uses) || wr[b].hits(i.defs) || rd[b].hits(i.defs))))
            n |= 1u << b;
      return n;
   }
};

inline void
SchedDataCalculatorGM107::emitStall(Instruction *insn, uint8_t cnt)
{
   assert(cnt < 16);
   insn->sched |= cnt;
}

inline void
SchedDataCalculatorGM107::emitYield(Instruction *insn)
{
   insn->sched |= 1 << 4;
}

inline void
SchedDataCalculatorGM107::emitWrDepBar(Instruction *insn, uint8_t id)
{
   assert(id < 6);
   if ((insn->sched & 0xe0) == 0xe0)
      insn->sched ^= 0xe0;
   insn->sched |= id << 5;
}

inline void
SchedDataCalculatorGM107::emitRdDepBar(Instruction *insn, uint8_t id)
{
   assert(id < 6);
   if ((insn->sched & 0x700) == 0x700)
      insn->sched ^= 0x700;
   insn->sched |= id << 8;
}

inline void
SchedDataCalculatorGM107::emitWtDepBar(Instruction *insn, uint8_t id)
{
   assert(id < 6);
   insn->sched |= 1 << (11 + id);
}

inline void
SchedDataCalculatorGM107::emitReuse(Instruction *insn, uint8_t id)
{
   assert(id < 4);
   insn->sched |= 1 << (17 + id);
}

inline void
SchedDataCalculatorGM107::printSchedInfo(int cycle,
                                         const Instruction *insn) const
{
   uint8_t st, yl, wr, rd, wt, ru;

   st = (insn->sched & 0x00000f) >> 0;
   yl = (insn->sched & 0x000010) >> 4;
   wr = (insn->sched & 0x0000e0) >> 5;
   rd = (insn->sched & 0x000700) >> 8;
   wt = (insn->sched & 0x01f800) >> 11;
   ru = (insn->sched & 0x1e0000) >> 17;

   INFO("cycle %i, (st 0x%x, yl 0x%x, wr 0x%x, rd 0x%x, wt 0x%x, ru 0x%x)\n",
        cycle, st, yl, wr, rd, wt, ru);
}

inline int
SchedDataCalculatorGM107::getStall(const Instruction *insn) const
{
   // P3R change (fill): 12 to 15 without the hint to yield (bit 4 is 1 then) are six clocks.
   return (insn->sched & 0xf) >= 12 && (insn->sched & 0x10) ? 6 : insn->sched & 0xf;
}

inline int
SchedDataCalculatorGM107::getWrDepBar(const Instruction *insn) const
{
   return (insn->sched & 0x0000e0) >> 5;
}

inline int
SchedDataCalculatorGM107::getRdDepBar(const Instruction *insn) const
{
   return (insn->sched & 0x000700) >> 8;
}

inline int
SchedDataCalculatorGM107::getWtDepBar(const Instruction *insn) const
{
   return (insn->sched & 0x01f800) >> 11;
}

// P3R change (keep): in which of its three places the card reads source s of an instruction, or -1 where that is not known. The number of a source in this list is not the place:
// the only one of a MOV and of a NOT is read in the second, the second one of FADD in the third, the third one of ISCADD in the second. NVIDIA's own disassembler says so for every
// instruction (tools/check/keep_check.py asks it). The mark used to go to the source's number: to a place with nothing in it, and whoever read there next was given what lay there before.
// It never showed as long as every instruction told the card to go on with another group of pixels, for that empties what it keeps.
static int
placeRead(const Instruction *insn, int s)
{
   const bool f32 = insn->dType == TYPE_F32, four = typeSizeof(insn->dType) == 4, from4 = typeSizeof(insn->sType) == 4;
   if (insn->src(s).getFile() != FILE_GPR || insn->getSrc(s)->reg.size != 4 || insn->src(s).rep()->reg.data.id == 255)
      return -1;
   switch (insn->op) {
   case OP_MOV:
      return s == 0 && insn->def(0).getFile() == FILE_GPR ? 1 : -1;
   case OP_NOT:
      return s == 0 ? 1 : -1;
   case OP_ADD:
   case OP_SUB:
      if (s > 1 || !four)
         return -1;
      return s == 0 ? 0 : f32 ? 2 : isFloatType(insn->dType) ? -1 : 1;
   case OP_MUL:
      return f32 && s < 2 ? s : -1;
   case OP_MAD:
   case OP_FMA:
      return f32 && s < 3 ? s : -1;
   case OP_XMAD:
      return s < 3 ? s : -1;
   case OP_SHLADD:
      return s == 0 ? 0 : s == 2 ? 1 : -1;
   case OP_MIN:
   case OP_MAX:
      return four && s < 2 ? s : -1;
   case OP_AND:
   case OP_OR:
   case OP_XOR:
      return insn->def(0).getFile() == FILE_GPR && s < 2 ? s : -1;
   case OP_SHL:
   case OP_SHR:
   case OP_SET:
   case OP_SET_AND:
   case OP_SET_OR:
   case OP_SET_XOR:
      return from4 && s < 2 ? s : -1;
   case OP_EXTBF:
      return s == 0 ? 0 : -1;
   default:
      return -1;
   }
}

// What an instruction has just read can be kept for the one right behind it, if that reads the same register in the same place. Not over a guard: the one behind may not be done at all,
// and what was kept would lie there for whoever comes later.
void
SchedDataCalculatorGM107::setReuseFlag(Instruction *insn)
{
   const Instruction *next = insn->next;
   const Value *g = insn->getPredicate(), *h = next->getPredicate();
   BitSet defs(255, 1);

   if (!g != !h || (g && (g->rep()->reg.data.id != h->rep()->reg.data.id || insn->cc != next->cc)))
      return;
   for (int d = 0; insn->defExists(d); ++d) {
      const Value *def = insn->def(d).rep();
      if (g && def->reg.file == FILE_PREDICATE)
         return;
      if (def->reg.file != FILE_GPR)
         continue;
      for (int r = def->reg.data.id; r < def->reg.data.id + MAX2(1, (int)def->reg.size / 4) && r < 255; ++r)
         defs.set(r);
   }

   for (int s = 0; insn->srcExists(s); s++) {
      const int at = placeRead(insn, s);
      if (at < 0 || defs.test(insn->src(s).rep()->reg.data.id))
         continue;
      for (int n = 0; next->srcExists(n); n++)
         if (placeRead(next, n) == at && next->src(n).rep()->reg.data.id == insn->src(s).rep()->reg.data.id) {
            emitReuse(insn, at);
            break;
         }
   }
}

void
SchedDataCalculatorGM107::recordWr(const Value *v, int cycle, int ready)
{
   int a = v->reg.data.id, b;

   switch (v->reg.file) {
   case FILE_GPR:
      b = a + v->reg.size / 4;
      for (int r = a; r < b; ++r) {
         score->rd.r[r] = ready;
         score->wr.r[r] = ready == cycle + 6 ? cycle : ready; // P3R change (fill): for whoever reads late, his own clocks come on top
      }
      break;
   case FILE_PREDICATE:
      // To immediately use a predicate set by any instructions, the minimum
      // number of stall counts is 13.
      score->rd.p[a] = cycle + 13;
      break;
   case FILE_FLAGS:
      score->rd.c = ready;
      break;
   default:
      break;
   }
}

void
SchedDataCalculatorGM107::checkRd(const Value *v, int cycle, int &delay, int late) const
{
   int a = v->reg.data.id, b;
   int ready = cycle;

   switch (v->reg.file) {
   case FILE_GPR:
      b = a + v->reg.size / 4;
      for (int r = a; r < b; ++r)
         ready = MAX2(ready, late < 6 ? MIN2(score->wr.r[r] + late, score->rd.r[r]) : score->rd.r[r]);
      break;
   case FILE_PREDICATE:
      ready = MAX2(ready, score->rd.p[a]);
      break;
   case FILE_FLAGS:
      ready = MAX2(ready, score->rd.c);
      break;
   default:
      break;
   }
   if (cycle < ready)
      delay = MAX2(delay, ready - cycle);
}

void
SchedDataCalculatorGM107::commitInsn(const Instruction *insn, int cycle)
{
   const int ready = cycle + targ->getLatency(insn);
   // P3R change (D4a): a register result guarded by a write dependency barrier
   // is waited for by its first reader or writer (insertBarriers puts the wait
   // there; every block entry waits on all six barriers), so its readers need
   // only the barrier to be active, two cycles after the producer issues. The
   // unit's fixed latency estimate (13 to 15 for MUFU, IPA, loads, conversions)
   // turned into a stall on top of that wait. Predicates keep their 13 cycles
   // (recordWr) and condition flags the full latency.
   const int barred = getWrDepBar(insn) < 6 ? cycle + 2 : ready;

   for (int d = 0; insn->defExists(d); ++d) {
      const Value *def = insn->getDef(d);
      recordWr(def, cycle, def->reg.file == FILE_GPR ? barred : ready);
   }

#ifdef GM107_DEBUG_SCHED_DATA
   score->print(cycle);
#endif
}

#define GM107_MIN_ISSUE_DELAY 0x1
#define GM107_MAX_ISSUE_DELAY 0xf

int
SchedDataCalculatorGM107::calcDelay(const Instruction *insn, int cycle) const
{
   int delay = 0, ready = cycle;

   const int late = fill ? readsLate(targ, insn) : 6;
   for (int s = 0; insn->srcExists(s); ++s)
      checkRd(insn->getSrc(s), cycle, delay, late);
   // P3R change (fill): a jump that asks for the flags reads them as late as a predicate, and nobody's result may land before an earlier one in the same register.
   if (fill) {
      if (insn->asFlow())
         for (int s = 0; insn->srcExists(s); ++s)
            if (insn->src(s).getFile() == FILE_FLAGS && score->rd.c > cycle)
               delay = MAX2(delay, 13);
      if (!targ->isBarrierRequired(insn))
         for (int d = 0; insn->defExists(d); ++d) {
            const Value *v = insn->getDef(d);
            if (v->reg.file != FILE_GPR)
               continue;
            for (int r = v->reg.data.id; r < v->reg.data.id + (int)v->reg.size / 4 && r < 255; ++r)
               delay = MAX2(delay, score->rd.r[r] - targ->getLatency(insn) + 1 - cycle);
         }
   }

   // TODO: make use of getReadLatency()!

   return MAX2(delay, ready - cycle);
}

void
SchedDataCalculatorGM107::setDelay(Instruction *insn, int delay,
                                   const Instruction *next)
{
   const OpClass cl = targ->getOpClass(insn->op);
   const int asked = delay;
   int wr, rd;

   if (insn->op == OP_EXIT ||
       insn->op == OP_BAR ||
       insn->op == OP_MEMBAR) {
      delay = GM107_MAX_ISSUE_DELAY;
   } else
   if (insn->op == OP_QUADON ||
       insn->op == OP_QUADPOP) {
      delay = 0xd;
   } else
   if (cl == OPCLASS_FLOW || insn->join) {
      delay = 0xd;
   }

   wr = getWrDepBar(insn);
   rd = getRdDepBar(insn);

   // P3R change (fill): 13 clocks behind every jump and every SSY were nobody's need. NVIDIA's own compiler gives SSY none of its own, and a jump 13 without the hint to
   // yield, which are six clocks: its own code reads a register that was written in the same clock as the jump first thing behind it, 187 times in some 60,000 instructions, and never
   // one that would need seven (the public notes on the control words say six, too). Only what is still under way then makes it a full 13.
   if (fill && asked >= 0 && insn->op != OP_CALL && (pushes(insn) || cl == OPCLASS_FLOW || insn->join) && insn->op != OP_EXIT) {
      delay = asked;
      if (!pushes(insn)) {
         emitStall(insn, 0xd);
         if (asked <= 6)
            emitYield(insn);
         lastDualIssued = false;
         return;
      }
   }

   if (delay <= GM107_MIN_ISSUE_DELAY && (wr & rd) != 7) {
      // Barriers take one additional clock cycle to become active on top of
      // the clock consumed by the instruction producing it.
      // Ounce2NX change: the first instruction of another block waits on every
      // barrier (see visit), but its sched is set only when that block is
      // visited: this read it uninitialised, so a barrier set by a block's
      // last instruction could get a stall of 1 and the wait pass before the
      // barrier is active. Seen at 381 block entries in 127 of 217 modules a
      // game loaded (F2I, MUFU, AST, ALD, SHFL, TEXS, stores).
      if (!next || next->bb != insn->bb) {
         delay = 0x2;
      } else {
         int wt = getWtDepBar(next);
         if ((wt & (1 << wr)) | (wt & (1 << rd)))
            delay = 0x2;
      }
   }

   if (lastDualIssued || !next || delay > 1 || !targ->canDualIssue(insn, next)) {
      delay = CLAMP(delay, GM107_MIN_ISSUE_DELAY, GM107_MAX_ISSUE_DELAY);
      lastDualIssued = false;
   } else {
      delay = 0x0; // dual-issue
      lastDualIssued = true;
   }

   emitStall(insn, delay);
   // P3R change (fill): bit 4 says "stay with this group of pixels", not "yield": with it clear in every instruction the card was told to go to another group each time, and what
   // it keeps of the operands (the reuse flags) was lost. From 12 clocks on it has to be clear, or the pause is a shorter one: that is why nothing worked with it set everywhere.
   if (lastDualIssued || (fill && delay < 12))
      emitYield(insn);
}


// Return true when the given instruction needs to emit a read dependency
// barrier (for WaR hazards) because it doesn't operate at a fixed latency, and
// setting the maximum number of stall counts is not enough.
bool
SchedDataCalculatorGM107::needRdDepBar(const Instruction *insn) const
{
   BitSet srcs(255, 1), defs(255, 1);
   int a, b;

   if (!targ->isBarrierRequired(insn))
      return false;

   // Do not emit a read dependency barrier when the instruction doesn't use
   // any GPR (like st s[0x4] 0x0) as input because it's unnecessary.
   for (int s = 0; insn->srcExists(s); ++s) {
      const Value *src = insn->src(s).rep();
      if (insn->src(s).getFile() != FILE_GPR)
         continue;
      if (src->reg.data.id == 255)
         continue;

      a = src->reg.data.id;
      b = a + src->reg.size / 4;
      for (int r = a; r < b; ++r)
         srcs.set(r);
   }

   if (!srcs.popCount())
      return false;

   // Do not emit a read dependency barrier when the output GPRs are equal to
   // the input GPRs (like rcp $r0 $r0) because a write dependency barrier will
   // be produced and WaR hazards are prevented.
   for (int d = 0; insn->defExists(d); ++d) {
      const Value *def = insn->def(d).rep();
      if (insn->def(d).getFile() != FILE_GPR)
         continue;
      if (def->reg.data.id == 255)
         continue;

      a = def->reg.data.id;
      b = a + def->reg.size / 4;
      for (int r = a; r < b; ++r)
         defs.set(r);
   }

   srcs.andNot(defs);
   if (!srcs.popCount())
      return false;

   return true;
}

// Return true when the given instruction needs to emit a write dependency
// barrier (for RaW hazards) because it doesn't operate at a fixed latency, and
// setting the maximum number of stall counts is not enough. This is only legal
// if the instruction output something.
bool
SchedDataCalculatorGM107::needWrDepBar(const Instruction *insn) const
{
   if (!targ->isBarrierRequired(insn))
      return false;

   for (int d = 0; insn->defExists(d); ++d) {
      if (insn->def(d).getFile() == FILE_GPR ||
          insn->def(d).getFile() == FILE_FLAGS ||
          insn->def(d).getFile() == FILE_PREDICATE)
         return true;
   }
   return false;
}

// Helper function for findFirstUse() and findFirstDef()
bool
SchedDataCalculatorGM107::doesInsnWriteTo(const Instruction *insn,
                                          const Value *val) const
{
   if (val->reg.file != FILE_GPR &&
       val->reg.file != FILE_PREDICATE &&
       val->reg.file != FILE_FLAGS)
      return false;

   for (int d = 0; insn->defExists(d); ++d) {
      const Value* def = insn->getDef(d);
      int minGPR = def->reg.data.id;
      int maxGPR = minGPR + def->reg.size / 4 - 1;

      if (def->reg.file != val->reg.file)
         continue;

      if (def->reg.file == FILE_GPR) {
         if (val->reg.data.id + val->reg.size / 4 - 1 < minGPR ||
             val->reg.data.id > maxGPR)
            continue;
         return true;
      } else
      if (def->reg.file == FILE_PREDICATE) {
         if (val->reg.data.id != minGPR)
            continue;
         return true;
      } else
      if (def->reg.file == FILE_FLAGS) {
         if (val->reg.data.id != minGPR)
            continue;
         return true;
      }
   }

   return false;
}

// Find the next instruction inside the same basic block which uses (reads or
// writes from) the output of the given instruction in order to avoid RaW and
// WaW hazards.
Instruction *
SchedDataCalculatorGM107::findFirstUse(const Instruction *bari) const
{
   Instruction *insn, *next;

   if (!bari->defExists(0))
      return NULL;

   for (insn = bari->next; insn != NULL; insn = next) {
      next = insn->next;

      for (int s = 0; insn->srcExists(s); ++s)
         if (doesInsnWriteTo(bari, insn->getSrc(s)))
            return insn;

      for (int d = 0; insn->defExists(d); ++d)
         if (doesInsnWriteTo(bari, insn->getDef(d)))
            return insn;
   }
   return NULL;
}

// Find the next instruction inside the same basic block which overwrites, at
// least, one source of the given instruction in order to avoid WaR hazards.
Instruction *
SchedDataCalculatorGM107::findFirstDef(const Instruction *bari) const
{
   Instruction *insn, *next;

   if (!bari->srcExists(0))
      return NULL;

   for (insn = bari->next; insn != NULL; insn = next) {
      next = insn->next;

      for (int s = 0; bari->srcExists(s); ++s)
         if (doesInsnWriteTo(insn, bari->getSrc(s)))
            return insn;
   }
   return NULL;
}

// Dependency barriers:
// This pass is a bit ugly and could probably be improved by performing a
// better allocation.
//
// The main idea is to avoid WaR and RaW hazards by emitting read/write
// dependency barriers using the control codes.
bool
SchedDataCalculatorGM107::insertBarriers(BasicBlock *bb)
{
   std::list<LiveBarUse> live_uses;
   std::list<LiveBarDef> live_defs;
   Instruction *insn, *next;
   BitSet bars(6, 1);
   int bar_id;

   for (insn = bb->getEntry(); insn != NULL; insn = next) {
      Instruction *usei = NULL, *defi = NULL;
      bool need_wr_bar, need_rd_bar;

      next = insn->next;

      // Expire old barrier uses.
      for (std::list<LiveBarUse>::iterator it = live_uses.begin();
           it != live_uses.end();) {
         if (insn->serial >= it->usei->serial) {
            int wr = getWrDepBar(it->insn);
            emitWtDepBar(insn, wr);
            bars.clr(wr); // free barrier
            it = live_uses.erase(it);
            continue;
         }
         ++it;
      }

      // Expire old barrier defs.
      for (std::list<LiveBarDef>::iterator it = live_defs.begin();
           it != live_defs.end();) {
         if (insn->serial >= it->defi->serial) {
            int rd = getRdDepBar(it->insn);
            emitWtDepBar(insn, rd);
            bars.clr(rd); // free barrier
            it = live_defs.erase(it);
            continue;
         }
         ++it;
      }

      need_wr_bar = needWrDepBar(insn);
      need_rd_bar = needRdDepBar(insn);

      if (need_wr_bar) {
         // When the instruction requires to emit a write dependency barrier
         // (all which write something at a variable latency), find the next
         // instruction which reads the outputs (or writes to them, potentially
         // completing before this insn.
         usei = findFirstUse(insn);

         // Allocate and emit a new barrier.
         bar_id = bars.findFreeRange(1);
         if (bar_id == -1)
            bar_id = 5;
         bars.set(bar_id);
         emitWrDepBar(insn, bar_id);
         if (usei)
            live_uses.push_back(LiveBarUse(insn, usei));
      }

      if (need_rd_bar) {
         // When the instruction requires to emit a read dependency barrier
         // (all which read something at a variable latency), find the next
         // instruction which will write the inputs.
         defi = findFirstDef(insn);

         if (usei && defi && usei->serial <= defi->serial)
            continue;

         // Allocate and emit a new barrier.
         bar_id = bars.findFreeRange(1);
         if (bar_id == -1)
            bar_id = 5;
         bars.set(bar_id);
         emitRdDepBar(insn, bar_id);
         if (defi)
            live_defs.push_back(LiveBarDef(insn, defi));
      }
   }

   // Remove unnecessary barrier waits.
   BitSet alive_bars(6, 1);
   for (insn = bb->getEntry(); insn != NULL; insn = next) {
      int wr, rd, wt;

      next = insn->next;

      wr = getWrDepBar(insn);
      rd = getRdDepBar(insn);
      wt = getWtDepBar(insn);

      for (int idx = 0; idx < 6; ++idx) {
         if (!(wt & (1 << idx)))
            continue;
         if (!alive_bars.test(idx)) {
            insn->sched &= ~(1 << (11  + idx));
         } else {
            alive_bars.clr(idx);
         }
      }

      if (wr < 6)
         alive_bars.set(wr);
      if (rd < 6)
         alive_bars.set(rd);
   }

   return true;
}

// P3R change (waits): which of the six barriers every instruction of a function sets and waits for.
// Until now that was done block by block: each block began by waiting for all six, and where the six were in use the
// next result AND the next instruction's sources went under number 5. A read of a texture is done some 500 clocks after
// it is asked; its sources are read after 20. With both under one number the instruction that loads the next read's
// place into the same registers waited for the first one's answer: five reads that Nintendo's compiler had put side by
// side came one behind the other. (counted 2026-12-27 over 140 pixel shaders of the game: 8.9 reads, 5.8 waits.)
// 1. In the order the blocks are laid out every instruction gets its numbers: a free one, else the one that costs least
//    to share (whoever waits for that one waits for this as well) or to wait for right here (what was asked long ago is
//    done). Sources get a number of their own only where one of them is written before the result is asked for; else
//    the result's stands for both.
// 2. What is under way when a block ends goes on into the blocks behind it. The waits follow from that: before an
//    instruction that reads or writes what a barrier guards, that barrier. Gone over until nothing changes (loops);
//    waits are only ever added.
// No other instruction, no other order, no other register: what is computed is the same to the bit.
bool
SchedDataCalculatorGM107::waitsOf(Function *func)
{
   const char *env = getenv("UAM_WAITS");
   if (env && atoi(env) == 0)
      return false;

   const int count = func->bbCount, never = 1 << 28;
   std::vector<std::vector<BarInsn> > code(count);
   std::vector<BarState> out(count);
   std::vector<int> end(count, 0);
   std::map<const BasicBlock *, int> at;
   for (int k = 0; k < count; ++k)
      at[func->bbArray[k]] = k;
   // Who comes before whom: the flow graph's edges, and the way the code lies: of an `if` whose branches were given predicates every group of pixels goes through both, one behind the other.
   std::vector<std::vector<int> > before(count);
   for (int k = 0; k < count; ++k) {
      for (Graph::EdgeIterator ei = func->bbArray[k]->cfg.incident(); !ei.end(); ei.next()) {
         std::map<const BasicBlock *, int>::iterator q = at.find(BasicBlock::get(ei.getNode()));
         if (q == at.end())
            return false;
         before[k].push_back(q->second);
      }
      if (k && fallsThrough(func->bbArray[k - 1], func->bbArray[k]) && std::find(before[k].begin(), before[k].end(), k - 1) == before[k].end())
         before[k].push_back(k - 1);
   }

   for (int k = 0; k < count; ++k) {
      bool fence = false;
      for (Instruction *insn = func->bbArray[k]->getEntry(); insn; insn = insn->next) {
         BarInsn i;
         i.insn = insn;
         i.guard = guardOf(insn);
         i.wr = needWrDepBar(insn);
         i.rd = needRdDepBar(insn);
         i.idWr = i.idRd = 7;
         i.wait = 0;
         for (int d = 0; insn->defExists(d); ++d)
            i.defs.add(insn->getDef(d));
         for (int s = 0; insn->srcExists(s); ++s) {
            i.uses.add(insn->getSrc(s));
            if (insn->src(s).getFile() == FILE_GPR)
               i.held.add(insn->getSrc(s));
         }
         i.held.take(i.defs);
         // A function called has barriers of its own, before and behind it nothing is under way.
         i.all = insn->op == OP_CALL || insn->op == OP_EXIT || insn->op == OP_RET;
         if (fence)
            i.wait = 0x3f;
         fence = insn->op == OP_CALL;
         switch (targ->getOpClass(insn->op)) {
         case OPCLASS_TEXTURE:
            i.lat = 450;
            break;
         case OPCLASS_ATOMIC:
         case OPCLASS_SURFACE:
            i.lat = 350;
            break;
         case OPCLASS_LOAD:
            i.lat = insn->src(0).getFile() == FILE_MEMORY_GLOBAL || insn->src(0).getFile() == FILE_MEMORY_BUFFER ? 250 : 40;
            break;
         default:
            i.lat = 20;
            break;
         }
         code[k].push_back(i);
      }
      if (fence) // (a call ends the block)
         return false;
   }

   // 1. The numbers.
   for (int k = 0; k < count; ++k) {
      std::vector<BarInsn> &c = code[k];
      const int n = c.size();
      BarState s;
      for (size_t e = 0; e < before[k].size(); ++e) {
         if (before[k][e] >= k)
            continue;
         s.join(out[before[k][e]]);
         for (int b = 0; b < 6; ++b)
            s.ready[b] = MAX2(s.ready[b], out[before[k][e]].ready[b] - end[before[k][e]]);
      }
      int clock = 0, next[6]; // next: the instruction here that waits for that barrier first
      for (int b = 0; b < 6; ++b) {
         next[b] = never;
         for (int j = 0; j < n && next[b] == never && s.busy(b); ++j)
            if (s.wr[b].hits(c[j].uses) || s.wr[b].hits(c[j].defs) || s.rd[b].hits(c[j].defs))
               next[b] = j;
      }
      for (int j = 0; j < n; ++j) {
         BarInsn &i = c[j];
         i.wait |= s.needed(i);
         for (int b = 0; b < 6; ++b)
            if (i.wait & (1u << b)) {
               clock = MAX2(clock, s.ready[b]);
               s.free(b);
               next[b] = never;
            }
         if (i.wr || i.rd) {
            int use = never, def = never;
            for (int q = j + 1; q < n && (use == never || def == never); ++q) {
               if (use == never && i.wr && (i.defs.hits(c[q].uses) || i.defs.hits(c[q].defs)))
                  use = q;
               if (def == never && i.rd && i.held.hits(c[q].defs))
                  def = q;
            }
            const bool apart = i.rd && (!i.wr || def < use);
            for (int turn = 0; turn < 2; ++turn) {
               if (!(turn ? apart : i.wr))
                  continue;
               const int lat = turn ? 25 : i.lat, u = turn ? def : use, done = clock + lat;
               int best = -1, least = 0x7fffffff, unused = -1, spare = 0;
               bool wait = false;
               for (int b = 0; b < 6; ++b)
                  if (!s.busy(b) && i.idWr != b) {
                     unused = unused < 0 ? b : unused;
                     ++spare;
                  }
               for (int b = 0; b < 6; ++b) {
                  if (!s.busy(b))
                     continue;
                  // about when an instruction further down is reached
#define P3R_WHEN(x) ((x) == never ? clock + (n - j) * 3 + 200 : clock + ((x) - j) * 3)
                  int share = MAX2(0, s.ready[b] - MAX2(P3R_WHEN(u), done));
                  if (next[b] < u)
                     share += MAX2(0, done - MAX2(P3R_WHEN(next[b]), s.ready[b]));
                  int here = MAX2(0, s.ready[b] - clock) + 2;
                  if (i.idWr == b)
                     here = 0x7ffffffe; // its own result's
                  if (MIN2(share, here) < least) {
                     least = MIN2(share, here);
                     best = b;
                     wait = here < share;
                  }
#undef P3R_WHEN
               }
               // One that is free, but not the last three for one more answer that comes with the ones before it: the sources of what is asked next want one each.
               if (unused >= 0 && !(!turn && spare <= 3 && lat >= 250 && !wait && least <= 60)) {
                  best = unused;
                  wait = false;
               }
               if (wait) {
                  i.wait |= 1u << best;
                  s.free(best);
                  next[best] = never;
               }
               (turn ? i.idRd : i.idWr) = best;
               s.under(best, i.guard);
               (turn ? s.rd[best] : s.wr[best]).add(turn ? i.held : i.defs);
               s.ready[best] = MAX2(s.ready[best], done);
               next[best] = MIN2(next[best], u);
               if (!turn && i.rd && !apart) {
                  s.rd[best].add(i.held);
                  next[best] = MIN2(next[best], def);
               }
            }
         }
         s.written(i.defs);
         clock += 3;
      }
      out[k] = s;
      end[k] = clock;
   }

   // 2. The waits.
   std::vector<BarState> in(count);
   for (int k = 0; k < count; ++k)
      out[k] = BarState();
   bool more = true;
   for (int turn = 0; more; ++turn) {
      if (turn > 200)
         return false;
      more = false;
      for (int k = 0; k < count; ++k) {
         BarState s;
         for (size_t e = 0; e < before[k].size(); ++e)
            s.join(out[before[k][e]]);
         for (size_t j = 0; j < code[k].size(); ++j) {
            BarInsn &i = code[k][j];
            const unsigned need = s.needed(i);
            if (need & ~i.wait) {
               i.wait |= need;
               more = true;
            }
            for (int b = 0; b < 6; ++b)
               if (i.wait & (1u << b))
                  s.free(b);
            if (i.idWr < 6) {
               s.under(i.idWr, i.guard);
               s.wr[i.idWr].add(i.defs);
               if (i.rd && i.idRd >= 6)
                  s.rd[i.idWr].add(i.held);
            }
            if (i.idRd < 6) {
               s.under(i.idRd, i.guard);
               s.rd[i.idRd].add(i.held);
            }
            s.written(i.defs);
         }
         for (int b = 0; b < 6; ++b)
            if (!s.wr[b].same(out[k].wr[b]) || !s.rd[b].same(out[k].rd[b]) || s.guard[b] != out[k].guard[b])
               more = true;
         out[k] = s;
      }
   }

   for (int k = 0; k < count; ++k)
      for (size_t j = 0; j < code[k].size(); ++j) {
         const BarInsn &i = code[k][j];
         i.insn->sched = 0x7e0;
         if (i.idWr < 6)
            emitWrDepBar(i.insn, i.idWr);
         if (i.idRd < 6)
            emitRdDepBar(i.insn, i.idRd);
         for (int b = 0; b < 6; ++b)
            if (i.wait & (1u << b))
               emitWtDepBar(i.insn, b);
      }
   return true;
}

bool
SchedDataCalculatorGM107::visit(Function *func)
{
   ArrayList insns;

   func->orderInstructions(insns);
   whole = debug_get_bool_option("NV50_PROG_SCHED", true) && waitsOf(func);

   scoreBoards.resize(func->cfg.getSize());
   for (size_t i = 0; i < scoreBoards.size(); ++i)
      scoreBoards[i].wipe();
   return true;
}

// The instructions that can come right behind a block without any of its own. False: a way back or the program's end lies there, nobody knows.
static bool
firstBehind(BasicBlock *bb, std::vector<Instruction *> &first, std::vector<const BasicBlock *> &seen)
{
   if (std::find(seen.begin(), seen.end(), bb) != seen.end())
      return true;
   seen.push_back(bb);
   if (bb->getEntry()) {
      first.push_back(bb->getEntry());
      return true;
   }
   bool all = bb->cfg.outgoingCount() > 0;
   for (Graph::EdgeIterator ei = bb->cfg.outgoing(); !ei.end(); ei.next()) {
      if (ei.getType() == Graph::Edge::BACK || !firstBehind(BasicBlock::get(ei.getNode()), first, seen))
         all = false;
   }
   return all;
}

bool
SchedDataCalculatorGM107::visit(BasicBlock *bb)
{
   Instruction *insn, *next = NULL;
   int cycle = 0;

   for (Instruction *insn = bb->getEntry(); insn && !whole; insn = insn->next) {
      /*XXX*/
      insn->sched = 0x7e0;
   }

   if (!debug_get_bool_option("NV50_PROG_SCHED", true))
      return true;

   // Insert read/write dependency barriers for instructions which don't
   // operate at a fixed latency.
   if (!whole)
      insertBarriers(bb);

   score = &scoreBoards.at(bb->getId());

   for (Graph::EdgeIterator ei = bb->cfg.incident(); !ei.end(); ei.next()) {
      // back branches will wait until all target dependencies are satisfied
      if (ei.getType() == Graph::Edge::BACK) // sched would be uninitialized
         continue;
      BasicBlock *in = BasicBlock::get(ei.getNode());
      score->setMax(&scoreBoards.at(in->getId()));
   }

#ifdef GM107_DEBUG_SCHED_DATA
   INFO("=== BB:%i initial scores\n", bb->getId());
   score->print(cycle);
#endif

   // Because barriers are allocated locally (intra-BB), we have to make sure
   // that all produced barriers have been consumed before entering inside a
   // new basic block. The best way is to do a global allocation pre RA but
   // it's really more difficult, especially because of the phi nodes. Anyways,
   // it seems like that waiting on a barrier which has already been consumed
   // doesn't add any additional cost, it's just not elegant!
   Instruction *start = bb->getEntry();
   if (start && bb->cfg.incidentCount() > 0 && !whole) {
      for (int b = 0; b < 6; b++)
         emitWtDepBar(start, b);
   }

   for (insn = bb->getEntry(); insn && insn->next; insn = insn->next) {
      next = insn->next;

      commitInsn(insn, cycle);
      int delay = calcDelay(next, cycle);
      setDelay(insn, delay, next);
      cycle += getStall(insn);

      setReuseFlag(insn);

      // XXX: The yield flag seems to destroy a bunch of things when it is
      // set on every instruction, need investigation.
      //emitYield(insn);

#ifdef GM107_DEBUG_SCHED_DATA
      printSchedInfo(cycle, insn);
      insn->print();
      next->print();
#endif
   }

   if (!insn)
      return true;
   commitInsn(insn, cycle);

   int bbDelay = -1;

#ifdef GM107_DEBUG_SCHED_DATA
   fprintf(stderr, "last instruction is : ");
   insn->print();
   fprintf(stderr, "cycle=%d\n", cycle);
#endif

   for (Graph::EdgeIterator ei = bb->cfg.outgoing(); !ei.end(); ei.next()) {
      BasicBlock *out = BasicBlock::get(ei.getNode());

      if (ei.getType() != Graph::Edge::BACK) {
         // Only test the first instruction of the outgoing block.
         next = out->getEntry();
         if (next) {
            bbDelay = MAX2(bbDelay, calcDelay(next, cycle));
         } else {
            // The outgoing BB is empty: whoever comes behind it. (P3R: the
            // latency alone was not enough, a predicate is read later than a
            // register: 13, not 6.)
            std::vector<Instruction *> first;
            std::vector<const BasicBlock *> seen;
            if (!firstBehind(out, first, seen))
               bbDelay = MAX2(bbDelay, 15);
            for (size_t k = 0; k < first.size(); ++k)
               bbDelay = MAX2(bbDelay, calcDelay(first[k], cycle));
         }
      } else {
         // Wait until all dependencies are satisfied.
         const int regsFree = score->getLatest();
         next = out->getFirst();
         for (int c = cycle; next && c < regsFree; next = next->next) {
            bbDelay = MAX2(bbDelay, calcDelay(next, c));
            c += getStall(next);
         }
      }
   }

   int i;
   Function *func = bb->getFunction();
   for (i = 0; i < func->bbCount; ++i) {
      if (func->bbArray[i] == bb)
         break;
   }

   next = (i >= func->bbCount - 1) ? NULL : func->bbArray[i + 1]->getEntry();
   // P3R change (fill): whoever comes behind the block finds everything there. (A jump took 13 clocks and hid what the ways above do not look at.)
   if (fill)
      bbDelay = CLAMP(score->getLatest() - cycle, 1, 15);
   setDelay(insn, bbDelay, next);
   cycle += getStall(insn);

   score->rebase(cycle); // common base for initializing out blocks' scores
   return true;
}

/*******************************************************************************
 * P3R change (sink): what a texture gives is copied when somebody asks for it
 ******************************************************************************/

// An `if` round a read of a texture becomes a read under a predicate, and behind it the copies of its result into the
// registers the rest of the shader knows it by. They are the first who use it: whatever is read next, by the next `if`,
// is asked only when the answer to this one is there. (1 wait in 4 of the game's pixel shaders, 2026-12-27.) The copies
// go down to the first instruction that needs one of them. Where a later read writes into the same four registers this
// one is given others that nobody uses in between; never more registers than the shader has anyway.
class ResultSink
{
public:
   ResultSink(const TargetGM107 *t) : targ(t) {}
   void run(Function *);

private:
   struct Step
   {
      Instruction *insn;
      BarRegs uses, defs;
      int guard;
      bool flow;
   };
   struct Chain
   {
      std::vector<BasicBlock *> bbs;
      std::vector<Step> steps;
      BarRegs gen, kill, in, out;
   };
   const TargetGM107 *targ;
   std::vector<Chain> chains;
   std::map<const BasicBlock *, int> chainOf;
   BarRegs ends; // what the program leaves behind: a pixel shader's outputs

   void read_(Chain &);
   void live();
   bool dead(const Chain &, size_t from, int reg) const;
   bool one(Function *, Chain &, size_t, int);
   bool readers(const Chain &, size_t from, const BarRegs &regs, int base, int n, std::map<size_t, BarRegs> &) const;
   bool elsewhere(Function *, Chain &, size_t first, const std::vector<size_t> &defs, int base, int n, const std::vector<bool> &moving, size_t to);
   bool ahead(Function *, Chain &, size_t waiter, size_t read, const BarRegs &pending);
   void hoist(Function *, Chain &);

   // P3R change (fill): other instructions into the pauses.
   int slow(const Instruction *) const;
   int between(const Step &writer, const Step &reader, int reg) const;
   void arrange(Chain &, size_t from, size_t to);
   void fill(Chain &);

   // P3R change (spread): registers that were just left are taken again last.
   bool spread(Function *, Chain &);

   // P3R change (pack): fewer registers for the whole program.
   bool pack(Function *, int goal);
   void leaner(const Chain &, size_t from, size_t to, const std::vector<std::vector<std::pair<int, int> > > &read, const std::vector<std::vector<std::pair<int, int> > > &written,
               const std::vector<int> &first, const std::vector<int> &stay, std::vector<char> &live, std::vector<int> &order) const;
};

void
ResultSink::read_(Chain &c)
{
   c.steps.clear();
   for (size_t b = 0; b < c.bbs.size(); ++b)
      for (Instruction *insn = c.bbs[b]->getEntry(); insn; insn = insn->next) {
         Step s;
         s.insn = insn;
         s.guard = guardOf(insn);
         s.flow = insn->asFlow() != NULL && insn->op != OP_DISCARD;
         for (int d = 0; insn->defExists(d); ++d)
            s.defs.add(insn->getDef(d));
         for (int q = 0; insn->srcExists(q); ++q)
            s.uses.add(insn->getSrc(q));
         if (insn->op == OP_EXIT || insn->op == OP_RET)
            s.uses.add(ends);
         c.steps.push_back(s);
      }
   // read before it is written here; written by all lanes
   uint16_t part[265];
   memset(part, 0, sizeof(part));
   c.gen.clear();
   c.kill.clear();
   for (size_t k = 0; k < c.steps.size(); ++k) {
      const Step &s = c.steps[k];
      for (int i = 0; i < 265; ++i)
         if (s.uses.has(i) && !c.kill.has(i) && !(s.guard >= 0 && (part[i] >> s.guard & 1)))
            c.gen.set(i);
      for (int p = 0; p < 7; ++p)
         if (s.defs.has(256 + p))
            for (int i = 0; i < 265; ++i)
               part[i] &= ~(3u << (2 * p));
      for (int i = 0; i < 265; ++i) {
         if (!s.defs.has(i))
            continue;
         if (s.guard == -1)
            c.kill.set(i);
         else
         if (s.guard >= 0) {
            part[i] |= 1u << s.guard;
            if (part[i] >> (s.guard ^ 1) & 1)
               c.kill.set(i);
         }
      }
   }
}

void
ResultSink::live()
{
   for (bool more = true; more;) {
      more = false;
      for (int k = (int)chains.size() - 1; k >= 0; --k) {
         Chain &c = chains[k];
         BarRegs o;
         for (size_t b = 0; b < c.bbs.size(); ++b)
            for (Graph::EdgeIterator ei = c.bbs[b]->cfg.outgoing(); !ei.end(); ei.next()) {
               const int q = chainOf[BasicBlock::get(ei.getNode())];
               if (q != k || BasicBlock::get(ei.getNode()) == c.bbs[0])
                  o.add(chains[q].in);
            }
         c.out = o;
         o.take(c.kill);
         o.add(c.gen);
         if (!o.same(c.in)) {
            c.in = o;
            more = true;
         }
      }
   }
}

// Does nobody from step `from` on read what register reg holds now? Lane by lane: a write under a predicate hides it from whoever reads under the same one.
bool
ResultSink::dead(const Chain &c, size_t from, int reg) const
{
   unsigned part = 0;
   for (size_t k = from; k < c.steps.size(); ++k) {
      const Step &s = c.steps[k];
      if (s.uses.has(reg) && !(s.guard >= 0 && (part >> s.guard & 1)))
         return false;
      for (int p = 0; p < 7; ++p)
         if (s.defs.has(256 + p))
            part &= ~(3u << (2 * p));
      if (s.defs.has(reg)) {
         if (s.guard == -1)
            return true;
         if (s.guard >= 0) {
            part |= 1u << s.guard;
            if (part >> (s.guard ^ 1) & 1)
               return true;
         }
      }
   }
   return !c.out.has(reg);
}

static bool
plainCopy(const Instruction *insn)
{
   return insn->op == OP_MOV && !insn->fixed && insn->subOp != NV50_IR_SUBOP_MOV_FINAL && insn->lanes == 0xf && !insn->saturate &&
          insn->defExists(0) && !insn->defExists(1) && insn->def(0).getFile() == FILE_GPR && insn->src(0).getFile() == FILE_GPR &&
          !insn->src(0).mod && insn->getDef(0)->reg.size == 4 && insn->getSrc(0)->reg.size == 4 && !insn->src(0).isIndirect(0) && !insn->join;
}

bool
ResultSink::one(Function *func, Chain &c, size_t at, int part)
{
   Step &t = c.steps[at];
   if (targ->getOpClass(t.insn->op) != OPCLASS_TEXTURE || t.guard == -2 || t.insn->join)
      return false;
   // `part`: which of the read's results (a short one has two, in two pairs of registers)
   BarRegs result, others;
   for (int d = 0; t.insn->defExists(d); ++d) {
      if (t.insn->def(d).getFile() != FILE_GPR)
         return false;
      (d == part ? result : others).add(t.insn->getDef(d));
   }
   // Who reads it? Copies only, each register once.
   std::vector<size_t> copies;
   BarRegs left = result; // not yet read
   for (size_t k = at + 1; k < c.steps.size(); ++k) {
      const Step &s = c.steps[k];
      if (s.flow)
         break;
      if (!s.uses.hits(result))
         continue;
      // a read of the same registers behind a later write to them is somebody else's; dead() has the exact rule, from the last copy on
      bool mine = false;
      for (int i = 0; i < 255; ++i)
         if (s.uses.has(i) && left.has(i))
            mine = true;
      if (!mine)
         break;
      if (!plainCopy(s.insn) || (t.guard != -1 && s.guard != t.guard) || s.guard == -2)
         return false;
      copies.push_back(k);
      left.take(s.uses);
      if (!left.any())
         break;
   }
   if (copies.empty())
      return false;
   for (int i = 0; i < 255; ++i)
      if (result.has(i)) {
         if (!dead(c, (left.has(i) ? at : copies.back()) + 1, i))
            return false;
         // and between the read and its copy nobody else writes there
         for (size_t k = at + 1; k <= copies.back(); ++k)
            if (c.steps[k].defs.has(i) && !left.has(i))
               return false;
      }

   // Are all of a result's registers copied, in their order, into others that lie side by side as well? Then the read writes there itself.
   bool straight = false;
   for (int d = part; d == part; ++d) {
      const Value *v = t.insn->getDef(d)->rep();
      const int first = v->reg.data.id, n = MAX2(1, (v->reg.size + 3) / 4);
      int base = -1;
      std::vector<size_t> own;
      bool ok = true;
      for (int i = first; i < first + n && ok; ++i) {
         ok = false;
         for (size_t q = 0; q < copies.size() && !ok; ++q) {
            const Instruction *m = c.steps[copies[q]].insn;
            if (m->getSrc(0)->rep()->reg.data.id != i || c.steps[copies[q]].guard != t.guard)
               continue;
            const int to_ = m->getDef(0)->rep()->reg.data.id;
            if (i == first)
               base = to_;
            ok = to_ == base + i - first;
            own.push_back(copies[q]);
         }
      }
      if (!ok || base % (n > 2 ? 4 : n))
         continue;
      BarRegs there;
      for (int i = base; i < base + n; ++i)
         there.set(i);
      if (there.hits(result)) // (another part of this read's own)
         continue;
      for (int e = 0; t.insn->defExists(e); ++e) {
         BarRegs w;
         w.add(t.insn->getDef(e));
         ok = ok && !w.hits(there);
      }
      const size_t last = *std::max_element(own.begin(), own.end());
      for (size_t k = at + 1; k < last && ok; ++k) {
         const Step &s = c.steps[k];
         if (std::find(own.begin(), own.end(), k) == own.end() && !apart(s.guard, t.guard))
            ok = !s.uses.hits(there) && !s.defs.hits(there);
         if (t.guard >= 0 && s.defs.has(256 + t.guard / 2))
            ok = false;
      }
      if (!ok)
         continue;
      LValue *w = new_LValue(func, FILE_GPR);
      w->reg.size = v->reg.size;
      w->reg.data.id = base;
      t.insn->setDef(d, w);
      for (size_t q = 0; q < own.size(); ++q) {
         Instruction *m = c.steps[own[q]].insn;
         m->bb->remove(m);
      }
      straight = true;
      break;
   }
   if (straight)
      return true;

   // How far down can they go together?
   size_t to = copies.back() + 1;
   BarRegs copied, guards;
   for (size_t q = 0; q < copies.size(); ++q) {
      const Step &m = c.steps[copies[q]];
      if (m.defs.hits(result) || copied.hits(m.defs))
         return false;
      copied.add(m.defs);
      if (m.guard >= 0)
         guards.set(256 + m.guard / 2);
      // the ones between the first copy and the last must not mind either
      for (size_t k = copies[q] + 1; k < copies.back(); ++k) {
         const Step &s = c.steps[k];
         if (std::find(copies.begin(), copies.end(), k) != copies.end())
            continue;
         if ((s.uses.hits(m.defs) || s.defs.hits(m.defs)) && !apart(s.guard, m.guard))
            return false;
         if (m.guard >= 0 && s.defs.has(256 + m.guard / 2)) // (its predicate means something else from there on)
            return false;
      }
   }
   bool another = false, asked = false; // asked: somebody but a copy has needed another part of the result by now
   size_t useful = 0;
   for (size_t k = at + 1; k < to; ++k)
      if (c.steps[k].uses.hits(others) && !plainCopy(c.steps[k].insn))
         asked = true;
   for (; to < c.steps.size(); ++to) {
      const Step &s = c.steps[to];
      if (s.flow || s.defs.hits(guards))
         break;
      if (s.uses.hits(others) && !plainCopy(s.insn))
         asked = true;
      if (s.uses.hits(copied) || s.defs.hits(copied)) {
         bool minds = false;
         for (size_t q = 0; q < copies.size(); ++q) {
            const Step &m = c.steps[copies[q]];
            if ((s.uses.hits(m.defs) || s.defs.hits(m.defs)) && !apart(s.guard, m.guard))
               minds = true;
         }
         if (minds)
            break;
      }
      if (targ->getOpClass(s.insn->op) == OPCLASS_TEXTURE && !asked) {
         another = true;
         useful = to;
      }
   }
   for (size_t k = copies[0]; k < copies.back() && !another; ++k)
      if (targ->getOpClass(c.steps[k].insn->op) == OPCLASS_TEXTURE)
         another = true;
   if (!another)
      return false;
   if (useful && to > useful + 24)
      to = useful + 24; // the registers are somebody's meanwhile: no farther than it helps

   // Does anybody write into the result's registers before that? Then it goes elsewhere.
   BarRegs busy;
   bool clash = false;
   for (size_t k = at + 1; k < to; ++k) {
      if (std::find(copies.begin(), copies.end(), k) != copies.end())
         continue;
      busy.add(c.steps[k].uses);
      busy.add(c.steps[k].defs);
      clash = clash || c.steps[k].defs.hits(result);
   }
   std::vector<std::pair<int, int> > moved; // def, its new first register
   if (clash) {
      const int most = func->getProgram()->maxGPR;
      busy.add(t.uses);
      busy.add(copied);
      busy.add(others);
      BarRegs taken;
      for (int d = part; d == part; ++d) {
         const int n = MAX2(1, (t.insn->getDef(d)->rep()->reg.size + 3) / 4), step = n > 2 ? 4 : n;
         int found = -1;
         for (int f = 0; f + n - 1 <= most && found < 0; f += step) {
            bool ok = true;
            for (int i = f; i < f + n && ok; ++i)
               ok = i < 255 && !busy.has(i) && !taken.has(i) && dead(c, at + 1, i);
            if (ok)
               found = f;
         }
         if (found < 0)
            return false;
         for (int i = found; i < found + n; ++i)
            taken.set(i);
         moved.push_back(std::make_pair(d, found));
      }
   }

   for (size_t q = 0; q < copies.size(); ++q) {
      Instruction *m = c.steps[copies[q]].insn;
      if (clash) {
         const int id = m->getSrc(0)->rep()->reg.data.id;
         for (size_t e = 0; e < moved.size(); ++e) {
            const Value *v = t.insn->getDef(moved[e].first)->rep();
            const int first = v->reg.data.id, n = MAX2(1, (v->reg.size + 3) / 4);
            if (id >= first && id < first + n) {
               LValue *w = new_LValue(func, FILE_GPR);
               w->reg.size = 4;
               w->reg.data.id = moved[e].second + id - first;
               m->setSrc(0, w);
               break;
            }
         }
      }
   }
   for (size_t e = 0; e < moved.size(); ++e) {
      LValue *w = new_LValue(func, FILE_GPR);
      w->reg.size = t.insn->getDef(moved[e].first)->rep()->reg.size;
      w->reg.data.id = moved[e].second;
      t.insn->setDef(moved[e].first, w);
   }
   Instruction *before = to < c.steps.size() ? c.steps[to].insn : NULL;
   for (size_t q = 0; q < copies.size(); ++q) {
      Instruction *m = c.steps[copies[q]].insn;
      m->bb->remove(m);
      if (before)
         before->bb->insertBefore(before, m);
      else
         c.bbs.back()->insertTail(m);
   }
   return true;
}

// Is its third source the register of its result, because the code has no room for both? (FMAD32I, FFMA32I: a whole immediate)
static bool
tied(const Instruction *insn)
{
   if ((insn->op != OP_MAD && insn->op != OP_FMA) || !insn->srcExists(2) || insn->src(2).getFile() != FILE_GPR || insn->def(0).getFile() != FILE_GPR)
      return false;
   return (insn->src(0).getFile() == FILE_IMMEDIATE || insn->src(1).getFile() == FILE_IMMEDIATE) && insn->getSrc(2)->rep()->reg.data.id == insn->getDef(0)->rep()->reg.data.id;
}

// Who reads what step `from` writes into regs, a part of [base, base + n), and which of these registers hold it still then? False where that cannot be said: under another predicate, over the edge of the range, or behind the chain's end.
bool
ResultSink::readers(const Chain &c, size_t from, const BarRegs &regs, int base, int n, std::map<size_t, BarRegs> &who) const
{
   const int guard = c.steps[from].guard;
   if (guard == -2)
      return false;
   BarRegs open = regs, mixed; // mixed: somebody else has written there since, for a part of the lanes
   std::vector<unsigned> part(n, 0); // under which predicates, as long as those stand
   bool changed = false; // the predicate it runs under means something else by now
   for (size_t k = from + 1; k < c.steps.size() && open.any(); ++k) {
      const Step &s = c.steps[k];
      if (s.uses.hits(open)) {
         BarRegs mine;
         for (int i = base; i < base + n; ++i)
            if (open.has(i) && s.uses.has(i) && !(s.guard >= 0 && (part[i - base] >> s.guard & 1)))
               mine.set(i);
         if (mine.any()) {
            if (s.guard == -2 || (guard != -1 && (changed || s.guard != guard)))
               return false;
            // ours for some lanes and the other's for the rest: only who runs where nobody else has written can be told to look elsewhere
            for (int i = base; i < base + n; ++i)
               if (mine.has(i) && mixed.has(i) && (s.guard < 0 || part[i - base] != 1u << (s.guard ^ 1)))
                  return false;
            if (tied(s.insn) && mine.has(s.insn->getSrc(2)->rep()->reg.data.id))
               return false;
            for (int q = 0; s.insn->srcExists(q); ++q) {
               if (s.insn->src(q).getFile() != FILE_GPR)
                  continue;
               const Value *v = s.insn->getSrc(q)->rep();
               const int id = v->reg.data.id, m = MAX2(1, (v->reg.size + 3) / 4);
               if (id < base + n && id + m > base && (id < base || id + m > base + n))
                  return false;
            }
            who[k].add(mine);
         }
      }
      if (guard >= 0 && s.defs.has(256 + guard / 2))
         changed = true;
      for (int p = 0; p < 7; ++p)
         if (s.defs.has(256 + p))
            for (int i = 0; i < n; ++i)
               part[i] &= ~(3u << (2 * p));
      for (int i = base; i < base + n; ++i) {
         if (!open.has(i) || !s.defs.has(i))
            continue;
         bool whole = s.guard == -1;
         if (s.guard >= 0) {
            part[i - base] |= 1u << s.guard;
            whole = (part[i - base] >> (s.guard ^ 1) & 1) != 0 || (s.guard == guard && !changed);
         }
         if (!whole)
            mixed.set(i);
         if (whole) {
            BarRegs one_;
            one_.set(i);
            open.take(one_);
         }
      }
   }
   for (int i = base; i < base + n; ++i)
      if (open.has(i) && c.out.has(i))
         return false;
   return true;
}

// The registers [base, base + n), written by the steps `defs`, become others that are free from step `to` (where the writers will stand) until their last reader.
bool
ResultSink::elsewhere(Function *func, Chain &c, size_t first, const std::vector<size_t> &defs, int base, int n, const std::vector<bool> &moving, size_t to)
{
   std::map<size_t, BarRegs> who;
   for (size_t e = 0; e < defs.size(); ++e) {
      if (tied(c.steps[defs[e]].insn))
         return false;
      BarRegs mine;
      for (int i = base; i < base + n; ++i)
         if (c.steps[defs[e]].defs.has(i))
            mine.set(i);
      for (int d = 0; c.steps[defs[e]].insn->defExists(d); ++d) { // nothing it writes lies half inside
         const Value *v = c.steps[defs[e]].insn->getDef(d)->rep();
         const int id = v->reg.data.id, m = MAX2(1, (v->reg.size + 3) / 4);
         if (v->reg.file == FILE_GPR && id < base + n && id + m > base && (id < base || id + m > base + n))
            return false;
      }
      if (!readers(c, defs[e], mine, base, n, who))
         return false;
   }
   if (who.empty())
      return false;
   // Somebody who takes a register of ours and one that holds something else by then in one piece cannot be served.
   for (std::map<size_t, BarRegs>::iterator u = who.begin(); u != who.end(); ++u)
      for (int q = 0; c.steps[u->first].insn->srcExists(q); ++q) {
         if (c.steps[u->first].insn->src(q).getFile() != FILE_GPR)
            continue;
         const Value *v = c.steps[u->first].insn->getSrc(q)->rep();
         const int id = v->reg.data.id, m = MAX2(1, (v->reg.size + 3) / 4);
         int ours = 0;
         for (int i = id; i < id + m && id >= base && id < base + n; ++i)
            ours += u->second.has(i) ? 1 : 0;
         if (ours != 0 && ours != m)
            return false;
      }
   const size_t last = who.rbegin()->first;
   BarRegs busy;
   for (size_t k = to; k <= last; ++k) {
      busy.add(c.steps[k].uses);
      busy.add(c.steps[k].defs);
   }
   const int most = func->getProgram()->maxGPR, step = n > 2 ? 4 : n;
   int found = -1;
   for (int f = 0; f + n - 1 <= most && found < 0; f += step) {
      bool ok = true;
      for (int i = f; i < f + n && ok; ++i)
         ok = i < 255 && !busy.has(i) && dead(c, to, i);
      if (ok)
         found = f;
   }
   if (found < 0)
      return false;
   for (size_t e = 0; e < defs.size(); ++e)
      for (int d = 0; c.steps[defs[e]].insn->defExists(d); ++d) {
         const Value *v = c.steps[defs[e]].insn->getDef(d)->rep();
         if (v->reg.file != FILE_GPR || v->reg.data.id < base || v->reg.data.id >= base + n)
            continue;
         LValue *w = new_LValue(func, FILE_GPR);
         w->reg.size = v->reg.size;
         w->reg.data.id = v->reg.data.id + found - base;
         c.steps[defs[e]].insn->setDef(d, w);
      }
   for (std::map<size_t, BarRegs>::iterator u = who.begin(); u != who.end(); ++u)
      for (int q = 0; c.steps[u->first].insn->srcExists(q); ++q) {
         if (c.steps[u->first].insn->src(q).getFile() != FILE_GPR)
            continue;
         const Value *v = c.steps[u->first].insn->getSrc(q)->rep();
         if (v->reg.data.id < base || v->reg.data.id >= base + n || !u->second.has(v->reg.data.id))
            continue;
         LValue *w = new_LValue(func, FILE_GPR);
         w->reg.size = v->reg.size;
         w->reg.data.id = v->reg.data.id + found - base;
         c.steps[u->first].insn->setSrc(q, w);
      }
   (void)first;
   (void)moving;
   return true;
}

// The read at step `read` goes before the step that waits for an earlier one's answer, and with it whatever it needs from in between.
bool
ResultSink::ahead(Function *func, Chain &c, size_t waiter, size_t read, const BarRegs &pending)
{
   std::vector<bool> moving(c.steps.size(), false);
   std::vector<size_t> cone;
   BarRegs need = c.steps[read].uses;
   if (c.steps[read].guard == -2 || need.hits(pending))
      return false;
   moving[read] = true;
   cone.push_back(read);
   for (size_t k = read; k-- > waiter;) {
      const Step &s = c.steps[k];
      if (!s.defs.hits(need))
         continue;
      if (k == waiter || s.uses.hits(pending) || s.defs.hits(pending) || s.guard == -2 || targ->getOpClass(s.insn->op) == OPCLASS_TEXTURE || s.insn->join || s.insn->fixed ||
          targ->getOpClass(s.insn->op) == OPCLASS_STORE || targ->getOpClass(s.insn->op) == OPCLASS_ATOMIC || targ->getOpClass(s.insn->op) == OPCLASS_SURFACE || targ->getOpClass(s.insn->op) == OPCLASS_LOAD)
         return false;
      moving[k] = true;
      cone.push_back(k);
      need.add(s.uses);
      if (cone.size() > 12)
         return false;
   }
   if (need.hits(pending))
      return false;
   std::sort(cone.begin(), cone.end());
   // What do they write that somebody they pass still reads, or writes himself?
   for (int turn = 0; turn < 12; ++turn) {
      int clash = -1;
      size_t whose = 0;
      for (size_t e = 0; e < cone.size() && clash < 0; ++e) {
         const Step &m = c.steps[cone[e]];
         for (size_t k = waiter; k < cone[e] && clash < 0; ++k) {
            const Step &x = c.steps[k];
            if (moving[k] || apart(x.guard, m.guard) || (!x.uses.hits(m.defs) && !x.defs.hits(m.defs)))
               continue;
            for (int i = 0; i < 265 && clash < 0; ++i)
               if (m.defs.has(i) && (x.uses.has(i) || x.defs.has(i))) {
                  clash = i;
                  whose = cone[e];
               }
         }
      }
      if (clash < 0)
         break;
      if (clash >= 255 || turn == 11)
         return false;
      // The range it belongs to: the widest that anybody behind reads or the writer itself writes at once.
      int base = clash, n = 1;
      for (int d = 0; c.steps[whose].insn->defExists(d); ++d) {
         const Value *v = c.steps[whose].insn->getDef(d)->rep();
         const int id = v->reg.data.id, m = MAX2(1, (v->reg.size + 3) / 4);
         if (v->reg.file == FILE_GPR && id <= clash && clash < id + m && m > n) {
            base = id;
            n = m;
         }
      }
      for (size_t e = 0; e < cone.size(); ++e) {
         if (cone[e] <= whose)
            continue;
         for (int q = 0; c.steps[cone[e]].insn->srcExists(q); ++q) {
            if (c.steps[cone[e]].insn->src(q).getFile() != FILE_GPR)
               continue;
            const Value *v = c.steps[cone[e]].insn->getSrc(q)->rep();
            const int id = v->reg.data.id, m = MAX2(1, (v->reg.size + 3) / 4);
            if (id <= clash && clash < id + m && m > n) {
               base = id;
               n = m;
            }
         }
      }
      // Every register of it has to come from those who move, each from one of them.
      std::vector<size_t> defs;
      for (int i = base; i < base + n; ++i) {
         size_t by = c.steps.size();
         for (size_t e = 0; e < cone.size(); ++e)
            if (c.steps[cone[e]].defs.has(i)) {
               if (by != c.steps.size())
                  return false;
               by = cone[e];
            }
         if (by == c.steps.size())
            return false;
         if (std::find(defs.begin(), defs.end(), by) == defs.end())
            defs.push_back(by);
      }
      std::sort(defs.begin(), defs.end());
      if (!elsewhere(func, c, whose, defs, base, n, moving, waiter))
         return false;
      read_(c);
   }
   Instruction *before = c.steps[waiter].insn;
   for (size_t e = 0; e < cone.size(); ++e) {
      Instruction *m = c.steps[cone[e]].insn;
      m->bb->remove(m);
      before->bb->insertBefore(before, m);
   }
   return true;
}

// A read of a texture that needs nothing of the ones before it is asked before anybody waits for those.
void
ResultSink::hoist(Function *func, Chain &c)
{
   BarRegs pending;
   int asked = 0;
   for (size_t j = 0; j < c.steps.size(); ++j) {
      const Step &s = c.steps[j];
      const bool tex = targ->getOpClass(s.insn->op) == OPCLASS_TEXTURE;
      if (pending.any() && !s.flow && (s.uses.hits(pending) || s.defs.hits(pending))) {
         bool did = false;
         for (size_t u = j + 1; u < c.steps.size() && u < j + 60 && asked < 8 && !did; ++u) {
            const Step &q = c.steps[u];
            if (q.flow || q.insn->op == OP_DISCARD || q.insn->op == OP_BAR || q.insn->op == OP_MEMBAR || targ->getOpClass(q.insn->op) == OPCLASS_STORE || targ->getOpClass(q.insn->op) == OPCLASS_ATOMIC ||
                (targ->getOpClass(q.insn->op) == OPCLASS_SURFACE))
               break;
            if (targ->getOpClass(q.insn->op) == OPCLASS_TEXTURE && !q.insn->join && ahead(func, c, j, u, pending))
               did = true;
         }
         if (did) {
            read_(c);
            --j; // from here on once more: what came before it, then it
            // (the steps put before it are gone through first)
            continue;
         }
         pending.clear();
         asked = 0;
      }
      if (tex) {
         pending.add(s.defs);
         ++asked;
      }
   }
}

// P3R change (fill): behind the register allocation nothing puts the instructions into another order. Every result of a fixed latency was waited for where it is needed first
// (six clocks for a register, 13 for a predicate) while others that need nothing of it stood further down: a third to a half of the clocks a group of pixels spends in the game's
// shaders. And they count: the same instructions with every pause two clocks longer took a quarter more time on the console.
//
// What an instruction may pass:
enum
{
   MOVES,    // whatever its registers let it
   READS,    // memory: not over what writes there, and not up over a KIL (dead pixels do not pay for it)
   WRITES,   // memory: in its order with all that read or write there, on its side of a KIL
   EXPORTS,  // an output: in its order with those it overlaps
   LANES,    // it looks at the other pixels or at who is alive: on its side of a KIL
   KILLS,
   PUSHES,   // SSY and the like: in their order, before the jump
   STAYS     // nothing passes it
};

static int
placeOf(const Instruction *insn)
{
   if (insn->join)
      return STAYS;
   switch (insn->op) {
   case OP_MOV: case OP_ADD: case OP_SUB: case OP_MUL: case OP_MAD: case OP_FMA: case OP_SAD: case OP_SHLADD: case OP_XMAD:
   case OP_ABS: case OP_NEG: case OP_NOT: case OP_AND: case OP_OR: case OP_XOR: case OP_SHL: case OP_SHR: case OP_MAX: case OP_MIN: case OP_SAT:
   case OP_CEIL: case OP_FLOOR: case OP_TRUNC: case OP_CVT: case OP_SET_AND: case OP_SET_OR: case OP_SET_XOR: case OP_SET: case OP_SELP: case OP_SLCT:
   case OP_RCP: case OP_RSQ: case OP_LG2: case OP_SIN: case OP_COS: case OP_EX2: case OP_SQRT: case OP_PRESIN: case OP_PREEX2:
   case OP_POPCNT: case OP_INSBF: case OP_EXTBF: case OP_BFIND: case OP_PERMT:
   case OP_AFETCH: case OP_PFETCH: case OP_LINTERP: case OP_PINTERP:
      return MOVES;
   case OP_LOAD:
      return insn->src(0).getFile() == FILE_MEMORY_CONST ? MOVES : READS;
   case OP_VFETCH:
      return insn->src(0).getFile() == FILE_SHADER_INPUT ? MOVES : EXPORTS;
   case OP_TEX: case OP_TXB: case OP_TXL: case OP_TXF: case OP_TXQ: case OP_TXD: case OP_TXG: case OP_TXLQ:
   case OP_SULDB: case OP_SULDP:
      return READS;
   case OP_STORE: case OP_ATOM: case OP_SUSTB: case OP_SUSTP: case OP_SUREDB: case OP_SUREDP:
      return WRITES;
   case OP_EXPORT:
      return EXPORTS;
   case OP_RDSV: case OP_PIXLD: case OP_SHFL: case OP_VOTE: case OP_QUADOP:
      return LANES;
   case OP_DISCARD:
      return KILLS;
   case OP_JOINAT: case OP_PREBREAK: case OP_PRECONT: case OP_PRERET:
      return PUSHES;
   default:
      return STAYS;
   }
}

// Does it matter which of the two comes first? (b stands behind a)
static bool
inOrder(const Instruction *a, const Instruction *b)
{
   const int p = placeOf(a), q = placeOf(b);
   if (p == MOVES || q == MOVES)
      return false;
   if (p == KILLS)
      return true;
   if (q == KILLS)
      return p != READS;
   if (p == PUSHES || q == PUSHES)
      return p == q;
   if (p == EXPORTS && q == EXPORTS) {
      if (a->src(0).getFile() != b->src(0).getFile() || a->src(0).isIndirect(0) || b->src(0).isIndirect(0) || a->src(0).isIndirect(1) || b->src(0).isIndirect(1))
         return true;
      const Storage &x = a->getSrc(0)->reg, &y = b->getSrc(0)->reg;
      return x.data.offset < y.data.offset + 16 && y.data.offset < x.data.offset + 16;
   }
   return (p == WRITES && (q == WRITES || q == READS)) || (p == READS && q == WRITES);
}

// About how long a result takes that comes when it comes.
int
ResultSink::slow(const Instruction *insn) const
{
   switch (targ->getOpClass(insn->op)) {
   case OPCLASS_TEXTURE:
   case OPCLASS_ATOMIC:
   case OPCLASS_SURFACE:
      return 200;
   case OPCLASS_LOAD:
      return insn->src(0).getFile() == FILE_MEMORY_GLOBAL || insn->src(0).getFile() == FILE_MEMORY_BUFFER ? 200 : 30;
   default:
      return 20;
   }
}

// How many clocks behind its writer may register reg be read?
int
ResultSink::between(const Step &w, const Step &r, int reg) const
{
   if (reg >= 256 && reg < 263)
      return 13;
   if (targ->isBarrierRequired(w.insn))
      return slow(w.insn);
   const int lat = targ->getLatency(w.insn);
   if (reg >= 255)
      return r.insn->asFlow() ? 13 : lat;
   return lat == 6 ? readsLate(targ, r.insn) : lat;
}

struct Fill
{
   int height, left;                        // the clocks from here to the end at least; how many before it are not placed yet
   std::vector<std::pair<int, int> > next;  // who comes behind it, how many clocks later at least
   Fill() : height(0), left(0) {}
};

static void
behind(std::vector<Fill> &f, int a, int b, int clocks)
{
   f[a].next.push_back(std::make_pair(b, clocks));
   ++f[b].left;
}

// The clock at which the end is reached in this order.
static int
clocksOf(const std::vector<Fill> &f, const std::vector<int> &order)
{
   std::vector<int> ready(f.size(), 0);
   int t = -1;
   for (size_t j = 0; j < order.size(); ++j) {
      const Fill &x = f[order[j]];
      t = MAX2(t + 1, ready[order[j]]);
      for (size_t e = 0; e < x.next.size(); ++e)
         ready[x.next[e].first] = MAX2(ready[x.next[e].first], t + x.next[e].second);
   }
   return MAX2(t + 1, ready[f.size() - 1]);
}

// The steps [from, to), nothing among them that nobody may pass, in the order in which they wait least: always the one with the longest way to the end of those that need not wait.
void
ResultSink::arrange(Chain &c, size_t from, size_t to)
{
   const int n = to - from;
   const Step *last = to < c.steps.size() ? &c.steps[to] : NULL;
   const bool jump = last && last->insn->asFlow() && last->insn->op != OP_EXIT;
   std::vector<Fill> f(n + 1); // the last: whoever stands behind them
   std::vector<std::vector<int> > writers(265), readers(265);
   std::vector<int> special;
   for (int k = 0; k < n; ++k) {
      const Step &s = c.steps[from + k];
      const bool held = targ->isBarrierRequired(s.insn);
      for (int i = 0; i < 265; ++i) {
         if (s.uses.has(i))
            for (size_t e = 0; e < writers[i].size(); ++e) {
               const Step &w = c.steps[from + writers[i][e]];
               if (i >= 255 || !apart(w.guard, s.guard)) // (a predicate is read on every lane by whoever runs under it)
                  behind(f, writers[i][e], k, between(w, s, i));
            }
         if (!s.defs.has(i))
            continue;
         for (size_t e = 0; e < writers[i].size(); ++e) {
            const Step &w = c.steps[from + writers[i][e]];
            if (i >= 255 || !apart(w.guard, s.guard))
               behind(f, writers[i][e], k, targ->isBarrierRequired(w.insn) ? slow(w.insn) : held ? 1 : MAX2(1, targ->getLatency(w.insn) - targ->getLatency(s.insn) + 1));
         }
         for (size_t e = 0; e < readers[i].size(); ++e) {
            const Step &w = c.steps[from + readers[i][e]];
            if (i >= 255 || !apart(w.guard, s.guard))
               behind(f, readers[i][e], k, targ->isBarrierRequired(w.insn) ? 20 : 1);
         }
      }
      for (int i = 0; i < 265; ++i) {
         if (s.uses.has(i))
            readers[i].push_back(k);
         if (s.defs.has(i)) {
            if (s.guard == -1) {
               writers[i].clear();
               readers[i].clear();
            }
            writers[i].push_back(k);
         }
      }
      if (placeOf(s.insn) != MOVES) {
         for (size_t e = 0; e < special.size(); ++e)
            if (inOrder(c.steps[from + special[e]].insn, s.insn))
               behind(f, special[e], k, 1);
         special.push_back(k);
      }
      // Behind the end everything is there: a jump takes six clocks itself.
      int rest = 1;
      for (int i = 0; i < 265; ++i)
         if (s.defs.has(i) && !(last && !jump))
            rest = MAX2(rest, i >= 256 && i < 263 ? (jump ? 7 : 13) : held ? 1 : jump ? targ->getLatency(s.insn) - 6 : targ->getLatency(s.insn));
      behind(f, k, n, rest);
      if (held && s.defs.any())
         f[k].height = slow(s.insn); // somebody waits for it later on
   }
   for (int i = 0; last && i < 265; ++i)
      if (last->uses.has(i))
         for (size_t e = 0; e < writers[i].size(); ++e)
            if (!apart(c.steps[from + writers[i][e]].guard, last->guard))
               behind(f, writers[i][e], n, last->insn->op == OP_EXIT && !targ->isBarrierRequired(c.steps[from + writers[i][e]].insn) ? 1 : between(c.steps[from + writers[i][e]], *last, i));

   for (int k = n; k-- > 0;)
      for (size_t e = 0; e < f[k].next.size(); ++e)
         f[k].height = MAX2(f[k].height, f[k].next[e].second + f[f[k].next[e].first].height);
   std::vector<int> order, free, as(n), ready(n + 1, 0), left(n + 1);
   for (int k = 0; k < n; ++k) {
      as[k] = k;
      left[k] = f[k].left;
      if (!left[k])
         free.push_back(k);
   }
   left[n] = n + 1; // (never)
   for (int t = 0; !free.empty(); ++t) {
      int best = -1;
      for (size_t e = 0; e < free.size(); ++e) {
         const int k = free[e];
         if (best < 0) {
            best = e;
            continue;
         }
         const int b = free[best], wk = MAX2(0, ready[k] - t), wb = MAX2(0, ready[b] - t);
         if (wk != wb ? wk < wb : f[k].height != f[b].height ? f[k].height > f[b].height : k < b)
            best = e;
      }
      const int k = free[best];
      free.erase(free.begin() + best);
      t = MAX2(t, ready[k]);
      order.push_back(k);
      for (size_t e = 0; e < f[k].next.size(); ++e) {
         const int q = f[k].next[e].first;
         ready[q] = MAX2(ready[q], t + f[k].next[e].second);
         if (q < n && --left[q] == 0)
            free.push_back(q);
      }
   }
   assert((int)order.size() == n);
   if ((int)order.size() != n || clocksOf(f, order) >= clocksOf(f, as))
      return;

   // Every block keeps as many as it had.
   std::vector<Instruction *> was(n);
   std::vector<BasicBlock *> place(n);
   for (int k = 0; k < n; ++k) {
      was[k] = c.steps[from + k].insn;
      place[k] = was[k]->bb;
   }
   for (int k = 0; k < n; ++k)
      place[k]->remove(was[k]);
   for (int k = 0; k < n; ++k) {
      if (last && last->insn->bb == place[k])
         place[k]->insertBefore(last->insn, was[order[k]]);
      else
         place[k]->insertTail(was[order[k]]);
   }
}

void
ResultSink::fill(Chain &c)
{
   for (size_t from = 0, to = 0; from < c.steps.size(); from = to + 1) {
      for (to = from; to < c.steps.size() && placeOf(c.steps[to].insn) != STAYS;)
         ++to;
      if (to > from + 1)
         arrange(c, from, to);
   }
}

// P3R change (spread): the register allocation takes the lowest free register again and again, so that nearly every instruction writes over what one just before it still reads, and
// nothing can be put before anything. Here every value that lives and dies within a chain goes to the registers that have been left alone the longest: as many as the program has
// anyway, or 32, which cost nothing (16 groups of pixels to a scheduler have room for 32 each). UAM_SPREAD=0: not at all; UAM_SPREAD=n: at most n registers.
struct Life             // what a register holds from one writer to its last reader; places: 2 k for what step k reads, 2 k + 1 for what it writes
{
   int reg, from, to, up; // up: whom it goes with (itself: the first of its company)
   bool fixed;
};

static int
company(std::vector<Life> &l, int i)
{
   while (l[i].up != i)
      i = l[i].up = l[l[i].up].up;
   return i;
}

bool
ResultSink::spread(Function *func, Chain &c)
{
   const char *env = getenv("UAM_SPREAD");
   // (a scheduler hands registers out by eights: what is left of the last eight costs nothing either)
   const int n = c.steps.size(), limit = env ? atoi(env) : 32, most = MAX2((((int)func->getProgram()->maxGPR + 8) & ~7) - 1, limit - 1);
   if (n < 8 || limit <= 0 || most > 254)
      return false;
   std::vector<Life> life;
   std::vector<std::vector<int> > of(255); // a register's lives in their order
   std::vector<std::vector<std::pair<int, int> > > read(n), written(n); // of each step: register, its life
   for (int i = 0; i < 255; ++i) {
      int now = -1;
      if (c.in.has(i)) {
         const Life x = { i, -1, -1, (int)life.size(), true };
         now = life.size();
         life.push_back(x);
         of[i].push_back(now);
      }
      for (int k = 0; k < n; ++k) {
         const Step &s = c.steps[k];
         if (s.uses.has(i)) {
            if (now < 0) { // (never written: whatever it is, it stays)
               const Life x = { i, -1, -1, (int)life.size(), true };
               now = life.size();
               life.push_back(x);
               of[i].push_back(now);
            }
            life[now].to = MAX2(life[now].to, 2 * k);
            life[now].fixed = life[now].fixed || s.flow || placeOf(s.insn) == STAYS;
            read[k].push_back(std::make_pair(i, now));
         }
         if (!s.defs.has(i))
            continue;
         if (now < 0 || s.guard == -1 || dead(c, k, i)) {
            const Life x = { i, 2 * k + 1, 2 * k + 1, (int)life.size(), false };
            now = life.size();
            life.push_back(x);
            of[i].push_back(now);
         }
         life[now].to = MAX2(life[now].to, 2 * k + 1);
         life[now].fixed = life[now].fixed || s.flow || placeOf(s.insn) == STAYS || s.insn->subOp == NV50_IR_SUBOP_MOV_FINAL;
         written[k].push_back(std::make_pair(i, now));
      }
      if (now >= 0 && c.out.has(i)) {
         life[now].fixed = true;
         life[now].to = 2 * n;
      }
   }
   // Who has to stay side by side: what one operand holds.
   std::vector<int> wide(life.size(), 1);
   for (int k = 0; k < n; ++k) {
      const Instruction *insn = c.steps[k].insn;
      for (int turn = 0; turn < 2; ++turn)
         for (int q = 0; turn ? insn->defExists(q) : insn->srcExists(q); ++q) {
            const Value *v = turn ? insn->getDef(q)->rep() : insn->getSrc(q)->rep();
            if ((turn ? insn->def(q).getFile() : insn->src(q).getFile()) != FILE_GPR || v->reg.data.id < 0 || v->reg.data.id >= 255)
               continue;
            const int id = v->reg.data.id, m = MAX2(1, (v->reg.size + 3) / 4);
            const std::vector<std::pair<int, int> > &w = turn ? written[k] : read[k];
            int first = -1;
            for (size_t e = 0; e < w.size(); ++e)
               if (w[e].first >= id && w[e].first < id + m) {
                  const int x = company(life, w[e].second);
                  if (first < 0) {
                     first = x;
                  } else
                  if (x != first) {
                     life[x].up = first;
                     life[first].fixed = life[first].fixed || life[x].fixed;
                     wide[first] = MAX2(wide[first], wide[x]);
                  }
                  first = company(life, first);
               }
            if (first >= 0)
               wide[first] = MAX2(wide[first], m > 2 ? 4 : m);
         }
      if (tied(insn)) { // its third source and its result are one register
         const int id = insn->getDef(0)->rep()->reg.data.id;
         int a = -1, b = -1;
         for (size_t e = 0; e < read[k].size(); ++e)
            a = read[k][e].first == id ? read[k][e].second : a;
         for (size_t e = 0; e < written[k].size(); ++e)
            b = written[k][e].first == id ? written[k][e].second : b;
         if (a >= 0 && b >= 0 && (a = company(life, a)) != (b = company(life, b))) {
            life[b].up = a;
            life[a].fixed = life[a].fixed || life[b].fixed;
            wide[a] = MAX2(wide[a], wide[b]);
         }
      }
   }
   std::vector<std::vector<int> > members(life.size());
   for (size_t i = 0; i < life.size(); ++i)
      members[company(life, i)].push_back(i);
   // Where nobody else is: the ones that stay first, then the others as they come.
   std::vector<std::vector<std::pair<int, int> > > busy(255);
   std::vector<std::pair<int, int> > order;
   for (size_t i = 0; i < life.size(); ++i) {
      if (life[i].up != (int)i)
         continue;
      int first = 1 << 28;
      for (size_t e = 0; e < members[i].size(); ++e) {
         const Life &x = life[members[i][e]];
         first = MIN2(first, x.from);
         if (life[i].fixed)
            busy[x.reg].push_back(std::make_pair(x.from, x.to));
      }
      if (!life[i].fixed)
         order.push_back(std::make_pair(first, (int)i));
   }
   std::sort(order.begin(), order.end());
   std::vector<int> shift(life.size(), 0);
   bool any = false;
   for (size_t o = 0; o < order.size(); ++o) {
      const std::vector<int> &m = members[order[o].second];
      const int step = wide[order[o].second];
      int low = 255, high = 0, best = 0, bestGap = -1;
      for (size_t e = 0; e < m.size(); ++e) {
         low = MIN2(low, life[m[e]].reg);
         high = MAX2(high, life[m[e]].reg);
      }
      for (int d = -(low / step) * step; high + d <= most; d += step) {
         int gap = 400;
         for (size_t e = 0; e < m.size() && gap >= 0; ++e) {
            const Life &x = life[m[e]];
            const std::vector<std::pair<int, int> > &b = busy[x.reg + d];
            for (size_t q = 0; q < b.size() && gap >= 0; ++q) {
               if (b[q].first <= x.to && x.from <= b[q].second)
                  gap = -1;
               else
                  gap = MIN2(gap, b[q].second < x.from ? x.from - b[q].second : b[q].first - x.to);
            }
         }
         if (gap > bestGap) {
            bestGap = gap;
            best = d;
         }
      }
      if (bestGap < 0)
         return false; // (no room that way: everything stays as it is)
      shift[order[o].second] = best;
      any = any || best;
      for (size_t e = 0; e < m.size(); ++e)
         busy[life[m[e]].reg + best].push_back(std::make_pair(life[m[e]].from, life[m[e]].to));
   }
   if (!any)
      return false;
   int top = func->getProgram()->maxGPR;
   for (int k = 0; k < n; ++k) {
      Instruction *insn = c.steps[k].insn;
      for (int turn = 0; turn < 2; ++turn)
         for (int q = 0; turn ? insn->defExists(q) : insn->srcExists(q); ++q) {
            const Value *v = turn ? insn->getDef(q)->rep() : insn->getSrc(q)->rep();
            if ((turn ? insn->def(q).getFile() : insn->src(q).getFile()) != FILE_GPR || v->reg.data.id < 0 || v->reg.data.id >= 255)
               continue;
            const std::vector<std::pair<int, int> > &w = turn ? written[k] : read[k];
            int d = 0;
            for (size_t e = 0; e < w.size(); ++e)
               if (w[e].first == v->reg.data.id)
                  d = shift[company(life, w[e].second)];
            if (!d)
               continue;
            LValue *x = new_LValue(func, FILE_GPR);
            x->reg.size = v->reg.size;
            x->reg.data.id = v->reg.data.id + d;
            top = MAX2(top, x->reg.data.id + MAX2(1, (int)(v->reg.size + 3) / 4) - 1);
            if (turn)
               insn->setDef(q, x);
            else
               insn->setSrc(q, x);
         }
   }
   func->getProgram()->maxGPR = top;
   return true;
}

// P3R change (pack): a scheduler of the card has room for 512 registers of a group of pixels: 16 groups of a shader with 32, 9 of one with 56. Most of the game's pixel shaders take 41 to
// 64. The allocator gives hardly more than are alive at once in the order it is given; that order is the source's, cut into blocks by every `if`, and by now most of those are gone
// (instructions under a predicate), and what followed one another in the text can stand in an order that lets go of values sooner.
//
// So: the instructions of every chain from the last to the first, always the one that asks for the fewest registers more than it lets go of; then every value, over the whole program,
// to the lowest place where nobody else is at the time. Kept only if it comes to `goal`. The order for the clocks comes after that (spread, fill). UAM_PACK=0: not at all.
struct Kept             // a value: one register from its first writer to its last reader within a chain, places as in Life
{
   int chain, reg, from, to, up;
   bool fixed;
};

static int
bond(std::vector<Kept> &l, int i)
{
   while (l[i].up != i)
      i = l[i].up = l[l[i].up].up;
   return i;
}

static void
unite(std::vector<Kept> &l, std::vector<int> &wide, int a, int b)
{
   a = bond(l, a);
   b = bond(l, b);
   if (a == b)
      return;
   l[b].up = a;
   l[a].fixed = l[a].fixed || l[b].fixed;
   wide[a] = MAX2(wide[a], wide[b]);
}

// The steps [from, to) in an order with few values alive; live: behind them, then before them.
void
ResultSink::leaner(const Chain &c, size_t from, size_t to, const std::vector<std::vector<std::pair<int, int> > > &read, const std::vector<std::vector<std::pair<int, int> > > &written,
                   const std::vector<int> &first, const std::vector<int> &stay, std::vector<char> &live, std::vector<int> &order) const
{
   const int n = to - from;
   std::vector<std::vector<int> > needs(n);
   std::vector<int> behind(n, 0);
   struct Edge
   {
      static void add(std::vector<std::vector<int> > &needs, std::vector<int> &behind, int before, int after)
      {
         if (before == after || std::find(needs[after].begin(), needs[after].end(), before) != needs[after].end())
            return;
         needs[after].push_back(before);
         ++behind[before];
      }
   };
   std::map<int, std::vector<int> > writers, readers; // by value; predicates and flags: by -1 - register; values that have to follow one another in one place: by -1000 - `stay`
   std::vector<int> special;
   for (int k = 0; k < n; ++k) {
      const Step &s = c.steps[from + k];
      std::vector<int> in, out;
      std::vector<char> whole;
      for (size_t e = 0; e < read[from + k].size(); ++e) {
         in.push_back(read[from + k][e].second);
         if (stay[read[from + k][e].second])
            in.push_back(-1000 - stay[read[from + k][e].second]);
      }
      for (size_t e = 0; e < written[from + k].size(); ++e) {
         out.push_back(written[from + k][e].second);
         whole.push_back(0);
         if (stay[written[from + k][e].second]) { // (two values may both have to be in this register, one after the other)
            out.push_back(-1000 - stay[written[from + k][e].second]);
            whole.push_back(s.guard == -1);
         }
      }
      for (int i = 255; i < 265; ++i) {
         if (s.uses.has(i))
            in.push_back(-1 - i);
         if (s.defs.has(i)) {
            out.push_back(-1 - i);
            whole.push_back(s.guard == -1);
         }
      }
      for (size_t e = 0; e < in.size(); ++e) {
         const std::vector<int> &w = writers[in[e]];
         for (size_t q = 0; q < w.size(); ++q)
            if ((in[e] <= -256 && in[e] >= -265) || !apart(c.steps[from + w[q]].guard, s.guard)) // (a predicate is read on every lane by whoever runs under it)
               Edge::add(needs, behind, w[q], k);
      }
      for (size_t e = 0; e < out.size(); ++e) {
         const std::vector<int> &w = writers[out[e]], &x = readers[out[e]];
         for (size_t q = 0; q < w.size(); ++q) // (the first writer stays the first: a value begins with it)
            if ((out[e] <= -256 && out[e] >= -265) || !apart(c.steps[from + w[q]].guard, s.guard) || (out[e] >= 0 && first[out[e]] == (int)from + w[q]))
               Edge::add(needs, behind, w[q], k);
         for (size_t q = 0; q < x.size(); ++q)
            if ((out[e] <= -256 && out[e] >= -265) || !apart(c.steps[from + x[q]].guard, s.guard))
               Edge::add(needs, behind, x[q], k);
      }
      for (size_t e = 0; e < in.size(); ++e)
         readers[in[e]].push_back(k);
      for (size_t e = 0; e < out.size(); ++e) {
         if (whole[e]) {
            writers[out[e]].clear();
            readers[out[e]].clear();
         }
         writers[out[e]].push_back(k);
      }
      if (placeOf(s.insn) != MOVES) {
         for (size_t e = 0; e < special.size(); ++e)
            if (inOrder(c.steps[from + special[e]].insn, s.insn))
               Edge::add(needs, behind, special[e], k);
         special.push_back(k);
      }
   }
   std::vector<int> free, back;
   for (int k = 0; k < n; ++k)
      if (!behind[k])
         free.push_back(k);
   while (!free.empty()) {
      int pick = -1, pickCost = 0;
      for (size_t e = 0; e < free.size(); ++e) {
         const int k = from + free[e];
         int cost = 0;
         for (size_t q = 0; q < read[k].size(); ++q)
            cost += live[read[k][q].second] ? 0 : 1;
         for (size_t q = 0; q < written[k].size(); ++q)
            cost -= live[written[k][q].second] && first[written[k][q].second] == k ? 1 : 0;
         if (pick < 0 || cost < pickCost || (cost == pickCost && free[e] > free[pick])) {
            pick = e;
            pickCost = cost;
         }
      }
      const int k = free[pick];
      free.erase(free.begin() + pick);
      back.push_back(from + k);
      for (size_t q = 0; q < written[from + k].size(); ++q)
         if (first[written[from + k][q].second] == (int)from + k)
            live[written[from + k][q].second] = 0;
      for (size_t q = 0; q < read[from + k].size(); ++q)
         live[read[from + k][q].second] = 1;
      for (size_t e = 0; e < needs[k].size(); ++e)
         if (--behind[needs[k][e]] == 0)
            free.push_back(needs[k][e]);
   }
   assert((int)back.size() == n);
   order.insert(order.end(), back.rbegin(), back.rend());
}

bool
ResultSink::pack(Function *func, int goal)
{
   typedef std::vector<std::vector<std::pair<int, int> > > Refs; // of each step: register, its value
   std::vector<Kept> life;
   std::vector<Refs> read(chains.size()), written(chains.size());
   std::vector<std::vector<int> > begins(chains.size(), std::vector<int>(255, -1)), ends_(chains.size(), std::vector<int>(255, -1));
   std::vector<int> first; // the step that begins a value, or -1
   for (size_t k = 0; k < chains.size(); ++k) {
      const Chain &c = chains[k];
      const int n = c.steps.size();
      read[k].resize(n);
      written[k].resize(n);
      for (int i = 0; i < 255; ++i) {
         int now = -1;
         if (c.in.has(i)) {
            const Kept x = { (int)k, i, -1, -1, (int)life.size(), false };
            now = begins[k][i] = life.size();
            life.push_back(x);
            first.push_back(-1);
         }
         for (int j = 0; j < n; ++j) {
            const Step &s = c.steps[j];
            const bool stays = s.flow || placeOf(s.insn) == STAYS;
            if (s.uses.has(i)) {
               if (now < 0)
                  return false; // (read, and never written)
               life[now].to = MAX2(life[now].to, 2 * j);
               life[now].fixed = life[now].fixed || stays;
               read[k][j].push_back(std::make_pair(i, now));
            }
            if (!s.defs.has(i))
               continue;
            if (now < 0 || s.guard == -1 || dead(c, j, i)) {
               const Kept x = { (int)k, i, 2 * j + 1, 2 * j + 1, (int)life.size(), false };
               now = life.size();
               life.push_back(x);
               first.push_back(j);
            }
            life[now].to = MAX2(life[now].to, 2 * j + 1);
            life[now].fixed = life[now].fixed || stays || s.insn->subOp == NV50_IR_SUBOP_MOV_FINAL;
            written[k][j].push_back(std::make_pair(i, now));
         }
         if (now >= 0 && c.out.has(i)) {
            life[now].to = 2 * n;
            ends_[k][i] = now;
         }
      }
   }
   std::vector<int> wide(life.size(), 1);
   for (size_t k = 0; k < chains.size(); ++k) {
      // what goes from one chain on to the next is one value
      for (size_t b = 0; b < chains[k].bbs.size(); ++b)
         for (Graph::EdgeIterator ei = chains[k].bbs[b]->cfg.outgoing(); !ei.end(); ei.next()) {
            const int q = chainOf[BasicBlock::get(ei.getNode())];
            if (q == (int)k && BasicBlock::get(ei.getNode()) != chains[k].bbs[0])
               continue;
            for (int i = 0; i < 255; ++i)
               if (chains[q].in.has(i)) {
                  if (ends_[k][i] < 0)
                     return false;
                  unite(life, wide, ends_[k][i], begins[q][i]);
               }
         }
      // what one operand holds stays side by side
      for (size_t j = 0; j < chains[k].steps.size(); ++j) {
         const Instruction *insn = chains[k].steps[j].insn;
         for (int turn = 0; turn < 2; ++turn)
            for (int q = 0; turn ? insn->defExists(q) : insn->srcExists(q); ++q) {
               const Value *v = turn ? insn->getDef(q)->rep() : insn->getSrc(q)->rep();
               if ((turn ? insn->def(q).getFile() : insn->src(q).getFile()) != FILE_GPR || v->reg.data.id < 0 || v->reg.data.id >= 255)
                  continue;
               const int id = v->reg.data.id, m = MAX2(1, (v->reg.size + 3) / 4);
               const std::vector<std::pair<int, int> > &w = turn ? written[k][j] : read[k][j];
               int one = -1;
               for (size_t e = 0; e < w.size(); ++e)
                  if (w[e].first >= id && w[e].first < id + m) {
                     if (one >= 0)
                        unite(life, wide, one, w[e].second);
                     one = w[e].second;
                  }
               if (one >= 0) {
                  const int x = bond(life, one);
                  wide[x] = MAX2(wide[x], m > 2 ? 4 : m);
               }
            }
         if (tied(insn)) {
            const int id = insn->getDef(0)->rep()->reg.data.id;
            int a = -1, b = -1;
            for (size_t e = 0; e < read[k][j].size(); ++e)
               a = read[k][j][e].first == id ? read[k][j][e].second : a;
            for (size_t e = 0; e < written[k][j].size(); ++e)
               b = written[k][j][e].first == id ? written[k][j][e].second : b;
            if (a >= 0 && b >= 0)
               unite(life, wide, a, b);
         }
      }
   }

   // The order of each chain.
   // Two that keep their register may both be in it, and so may two parts of one value that goes round or on through other chains: one after the other, as they were.
   std::vector<int> stay(life.size(), 0);
   std::map<std::pair<std::pair<int, int>, int>, int> met; // chain, register, company: how many
   for (size_t i = 0; i < life.size(); ++i)
      ++met[std::make_pair(std::make_pair(life[i].chain, life[i].reg), bond(life, i))];
   for (size_t i = 0; i < life.size(); ++i) {
      const int b = bond(life, i);
      if (life[b].fixed)
         stay[i] = 1 + life[i].reg;
      else
      if (met[std::make_pair(std::make_pair(life[i].chain, life[i].reg), b)] > 1)
         stay[i] = 256 + b * 256 + life[i].reg;
   }
   std::vector<std::vector<int> > order(chains.size());
   for (size_t k = 0; k < chains.size(); ++k) {
      const Chain &c = chains[k];
      std::vector<char> live(life.size(), 0);
      for (int i = 0; i < 255; ++i)
         if (ends_[k][i] >= 0)
            live[ends_[k][i]] = 1;
      std::vector<std::vector<int> > parts; // from the last to the first
      for (size_t to = c.steps.size(); to > 0;) {
         size_t from = to;
         while (from > 0 && !c.steps[from - 1].flow && placeOf(c.steps[from - 1].insn) != STAYS)
            --from;
         parts.push_back(std::vector<int>());
         if (from < to)
            leaner(c, from, to, read[k], written[k], first, stay, live, parts.back());
         to = from;
         if (to > 0) { // the one that stays
            --to;
            parts.push_back(std::vector<int>(1, (int)to));
            for (size_t q = 0; q < written[k][to].size(); ++q)
               if (first[written[k][to][q].second] == (int)to)
                  live[written[k][to][q].second] = 0;
            for (size_t q = 0; q < read[k][to].size(); ++q)
               live[read[k][to][q].second] = 1;
         }
      }
      for (size_t p = parts.size(); p-- > 0;)
         order[k].insert(order[k].end(), parts[p].begin(), parts[p].end());
      if (getenv("UAM_PACK") && atoi(getenv("UAM_PACK")) & 2) // (a test's: the order as it was)
         std::sort(order[k].begin(), order[k].end());
   }

   // Where every value begins and ends in that order.
   for (size_t i = 0; i < life.size(); ++i) {
      if (life[i].from >= 0)
         life[i].from = 1 << 28;
      if (life[i].to != 2 * (int)chains[life[i].chain].steps.size())
         life[i].to = -1;
   }
   for (size_t k = 0; k < chains.size(); ++k)
      for (size_t p = 0; p < order[k].size(); ++p) {
         const int j = order[k][p];
         for (size_t q = 0; q < read[k][j].size(); ++q)
            life[read[k][j][q].second].to = MAX2(life[read[k][j][q].second].to, 2 * (int)p);
         for (size_t q = 0; q < written[k][j].size(); ++q) {
            Kept &x = life[written[k][j][q].second];
            x.from = MIN2(x.from, 2 * (int)p + 1);
            x.to = MAX2(x.to, 2 * (int)p + 1);
         }
      }

   // Places: whoever cannot move first, then those who reach over several chains and the wide ones, then as they come.
   std::vector<std::vector<int> > members(life.size());
   for (size_t i = 0; i < life.size(); ++i)
      members[bond(life, i)].push_back(i);
   std::vector<std::vector<std::vector<std::pair<int, int> > > > busy(chains.size(), std::vector<std::vector<std::pair<int, int> > >(255));
   std::vector<std::pair<std::pair<int, int>, int> > todo;
   for (size_t i = 0; i < life.size(); ++i) {
      if (life[i].up != (int)i)
         continue;
      if (life[i].fixed) {
         for (size_t e = 0; e < members[i].size(); ++e)
            busy[life[members[i][e]].chain][life[members[i][e]].reg].push_back(std::make_pair(life[members[i][e]].from, life[members[i][e]].to));
         continue;
      }
      std::set<int> over;
      int from = 1 << 28, long_ = 0;
      for (size_t e = 0; e < members[i].size(); ++e) {
         const Kept &x = life[members[i][e]];
         over.insert(x.chain);
         from = MIN2(from, x.from);
         long_ += x.to - x.from;
      }
      todo.push_back(std::make_pair(std::make_pair(over.size() > 1 ? -(int)over.size() * 100000 - long_ : 0, over.size() > 1 ? 0 : life[members[i][0]].chain * 100000 + from), (int)i));
   }
   std::sort(todo.begin(), todo.end());
   std::vector<int> shift(life.size(), 0);
   int top = 0;
   for (size_t i = 0; i < life.size(); ++i)
      if (life[bond(life, i)].fixed)
         top = MAX2(top, life[i].reg);
   if (getenv("UAM_PACK") && atoi(getenv("UAM_PACK")) & 4) // (a test's: only the order)
      todo.clear();
   for (size_t o = 0; o < todo.size(); ++o) {
      const std::vector<int> &m = members[todo[o].second];
      const int step = wide[todo[o].second];
      int low = 255, high = 0, found = 1 << 28;
      for (size_t e = 0; e < m.size(); ++e) {
         low = MIN2(low, life[m[e]].reg);
         high = MAX2(high, life[m[e]].reg);
      }
      for (int d = -(low / step) * step; high + d < goal && found == 1 << 28; d += step) {
         bool ok = true;
         for (size_t e = 0; e < m.size() && ok; ++e) {
            const Kept &x = life[m[e]];
            const std::vector<std::pair<int, int> > &b = busy[x.chain][x.reg + d];
            for (size_t q = 0; q < b.size() && ok; ++q)
               ok = b[q].second < x.from || x.to < b[q].first;
         }
         if (ok)
            found = d;
      }
      if (found == 1 << 28)
         return false;
      shift[todo[o].second] = found;
      top = MAX2(top, high + found);
      for (size_t e = 0; e < m.size(); ++e)
         busy[life[m[e]].chain][life[m[e]].reg + found].push_back(std::make_pair(life[m[e]].from, life[m[e]].to));
   }
   if (top >= goal)
      return false;

   for (size_t k = 0; k < chains.size(); ++k) {
      Chain &c = chains[k];
      for (size_t j = 0; j < c.steps.size(); ++j) {
         Instruction *insn = c.steps[j].insn;
         for (int turn = 0; turn < 2; ++turn)
            for (int q = 0; turn ? insn->defExists(q) : insn->srcExists(q); ++q) {
               const Value *v = turn ? insn->getDef(q)->rep() : insn->getSrc(q)->rep();
               if ((turn ? insn->def(q).getFile() : insn->src(q).getFile()) != FILE_GPR || v->reg.data.id < 0 || v->reg.data.id >= 255)
                  continue;
               const std::vector<std::pair<int, int> > &w = turn ? written[k][j] : read[k][j];
               int d = 0;
               for (size_t e = 0; e < w.size(); ++e)
                  if (w[e].first == v->reg.data.id)
                     d = shift[bond(life, w[e].second)];
               if (!d)
                  continue;
               LValue *x = new_LValue(func, FILE_GPR);
               x->reg.size = v->reg.size;
               x->reg.data.id = v->reg.data.id + d;
               if (turn)
                  insn->setDef(q, x);
               else
                  insn->setSrc(q, x);
            }
      }
      // the blocks keep as many as they had, and the ones that stay their places
      const int n = c.steps.size();
      std::vector<Instruction *> was(n);
      std::vector<BasicBlock *> place(n);
      for (int j = 0; j < n; ++j) {
         was[j] = c.steps[j].insn;
         place[j] = was[j]->bb;
      }
      for (int j = 0; j < n; ++j)
         place[j]->remove(was[j]);
      for (int j = 0; j < n; ++j)
         place[j]->insertTail(was[order[k][j]]);
      read_(c);
      c.in.clear();
      c.out.clear();
   }
   live();
   func->getProgram()->maxGPR = top;
   return true;
}

void
ResultSink::run(Function *func)
{
   const char *env = getenv("UAM_SINK");
   if (env && atoi(env) == 0)
      return;

   // The outputs by their places, not only by the copies into them (MOV_FINAL): a value that was reckoned in its place from the start has no copy any more.
   const Program *prog = func->getProgram();
   if (prog->getType() == Program::TYPE_FRAGMENT) {
      const struct nv50_ir_prog_info *info = prog->driver;
      if (!info)
         return;
      for (int i = 0; i < info->numOutputs; ++i)
         for (int q = 0; q < 4; ++q)
            if ((info->out[i].sn == TGSI_SEMANTIC_COLOR || (i == info->io.sampleMask && q == 0) || (i == info->io.fragDepth && q == 2)) && info->out[i].slot[q] < 255)
               ends.set(info->out[i].slot[q]);
   }

   std::vector<BasicBlock *> order;
   for (IteratorRef it = func->cfg.iteratorCFG(); !it->end(); it->next())
      order.push_back(BasicBlock::get(*it));
   for (size_t k = 0; k < order.size(); ++k)
      for (Instruction *insn = order[k]->getEntry(); insn; insn = insn->next) {
         if (insn->op == OP_CALL)
            return;
         if (insn->subOp == NV50_IR_SUBOP_MOV_FINAL && insn->op == OP_MOV && insn->defExists(0))
            ends.add(insn->getDef(0));
      }
   // Blocks that lie one behind the other and are entered from each other alone.
   for (size_t k = 0; k < order.size(); ++k) {
      bool same = k > 0 && fallsThrough(order[k - 1], order[k]) && !(order[k - 1]->getExit() && order[k - 1]->getExit()->asFlow() && order[k - 1]->getExit()->op != OP_BRA);
      if (same && order[k - 1]->getExit() && order[k - 1]->getExit()->asFlow() && order[k - 1]->getExit()->predSrc >= 0)
         same = false;
      for (Graph::EdgeIterator ei = order[k]->cfg.incident(); same && !ei.end(); ei.next()) {
         const BasicBlock *q = BasicBlock::get(ei.getNode());
         if (ei.getType() == Graph::Edge::BACK || chainOf.find(q) == chainOf.end() || chainOf[q] != (int)chains.size() - 1)
            same = false;
      }
      if (!same)
         chains.push_back(Chain());
      chains.back().bbs.push_back(order[k]);
      chainOf[order[k]] = (int)chains.size() - 1;
   }
   for (size_t k = 0; k < chains.size(); ++k)
      read_(chains[k]);
   live();
   if (filling() && (!getenv("UAM_PACK") || atoi(getenv("UAM_PACK"))))
      for (int goal = ((func->getProgram()->maxGPR + 8) & ~7) - 8; goal >= 32 && pack(func, goal); goal -= 8);
   for (size_t k = 0; k < chains.size(); ++k) {
      Chain &c = chains[k];
      for (size_t j = 0; j < c.steps.size(); ++j)
         for (int d = 0; j < c.steps.size() && targ->getOpClass(c.steps[j].insn->op) == OPCLASS_TEXTURE && c.steps[j].insn->defExists(d); ++d)
            if (one(func, c, j, d))
               read_(c); // (what is alive at its ends has not changed)
      if (!getenv("UAM_AHEAD") || atoi(getenv("UAM_AHEAD")))
         hoist(func, c);
      if (filling()) {
         read_(c);
         if (spread(func, c))
            read_(c);
         fill(c);
      }
   }
}

/*******************************************************************************
 * main
 ******************************************************************************/

void
CodeEmitterGM107::prepareEmission(Function *func)
{
   ResultSink(targGM107).run(func);
   SchedDataCalculatorGM107 sched(targGM107);
   CodeEmitter::prepareEmission(func);
   sched.run(func, true, true);
}

static inline uint32_t sizeToBundlesGM107(uint32_t size)
{
   return (size + 23) / 24;
}

void
CodeEmitterGM107::prepareEmission(Program *prog)
{
   for (ArrayList::Iterator fi = prog->allFuncs.iterator();
        !fi.end(); fi.next()) {
      Function *func = reinterpret_cast<Function *>(fi.get());
      func->binPos = prog->binSize;
      prepareEmission(func);

      // adjust sizes & positions for schedulding info:
      if (prog->getTarget()->hasSWSched) {
         uint32_t adjPos = func->binPos;
         BasicBlock *bb = NULL;
         for (int i = 0; i < func->bbCount; ++i) {
            bb = func->bbArray[i];
            int32_t adjSize = bb->binSize;
            if (adjPos % 32) {
               adjSize -= 32 - adjPos % 32;
               if (adjSize < 0)
                  adjSize = 0;
            }
            adjSize = bb->binSize + sizeToBundlesGM107(adjSize) * 8;
            bb->binPos = adjPos;
            bb->binSize = adjSize;
            adjPos += adjSize;
         }
         if (bb)
            func->binSize = adjPos - func->binPos;
      }

      prog->binSize += func->binSize;
   }
}

CodeEmitterGM107::CodeEmitterGM107(const TargetGM107 *target)
   : CodeEmitter(target),
     targGM107(target),
     writeIssueDelays(target->hasSWSched)
{
   code = NULL;
   codeSize = codeSizeLimit = 0;
   relocInfo = NULL;
}

CodeEmitter *
TargetGM107::createCodeEmitterGM107(Program::Type type)
{
   CodeEmitterGM107 *emit = new CodeEmitterGM107(this);
   emit->setProgramType(type);
   return emit;
}

} // namespace nv50_ir

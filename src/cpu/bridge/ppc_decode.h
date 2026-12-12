#pragma once

#include "common.h"

namespace bridgeppc {

// A normalized 32-bit PowerPC instruction. The decode step is deliberately
// separate from execution so the interpreter and the ARM64 translation
// backend share one definition of the instruction stream.
enum class Op : u16 {
  invalid,

  addi, addis, addic, addic_rc, subfic, mulli,
  add, addc, adde, addme, addze,
  subf, subfc, subfe, subfme, subfze,
  neg, mullw, mulhw, mulhwu, divw, divwu,

  ori, oris, xori, xoris, andi_rc, andis_rc,
  logic_and, logic_andc, logic_nand, logic_or, logic_orc,
  logic_nor, logic_xor, logic_eqv,
  extsb, extsh, cntlzw,

  rlwimi, rlwinm, rlwnm, slw, srw, sraw, srawi,

  cmp, cmpl, cmpi, cmpli,
  b, bc, bclr, bcctr,
  crand, cror, crnand, crxor, crnor, creqv, crandc, crorc,
  mcrf, mfcr, mtcrf, mfspr, mtspr, mftb,

  lbz, lbzu, lbzx, lbzux,
  lhz, lhzu, lhzx, lhzux,
  lha, lhau, lhax, lhaux,
  lwz, lwzu, lwzx, lwzux, lmw,
  lhbrx, lwbrx,
  stb, stbu, stbx, stbux,
  sth, sthu, sthx, sthux,
  stw, stwu, stwx, stwux, stmw,
  sthbrx, stwbrx,
  lwarx, stwcx,
  lswi, lswx, stswi, stswx,

  sc, tw, twi,
  sync, eieio, isync,
  dcbf, dcbst, dcbt, dcbtst, dcbz, icbi,
  dst, dstst, dss,

  lfs, lfsu, lfsx, lfsux, lfd, lfdu, lfdx, lfdux,
  stfs, stfsu, stfsx, stfsux, stfd, stfdu, stfdx, stfdux, stfiwx,
  fadd, fadds, fsub, fsubs, fmul, fmuls, fdiv, fdivs,
  fsqrt, fsqrts, fres, frsqrte,
  fmadd, fmadds, fmsub, fmsubs, fnmadd, fnmadds, fnmsub, fnmsubs,
  fsel, fcmpu, fcmpo,
  fmr, fneg, fabs, fnabs, fcpsgn,
  frsp, fctiw, fctiwz, fctid, fctidz, fcfid,
  mffs, mtfsf, mtfsfi, mtfsb0, mtfsb1, mcrfs,

  floating_point,
  altivec,
  host_call,
};

struct Insn {
  Op op = Op::invalid;
  u32 word = 0;
  u8 rt = 0;   // target for most operations, source for stores and logic
  u8 ra = 0;
  u8 rb = 0;
  u8 rc_field = 0;
  u8 sh = 0;
  u8 mb = 0;
  u8 me = 0;
  u16 xo = 0;
  u32 imm = 0;
  bool sign_imm = false;
  bool oe = false;
  bool record = false;
  bool link = false;
  bool absolute = false;
};

Insn decode(u32 word);

}  // namespace bridgeppc

#include "cpu/bridge/ppc_decode.h"

namespace bridgeppc {

namespace {
inline u8 field(u32 word, int high_bit, int low_bit) {
  const int shift = 31 - low_bit;
  const u32 mask = (1u << (low_bit - high_bit + 1)) - 1;
  return (u8)((word >> shift) & mask);
}

inline Insn basic(u32 word, Op op) {
  Insn out;
  out.op = op;
  out.word = word;
  out.rt = field(word, 6, 10);
  out.ra = field(word, 11, 15);
  out.rb = field(word, 16, 20);
  out.rc_field = field(word, 21, 25);
  out.record = (word & 1) != 0;
  out.link = (word & 1) != 0;
  out.absolute = (word & 2) != 0;
  return out;
}

inline Insn dform(u32 word, Op op, bool signed_imm) {
  Insn out = basic(word, op);
  out.imm = word & 0xFFFFu;
  out.sign_imm = signed_imm;
  return out;
}

inline Insn xform(u32 word, Op op) {
  Insn out = basic(word, op);
  out.xo = (word >> 1) & 0x3FFu;
  out.oe = ((word >> 21) & 1) != 0;
  return out;
}
}  // namespace

Insn decode(u32 word) {
  const u32 primary = word >> 26;
  switch (primary) {
    case 1: return basic(word, Op::host_call);
    case 3: return dform(word, Op::twi, true);
    case 7: return dform(word, Op::mulli, true);
    case 8: return dform(word, Op::subfic, true);
    case 10: return dform(word, Op::cmpli, false);
    case 11: return dform(word, Op::cmpi, true);
    case 12: return dform(word, Op::addic, true);
    case 13: return dform(word, Op::addic_rc, true);
    case 14: return dform(word, Op::addi, true);
    case 15: return dform(word, Op::addis, true);
    case 16: return basic(word, Op::bc);
    case 17: return basic(word, Op::sc);
    case 18: return basic(word, Op::b);
    case 20: {
      Insn out = basic(word, Op::rlwimi);
      out.sh = field(word, 16, 20);
      out.mb = field(word, 21, 25);
      out.me = field(word, 26, 30);
      return out;
    }
    case 21: {
      Insn out = basic(word, Op::rlwinm);
      out.sh = field(word, 16, 20);
      out.mb = field(word, 21, 25);
      out.me = field(word, 26, 30);
      return out;
    }
    case 23: {
      Insn out = basic(word, Op::rlwnm);
      out.mb = field(word, 21, 25);
      out.me = field(word, 26, 30);
      return out;
    }
    case 24: return dform(word, Op::ori, false);
    case 25: return dform(word, Op::oris, false);
    case 26: return dform(word, Op::xori, false);
    case 27: return dform(word, Op::xoris, false);
    case 28: return dform(word, Op::andi_rc, false);
    case 29: return dform(word, Op::andis_rc, false);
    case 32: return dform(word, Op::lwz, true);
    case 33: return dform(word, Op::lwzu, true);
    case 34: return dform(word, Op::lbz, true);
    case 35: return dform(word, Op::lbzu, true);
    case 36: return dform(word, Op::stw, true);
    case 37: return dform(word, Op::stwu, true);
    case 38: return dform(word, Op::stb, true);
    case 39: return dform(word, Op::stbu, true);
    case 40: return dform(word, Op::lhz, true);
    case 41: return dform(word, Op::lhzu, true);
    case 42: return dform(word, Op::lha, true);
    case 43: return dform(word, Op::lhau, true);
    case 44: return dform(word, Op::sth, true);
    case 45: return dform(word, Op::sthu, true);
    case 46: return dform(word, Op::lmw, true);
    case 47: return dform(word, Op::stmw, true);
    case 48: return dform(word, Op::lfs, true);
    case 49: return dform(word, Op::lfsu, true);
    case 50: return dform(word, Op::lfd, true);
    case 51: return dform(word, Op::lfdu, true);
    case 52: return dform(word, Op::stfs, true);
    case 53: return dform(word, Op::stfsu, true);
    case 54: return dform(word, Op::stfd, true);
    case 55: return dform(word, Op::stfdu, true);
    case 59: case 63: {
      const bool single = primary == 59;
      const u32 op5 = (word >> 1) & 31;
      Op op = Op::invalid;
      switch (op5) {
        case 18: op = single ? Op::fdivs : Op::fdiv; break;
        case 20: op = single ? Op::fsubs : Op::fsub; break;
        case 21: op = single ? Op::fadds : Op::fadd; break;
        case 22: op = single ? Op::fsqrts : Op::fsqrt; break;
        case 23: op = single ? Op::invalid : Op::fsel; break;
        case 24: op = single ? Op::invalid : Op::fres; break;
        case 25: op = single ? Op::fmuls : Op::fmul; break;
        case 26: op = single ? Op::invalid : Op::frsqrte; break;
        case 28: op = single ? Op::fmsubs : Op::fmsub; break;
        case 29: op = single ? Op::fmadds : Op::fmadd; break;
        case 30: op = single ? Op::fnmsubs : Op::fnmsub; break;
        case 31: op = single ? Op::fnmadds : Op::fnmadd; break;
      }
      if (op != Op::invalid) {
        Insn out = basic(word, op);
        out.xo = op5;
        return out;
      }
      if (!single) {
        Insn out = xform(word, Op::invalid);
        switch (out.xo) {
          case 0: out.op = Op::fcmpu; break;
          case 8: out.op = Op::fcpsgn; break;
          case 12: out.op = Op::frsp; break;
          case 14: out.op = Op::fctiw; break;
          case 15: out.op = Op::fctiwz; break;
          case 32: out.op = Op::fcmpo; break;
          case 38: out.op = Op::mtfsb1; break;
          case 40: out.op = Op::fneg; break;
          case 64: out.op = Op::mcrfs; break;
          case 70: out.op = Op::mtfsb0; break;
          case 72: out.op = Op::fmr; break;
          case 134: out.op = Op::mtfsfi; break;
          case 136: out.op = Op::fnabs; break;
          case 264: out.op = Op::fabs; break;
          case 583: out.op = Op::mffs; break;
          case 711: out.op = Op::mtfsf; break;
          case 814: out.op = Op::fctid; break;
          case 815: out.op = Op::fctidz; break;
          case 846: out.op = Op::fcfid; break;
        }
        return out;
      }
      return basic(word, Op::floating_point);
    }
    case 4:
      return basic(word, Op::altivec);
  }

  if (primary == 19) {
    Insn out = xform(word, Op::invalid);
    switch (out.xo) {
      case 0: out.op = Op::mcrf; break;
      case 16: out.op = Op::bclr; break;
      case 33: out.op = Op::crnor; break;
      case 129: out.op = Op::crandc; break;
      case 150: out.op = Op::isync; break;
      case 193: out.op = Op::crxor; break;
      case 225: out.op = Op::crnand; break;
      case 257: out.op = Op::crand; break;
      case 289: out.op = Op::creqv; break;
      case 417: out.op = Op::crorc; break;
      case 449: out.op = Op::cror; break;
      case 528: out.op = Op::bcctr; break;
    }
    return out;
  }

  if (primary == 31) {
    Insn out = xform(word, Op::invalid);
    switch (out.xo) {
      case 0: out.op = Op::cmp; break;
      case 4: out.op = Op::tw; break;
      case 8: out.op = Op::subfc; break;
      case 10: out.op = Op::addc; break;
      case 11: out.op = Op::mulhwu; break;
      case 19: out.op = Op::mfcr; break;
      case 20: out.op = Op::lwarx; break;
      case 23: out.op = Op::lwzx; break;
      case 24: out.op = Op::slw; break;
      case 26: out.op = Op::cntlzw; break;
      case 28: out.op = Op::logic_and; break;
      case 32: out.op = Op::cmpl; break;
      case 40: out.op = Op::subf; break;
      case 54: out.op = Op::dcbst; break;
      case 55: out.op = Op::lwzux; break;
      case 60: out.op = Op::logic_andc; break;
      case 75: out.op = Op::mulhw; break;
      case 86: out.op = Op::dcbf; break;
      case 87: out.op = Op::lbzx; break;
      case 104: out.op = Op::neg; break;
      case 119: out.op = Op::lbzux; break;
      case 124: out.op = Op::logic_nor; break;
      case 136: out.op = Op::subfe; break;
      case 138: out.op = Op::adde; break;
      case 144: out.op = Op::mtcrf; break;
      case 150: out.op = Op::stwcx; break;
      case 151: out.op = Op::stwx; break;
      case 183: out.op = Op::stwux; break;
      case 200: out.op = Op::subfze; break;
      case 202: out.op = Op::addze; break;
      case 215: out.op = Op::stbx; break;
      case 232: out.op = Op::subfme; break;
      case 234: out.op = Op::addme; break;
      case 235: out.op = Op::mullw; break;
      case 246: out.op = Op::dcbtst; break;
      case 247: out.op = Op::stbux; break;
      case 266: out.op = Op::add; break;
      case 278: out.op = Op::dcbt; break;
      case 279: out.op = Op::lhzx; break;
      case 284: out.op = Op::logic_eqv; break;
      case 311: out.op = Op::lhzux; break;
      case 316: out.op = Op::logic_xor; break;
      case 339: out.op = Op::mfspr; break;
      case 342: out.op = Op::dst; break;
      case 343: out.op = Op::lhax; break;
      case 371: out.op = Op::mftb; break;
      case 374: out.op = Op::dstst; break;
      case 375: out.op = Op::lhaux; break;
      case 407: out.op = Op::sthx; break;
      case 412: out.op = Op::logic_orc; break;
      case 439: out.op = Op::sthux; break;
      case 444: out.op = Op::logic_or; break;
      case 459: out.op = Op::divwu; break;
      case 467: out.op = Op::mtspr; break;
      case 476: out.op = Op::logic_nand; break;
      case 491: out.op = Op::divw; break;
      case 533: out.op = Op::lswx; break;
      case 534: out.op = Op::lwbrx; break;
      case 535: out.op = Op::lfsx; break;
      case 567: out.op = Op::lfsux; break;
      case 599: out.op = Op::lfdx; break;
      case 631: out.op = Op::lfdux; break;
      case 663: out.op = Op::stfsx; break;
      case 695: out.op = Op::stfsux; break;
      case 727: out.op = Op::stfdx; break;
      case 759: out.op = Op::stfdux; break;
      case 983: out.op = Op::stfiwx; break;
      case 6: case 7: case 38: case 39: case 71:
      case 103: case 135: case 167: case 199: case 231:
      case 359: case 487:
        out.op = Op::altivec;
        break;
      case 536: out.op = Op::srw; break;
      case 597: out.op = Op::lswi; break;
      case 598: out.op = Op::sync; break;
      case 661: out.op = Op::stswx; break;
      case 662: out.op = Op::stwbrx; break;
      case 725: out.op = Op::stswi; break;
      case 790: out.op = Op::lhbrx; break;
      case 792: out.op = Op::sraw; break;
      case 822: out.op = Op::dss; break;
      case 824: out.op = Op::srawi; break;
      case 854: out.op = Op::eieio; break;
      case 918: out.op = Op::sthbrx; break;
      case 922: out.op = Op::extsh; break;
      case 954: out.op = Op::extsb; break;
      case 982: out.op = Op::icbi; break;
      case 1014: out.op = Op::dcbz; break;
    }
    return out;
  }

  return basic(word, Op::invalid);
}

}  // namespace bridgeppc

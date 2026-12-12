// PowerPCBridge's independent 32-bit PowerPC user-mode interpreter.
//
// Instructions first pass through the normalized decoder in ppc_decode.cpp.
// Execution is intentionally straightforward: this core is the correctness
// oracle for the later ARM64 translation backend and its persistent cache.

#include "cpu/bridge/ppc_decode.h"

#include <cfenv>
#include <cstdio>
#include <cmath>
#include <cstring>
#include <ctime>
#include <limits>

#include "cpu/ppc/ppc.h"
#include "cpu/rounding.h"

namespace bridgeppc {

bool vector_execute(PPCState& s, u32 word);
bool vector_memory(PPCState& s, u32 word);

namespace {
constexpr u32 XER_SO = 0x80000000u;
constexpr u32 XER_OV = 0x40000000u;
constexpr u32 XER_CA = 0x20000000u;

inline u8 load8(const u8* mem, u32 at) { return mem[at]; }
inline u16 load16(const u8* mem, u32 at) {
  u16 v;
  std::memcpy(&v, mem + at, 2);
  return __builtin_bswap16(v);
}
inline u32 load32(const u8* mem, u32 at) {
  u32 v;
  std::memcpy(&v, mem + at, 4);
  return __builtin_bswap32(v);
}
inline u64 load64(const u8* mem, u32 at) {
  u64 v;
  std::memcpy(&v, mem + at, 8);
  return __builtin_bswap64(v);
}
inline void store8(u8* mem, u32 at, u32 v) { mem[at] = (u8)v; }
inline void store16(u8* mem, u32 at, u32 v) {
  const u16 x = __builtin_bswap16((u16)v);
  std::memcpy(mem + at, &x, 2);
}
inline void store32(u8* mem, u32 at, u32 v) {
  const u32 x = __builtin_bswap32(v);
  std::memcpy(mem + at, &x, 4);
}
inline void store64(u8* mem, u32 at, u64 v) {
  const u64 x = __builtin_bswap64(v);
  std::memcpy(mem + at, &x, 8);
}

inline u32 rotate_left(u32 v, unsigned n) {
  n &= 31;
  return n ? (v << n) | (v >> (32 - n)) : v;
}

// PowerPC mask bit numbers count from the most-significant end.
inline u32 mask(unsigned first, unsigned last) {
  const u32 a = 0xFFFFFFFFu >> first;
  const u32 b = 0xFFFFFFFFu << (31 - last);
  return first <= last ? a & b : a | b;
}

inline bool cr_bit(const PPCState& s, unsigned bit) {
  return ((s.cr >> (31 - bit)) & 1) != 0;
}
inline void set_cr_bit(PPCState& s, unsigned bit, bool value) {
  const u32 m = 0x80000000u >> bit;
  s.cr = value ? s.cr | m : s.cr & ~m;
}
inline void set_cr_field(PPCState& s, unsigned field, u32 value) {
  const unsigned shift = 28 - field * 4;
  s.cr = (s.cr & ~(0xFu << shift)) | ((value & 0xF) << shift);
}
inline void set_cr0(PPCState& s, u32 result) {
  const s32 signed_result = (s32)result;
  const u32 value = (signed_result < 0 ? 8u : signed_result > 0 ? 4u : 2u) | (s.xer >> 31);
  set_cr_field(s, 0, value);
}

inline void overflow(PPCState& s, bool happened, bool enabled) {
  if (!enabled) return;
  if (happened) {
    s.xer |= XER_OV | XER_SO;
  } else {
    s.xer &= ~XER_OV;
  }
}

struct AddResult {
  u32 value;
  bool carry;
  bool overflow;
};

inline AddResult add_words(u32 a, u32 b, u32 carry_in) {
  const u64 wide = (u64)a + b + carry_in;
  const s64 signed_wide = (s64)(s32)a + (s64)(s32)b + carry_in;
  const u32 value = (u32)wide;
  return {value, wide >> 32 != 0,
          signed_wide > std::numeric_limits<s32>::max() || signed_wide < std::numeric_limits<s32>::min()};
}

inline u32 arithmetic_add(PPCState& s, u32 a, u32 b, u32 carry_in, bool carry_out, bool oe) {
  const AddResult r = add_words(a, b, carry_in);
  if (carry_out) s.xer = r.carry ? s.xer | XER_CA : s.xer & ~XER_CA;
  overflow(s, r.overflow, oe);
  return r.value;
}

inline u32 arithmetic_sub(PPCState& s, u32 a, u32 b, bool carry_out, bool oe) {
  // PowerPC subtraction carry means "no borrow": add the ones complement.
  return arithmetic_add(s, ~a, b, 1, carry_out, oe);
}

inline s32 signed_imm(const Insn& insn) {
  return (s32)(s16)insn.imm;
}

inline u32 base(const PPCState& s, const Insn& insn) {
  return insn.ra == 0 ? 0 : s.gpr[insn.ra];
}
inline u32 base_update(const PPCState& s, const Insn& insn) {
  return s.gpr[insn.ra];
}
inline u32 ea_d(const PPCState& s, const Insn& insn) { return base(s, insn) + signed_imm(insn); }
inline u32 ea_du(const PPCState& s, const Insn& insn) { return base_update(s, insn) + signed_imm(insn); }
inline u32 ea_x(const PPCState& s, const Insn& insn) { return base(s, insn) + s.gpr[insn.rb]; }
inline u32 ea_xu(const PPCState& s, const Insn& insn) { return base_update(s, insn) + s.gpr[insn.rb]; }

inline void record(PPCState& s, const Insn& insn, u32 result) {
  if (insn.record) set_cr0(s, result);
}

inline u32 compare_value_signed(s32 a, s32 b) { return a < b ? 8u : a > b ? 4u : 2u; }
inline u32 compare_value_unsigned(u32 a, u32 b) { return a < b ? 8u : a > b ? 4u : 2u; }
inline unsigned crf_target(const Insn& insn) { return (insn.word >> 23) & 7; }
inline unsigned crf_operand(const Insn& insn) { return (insn.word >> 18) & 7; }

inline bool trap_holds(u32 to, u32 a, u32 b) {
  const s32 sa = (s32)a, sb = (s32)b;
  if ((to & 16) && sa < sb) return true;
  if ((to & 8) && sa > sb) return true;
  if ((to & 4) && sa == sb) return true;
  if ((to & 2) && a < b) return true;
  if ((to & 1) && a > b) return true;
  return false;
}

inline bool branch_condition(const PPCState& s, u32 bo, u32 bi, bool count_register) {
  bool ctr_ok = true;
  if (count_register) {
    if (!(bo & 4)) {
      // The caller decrements CTR before asking. bcctr has no CTR test.
      ctr_ok = (s.ctr != 0) != (((bo >> 1) & 1) != 0);
    }
  }
  const bool cond_ok = (bo & 16) || cr_bit(s, bi) == (((bo >> 3) & 1) != 0);
  return ctr_ok && cond_ok;
}

inline u32 spr_number(u32 word) {
  return ((word >> 16) & 0x1Fu) | ((word >> 6) & 0x3E0u);
}

inline u64 timebase() {
  return clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
}


// ---- binary floating point ---------------------------------------------------

inline void apply_fp_rounding(u32 fpscr) {
  static const int modes[4] = {FE_TONEAREST, FE_TOWARDZERO, FE_UPWARD, FE_DOWNWARD};
  host_rounding(modes[fpscr & 3]);
}

inline double bits_to_double(u64 bits) {
  double value;
  std::memcpy(&value, &bits, 8);
  return value;
}
inline u64 double_to_bits(double value) {
  u64 bits;
  std::memcpy(&bits, &value, 8);
  return bits;
}

// lfs widens single bits exactly, preserving the NaN payload layout used by
// PowerPC rather than relying on a host quieting conversion.
inline u64 widen_single_bits(u32 bits) {
  if ((bits & 0x7F800000u) == 0x7F800000u) {
    return ((u64)(bits & 0x80000000u) << 32) | 0x7FF0000000000000ull |
           ((u64)(bits & 0x007FFFFFu) << 29);
  }
  float single;
  std::memcpy(&single, &bits, 4);
  return double_to_bits((double)single);
}

// stfs uses the PowerPC register-layout conversion, not a numeric rounding
// conversion. Values produced by single-precision operations already carry
// exactly representable payloads, so the bit compaction is exact there.
inline u32 compact_single_bits(u64 bits) {
  const u32 exponent = (u32)(bits >> 52) & 0x7FF;
  if (exponent > 896 || (bits & 0x7FFFFFFFFFFFFFFFull) == 0) {
    return (u32)((bits >> 32) & 0xC0000000u) | (u32)((bits >> 29) & 0x3FFFFFFFu);
  }
  if (exponent >= 874) {
    const u64 fraction = (1ull << 52) | (bits & 0x000FFFFFFFFFFFFFull);
    const int shift = -126 - ((int)exponent - 1023);
    return (u32)((bits >> 32) & 0x80000000u) | (u32)(((fraction >> shift) >> 29) & 0x007FFFFFu);
  }
  return (u32)((bits >> 32) & 0x80000000u);
}

inline double round_single(double value) { return (double)(float)value; }

inline double fma_single(double a, double c, double b) {
  const float fa = (float)a, fc = (float)c, fb = (float)b;
  if ((double)fa == a && (double)fc == c && (double)fb == b) return (double)fmaf(fa, fc, fb);
  return round_single(std::fma(a, c, b));
}

inline double negative_result(double value) {
  if (std::isnan(value)) return value;
  return bits_to_double(double_to_bits(value) ^ 0x8000000000000000ull);
}

inline u32 fp_compare_value(double a, double b) {
  if (a < b) return 8;
  if (a > b) return 4;
  if (a == b) return 2;
  return 1;
}

inline void fp_record(PPCState& s, bool record) {
  if (record) set_cr_field(s, 1, s.fpscr >> 28);
}

inline u64 float_to_i32_bits(double value, bool truncate) {
  s32 result;
  if (std::isnan(value)) {
    result = std::numeric_limits<s32>::min();
  } else {
    const double rounded = truncate ? std::trunc(value) : std::nearbyint(value);
    if (rounded >= 2147483648.0) result = std::numeric_limits<s32>::max();
    else if (rounded < -2147483648.0) result = std::numeric_limits<s32>::min();
    else result = (s32)rounded;
  }
  return 0xFFF8000000000000ull | (u32)result;
}

inline u64 float_to_i64_bits(double value, bool truncate) {
  if (std::isnan(value)) return (u64)std::numeric_limits<s64>::min();
  const double rounded = truncate ? std::trunc(value) : std::nearbyint(value);
  if (rounded >= 9223372036854775808.0) return (u64)std::numeric_limits<s64>::max();
  if (rounded < -9223372036854775808.0) return (u64)std::numeric_limits<s64>::min();
  return (u64)(s64)rounded;
}

inline u32 count_leading_zeroes(u32 value) {
  return value ? (u32)__builtin_clz(value) : 32;
}

inline bool sraw_carry(u32 value, unsigned shift) {
  if ((value & 0x80000000u) == 0) return false;
  if (shift >= 32) return value != 0;
  return shift != 0 && (value & ((1u << shift) - 1)) != 0;
}

inline void write_string_bytes(PPCState& s, u8* mem, u32 ea, u32 count, u32 first_reg) {
  u32 reg = first_reg;
  int shift = 24;
  for (u32 i = 0; i < count; i++) {
    store8(mem, ea + i, s.gpr[reg] >> shift);
    if (shift == 0) {
      shift = 24;
      reg = (reg + 1) & 31;
    } else {
      shift -= 8;
    }
  }
}

inline void read_string_bytes(PPCState& s, const u8* mem, u32 ea, u32 count, u32 first_reg) {
  u32 reg = first_reg;
  int shift = 24;
  for (u32 i = 0; i < count; i++) {
    if (shift == 24) s.gpr[reg] = 0;
    s.gpr[reg] |= (u32)load8(mem, ea + i) << shift;
    if (shift == 0) {
      shift = 24;
      reg = (reg + 1) & 31;
    } else {
      shift -= 8;
    }
  }
}

}  // namespace

PPCStop interpret(PPCState& s, u64 max_insns) {
  u8* const mem = s.mem;
  u64 left = max_insns;
  u32 pc = s.pc;
  apply_fp_rounding(s.fpscr);

  auto finish = [&](PPCStopKind kind, u32 at, u32 word) {
    s.pc = at;
    s.icount += max_insns - left;
    if (!t_keep_guest_rounding) host_rounding(FE_TONEAREST);
    return PPCStop{kind, at, word};
  };

  while (left != 0) {
    s.pc = pc;
    const u32 word = load32(mem, pc);
    const Insn insn = decode(word);
    u32 next = pc + 4;
    if (__builtin_expect(s.trace, 0)) {
      std::fprintf(stderr, "%08x: %08x", pc, word);
      if (s.trace_registers) {
        std::fprintf(stderr, " |");
        for (int i = 0; i < 13; i++) std::fprintf(stderr, " r%d=%08x", i, s.gpr[i]);
        std::fprintf(stderr, " lr=%08x ctr=%08x cr=%08x", s.lr, s.ctr, s.cr);
      }
      std::fputc('\n', stderr);
    }

    switch (insn.op) {
      case Op::host_call:
        left--;
        return finish(PPCStopKind::HostCall, pc + 4, word);
      case Op::sc:
        left--;
        return finish(PPCStopKind::Syscall, pc + 4, word);
      case Op::twi:
        if (trap_holds(insn.rt, s.gpr[insn.ra], (u32)signed_imm(insn))) {
          return finish(PPCStopKind::Trap, pc, word);
        }
        break;

      case Op::addi:
        s.gpr[insn.rt] = base(s, insn) + (u32)signed_imm(insn);
        break;
      case Op::addis:
        s.gpr[insn.rt] = base(s, insn) + (insn.imm << 16);
        break;
      case Op::addic:
        s.gpr[insn.rt] = arithmetic_add(s, s.gpr[insn.ra], (u32)signed_imm(insn), 0, true, false);
        break;
      case Op::addic_rc: {
        const u32 result = arithmetic_add(s, s.gpr[insn.ra], (u32)signed_imm(insn), 0, true, false);
        s.gpr[insn.rt] = result;
        set_cr0(s, result);
        break;
      }
      case Op::subfic:
        s.gpr[insn.rt] = arithmetic_add(s, ~s.gpr[insn.ra], (u32)signed_imm(insn), 1, true, false);
        break;
      case Op::mulli:
        s.gpr[insn.rt] = (u32)((s64)(s32)s.gpr[insn.ra] * signed_imm(insn));
        break;

      case Op::add:
      case Op::addc:
      case Op::adde: {
        const u32 carry_in = insn.op == Op::adde ? (s.xer >> 29) & 1 : 0;
        const bool carry_out = insn.op != Op::add;
        const u32 result = arithmetic_add(s, s.gpr[insn.ra], s.gpr[insn.rb], carry_in, carry_out, insn.oe);
        s.gpr[insn.rt] = result;
        record(s, insn, result);
        break;
      }
      case Op::subf:
      case Op::subfc:
      case Op::subfe: {
        u32 result;
        if (insn.op == Op::subfe) {
          result = arithmetic_add(s, ~s.gpr[insn.ra], s.gpr[insn.rb], (s.xer >> 29) & 1, true, insn.oe);
        } else {
          result = arithmetic_sub(s, s.gpr[insn.ra], s.gpr[insn.rb], insn.op == Op::subfc, insn.oe);
        }
        s.gpr[insn.rt] = result;
        record(s, insn, result);
        break;
      }
      case Op::addme:
      case Op::addze:
      case Op::subfme:
      case Op::subfze: {
        const u32 a = (insn.op == Op::subfme || insn.op == Op::subfze) ? ~s.gpr[insn.ra] : s.gpr[insn.ra];
        const u32 b = (insn.op == Op::addme || insn.op == Op::subfme) ? 0xFFFFFFFFu : 0;
        const u32 result = arithmetic_add(s, a, b, (s.xer >> 29) & 1, true, insn.oe);
        s.gpr[insn.rt] = result;
        record(s, insn, result);
        break;
      }
      case Op::neg: {
        const u32 result = 0u - s.gpr[insn.ra];
        overflow(s, s.gpr[insn.ra] == 0x80000000u, insn.oe);
        s.gpr[insn.rt] = result;
        record(s, insn, result);
        break;
      }
      case Op::mullw: {
        const s64 wide = (s64)(s32)s.gpr[insn.ra] * (s64)(s32)s.gpr[insn.rb];
        const u32 result = (u32)wide;
        overflow(s, wide != (s32)result, insn.oe);
        s.gpr[insn.rt] = result;
        record(s, insn, result);
        break;
      }
      case Op::mulhw:
        s.gpr[insn.rt] = (u32)(((s64)(s32)s.gpr[insn.ra] * (s64)(s32)s.gpr[insn.rb]) >> 32);
        record(s, insn, s.gpr[insn.rt]);
        break;
      case Op::mulhwu:
        s.gpr[insn.rt] = (u32)(((u64)s.gpr[insn.ra] * (u64)s.gpr[insn.rb]) >> 32);
        record(s, insn, s.gpr[insn.rt]);
        break;
      case Op::divw: {
        const s32 a = (s32)s.gpr[insn.ra], b = (s32)s.gpr[insn.rb];
        const bool bad = b == 0 || (a == std::numeric_limits<s32>::min() && b == -1);
        const u32 result = bad ? 0 : (u32)(a / b);
        overflow(s, bad, insn.oe);
        s.gpr[insn.rt] = result;
        record(s, insn, result);
        break;
      }
      case Op::divwu: {
        const u32 a = s.gpr[insn.ra], b = s.gpr[insn.rb];
        const u32 result = b == 0 ? 0 : a / b;
        overflow(s, b == 0, insn.oe);
        s.gpr[insn.rt] = result;
        record(s, insn, result);
        break;
      }

      case Op::ori:
        s.gpr[insn.ra] = s.gpr[insn.rt] | insn.imm;
        break;
      case Op::oris:
        s.gpr[insn.ra] = s.gpr[insn.rt] | (insn.imm << 16);
        break;
      case Op::xori:
        s.gpr[insn.ra] = s.gpr[insn.rt] ^ insn.imm;
        break;
      case Op::xoris:
        s.gpr[insn.ra] = s.gpr[insn.rt] ^ (insn.imm << 16);
        break;
      case Op::andi_rc: {
        const u32 result = s.gpr[insn.rt] & insn.imm;
        s.gpr[insn.ra] = result;
        set_cr0(s, result);
        break;
      }
      case Op::andis_rc: {
        const u32 result = s.gpr[insn.rt] & (insn.imm << 16);
        s.gpr[insn.ra] = result;
        set_cr0(s, result);
        break;
      }

      case Op::logic_and:
      case Op::logic_andc:
      case Op::logic_nand:
      case Op::logic_or:
      case Op::logic_orc:
      case Op::logic_nor:
      case Op::logic_xor:
      case Op::logic_eqv: {
        const u32 a = s.gpr[insn.rt], b = s.gpr[insn.rb];
        u32 result;
        switch (insn.op) {
          case Op::logic_and: result = a & b; break;
          case Op::logic_andc: result = a & ~b; break;
          case Op::logic_nand: result = ~(a & b); break;
          case Op::logic_or: result = a | b; break;
          case Op::logic_orc: result = a | ~b; break;
          case Op::logic_nor: result = ~(a | b); break;
          case Op::logic_xor: result = a ^ b; break;
          default: result = ~(a ^ b); break;
        }
        s.gpr[insn.ra] = result;
        record(s, insn, result);
        break;
      }
      case Op::extsb: {
        const u32 result = (u32)(s32)(s8)s.gpr[insn.rt];
        s.gpr[insn.ra] = result;
        record(s, insn, result);
        break;
      }
      case Op::extsh: {
        const u32 result = (u32)(s32)(s16)s.gpr[insn.rt];
        s.gpr[insn.ra] = result;
        record(s, insn, result);
        break;
      }
      case Op::cntlzw: {
        const u32 result = count_leading_zeroes(s.gpr[insn.rt]);
        s.gpr[insn.ra] = result;
        record(s, insn, result);
        break;
      }

      case Op::rlwimi: {
        const u32 m = mask(insn.mb, insn.me);
        const u32 result = (rotate_left(s.gpr[insn.rt], insn.sh) & m) | (s.gpr[insn.ra] & ~m);
        s.gpr[insn.ra] = result;
        record(s, insn, result);
        break;
      }
      case Op::rlwinm: {
        const u32 result = rotate_left(s.gpr[insn.rt], insn.sh) & mask(insn.mb, insn.me);
        s.gpr[insn.ra] = result;
        record(s, insn, result);
        break;
      }
      case Op::rlwnm: {
        const u32 result = rotate_left(s.gpr[insn.rt], s.gpr[insn.rb] & 31) & mask(insn.mb, insn.me);
        s.gpr[insn.ra] = result;
        record(s, insn, result);
        break;
      }
      case Op::slw: {
        const unsigned n = s.gpr[insn.rb] & 63;
        const u32 result = n < 32 ? s.gpr[insn.rt] << n : 0;
        s.gpr[insn.ra] = result;
        record(s, insn, result);
        break;
      }
      case Op::srw: {
        const unsigned n = s.gpr[insn.rb] & 63;
        const u32 result = n < 32 ? s.gpr[insn.rt] >> n : 0;
        s.gpr[insn.ra] = result;
        record(s, insn, result);
        break;
      }
      case Op::sraw: {
        const unsigned n = s.gpr[insn.rb] & 63;
        const u32 input = s.gpr[insn.rt];
        const u32 result = n < 32 ? (u32)((s32)input >> n) : (input & 0x80000000u ? 0xFFFFFFFFu : 0);
        s.gpr[insn.ra] = result;
        s.xer = sraw_carry(input, n) ? s.xer | XER_CA : s.xer & ~XER_CA;
        record(s, insn, result);
        break;
      }
      case Op::srawi: {
        const unsigned n = insn.rb;
        const u32 input = s.gpr[insn.rt];
        const u32 result = (u32)((s32)input >> n);
        s.gpr[insn.ra] = result;
        s.xer = sraw_carry(input, n) ? s.xer | XER_CA : s.xer & ~XER_CA;
        record(s, insn, result);
        break;
      }

      case Op::cmp: {
        const u32 value = compare_value_signed((s32)s.gpr[insn.ra], (s32)s.gpr[insn.rb]) | (s.xer >> 31);
        set_cr_field(s, crf_target(insn), value);
        break;
      }
      case Op::cmpl: {
        const u32 value = compare_value_unsigned(s.gpr[insn.ra], s.gpr[insn.rb]) | (s.xer >> 31);
        set_cr_field(s, crf_target(insn), value);
        break;
      }
      case Op::cmpi: {
        const u32 value = compare_value_signed((s32)s.gpr[insn.ra], signed_imm(insn)) | (s.xer >> 31);
        set_cr_field(s, crf_target(insn), value);
        break;
      }
      case Op::cmpli: {
        const u32 value = compare_value_unsigned(s.gpr[insn.ra], insn.imm) | (s.xer >> 31);
        set_cr_field(s, crf_target(insn), value);
        break;
      }

      case Op::b: {
        const u32 raw = word & 0x03FFFFFCu;
        const s32 displacement = (s32)(raw << 6) >> 6;
        if (insn.link) s.lr = pc + 4;
        next = insn.absolute ? (u32)displacement : pc + displacement;
        break;
      }
      case Op::bc: {
        const u32 bo = insn.rt, bi = insn.ra;
        if (!(bo & 4)) s.ctr--;
        const bool take = branch_condition(s, bo, bi, true);
        if (insn.link) s.lr = pc + 4;
        if (take) {
          const s32 displacement = (s32)(s16)(word & 0xFFFCu);
          next = insn.absolute ? (u32)displacement : pc + displacement;
        }
        break;
      }
      case Op::bclr: {
        const u32 bo = insn.rt, bi = insn.ra;
        if (!(bo & 4)) s.ctr--;
        const bool take = branch_condition(s, bo, bi, true);
        const u32 target = s.lr & ~3u;
        if (insn.link) s.lr = pc + 4;
        if (take) next = target;
        break;
      }
      case Op::bcctr: {
        const u32 bo = insn.rt, bi = insn.ra;
        const bool take = branch_condition(s, bo, bi, false);
        if (insn.link) s.lr = pc + 4;
        if (take) next = s.ctr & ~3u;
        break;
      }

      case Op::crand:
      case Op::cror:
      case Op::crnand:
      case Op::crxor:
      case Op::crnor:
      case Op::creqv:
      case Op::crandc:
      case Op::crorc: {
        const bool a = cr_bit(s, insn.ra);
        const bool b = cr_bit(s, insn.rb);
        bool value;
        switch (insn.op) {
          case Op::crand: value = a && b; break;
          case Op::cror: value = a || b; break;
          case Op::crnand: value = !(a && b); break;
          case Op::crxor: value = a != b; break;
          case Op::crnor: value = !(a || b); break;
          case Op::creqv: value = a == b; break;
          case Op::crandc: value = a && !b; break;
          default: value = a || !b; break;
        }
        set_cr_bit(s, insn.rt, value);
        break;
      }
      case Op::mcrf:
        set_cr_field(s, crf_target(insn), (s.cr >> (28 - 4 * crf_operand(insn))) & 0xF);
        break;
      case Op::mfcr:
        s.gpr[insn.rt] = s.cr;
        break;
      case Op::mtcrf: {
        const u32 fields = (word >> 12) & 0xFFu;
        u32 m = 0;
        for (unsigned i = 0; i < 8; i++) {
          if (fields & (0x80u >> i)) m |= 0xF0000000u >> (4 * i);
        }
        s.cr = (s.cr & ~m) | (s.gpr[insn.rt] & m);
        break;
      }
      case Op::mfspr: {
        const u32 spr = spr_number(word);
        u32 value;
        bool known = true;
        switch (spr) {
          case 1: value = s.xer; break;
          case 8: value = s.lr; break;
          case 9: value = s.ctr; break;
          case 256: value = s.vrsave; break;
          case 259: value = s.sprg3; break;
          case 268: value = (u32)timebase(); break;
          case 269: value = (u32)(timebase() >> 32); break;
          default: known = false; value = 0; break;
        }
        if (!known) return finish(PPCStopKind::Illegal, pc, word);
        s.gpr[insn.rt] = value;
        break;
      }
      case Op::mtspr: {
        const u32 spr = spr_number(word);
        switch (spr) {
          case 1: s.xer = s.gpr[insn.rt] & 0xE000007Fu; break;
          case 8: s.lr = s.gpr[insn.rt]; break;
          case 9: s.ctr = s.gpr[insn.rt]; break;
          case 256: s.vrsave = s.gpr[insn.rt]; break;
          default: return finish(PPCStopKind::Illegal, pc, word);
        }
        break;
      }
      case Op::mftb: {
        const u32 tbr = spr_number(word);
        const u64 now = timebase();
        if (tbr == 268) s.gpr[insn.rt] = (u32)now;
        else if (tbr == 269) s.gpr[insn.rt] = (u32)(now >> 32);
        else return finish(PPCStopKind::Illegal, pc, word);
        break;
      }

      case Op::lbz: s.gpr[insn.rt] = load8(mem, ea_d(s, insn)); break;
      case Op::lbzu: {
        const u32 ea = ea_du(s, insn);
        s.gpr[insn.rt] = load8(mem, ea);
        s.gpr[insn.ra] = ea;
        break;
      }
      case Op::lbzx: s.gpr[insn.rt] = load8(mem, ea_x(s, insn)); break;
      case Op::lbzux: {
        const u32 ea = ea_xu(s, insn);
        s.gpr[insn.rt] = load8(mem, ea);
        s.gpr[insn.ra] = ea;
        break;
      }
      case Op::lhz: s.gpr[insn.rt] = load16(mem, ea_d(s, insn)); break;
      case Op::lhzu: {
        const u32 ea = ea_du(s, insn);
        s.gpr[insn.rt] = load16(mem, ea);
        s.gpr[insn.ra] = ea;
        break;
      }
      case Op::lhzx: s.gpr[insn.rt] = load16(mem, ea_x(s, insn)); break;
      case Op::lhzux: {
        const u32 ea = ea_xu(s, insn);
        s.gpr[insn.rt] = load16(mem, ea);
        s.gpr[insn.ra] = ea;
        break;
      }
      case Op::lha: s.gpr[insn.rt] = (u32)(s32)(s16)load16(mem, ea_d(s, insn)); break;
      case Op::lhau: {
        const u32 ea = ea_du(s, insn);
        s.gpr[insn.rt] = (u32)(s32)(s16)load16(mem, ea);
        s.gpr[insn.ra] = ea;
        break;
      }
      case Op::lhax: s.gpr[insn.rt] = (u32)(s32)(s16)load16(mem, ea_x(s, insn)); break;
      case Op::lhaux: {
        const u32 ea = ea_xu(s, insn);
        s.gpr[insn.rt] = (u32)(s32)(s16)load16(mem, ea);
        s.gpr[insn.ra] = ea;
        break;
      }
      case Op::lwz: s.gpr[insn.rt] = load32(mem, ea_d(s, insn)); break;
      case Op::lwzu: {
        const u32 ea = ea_du(s, insn);
        s.gpr[insn.rt] = load32(mem, ea);
        s.gpr[insn.ra] = ea;
        break;
      }
      case Op::lwzx: s.gpr[insn.rt] = load32(mem, ea_x(s, insn)); break;
      case Op::lwzux: {
        const u32 ea = ea_xu(s, insn);
        s.gpr[insn.rt] = load32(mem, ea);
        s.gpr[insn.ra] = ea;
        break;
      }
      case Op::lmw: {
        u32 ea = ea_d(s, insn);
        for (unsigned r = insn.rt; r < 32; r++, ea += 4) s.gpr[r] = load32(mem, ea);
        break;
      }
      case Op::lhbrx:
        s.gpr[insn.rt] = __builtin_bswap16(load16(mem, ea_x(s, insn)));
        break;
      case Op::lwbrx:
        s.gpr[insn.rt] = __builtin_bswap32(load32(mem, ea_x(s, insn)));
        break;

      case Op::stb: store8(mem, ea_d(s, insn), s.gpr[insn.rt]); break;
      case Op::stbu: {
        const u32 ea = ea_du(s, insn);
        store8(mem, ea, s.gpr[insn.rt]);
        s.gpr[insn.ra] = ea;
        break;
      }
      case Op::stbx: store8(mem, ea_x(s, insn), s.gpr[insn.rt]); break;
      case Op::stbux: {
        const u32 ea = ea_xu(s, insn);
        store8(mem, ea, s.gpr[insn.rt]);
        s.gpr[insn.ra] = ea;
        break;
      }
      case Op::sth: store16(mem, ea_d(s, insn), s.gpr[insn.rt]); break;
      case Op::sthu: {
        const u32 ea = ea_du(s, insn);
        store16(mem, ea, s.gpr[insn.rt]);
        s.gpr[insn.ra] = ea;
        break;
      }
      case Op::sthx: store16(mem, ea_x(s, insn), s.gpr[insn.rt]); break;
      case Op::sthux: {
        const u32 ea = ea_xu(s, insn);
        store16(mem, ea, s.gpr[insn.rt]);
        s.gpr[insn.ra] = ea;
        break;
      }
      case Op::stw: store32(mem, ea_d(s, insn), s.gpr[insn.rt]); break;
      case Op::stwu: {
        const u32 ea = ea_du(s, insn);
        store32(mem, ea, s.gpr[insn.rt]);
        s.gpr[insn.ra] = ea;
        break;
      }
      case Op::stwx: store32(mem, ea_x(s, insn), s.gpr[insn.rt]); break;
      case Op::stwux: {
        const u32 ea = ea_xu(s, insn);
        store32(mem, ea, s.gpr[insn.rt]);
        s.gpr[insn.ra] = ea;
        break;
      }
      case Op::stmw: {
        u32 ea = ea_d(s, insn);
        for (unsigned r = insn.rt; r < 32; r++, ea += 4) store32(mem, ea, s.gpr[r]);
        break;
      }
      case Op::sthbrx:
        store16(mem, ea_x(s, insn), __builtin_bswap16((u16)s.gpr[insn.rt]));
        break;
      case Op::stwbrx:
        store32(mem, ea_x(s, insn), __builtin_bswap32(s.gpr[insn.rt]));
        break;
      case Op::lwarx: {
        const u32 ea = ea_x(s, insn);
        const u32 value = load32(mem, ea);
        s.reserve_addr = ea;
        s.reserve_val = value;
        s.reserved = true;
        s.gpr[insn.rt] = value;
        break;
      }
      case Op::stwcx: {
        const u32 ea = ea_x(s, insn);
        bool changed = false;
        if (s.reserved && s.reserve_addr == ea) {
          u32 expected = __builtin_bswap32(s.reserve_val);
          const u32 wanted = __builtin_bswap32(s.gpr[insn.rt]);
          changed = __atomic_compare_exchange_n((u32*)(mem + ea), &expected, wanted, false,
                                                __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
        }
        s.reserved = false;
        set_cr_field(s, 0, (changed ? 2u : 0u) | (s.xer >> 31));
        break;
      }
      case Op::lswi:
        read_string_bytes(s, mem, base(s, insn), insn.rb == 0 ? 32 : insn.rb, insn.rt);
        break;
      case Op::lswx:
        read_string_bytes(s, mem, ea_x(s, insn), s.xer & 0x7F, insn.rt);
        break;
      case Op::stswi:
        write_string_bytes(s, mem, base(s, insn), insn.rb == 0 ? 32 : insn.rb, insn.rt);
        break;
      case Op::stswx:
        write_string_bytes(s, mem, ea_x(s, insn), s.xer & 0x7F, insn.rt);
        break;

      case Op::tw:
        if (trap_holds(insn.rt, s.gpr[insn.ra], s.gpr[insn.rb])) {
          return finish(PPCStopKind::Trap, pc, word);
        }
        break;

      case Op::sync:
      case Op::eieio:
      case Op::isync:
      case Op::dcbf:
      case Op::dcbst:
      case Op::dcbt:
      case Op::dcbtst:
      case Op::icbi:
      case Op::dst:
      case Op::dstst:
      case Op::dss:
        break;
      case Op::dcbz:
        std::memset(mem + (ea_x(s, insn) & ~31u), 0, 32);
        break;


      case Op::lfs:
        s.fpr[insn.rt].u = widen_single_bits(load32(mem, ea_d(s, insn)));
        break;
      case Op::lfsu: {
        const u32 ea = ea_du(s, insn);
        s.fpr[insn.rt].u = widen_single_bits(load32(mem, ea));
        s.gpr[insn.ra] = ea;
        break;
      }
      case Op::lfsx:
        s.fpr[insn.rt].u = widen_single_bits(load32(mem, ea_x(s, insn)));
        break;
      case Op::lfsux: {
        const u32 ea = ea_xu(s, insn);
        s.fpr[insn.rt].u = widen_single_bits(load32(mem, ea));
        s.gpr[insn.ra] = ea;
        break;
      }
      case Op::lfd:
        s.fpr[insn.rt].u = load64(mem, ea_d(s, insn));
        break;
      case Op::lfdu: {
        const u32 ea = ea_du(s, insn);
        s.fpr[insn.rt].u = load64(mem, ea);
        s.gpr[insn.ra] = ea;
        break;
      }
      case Op::lfdx:
        s.fpr[insn.rt].u = load64(mem, ea_x(s, insn));
        break;
      case Op::lfdux: {
        const u32 ea = ea_xu(s, insn);
        s.fpr[insn.rt].u = load64(mem, ea);
        s.gpr[insn.ra] = ea;
        break;
      }
      case Op::stfs:
        store32(mem, ea_d(s, insn), compact_single_bits(s.fpr[insn.rt].u));
        break;
      case Op::stfsu: {
        const u32 ea = ea_du(s, insn);
        store32(mem, ea, compact_single_bits(s.fpr[insn.rt].u));
        s.gpr[insn.ra] = ea;
        break;
      }
      case Op::stfsx:
        store32(mem, ea_x(s, insn), compact_single_bits(s.fpr[insn.rt].u));
        break;
      case Op::stfsux: {
        const u32 ea = ea_xu(s, insn);
        store32(mem, ea, compact_single_bits(s.fpr[insn.rt].u));
        s.gpr[insn.ra] = ea;
        break;
      }
      case Op::stfd:
        store64(mem, ea_d(s, insn), s.fpr[insn.rt].u);
        break;
      case Op::stfdu: {
        const u32 ea = ea_du(s, insn);
        store64(mem, ea, s.fpr[insn.rt].u);
        s.gpr[insn.ra] = ea;
        break;
      }
      case Op::stfdx:
        store64(mem, ea_x(s, insn), s.fpr[insn.rt].u);
        break;
      case Op::stfdux: {
        const u32 ea = ea_xu(s, insn);
        store64(mem, ea, s.fpr[insn.rt].u);
        s.gpr[insn.ra] = ea;
        break;
      }
      case Op::stfiwx:
        store32(mem, ea_x(s, insn), (u32)s.fpr[insn.rt].u);
        break;

      case Op::fadd:
      case Op::fadds:
      case Op::fsub:
      case Op::fsubs:
      case Op::fmul:
      case Op::fmuls:
      case Op::fdiv:
      case Op::fdivs:
      case Op::fsqrt:
      case Op::fsqrts:
      case Op::fres:
      case Op::frsqrte:
      case Op::fmadd:
      case Op::fmadds:
      case Op::fmsub:
      case Op::fmsubs:
      case Op::fnmadd:
      case Op::fnmadds:
      case Op::fnmsub:
      case Op::fnmsubs: {
        const double a = s.fpr[insn.ra].d;
        const double b = s.fpr[insn.rb].d;
        const double c = s.fpr[insn.rc_field].d;
        double result;
        switch (insn.op) {
          case Op::fadd: result = a + b; break;
          case Op::fadds: result = round_single(a + b); break;
          case Op::fsub: result = a - b; break;
          case Op::fsubs: result = round_single(a - b); break;
          case Op::fmul: result = a * c; break;
          case Op::fmuls: result = round_single(a * c); break;
          case Op::fdiv: result = a / b; break;
          case Op::fdivs: result = round_single(a / b); break;
          case Op::fsqrt: result = std::sqrt(b); break;
          case Op::fsqrts: result = round_single(std::sqrt(b)); break;
          case Op::fres: result = 1.0 / b; break;
          case Op::frsqrte: result = 1.0 / std::sqrt(b); break;
          case Op::fmadd: result = std::fma(a, c, b); break;
          case Op::fmadds: result = fma_single(a, c, b); break;
          case Op::fmsub: result = std::fma(a, c, -b); break;
          case Op::fmsubs: result = fma_single(a, c, -b); break;
          case Op::fnmadd: result = negative_result(std::fma(a, c, b)); break;
          case Op::fnmadds: result = negative_result(fma_single(a, c, b)); break;
          case Op::fnmsub: result = negative_result(std::fma(a, c, -b)); break;
          default: result = negative_result(fma_single(a, c, -b)); break;
        }
        s.fpr[insn.rt].d = result;
        fp_record(s, insn.record);
        break;
      }
      case Op::fsel:
        s.fpr[insn.rt].d = s.fpr[insn.ra].d >= 0.0 ? s.fpr[insn.rc_field].d : s.fpr[insn.rb].d;
        fp_record(s, insn.record);
        break;
      case Op::fcmpu:
      case Op::fcmpo: {
        const u32 value = fp_compare_value(s.fpr[insn.ra].d, s.fpr[insn.rb].d);
        set_cr_field(s, crf_target(insn), value);
        s.fpscr = (s.fpscr & ~0x0000F000u) | (value << 12);
        break;
      }

      case Op::fmr:
        s.fpr[insn.rt].u = s.fpr[insn.rb].u;
        fp_record(s, insn.record);
        break;
      case Op::fneg:
        s.fpr[insn.rt].u = s.fpr[insn.rb].u ^ 0x8000000000000000ull;
        fp_record(s, insn.record);
        break;
      case Op::fabs:
        s.fpr[insn.rt].u = s.fpr[insn.rb].u & 0x7FFFFFFFFFFFFFFFull;
        fp_record(s, insn.record);
        break;
      case Op::fnabs:
        s.fpr[insn.rt].u = s.fpr[insn.rb].u | 0x8000000000000000ull;
        fp_record(s, insn.record);
        break;
      case Op::fcpsgn:
        s.fpr[insn.rt].u = (s.fpr[insn.ra].u & 0x8000000000000000ull) |
                           (s.fpr[insn.rb].u & 0x7FFFFFFFFFFFFFFFull);
        fp_record(s, insn.record);
        break;
      case Op::frsp:
        s.fpr[insn.rt].d = round_single(s.fpr[insn.rb].d);
        fp_record(s, insn.record);
        break;
      case Op::fctiw:
        s.fpr[insn.rt].u = float_to_i32_bits(s.fpr[insn.rb].d, false);
        fp_record(s, insn.record);
        break;
      case Op::fctiwz:
        s.fpr[insn.rt].u = float_to_i32_bits(s.fpr[insn.rb].d, true);
        fp_record(s, insn.record);
        break;
      case Op::fctid:
        s.fpr[insn.rt].u = float_to_i64_bits(s.fpr[insn.rb].d, false);
        fp_record(s, insn.record);
        break;
      case Op::fctidz:
        s.fpr[insn.rt].u = float_to_i64_bits(s.fpr[insn.rb].d, true);
        fp_record(s, insn.record);
        break;
      case Op::fcfid:
        s.fpr[insn.rt].d = (double)(s64)s.fpr[insn.rb].u;
        fp_record(s, insn.record);
        break;
      case Op::mffs:
        s.fpr[insn.rt].u = 0xFFF8000000000000ull | s.fpscr;
        fp_record(s, insn.record);
        break;
      case Op::mtfsf: {
        const u32 fields = (word >> 17) & 0xFFu;
        u32 m = 0;
        for (unsigned i = 0; i < 8; i++) {
          if (fields & (0x80u >> i)) m |= 0xF0000000u >> (4 * i);
        }
        s.fpscr = (s.fpscr & ~m) | ((u32)s.fpr[insn.rb].u & m);
        apply_fp_rounding(s.fpscr);
        fp_record(s, insn.record);
        break;
      }
      case Op::mtfsfi: {
        const unsigned shift = 28 - 4 * crf_target(insn);
        s.fpscr = (s.fpscr & ~(0xFu << shift)) | (((word >> 12) & 0xF) << shift);
        apply_fp_rounding(s.fpscr);
        fp_record(s, insn.record);
        break;
      }
      case Op::mtfsb0:
        s.fpscr &= ~(1u << (31 - insn.rt));
        apply_fp_rounding(s.fpscr);
        fp_record(s, insn.record);
        break;
      case Op::mtfsb1:
        s.fpscr |= 1u << (31 - insn.rt);
        apply_fp_rounding(s.fpscr);
        fp_record(s, insn.record);
        break;
      case Op::mcrfs: {
        static const u32 clear[8] = {0x90000000u, 0x0F000000u, 0x00F00000u, 0x00080000u,
                                     0,           0x00000700u, 0,           0};
        const unsigned source = crf_operand(insn);
        set_cr_field(s, crf_target(insn), (s.fpscr >> (28 - 4 * source)) & 0xF);
        s.fpscr &= ~clear[source];
        break;
      }

      case Op::altivec: {
        const bool handled = (word >> 26) == 4 ? vector_execute(s, word) : vector_memory(s, word);
        if (!handled) return finish(PPCStopKind::Illegal, pc, word);
        break;
      }
      case Op::floating_point:
      case Op::invalid:
        return finish(PPCStopKind::Illegal, pc, word);
    }

    pc = next;
    left--;
  }

  return finish(PPCStopKind::Budget, pc, 0);
}

}  // namespace bridgeppc

// PowerPCBridge's ARM64 translation backend.
//
// This backend deliberately uses a simple contract: every translated block is
// straight-line PowerPC code ending before a branch, system call, host call,
// or instruction that still belongs in the interpreter. Guest state lives in
// PPCState throughout, so interpreted instructions and translated blocks can
// alternate without a state-import/export boundary.

#include <libkern/OSCacheControl.h>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>

#include <cstdio>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "cpu/bridge/ppc_decode.h"
#include "cpu/ppc/a64.h"
#include "cpu/ppc/ppc.h"

namespace bridgeppc {

PPCStop interpret(PPCState& s, u64 max_insns);

namespace {

using namespace a64;

constexpr u32 kRegionSize = 64u << 20;
constexpr int kMaxBlockInsns = 32;

constexpr int ST = 9;
constexpr int MEM = 10;
constexpr int T0 = 11;
constexpr int T1 = 12;
constexpr int T2 = 13;
constexpr int T3 = 14;
constexpr int T4 = 15;

#define OFF(field) ((u32)__builtin_offsetof(PPCState, field))
constexpr u32 gpr_at(u32 n) { return OFF(gpr) + 4 * n; }

struct Region {
  u8* base = nullptr;
  u32 used = 0;
  bool tried = false;
  std::mutex mutex;
  std::unordered_map<u32, u32> blocks;  // guest pc -> byte offset
  std::unordered_map<u32, u32> counts;   // guest pc -> guest instructions
  std::unordered_map<u32, u64> hashes;   // guest pc -> instruction-byte hash
  bool cache_loaded = false;
};

Region g_region;

struct WriteExecutive {
  WriteExecutive() { pthread_jit_write_protect_np(0); }
  ~WriteExecutive() { pthread_jit_write_protect_np(1); }
};

inline u32 load_guest32(const u8* mem, u32 at) {
  u32 v;
  __builtin_memcpy(&v, mem + at, 4);
  return __builtin_bswap32(v);
}

struct Emitter {
  u32* p;

  void e(u32 word) { *p++ = word; }
  void imm32(int rd, u32 value) {
    if ((value & 0xffff0000u) == 0) {
      e(movzw(rd, value));
    } else if ((value & 0xffffu) == 0) {
      e(movzw(rd, value >> 16, 1));
    } else if ((value & 0xffff0000u) == 0xffff0000u) {
      e(movnw(rd, ~value & 0xffff));
    } else if ((value & 0xffffu) == 0xffffu) {
      e(movnw(rd, (~value >> 16) & 0xffff, 1));
    } else {
      e(movzw(rd, value & 0xffff));
      e(movkw(rd, value >> 16, 1));
    }
  }

  void load_gpr(int rd, u32 reg) { e(ldrw_at(rd, ST, gpr_at(reg))); }
  void store_gpr(int rd, u32 reg) { e(strw_at(rd, ST, gpr_at(reg))); }

  // xT2 is the 32-bit effective address, xT1 the host address.
  void host_address() { e(addx_uxtw(T1, MEM, T2)); }

  void ea_base(const Insn& insn) {
    if (insn.ra) load_gpr(T2, insn.ra);
    else e(movzw(T2, 0));
  }
  void ea_d(const Insn& insn) {
    ea_base(insn);
    if (insn.imm) {
      imm32(T3, (u32)(s32)(s16)insn.imm);
      e(addw(T2, T2, T3));
    }
  }
  void ea_x(const Insn& insn) {
    ea_base(insn);
    load_gpr(T3, insn.rb);
    e(addw(T2, T2, T3));
  }

  void load_mem(int width, bool sign, bool reverse) {
    host_address();
    switch (width) {
      case 1: e(ldrb_at(T0, T1, 0)); break;
      case 2: e(mem_at(0x79400000, T0, T1, 0, 2)); if (reverse) e(rev16w(T0, T0)); break;
      default: e(ldrw_at(T0, T1, 0)); if (reverse) e(revw(T0, T0)); break;
    }
    if (sign) {
      if (width == 1) e(sxtbw(T0, T0));
      else if (width == 2) e(sxthw(T0, T0));
    }
  }
  void store_mem(int width, bool reverse) {
    host_address();
    if (reverse) {
      if (width == 2) e(rev16w(T0, T0));
      else if (width == 4) e(revw(T0, T0));
    }
    switch (width) {
      case 1: e(strb_at(T0, T1, 0)); break;
      case 2: e(mem_at(0x79000000, T0, T1, 0, 2)); break;
      default: e(strw_at(T0, T1, 0)); break;
    }
  }

  void load_cr_bit(unsigned bit) {
    e(ldrw_at(T0, ST, OFF(cr)));
    e(ubfxw(T0, T0, 31 - bit, 1));
  }
};

constexpr u32 ppc_mask32(unsigned mb, unsigned me) {
  const u32 m0 = 0xffffffffu >> mb;
  const u32 m1 = 0xffffffffu << (31 - me);
  return mb <= me ? m0 & m1 : m0 | m1;
}

bool simple_flags(const Insn& insn) { return !insn.oe && !insn.record; }

bool supported(const Insn& insn) {
  switch (insn.op) {
    case Op::addi:
    case Op::addis:
    case Op::mulli:
    case Op::ori:
    case Op::oris:
    case Op::xori:
    case Op::xoris:
    case Op::logic_and:
    case Op::logic_andc:
    case Op::logic_nand:
    case Op::logic_or:
    case Op::logic_orc:
    case Op::logic_nor:
    case Op::logic_xor:
    case Op::logic_eqv:
    case Op::extsb:
    case Op::extsh:
    case Op::cntlzw:
    case Op::slw:
    case Op::srw:
    case Op::lbz:
    case Op::lbzu:
    case Op::lbzx:
    case Op::lbzux:
    case Op::lhz:
    case Op::lhzu:
    case Op::lhzx:
    case Op::lhzux:
    case Op::lha:
    case Op::lhau:
    case Op::lhax:
    case Op::lhaux:
    case Op::lwz:
    case Op::lwzu:
    case Op::lwzx:
    case Op::lwzux:
    case Op::lhbrx:
    case Op::lwbrx:
    case Op::stb:
    case Op::stbu:
    case Op::stbx:
    case Op::stbux:
    case Op::sth:
    case Op::sthu:
    case Op::sthx:
    case Op::sthux:
    case Op::stw:
    case Op::stwu:
    case Op::stwx:
    case Op::stwux:
    case Op::sthbrx:
    case Op::stwbrx:
    case Op::lmw:
    case Op::stmw:
    case Op::b:
    case Op::bc:
    case Op::bclr:
    case Op::bcctr:
    case Op::mfspr:
    case Op::mtspr:
      return true;
    case Op::add:
    case Op::subf:
    case Op::mullw:
      return simple_flags(insn);
    case Op::rlwinm:
    case Op::rlwimi:
      return !insn.record;
    default:
      return false;
  }
}

void bool_constant(Emitter& m, int reg, bool value) {
  m.imm32(reg, value ? 1 : 0);
}

void ctr_condition(Emitter& m, u32 bo, int out) {
  if (bo & 4) {
    bool_constant(m, out, true);
    return;
  }
  m.e(ldrw_at(T1, ST, OFF(ctr)));
  m.e(subw_i(T1, T1, 1));
  m.e(strw_at(T1, ST, OFF(ctr)));
  m.e(cmpw_i(T1, 0));
  m.e(csetw(out, (bo & 2) ? EQ : NE));
}

void cr_condition(Emitter& m, u32 bo, u32 bi, int out) {
  if (bo & 16) {
    bool_constant(m, out, true);
    return;
  }
  m.e(ldrw_at(T2, ST, OFF(cr)));
  m.e(ubfxw(T2, T2, 31 - bi, 1));
  m.e(cmpw_i(T2, (bo >> 3) & 1));
  m.e(csetw(out, EQ));
}

void branch_condition(Emitter& m, u32 bo, u32 bi, bool count_register, int out) {
  ctr_condition(m, count_register ? bo : (bo | 4), T1);
  cr_condition(m, bo, bi, T2);
  m.e(andw(out, T1, T2));
}

void select_branch_result(Emitter& m, int condition, int target_register, u32 fallthrough) {
  m.imm32(T2, fallthrough);
  m.e(cmpw_i(condition, 0));
  m.e(cselw(0, target_register, T2, NE));
}

u32 branch_immediate(u32 word, bool absolute, u32 pc, bool long_form) {
  const s32 displacement = long_form
      ? (s32)((word & 0x03FFFFFCu) << 6) >> 6
      : (s32)(s16)(word & 0xFFFCu);
  return absolute ? (u32)displacement : pc + (u32)displacement;
}

// Emit a branch as the final instruction of a block. x0 receives the next
// guest pc, the same contract as a straight-line block epilogue.
void emit_branch(Emitter& m, const Insn& insn, u32 pc) {
  const u32 bo = insn.rt;
  const u32 bi = insn.ra;
  const u32 fallthrough = pc + 4;
  switch (insn.op) {
    case Op::b: {
      if (insn.link) {
        m.imm32(T0, fallthrough);
        m.e(strw_at(T0, ST, OFF(lr)));
      }
      m.imm32(0, branch_immediate(insn.word, insn.absolute, pc, true));
      return;
    }
    case Op::bc: {
      branch_condition(m, bo, bi, true, T0);
      if (insn.link) {
        m.imm32(T3, fallthrough);
        m.e(strw_at(T3, ST, OFF(lr)));
      }
      m.imm32(T3, branch_immediate(insn.word, insn.absolute, pc, false));
      select_branch_result(m, T0, T3, fallthrough);
      return;
    }
    case Op::bclr: {
      branch_condition(m, bo, bi, true, T0);
      m.e(ldrw_at(T3, ST, OFF(lr)));
      if (insn.link) {
        m.imm32(T4, fallthrough);
        m.e(strw_at(T4, ST, OFF(lr)));
      }
      select_branch_result(m, T0, T3, fallthrough);
      return;
    }
    case Op::bcctr: {
      branch_condition(m, bo, bi, false, T0);
      m.e(ldrw_at(T3, ST, OFF(ctr)));
      if (insn.link) {
        m.imm32(T4, fallthrough);
        m.e(strw_at(T4, ST, OFF(lr)));
      }
      select_branch_result(m, T0, T3, fallthrough);
      return;
    }
    default:
      return;
  }
}

// Emit one non-branching instruction. Every guest register it uses is read
// from PPCState and every result is written back immediately.
bool emit_one(Emitter& m, const Insn& insn) {
  switch (insn.op) {
    case Op::addi:
      if (insn.ra) m.load_gpr(T0, insn.ra);
      else m.e(movzw(T0, 0));
      m.imm32(T1, (u32)(s32)(s16)insn.imm);
      m.e(addw(T0, T0, T1));
      m.store_gpr(T0, insn.rt);
      return true;
    case Op::addis:
      if (insn.ra) m.load_gpr(T0, insn.ra);
      else m.e(movzw(T0, 0));
      m.imm32(T1, insn.imm << 16);
      m.e(addw(T0, T0, T1));
      m.store_gpr(T0, insn.rt);
      return true;
    case Op::mulli:
      m.load_gpr(T0, insn.ra);
      m.imm32(T1, (u32)(s32)(s16)insn.imm);
      m.e(mulw(T0, T0, T1));
      m.store_gpr(T0, insn.rt);
      return true;

    case Op::ori:
    case Op::oris:
    case Op::xori:
    case Op::xoris: {
      m.load_gpr(T0, insn.rt);
      const bool shifted = insn.op == Op::oris || insn.op == Op::xoris;
      m.imm32(T1, shifted ? insn.imm << 16 : insn.imm);
      m.e((insn.op == Op::ori || insn.op == Op::oris) ? orrw(T0, T0, T1) : eorw(T0, T0, T1));
      m.store_gpr(T0, insn.ra);
      return true;
    }

    case Op::logic_and:
    case Op::logic_andc:
    case Op::logic_nand:
    case Op::logic_or:
    case Op::logic_orc:
    case Op::logic_nor:
    case Op::logic_xor:
    case Op::logic_eqv:
      if (!simple_flags(insn)) return false;
      m.load_gpr(T0, insn.rt);
      m.load_gpr(T1, insn.rb);
      switch (insn.op) {
        case Op::logic_and: m.e(andw(T0, T0, T1)); break;
        case Op::logic_andc: m.e(bicw(T0, T0, T1)); break;
        case Op::logic_nand: m.e(andw(T0, T0, T1)); m.e(mvnw(T0, T0)); break;
        case Op::logic_or: m.e(orrw(T0, T0, T1)); break;
        case Op::logic_orc: m.e(mvnw(T1, T1)); m.e(orrw(T0, T0, T1)); break;
        case Op::logic_nor: m.e(orrw(T0, T0, T1)); m.e(mvnw(T0, T0)); break;
        case Op::logic_xor: m.e(eorw(T0, T0, T1)); break;
        case Op::logic_eqv: m.e(eonw(T0, T0, T1)); break;
        default: return false;
      }
      m.store_gpr(T0, insn.ra);
      return true;

    case Op::extsb:
      if (!simple_flags(insn)) return false;
      m.load_gpr(T0, insn.rt);
      m.e(sxtbw(T0, T0));
      m.store_gpr(T0, insn.ra);
      return true;
    case Op::extsh:
      if (!simple_flags(insn)) return false;
      m.load_gpr(T0, insn.rt);
      m.e(sxthw(T0, T0));
      m.store_gpr(T0, insn.ra);
      return true;
    case Op::cntlzw:
      if (!simple_flags(insn)) return false;
      m.load_gpr(T0, insn.rt);
      m.e(clzw(T0, T0));
      m.store_gpr(T0, insn.ra);
      return true;

    case Op::add:
      m.load_gpr(T0, insn.ra);
      m.load_gpr(T1, insn.rb);
      m.e(addw(T0, T0, T1));
      m.store_gpr(T0, insn.rt);
      return true;
    case Op::subf:
      m.load_gpr(T0, insn.rb);
      m.load_gpr(T1, insn.ra);
      m.e(subw(T0, T0, T1));
      m.store_gpr(T0, insn.rt);
      return true;
    case Op::mullw:
      m.load_gpr(T0, insn.ra);
      m.load_gpr(T1, insn.rb);
      m.e(mulw(T0, T0, T1));
      m.store_gpr(T0, insn.rt);
      return true;

    case Op::rlwinm: {
      m.load_gpr(T0, insn.rt);
      const u32 shift = insn.sh & 31;
      if (shift) m.e(rorw_i(T0, T0, (32 - shift) & 31));
      m.imm32(T1, ppc_mask32(insn.mb, insn.me));
      m.e(andw(T0, T0, T1));
      m.store_gpr(T0, insn.ra);
      return true;
    }
    case Op::rlwimi: {
      m.load_gpr(T0, insn.rt);
      const u32 shift = insn.sh & 31;
      if (shift) m.e(rorw_i(T0, T0, (32 - shift) & 31));
      m.imm32(T1, ppc_mask32(insn.mb, insn.me));
      m.e(andw(T0, T0, T1));
      m.load_gpr(T2, insn.ra);
      m.e(mvnw(T1, T1));
      m.e(andw(T2, T2, T1));
      m.e(orrw(T0, T2, T0));
      m.store_gpr(T0, insn.ra);
      return true;
    }

    case Op::slw:
    case Op::srw:
      if (!simple_flags(insn)) return false;
      m.load_gpr(T0, insn.rt);
      m.load_gpr(T1, insn.rb);
      m.imm32(T3, 0x3f);
      m.e(andw(T1, T1, T3));
      m.e(cmpw_i(T1, 32));
      if (insn.op == Op::slw) m.e(lslvw(T2, T0, T1));
      else m.e(lsrvw(T2, T0, T1));
      m.e(movzw(T3, 0));
      m.e(cselw(T0, T2, T3, a64::LO));
      m.store_gpr(T0, insn.ra);
      return true;

    case Op::lbz: case Op::lbzu: case Op::lbzx: case Op::lbzux:
    case Op::lhz: case Op::lhzu: case Op::lhzx: case Op::lhzux:
    case Op::lha: case Op::lhau: case Op::lhax: case Op::lhaux:
    case Op::lwz: case Op::lwzu: case Op::lwzx: case Op::lwzux:
    case Op::lhbrx: case Op::lwbrx: {
      const bool indexed = insn.op == Op::lbzx || insn.op == Op::lbzux || insn.op == Op::lhzx ||
                           insn.op == Op::lhzux || insn.op == Op::lhax || insn.op == Op::lhaux ||
                           insn.op == Op::lwzx || insn.op == Op::lwzux || insn.op == Op::lhbrx ||
                           insn.op == Op::lwbrx;
      if (indexed) m.ea_x(insn); else m.ea_d(insn);
      int width = 4;
      bool sign = false;
      switch (insn.op) {
        case Op::lbz: case Op::lbzu: case Op::lbzx: case Op::lbzux: width = 1; break;
        case Op::lhz: case Op::lhzu: case Op::lhzx: case Op::lhzux: width = 2; break;
        case Op::lha: case Op::lhau: case Op::lhax: case Op::lhaux: width = 2; sign = true; break;
        case Op::lhbrx: width = 2; break;
        case Op::lwbrx: width = 4; break;
        default: width = 4; break;
      }
      // Normal PowerPC memory is big-endian, so reverse after the host load.
      // The byte-reversed forms read what is already host-endian here.
      const bool need_reverse = !(insn.op == Op::lhbrx || insn.op == Op::lwbrx);
      if (width == 1) m.load_mem(width, sign, false);
      else m.load_mem(width, sign, need_reverse);
      m.store_gpr(T0, insn.rt);
      const bool update = insn.op == Op::lbzu || insn.op == Op::lbzux || insn.op == Op::lhzu ||
                          insn.op == Op::lhzux || insn.op == Op::lhau || insn.op == Op::lhaux ||
                          insn.op == Op::lwzu || insn.op == Op::lwzux;
      if (update) m.store_gpr(T2, insn.ra);
      return true;
    }

    case Op::stb: case Op::stbu: case Op::stbx: case Op::stbux:
    case Op::sth: case Op::sthu: case Op::sthx: case Op::sthux:
    case Op::stw: case Op::stwu: case Op::stwx: case Op::stwux:
    case Op::sthbrx: case Op::stwbrx: {
      const bool indexed = insn.op == Op::stbx || insn.op == Op::stbux || insn.op == Op::sthx ||
                           insn.op == Op::sthux || insn.op == Op::stwx || insn.op == Op::stwux ||
                           insn.op == Op::sthbrx || insn.op == Op::stwbrx;
      if (indexed) m.ea_x(insn); else m.ea_d(insn);
      m.load_gpr(T0, insn.rt);
      int width = 4;
      bool reverse = true;
      switch (insn.op) {
        case Op::stb: case Op::stbu: case Op::stbx: case Op::stbux: width = 1; reverse = false; break;
        case Op::sth: case Op::sthu: case Op::sthx: case Op::sthux: width = 2; break;
        case Op::sthbrx: width = 2; reverse = false; break;
        case Op::stwbrx: width = 4; reverse = false; break;
        default: width = 4; break;
      }
      m.store_mem(width, reverse);
      const bool update = insn.op == Op::stbu || insn.op == Op::stbux || insn.op == Op::sthu ||
                          insn.op == Op::sthux || insn.op == Op::stwu || insn.op == Op::stwux;
      if (update) m.store_gpr(T2, insn.ra);
      return true;
    }

    case Op::lmw: {
      m.ea_d(insn);
      for (unsigned reg = insn.rt; reg < 32; reg++) {
        m.host_address();
        m.e(ldrw_at(T0, T1, 0));
        m.e(revw(T0, T0));
        m.store_gpr(T0, reg);
        if (reg != 31) m.e(addw_i(T2, T2, 4));
      }
      return true;
    }
    case Op::stmw: {
      m.ea_d(insn);
      for (unsigned reg = insn.rt; reg < 32; reg++) {
        m.load_gpr(T0, reg);
        m.host_address();
        m.e(revw(T0, T0));
        m.e(strw_at(T0, T1, 0));
        if (reg != 31) m.e(addw_i(T2, T2, 4));
      }
      return true;
    }

    case Op::mfspr:
    case Op::mtspr: {
      const u32 spr = (u32)insn.ra | ((u32)insn.rb << 5);
      u32 offset;
      switch (spr) {
        case 1: offset = OFF(xer); break;
        case 8: offset = OFF(lr); break;
        case 9: offset = OFF(ctr); break;
        case 256: offset = OFF(vrsave); break;
        case 259: offset = OFF(sprg3); break;
        default: return false;
      }
      if (insn.op == Op::mfspr) {
        m.e(ldrw_at(T0, ST, offset));
        m.store_gpr(T0, insn.rt);
      } else {
        m.load_gpr(T0, insn.rt);
        m.e(strw_at(T0, ST, offset));
      }
      return true;
    }

    default:
      return false;
  }
}

using Entry = u32 (*)(PPCState*);

// Translation cache format, versioned because the emitter and PPCState layout
// are part of the contract. Each record is followed by its ARM64 bytes:
// magic u32, version u32, pc u32, instruction count u32, code bytes u32,
// hash u64.
constexpr u32 kCacheMagic = 0x50424331u;  // PBC1
constexpr u32 kCacheVersion = 2;
constexpr u32 kCacheHeader = 28;

u64 instruction_hash(const u8* mem, u32 pc, u32 count) {
  u64 hash = 1469598103934665603ull;
  for (u32 i = 0; i < count * 4; i++) {
    hash ^= mem[pc + i];
    hash *= 1099511628211ull;
  }
  return hash;
}

std::string cache_path() {
  const char* home = getenv("HOME");
  if (!home) return {};
  return std::string(home) + "/Library/Caches/PowerPCBridge/ppc-jit-v1.cache";
}

void ensure_cache_directory() {
  const char* home = getenv("HOME");
  if (!home) return;
  const std::string root = std::string(home) + "/Library/Caches";
  mkdir(root.c_str(), 0700);
  mkdir((root + "/PowerPCBridge").c_str(), 0700);
}

bool read_exact(int fd, void* out, size_t bytes) {
  return read(fd, out, bytes) == (ssize_t)bytes;
}

void load_cache() {
  WriteExecutive write;
  if (g_region.cache_loaded) return;
  g_region.cache_loaded = true;
  const std::string path = cache_path();
  if (path.empty()) return;
  int fd = open(path.c_str(), O_RDONLY);
  if (fd < 0) return;
  unsigned loaded = 0;
  for (;;) {
    u8 header[kCacheHeader];
    const ssize_t got = read(fd, header, sizeof(header));
    if (got == 0) break;
    if (got != (ssize_t)sizeof(header)) break;
    u32 magic, version, pc, count, code_bytes;
    u64 hash;
    __builtin_memcpy(&magic, header, 4);
    __builtin_memcpy(&version, header + 4, 4);
    __builtin_memcpy(&pc, header + 8, 4);
    __builtin_memcpy(&count, header + 12, 4);
    __builtin_memcpy(&code_bytes, header + 16, 4);
    __builtin_memcpy(&hash, header + 20, 8);
    if (magic != kCacheMagic || version != kCacheVersion || count == 0 ||
        count > kMaxBlockInsns || code_bytes == 0 || code_bytes > 8192) break;
    const u32 at = (g_region.used + 63u) & ~63u;
    if (at + code_bytes > kRegionSize) break;
    if (!read_exact(fd, g_region.base + at, code_bytes)) break;
    sys_icache_invalidate(g_region.base + at, code_bytes);
    g_region.used = (at + code_bytes + 63u) & ~63u;
    g_region.blocks[pc] = at;
    g_region.counts[pc] = count;
    g_region.hashes[pc] = hash;
    loaded++;
  }
  close(fd);
  if (getenv("POWERPCBRIDGE_JIT_CACHE_DEBUG")) std::fprintf(stderr, "bridge-jit cache: loaded %u blocks\n", loaded);
}

void save_cache_entry(u32 pc, u32 count, u64 hash, const void* code, u32 code_bytes) {
  const std::string path = cache_path();
  if (path.empty()) return;
  ensure_cache_directory();
  int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_APPEND, 0600);
  if (fd < 0) return;
  flock(fd, LOCK_EX);
  u8 header[kCacheHeader] = {};
  const u32 magic = kCacheMagic, version = kCacheVersion;
  __builtin_memcpy(header, &magic, 4);
  __builtin_memcpy(header + 4, &version, 4);
  __builtin_memcpy(header + 8, &pc, 4);
  __builtin_memcpy(header + 12, &count, 4);
  __builtin_memcpy(header + 16, &code_bytes, 4);
  __builtin_memcpy(header + 20, &hash, 8);
  const bool ok = write(fd, header, sizeof(header)) == (ssize_t)sizeof(header) &&
                  write(fd, code, code_bytes) == (ssize_t)code_bytes;
  flock(fd, LOCK_UN);
  close(fd);
  if (!ok) unlink(path.c_str());
}

bool ensure_region() {
  if (g_region.tried) return g_region.base != nullptr;
  g_region.tried = true;
  void* p = mmap(nullptr, kRegionSize, PROT_READ | PROT_WRITE | PROT_EXEC,
                 MAP_PRIVATE | MAP_ANON | MAP_JIT, -1, 0);
  if (p == MAP_FAILED) return false;
  g_region.base = (u8*)p;
  g_region.used = 0;
  return true;
}

u32 translate(PPCState& s, u32 pc, u32& count) {
  WriteExecutive write;
  const u32 start = pc;
  const u32 at = (g_region.used + 63u) & ~63u;
  if (at + kMaxBlockInsns * 40 * 4 + 64 > kRegionSize) return 0;
  g_region.used = at;

  Emitter m{(u32*)(g_region.base + at)};
  m.e(movx(ST, 0));
  m.e(ldrx_at(MEM, ST, OFF(mem)));

  u32 n = 0;
  bool ends_with_branch = false;
  while (n < kMaxBlockInsns) {
    const u32 word = load_guest32(s.mem, pc);
    const Insn insn = decode(word);
    if (!supported(insn)) break;
    if (insn.op == Op::b || insn.op == Op::bc || insn.op == Op::bclr || insn.op == Op::bcctr) {
      emit_branch(m, insn, pc);
      n++;
      ends_with_branch = true;
      break;
    }
    if (!emit_one(m, insn)) break;
    n++;
    pc += 4;
  }
  if (n == 0) return 0;

  if (!ends_with_branch) m.imm32(0, pc);
  m.e(ret());

  const u32 bytes = (u32)((u8*)m.p - (g_region.base + at));
  if (getenv("POWERPCBRIDGE_JIT_DUMP")) {
    std::fprintf(stderr, "bridge-jit block %08x count %u at %x:", start, n, at);
    for (const u32* q = (u32*)(g_region.base + at); q < m.p; q++) std::fprintf(stderr, " %08x", *q);
    std::fprintf(stderr, "\n");
    if (FILE* f = std::fopen("/tmp/powerpcbridge-jit.dump", "a")) {
      std::fprintf(f, "block %08x count %u:", start, n);
      for (const u32* q = (u32*)(g_region.base + at); q < m.p; q++) std::fprintf(f, " %08x", *q);
      std::fprintf(f, "\n");
      std::fclose(f);
    }
  }
  sys_icache_invalidate(g_region.base + at, bytes);
  g_region.used = (at + bytes + 63u) & ~63u;
  const u64 hash = instruction_hash(s.mem, start, n);
  g_region.blocks[start] = at;
  g_region.counts[start] = n;
  g_region.hashes[start] = hash;
  save_cache_entry(start, n, hash, g_region.base + at, bytes);
  count = n;
  return at;
}

}  // namespace

void jit_flush() {
  // Cached blocks are validated against the live guest instruction bytes every
  // time they are considered. Memory invalidation therefore does not need to
  // discard translations, which also lets reverted or unchanged code reuse them.
}

PPCStop jit_run(PPCState& s, u64 max_insns) {
  u64 left = max_insns;
  while (left) {
    const u32 pc = s.pc;
    u32 count = 0;
    u32 offset;
    {
      std::lock_guard<std::mutex> lock(g_region.mutex);
      if (!ensure_region()) return interpret(s, left);
      load_cache();
      auto found = g_region.blocks.find(pc);
      if (found == g_region.blocks.end()) {
        offset = translate(s, pc, count);
      } else {
        offset = found->second;
        count = g_region.counts[pc];
        if (g_region.hashes[pc] != instruction_hash(s.mem, pc, count)) offset = 0;
      }
    }

    // A translated block is atomic with respect to the instruction budget:
    // when fewer instructions remain than the block contains, interpret the
    // boundary instead of executing guest work the caller did not budget.
    if (!offset || count > left) {
      const PPCStop stop = interpret(s, 1);
      if (stop.kind != PPCStopKind::Budget) return stop;
      left--;
      continue;
    }

    Entry entry = (Entry)(void*)(g_region.base + offset);
    const u32 next = entry(&s);
    s.icount += count;
    left -= count;
    s.pc = next;
  }
  return {PPCStopKind::Budget, s.pc, 0};
}

}  // namespace bridgeppc

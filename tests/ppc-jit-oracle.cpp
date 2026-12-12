// Differential oracle for PowerPCBridge's ARM64 translator. The interpreter
// is the reference; every sequence and branch shape here must produce the same
// architectural state when translated.

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <sys/stat.h>

#include "cpu/ppc/ppc.h"

namespace bridgeppc {
PPCStop jit_run(PPCState& s, u64 max_insns);
PPCStop interpret(PPCState& s, u64 max_insns);
}

namespace {

void put(u8* mem, u32 at, u32 word) {
  word = __builtin_bswap32(word);
  std::memcpy(mem + at, &word, 4);
}

u32 xform(u32 rt, u32 ra, u32 rb, u32 xo) {
  return (31u << 26) | (rt << 21) | (ra << 16) | (rb << 11) | (xo << 1);
}

u32 dform(u32 primary, u32 rt, u32 ra, u32 imm) {
  return (primary << 26) | (rt << 21) | (ra << 16) | (imm & 0xffff);
}

u32 bcw(unsigned bo, unsigned bi, short displacement, bool link = false, bool absolute = false) {
  return (16u << 26) | (bo << 21) | (bi << 16) | (unsigned short)(displacement & ~3) |
         (link ? 1 : 0) | (absolute ? 2 : 0);
}

u32 bw(int displacement, bool link = false, bool absolute = false) {
  return (18u << 26) | ((unsigned)displacement & 0x03fffffc) | (link ? 1 : 0) | (absolute ? 2 : 0);
}

u32 xlform(unsigned xo, unsigned bo, unsigned bi, bool link = false) {
  return (19u << 26) | (bo << 21) | (bi << 16) | (xo << 1) | (link ? 1 : 0);
}

unsigned rng_state = 1;
unsigned rnd() {
  rng_state = rng_state * 1664525 + 1013904223;
  return rng_state;
}

bool same_state(const PPCState& a, const PPCState& b) {
  if (a.pc != b.pc || a.lr != b.lr || a.ctr != b.ctr || a.cr != b.cr || a.xer != b.xer) return false;
  for (int i = 0; i < 32; i++) if (a.gpr[i] != b.gpr[i]) return false;
  return true;
}

int branch_cases() {
  int bad = 0;
  int total = 0;
  const unsigned bos[] = {0, 1, 2, 3, 4, 8, 12, 13, 16, 20, 28, 31};
  for (bool link : {false, true}) {
    for (unsigned bo : bos) {
      for (unsigned bi : {0u, 7u, 29u}) {
        for (unsigned ctr : {0u, 1u, 5u}) {
          for (unsigned crbit : {0u, 1u}) {
            for (int kind = 0; kind < 4; kind++) {
              total++;
              u8* ma = (u8*)calloc(1, 0x20000);
              u8* mb = (u8*)calloc(1, 0x20000);
              PPCState a{}, b{};
              a.mem = ma;
              b.mem = mb;
              a.pc = b.pc = 0x8000;
              a.ctr = b.ctr = ctr;
              a.lr = b.lr = 0x12000;
              a.cr = b.cr = crbit ? (0x80000000u >> bi) : 0;
              u32 word;
              if (kind == 0) word = bcw(bo, bi, 0x40, link);
              else if (kind == 1) word = bw(0x80, link);
              else if (kind == 2) word = xlform(16, bo, bi, link);
              else word = xlform(528, bo, bi, link);
              put(ma, 0x8000, word);
              put(mb, 0x8000, word);
              bridgeppc::interpret(a, 1);
              bridgeppc::jit_run(b, 1);
              if (!same_state(a, b)) {
                bad++;
                std::fprintf(stderr, "branch mismatch kind=%d bo=%u bi=%u ctr=%u crbit=%u link=%d pc %x/%x lr %x/%x ctr %x/%x\n",
                             kind, bo, bi, ctr, crbit, link, a.pc, b.pc, a.lr, b.lr, a.ctr, b.ctr);
              }
              free(ma);
              free(mb);
            }
          }
        }
      }
    }
  }
  std::printf("branch oracle: %d cases, %d mismatches\n", total, bad);
  return bad;
}

int sequence_cases() {
  int bad = 0;
  for (int trial = 0; trial < 100; trial++) {
    rng_state = trial + 1;
    u8* ma = (u8*)calloc(1, 1 << 20);
    u8* mb = (u8*)calloc(1, 1 << 20);
    PPCState a{}, b{};
    a.mem = ma;
    b.mem = mb;
    a.pc = b.pc = 0x1000;
    for (int i = 0; i < 32; i++) a.gpr[i] = b.gpr[i] = i == 1 ? 0x8000 : rnd() & 0xffff;
    const int n = 2 + trial % 20;
    for (int k = 0; k < n; k++) {
      u32 word = 0;
      const int kind = rnd() % 11;
      const unsigned rt = 1 + rnd() % 8;
      const unsigned ra = 1 + rnd() % 8;
      const unsigned rb = 1 + rnd() % 8;
      switch (kind) {
        case 0: word = dform(14, rt, ra, rnd() & 0xff); break;
        case 1: word = dform(15, rt, ra, rnd() & 0xff); break;
        case 2: word = dform(7, rt, ra, rnd() & 0xff); break;
        case 3: word = dform(24 + (rnd() % 4), ra, rt, rnd() & 0xff); break;
        case 4: word = xform(ra, rt, rb, (unsigned[]){28, 60, 124, 284, 316, 412, 444, 476}[rnd() % 8]); break;
        case 5: word = xform(rt, ra, rb, 266); break;
        case 6: word = xform(rt, ra, rb, 80); break;
        case 7: word = xform(rt, ra, rb, 235); break;
        case 8: word = (21u << 26) | (rt << 21) | (ra << 16) | ((rnd() & 31) << 11) | ((rnd() & 31) << 6) | ((rnd() & 31) << 1); break;
        case 9: word = xform(ra, rt, rb, 24); break;
        default: word = xform(ra, rt, rb, 536); break;
      }
      put(ma, 0x1000 + 4 * k, word);
      put(mb, 0x1000 + 4 * k, word);
    }
    for (int k = 0; k < n; k++) bridgeppc::interpret(a, 1);
    bridgeppc::jit_run(b, n);
    if (!same_state(a, b) || std::memcmp(ma, mb, 0x9000) != 0) {
      bad++;
      std::fprintf(stderr, "sequence mismatch trial %d\n", trial);
    }
    free(ma);
    free(mb);
  }
  std::printf("sequence oracle: 100 cases, %d mismatches\n", bad);
  return bad;
}

}  // namespace

int main() {
  mkdir("/tmp/powerpcbridge-jit-oracle-home", 0700);
  setenv("HOME", "/tmp/powerpcbridge-jit-oracle-home", 1);
  const int bad = branch_cases() + sequence_cases();
  return bad == 0 ? 0 : 1;
}

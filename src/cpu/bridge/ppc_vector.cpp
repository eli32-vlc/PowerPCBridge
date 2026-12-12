// AltiVec execution for the PowerPCBridge core.
//
// PPCState keeps vector bytes reversed so host-native word lanes can be read
// directly. Functions named eB/eH/eW use the guest-visible big-endian lane
// numbering defined by the instruction set.

#include <cfenv>
#include <cmath>
#include <cstdint>

#include "cpu/ppc/ppc.h"
#include "cpu/rounding.h"

namespace bridgeppc {
namespace {

using Vec = PPCState::Vec;

inline u8& eB(Vec& v, int i) { return v.b[15 - i]; }
inline u16& eH(Vec& v, int i) { return v.h[7 - i]; }
inline u32& eW(Vec& v, int i) { return v.w[3 - i]; }
inline const u8& eB(const Vec& v, int i) { return v.b[15 - i]; }
inline const u16& eH(const Vec& v, int i) { return v.h[7 - i]; }
inline const u32& eW(const Vec& v, int i) { return v.w[3 - i]; }
inline s8& eSB(Vec& v, int i) { return v.sb[15 - i]; }
inline s16& eSH(Vec& v, int i) { return v.sh[7 - i]; }
inline s32& eSW(Vec& v, int i) { return v.sw[3 - i]; }
inline const s8& eSB(const Vec& v, int i) { return v.sb[15 - i]; }
inline const s16& eSH(const Vec& v, int i) { return v.sh[7 - i]; }
inline const s32& eSW(const Vec& v, int i) { return v.sw[3 - i]; }

#define FOR_B for (int i = 0; i < 16; i++)
#define FOR_H for (int i = 0; i < 8; i++)
#define FOR_W for (int i = 0; i < 4; i++)

inline u8 clamp_u8(s32 x, bool& sat) {
  if (x < 0) { sat = true; return 0; }
  if (x > 255) { sat = true; return 255; }
  return (u8)x;
}
inline s8 clamp_s8(s32 x, bool& sat) {
  if (x < -128) { sat = true; return -128; }
  if (x > 127) { sat = true; return 127; }
  return (s8)x;
}
inline u16 clamp_u16(s32 x, bool& sat) {
  if (x < 0) { sat = true; return 0; }
  if (x > 65535) { sat = true; return 65535; }
  return (u16)x;
}
inline u16 clamp_u16_wide(u32 x, bool& sat) {
  if (x > 65535) { sat = true; return 65535; }
  return (u16)x;
}
inline s16 clamp_s16(s32 x, bool& sat) {
  if (x < -32768) { sat = true; return -32768; }
  if (x > 32767) { sat = true; return 32767; }
  return (s16)x;
}
inline u32 clamp_u32(s64 x, bool& sat) {
  if (x < 0) { sat = true; return 0; }
  if (x > 0xffffffffll) { sat = true; return 0xffffffffu; }
  return (u32)x;
}
inline s32 clamp_s32(s64 x, bool& sat) {
  if (x < INT32_MIN) { sat = true; return INT32_MIN; }
  if (x > INT32_MAX) { sat = true; return INT32_MAX; }
  return (s32)x;
}

inline u8 rol8(u8 x, unsigned n) { return n ? (u8)((x << n) | (x >> (8 - n))) : x; }
inline u16 rol16(u16 x, unsigned n) { return n ? (u16)((x << n) | (x >> (16 - n))) : x; }
inline u32 rol32(u32 x, unsigned n) { return n ? (x << n) | (x >> (32 - n)) : x; }

inline float vec_max(float a, float b) {
  if (std::isnan(a)) return a;
  if (std::isnan(b)) return b;
  if (a > b) return a;
  if (b > a) return b;
  return std::signbit(a) ? b : a;
}
inline float vec_min(float a, float b) {
  if (std::isnan(a)) return a;
  if (std::isnan(b)) return b;
  if (a < b) return a;
  if (b < a) return b;
  return std::signbit(a) ? a : b;
}

__attribute__((noinline)) inline float negate_vec_result(float x) {
  if (std::isnan(x)) return x;
  u32 bits;
  __builtin_memcpy(&bits, &x, 4);
  bits ^= 0x80000000u;
  __builtin_memcpy(&x, &bits, 4);
  return x;
}

struct NearestFloats {
  int previous;
  NearestFloats() : previous(host_rounding_now()) {
    if (previous != FE_TONEAREST) host_rounding(FE_TONEAREST);
  }
  ~NearestFloats() {
    if (previous != FE_TONEAREST) host_rounding(previous);
  }
};

void compare_record(PPCState& s, bool all, bool none) {
  s.cr = (s.cr & ~0xF0u) | ((all ? 8u : 0u) << 4) | ((none ? 2u : 0u) << 4);
}

bool vector_compare(PPCState& s, u32 word, const Vec& a, const Vec& b, Vec& out) {
  bool all = true;
  bool none = true;
#define CMPB(expr) FOR_B { const bool hit = (expr); eB(out, i) = hit ? 0xff : 0; all &= hit; none &= !hit; }
#define CMPH(expr) FOR_H { const bool hit = (expr); eH(out, i) = hit ? 0xffff : 0; all &= hit; none &= !hit; }
#define CMPW(expr) FOR_W { const bool hit = (expr); eW(out, i) = hit ? 0xffffffffu : 0; all &= hit; none &= !hit; }
  switch (word & 0x3ff) {
    case 6: CMPB(eB(a, i) == eB(b, i)); break;
    case 70: CMPH(eH(a, i) == eH(b, i)); break;
    case 134: CMPW(eW(a, i) == eW(b, i)); break;
    case 518: CMPB(eB(a, i) > eB(b, i)); break;
    case 582: CMPH(eH(a, i) > eH(b, i)); break;
    case 646: CMPW(eW(a, i) > eW(b, i)); break;
    case 774: CMPB(eSB(a, i) > eSB(b, i)); break;
    case 838: CMPH(eSH(a, i) > eSH(b, i)); break;
    case 902: CMPW(eSW(a, i) > eSW(b, i)); break;
    case 198: CMPW(a.f[3 - i] == b.f[3 - i]); break;
    case 454: CMPW(a.f[3 - i] >= b.f[3 - i]); break;
    case 710: CMPW(a.f[3 - i] > b.f[3 - i]); break;
    case 966: {
      bool inside = true;
      FOR_W {
        const float x = a.f[3 - i], bound = b.f[3 - i];
        const bool high = x <= bound;
        const bool low = x >= -bound;
        eW(out, i) = (high ? 0 : 0x80000000u) | (low ? 0 : 0x40000000u);
        inside &= high && low;
      }
      all = false;
      none = inside;
      break;
    }
    default: return false;
  }
#undef CMPB
#undef CMPH
#undef CMPW
  if (word & 0x400) compare_record(s, all, none);
  return true;
}

}  // namespace

bool vector_memory(PPCState& s, u32 word) {
  const unsigned vd = (word >> 21) & 31;
  const unsigned ra = (word >> 16) & 31;
  const unsigned rb = (word >> 11) & 31;
  u32 ea = (ra ? s.gpr[ra] : 0) + s.gpr[rb];
  Vec& v = s.vr[vd];
  u8* mem = s.mem;
  switch ((word >> 1) & 0x3ff) {
    case 103:
    case 359: {
      const u8* p = mem + (ea & ~15u);
      FOR_B eB(v, i) = p[i];
      return true;
    }
    case 231:
    case 487: {
      u8* p = mem + (ea & ~15u);
      FOR_B p[i] = eB(v, i);
      return true;
    }
    case 7:
      eB(v, ea & 15) = mem[ea];
      return true;
    case 39:
      ea &= ~1u;
      eH(v, (ea & 15) >> 1) = (u16)((mem[ea] << 8) | mem[ea + 1]);
      return true;
    case 71:
      ea &= ~3u;
      eW(v, (ea & 15) >> 2) = ((u32)mem[ea] << 24) | ((u32)mem[ea + 1] << 16) |
                              ((u32)mem[ea + 2] << 8) | mem[ea + 3];
      return true;
    case 135:
      mem[ea] = eB(v, ea & 15);
      return true;
    case 167: {
      ea &= ~1u;
      const u16 x = eH(v, (ea & 15) >> 1);
      mem[ea] = (u8)(x >> 8);
      mem[ea + 1] = (u8)x;
      return true;
    }
    case 199: {
      ea &= ~3u;
      const u32 x = eW(v, (ea & 15) >> 2);
      mem[ea] = (u8)(x >> 24);
      mem[ea + 1] = (u8)(x >> 16);
      mem[ea + 2] = (u8)(x >> 8);
      mem[ea + 3] = (u8)x;
      return true;
    }
    case 6:
      FOR_B eB(v, i) = (u8)((ea & 15) + (u32)i);
      return true;
    case 38:
      FOR_B eB(v, i) = (u8)(16 - (ea & 15) + (u32)i);
      return true;
    default:
      return false;
  }
}

bool vector_execute(PPCState& s, u32 word) {
  const unsigned vd = (word >> 21) & 31;
  const unsigned va = (word >> 16) & 31;
  const unsigned vb = (word >> 11) & 31;
  const unsigned vc = (word >> 6) & 31;
  const Vec a = s.vr[va];
  const Vec b = s.vr[vb];
  const Vec c = s.vr[vc];
  Vec r{};
  bool sat = false;

  if ((word & 0x3f) >= 32) {
    switch (word & 0x3f) {
      case 32: FOR_H eSH(r, i) = clamp_s16(((eSH(a, i) * eSH(b, i)) >> 15) + eSH(c, i), sat); break;
      case 33: FOR_H eSH(r, i) = clamp_s16(((eSH(a, i) * eSH(b, i) + 0x4000) >> 15) + eSH(c, i), sat); break;
      case 34: FOR_H eH(r, i) = (u16)((u32)eH(a, i) * eH(b, i) + eH(c, i)); break;
      case 36:
        FOR_W {
          u32 sum = eW(c, i);
          for (int k = 0; k < 4; k++) sum += (u32)eB(a, 4 * i + k) * eB(b, 4 * i + k);
          eW(r, i) = sum;
        }
        break;
      case 37:
        FOR_W {
          u32 sum = eW(c, i);
          for (int k = 0; k < 4; k++) sum += (u32)(eSB(a, 4 * i + k) * (s32)eB(b, 4 * i + k));
          eW(r, i) = sum;
        }
        break;
      case 38:
        FOR_W eW(r, i) = eW(c, i) + (u32)eH(a, 2 * i) * eH(b, 2 * i) +
                         (u32)eH(a, 2 * i + 1) * eH(b, 2 * i + 1);
        break;
      case 39:
        FOR_W {
          const s64 sum = (s64)eW(c, i) + (s64)((u64)eH(a, 2 * i) * eH(b, 2 * i)) +
                          (s64)((u64)eH(a, 2 * i + 1) * eH(b, 2 * i + 1));
          eW(r, i) = clamp_u32(sum, sat);
        }
        break;
      case 40:
        FOR_W eW(r, i) = eW(c, i) + (u32)(eSH(a, 2 * i) * eSH(b, 2 * i)) +
                         (u32)(eSH(a, 2 * i + 1) * eSH(b, 2 * i + 1));
        break;
      case 41:
        FOR_W {
          const s64 sum = (s64)eSW(c, i) + (s64)eSH(a, 2 * i) * eSH(b, 2 * i) +
                          (s64)eSH(a, 2 * i + 1) * eSH(b, 2 * i + 1);
          eSW(r, i) = clamp_s32(sum, sat);
        }
        break;
      case 42: FOR_W eW(r, i) = (eW(a, i) & ~eW(c, i)) | (eW(b, i) & eW(c, i)); break;
      case 43:
        FOR_B {
          const unsigned lane = eB(c, i) & 31;
          eB(r, i) = lane < 16 ? eB(a, lane) : eB(b, lane - 16);
        }
        break;
      case 44: {
        const int shift = (int)(vc & 15);
        FOR_B eB(r, i) = i + shift < 16 ? eB(a, i + shift) : eB(b, i + shift - 16);
        break;
      }
      case 46: {
        const NearestFloats nearest;
        FOR_W r.f[i] = fmaf(a.f[i], c.f[i], b.f[i]);
        break;
      }
      case 47: {
        const NearestFloats nearest;
        FOR_W r.f[i] = negate_vec_result(fmaf(a.f[i], c.f[i], -b.f[i]));
        break;
      }
      default: return false;
    }
    s.vr[vd] = r;
    if (sat) s.vscr |= 1;
    return true;
  }

  if ((word & 0x3f) == 6) {
    if (!vector_compare(s, word, a, b, r)) return false;
    s.vr[vd] = r;
    return true;
  }

  const s32 simm = ((s32)va << 27) >> 27;
  switch (word & 0x7ff) {
    case 0: FOR_B eB(r, i) = (u8)(eB(a, i) + eB(b, i)); break;
    case 64: FOR_H eH(r, i) = (u16)(eH(a, i) + eH(b, i)); break;
    case 128: FOR_W eW(r, i) = eW(a, i) + eW(b, i); break;
    case 384: FOR_W eW(r, i) = (u32)(((u64)eW(a, i) + eW(b, i)) >> 32); break;
    case 512: FOR_B eB(r, i) = clamp_u8(eB(a, i) + eB(b, i), sat); break;
    case 576: FOR_H eH(r, i) = clamp_u16(eH(a, i) + eH(b, i), sat); break;
    case 640: FOR_W eW(r, i) = clamp_u32((s64)eW(a, i) + eW(b, i), sat); break;
    case 768: FOR_B eSB(r, i) = clamp_s8(eSB(a, i) + eSB(b, i), sat); break;
    case 832: FOR_H eSH(r, i) = clamp_s16(eSH(a, i) + eSH(b, i), sat); break;
    case 896: FOR_W eSW(r, i) = clamp_s32((s64)eSW(a, i) + eSW(b, i), sat); break;

    case 1024: FOR_B eB(r, i) = (u8)(eB(a, i) - eB(b, i)); break;
    case 1088: FOR_H eH(r, i) = (u16)(eH(a, i) - eH(b, i)); break;
    case 1152: FOR_W eW(r, i) = eW(a, i) - eW(b, i); break;
    case 1408: FOR_W eW(r, i) = eW(a, i) >= eW(b, i) ? 1 : 0; break;
    case 1536: FOR_B eB(r, i) = clamp_u8(eB(a, i) - eB(b, i), sat); break;
    case 1600: FOR_H eH(r, i) = clamp_u16(eH(a, i) - eH(b, i), sat); break;
    case 1664: FOR_W eW(r, i) = clamp_u32((s64)eW(a, i) - eW(b, i), sat); break;
    case 1792: FOR_B eSB(r, i) = clamp_s8(eSB(a, i) - eSB(b, i), sat); break;
    case 1856: FOR_H eSH(r, i) = clamp_s16(eSH(a, i) - eSH(b, i), sat); break;
    case 1920: FOR_W eSW(r, i) = clamp_s32((s64)eSW(a, i) - eSW(b, i), sat); break;

    case 2: FOR_B eB(r, i) = eB(a, i) > eB(b, i) ? eB(a, i) : eB(b, i); break;
    case 66: FOR_H eH(r, i) = eH(a, i) > eH(b, i) ? eH(a, i) : eH(b, i); break;
    case 130: FOR_W eW(r, i) = eW(a, i) > eW(b, i) ? eW(a, i) : eW(b, i); break;
    case 258: FOR_B eSB(r, i) = eSB(a, i) > eSB(b, i) ? eSB(a, i) : eSB(b, i); break;
    case 322: FOR_H eSH(r, i) = eSH(a, i) > eSH(b, i) ? eSH(a, i) : eSH(b, i); break;
    case 386: FOR_W eSW(r, i) = eSW(a, i) > eSW(b, i) ? eSW(a, i) : eSW(b, i); break;
    case 514: FOR_B eB(r, i) = eB(a, i) < eB(b, i) ? eB(a, i) : eB(b, i); break;
    case 578: FOR_H eH(r, i) = eH(a, i) < eH(b, i) ? eH(a, i) : eH(b, i); break;
    case 642: FOR_W eW(r, i) = eW(a, i) < eW(b, i) ? eW(a, i) : eW(b, i); break;
    case 770: FOR_B eSB(r, i) = eSB(a, i) < eSB(b, i) ? eSB(a, i) : eSB(b, i); break;
    case 834: FOR_H eSH(r, i) = eSH(a, i) < eSH(b, i) ? eSH(a, i) : eSH(b, i); break;
    case 898: FOR_W eSW(r, i) = eSW(a, i) < eSW(b, i) ? eSW(a, i) : eSW(b, i); break;

    case 1026: FOR_B eB(r, i) = (u8)((eB(a, i) + eB(b, i) + 1) >> 1); break;
    case 1090: FOR_H eH(r, i) = (u16)((eH(a, i) + eH(b, i) + 1) >> 1); break;
    case 1154: FOR_W eW(r, i) = (u32)(((u64)eW(a, i) + eW(b, i) + 1) >> 1); break;
    case 1282: FOR_B eSB(r, i) = (s8)((eSB(a, i) + eSB(b, i) + 1) >> 1); break;
    case 1346: FOR_H eSH(r, i) = (s16)((eSH(a, i) + eSH(b, i) + 1) >> 1); break;
    case 1410: FOR_W eSW(r, i) = (s32)(((s64)eSW(a, i) + eSW(b, i) + 1) >> 1); break;

    case 4: FOR_B eB(r, i) = rol8(eB(a, i), eB(b, i) & 7); break;
    case 68: FOR_H eH(r, i) = rol16(eH(a, i), eH(b, i) & 15); break;
    case 132: FOR_W eW(r, i) = rol32(eW(a, i), eW(b, i) & 31); break;
    case 260: FOR_B eB(r, i) = (u8)(eB(a, i) << (eB(b, i) & 7)); break;
    case 324: FOR_H eH(r, i) = (u16)(eH(a, i) << (eH(b, i) & 15)); break;
    case 388: FOR_W eW(r, i) = eW(a, i) << (eW(b, i) & 31); break;
    case 516: FOR_B eB(r, i) = (u8)(eB(a, i) >> (eB(b, i) & 7)); break;
    case 580: FOR_H eH(r, i) = (u16)(eH(a, i) >> (eH(b, i) & 15)); break;
    case 644: FOR_W eW(r, i) = eW(a, i) >> (eW(b, i) & 31); break;
    case 772: FOR_B eSB(r, i) = (s8)(eSB(a, i) >> (eB(b, i) & 7)); break;
    case 836: FOR_H eSH(r, i) = (s16)(eSH(a, i) >> (eH(b, i) & 15)); break;
    case 900: FOR_W eSW(r, i) = eSW(a, i) >> (eW(b, i) & 31); break;
    case 452: {
      const int shift = eB(b, 15) & 7;
      FOR_B eB(r, i) = (u8)((eB(a, i) << shift) | (i < 15 ? eB(a, i + 1) >> (8 - shift) : 0));
      break;
    }
    case 708: {
      const int shift = eB(b, 15) & 7;
      FOR_B eB(r, i) = (u8)((eB(a, i) >> shift) | (i ? eB(a, i - 1) << (8 - shift) : 0));
      break;
    }
    case 1036: {
      const int shift = (eB(b, 15) >> 3) & 15;
      FOR_B eB(r, i) = i + shift < 16 ? eB(a, i + shift) : 0;
      break;
    }
    case 1100: {
      const int shift = (eB(b, 15) >> 3) & 15;
      FOR_B eB(r, i) = i >= shift ? eB(a, i - shift) : 0;
      break;
    }

    case 1028: FOR_W eW(r, i) = eW(a, i) & eW(b, i); break;
    case 1092: FOR_W eW(r, i) = eW(a, i) & ~eW(b, i); break;
    case 1156: FOR_W eW(r, i) = eW(a, i) | eW(b, i); break;
    case 1220: FOR_W eW(r, i) = eW(a, i) ^ eW(b, i); break;
    case 1284: FOR_W eW(r, i) = ~(eW(a, i) | eW(b, i)); break;

    case 8: FOR_H eH(r, i) = (u16)(eB(a, 2 * i + 1) * eB(b, 2 * i + 1)); break;
    case 520: FOR_H eH(r, i) = (u16)(eB(a, 2 * i) * eB(b, 2 * i)); break;
    case 264: FOR_H eSH(r, i) = (s16)(eSB(a, 2 * i + 1) * eSB(b, 2 * i + 1)); break;
    case 776: FOR_H eSH(r, i) = (s16)(eSB(a, 2 * i) * eSB(b, 2 * i)); break;
    case 72: FOR_W eW(r, i) = (u32)eH(a, 2 * i + 1) * eH(b, 2 * i + 1); break;
    case 584: FOR_W eW(r, i) = (u32)eH(a, 2 * i) * eH(b, 2 * i); break;
    case 328: FOR_W eSW(r, i) = eSH(a, 2 * i + 1) * eSH(b, 2 * i + 1); break;
    case 840: FOR_W eSW(r, i) = eSH(a, 2 * i) * eSH(b, 2 * i); break;

    case 1544:
      FOR_W {
        s64 sum = eW(b, i);
        for (int k = 0; k < 4; k++) sum += eB(a, 4 * i + k);
        eW(r, i) = clamp_u32(sum, sat);
      }
      break;
    case 1800:
      FOR_W {
        s64 sum = eSW(b, i);
        for (int k = 0; k < 4; k++) sum += eSB(a, 4 * i + k);
        eSW(r, i) = clamp_s32(sum, sat);
      }
      break;
    case 1608:
      FOR_W eSW(r, i) = clamp_s32((s64)eSW(b, i) + eSH(a, 2 * i) + eSH(a, 2 * i + 1), sat);
      break;
    case 1672:
      eSW(r, 1) = clamp_s32((s64)eSW(a, 0) + eSW(a, 1) + eSW(b, 1), sat);
      eSW(r, 3) = clamp_s32((s64)eSW(a, 2) + eSW(a, 3) + eSW(b, 3), sat);
      break;
    case 1928:
      eSW(r, 3) = clamp_s32((s64)eSW(a, 0) + eSW(a, 1) + eSW(a, 2) + eSW(a, 3) + eSW(b, 3), sat);
      break;

    case 12: for (int i = 0; i < 8; i++) { eB(r, 2 * i) = eB(a, i); eB(r, 2 * i + 1) = eB(b, i); } break;
    case 268: for (int i = 0; i < 8; i++) { eB(r, 2 * i) = eB(a, 8 + i); eB(r, 2 * i + 1) = eB(b, 8 + i); } break;
    case 76: for (int i = 0; i < 4; i++) { eH(r, 2 * i) = eH(a, i); eH(r, 2 * i + 1) = eH(b, i); } break;
    case 332: for (int i = 0; i < 4; i++) { eH(r, 2 * i) = eH(a, 4 + i); eH(r, 2 * i + 1) = eH(b, 4 + i); } break;
    case 140: for (int i = 0; i < 2; i++) { eW(r, 2 * i) = eW(a, i); eW(r, 2 * i + 1) = eW(b, i); } break;
    case 396: for (int i = 0; i < 2; i++) { eW(r, 2 * i) = eW(a, 2 + i); eW(r, 2 * i + 1) = eW(b, 2 + i); } break;

    case 524: FOR_B eB(r, i) = eB(b, va & 15); break;
    case 588: FOR_H eH(r, i) = eH(b, va & 7); break;
    case 652: FOR_W eW(r, i) = eW(b, va & 3); break;
    case 780: FOR_B eSB(r, i) = (s8)simm; break;
    case 844: FOR_H eSH(r, i) = (s16)simm; break;
    case 908: FOR_W eSW(r, i) = simm; break;

    case 14: for (int i = 0; i < 8; i++) { eB(r, i) = (u8)eH(a, i); eB(r, 8 + i) = (u8)eH(b, i); } break;
    case 78: for (int i = 0; i < 4; i++) { eH(r, i) = (u16)eW(a, i); eH(r, 4 + i) = (u16)eW(b, i); } break;
    case 142: for (int i = 0; i < 8; i++) { eB(r, i) = clamp_u8(eH(a, i), sat); eB(r, 8 + i) = clamp_u8(eH(b, i), sat); } break;
    case 206: for (int i = 0; i < 4; i++) { eH(r, i) = clamp_u16_wide(eW(a, i), sat); eH(r, 4 + i) = clamp_u16_wide(eW(b, i), sat); } break;
    case 270: for (int i = 0; i < 8; i++) { eB(r, i) = clamp_u8(eSH(a, i), sat); eB(r, 8 + i) = clamp_u8(eSH(b, i), sat); } break;
    case 334: for (int i = 0; i < 4; i++) { eH(r, i) = clamp_u16(eSW(a, i), sat); eH(r, 4 + i) = clamp_u16(eSW(b, i), sat); } break;
    case 398: for (int i = 0; i < 8; i++) { eSB(r, i) = clamp_s8(eSH(a, i), sat); eSB(r, 8 + i) = clamp_s8(eSH(b, i), sat); } break;
    case 462: for (int i = 0; i < 4; i++) { eSH(r, i) = clamp_s16(eSW(a, i), sat); eSH(r, 4 + i) = clamp_s16(eSW(b, i), sat); } break;
    case 782:
      for (int i = 0; i < 8; i++) {
        const u32 pixel = i < 4 ? eW(a, i) : eW(b, i - 4);
        eH(r, i) = (u16)((((pixel >> 24) & 1) << 15) | (((pixel >> 19) & 0x1f) << 10) |
                         (((pixel >> 11) & 0x1f) << 5) | ((pixel >> 3) & 0x1f));
      }
      break;

    case 526: FOR_H eSH(r, i) = eSB(b, i); break;
    case 654: FOR_H eSH(r, i) = eSB(b, 8 + i); break;
    case 590: FOR_W eSW(r, i) = eSH(b, i); break;
    case 718: FOR_W eSW(r, i) = eSH(b, 4 + i); break;
    case 846:
    case 974:
      FOR_W {
        const u32 pixel = eH(b, ((word & 0x7ff) == 846 ? 0 : 4) + i);
        eW(r, i) = ((pixel & 0x8000) ? 0xff000000u : 0) | (((pixel >> 10) & 0x1f) << 16) |
                   (((pixel >> 5) & 0x1f) << 8) | (pixel & 0x1f);
      }
      break;

    case 10: { const NearestFloats n; FOR_W r.f[i] = a.f[i] + b.f[i]; break; }
    case 74: { const NearestFloats n; FOR_W r.f[i] = a.f[i] - b.f[i]; break; }
    case 1034: FOR_W r.f[i] = vec_max(a.f[i], b.f[i]); break;
    case 1098: FOR_W r.f[i] = vec_min(a.f[i], b.f[i]); break;
    case 266: { const NearestFloats n; FOR_W r.f[i] = 1.0f / b.f[i]; break; }
    case 330: { const NearestFloats n; FOR_W r.f[i] = 1.0f / std::sqrt(b.f[i]); break; }
    case 394: { const NearestFloats n; FOR_W r.f[i] = exp2f(b.f[i]); break; }
    case 458: { const NearestFloats n; FOR_W r.f[i] = log2f(b.f[i]); break; }
    case 522: { const NearestFloats n; FOR_W r.f[i] = rintf(b.f[i]); break; }
    case 586: FOR_W r.f[i] = truncf(b.f[i]); break;
    case 650: FOR_W r.f[i] = ceilf(b.f[i]); break;
    case 714: FOR_W r.f[i] = floorf(b.f[i]); break;
    case 778: { const NearestFloats n; FOR_W r.f[3 - i] = (float)std::ldexp((double)eW(b, i), -(int)va); break; }
    case 842: { const NearestFloats n; FOR_W r.f[3 - i] = (float)std::ldexp((double)eSW(b, i), -(int)va); break; }
    case 906:
    case 970:
      FOR_W {
        const double scaled = std::ldexp((double)b.f[3 - i], (int)va);
        if (std::isnan(scaled)) {
          eW(r, i) = 0;
        } else if ((word & 0x7ff) == 906) {
          eW(r, i) = clamp_u32(scaled >= 4294967296.0 ? 0x100000000ll : scaled <= -1.0 ? -1 : (s64)scaled, sat);
        } else {
          eSW(r, i) = clamp_s32(scaled >= 2147483648.0 ? 0x80000000ll : scaled <= -2147483649.0 ? -0x80000001ll : (s64)scaled, sat);
        }
      }
      break;

    case 1540: eW(r, 3) = s.vscr; break;
    case 1604:
      s.vscr = eW(b, 3) & 0x00010001u;
      return true;
    default:
      return false;
  }

  s.vr[vd] = r;
  if (sat) s.vscr |= 1;
  return true;
}

#undef FOR_B
#undef FOR_H
#undef FOR_W

}  // namespace bridgeppc

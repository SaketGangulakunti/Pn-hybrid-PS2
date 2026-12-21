/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Reference EE interpreter: the built-in fallback core of the hybrid system
 * and the correctness oracle for the ARM64 recompiler (the E2E test runs the
 * same program on both and requires identical results).
 *
 * v1.3 implements every impl==Native and impl==InterpOnly instruction of the
 * "retail coverage" ISA (see pn_decode.c): the MIPS III integer core, the
 * EE 128-bit media (MMI) set, the full EE COP1 FPU with the documented
 * R5900 data model, and the second integer accumulator. Anything else sets
 * fallback_pending_reason and returns, so the dispatcher can hand the block
 * to a full open-source core (Play! adapter) in production.
 *
 * MIPS III / R5900 semantics:
 *   - GPRs are 128-bit; the integer ISA operates on the low 64 bits [0]
 *   - 32-bit shift/logical results (SLL/SRL/SRA/SRLV/...) sign-extend to 64
 *   - LUI result is sign-extended  (imm16 << 16)
 *   - LW sign-extends, LB/LH sign-extend, LBU/LHU zero-extend
 *   - LQ/SQ move the full 128 bits of one register
 *   - memory endianness follows the binary: retail BE, ps2sdk LE
 *   - FPU: no Inf/NaN results (overflow saturates to +/-Fmax, denormals
 *     flush to signed zero, divide-by-zero yields +/-Fmax), inputs with
 *     exponent 255 are treated as +/-Fmax, CVT.W truncates toward zero
 *   - ADD/ADDI overflow traps are not implemented (matches the documented
 *     behavior of EE games, which never rely on the trap)
 */
#include "pnrt/pnrt.h"
#include "pnrt/pn_isa.h"

static inline uint64_t sext32(uint64_t v) { return (uint64_t)(int64_t)(int32_t)v; }
static inline uint64_t sext16(uint64_t v) { return (uint64_t)(int64_t)(int16_t)v; }

/* ------------------------------------------------------- FPU data model */
/* R5900 FPU: exponent 255 patterns do not mean Inf/NaN; denormals do not
 * exist. Inputs with exponent 255 are clamped to +/-Fmax, denormal inputs
 * become signed zero, and results are fixed the same way (PCSX2-compatible
 * model, which is the empirically game-tested interpretation). */
#define PN_F32_MAX 0x7F7FFFFFu

static inline uint32_t fpu_norm_in(uint32_t raw) {
  uint32_t e = raw & 0x7F800000u;
  if (e == 0) return raw & 0x80000000u;
  if (e == 0x7F800000u) return (raw & 0x80000000u) | PN_F32_MAX;
  return raw;
}
static inline uint32_t fpu_fix_out(uint32_t raw) {
  uint32_t e = raw & 0x7F800000u;
  if (e == 0x7F800000u) return (raw & 0x80000000u) | PN_F32_MAX;
  if (e == 0 && (raw & 0x007FFFFFu)) return raw & 0x80000000u;
  return raw;
}

static inline uint32_t f32_bits(float f) {
  uint32_t b;
  __builtin_memcpy(&b, &f, 4);
  return b;
}
static inline float bits_f32(uint32_t b) {
  float f;
  __builtin_memcpy(&f, &b, 4);
  return f;
}
/* fpuDouble input model, in double precision for exact evaluation */
static inline double f_in_d(uint32_t raw) {
  return (double)bits_f32(fpu_norm_in(raw));
}
static inline uint32_t f_out(float f) { return fpu_fix_out(f32_bits(f)); }

static inline uint32_t fpr_in(const pn_ee_state* s, int r) {
  return (uint32_t)(s->fpr[r] & 0xFFFFFFFFu);
}
static inline void fpr_set(pn_ee_state* s, int r, uint32_t v) {
  s->fpr[r] = v;
}

/* integer-order trick used by EE MAX.S/MIN.S (raw bit patterns compared as
 * signed 32-bit integers; matches PCSX2 fp_max/fp_min exactly) */
static inline uint32_t fp_max(uint32_t a, uint32_t b) {
  return ((int32_t)a < 0 && (int32_t)b < 0)
             ? (uint32_t)((a < b) ? a : b)
             : (uint32_t)((a > b) ? a : b);
}
static inline uint32_t fp_min(uint32_t a, uint32_t b) {
  return ((int32_t)a < 0 && (int32_t)b < 0)
             ? (uint32_t)((a > b) ? a : b)
             : (uint32_t)((a < b) ? a : b);
}

/* --------------------------------------------- correctly rounded sqrtf */
/* Freestanding bit-exact single-precision square root (fdlibm-style integer
 * method): exact integer sqrt of a 50/51-bit significand, then one correctly
 * rounded step to the 24-bit float significand. Used by the interpreter so it
 * never links libm; the ARM64 emitter uses the hardware fsqrt, which is
 * IEEE-exact - identical results, independently verified by the host test
 * suite against libm sqrtf.
 * Semantics: sqrt(|x|) per the EE model (PCSX2 takes fabs); +/-0 and
 * denormals give 0; exp-255 inputs were clamped to +/-Fmax by fpu_norm_in. */
static uint32_t pn_fpu_sqrt(uint32_t x_raw) {
  uint32_t ix = fpu_norm_in(x_raw) & 0x7FFFFFFFu;  /* fabs + clamp */
  uint32_t e = (ix >> 23) & 0xFFu;
  if (e == 0) return 0;              /* +/-0 and denormals -> 0 */
  uint32_t mant = (ix & 0x007FFFFFu) | 0x00800000u;  /* 24-bit significand */
  int32_t E = (int32_t)e - 150;      /* value = mant * 2^E */
  uint64_t m = (uint64_t)mant << 26; /* value = m * 2^(E-26) */
  int32_t Ef = E - 26;
  if (Ef & 1) { m <<= 1; Ef -= 1; }  /* make the exponent even */
  /* integer sqrt of m (49-51 bits): classic digit-by-digit method with the
   * start bit at the largest power of four not exceeding m */
  uint64_t q = 0;
  uint64_t bit = 1ull << 62;
  while (bit > m) bit >>= 2;
  while (bit) {
    uint64_t t = q + bit;
    if (m >= t) { m -= t; q = (q >> 1) + bit; }
    else { q >>= 1; }
    bit >>= 2;
  }
  /* exact sqrt = (q + delta) * 2^(Ef/2), delta = m / (sqrt(m0)+q) in [0,1).
   * Normalize the significand N = round-even(s / 2^d) into [2^23, 2^24):
   *   q in [2^25, 2^25.5) -> d=4 ; q in [2^24.5, 2^25) -> d=2 */
  uint64_t N;
  int32_t e_res;
  if (q >= (1ull << 25)) {
    uint64_t h = q >> 2;
    uint64_t l = q & 3;
    if (l > 2) N = h + 1;
    else if (l < 2) N = h;
    else if (m > 0) N = h + 1;          /* beyond the tie */
    else N = h + (h & 1);                /* exact tie: round to even */
    e_res = (Ef >> 1) + 152;
  } else {
    uint64_t h = q >> 1;
    uint64_t l = q & 1;
    if (l == 0) N = h;
    else if (m > 0) N = h + 1;          /* beyond the tie */
    else N = h + (h & 1);                /* exact tie: round to even */
    e_res = (Ef >> 1) + 151;
  }
  if (N == (1ull << 24)) { N >>= 1; e_res += 1; }  /* rounding carried */
  if (e_res >= 255) return PN_F32_MAX;
  if (e_res < 1) return 0;
  return fpu_fix_out(((uint32_t)e_res << 23) | (uint32_t)(N & 0x007FFFFFu));
}

/* --------------------------------------------- 128-bit GPR lane helpers */
/* gpr[r][0] = low 64 bits, gpr[r][1] = high 64 bits.
 * words:  0,1 from lo; 2,3 from hi
 * halves: 0..3 from lo; 4..7 from hi
 * bytes:  0..7 from lo; 8..15 from hi */
static inline uint32_t g_w(const pn_ee_state* s, int r, int n) {
  return (uint32_t)(s->gpr[r][n >> 1] >> (((n) & 1) * 32));
}
static inline void g_w_set(pn_ee_state* s, int r, int n, uint32_t v) {
  int sh = (n & 1) * 32;
  s->gpr[r][n >> 1] =
      (s->gpr[r][n >> 1] & ~(0xFFFFFFFFull << sh)) | ((uint64_t)v << sh);
}
static inline uint16_t g_h(const pn_ee_state* s, int r, int n) {
  return (uint16_t)(s->gpr[r][n >> 2] >> (((n) & 3) * 16));
}
static inline void g_h_set(pn_ee_state* s, int r, int n, uint16_t v) {
  int sh = (n & 3) * 16;
  s->gpr[r][n >> 2] =
      (s->gpr[r][n >> 2] & ~(0xFFFFull << sh)) | ((uint64_t)v << sh);
}
static inline uint8_t g_b(const pn_ee_state* s, int r, int n) {
  return (uint8_t)(s->gpr[r][n >> 3] >> (((n) & 7) * 8));
}
static inline void g_b_set(pn_ee_state* s, int r, int n, uint8_t v) {
  int sh = (n & 7) * 8;
  s->gpr[r][n >> 3] =
      (s->gpr[r][n >> 3] & ~(0xFFull << sh)) | ((uint64_t)v << sh);
}

/* 128-bit snapshots for alias-safe media ops (rd may equal rs/rt):
 * PCSX2 copies Rt/Rs before writing Rd; the emitter loads both into NEON
 * registers first. The interpreter must do the same. v[0]=lo64, v[1]=hi64. */
typedef struct { uint64_t v[2]; } pn_snap128;
static inline pn_snap128 snap_rt(const pn_ee_state* s, const pn_inst* i) {
  pn_snap128 r;
  r.v[0] = s->gpr[i->rt][0]; r.v[1] = s->gpr[i->rt][1];
  return r;
}
static inline pn_snap128 snap_rs(const pn_ee_state* s, const pn_inst* i) {
  pn_snap128 r;
  r.v[0] = s->gpr[i->rs][0]; r.v[1] = s->gpr[i->rs][1];
  return r;
}
static inline uint32_t swd(const pn_snap128* x, int n) {
  return (uint32_t)(x->v[n >> 1] >> (((n) & 1) * 32));
}
static inline uint16_t shd(const pn_snap128* x, int n) {
  return (uint16_t)(x->v[n >> 2] >> (((n) & 3) * 16));
}
static inline uint8_t sbd(const pn_snap128* x, int n) {
  return (uint8_t)(x->v[n >> 3] >> (((n) & 7) * 8));
}

static inline int32_t sat8(int32_t v) {
  if (v > 127) return 127;
  if (v < -128) return -128;
  return v;
}
static inline int32_t sat16(int32_t v) {
  if (v > 32767) return 32767;
  if (v < -32768) return -32768;
  return v;
}
static inline int64_t sat32(int64_t v) {
  if (v > 0x7FFFFFFFll) return 0x7FFFFFFF;
  if (v < -0x80000000ll) return -0x80000000ll;
  return v;
}

/* execute one non-branch instruction; returns 0 ok, 1 unsupported */
static int exec_alu(pn_ee_state* s, const pn_inst* i) {
  const uint64_t rs = s->gpr[i->rs][0];
  const uint64_t rt = s->gpr[i->rt][0];
  switch (i->mn) {
    case SLL:  s->gpr[i->rd][0] = sext32((uint32_t)rt << i->sa); break;
    case SRL:  s->gpr[i->rd][0] = sext32((uint32_t)rt >> i->sa); break;
    case SRA:  s->gpr[i->rd][0] = sext32((uint32_t)((int32_t)(uint32_t)rt >> i->sa)); break;
    case SLLV: s->gpr[i->rd][0] = sext32((uint32_t)rt << (rs & 31)); break;
    case SRLV: s->gpr[i->rd][0] = sext32((uint32_t)rt >> (rs & 31)); break;
    case SRAV: s->gpr[i->rd][0] = sext32((uint32_t)((int32_t)(uint32_t)rt >> (rs & 31))); break;
    case MOVZ: if (rt == 0) s->gpr[i->rd][0] = rs; break;
    case MOVN: if (rt != 0) s->gpr[i->rd][0] = rs; break;
    case MFHI: s->gpr[i->rd][0] = s->hi[0]; break;
    case MTHI: s->hi[0] = rs; break;
    case MFLO: s->gpr[i->rd][0] = s->lo[0]; break;
    case MTLO: s->lo[0] = rs; break;
    case MFHI1: s->gpr[i->rd][0] = s->hi[1]; break;
    case MTHI1: s->hi[1] = rs; break;
    case MFLO1: s->gpr[i->rd][0] = s->lo[1]; break;
    case MTLO1: s->lo[1] = rs; break;
    case ADD: case ADDU: s->gpr[i->rd][0] = rs + rt; break;
    case SUB: case SUBU: s->gpr[i->rd][0] = rs - rt; break;
    case AND: s->gpr[i->rd][0] = rs & rt; break;
    case OR:  s->gpr[i->rd][0] = rs | rt; break;
    case XOR: s->gpr[i->rd][0] = rs ^ rt; break;
    case NOR: s->gpr[i->rd][0] = ~(rs | rt); break;
    case SLT:  s->gpr[i->rd][0] = ((int64_t)rs < (int64_t)rt) ? 1 : 0; break;
    case SLTU: s->gpr[i->rd][0] = (rs < rt) ? 1 : 0; break;
    case MULT: {
      __int128 p = (__int128)(int64_t)rs * (__int128)(int64_t)rt;
      s->lo[0] = (uint64_t)p; s->hi[0] = (uint64_t)((unsigned __int128)p >> 64);
      break;
    }
    case MULTU: {
      unsigned __int128 p = (unsigned __int128)rs * (unsigned __int128)rt;
      s->lo[0] = (uint64_t)p; s->hi[0] = (uint64_t)(p >> 64);
      break;
    }
    case DIV: {
      /* EE DIV is a 32-bit divide (PCSX2): quotient/remainder sign-extended,
       * 0x80000000 / -1 overflow special case, div-by-zero -> LO = +/-1. */
      int32_t a = (int32_t)rs, b = (int32_t)rt;
      if ((uint32_t)a == 0x80000000u && (uint32_t)b == 0xFFFFFFFFu) {
        s->lo[0] = sext32(0x80000000u);
        s->hi[0] = 0;
      } else if (b != 0) {
        s->lo[0] = sext32((uint32_t)(a / b));
        s->hi[0] = sext32((uint32_t)(a % b));
      } else {
        s->lo[0] = (uint64_t)(a < 0 ? 1 : -1);
        s->hi[0] = sext32((uint32_t)a);
      }
      break;
    }
    case DIVU: {
      uint32_t a = (uint32_t)rs, b = (uint32_t)rt;
      if (b != 0) {
        s->lo[0] = sext32(a / b);       /* PCSX2: no sign extension differs */
        s->hi[0] = sext32(a % b);
      } else {
        s->lo[0] = (uint64_t)(int64_t)-1;
        s->hi[0] = sext32(a);
      }
      break;
    }
    /* ---- EE second accumulator (32-bit PS1-heritage semantics, PCSX2) */
    case MULT1: {
      int64_t p = (int64_t)(int32_t)rs * (int64_t)(int32_t)rt;
      s->lo[1] = (uint64_t)(int64_t)(int32_t)((uint64_t)p & 0xFFFFFFFFu);
      s->hi[1] = (uint64_t)(int64_t)(int32_t)((uint64_t)p >> 32);
      if (i->rd) s->gpr[i->rd][0] = s->lo[1];
      break;
    }
    case MULTU1: {
      uint64_t p = (uint64_t)(uint32_t)rs * (uint64_t)(uint32_t)rt;
      s->lo[1] = (uint64_t)(int64_t)(int32_t)(p & 0xFFFFFFFFu);
      s->hi[1] = (uint64_t)(int64_t)(int32_t)(p >> 32);
      if (i->rd) s->gpr[i->rd][0] = s->lo[1];
      break;
    }
    case DIV1: {
      int32_t a = (int32_t)rs, b = (int32_t)rt;
      if ((uint32_t)a == 0x80000000u && (uint32_t)b == 0xFFFFFFFFu) {
        s->lo[1] = (uint64_t)(int64_t)(int32_t)0x80000000;
        s->hi[1] = 0;
      } else if (b != 0) {
        s->lo[1] = (uint64_t)(int64_t)(a / b);
        s->hi[1] = (uint64_t)(int64_t)(a % b);
      } else {
        s->lo[1] = (uint64_t)(int64_t)(a < 0 ? 1 : -1);
        s->hi[1] = (uint64_t)(int64_t)a;
      }
      break;
    }
    case DIVU1: {
      uint32_t a = (uint32_t)rs, b = (uint32_t)rt;
      if (b != 0) {
        s->lo[1] = (uint64_t)(int64_t)(int32_t)(a / b);
        s->hi[1] = (uint64_t)(int64_t)(int32_t)(a % b);
      } else {
        s->lo[1] = (uint64_t)(int64_t)-1;
        s->hi[1] = (uint64_t)(int64_t)(int32_t)a;
      }
      break;
    }
    case MADD: case MADDU: case MADD1: case MADDU1: {
      int half = (i->mn == MADD1 || i->mn == MADDU1);
      uint64_t acc = (s->lo[half] & 0xFFFFFFFFull) |
                     ((s->hi[half] & 0xFFFFFFFFull) << 32);
      uint64_t prod = (i->mn == MADDU || i->mn == MADDU1)
                          ? (uint64_t)(uint32_t)rs * (uint64_t)(uint32_t)rt
                          : (uint64_t)(int64_t)(int32_t)rs * (uint64_t)(int64_t)(int32_t)rt;
      uint64_t sum = acc + prod;
      s->lo[half] = (uint64_t)(int64_t)(int32_t)(sum & 0xFFFFFFFFu);
      s->hi[half] = (uint64_t)(int64_t)(int32_t)(sum >> 32);
      if (i->rd) s->gpr[i->rd][0] = s->lo[half];
      break;
    }
    /* ---- SA register (interpreter-only ops) */
    case MFSA: s->gpr[i->rd][0] = (uint64_t)s->sa; break;
    case MTSA: s->sa = (uint32_t)rs & 0xFu; break;
    case MTSAB: s->sa = ((uint32_t)rs & 0xFu) ^ (i->imm & 0xFu); break;
    case MTSAH: s->sa = (((uint32_t)rs & 0x7u) ^ (i->imm & 0x7u)) << 1; break;
    case QFSRV: {
      uint32_t amt = (s->sa << 3) & 0x7F;
      uint64_t rlo = s->gpr[i->rt][0], rhi = s->gpr[i->rt][1];
      uint64_t slo = s->gpr[i->rs][0], shi = s->gpr[i->rs][1];
      if (amt == 0) {
        s->gpr[i->rd][0] = rlo; s->gpr[i->rd][1] = rhi;
      } else if (amt < 64) {
        s->gpr[i->rd][0] = (rlo >> amt) | (rhi << (64 - amt));
        s->gpr[i->rd][1] = (rhi >> amt) | (slo << (64 - amt));
      } else {
        uint32_t n = amt - 64;
        s->gpr[i->rd][0] = (rhi >> n) | (slo << (64 - n));
        s->gpr[i->rd][1] = (slo >> n) | (shi << (64 - n));
      }
      break;
    }
    case ADDI: case ADDIU:
      s->gpr[i->rt][0] = rs + sext16(i->imm); break;
    case SLTI:  s->gpr[i->rt][0] = ((int64_t)rs < (int64_t)sext16(i->imm)) ? 1 : 0; break;
    case SLTIU: s->gpr[i->rt][0] = (rs < (uint64_t)sext16(i->imm)) ? 1 : 0; break;
    case ANDI: s->gpr[i->rt][0] = rs & (uint64_t)i->imm; break;
    case ORI:  s->gpr[i->rt][0] = rs | (uint64_t)i->imm; break;
    case XORI: s->gpr[i->rt][0] = rs ^ (uint64_t)i->imm; break;
    case LUI:  s->gpr[i->rt][0] = sext32((uint32_t)i->imm << 16); break;
    case LB:  s->gpr[i->rt][0] = (uint64_t)(int64_t)(int8_t)pnrt_mem_slow_read(s, (uint32_t)(rs + sext16(i->imm)), 1); break;
    case LBU: s->gpr[i->rt][0] = pnrt_mem_slow_read(s, (uint32_t)(rs + sext16(i->imm)), 1); break;
    case LH:  s->gpr[i->rt][0] = (uint64_t)(int64_t)(int16_t)pnrt_mem_slow_read(s, (uint32_t)(rs + sext16(i->imm)), 2); break;
    case LHU: s->gpr[i->rt][0] = pnrt_mem_slow_read(s, (uint32_t)(rs + sext16(i->imm)), 2); break;
    case LW:  s->gpr[i->rt][0] = (uint64_t)(int64_t)(int32_t)pnrt_mem_slow_read(s, (uint32_t)(rs + sext16(i->imm)), 4); break;
    case SB: pnrt_mem_slow_write(s, (uint32_t)(rs + sext16(i->imm)), 1, rt & 0xFF); break;
    case SH: pnrt_mem_slow_write(s, (uint32_t)(rs + sext16(i->imm)), 2, rt & 0xFFFF); break;
    case SW: pnrt_mem_slow_write(s, (uint32_t)(rs + sext16(i->imm)), 4, rt & 0xFFFFFFFFu); break;
    case LQ: {
      uint32_t va = (uint32_t)(rs + sext16(i->imm)) & ~15u;
      s->gpr[i->rt][0] = pnrt_mem_slow_read(s, va, 8);
      s->gpr[i->rt][1] = pnrt_mem_slow_read(s, va + 8, 8);
      break;
    }
    case SQ: {
      uint32_t va = (uint32_t)(rs + sext16(i->imm)) & ~15u;
      pnrt_mem_slow_write(s, va, 8, s->gpr[i->rt][0]);
      pnrt_mem_slow_write(s, va + 8, 8, s->gpr[i->rt][1]);
      break;
    }
    case SYNC: case CACHE: case PREF: break; /* nops for the interpreter */
    /* ---- COP1 (full EE FPU) */
    case LWC1: fpr_set(s, i->rt, (uint32_t)pnrt_mem_slow_read(s, (uint32_t)(rs + sext16(i->imm)), 4)); break;
    case SWC1: pnrt_mem_slow_write(s, (uint32_t)(rs + sext16(i->imm)), 4, fpr_in(s, i->rt)); break;
    case MFC1: s->gpr[i->rt][0] = (uint64_t)(int64_t)(int32_t)fpr_in(s, i->rd); break;
    case MTC1: fpr_set(s, i->rd, (uint32_t)(rt & 0xFFFFFFFFu)); break;
    case CFC1:
      s->gpr[i->rt][0] = (i->rd >= 16)
          ? ((s->fcr31 & 0x0083C078u) | 0x01000001u)
          : 0u;  /* revision reads 0 */
      break;
    case CTC1:
      if (i->rd == 31) s->fcr31 = (uint32_t)(rt & 0xFFFFFFFFu);
      break;
    case ADD_S: fpr_set(s, i->rd, f_out((float)(f_in_d(fpr_in(s, i->sa)) + f_in_d(fpr_in(s, i->rt))))); break;
    case SUB_S: fpr_set(s, i->rd, f_out((float)(f_in_d(fpr_in(s, i->sa)) - f_in_d(fpr_in(s, i->rt))))); break;
    case MUL_S: fpr_set(s, i->rd, f_out((float)(f_in_d(fpr_in(s, i->sa)) * f_in_d(fpr_in(s, i->rt))))); break;
    case DIV_S: {
      uint32_t dv = fpr_in(s, i->rt);
      if ((dv & 0x7F800000u) == 0) {
        fpr_set(s, i->rd, ((dv ^ fpr_in(s, i->sa)) & 0x80000000u) | PN_F32_MAX);
      } else {
        fpr_set(s, i->rd, f_out((float)(f_in_d(fpr_in(s, i->sa)) / f_in_d(dv))));
      }
      break;
    }
    case SQRT_S: {
      uint32_t ft = fpr_in(s, i->rt);
      if ((ft & 0x7F800000u) == 0) fpr_set(s, i->rd, 0);
      else fpr_set(s, i->rd, pn_fpu_sqrt(ft));  /* uses fabs inside */
      break;
    }
    case ABS_S: fpr_set(s, i->rd, fpr_in(s, i->sa) & 0x7FFFFFFFu); break;
    case MOV_S: fpr_set(s, i->rd, fpr_in(s, i->sa)); break;
    case NEG_S: fpr_set(s, i->rd, fpr_in(s, i->sa) ^ 0x80000000u); break;
    case RSQRT_S: {
      uint32_t ft = fpr_in(s, i->rt);
      if ((ft & 0x7F800000u) == 0) {
        fpr_set(s, i->rd, (fpr_in(s, i->sa) & 0x80000000u) | PN_F32_MAX);
      } else {
        uint32_t sq = pn_fpu_sqrt(ft);          /* sqrt(|ft|) */
        double q = f_in_d(fpr_in(s, i->sa)) / f_in_d(sq);
        fpr_set(s, i->rd, f_out((float)q));
      }
      break;
    }
    case ADDA_S: s->fpu_acc = f_out((float)(f_in_d(fpr_in(s, i->sa)) + f_in_d(fpr_in(s, i->rt)))); break;
    case SUBA_S: s->fpu_acc = f_out((float)(f_in_d(fpr_in(s, i->sa)) - f_in_d(fpr_in(s, i->rt)))); break;
    case MULA_S: s->fpu_acc = f_out((float)(f_in_d(fpr_in(s, i->sa)) * f_in_d(fpr_in(s, i->rt)))); break;
    case MADD_S: {
      volatile double t = f_in_d(fpr_in(s, i->sa)) * f_in_d(fpr_in(s, i->rt));
      volatile double r = f_in_d(s->fpu_acc) + t;
      fpr_set(s, i->rd, f_out((float)r));
      break;
    }
    case MSUB_S: {
      volatile double t = f_in_d(fpr_in(s, i->sa)) * f_in_d(fpr_in(s, i->rt));
      volatile double r = f_in_d(s->fpu_acc) - t;
      fpr_set(s, i->rd, f_out((float)r));
      break;
    }
    case MADDA_S: {
      volatile double t = f_in_d(fpr_in(s, i->sa)) * f_in_d(fpr_in(s, i->rt));
      volatile double r = f_in_d(s->fpu_acc) + t;
      s->fpu_acc = f_out((float)r);
      break;
    }
    case MSUBA_S: {
      volatile double t = f_in_d(fpr_in(s, i->sa)) * f_in_d(fpr_in(s, i->rt));
      volatile double r = f_in_d(s->fpu_acc) - t;
      s->fpu_acc = f_out((float)r);
      break;
    }
    case MAX_S: fpr_set(s, i->rd, fp_max(fpr_in(s, i->sa), fpr_in(s, i->rt))); break;
    case MIN_S: fpr_set(s, i->rd, fp_min(fpr_in(s, i->sa), fpr_in(s, i->rt))); break;
    case CVT_W_S: {
      uint32_t v = fpr_in(s, i->sa);
      if ((v & 0x7F800000u) <= 0x4E800000u)
        fpr_set(s, i->rd, (uint32_t)(int32_t)bits_f32(fpu_norm_in(v)));
      else if ((v & 0x80000000u) == 0)
        fpr_set(s, i->rd, 0x7FFFFFFFu);
      else
        fpr_set(s, i->rd, 0x80000000u);
      break;
    }
    case CVT_S_W: fpr_set(s, i->rd, f32_bits((float)(int32_t)fpr_in(s, i->sa))); break;
    case C_F_S: s->fcr31 &= ~0x00800000u; break;
    case C_EQ_S: {
      float a = bits_f32(fpu_norm_in(fpr_in(s, i->sa)));
      float b = bits_f32(fpu_norm_in(fpr_in(s, i->rt)));
      s->fcr31 = (a == b) ? (s->fcr31 | 0x00800000u) : (s->fcr31 & ~0x00800000u);
      break;
    }
    case C_LT_S: {
      float a = bits_f32(fpu_norm_in(fpr_in(s, i->sa)));
      float b = bits_f32(fpu_norm_in(fpr_in(s, i->rt)));
      s->fcr31 = (a < b) ? (s->fcr31 | 0x00800000u) : (s->fcr31 & ~0x00800000u);
      break;
    }
    case C_LE_S: {
      float a = bits_f32(fpu_norm_in(fpr_in(s, i->sa)));
      float b = bits_f32(fpu_norm_in(fpr_in(s, i->rt)));
      s->fcr31 = (a <= b) ? (s->fcr31 | 0x00800000u) : (s->fcr31 & ~0x00800000u);
      break;
    }
    /* ---- MMI media (128-bit lanes) */
    case PADDW: { int n; for (n = 0; n < 4; n++) g_w_set(s, i->rd, n, g_w(s, i->rs, n) + g_w(s, i->rt, n)); break; }
    case PSUBW: { int n; for (n = 0; n < 4; n++) g_w_set(s, i->rd, n, g_w(s, i->rs, n) - g_w(s, i->rt, n)); break; }
    case PCGTW: { int n; for (n = 0; n < 4; n++) g_w_set(s, i->rd, n, ((int32_t)g_w(s, i->rs, n) > (int32_t)g_w(s, i->rt, n)) ? 0xFFFFFFFFu : 0); break; }
    case PMAXW: { int n; for (n = 0; n < 4; n++) { int32_t a = (int32_t)g_w(s, i->rs, n), b = (int32_t)g_w(s, i->rt, n); g_w_set(s, i->rd, n, (uint32_t)(a > b ? a : b)); } break; }
    case PADDH: { int n; for (n = 0; n < 8; n++) g_h_set(s, i->rd, n, (uint16_t)(g_h(s, i->rs, n) + g_h(s, i->rt, n))); break; }
    case PSUBH: { int n; for (n = 0; n < 8; n++) g_h_set(s, i->rd, n, (uint16_t)(g_h(s, i->rs, n) - g_h(s, i->rt, n))); break; }
    case PCGTH: { int n; for (n = 0; n < 8; n++) g_h_set(s, i->rd, n, ((int16_t)g_h(s, i->rs, n) > (int16_t)g_h(s, i->rt, n)) ? 0xFFFFu : 0); break; }
    case PMAXH: { int n; for (n = 0; n < 8; n++) { int16_t a = (int16_t)g_h(s, i->rs, n), b = (int16_t)g_h(s, i->rt, n); g_h_set(s, i->rd, n, (uint16_t)(a > b ? a : b)); } break; }
    case PADDB: { int n; for (n = 0; n < 16; n++) g_b_set(s, i->rd, n, (uint8_t)(g_b(s, i->rs, n) + g_b(s, i->rt, n))); break; }
    case PSUBB: { int n; for (n = 0; n < 16; n++) g_b_set(s, i->rd, n, (uint8_t)(g_b(s, i->rs, n) - g_b(s, i->rt, n))); break; }
    case PCGTB: { int n; for (n = 0; n < 16; n++) g_b_set(s, i->rd, n, ((int8_t)g_b(s, i->rs, n) > (int8_t)g_b(s, i->rt, n)) ? 0xFFu : 0); break; }
    case PADDSW: { int n; for (n = 0; n < 4; n++) g_w_set(s, i->rd, n, (uint32_t)sat32((int64_t)(int32_t)g_w(s, i->rs, n) + (int64_t)(int32_t)g_w(s, i->rt, n))); break; }
    case PSUBSW: { int n; for (n = 0; n < 4; n++) g_w_set(s, i->rd, n, (uint32_t)sat32((int64_t)(int32_t)g_w(s, i->rs, n) - (int64_t)(int32_t)g_w(s, i->rt, n))); break; }
    case PADDSH: { int n; for (n = 0; n < 8; n++) g_h_set(s, i->rd, n, (uint16_t)sat16((int32_t)(int16_t)g_h(s, i->rs, n) + (int32_t)(int16_t)g_h(s, i->rt, n))); break; }
    case PSUBSH: { int n; for (n = 0; n < 8; n++) g_h_set(s, i->rd, n, (uint16_t)sat16((int32_t)(int16_t)g_h(s, i->rs, n) - (int32_t)(int16_t)g_h(s, i->rt, n))); break; }
    case PADDSB: { int n; for (n = 0; n < 16; n++) g_b_set(s, i->rd, n, (uint8_t)sat8((int32_t)(int8_t)g_b(s, i->rs, n) + (int32_t)(int8_t)g_b(s, i->rt, n))); break; }
    case PSUBSB: { int n; for (n = 0; n < 16; n++) g_b_set(s, i->rd, n, (uint8_t)sat8((int32_t)(int8_t)g_b(s, i->rs, n) - (int32_t)(int8_t)g_b(s, i->rt, n))); break; }
    case PADDUW: { int n; for (n = 0; n < 4; n++) { uint64_t t = (uint64_t)g_w(s, i->rs, n) + g_w(s, i->rt, n); g_w_set(s, i->rd, n, (uint32_t)(t >> 32 ? 0xFFFFFFFFu : t)); } break; }
    case PSUBUW: { int n; for (n = 0; n < 4; n++) g_w_set(s, i->rd, n, (g_w(s, i->rs, n) < g_w(s, i->rt, n)) ? 0 : g_w(s, i->rs, n) - g_w(s, i->rt, n)); break; }
    case PADDUH: { int n; for (n = 0; n < 8; n++) { uint32_t t = (uint32_t)g_h(s, i->rs, n) + g_h(s, i->rt, n); g_h_set(s, i->rd, n, (uint16_t)(t > 0xFFFF ? 0xFFFFu : t)); } break; }
    case PSUBUH: { int n; for (n = 0; n < 8; n++) g_h_set(s, i->rd, n, (g_h(s, i->rs, n) <= g_h(s, i->rt, n)) ? 0 : (uint16_t)(g_h(s, i->rs, n) - g_h(s, i->rt, n))); break; }
    case PADDUB: { int n; for (n = 0; n < 16; n++) { uint32_t t = (uint32_t)g_b(s, i->rs, n) + g_b(s, i->rt, n); g_b_set(s, i->rd, n, (uint8_t)(t > 0xFF ? 0xFFu : t)); } break; }
    case PSUBUB: { int n; for (n = 0; n < 16; n++) g_b_set(s, i->rd, n, (g_b(s, i->rs, n) <= g_b(s, i->rt, n)) ? 0 : (uint8_t)(g_b(s, i->rs, n) - g_b(s, i->rt, n))); break; }
    case PABSW: { int n; for (n = 0; n < 4; n++) { uint32_t v = g_w(s, i->rt, n); g_w_set(s, i->rd, n, (v == 0x80000000u) ? 0x7FFFFFFFu : ((v & 0x80000000u) ? (uint32_t)(-(int32_t)v) : v)); } break; }
    case PABSH: { int n; for (n = 0; n < 8; n++) { uint16_t v = g_h(s, i->rt, n); g_h_set(s, i->rd, n, (v == 0x8000u) ? 0x7FFFu : ((v & 0x8000u) ? (uint16_t)(-(int16_t)v) : v)); } break; }
    case PCEQW: { int n; for (n = 0; n < 4; n++) g_w_set(s, i->rd, n, (g_w(s, i->rs, n) == g_w(s, i->rt, n)) ? 0xFFFFFFFFu : 0); break; }
    case PCEQH: { int n; for (n = 0; n < 8; n++) g_h_set(s, i->rd, n, (g_h(s, i->rs, n) == g_h(s, i->rt, n)) ? 0xFFFFu : 0); break; }
    case PCEQB: { int n; for (n = 0; n < 16; n++) g_b_set(s, i->rd, n, (g_b(s, i->rs, n) == g_b(s, i->rt, n)) ? 0xFFu : 0); break; }
    case PMINW: { int n; for (n = 0; n < 4; n++) { int32_t a = (int32_t)g_w(s, i->rs, n), b = (int32_t)g_w(s, i->rt, n); g_w_set(s, i->rd, n, (uint32_t)(a < b ? a : b)); } break; }
    case PMINH: { int n; for (n = 0; n < 8; n++) { int16_t a = (int16_t)g_h(s, i->rs, n), b = (int16_t)g_h(s, i->rt, n); g_h_set(s, i->rd, n, (uint16_t)(a < b ? a : b)); } break; }
    case PADSBH: {
      int n;
      for (n = 0; n < 4; n++) g_h_set(s, i->rd, n, (uint16_t)(g_h(s, i->rs, n) - g_h(s, i->rt, n)));
      for (n = 4; n < 8; n++) g_h_set(s, i->rd, n, (uint16_t)(g_h(s, i->rs, n) + g_h(s, i->rt, n)));
      break;
    }
    case PEXTLW: {
      pn_snap128 rtv = snap_rt(s, i), rsv = snap_rs(s, i);
      int n;
      for (n = 0; n < 2; n++) {
        g_w_set(s, i->rd, 2 * n, swd(&rtv, n));
        g_w_set(s, i->rd, 2 * n + 1, swd(&rsv, n));
      }
      break;
    }
    case PEXTLH: {
      pn_snap128 rtv = snap_rt(s, i), rsv = snap_rs(s, i);
      int n;
      for (n = 0; n < 4; n++) {
        g_h_set(s, i->rd, 2 * n, shd(&rtv, n));
        g_h_set(s, i->rd, 2 * n + 1, shd(&rsv, n));
      }
      break;
    }
    case PEXTLB: {
      pn_snap128 rtv = snap_rt(s, i), rsv = snap_rs(s, i);
      int n;
      for (n = 0; n < 8; n++) {
        g_b_set(s, i->rd, 2 * n, sbd(&rtv, n));
        g_b_set(s, i->rd, 2 * n + 1, sbd(&rsv, n));
      }
      break;
    }
    case PEXTUW: {
      pn_snap128 rtv = snap_rt(s, i), rsv = snap_rs(s, i);
      int n;
      for (n = 0; n < 2; n++) {
        g_w_set(s, i->rd, 2 * n, swd(&rtv, n + 2));
        g_w_set(s, i->rd, 2 * n + 1, swd(&rsv, n + 2));
      }
      break;
    }
    case PEXTUH: {
      pn_snap128 rtv = snap_rt(s, i), rsv = snap_rs(s, i);
      int n;
      for (n = 0; n < 4; n++) {
        g_h_set(s, i->rd, 2 * n, shd(&rtv, n + 4));
        g_h_set(s, i->rd, 2 * n + 1, shd(&rsv, n + 4));
      }
      break;
    }
    case PEXTUB: {
      pn_snap128 rtv = snap_rt(s, i), rsv = snap_rs(s, i);
      int n;
      for (n = 0; n < 8; n++) {
        g_b_set(s, i->rd, 2 * n, sbd(&rtv, n + 8));
        g_b_set(s, i->rd, 2 * n + 1, sbd(&rsv, n + 8));
      }
      break;
    }
    case PPACW: {
      pn_snap128 rtv = snap_rt(s, i), rsv = snap_rs(s, i);
      int n;
      for (n = 0; n < 2; n++) {
        g_w_set(s, i->rd, n, swd(&rtv, 2 * n));
        g_w_set(s, i->rd, n + 2, swd(&rsv, 2 * n));
      }
      break;
    }
    case PPACH: {
      pn_snap128 rtv = snap_rt(s, i), rsv = snap_rs(s, i);
      int n;
      for (n = 0; n < 4; n++) {
        g_h_set(s, i->rd, n, shd(&rtv, 2 * n));
        g_h_set(s, i->rd, n + 4, shd(&rsv, 2 * n));
      }
      break;
    }
    case PPACB: {
      pn_snap128 rtv = snap_rt(s, i), rsv = snap_rs(s, i);
      int n;
      for (n = 0; n < 8; n++) {
        g_b_set(s, i->rd, n, sbd(&rtv, 2 * n));
        g_b_set(s, i->rd, n + 8, sbd(&rsv, 2 * n));
      }
      break;
    }
    case PEXT5: { int n; for (n = 0; n < 4; n++) { uint32_t w = g_w(s, i->rt, n); g_w_set(s, i->rd, n, ((w & 0x1Fu) << 3) | ((w & 0x3E0u) << 6) | ((w & 0x7C00u) << 9) | ((w & 0x8000u) << 16)); } break; }
    case PPAC5: { int n; for (n = 0; n < 4; n++) { uint32_t w = g_w(s, i->rt, n); g_w_set(s, i->rd, n, ((w >> 3) & 0x1Fu) | ((w >> 6) & 0x3E0u) | ((w >> 9) & 0x7C00u) | ((w >> 16) & 0x8000u)); } break; }
    case PINTH: {
      pn_snap128 rtv = snap_rt(s, i), rsv = snap_rs(s, i);
      int n;
      for (n = 0; n < 4; n++) {
        g_h_set(s, i->rd, 2 * n, shd(&rtv, n));
        g_h_set(s, i->rd, 2 * n + 1, shd(&rsv, n + 4));
      }
      break;
    }
    case PINTEH: {
      pn_snap128 rtv = snap_rt(s, i), rsv = snap_rs(s, i);
      int n;
      for (n = 0; n < 4; n++) {
        g_h_set(s, i->rd, 2 * n, shd(&rtv, 2 * n));
        g_h_set(s, i->rd, 2 * n + 1, shd(&rsv, 2 * n));
      }
      break;
    }
    case PCPYLD: s->gpr[i->rd][0] = s->gpr[i->rt][0]; s->gpr[i->rd][1] = s->gpr[i->rs][0]; break;
    case PCPYUD: s->gpr[i->rd][0] = s->gpr[i->rs][1]; s->gpr[i->rd][1] = s->gpr[i->rt][1]; break;
    case PAND: { s->gpr[i->rd][0] = s->gpr[i->rs][0] & s->gpr[i->rt][0]; s->gpr[i->rd][1] = s->gpr[i->rs][1] & s->gpr[i->rt][1]; break; }
    case POR:  { s->gpr[i->rd][0] = s->gpr[i->rs][0] | s->gpr[i->rt][0]; s->gpr[i->rd][1] = s->gpr[i->rs][1] | s->gpr[i->rt][1]; break; }
    case PXOR: { s->gpr[i->rd][0] = s->gpr[i->rs][0] ^ s->gpr[i->rt][0]; s->gpr[i->rd][1] = s->gpr[i->rs][1] ^ s->gpr[i->rt][1]; break; }
    case PNOR: { s->gpr[i->rd][0] = ~(s->gpr[i->rs][0] | s->gpr[i->rt][0]); s->gpr[i->rd][1] = ~(s->gpr[i->rs][1] | s->gpr[i->rt][1]); break; }
    case PEXEH: {
      pn_snap128 rtv = snap_rt(s, i);
      g_h_set(s, i->rd, 0, shd(&rtv, 2)); g_h_set(s, i->rd, 1, shd(&rtv, 1));
      g_h_set(s, i->rd, 2, shd(&rtv, 0)); g_h_set(s, i->rd, 3, shd(&rtv, 3));
      g_h_set(s, i->rd, 4, shd(&rtv, 6)); g_h_set(s, i->rd, 5, shd(&rtv, 5));
      g_h_set(s, i->rd, 6, shd(&rtv, 4)); g_h_set(s, i->rd, 7, shd(&rtv, 7));
      break;
    }
    case PREVH: {
      pn_snap128 rtv = snap_rt(s, i);
      int n;
      for (n = 0; n < 4; n++) {
        g_h_set(s, i->rd, n, shd(&rtv, 3 - n));
        g_h_set(s, i->rd, n + 4, shd(&rtv, 7 - n));
      }
      break;
    }
    case PEXCH: {
      pn_snap128 rtv = snap_rt(s, i);
      g_h_set(s, i->rd, 0, shd(&rtv, 0)); g_h_set(s, i->rd, 1, shd(&rtv, 2));
      g_h_set(s, i->rd, 2, shd(&rtv, 1)); g_h_set(s, i->rd, 3, shd(&rtv, 3));
      g_h_set(s, i->rd, 4, shd(&rtv, 4)); g_h_set(s, i->rd, 5, shd(&rtv, 6));
      g_h_set(s, i->rd, 6, shd(&rtv, 5)); g_h_set(s, i->rd, 7, shd(&rtv, 7));
      break;
    }
    case PEXEW: {
      pn_snap128 rtv = snap_rt(s, i);
      g_w_set(s, i->rd, 0, swd(&rtv, 2)); g_w_set(s, i->rd, 1, swd(&rtv, 1));
      g_w_set(s, i->rd, 2, swd(&rtv, 0)); g_w_set(s, i->rd, 3, swd(&rtv, 3));
      break;
    }
    case PEXCW: {
      pn_snap128 rtv = snap_rt(s, i);
      g_w_set(s, i->rd, 0, swd(&rtv, 0)); g_w_set(s, i->rd, 1, swd(&rtv, 2));
      g_w_set(s, i->rd, 2, swd(&rtv, 1)); g_w_set(s, i->rd, 3, swd(&rtv, 3));
      break;
    }
    case PROT3W: {
      pn_snap128 rtv = snap_rt(s, i);
      g_w_set(s, i->rd, 0, swd(&rtv, 1)); g_w_set(s, i->rd, 1, swd(&rtv, 2));
      g_w_set(s, i->rd, 2, swd(&rtv, 0)); g_w_set(s, i->rd, 3, swd(&rtv, 3));
      break;
    }
    case PCPYH: {
      pn_snap128 rtv = snap_rt(s, i);
      int n;
      for (n = 0; n < 4; n++) {
        g_h_set(s, i->rd, n, shd(&rtv, 0));
        g_h_set(s, i->rd, n + 4, shd(&rtv, 4));
      }
      break;
    }
    case PSLLH: { int n; for (n = 0; n < 8; n++) g_h_set(s, i->rd, n, (uint16_t)(g_h(s, i->rt, n) << (i->sa & 0xF))); break; }
    case PSRLH: { int n; for (n = 0; n < 8; n++) g_h_set(s, i->rd, n, (uint16_t)(g_h(s, i->rt, n) >> (i->sa & 0xF))); break; }
    case PSRAH: { int n; for (n = 0; n < 8; n++) g_h_set(s, i->rd, n, (uint16_t)(uint32_t)((int32_t)(int16_t)g_h(s, i->rt, n) >> (i->sa & 0xF))); break; }
    case PSLLW: { int n; for (n = 0; n < 4; n++) g_w_set(s, i->rd, n, g_w(s, i->rt, n) << i->sa); break; }
    case PSRLW: { int n; for (n = 0; n < 4; n++) g_w_set(s, i->rd, n, g_w(s, i->rt, n) >> i->sa); break; }
    case PSRAW: { int n; for (n = 0; n < 4; n++) g_w_set(s, i->rd, n, (uint32_t)((int32_t)g_w(s, i->rt, n) >> i->sa)); break; }
    case PSLLVW: {
      s->gpr[i->rd][0] = sext32((uint32_t)((int32_t)g_w(s, i->rt, 0) << (g_w(s, i->rs, 0) & 31)));
      s->gpr[i->rd][1] = sext32((uint32_t)((int32_t)g_w(s, i->rt, 2) << (g_w(s, i->rs, 2) & 31)));
      break;
    }
    case PSRLVW: {
      s->gpr[i->rd][0] = sext32(g_w(s, i->rt, 0) >> (g_w(s, i->rs, 0) & 31));
      s->gpr[i->rd][1] = sext32(g_w(s, i->rt, 2) >> (g_w(s, i->rs, 2) & 31));
      break;
    }
    case PSRAVW: {
      s->gpr[i->rd][0] = sext32((uint32_t)((int32_t)g_w(s, i->rt, 0) >> (g_w(s, i->rs, 0) & 31)));
      s->gpr[i->rd][1] = sext32((uint32_t)((int32_t)g_w(s, i->rt, 2) >> (g_w(s, i->rs, 2) & 31)));
      break;
    }
    case PLZCW: {
      uint32_t a = g_w(s, i->rs, 0), b = g_w(s, i->rs, 1);
      uint32_t ca = (a ^ (a >> 31)), cb = (b ^ (b >> 31));
      int32_t za = 0, zb = 0, k;
      for (k = 0; k < 32; k++) { if (ca & (1u << (31 - k))) break; za++; }
      for (k = 0; k < 32; k++) { if (cb & (1u << (31 - k))) break; zb++; }
      g_w_set(s, i->rd, 0, (uint32_t)(za - 1));
      g_w_set(s, i->rd, 1, (uint32_t)(zb - 1));
      g_w_set(s, i->rd, 2, 0);  /* upper words: defined as zero in pn */
      g_w_set(s, i->rd, 3, 0);
      break;
    }
    case PMFHL: {
      uint32_t lo0 = (uint32_t)(s->lo[0] & 0xFFFFFFFFu), lo1 = (uint32_t)(s->lo[0] >> 32);
      uint32_t lo2 = (uint32_t)(s->lo[1] & 0xFFFFFFFFu), lo3 = (uint32_t)(s->lo[1] >> 32);
      uint32_t hi0 = (uint32_t)(s->hi[0] & 0xFFFFFFFFu), hi1 = (uint32_t)(s->hi[0] >> 32);
      uint32_t hi2 = (uint32_t)(s->hi[1] & 0xFFFFFFFFu), hi3 = (uint32_t)(s->hi[1] >> 32);
      switch (i->sa) {
        case 0: /* LW */
          g_w_set(s, i->rd, 0, lo0); g_w_set(s, i->rd, 1, hi0);
          g_w_set(s, i->rd, 2, lo2); g_w_set(s, i->rd, 3, hi2);
          break;
        case 1: /* UW */
          g_w_set(s, i->rd, 0, lo1); g_w_set(s, i->rd, 1, hi1);
          g_w_set(s, i->rd, 2, lo3); g_w_set(s, i->rd, 3, hi3);
          break;
        case 2: { /* SLW */
          int64_t t;
          t = (int64_t)((uint64_t)hi0 << 32) | lo0;
          s->gpr[i->rd][0] = (uint64_t) sat32(t);
          t = (int64_t)((uint64_t)hi2 << 32) | lo2;
          s->gpr[i->rd][1] = (uint64_t) sat32(t);
          break;
        }
        case 3: { /* LH: low halfword of each of the 8 HI/LO words */
          g_h_set(s, i->rd, 0, (uint16_t)lo0); g_h_set(s, i->rd, 1, (uint16_t)lo1);
          g_h_set(s, i->rd, 2, (uint16_t)hi0); g_h_set(s, i->rd, 3, (uint16_t)hi1);
          g_h_set(s, i->rd, 4, (uint16_t)lo2); g_h_set(s, i->rd, 5, (uint16_t)lo3);
          g_h_set(s, i->rd, 6, (uint16_t)hi2); g_h_set(s, i->rd, 7, (uint16_t)hi3);
          break;
        }
        case 4: { /* SH */
          int32_t v[8] = {(int32_t)lo0, (int32_t)lo1, (int32_t)hi0, (int32_t)hi1,
                          (int32_t)lo2, (int32_t)lo3, (int32_t)hi2, (int32_t)hi3};
          int n;
          for (n = 0; n < 8; n++) g_h_set(s, i->rd, n, (uint16_t)sat16(v[n]));
          break;
        }
      }
      break;
    }
    case PMTHL: {
      if (i->sa != 0) break;
      uint32_t w0 = g_w(s, i->rs, 0), w1 = g_w(s, i->rs, 1);
      uint32_t w2 = g_w(s, i->rs, 2), w3 = g_w(s, i->rs, 3);
      (void)w1; (void)w3;
      s->lo[0] = (s->lo[0] & 0xFFFFFFFF00000000ull) | w0;
      s->hi[0] = (s->hi[0] & 0xFFFFFFFF00000000ull) | w1;
      s->lo[1] = (s->lo[1] & 0xFFFFFFFF00000000ull) | w2;
      s->hi[1] = (s->hi[1] & 0xFFFFFFFF00000000ull) | w3;
      break;
    }
    case MFC0: s->gpr[i->rt][0] = (uint64_t)(int64_t)(int32_t)s->cop0[i->rd]; break;
    case MTC0: s->cop0[i->rd] = (uint32_t)(rt & 0xFFFFFFFFu); break;
    case SYSCALL: case BREAK:
      s->exit_code = PNRT_EXIT_SYSCALL;
      return 0;  /* terminal for the interpreter; HLE kernel hook point */
    default:
      return 1;
  }
  s->gpr[0][0] = 0;  /* $zero is hardwired: discard any write */
  s->gpr[0][1] = 0;
  return 0;
}

/* COP1 operand slots: rs=fmt, rt=ft, rd=fd, sa=fs (see pn_isa.h encoders). */

int pn_interp_run(pn_ee_state* s, uint64_t max_instrs, int stop_at_branch) {
  uint32_t pc = s->next_pc;
  uint64_t done = 0;
  while (done < max_instrs && s->exit_code == 0) {
    pn_inst i = pn_decode(pc, (uint32_t)pnrt_mem_slow_read(s, pc, 4));
    if (!pn_supported_interp(&i)) {
      s->next_pc = pc;
      s->fallback_pending_reason = (uint32_t)(uint8_t)i.fb;
      return done ? 0 : 1;
    }
    int taken = 0;
    uint32_t link = 0;  /* nonzero => GPR index to write pc+8 into */

    switch (i.mn) {
      case JR: taken = 1; break;
      case JALR: taken = 1; link = i.rd ? i.rd : 31; break;
      case J:  taken = 1; break;
      case JAL: taken = 1; link = 31; break;
      case BEQ: taken = (s->gpr[i.rs][0] == s->gpr[i.rt][0]); break;
      case BNE: taken = (s->gpr[i.rs][0] != s->gpr[i.rt][0]); break;
      case BLEZ: taken = ((int64_t)s->gpr[i.rs][0] <= 0); break;
      case BGTZ: taken = ((int64_t)s->gpr[i.rs][0] > 0); break;
      case BLTZ: taken = ((int64_t)s->gpr[i.rs][0] < 0); break;
      case BGEZ: taken = ((int64_t)s->gpr[i.rs][0] >= 0); break;
      case BLTZAL: taken = ((int64_t)s->gpr[i.rs][0] < 0); link = 31; break;
      case BGEZAL: taken = ((int64_t)s->gpr[i.rs][0] >= 0); link = 31; break;
      case BEQL: taken = (s->gpr[i.rs][0] == s->gpr[i.rt][0]); break;
      case BNEL: taken = (s->gpr[i.rs][0] != s->gpr[i.rt][0]); break;
      case BLEZL: taken = ((int64_t)s->gpr[i.rs][0] <= 0); break;
      case BGTZL: taken = ((int64_t)s->gpr[i.rs][0] > 0); break;
      case BC1F:  taken = ((s->fcr31 & 0x00800000u) == 0); break;
      case BC1T:  taken = ((s->fcr31 & 0x00800000u) != 0); break;
      case BC1FL: taken = ((s->fcr31 & 0x00800000u) == 0); break;
      case BC1TL: taken = ((s->fcr31 & 0x00800000u) != 0); break;
      default:
        if (exec_alu(s, &i) != 0) {
          s->next_pc = pc;
          s->fallback_pending_reason = (uint32_t)(uint8_t)i.fb;
          return done ? 0 : 1;
        }
        break;
    }
    s->cycles++; done++;

    /* fallback-core mode: ends_block instructions (COP0/COP2/trap/unknown)
     * are block boundaries too - stop so the dispatcher regains control and
     * native blocks are not silently executed by the interpreter */
    if (stop_at_branch && i.ends_block && !i.branch) {
      s->next_pc = pc + 4;
      return 0;
    }

    if (link) s->gpr[link][0] = pc + 8;  /* link written before the delay slot */

    if (i.branch) {
      if (!(i.likely && !taken)) {
        /* execute the delay slot */
        if (s->exit_code == 0) {
          pn_inst d = pn_decode(pc + 4, (uint32_t)pnrt_mem_slow_read(s, pc + 4, 4));
          if (!pn_supported_interp(&d)) {
            s->next_pc = pc + 4;
            s->fallback_pending_reason = (uint32_t)(uint8_t)d.fb;
            return 0;
          }
          if (exec_alu(s, &d) != 0) {
            s->next_pc = pc + 4;
            s->fallback_pending_reason = (uint32_t)(uint8_t)d.fb;
            return 0;
          }
          s->cycles++; done++;
        }
      }
      if (i.mn == JR || i.mn == JALR)
        pc = (uint32_t)s->gpr[i.rs][0];
      else if (taken)
        pc = pn_branch_target(&i);
      else
        pc = pn_branch_fallthrough(&i);
      s->next_pc = pc;
      if (stop_at_branch) return 0;
    } else {
      pc += 4;
      s->next_pc = pc;
    }
  }
  return 0;
}

int pnrt_interp_fallback(pn_ee_state* s) {
  return pn_interp_run(s, 100, 1);
}

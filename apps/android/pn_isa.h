/* SPDX-License-Identifier: GPL-3.0-or-later */
/* pn-hybrid EE ISA layer - portable C, shared by:
 *   - the static recompiler (host)
 *   - the reference interpreter / fallback core (host + target)
 *   - the hybrid runtime dispatcher (APK / native executable)
 * There is exactly one decoder implementation in the whole system.
 *
 * v1.3 "retail coverage" ISA:
 *   - MIPS III integer core            (native)
 *   - EE 128-bit LQ/SQ, MOVZ/MOVN       (native)
 *   - EE integer accumulators: MADD/MADDU/MULT1/MULTU1/DIV1/DIVU1/
 *     MADD1/MADDU1/MFHI1/MTHI1/MFLO1/MTLO1, MFSA/MTSA (+InterpOnly),
 *     MTSAB/MTSAH (InterpOnly)
 *   - EE MMI media set (MMI0/1/2/3 + shift/pack top-level): the classic
 *     DSP block - PADD/PSUB (plain, saturating, unsigned-saturating),
 *     PCGT/PCEQ, PMAX/PMIN, PABS, PEXT/PPAC/PCPY/PEX/PREV/PINT/PROT3,
 *     PSLLH/PSRLH/PSRAH/PSLLW/PSRLW/PSRAW, PSLLVW/PSRLVW/PSRAVW, PLZCW,
 *     PMFHL/PMTHL, QFSRV (InterpOnly - uses the SA register)
 *   - full EE COP1 (FPU) single-precision set incl. compare + BC1 branches,
 *     MADD/MSUB accumulate family, CVT.W/CVT.S, with the documented
 *     R5900 FPU data model (no Inf/NaN results: overflow saturates to
 *     +/-Fmax, denormals flush to zero, divide-by-zero yields +/-Fmax)
 *   - COP2 (VU macro) and the PMULT/PDIV accumulator family stay on the
 *     open-source fallback core in production (documented).
 */
#ifndef PN_ISA_H
#define PN_ISA_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------ mnemonics */
typedef enum pn_mn {
  INVALID = 0,
  /* SPECIAL */
  SLL, SRL, SRA, SLLV, SRLV, SRAV,
  JR, JALR, MOVZ, MOVN, SYSCALL, BREAK,
  MFHI, MTHI, MFLO, MTLO,
  ADD, ADDU, SUB, SUBU, AND, OR, XOR, NOR,
  SLT, SLTU, MULT, MULTU, DIV, DIVU,
  MFSA, MTSA,
  /* REGIMM */
  BLTZ, BGEZ, BLTZAL, BGEZAL, BLTZL, BGEZL,
  MTSAB, MTSAH,
  /* COP1 */
  LWC1, SWC1, MFC1, MTC1, CFC1, CTC1,
  ADD_S, SUB_S, MUL_S, DIV_S, SQRT_S, ABS_S, MOV_S, NEG_S,
  RSQRT_S, ADDA_S, SUBA_S, MULA_S, MADD_S, MSUB_S, MADDA_S, MSUBA_S,
  MAX_S, MIN_S, CVT_W_S, CVT_S_W,
  C_F_S, C_EQ_S, C_LT_S, C_LE_S,
  BC1F, BC1T, BC1FL, BC1TL,
  /* main */
  J, JAL, BEQ, BNE, BLEZ, BGTZ,
  ADDI, ADDIU, SLTI, SLTIU, ANDI, ORI, XORI, LUI,
  BEQL, BNEL, BLEZL, BGTZL,
  LB, LH, LW, LBU, LHU, LQ,
  SB, SH, SW, SQ,
  PREF, CACHE, SYNC,
  LWL, LWR, SWL, SWR, LWC2, SWC2,
  MFC0, MTC0, ERET,
  /* MMI (opcode 0x1C): EE-specific 128-bit media + accumulator ops */
  MADD, MADDU, MADD1, MADDU1,
  MULT1, MULTU1, DIV1, DIVU1,
  MFHI1, MTHI1, MFLO1, MTLO1,
  PLZCW, PMFHL, PMTHL,
  PSLLH, PSRLH, PSRAH, PSLLW, PSRLW, PSRAW,
  /* MMI0 class */
  PADDW, PSUBW, PCGTW, PMAXW,
  PADDH, PSUBH, PCGTH, PMAXH,
  PADDB, PSUBB, PCGTB,
  PADDSW, PSUBSW, PEXTLW, PPACW,
  PADDSH, PSUBSH, PEXTLH, PPACH,
  PADDSB, PSUBSB, PEXTLB, PPACB,
  PEXT5, PPAC5,
  /* MMI1 class */
  PABSW, PABSH, PCEQW, PMINW,
  PADSBH, PCEQH, PMINH, PCEQB,
  PADDUW, PSUBUW, PEXTUW,
  PADDUH, PSUBUH, PEXTUH,
  PADDUB, PSUBUB, PEXTUB,
  QFSRV,
  /* MMI2 class */
  PSLLVW, PSRLVW, PINTH, PCPYLD,
  PAND, PXOR, PEXEH, PREVH, PEXEW, PROT3W,
  /* MMI3 class */
  PSRAVW, PINTEH, PCPYUD, POR, PNOR,
  PEXCH, PCPYH, PEXCW
} pn_mn;

/* Where an instruction may execute in the hybrid system. */
typedef enum pn_impl {
  None = 0,        /* not decoded / unknown */
  Native,          /* translated to ARM64 by the recompiler */
  InterpOnly,      /* reference interpreter handles it (SA-register ops) */
  FallbackOnly     /* open-source core required in production */
} pn_impl;

/* Why an instruction is not native. */
typedef enum pn_fb {
  FbNone = 0,
  FbUnimplementedOpcode,
  FbCop0Privileged,
  FbCop1Fpu,
  FbCop2Vu,
  FbMmiMedia,
  FbMmiAccumulator,   /* PMULT/PDIV/PMSUB family + PMFHI/PMFLO */
  FbSaRegister,       /* QFSRV/MTSA-family: interpreter implements them */
  FbUnalignedMem,
  FbTrapOpcode,
  FbUnknownEncoding,
  /* block-level risks */
  FbRiskBranchInDelay,
  FbRiskCodeStore,
  FbRiskIndirectHeavy
} pn_fb;

typedef struct pn_inst {
  uint32_t pc;
  uint32_t raw;
  int16_t mn;       /* pn_mn */
  int8_t impl;      /* pn_impl */
  int8_t fb;        /* pn_fb */
  uint8_t op, rs, rt, rd, sa, fn;
  uint16_t imm;
  uint32_t jtgt;    /* J/JAL absolute target */
  uint8_t branch;   /* control transfer */
  uint8_t likely;   /* branch-likely: delay slot nullified when not taken */
  uint8_t link;     /* writes $31 = pc+8 */
  uint8_t ends_block;
} pn_inst;

pn_inst pn_decode(uint32_t pc, uint32_t raw);

static inline uint32_t pn_branch_target(const pn_inst* i) {
  if (i->mn == J || i->mn == JAL) return i->jtgt;
  int32_t off = (int32_t)(int16_t)i->imm << 2;
  return i->pc + 4 + (uint32_t)off;
}
/* Both normal and branch-likely continue at pc+8 when not taken
 * (likely variants nullify the delay slot). */
static inline uint32_t pn_branch_fallthrough(const pn_inst* i) {
  return i->pc + 8;
}
static inline int pn_supported_native(const pn_inst* i) {
  return i->impl == Native;
}
static inline int pn_supported_interp(const pn_inst* i) {
  return i->impl == Native || i->impl == InterpOnly;
}

/* -------------------------------------------------- encoders (fixtures) */
static inline uint32_t pn_enc_r(uint32_t op, uint32_t rs, uint32_t rt,
                                uint32_t rd, uint32_t sa, uint32_t fn) {
  return (op << 26) | (rs << 21) | (rt << 16) | (rd << 11) | (sa << 6) | fn;
}
static inline uint32_t pn_enc_i(uint32_t op, uint32_t rs, uint32_t rt,
                                uint32_t imm) {
  return (op << 26) | (rs << 21) | (rt << 16) | (imm & 0xFFFF);
}
static inline uint32_t pn_enc_j(uint32_t op, uint32_t idx) {
  return (op << 26) | (idx & 0x3FFFFFF);
}
static inline uint32_t asm_addu(int rd, int rs, int rt) { return pn_enc_r(0, rs, rt, rd, 0, 0x21); }
static inline uint32_t asm_addiu(int rt, int rs, int imm) { return pn_enc_i(0x09, rs, rt, (uint32_t)imm & 0xFFFF); }
static inline uint32_t asm_lui(int rt, int imm) { return pn_enc_i(0x0F, 0, rt, (uint32_t)imm & 0xFFFF); }
static inline uint32_t asm_ori(int rt, int rs, int imm) { return pn_enc_i(0x0D, rs, rt, (uint32_t)imm & 0xFFFF); }
static inline uint32_t asm_andi(int rt, int rs, int imm) { return pn_enc_i(0x0C, rs, rt, (uint32_t)imm & 0xFFFF); }
static inline uint32_t asm_xori(int rt, int rs, int imm) { return pn_enc_i(0x0E, rs, rt, (uint32_t)imm & 0xFFFF); }
static inline uint32_t asm_slt(int rd, int rs, int rt) { return pn_enc_r(0, rs, rt, rd, 0, 0x2A); }
static inline uint32_t asm_sltu(int rd, int rs, int rt) { return pn_enc_r(0, rs, rt, rd, 0, 0x2B); }
static inline uint32_t asm_and(int rd, int rs, int rt) { return pn_enc_r(0, rs, rt, rd, 0, 0x24); }
static inline uint32_t asm_or(int rd, int rs, int rt) { return pn_enc_r(0, rs, rt, rd, 0, 0x25); }
static inline uint32_t asm_xor(int rd, int rs, int rt) { return pn_enc_r(0, rs, rt, rd, 0, 0x26); }
static inline uint32_t asm_nor(int rd, int rs, int rt) { return pn_enc_r(0, rs, rt, rd, 0, 0x27); }
static inline uint32_t asm_subu(int rd, int rs, int rt) { return pn_enc_r(0, rs, rt, rd, 0, 0x23); }
static inline uint32_t asm_mult(int rs, int rt) { return pn_enc_r(0, rs, rt, 0, 0, 0x18); }
static inline uint32_t asm_multu(int rs, int rt) { return pn_enc_r(0, rs, rt, 0, 0, 0x19); }
static inline uint32_t asm_div(int rs, int rt) { return pn_enc_r(0, rs, rt, 0, 0, 0x1A); }
static inline uint32_t asm_divu(int rs, int rt) { return pn_enc_r(0, rs, rt, 0, 0, 0x1B); }
static inline uint32_t asm_mfhi(int rd) { return pn_enc_r(0, 0, 0, rd, 0, 0x10); }
static inline uint32_t asm_mflo(int rd) { return pn_enc_r(0, 0, 0, rd, 0, 0x12); }
static inline uint32_t asm_mthi(int rs) { return pn_enc_r(0, rs, 0, 0, 0, 0x11); }
static inline uint32_t asm_mtlo(int rs) { return pn_enc_r(0, rs, 0, 0, 0, 0x13); }
static inline uint32_t asm_sll(int rd, int rt, int sa) { return pn_enc_r(0, 0, rt, rd, sa, 0x00); }
static inline uint32_t asm_srl(int rd, int rt, int sa) { return pn_enc_r(0, 0, rt, rd, sa, 0x02); }
static inline uint32_t asm_sra(int rd, int rt, int sa) { return pn_enc_r(0, 0, rt, rd, sa, 0x03); }
static inline uint32_t asm_sllv(int rd, int rt, int rs) { return pn_enc_r(0, rs, rt, rd, 0, 0x04); }
static inline uint32_t asm_srlv(int rd, int rt, int rs) { return pn_enc_r(0, rs, rt, rd, 0, 0x06); }
static inline uint32_t asm_srav(int rd, int rt, int rs) { return pn_enc_r(0, rs, rt, rd, 0, 0x07); }
static inline uint32_t asm_movz(int rd, int rs, int rt) { return pn_enc_r(0, rs, rt, rd, 0, 0x0A); }
static inline uint32_t asm_movn(int rd, int rs, int rt) { return pn_enc_r(0, rs, rt, rd, 0, 0x0B); }
static inline uint32_t asm_jr(int rs) { return pn_enc_r(0, rs, 0, 0, 0, 0x08); }
static inline uint32_t asm_jalr(int rd, int rs) { return pn_enc_r(0, rs, 0, rd, 0, 0x09); }
static inline uint32_t asm_beq(int rs, int rt, int off16) { return pn_enc_i(0x04, rs, rt, (uint32_t)off16 & 0xFFFF); }
static inline uint32_t asm_bne(int rs, int rt, int off16) { return pn_enc_i(0x05, rs, rt, (uint32_t)off16 & 0xFFFF); }
static inline uint32_t asm_blez(int rs, int off16) { return pn_enc_i(0x06, rs, 0, (uint32_t)off16 & 0xFFFF); }
static inline uint32_t asm_bgtz(int rs, int off16) { return pn_enc_i(0x07, rs, 0, (uint32_t)off16 & 0xFFFF); }
static inline uint32_t asm_bltz(int rs, int off16) { return pn_enc_i(0x01, rs, 0x00, (uint32_t)off16 & 0xFFFF); }
static inline uint32_t asm_bgez(int rs, int off16) { return pn_enc_i(0x01, rs, 0x01, (uint32_t)off16 & 0xFFFF); }
static inline uint32_t asm_bltzal(int rs, int off16) { return pn_enc_i(0x01, rs, 0x10, (uint32_t)off16 & 0xFFFF); }
static inline uint32_t asm_bgezal(int rs, int off16) { return pn_enc_i(0x01, rs, 0x11, (uint32_t)off16 & 0xFFFF); }
static inline uint32_t asm_beq_l(int rs, int rt, int off16) { return pn_enc_i(0x14, rs, rt, (uint32_t)off16 & 0xFFFF); }
static inline uint32_t asm_bne_l(int rs, int rt, int off16) { return pn_enc_i(0x15, rs, rt, (uint32_t)off16 & 0xFFFF); }
static inline uint32_t asm_j(uint32_t abs) { return pn_enc_j(0x02, abs >> 2); }
static inline uint32_t asm_jal(uint32_t abs) { return pn_enc_j(0x03, abs >> 2); }
static inline uint32_t asm_lw(int rt, int rs, int imm) { return pn_enc_i(0x23, rs, rt, (uint32_t)imm & 0xFFFF); }
static inline uint32_t asm_sw(int rt, int rs, int imm) { return pn_enc_i(0x2B, rs, rt, (uint32_t)imm & 0xFFFF); }
static inline uint32_t asm_lbu(int rt, int rs, int imm) { return pn_enc_i(0x24, rs, rt, (uint32_t)imm & 0xFFFF); }
static inline uint32_t asm_lhu(int rt, int rs, int imm) { return pn_enc_i(0x25, rs, rt, (uint32_t)imm & 0xFFFF); }
static inline uint32_t asm_lb(int rt, int rs, int imm) { return pn_enc_i(0x20, rs, rt, (uint32_t)imm & 0xFFFF); }
static inline uint32_t asm_lh(int rt, int rs, int imm) { return pn_enc_i(0x21, rs, rt, (uint32_t)imm & 0xFFFF); }
static inline uint32_t asm_sb(int rt, int rs, int imm) { return pn_enc_i(0x28, rs, rt, (uint32_t)imm & 0xFFFF); }
static inline uint32_t asm_sh(int rt, int rs, int imm) { return pn_enc_i(0x29, rs, rt, (uint32_t)imm & 0xFFFF); }
static inline uint32_t asm_lq(int rt, int rs, int imm) { return pn_enc_i(0x1E, rs, rt, (uint32_t)imm & 0xFFFF); }
static inline uint32_t asm_sq(int rt, int rs, int imm) { return pn_enc_i(0x1F, rs, rt, (uint32_t)imm & 0xFFFF); }
static inline uint32_t asm_lwc1(int ft, int rs, int imm) { return pn_enc_i(0x31, rs, ft, (uint32_t)imm & 0xFFFF); }
static inline uint32_t asm_swc1(int ft, int rs, int imm) { return pn_enc_i(0x39, rs, ft, (uint32_t)imm & 0xFFFF); }
/* COP1 encoding: rs=fmt, rt=ft, rd=fd, sa=fs, fn=func */
static inline uint32_t asm_mfc1(int rt, int fs) { return pn_enc_r(0x11, 0x00, rt, fs & 31, 0, 0x00); }
static inline uint32_t asm_mtc1(int rt, int fs) { return pn_enc_r(0x11, 0x04, rt, fs & 31, 0, 0x00); }
static inline uint32_t asm_add_s(int fd, int fs, int ft) { return pn_enc_r(0x11, 0x10, ft, fd, fs, 0x00); }
static inline uint32_t asm_sub_s(int fd, int fs, int ft) { return pn_enc_r(0x11, 0x10, ft, fd, fs, 0x01); }
static inline uint32_t asm_mul_s(int fd, int fs, int ft) { return pn_enc_r(0x11, 0x10, ft, fd, fs, 0x02); }
static inline uint32_t asm_div_s(int fd, int fs, int ft) { return pn_enc_r(0x11, 0x10, ft, fd, fs, 0x03); }
static inline uint32_t asm_slti(int rt, int rs, int imm) { return pn_enc_i(0x0A, rs, rt, (uint32_t)imm & 0xFFFF); }
static inline uint32_t asm_sltiu(int rt, int rs, int imm) { return pn_enc_i(0x0B, rs, rt, (uint32_t)imm & 0xFFFF); }
static inline uint32_t asm_addi(int rt, int rs, int imm) { return pn_enc_i(0x08, rs, rt, (uint32_t)imm & 0xFFFF); }
static inline uint32_t asm_syscall(void) { return pn_enc_r(0, 0, 0, 0, 0, 0x0C); }
static inline uint32_t asm_nop(void) { return 0x00000000; }

/* ---- v1.3 fixture encoders (MMI + COP1 full) --------------------------- */
/* MMI top level: opcode 0x1C + funct */
#define PN_MMI_OP 0x1C
static inline uint32_t pn_enc_mmi(uint32_t fn, uint32_t rs, uint32_t rt,
                                  uint32_t rd, uint32_t sa) {
  return pn_enc_r(PN_MMI_OP, rs, rt, rd, sa, fn);
}
/* MMI0/2/1/3: funct 0x08/0x09/0x28/0x29, class selected by sa */
static inline uint32_t pn_enc_mmi0(uint32_t sel, int rd, int rt, int rs) {
  return pn_enc_r(PN_MMI_OP, rs, rt, rd, sel, 0x08);
}
static inline uint32_t pn_enc_mmi1(uint32_t sel, int rd, int rt, int rs) {
  return pn_enc_r(PN_MMI_OP, rs, rt, rd, sel, 0x28);
}
static inline uint32_t pn_enc_mmi2(uint32_t sel, int rd, int rt, int rs) {
  return pn_enc_r(PN_MMI_OP, rs, rt, rd, sel, 0x09);
}
static inline uint32_t pn_enc_mmi3(uint32_t sel, int rd, int rt, int rs) {
  return pn_enc_r(PN_MMI_OP, rs, rt, rd, sel, 0x29);
}
/* EE integer accumulator ops (MMI functs) */
static inline uint32_t asm_madd(int rs, int rt, int rd) { return pn_enc_mmi(0x00, rs, rt, rd, 0); }
static inline uint32_t asm_maddu(int rs, int rt, int rd) { return pn_enc_mmi(0x01, rs, rt, rd, 0); }
static inline uint32_t asm_mult1(int rs, int rt, int rd) { return pn_enc_mmi(0x18, rs, rt, rd, 0); }
static inline uint32_t asm_multu1(int rs, int rt, int rd) { return pn_enc_mmi(0x19, rs, rt, rd, 0); }
static inline uint32_t asm_div1(int rs, int rt) { return pn_enc_mmi(0x1A, rs, rt, 0, 0); }
static inline uint32_t asm_madd1(int rs, int rt, int rd) { return pn_enc_mmi(0x20, rs, rt, rd, 0); }
static inline uint32_t asm_maddu1(int rs, int rt, int rd) { return pn_enc_mmi(0x21, rs, rt, rd, 0); }
static inline uint32_t asm_mfhi1(int rd) { return pn_enc_mmi(0x10, 0, 0, rd, 0); }
static inline uint32_t asm_mthi1(int rs) { return pn_enc_mmi(0x11, rs, 0, 0, 0); }
static inline uint32_t asm_mflo1(int rd) { return pn_enc_mmi(0x12, 0, 0, rd, 0); }
static inline uint32_t asm_mtlo1(int rs) { return pn_enc_mmi(0x13, rs, 0, 0, 0); }
static inline uint32_t asm_plzcw(int rd, int rs) { return pn_enc_mmi(0x04, rs, 0, rd, 0); }
static inline uint32_t asm_pmfhl(int rd, int sa) { return pn_enc_mmi(0x30, 0, 0, rd, sa); }
static inline uint32_t asm_pmthl(int rs, int sa) { return pn_enc_mmi(0x31, rs, 0, 0, sa); }
static inline uint32_t asm_psllh(int rd, int rt, int sa) { return pn_enc_mmi(0x34, 0, rt, rd, sa & 0xF); }
static inline uint32_t asm_psrlh(int rd, int rt, int sa) { return pn_enc_mmi(0x36, 0, rt, rd, sa & 0xF); }
static inline uint32_t asm_psrah(int rd, int rt, int sa) { return pn_enc_mmi(0x37, 0, rt, rd, sa & 0xF); }
static inline uint32_t asm_psllw(int rd, int rt, int sa) { return pn_enc_mmi(0x38, 0, rt, rd, sa); }
static inline uint32_t asm_psrlw(int rd, int rt, int sa) { return pn_enc_mmi(0x3A, 0, rt, rd, sa); }
static inline uint32_t asm_psraw(int rd, int rt, int sa) { return pn_enc_mmi(0x3B, 0, rt, rd, sa); }
/* MMI0 */
static inline uint32_t asm_paddw(int rd, int rt, int rs) { return pn_enc_mmi0(0x00, rd, rt, rs); }
static inline uint32_t asm_psubw(int rd, int rt, int rs) { return pn_enc_mmi0(0x01, rd, rt, rs); }
static inline uint32_t asm_pcgtw(int rd, int rt, int rs) { return pn_enc_mmi0(0x02, rd, rt, rs); }
static inline uint32_t asm_pmaxw(int rd, int rt, int rs) { return pn_enc_mmi0(0x03, rd, rt, rs); }
static inline uint32_t asm_paddh(int rd, int rt, int rs) { return pn_enc_mmi0(0x04, rd, rt, rs); }
static inline uint32_t asm_psubh(int rd, int rt, int rs) { return pn_enc_mmi0(0x05, rd, rt, rs); }
static inline uint32_t asm_pcgth(int rd, int rt, int rs) { return pn_enc_mmi0(0x06, rd, rt, rs); }
static inline uint32_t asm_pmaxh(int rd, int rt, int rs) { return pn_enc_mmi0(0x07, rd, rt, rs); }
static inline uint32_t asm_paddb(int rd, int rt, int rs) { return pn_enc_mmi0(0x08, rd, rt, rs); }
static inline uint32_t asm_psubb(int rd, int rt, int rs) { return pn_enc_mmi0(0x09, rd, rt, rs); }
static inline uint32_t asm_pcgtb(int rd, int rt, int rs) { return pn_enc_mmi0(0x0A, rd, rt, rs); }
static inline uint32_t asm_paddsw(int rd, int rt, int rs) { return pn_enc_mmi0(0x10, rd, rt, rs); }
static inline uint32_t asm_psubsw(int rd, int rt, int rs) { return pn_enc_mmi0(0x11, rd, rt, rs); }
static inline uint32_t asm_pextlw(int rd, int rt, int rs) { return pn_enc_mmi0(0x12, rd, rt, rs); }
static inline uint32_t asm_ppacw(int rd, int rt, int rs) { return pn_enc_mmi0(0x13, rd, rt, rs); }
static inline uint32_t asm_paddsh(int rd, int rt, int rs) { return pn_enc_mmi0(0x14, rd, rt, rs); }
static inline uint32_t asm_psubsh(int rd, int rt, int rs) { return pn_enc_mmi0(0x15, rd, rt, rs); }
static inline uint32_t asm_pextlh(int rd, int rt, int rs) { return pn_enc_mmi0(0x16, rd, rt, rs); }
static inline uint32_t asm_ppach(int rd, int rt, int rs) { return pn_enc_mmi0(0x17, rd, rt, rs); }
static inline uint32_t asm_paddsb(int rd, int rt, int rs) { return pn_enc_mmi0(0x18, rd, rt, rs); }
static inline uint32_t asm_psubsb(int rd, int rt, int rs) { return pn_enc_mmi0(0x19, rd, rt, rs); }
static inline uint32_t asm_pextlb(int rd, int rt, int rs) { return pn_enc_mmi0(0x1A, rd, rt, rs); }
static inline uint32_t asm_ppacb(int rd, int rt, int rs) { return pn_enc_mmi0(0x1B, rd, rt, rs); }
static inline uint32_t asm_pext5(int rd, int rt) { return pn_enc_mmi0(0x1E, rd, rt, 0); }
static inline uint32_t asm_ppac5(int rd, int rt) { return pn_enc_mmi0(0x1F, rd, rt, 0); }
/* MMI1 */
static inline uint32_t asm_pabsw(int rd, int rt) { return pn_enc_mmi1(0x01, rd, rt, 0); }
static inline uint32_t asm_pceqw(int rd, int rt, int rs) { return pn_enc_mmi1(0x02, rd, rt, rs); }
static inline uint32_t asm_pminw(int rd, int rt, int rs) { return pn_enc_mmi1(0x03, rd, rt, rs); }
static inline uint32_t asm_padsbh(int rd, int rt, int rs) { return pn_enc_mmi1(0x04, rd, rt, rs); }
static inline uint32_t asm_pabsh(int rd, int rt) { return pn_enc_mmi1(0x05, rd, rt, 0); }
static inline uint32_t asm_pceqh(int rd, int rt, int rs) { return pn_enc_mmi1(0x06, rd, rt, rs); }
static inline uint32_t asm_pminh(int rd, int rt, int rs) { return pn_enc_mmi1(0x07, rd, rt, rs); }
static inline uint32_t asm_pceqb(int rd, int rt, int rs) { return pn_enc_mmi1(0x0A, rd, rt, rs); }
static inline uint32_t asm_padduw(int rd, int rt, int rs) { return pn_enc_mmi1(0x10, rd, rt, rs); }
static inline uint32_t asm_psubuw(int rd, int rt, int rs) { return pn_enc_mmi1(0x11, rd, rt, rs); }
static inline uint32_t asm_pextuw(int rd, int rt, int rs) { return pn_enc_mmi1(0x12, rd, rt, rs); }
static inline uint32_t asm_padduh(int rd, int rt, int rs) { return pn_enc_mmi1(0x14, rd, rt, rs); }
static inline uint32_t asm_psubuh(int rd, int rt, int rs) { return pn_enc_mmi1(0x15, rd, rt, rs); }
static inline uint32_t asm_pextuh(int rd, int rt, int rs) { return pn_enc_mmi1(0x16, rd, rt, rs); }
static inline uint32_t asm_paddub(int rd, int rt, int rs) { return pn_enc_mmi1(0x18, rd, rt, rs); }
static inline uint32_t asm_psubub(int rd, int rt, int rs) { return pn_enc_mmi1(0x19, rd, rt, rs); }
static inline uint32_t asm_pextub(int rd, int rt, int rs) { return pn_enc_mmi1(0x1A, rd, rt, rs); }
static inline uint32_t asm_qfsrv(int rd, int rt, int rs) { return pn_enc_mmi1(0x1B, rd, rt, rs); }
/* MMI2 */
static inline uint32_t asm_psllvw(int rd, int rt, int rs) { return pn_enc_mmi2(0x02, rd, rt, rs); }
static inline uint32_t asm_psrlvw(int rd, int rt, int rs) { return pn_enc_mmi2(0x03, rd, rt, rs); }
static inline uint32_t asm_pinth(int rd, int rt, int rs) { return pn_enc_mmi2(0x0A, rd, rt, rs); }
static inline uint32_t asm_pcpyld(int rd, int rt, int rs) { return pn_enc_mmi2(0x0E, rd, rt, rs); }
static inline uint32_t asm_pand(int rd, int rt, int rs) { return pn_enc_mmi2(0x12, rd, rt, rs); }
static inline uint32_t asm_pxor(int rd, int rt, int rs) { return pn_enc_mmi2(0x13, rd, rt, rs); }
static inline uint32_t asm_pexeh(int rd, int rt) { return pn_enc_mmi2(0x1A, rd, rt, 0); }
static inline uint32_t asm_prevh(int rd, int rt) { return pn_enc_mmi2(0x1B, rd, rt, 0); }
static inline uint32_t asm_pexew(int rd, int rt) { return pn_enc_mmi2(0x1E, rd, rt, 0); }
static inline uint32_t asm_prot3w(int rd, int rt) { return pn_enc_mmi2(0x1F, rd, rt, 0); }
/* MMI3 */
static inline uint32_t asm_psravw(int rd, int rt, int rs) { return pn_enc_mmi3(0x03, rd, rt, rs); }
static inline uint32_t asm_pinteh(int rd, int rt, int rs) { return pn_enc_mmi3(0x0A, rd, rt, rs); }
static inline uint32_t asm_pcpyud(int rd, int rt, int rs) { return pn_enc_mmi3(0x0E, rd, rt, rs); }
static inline uint32_t asm_por(int rd, int rt, int rs) { return pn_enc_mmi3(0x12, rd, rt, rs); }
static inline uint32_t asm_pnor(int rd, int rt, int rs) { return pn_enc_mmi3(0x13, rd, rt, rs); }
static inline uint32_t asm_pexch(int rd, int rt) { return pn_enc_mmi3(0x1A, rd, rt, 0); }
static inline uint32_t asm_pcpyh(int rd, int rt) { return pn_enc_mmi3(0x1B, rd, rt, 0); }
static inline uint32_t asm_pexcw(int rd, int rt) { return pn_enc_mmi3(0x1E, rd, rt, 0); }
/* SA register ops */
static inline uint32_t asm_mfsa(int rd) { return pn_enc_r(0, 0, 0, rd, 0, 0x28); }
static inline uint32_t asm_mtsa(int rs) { return pn_enc_r(0, rs, 0, 0, 0, 0x29); }
static inline uint32_t asm_mtsab(int rs, int imm) { return pn_enc_i(0x01, rs, 0x18, (uint32_t)imm & 0xFFFF); }
static inline uint32_t asm_mtsah(int rs, int imm) { return pn_enc_i(0x01, rs, 0x19, (uint32_t)imm & 0xFFFF); }
/* COP1 full */
static inline uint32_t asm_cfc1(int rt, int fs) { return pn_enc_r(0x11, 0x02, rt, fs & 31, 0, 0x00); }
static inline uint32_t asm_ctc1(int rt, int fs) { return pn_enc_r(0x11, 0x06, rt, fs & 31, 0, 0x00); }
static inline uint32_t asm_sqrt_s(int fd, int ft) { return pn_enc_r(0x11, 0x10, ft, fd, 0, 0x04); }
static inline uint32_t asm_abs_s(int fd, int fs) { return pn_enc_r(0x11, 0x10, 0, fd, fs, 0x05); }
static inline uint32_t asm_mov_s(int fd, int fs) { return pn_enc_r(0x11, 0x10, 0, fd, fs, 0x06); }
static inline uint32_t asm_neg_s(int fd, int fs) { return pn_enc_r(0x11, 0x10, 0, fd, fs, 0x07); }
static inline uint32_t asm_rsqrt_s(int fd, int fs, int ft) { return pn_enc_r(0x11, 0x10, ft, fd, fs, 0x16); }
static inline uint32_t asm_adda_s(int fs, int ft) { return pn_enc_r(0x11, 0x10, ft, 0, fs, 0x18); }
static inline uint32_t asm_mula_s(int fs, int ft) { return pn_enc_r(0x11, 0x10, ft, 0, fs, 0x1A); }
static inline uint32_t asm_madd_s(int fd, int fs, int ft) { return pn_enc_r(0x11, 0x10, ft, fd, fs, 0x1C); }
static inline uint32_t asm_msub_s(int fd, int fs, int ft) { return pn_enc_r(0x11, 0x10, ft, fd, fs, 0x1D); }
static inline uint32_t asm_madda_s(int fs, int ft) { return pn_enc_r(0x11, 0x10, ft, 0, fs, 0x1E); }
static inline uint32_t asm_max_s(int fd, int fs, int ft) { return pn_enc_r(0x11, 0x10, ft, fd, fs, 0x28); }
static inline uint32_t asm_min_s(int fd, int fs, int ft) { return pn_enc_r(0x11, 0x10, ft, fd, fs, 0x29); }
static inline uint32_t asm_cvt_w_s(int fd, int fs) { return pn_enc_r(0x11, 0x10, 0, fd, fs, 0x24); }
static inline uint32_t asm_cvt_s_w(int fd, int fs) { return pn_enc_r(0x11, 0x14, 0, fd, fs, 0x20); }
static inline uint32_t asm_c_f_s(int fs, int ft) { return pn_enc_r(0x11, 0x10, ft, 0, fs, 0x30); }
static inline uint32_t asm_c_eq_s(int fs, int ft) { return pn_enc_r(0x11, 0x10, ft, 0, fs, 0x32); }
static inline uint32_t asm_c_lt_s(int fs, int ft) { return pn_enc_r(0x11, 0x10, ft, 0, fs, 0x34); }
static inline uint32_t asm_c_le_s(int fs, int ft) { return pn_enc_r(0x11, 0x10, ft, 0, fs, 0x36); }
static inline uint32_t asm_bc1f(int off16) { return pn_enc_i(0x11, 0x08, 0x00, (uint32_t)off16 & 0xFFFF); }
static inline uint32_t asm_bc1t(int off16) { return pn_enc_i(0x11, 0x08, 0x01, (uint32_t)off16 & 0xFFFF); }
static inline uint32_t asm_bc1fl(int off16) { return pn_enc_i(0x11, 0x08, 0x02, (uint32_t)off16 & 0xFFFF); }
static inline uint32_t asm_bc1tl(int off16) { return pn_enc_i(0x11, 0x08, 0x03, (uint32_t)off16 & 0xFFFF); }
/* COP0 (kept: decode coverage / fallback classification) */
static inline uint32_t asm_mfc0(int rt, int rd) { return pn_enc_r(0x10, 0x00, rt, rd, 0, 0x00); }

#ifdef __cplusplus
}  /* extern "C" */
#endif

#endif /* PN_ISA_H */

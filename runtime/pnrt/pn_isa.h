/* SPDX-License-Identifier: GPL-3.0-or-later */
/* pn-hybrid EE ISA layer - portable C, shared by:
 *   - the static recompiler (host)
 *   - the reference interpreter / fallback core (host + target)
 *   - the hybrid runtime dispatcher (APK / native executable)
 * There is exactly one decoder implementation in the whole system.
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
  /* REGIMM */
  BLTZ, BGEZ, BLTZAL, BGEZAL, BLTZL, BGEZL,
  /* COP1 (interpreter subset) */
  LWC1, SWC1, MFC1, MTC1, ADD_S, SUB_S, MUL_S, DIV_S,
  /* main */
  J, JAL, BEQ, BNE, BLEZ, BGTZ,
  ADDI, ADDIU, SLTI, SLTIU, ANDI, ORI, XORI, LUI,
  BEQL, BNEL, BLEZL, BGTZL,
  LB, LH, LW, LBU, LHU, LQ,
  SB, SH, SW, SQ,
  PREF, CACHE, SYNC,
  LWL, LWR, SWL, SWR, LWC2, SWC2,
  MFC0, MTC0, ERET
} pn_mn;

/* Where an instruction may execute in the hybrid system. */
typedef enum pn_impl {
  None = 0,        /* not decoded / unknown */
  Native,          /* translated to ARM64 by the recompiler */
  InterpOnly,      /* reference interpreter handles it (COP1 subset) */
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

#ifdef __cplusplus
}  /* extern "C" */
#endif

#endif /* PN_ISA_H */

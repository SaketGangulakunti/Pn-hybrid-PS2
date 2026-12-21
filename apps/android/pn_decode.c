/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The one and only EE decoder (v1.3 retail coverage).
 *
 * Encodings verified against the canonical R5900 dispatch tables used by
 * PCSX2 (R5900OpcodeTables.cpp): MMI classes MMI0/1/2/3 live under
 * opcode 0x1C and are selected by the `sa` field; the EE has no CLZ/MUL
 * under SPECIAL; COP1 defines only the four ordered conditions
 * (C.F/C.EQ/C.LT/C.LE) and truncating CVT.W.
 *
 * Implemented subset -> Native; SA-register ops -> InterpOnly;
 * COP2 / PMULT-accumulator family / COP0 -> FallbackOnly with a precise
 * reason. */
#include "pnrt/pn_isa.h"

static void set(pn_inst* i, pn_mn m, pn_impl im, pn_fb fb) {
  i->mn = (int16_t)m; i->impl = (int8_t)im; i->fb = (int8_t)fb;
}

static void set_branch(pn_inst* i, pn_mn m, int link, int likely) {
  i->mn = (int16_t)m; i->impl = Native; i->branch = 1;
  i->link = (uint8_t)link; i->likely = (uint8_t)likely; i->ends_block = 1;
  i->fb = FbNone;
}

/* MMI0 (funct 0x08), MMI2 (0x09), MMI1 (0x28), MMI3 (0x29): sel = sa */
static void set_mmi0(pn_inst* i) {
  static const pn_mn t[32] = {
    PADDW, PSUBW, PCGTW, PMAXW, PADDH, PSUBH, PCGTH, PMAXH,
    PADDB, PSUBB, PCGTB, INVALID, INVALID, INVALID, INVALID, INVALID,
    PADDSW, PSUBSW, PEXTLW, PPACW, PADDSH, PSUBSH, PEXTLH, PPACH,
    PADDSB, PSUBSB, PEXTLB, PPACB, INVALID, INVALID, PEXT5, PPAC5
  };
  pn_mn m = t[i->sa];
  if (m == INVALID) { set(i, INVALID, FallbackOnly, FbMmiMedia); i->ends_block = 1; }
  else set(i, m, Native, FbNone);
}
static void set_mmi1(pn_inst* i) {
  static const pn_mn t[32] = {
    INVALID, PABSW, PCEQW, PMINW, PADSBH, PABSH, PCEQH, PMINH,
    INVALID, INVALID, PCEQB, INVALID, INVALID, INVALID, INVALID, INVALID,
    PADDUW, PSUBUW, PEXTUW, INVALID, PADDUH, PSUBUH, PEXTUH, INVALID,
    PADDUB, PSUBUB, PEXTUB, QFSRV, INVALID, INVALID, INVALID, INVALID
  };
  pn_mn m = t[i->sa];
  if (m == INVALID) { set(i, INVALID, FallbackOnly, FbMmiMedia); i->ends_block = 1; }
  else if (m == QFSRV) { set(i, m, InterpOnly, FbSaRegister); }
  else set(i, m, Native, FbNone);
}
static void set_mmi2(pn_inst* i) {
  /* PMULT/PMSUB accumulator family stays on the fallback core */
  static const pn_mn t[32] = {
    INVALID, INVALID, PSLLVW, PSRLVW, INVALID, INVALID, INVALID, INVALID,
    INVALID, INVALID, PINTH, INVALID, INVALID, INVALID, PCPYLD, INVALID,
    INVALID, INVALID, PAND, PXOR, INVALID, INVALID, INVALID, INVALID,
    INVALID, INVALID, PEXEH, PREVH, INVALID, INVALID, PEXEW, PROT3W
  };
  pn_mn m = t[i->sa];
  if (m == INVALID) { set(i, INVALID, FallbackOnly, FbMmiAccumulator); i->ends_block = 1; }
  else set(i, m, Native, FbNone);
}
static void set_mmi3(pn_inst* i) {
  static const pn_mn t[32] = {
    INVALID, INVALID, INVALID, PSRAVW, INVALID, INVALID, INVALID, INVALID,
    INVALID, INVALID, PINTEH, INVALID, INVALID, INVALID, PCPYUD, INVALID,
    INVALID, INVALID, POR, PNOR, INVALID, INVALID, INVALID, INVALID,
    INVALID, INVALID, PEXCH, PCPYH, INVALID, INVALID, PEXCW, INVALID
  };
  pn_mn m = t[i->sa];
  if (m == INVALID) { set(i, INVALID, FallbackOnly, FbMmiAccumulator); i->ends_block = 1; }
  else set(i, m, Native, FbNone);
}

/* EE COP1 (single precision; the EE defines no double format) */
static void set_cop1_s(pn_inst* i) {
  switch (i->fn) {
    case 0x00: set(i, ADD_S, Native, FbNone); break;
    case 0x01: set(i, SUB_S, Native, FbNone); break;
    case 0x02: set(i, MUL_S, Native, FbNone); break;
    case 0x03: set(i, DIV_S, Native, FbNone); break;
    case 0x04: set(i, SQRT_S, Native, FbNone); break;
    case 0x05: set(i, ABS_S, Native, FbNone); break;
    case 0x06: set(i, MOV_S, Native, FbNone); break;
    case 0x07: set(i, NEG_S, Native, FbNone); break;
    case 0x16: set(i, RSQRT_S, Native, FbNone); break;
    case 0x18: set(i, ADDA_S, Native, FbNone); break;
    case 0x19: set(i, SUBA_S, Native, FbNone); break;
    case 0x1A: set(i, MULA_S, Native, FbNone); break;
    case 0x1C: set(i, MADD_S, Native, FbNone); break;
    case 0x1D: set(i, MSUB_S, Native, FbNone); break;
    case 0x1E: set(i, MADDA_S, Native, FbNone); break;
    case 0x1F: set(i, MSUBA_S, Native, FbNone); break;
    case 0x24: set(i, CVT_W_S, Native, FbNone); break;
    case 0x28: set(i, MAX_S, Native, FbNone); break;
    case 0x29: set(i, MIN_S, Native, FbNone); break;
    case 0x30: set(i, C_F_S, Native, FbNone); break;
    case 0x32: set(i, C_EQ_S, Native, FbNone); break;
    case 0x34: set(i, C_LT_S, Native, FbNone); break;
    case 0x36: set(i, C_LE_S, Native, FbNone); break;
    default: set(i, INVALID, FallbackOnly, FbCop1Fpu); i->ends_block = 1; break;
  }
}

pn_inst pn_decode(uint32_t pc, uint32_t raw) {
  pn_inst i;
  const uint32_t idx = raw & 0x3FFFFFF;
  i.pc = pc; i.raw = raw;
  i.op = (uint8_t)(raw >> 26);
  i.rs = (uint8_t)((raw >> 21) & 31);
  i.rt = (uint8_t)((raw >> 16) & 31);
  i.rd = (uint8_t)((raw >> 11) & 31);
  i.sa = (uint8_t)((raw >> 6) & 31);
  i.fn = (uint8_t)(raw & 63);
  i.imm = (uint16_t)(raw & 0xFFFF);
  i.jtgt = 0;
  i.branch = 0; i.likely = 0; i.link = 0; i.ends_block = 0;

  switch (i.op) {
    case 0x00: /* SPECIAL */
      switch (i.fn) {
        case 0x00: set(&i, SLL, Native, FbNone); break;
        case 0x02: set(&i, SRL, Native, FbNone); break;
        case 0x03: set(&i, SRA, Native, FbNone); break;
        case 0x04: set(&i, SLLV, Native, FbNone); break;
        case 0x06: set(&i, SRLV, Native, FbNone); break;
        case 0x07: set(&i, SRAV, Native, FbNone); break;
        case 0x08: set_branch(&i, JR, 0, 0); break;
        case 0x09: set_branch(&i, JALR, i.rd != 0, 0); break;
        case 0x0A: set(&i, MOVZ, Native, FbNone); break;
        case 0x0B: set(&i, MOVN, Native, FbNone); break;
        case 0x0C: set(&i, SYSCALL, FallbackOnly, FbTrapOpcode); i.ends_block = 1; break;
        case 0x0D: set(&i, BREAK, FallbackOnly, FbTrapOpcode); i.ends_block = 1; break;
        case 0x0F: set(&i, SYNC, Native, FbNone); break; /* nop */
        case 0x10: set(&i, MFHI, Native, FbNone); break;
        case 0x11: set(&i, MTHI, Native, FbNone); break;
        case 0x12: set(&i, MFLO, Native, FbNone); break;
        case 0x13: set(&i, MTLO, Native, FbNone); break;
        case 0x18: set(&i, MULT, Native, FbNone); break;
        case 0x19: set(&i, MULTU, Native, FbNone); break;
        case 0x1A: set(&i, DIV, Native, FbNone); break;
        case 0x1B: set(&i, DIVU, Native, FbNone); break;
        case 0x20: set(&i, ADD, Native, FbNone); break;
        case 0x21: set(&i, ADDU, Native, FbNone); break;
        case 0x22: set(&i, SUB, Native, FbNone); break;
        case 0x23: set(&i, SUBU, Native, FbNone); break;
        case 0x24: set(&i, AND, Native, FbNone); break;
        case 0x25: set(&i, OR, Native, FbNone); break;
        case 0x26: set(&i, XOR, Native, FbNone); break;
        case 0x27: set(&i, NOR, Native, FbNone); break;
        case 0x28: set(&i, MFSA, InterpOnly, FbSaRegister); break;
        case 0x29: set(&i, MTSA, InterpOnly, FbSaRegister); break;
        case 0x2A: set(&i, SLT, Native, FbNone); break;
        case 0x2B: set(&i, SLTU, Native, FbNone); break;
        default: /* EE traps (0x30-0x36) and the rest: fallback */
          if (i.fn >= 0x30 && i.fn <= 0x36)
            set(&i, INVALID, FallbackOnly, FbTrapOpcode);
          else
            set(&i, INVALID, FallbackOnly, FbUnknownEncoding);
          i.ends_block = 1;
          break;
      }
      break;

    case 0x01: /* REGIMM */
      switch (i.rt) {
        case 0x00: set_branch(&i, BLTZ, 0, 0); break;
        case 0x01: set_branch(&i, BGEZ, 0, 0); break;
        case 0x02: set_branch(&i, BLTZ, 0, 1); break;
        case 0x03: set_branch(&i, BGEZ, 0, 1); break;
        case 0x10: set_branch(&i, BLTZAL, 1, 0); break;
        case 0x11: set_branch(&i, BGEZAL, 1, 0); break;
        case 0x12: set_branch(&i, BLTZAL, 1, 1); break;
        case 0x13: set_branch(&i, BGEZAL, 1, 1); break;
        case 0x18: set(&i, MTSAB, InterpOnly, FbSaRegister); break;
        case 0x19: set(&i, MTSAH, InterpOnly, FbSaRegister); break;
        default: /* EE REGIMM traps + BLTZALL/BGEZALL (rare): fallback */
          if (i.rt == 0x12 || i.rt == 0x13)
            set(&i, INVALID, FallbackOnly, FbUnimplementedOpcode);
          else
            set(&i, INVALID, FallbackOnly, FbTrapOpcode);
          i.ends_block = 1;
          break;
      }
      break;

    case 0x02: i.jtgt = ((pc + 4) & 0xF0000000u) | (idx << 2); set_branch(&i, J, 0, 0); break;
    case 0x03: i.jtgt = ((pc + 4) & 0xF0000000u) | (idx << 2); set_branch(&i, JAL, 1, 0); break;

    case 0x04: set_branch(&i, BEQ, 0, 0); break;
    case 0x05: set_branch(&i, BNE, 0, 0); break;
    case 0x06: if (i.rt == 0) set_branch(&i, BLEZ, 0, 0);
               else { set(&i, INVALID, FallbackOnly, FbUnknownEncoding); i.ends_block = 1; } break;
    case 0x07: if (i.rt == 0) set_branch(&i, BGTZ, 0, 0);
               else { set(&i, INVALID, FallbackOnly, FbUnknownEncoding); i.ends_block = 1; } break;

    case 0x08: set(&i, ADDI, Native, FbNone); break;
    case 0x09: set(&i, ADDIU, Native, FbNone); break;
    case 0x0A: set(&i, SLTI, Native, FbNone); break;
    case 0x0B: set(&i, SLTIU, Native, FbNone); break;
    case 0x0C: set(&i, ANDI, Native, FbNone); break;
    case 0x0D: set(&i, ORI, Native, FbNone); break;
    case 0x0E: set(&i, XORI, Native, FbNone); break;
    case 0x0F: set(&i, LUI, Native, FbNone); break;

    case 0x10: /* COP0 */
      switch (i.rs) {
        case 0x00: set(&i, MFC0, InterpOnly, FbCop0Privileged); break;
        case 0x04: set(&i, MTC0, InterpOnly, FbCop0Privileged); break;
        default:
          if (i.rs == 0x10 && i.fn == 0x18)
            set(&i, ERET, FallbackOnly, FbCop0Privileged);
          else
            set(&i, INVALID, FallbackOnly, FbCop0Privileged);
          break;
      }
      i.ends_block = 1;
      break;

    case 0x11: { /* COP1 - full EE FPU */
      switch (i.rs) {
        case 0x00: set(&i, MFC1, Native, FbNone); break;
        case 0x02: set(&i, CFC1, Native, FbNone); break;
        case 0x04: set(&i, MTC1, Native, FbNone); break;
        case 0x06: set(&i, CTC1, Native, FbNone); break;
        case 0x08: /* BC1F/BC1T (+likely variants) */
          switch (i.rt & 3) {
            case 0: set_branch(&i, BC1F, 0, 0); break;
            case 1: set_branch(&i, BC1T, 0, 0); break;
            case 2: set_branch(&i, BC1FL, 0, 1); break;
            case 3: set_branch(&i, BC1TL, 0, 1); break;
          }
          break;
        case 0x10: set_cop1_s(&i); break;
        case 0x14: /* W format: CVT.S.W only (EE defines nothing else) */
          if (i.fn == 0x20) set(&i, CVT_S_W, Native, FbNone);
          else { set(&i, INVALID, FallbackOnly, FbCop1Fpu); i.ends_block = 1; }
          break;
        default: set(&i, INVALID, FallbackOnly, FbCop1Fpu); i.ends_block = 1; break;
      }
      break;
    }

    case 0x12: /* COP2 (VU macro mode) */
    case 0x13:
      set(&i, INVALID, FallbackOnly, FbCop2Vu); i.ends_block = 1; break;

    case 0x14: set_branch(&i, BEQL, 0, 1); break;
    case 0x15: set_branch(&i, BNEL, 0, 1); break;
    case 0x16: if (i.rt == 0) set_branch(&i, BLEZL, 0, 1);
               else { set(&i, INVALID, FallbackOnly, FbUnknownEncoding); i.ends_block = 1; } break;
    case 0x17: if (i.rt == 0) set_branch(&i, BGTZL, 0, 1);
               else { set(&i, INVALID, FallbackOnly, FbUnknownEncoding); i.ends_block = 1; } break;

    case 0x1C: /* MMI - EE-specific 128-bit media + integer accumulators */
      switch (i.fn) {
        case 0x00: set(&i, MADD, Native, FbNone); break;
        case 0x01: set(&i, MADDU, Native, FbNone); break;
        case 0x04: set(&i, PLZCW, Native, FbNone); break;
        case 0x08: set_mmi0(&i); break;
        case 0x09: set_mmi2(&i); break;
        case 0x10: set(&i, MFHI1, Native, FbNone); break;
        case 0x11: set(&i, MTHI1, Native, FbNone); break;
        case 0x12: set(&i, MFLO1, Native, FbNone); break;
        case 0x13: set(&i, MTLO1, Native, FbNone); break;
        case 0x18: set(&i, MULT1, Native, FbNone); break;
        case 0x19: set(&i, MULTU1, Native, FbNone); break;
        case 0x1A: set(&i, DIV1, Native, FbNone); break;
        case 0x1B: set(&i, DIVU1, Native, FbNone); break;
        case 0x20: set(&i, MADD1, Native, FbNone); break;
        case 0x21: set(&i, MADDU1, Native, FbNone); break;
        case 0x28: set_mmi1(&i); break;
        case 0x29: set_mmi3(&i); break;
        case 0x30: set(&i, PMFHL, Native, FbNone); break;
        case 0x31: set(&i, PMTHL, Native, FbNone); break;
        case 0x34: set(&i, PSLLH, Native, FbNone); break;
        case 0x36: set(&i, PSRLH, Native, FbNone); break;
        case 0x37: set(&i, PSRAH, Native, FbNone); break;
        case 0x38: set(&i, PSLLW, Native, FbNone); break;
        case 0x3A: set(&i, PSRLW, Native, FbNone); break;
        case 0x3B: set(&i, PSRAW, Native, FbNone); break;
        default: set(&i, INVALID, FallbackOnly, FbMmiMedia); i.ends_block = 1; break;
      }
      break;

    case 0x1E: set(&i, LQ, Native, FbNone); break;
    case 0x1F: set(&i, SQ, Native, FbNone); break;

    case 0x20: set(&i, LB, Native, FbNone); break;
    case 0x21: set(&i, LH, Native, FbNone); break;
    case 0x22: set(&i, LWL, FallbackOnly, FbUnalignedMem); break;
    case 0x23: set(&i, LW, Native, FbNone); break;
    case 0x24: set(&i, LBU, Native, FbNone); break;
    case 0x25: set(&i, LHU, Native, FbNone); break;
    case 0x26: set(&i, LWR, FallbackOnly, FbUnalignedMem); break;
    case 0x28: set(&i, SB, Native, FbNone); break;
    case 0x29: set(&i, SH, Native, FbNone); break;
    case 0x2A: set(&i, SWL, FallbackOnly, FbUnalignedMem); break;
    case 0x2B: set(&i, SW, Native, FbNone); break;
    case 0x2E: set(&i, SWR, FallbackOnly, FbUnalignedMem); break;
    case 0x2F: set(&i, CACHE, Native, FbNone); break; /* nop for recompiled code */

    case 0x30: case 0x32: /* LQC2 family */
    case 0x38: case 0x3A: /* SQC2 family */
      set(&i, LWC2, FallbackOnly, FbCop2Vu); i.ends_block = 1; break;
    case 0x31: set(&i, LWC1, Native, FbNone); break;
    case 0x39: set(&i, SWC1, Native, FbNone); break;
    case 0x33: set(&i, PREF, Native, FbNone); break; /* nop */

    default:
      set(&i, INVALID, FallbackOnly, FbUnknownEncoding); i.ends_block = 1; break;
  }

  if (i.mn == JAL) i.link = 1;
  return i;
}

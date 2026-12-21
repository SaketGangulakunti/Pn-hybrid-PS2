/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The one and only EE decoder. Implemented subset -> Native;
 * COP1 single-precision subset -> InterpOnly; everything else carries a
 * precise fallback reason. */
#include "pnrt/pn_isa.h"

static void set(pn_inst* i, pn_mn m, pn_impl im, pn_fb fb) {
  i->mn = (int16_t)m; i->impl = (int8_t)im; i->fb = (int8_t)fb;
}

static void set_branch(pn_inst* i, pn_mn m, int link, int likely) {
  i->mn = (int16_t)m; i->impl = Native; i->branch = 1;
  i->link = (uint8_t)link; i->likely = (uint8_t)likely; i->ends_block = 1;
  i->fb = FbNone;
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
        case 0x2A: set(&i, SLT, Native, FbNone); break;
        case 0x2B: set(&i, SLTU, Native, FbNone); break;
        default: set(&i, INVALID, FallbackOnly, FbUnknownEncoding); i.ends_block = 1; break;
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
        default: set(&i, INVALID, FallbackOnly, FbUnknownEncoding); i.ends_block = 1; break;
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
        case 0x00: set(&i, MFC0, FallbackOnly, FbCop0Privileged); break;
        case 0x04: set(&i, MTC0, FallbackOnly, FbCop0Privileged); break;
        default:
          if (i.rs == 0x10 && i.fn == 0x18)
            set(&i, ERET, FallbackOnly, FbCop0Privileged);
          else
            set(&i, INVALID, FallbackOnly, FbCop0Privileged);
          break;
      }
      i.ends_block = 1;
      break;

    case 0x11: { /* COP1 */
      uint32_t fmt = i.rs;
      switch (fmt) {
        case 0x00: set(&i, MFC1, InterpOnly, FbCop1Fpu); break;
        case 0x04: set(&i, MTC1, InterpOnly, FbCop1Fpu); break;
        case 0x10:
          switch (i.fn) {
            case 0x00: set(&i, ADD_S, InterpOnly, FbCop1Fpu); break;
            case 0x01: set(&i, SUB_S, InterpOnly, FbCop1Fpu); break;
            case 0x02: set(&i, MUL_S, InterpOnly, FbCop1Fpu); break;
            case 0x03: set(&i, DIV_S, InterpOnly, FbCop1Fpu); break;
            default: set(&i, INVALID, FallbackOnly, FbCop1Fpu); i.ends_block = 1; break;
          }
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

    case 0x1C: /* SPECIAL2: EE MMI media ops */
      set(&i, INVALID, FallbackOnly, FbMmiMedia); i.ends_block = 1; break;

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
    case 0x31: set(&i, LWC1, InterpOnly, FbCop1Fpu); break;
    case 0x39: set(&i, SWC1, InterpOnly, FbCop1Fpu); break;
    case 0x33: set(&i, PREF, Native, FbNone); break; /* nop */

    default:
      set(&i, INVALID, FallbackOnly, FbUnknownEncoding); i.ends_block = 1; break;
  }

  if (i.mn == JAL) i.link = 1;
  return i;
}

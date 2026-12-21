/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Reference EE interpreter: the built-in fallback core of the hybrid system
 * and the correctness oracle for the ARM64 recompiler (the E2E test runs the
 * same program on both and requires identical results).
 *
 * Implements every impl==Native and impl==InterpOnly instruction (see
 * pn_decode.c). Anything else sets fallback_pending_reason and returns, so
 * the dispatcher can hand the block to a full open-source core (Play!
 * adapter) in production.
 *
 * MIPS III / R5900 semantics:
 *   - GPRs are 64-bit; ADDU/SUBU/AND/OR/... operate on full 64 bits
 *   - 32-bit shift/logical results (SLL/SRL/SRA/SRLV/...) sign-extend to 64
 *   - LUI result is sign-extended  (imm16 << 16)
 *   - LW sign-extends, LB/LH sign-extend, LBU/LHU zero-extend
 *   - memory is big-endian
 *   - ADD/ADDI overflow traps are not implemented (matches the documented
 *     behavior of EE games, which never rely on the trap)
 */
#include "pnrt/pnrt.h"
#include "pnrt/pn_isa.h"

static inline uint64_t sext32(uint64_t v) { return (uint64_t)(int64_t)(int32_t)v; }
static inline uint64_t sext16(uint64_t v) { return (uint64_t)(int64_t)(int16_t)v; }

static inline float f32_of(uint64_t raw) {
  uint32_t b = (uint32_t)raw;
  float f;
  __builtin_memcpy(&f, &b, 4);
  return f;
}
static inline uint64_t raw_of_f32(float f) {
  uint32_t b;
  __builtin_memcpy(&b, &f, 4);
  return b;
}

/* execute one non-branch instruction; returns 0 ok, 1 unsupported */
static int exec_alu(pn_ee_state* s, const pn_inst* i) {
  const uint64_t rs = s->gpr[i->rs];
  const uint64_t rt = s->gpr[i->rt];
  switch (i->mn) {
    case SLL:  s->gpr[i->rd] = sext32((uint32_t)rt << i->sa); break;
    case SRL:  s->gpr[i->rd] = sext32((uint32_t)rt >> i->sa); break;
    case SRA:  s->gpr[i->rd] = sext32((uint32_t)((int32_t)(uint32_t)rt >> i->sa)); break;
    case SLLV: s->gpr[i->rd] = sext32((uint32_t)rt << (rs & 31)); break;
    case SRLV: s->gpr[i->rd] = sext32((uint32_t)rt >> (rs & 31)); break;
    case SRAV: s->gpr[i->rd] = sext32((uint32_t)((int32_t)(uint32_t)rt >> (rs & 31))); break;
    case MOVZ: if (rt == 0) s->gpr[i->rd] = rs; break;
    case MOVN: if (rt != 0) s->gpr[i->rd] = rs; break;
    case MFHI: s->gpr[i->rd] = s->hi; break;
    case MTHI: s->hi = rs; break;
    case MFLO: s->gpr[i->rd] = s->lo; break;
    case MTLO: s->lo = rs; break;
    case ADD: case ADDU: s->gpr[i->rd] = rs + rt; break;
    case SUB: case SUBU: s->gpr[i->rd] = rs - rt; break;
    case AND: s->gpr[i->rd] = rs & rt; break;
    case OR:  s->gpr[i->rd] = rs | rt; break;
    case XOR: s->gpr[i->rd] = rs ^ rt; break;
    case NOR: s->gpr[i->rd] = ~(rs | rt); break;
    case SLT:  s->gpr[i->rd] = ((int64_t)rs < (int64_t)rt) ? 1 : 0; break;
    case SLTU: s->gpr[i->rd] = (rs < rt) ? 1 : 0; break;
    case MULT: {
      __int128 p = (__int128)(int64_t)rs * (__int128)(int64_t)rt;
      s->lo = (uint64_t)p; s->hi = (uint64_t)((unsigned __int128)p >> 64);
      break;
    }
    case MULTU: {
      unsigned __int128 p = (unsigned __int128)rs * (unsigned __int128)rt;
      s->lo = (uint64_t)p; s->hi = (uint64_t)(p >> 64);
      break;
    }
    case DIV: {
      int64_t a = (int64_t)rs, b = (int64_t)rt;
      if (b == 0) { s->lo = 0; s->hi = (uint64_t)a; }  /* UNPREDICTABLE on hw */
      else { s->lo = (uint64_t)(a / b); s->hi = (uint64_t)(a % b); }
      break;
    }
    case DIVU: {
      uint64_t a = rs, b = rt;
      if (b == 0) { s->lo = 0; s->hi = a; }
      else { s->lo = a / b; s->hi = a % b; }
      break;
    }
    case ADDI: case ADDIU:
      s->gpr[i->rt] = rs + sext16(i->imm); break;
    case SLTI:  s->gpr[i->rt] = ((int64_t)rs < (int64_t)sext16(i->imm)) ? 1 : 0; break;
    case SLTIU: s->gpr[i->rt] = (rs < (uint64_t)sext16(i->imm)) ? 1 : 0; break;
    case ANDI: s->gpr[i->rt] = rs & (uint64_t)i->imm; break;
    case ORI:  s->gpr[i->rt] = rs | (uint64_t)i->imm; break;
    case XORI: s->gpr[i->rt] = rs ^ (uint64_t)i->imm; break;
    case LUI:  s->gpr[i->rt] = sext32((uint32_t)i->imm << 16); break;
    case LB:  s->gpr[i->rt] = (uint64_t)(int64_t)(int8_t)pnrt_mem_slow_read(s, (uint32_t)(rs + sext16(i->imm)), 1); break;
    case LBU: s->gpr[i->rt] = pnrt_mem_slow_read(s, (uint32_t)(rs + sext16(i->imm)), 1); break;
    case LH:  s->gpr[i->rt] = (uint64_t)(int64_t)(int16_t)pnrt_mem_slow_read(s, (uint32_t)(rs + sext16(i->imm)), 2); break;
    case LHU: s->gpr[i->rt] = pnrt_mem_slow_read(s, (uint32_t)(rs + sext16(i->imm)), 2); break;
    case LW:  s->gpr[i->rt] = (uint64_t)(int64_t)(int32_t)pnrt_mem_slow_read(s, (uint32_t)(rs + sext16(i->imm)), 4); break;
    case SB: pnrt_mem_slow_write(s, (uint32_t)(rs + sext16(i->imm)), 1, rt & 0xFF); break;
    case SH: pnrt_mem_slow_write(s, (uint32_t)(rs + sext16(i->imm)), 2, rt & 0xFFFF); break;
    case SW: pnrt_mem_slow_write(s, (uint32_t)(rs + sext16(i->imm)), 4, rt & 0xFFFFFFFFu); break;
    case LQ: {
      uint32_t va = (uint32_t)(rs + sext16(i->imm)) & ~15u;
      uint32_t r = (uint32_t)i->rt & ~1u;
      s->gpr[r]     = pnrt_mem_slow_read(s, va, 8);
      s->gpr[r + 1] = pnrt_mem_slow_read(s, va + 8, 8);
      break;
    }
    case SQ: {
      uint32_t va = (uint32_t)(rs + sext16(i->imm)) & ~15u;
      uint32_t r = (uint32_t)i->rt & ~1u;
      pnrt_mem_slow_write(s, va, 8, s->gpr[r]);
      pnrt_mem_slow_write(s, va + 8, 8, s->gpr[r + 1]);
      break;
    }
    case SYNC: case CACHE: case PREF: break; /* nops for the interpreter */
    case LWC1: s->fpr[i->rt] = (s->fpr[i->rt] & ~0xFFFFFFFFull) |
                 pnrt_mem_slow_read(s, (uint32_t)(rs + sext16(i->imm)), 4);
               break;
    case SWC1: pnrt_mem_slow_write(s, (uint32_t)(rs + sext16(i->imm)), 4,
                                   s->fpr[i->rt] & 0xFFFFFFFFull); break;
    case MFC1: s->gpr[i->rt] = s->fpr[i->rd] & 0xFFFFFFFFull; break;
    case MTC1: s->fpr[i->rd] = s->gpr[i->rt] & 0xFFFFFFFFull; break;
    case ADD_S: s->fpr[i->rd] = raw_of_f32(f32_of(s->fpr[i->sa]) + f32_of(s->fpr[i->rt])); break;
    case SUB_S: s->fpr[i->rd] = raw_of_f32(f32_of(s->fpr[i->sa]) - f32_of(s->fpr[i->rt])); break;
    case MUL_S: s->fpr[i->rd] = raw_of_f32(f32_of(s->fpr[i->sa]) * f32_of(s->fpr[i->rt])); break;
    case DIV_S: s->fpr[i->rd] = raw_of_f32(f32_of(s->fpr[i->sa]) / f32_of(s->fpr[i->rt])); break;
    case SYSCALL: case BREAK:
      s->exit_code = PNRT_EXIT_SYSCALL;
      return 0;  /* terminal for the interpreter; HLE kernel hook point */
    default:
      return 1;
  }
  s->gpr[0] = 0;  /* $zero is hardwired: discard any write */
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
      case BEQ: taken = (s->gpr[i.rs] == s->gpr[i.rt]); break;
      case BNE: taken = (s->gpr[i.rs] != s->gpr[i.rt]); break;
      case BLEZ: taken = ((int64_t)s->gpr[i.rs] <= 0); break;
      case BGTZ: taken = ((int64_t)s->gpr[i.rs] > 0); break;
      case BLTZ: taken = ((int64_t)s->gpr[i.rs] < 0); break;
      case BGEZ: taken = ((int64_t)s->gpr[i.rs] >= 0); break;
      case BLTZAL: taken = ((int64_t)s->gpr[i.rs] < 0); link = 31; break;
      case BGEZAL: taken = ((int64_t)s->gpr[i.rs] >= 0); link = 31; break;
      case BEQL: taken = (s->gpr[i.rs] == s->gpr[i.rt]); break;
      case BNEL: taken = (s->gpr[i.rs] != s->gpr[i.rt]); break;
      case BLEZL: taken = ((int64_t)s->gpr[i.rs] <= 0); break;
      case BGTZL: taken = ((int64_t)s->gpr[i.rs] > 0); break;
      default:
        if (exec_alu(s, &i) != 0) {
          s->next_pc = pc;
          s->fallback_pending_reason = (uint32_t)(uint8_t)i.fb;
          return done ? 0 : 1;
        }
        break;
    }
    s->cycles++; done++;

    if (link) s->gpr[link] = pc + 8;  /* link written before the delay slot */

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
        pc = (uint32_t)s->gpr[i.rs];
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

// SPDX-License-Identifier: GPL-3.0-or-later
#include "pn/arm64.hpp"

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <stdexcept>

#include "pn/state.hpp"

namespace pn {

namespace {

// ------------------------------------------------------------- asm text ----
struct Asm {
  std::string o;
  size_t lines = 0;
  bool comments = true;

  void ins(const char* fmt, ...) __attribute__((format(printf, 2, 3)));
  void raw(const char* fmt, ...) __attribute__((format(printf, 2, 3)));
  void label(const std::string& l) { o += l + ":\n"; lines++; }
};

void Asm::raw(const char* fmt, ...) {
  char buf[512];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof buf, fmt, ap);
  va_end(ap);
  o += buf;
  o += '\n';
  lines++;
}

void Asm::ins(const char* fmt, ...) {
  char buf[512];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof buf, fmt, ap);
  va_end(ap);
  o += "    ";
  o += buf;
  o += '\n';
  lines++;
}

// register naming -----------------------------------------------------------
constexpr int ZR = 31;  // sentinel: print as zr
// we print via small helpers (simpler than std::string churn on hot paths)
std::string xn(int r) { return r == ZR ? std::string("xzr") : "x" + std::to_string(r); }
std::string wn(int r) { return r == ZR ? std::string("wzr") : "w" + std::to_string(r); }

// scratch pool: x0-x7, x10-x17 (x9 reserved for conditions, x8 for addresses)
constexpr int kScratchPool[] = {0, 1, 2, 3, 4, 5, 6, 7, 10, 11, 12, 13, 14, 15, 16, 17};
constexpr int kScratchN = 16;
constexpr int X9 = 9, X8 = 8;
// cached-register base: x19..x27 (9 slots)
constexpr int kCacheBase = 19;
constexpr int kCacheSlots = 9;
constexpr int kSpScratchOff = 88;  // spare slot in the 96-byte frame

size_t off_gpr(int r) { return size_t(r) * 8; }

}  // namespace

class Emitter {
 public:
  Emitter(const PnAnalysis& A, const EmitOptions& opt) : A_(A), opt_(opt) {
    asm_.comments = opt.comments;
    off_ram_ = offsetof(PnEeState, ram);
    off_hi_ = offsetof(PnEeState, hi);
    off_lo_ = offsetof(PnEeState, lo);
    off_pc_ = offsetof(PnEeState, pc);
    off_next_pc_ = offsetof(PnEeState, next_pc);
    off_cycles_ = offsetof(PnEeState, cycles);
  }

  EmitResult run() {
    // image extent = union of all loaded segments (masked into RAM space)
    {
      uint32_t lo = 0xFFFFFFFFu, hi = 0;
      for (auto& seg : A_.bin->segments) {
        uint32_t a = seg.va & 0x1FFFFFFu;
        uint32_t b = (seg.va + seg.memsz) & 0x1FFFFFFu;
        if (a < lo) lo = a;
        if (b > hi) hi = b;
      }
      if (lo == 0xFFFFFFFFu) { lo = A_.bin->exec_start & 0x1FFFFFFu; hi = A_.bin->exec_end & 0x1FFFFFFu; }
      image_va_ = lo;
      image_size_ = hi > lo ? (hi - lo) : 0;
    }
    header();
    for (auto& [pc, blk] : A_.blocks) {
      if (blk.kind == BlockKind::Native) {
        emit_native_block(blk);
        res_.blocks_native++;
      } else {
        res_.blocks_fallback++;
      }
    }
    emit_table();
    res_.asm_text = asm_.o;
    res_.asm_lines = asm_.lines;
    return res_;
  }

 private:
  const PnAnalysis& A_;
  EmitOptions opt_;
  Asm asm_;
  EmitResult res_;
  size_t off_ram_, off_hi_, off_lo_, off_pc_, off_next_pc_, off_cycles_;
  int cache_[32];         // mips reg -> arm64 reg or -1
  int ncache_ = 0;
  int scratch_used_ = 0;
  int label_id_ = 0;
  size_t image_size_ = 0;
  uint32_t image_va_ = 0;
  std::vector<const Inst*> code_;  // current block

  // ------------------------------------------------------------- text ----
  std::string li(int id, const char* suffix) {
    return ".L" + std::to_string(label_id_) + "_" + suffix + std::to_string(id);
  }

  // ------------------------------------------------------- scratch regs ----
  int alloc() {
    if (scratch_used_ >= kScratchN)
      throw std::runtime_error("scratch pool exhausted in emitter");
    return kScratchPool[scratch_used_++];
  }
  void reset_scratch() { scratch_used_ = 0; }

  // source operand: cached reg, or load from state
  int src(int mips_reg) {
    if (mips_reg == 0) return ZR;
    if (cache_[mips_reg] >= 0) return cache_[mips_reg];
    int a = alloc();
    asm_.ins("ldr %s, [x28, #%zu]", xn(a).c_str(), off_gpr(mips_reg));
    return a;
  }
  // read without mark-extend (returns x-reg)
  int src_fresh(int mips_reg) { return src(mips_reg); }

  // write result back to the MIPS register
  void commit(int mips_reg, int arm_reg) {
    if (mips_reg == 0) return;
    if (cache_[mips_reg] >= 0) {
      if (cache_[mips_reg] != arm_reg)
        asm_.ins("mov %s, %s", xn(cache_[mips_reg]).c_str(), xn(arm_reg).c_str());
    } else {
      asm_.ins("str %s, [x28, #%zu]", xn(arm_reg).c_str(), off_gpr(mips_reg));
    }
  }

  // materialize a constant (<= 32 bits here) into a fresh scratch reg
  int konst32(uint32_t v) {
    int a = alloc();
    asm_.ins("movz %s, #%u", wn(a).c_str(), v & 0xFFFF);
    if ((v >> 16) & 0xFFFF)
      asm_.ins("movk %s, #%u, lsl #16", wn(a).c_str(), (v >> 16) & 0xFFFF);
    return a;
  }
  // sign-extended imm16 materialization
  int konst_s16(uint16_t imm) {
    int a = alloc();
    if (imm & 0x8000)
      asm_.ins("movn %s, #%u", xn(a).c_str(), (~imm) & 0xFFFF);
    else
      asm_.ins("movz %s, #%u", xn(a).c_str(), imm);
    return a;
  }

  // compute base+imm into x8 (address register)
  void addr_of(int mips_base, int64_t imm) {
    int base = src(mips_base);
    if (base == ZR) {
      // GNU as rejects "add x8, xzr, #imm" - use the MOV alias directly
      if (imm >= -65535 && imm <= 65535) {
        asm_.ins("mov x8, #%lld", (long long)imm);
      } else {
        int c = konst_s16((uint16_t)(int16_t)imm);
        asm_.ins("add x8, xzr, %s", xn(c).c_str());
      }
      return;
    }
    if (imm >= -2048 && imm <= 2047) {
      asm_.ins("add x8, %s, #%lld", xn(base).c_str(), (long long)imm);
    } else {
      int c = konst_s16((uint16_t)(int16_t)imm);
      asm_.ins("add x8, %s, %s", xn(base).c_str(), xn(c).c_str());
    }
  }

  // fast-path: x8 -> host address of the RAM word (uses x10..x12)
  void ram_hostify(const char* fast_label) {
    asm_.ins("lsr x10, x8, #29");
    asm_.ins("cmp x10, #1");
    asm_.ins("b.eq %s", fast_label);
    asm_.ins("movz w10, #0x0200, lsl #16");
    asm_.ins("cmp x8, x10");
    asm_.ins("b.lo %s", fast_label);
  }

  bool is_mem_op(int mn) {
    switch (mn) {
      case Mn::LB: case Mn::LBU: case Mn::LH: case Mn::LHU: case Mn::LW:
      case Mn::SB: case Mn::SH: case Mn::SW: case Mn::LQ: case Mn::SQ:
        return true;
      default:
        return false;
    }
  }

  // ------------------------------------------------------------ blocks ----
  void header() {
    asm_.raw("/* generated by pn-hybrid v%s - DO NOT EDIT */", kVersion);
    asm_.raw("/* target: ARM64 (armv8-a). blocks honor the pnrt_state ABI v%u */",
             (unsigned)kStateAbi);
    asm_.raw(".arch armv8-a");
    asm_.raw(".text");
    asm_.o += "\n";
    asm_.lines++;
  }

  void emit_native_block(const PnBlock& blk) {
      select_cache(blk);
    reset_scratch();
    std::string name = "pn_blk_" + hex8(blk.start);
    asm_.o += "\n";
    asm_.lines++;
    if (opt_.comments)
      asm_.raw("/* block 0x%08x native, %zu instructions */", blk.start,
               blk.code.size());
    asm_.raw(".balign 4");
    asm_.raw(".global %s", name.c_str());
    asm_.raw(".type %s, %%function", name.c_str());
    asm_.label(name);

    // prologue: frame = 96 bytes (x19..x30)
    asm_.ins("stp x19, x20, [sp, #-96]!");
    asm_.ins("stp x21, x22, [sp, #16]");
    asm_.ins("stp x23, x24, [sp, #32]");
    asm_.ins("stp x25, x26, [sp, #48]");
    asm_.ins("stp x27, x28, [sp, #64]");
    asm_.ins("str x30, [sp, #80]");
    asm_.ins("mov x28, x0");
    // s->pc = block start
    {
      int c = konst32(blk.start);
      asm_.ins("str %s, [x28, #%zu]", wn(c).c_str(), off_pc_);
    }
    // load cached GPRs
    for (int i = 0; i < 32; i++)
      if (cache_[i] >= 0)
        asm_.ins("ldr %s, [x28, #%zu]", xn(cache_[i]).c_str(), off_gpr(i));

    // body
    size_t n = blk.code.size();
    for (size_t i = 0; i < n; i++) {
      const Inst& inst = blk.code[i];
      reset_scratch();
      if (opt_.comments)
        asm_.raw("    /* %08x: %08x */", inst.pc, inst.raw);
      bool last_branch = inst.branch;
      bool has_delay = last_branch && (i + 1 < n);
      emit_inst(inst);
      if (last_branch) {
        const Inst* delay = has_delay ? &blk.code[i + 1] : nullptr;
        emit_branch_tail(inst, delay);
        emit_epilogue(blk);
        finish_block(name, blk);
        return;
      }
    }
    // fell off the end (boundary cut): next = last+4
    {
      uint32_t fall = blk.code.back().pc + 4;
      int c = konst32(fall);
      asm_.ins("str %s, [x28, #%zu]", wn(c).c_str(), off_next_pc_);
    }
    emit_epilogue(blk);
    finish_block(name, blk);
  }

  void finish_block(const std::string& name, const PnBlock& blk) {
    (void)blk;
    asm_.raw(".size %s, .-%s", name.c_str(), name.c_str());
  }

  void select_cache(const PnBlock& blk) {
    memset(cache_, -1, sizeof cache_);
    ncache_ = 0;
    int use[32] = {0};
    for (auto& i : blk.code) {
      auto touch = [&](int r) { if (r > 0) use[r]++; };
      switch (i.mn) {
        // 3-reg ALU
        case Mn::SLL: case Mn::SRL: case Mn::SRA:
        case Mn::MOVZ: case Mn::MOVN:
        case Mn::ADD: case Mn::ADDU: case Mn::SUB: case Mn::SUBU:
        case Mn::AND: case Mn::OR: case Mn::XOR: case Mn::NOR:
        case Mn::SLT: case Mn::SLTU:
          touch(i.rs); touch(i.rt); touch(i.rd);
          break;
        case Mn::SLLV: case Mn::SRLV: case Mn::SRAV:
        case Mn::MULT: case Mn::MULTU: case Mn::DIV: case Mn::DIVU:
          touch(i.rs); touch(i.rt);
          break;
        case Mn::MFHI: case Mn::MFLO: touch(i.rd); break;
        case Mn::MTHI: case Mn::MTLO: touch(i.rs); break;
        case Mn::ADDI: case Mn::ADDIU: case Mn::SLTI: case Mn::SLTIU:
        case Mn::ANDI: case Mn::ORI: case Mn::XORI: case Mn::LUI:
          touch(i.rs); touch(i.rt);
          break;
        case Mn::JALR: touch(i.rs); if (i.rd) touch(i.rd); break;
        case Mn::JR: touch(i.rs); break;
        default:
          if (is_mem_op(i.mn)) { touch(i.rs); touch(i.rt); }
          else touch(i.rs);
          break;
      }
    }
    // pick top kCacheSlots by (use desc, reg asc)
    std::vector<int> order;
    for (int r = 1; r < 32; r++) order.push_back(r);
    std::stable_sort(order.begin(), order.end(),
                     [&](int a, int b) { return use[a] > use[b]; });
    for (int k = 0; k < kCacheSlots && k < (int)order.size(); k++) {
      if (use[order[k]] == 0) break;
      cache_[order[k]] = kCacheBase + k;
      ncache_++;
    }
  }

  void emit_epilogue(const PnBlock& blk) {
    reset_scratch();
    for (int i = 0; i < 32; i++)
      if (cache_[i] >= 0)
        asm_.ins("str %s, [x28, #%zu]", xn(cache_[i]).c_str(), off_gpr(i));
    // cycles += block length
    asm_.ins("ldr x10, [x28, #%zu]", off_cycles_);
    asm_.ins("add x10, x10, #%zu", blk.code.size());
    asm_.ins("str x10, [x28, #%zu]", off_cycles_);
    asm_.ins("ldr x30, [sp, #80]");
    asm_.ins("ldp x27, x28, [sp, #64]");
    asm_.ins("ldp x25, x26, [sp, #48]");
    asm_.ins("ldp x23, x24, [sp, #32]");
    asm_.ins("ldp x21, x22, [sp, #16]");
    asm_.ins("ldp x19, x20, [sp], #96");
    asm_.ins("ret");
  }

  // ------------------------------------------------------- instructions ----
  void emit_inst(const Inst& i) {
    switch (i.mn) {
      case Mn::SYNC: case Mn::CACHE: case Mn::PREF:
        break;  // architectural nops for recompiled code

      case Mn::SLL: {
        int s = src(i.rt);
        int d = alloc();
        asm_.ins("lsl %s, %s, #%u", wn(d).c_str(), wn(s).c_str(), i.sa);
        asm_.ins("sxtw %s, %s", xn(d).c_str(), wn(d).c_str());
        commit(i.rd, d);
        break;
      }
      case Mn::SRL: {
        int s = src(i.rt);
        int d = alloc();
        asm_.ins("lsr %s, %s, #%u", wn(d).c_str(), wn(s).c_str(), i.sa);
        asm_.ins("sxtw %s, %s", xn(d).c_str(), wn(d).c_str());
        commit(i.rd, d);
        break;
      }
      case Mn::SRA: {
        int s = src(i.rt);
        int d = alloc();
        asm_.ins("asr %s, %s, #%u", wn(d).c_str(), wn(s).c_str(), i.sa);
        asm_.ins("sxtw %s, %s", xn(d).c_str(), wn(d).c_str());
        commit(i.rd, d);
        break;
      }
      case Mn::SLLV: {
        int s0 = src(i.rs);
        int s1 = src(i.rt);
        int t = alloc();
        asm_.ins("and %s, %s, #31", xn(t).c_str(), xn(s0).c_str());
        int d = alloc();
        asm_.ins("lsl %s, %s, %s", wn(d).c_str(), wn(s1).c_str(), wn(t).c_str());
        asm_.ins("sxtw %s, %s", xn(d).c_str(), wn(d).c_str());
        commit(i.rd, d);
        break;
      }
      case Mn::SRLV: {
        int s0 = src(i.rs);
        int s1 = src(i.rt);
        int t = alloc();
        asm_.ins("and %s, %s, #31", xn(t).c_str(), xn(s0).c_str());
        int d = alloc();
        asm_.ins("lsr %s, %s, %s", wn(d).c_str(), wn(s1).c_str(), wn(t).c_str());
        asm_.ins("sxtw %s, %s", xn(d).c_str(), wn(d).c_str());
        commit(i.rd, d);
        break;
      }
      case Mn::SRAV: {
        int s0 = src(i.rs);
        int s1 = src(i.rt);
        int t = alloc();
        asm_.ins("and %s, %s, #31", xn(t).c_str(), xn(s0).c_str());
        int d = alloc();
        asm_.ins("asr %s, %s, %s", wn(d).c_str(), wn(s1).c_str(), wn(t).c_str());
        asm_.ins("sxtw %s, %s", xn(d).c_str(), wn(d).c_str());
        commit(i.rd, d);
        break;
      }
      case Mn::MOVZ: {
        int cnd = src(i.rt);
        int s = src(i.rs);
        asm_.ins("cmp %s, xzr", xn(cnd).c_str());
        if (cache_[i.rd] >= 0) {
          asm_.ins("csel %s, %s, %s, eq", xn(cache_[i.rd]).c_str(),
                   xn(s).c_str(), xn(cache_[i.rd]).c_str());
        } else {
          int old = alloc();
          asm_.ins("ldr %s, [x28, #%zu]", xn(old).c_str(), off_gpr(i.rd));
          asm_.ins("csel %s, %s, %s, eq", xn(old).c_str(), xn(s).c_str(),
                   xn(old).c_str());
          commit(i.rd, old);
        }
        break;
      }
      case Mn::MOVN: {
        int cnd = src(i.rt);
        int s = src(i.rs);
        asm_.ins("cmp %s, xzr", xn(cnd).c_str());
        if (cache_[i.rd] >= 0) {
          asm_.ins("csel %s, %s, %s, ne", xn(cache_[i.rd]).c_str(),
                   xn(s).c_str(), xn(cache_[i.rd]).c_str());
        } else {
          int old = alloc();
          asm_.ins("ldr %s, [x28, #%zu]", xn(old).c_str(), off_gpr(i.rd));
          asm_.ins("csel %s, %s, %s, ne", xn(old).c_str(), xn(s).c_str(),
                   xn(old).c_str());
          commit(i.rd, old);
        }
        break;
      }
      case Mn::MFHI: { int d = alloc(); asm_.ins("ldr %s, [x28, #%zu]", xn(d).c_str(), off_hi_); commit(i.rd, d); break; }
      case Mn::MFLO: { int d = alloc(); asm_.ins("ldr %s, [x28, #%zu]", xn(d).c_str(), off_lo_); commit(i.rd, d); break; }
      case Mn::MTHI: { int s = src(i.rs); asm_.ins("str %s, [x28, #%zu]", xn(s).c_str(), off_hi_); break; }
      case Mn::MTLO: { int s = src(i.rs); asm_.ins("str %s, [x28, #%zu]", xn(s).c_str(), off_lo_); break; }

      case Mn::ADD: case Mn::ADDU: {
        int a = src(i.rs), b = src(i.rt), d = alloc();
        asm_.ins("add %s, %s, %s", xn(d).c_str(), xn(a).c_str(), xn(b).c_str());
        commit(i.rd, d);
        break;
      }
      case Mn::SUB: case Mn::SUBU: {
        int a = src(i.rs), b = src(i.rt), d = alloc();
        asm_.ins("sub %s, %s, %s", xn(d).c_str(), xn(a).c_str(), xn(b).c_str());
        commit(i.rd, d);
        break;
      }
      case Mn::AND: { alu3(i, "and"); break; }
      case Mn::OR:  { alu3(i, "orr"); break; }
      case Mn::XOR: { alu3(i, "eor"); break; }
      case Mn::NOR: {
        int a = src(i.rs), b = src(i.rt), t = alloc(), d2 = alloc();
        asm_.ins("orr %s, %s, %s", xn(t).c_str(), xn(a).c_str(), xn(b).c_str());
        asm_.ins("orn %s, xzr, %s", xn(d2).c_str(), xn(t).c_str());
        commit(i.rd, d2);
        break;
      }
      case Mn::SLT: {
        int a = src(i.rs), b = src(i.rt), d = alloc();
        asm_.ins("cmp %s, %s", xn(a).c_str(), xn(b).c_str());
        asm_.ins("cset %s, lt", xn(d).c_str());
        commit(i.rd, d);
        break;
      }
      case Mn::SLTU: {
        int a = src(i.rs), b = src(i.rt), d = alloc();
        asm_.ins("cmp %s, %s", xn(a).c_str(), xn(b).c_str());
        asm_.ins("cset %s, lo", xn(d).c_str());
        commit(i.rd, d);
        break;
      }
      case Mn::MULT: {
        int a = src(i.rs), b = src(i.rt), h = alloc(), l = alloc();
        asm_.ins("smulh %s, %s, %s", xn(h).c_str(), xn(a).c_str(), xn(b).c_str());
        asm_.ins("mul %s, %s, %s", xn(l).c_str(), xn(a).c_str(), xn(b).c_str());
        asm_.ins("str %s, [x28, #%zu]", xn(h).c_str(), off_hi_);
        asm_.ins("str %s, [x28, #%zu]", xn(l).c_str(), off_lo_);
        break;
      }
      case Mn::MULTU: {
        int a = src(i.rs), b = src(i.rt), h = alloc(), l = alloc();
        asm_.ins("umulh %s, %s, %s", xn(h).c_str(), xn(a).c_str(), xn(b).c_str());
        asm_.ins("mul %s, %s, %s", xn(l).c_str(), xn(a).c_str(), xn(b).c_str());
        asm_.ins("str %s, [x28, #%zu]", xn(h).c_str(), off_hi_);
        asm_.ins("str %s, [x28, #%zu]", xn(l).c_str(), off_lo_);
        break;
      }
      case Mn::DIV: {
        int a = src(i.rs), b = src(i.rt), q = alloc(), r = alloc();
        asm_.ins("sdiv %s, %s, %s", xn(q).c_str(), xn(a).c_str(), xn(b).c_str());
        asm_.ins("msub %s, %s, %s, %s", xn(r).c_str(), xn(q).c_str(),
                 xn(b).c_str(), xn(a).c_str());
        asm_.ins("str %s, [x28, #%zu]", xn(q).c_str(), off_lo_);
        asm_.ins("str %s, [x28, #%zu]", xn(r).c_str(), off_hi_);
        break;
      }
      case Mn::DIVU: {
        int a = src(i.rs), b = src(i.rt), q = alloc(), r = alloc();
        asm_.ins("udiv %s, %s, %s", xn(q).c_str(), xn(a).c_str(), xn(b).c_str());
        asm_.ins("msub %s, %s, %s, %s", xn(r).c_str(), xn(q).c_str(),
                 xn(b).c_str(), xn(a).c_str());
        asm_.ins("str %s, [x28, #%zu]", xn(q).c_str(), off_lo_);
        asm_.ins("str %s, [x28, #%zu]", xn(r).c_str(), off_hi_);
        break;
      }

      case Mn::ADDI: case Mn::ADDIU: {
        int16_t imm = (int16_t)i.imm;
        if (i.rs == 0) {
          // rs = $zero: the result is simply the sign-extended immediate.
          // (GNU as rejects "add xd, xzr, #imm", so build it directly.)
          int d = konst_s16((uint16_t)imm);
          commit(i.rt, d);
          break;
        }
        int a = src(i.rs);
        int d = alloc();
        if (imm >= -2048 && imm <= 2047) {
          asm_.ins("add %s, %s, #%d", xn(d).c_str(), xn(a).c_str(), imm);
        } else {
          int c = konst_s16((uint16_t)imm);
          asm_.ins("add %s, %s, %s", xn(d).c_str(), xn(a).c_str(), xn(c).c_str());
        }
        commit(i.rt, d);
        break;
      }
      case Mn::SLTI: {
        int a = src(i.rs), c = konst_s16(i.imm), d = alloc();
        asm_.ins("cmp %s, %s", xn(a).c_str(), xn(c).c_str());
        asm_.ins("cset %s, lt", xn(d).c_str());
        commit(i.rt, d);
        break;
      }
      case Mn::SLTIU: {
        int a = src(i.rs), c = konst_s16(i.imm), d = alloc();
        asm_.ins("cmp %s, %s", xn(a).c_str(), xn(c).c_str());
        asm_.ins("cset %s, lo", xn(d).c_str());
        commit(i.rt, d);
        break;
      }
      case Mn::ANDI: { imm16_logic(i, "and"); break; }
      case Mn::ORI:  { imm16_logic(i, "orr"); break; }
      case Mn::XORI: { imm16_logic(i, "eor"); break; }
      case Mn::LUI: {
        int d = alloc();
        asm_.ins("movz %s, #%u, lsl #16", wn(d).c_str(), i.imm);
        asm_.ins("sxtw %s, %s", xn(d).c_str(), wn(d).c_str());
        commit(i.rt, d);
        break;
      }

      case Mn::LB: case Mn::LBU: case Mn::LH: case Mn::LHU: case Mn::LW: {
        emit_load(i);
        break;
      }
      case Mn::SB: case Mn::SH: case Mn::SW: {
        emit_store(i);
        break;
      }
      case Mn::LQ: emit_lq(i); break;
      case Mn::SQ: emit_sq(i); break;

      case Mn::JR: case Mn::JALR: case Mn::J: case Mn::JAL:
      case Mn::BEQ: case Mn::BNE: case Mn::BLEZ: case Mn::BGTZ:
      case Mn::BLTZ: case Mn::BGEZ: case Mn::BLTZAL: case Mn::BGEZAL:
      case Mn::BEQL: case Mn::BNEL: case Mn::BLEZL: case Mn::BGTZL:
        // handled by emit_branch_tail (condition here, delay after)
        emit_branch_cond(i);
        break;

      default:
        throw std::runtime_error(std::string("emitter: unexpected mnemonic ") +
                                 std::to_string((int)i.mn));
    }
  }

  void alu3(const Inst& i, const char* op) {
    int a = src(i.rs), b = src(i.rt), d = alloc();
    asm_.ins("%s %s, %s, %s", op, xn(d).c_str(), xn(a).c_str(), xn(b).c_str());
    commit(i.rd, d);
  }
  void imm16_logic(const Inst& i, const char* op) {
    int a = src(i.rs);
    int c = alloc();
    asm_.ins("movz %s, #%u", xn(c).c_str(), i.imm);
    int d = alloc();
    asm_.ins("%s %s, %s, %s", op, xn(d).c_str(), xn(a).c_str(), xn(c).c_str());
    commit(i.rt, d);
  }

  // --------------------------------------------------------- branches ----
  const char* cond_of(const Inst& i) {
    switch (i.mn) {
      case Mn::BEQ: case Mn::BEQL: return "eq";
      case Mn::BNE: case Mn::BNEL: return "ne";
      case Mn::BLEZ: case Mn::BLEZL: return "le";
      case Mn::BGTZ: case Mn::BGTZL: return "gt";
      case Mn::BLTZ: case Mn::BLTZAL: return "lt";
      case Mn::BGEZ: case Mn::BGEZAL: return "ge";
      default: return nullptr;
    }
  }

  void emit_branch_cond(const Inst& i) {
    // 1) evaluate the condition first so it observes the ORIGINAL registers
    const char* cc = cond_of(i);
    if (cc) {
      if (i.mn == Mn::BEQ || i.mn == Mn::BEQL || i.mn == Mn::BNE ||
          i.mn == Mn::BNEL) {
        int a = src(i.rs), b = src(i.rt);
        asm_.ins("cmp %s, %s", xn(a).c_str(), xn(b).c_str());
      } else {
        int a = src(i.rs);
        asm_.ins("cmp %s, xzr", xn(a).c_str());
      }
      asm_.ins("cset w9, %s", cc);
    }
    // 2) JR/JALR capture the target BEFORE the link write (target uses the
    //    original rs) and before the delay slot (which may clobber rs)
    if (i.mn == Mn::JR || i.mn == Mn::JALR) {
      int a = src(i.rs);
      asm_.ins("mov w9, %s", wn(a).c_str());
    }
    // 3) link is written unconditionally for JAL/JALR/BLTZAL/BGEZAL
    //    (BLTZAL/BGEZAL write $31 even when the branch is not taken)
    if (i.link) write_link31(i);
  }

  void write_link31(const Inst& i) {
    int link = (i.mn == Mn::JALR) ? (i.rd ? i.rd : 31) : 31;
    if (link == 0) return;
    uint32_t v = i.pc + 8;
    if (cache_[link] >= 0) {
      asm_.ins("movz %s, #%u", wn(cache_[link]).c_str(), v & 0xFFFF);
      if ((v >> 16) & 0xFFFF)
        asm_.ins("movk %s, #%u, lsl #16", wn(cache_[link]).c_str(),
                 (v >> 16) & 0xFFFF);
    } else {
      int c = konst32(v);
      asm_.ins("str %s, [x28, #%zu]", wn(c).c_str(), off_gpr(link));
    }
  }

  void store_next_pc(uint32_t target) {
    // target < 2^32; reuse x9 as the value temp
    asm_.ins("movz w9, #%u", target & 0xFFFF);
    if ((target >> 16) & 0xFFFF)
      asm_.ins("movk w9, #%u, lsl #16", (target >> 16) & 0xFFFF);
    asm_.ins("str w9, [x28, #%zu]", off_next_pc_);
  }

  void emit_branch_tail(const Inst& i, const Inst* delay) {
    int id = ++label_id_;
    std::string lf_end = li(id, "end");

    // w9 liveness across the delay slot:
    //  - normal conditionals: consumed AFTER the delay slot (cbnz)
    //  - JR/JALR: captured target consumed AFTER the delay slot
    //  - branch-likely: consumed BEFORE the delay slot (cbz) -> no save
    //  - J/JAL: not used
    bool w9_live_across_delay =
        (i.mn != Mn::J && i.mn != Mn::JAL && !i.likely);
    bool delay_calls_helpers = delay && is_mem_op(delay->mn);
    if (w9_live_across_delay && delay_calls_helpers)
      asm_.ins("str w9, [sp, #%d]", kSpScratchOff);

    switch (i.mn) {
      case Mn::J: case Mn::JAL:
        if (delay) emit_delay(*delay);
        store_next_pc(i.jtgt);
        break;
      case Mn::JR: case Mn::JALR:
        if (delay) emit_delay(*delay);
        if (delay_calls_helpers)
          asm_.ins("ldr w9, [sp, #%d]", kSpScratchOff);
        asm_.ins("str w9, [x28, #%zu]", off_next_pc_);
        break;
      default: {  // conditional
        if (i.likely) {
          // not taken -> the delay slot is nullified (skipped entirely)
          std::string lf_nt = li(id, "nt");
          asm_.ins("cbz w9, %s", lf_nt.c_str());
          if (delay) emit_delay(*delay);
          store_next_pc(branch_target(i));
          asm_.ins("b %s", lf_end.c_str());
          asm_.label(lf_nt);
          store_next_pc(branch_fallthrough(i));
        } else {
          std::string lf_taken = li(id, "taken");
          std::string lf_nt = li(id, "nt");
          if (delay) emit_delay(*delay);
          if (delay_calls_helpers)
            asm_.ins("ldr w9, [sp, #%d]", kSpScratchOff);
          asm_.ins("cbnz w9, %s", lf_taken.c_str());
          store_next_pc(branch_fallthrough(i));
          asm_.ins("b %s", lf_end.c_str());
          asm_.label(lf_taken);
          store_next_pc(branch_target(i));
        }
        break;
      }
    }
    asm_.label(lf_end);
  }

  void emit_delay(const Inst& d) {
    reset_scratch();
    if (opt_.comments && d.raw)
      asm_.raw("    /* %08x: %08x (delay) */", d.pc, d.raw);
    emit_inst(d);
  }

  // ----------------------------------------------------------- memory ----
  // loads: after emit the destination GPR holds the properly extended value
  void emit_load(const Inst& i) {
    int size = (i.mn == Mn::LB || i.mn == Mn::LBU) ? 1 :
               (i.mn == Mn::LH || i.mn == Mn::LHU) ? 2 : 4;
    addr_of(i.rs, (int16_t)i.imm);
    int id = ++label_id_;
    std::string lf = li(id, "fast");
    std::string ld = li(id, "done");
    ram_hostify(lf.c_str());
    int d = alloc();  // single destination temp across both paths
    // slow path: helper (returns big-endian value in x0)
    asm_.ins("mov x0, x28");
    asm_.ins("mov w1, w8");
    asm_.ins("mov w2, #%d", size);
    asm_.ins("bl pnrt_mem_slow_read");
    switch (i.mn) {
      case Mn::LB:  asm_.ins("sxtb %s, w0", xn(d).c_str()); break;
      case Mn::LBU: asm_.ins("uxtb %s, w0", wn(d).c_str()); break;
      case Mn::LH:  asm_.ins("sxth %s, w0", xn(d).c_str()); break;
      case Mn::LHU: asm_.ins("uxth %s, w0", wn(d).c_str()); break;
      case Mn::LW:  asm_.ins("sxtw %s, w0", xn(d).c_str()); break;
      default: break;
    }
    asm_.ins("b %s", ld.c_str());
    asm_.label(lf);
    // fast path: translate to host RAM address (BE swap inline)
    asm_.ins("ldr x11, [x28, #%zu]", off_ram_);
    asm_.ins("and x8, x8, #0x01ffffff");
    asm_.ins("add x8, x11, x8");
    switch (i.mn) {
      case Mn::LB:  asm_.ins("ldrsb %s, [x8]", xn(d).c_str()); break;
      case Mn::LBU: asm_.ins("ldrb %s, [x8]", wn(d).c_str()); break;
      case Mn::LH:  asm_.ins("ldrh %s, [x8]", wn(d).c_str());
                    asm_.ins("rev16 %s, %s", wn(d).c_str(), wn(d).c_str());
                    asm_.ins("sxth %s, %s", xn(d).c_str(), wn(d).c_str()); break;
      case Mn::LHU: asm_.ins("ldrh %s, [x8]", wn(d).c_str());
                    asm_.ins("rev16 %s, %s", wn(d).c_str(), wn(d).c_str()); break;
      case Mn::LW:  asm_.ins("ldr %s, [x8]", wn(d).c_str());
                    asm_.ins("rev %s, %s", wn(d).c_str(), wn(d).c_str());
                    asm_.ins("sxtw %s, %s", xn(d).c_str(), wn(d).c_str()); break;
      default: break;
    }
    asm_.label(ld);
    commit(i.rt, d);
  }

  int last_scratch() { return kScratchPool[scratch_used_ - 1]; }

  void emit_store(const Inst& i) {
    int size = (i.mn == Mn::SB) ? 1 : (i.mn == Mn::SH) ? 2 : 4;
    addr_of(i.rs, (int16_t)i.imm);
    int id = ++label_id_;
    std::string lf = li(id, "fast");
    std::string ld = li(id, "done");
    ram_hostify(lf.c_str());
    // slow path (value temp is copied to x3 before x0 is repurposed)
    {
      int v = src(i.rt);
      asm_.ins("mov x3, %s", xn(v).c_str());
      asm_.ins("mov x0, x28");
      asm_.ins("mov w1, w8");
      asm_.ins("mov w2, #%d", size);
      asm_.ins("bl pnrt_mem_slow_write");
      asm_.ins("b %s", ld.c_str());
    }
    asm_.label(lf);
    asm_.ins("ldr x11, [x28, #%zu]", off_ram_);
    asm_.ins("and x8, x8, #0x01ffffff");
    asm_.ins("add x8, x11, x8");
    {
      int v = src(i.rt);
      int d = alloc();
      switch (i.mn) {
        case Mn::SB: asm_.ins("strb %s, [x8]", wn(v).c_str()); break;
        case Mn::SH: asm_.ins("rev16 %s, %s", wn(d).c_str(), wn(v).c_str());
                     asm_.ins("strh %s, [x8]", wn(d).c_str()); break;
        case Mn::SW: asm_.ins("rev %s, %s", wn(d).c_str(), wn(v).c_str());
                     asm_.ins("str %s, [x8]", wn(d).c_str()); break;
        default: break;
      }
    }
    asm_.label(ld);
  }

  void emit_lq(const Inst& i) {
    addr_of(i.rs, (int16_t)i.imm);
    int id = ++label_id_;
    std::string lf = li(id, "fast");
    std::string ld = li(id, "done");
    ram_hostify(lf.c_str());
    // slow path: two 64-bit helper reads
    {
      asm_.ins("mov x0, x28");
      asm_.ins("mov w1, w8");
      asm_.ins("mov w2, #8");
      asm_.ins("bl pnrt_mem_slow_read");
      asm_.ins("str x0, [x28, #%zu]", off_gpr(i.rt & ~1));
      addr_of(i.rs, (int16_t)i.imm + 8);
      asm_.ins("mov x0, x28");
      asm_.ins("mov w1, w8");
      asm_.ins("mov w2, #8");
      asm_.ins("bl pnrt_mem_slow_read");
      asm_.ins("str x0, [x28, #%zu]", off_gpr((i.rt & ~1) + 1));
      // reload into cache if the low register is cached
      if (cache_[i.rt & ~1] >= 0)
        asm_.ins("ldr %s, [x28, #%zu]", xn(cache_[i.rt & ~1]).c_str(),
                 off_gpr(i.rt & ~1));
      if (cache_[(i.rt & ~1) + 1] >= 0)
        asm_.ins("ldr %s, [x28, #%zu]", xn(cache_[(i.rt & ~1) + 1]).c_str(),
                 off_gpr((i.rt & ~1) + 1));
      asm_.ins("b %s", ld.c_str());
    }
    asm_.label(lf);
    asm_.ins("ldr x11, [x28, #%zu]", off_ram_);
    asm_.ins("and x8, x8, #0x01ffffff");
    asm_.ins("add x8, x11, x8");
    {
      int d0 = alloc(), d1 = alloc();
      asm_.ins("ldp %s, %s, [x8]", xn(d0).c_str(), xn(d1).c_str());
      asm_.ins("rev %s, %s", xn(d0).c_str(), xn(d0).c_str());
      asm_.ins("rev %s, %s", xn(d1).c_str(), xn(d1).c_str());
      commit(i.rt & ~1, d0);
      commit((i.rt & ~1) + 1, d1);
    }
    asm_.label(ld);
  }

  void emit_sq(const Inst& i) {
    addr_of(i.rs, (int16_t)i.imm);
    int id = ++label_id_;
    std::string lf = li(id, "fast");
    std::string ld = li(id, "done");
    ram_hostify(lf.c_str());
    // slow path: two 64-bit helper writes
    {
      int v0 = src(i.rt & ~1);
      asm_.ins("mov x3, %s", xn(v0).c_str());
      asm_.ins("mov x0, x28");
      asm_.ins("mov w1, w8");
      asm_.ins("mov w2, #8");
      asm_.ins("bl pnrt_mem_slow_write");
      addr_of(i.rs, (int16_t)i.imm + 8);
      int v1 = src((i.rt & ~1) + 1);
      asm_.ins("mov x3, %s", xn(v1).c_str());
      asm_.ins("mov x0, x28");
      asm_.ins("mov w1, w8");
      asm_.ins("mov w2, #8");
      asm_.ins("bl pnrt_mem_slow_write");
      asm_.ins("b %s", ld.c_str());
    }
    asm_.label(lf);
    asm_.ins("ldr x11, [x28, #%zu]", off_ram_);
    asm_.ins("and x8, x8, #0x01ffffff");
    asm_.ins("add x8, x11, x8");
    {
      int s0 = src(i.rt & ~1), s1 = src((i.rt & ~1) + 1);
      int d0 = alloc(), d1 = alloc();
      asm_.ins("rev %s, %s", xn(d0).c_str(), xn(s0).c_str());
      asm_.ins("rev %s, %s", xn(d1).c_str(), xn(s1).c_str());
      asm_.ins("stp %s, %s, [x8]", xn(d0).c_str(), xn(d1).c_str());
    }
    asm_.label(ld);
  }

  // ------------------------------------------------------------ table ----
  static std::string hex8(uint32_t v) {
    char b[16];
    snprintf(b, sizeof b, "%08x", v);
    return b;
  }

  void emit_table() {
    asm_.o += "\n";
    asm_.lines++;
    asm_.raw(".section pn_blocks, \"a\"");
    asm_.raw(".balign 8");
    asm_.raw(".global pn_block_table");
    asm_.raw(".type pn_block_table, %%object");
    asm_.label("pn_block_table");
    for (auto& [pc, blk] : A_.blocks) {
      uint64_t flags = (blk.kind == BlockKind::Fallback ? 1ull : 0ull) |
                       ((uint64_t)(uint8_t)blk.reason << 8);
      if (blk.kind == BlockKind::Native)
        asm_.raw("    .quad 0x%08x, pn_blk_%s, 0x%llx", pc, hex8(pc).c_str(),
                 (unsigned long long)flags);
      else
        asm_.raw("    .quad 0x%08x, 0, 0x%llx /* %s */", pc,
                 (unsigned long long)flags, fb_name(blk.reason));
    }
    asm_.raw("    /* sentinel */");
    asm_.raw("    .quad 0xffffffffffffffff, 0, 0");
    size_t n = A_.blocks.size();
    asm_.raw(".size pn_block_table, %zu", (n + 1) * 24);
    asm_.raw(".global pn_block_count");
    asm_.label("pn_block_count");
    asm_.raw("    .quad %zu", n);
    // entry pc (used by the native-exec driver / JNI launcher)
    asm_.raw(".global pn_entry");
    asm_.label("pn_entry");
    asm_.raw("    .quad 0x%08x", A_.bin->entry);
    // embedded initial RAM image (built by the pipeline as pn_image.bin)
    asm_.raw(".section pnimage, \"a\"");
    asm_.raw(".balign 8");
    asm_.raw(".global pn_image_va");
    asm_.label("pn_image_va");
    asm_.raw("    .quad 0x%08x", image_va_);
    asm_.raw(".global pn_image_size");
    asm_.label("pn_image_size");
    asm_.raw("    .quad %zu", image_size_);
    asm_.raw(".global pn_image");
    asm_.label("pn_image");
    asm_.raw("    .incbin \"pn_image.bin\"");
    asm_.raw(".text");
  }
};

EmitResult emit_arm64(const PnAnalysis& A, const EmitOptions& opt) {
  Emitter e(A, opt);
  return e.run();
}

}  // namespace pn

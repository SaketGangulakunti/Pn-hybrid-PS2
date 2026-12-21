// SPDX-License-Identifier: GPL-3.0-or-later
#include "pn/analysis.hpp"

#include <algorithm>

namespace pn {

uint32_t read_word(const PnLoadedBinary& bin, uint32_t va) {
  uint32_t off = va & kRamMask;
  if (off + 4 > bin.ram.size()) return 0;
  return be32(bin.ram.data() + off);
}

PnAnalysis analyze_binary(const PnLoadedBinary& bin, PnProfile profile) {
  PnAnalysis A;
  A.bin = &bin;
  A.profile = profile;

  // ---- pass 1: linear decode of the executable range -----------------------
  std::map<uint32_t, Inst> decoded;
  std::set<uint32_t> boundaries;
  boundaries.insert(bin.entry & kRamMask);

  const uint32_t start = bin.exec_start & kRamMask;
  const uint32_t end = bin.exec_end & kRamMask;
  for (uint32_t pc = start; pc + 4 <= end; pc += 4) {
    Inst i = decode_inst(pc, read_word(bin, pc));
    decoded[pc] = i;
    if (i.impl == Impl::FallbackOnly && i.fb == (int8_t)Fb::FbUnknownEncoding)
      A.unknown_opcodes[i.raw]++;

    if (i.branch) {
      boundaries.insert(branch_fallthrough(i));          // pc+8
      if (i.mn == Mn::JR || i.mn == Mn::JALR) {
        // indirect: no static taken-target; dispatcher handles at runtime
      } else {
        uint32_t t = branch_target(i) & kRamMask;
        if (t >= start && t + 4 <= end) boundaries.insert(t);
      }
    }
    // instructions that end decoding early (unknown encodings etc.) force a
    // boundary after themselves
    if (i.ends_block && !i.branch) boundaries.insert(pc + 4);
  }

  // ---- pass 2: cut basic blocks at boundaries ------------------------------
  auto it = decoded.begin();
  while (it != decoded.end()) {
    PnBlock blk;
    blk.start = it->first;
    bool last_was_branch = false;
    for (; it != decoded.end(); ++it) {
      uint32_t pc = it->first;
      bool is_start = (pc == blk.start);
      // a branch's delay slot is always glued to its block
      if (!is_start && last_was_branch) {
        blk.code.push_back(it->second);
        ++it;  // consume delay slot
        break;
      }
      if (!is_start && boundaries.count(pc)) break;
      if (!is_start && blk.code.size() >= kMaxBlockInstrs) break;
      blk.code.push_back(it->second);
      last_was_branch = it->second.branch;
      if (it->second.branch) {
        ++it;  // consume the delay slot as part of this block
        if (it != decoded.end()) {
          blk.code.push_back(it->second);
          if (it->second.branch)
            blk.reason = Fb::FbRiskBranchInDelay;  // branch inside delay slot
        }
        if (it != decoded.end()) ++it;
        break;
      }
      if (it->second.ends_block) { ++it; break; }
    }
    if (blk.code.empty()) { if (it != decoded.end()) ++it; continue; }

    // ---- classify the block ----------------------------------------------
    bool native = true;
    Fb reason = Fb::FbNone;
    uint32_t reason_pc = 0;
    for (auto& i : blk.code) {
      if (i.impl != Impl::Native) {
        // InterpOnly (COP1 subset) and FallbackOnly (VU/MMI/COP0/...) both
        // demote the block: the static recompiler emits Native ops only.
        native = false;
        reason = (Fb)i.fb;
        reason_pc = i.pc;
        break;
      }
      if (i.mn == Mn::JR || i.mn == Mn::JALR) blk.n_indirect++;
      switch (i.mn) {
        case Mn::SW: case Mn::SQ: case Mn::SB: case Mn::SH: case Mn::SWC1:
          blk.writes_mem = true;
          break;
        default: break;
      }
    }
    if (native && blk.reason == Fb::FbRiskBranchInDelay) {
      native = false;
      reason = Fb::FbRiskBranchInDelay;
      reason_pc = blk.code.size() > 1 ? blk.code[1].pc : blk.start;
    }
    // profile-controlled heuristics
    if (native && profile == PnProfile::Compat) {
      if (blk.writes_mem && bin.smc_possible) {
        native = false;
        reason = Fb::FbRiskCodeStore;
      } else if (blk.n_indirect >= 3) {
        native = false;
        reason = Fb::FbRiskIndirectHeavy;
      }
    }
    blk.kind = native ? BlockKind::Native : BlockKind::Fallback;
    blk.reason = reason;
    blk.reason_pc = reason_pc;

    // successors
    const Inst* last = &blk.code.back();
    if (last->branch) {
      // last-but-one is the actual branch when the final instr is the delay slot
      const Inst* br = last;
      if (blk.code.size() >= 2 && (blk.code.end() - 2)->branch)
        br = &*(blk.code.end() - 2);
      if (br->mn == Mn::JR || br->mn == Mn::JALR) {
        blk.succ_indirect = true;
      } else {
        blk.succ_taken = branch_target(*br) & kRamMask;
      }
      blk.succ_fall = branch_fallthrough(*br) & kRamMask;
      blk.last_branch = br;
    } else {
      blk.succ_fall = last->pc + 4;
    }

    // ---- stats ------------------------------------------------------------
    A.instr_total += blk.code.size();
    if (blk.kind == BlockKind::Native) {
      A.blocks_native++;
      A.instr_native += blk.code.size();
    } else {
      A.blocks_fallback++;
      A.fallback_reasons[blk.reason]++;
    }
    A.blocks[blk.start] = std::move(blk);
  }

  Log::get().info(
      "analysis: %zu blocks (%zu native / %zu fallback), %zu instructions, "
      "%.1f%% native instructions, exec range %u..%u",
      A.total_blocks(), A.blocks_native, A.blocks_fallback, A.instr_total,
      100.0 * A.native_instr_ratio(), start, end);
  return A;
}

}  // namespace pn

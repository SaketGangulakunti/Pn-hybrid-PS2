// SPDX-License-Identifier: GPL-3.0-or-later
// Static analysis: linear decode of the executable range, basic-block
// discovery (delay-slot aware), control-flow reconstruction, and the
// per-block native/fallback safety classification.
#pragma once

#include <map>
#include <set>
#include <vector>

#include "pn/binary.hpp"
#include "pn/mips.hpp"

namespace pn {

constexpr size_t kMaxBlockInstrs = 64;  // block size cap (dispatch granularity)

enum class BlockKind : uint8_t {
  Native,       // emitted as ARM64
  Fallback,     // executed by the fallback core at runtime
};

struct PnBlock {
  uint32_t start = 0;
  std::vector<Inst> code;
  BlockKind kind = BlockKind::Native;
  Fb reason = Fb::FbNone;        // first reason when kind == Fallback
  uint32_t reason_pc = 0;      // pc of the offending instruction
  uint32_t n_indirect = 0;     // JR/JALR count
  bool writes_mem = false;
  // control-flow successors (discovered statically)
  uint32_t succ_taken = 0;     // 0 = none/indirect
  uint32_t succ_fall = 0;
  bool succ_indirect = false;
  const Inst* last_branch = nullptr;  // points into `code`
};

struct PnAnalysis {
  const PnLoadedBinary* bin = nullptr;
  PnProfile profile = PnProfile::Research;
  std::map<uint32_t, PnBlock> blocks;  // key: block start VA
  size_t instr_total = 0;
  size_t instr_native = 0;      // instructions inside native blocks
  size_t blocks_native = 0;
  size_t blocks_fallback = 0;
  std::map<Fb, size_t> fallback_reasons;  // first-reason histogram (blocks)
  std::map<uint32_t /*raw*/, size_t> unknown_opcodes;  // for the report
  size_t total_blocks() const { return blocks.size(); }
  double native_block_ratio() const {
    return total_blocks() ? double(blocks_native) / double(total_blocks()) : 0.0;
  }
  double native_instr_ratio() const {
    return instr_total ? double(instr_native) / double(instr_total) : 0.0;
  }
};

// Analyze a loaded binary. Deterministic: same input -> same output.
PnAnalysis analyze_binary(const PnLoadedBinary& bin, PnProfile profile);

// Read one big-endian word from the loaded RAM image.
uint32_t read_word(const PnLoadedBinary& bin, uint32_t va);

}  // namespace pn

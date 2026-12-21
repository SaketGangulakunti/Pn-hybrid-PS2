// SPDX-License-Identifier: GPL-3.0-or-later
// MIPS III (EE) -> ARM64 static translation.
//
// Calling convention of emitted blocks (AArch64 PCS compliant):
//   - block entry: x0 = pn_ee_state*; x28 becomes the state pointer
//   - x19..x27: block-local cache of the 9 hottest EE GPRs (loaded in the
//     prologue, written back in the epilogue)
//   - x0..x7, x10..x17: per-instruction scratch
//   - x8: computed memory address; x9: branch-condition / captured target
//   - x30 is saved on the stack because runtime helpers are C calls
//
// Delay-slot elimination: the condition is folded into w9 *before* the delay
// slot executes (flags would not survive the delay slot), the delay-slot
// instruction is emitted in place, then the branch resolves through w9.
// Branch-likely variants skip (nullify) the delay slot when not taken.
//
// w9 is preserved across delay slots that may call runtime helpers (loads/
// stores take the slow path through pnrt_mem_slow_read/write) by saving it
// to the spare stack slot.
#pragma once

#include <string>

#include "pn/analysis.hpp"

namespace pn {

struct EmitOptions {
  bool comments = true;  // annotate emitted asm with the source MIPS
};

struct EmitResult {
  std::string asm_text;
  size_t blocks_native = 0;
  size_t blocks_fallback = 0;
  size_t asm_lines = 0;
};

EmitResult emit_arm64(const PnAnalysis& A, const EmitOptions& opt = EmitOptions());

}  // namespace pn

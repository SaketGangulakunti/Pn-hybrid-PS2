// SPDX-License-Identifier: GPL-3.0-or-later
// C++ view over the shared C ISA layer (pnrt/pn_isa.h).
// There is exactly one decoder in the whole system; both the host recompiler
// and the target-side runtime use it.
#pragma once

extern "C" {
#include "pnrt/pn_isa.h"
}

namespace pn {

using Mn = pn_mn;
using Impl = pn_impl;
using Fb = pn_fb;
using Inst = pn_inst;

inline Inst decode_inst(uint32_t pc, uint32_t raw) {
  return pn_decode(pc, raw);
}
inline uint32_t branch_target(const Inst& i) { return pn_branch_target(&i); }
inline uint32_t branch_fallthrough(const Inst& i) {
  return pn_branch_fallthrough(&i);
}
inline bool instr_supported_native(const Inst& i) {
  return pn_supported_native(&i) != 0;
}
inline bool instr_supported_interp(const Inst& i) {
  return pn_supported_interp(&i) != 0;
}

const char* fb_name(Fb r);

}  // namespace pn

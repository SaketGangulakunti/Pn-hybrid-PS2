// SPDX-License-Identifier: GPL-3.0-or-later
#include "pn/mips.hpp"

namespace pn {

const char* fb_name(Fb r) {
  switch (r) {
    case FbNone:               return "none";
    case FbUnimplementedOpcode: return "unimplemented-opcode";
    case FbCop0Privileged:     return "cop0-privileged";
    case FbCop1Fpu:            return "cop1-fpu";
    case FbCop2Vu:             return "cop2-vu";
    case FbMmiMedia:           return "mmi-media";
    case FbUnalignedMem:       return "unaligned-mem";
    case FbTrapOpcode:         return "trap-opcode";
    case FbUnknownEncoding:    return "unknown-encoding";
    case FbRiskBranchInDelay:  return "risk-branch-in-delay";
    case FbRiskCodeStore:      return "risk-code-store";
    case FbRiskIndirectHeavy:  return "risk-indirect-heavy";
  }
  return "?";
}

}  // namespace pn

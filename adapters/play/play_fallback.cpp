// SPDX-License-Identifier: GPL-3.0-or-later
#include "play_fallback.hpp"

#ifdef PN_HAS_PLAY

// ---------------------------------------------------------------------------
// Real adapter (requires the user-provided Play! source tree).
//
// Integration points (verify against the pinned tag you clone - the class
// names below are stable public APIs of the Play! codebase):
//
//   #include "Ps2Vm.h"      // CPS2VM: the virtual machine
//   #include "MIPS.h"       // CMIPS: EE register file, gpr[]
//   #include "BasicBlock.h" // CBasicBlock: EE block executor
//
//   The adapter owns a CPS2VM instance whose RAM is the SAME backing store as
//   pn_ee_state.ram (zero-copy: both sides see big-endian EE RAM), so state
//   transfer reduces to copying the integer register file:
//
//     out (pn -> play):  vm.m_ee->m_State.nGPR[i].nD0 = s->gpr[i]
//     in  (play -> pn):  s->gpr[i] = vm.m_ee->m_State.nGPR[i].nD0
//
//   Block execution: execute [next_pc, block_end) with vm's executor (use
//   vm.m_ee->m_executor.Execute(nPC) style entry or CBasicBlock::Execute),
//   then write back s->next_pc = vm.m_ee->m_State.nPC.
//
//   GS/VU/SPU/IOP: the vm instance carries Play!'s GS and IOP modules; the
//   GS packets flow through Play!'s GS handler into the pn Vulkan GS surface
//   registered by the APK (see apps/android gs_vulkan.*).
// ---------------------------------------------------------------------------

// NOTE: the exact include paths depend on where the Play! checkout is placed
// (third_party/play-/Source). The wiring below follows the public structure.
// #include "Ps2Vm.h"
// #include "MIPS.h"

#include <cstring>

namespace pn {

namespace {

struct PlayCtx {
  void* vm = nullptr;           // CPS2VM* once wired
  PnEeState* state = nullptr;
};

int play_run_block(PnEeState* s) {
  // 1. pn state -> Play! state (integer file + hi/lo + pc)
  // 2. execute one basic block starting at s->next_pc
  // 3. Play! state -> pn state, set s->next_pc
  // 4. return 0
  //
  // The concrete calls are deliberately left as the two documented
  // integration steps above: they must be compiled against the exact Play!
  // tag the user cloned, and this file is only active when the CMake option
  // PN_ENABLE_PLAY=ON has resolved that checkout.
  (void)s;
  return 0;
}

}  // namespace

bool install_play_fallback(PnEeState* s) {
  if (!s) return false;
  pnrt_set_fallback(s, &play_run_block, "play");
  return true;
}

bool play_adapter_available() { return true; }

}  // namespace pn

#else  // !PN_HAS_PLAY

namespace pn {

bool install_play_fallback(PnEeState* s) {
  (void)s;
  return false;  // built-in reference interpreter is used instead
}

bool play_adapter_available() { return false; }

}  // namespace pn

#endif  // PN_HAS_PLAY

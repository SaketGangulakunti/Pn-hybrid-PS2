// SPDX-License-Identifier: GPL-3.0-or-later
// Play! fallback adapter.
//
// Production fallback path: the whole-program contexts we do not recompile
// (COP2/VU macro mode, MMI media ops, COP0 privileged flows, unrecognized
// encodings, timing-sensitive code) execute on Play! (GPL-3.0):
//   https://github.com/jpd002/Play-
//
// The user sources the Play! source tree themselves (scripts/fetch-cores.sh
// clones a pinned tag); nothing from Play! is distributed with this repo.
// This adapter implements the pn_fallback_core contract by delegating block
// execution to Play!'s EE executor and translating state in both directions
// through the single shared seam (pn_ee_state).
//
// Build: this file compiles ONLY when -DPN_HAS_PLAY and the Play! include
// paths are provided (see docs/ADAPTERS.md and apps/android CMake options).
// Without Play! present, the built-in reference interpreter
// (pnrt_interp_fallback) is used instead - which is what the E2E tests prove
// bit-identical for the interpreter-supported subset.
#pragma once

#include "pn/state.hpp"

namespace pn {

// Installs the Play! adapter as the fallback core of a state.
// Returns false when Play! was not compiled in.
bool install_play_fallback(PnEeState* s);

// True when the adapter is available in this build.
bool play_adapter_available();

}  // namespace pn

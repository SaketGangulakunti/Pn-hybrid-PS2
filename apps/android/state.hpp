// SPDX-License-Identifier: GPL-3.0-or-later
// EE runtime state - C++ alias over the shared C ABI (pnrt/pnrt.h).
#pragma once

extern "C" {
#include "pnrt/pnrt.h"
}

namespace pn {

using PnEeState = pn_ee_state;
constexpr uint32_t kStateAbi = PNRT_STATE_ABI;

// Memory model constants shared with the C layer.
constexpr uint32_t kRamSize = PNRT_RAM_SIZE;
constexpr uint32_t kScratchSize = PNRT_SCRATCH_SIZE;
constexpr uint32_t kRamMask = PNRT_RAM_MASK;
constexpr uint32_t PN_VA_MAILBOX = PNRT_VA_MAILBOX;
constexpr uint32_t PN_VA_HALT = PNRT_VA_HALT;

constexpr uint32_t PN_EXIT_OK = PNRT_EXIT_OK;
constexpr uint32_t PN_EXIT_MAXCYCLES = PNRT_EXIT_MAXCYCLES;
constexpr uint32_t PN_EXIT_BADMEM = PNRT_EXIT_BADMEM;
constexpr uint32_t PN_EXIT_SYSCALL = PNRT_EXIT_SYSCALL;
constexpr uint32_t PN_EXIT_FALLBACK_ERR = PNRT_EXIT_FALLBACK_ERR;
constexpr uint32_t PN_EXIT_NO_DISPATCH = PNRT_EXIT_NO_DISPATCH;
constexpr uint32_t PN_EXIT_USER = PNRT_EXIT_USER;

}  // namespace pn

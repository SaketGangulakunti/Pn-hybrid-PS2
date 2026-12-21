// SPDX-License-Identifier: GPL-3.0-or-later
// pn-hybrid: Hybrid PS2 EE static recompiler + fallback emulation system.
// Common project-wide types.
#pragma once

#include <cstdint>
#include <cstdarg>
#include <cstdio>
#include <string>
#include <vector>

#include "pn/state.hpp"  // shared runtime ABI + memory model constants

namespace pn {

constexpr const char* kVersion = "1.1.0";
constexpr const char* kProjectName = "pn-hybrid";

enum class PnFormat : uint8_t { Unknown, Elf, Iso, Bin };

enum class PnProfile : uint8_t {
  Research,    // aggressive static coverage, fallback only when forced
  Compat,     // conservative: fall back early on any risk signal
  MaxNative,   // experimental: maximal native coverage
};

inline const char* profile_name(PnProfile p) {
  switch (p) {
    case PnProfile::Research:  return "research";
    case PnProfile::Compat:    return "compat";
    case PnProfile::MaxNative: return "max-native";
  }
  return "?";
}

// Minimal logger (thread-hostile by design: single-threaded pipeline).
struct Log {
  bool verbose = false;
  static Log& get() { static Log l; return l; }
  void info(const char* fmt, ...) const;
  void warn(const char* fmt, ...) const;
  void error(const char* fmt, ...) const;
  void v(const char* fmt, ...) const;  // verbose-only
};

// Simple size formatting for reports.
std::string human_size(uint64_t bytes);

// Hex helpers used across loaders/emitters.
inline uint32_t be32(const uint8_t* p) {
  return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) |
         (uint32_t(p[2]) << 8) | uint32_t(p[3]);
}
inline uint16_t be16(const uint8_t* p) {
  return uint16_t((p[0] << 8) | p[1]);
}

std::string sha256_hex(const uint8_t* data, size_t len);

}  // namespace pn

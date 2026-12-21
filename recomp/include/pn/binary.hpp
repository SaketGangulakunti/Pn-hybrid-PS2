// SPDX-License-Identifier: GPL-3.0-or-later
// PS2 binary input loaders: ELF (EE), disc images (plain ISO9660, gzipped
// ISO, raw 2352-sector BIN/CUE/IMG/MDF dumps, NRG-with-header) and raw BIN
// memory images. All content handled here is user-provided; nothing is
// bundled or produced.
#pragma once

#include <memory>

#include "pn/pn.hpp"

extern "C" {
#include "pnrt/pn_disc.h"
}

namespace pn {

struct PnSegment {
  uint32_t va = 0;
  uint32_t memsz = 0;
  bool exec = false;
  bool write = false;
};

struct PnLoadOptions {
  // raw BIN memory images: load VA and entry (0 = same as base)
  uint32_t bin_base = 0x00100000;
  uint32_t bin_entry = 0;
};

struct PnDiscInfo {
  std::string layout;      // "iso2048", "raw2352", "nrg", "nrg-150k"
  bool gz = false;         // the input file was gzip-compressed
  uint64_t units = 0;      // logical 2048-byte sectors of the filesystem
  uint32_t skip = 0;       // bytes before the ISO start (NRG header)
  std::string volume_id;   // ISO9660 primary volume identifier
};

struct PnLoadedBinary {
  PnFormat format = PnFormat::Unknown;
  std::string path;        // original user path
  std::string name;        // basename
  std::string sha256;      // of the original file bytes (compat DB key)
  std::vector<uint8_t> file;  // original bytes (read-only, analysis only)
  std::vector<uint8_t> ram;   // 32 MB EE RAM image with segments placed
  uint32_t entry = 0;
  std::vector<PnSegment> segments;
  uint32_t exec_start = 0, exec_end = 0;  // executable range heuristic
  bool smc_possible = false;  // a writable segment overlaps an executable one
  std::string iso_boot_file;  // for ISO input: file named by SYSTEM.CNF BOOT2
  PnDiscInfo disc;            // for ISO input: physical layout metadata
  // Normalized plain-2048 image for layouts that are not byte-identical
  // to the filesystem (raw 2352 sectors, gzip). Empty when the original
  // bytes can be sliced directly (see write_disc_2048).
  std::vector<uint8_t> disc_plain;
};

// Throws std::runtime_error with a human message on any failure.
PnLoadedBinary load_binary(const std::string& path,
                          const PnLoadOptions& opts = PnLoadOptions());

// ELF loading from a memory buffer (shared by ELF files and ISO-extracted ELFs).
void load_elf_image(PnLoadedBinary& out, const uint8_t* data, size_t len);

// ---- disc inspection (pnrecomp "iso" commands) ---------------------------
struct PnOpenedDisc {
  pn_disc d = {};         // the live reader (references `bytes`)
  std::vector<uint8_t> bytes;  // backing store (gunzipped if needed)
  std::string path;
  std::string layout;
  bool gz = false;
  uint64_t units = 0;     // logical 2048 sectors
  uint32_t skip = 0;
  // internal sector-source state (ctx of d.read; must stay valid while d is used)
  const uint8_t* src_base = 0;
  uint64_t src_len = 0;
  uint32_t src_unit = 2048;
};

// sector reader over PnOpenedDisc (implementation detail, exported so the
// pn_disc handle can be used after open_disc returns)
int pn_disc_host_read(void* ctx, uint64_t unit, uint8_t* buf);

// Opens any supported disc image for inspection (also PS1 discs).
// Throws std::runtime_error with a clear reason (UDF-only, audio CD, ...).
// Returns a heap handle: pn_disc stores a ctx pointer into it, so the object
// must not move.
std::unique_ptr<PnOpenedDisc> open_disc(const std::string& path);

// Writes the normalized plain-2048 image of an ISO-format binary to `path`
// (used by the recomp pipeline to retain the disc for packaging).
// Throws when the binary is not a disc image.
void write_disc_2048(const PnLoadedBinary& bin, const std::string& path);

// "elf" | "iso" | "bin" (DB + manifest format string)
inline const char* format_name(const PnLoadedBinary& b) {
  return b.format == PnFormat::Elf ? "elf" : b.format == PnFormat::Iso ? "iso"
                                                                      : "bin";
}

}  // namespace pn

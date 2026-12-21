// SPDX-License-Identifier: GPL-3.0-or-later
#include "pn/report.hpp"

#include <cstdio>
#include <sstream>

namespace pn {

std::string report_markdown(const PnAnalysis& A) {
  const PnLoadedBinary& b = *A.bin;
  std::ostringstream o;
  o << "# pn-hybrid recompilation report\n\n";
  o << "- input: `" << b.name << "` (" << human_size(b.file.size())
    << ", " << (b.format == PnFormat::Elf ? "ELF" : b.format == PnFormat::Iso ? "ISO" : "BIN")
    << ")\n";
  o << "- sha256: `" << b.sha256 << "`\n";
  if (!b.iso_boot_file.empty())
    o << "- ISO boot file: `" << b.iso_boot_file << "`\n";
  o << "- entry: 0x" << std::hex << b.entry << std::dec << "\n";
  o << "- executable range: 0x" << std::hex << b.exec_start << " - 0x"
    << b.exec_end << std::dec << "\n";
  o << "- profile: " << profile_name(A.profile) << "\n";
  o << "- self-modifying-code risk: " << (b.smc_possible ? "possible" : "none")
    << "\n\n";
  o << "## Coverage\n\n";
  char buf[256];
  snprintf(buf, sizeof buf,
           "| metric | value |\n|---|---|\n"
           "| blocks total | %zu |\n| blocks native | %zu |\n"
           "| blocks fallback | %zu |\n| instructions total | %zu |\n"
           "| instructions native | %zu (%.2f%%) |\n",
           A.total_blocks(), A.blocks_native, A.blocks_fallback, A.instr_total,
           A.instr_native, 100.0 * A.native_instr_ratio());
  o << buf << "\n";
  o << "## Fallback reasons (first-reason histogram)\n\n";
  o << "| reason | blocks |\n|---|---|\n";
  for (auto& [fb, n] : A.fallback_reasons)
    o << "| " << fb_name(fb) << " | " << n << " |\n";
  if (!A.fallback_reasons.size()) o << "| (none) | 0 |\n";
  o << "\n";
  if (A.unknown_opcodes.size()) {
    o << "## Unknown encodings encountered\n\n";
    o << "| opcode | count |\n|---|---|\n";
    for (auto& [raw, n] : A.unknown_opcodes) {
      snprintf(buf, sizeof buf, "| 0x%08x | %zu |\n", raw, n);
      o << buf;
    }
    o << "\n";
  }
  o << "## Notes\n\n";
  o << "- No copyrighted content is included: this report contains only "
       "structural and behavioral metadata.\n";
  return o.str();
}

std::string blocks_csv(const PnAnalysis& A) {
  std::ostringstream o;
  o << "pc,kind,reason,ninstr,taken,fallthrough,indirect\n";
  for (auto& [pc, blk] : A.blocks) {
    o << std::hex << pc << std::dec << ","
      << (blk.kind == BlockKind::Native ? "native" : "fallback") << ","
      << fb_name(blk.reason) << "," << blk.code.size() << ","
      << blk.succ_taken << "," << blk.succ_fall << ","
      << (blk.succ_indirect ? 1 : 0) << "\n";
  }
  return o.str();
}

}  // namespace pn

// SPDX-License-Identifier: GPL-3.0-or-later
#include "pn/pipeline.hpp"

#include <sys/stat.h>

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace pn {

PnAnalysis run_analysis(const PnLoadedBinary& bin, PnProfile profile) {
  return analyze_binary(bin, profile);
}

static void write_file(const std::string& path, const std::string& data) {
  std::ofstream f(path, std::ios::binary);
  if (!f) throw std::runtime_error("cannot write " + path);
  f.write(data.data(), (std::streamsize)data.size());
  f.close();
}

static std::string jesc(const std::string& s) {
  std::string o = "\"";
  for (char c : s) {
    switch (c) {
      case '"':  o += "\\\""; break;
      case '\\': o += "\\\\"; break;
      case '\n': o += "\\n"; break;
      case '\r': o += "\\r"; break;
      case '\t': o += "\\t"; break;
      default:
        if ((unsigned char)c < 0x20) {
          char b[8];
          snprintf(b, sizeof b, "\\u%04x", c);
          o += b;
        } else o += c;
    }
  }
  return o + "\"";
}

std::string manifest_json(const PnAnalysis& A) {
  const PnLoadedBinary& b = *A.bin;
  std::ostringstream o;
  o << "{\n";
  o << "  \"tool\": " << jesc(kProjectName) << ",\n";
  o << "  \"version\": " << jesc(kVersion) << ",\n";
  o << "  \"state_abi\": " << (unsigned)kStateAbi << ",\n";
  o << "  \"input\": {\n";
  o << "    \"name\": " << jesc(b.name) << ",\n";
  o << "    \"sha256\": " << jesc(b.sha256) << ",\n";
  o << "    \"format\": "
    << jesc(b.format == PnFormat::Elf ? "elf" : b.format == PnFormat::Iso ? "iso" : "bin")
    << ",\n";
  o << "    \"size\": " << b.file.size() << ",\n";
  if (!b.iso_boot_file.empty())
    o << "    \"iso_boot_file\": " << jesc(b.iso_boot_file) << ",\n";
  if (b.format == PnFormat::Iso) {
    o << "    \"disc_layout\": " << jesc(b.disc.layout) << ",\n";
    if (b.disc.gz)
      o << "    \"disc_gzip\": true,\n";
    o << "    \"disc_logical_sectors\": " << b.disc.units << ",\n";
    o << "    \"disc_volume_id\": " << jesc(b.disc.volume_id) << ",\n";
  }
  o << "    \"entry\": " << b.entry << ",\n";
  o << "    \"exec_range\": [\"" << A.bin->exec_start << "\", \""
    << A.bin->exec_end << "\"],\n";
  o << "    \"smc_possible\": " << (b.smc_possible ? "true" : "false") << "\n";
  o << "  },\n";
  o << "  \"profile\": " << jesc(profile_name(A.profile)) << ",\n";
  o << "  \"stats\": {\n";
  o << "    \"blocks_total\": " << A.total_blocks() << ",\n";
  o << "    \"blocks_native\": " << A.blocks_native << ",\n";
  o << "    \"blocks_fallback\": " << A.blocks_fallback << ",\n";
  o << "    \"instr_total\": " << A.instr_total << ",\n";
  o << "    \"instr_native\": " << A.instr_native << ",\n";
  char pct[32];
  snprintf(pct, sizeof pct, "%.2f", 100.0 * A.native_instr_ratio());
  o << "    \"native_instr_pct\": " << pct << "\n";
  o << "  },\n";

  o << "  \"fallback_reasons\": {\n";
  bool first = true;
  for (auto& [fb, n] : A.fallback_reasons) {
    if (!first) o << ",\n";
    first = false;
    o << "    " << jesc(fb_name(fb)) << ": " << n;
  }
  o << "\n  },\n";

  o << "  \"unknown_opcodes\": {";
  first = true;
  for (auto& [raw, n] : A.unknown_opcodes) {
    if (!first) o << ",";
    first = false;
    char b2[64];
    snprintf(b2, sizeof b2, "\"0x%08x\": %zu", raw, n);
    o << b2;
  }
  o << "},\n";

  o << "  \"blocks\": [\n";
  first = true;
  for (auto& [pc, blk] : A.blocks) {
    if (!first) o << ",\n";
    first = false;
    o << "    {\"pc\": " << pc << ", \"kind\": "
      << jesc(blk.kind == BlockKind::Native ? "native" : "fallback");
    if (blk.kind == BlockKind::Fallback) {
      o << ", \"reason\": " << jesc(fb_name(blk.reason))
        << ", \"reason_pc\": " << blk.reason_pc;
    }
    o << ", \"ninstr\": " << blk.code.size();
    o << ", \"indirect\": " << (blk.succ_indirect ? "true" : "false");
    if (blk.succ_taken) o << ", \"taken\": " << blk.succ_taken;
    if (blk.succ_fall) o << ", \"fallthrough\": " << blk.succ_fall;
    o << "}";
  }
  o << "\n  ]\n";
  o << "}\n";
  return o.str();
}

PipelineStats run_recomp(const PnLoadedBinary& bin, const std::string& outdir,
                         PnProfile profile, const EmitOptions& eopt) {
  PnAnalysis A = analyze_binary(bin, profile);
  EmitResult er = emit_arm64(A, eopt);

  std::string out = outdir;
  while (out.size() > 1 && out.back() == '/') out.pop_back();
  mkdir(out.c_str(), 0755);  // best-effort; report failures below

  PipelineStats st;
  st.out_dir = out;
  st.asm_path = out + "/pn_blocks.s";
  st.manifest_path = out + "/manifest.json";
  st.blocks_total = A.total_blocks();
  st.blocks_native = er.blocks_native;
  st.blocks_fallback = er.blocks_fallback;
  st.instr_total = A.instr_total;
  st.instr_native = A.instr_native;
  st.native_instr_pct = 100.0 * A.native_instr_ratio();

  write_file(st.asm_path, er.asm_text);
  write_file(st.manifest_path, manifest_json(A));

  // embedded initial RAM image: contiguous extent covering all segments
  {
    uint32_t lo = 0xFFFFFFFFu, hi = 0;
    for (auto& seg : bin.segments) {
      uint32_t a = seg.va & kRamMask;
      uint32_t b = (seg.va + seg.memsz) & kRamMask;
      if (a < lo) lo = a;
      if (b > hi) hi = b;
    }
    if (lo == 0xFFFFFFFFu) { lo = bin.exec_start; hi = bin.exec_end; }
    if (hi > lo)
      write_file(out + "/pn_image.bin",
                 std::string((const char*)bin.ram.data() + lo, size_t(hi - lo)));
  }

  // disc retention: the whole (normalized) disc image travels with the
  // project so the packaged app can hand it to the fallback core for
  // GS/VU/IOP/SPU work (assets streaming, IOP modules, CDVD).
  if (bin.format == PnFormat::Iso) {
    write_disc_2048(bin, out + "/disc/game.iso");
    st.disc_path = out + "/disc/game.iso";
    std::ostringstream dj;
    dj << "{\n";
    dj << "  \"retained_by\": " << jesc(kProjectName) << " " << kVersion << ",\n";
    dj << "  \"layout\": " << jesc(bin.disc.layout) << ",\n";
    dj << "  \"gzip_input\": " << (bin.disc.gz ? "true" : "false") << ",\n";
    dj << "  \"logical_sectors\": " << bin.disc.units << ",\n";
    dj << "  \"volume_id\": " << jesc(bin.disc.volume_id) << ",\n";
    dj << "  \"boot_file\": " << jesc(bin.iso_boot_file) << ",\n";
    dj << "  \"source_sha256\": " << jesc(bin.sha256) << ",\n";
    dj << "  \"normalized_image\": \"disc/game.iso\"\n";
    dj << "}\n";
    write_file(out + "/disc/disc.json", dj.str());
    Log::get().info(
        "disc retained: %s (%s%s, %llu logical sectors, boot=%s)",
        st.disc_path.c_str(), bin.disc.layout.c_str(),
        bin.disc.gz ? "+gz" : "", (unsigned long long)bin.disc.units,
        bin.iso_boot_file.c_str());
  }

  Log::get().info(
      "recomp wrote %s (%zu lines) and %s: %zu blocks (%zu native, %zu "
      "fallback), %.2f%% instructions native",
      st.asm_path.c_str(), er.asm_lines, st.manifest_path.c_str(),
      st.blocks_total, st.blocks_native, st.blocks_fallback,
      st.native_instr_pct);
  return st;
}

}  // namespace pn

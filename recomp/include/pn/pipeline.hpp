// SPDX-License-Identifier: GPL-3.0-or-later
// Recompilation pipeline: analysis -> ARM64 emission -> output directory with
// manifest, block metadata (fallback-trigger visualizer input) and packaging
// inputs. Fully deterministic: same input binary + profile => identical output.
#pragma once

#include <string>

#include "pn/analysis.hpp"
#include "pn/arm64.hpp"

namespace pn {

struct PipelineStats {
  size_t blocks_total = 0;
  size_t blocks_native = 0;
  size_t blocks_fallback = 0;
  size_t instr_total = 0;
  size_t instr_native = 0;
  double native_instr_pct = 0.0;
  std::string out_dir;
  std::string asm_path;
  std::string manifest_path;
  std::string disc_path;  // set when the input was a disc image (out/disc/game.iso)
};

// Analyze only (dashboard data).
PnAnalysis run_analysis(const PnLoadedBinary& bin, PnProfile profile);

// Full recompilation: writes <outdir>/pn_blocks.s and <outdir>/manifest.json.
PipelineStats run_recomp(const PnLoadedBinary& bin, const std::string& outdir,
                         PnProfile profile, const EmitOptions& eopt = EmitOptions());

// Manifest JSON (also used by analyze --json).
std::string manifest_json(const PnAnalysis& A);

}  // namespace pn

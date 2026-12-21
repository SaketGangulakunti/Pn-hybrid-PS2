// SPDX-License-Identifier: GPL-3.0-or-later
// Compatibility / analysis report generation (Markdown + JSON).
#pragma once

#include <string>

#include "pn/analysis.hpp"

namespace pn {

// Human-readable markdown report for a single binary's recompilation.
std::string report_markdown(const PnAnalysis& A);

// CSV of per-block data (fallback-trigger visualizer import).
std::string blocks_csv(const PnAnalysis& A);

}  // namespace pn
